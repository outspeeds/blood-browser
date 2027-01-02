// Starts a page process locked down. `pagehost serve` first runs as a small starter with the user's rights:
// it opens no page, starts this same program again as `__locked ...`, and waits for it. The locked process is
//
// - in an AppContainer of its own with a random name, so it can't open the user's files, other programs or
//   other pages. It is the strict kind ("LPAC"): what Windows opens to every app stays shut as well.
//   No profile is created, so there is nothing to clean up.
// - in a job of one process with a memory limit, which ends with the starter.
// - without new executable memory (only the maker of machine code can make some, and it has nothing else), win32k, extension points, or libraries that Microsoft didn't sign.
// - given no handles but the pipes, and none of the user's environment.
//
// What it can still do is in CAPABILITIES and apps/desktop/README.md.
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <sddl.h>
#include <aclapi.h>
#include <bcrypt.h>
#include <stdio.h>
#include <wchar.h>
#include <stdlib.h>

// The headers of MinGW lack some of these.
#define ATTR_HANDLES 0x00020002
#define ATTR_MITIGATION 0x00020007
#define ATTR_JOBS 0x0002000D
#define ATTR_CHILDREN 0x0002000E
#define ATTR_ALL_PACKAGES 0x0002000F

#define MEMORY_LIMIT ((SIZE_T)2 << 30)
// For the maker. Its code is at most 4 MB: see MAKER_LIMIT in pkg/jsjit/kernel.c.
#define MAKER_MEMORY ((SIZE_T)64 << 20)

// One bit pair for each policy: 1 in the low bit is "always on".
#define ON(at) ((DWORD64)1 << (at))
#define NO_NEW_CODE ON(36)
static const DWORD64 MITIGATIONS =
    1 |       // data is never code
    ON(8) |   // move every library, also those that don't ask for it
    ON(12) |  // end when the heap is damaged
    ON(16) |  // random addresses for stacks and heaps
    ON(20) |  // over the whole 64-bit range
    ON(24) |  // end when a bad handle is used
    ON(28) |  // no win32k calls: windows, clipboard, and much of the kernel's old code
    ON(32) |  // no extension points: hooks, input methods, AppInit
    NO_NEW_CODE | // no new executable memory. With --native-js a second process makes it, see `watch`
    ON(44) |  // only libraries signed by Microsoft
    ON(48) |  // only system fonts for Windows' own font code
    ON(52) |  // no libraries from the network
    ON(56) |  // none that a low-rights process wrote
    ON(60);   // look in System32 first

// The internet, but not the local network or this PC. Windows' sockets and trusted certificates are set up in
// the registry, so they need registryRead. It also opens the user's own part: see README.md.
// The last is our own: it opens the font index and the filter lists, to read, and nothing else.
static const WCHAR *CAPABILITIES[] = {L"internetClient", L"registryRead", L"pagehostShared"};
enum { CAPABILITY_COUNT = sizeof CAPABILITIES / sizeof *CAPABILITIES };

// With `serve --apart` the page is in one process and its network in another, and the page has neither the internet nor
// the registry. Windows makes no container without a capability, so it gets one that opens nothing.
static const WCHAR *PAGE_CAPABILITIES[] = {L"pagehostPage"};
enum { PAGE_CAPABILITY_COUNT = sizeof PAGE_CAPABILITIES / sizeof *PAGE_CAPABILITIES };
// The maker of JavaScript's machine code gets nothing at all. This name opens nothing either.
static const WCHAR *MAKER_CAPABILITIES[] = {L"pagehostMaker"};
enum { WHOLE, PAGE, NETWORK, MAKER };
// The two pipes between them, by who uses which end.
static HANDLE page_reads, page_writes, net_reads, net_writes;
// What the page reads as its standard input, and where the network hears which site the page belongs to.
static HANDLE page_input, site_reads;

// With `serve --native-js`: what the page and the maker of its machine code have in common, one page of memory and
// events. The maker starts when the page sets `want`. Each side gets its own handles, with only the rights it needs.
enum { NOTE, WANT, ASK, ANSWER, GONE, NATIVE_COUNT };
static struct {
    int on;
    HANDLE all[NATIVE_COUNT], page[NATIVE_COUNT], maker[NATIVE_COUNT], target, process;
} native;
int bb_kernel_connect(void *shared, void *want, void *ask, void *answer, void *gone);
int bb_kernel_serve(void *page, void *shared, void *ask, void *answer);

