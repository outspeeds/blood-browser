#define WIN32_LEAN_AND_MEAN
#include <windows.h>

// Whether standard input has something to read, or is over. 0 only for an open pipe with nothing in it.
int pagehost_asked(void) {
    DWORD n = 0;
    return !PeekNamedPipe(GetStdHandle(STD_INPUT_HANDLE), NULL, 0, NULL, &n, NULL) || n > 0;
}
