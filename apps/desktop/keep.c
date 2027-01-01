// Files that only this Windows user can read, and one writer at a time: see pkg/pagehost/keep.blood.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincrypt.h>
#include <string.h>

static int give(BOOL done, DATA_BLOB *out, unsigned char *into, size_t size) {
    if (!done) return -1;
    int n = out->cbData <= size && out->cbData <= 0x7fffffff ? (int)out->cbData : -1;
    if (n > 0) memcpy(into, out->pbData, out->cbData);
    SecureZeroMemory(out->pbData, out->cbData);
    LocalFree(out->pbData);
    return n;
}

int pagehost_seal(const unsigned char *data, size_t size, unsigned char *into, size_t room) {
    if (size > 0x7fffffff) return -1;
    DATA_BLOB in = {(DWORD)size, (BYTE *)data}, out = {0};
    return give(CryptProtectData(&in, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &out), &out, into, room);
}

int pagehost_unseal(const unsigned char *data, size_t size, unsigned char *into, size_t room) {
    if (size > 0x7fffffff) return -1;
    DATA_BLOB in = {(DWORD)size, (BYTE *)data}, out = {0};
    return give(CryptUnprotectData(&in, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &out), &out, into, room);
}

static HANDLE turn;

int pagehost_keep_enter(void) {
    if (!turn) turn = CreateMutexW(NULL, FALSE, L"Local\\BloodBrowserKeep");
    return turn && WaitForSingleObject(turn, 2000) != WAIT_TIMEOUT;
}

int pagehost_keep_leave(void) { return turn && ReleaseMutex(turn); }

// Windows asks before it opens a file with this mark, and other programs are careful with it.
int pagehost_finish_file(const unsigned char *from, size_t from_len, const unsigned char *to, size_t to_len) {
    static WCHAR old[32768], name[32768], mark[32800];
    static const char text[] = "[ZoneTransfer]\r\nZoneId=3\r\n";
    if (!from_len || !to_len || from_len > 32000 || to_len > 32000) return 0;
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)from, (int)from_len, old, 32767);
    int m = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)to, (int)to_len, name, 32767);
    if (n <= 0 || m <= 0) return 0;
    old[n] = name[m] = 0;
    memcpy(mark, old, n * sizeof *old);
    memcpy(mark + n, L":Zone.Identifier", 17 * sizeof *mark);
    HANDLE file = CreateFileW(mark, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    // A drive that can't hold the mark, such as a USB stick, still gets the file.
    if (file != INVALID_HANDLE_VALUE) {
        DWORD wrote;
        WriteFile(file, text, sizeof text - 1, &wrote, NULL);
        CloseHandle(file);
    }
    return MoveFileExW(old, name, MOVEFILE_COPY_ALLOWED) != 0;
}
