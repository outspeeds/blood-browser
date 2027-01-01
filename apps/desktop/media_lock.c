// Starts the decoder of video and sound locked down. Media files are made by strangers and the decoders are large,
// so this process gets less than a page does. `pagehost media` runs as a small starter with the user's rights; it
// opens nothing, starts this same program again as `pagehost __media`, and waits for it. The locked process is
//
// - in an AppContainer of its own with a random name, without the internet, the user's files and other programs.
//   It is the ordinary kind: in the strict kind the card's decoders and most of Windows' codecs are missing.
// - in a job of one process with a memory limit, which ends with the starter.
// - without new executable memory, extension points, or libraries that Microsoft didn't sign. Calls into win32k
//   have to stay, because the driver of the graphics card needs them.
// - given no handles but the pipes, and none of the user's environment.
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <sddl.h>
#include <bcrypt.h>
#include <stdio.h>
#include <wchar.h>

// The headers of MinGW lack some of these.
#define GIVEN_HANDLES 0x00020002
#define GIVEN_MITIGATION 0x00020007
#define GIVEN_JOBS 0x0002000D
#define GIVEN_CHILDREN 0x0002000E

// The low bit of each pair means "always on".
#define ON(at) ((DWORD64)1 << (at))
static const DWORD64 RULES =
    1 | ON(8) | ON(12) | ON(16) | ON(20) | // no code in data, random addresses, and an end when the heap is damaged
    ON(24) | ON(32) | ON(36) |             // an end at a bad handle, no extension points, no new executable memory
    ON(44) | ON(48) |                      // only libraries signed by Microsoft, which drivers of cards are, and system fonts
    ON(52) | ON(56) | ON(60);              // no libraries from the network or from low rights, and System32 first

typedef BOOL(WINAPI *DeriveSids)(LPCWSTR, PSID **, DWORD *, PSID **, DWORD *);
typedef BOOL(WINAPI *ContainerToken)(HANDLE, SECURITY_CAPABILITIES *, HANDLE *);

static int refuse(const char *what) {
    fprintf(stderr, "can't lock the decoder: %s (%lu)\n", what, GetLastError());
    return 3;
}

static HANDLE locked_token(void) {
    HMODULE base = GetModuleHandleW(L"kernelbase.dll");
    DeriveSids derive = (DeriveSids)(void *)GetProcAddress(base, "DeriveCapabilitySidsFromName");
    ContainerToken make = (ContainerToken)(void *)GetProcAddress(base, "CreateAppContainerToken");
    PSID *groups, *sids, package = NULL;
    DWORD group_count, count = 0, r[7];
    HANDLE own, plain, out = NULL;
    WCHAR name[128];
    // Windows makes no container without a capability. This one only lets it reach COM, which every ordinary app can.
    if (!derive || !make || !derive(L"lpacCom", &groups, &group_count, &sids, &count) || !count) return NULL;
    SID_AND_ATTRIBUTES com = {sids[0], SE_GROUP_ENABLED};
    if (BCryptGenRandom(NULL, (PUCHAR)r, sizeof r, BCRYPT_USE_SYSTEM_PREFERRED_RNG)) return NULL;
    _snwprintf(name, 128, L"S-1-15-2-%lu-%lu-%lu-%lu-%lu-%lu-%lu", r[0], r[1], r[2], r[3], r[4], r[5], r[6]);
    if (!ConvertStringSidToSidW(name, &package)) return NULL;
    SECURITY_CAPABILITIES security = {package, &com, 1, 0};
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &own) ||
        !CreateRestrictedToken(own, DISABLE_MAX_PRIVILEGE, 0, NULL, 0, NULL, 0, NULL, &plain)) return NULL;
    if (!make(plain, &security, &out)) out = NULL;
    CloseHandle(plain);
    CloseHandle(own);
    return out;
}

static HANDLE decoder_job(void) {
    HANDLE job = CreateJobObjectW(NULL, NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit = {0};
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_ACTIVE_PROCESS | JOB_OBJECT_LIMIT_JOB_MEMORY |
                                             JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
    limit.BasicLimitInformation.ActiveProcessLimit = 1;
    limit.JobMemoryLimit = (SIZE_T)1 << 30;
    JOBOBJECT_BASIC_UI_RESTRICTIONS ui = {0xFF};
    if (!job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof limit) ||
        !SetInformationJobObject(job, JobObjectBasicUIRestrictions, &ui, sizeof ui)) return NULL;
    return job;
}

