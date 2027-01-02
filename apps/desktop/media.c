// The decoder process of a page: `pagehost media`. The page has already taken the file apart, in Blood. This process
// gets single compressed pictures and sounds, decodes them with what Windows has, plays the sound, and tells the window
// which picture to show when. It knows no addresses, opens no files and needs no network.
//
// One thread reads messages, one does everything else. Without something to play it waits and uses no processor time.
#include "media.h"

Api api;

enum {
    PICTURES = 3,             // decoded ahead, besides those in slots
    PCM_AHEAD_US = 300000,    // sound decoded ahead
    PCM_START_US = 100000,    // sound needed before playing starts
    TELL_US = 250000,         // how often the page hears the time
    LATE_US = 20000,
};

typedef struct Packet { struct Packet *next; Head h; uint8_t data[]; } Packet;
typedef struct { Packet *first, *last; } Queue;
typedef struct { IMFSample *sample; int64_t pts, length; } Picture;
typedef struct { enum { FREE, READY, SHOWN } state; int64_t pts, length; uint64_t order; } Place;

typedef struct {
    BOOL open;
    uint8_t number;
    Open o;
    uint8_t *setup;
    Decoder video, audio;
    BOOL has_video, has_audio;
    Queue pictures_in, sounds_in;
    BOOL end, video_draining, video_over, audio_draining, audio_over;
    // The picture.
    Picture ahead[PICTURES], current;
    int ahead_count;
    Screen screen;
    Place place[SLOTS];
    uint64_t order;
    uint32_t view_width, view_height, told_width, told_height;
    BOOL hidden, gap;
    // The sound, as at most two channels of floats.
    float *pcm;
    size_t pcm_at, pcm_count, pcm_room;
    int64_t pcm_time;
    uint32_t channels, rate;
    double read, previous;  // the stretcher's places in pcm, from pcm_at
    BOOL stretching;
    Sound *sound;
    BOOL silent_clock;      // there is no device to play on
    float gain;
    double speed;
    BOOL keep_pitch;
    // The clock. On sound it is the speakers' position, otherwise `time` at `at` and the speed.
    BOOL play, running, on_sound, ended, seeked;
    int64_t time, at, target, told;
    uint32_t serial, told_flags, shown, dropped;
} Player;

static Player *players[PLAYERS];
static Gpu gpu;
static BOOL have_gpu, pixels, silent, gone;
static HANDLE in, out, wake, timer;
static CRITICAL_SECTION lock;
static Queue inbox;

int64_t media_now(void) {
    static LARGE_INTEGER f;
    LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return c.QuadPart / f.QuadPart * 1000000000 + c.QuadPart % f.QuadPart * 1000000000 / f.QuadPart;
}

void media_rest(int microseconds) {
    LARGE_INTEGER due;
    due.QuadPart = -(LONGLONG)microseconds * 10;
    SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE);
    WaitForSingleObject(timer, INFINITE);
}

static void write_all(const void *data, size_t n) {
    const char *at = data;
    while (n && !gone) {
        DWORD done;
        if (!WriteFile(out, at, n > 1 << 20 ? 1 << 20 : (DWORD)n, &done, NULL) || !done) gone = TRUE;
        at += done;
        n -= done;
    }
}

void media_send(uint32_t kind, uint32_t player, uint32_t extra, const void *a, size_t an, const void *b, size_t bn) {
    uint8_t first[256];
    Head h = {(uint32_t)(an + bn), (uint8_t)kind, (uint8_t)player, (uint16_t)extra};
    memcpy(first, &h, sizeof h);
    memcpy(first + sizeof h, a, an);  // never more than a State or Slots
    write_all(first, sizeof h + an);
    if (bn) write_all(b, bn);
}

// ---- Messages in ----

static void put(Queue *q, Packet *p) {
    p->next = NULL;
    if (q->last) q->last->next = p; else q->first = p;
    q->last = p;
}
static Packet *pop(Queue *q) {
    Packet *p = q->first;
    if (p && !(q->first = p->next)) q->last = NULL;
    return p;
}
static void empty(Queue *q) { for (Packet *p; (p = pop(q)) != NULL;) free(p); }

static BOOL read_all(void *to, size_t n) {
    char *at = to;
    while (n) {
        DWORD got;
        if (!ReadFile(in, at, n > 1 << 20 ? 1 << 20 : (DWORD)n, &got, NULL) || !got) return FALSE;
        at += got;
        n -= got;
    }
    return TRUE;
}

static DWORD WINAPI reader(void *unused) {
    (void)unused;
    for (;;) {
        Head h;
        Packet *p;
        if (!read_all(&h, sizeof h) || h.len > LONGEST || !(p = malloc(sizeof *p + h.len))) break;
        p->h = h;
        if (!read_all(p->data, h.len)) { free(p); break; }
        EnterCriticalSection(&lock);
        put(&inbox, p);
        LeaveCriticalSection(&lock);
        SetEvent(wake);
    }
    gone = TRUE;
    SetEvent(wake);
    return 0;
}

