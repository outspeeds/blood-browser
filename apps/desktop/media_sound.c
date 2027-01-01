// Sound through WASAPI's shared mode. The speakers' own position is the clock pictures follow.
#include "media.h"
#include <audioclient.h>
#include <mmdeviceapi.h>

#ifndef AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
#define AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM 0x80000000
#endif
#ifndef AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
#define AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY 0x08000000
#endif
static const CLSID ENUMERATOR = {0xbcde0395, 0xe52f, 0x467c, {0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e}};
static const IID I_ENUMERATOR = {0xa95664d2, 0x9614, 0x4f35, {0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6}};
static const IID I_CLIENT = {0x1cb9ad4c, 0xdbfa, 0x4c32, {0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2}};
static const IID I_RENDER = {0xf294acfc, 0x3146, 0x4483, {0xa7, 0xbf, 0xad, 0xdc, 0xa7, 0xc2, 0x60, 0xe2}};
static const IID I_CLOCK = {0xcd63314f, 0x3fba, 0x4a1b, {0x81, 0x2c, 0xef, 0x96, 0x35, 0x87, 0x28, 0xe7}};
static const IID I_VOLUME = {0x93014887, 0x242d, 0x4068, {0x8a, 0x15, 0xcf, 0x5e, 0x93, 0xb9, 0x0f, 0xe3}};

// From frame `at` of the stream on, `time` passes at `rate`.
typedef struct { uint64_t at; int64_t time; double rate; } Mark;
enum { MARKS = 64, LENGTH_MS = 200 };

struct Sound {
    IAudioClient *client;
    IAudioRenderClient *render;
    IAudioClock *clock;
    IAudioStreamVolume *volume;
    uint32_t rate, channels, room;
    uint64_t written, ticks;
    Mark mark[MARKS];
    int marks;
    BOOL running, silent;
};

Sound *sound_open(uint32_t rate, uint32_t channels, BOOL silent) {
    IMMDeviceEnumerator *all = NULL;
    IMMDevice *device = NULL;
    Sound *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->rate = rate;
    s->channels = channels;
    s->silent = silent;
    WAVEFORMATEX f = {3, (WORD)channels, rate, rate * channels * 4, (WORD)(channels * 4), 32, 0};
    HRESULT hr = api.CoCreateInstance(&ENUMERATOR, NULL, CLSCTX_INPROC_SERVER, &I_ENUMERATOR, (void **)&all);
    if (SUCCEEDED(hr)) hr = IMMDeviceEnumerator_GetDefaultAudioEndpoint(all, eRender, eMultimedia, &device);
    if (SUCCEEDED(hr)) hr = IMMDevice_Activate(device, &I_CLIENT, CLSCTX_INPROC_SERVER, NULL, (void **)&s->client);
    if (SUCCEEDED(hr)) hr = IAudioClient_Initialize(s->client, AUDCLNT_SHAREMODE_SHARED,
        AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY | AUDCLNT_STREAMFLAGS_NOPERSIST, LENGTH_MS * 10000, 0, &f, NULL);
    if (SUCCEEDED(hr)) hr = IAudioClient_GetBufferSize(s->client, &s->room);
    if (SUCCEEDED(hr)) hr = IAudioClient_GetService(s->client, &I_RENDER, (void **)&s->render);
    if (SUCCEEDED(hr)) hr = IAudioClient_GetService(s->client, &I_CLOCK, (void **)&s->clock);
    if (SUCCEEDED(hr)) hr = IAudioClock_GetFrequency(s->clock, &s->ticks);
    if (SUCCEEDED(hr)) hr = IAudioClient_GetService(s->client, &I_VOLUME, (void **)&s->volume);
    DROP(device);
    DROP(all);
    if (FAILED(hr) || !s->ticks) { sound_close(s); return NULL; }
    sound_gain(s, 1);
    return s;
}

void sound_close(Sound *s) {
    if (!s) return;
    if (s->client) IAudioClient_Stop(s->client);
    DROP(s->volume);
    DROP(s->clock);
    DROP(s->render);
    DROP(s->client);
    free(s);
}

uint32_t sound_write(Sound *s, const float *pcm, uint32_t frames, int64_t time, double rate) {
    UINT32 waiting;
    BYTE *to;
    if (FAILED(IAudioClient_GetCurrentPadding(s->client, &waiting))) return 0;
    if (frames > s->room - waiting) frames = s->room - waiting;
    if (!frames || FAILED(IAudioRenderClient_GetBuffer(s->render, frames, &to))) return 0;
    memcpy(to, pcm, (size_t)frames * s->channels * 4);
    IAudioRenderClient_ReleaseBuffer(s->render, frames, s->silent ? AUDCLNT_BUFFERFLAGS_SILENT : 0);
    // A new mark only where time doesn't go on as before.
    Mark *m = s->marks ? &s->mark[s->marks - 1] : NULL;
    int64_t expected = m ? m->time + (int64_t)((double)(s->written - m->at) * 1e6 * m->rate / s->rate) : 0;
    if (!m || m->rate != rate || llabs(expected - time) > 2000) {
        if (s->marks == MARKS) memmove(s->mark, s->mark + 1, sizeof(Mark) * --s->marks);
        s->mark[s->marks++] = (Mark){s->written, time, rate};
    }
    s->written += frames;
    return frames;
}

void sound_run(Sound *s, BOOL on) {
    if (on == s->running) return;
    s->running = on;
    if (on) IAudioClient_Start(s->client); else IAudioClient_Stop(s->client);
}

void sound_clear(Sound *s) {
    sound_run(s, FALSE);
    IAudioClient_Reset(s->client);
    s->written = 0;
    s->marks = 0;
}

// Takes effect at once, also for what is already on its way to the speakers.
void sound_gain(Sound *s, float gain) {
    float all[32];
    if (s->silent || !(gain >= 0)) gain = 0;
    if (gain > 1) gain = 1;
    for (uint32_t i = 0; i < 32; i++) all[i] = gain;
    IAudioStreamVolume_SetAllVolumes(s->volume, s->channels < 32 ? s->channels : 32, all);
}

BOOL sound_time(Sound *s, int64_t *time, int64_t *left) {
    UINT64 ticks;
    if (FAILED(IAudioClock_GetPosition(s->clock, &ticks, NULL))) return FALSE;
    uint64_t heard = (uint64_t)((double)ticks * s->rate / (double)s->ticks);
    if (heard > s->written) heard = s->written;
    *left = (int64_t)((double)(s->written - heard) * 1e6 / s->rate);
    *time = 0;
    for (int i = s->marks - 1; i >= 0; i--) {
        Mark *m = &s->mark[i];
        if (m->at > heard && i) continue;
        *time = m->time + (heard > m->at ? (int64_t)((double)(heard - m->at) * 1e6 * m->rate / s->rate) : 0);
        if (i) { memmove(s->mark, m, sizeof(Mark) * (size_t)(s->marks - i)); s->marks -= i; }
        break;
    }
    return TRUE;
}