typedef BOOL(WINAPI *DeriveSids)(LPCWSTR, PSID **, DWORD *, PSID **, DWORD *);
typedef BOOL(WINAPI *ContainerToken)(HANDLE, SECURITY_CAPABILITIES *, HANDLE *);

static FARPROC base_function(const char *name) { return GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), name); }

static int failed(const char *what) {
    char line[128];
    DWORD code = GetLastError(), n;
    int len = snprintf(line, sizeof line, "can't lock the page process: %s (%lu)\n", what, code);
    WriteFile(GetStdHandle(STD_ERROR_HANDLE), line, (DWORD)len, &n, NULL);
    return -1;
}

static HANDLE nothing(const char *what) { failed(what); return NULL; }

static int capability(const WCHAR *name, SID_AND_ATTRIBUTES *out) {
    DeriveSids derive = (DeriveSids)(void *)base_function("DeriveCapabilitySidsFromName");
    PSID *groups, *sids;
    DWORD group_count, count;
    if (!derive || !derive(name, &groups, &group_count, &sids, &count) || !count) return 0;
    out->Sid = sids[0];
    out->Attributes = SE_GROUP_ENABLED;
    return 1;
}

// A name nobody else has: S-1-15-2 is an app package, the rest is random.
static PSID new_package(void) {
    DWORD r[7];
    WCHAR text[128];
    PSID sid = NULL;
    if (BCryptGenRandom(NULL, (PUCHAR)r, sizeof r, BCRYPT_USE_SYSTEM_PREFERRED_RNG)) return NULL;
    swprintf(text, 128, L"S-1-15-2-%lu-%lu-%lu-%lu-%lu-%lu-%lu", r[0], r[1], r[2], r[3], r[4], r[5], r[6]);
    return ConvertStringSidToSidW(text, &sid) ? sid : NULL;
}

static HANDLE new_job(SIZE_T memory) {
    HANDLE job = CreateJobObjectW(NULL, NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit = {0};
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_ACTIVE_PROCESS | JOB_OBJECT_LIMIT_JOB_MEMORY |
                                             JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
    limit.BasicLimitInformation.ActiveProcessLimit = 1;
    limit.JobMemoryLimit = memory;
    JOBOBJECT_BASIC_UI_RESTRICTIONS ui = {0xFF};
    if (job && SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof limit) &&
        SetInformationJobObject(job, JobObjectBasicUIRestrictions, &ui, sizeof ui)) return job;
    return NULL;
}

// The user's token without its privileges, which matters when the browser runs as administrator, in a new container.
// Making the token here and not through a profile takes 1 ms instead of 50 or more.
static HANDLE container_token(const WCHAR **names, DWORD count) {
    HANDLE own, plain, out;
    SID_AND_ATTRIBUTES caps[CAPABILITY_COUNT];
    SECURITY_CAPABILITIES security = {new_package(), caps, count, 0};
    ContainerToken make = (ContainerToken)(void *)base_function("CreateAppContainerToken");
    for (DWORD i = 0; i < count; i++) if (!capability(names[i], &caps[i])) return NULL;
    if (!make || !security.AppContainerSid ||
        !OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &own) ||
        !CreateRestrictedToken(own, DISABLE_MAX_PRIVILEGE, 0, NULL, 0, NULL, 0, NULL, &plain) ||
        !make(plain, &security, &out)) return NULL;
    CloseHandle(own);
    CloseHandle(plain);
    return out;
}

// The command line after the program's name, as it was quoted.
static const WCHAR *arguments(void) {
    const WCHAR *c = GetCommandLineW();
    int quoted = 0;
    for (; *c && (quoted || (*c != ' ' && *c != '\t')); c++) if (*c == '"') quoted = !quoted;
    while (*c == ' ' || *c == '\t') c++;
    return c;
}

// Adds `h` to the handles the locked process gets, once.
static void pass(HANDLE *list, DWORD *count, HANDLE h) {
    if (!h || h == INVALID_HANDLE_VALUE || !SetHandleInformation(h, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT)) return;
    for (DWORD i = 0; i < *count; i++) if (list[i] == h) return;
    list[(*count)++] = h;
}

