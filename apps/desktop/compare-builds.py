"""Two builds of the page host on the same local pages: are the pictures the same, and which one is faster?

    BB_LAB=lab node tests/corpus/generate.mjs
    python apps/desktop/compare-builds.py OLD.exe NEW.exe lab/corpus/gen [--rounds 5] [--every 5]

Every n-th generated page is drawn once by each build and compared. Of a page that differs, the old build makes a
second picture: if that differs too, the page is never the same twice and says nothing. Then a few pages are timed,
the builds taking turns. Times are those that `pagehost probe` prints, in milliseconds. Fails if a picture differs.
"""
import argparse
import concurrent.futures
import functools
import hashlib
import http.server
import math
from pathlib import Path
import re
import statistics
import subprocess
import sys
import tempfile
import threading

repo = Path(__file__).resolve().parents[2]
TIMES = {'load': r'loaded=([\d.]+)ms', 'first': r'first picture \S+ in ([\d.]+)ms', 'scroll': r'redraw: median ([\d.]+)ms'}


class Pages(http.server.SimpleHTTPRequestHandler):
    def __init__(self, *args, gen, **kwargs):
        self.gen = gen
        super().__init__(*args, directory=str(repo), **kwargs)

    def translate_path(self, path):
        path = path.split('?')[0]
        if path.startswith('/gen/'):
            return str(self.gen/path[5:])
        if path.startswith('/_assets/'):
            return str(repo/'tests/corpus/assets'/path[9:])
        return super().translate_path(path)

    def log_message(self, *args):
        pass


def probe(exe, url, work):
    with tempfile.TemporaryDirectory(dir=work) as tmp:
        out = Path(tmp)/'out.png'
        p = subprocess.run([exe, 'probe', url, str(out)], capture_output=True, text=True, encoding='utf-8', errors='replace', timeout=90)
        if p.returncode or not out.exists():
            return f'exit {p.returncode}: {p.stderr[-200:]}', {}
        found = {k: re.search(r, p.stderr) for k, r in TIMES.items()}
        return hashlib.sha256(out.read_bytes()).hexdigest(), {k: float(m[1]) for k, m in found.items() if m}


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('old')
    p.add_argument('new')
    p.add_argument('gen', type=Path)
    p.add_argument('--rounds', type=int, default=5)
    p.add_argument('--every', type=int, default=5)
    args = p.parse_args()
    exes = [str(Path(e).resolve()) for e in (args.old, args.new)]
    gen = args.gen.resolve()
    server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), functools.partial(Pages, gen=gen))
    threading.Thread(target=server.serve_forever, daemon=True).start()
    base = f'http://127.0.0.1:{server.server_port}'
    made = sorted(gen.rglob('*.html'), key=lambda f: f.as_posix())
    urls = [f'{base}/gen/{f.relative_to(gen).as_posix()}' for f in made]
    own = [f'{base}/{f.relative_to(repo).as_posix()}' for f in sorted((repo/'tests/paint').glob('*.html'))]
    differ = []
    with tempfile.TemporaryDirectory() as work:
        def compare(url):
            a, b = (probe(e, url, work)[0] for e in exes)
            return url, 'same' if a == b else 'unsteady' if probe(exes[0], url, work)[0] != a else f'differs: {a[:80]} / {b[:80]}'
        seen = {}
        with concurrent.futures.ThreadPoolExecutor(3) as pool:
            for url, what in pool.map(compare, urls[::args.every] + own):
                seen[what.split(':')[0]] = seen.get(what.split(':')[0], 0) + 1
                if what != 'same':
                    print(what, url)
                if what.startswith('differs'):
                    differ.append(url)
        print('pictures:', seen)
        largest = sorted(made, key=lambda f: -f.stat().st_size)[:8]
        timed = [f'{base}/tests/bench/rows.html'] + [f'{base}/gen/{f.relative_to(gen).as_posix()}' for f in largest] + own[:4]
        ratios = {k: [] for k in TIMES}
        print('page\t' + '\t'.join(f'{k}_old\t{k}_new' for k in TIMES))
        for url in timed:
            runs = [[], []]
            for i in range(args.rounds):
                for j in ((0, 1) if i % 2 == 0 else (1, 0)):
                    runs[j].append(probe(exes[j], url, work)[1])
            cells = []
            for k in TIMES:
                a, b = (statistics.median([r[k] for r in side if k in r] or [0]) for side in runs)
                cells.append(f'{a:.2f}\t{b:.2f}')
                if a and b:
                    ratios[k].append(b/a)
            print(url[len(base):], *cells, sep='\t', flush=True)
        for k, r in ratios.items():
            if r:
                print(f'{k}: new takes {math.exp(statistics.fmean(map(math.log, r))):.2f} of the old time over {len(r)} pages')
    return int(bool(differ))


if __name__ == '__main__':
    sys.exit(main())