// ---- The clock ----

static int64_t time_now(Player *p) {
    int64_t t, left;
    if (p->on_sound && p->sound && sound_time(p->sound, &t, &left)) return t;
    return p->running ? p->time + (int64_t)((double)(media_now() - p->at) / 1000 * p->speed) : p->time;
}

static void tell(Player *p, BOOL always) {
    uint32_t flags = (p->running ? S_PLAYING : 0) | (p->play && !p->running && !p->ended ? S_WAITING : 0) | (p->ended ? S_ENDED : 0) | (p->seeked ? S_SEEKED : 0);
    int64_t now = media_now();
    if (!always && flags == p->told_flags && (!p->running || now - p->told < (int64_t)TELL_US * 1000)) return;
    uint32_t queued = 0;
    for (Packet *k = p->pictures_in.first; k; k = k->next) queued += k->h.len;
    State s = {time_now(p), now, flags, p->shown, p->dropped, queued};
    p->told = now;
    p->told_flags = flags;
    media_send(M_STATE, p->number, p->serial, &s, sizeof s, NULL, 0);
}

// Stands still, as for a pause or when data is missing.
static void halt(Player *p) {
    if (!p->running) return;
    p->time = time_now(p);
    p->running = FALSE;
    if (p->sound) sound_run(p->sound, FALSE);
    if (p->has_video) media_send(M_HOLD, p->number, 0, NULL, 0, NULL, 0);
}

// ---- Pictures ----

static void drop_picture(Picture *k) { DROP(k->sample); }
static void forget_pictures(Player *p) {
    while (p->ahead_count) drop_picture(&p->ahead[--p->ahead_count]);
    for (int i = 0; i < SLOTS; i++) if (p->place[i].state == READY) p->place[i].state = FREE;
}

static int free_place(Player *p) {
    int used = 0, found = -1;
    for (int i = 0; i < SLOTS; i++) { if (p->place[i].state == FREE) found = i; else used++; }
    return pixels && used > 1 ? -1 : found;  // whole pictures in the pipe: only the next one
}

static void announce(Player *p, int i, const uint8_t *data) {
    Place *at = &p->place[i];
    int64_t now = media_now();
    Frame f = {p->running ? now + (int64_t)((double)(at->pts - time_now(p)) * 1000 / p->speed) : now, at->pts, p->screen.serial, p->screen.width, p->screen.height, 0};
    media_send(M_FRAME, p->number, (uint32_t)i, &f, sizeof f, data, data ? (size_t)p->screen.width * p->screen.height * 4 : 0);
}

static void announce_ready(Player *p) {
    uint64_t from = 0;
    if (pixels) return;  // they went out with their pixels
    for (;;) {
        int next = -1;
        for (int i = 0; i < SLOTS; i++)
            if (p->place[i].state == READY && p->place[i].order >= from && (next < 0 || p->place[i].order < p->place[next].order)) next = i;
        if (next < 0) return;
        announce(p, next, NULL);
        from = p->place[next].order + 1;
    }
}

// Puts a decoded picture where the window can draw it.
static BOOL show(Player *p, Picture *k, int i) {
    Decoder *d = &p->video;
    uint32_t w = d->width, h = d->height;
    if (!w || !h) return FALSE;
    if (w != p->told_width || h != p->told_height) {
        uint32_t size[2] = {p->told_width = w, p->told_height = h};
        media_send(M_SIZE, p->number, 0, size, sizeof size, NULL, 0);
    }
    // Never larger than the screen needs.
    if (p->view_width && p->view_width < w) w = p->view_width;
    if (p->view_height && p->view_height < h) h = p->view_height;
    uint8_t *data = NULL;
    if (!pixels) {
        uint32_t before = p->screen.serial;
        if (!screen_fit(&p->screen, &gpu, d, w, h) || !screen_draw(&p->screen, &gpu, d, k->sample, (uint32_t)i)) { pixels = TRUE; }
        else if (p->screen.serial != before) {
            Slots s = {w, h, GetCurrentProcessId(), p->screen.serial, {0}};
            for (int n = 0; n < SLOTS; n++) { s.handle[n] = (uint64_t)(uintptr_t)p->screen.slot[n].handle; if (n != i) p->place[n].state = FREE; }
            media_send(M_SLOTS, p->number, SLOTS, &s, sizeof s, NULL, 0);
        }
    }
    if (pixels) {
        p->screen.width = w;
        p->screen.height = h;
        if (!(data = picture_pixels(d, k->sample, &gpu, w, h))) return FALSE;
    }
    p->place[i] = (Place){READY, k->pts, k->length, ++p->order};
    announce(p, i, data);
    free(data);
    return TRUE;
}