static HANDLE open_utf8(const char *path, size_t len, DWORD access, DWORD how) {
    WCHAR wide[1024];
    int n = len < 1024 ? MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, (int)len, wide, 1023) : 0;
    if (n <= 0) return INVALID_HANDLE_VALUE;
    wide[n] = 0;
    return CreateFileW(wide, access, FILE_SHARE_READ, NULL, how, FILE_ATTRIBUTE_NORMAL, NULL);
}

// The folder of the font index, without a last separator. Empty if there is none.
static const WCHAR *index_folder(void) {
    static WCHAR path[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", path, MAX_PATH);
    if (!n || n > MAX_PATH - 64) path[0] = 0;
    else wcscat(path, L"\\blood-browser\\pages");
    return path;
}

static ULONGLONG changed(const WCHAR *path) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &a)) return 0;
    return ((ULONGLONG)a.ftLastWriteTime.dwHighDateTime << 32) | a.ftLastWriteTime.dwLowDateTime;
}

static int has_index(void) {
    WCHAR path[MAX_PATH + 16];
    if (!*index_folder()) return 0;
    swprintf(path, MAX_PATH + 16, L"%ls\\fonts.idx", index_folder());
    return changed(path) != 0;
}

static unsigned long long number(HANDLE h) { return (ULONG_PTR)h; }
static const WCHAR MAKE_INDEX[] = L"index-fonts";

