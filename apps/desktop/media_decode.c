// One decoder that comes with Windows or was added to it, driven step by step.
#include "media.h"

// Media Foundation names a format by a number in this GUID.
static GUID format_of(uint32_t n) {
    GUID g = {n, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
    return g;
}
#define F_NV12 TAG('N', 'V', '1', '2')
#define F_P010 TAG('P', '0', '1', '0')
#define F_PCM 1
#define F_FLOAT 3
static const GUID VIDEO = {0x73646976, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static const GUID AUDIO = {0x73647561, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
// Vorbis is the one format without a number, from Microsoft's Web Media Extensions.
static const GUID VORBIS = {0x8d2fd10b, 0x5841, 0x4a6b, {0x89, 0x05, 0x58, 0x8f, 0xec, 0x1a, 0xde, 0xd9}};

// The page's name for a codec, and Media Foundation's.
static const struct { uint32_t name, format; BOOL video; } CODECS[] = {
    {TAG('h', '2', '6', '4'), TAG('H', '2', '6', '4'), TRUE},  {TAG('h', 'e', 'v', 'c'), TAG('H', 'E', 'V', 'C'), TRUE},
    {TAG('v', 'p', '8', ' '), TAG('V', 'P', '8', '0'), TRUE},  {TAG('v', 'p', '9', ' '), TAG('V', 'P', '9', '0'), TRUE},
    {TAG('a', 'v', '1', ' '), TAG('A', 'V', '0', '1'), TRUE},  {TAG('a', 'a', 'c', ' '), 0x1610, FALSE},
    {TAG('m', 'p', '3', ' '), 0x55, FALSE},                    {TAG('o', 'p', 'u', 's'), 0x704f, FALSE},
    {TAG('f', 'l', 'a', 'c'), 0xf1ac, FALSE},                  {TAG('v', 'o', 'r', 'b'), 0, FALSE},
};
enum { CODEC_COUNT = sizeof CODECS / sizeof *CODECS };

static int find(uint32_t name) {
    for (int i = 0; i < CODEC_COUNT; i++) if (CODECS[i].name == name) return i;
    return -1;
}

static IMFTransform *make(int i) {
    GUID kind = CODECS[i].video ? MFT_CATEGORY_VIDEO_DECODER : MFT_CATEGORY_AUDIO_DECODER;
    MFT_REGISTER_TYPE_INFO in = {CODECS[i].video ? VIDEO : AUDIO, CODECS[i].format ? format_of(CODECS[i].format) : VORBIS};
    IMFActivate **list = NULL;
    IMFTransform *mft = NULL;
    UINT32 n = 0;
    if (FAILED(api.MFTEnumEx(kind, MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER, &in, NULL, &list, &n))) return NULL;
    for (UINT32 k = 0; k < n; k++) {
        if (!mft && FAILED(IMFActivate_ActivateObject(list[k], &IID_IMFTransform, (void **)&mft))) mft = NULL;
        IMFActivate_Release(list[k]);
    }
    api.CoTaskMemFree(list);
    return mft;
}

// Whether this PC has the decoder, found out by making one.
int decoder_known(uint32_t codec) {
    int i = find(codec);
    IMFTransform *mft = i < 0 ? NULL : make(i);
    int known = mft != NULL;
    DROP(mft);
    return known;
}

static uint32_t number(IMFMediaType *t, const GUID *key, uint32_t other) {
    UINT32 v;
    return SUCCEEDED(IMFMediaType_GetUINT32(t, key, &v)) ? v : other;
}

// Settles on what the decoder gives out. Called again whenever the picture's size changes.
static HRESULT choose_output(Decoder *d) {
    IMFMediaType *best = NULL;
    int best_rank = 9;
    for (DWORD i = 0; ; i++) {
        IMFMediaType *t;
        GUID f;
        if (FAILED(IMFTransform_GetOutputAvailableType(d->mft, 0, i, &t))) break;
        int rank = 9;
        if (SUCCEEDED(IMFMediaType_GetGUID(t, &MF_MT_SUBTYPE, &f))) {
            if (d->video) rank = f.Data1 == F_NV12 ? 0 : f.Data1 == F_P010 ? 1 : 9;
            else rank = f.Data1 == F_FLOAT ? 0 : f.Data1 == F_PCM && number(t, &MF_MT_AUDIO_BITS_PER_SAMPLE, 0) == 16 ? 1 : 9;
        }
        if (rank < best_rank) { DROP(best); best = t; best_rank = rank; } else IMFMediaType_Release(t);
    }
    if (!best) return MF_E_INVALIDMEDIATYPE;
    HRESULT hr = IMFTransform_SetOutputType(d->mft, 0, best, 0);
    if (SUCCEEDED(hr)) {
        IMFMediaType_GetGUID(best, &MF_MT_SUBTYPE, &d->format);
        if (d->video) {
            UINT64 size = 0;
            MFVideoArea area;
            IMFMediaType_GetUINT64(best, &MF_MT_FRAME_SIZE, &size);
            d->width = (uint32_t)(size >> 32);
            d->height = d->coded_height = (uint32_t)size;
            d->left = d->top = 0;
            d->stride = number(best, &MF_MT_DEFAULT_STRIDE, d->format.Data1 == F_P010 ? d->width * 2 : d->width);
            if (SUCCEEDED(IMFMediaType_GetBlob(best, &MF_MT_MINIMUM_DISPLAY_APERTURE, (UINT8 *)&area, sizeof area, NULL)) &&
                area.Area.cx > 0 && area.Area.cy > 0 && area.OffsetX.value >= 0 && area.OffsetY.value >= 0 &&
                (uint32_t)(area.OffsetX.value + area.Area.cx) <= d->width && (uint32_t)(area.OffsetY.value + area.Area.cy) <= d->height) {
                d->left = (uint32_t)area.OffsetX.value;
                d->top = (uint32_t)area.OffsetY.value;
                d->width = (uint32_t)area.Area.cx;
                d->height = (uint32_t)area.Area.cy;
            }
            uint32_t matrix = number(best, &MF_MT_YUV_MATRIX, 0);
            d->matrix709 = matrix ? matrix == MFVideoTransferMatrix_BT709 : d->height >= 720;
            d->full_range = number(best, &MF_MT_VIDEO_NOMINAL_RANGE, 0) == MFNominalRange_0_255;
        } else {
            d->channels = number(best, &MF_MT_AUDIO_NUM_CHANNELS, 2);
            d->rate = number(best, &MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
        }
        MFT_OUTPUT_STREAM_INFO info = {0};
        IMFTransform_GetOutputStreamInfo(d->mft, 0, &info);
        d->own_samples = (info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
        d->out_size = info.cbSize;
        d->formatted = TRUE;
    }
    IMFMediaType_Release(best);
    return hr;
}

HRESULT decoder_open(Decoder *d, const Open *o, BOOL video, const uint8_t *setup, IMFDXGIDeviceManager *gpu) {
    memset(d, 0, sizeof *d);
    int i = find(video ? o->video : o->audio);
    if (i < 0 || CODECS[i].video != video || !(d->mft = make(i))) return MF_E_TOPO_CODEC_NOT_FOUND;
    d->video = video;
    IMFMediaType *t = NULL;
    HRESULT hr = api.MFCreateMediaType(&t);
    if (FAILED(hr)) { decoder_close(d); return hr; }
    GUID format = CODECS[i].format ? format_of(CODECS[i].format) : VORBIS;
    IMFMediaType_SetGUID(t, &MF_MT_MAJOR_TYPE, video ? &VIDEO : &AUDIO);
    IMFMediaType_SetGUID(t, &MF_MT_SUBTYPE, &format);
    if (video) {
        IMFAttributes *about = NULL;
        if (gpu && SUCCEEDED(IMFTransform_GetAttributes(d->mft, &about))) {
            UINT32 aware = 0;
            IMFAttributes_GetUINT32(about, &MF_SA_D3D11_AWARE, &aware);
            if (aware) IMFTransform_ProcessMessage(d->mft, MFT_MESSAGE_SET_D3D_MANAGER, (ULONG_PTR)gpu);
            IMFAttributes_Release(about);
        }
        IMFMediaType_SetUINT64(t, &MF_MT_FRAME_SIZE, (UINT64)o->width << 32 | o->height);
        IMFMediaType_SetUINT32(t, &MF_MT_INTERLACE_MODE, MFVideoInterlace_MixedInterlaceOrProgressive);
    } else {
        IMFMediaType_SetUINT32(t, &MF_MT_AUDIO_NUM_CHANNELS, o->channels);
        IMFMediaType_SetUINT32(t, &MF_MT_AUDIO_SAMPLES_PER_SECOND, o->rate);
        IMFMediaType_SetUINT32(t, &MF_MT_AUDIO_BITS_PER_SAMPLE, o->bits ? o->bits : 16);
        if (o->audio == TAG('a', 'a', 'c', ' ')) {
            // HEAACWAVEINFO after its WAVEFORMATEX, for raw frames of an unknown profile, then the stream's own setup.
            uint8_t user[12 + 64] = {0, 0, 0xfe, 0};
            uint32_t n = o->audio_setup < 64 ? o->audio_setup : 64;
            memcpy(user + 12, setup, n);
            IMFMediaType_SetBlob(t, &MF_MT_USER_DATA, user, 12 + n);
            IMFMediaType_SetUINT32(t, &MF_MT_AAC_PAYLOAD_TYPE, 0);
        } else if (o->audio_setup) {
            IMFMediaType_SetBlob(t, &MF_MT_USER_DATA, setup, o->audio_setup);
        }
    }
    hr = IMFTransform_SetInputType(d->mft, 0, t, 0);
    IMFMediaType_Release(t);
    if (SUCCEEDED(hr)) {
        hr = choose_output(d);
        // Some know what comes out only after the first data.
        if (video && FAILED(hr)) hr = S_OK;
    }
    if (FAILED(hr)) { decoder_close(d); return hr; }
    IMFTransform_ProcessMessage(d->mft, MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    IMFTransform_ProcessMessage(d->mft, MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    return S_OK;
}

static HRESULT new_sample(DWORD size, IMFSample **out) {
    IMFMediaBuffer *b = NULL;
    HRESULT hr = api.MFCreateMemoryBuffer(size, &b);
    if (SUCCEEDED(hr)) hr = api.MFCreateSample(out);
    if (SUCCEEDED(hr)) hr = IMFSample_AddBuffer(*out, b);
    DROP(b);
    return hr;
}

// MF_E_NOTACCEPTING means the decoder first has pictures to give.
HRESULT decoder_put(Decoder *d, const uint8_t *data, uint32_t len, int64_t pts, uint32_t length, BOOL key) {
    IMFSample *s = NULL;
    IMFMediaBuffer *b = NULL;
    BYTE *at;
    HRESULT hr = new_sample(len ? len : 1, &s);
    if (SUCCEEDED(hr)) hr = IMFSample_GetBufferByIndex(s, 0, &b);
    if (SUCCEEDED(hr)) hr = IMFMediaBuffer_Lock(b, &at, NULL, NULL);
    if (SUCCEEDED(hr)) {
        memcpy(at, data, len);
        IMFMediaBuffer_Unlock(b);
        IMFMediaBuffer_SetCurrentLength(b, len);
        IMFSample_SetSampleTime(s, pts * 10);
        IMFSample_SetSampleDuration(s, (LONGLONG)length * 10);
        if (key) IMFSample_SetUINT32(s, &MFSampleExtension_CleanPoint, TRUE);
        hr = IMFTransform_ProcessInput(d->mft, 0, s, 0);
    }
    DROP(b);
    DROP(s);
    return hr;
}

void decoder_end(Decoder *d) {
    IMFTransform_ProcessMessage(d->mft, MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
    IMFTransform_ProcessMessage(d->mft, MFT_MESSAGE_COMMAND_DRAIN, 0);
}

HRESULT decoder_take(Decoder *d, IMFSample **out, int64_t *pts, int64_t *length) {
    for (int tries = 0; tries < 8; tries++) {
        MFT_OUTPUT_DATA_BUFFER b = {0};
        DWORD status = 0;
        HRESULT hr;
        if (!d->formatted && FAILED(hr = choose_output(d))) return hr == MF_E_TRANSFORM_TYPE_NOT_SET ? MF_E_TRANSFORM_NEED_MORE_INPUT : hr;
        if (!d->own_samples && FAILED(hr = new_sample(d->out_size ? d->out_size : 1 << 16, &b.pSample))) return hr;
        hr = IMFTransform_ProcessOutput(d->mft, 0, 1, &b, &status);
        DROP(b.pEvents);
        if (SUCCEEDED(hr) && b.pSample) {
            LONGLONG t = 0, l = 0;
            IMFSample_GetSampleTime(b.pSample, &t);
            IMFSample_GetSampleDuration(b.pSample, &l);
            *pts = t / 10;
            *length = l / 10;
            *out = b.pSample;
            return S_OK;
        }
        DROP(b.pSample);
        if (hr == MF_E_TRANSFORM_STREAM_CHANGE || (SUCCEEDED(hr) && (b.dwStatus & MFT_OUTPUT_DATA_BUFFER_FORMAT_CHANGE))) { d->formatted = FALSE; continue; }
        return FAILED(hr) ? hr : MF_E_TRANSFORM_NEED_MORE_INPUT;
    }
    return E_FAIL;
}

void decoder_flush(Decoder *d) {
    if (!d->mft) return;
    IMFTransform_ProcessMessage(d->mft, MFT_MESSAGE_COMMAND_FLUSH, 0);
    IMFTransform_ProcessMessage(d->mft, MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
}

void decoder_close(Decoder *d) {
    DROP(d->mft);
    memset(d, 0, sizeof *d);
}
