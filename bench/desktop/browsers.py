"""The two browsers behind the same few questions: start, load a page, scroll, click, open many tabs."""
import ctypes, json, msvcrt, os, shutil, struct, subprocess, tempfile, time
from ctypes import wintypes
from websockets.sync.client import connect
import winmem

W, H = 1280, 720
CHROME = [os.path.join(os.environ.get(v, ''), 'Google/Chrome/Application/chrome.exe') for v in ('ProgramFiles', 'ProgramFiles(x86)', 'LOCALAPPDATA')]
# Chrome without a window, with a profile of its own. Its updates and other work that has nothing to do with the page are off,
# which can only help it. The sandbox and everything else stay as they are.
CALM = ['--headless=new', '--no-first-run', '--no-default-browser-check', '--disable-extensions', '--disable-background-networking', '--disable-sync', '--disable-component-update', '--hide-scrollbars']
OPEN, CLICK, WHEEL, REDRAW, SLEEP, SCROLL_TO = 1, 2, 4, 10, 11, 20


def loaded(picture, done, t):
    """A page is finished when its own work is done and there is something to see. Chrome often has the first before the second."""
    return {'picture': picture, 'finished': max(picture, done['at'] - t), 'view': done['view']}


class Page:
    """One of our page processes. It speaks either of two answer formats: a whole picture, or strips the window scrolls by itself."""
    def __init__(self, exe, strips=None):
        self.p = subprocess.Popen([exe, 'serve'], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        self.strips, self.have, self.rows = strips, set(), 256
        self.y = self.room = 0
        self.px, self.new, self.loading, self.more, self.error = b'', set(), False, False, ''

    def read(self, n):
        b = self.p.stdout.read(n)
        if len(b) < n: raise EOFError('the engine ended with code %s' % self.p.wait())
        return b

    def send(self, op, amount=0, text='', x=W // 2, y=H // 2):
        t = text.encode()
        self.p.stdin.write(struct.pack('<6IiI', op, W, H, 96, x, y, amount, len(t)) + t)
        self.p.stdin.flush()

    def ask(self, op, amount=0, text='', x=W // 2, y=H // 2):
        """Sends one request and takes in its answer. `px` is what was drawn for it, `new` which strips that was."""
        self.send(op, amount, text, x, y)
        if not self.strips:
            w, h, f, u, t, e = struct.unpack('<6I', self.read(24))
            self.error = self.read(u + t + e)[u + t:].decode()
            self.px, self.loading, self.more = self.read(w * h * 4) if w else b'', f & 4 != 0, False
            return
        size, f, w, h, y, room, rows, lo, hi, strips, parts, places, u, t, e, _ = struct.unpack('<4I2i10I', self.read(64))
        b = self.read(size)
        self.error, self.loading, self.more = b[u + t:u + t + e].decode(), f & 4 != 0, f & 8 != 0
        self.new, self.px = set(), b''
        if not w: return
        self.y, self.room, self.rows = y, room, rows
        if f & 32: self.have.clear()
        at = u + t + e + parts * 28 + places * 20
        self.new = {struct.unpack_from('<I', b, at + i * 8)[0] for i in range(strips)}
        self.have = {k for k in self.have | self.new if lo <= k < hi}
        self.px = b[at + strips * 8:]

    def view(self, y=None):
        """The strips it takes to fill the view."""
        y = self.y if y is None else y
        return set(range(y // self.rows, -(-min(y + H, self.room + H) // self.rows)))

    def close(self):
        try: self.p.stdin.close(); self.p.wait(3)
        except (OSError, subprocess.TimeoutExpired): winmem.end([self.p.pid]); self.p.wait()


class Ours:
    def __init__(self, exe):
        self.exe = os.path.abspath(exe)
        self.strips = self.speaks_strips()

    def speaks_strips(self):
        """Which answer format it uses, told from the length of a first answer. That start isn't counted."""
        p = Page(self.exe)
        try:
            p.send(0)
            h, n, seen, calm = msvcrt.get_osfhandle(p.p.stdout.fileno()), wintypes.DWORD(), 0, 0
            end = time.time() + 30
            while calm < 20 and time.time() < end:
                winmem.kernel.PeekNamedPipe(wintypes.HANDLE(h), None, 0, None, ctypes.byref(n), None)
                calm = calm + 1 if n.value == seen and seen else 0
                seen = n.value
                time.sleep(.01)
            b = p.read(min(seen, 64))
            if seen >= 64 and 64 + struct.unpack_from('<I', b)[0] == seen: return True
            w, h, _, *texts = struct.unpack_from('<6I', b)
            # A whole picture doesn't fit in the pipe, so a first answer with one is the old format too.
            if w or 24 + sum(texts) == seen: return False
            raise RuntimeError('an answer of %d bytes in a format this test does not know' % seen)
        finally: winmem.end([p.p.pid]); p.p.wait()

    def page(self): return Page(self.exe, self.strips)

    def start(self, site):
        t = time.perf_counter()
        p = self.page()
        try:
            p.ask(0)
            return {'ready': time.perf_counter() - t}
        finally: p.close()

    def start_small(self, site):
        url, mark = site.url('small')
        t = time.perf_counter()
        p = self.page()
        try: return {'small': self.follow(p, url, mark, site, t)['picture']}
        finally: p.close()

    def load(self, site, path):
        """Opens the page in a process that is ready and waiting, as the window does."""
        p = self.page()
        try:
            p.ask(0)
            time.sleep(.3)
            url, mark = site.url(path)
            return self.follow(p, url, mark, site, time.perf_counter())
        finally: p.close()

    def follow(self, p, url, mark, site, t, most=60):
        """Asks for news as often as the window does. A picture counts once it has 16 different colours, which plain blocks
        don't have and smoothed letters do."""
        pictures, done = [], None
        p.ask(OPEN, text=url)
        while True:
            now = time.perf_counter() - t
            if p.error: raise RuntimeError(p.error)
            if p.px and len(pictures) < 100 and (not pictures or pictures[-1][1] != p.px): pictures.append((now, p.px))
            done = done or site.mark(mark)
            if done and pictures and now > done['at'] - t + .3: break
            if now > most: raise RuntimeError('no %s after %d s' % ('picture' if done else 'end', most))
            time.sleep(.001)
            p.ask(0)
        first = next((at for at, px in pictures if len(set(memoryview(px[:len(px) // 4 * 4]).cast('I'))) >= 16), None)
        if first is None: raise RuntimeError('no useful picture')
        return loaded(first, done, t)

    def settle(self, p, most=8):
        end, calm = time.time() + most, 0
        while time.time() < end and calm < 30:
            p.ask(0)
            calm = 0 if p.px or p.more or p.loading else calm + 1
            time.sleep(.005)

    def scroll(self, site, path, steps):
        p = self.page()
        try:
            url, mark = site.url(path)
            self.follow(p, url, mark, site, time.perf_counter())
            self.settle(p)
            times, before = [], winmem.worked([p.p.pid])
            for i in range(steps):
                t = time.perf_counter()
                if p.strips:
                    y = min(120 * (i + 1), p.room)
                    p.ask(SCROLL_TO, y)
                    self.until(lambda: p.view(y) <= p.have, p, t)
                else:
                    p.ask(WHEEL, 120)
                    self.until(lambda: p.px, p, t)
                times.append(time.perf_counter() - t)
            return {'step': times, 'work': (winmem.worked([p.p.pid]) - before) / steps}
        finally: p.close()

    def until(self, good, p, t):
        while not good():
            if time.perf_counter() - t > 10: raise RuntimeError('nothing drawn after 10 s')
            p.ask(0)

    def click(self, site, path, times):
        p = self.page()
        try:
            url, mark = site.url(path)
            self.follow(p, url, mark, site, time.perf_counter())
            self.settle(p)
            out, before = [], winmem.worked([p.p.pid])
            for _ in range(times):
                t = time.perf_counter()
                p.ask(CLICK, x=100, y=100)
                if p.strips:
                    got = set(p.new)
                    while not p.view() <= got:
                        self.until(lambda: p.new or time.perf_counter() - t > 10, p, t)
                        got |= p.new
                        p.new = set()
                else: self.until(lambda: p.px, p, t)
                out.append(time.perf_counter() - t)
            return {'click': out, 'work': (winmem.worked([p.p.pid]) - before) / times}
        finally: p.close()

    def script(self, site, path, name, query='', most=120):
        """Opens a page that measures itself, and returns what it says."""
        p = self.page()
        try:
            url, mark = site.url(path, query=query)
            p.ask(OPEN, text=url)
            t = time.perf_counter()
            while True:
                if p.error: raise RuntimeError(p.error)
                m = site.mark(mark, name)
                if m: return m['value']
                if time.perf_counter() - t > most: raise RuntimeError('not done after %d s' % most)
                time.sleep(.001)
                p.ask(0)
        finally: p.close()

    def tabs(self, site, paths, settle, rest):
        """Memory with all pages open and asked for news, and again with all of them behind an empty tab."""
        base, pages = winmem.machine(), []
        try:
            for i, path in enumerate(paths):
                p = self.page()
                pages.append(p)
                url, mark = site.url(path, host=i)
                p.ask(OPEN, text=url)
                t = time.time()
                while not site.mark(mark):
                    if p.error: raise RuntimeError(p.error)
                    if time.time() - t > 60: raise RuntimeError('tab %d did not finish' % (i + 1))
                    time.sleep(.002)
                    p.ask(0)
            end = time.time() + settle
            while time.time() < end:
                for p in pages: p.ask(0)
                time.sleep(.2)
            out = {'awake': self.memory(pages, base)}
            front = self.page()
            front.ask(0)
            end, awake = time.time() + rest, list(pages)
            while time.time() < end:
                # Asked to sleep, a page that is still at work says so, and the window asks again later.
                for p in awake: p.ask(SLEEP)
                awake = [p for p in awake if p.loading]
                time.sleep(1)
            pages.append(front)
            out['background'] = self.memory(pages, base)
            return out
        finally:
            for p in pages: p.close()

    def memory(self, pages, base): return {**winmem.total([p.p.pid for p in pages]), 'machine': winmem.machine() - base}

    def close(self): pass


class Running:
    """A Chrome that is running, and the line its developer tools listen on."""
    def __init__(self, exe, profile, *more):
        self.port = os.path.join(profile, 'DevToolsActivePort')
        if os.path.exists(self.port): os.remove(self.port)
        self.p = subprocess.Popen([exe, *CALM, '--user-data-dir=' + profile, '--remote-debugging-port=0', *more], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.n, self.events = 0, []
        end = time.time() + 60
        while True:
            try:
                n, path = open(self.port).read().split()
                break
            except (OSError, ValueError): pass
            if time.time() > end: self.close(); raise RuntimeError('Chrome did not start')
            time.sleep(.001)
        self.ws = connect('ws://127.0.0.1:%s%s' % (n, path), max_size=None, compression=None, ping_interval=None)

    def send(self, method, session=None, **params):
        self.n += 1
        self.ws.send(json.dumps({'id': self.n, 'method': method, 'params': params, **({'sessionId': session} if session else {})}))
        return self.n

    def ask(self, method, session=None, **params):
        n = self.send(method, session, **params)
        while True:
            m = json.loads(self.ws.recv(60))
            if m.get('id') == n:
                if 'error' in m: raise RuntimeError(m['error']['message'])
                return m['result']
            if 'method' in m: self.events.append(m)

    def evaluate(self, s, js):
        r = self.ask('Runtime.evaluate', s, expression=js, awaitPromise=True, returnByValue=True)
        if 'exceptionDetails' in r: raise RuntimeError(r['exceptionDetails']['text'])
        return r['result'].get('value')

    def tab(self, ctx=None):
        t = self.ask('Target.createTarget', url='about:blank', **({'browserContextId': ctx} if ctx else {}))['targetId']
        return t, self.attach(t)

    def attach(self, target):
        s = self.ask('Target.attachToTarget', targetId=target, flatten=True)['sessionId']
        self.ask('Emulation.setDeviceMetricsOverride', s, width=W, height=H, deviceScaleFactor=1, mobile=False)
        return s

    def close(self):
        try: self.ask('Browser.close')
        except Exception: pass
        try: self.p.wait(10)
        except subprocess.TimeoutExpired: winmem.end([self.p.pid]); self.p.wait()


class Chrome:
    def __init__(self, exe=None):
        self.exe = exe or next(x for x in CHROME if os.path.exists(x))
        self.dirs = []
        self.starts = self.profile()
        # Two starts that aren't counted: one makes the profile, one finds it. They also tell the version and how much of a window isn't page.
        for _ in range(2):
            c = Running(self.exe, self.starts, '--window-size=%d,%d' % (W, H), 'about:blank')
            self.version = c.ask('Browser.getVersion')['product']
            t = next(t for t in c.ask('Target.getTargets')['targetInfos'] if t['type'] == 'page')
            s = c.ask('Target.attachToTarget', targetId=t['targetId'], flatten=True)['sessionId']
            w, h = c.evaluate(s, '[innerWidth, innerHeight]')
            c.close()
        self.window = '--window-size=%d,%d' % (2 * W - w, 2 * H - h)
        self.warm = self.launch()
        time.sleep(3)
        # With the limit of 60 pictures a second off, or every step would take 16.7 ms, and with the part that tells when a picture was shown.
        self.free = self.launch('--disable-frame-rate-limit', '--disable-gpu-vsync', '--enable-gpu-benchmarking')
        time.sleep(3)

    def profile(self):
        self.dirs.append(tempfile.mkdtemp(prefix='benchmark-'))
        return self.dirs[-1]

    def launch(self, *more): return Running(self.exe, self.profile(), self.window, *more, 'about:blank')

    def start(self, site):
        t = time.perf_counter()
        c = Running(self.exe, self.starts, self.window, 'about:blank')
        try:
            c.ask('Target.getTargets')
            return {'ready': time.perf_counter() - t}
        finally: c.close()

    def start_small(self, site):
        """The page is in the command line, so the tools have no part in opening it. They only read the time of its first picture."""
        url, mark = site.url('small')
        clock = time.time()
        c = Running(self.exe, self.starts, self.window, url)
        try:
            if not site.mark(mark, wait=30): raise RuntimeError('the small page did not finish')
            t = next(t for t in c.ask('Target.getTargets')['targetInfos'] if t['type'] == 'page' and mark in t['url'])
            s = c.ask('Target.attachToTarget', targetId=t['targetId'], flatten=True)['sessionId']
            for _ in range(100):
                at = c.evaluate(s, '(function(){var e=performance.getEntriesByName("first-contentful-paint")[0];return e?performance.timeOrigin+e.startTime:0})()')
                if at: return {'small': at / 1000 - clock}
                time.sleep(.05)
            raise RuntimeError('no picture')
        finally: c.close()

    def load(self, site, path):
        """A tab of a private context that is ready and waiting, in a Chrome that is running: no cache, no open connections."""
        c = self.warm
        ctx = c.ask('Target.createBrowserContext')['browserContextId']
        try:
            _, s = c.tab(ctx)
            c.ask('Page.enable', s)
            c.ask('Page.setLifecycleEventsEnabled', s, enabled=True)
            time.sleep(.3)
            url, mark = site.url(path)
            c.events.clear()
            t = time.perf_counter()
            r = c.ask('Page.navigate', s, url=url)
            if 'errorText' in r: raise RuntimeError(r['errorText'])
            done = site.mark(mark, wait=60)
            if not done: raise RuntimeError('no end after 60 s')
            for _ in range(200):
                c.ask('Target.getTargets')  # Takes in the events that have come.
                # Both clocks are Windows' performance counter.
                for m in c.events:
                    e = m['params']
                    if m['method'] == 'Page.lifecycleEvent' and e['loaderId'] == r['loaderId'] and e['name'] == 'firstContentfulPaint':
                        return loaded(e['timestamp'] - t, done, t)
                time.sleep(.02)
            raise RuntimeError('no picture')
        finally: c.ask('Target.disposeBrowserContext', browserContextId=ctx)

    def ready(self, site, path):
        c = self.free
        t, s = c.tab()
        url, mark = site.url(path)
        c.ask('Page.navigate', s, url=url)
        if not site.mark(mark, wait=60): raise RuntimeError('no end after 60 s')
        time.sleep(1)
        return c, t, s

    def scroll(self, site, path, steps):
        """Scrolls, waits until Chrome says the new picture has been shown, and scrolls on. Parts of it may not be drawn yet."""
        c, t, s = self.ready(site, path)
        try:
            before = winmem.worked([c.p.pid])
            times = c.evaluate(s, '''new Promise(function (done) { var out = []
              function step() { var t = performance.now(); scrollBy(0, 120); chrome.gpuBenchmarking.addSwapCompletionEventListener(function () {
                out.push((performance.now() - t) / 1000); if (out.length < %d) step(); else done(out) }) }
              step() })''' % steps)
            return {'step': times, 'work': (winmem.worked([c.p.pid]) - before) / steps}
        finally: c.ask('Target.closeTarget', targetId=t)

    def click(self, site, path, times):
        """A real click, until Chrome says the picture with its effect has been shown."""
        c, t, s = self.ready(site, path)
        try:
            out, before = [], winmem.worked([c.p.pid])
            for _ in range(times):
                c.evaluate(s, 'window.shown = new Promise(function (r) { addEventListener("click", function () { requestAnimationFrame(function () { chrome.gpuBenchmarking.addSwapCompletionEventListener(r) }) }, { once: true }) }); 0')
                at = time.perf_counter()
                for kind in ('mousePressed', 'mouseReleased'): c.send('Input.dispatchMouseEvent', s, type=kind, x=100, y=100, button='left', clickCount=1)
                c.evaluate(s, 'window.shown.then(function () { return 1 })')
                out.append(time.perf_counter() - at)
            return {'click': out, 'work': (winmem.worked([c.p.pid]) - before) / times}
        finally: c.ask('Target.closeTarget', targetId=t)

    def script(self, site, path, name, query='', most=120):
        c = self.warm
        t, s = c.tab()
        try:
            url, mark = site.url(path, query=query)
            c.ask('Page.navigate', s, url=url)
            m = site.mark(mark, name, wait=most)
            if not m: raise RuntimeError('not done after %d s' % most)
            return m['value']
        finally: c.ask('Target.closeTarget', targetId=t)

    def tabs(self, site, paths, settle, rest):
        """The tools only open the tabs. They aren't attached to any page, which would cost memory and keep it awake."""
        base = winmem.machine()
        c = self.launch()
        try:
            first = next(t for t in c.ask('Target.getTargets')['targetInfos'] if t['type'] == 'page')['targetId']
            for i, path in enumerate(paths):
                url, mark = site.url(path, host=i)
                c.ask('Target.createTarget', url=url)
                if i == 0: c.ask('Target.closeTarget', targetId=first)
                if not site.mark(mark, wait=60): raise RuntimeError('tab %d did not finish' % (i + 1))
            time.sleep(settle)
            out = {'awake': self.memory(c, base)}
            c.ask('Target.createTarget', url='about:blank')
            time.sleep(rest)
            out['background'] = self.memory(c, base)
            return out
        finally: c.close()

    def memory(self, c, base): return {**winmem.total([c.p.pid]), 'machine': winmem.machine() - base}

    def pause(self):
        """Ends the waiting Chromes, which would be in the way of the memory test."""
        self.warm.close(); self.free.close()

    def close(self):
        for c in (self.warm, self.free):
            if c.p.poll() is None: c.close()
        for d in self.dirs:
            for _ in range(20):
                shutil.rmtree(d, ignore_errors=True)
                if not os.path.exists(d): break
                time.sleep(.5)
