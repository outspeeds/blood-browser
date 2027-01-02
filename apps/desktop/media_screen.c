// Decoded pictures on their way to the window. The graphics card scales them to their size on screen and turns
// them into plain colours, in textures the window draws without a copy.
#include "media.h"

static const IID I_TEXTURE = {0x6f15aaf2, 0xd208, 0x4e89, {0x9a, 0xb4, 0x48, 0x95, 0x35, 0xd3, 0x4f, 0x9c}};
static const IID I_FACTORY = {0x770aae78, 0xf26f, 0x4dba, {0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87}};
static const IID I_RESOURCE = {0x30961379, 0x4609, 0x4a41, {0x99, 0x8e, 0x54, 0xfe, 0x56, 0x7e, 0xe0, 0xc1}};
static const IID I_VIDEO = {0x10ec4d5b, 0x975a, 0x4689, {0xb9, 0xe4, 0xd0, 0xaa, 0xc3, 0x0f, 0xe3, 0x33}};
static const IID I_VIDEO_CONTEXT = {0x61f21c45, 0x3c0e, 0x4a74, {0x9c, 0xea, 0x67, 0x10, 0x0d, 0x9a, 0xd5, 0xe4}};
static const IID I_THREADS = {0x9b7e4e00, 0x342c, 0x4106, {0xa1, 0x9f, 0x4f, 0x27, 0x04, 0xf6, 0x89, 0xf0}};
static const IID I_DXGI_BUFFER = {0xe7174cfa, 0x1c9e, 0x48b1, {0x88, 0x66, 0x62, 0x62, 0x26, 0xbf, 0xc2, 0x58}};

// ID3D10Multithread, which not every set of headers has.
typedef struct Threads Threads;
struct Threads { struct { HRESULT(WINAPI *query)(Threads *, REFIID, void **); ULONG(WINAPI *add)(Threads *); ULONG(WINAPI *release)(Threads *);
    void(WINAPI *enter)(Threads *); void(WINAPI *leave)(Threads *); BOOL(WINAPI *protect)(Threads *, BOOL); } *v; };

BOOL gpu_open(Gpu *g, LUID card) {
    IDXGIFactory1 *factory = NULL;
    IDXGIAdapter1 *adapter = NULL;
    Threads *threads = NULL;
    UINT token;
    memset(g, 0, sizeof *g);
    if (FAILED(api.CreateDXGIFactory1(&I_FACTORY, (void **)&factory))) return FALSE;
    for (UINT i = 0; SUCCEEDED(IDXGIFactory1_EnumAdapters1(factory, i, &adapter)); i++) {
        DXGI_ADAPTER_DESC1 about;
        if (SUCCEEDED(IDXGIAdapter1_GetDesc1(adapter, &about)) && about.AdapterLuid.LowPart == card.LowPart && about.AdapterLuid.HighPart == card.HighPart) break;
        DROP(adapter);
    }
    HRESULT hr = adapter ? api.D3D11CreateDevice((IDXGIAdapter *)adapter, D3D_DRIVER_TYPE_UNKNOWN, NULL,
        D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0, D3D11_SDK_VERSION, &g->device, NULL, &g->context) : E_FAIL;
    DROP(adapter);
    DROP(factory);
    if (SUCCEEDED(hr)) hr = ID3D11Device_QueryInterface(g->device, &I_VIDEO, (void **)&g->video);
    if (SUCCEEDED(hr)) hr = ID3D11DeviceContext_QueryInterface(g->context, &I_VIDEO_CONTEXT, (void **)&g->video_context);
    // The decoder uses the card from threads of its own.
    if (SUCCEEDED(hr)) hr = ID3D11DeviceContext_QueryInterface(g->context, &I_THREADS, (void **)&threads);
    if (SUCCEEDED(hr)) { threads->v->protect(threads, TRUE); threads->v->release(threads); }
    if (SUCCEEDED(hr)) hr = api.MFCreateDXGIDeviceManager(&token, &g->manager);
    if (SUCCEEDED(hr)) hr = IMFDXGIDeviceManager_ResetDevice(g->manager, (IUnknown *)g->device, token);
    if (SUCCEEDED(hr)) return TRUE;
    DROP(g->manager);
    DROP(g->video_context);
    DROP(g->video);
    DROP(g->context);
    DROP(g->device);
    return FALSE;
}

void screen_close(Screen *s) {
    uint32_t serial = s->serial;
    for (int i = 0; i < SLOTS; i++) {
        DROP(s->slot[i].out);
        DROP(s->slot[i].texture);
        if (s->slot[i].handle) CloseHandle(s->slot[i].handle);
    }
    DROP(s->done);
    DROP(s->processor);
    DROP(s->list);
    memset(s, 0, sizeof *s);
    s->serial = serial;
}

