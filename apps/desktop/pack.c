// While a page sleeps, its process packs its own memory and lets go of the pages. Windows would do that only once
// memory runs short. The next request unpacks everything before any other code runs.
//
// From the first page let go to the last one back, no other thread runs and nothing here may use the heap, which is
// among what's missing: only a few calls into the kernel. The kernel
// must not be about to write into the heap either, so the caller first has the network thread leave its poll.
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <psapi.h>
#include <stdint.h>
#include <string.h>

#define CHUNK 65536u
#define THREADS 256
// How many earlier places to compare with. More packs smaller and slower, and unpacks no slower.
#define DEPTH 16

typedef LONG (NTAPI *NextThread)(HANDLE, HANDLE, ACCESS_MASK, ULONG, ULONG, PHANDLE);
typedef LONG (NTAPI *AskThread)(HANDLE, int, PVOID, ULONG, PULONG);

typedef struct { LONG status; char *teb; HANDLE process, thread; ULONG_PTR affinity; LONG priority, base; } ThreadFacts;
// `packed` is 0 for zeros, and `size` for a chunk kept as it was.
typedef struct { char *at; uint32_t size, packed; } Chunk;

// None of this is on the heap.
static struct { HANDLE h; DWORD id; } others[THREADS];
static int n_others;
static void *kept[3 * THREADS + 8];
static int n_kept;

static void *block_of(const void *at) {
    MEMORY_BASIC_INFORMATION m;
    return VirtualQuery(at, &m, sizeof m) ? m.AllocationBase : NULL;
}
static void keep(const void *at) { if (at && n_kept < (int)(sizeof kept / sizeof *kept)) kept[n_kept++] = block_of(at); }
static int is_kept(const void *base) {
    for (int i = 0; i < n_kept; i++) if (kept[i] == base) return 1;
    return 0;
}

static void resume_others(void) {
    while (n_others > 0) { n_others--; ResumeThread(others[n_others].h); CloseHandle(others[n_others].h); }
}

// Stops every other thread, those included that start meanwhile. Their stacks and ours stay.
static int stop_others(NextThread next, AskThread ask) {
    const ACCESS_MASK want = THREAD_SUSPEND_RESUME | THREAD_QUERY_INFORMATION | THREAD_GET_CONTEXT;
    HANDLE self = GetCurrentProcess();
    DWORD me = GetCurrentThreadId();
    for (int fresh = 1; fresh;) {
        fresh = 0;
        HANDLE at = NULL, h;
        while (next(self, at, want, 0, 0, &h) >= 0) {
            if (at) CloseHandle(at);
            at = h;
            DWORD id = GetThreadId(h);
            int known = id == me;
            for (int i = 0; i < n_others && !known; i++) known = others[i].id == id;
            if (known) continue;
            HANDLE mine;
            if (n_others == THREADS || !DuplicateHandle(self, h, self, &mine, 0, FALSE, DUPLICATE_SAME_ACCESS)) { CloseHandle(at); return 0; }
            if (SuspendThread(mine) == (DWORD)-1) {
                // It's ending. Look again for it once it has.
                CloseHandle(mine);
                DWORD code = 0;
                if (GetExitCodeThread(h, &code) && code == STILL_ACTIVE) { CloseHandle(at); return 0; }
                continue;
            }
            others[n_others].h = mine;
            others[n_others++].id = id;
            fresh = 1;
            // Stopping takes effect later. Asking for the registers waits for it.
            CONTEXT c;
            c.ContextFlags = CONTEXT_CONTROL;
            ThreadFacts f;
            if (!GetThreadContext(mine, &c) || ask(mine, 0, &f, sizeof f, NULL) < 0 || !f.teb) { CloseHandle(at); return 0; }
            keep(f.teb);
            keep(*(void **)(f.teb + 0x1478)); // DeallocationStack: where the stack's block begins
            keep((void *)c.Rsp);
        }
        if (at) CloseHandle(at);
    }
    return 1;
}

static int all_zero(const char *at, size_t n) {
    const uint64_t *p = (const uint64_t *)at;
    for (size_t i = 0; i < n / 8; i += 8) if (p[i] | p[i + 1] | p[i + 2] | p[i + 3] | p[i + 4] | p[i + 5] | p[i + 6] | p[i + 7]) return 0;
    return 1;
}

// Our own packing: a control byte, literal bytes, and a distance back of two bytes. The upper three bits of the
// control byte count the literals and the lower four the bytes to repeat, less LEAST; full ones go on in further bytes.
// Bit 4 says that the distance is the one before, which is usual in rows of records of one size.
#define LEAST 3
#define HASH_BITS 15
#define WINDOW 65535u
typedef struct { uint32_t head[1 << HASH_BITS]; uint16_t back[65536]; } Finder;

