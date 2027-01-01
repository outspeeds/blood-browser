"""Turns the numbers of run.py into tables, and ends with an error when this engine is clearly slower or heavier than the one before.

  python report.py results.json [--gate]
"""
import json, statistics, sys

# Worse by this share, by at least this much, and beyond every run of the other engine: then it counts.
# In the first run on GitHub, what two engines had in common differed by up to 6%, and processor time of a click by 12%.
MARGIN = {'ms': (1.20, 3.0), 'MB': (1.10, 3.0)}
TITLES = [('start', 'Starting'), ('load', 'Loading a page'), ('draw', 'Scrolling and redrawing'), ('js', 'JavaScript'), ('memory', 'Memory')]
NAMES = {'article': 'long article', 'styles': 'heavy styles', 'pictures': '60 pictures', 'app': 'script-heavy app'}
SIZES = [('held', 'all it holds'), ('ram', 'Task Manager'), ('committed', 'asked for'), ('machine', 'whole machine')]


def rows(results):
    """Every measured thing as {group, name, unit, values by side, failures by side}, in the order it was measured."""
    out = {}

    def row(group, name, unit, side):
        r = out.setdefault((group, name), {'group': group, 'name': name, 'unit': unit, 'values': {}, 'failed': {}})
        return r['values'].setdefault(side, [])

    # Which rows a measurement fills, so one that failed every time still shows.
    def names(what):
        kind, _, rest = what.partition(' ')
        if what == 'start': return [('start', 'Ready', 'ms')]
        if what == 'start small': return [('start', 'Start to first picture of a small page', 'ms')]
        if kind == 'load': return [('load', '%s, %s' % (NAMES[rest], k), 'ms') for k in ('first picture', 'finished')]
        if kind == 'scroll': return [('draw', 'Scroll step, %s' % NAMES[rest], 'ms'), ('draw', 'Processor time of that step', 'ms')]
        if what == 'click': return [('draw', 'Click that redraws 1000 boxes', 'ms'), ('draw', 'Processor time of that click', 'ms')]
        if kind == 'tabs': return [('memory', '%s tab%s, %s, %s' % (rest, '' if rest == '1' else 's', state, label), 'MB') for state in ('awake', 'background') for _, label in SIZES]
        return []

    jobs = sorted({j for r in results for j in r.get('times', {})})
    for r in results:
        what, side = r['what'], r['side']
        if what == 'speedometer': wanted = [('js', 'Speedometer 3.1 score, higher is better', 'score')]
        elif what == 'js': wanted = [('js', j, 'ms') for j in jobs or ['all']]
        else: wanted = names(what)
        if what.startswith('scroll'): wanted[1] = ('draw', 'Processor time of that step, %s' % NAMES[what[7:]], 'ms')
        lists = [row(g, n, u, side) for g, n, u in wanted]
        if 'error' in r:
            for g, n, _ in wanted: out[g, n]['failed'].setdefault(side, []).append(r['error'])
            continue
        if what == 'start': got = [r['ready'] * 1000]
        elif what == 'start small': got = [r['small'] * 1000]
        elif what.startswith('load'): got = [r['picture'] * 1000, r['finished'] * 1000]
        elif what.startswith('scroll'): got = [statistics.median(r['step']) * 1000, r['work'] * 1000]
        elif what == 'click': got = [statistics.median(r['click']) * 1000, r['work'] * 1000]
        elif what == 'js': got = [statistics.median(r['times'][j]) for j in jobs]
        elif what == 'speedometer': got = [r['score']]
        else: got = [r[state][k] for state in ('awake', 'background') for k, _ in SIZES]
        for to, v in zip(lists, got): to.append(v)
    return list(out.values())


def number(x): return '%.0f' % x if x >= 100 else '%.1f' % x if x >= 1 else '%.2f' % x


def cell(r, side):
    v, failed = r['values'].get(side, []), r['failed'].get(side, [])
    text = '%s (%s to %s)' % (number(statistics.median(v)), number(min(v)), number(max(v))) if len(v) > 1 else number(v[0]) if v else ''
    return text + (('; ' if v else '') + 'failed %d of %d' % (len(failed), len(failed) + len(v)) if failed else '')


def verdict(r):
    a, b = r['values'].get('ours'), r['values'].get('chrome')
    if not a or not b: return 'we fail' if not a else 'Chrome fails'
    a, b = statistics.median(a), statistics.median(b)
    if r['unit'] == 'score': a, b = b, a
    words = ('less', 'more') if r['unit'] == 'MB' else ('faster', 'slower')
    if min(a, b) <= 0: return 'too small to compare'
    times = max(a, b) / min(a, b)
    return 'about the same' if times < 1.05 else '%s times %s' % (number(times), words[0 if a < b else 1])


def worse(r):
    """Why this row is clearly worse than the engine before, or nothing."""
    new, old = r['values'].get('ours', []), r['values'].get('before', [])
    if not old or r['unit'] not in MARGIN: return None
    lost, had = len(r['failed'].get('ours', [])), len(r['failed'].get('before', []))
    if lost > had + len(old) / 2: return 'fails %d of %d times, before %d' % (lost, lost + len(new), had)
    if not new: return None
    share, least = MARGIN[r['unit']]
    a, b = statistics.median(new), statistics.median(old)
    if a > b * share and a - b > least and a > max(old) and min(new) > b: return '%s %s, before %s' % (number(a), r['unit'], number(b))
    return None


def tables(data):
    about, all_rows = data['about'], rows(data['results'])
    out = ['%s, %s with %d cores and no graphics card, Windows %s, %s.' % (about['chrome'], about['processor'], about['cores'], about['windows'], about['started']),
           'Engine: %s. Before: %s.' % (about['engine'] or 'unnamed', about['before'] or 'none, so nothing to compare with'),
           'Median (least to most) of %d runs, memory of %d.' % (about['runs'], about['tab_runs']), '']
    for group, title in TITLES:
        mine = [r for r in all_rows if r['group'] == group]
        if not mine: continue
        before = any('before' in r['values'] for r in mine)
        out += ['### %s (%s)' % (title, 'MB' if group == 'memory' else 'ms'), '', '| | Ours | Chrome | Against Chrome |%s' % (' Our last version |' if before else ''), '|---|---:|---:|---|%s' % ('---:|' if before else '')]
        for r in mine: out.append('| %s | %s | %s | %s |%s' % (r['name'][0].upper() + r['name'][1:], cell(r, 'ours'), cell(r, 'chrome'), verdict(r), ' %s |' % cell(r, 'before') if before else ''))
        out.append('')
    why = sorted({'%s, %s: %s' % (r['side'], r['what'], r['error']) for r in data['results'] if 'error' in r})
    if why: out += ['### What failed', ''] + ['- ' + w.replace('\n', ' ') for w in why] + ['']
    bad = [(r['name'], worse(r)) for r in all_rows if worse(r)]
    out += ['### Against our last version', '']
    if not about['before']: out.append('Not compared: there was no earlier engine.')
    elif bad: out += ['- **Worse:** %s: %s' % b for b in bad]
    else: out.append('Nothing clearly slower or heavier.')
    return '\n'.join(out) + '\n', bad


if __name__ == '__main__':
    with open(sys.argv[1]) as f: text, bad = tables(json.load(f))
    sys.stdout.reconfigure(encoding='utf-8')
    print(text)
    if bad and '--gate' in sys.argv: sys.exit('Clearly slower or heavier than before: %s' % '; '.join('%s: %s' % b for b in bad))
