// Tests `--native-js` without the engine, in the real lock: a page's process that may not make code runs kernels that
// another one made. Link it with sandbox_probe.c. Usage: sandbox-native-test.exe. Ends with 0 if all is right.
#include <winsock2.h>
#include "sandbox.c"
#include <psapi.h>
void *bb_kernel_build(const unsigned *ops, size_t count, unsigned mode);
int bb_kernel_run(void *p, unsigned long long *data, size_t size, unsigned n, unsigned offset);
int bb_kernel_coming(void);
int bb_kernel_permitted(void);
int pagehost_probe_sandbox(void);
int pagehost_probe_inside(unsigned pid, unsigned port, const unsigned char *file, size_t len, const unsigned char *shared, size_t shared_len);

static const unsigned ADD[1] = {1 << 16}; // sum += i
static int bad;
static void tell(const char *what, int right) {
    char line[160];
    DWORD n;
    int len = snprintf(line, sizeof line, "%s  %s\n", right ? "ok    " : "WRONG ", what);
    WriteFile(GetStdHandle(STD_ERROR_HANDLE), line, (DWORD)len, &n, NULL);
    bad += !right;
}
static int adds(void *p) {
    static unsigned long long data[4128];
    data[0] = 0;
    data[1] = 1;
    return p && bb_kernel_run(p, data, 4128, 100, 0) && data[0] == 5050;
}

// `how` is cold, work or die.
static int page(const char *how) {
    DWORD old;
    tell("the page is locked", pagehost_is_locked());
    tell("it makes no code of its own", !VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    tell("it is connected", pagehost_native_page() && bb_kernel_permitted());
    if (!strcmp(how, "cold")) { Sleep(300); return bad; }
    LARGE_INTEGER a, b, f;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&a);
    void *p = bb_kernel_build(ADD, 1, 0);
    QueryPerformanceCounter(&b);
    tell("the first request doesn't wait", !p && bb_kernel_coming() && (b.QuadPart - a.QuadPart) * 1000 / f.QuadPart < 50);
    for (int i = 0; i < 5000 && !(p = bb_kernel_build(ADD, 1, 0)) && bb_kernel_coming(); i++) Sleep(1);
    QueryPerformanceCounter(&b);
    tell("a kernel arrives and runs", adds(p));
    char line[80];
    DWORD n;
    WriteFile(GetStdHandle(STD_ERROR_HANDLE), line, (DWORD)snprintf(line, sizeof line, "        after %.0f ms\n", (b.QuadPart - a.QuadPart) * 1e3 / f.QuadPart), &n, NULL);
    tell("it can't be written to", !VirtualProtect(p, 4096, PAGE_EXECUTE_READWRITE, &old) && !VirtualProtect(p, 4096, PAGE_READWRITE, &old));
    QueryPerformanceCounter(&a);
    for (int i = 0; i < 100; i++) if (!bb_kernel_build(ADD, 1, 0)) { tell("a hundred more", 0); break; }
    QueryPerformanceCounter(&b);
    WriteFile(GetStdHandle(STD_ERROR_HANDLE), line, (DWORD)snprintf(line, sizeof line, "        %.0f us for each kernel\n", (b.QuadPart - a.QuadPart) * 1e4 / f.QuadPart), &n, NULL);
    Sleep(1000); // the starter looks at the maker meanwhile, or ends it
    if (!strcmp(how, "die")) {
        QueryPerformanceCounter(&a);
        void *q = bb_kernel_build(ADD, 1, 0);
        QueryPerformanceCounter(&b);
        tell("without the maker there are no new kernels, at once", !q && !bb_kernel_coming() && !bb_kernel_permitted() && (b.QuadPart - a.QuadPart) * 1000 / f.QuadPart < 50);
        tell("the old one still runs", adds(p));
    }
    return bad;
}

static const char *now;
static HANDLE maker_copy;
static DWORD WINAPI look(void *none) {
    (void)none;
    for (int i = 0; i < 1000 && !native.process; i++) Sleep(5);
    if (!native.process) return 0;
    Sleep(400);
    DuplicateHandle(GetCurrentProcess(), native.process, GetCurrentProcess(), &maker_copy, 0, FALSE, DUPLICATE_SAME_ACCESS);
    PROCESS_MEMORY_COUNTERS_EX m = {.cb = sizeof m};
    GetProcessMemoryInfo(native.process, (PROCESS_MEMORY_COUNTERS *)&m, sizeof m);
    printf("        the maker has %.2f MB of its own and %.2f MB in all in memory\n", m.PrivateUsage / 1048576.0, m.WorkingSetSize / 1048576.0);
    fflush(stdout);
    if (!strcmp(now, "die")) TerminateProcess(native.process, 9);
    return 0;
}

int main(int count, char **args) {
    if (count > 2 && !strcmp(args[1], "__locked")) {
        if (!strcmp(args[2], "maker")) return 99; // it never gets here
        if (!strcmp(args[2], "index-fonts")) return 1;
        if (!strcmp(args[2], "probe-sandbox") && count == 7)
            return pagehost_probe_inside(atoi(args[3]), atoi(args[4]), (unsigned char *)args[5], strlen(args[5]), (unsigned char *)args[6], strlen(args[6]));
        return page(args[2]);
    }
    if (count == 2 && !strcmp(args[1], "probe")) return pagehost_probe_sandbox();
    if (count == 2) { // the starter of one page, as in the browser
        now = args[1];
        tell("it can be prepared", pagehost_native_js());
        HANDLE looking = CreateThread(NULL, 0, look, NULL, 0, NULL);
        HANDLE one = start_locked(arguments(), NULL, NULL, 0, 0, WHOLE);
        bad += watch(one) != 0;
        if (strcmp(now, "cold")) WaitForSingleObject(looking, 3000);
        tell(strcmp(now, "cold") ? "the maker ended with the page" : "a page without a hot loop has no maker",
             strcmp(now, "cold") ? maker_copy && !WaitForSingleObject(maker_copy, 2000) : !native.process);
        return bad;
    }
    char self[MAX_PATH], line[MAX_PATH + 32];
    GetModuleFileNameA(NULL, self, sizeof self);
    const char *all[] = {"cold", "work", "die", "probe"};
    for (int i = 0; i < 4; i++) {
        STARTUPINFOA start = {sizeof start};
        PROCESS_INFORMATION child;
        DWORD code = 1;
        printf("%s\n", all[i]);
        fflush(stdout);
        sprintf(line, "\"%s\" %s", self, all[i]);
        if (CreateProcessA(NULL, line, NULL, NULL, TRUE, 0, NULL, NULL, &start, &child)) {
            WaitForSingleObject(child.hProcess, 30000);
            GetExitCodeProcess(child.hProcess, &code);
        }
        bad += code != 0;
    }
    printf("%s\n", bad ? "WRONG" : "all right");
    return bad != 0;
}