static inline uint32_t read32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static inline uint64_t read64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static inline uint32_t slot_of(const uint8_t *p) { return read32(p) * 2654435761u >> (32 - HASH_BITS); }
static inline uint32_t alike(const uint8_t *a, const uint8_t *b, const uint8_t *end) {
    const uint8_t *from = a;
    while (a + 8 <= end) { uint64_t d = read64(a) ^ read64(b); if (d) return (uint32_t)(a - from) + (__builtin_ctzll(d) >> 3); a += 8; b += 8; }
    while (a < end && *a == *b) { a++; b++; }
    return (uint32_t)(a - from);
}
static inline uint8_t *more(uint8_t *o, uint32_t n) { while (n >= 255) { *o++ = 255; n -= 255; } *o++ = (uint8_t)n; return o; }

// Packs `size` bytes at `base + at`, which may repeat what lies before them from `base` on. 0 if it takes more than `room`.
static uint32_t lz_pack(Finder *f, const uint8_t *base, uint32_t at, uint32_t size, uint8_t *out, uint32_t room, int depth) {
    const uint8_t *p = base + at, *end = p + size, *lit = p;
    uint8_t *o = out, *full = out + room;
    uint32_t last = 8;
    while (p + 8 <= end) {
        uint32_t here = (uint32_t)(p - base), best = 0, dist = 0;
        if (last <= here) { best = alike(p, p - last, end); if (best < LEAST) best = 0; else dist = last; }
        uint32_t h = slot_of(p), c = f->head[h];
        int gain = best ? (int)best : 2;
        for (int i = 0; i < depth && c; i++) {
            uint32_t q = c - 1, d = here - q;
            if (q >= here || d > WINDOW) break;
            if (read32(base + q) == read32(p) && (here + best >= at + size || base[q + best] == p[best] || best == 0)) {
                uint32_t n = alike(p, base + q, end);
                if ((int)n - 2 > gain) { best = n; dist = d; gain = (int)n - 2; }
            }
            uint16_t b = f->back[q & 65535];
            if (!b || b > q) break;
            c = q - b + 1;
        }
        uint32_t step = best ? best : 1;
        // The next places to repeat from: all of a short run, and the ends of a long one.
        for (uint32_t i = 0; i < step && p + i + 4 <= end; i += i < 16 ? 1 : 8) {
            uint32_t w = here + i, k = slot_of(p + i), was = f->head[k];
            uint32_t d = was && was - 1 < w ? w - (was - 1) : 0;
            f->back[w & 65535] = d <= WINDOW ? (uint16_t)d : 0;
            f->head[k] = w + 1;
        }
        if (!best) { p++; continue; }
        uint32_t n = (uint32_t)(p - lit), m = best - LEAST;
        if (o + n + n / 255 + m / 255 + 8 > full) return 0;
        *o++ = (uint8_t)((n < 7 ? n : 7) << 5 | (dist == last ? 16 : 0) | (m < 15 ? m : 15));
        if (n >= 7) o = more(o, n - 7);
        memcpy(o, lit, n); o += n;
        if (dist != last) { *o++ = (uint8_t)dist; *o++ = (uint8_t)(dist >> 8); last = dist; }
        if (m >= 15) o = more(o, m - 15);
        p += best; lit = p;
    }
    uint32_t n = (uint32_t)(end - lit);
    if (n) {
        if (o + n + n / 255 + 4 > full) return 0;
        *o++ = (uint8_t)((n < 7 ? n : 7) << 5);
        if (n >= 7) o = more(o, n - 7);
        memcpy(o, lit, n); o += n;
    }
    return (uint32_t)(o - out);
}

// Unpacks `size` bytes to `d`. `s` may be read up to 16 bytes past its end. Returns where the packed bytes ended, or NULL.
static const uint8_t *lz_unpack(const uint8_t *s, uint8_t *d, uint32_t size) {
    uint8_t *end = d + size, *soft = size > 48 ? end - 48 : d;
    size_t last = 8;
    while (d < end) {
        uint32_t t = *s++, n = t >> 5;
        if (n == 7) { uint8_t b; do { b = *s++; n += b; } while (b == 255); }
        if (n > (size_t)(end - d)) return NULL;
        if (n <= 16 && d < soft) __builtin_memcpy(d, s, 16); else memcpy(d, s, n);
        d += n; s += n;
        if (d == end) break;
        if (!(t & 16)) { last = s[0] | (size_t)s[1] << 8; s += 2; }
        n = (t & 15) + LEAST;
        if (n == 15 + LEAST) { uint8_t b; do { b = *s++; n += b; } while (b == 255); }
        if (n > (size_t)(end - d)) return NULL;
        const uint8_t *m = d - last;
        uint8_t *to = d + n;
        if (to <= soft && last >= 16) { do { __builtin_memcpy(d, m, 16); d += 16; m += 16; } while (d < to); }
        else if (to <= soft && last >= 8) { do { __builtin_memcpy(d, m, 8); d += 8; m += 8; } while (d < to); }
        else while (d < to) *d++ = *m++;
        d = to;
    }
    return s;
}

