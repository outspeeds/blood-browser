// A page somebody is looking at goes ahead of background jobs such as a compiler.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

int pagehost_go_first(void) { return SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS) != 0; }
