from argparse import Namespace
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

import test262_timing as timing


class TimingTest(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.args = Namespace(focus=['a', 'a/f.js'], short=False, threshold=2, include_passed=False,
                              short_ms=25, long_ms=250, fresh=False, file_timeout=None, binary=self.root / 'binary')
        self.cases = {f'a/{n}.js': timing.Case(f'a/{n}.js') for n in ('f', 'g', 'h')}

    def report(self, label, key='f', binary='old', status='pass', ms=5, steps=1_000_000):
        doc = dict(suite_revision='w', test262_revision='t', backend='prefer-bytecode',
                   legacy_es2015=False, binary_sha256=binary, files=1,
                   limits=dict(timeout_seconds=5, max_steps_per_script=steps,
                               max_steps_per_job_checkpoint=steps),
                   results=[dict(test=f'a/{key}.js', mode=m, status=status,
                                 wall_seconds=ms/1000) for m in ('strict', 'sloppy')])
        p = self.root / (label + '.json')
        timing.save(p, doc)
        return p

    def load(self):
        timing.import_runs(self.cases, self.root.glob('*.json'), 'w', 't', 'current')

    def test_budget_separation_and_exclusions(self):
        self.report('a', status='resource_limit')
        self.report('b', ms=400, steps=100_000_000)
        self.report('c', 'g', 'current', status='fail')
        p = self.report('d', 'h')
        timing.save(p, timing.read(p) | {'test262_revision': 'other'})
        self.load()
        self.load()
        f = self.cases['a/f.js']
        self.assertEqual((f.ms, f.peak, f.passed), (10, 800, False))
        self.assertIsNone(self.cases['a/h.js'].ms)
        plan = timing.select(self.cases.values(), dict(passed=[], page_failures=[]), self.args)
        self.assertEqual(plan['selected'], ['a/h.js'])
        self.assertEqual(f.band, '跳过')

    def test_fresh_selection_and_file_timeout(self):
        doc = timing.read(self.report('a'))
        doc['limits']['file_timeout_seconds'] = 1
        doc['results'][0].update(status='timeout', reason='file timeout', wall_seconds=1)
        doc['results'][1].update(status='skipped', reason='file timeout', wall_seconds=0)
        timing.save(self.root / 'a.json', doc)
        self.report('b', 'g', status='fail')
        self.load()
        self.args.fresh = True
        plan = timing.select(self.cases.values(), dict(passed=[], page_failures=[]), self.args)
        self.assertEqual(plan['selected'], ['a/h.js'])
        f = self.cases['a/f.js']
        self.assertEqual((f.band, f.reason), ('跳过', '执行超时'))
        self.assertEqual((f.ms, f.local.status, f.local.file_timeout), (1000, 'timeout', 1))

    def test_peak_and_removed_quota(self):
        self.report('a', status='resource_limit')
        path = self.report('b', binary='current', steps=None)
        doc = timing.read(path)
        doc['limits']['address_space_mib'] = 1024
        for row, peak in zip(doc['results'], [8192, 16384]):
            row['peak_rss_kib'] = peak
        timing.save(path, doc)
        self.load()
        case = self.cases['a/f.js']
        self.assertTrue(case.passed and case.cached)
        self.assertEqual((case.local.peak_rss_kib, case.local.memory_mib), (16384, 1024))
        plan = timing.select(self.cases.values(), dict(passed=[], page_failures=[]), self.args)
        self.assertFalse(plan['gained'])

    def test_gate_and_deduplication(self):
        self.report('a')
        self.report('b', 'g', status='fail')
        self.load()
        self.cases['a/g.js'].page = self.cases['a/h.js'].page = 'ERROR'
        base = timing.baseline(self.cases.values(), ['w', 't'])
        self.report('c', 'g', 'current')
        self.load()
        self.cases['a/g.js'].page = 'PASS'
        self.args.focus, self.args.short = [], True
        plan = timing.select(self.cases.values(), base, self.args)
        self.assertEqual(plan['gained'], ['a/g.js'])
        self.assertFalse(plan['selected'])
        self.cases['a/h.js'].page = 'PASS'
        plan = timing.select(self.cases.values(), base, self.args)
        self.assertEqual(plan['selected'], ['a/f.js'])
        self.report('d', 'f', 'current')
        self.load()
        self.assertFalse(timing.select(self.cases.values(), base, self.args)['selected'])

    def test_resume_focus_after_interruption(self):
        paths = [f'a/{n}.js' for n in range(201)]
        cases = {p: timing.Case(p) for p in paths}
        doc = timing.read(self.report('sample', binary='current', status='fail'))

        def run(command):
            if 'a/200.js' in command:
                raise KeyboardInterrupt
            rows = [doc['results'][0] | {'test': p} for p in paths[:200]]
            timing.save(command[-1], doc | dict(results=rows, files=200))
            return Namespace(returncode=1)

        with patch.object(timing, 'REPORTS', self.root), patch.object(timing, 'STATE', self.root), \
                patch.object(timing.subprocess, 'run', run), self.assertRaises(KeyboardInterrupt):
            timing.execute(paths, self.args, 'current', ['w', 't'])
        timing.import_runs(cases, self.root.glob('timing-*.json'), 'w', 't', 'current')
        plan = timing.select(cases.values(), dict(passed=[], page_failures=[]), self.args)
        self.assertEqual(plan['selected'], ['a/200.js'])


if __name__ == '__main__':
    unittest.main()