// Packs, waits until the other end of standard input has something to say, and unpacks. Returns what the packed memory
// took, in kilobytes, or 0 when nothing was packed, and then it hasn't waited.
unsigned pagehost_pack(void) {
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    NextThread next = (NextThread)(void *)GetProcAddress(nt, "NtGetNextThread");
    AskThread ask = (AskThread)(void *)GetProcAddress(nt, "NtQueryInformationThread");
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE), self = GetCurrentProcess();
    DWORD waiting = 0, got = 0;
    if (!next || !ask || GetFileType(in) != FILE_TYPE_PIPE) return 0;
    if (!PeekNamedPipe(in, NULL, 0, NULL, &waiting, NULL) || waiting > 0) return 0;

    n_kept = 0;
    size_t total = 0, chunks = 0, used = 0, have = 0, n = 0;
    unsigned done = 0;
    char here = 0, *store = NULL;
    Finder *finder = NULL;
    int priority = GetThreadPriority(GetCurrentThread());
    Chunk *list = NULL;
    MEMORY_BASIC_INFORMATION m;
    if (!stop_others(next, ask)) goto give_up;
    keep(&here);
    keep(NtCurrentTeb());
    keep(*(void **)((char *)NtCurrentTeb() + 0x60)); // The process environment block

    for (char *at = NULL; VirtualQuery(at, &m, sizeof m); at = (char *)m.BaseAddress + m.RegionSize) {
        if (m.State != MEM_COMMIT || m.Type != MEM_PRIVATE || m.Protect != PAGE_READWRITE || is_kept(m.AllocationBase)) continue;
        total += m.RegionSize;
        chunks += m.RegionSize / CHUNK + 1;
    }
    store = VirtualAlloc(NULL, total + 2 * CHUNK, MEM_RESERVE, PAGE_READWRITE);
    list = VirtualAlloc(NULL, chunks * sizeof *list, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    finder = VirtualAlloc(NULL, sizeof *finder, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!store || !list || !finder) goto give_up;
    keep(store);
    keep(list);
    keep(finder);

    // First a packed copy of everything. Until that's done, nothing is missing and giving up is easy.
    for (char *at = NULL; VirtualQuery(at, &m, sizeof m); at = (char *)m.BaseAddress + m.RegionSize) {
        if (m.State != MEM_COMMIT || m.Type != MEM_PRIVATE || m.Protect != PAGE_READWRITE || is_kept(m.AllocationBase)) continue;
        if (m.RegionSize > UINT32_MAX - CHUNK) goto give_up;
        memset(finder->head, 0, sizeof finder->head);
        for (size_t o = 0; o < m.RegionSize; o += CHUNK) {
            char *p = (char *)m.BaseAddress + o;
            uint32_t size = m.RegionSize - o < CHUNK ? (uint32_t)(m.RegionSize - o) : CHUNK;
            if (n == chunks) goto give_up;
            // Somebody came back in the meantime.
            if (n % 16 == 0 && (!PeekNamedPipe(in, NULL, 0, NULL, &waiting, NULL) || waiting > 0)) goto give_up;
            if (all_zero(p, size)) { list[n++] = (Chunk){ p, size, 0 }; continue; }
            // Unpacking reads a little past the end.
            if (have < used + CHUNK + 16) {
                if (!VirtualAlloc(store + have, (size_t)1 << 20 < total + 2 * CHUNK - have ? (size_t)1 << 20 : total + 2 * CHUNK - have, MEM_COMMIT, PAGE_READWRITE)) goto give_up;
                have += (size_t)1 << 20;
            }
            // What doesn't get a sixteenth smaller stays where it is.
            uint32_t out = lz_pack(finder, m.BaseAddress, (uint32_t)o, size, (uint8_t *)store + used, size - size / 16, DEPTH);
            if (out) used += out; else out = size;
            list[n++] = (Chunk){ p, size, out };
        }
    }

    // From here on the heap is missing.
    for (size_t i = 0; i < n; i++) {
        if (list[i].packed == list[i].size) continue;
        if (list[i].packed) { DiscardVirtualMemory(list[i].at, list[i].size); continue; }
        // Fresh pages are zero, and take no memory until they're used.
        if (VirtualFree(list[i].at, list[i].size, MEM_DECOMMIT))
            while (!VirtualAlloc(list[i].at, list[i].size, MEM_COMMIT, PAGE_READWRITE)) Sleep(1);
    }
    VirtualFree(finder, 0, MEM_RELEASE);
    finder = NULL;
    K32EmptyWorkingSet(self);
    // Somebody waits for what comes now, however busy the computer is.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);

    // Reading nothing from a pipe returns once there is something to read, or nobody left to write it.
    ReadFile(in, &here, 0, &got, NULL);

    size_t from = 0;
    for (size_t i = 0; i < n; i++) {
        if (!list[i].packed || list[i].packed == list[i].size) continue;
        const uint8_t *s = (const uint8_t *)store + from;
        if (lz_unpack(s, (uint8_t *)list[i].at, list[i].size) != s + list[i].packed)
            TerminateProcess(self, 90); // The window opens the page again. Going on without its memory would be worse.
        from += list[i].packed;
    }
    SetThreadPriority(GetCurrentThread(), priority);
    done = (unsigned)((used + 1023) / 1024);
give_up:
    if (store) VirtualFree(store, 0, MEM_RELEASE);
    if (list) VirtualFree(list, 0, MEM_RELEASE);
    if (finder) VirtualFree(finder, 0, MEM_RELEASE);
    resume_others();
    return done;
}
