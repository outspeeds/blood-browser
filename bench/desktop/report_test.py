import os, unittest
os.environ.setdefault('GITHUB_REPOSITORY', '')
import pick, report


def load(side, seconds): return [{'side': side, 'what': 'load app', 'run': i, 'picture': s, 'finished': s} for i, s in enumerate(seconds)]


class Report(unittest.TestCase):
    def worse(self, new, old): return report.worse(report.rows(load('ours', new) + load('before', old))[0])

    def test_noise_passes(self):
        self.assertIsNone(self.worse([.10, .11, .12], [.10, .11, .12]))
        self.assertIsNone(self.worse([.10, .14, .15], [.10, .11, .20]))  # Inside what the other engine did too.
        self.assertIsNone(self.worse([.0021, .0022, .0023], [.0010, .0011, .0012]))  # A millisecond.

    def test_clearly_slower_fails(self): self.assertIn('before 110', self.worse([.14, .15, .16], [.10, .11, .12]))

    def test_faster_passes(self): self.assertIsNone(self.worse([.05, .05, .06], [.10, .11, .12]))

    def test_a_page_that_stopped_working_fails(self):
        r = [{'side': 'ours', 'what': 'load app', 'run': i, 'error': 'no end'} for i in range(3)] + load('before', [.1, .1, .1])
        self.assertIn('fails 3 of 3', report.worse(report.rows(r)[0]))

    def test_a_page_we_cannot_open_is_shown(self):
        r = [{'side': 'ours', 'what': 'load app', 'run': 0, 'error': 'no end'}] + load('chrome', [.1, .1, .1])
        row = report.rows(r)[0]
        self.assertEqual((report.cell(row, 'ours'), report.verdict(row)), ('failed 1 of 1', 'we fail'))

    def test_heavier_fails(self):
        def tabs(side, mb): return [{'side': side, 'what': 'tabs 10', 'run': i, **{s: dict.fromkeys(('held', 'ram', 'committed', 'machine'), m) for s in ('awake', 'background')}} for i, m in enumerate(mb)]
        rows = report.rows(tabs('ours', [520, 530, 525]) + tabs('before', [450, 455, 460]))
        self.assertEqual(sum(report.worse(r) is not None for r in rows), 8)


class Pick(unittest.TestCase):
    def test_the_last_version_is_an_earlier_one_that_passed(self):
        run = lambda id, branch, result: {'id': id, 'head_branch': branch, 'conclusion': result, 'created_at': '2027-01-%02d' % id}
        runs = [run(5, 'desktop', None), run(4, 'work/a', 'success'), run(3, 'desktop', 'failure'), run(2, 'desktop', 'success'), run(1, 'desktop', 'success')]
        ids = lambda wanted: [r and r['id'] for r in pick.choose(runs, wanted)]
        self.assertEqual(ids(5), [5, 2])
        self.assertEqual(ids(0), [4, 2])
        self.assertEqual(ids(1), [1, None])


if __name__ == '__main__': unittest.main()
