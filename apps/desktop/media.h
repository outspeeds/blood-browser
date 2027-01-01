// The decoder process of a page: see media.c. Messages go both ways over its pipes: 8 bytes of head, then `len` bytes.
// Everything is little-endian, times are in microseconds and `due` is the performance counter in nanoseconds.
#ifndef PAGEHOST_MEDIA_H
#define PAGEHOST_MEDIA_H
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define TAG(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)

typedef struct { uint32_t len; uint8_t kind, player; uint16_t extra; } Head;

enum { PLAYERS = 64, SLOTS = 4, LONGEST = 32 << 20 };

// From the page.
enum {
    M_OPEN = 1,  // Open, then the video's and the sound's setup bytes
    M_VIDEO,     // Sample and data, extra 1: a picture that needs no other
    M_AUDIO,     // Sample and data
    M_END,       // nothing follows, until the next M_SEEK
    M_SEEK,      // int64 time, extra: a number that comes back in M_STATE. Drops what was sent
    M_PLAY,
    M_PAUSE,
    M_GAIN,      // float, 0 to 1
    M_RATE,      // float, extra 1: keep the pitch
    M_CLOSE,
};
// From the window.
enum {
    M_DEVICE = 20,  // LUID of its graphics card, extra 1: send pixels instead of textures
    M_VIEW,         // uint32 width and height on screen in pixels, 0 while out of sight
    M_SHOWN,        // extra: the slot on screen
};
// To the page.
enum {
    M_CODECS = 40,  // uint32 each, what this PC can decode
    M_STATE,        // State, extra: the number of the last M_SEEK
    M_SIZE,         // uint32 width and height of the picture
    M_FAILED,       // extra 1: the picture, 2: the sound
};
// To the window.
enum {
    M_SLOTS = 60,  // Slots, extra: how many there are. Those from before are gone
    M_FRAME,       // Frame, extra: the slot, and with M_DEVICE's extra 1 the RGBA pixels
    M_HOLD,        // keep what is on screen, forget the frames announced
};

typedef struct { uint32_t video, width, height, video_setup, audio, rate, channels, bits, audio_setup; } Open;
typedef struct { int64_t pts; uint32_t length, zero; } Sample;
typedef struct { int64_t time, at; uint32_t flags, shown, dropped, queued; } State;
enum { S_PLAYING = 1, S_WAITING = 2, S_ENDED = 4, S_SEEKED = 8 };
typedef struct { uint32_t width, height, pid, serial; uint64_t handle[SLOTS]; } Slots;
typedef struct { int64_t due, pts; uint32_t serial, width, height, zero; } Frame;

int64_t media_now(void);  // nanoseconds
void media_rest(int microseconds);  // Sleep() can take 15 ms longer than asked
void media_send(uint32_t kind, uint32_t player, uint32_t extra, const void *a, size_t an, const void *b, size_t bn);

// Windows' functions, looked up once the decoder process starts: page processes must not load these libraries.
#include <mfapi.h>
#include <mftransform.h>
#include <mferror.h>
#include <d3d11.h>
#include <dxgi1_2.h>
typedef struct {
    HRESULT(WINAPI *CoInitializeEx)(void *, DWORD);
    HRESULT(WINAPI *CoCreateInstance)(REFCLSID, IUnknown *, DWORD, REFIID, void **);
    void(WINAPI *CoTaskMemFree)(void *);
    HRESULT(WINAPI *MFStartup)(ULONG, DWORD);
    HRESULT(WINAPI *MFTEnumEx)(GUID, UINT32, const MFT_REGISTER_TYPE_INFO *, const MFT_REGISTER_TYPE_INFO *, IMFActivate ***, UINT32 *);
    HRESULT(WINAPI *MFCreateSample)(IMFSample **);
    HRESULT(WINAPI *MFCreateMemoryBuffer)(DWORD, IMFMediaBuffer **);
    HRESULT(WINAPI *MFCreateMediaType)(IMFMediaType **);
    HRESULT(WINAPI *MFCreateDXGIDeviceManager)(UINT *, IMFDXGIDeviceManager **);
    HRESULT(WINAPI *D3D11CreateDevice)(IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL *, UINT, UINT, ID3D11Device **, D3D_FEATURE_LEVEL *, ID3D11DeviceContext **);
    HRESULT(WINAPI *CreateDXGIFactory1)(REFIID, void **);
} Api;
extern Api api;

#define DROP(p) do { if (p) { IUnknown_Release((IUnknown *)(p)); (p) = NULL; } } while (0)

// media_decode.c: one decoder of Media Foundation's.
typedef struct {
    IMFTransform *mft;
    DWORD out_size;
    BOOL own_samples, video, formatted;
    // What comes out. The picture's visible part starts at left, top.
    uint32_t width, height, left, top, stride, coded_height, channels, rate;
    GUID format;
    int matrix709, full_range;
} Decoder;
int decoder_known(uint32_t codec);
HRESULT decoder_open(Decoder *d, const Open *o, BOOL video, const uint8_t *setup, IMFDXGIDeviceManager *gpu);
HRESULT decoder_put(Decoder *d, const uint8_t *data, uint32_t len, int64_t pts, uint32_t length, BOOL key);
void decoder_end(Decoder *d);
// S_OK with a sample, or MF_E_TRANSFORM_NEED_MORE_INPUT.
HRESULT decoder_take(Decoder *d, IMFSample **out, int64_t *pts, int64_t *length);
void decoder_flush(Decoder *d);
void decoder_close(Decoder *d);

// media_sound.c: one stream to the speakers, and the clock of a player that has sound.
typedef struct Sound Sound;
Sound *sound_open(uint32_t rate, uint32_t channels, BOOL silent);
void sound_close(Sound *s);
// Takes as much as fits right now and returns how many frames that was. The first of them belongs to `time`.
uint32_t sound_write(Sound *s, const float *pcm, uint32_t frames, int64_t time, double rate);
void sound_run(Sound *s, BOOL on);
void sound_clear(Sound *s);
void sound_gain(Sound *s, float gain);
// The time being heard, and how much is written but not heard yet. False if the device is gone.
BOOL sound_time(Sound *s, int64_t *time, int64_t *left);

// media_screen.c: pictures in textures that the window can draw.
typedef struct { ID3D11Texture2D *texture; HANDLE handle; ID3D11VideoProcessorOutputView *out; } Slot;
typedef struct {
    Slot slot[SLOTS];
    uint32_t width, height, in_width, in_height, serial;
    ID3D11VideoProcessorEnumerator *list;
    ID3D11VideoProcessor *processor;
    ID3D11Query *done;
} Screen;
typedef struct { ID3D11Device *device; ID3D11DeviceContext *context; ID3D11VideoDevice *video; ID3D11VideoContext *video_context; IMFDXGIDeviceManager *manager; } Gpu;
BOOL gpu_open(Gpu *g, LUID card);
BOOL screen_fit(Screen *s, Gpu *g, const Decoder *d, uint32_t width, uint32_t height);
BOOL screen_draw(Screen *s, Gpu *g, const Decoder *d, IMFSample *sample, uint32_t slot);
void screen_close(Screen *s);
// The picture as RGBA, scaled to width x height by the processor.
uint8_t *picture_pixels(const Decoder *d, IMFSample *sample, Gpu *g, uint32_t width, uint32_t height);
#endif