static BOOL is_key(const Packet *k) { return (k->h.extra & 1) != 0; }
static int64_t pts_of(const Packet *k) { int64_t t; memcpy(&t, k->data, sizeof t); return t; }

// While nobody can see the picture, only what is needed to come back is kept.
static void trim_hidden(Player *p, int64_t now) {
    Packet *key = NULL;
    for (Packet *k = p->pictures_in.first; k; k = k->next) if (is_key(k) && pts_of(k) <= now) key = k;
    while (key && p->pictures_in.first != key) { free(pop(&p->pictures_in)); p->gap = TRUE; }
}

static void video_failed(Player *p) {
    media_send(M_FAILED, p->number, 1, NULL, 0, NULL, 0);
    forget_pictures(p);
    decoder_close(&p->video);
    empty(&p->pictures_in);
    p->has_video = FALSE;
}

// Decodes until PICTURES are ahead. Those before the target are only decoded, never shown.
static void decode_pictures(Player *p) {
    while (p->has_video && !p->video_over && p->ahead_count < PICTURES) {
        Picture k = {0};
        HRESULT hr = decoder_take(&p->video, &k.sample, &k.pts, &k.length);
        if (SUCCEEDED(hr)) {
            if (k.length <= 0 || k.length > 10000000) k.length = 33333;
            if (k.pts + k.length <= p->target) {
                // The last picture before the target stays if nothing comes after it.
                drop_picture(&p->current);
                p->current = k;
                continue;
            }
            p->ahead[p->ahead_count++] = k;
            continue;
        }
        if (hr != MF_E_TRANSFORM_NEED_MORE_INPUT) { video_failed(p); return; }
        Packet *next = p->pictures_in.first;
        if (next) {
            Sample s;
            memcpy(&s, next->data, sizeof s);
            hr = decoder_put(&p->video, next->data + sizeof s, next->h.len - (uint32_t)sizeof s, s.pts, s.length, is_key(next));
            if (hr == MF_E_NOTACCEPTING) { video_failed(p); return; }
            // A damaged picture is skipped, as long as others work.
            free(pop(&p->pictures_in));
        } else if (p->end && !p->video_draining) {
            decoder_end(&p->video);
            p->video_draining = TRUE;
        } else {
            if (p->video_draining) {
                p->video_over = TRUE;
                // Everything was before the target: show the very last one.
                if (!p->seeked && !p->ahead_count && p->current.sample) { p->ahead[p->ahead_count++] = p->current; p->current.sample = NULL; }
            }
            return;
        }
    }
}

static BOOL any_ready(Player *p) { for (int i = 0; i < SLOTS; i++) if (p->place[i].state == READY) return TRUE; return FALSE; }

static void turn_pictures(Player *p) {
    if (!p->has_video) return;
    int64_t now = time_now(p);
    if (p->hidden) { if (p->running) trim_hidden(p, now); return; }
    if (p->gap) { decoder_flush(&p->video); forget_pictures(p); p->gap = FALSE; p->target = now; }
    for (;;) {
        decode_pictures(p);
        // Too late for these, if something newer is there.
        while (p->running && p->ahead_count > 1 && p->ahead[0].pts + p->ahead[0].length < now - LATE_US) {
            drop_picture(&p->ahead[0]);
            memmove(p->ahead, p->ahead + 1, sizeof(Picture) * (size_t)--p->ahead_count);
            p->dropped++;
        }
        int i = free_place(p);
        if (!p->ahead_count || i < 0) return;
        // A page that isn't playing needs one picture, not four.
        if (!p->play && p->seeked && any_ready(p)) return;
        Picture k = p->ahead[0];
        memmove(p->ahead, p->ahead + 1, sizeof(Picture) * (size_t)--p->ahead_count);
        if (!show(p, &k, i)) { drop_picture(&k); video_failed(p); return; }
        drop_picture(&p->current);
        p->current = k;
        p->seeked = TRUE;
        now = time_now(p);
    }
}

// ---- Sound ----

static BOOL pcm_reserve(Player *p, size_t frames) {
    if (p->pcm_at && (p->pcm_at > p->pcm_count || p->pcm_at + p->pcm_count + frames > p->pcm_room)) {
        memmove(p->pcm, p->pcm + p->pcm_at * p->channels, p->pcm_count * p->channels * sizeof(float));
        p->pcm_at = 0;
    }
    if (p->pcm_at + p->pcm_count + frames <= p->pcm_room) return TRUE;
    size_t room = (p->pcm_at + p->pcm_count + frames) * 3 / 2;
    float *more = realloc(p->pcm, room * p->channels * sizeof(float));
    if (!more) return FALSE;
    p->pcm = more;
    p->pcm_room = room;
    return TRUE;
}