// Starts this program again as `__locked args`. `out` is its standard output if not NULL, and `list` a file it
// can read through pagehost_list. NULL if it couldn't be locked: then nothing ran.
static HANDLE start_locked(const WCHAR *args, HANDLE out, HANDLE list, DWORD priority, int index_coming, int role) {
    WCHAR exe[1024], root[MAX_PATH], env[3 * MAX_PATH + 416];
    DWORD n = GetModuleFileNameW(NULL, exe, 1024);
    UINT r = GetWindowsDirectoryW(root, MAX_PATH);
    if (!n || n >= 1024 || !r || r >= MAX_PATH) return nothing("its path");
    size_t size = n + wcslen(args) + 32;
    WCHAR *command = malloc(size * sizeof *command);
    if (!command) return nothing("its arguments");
    swprintf(command, size, L"\"%ls\" __locked %ls", exe, args);

    HANDLE handles[6 + NATIVE_COUNT];
    DWORD handle_count = 0;
    STARTUPINFOEXW start = {0};
    start.StartupInfo.cb = sizeof start;
    start.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    start.StartupInfo.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    start.StartupInfo.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    start.StartupInfo.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    if (out) start.StartupInfo.hStdOutput = out;
    if (role == PAGE) start.StartupInfo.hStdInput = page_input;
    if (role == NETWORK) { start.StartupInfo.hStdInput = net_reads; start.StartupInfo.hStdOutput = net_writes; }
    // Never the pipes of the window.
    if (role == MAKER) { start.StartupInfo.hStdInput = start.StartupInfo.hStdError = NULL; start.StartupInfo.hStdOutput = out; }
    HANDLE *shared = role == MAKER ? native.maker : native.on && args != MAKE_INDEX && role != NETWORK ? native.page : NULL;
    pass(handles, &handle_count, start.StartupInfo.hStdInput);
    pass(handles, &handle_count, start.StartupInfo.hStdOutput);
    pass(handles, &handle_count, start.StartupInfo.hStdError);
    pass(handles, &handle_count, list);
    if (role == PAGE) { pass(handles, &handle_count, page_reads); pass(handles, &handle_count, page_writes); }
    if (role == NETWORK) pass(handles, &handle_count, site_reads);
    for (int i = 0; shared && i < NATIVE_COUNT; i++) pass(handles, &handle_count, shared[i]);
    if (role == MAKER) pass(handles, &handle_count, native.target);
    if (!handle_count) return nothing("its pipes");

    // Names in an environment are in alphabetical order, each ends in a zero, and so does the whole.
    size_t at = 0;
    if (*index_folder() && role != PAGE && role != MAKER) at += swprintf(env + at, MAX_PATH + 24, L"PAGEHOST_FONTS=%ls", index_folder()) + 1;
    if (index_coming) at += swprintf(env + at, 32, L"PAGEHOST_FONTS_SOON=1") + 1;
    if (list) at += swprintf(env + at, 64, L"PAGEHOST_LIST=%llu", (unsigned long long)(ULONG_PTR)list) + 1;
    if (role == MAKER) at += swprintf(env + at, 128, L"PAGEHOST_MAKER=%llu %llu %llu %llu", number(native.target), number(shared[NOTE]), number(shared[ASK]), number(shared[ANSWER])) + 1;
    else if (shared) at += swprintf(env + at, 160, L"PAGEHOST_NATIVE=%llu %llu %llu %llu %llu", number(shared[NOTE]), number(shared[WANT]), number(shared[ASK]), number(shared[ANSWER]), number(shared[GONE])) + 1;
    if (role == PAGE) at += swprintf(env + at, 64, L"PAGEHOST_NET=%llu %llu", (unsigned long long)(ULONG_PTR)page_reads, (unsigned long long)(ULONG_PTR)page_writes) + 1;
    if (role == NETWORK) at += swprintf(env + at, 32, L"PAGEHOST_SITE=%llu", (unsigned long long)(ULONG_PTR)site_reads) + 1;
    at += swprintf(env + at, MAX_PATH + 16, L"SystemRoot=%ls", root) + 1;
    at += swprintf(env + at, MAX_PATH + 16, L"windir=%ls", root) + 1;
    env[at] = 0;

    HANDLE token = role == PAGE    ? container_token(PAGE_CAPABILITIES, PAGE_CAPABILITY_COUNT)
                   : role == MAKER ? container_token(MAKER_CAPABILITIES, 1)
                                   : container_token(CAPABILITIES, CAPABILITY_COUNT);
    if (!token) return nothing("its container");
    HANDLE job = new_job(role == MAKER ? MAKER_MEMORY : MEMORY_LIMIT);
    if (!job) return nothing("its job");
    DWORD no_children = 1, not_all_packages = 1;
    DWORD64 mitigations[2] = {role == MAKER ? MITIGATIONS & ~NO_NEW_CODE : MITIGATIONS, 0};
    SIZE_T attrs_size = 0;
    InitializeProcThreadAttributeList(NULL, 5, 0, &attrs_size);
    LPPROC_THREAD_ATTRIBUTE_LIST attrs = malloc(attrs_size);
    if (!attrs || !InitializeProcThreadAttributeList(attrs, 5, 0, &attrs_size) ||
        !UpdateProcThreadAttribute(attrs, 0, ATTR_ALL_PACKAGES, &not_all_packages, sizeof not_all_packages, NULL, NULL) ||
        !UpdateProcThreadAttribute(attrs, 0, ATTR_JOBS, &job, sizeof job, NULL, NULL) ||
        !UpdateProcThreadAttribute(attrs, 0, ATTR_CHILDREN, &no_children, sizeof no_children, NULL, NULL) ||
        !UpdateProcThreadAttribute(attrs, 0, ATTR_MITIGATION, mitigations, sizeof mitigations, NULL, NULL) ||
        !UpdateProcThreadAttribute(attrs, 0, ATTR_HANDLES, handles, handle_count * sizeof *handles, NULL, NULL))
        return nothing("its limits");
    start.lpAttributeList = attrs;
    PROCESS_INFORMATION child;
    // No console either: Windows would have to start a program for it.
    if (!CreateProcessAsUserW(token, exe, command, NULL, NULL, TRUE,
                              EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT | DETACHED_PROCESS | priority, env, root,
                              &start.StartupInfo, &child)) return nothing("starting it");
    CloseHandle(child.hThread);
    CloseHandle(token);
    return child.hProcess;
}

int pagehost_is_locked(void);

static int finish(HANDLE child) {
    DWORD code = 1;
    if (!child) return -1;
    // Nothing is left to do but wait, so give the memory back.
    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
    WaitForSingleObject(child, INFINITE);
    GetExitCodeProcess(child, &code);
    CloseHandle(child);
    return (int)(code & 0xFF);
}

// Runs `args` locked and gives what it returned, or -1.
int pagehost_lock(const WCHAR *args, HANDLE out, HANDLE list) { return finish(start_locked(args, out, list, 0, 0, WHOLE)); }
// The same as the maker: for the lock's own test.
int pagehost_lock_maker(const WCHAR *args, HANDLE out) { return finish(start_locked(args, out, NULL, 0, 0, MAKER)); }

