// What a resting page asks of Windows. Nothing here changes what the page has in memory, only where Windows keeps it.
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <psapi.h>

// The inside of a free range: its pages leave RAM at once, without being compressed or written to disk first.
void pagehost_discard(unsigned long long *at, size_t n) {
    UINT_PTR from = ((UINT_PTR)at + 4095) & ~(UINT_PTR)4095, to = ((UINT_PTR)(at + n)) & ~(UINT_PTR)4095;
    if (to > from) DiscardVirtualMemory((void *)from, to - from);
}

// Gives back what the allocator keeps for later.
int pagehost_give_back(void) {
    HEAP_OPTIMIZE_RESOURCES_INFORMATION all = { HEAP_OPTIMIZE_RESOURCES_CURRENT_VERSION, 0 };
    int ok = HeapSetInformation(NULL, HeapOptimizeResources, &all, sizeof all) != 0;
    HeapCompact(GetProcessHeap(), 0);
    return ok;
}

// A sleeping page is the first whose memory goes, and runs on the slow cores.
int pagehost_sleep(int on) {
    MEMORY_PRIORITY_INFORMATION memory = { on ? MEMORY_PRIORITY_VERY_LOW : MEMORY_PRIORITY_NORMAL };
    PROCESS_POWER_THROTTLING_STATE power = { PROCESS_POWER_THROTTLING_CURRENT_VERSION, PROCESS_POWER_THROTTLING_EXECUTION_SPEED, on ? PROCESS_POWER_THROTTLING_EXECUTION_SPEED : 0 };
    HANDLE self = GetCurrentProcess();
    SetProcessInformation(self, ProcessMemoryPriority, &memory, sizeof memory);
    SetProcessInformation(self, ProcessPowerThrottling, &power, sizeof power);
    SetPriorityClass(self, on ? BELOW_NORMAL_PRIORITY_CLASS : ABOVE_NORMAL_PRIORITY_CLASS);
    return !on || K32EmptyWorkingSet(self) != 0;
}