// Whether this process is in a container without the internet.
int pagehost_media_locked(void) {
    HANDLE own;
    DWORD inside = 0, n;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &own)) return 0;
    if (!GetTokenInformation(own, TokenIsAppContainer, &inside, sizeof inside, &n)) inside = 0;
    CloseHandle(own);
    return inside != 0;
}

// Runs the decoder locked until it ends, and gives what it returned. There is no way to run it otherwise.
int pagehost_media_start(int how) {
    WCHAR exe[1024], root[MAX_PATH], command[1100], env[2 * MAX_PATH + 64];
    DWORD n = GetModuleFileNameW(NULL, exe, 1024);
    UINT r = GetWindowsDirectoryW(root, MAX_PATH);
    if (!n || n >= 1024 || !r || r >= MAX_PATH) return refuse("its path");
    _snwprintf(command, 1100, L"\"%ls\" __media %ls", exe, how == 1 ? L"codecs" : how == 2 ? L"silent" : L"play");
    // In alphabetical order, each with a zero at its end, and one more.
    size_t at = (size_t)_snwprintf(env, MAX_PATH + 16, L"SystemRoot=%ls", root) + 1;
    at += (size_t)_snwprintf(env + at, MAX_PATH + 16, L"windir=%ls", root) + 1;
    env[at] = 0;

    STARTUPINFOEXW start = {0};
    start.StartupInfo.cb = sizeof start;
    start.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    HANDLE given[2] = {GetStdHandle(STD_INPUT_HANDLE), GetStdHandle(STD_OUTPUT_HANDLE)};
    for (int i = 0; i < 2; i++)
        if (!given[i] || given[i] == INVALID_HANDLE_VALUE || !SetHandleInformation(given[i], HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT))
            return refuse("its pipes");
    if (given[0] == given[1]) return refuse("its pipes");
    start.StartupInfo.hStdInput = given[0];
    start.StartupInfo.hStdOutput = given[1];

    HANDLE token = locked_token();
    if (!token) return refuse("its container");
    HANDLE job = decoder_job();
    if (!job) return refuse("its job");
    DWORD no_children = 1;
    DWORD64 rules[2] = {RULES, 0};
    union { char room[512]; void *aligned; } list;
    LPPROC_THREAD_ATTRIBUTE_LIST attrs = (LPPROC_THREAD_ATTRIBUTE_LIST)&list;
    SIZE_T size = sizeof list;
    if (!InitializeProcThreadAttributeList(attrs, 4, 0, &size) ||
        !UpdateProcThreadAttribute(attrs, 0, GIVEN_JOBS, &job, sizeof job, NULL, NULL) ||
        !UpdateProcThreadAttribute(attrs, 0, GIVEN_CHILDREN, &no_children, sizeof no_children, NULL, NULL) ||
        !UpdateProcThreadAttribute(attrs, 0, GIVEN_MITIGATION, rules, sizeof rules, NULL, NULL) ||
        !UpdateProcThreadAttribute(attrs, 0, GIVEN_HANDLES, given, sizeof given, NULL, NULL)) return refuse("its limits");
    start.lpAttributeList = attrs;
    PROCESS_INFORMATION child;
    if (!CreateProcessAsUserW(token, exe, command, NULL, NULL, TRUE,
                              EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT | DETACHED_PROCESS, env, root,
                              &start.StartupInfo, &child)) return refuse("starting it");
    CloseHandle(child.hThread);
    CloseHandle(token);
    // The pipes are the decoder's alone now: it has to notice when the window is gone.
    SetStdHandle(STD_INPUT_HANDLE, NULL);
    SetStdHandle(STD_OUTPUT_HANDLE, NULL);
    CloseHandle(given[0]);
    CloseHandle(given[1]);
    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
    DWORD code = 1;
    WaitForSingleObject(child.hProcess, INFINITE);
    GetExitCodeProcess(child.hProcess, &code);
    return (int)(code & 0xFF);
}
