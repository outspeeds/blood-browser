"""Lets pages sleep and looks at them right after waking and 2 s later: nothing may be missing.

  check-sleep.py pagehost.exe [seconds asleep]

The sleep is longer than the 30 s a request may take, because what wakes a page must not count on the last one's time.
"""
import base64
import json
import os
import struct
import subprocess
import sys
import time
import urllib.parse

# The requests of pkg/pagehost/wire.blood, daily.blood and ask.blood.
IDLE, OPEN, CLICK, TYPE, REDRAW, SLEEP, SCROLL_TO, FIND, FETCH, ANSWER = 0, 1, 2, 9, 10, 11, 20, 51, 55, 90
LOADING, MORE, FRESH = 4, 8, 32
W, H = 640, 240
PAGE = """<!doctype html><title>-</title><body style="font:20px %s;height:1500px"><p>Words in a system font, and some <b>bold</b> and <i>slanted</i> ones.</p>
<input id=i autofocus style="font:20px %s"><div style="position:fixed;right:0;bottom:0;background:#cde">stays here</div>
<button style="position:absolute;left:0;top:150px;width:90px;height:30px" onclick="said = confirm('Go on?')">ask</button>
<script>i.focus(); var kept = { n: 41 }, said = '';
setInterval(function () { document.title = [i.value, kept.n + 1, document.activeElement.id, scrollY, said].join() }, 50)</script>"""
FONTS = ['Verdana', 'Georgia', 'Segoe UI', 'Arial', 'Consolas']
FILE = bytes(range(256)) * 2500


class Page:
    """What the window does with a page's answers: it keeps strips of the page and the parts on top of them."""

    def __init__(self, exe, font):
        self.font, self.strips, self.parts, self.notes, self.y = font, {}, [], [], 0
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

    def ask(self, op, text='', x=0, y=0, amount=0):
        t = text.encode()
        self.p.stdin.write(struct.pack('<4I3iI', op, W, H, 96, x, y, amount, len(t)) + t)
        self.p.stdin.flush()
        size, self.flags, w, h, top, _, self.rows, _, _, strips, parts, places, url, title, note, _ = struct.unpack('<4I2i10I', self.read(64))
        b = self.read(size)
        at = url + title + note
        self.title, note = b[url:url + title].decode(), b[url + title:at].decode()
        if note.startswith('\x01'):
            name, body = note[1:].split('\n', 1)
            self.notes.append((name, json.loads(body)))
        if self.flags & FRESH:
            self.strips = {}
        if not w:
            return
        self.y = top
        heads = [struct.unpack_from('<4i3I', b, at + 28 * i) for i in range(parts)]
        at += parts * 28 + places * 20
        cut = [struct.unpack_from('<2I', b, at + 8 * i) for i in range(strips)]
        at += strips * 8
        old, self.parts = self.parts, []
        for i, p in enumerate(heads):
            if p[6]:
                self.parts.append((p[:6], b[at:at + p[4] * p[5] * 4]))
                at += p[4] * p[5] * 4
            else:
                self.parts.append((p[:6], old[i][1]))
        for n, rows in cut:
            self.strips[n] = b[at:at + w * rows * 4]
            at += w * rows * 4

    def picture(self):
        """The strips in the view, one below the other, and then the parts."""
        out = b''
        for n in range(self.y // self.rows, (self.y + H - 1) // self.rows + 1):
            out += self.strips.get(n, b'missing')
        return out, tuple(self.parts)

    def go_on(self, seconds):
        end = time.time() + seconds
        while time.time() < end:
            self.ask(IDLE)
            time.sleep(.02)

    def until(self, name):
        """The next note with that name."""
        end = time.time() + 10
        while time.time() < end:
            for n in self.notes:
                if n[0] == name:
                    self.notes.remove(n)
                    return n[1]
            self.ask(IDLE)
        raise SystemExit('%s: no note %s' % (self.font, name))

    def look(self):
        self.ask(REDRAW)
        return self.picture()

    def both(self):
        """The pictures of the next second: the caret blinks, so there are two."""
        seen, end = [], time.time() + 1.3
        while time.time() < end:
            if self.look() not in seen:
                seen.append(self.picture())
            time.sleep(.05)
        return seen


def box(a, b):
    """Where two pictures differ, as left, top, right and bottom."""
    at = [i // 4 for i in range(0, len(a), 4) if a[i:i + 4] != b[i:i + 4]]
    return (min(i % W for i in at), at[0] // W, max(i % W for i in at) + 1, at[-1] // W + 1) if at else None


exe, asleep = os.path.abspath(sys.argv[1]), float(sys.argv[2]) if len(sys.argv) > 2 else 35
pages = [Page(exe, f) for f in FONTS]
for p in pages:
    p.go_on(2)
    p.ask(TYPE, 'half a sente')
    p.ask(SCROLL_TO, amount=10)
    p.go_on(.5)
    p.before, p.said = p.both(), p.title
    caret = box(p.before[0][0], p.before[1][0]) if len(p.before) == 2 else None
    if not caret or caret[2] - caret[0] > 3 or caret[3] - caret[1] > 40:
        raise SystemExit('%s: more than a caret changes by itself: %d pictures, %s' % (p.font, len(p.before), caret))
    page = p.before[0][0]
    if p.said != 'half a sente,42,i,10,' or len(set(page[i:i + 4] for i in range(0, len(page), 4))) < 8 or len(p.before[0][1]) != 1:
        raise SystemExit('%s: the page was not ready to sleep: %r, %d parts' % (p.font, p.said, len(p.before[0][1])))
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
        print('%-10s woke and drew in %.0f ms: %s' % (p.font, ms, 'the same' if ok else 'DIFFERENT, at once %s, later %s, state %r' % (at_once, after, p.title)), flush=True)
        if not ok:
            bad.append(p.font)

# What the window asks for besides pictures: a file on its way through the sleep, finding, and a question.
p = pages[0]
p.ask(FETCH, 'x\ndata:application/octet-stream;base64,' + base64.b64encode(FILE).decode())
p.ask(SLEEP)
time.sleep(2)
p.ask(SLEEP)
got = b''
while True:
    p.ask(IDLE)
    for name, n in p.notes:
        if name == 'piece':
            got += base64.b64decode(n['data'])
    ends = [n['state'] for name, n in p.notes if name == 'fetch' and n['state'] != 'running']
    p.notes = [n for n in p.notes if n[0] not in ('piece', 'fetch')]
    if ends:
        break
if ends != ['done'] or got != FILE:
    bad.append('a file: %s, %d of %d bytes' % (ends, len(got), len(FILE)))
p.ask(SLEEP)
p.ask(FIND, 'words')
if p.until('found') != {'at': 1, 'of': 1}:
    bad.append('finding')
p.ask(SLEEP)
p.ask(CLICK, x=20, y=150)
question = p.until('ask')
p.ask(SLEEP)
time.sleep(1)
p.ask(ANSWER, json.dumps({'id': question['id'], 'yes': True, 'text': ''}))
p.go_on(.5)
if not p.title.endswith(',true'):
    bad.append('a question: %r' % p.title)
print('a file, finding and a question: %s' % ('fine' if not bad else 'see below'))
for p in pages:
    p.p.stdin.close()
if bad:
    raise SystemExit('sleeping changed ' + ', '.join(bad))
