"""Downloads the engine to measure and the one to compare it with, both built by this repository's own "Desktop engine" runs.

  python pick.py FOLDER [RUN]

The engine is the one of RUN, or else the newest from a run that passed, on any branch. The one before it is the newest
from an earlier run that passed on `desktop`. Names them in GITHUB_ENV, without BEFORE if there is none."""
import json, os, subprocess, sys

REPO = os.environ['GITHUB_REPOSITORY']
ARTIFACT = 'pagehost-windows-x64'


def gh(path): return json.loads(subprocess.run(['gh', 'api', 'repos/%s/%s' % (REPO, path)], capture_output=True, text=True, check=True).stdout)


def choose(runs, wanted):
    """The run to measure and the one before it, from runs that made an engine, newest first."""
    passed = lambda r: r['conclusion'] == 'success'
    engine = next(r for r in runs if r['id'] == wanted) if wanted else next(r for r in runs if passed(r))
    before = next((r for r in runs if passed(r) and r['head_branch'] == 'desktop' and r['created_at'] < engine['created_at']), None)
    return engine, before


def main():
    folder, wanted = sys.argv[1], int(sys.argv[2]) if len(sys.argv) > 2 and sys.argv[2] else 0
    made = [a for a in gh('actions/artifacts?per_page=100&name=' + ARTIFACT)['artifacts'] if not a['expired']]
    runs = [gh('actions/runs/%d' % id) for id in {a['workflow_run']['id'] for a in made}]
    # Only what a push to this repository built, never something from a stranger's copy.
    runs = [r for r in runs if r['event'] in ('push', 'workflow_dispatch') and r['head_repository']['full_name'] == REPO and r['path'].startswith('.github/workflows/desktop-engine.yml')]
    runs.sort(key=lambda r: r['created_at'], reverse=True)
    engine, before = choose(runs, wanted)
    for name, r in (('ENGINE', engine), ('BEFORE', before)):
        if not r: print('No earlier engine to compare with.'); continue
        subprocess.run(['gh', 'run', 'download', str(r['id']), '-R', REPO, '-n', ARTIFACT, '-D', os.path.join(folder, name.lower())], check=True)
        what = '%s of %s, run %d' % (r['head_sha'][:7], r['head_branch'], r['id'])
        print(name, what)
        with open(os.environ['GITHUB_ENV'], 'a') as f: f.write('%s=%s\n' % (name, what))


if __name__ == '__main__': main()