static HANDLE with_rights(HANDLE h, DWORD rights) {
    HANDLE less = NULL, self = GetCurrentProcess();
    return DuplicateHandle(self, h, self, &less, rights, FALSE, 0) ? less : NULL;
}

// Prepares for `--native-js`. 0 if that can't be: then pages do without.
int pagehost_native_js(void) {
    const DWORD look = SYNCHRONIZE, set = EVENT_MODIFY_STATE, both = SECTION_MAP_READ | SECTION_MAP_WRITE;
    native.all[NOTE] = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, 4096, NULL);
    for (int i = WANT; i <= GONE; i++) native.all[i] = CreateEventW(NULL, i == GONE, FALSE, NULL);
    for (int i = 0; i < NATIVE_COUNT; i++) if (!native.all[i]) return 0;
    native.page[NOTE] = with_rights(native.all[NOTE], both);
    native.page[WANT] = with_rights(native.all[WANT], set);
    native.page[ASK] = with_rights(native.all[ASK], set);
    native.page[ANSWER] = with_rights(native.all[ANSWER], look);
    native.page[GONE] = with_rights(native.all[GONE], look);
    for (int i = 0; i < NATIVE_COUNT; i++) if (!native.page[i]) return 0;
    native.maker[NOTE] = with_rights(native.all[NOTE], both);
    native.maker[ASK] = with_rights(native.all[ASK], look);
    native.maker[ANSWER] = with_rights(native.all[ANSWER], set);
    native.on = native.maker[NOTE] && native.maker[ASK] && native.maker[ANSWER];
    return native.on;
}

// In the page: 1 if its starter prepared for it.
int pagehost_native_page(void) {
    WCHAR text[160];
    unsigned long long h[NATIVE_COUNT];
    DWORD n = GetEnvironmentVariableW(L"PAGEHOST_NATIVE", text, 160);
    if (!n || n >= 160 || swscanf(text, L"%llu %llu %llu %llu %llu", &h[0], &h[1], &h[2], &h[3], &h[4]) != 5) return 0;
    return bb_kernel_connect((HANDLE)(ULONG_PTR)h[NOTE], (HANDLE)(ULONG_PTR)h[WANT], (HANDLE)(ULONG_PTR)h[ASK],
                             (HANDLE)(ULONG_PTR)h[ANSWER], (HANDLE)(ULONG_PTR)h[GONE]);
}

// The maker itself, until its page ends.
int pagehost_native_make(void) {
    WCHAR text[128];
    unsigned long long h[4];
    DWORD n = GetEnvironmentVariableW(L"PAGEHOST_MAKER", text, 128);
    if (!n || n >= 128 || swscanf(text, L"%llu %llu %llu %llu", &h[0], &h[1], &h[2], &h[3]) != 4 || !h[0]) return 2;
    // What starting took isn't needed again.
    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
    return bb_kernel_serve((HANDLE)(ULONG_PTR)h[0], (HANDLE)(ULONG_PTR)h[1], (HANDLE)(ULONG_PTR)h[2], (HANDLE)(ULONG_PTR)h[3]) ? 0 : 1;
}

// The maker needs nothing of the program, so it never gets to `main`. That saves about 3 MB for a page with hot loops.
__attribute__((constructor)) static void make_early(void) {
    if (!wcscmp(arguments(), L"__locked maker") && pagehost_is_locked()) ExitProcess((UINT)pagehost_native_make());
}

// Waits for the page, and starts a maker for it when it first has a hot loop. The maker may map memory into the page
// and notice its end, and nothing else. If it can't start or ends early, the page is told and there is no second one.
static int watch(HANDLE page) {
    if (!page || !native.on) return finish(page);
    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
    HANDLE either[2] = {page, native.all[WANT]};
    if (WaitForMultipleObjects(2, either, FALSE, INFINITE) == WAIT_OBJECT_0 + 1) {
        native.target = with_rights(page, PROCESS_VM_OPERATION | SYNCHRONIZE);
        native.process = native.target ? start_locked(L"maker", NULL, NULL, 0, 0, MAKER) : NULL;
        if (native.target) CloseHandle(native.target);
        either[1] = native.process;
        if (!native.process || WaitForMultipleObjects(2, either, FALSE, INFINITE) != WAIT_OBJECT_0) SetEvent(native.all[GONE]);
    }
    return finish(page);
}