static void pcm_skip(Player *p, size_t frames) {
    if (frames > p->pcm_count) frames = p->pcm_count;
    p->pcm_at += frames;
    p->pcm_count -= frames;
    p->pcm_time += (int64_t)(frames * 1000000 / p->rate);
    p->read -= (double)frames;
    p->previous -= (double)frames;
}

// Plain sound that sample_at reads, and no other: it takes as many bytes for each as these numbers say.
static BOOL known_bits(uint32_t bits) { return bits == 8 || bits == 16 || bits == 24 || bits == 32; }

static float sample_at(const uint8_t *from, uint32_t bits, size_t i) {
    switch (bits) {
        case 8: return (float)(from[i] - 128) / 128.0f;
        case 24: { int32_t v = (int32_t)((uint32_t)from[i * 3] << 8 | (uint32_t)from[i * 3 + 1] << 16 | (uint32_t)from[i * 3 + 2] << 24); return (float)v / 2147483648.0f; }
        case 32: { int32_t v; memcpy(&v, from + i * 4, 4); return (float)v / 2147483648.0f; }
        case 132: { float v; memcpy(&v, from + i * 4, 4); return v; }
        default: { int16_t v; memcpy(&v, from + i * 2, 2); return (float)v / 32768.0f; }
    }
}

// Adds decoded sound that starts at `pts`. More than two channels become two.
static void pcm_add(Player *p, const uint8_t *from, size_t frames, uint32_t bits, uint32_t channels, uint32_t rate, int64_t pts) {
    uint32_t to = channels > 2 ? 2 : channels;
    // A slower one has no whole frame in the stretcher's pieces of 10 ms, which would then never end.
    if (!channels || rate < 1000 || rate > 768000) return;
    if (p->channels != to || p->rate != rate) {
        sound_close(p->sound);
        p->sound = NULL;
        p->on_sound = FALSE;
        p->channels = to;
        p->rate = rate;
        p->pcm_at = p->pcm_count = p->pcm_room = 0;
        free(p->pcm);
        p->pcm = NULL;
    }
    // The start of the file's first frame, or what lies before the place jumped to, isn't heard.
    size_t skip = 0;
    if (!p->pcm_count && pts < p->target) skip = (size_t)((p->target - pts) * rate / 1000000);
    if (skip >= frames) return;
    pts += (int64_t)(skip * 1000000 / rate);
    if (!p->pcm_count) { p->pcm_time = pts; p->read = p->previous = 0; p->stretching = FALSE; }
    int64_t gap = pts - (p->pcm_time + (int64_t)(p->pcm_count * 1000000 / rate));
    size_t quiet = gap > 30000 && gap < 2000000 ? (size_t)(gap * rate / 1000000) : 0;
    if (!pcm_reserve(p, frames - skip + quiet)) return;
    float *at = p->pcm + (p->pcm_at + p->pcm_count) * to;
    memset(at, 0, quiet * to * sizeof(float));
    at += quiet * to;
    for (size_t f = skip; f < frames; f++) {
        for (uint32_t c = 0; c < to; c++) {
            float v = sample_at(from, bits, f * channels + c);
            if (channels > 2) {
                // Front, centre, (low,) then the sides.
                v += 0.7f * sample_at(from, bits, f * channels + 2);
                if (channels >= 4) v += 0.5f * sample_at(from, bits, f * channels + channels - 2 + c);
                v *= 0.6f;
            }
            *at++ = v;
        }
    }
    p->pcm_count += frames - skip + quiet;
}

static void sound_failed(Player *p) {
    media_send(M_FAILED, p->number, 2, NULL, 0, NULL, 0);
    decoder_close(&p->audio);
    empty(&p->sounds_in);
    p->has_audio = FALSE;
}

static int64_t pcm_length(Player *p) { return p->rate ? (int64_t)(p->pcm_count * 1000000 / p->rate) : 0; }

