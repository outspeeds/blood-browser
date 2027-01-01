"""The tier gap kernels without a browser: `jsbench` with the native tier on and off, against Node and Node --jitless.

    python3 bench/js/run.py --fetch --no-build --local fib     (Octane's two programs, once)
    python3 bench/js/tiergap/solo.py --bench out/jsbench [-n 3] [--only prop_mono,vdom] [--out FILE.json]
    python3 bench/js/tiergap/solo.py --sources DIR --only vdom     (writes the scripts for a profiler, runs nothing)

Every sample is a fresh process. `first` is the first call of a kernel, `steady` the mean of enough calls for about
300 ms. Setup isn't timed. Kernels that need a document are left out.
"""
import argparse
import json
import math
import os
from pathlib import Path
import re
import statistics
import subprocess
import sys
import tempfile

here = Path(__file__).resolve().parent
DOM = {'react_update', 'react_mount'}


def setup(name):
    text = 'function BenchmarkSuite(){} function Benchmark(){} function alert(m){throw Error(m)}\n'
    text += 'var performance={now:()=>0};var React,ReactDOM;\n'
    for lib in ('richards', 'deltablue'):
        path = here.parent/'fixtures'/(lib + '.js')
        if name == lib:
            text += path.read_text(encoding='utf-8') + '\n;'
    return text + (here/'kernels.js').read_text(encoding='utf-8') + f'\n;__tg.prepare({name!r});'


def call(name, reps):
    return f'__tg.once({name!r},{reps})[1]'


def sample(cmd, env, work, name, reps):
    (work/'call.js').write_text(call(name, reps), encoding='utf-8')
    (work/'setup.js').write_text(setup(name), encoding='utf-8')
    p = subprocess.run([*cmd, work/'call.js', work/'setup.js'], capture_output=True, text=True, timeout=30,
                       env={**os.environ, **env})
    if p.returncode:
        raise ValueError(f'exit {p.returncode}: {p.stderr[-300:]}')
    _, ns, gc, result = p.stdout.strip().split('\t')
    if not int(ns):
        raise ValueError(json.loads(result).splitlines()[0])
    return int(ns)/1e6, int(gc)/1e6, json.loads(result)


def measure(cmd, env, work, name, count):
    firsts, steadies, results = [], [], set()
    for _ in range(count):
        first, _, result = sample(cmd, env, work, name, 1)
        firsts.append(first)
        results.add(result)
        reps = 2
        for target in (40, 300):
            ms, gc, _ = sample(cmd, env, work, name, reps)
            if target == 300:
                break
            reps = max(1, min(20000, math.ceil(reps*300/max(ms, .01))))
        steadies.append((ms/reps, gc/reps))
    if len(results) != 1:
        raise ValueError(f'results differ between runs: {results}')
    steady, gc = statistics.median(steadies)
    return dict(first=statistics.median(firsts), steady=steady, gc=gc, result=results.pop())


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--bench', type=Path, default=Path('out/jsbench'))
    p.add_argument('--old', type=Path, help='an older jsbench to compare with')
    p.add_argument('-n', type=int, default=3)
    p.add_argument('--only', default='')
    p.add_argument('--out', type=Path)
    p.add_argument('--sources', type=Path)
    args = p.parse_args()
    names = re.findall(r'^F\.(\w+) =', (here/'kernels.js').read_text(encoding='utf-8'), re.M)
    names = [n for n in names if n not in DOM and (not args.only or n in args.only.split(','))]
    if args.sources:
        args.sources.mkdir(parents=True, exist_ok=True)
        for n in names:
            (args.sources/f'{n}.setup.js').write_text(setup(n), encoding='utf-8')
            (args.sources/f'{n}.call.js').write_text(call(n, 1), encoding='utf-8')
        return 0
    bench = [str(args.bench.resolve()), '1']
    node = ['node', str(here.parent/'node.cjs')]
    engines = {'on': (bench, {}), 'off': (bench, {'BLOOD_JS_JIT': '0'}),
               'jitless': (['node', '--jitless', *node[1:]], {}), 'node': (node, {})}
    if args.old:
        engines = {'old': ([str(args.old.resolve()), '1'], {}), **engines}
    table, failed = {}, False
    print('kernel\t' + '\t'.join(f'{e}_first\t{e}_steady' for e in engines) + '\ton_gc')
    with tempfile.TemporaryDirectory() as tmp:
        for n in names:
            row = {}
            for e, (cmd, env) in engines.items():
                try:
                    row[e] = measure(cmd, env, Path(tmp), n, args.n)
                except (ValueError, subprocess.TimeoutExpired) as err:
                    print(f'{n} {e}: {err}'[:400], file=sys.stderr)
                    failed = True
            if len({r['result'] for r in row.values()}) > 1:
                print(f'{n}: engines disagree', file=sys.stderr)
                failed = True
                continue
            table[n] = row
            cells = [f"{row[e]['first']:.3f}\t{row[e]['steady']:.4f}" if e in row else 'FAIL\tFAIL' for e in engines]
            print(n, *cells, f"{row['on']['gc']:.4f}" if 'on' in row else '-', sep='\t', flush=True)
    whole = [r for r in table.values() if len(r) == len(engines)]
    for key in ('first', 'steady'):
        for base in ('jitless', 'node'):
            mean = [math.exp(statistics.fmean(math.log(r[e][key]/r[base][key]) for r in whole)) for e in engines] if whole else []
            print(f'{key} / {base}: ' + ', '.join(f'{e} {m:.2f}' for e, m in zip(engines, mean)))
    if args.out:
        args.out.write_text(json.dumps(table, indent=1) + '\n', encoding='utf-8')
    return int(failed)


if __name__ == '__main__':
    sys.exit(main())
