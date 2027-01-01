"""Compares a built engine with Chrome, and with an engine built before it, on this machine, turn by turn.

  python run.py ENGINE.EXE [--before OLD.EXE] [--runs 7] [--tabs 1,10,50] [--speedometer FOLDER] [--only load,js,speedometer] [--out results.json]
"""
import argparse, json, os, platform, subprocess, sys, time
import browsers
from pages import Site

PAGES = ['article', 'styles', 'pictures', 'app']


def main():
    a = argparse.ArgumentParser()
    a.add_argument('engine')
    a.add_argument('--before')
    a.add_argument('--runs', type=int, default=7)
    a.add_argument('--tabs', default='1,10,50')
    a.add_argument('--tab-runs', type=int, default=3)
    a.add_argument('--settle', type=float, default=10)
    a.add_argument('--rest', type=float, default=30)
    a.add_argument('--speedometer')
    a.add_argument('--iterations', type=int, default=3)
    a.add_argument('--only', default='start,load,scroll,js,memory')
    a.add_argument('--out', default='results.json')
    a = a.parse_args()
    only, counts = a.only.split(','), [int(n) for n in a.tabs.split(',')]
    site = Site(max(counts) if 'memory' in only else 1, a.speedometer)
    sides = {'ours': browsers.Ours(a.engine)}
    if a.before: sides['before'] = browsers.Ours(a.before)
    sides['chrome'] = browsers.Chrome()
    got = []

    def turn(run, what, names, ask):
        """One measurement of every side, each time with another one first. What fails is kept as a result."""
        names = names[run % len(names):] + names[:run % len(names)]
        for name in names:
            t = time.time()
            try: r = ask(sides[name])
            except Exception as e: r = {'error': '%s: %s' % (type(e).__name__, str(e)[:200])}
            got.append({'side': name, 'what': what, 'run': run, **r})
            print('%-7s %-16s %5.1fs %s' % (name, what, time.time() - t, json.dumps(got[-1])[:220]), flush=True)
            save()

    def save():
        with open(a.out, 'w') as f: json.dump({'about': about, 'results': got}, f, indent=1)

    about = {'chrome': sides['chrome'].version, 'windows': platform.version(), 'processor': processor(), 'cores': os.cpu_count(), 'sizes': site.sizes,
             'engine': os.environ.get('ENGINE', ''), 'before': os.environ.get('BEFORE', '') if a.before else '', 'strips': sides['ours'].strips,
             'runs': a.runs, 'tab_runs': a.tab_runs, 'settle': a.settle, 'rest': a.rest, 'iterations': a.iterations, 'started': time.strftime('%Y-%m-%d %H:%M UTC', time.gmtime())}
    everyone = list(sides)
    try:
        # A first round of everything short, not counted, so files and code are in memory for all.
        for name in everyone:
            try: sides[name].start_small(site)
            except Exception as e:
                # Every other measurement would fail the same way, after an hour.
                if name == 'ours': sys.exit('This engine cannot open a page on this machine: %s' % e)
                print(name, 'warming up:', e)
        for run in range(a.runs):
            if 'start' in only:
                turn(run, 'start', everyone, lambda s: s.start(site))
                turn(run, 'start small', everyone, lambda s: s.start_small(site))
            if 'load' in only:
                for p in PAGES: turn(run, 'load ' + p, everyone, lambda s: s.load(site, p))
            if 'scroll' in only:
                turn(run, 'scroll article', everyone, lambda s: s.scroll(site, 'article', 60))
                turn(run, 'scroll styles', everyone, lambda s: s.scroll(site, 'styles', 60))
                turn(run, 'click', everyone, lambda s: s.click(site, 'redraw', 20))
            if 'js' in only: turn(run, 'js', everyone, lambda s: {'times': s.script(site, 'js', 'js')})
        if 'speedometer' in only and a.speedometer:
            turn(0, 'speedometer', ['ours', 'chrome'], lambda s: {'score': s.script(site, 'speedometer/', 'speedometer', 'startAutomatically=true&iterationCount=%d' % a.iterations, 600)})
        if 'memory' in only:
            sides['chrome'].pause()
            for n in counts:
                paths = [PAGES[i % len(PAGES)] for i in range(n)]
                # The engine before this one takes part where it is compared, at 10 tabs.
                for run in range(a.tab_runs): turn(run, 'tabs %d' % n, everyone if n == 10 else ['ours', 'chrome'], lambda s: s.tabs(site, paths, a.settle, a.rest))
    finally:
        for s in sides.values(): s.close()
        site.close()
    save()


def processor():
    r = subprocess.run(['powershell', '-NoProfile', '-Command', '(Get-CimInstance Win32_Processor).Name'], capture_output=True, text=True)
    return r.stdout.strip()


if __name__ == '__main__': main()
