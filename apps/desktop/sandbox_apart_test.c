// Tests `pagehost_run_apart` without the engine: what a page's process can still do once its network is in another one.
// Usage: sandbox-apart-test.exe. Ends with 0 if the page reaches nothing and the network process still does its work.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <stdio.h>
#include <string.h>

int pagehost_run_apart(void);
int pagehost_is_locked(void);
int pagehost_is_apart(void);
int pagehost_net_read(unsigned char *, size_t);
int pagehost_net_write(const unsigned char *, size_t);

// What happened: 0 refused, 1 open.
static int can_connect(const char *host) {
    WSADATA w;
    struct addrinfo hint = {0}, *all = NULL;
    int open = 0;
    hint.ai_socktype = SOCK_STREAM;
    if (WSAStartup(0x202, &w)) return 0;
    if (getaddrinfo(host, "443", &hint, &all)) return 0;
    for (struct addrinfo *a = all; a && !open; a = a->ai_next) {
        SOCKET s = socket(a->ai_family, SOCK_STREAM, 0);
        if (s == INVALID_SOCKET) continue;
        open = !connect(s, a->ai_addr, (int)a->ai_addrlen);
        closesocket(s);
    }
    freeaddrinfo(all);
    return open;
}
static int can_read_registry(void) {
    HKEY k;
    LONG e = RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer", 0, KEY_READ, &k);
    if (!e) RegCloseKey(k);
    return !e;
}
static int can_read(const WCHAR *path) {
    HANDLE h = CreateFileW(path, GENERIC_READ, 7, NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    return h != INVALID_HANDLE_VALUE;
}
static void tell(const char *who, const char *what, int is, int should) {
    char line[160];
    DWORD n;
    int len = snprintf(line, sizeof line, "%s  %-8s %-34s %s\n", is == should ? "ok    " : "WRONG ", who, what, is ? "open" : "refused");
    WriteFile(GetStdHandle(STD_ERROR_HANDLE), line, (DWORD)len, &n, NULL);
}

static int page(void) {
    int bad = 0, is;
    struct { const char *what; int is; } tries[] = {
        {"the internet by address", can_connect("1.1.1.1")}, {"the internet by name", can_connect("example.com")},
        {"the user's registry", can_read_registry()}, {"a user's file", can_read(L"C:\\Users\\Default\\NTUSER.DAT")},
    };
    for (int i = 0; i < 4; i++) { tell("page", tries[i].what, tries[i].is, 0); bad += tries[i].is; }
    if (!pagehost_is_apart()) { tell("page", "its network", 0, 1); return 1; }
    // The network answers, also with much at once.
    unsigned char word[4] = "net?", got[4] = {0};
    static unsigned char much[3000000];
    is = pagehost_net_write(word, 4) && pagehost_net_read(got, 4) && !memcmp(got, "yes!", 4);
    tell("page", "asking its network", is, 1);
    bad += !is;
    is = pagehost_net_read(much, sizeof much) && much[0] == 7 && much[sizeof much - 1] == 7;
    tell("page", "3 MB from its network", is, 1);
    return bad + !is;
}

static int network(void) {
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE), out = GetStdHandle(STD_OUTPUT_HANDLE);
    char word[4];
    static char much[3000000];
    DWORD n;
    int reach = can_connect("example.com");
    tell("network", "the internet by name", reach, 1);
    tell("network", "this PC", can_connect("127.0.0.1"), 0);
    if (!ReadFile(in, word, 4, &n, NULL) || n != 4) return 1;
    WriteFile(out, reach ? "yes!" : "no..", 4, &n, NULL);
    memset(much, 7, sizeof much);
    WriteFile(out, much, sizeof much, &n, NULL);
    // Ends once the page does.
    ReadFile(in, word, 1, &n, NULL);
    return 0;
}

int main(int count, char **args) {
    if (count > 1 && !strcmp(args[1], "__locked")) {
        if (!pagehost_is_locked()) return 9;
        return count > 2 && !strcmp(args[2], "network") ? network() : page();
    }
    LARGE_INTEGER a, b, f;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&a);
    int code = pagehost_run_apart();
    QueryPerformanceCounter(&b);
    printf("%s (%d), %.0f ms\n", code ? "the page isn't shut in" : "the page is shut in", code, (b.QuadPart - a.QuadPart) * 1e3 / f.QuadPart);
    return code != 0;
}
