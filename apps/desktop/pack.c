// While a page sleeps, its process packs its own memory and lets go of the pages. Windows would do that only once
// memory runs short. The next request unpacks everything before any other code runs.
//
// From the first page let go to the last one back, no other thread runs and nothing here may use the heap, which is
// among what's missing: only a few calls into the kernel, and Windows' own packing with memory of its own. The kernel
// must not be about to write into the heap either, so the caller first has the network thread leave its poll.
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <psapi.h>
#include <stdint.h>

// Not in every version of the headers.
#define FAST 3  // COMPRESSION_FORMAT_XPRESS
#define SMALL 4 // COMPRESSION_FORMAT_XPRESS_HUFF

#define CHUNK 65536u
#define THREADS 256
// Above this, unpacking quickly matters more than the last quarter of the size.
#define LARGE ((size_t)96 << 20)

typedef LONG (NTAPI *NextThread)(HANDLE, HANDLE, ACCESS_MASK, ULONG, ULONG, PHANDLE);
typedef LONG (NTAPI *AskThread)(HANDLE, int, PVOID, ULONG, PULONG);
typedef LONG (NTAPI *WorkSize)(USHORT, PULONG, PULONG);
typedef LONG (NTAPI *Pack)(USHORT, PUCHAR, ULONG, PUCHAR, ULONG, ULONG, PULONG, PVOID);
typedef LONG (NTAPI *Unpack)(USHORT, PUCHAR, ULONG, PUCHAR, ULONG, PULONG, PVOID);

typedef LONG (NTAPI *SetProcess)(HANDLE, int, PVOID, ULONG);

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

// Packs, waits until the other end of standard input has something to say, and unpacks. Returns what the packed memory
// took, in kilobytes, or 0 when nothing was packed, and then it hasn't waited.
unsigned pagehost_pack(void) {
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    NextThread next = (NextThread)(void *)GetProcAddress(nt, "NtGetNextThread");
    AskThread ask = (AskThread)(void *)GetProcAddress(nt, "NtQueryInformationThread");
    WorkSize work_size = (WorkSize)(void *)GetProcAddress(nt, "RtlGetCompressionWorkSpaceSize");
    Pack pack = (Pack)(void *)GetProcAddress(nt, "RtlCompressBuffer");
    Unpack unpack = (Unpack)(void *)GetProcAddress(nt, "RtlDecompressBufferEx");
    SetProcess set = (SetProcess)(void *)GetProcAddress(nt, "NtSetInformationProcess");
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE), self = GetCurrentProcess();
    DWORD waiting = 0, got = 0;
    ULONG work[2] = { 0, 0 }, unused;
    if (!next || !ask || !set || !work_size || !pack || !unpack || GetFileType(in) != FILE_TYPE_PIPE) return 0;
    if (!PeekNamedPipe(in, NULL, 0, NULL, &waiting, NULL) || waiting > 0) return 0;
    if (work_size(FAST, &work[0], &unused) < 0 || work_size(SMALL, &work[1], &unused) < 0) return 0;

    n_kept = 0;
    size_t total = 0, chunks = 0, used = 0, have = 0, n = 0;
    unsigned done = 0;
    char here = 0, *store = NULL, *tools = NULL;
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
    USHORT format = total > LARGE ? FAST : SMALL;
    ULONG room = work[0] > work[1] ? work[0] : work[1];
    store = VirtualAlloc(NULL, total + CHUNK, MEM_RESERVE, PAGE_READWRITE);
    list = VirtualAlloc(NULL, chunks * sizeof *list, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    tools = VirtualAlloc(NULL, room, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!store || !list || !tools) goto give_up;
    keep(store);
    keep(list);
    keep(tools);

    // First a packed copy of everything. Until that's done, nothing is missing and giving up is easy.
    for (char *at = NULL; VirtualQuery(at, &m, sizeof m); at = (char *)m.BaseAddress + m.RegionSize) {
        if (m.State != MEM_COMMIT || m.Type != MEM_PRIVATE || m.Protect != PAGE_READWRITE || is_kept(m.AllocationBase)) continue;
        for (size_t o = 0; o < m.RegionSize; o += CHUNK) {
            char *p = (char *)m.BaseAddress + o;
            uint32_t size = m.RegionSize - o < CHUNK ? (uint32_t)(m.RegionSize - o) : CHUNK;
            if (n == chunks) goto give_up;
            // Somebody came back in the meantime.
            if (n % 16 == 0 && (!PeekNamedPipe(in, NULL, 0, NULL, &waiting, NULL) || waiting > 0)) goto give_up;
            if (all_zero(p, size)) { list[n++] = (Chunk){ p, size, 0 }; continue; }
            if (have < used + CHUNK) {
                if (!VirtualAlloc(store + have, (size_t)1 << 20 < total + CHUNK - have ? (size_t)1 << 20 : total + CHUNK - have, MEM_COMMIT, PAGE_READWRITE)) goto give_up;
                have += (size_t)1 << 20;
            }
            ULONG out = 0;
            // What doesn't get a sixteenth smaller stays where it is.
            if (size <= 512 || pack(format, (PUCHAR)p, size, (PUCHAR)store + used, size - size / 16, 4096, &out, tools) < 0 || out == 0) out = size;
            else used += out;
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
    K32EmptyWorkingSet(self);

    // Reading nothing from a pipe returns once there is something to read, or nobody left to write it.
    ReadFile(in, &here, 0, &got, NULL);

    // Somebody is waiting now, so leave the slow cores first: what `pagehost_sleep(0)` does, without the heap.
    struct { UCHAR foreground, level; } usual = { 0, 6 }; // ABOVE_NORMAL_PRIORITY_CLASS, as the kernel counts
    MEMORY_PRIORITY_INFORMATION memory = { MEMORY_PRIORITY_NORMAL };
    PROCESS_POWER_THROTTLING_STATE power = { PROCESS_POWER_THROTTLING_CURRENT_VERSION, PROCESS_POWER_THROTTLING_EXECUTION_SPEED, 0 };
    set(self, 18, &usual, sizeof usual); // ProcessPriorityClass
    SetProcessInformation(self, ProcessMemoryPriority, &memory, sizeof memory);
    SetProcessInformation(self, ProcessPowerThrottling, &power, sizeof power);

    size_t from = 0;
    for (size_t i = 0; i < n; i++) {
        if (!list[i].packed || list[i].packed == list[i].size) continue;
        ULONG out = 0;
        if (unpack(format, (PUCHAR)list[i].at, list[i].size, (PUCHAR)store + from, list[i].packed, &out, tools) < 0 || out != list[i].size)
            TerminateProcess(self, 90); // The window opens the page again. Going on without its memory would be worse.
        from += list[i].packed;
    }
    done = (unsigned)((used + 1023) / 1024);
give_up:
    if (store) VirtualFree(store, 0, MEM_RELEASE);
    if (list) VirtualFree(list, 0, MEM_RELEASE);
    if (tools) VirtualFree(tools, 0, MEM_RELEASE);
    resume_others();
    return done;
}
