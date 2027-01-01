"""Lets pages sleep and looks at them right after waking and 2 s later: nothing may be missing.

  check-sleep.py pagehost.exe [seconds asleep]

The sleep is longer than the 30 s a request may take, because what wakes a page must not count on the last one's time.
"""
import os
import struct
import subprocess
import sys
import time
import urllib.parse

IDLE, OPEN, REDRAW, TYPE, SLEEP = 0, 1, 10, 9, 11
PAGE = """<!doctype html><title>-</title><body style="font:20px %s"><p>Words in a system font, and some <b>bold</b> and <i>slanted</i> ones.</p>
<input id=i autofocus style="font:20px %s"><script>i.focus(); var kept = { n: 41 };
setInterval(function () { document.title = i.value + ',' + (kept.n + 1) + ',' + document.activeElement.id }, 50)</script>"""
FONTS = ['Verdana', 'Georgia', 'Segoe UI', 'Arial', 'Consolas']


class Page:
    def __init__(self, exe, font):
        self.font, self.picture = font, b''
        self.p = subprocess.Popen([exe, 'serve'], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.ask(OPEN, 'data:text/html,' + urllib.parse.quote(PAGE % (font, font)))

    def read(self, n):
        b = b''
        while len(b) < n:
            x = self.p.stdout.read(n - len(b))
            if not x:
                raise SystemExit('the engine ended with code %s' % self.p.wait())
            b += x
        return b

    def ask(self, op, text=''):
        t = text.encode()
        self.p.stdin.write(struct.pack('<8I', op, 640, 240, 96, 0, 0, 0, len(t)) + t)
        self.p.stdin.flush()
        w, h, flags, url, title, note = struct.unpack('<6I', self.read(24))
        self.read(url)
        self.title = self.read(title).decode()
        self.read(note)
        if w:
            self.picture = self.read(w * h * 4)
        return not flags & 4

    def go_on(self, seconds):
        end = time.time() + seconds
        while time.time() < end:
            self.ask(IDLE)
            time.sleep(.02)

    def look(self):
        self.ask(REDRAW)
        return self.picture

    def both(self):
        """The pictures of the next second: the caret blinks, so there are two."""
        seen, end = [], time.time() + 1.3
        while time.time() < end:
            if self.look() not in seen:
                seen.append(self.picture)
            time.sleep(.05)
        return seen


def box(a, b):
    """Where two pictures differ, as left, top, right and bottom."""
    at = [i // 4 for i in range(0, len(a), 4) if a[i:i + 4] != b[i:i + 4]]
    return (min(i % 640 for i in at), at[0] // 640, max(i % 640 for i in at) + 1, at[-1] // 640 + 1) if at else None


exe, asleep = os.path.abspath(sys.argv[1]), float(sys.argv[2]) if len(sys.argv) > 2 else 35
pages = [Page(exe, f) for f in FONTS]
for p in pages:
    p.go_on(2)
    p.ask(TYPE, 'half a sente')
    p.go_on(.5)
    p.before, p.said = p.both(), p.title
    caret = box(*p.before) if len(p.before) == 2 else None
    if not caret or caret[2] - caret[0] > 3 or caret[3] - caret[1] > 40:
        raise SystemExit('%s: more than a caret changes by itself: %d pictures, %s' % (p.font, len(p.before), caret))
    if p.said != 'half a sente,42,i' or len(set(p.picture[i:i + 4] for i in range(0, len(p.picture), 4))) < 8:
        raise SystemExit('%s: the page was not ready to sleep: %r' % (p.font, p.said))
bad = []
for turn in range(2):
    for p in pages:
        p.ask(SLEEP)
    time.sleep(asleep if turn == 0 else 1)
    for p in pages:
        t = time.time()
        now = p.look()
        ms = (time.time() - t) * 1000
        p.go_on(2)
        later = p.both()
        at_once, after = now in p.before, sorted(later) == sorted(p.before)
        ok = at_once and after and p.title == p.said
        print('%-10s woke and drew in %.0f ms: %s' % (p.font, ms, 'the same' if ok else 'DIFFERENT, at once %s, later %s, state %r' % (at_once, after, p.title)))
        if not ok:
            bad.append(p.font)
for p in pages:
    p.p.stdin.close()
if bad:
    raise SystemExit('sleeping changed ' + ', '.join(bad))
