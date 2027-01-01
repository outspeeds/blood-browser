"""Memory and processor time of a program and everything it started, read from Windows. All sizes in MB:

  held       its own memory that exists somewhere: in RAM, set aside by Windows, compressed or in the page file
  ram        the part in its working set, which is what Task Manager shows
  committed  everything it has asked for and not given back, used or not

Pages shared between processes (program files, shared pictures) are in none of them, so nothing counts twice.
`machine` is the memory promised to all programs together, which does include shared memory."""
import ctypes as C
import time
from ctypes import wintypes as W

MB = 2 ** 20
PAGE = 4096


class PMC(C.Structure):
    _fields_ = [('cb', W.DWORD), ('pf', W.DWORD)] + [(n, C.c_size_t) for n in 'pws ws qpp qp qnp qn pagefile ppagefile priv'.split()]


class MBI(C.Structure):
    _fields_ = [('base', C.c_size_t), ('alloc', C.c_size_t), ('aprot', W.DWORD), ('part', W.WORD), ('size', C.c_size_t), ('state', W.DWORD), ('prot', W.DWORD), ('type', W.DWORD)]


class PERF(C.Structure):
    _fields_ = [('cb', W.DWORD)] + [(n, C.c_size_t) for n in 'commit limit peak total available cache kernel kpaged knonpaged page'.split()] + [(n, W.DWORD) for n in ('handles', 'processes', 'threads')]


class ENTRY(C.Structure):
    _fields_ = [('size', W.DWORD), ('usage', W.DWORD), ('pid', W.DWORD), ('heap', C.c_size_t), ('module', W.DWORD), ('threads', W.DWORD), ('parent', W.DWORD), ('pri', W.LONG), ('flags', W.DWORD), ('exe', W.WCHAR * 260)]


psapi = C.WinDLL('psapi', use_last_error=True)
kernel = C.WinDLL('kernel32', use_last_error=True)
psapi.GetProcessMemoryInfo.argtypes = [W.HANDLE, C.c_void_p, W.DWORD]
psapi.QueryWorkingSetEx.argtypes = [W.HANDLE, C.c_void_p, W.DWORD]
psapi.GetPerformanceInfo.argtypes = [C.c_void_p, W.DWORD]
kernel.VirtualQueryEx.argtypes = [W.HANDLE, C.c_void_p, C.c_void_p, C.c_size_t]
kernel.VirtualQueryEx.restype = C.c_size_t
kernel.OpenProcess.argtypes = [W.DWORD, W.BOOL, W.DWORD]
kernel.OpenProcess.restype = W.HANDLE
kernel.CloseHandle.argtypes = [W.HANDLE]
kernel.TerminateProcess.argtypes = [W.HANDLE, W.UINT]
kernel.GetProcessTimes.argtypes = [W.HANDLE] + [C.c_void_p] * 4
kernel.CreateToolhelp32Snapshot.restype = W.HANDLE
kernel.Process32FirstW.argtypes = kernel.Process32NextW.argtypes = [W.HANDLE, C.c_void_p]


def family(pids):
    """These processes and all they started, parents first."""
    snap, e, kids = kernel.CreateToolhelp32Snapshot(2, 0), ENTRY(), {}
    e.size = C.sizeof(e)
    more = kernel.Process32FirstW(snap, C.byref(e))
    while more:
        kids.setdefault(e.parent, []).append(e.pid)
        more = kernel.Process32NextW(snap, C.byref(e))
    kernel.CloseHandle(snap)
    out = list(pids)
    for p in out: out += [k for k in kids.get(p, []) if k not in out]
    return out


def look(pid):
    h = kernel.OpenProcess(0x0410, False, pid)
    if not h: raise C.WinError(C.get_last_error())
    try:
        at, m, out = 0, MBI(), {'held': 0, 'ram': 0}
        while kernel.VirtualQueryEx(h, at, C.byref(m), C.sizeof(m)):
            at = m.base + m.size
            # Only what is in use, and not the pages that stop a program from running past the end of a stack.
            if m.state != 0x1000 or m.prot & 0x101: continue
            n = m.size // PAGE
            a = (C.c_uint64 * (2 * n))()
            a[::2] = range(m.base, at, PAGE)
            if not psapi.QueryWorkingSetEx(h, a, C.sizeof(a)): continue
            for v in a[1::2]:
                if v & 1:
                    if not v >> 15 & 1: out['ram'] += PAGE; out['held'] += PAGE
                elif m.type == 0x20000 and v >> 22 & 3 in (1, 2): out['held'] += PAGE
        c = PMC()
        c.cb = C.sizeof(c)
        if not psapi.GetProcessMemoryInfo(h, C.byref(c), c.cb): raise C.WinError(C.get_last_error())
        return {'held': out['held'] / MB, 'ram': out['ram'] / MB, 'committed': c.priv / MB}
    finally: kernel.CloseHandle(h)


def total(pids):
    """All of them together. Windows lets nobody read a process that is just ending, so one that can't be read gets a moment
    to go. If it stays, that is an error: nothing is left out."""
    t, n = {'held': 0, 'ram': 0, 'committed': 0}, 0
    for pid in family(pids):
        for patience in range(20):
            try: m = look(pid)
            except OSError:
                if pid not in family(pids): m = None; break
                if patience == 19: raise
                time.sleep(.1)
            else: break
        if not m: continue
        n += 1
        for k in t: t[k] += m[k]
    return {**t, 'processes': n}


def machine():
    i = PERF()
    i.cb = C.sizeof(i)
    psapi.GetPerformanceInfo(C.byref(i), i.cb)
    return i.commit * i.page / MB


def worked(pids):
    """Processor time used so far, in seconds, over all cores."""
    s = 0
    for pid in family(pids):
        h = kernel.OpenProcess(0x1000, False, pid)
        if not h: continue
        t = [C.c_uint64() for _ in range(4)]
        if kernel.GetProcessTimes(h, *[C.byref(x) for x in t]): s += t[2].value + t[3].value
        kernel.CloseHandle(h)
    return s / 1e7


def end(pids):
    for pid in reversed(family(pids)):
        h = kernel.OpenProcess(1, False, pid)
        if h: kernel.TerminateProcess(h, 1); kernel.CloseHandle(h)