static BOOL new_slot(Slot *s, Gpu *g, ID3D11VideoProcessorEnumerator *list, uint32_t width, uint32_t height) {
    D3D11_TEXTURE2D_DESC t = {width, height, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT,
        D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED};
    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC v = {D3D11_VPOV_DIMENSION_TEXTURE2D};
    IDXGIResource1 *r = NULL;
    if (FAILED(ID3D11Device_CreateTexture2D(g->device, &t, NULL, &s->texture)) ||
        FAILED(ID3D11VideoDevice_CreateVideoProcessorOutputView(g->video, (ID3D11Resource *)s->texture, list, &v, &s->out)) ||
        FAILED(ID3D11Texture2D_QueryInterface(s->texture, &I_RESOURCE, (void **)&r))) return FALSE;
    HRESULT hr = IDXGIResource1_CreateSharedHandle(r, NULL, DXGI_SHARED_RESOURCE_READ, NULL, &s->handle);
    IDXGIResource1_Release(r);
    return SUCCEEDED(hr);
}

// Makes the textures if the sizes are new. FALSE if this card can't.
BOOL screen_fit(Screen *s, Gpu *g, const Decoder *d, uint32_t width, uint32_t height) {
    if (s->processor && s->width == width && s->height == height && s->in_width == d->width && s->in_height == d->height) return TRUE;
    screen_close(s);
    s->serial++;
    D3D11_VIDEO_PROCESSOR_CONTENT_DESC c = {D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE, {60, 1}, d->width, d->height, {60, 1}, width, height, D3D11_VIDEO_USAGE_PLAYBACK_NORMAL};
    D3D11_QUERY_DESC q = {D3D11_QUERY_EVENT, 0};
    BOOL ok = SUCCEEDED(ID3D11VideoDevice_CreateVideoProcessorEnumerator(g->video, &c, &s->list)) &&
              SUCCEEDED(ID3D11VideoDevice_CreateVideoProcessor(g->video, s->list, 0, &s->processor)) &&
              SUCCEEDED(ID3D11Device_CreateQuery(g->device, &q, &s->done));
    for (int i = 0; ok && i < SLOTS; i++) ok = new_slot(&s->slot[i], g, s->list, width, height);
    if (!ok) { screen_close(s); return FALSE; }
    s->width = width;
    s->height = height;
    s->in_width = d->width;
    s->in_height = d->height;
    return TRUE;
}

// A picture that was decoded into memory, as a texture.
static ID3D11Texture2D *uploaded(Gpu *g, const Decoder *d, IMFSample *sample) {
    BOOL deep = d->format.Data1 == TAG('P', '0', '1', '0');
    IMFMediaBuffer *b = NULL;
    ID3D11Texture2D *t = NULL;
    BYTE *from;
    DWORD len;
    if (FAILED(IMFSample_ConvertToContiguousBuffer(sample, &b))) return NULL;
    if (SUCCEEDED(IMFMediaBuffer_Lock(b, &from, NULL, &len))) {
        uint32_t wide = d->stride / (deep ? 2 : 1);
        D3D11_TEXTURE2D_DESC about = {wide & ~1u, d->coded_height & ~1u, 1, 1, deep ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_DECODER, 0, 0};
        D3D11_SUBRESOURCE_DATA data = {from, d->stride, 0};
        if ((uint64_t)d->stride * d->coded_height * 3 / 2 <= len && FAILED(ID3D11Device_CreateTexture2D(g->device, &about, &data, &t))) t = NULL;
        IMFMediaBuffer_Unlock(b);
    }
    IMFMediaBuffer_Release(b);
    return t;
}

