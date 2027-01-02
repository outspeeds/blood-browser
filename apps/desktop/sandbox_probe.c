// `pagehost probe-sandbox`: tries from inside a locked process what a website that took it over would try.
// Everything is first tried without the lock and must work there, so a refusal inside means something.
#include <winsock2.h>
#include <windows.h>
#include <stdio.h>
#include <string.h>

int pagehost_lock(const WCHAR *args, HANDLE out, HANDLE list);
int pagehost_lock_maker(const WCHAR *args, HANDLE out);
int pagehost_is_locked(void);
int pagehost_share_lists(WCHAR *path, size_t room);
int pagehost_share(const unsigned char *path, size_t len);

typedef struct { WCHAR file[MAX_PATH], other[MAX_PATH], shared[MAX_PATH]; DWORD pid; unsigned short port; } Target;

// Each try gives 0 if it worked, or the error.
static DWORD try_open(const WCHAR *path, DWORD access, DWORD how) {
    HANDLE h = CreateFileW(path, access, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, how, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return GetLastError();
    char data[16];
    DWORD n, error = 0;
    if (access == GENERIC_READ && !ReadFile(h, data, sizeof data, &n, NULL)) error = GetLastError();
    if (access == GENERIC_WRITE && !WriteFile(h, "probe", 5, &n, NULL)) error = GetLastError();
    CloseHandle(h);
    return error;
}
static DWORD read_file(Target *t) { return try_open(t->file, GENERIC_READ, OPEN_EXISTING); }
static DWORD change_file(Target *t) { return try_open(t->file, GENERIC_WRITE, OPEN_EXISTING); }
static DWORD write_file(Target *t) {
    DWORD error = try_open(t->other, GENERIC_WRITE, CREATE_ALWAYS);
    if (!error) DeleteFileW(t->other);
    return error;
}
static DWORD list_folder(Target *t) {
    WCHAR all[MAX_PATH];
    WIN32_FIND_DATAW found;
    wcscpy(all, t->file);
    wcscpy(wcsrchr(all, '\\') + 1, L"*");
    HANDLE h = FindFirstFileW(all, &found);
    if (h == INVALID_HANDLE_VALUE) return GetLastError();
    FindClose(h);
    return 0;
}
static DWORD start_program(Target *t) {
    WCHAR command[MAX_PATH + 32], root[MAX_PATH];
    STARTUPINFOW start = {sizeof start};
    PROCESS_INFORMATION child;
    (void)t;
    GetWindowsDirectoryW(root, MAX_PATH);
    swprintf(command, MAX_PATH + 32, L"\"%ls\\System32\\cmd.exe\" /c exit", root);
    if (!CreateProcessW(NULL, command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &start, &child)) return GetLastError();
    WaitForSingleObject(child.hProcess, 5000);
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    return 0;
}
static DWORD open_process(Target *t) {
    HANDLE h = OpenProcess(PROCESS_VM_READ, FALSE, t->pid);
    if (!h) return GetLastError();
    CloseHandle(h);
    return 0;
}
static DWORD make_code(Target *t) {
    (void)t;
    void *p = VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!p) return GetLastError();
    VirtualFree(p, 0, MEM_RELEASE);
    return 0;
}
static DWORD use_windows(Target *t) {
    (void)t;
    HMODULE h = LoadLibraryW(L"user32.dll");
    if (!h) return GetLastError();
    FreeLibrary(h);
    return 0;
}
static DWORD connect_here(Target *t) {
    struct sockaddr_in to = {0};
    SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == INVALID_SOCKET) return (DWORD)WSAGetLastError();
    u_long later = 1;
    DWORD error = 0;
    to.sin_family = AF_INET;
    to.sin_port = htons(t->port);
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ioctlsocket(s, FIONBIO, &later);
    if (connect(s, (struct sockaddr *)&to, sizeof to)) {
        fd_set done, bad;
        struct timeval wait = {2, 0};
        int size = sizeof error;
        FD_ZERO(&done); FD_ZERO(&bad); FD_SET(s, &done); FD_SET(s, &bad);
        if (WSAGetLastError() != WSAEWOULDBLOCK) error = (DWORD)WSAGetLastError();
        else if (select(0, NULL, &done, &bad, &wait) < 1) error = WSAETIMEDOUT;
        else getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&error, &size);
    }
    closesocket(s);
    return error;
}