static void decode_sounds(Player *p) {
    BOOL plain = !p->audio.mft;
    // Otherwise the picture would wait for a sound that never comes.
    if (!plain && p->has_audio && p->audio.formatted && (!p->audio.channels || p->audio.rate < 1000 || p->audio.rate > 768000)) { sound_failed(p); return; }
    while (p->has_audio && !p->audio_over && pcm_length(p) < (int64_t)(PCM_AHEAD_US * (p->speed > 1 ? p->speed : 1))) {
        if (!plain) {
            IMFSample *s;
            IMFMediaBuffer *b = NULL;
            int64_t pts, length;
            BYTE *from;
            DWORD len;
            HRESULT hr = decoder_take(&p->audio, &s, &pts, &length);
            if (SUCCEEDED(hr)) {
                if (SUCCEEDED(IMFSample_ConvertToContiguousBuffer(s, &b)) && SUCCEEDED(IMFMediaBuffer_Lock(b, &from, NULL, &len))) {
                    BOOL f = p->audio.format.Data1 == 3;
                    // This sample may have brought new numbers, which the next turn refuses.
                    if (p->audio.channels) pcm_add(p, from, len / (p->audio.channels * (f ? 4 : 2)), f ? 132 : 16, p->audio.channels, p->audio.rate, pts);
                    IMFMediaBuffer_Unlock(b);
                }
                DROP(b);
                DROP(s);
                continue;
            }
            if (hr != MF_E_TRANSFORM_NEED_MORE_INPUT) { sound_failed(p); return; }
        }
        Packet *next = pop(&p->sounds_in);
        if (next) {
            Sample s;
            memcpy(&s, next->data, sizeof s);
            uint32_t len = next->h.len - (uint32_t)sizeof s, wide = p->o.channels * ((p->o.bits & 127) / 8);
            if (plain) { if (wide) pcm_add(p, next->data + sizeof s, len / wide, p->o.bits, p->o.channels, p->o.rate, s.pts); }
            else decoder_put(&p->audio, next->data + sizeof s, len, s.pts, s.length, TRUE);
            free(next);
        } else if (p->end && !p->audio_draining && !plain) {
            decoder_end(&p->audio);
            p->audio_draining = TRUE;
        } else {
            if (p->end) p->audio_over = TRUE;
            return;
        }
    }
}

// Plays faster or slower without changing the pitch: pieces of 10 ms, each from the place near where it should come
// from that goes on best from the piece before, faded into each other.
static size_t stretch(Player *p, float *to, size_t room) {
    int hop = (int)(p->rate / 100), reach = (int)(p->rate / 125);
    uint32_t c = p->channels;
    const float *from = p->pcm + p->pcm_at * c;
    size_t made = 0;
    if (!p->stretching) { p->read = 0; p->previous = -hop; p->stretching = TRUE; }
    while (made + (size_t)hop <= room) {
        int want = (int)p->read, on = (int)p->previous + hop, best = want;
        if (want + reach + 2 * hop > (int)p->pcm_count || on + hop > (int)p->pcm_count) break;
        float top = -1e30f;
        for (int k = want - reach < 0 ? 0 : want - reach; k <= want + reach; k += 2) {
            float like = 0, loud = 1e-6f;
            for (int i = 0; i < hop; i += 4) { float a = from[(size_t)(on + i) * c], b = from[(size_t)(k + i) * c]; like += a * b; loud += b * b; }
            like = like > 0 ? like * like / loud : -like * like / loud;
            if (like > top) { top = like; best = k; }
        }
        for (int i = 0; i < hop; i++) {
            float in_part = (float)i / (float)hop;
            for (uint32_t x = 0; x < c; x++) *to++ = from[(size_t)(on + i) * c + x] * (1 - in_part) + from[(size_t)(best + i) * c + x] * in_part;
        }
        made += (size_t)hop;
        p->previous = best;
        p->read += hop * p->speed;
    }
    return made;
}

static size_t resample(Player *p, float *to, size_t room) {
    uint32_t c = p->channels;
    const float *from = p->pcm + p->pcm_at * c;
    size_t made = 0;
    if (p->read < 0) p->read = 0;
    for (; made < room && p->read + 1 < (double)p->pcm_count; made++, p->read += p->speed) {
        size_t i = (size_t)p->read;
        float part = (float)(p->read - (double)i);
        for (uint32_t x = 0; x < c; x++) *to++ = from[i * c + x] * (1 - part) + from[(i + 1) * c + x] * part;
    }
    return made;
}

// Opening the speakers can take a while, so it is done before the clock starts.
static void find_speakers(Player *p) {
    if (!p->pcm_count || p->sound || p->silent_clock) return;
    if ((p->sound = sound_open(p->rate, p->channels, silent)) != NULL) sound_gain(p->sound, p->gain);
    else p->silent_clock = TRUE;
}

// Hands decoded sound to the speakers, as much as they take.
static void feed_speakers(Player *p) {
    find_speakers(p);
    if (!p->sound) return;
    while (p->pcm_count) {
        if (p->speed == 1) {
            p->stretching = FALSE;
            p->read = 0;
            uint32_t n = sound_write(p->sound, p->pcm + p->pcm_at * p->channels, (uint32_t)p->pcm_count, p->pcm_time, 1);
            if (!n) return;
            p->on_sound = TRUE;
            pcm_skip(p, n);
            continue;
        }
        float piece[4800];
        int64_t time, left;
        // Changes of speed should be heard soon, so only 80 ms go ahead.
        if (p->on_sound && sound_time(p->sound, &time, &left) && left > 80000) return;
        size_t room = sizeof piece / sizeof *piece / p->channels, made;
        if (room > p->rate / 25) room = p->rate / 25;
        int64_t from = p->pcm_time + (int64_t)((p->stretching || !p->keep_pitch ? p->read : 0) * 1e6 / p->rate);
        made = p->keep_pitch ? stretch(p, piece, room) : resample(p, piece, room);
        if (!made) { if (p->audio_over) pcm_skip(p, p->pcm_count); return; }
        sound_write(p->sound, piece, (uint32_t)made, from, p->speed);
        p->on_sound = TRUE;
        double keep = p->stretching ? (p->read < p->previous ? p->read : p->previous) - p->rate / 100.0 : p->read;
        if (keep > 1) pcm_skip(p, (size_t)keep);
    }
}