// A new file that the user can change and locked processes can read.
static HANDLE create_index(const WCHAR *path) {
    HANDLE own, file = INVALID_HANDLE_VALUE;
    union { TOKEN_USER user; char room[256]; } who;
    SID_AND_ATTRIBUTES reader;
    WCHAR *user = NULL, *cap = NULL, rules[512];
    SECURITY_ATTRIBUTES security = {sizeof security, NULL, FALSE};
    DWORD n;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &own)) return file;
    if (GetTokenInformation(own, TokenUser, &who, sizeof who, &n) && ConvertSidToStringSidW(who.user.User.Sid, &user) &&
        capability(CAPABILITIES[CAPABILITY_COUNT - 1], &reader) && ConvertSidToStringSidW(reader.Sid, &cap)) {
        swprintf(rules, 512, L"D:P(A;;FA;;;%ls)(A;;FA;;;SY)(A;;FR;;;%ls)", user, cap);
        if (ConvertStringSecurityDescriptorToSecurityDescriptorW(rules, SDDL_REVISION_1, &security.lpSecurityDescriptor, NULL))
            // The rules only count for a new file. Nobody else can open it until it is done.
            if (DeleteFileW(path) || GetLastError() == ERROR_FILE_NOT_FOUND)
                file = CreateFileW(path, GENERIC_WRITE, 0, &security, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    }
    CloseHandle(own);
    return file;
}

// Lets locked processes read one more file, and nobody else anything more. 1 if they can now.
static int share_file(WCHAR *path) {
    SID_AND_ATTRIBUTES reader;
    EXPLICIT_ACCESSW read = {0};
    PSECURITY_DESCRIPTOR all = NULL;
    PACL old, fresh = NULL;
    int done = 0;
    if (!capability(CAPABILITIES[CAPABILITY_COUNT - 1], &reader) ||
        GetNamedSecurityInfoW(path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &old, NULL, &all)) return 0;
    for (DWORD i = 0; old && i < old->AceCount; i++) {
        ACCESS_ALLOWED_ACE *ace;
        if (GetAce(old, i, (void **)&ace) && ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE && EqualSid(&ace->SidStart, reader.Sid)) done = 1;
    }
    read.grfAccessPermissions = FILE_GENERIC_READ;
    read.grfAccessMode = GRANT_ACCESS;
    read.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    read.Trustee.ptstrName = (WCHAR *)reader.Sid;
    if (!done && !SetEntriesInAclW(1, &read, old, &fresh))
        done = !SetNamedSecurityInfoW(path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, fresh, NULL);
    LocalFree(fresh);
    LocalFree(all);
    return done;
}

// The same for a path in UTF-8: for the command that writes the filter lists.
int pagehost_share(const unsigned char *path, size_t len) {
    WCHAR wide[1024];
    int n = len && len < 1024 ? MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)path, (int)len, wide, 1023) : 0;
    if (n <= 0) return 0;
    wide[n] = 0;
    return share_file(wide);
}

// The compiled filter lists of the window, if there are any. Every start makes sure that pages can read them.
int pagehost_share_lists(WCHAR *path, size_t room) {
    const WCHAR *folder = index_folder();
    if (!*folder || wcslen(folder) + 16 > room) return 0;
    wcscpy(path, folder);
    wcscpy(wcsrchr(path, '\\') + 1, L"lists.bin");
    return share_file(path);
}

// Reading all system fonts takes a page half a second, so an index of them is kept for all pages. A locked
// process without a page makes it, and only this starter writes the file: a page can't change what others read.
static void keep_index(int in_a_hurry) {
    WCHAR fonts[MAX_PATH + 8], path[MAX_PATH + 16], fresh[MAX_PATH + 16];
    const WCHAR *folder = index_folder();
    FILETIME now;
    if (!*folder || !GetWindowsDirectoryW(fonts, MAX_PATH)) return;
    wcscat(fonts, L"\\Fonts");
    swprintf(path, MAX_PATH + 16, L"%ls\\fonts.idx", folder);
    swprintf(fresh, MAX_PATH + 16, L"%ls\\fonts.new", folder);
    GetSystemTimeAsFileTime(&now);
    ULONGLONG made = changed(path), today = ((ULONGLONG)now.dwHighDateTime << 32) | now.dwLowDateTime;
    // An update can change a font without the folder showing it, so make it again after a week.
    if (made > changed(fonts) && made + 7 * 864000000000ULL > today) return;
    WCHAR parent[MAX_PATH];
    wcscpy(parent, folder);
    *wcsrchr(parent, '\\') = 0;
    CreateDirectoryW(parent, NULL);
    CreateDirectoryW(folder, NULL);
    HANDLE file = create_index(fresh);
    if (file == INVALID_HANDLE_VALUE) return; // another starter is at it
    HANDLE maker = start_locked(MAKE_INDEX, file, NULL, in_a_hurry ? 0 : BELOW_NORMAL_PRIORITY_CLASS, 0, WHOLE);
    int ok = finish(maker) == 0 && GetFileSize(file, NULL) > 0 && SetEndOfFile(file);
    CloseHandle(file);
    if (!ok || !MoveFileExW(fresh, path, MOVEFILE_REPLACE_EXISTING)) DeleteFileW(fresh);
}

