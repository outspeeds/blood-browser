// A process that may not make code gets its kernels from another one, and can't do more with them than run them.
// Windows only. The same policy as the page sandbox has (bit 36), from the start and for good. No container here.
#define TEST_NUMBER 200u // the maker takes no larger ones
#define main kernels
#include "kernel.c"
#undef main
#include <stdlib.h>

static void page(HANDLE shared, HANDLE want, HANDLE ask, HANDLE answer, HANDLE gone) {
    uint32_t add = op(0, 0, 1);
    PROCESS_MITIGATION_DYNAMIC_CODE_POLICY policy = {0};
    assert(GetProcessMitigationPolicy(GetCurrentProcess(), ProcessDynamicCodePolicy, &policy, sizeof policy));
    assert(policy.ProhibitDynamicCode && !policy.AllowThreadOptOut);
    assert(!bb_kernel_permitted() && !bb_kernel_build(&add, 1, 0));
    assert(bb_kernel_connect(shared, want, ask, answer, gone) && !bb_kernel_connect(shared, want, ask, answer, gone));
    // Nothing starts before the first kernel, and nobody waits for it then.
    assert(bb_kernel_permitted() && !bb_kernel_coming() && WaitForSingleObject(want, 0) == WAIT_TIMEOUT);
    assert(!bb_kernel_build(&add, 1, 0) && bb_kernel_coming());
    void *first = NULL;
    for (int i = 0; i < 2000 && !(first = bb_kernel_build(&add, 1, 0)); ++i) { assert(bb_kernel_coming()); Sleep(1); }
    assert(first && !bb_kernel_coming());
    bb_kernel_free(first);
    assert(!kernels());
    // The page of code can't be written to while it can run, nor can the process make its own.
    void *p = bb_kernel_build(&add, 1, 0);
    DWORD old;
    uint8_t ret = 0xC3;
    SIZE_T n = 0;
    assert(p && permissions(p) == 5);
    assert(!VirtualProtect(p, 4096, PAGE_EXECUTE_READWRITE, &old));
    assert(!VirtualProtect(p, 4096, PAGE_EXECUTE_WRITECOPY, &old));
    assert(!VirtualProtect(p, 4096, PAGE_READWRITE, &old));
    assert(!WriteProcessMemory(GetCurrentProcess(), p, &ret, 1, &n) && !n && permissions(p) == 5);
    // Windows lets it become a private copy, to write to, and then it never runs again.
    if (VirtualProtect(p, 4096, PAGE_WRITECOPY, &old)) {
        *(volatile uint8_t *)p = ret;
        assert(!VirtualProtect(p, 4096, PAGE_EXECUTE_READ, &old) && !VirtualProtect(p, 4096, PAGE_EXECUTE, &old));
    }
    assert(!VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    void *own = VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    assert(own && !VirtualProtect(own, 4096, PAGE_EXECUTE_READ, &old));
    HANDLE section = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_EXECUTE_READWRITE, 0, 4096, NULL);
    assert(!section || !MapViewOfFile(section, FILE_MAP_READ | FILE_MAP_EXECUTE, 0, 0, 4096));
    bb_kernel_free(p);
    // Requests that a taken-over page could write.
    volatile MakerNote *note = maker.note;
    const uint32_t bad[][2] = { {0, 0}, {81, 0}, {0xFFFFFFFF, 6}, {1, 99}, {80, 6}, {57, 4} };
    for (int i = 0; i < 6; ++i) {
        for (int k = 0; k < 80; ++k) note->ops[k] = 0xFFFFFFFF;
        note->count = bad[i][0];
        note->mode = bad[i][1];
        note->address = 1;
        SetEvent(ask);
        assert(!WaitForSingleObject(answer, 2000) && !note->address);
    }
    assert(plain_numbers((uint32_t[]){ 21 | 255 << 8, 9 }, 2, 4) && !plain_numbers((uint32_t[]){ 21 | 256 << 8, 9 }, 2, 4));
    assert(plain_numbers((uint32_t[]){ 21 | 1 << 20, 21 | 1 << 20 }, 2, 6) && !plain_numbers((uint32_t[]){ 0, 0, 21 | 1 << 20 }, 3, 6));
    srand(1);
    for (int i = 0; i < 20000; ++i) { // anything at all: the maker answers, and refuses or makes a page
        note->count = rand() % 81;
        note->mode = rand() % 8;
        for (int k = 0; k < 80; ++k) note->ops[k] = rand() % 3 ? op(rand() % 24, rand() % 20, rand() % 20) : (uint32_t)rand() * 77777u;
        SetEvent(ask);
        assert(!WaitForSingleObject(answer, 2000));
        if (note->address) UnmapViewOfFile((void *)note->address);
    }
    // No more than a fixed number for one page, so that it can't fill the PC's memory.
    for (int i = 0; i < MAKER_LIMIT && (p = bb_kernel_build(&add, 1, 0)); ++i) bb_kernel_free(p);
    assert(!bb_kernel_build(&add, 1, 0));
    // Without the maker there are no more kernels, and no waiting.
    SetEvent(gone);
    ULONGLONG began = GetTickCount64();
    assert(!bb_kernel_build(&add, 1, 0) && !bb_kernel_permitted() && !bb_kernel_coming() && GetTickCount64() - began < 500);
}