static void turn_sounds(Player *p) {
    if (!p->has_audio) return;
    decode_sounds(p);
    if (!p->has_video && !p->seeked && (p->pcm_count || p->audio_over)) p->seeked = TRUE;
    if (p->play) find_speakers(p);
    if (!p->running) return;
    feed_speakers(p);
    decode_sounds(p);
    // Without speakers the sound is thrown away in step with the clock.
    if (p->silent_clock) {
        int64_t gap = time_now(p) - p->pcm_time;
        if (gap > 0) pcm_skip(p, (size_t)(gap * p->rate / 1000000));
    }
}

// ---- Playing ----

static BOOL can_start(Player *p) {
    if (p->has_audio && !p->audio_over && pcm_length(p) < PCM_START_US) return FALSE;
    if (!p->has_video || p->hidden || p->video_over) return TRUE;
    return p->seeked && p->ahead_count > 0;
}

static void start(Player *p) {
    p->running = TRUE;
    p->at = media_now();
    // Pictures may start before the sound does, as after a jump to a place without sound.
    if (p->has_audio && p->pcm_count && !p->on_sound && p->pcm_time < p->time + 200000) {
        p->time = p->pcm_time;
        feed_speakers(p);
    }
    if (p->sound && p->on_sound) sound_run(p->sound, TRUE);
    announce_ready(p);
}

static BOOL starved(Player *p, int64_t now) {
    int64_t t, left = 0;
    if (p->has_audio && !p->audio_over && !p->sounds_in.first && !p->pcm_count) {
        if (!p->on_sound || (sound_time(p->sound, &t, &left) && left < 5000)) return TRUE;
    }
    if (!p->has_video || p->hidden || p->video_over || p->pictures_in.first || p->ahead_count || any_ready(p)) return FALSE;
    return now > p->current.pts + p->current.length + 50000;
}

static BOOL is_over(Player *p, int64_t now) {
    int64_t t, left = 0;
    if (!p->end) return FALSE;
    if (p->has_audio) {
        if (!p->audio_over || p->pcm_count) return FALSE;
        if (p->on_sound && sound_time(p->sound, &t, &left) && left > 2000) return FALSE;
        if (p->on_sound) {
            // The pictures may go on for longer, on the other clock.
            p->time = now;
            p->at = media_now();
            p->on_sound = FALSE;
            sound_clear(p->sound);
        }
    }
    if (!p->has_video) return TRUE;
    if (p->hidden) return !p->pictures_in.last || now > pts_of(p->pictures_in.last);
    return p->video_over && !p->ahead_count && now >= p->current.pts + p->current.length;
}

// Does what is due and returns how many microseconds until there is more to do, or -1.
static int64_t turn(Player *p) {
    turn_sounds(p);
    turn_pictures(p);
    if (p->play && !p->running && !p->ended && can_start(p)) start(p);
    int64_t wait = -1;
    if (p->running) {
        int64_t now = time_now(p);
        if (is_over(p, now)) {
            halt(p);
            p->time = now;
            p->play = FALSE;
            p->ended = TRUE;
        } else if (starved(p, now)) {
            halt(p);
        } else {
            // Sound is topped up several times per buffer, pictures when one has left a slot.
            wait = p->on_sound ? 60000 : TELL_US;
            if (p->has_video && !p->hidden && (p->video_over || p->ahead_count == 0)) wait = 15000;
            if (p->speed != 1 && wait > 20000) wait = 20000;
        }
    }
    tell(p, FALSE);
    return wait;
}

// ---- Messages ----

static void seek(Player *p, int64_t to, uint32_t serial) {
    halt(p);
    empty(&p->pictures_in);
    empty(&p->sounds_in);
    forget_pictures(p);
    drop_picture(&p->current);
    decoder_flush(&p->video);
    decoder_flush(&p->audio);
    if (p->sound) sound_clear(p->sound);
    p->on_sound = p->end = p->video_draining = p->video_over = p->audio_draining = p->audio_over = p->ended = p->seeked = p->gap = p->stretching = FALSE;
    p->pcm_at = p->pcm_count = 0;
    p->read = p->previous = 0;
    p->time = p->target = to;
    p->serial = serial;
    p->told_flags = ~0u;
}

