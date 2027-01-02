#!/usr/bin/env python3
"""Uses real pages the way a person does, through `pagehost serve`, and writes down what goes wrong. Windows only.

    python tests/robust/walk.py PAGEHOST.EXE OUT_DIR [--pages FILE] [--only TEXT] [--jobs N] [--soak SECONDS]
    python tests/robust/walk.py PAGEHOST.EXE OUT_DIR --replay OUT_DIR/NAME.json

Each page gets an engine of its own with at most 1.5 GB. The walk opens the page, moves the mouse, scrolls,
clicks empty spots, resizes, goes back and forward, reloads, and then leaves the page alone to see whether it
grows. It never types, and it only clicks where the picture is one plain colour. A page that went wrong leaves
its requests behind for --replay. Exits with 1 if an engine crashed or stopped answering.
"""
import argparse, collections, ctypes as C, json, os, queue, random, re, struct, subprocess, sys, threading, time
from ctypes import wintypes as W

IDLE, OPEN, CLICK, HOVER, WHEEL, BACK, FORWARD, RELOAD, REDRAW, SCROLL_TO = 0, 1, 2, 3, 4, 6, 7, 8, 10, 20
NAMES = {0: 'idle', 1: 'open', 2: 'click', 3: 'hover', 4: 'wheel', 6: 'back', 7: 'forward', 8: 'reload', 10: 'redraw', 20: 'scroll-to'}
MB = 2 ** 20
SLOW = 2.0
STUCK = 60.0
START = 'https://example.com/'

kernel = C.WinDLL('kernel32', use_last_error=True)
psapi = C.WinDLL('psapi')


class Counters(C.Structure):
    _fields_ = [('cb', W.DWORD), ('faults', W.DWORD)] + [(n, C.c_size_t) for n in
        'peak_ws ws peak_paged paged peak_nonpaged nonpaged pagefile peak_pagefile private'.split()]


class Basic(C.Structure):
    _fields_ = [('process_time', C.c_int64), ('job_time', C.c_int64), ('flags', W.DWORD), ('min_ws', C.c_size_t),
        ('max_ws', C.c_size_t), ('processes', W.DWORD), ('affinity', C.c_size_t), ('priority', W.DWORD), ('scheduling', W.DWORD)]


class Limits(C.Structure):
    _fields_ = [('basic', Basic), ('io', C.c_uint64 * 6), ('process_memory', C.c_size_t), ('job_memory', C.c_size_t),
        ('peak_process', C.c_size_t), ('peak_job', C.c_size_t)]


psapi.GetProcessMemoryInfo.argtypes = [W.HANDLE, C.c_void_p, W.DWORD]
kernel.CreateJobObjectW.restype = W.HANDLE
kernel.CreateJobObjectW.argtypes = [C.c_void_p, W.LPCWSTR]
kernel.SetInformationJobObject.argtypes = [W.HANDLE, C.c_int, C.c_void_p, W.DWORD]
kernel.AssignProcessToJobObject.argtypes = [W.HANDLE, W.HANDLE]
kernel.CloseHandle.argtypes = [W.HANDLE]
kernel.QueryInformationJobObject.argtypes = [W.HANDLE, C.c_int, C.c_void_p, W.DWORD, C.c_void_p]
kernel.OpenProcess.restype = W.HANDLE


class Gone(Exception):
    """The engine ended or stopped answering."""


