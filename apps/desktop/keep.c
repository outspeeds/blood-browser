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