// Draws the picture into a slot and waits until the card is done, which takes about a millisecond.
BOOL screen_draw(Screen *s, Gpu *g, const Decoder *d, IMFSample *sample, uint32_t slot) {
    IMFMediaBuffer *b = NULL;
    IMFDXGIBuffer *on_card = NULL;
    ID3D11Texture2D *t = NULL;
    UINT layer = 0;
    if (SUCCEEDED(IMFSample_GetBufferByIndex(sample, 0, &b)) && SUCCEEDED(IMFMediaBuffer_QueryInterface(b, &I_DXGI_BUFFER, (void **)&on_card))) {
        if (FAILED(IMFDXGIBuffer_GetResource(on_card, &I_TEXTURE, (void **)&t))) t = NULL;
        IMFDXGIBuffer_GetSubresourceIndex(on_card, &layer);
    }
    DROP(on_card);
    DROP(b);
    if (!t) t = uploaded(g, d, sample);
    if (!t) return FALSE;
    D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC v = {0, D3D11_VPIV_DIMENSION_TEXTURE2D, {{0, layer}}};
    ID3D11VideoProcessorInputView *in = NULL;
    HRESULT hr = ID3D11VideoDevice_CreateVideoProcessorInputView(g->video, (ID3D11Resource *)t, s->list, &v, &in);
    if (SUCCEEDED(hr)) {
        RECT from = {(LONG)d->left, (LONG)d->top, (LONG)(d->left + d->width), (LONG)(d->top + d->height)}, to = {0, 0, (LONG)s->width, (LONG)s->height};
        D3D11_VIDEO_PROCESSOR_COLOR_SPACE in_colors = {0}, out_colors = {0};
        D3D11_VIDEO_PROCESSOR_STREAM stream = {0};
        in_colors.YCbCr_Matrix = (UINT)d->matrix709;
        in_colors.Nominal_Range = d->full_range ? D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255 : D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
        ID3D11VideoContext_VideoProcessorSetStreamColorSpace(g->video_context, s->processor, 0, &in_colors);
        ID3D11VideoContext_VideoProcessorSetOutputColorSpace(g->video_context, s->processor, &out_colors);
        // No sharpening or noise removal of the driver's.
        ID3D11VideoContext_VideoProcessorSetStreamAutoProcessingMode(g->video_context, s->processor, 0, FALSE);
        ID3D11VideoContext_VideoProcessorSetStreamSourceRect(g->video_context, s->processor, 0, TRUE, &from);
        ID3D11VideoContext_VideoProcessorSetStreamDestRect(g->video_context, s->processor, 0, TRUE, &to);
        ID3D11VideoContext_VideoProcessorSetOutputTargetRect(g->video_context, s->processor, TRUE, &to);
        stream.Enable = TRUE;
        stream.pInputSurface = in;
        hr = ID3D11VideoContext_VideoProcessorBlt(g->video_context, s->processor, s->slot[slot].out, 0, 1, &stream);
        ID3D11VideoProcessorInputView_Release(in);
    }
    ID3D11Texture2D_Release(t);
    if (FAILED(hr)) return FALSE;
    ID3D11DeviceContext_End(g->context, (ID3D11Asynchronous *)s->done);
    BOOL over = FALSE;
    for (int i = 0; i < 200; i++) {
        hr = ID3D11DeviceContext_GetData(g->context, (ID3D11Asynchronous *)s->done, &over, sizeof over, 0);
        if (hr != S_FALSE) return SUCCEEDED(hr);
        media_rest(300);
    }
    return FALSE;
}

static uint8_t byte_of(int v) { return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); }

// For PCs without a card that can do the above, so it may take its time.
uint8_t *picture_pixels(const Decoder *d, IMFSample *sample, Gpu *g, uint32_t width, uint32_t height) {
    BOOL deep = d->format.Data1 == TAG('P', '0', '1', '0');
    uint32_t step = deep ? 2 : 1, tall = d->coded_height;
    IMFMediaBuffer *b = NULL;
    IMF2DBuffer *flat = NULL;
    BYTE *from = NULL;
    LONG pitch = (LONG)d->stride;
    DWORD len = 0;
    (void)g;
    if (FAILED(IMFSample_ConvertToContiguousBuffer(sample, &b)) || FAILED(IMFMediaBuffer_Lock(b, &from, NULL, &len))) { DROP(b); return NULL; }
    DROP(flat);
    // Also every row has to hold the visible part, with colours in pairs.
    BOOL fits = pitch > 0 && (uint64_t)((d->left + d->width + 1) & ~1u) * step <= (uint64_t)pitch && (uint64_t)d->top + d->height <= tall;
    uint8_t *out = fits && (uint64_t)pitch * (tall + (tall + 1) / 2) <= len ? malloc((size_t)width * height * 4) : NULL;
    // In 1/65536: how much of red and blue difference goes where.
    int rv = d->matrix709 ? 117489 : 104597, gu = d->matrix709 ? 13975 : 25675, gv = d->matrix709 ? 34925 : 53279, bu = d->matrix709 ? 138438 : 132201, ky = 76309;
    if (d->full_range) { rv = d->matrix709 ? 103206 : 91881; gu = d->matrix709 ? 12276 : 22554; gv = d->matrix709 ? 30679 : 46802; bu = d->matrix709 ? 121609 : 116130; ky = 65536; }
    for (uint32_t y = 0; out && y < height; y++) {
        uint32_t sy = d->top + (uint32_t)((uint64_t)y * d->height / height);
        const uint8_t *light = from + (size_t)sy * (size_t)pitch, *colour = from + (size_t)tall * (size_t)pitch + (size_t)(sy / 2) * (size_t)pitch;
        for (uint32_t x = 0; x < width; x++) {
            uint32_t sx = d->left + (uint32_t)((uint64_t)x * d->width / width);
            int l = light[sx * step + step - 1], u = colour[(sx & ~1u) * step + step - 1] - 128, v = colour[((sx & ~1u) + 1) * step + step - 1] - 128;
            int base = (l - (d->full_range ? 0 : 16)) * ky + 32768;
            uint8_t *p = out + ((size_t)y * width + x) * 4;
            p[0] = byte_of((base + rv * v) >> 16);
            p[1] = byte_of((base - gu * u - gv * v) >> 16);
            p[2] = byte_of((base + bu * u) >> 16);
            p[3] = 255;
        }
    }
    IMFMediaBuffer_Unlock(b);
    IMFMediaBuffer_Release(b);
    return out;
}