// The same with this program's own arguments. Standard output goes to the file `out` if that isn't empty.
int pagehost_run_locked(const unsigned char *out, size_t out_len, const unsigned char *list, size_t list_len) {
    HANDLE file = NULL, block = NULL;
    if (out_len && (file = open_utf8((const char *)out, out_len, GENERIC_WRITE, CREATE_ALWAYS)) == INVALID_HANDLE_VALUE)
        return failed("the output file");
    if (list_len && (block = open_utf8((const char *)list, list_len, GENERIC_READ, OPEN_EXISTING)) == INVALID_HANDLE_VALUE)
        return failed("the block list");
    WCHAR lists[MAX_PATH];
    pagehost_share_lists(lists, MAX_PATH);
    // A first page waits for the index that is made next to it, and doesn't read all fonts as well.
    int first = *index_folder() && !has_index();
    HANDLE page = start_locked(arguments(), file, block, 0, first, WHOLE);
    if (file) CloseHandle(file);
    // For a page with pipes, Windows' hidden console process would only take up memory.
    if (page && !out_len) FreeConsole();
    if (page) keep_index(first);
    return watch(page);
}

static int get_all(HANDLE h, void *into, DWORD size) {
    DWORD n, at = 0;
    for (; at < size; at += n) if (!ReadFile(h, (char *)into + at, size - at, &n, NULL) || !n) return 0;
    return 1;
}
static int put_all(HANDLE h, const void *from, DWORD size) {
    DWORD n, at = 0;
    for (; at < size; at += n) if (!WriteFile(h, (const char *)from + at, size - at, &n, NULL) || !n) return 0;
    return 1;
}

enum { OP_SITE = 41, LONGEST_SITE = 300 };
static struct { HANDLE window, page, network; } way;

// Passes the window's requests on to the page: eight words, the last of which is the length of a text, then the text.
// The first request 41 also goes to the network, as the site this page belongs to. The page can't send one, and a
// second one changes nothing. The page sees it like all others, because it answers every request.
static DWORD WINAPI pass_requests(void *none) {
    (void)none;
    DWORD head[8];
    static char room[65536];
    while (get_all(way.window, head, sizeof head) && put_all(way.page, head, sizeof head)) {
        DWORD left = head[7];
        int whole = head[0] == OP_SITE && left > 0 && left <= LONGEST_SITE, ok = 1;
        while (left && ok) {
            DWORD n = left > sizeof room ? sizeof room : left;
            ok = get_all(way.window, room, n) && put_all(way.page, room, n);
            left -= n;
        }
        if (!ok) break;
        if (whole && way.network) {
            put_all(way.network, room, head[7]);
            CloseHandle(way.network); // its end tells that this is all
            way.network = NULL;
        }
    }
    CloseHandle(way.page); // the page ends when its input does
    return 0;
}

// The site of this network's page, waiting until the window names it. Its length, or 0 if it never will.
int pagehost_site(unsigned char *into, size_t room) {
    WCHAR text[32];
    unsigned long long value;
    DWORD n = GetEnvironmentVariableW(L"PAGEHOST_SITE", text, 32);
    size_t at = 0;
    if (!n || n >= 32 || swscanf(text, L"%llu", &value) != 1) return 0;
    while (at < room && ReadFile((HANDLE)(ULONG_PTR)value, into + at, (DWORD)(room - at), &n, NULL) && n) at += n;
    return (int)at;
}