int main(int argc, char **argv) {
    if (argc == 6) {
        page((HANDLE)_strtoui64(argv[1], NULL, 10), (HANDLE)_strtoui64(argv[2], NULL, 10), (HANDLE)_strtoui64(argv[3], NULL, 10),
             (HANDLE)_strtoui64(argv[4], NULL, 10), (HANDLE)_strtoui64(argv[5], NULL, 10));
        return 7;
    }
    SECURITY_ATTRIBUTES inherit = { sizeof inherit, NULL, TRUE };
    HANDLE shared = CreateFileMappingW(INVALID_HANDLE_VALUE, &inherit, PAGE_READWRITE, 0, 4096, NULL);
    HANDLE ask = CreateEventW(&inherit, FALSE, FALSE, NULL), answer = CreateEventW(&inherit, FALSE, FALSE, NULL);
    HANDLE want = CreateEventW(&inherit, FALSE, FALSE, NULL), gone = CreateEventW(&inherit, TRUE, FALSE, NULL);
    char self[MAX_PATH], line[MAX_PATH + 128];
    GetModuleFileNameA(NULL, self, sizeof self);
    sprintf(line, "\"%s\" %llu %llu %llu %llu %llu", self, (uint64_t)shared, (uint64_t)want, (uint64_t)ask, (uint64_t)answer, (uint64_t)gone);
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(NULL, 1, 0, &size);
    STARTUPINFOEXA start = { .StartupInfo.cb = sizeof start, .lpAttributeList = malloc(size) };
    DWORD64 no_new_code = (DWORD64)1 << 36;
    assert(InitializeProcThreadAttributeList(start.lpAttributeList, 1, 0, &size));
    assert(UpdateProcThreadAttribute(start.lpAttributeList, 0, 0x00020007, &no_new_code, sizeof no_new_code, NULL, NULL));
    PROCESS_INFORMATION child;
    assert(CreateProcessA(NULL, line, NULL, NULL, TRUE, EXTENDED_STARTUPINFO_PRESENT, NULL, NULL, &start.StartupInfo, &child));
    // All that the maker may do to the page.
    HANDLE few;
    assert(DuplicateHandle(GetCurrentProcess(), child.hProcess, GetCurrentProcess(), &few, PROCESS_VM_OPERATION | SYNCHRONIZE, FALSE, 0));
    CloseHandle(child.hProcess);
    HANDLE page_process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, child.dwProcessId);
    DWORD code = 0;
    assert(!WaitForSingleObject(want, 10000));
    assert(bb_kernel_serve(few, shared, ask, answer) && GetExitCodeProcess(page_process, &code));
    assert(code == 7);
    puts("kernels made by another process passed");
    return 0;
}