class Engine:
    def __init__(self, exe, limit_mb):
        self.job = kernel.CreateJobObjectW(None, None)
        limits = Limits()
        limits.basic.flags = 0x2000 | 0x100  # end with this script, and a limit for each process
        limits.process_memory = limit_mb * MB
        if not kernel.SetInformationJobObject(self.job, 9, C.byref(limits), C.sizeof(limits)):
            raise C.WinError(C.get_last_error())
        self.p = subprocess.Popen([exe, 'serve'], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                  creationflags=0x08000000 | 0x00004000)  # no window, below normal priority
        if not kernel.AssignProcessToJobObject(self.job, int(self.p._handle)):
            raise C.WinError(C.get_last_error())
        self.chunks = queue.Queue()
        self.buf = bytearray()
        self.said = collections.deque(maxlen=200)
        self.size = (1083, 789, 96)
        self.new_format = None
        self.picture = None
        self.sent = []
        self.began = time.time()
        self.slow = []
        threading.Thread(target=self._read, daemon=True).start()
        self.listener = threading.Thread(target=self._listen, daemon=True)
        self.listener.start()

    def _read(self):
        while True:
            try:
                b = os.read(self.p.stdout.fileno(), 1 << 20)
            except (OSError, ValueError):
                b = b''
            self.chunks.put(b)
            if not b:
                return

    def _listen(self):
        for line in self.p.stderr:
            self.said.append(line.decode('utf-8', 'replace').rstrip())

    def _need(self, n, until):
        while len(self.buf) < n:
            try:
                b = self.chunks.get(timeout=max(0.001, until - time.time()))
            except queue.Empty:
                raise Gone('stuck')
            if not b:
                self.p.wait(10)
                raise Gone('crash')
            self.buf += b

    def _take(self, n):
        out = bytes(self.buf[:n])
        del self.buf[:n]
        return out

    def members(self):
        """Handles of the engine's processes. A locked engine keeps its page in a child."""
        ids = (C.c_size_t * 65)()
        kernel.QueryInformationJobObject(self.job, 3, ids, C.sizeof(ids), None)
        found = [kernel.OpenProcess(0x1000, False, ids[1 + i]) for i in range(ids[0] >> 32)]
        return [h for h in found if h]

    def memory(self):
        """MB in all of its processes: now, and the most one of them had."""
        now = 0
        for h in self.members():
            m = Counters()
            m.cb = C.sizeof(m)
            if psapi.GetProcessMemoryInfo(h, C.byref(m), m.cb):
                now += m.private
            kernel.CloseHandle(h)
        limits = Limits()
        kernel.QueryInformationJobObject(self.job, 9, C.byref(limits), C.sizeof(limits), None)
        return now / MB, limits.peak_process / MB

    def cpu(self):
        t = (C.c_uint64 * 8)()
        kernel.QueryInformationJobObject(self.job, 1, t, 48, None)
        return (t[0] + t[1]) / 1e7

    def call(self, op, x=0, y=0, amount=0, text=''):
        """One request and its answer: (flags, url, title, error, whether something was painted)."""
        if op == SCROLL_TO and not self.new_format:
            op = WHEEL
        w, h, dpi = self.size
        raw = text.encode()
        self.sent.append([round(time.time() - self.began, 3), op, w, h, dpi, x, y, amount, text])
        cpu, at = self.cpu(), time.time()
        try:
            self.p.stdin.write(struct.pack('<4I3iI', op, w, h, dpi, int(x), int(y), int(amount), len(raw)) + raw)
            self.p.stdin.flush()
        except OSError:
            self.p.wait(10)
            raise Gone('crash')
        until = at + STUCK
        if self.new_format is None:
            # Older engines answer with 6 words, newer ones with 16. Only one of them fits the length of a whole answer.
            self._need(24, until)
            while True:
                six = struct.unpack_from('<6I', self.buf)
                if len(self.buf) == 64 + six[0]:
                    self.new_format = True
                elif len(self.buf) == 24 + sum(six[3:]) + six[0] * six[1] * 4:
                    self.new_format = False
                if self.new_format is not None:
                    break
                self._need(len(self.buf) + 1, until)
        if self.new_format:
            self._need(64, until)
            head = struct.unpack_from('<16I', self.buf)
            self._need(64 + head[0], until)
            self._take(64)
            body = self._take(head[0])
            flags, lengths, painted = head[1], head[12:15], head[9] + head[10] > 0
            if op == REDRAW:
                self.picture = None
        else:
            self._need(24, until)
            head = struct.unpack_from('<6I', self.buf)
            size = sum(head[3:6]) + head[0] * head[1] * 4
            self._need(24 + size, until)
            self._take(24)
            body = self._take(size)
            flags, lengths, painted = head[2], head[3:6], head[0] > 0
            if painted:
                self.picture = (head[0], head[1], body[sum(lengths):])
        took = time.time() - at
        if took > SLOW:
            self.slow.append({'op': NAMES.get(op, op), 'request': len(self.sent) - 1, 'seconds': round(took, 2), 'cpu': round(self.cpu() - cpu, 2)})
        texts, i = [], 0
        for n in lengths:
            texts.append(body[i:i + n].decode('utf-8', 'replace'))
            i += n
        return flags, *texts, painted

    def close(self):
        code = self.p.poll()
        try:
            self.p.stdin.close()
        except OSError:
            pass
        if code is None:
            try:
                self.p.wait(3)
            except subprocess.TimeoutExpired:
                self.p.kill()
                self.p.wait()
        kernel.CloseHandle(self.job)