// A page without any network, and next to it the process that has one: `network`. They only share two pipes. Both are
// locked, each in a container of its own, and both end with this starter.
int pagehost_run_apart(void) {
    WCHAR lists[MAX_PATH];
    pagehost_share_lists(lists, MAX_PATH);
    int first = *index_folder() && !has_index();
    if (!CreatePipe(&page_reads, &net_writes, NULL, 1 << 16) || !CreatePipe(&net_reads, &page_writes, NULL, 1 << 16)) return failed("its network's pipes");
    if (!CreatePipe(&page_input, &way.page, NULL, 1 << 16) || !CreatePipe(&site_reads, &way.network, NULL, 0)) return failed("its requests");
    way.window = GetStdHandle(STD_INPUT_HANDLE);
    HANDLE network = start_locked(L"network", NULL, NULL, 0, first, NETWORK);
    HANDLE page = network ? start_locked(arguments(), NULL, NULL, 0, 0, PAGE) : NULL;
    // Each side has to notice when the other is gone.
    CloseHandle(page_reads);
    CloseHandle(page_writes);
    CloseHandle(net_reads);
    CloseHandle(net_writes);
    CloseHandle(page_input);
    CloseHandle(site_reads);
    HANDLE passing = page ? CreateThread(NULL, 65536, pass_requests, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL) : NULL;
    if (page && !passing) { TerminateProcess(page, 3); return failed("its requests"); }
    if (passing) CloseHandle(passing);
    if (network) CloseHandle(network);
    if (page) { FreeConsole(); keep_index(first); }
    return watch(page);
}

// The page's end of them. Both wait until something happens, and may be used by one thread each.
static HANDLE net_end(int which) {
    static HANDLE ends[2];
    if (!ends[0]) {
        WCHAR text[64];
        unsigned long long reads, writes;
        DWORD n = GetEnvironmentVariableW(L"PAGEHOST_NET", text, 64);
        if (!n || n >= 64 || swscanf(text, L"%llu %llu", &reads, &writes) != 2) return NULL;
        ends[1] = (HANDLE)(ULONG_PTR)writes;
        ends[0] = (HANDLE)(ULONG_PTR)reads;
    }
    return ends[which];
}

// Whether this page has its network elsewhere. Called once before the two threads start.
int pagehost_is_apart(void) { return net_end(0) != NULL; }

// Fills all of `into`. 0 once the network is gone.
int pagehost_net_read(unsigned char *into, size_t size) {
    HANDLE h = net_end(0);
    for (size_t at = 0; at < size;) {
        DWORD n, want = size - at > 1 << 20 ? 1 << 20 : (DWORD)(size - at);
        if (!h || !ReadFile(h, into + at, want, &n, NULL) || !n) return 0;
        at += n;
    }
    return 1;
}

int pagehost_net_write(const unsigned char *from, size_t size) {
    HANDLE h = net_end(1);
    for (size_t at = 0; at < size;) {
        DWORD n, want = size - at > 1 << 20 ? 1 << 20 : (DWORD)(size - at);
        if (!h || !WriteFile(h, from + at, want, &n, NULL) || !n) return 0;
        at += n;
    }
    return 1;
}

// What the first page on a PC would otherwise wait for: the index, and Windows' check of a new program.
int pagehost_prepare(void) {
    keep_index(1);
    return has_index() ? 0 : 1;
}

// Whether this process is in a container. A page is never opened without one.
int pagehost_is_locked(void) {
    HANDLE token;
    DWORD inside = 0, n;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return 0;
    if (!GetTokenInformation(token, TokenIsAppContainer, &inside, sizeof inside, &n)) inside = 0;
    CloseHandle(token);
    return inside != 0;
}

// The next part of the block list the starter opened. 0 is the end, -1 that there is none.
int pagehost_list(unsigned char *into, size_t size) {
    WCHAR text[32];
    DWORD n = GetEnvironmentVariableW(L"PAGEHOST_LIST", text, 32);
    if (!n || n >= 32) return -1;
    ULONG_PTR value = 0;
    for (DWORD i = 0; i < n; i++) value = value * 10 + (text[i] - L'0');
    HANDLE h = (HANDLE)value;
    if (!ReadFile(h, into, size > 65536 ? 65536 : (DWORD)size, &n, NULL)) return -1;
    return (int)n;
}