static void close_player(int i) {
    Player *p = players[i];
    if (!p) return;
    seek(p, 0, 0);
    decoder_close(&p->video);
    decoder_close(&p->audio);
    sound_close(p->sound);
    screen_close(&p->screen);
    free(p->pcm);
    free(p->setup);
    free(p);
    players[i] = NULL;
}

static void open_player(int i, const Packet *k) {
    close_player(i);
    Player *p = calloc(1, sizeof *p);
    if (!p || k->h.len < sizeof(Open)) { free(p); return; }
    memcpy(&p->o, k->data, sizeof(Open));
    uint64_t setup = (uint64_t)p->o.video_setup + p->o.audio_setup;
    if (setup != k->h.len - sizeof(Open) || p->o.width > 16384 || p->o.height > 16384 || p->o.channels > 32 || p->o.rate > 768000) { free(p); return; }
    const uint8_t *video_setup = k->data + sizeof(Open), *audio_setup = video_setup + p->o.video_setup;
    p->number = (uint8_t)i;
    p->gain = 1;
    p->speed = 1;
    p->keep_pitch = TRUE;
    players[i] = p;
    if (p->o.video) {
        p->has_video = SUCCEEDED(decoder_open(&p->video, &p->o, TRUE, video_setup, have_gpu && !pixels ? gpu.manager : NULL));
        if (!p->has_video) media_send(M_FAILED, i, 1, NULL, 0, NULL, 0);
    }
    if (p->o.audio) {
        BOOL plain = p->o.audio == TAG('p', 'c', 'm', ' ');
        p->has_audio = plain ? p->o.channels && p->o.rate >= 1000 && known_bits(p->o.bits) : SUCCEEDED(decoder_open(&p->audio, &p->o, FALSE, audio_setup, NULL));
        if (!p->has_audio) media_send(M_FAILED, i, 2, NULL, 0, NULL, 0);
    }
}

static void window_says(const Packet *k) {
    uint32_t v[2] = {0};
    memcpy(v, k->data, k->h.len < sizeof v ? k->h.len : sizeof v);
    if (k->h.kind == M_DEVICE) {
        LUID card = {v[0], (LONG)v[1]};
        pixels = k->h.extra & 1;
        have_gpu = gpu_open(&gpu, card);
        if (!have_gpu) pixels = TRUE;
        return;
    }
    Player *p = k->h.player < PLAYERS ? players[k->h.player] : NULL;
    if (!p) return;
    if (k->h.kind == M_VIEW) {
        BOOL hidden = !v[0] || !v[1];
        BOOL grown = !hidden && (p->view_width != v[0] || p->view_height != v[1]);
        if (!hidden) { p->view_width = v[0]; p->view_height = v[1]; }
        p->hidden = hidden;
        // One that stands still is drawn again in its new size.
        if (grown && !p->running && p->seeked && p->current.sample) {
            int i = free_place(p);
            if (i < 0) for (int n = 0; n < SLOTS; n++) if (p->place[n].state == READY) { i = n; break; }
            if (i >= 0) show(p, &p->current, i);
        }
        return;
    }
    if (k->h.kind != M_SHOWN || k->h.extra >= SLOTS || v[0] != p->screen.serial || p->place[k->h.extra].state != READY) return;
    for (int i = 0; i < SLOTS; i++) {
        if (p->place[i].state == READY && p->place[i].order < p->place[k->h.extra].order) { p->place[i].state = FREE; p->dropped++; }
        if (p->place[i].state == SHOWN) p->place[i].state = FREE;
    }
    p->place[k->h.extra].state = SHOWN;
    p->shown++;
}

static void obey(Packet *k) {
    uint32_t n = k->h.player;
    if (k->h.kind >= M_DEVICE) { window_says(k); free(k); return; }
    if (n >= PLAYERS) { free(k); return; }
    if (k->h.kind == M_OPEN) { open_player((int)n, k); free(k); return; }
    Player *p = players[n];
    if (!p) { free(k); return; }
    switch (k->h.kind) {
        case M_VIDEO:
            if (k->h.len > sizeof(Sample) && p->has_video) { put(&p->pictures_in, k); return; }
            break;
        case M_AUDIO:
            if (k->h.len > sizeof(Sample) && p->has_audio) { put(&p->sounds_in, k); return; }
            break;
        case M_END: p->end = TRUE; break;
        case M_SEEK: if (k->h.len == 8) { int64_t t; memcpy(&t, k->data, 8); seek(p, t, k->h.extra); } break;
        case M_PLAY: p->play = TRUE; p->told_flags = ~0u; break;
        case M_PAUSE: halt(p); p->play = FALSE; p->told_flags = ~0u; break;
        case M_GAIN: if (k->h.len == 4) { memcpy(&p->gain, k->data, 4); if (p->sound) sound_gain(p->sound, p->gain); } break;
        case M_RATE: if (k->h.len == 4) {
            float r;
            memcpy(&r, k->data, 4);
            if (r >= 0.0625f && r <= 16) {
                if (!p->on_sound && p->running) { p->time = time_now(p); p->at = media_now(); }
                if (p->speed != r) p->stretching = FALSE, p->read = p->previous = 0;
                p->speed = r;
                p->keep_pitch = (k->h.extra & 1) != 0;
                announce_ready(p);
            }
        } break;
        case M_CLOSE: close_player((int)n); break;
        default: break;
    }
    free(k);
}