def rest(e, seconds, pause=0.016):
    """Lets the page run as an idle window does. Gives (answer, steps, painted, slowest)."""
    end, steps, painted, spent, got = time.time() + seconds, 0, 0, 0.0, None
    while time.time() < end or got is None:
        at = time.time()
        got = e.call(IDLE)
        spent += time.time() - at
        steps += 1
        painted += got[4]
        time.sleep(pause)
    return got, steps, painted, spent


def settle(e, longest=30.0):
    end = time.time() + longest
    while time.time() < end:
        got = rest(e, 0.3)[0]
        if not got[0] & 4:
            break
    return rest(e, 2)[0]


def empty_spot(e, rng):
    """A place whose surroundings are one plain colour: no text, button or field there to set off."""
    if e.picture is None:
        return None
    w, h, px = e.picture
    if w < 120 or h < 60 or len(px) != w * h * 4:
        return None
    for _ in range(300):
        x, y = rng.choice([rng.randrange(0, w // 10 + 1), rng.randrange(w - w // 10 - 60, w - 60)]), rng.randrange(0, h - 40)
        row = px[(y * w + x) * 4:(y * w + x + 60) * 4]
        if row == row[:4] * 60 and all(px[((y + i) * w + x) * 4:((y + i) * w + x + 60) * 4] == row for i in range(4, 40, 4)):
            return x + 30, y + 20
    return None


def stroll(e, rng, moves):
    w, h, _ = e.size
    x, y = rng.randrange(w), rng.randrange(h)
    for i in range(moves):
        if i % 12 == 0:
            tx, ty = rng.randrange(w), rng.randrange(h)
        x, y = x + (tx - x) // 3, y + (ty - y) // 3
        e.call(HOVER, x, y)
        if i % 3 == 0:
            e.call(IDLE)


def walk(e, url, soak, out):
    rng = random.Random(url)
    e.call(IDLE)
    e.call(OPEN, text=START)
    settle(e, 10)
    got = e.call(OPEN, text=url)
    out['error'] = got[3]
    stroll(e, rng, 20)  # the mouse doesn't wait for the page
    got = settle(e)
    out.update(title=got[2], error=out['error'] or got[3], url=got[1])
    stroll(e, rng, 60)
    w, h, _ = e.size
    for i in range(40):
        e.call(WHEEL, w // 2, h // 2, 240 if i < 30 else -400)
        e.call(HOVER, rng.randrange(w), rng.randrange(h))
        e.call(IDLE)
    for _ in range(3):
        spot = empty_spot(e, rng)
        if spot:
            e.call(CLICK, *spot)
            e.call(IDLE)
            out['clicks'] = out.get('clicks', 0) + 1
    for size in [(420, 700, 96), (1920, 1080, 96), (1200, 800, 144), (60, 40, 96), (1, 1, 96), (800, 2000, 192), (1083, 789, 96)]:
        e.size = size
        e.call(REDRAW)
        stroll(e, rng, 4)
    out['memory_after_walk'] = round(e.memory()[0])
    e.call(BACK)
    settle(e, 8)
    e.call(FORWARD)
    stroll(e, rng, 10)
    settle(e, 15)
    stroll(e, rng, 20)
    e.call(RELOAD)
    stroll(e, rng, 10)
    settle(e)
    stroll(e, rng, 20)
    for _ in range(10):
        e.call(WHEEL, w // 2, h // 2, 300)
    # Left alone. Growth counts from a quarter of the way, after what it still had to load.
    series, steps, painted, spent, began, cpu = [], 0, 0, 0.0, time.time(), e.cpu()
    while time.time() - began < soak:
        _, n, p, s = rest(e, min(5, soak))
        steps, painted, spent = steps + n, painted + p, spent + s
        series.append(round(e.memory()[0], 1))
    if series:
        quarter = series[len(series) // 4]
        out.update(memory=series, growth=round(series[-1] - quarter, 1), idle_ms=round(spent / steps * 1000, 1),
                   idle_painted=painted, idle_steps=steps, idle_cpu=round((e.cpu() - cpu) / (time.time() - began), 2))


def replay(e, sent, out):
    """The same requests, at about the same moments."""
    for at, op, w, h, dpi, x, y, amount, text in sent:
        e.size = (w, h, dpi)
        time.sleep(max(0, min(at - (time.time() - e.began), 1)))
        e.call(op, x, y, amount, text)


def run(exe, url, a, sent=None):
    out = {'page': url, 'result': 'ok'}
    e = Engine(exe, a.limit)
    try:
        if sent:
            replay(e, sent, out)
        else:
            walk(e, url, a.soak, out)
    except Gone as why:
        out['result'] = str(why)
        if str(why) == 'crash':
            e.listener.join(2)
            code = e.p.returncode
            out['exit'] = f'{code & 0xffffffff:#x}' if code is not None else None
    out.update(requests=len(e.sent), slow=e.slow, peak=round(e.memory()[1]), said=list(e.said)[-40:], seconds=round(time.time() - e.began))
    if out['result'] != 'ok':
        op = e.sent[-1]
        out['last'] = f'{NAMES.get(op[1], op[1])} at {op[5]},{op[6]} in {op[2]}x{op[3]}'
    e.close()
    if out['result'] != 'ok' or e.slow:
        name = re.sub(r'[^a-z0-9]+', '-', url.lower().split('//')[-1]).strip('-')[:60]
        with open(os.path.join(a.out, name + '.json'), 'w') as f:
            json.dump({'url': url, 'sent': e.sent}, f)
    return out


def free_mb():
    class Status(C.Structure):
        _fields_ = [('n', W.DWORD), ('load', W.DWORD)] + [(x, C.c_uint64) for x in 'total free page_total page_free v_total v_free ext'.split()]
    s = Status()
    s.n = C.sizeof(s)
    kernel.GlobalMemoryStatusEx(C.byref(s))
    return s.free // MB


def main():
    p = argparse.ArgumentParser()
    p.add_argument('exe')
    p.add_argument('out')
    p.add_argument('--pages', default=os.path.join(os.path.dirname(os.path.abspath(__file__)), 'pages.txt'))
    p.add_argument('--only', default='')
    p.add_argument('--jobs', type=int, default=1, choices=[1, 2, 3])
    p.add_argument('--soak', type=int, default=120)
    p.add_argument('--limit', type=int, default=1536, help='MB for each engine')
    p.add_argument('--replay')
    a = p.parse_args()
    exe = os.path.abspath(a.exe)
    os.makedirs(a.out, exist_ok=True)
    if a.replay:
        saved = json.load(open(a.replay))
        out = run(exe, saved['url'], a, saved['sent'])
        print(json.dumps(out, indent=1))
        sys.exit(out['result'] != 'ok')
    todo = queue.Queue()
    for line in open(a.pages):
        url = line.split('#')[0].strip() if line.startswith('#') else line.strip()
        if url and a.only in url:
            todo.put(url)
    lock, results = threading.Lock(), []

    def work():
        while True:
            try:
                url = todo.get_nowait()
            except queue.Empty:
                return
            while free_mb() < 700:
                time.sleep(5)
            out = run(exe, url, a)
            with lock:
                results.append(out)
                with open(os.path.join(a.out, 'walk.jsonl'), 'a', encoding='utf-8') as f:
                    f.write(json.dumps(out) + '\n')
                print(f"{out['result']:5} {url} {out.get('exit', '')} {out.get('last', '')} peak {out['peak']} MB, growth {out.get('growth', '-')} MB, "
                      f"idle {out.get('idle_ms', '-')} ms, slow {[(s['op'], s['seconds'], s['cpu']) for s in out['slow']][:6]} {out.get('error') or ''}".encode('ascii', 'replace').decode(), flush=True)

    threads = [threading.Thread(target=work) for _ in range(a.jobs)]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    bad = [r for r in results if r['result'] != 'ok']
    print(f"{len(results)} pages, {len(bad)} crashed or stuck, {sum(bool(r['slow']) for r in results)} with an answer over {SLOW:.0f} s, "
          f"{sum(r.get('growth', 0) > 20 for r in results)} that grew more than 20 MB at rest")
    sys.exit(bool(bad))


if __name__ == '__main__':
    main()