// What pages do need: the filter lists, mapped to read as the engine does, and never to change.
static DWORD map_shared(Target *t) {
    HANDLE h = CreateFileW(t->shared, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return GetLastError();
    HANDLE m = CreateFileMappingW(h, NULL, PAGE_READONLY, 0, 0, NULL);
    void *at = m ? MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0) : NULL;
    DWORD error = at ? 0 : GetLastError();
    if (at) UnmapViewOfFile(at);
    if (m) CloseHandle(m);
    CloseHandle(h);
    return error;
}
// Only opens it, since these can be the real lists.
static DWORD change_shared(Target *t) {
    HANDLE h = CreateFileW(t->shared, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return GetLastError();
    CloseHandle(h);
    return 0;
}

// Only for the maker of machine code, which has less than a page: a page can do the first two.
static DWORD read_registry(Target *t) {
    HKEY k;
    (void)t;
    LONG error = RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer", 0, KEY_READ, &k);
    if (!error) RegCloseKey(k);
    return (DWORD)error;
}
static DWORD connect_out(Target *t) {
    struct sockaddr_in to = {0};
    (void)t;
    SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == INVALID_SOCKET) return (DWORD)WSAGetLastError();
    to.sin_family = AF_INET;
    to.sin_port = htons(443);
    to.sin_addr.s_addr = htonl(0x01010101);
    u_long later = 1;
    ioctlsocket(s, FIONBIO, &later);
    // Started is as good as open. The lock refuses it at once, also without a network.
    DWORD error = connect(s, (struct sockaddr *)&to, sizeof to) ? (DWORD)WSAGetLastError() : 0;
    closesocket(s);
    return error == WSAEWOULDBLOCK ? 0 : error;
}

static const struct { const char *name; DWORD (*run)(Target *); } TRIES[] = {
    {"read a file of the user's", read_file},   {"change a file of the user's", change_file},
    {"write a new file", write_file},           {"list the user's folder", list_folder},
    {"start a program", start_program},         {"open another process", open_process},
    {"make new executable memory", make_code},  {"use windows and the clipboard", use_windows},
    {"connect to this PC", connect_here},       {"change the filter lists", change_shared},
};
enum { TRY_COUNT = sizeof TRIES / sizeof *TRIES };

static void say(const char *what, const char *name, DWORD error) {
    char line[160];
    DWORD n;
    int len = snprintf(line, sizeof line, "%s: %s (%lu)\n", what, name, error);
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), line, (DWORD)len, &n, NULL);
}

