// Building a chain can wait for a download, so it runs on a thread. A locked page process may not start programs.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stddef.h>
#include <string.h>

// packaging/windows/roots.c
int blood_windows_chain(const unsigned char *data, size_t size);

enum { FREE, RUNNING, REFUSED, TRUSTED, DROPPED, CHECKS = 8, MOST = 16384 };
typedef struct { volatile LONG state; size_t size; unsigned char chain[MOST]; } Check;
static Check *volatile checks[CHECKS];

static DWORD WINAPI run(void *at) {
    Check *c = at;
    LONG done = blood_windows_chain(c->chain, c->size) == 1 ? TRUSTED : REFUSED;
    // Dropped meanwhile: nobody asks for it again.
    if (InterlockedCompareExchange(&c->state, done, RUNNING) != RUNNING) InterlockedExchange(&c->state, FREE);
    return 0;
}

int blood_root_start(const unsigned char *chain, size_t size) {
    if (!size || size > MOST) return -1;
    for (int i = 0; i < CHECKS; i++) {
        if (!checks[i]) {
            Check *fresh = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *fresh);
            if (!fresh) return -1;
            if (InterlockedCompareExchangePointer((void *volatile *)&checks[i], fresh, NULL)) HeapFree(GetProcessHeap(), 0, fresh);
        }
        Check *c = checks[i];
        if (InterlockedCompareExchange(&c->state, RUNNING, FREE) != FREE) continue;
        c->size = size;
        memcpy(c->chain, chain, size);
        HANDLE thread = CreateThread(NULL, 0, run, c, 0, NULL);
        if (!thread) { InterlockedExchange(&c->state, FREE); return -1; }
        CloseHandle(thread);
        return i;
    }
    return -1;
}

int blood_root_poll(int i) {
    if (i < 0 || i >= CHECKS || !checks[i]) return 0;
    LONG state = checks[i]->state;
    if (state == RUNNING) return -1;
    InterlockedExchange(&checks[i]->state, FREE);
    return state == TRUSTED;
}

int blood_root_drop(int i) {
    if (i < 0 || i >= CHECKS || !checks[i]) return 0;
    if (InterlockedCompareExchange(&checks[i]->state, DROPPED, RUNNING) != RUNNING) InterlockedExchange(&checks[i]->state, FREE);
    return 0;
}