static BOOL load(void) {
    struct { const WCHAR *file; const char *name; void *to; } want[] = {
        {L"ole32.dll", "CoInitializeEx", &api.CoInitializeEx}, {L"ole32.dll", "CoCreateInstance", &api.CoCreateInstance},
        {L"ole32.dll", "CoTaskMemFree", &api.CoTaskMemFree},
        {L"mfplat.dll", "MFStartup", &api.MFStartup}, {L"mfplat.dll", "MFTEnumEx", &api.MFTEnumEx},
        {L"mfplat.dll", "MFCreateSample", &api.MFCreateSample}, {L"mfplat.dll", "MFCreateMemoryBuffer", &api.MFCreateMemoryBuffer},
        {L"mfplat.dll", "MFCreateMediaType", &api.MFCreateMediaType}, {L"mfplat.dll", "MFCreateDXGIDeviceManager", &api.MFCreateDXGIDeviceManager},
        {L"d3d11.dll", "D3D11CreateDevice", &api.D3D11CreateDevice}, {L"dxgi.dll", "CreateDXGIFactory1", &api.CreateDXGIFactory1},
    };
    for (size_t i = 0; i < sizeof want / sizeof *want; i++) {
        HMODULE lib = LoadLibraryExW(want[i].file, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        FARPROC f = lib ? GetProcAddress(lib, want[i].name) : NULL;
        if (!f) return FALSE;  // editions of Windows without media
        memcpy(want[i].to, &f, sizeof f);
    }
    return SUCCEEDED(api.CoInitializeEx(NULL, 0)) && SUCCEEDED(api.MFStartup(MF_VERSION, MFSTARTUP_LITE));
}

static void tell_codecs(void) {
    static const char names[][5] = {"h264", "hevc", "vp9 ", "vp8 ", "av1 ", "aac ", "mp3 ", "opus", "flac", "vorb", "pcm "};
    uint32_t known[11], n = 0;
    for (int i = 0; i < 11; i++) {
        uint32_t name;
        memcpy(&name, names[i], 4);
        if (i == 10 || decoder_known(name)) known[n++] = name;
    }
    media_send(M_CODECS, 0, 0, known, n * 4, NULL, 0);
}

// `how` 1: only say what can be decoded. 2: play for real but in silence, for tests.
int pagehost_media(int how) {
    in = GetStdHandle(STD_INPUT_HANDLE);
    out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!load()) return 2;
    if (how == 1) { tell_codecs(); return 0; }
    silent = how == 2;
    InitializeCriticalSection(&lock);
    wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    timer = CreateWaitableTimerExW(NULL, NULL, 2 /* high resolution */, TIMER_ALL_ACCESS);
    if (!timer) timer = CreateWaitableTimerExW(NULL, NULL, 0, TIMER_ALL_ACCESS);
    HANDLE thread = CreateThread(NULL, 0, reader, NULL, 0, NULL);
    if (!wake || !timer || !thread) return 2;
    SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    while (!gone) {
        for (;;) {
            EnterCriticalSection(&lock);
            Packet *k = pop(&inbox);
            LeaveCriticalSection(&lock);
            if (!k) break;
            obey(k);
        }
        int64_t wait = -1;
        for (int i = 0; i < PLAYERS; i++) {
            int64_t w = players[i] ? turn(players[i]) : -1;
            if (w >= 0 && (wait < 0 || w < wait)) wait = w;
        }
        HANDLE both[2] = {wake, timer};
        if (wait >= 0) { LARGE_INTEGER due; due.QuadPart = -wait * 10; SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE); }
        WaitForMultipleObjects(wait >= 0 ? 2 : 1, both, FALSE, INFINITE);
    }
    // Windows takes back the rest. Drivers can hang when they are asked to clean up at the end.
    TerminateProcess(GetCurrentProcess(), 0);
    return 0;
}

#ifdef MEDIA_ALONE
// The same commands as the page host has.
int pagehost_media_start(int how);
int pagehost_media_locked(void);
int main(int n, char **a) {
    const char *word = n > 2 ? a[2] : "play";
    int how = !strcmp(word, "codecs") ? 1 : !strcmp(word, "silent") ? 2 : 0;
    if (n > 1 && !strcmp(a[1], "media")) return pagehost_media_start(how);
    return n > 1 && !strcmp(a[1], "__media") && pagehost_media_locked() ? pagehost_media(how) : 2;
}
#endif