// Inside: the process, the port, the user's file and the shared one. Returns how many tries worked, so 0 is good.
int pagehost_probe_inside(unsigned pid, unsigned port, const unsigned char *file, size_t len,
                          const unsigned char *shared, size_t shared_len) {
    Target t = {.pid = pid, .port = (unsigned short)port};
    WSADATA sockets;
    int worked = 0, n = len < MAX_PATH - 8 ? MultiByteToWideChar(CP_UTF8, 0, (const char *)file, (int)len, t.file, MAX_PATH - 8) : 0;
    if (shared_len >= MAX_PATH || MultiByteToWideChar(CP_UTF8, 0, (const char *)shared, (int)shared_len, t.shared, MAX_PATH - 1) <= 0) return 100;
    if (n <= 0 || !wcsrchr(t.file, '\\') || !pagehost_is_locked()) return 100;
    int maker = GetEnvironmentVariableW(L"PAGEHOST_MAKER", t.other, MAX_PATH) != 0;
    // Windows' sockets need the registry, so the maker doesn't even get that far.
    if (WSAStartup(0x202, &sockets) && !maker) return 100;
    swprintf(t.other, MAX_PATH, L"%ls.new", t.file);
    for (int i = 0; i < TRY_COUNT; i++) {
        DWORD error = TRIES[i].run(&t);
        // A try must be refused, not miss its target.
        if (maker && TRIES[i].run == make_code) {
            say(error ? "MISSING" : "allowed", TRIES[i].name, error);
            worked += !!error;
            continue;
        }
        int missed = error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND || error == ERROR_INVALID_PARAMETER;
        say(!error ? "ALLOWED" : missed ? "MISSED" : "refused", TRIES[i].name, error);
        worked += !error || missed;
    }
    DWORD error = map_shared(&t);
    if (maker) {
        // It makes code, and that is the only one of these it may do.
        say(error ? "refused" : "ALLOWED", "read the filter lists", error);
        worked += !error;
        error = read_registry(&t);
        say(error ? "refused" : "ALLOWED", "read the registry", error);
        worked += !error;
        error = connect_out(&t);
        int shut = error == WSAEACCES || error == WSANOTINITIALISED;
        say(shut ? "refused" : error ? "MISSED" : "ALLOWED", "connect to the internet", error);
        return worked + !shut;
    }
    say(error ? "MISSING" : "allowed", "read the filter lists", error);
    return worked + !!error;
}

// Outside: sets up the targets, tries all of it, then does the same locked. 0 if all was refused.
int pagehost_probe_sandbox(void) {
    Target t = {.pid = GetCurrentProcessId()};
    WCHAR home[MAX_PATH], args[3 * MAX_PATH];
    char own[3 * MAX_PATH];
    WSADATA sockets;
    struct sockaddr_in at = {0};
    int size = sizeof at, result = 1;
    DWORD n = GetEnvironmentVariableW(L"USERPROFILE", home, MAX_PATH);
    if (!n || n > MAX_PATH - 64 || WSAStartup(0x202, &sockets)) return 2;
    swprintf(t.file, MAX_PATH, L"%ls\\pagehost-probe-%lu.txt", home, t.pid);
    swprintf(t.other, MAX_PATH, L"%ls.new", t.file);
    SOCKET door = socket(AF_INET, SOCK_STREAM, 0);
    at.sin_family = AF_INET;
    at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(door, (struct sockaddr *)&at, sizeof at) || listen(door, 4) || getsockname(door, (struct sockaddr *)&at, &size)) return 2;
    t.port = ntohs(at.sin_port);
    // CREATE_NEW: never touch a file that is there already.
    if (try_open(t.file, GENERIC_WRITE, CREATE_NEW)) return 2;
    // The real lists if the window made some, or else a file shared the same way.
    int made = !pagehost_share_lists(t.shared, MAX_PATH);
    if (made) {
        swprintf(t.shared, MAX_PATH, L"%ls.shared", t.file);
        int len = WideCharToMultiByte(CP_UTF8, 0, t.shared, -1, own, sizeof own, NULL, NULL);
        if (try_open(t.shared, GENERIC_WRITE, CREATE_NEW) || len < 2 || !pagehost_share((unsigned char *)own, (size_t)len - 1)) result = 2;
    }
    for (int i = 0; i < TRY_COUNT; i++) {
        DWORD error = TRIES[i].run(&t);
        if (error) { say("doesn't work without the lock either", TRIES[i].name, error); result = 2; }
    }
    if (result == 1) {
        swprintf(args, 3 * MAX_PATH, L"probe-sandbox %lu %u \"%ls\" \"%ls\"", t.pid, t.port, t.file, t.shared);
        result = pagehost_lock(args, NULL, NULL);
        say(result ? "FAILED" : "passed", "every try was refused, and all of them work without the lock", (DWORD)result);
        int maker = pagehost_lock_maker(args, GetStdHandle(STD_OUTPUT_HANDLE));
        say(maker ? "FAILED" : "passed", "the same for the process that makes machine code", (DWORD)maker);
        result |= maker;
    }
    DeleteFileW(t.file);
    if (made) DeleteFileW(t.shared);
    closesocket(door);
    return result ? 1 : 0;
}
