#!/usr/bin/env python3
"""Index existing Release results and select Test262 files without repeating a build's work."""

import argparse
from collections import Counter, defaultdict
from dataclasses import dataclass
from hashlib import sha256
import json
import math
from pathlib import Path
import subprocess
import sys
import tempfile
import tomllib
from uuid import uuid4

ROOT = Path(__file__).resolve().parents[2]
WEB = ROOT / 'vecweb/build/wpt'
RUNNER = ROOT / 'test262'
REPORTS = RUNNER / 'build/wpt'
STATE = REPORTS / 'timing'
SUITE = ROOT / 'refs/wpt-full/third_party/test262'
LEGACY = (5, 1_000_000, 1_000_000)
PREFIX = 'third_party/test262/test/'


def read(path):
    return json.loads(path.read_text(encoding='utf-8'))


def save(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile('w', dir=path.parent, delete=False, encoding='utf-8') as tmp:
        json.dump(value, tmp, ensure_ascii=False, indent=2)
        tmp.write('\n')
    Path(tmp.name).replace(path)


@dataclass
class Run:
    status: str
    ms: float | None
    binary: str
    report: str
    modes: str
    file_timeout: float | None = None
    peak_rss_kib: int | None = None
    memory_mib: int | None = None
    steps: int | None = None

    @classmethod
    def aggregate(cls, rows, binary, name):
        if len(set(r.get('mode') for r in rows)) != len(rows):
            raise ValueError(f"duplicate mode in {name} for {rows[0]['test']}")
        statuses = sorted({'timeout' if r.get('reason') == 'file timeout' else r['status']
                           for r in rows} - {'pass'})
        ms = None
        if all('wall_seconds' in r for r in rows):
            ms = 1000 * sum(r['wall_seconds'] for r in rows)
            if not math.isfinite(ms) or ms < 0:
                raise ValueError(f'invalid duration in {name}')
        modes = ' / '.join(f"{r.get('mode', '?')} {r['status']}" for r in rows)
        peaks = [r.get('peak_rss_kib') for r in rows if r['status'] != 'skipped']
        rss = max(peaks) if peaks and None not in peaks else None
        return cls(','.join(statuses) or 'pass', ms, binary, name, modes, peak_rss_kib=rss)


@dataclass
class Case:
    path: str
    local: Run | None = None
    expanded: Run | None = None
    page: str = ''
    page_ms: int | None = None
    audit: str = ''
    failed: bool = False
    cached: bool = False
    band: str = ''
    reason: str = ''

    @property
    def passed(self):
        return self.local is not None and self.local.status == 'pass'

    @property
    def ms(self):
        return self.local.ms if self.local else None

    @property
    def peak(self):
        # A default-budget abort can conceal seconds of work under a larger budget.
        return max((r.ms for r in (self.local, self.expanded) if r and r.ms is not None),
                   default=None)

    def classify(self, short, long):
        if self.path.startswith('/'):
            return '辅助', 'WPT 框架或基础设施'
        for run in (self.local, self.expanded):
            if run and 'timeout' in run.status.split(','):
                return '跳过', '执行超时'
            if run and 'resource_limit' in run.status.split(','):
                return '跳过', '资源超限'
        if self.peak is not None and self.peak >= long:
            return '跳过', '独立实测长耗时'
        if self.ms is None:
            if self.page == 'TIMEOUT' or (self.page_ms or 0) >= 1000:
                return '跳过', '仅 WPT 有超时或慢页记录'
            return '待测', '缺独立默认预算耗时'
        if self.ms <= short:
            return '短测', '历史通过' if self.passed else '尚未通过'
        return '常规', '按改动范围选取'


def inventory():
    index = WEB / 'index'
    snapshot = read(index / 'snapshot.json')
    revision = subprocess.check_output(['git', '-C', SUITE, 'rev-parse', 'HEAD'], text=True).strip()
    if revision != snapshot['revision']:
        raise ValueError('WPT index revision does not match the local suite')
    upstream = tomllib.loads((SUITE / 'vendored.toml').read_text())['test262']['rev']
    output = subprocess.check_output([WEB / 'venv/bin/vecweb-wpt', 'select', index,
                                      '--type', 'test262'], text=True)
    pages = {}
    for line in output.splitlines():
        item = json.loads(line)
        source = item['source']
        key = source.removeprefix(PREFIX) if source.startswith(PREFIX) else '/' + source
        pages[item['id']] = key
    if len(pages) != snapshot['items']['test262'] or len(set(pages.values())) != len(pages):
        raise ValueError('expected one WPT page per source')
    return snapshot, upstream, pages


def import_pages(cases, snapshot, pages):
    latest = {}
    for path in sorted(WEB.glob('*/audit.json')):
        audit = read(path)
        if (audit.get('revision') != snapshot['revision'] or
                audit.get('manifest_sha256') != snapshot['manifest_sha256'] or
                'test262' not in audit.get('outcomes', {})):
            continue
        for entry in audit['reports']:
            report = read(Path(entry['path']))
            stamp = report.get('time_end') or report['time_start']
            for row in report['results']:
                key = pages.get(row['test'])
                if not key or stamp < latest.get(key, -1):
                    continue
                latest[key] = stamp
                case = cases[key]
                case.page = row['status']
                if case.page == 'OK':
                    subs = row.get('subtests')
                    case.page = 'PASS' if subs and all(s['status'] == 'PASS' for s in subs) else 'SUBTEST_FAILURE'
                case.page_ms = row.get('duration')
                case.audit = path.parent.name


def import_runs(cases, files, revision, upstream, binary):
    sources = Counter()
    for path in sorted(files, key=lambda p: (p.stat().st_mtime_ns, p.name)):
        doc = read(path)
        if (not isinstance(doc, dict) or doc.get('suite_revision') != revision or
                doc.get('test262_revision') != upstream or doc.get('legacy_es2015', True) or
                doc.get('backend') != 'prefer-bytecode' or not doc.get('binary_sha256')):
            continue
        limits = doc['limits']
        budget = (limits['timeout_seconds'], limits['max_steps_per_script'],
                  limits['max_steps_per_job_checkpoint'])
        regular = budget == LEGACY or budget[1:] == (None, None)
        if not regular and not all(x is not None and x >= y for x, y in zip(budget, LEGACY)):
            continue
        grouped = defaultdict(list)
        for row in doc['results']:
            grouped[row['test']].append(row)
        if len(grouped) != doc['files']:
            raise ValueError(f'incomplete report {path}')
        sources['legacy' if budget == LEGACY else 'default' if regular else 'expanded'] += 1
        for key, rows in grouped.items():
            case = cases[key]
            run = Run.aggregate(rows, doc['binary_sha256'], path.name)
            run.file_timeout = limits.get('file_timeout_seconds')
            run.steps = limits['max_steps_per_script']
            run.memory_mib = limits.get('address_space_mib')
            if regular:
                # Replace the whole file, including any obsolete metadata error.
                case.local = run
                # Removing an artificial budget alone is not a new language feature.
                case.failed |= any(r['status'] in ('fail', 'unsupported') for r in rows)
                case.cached |= run.binary == binary and not any(
                    r['status'] in ('metadata_error', 'host_error', 'harness_error') for r in rows)
            else:
                case.expanded = run
    return sources


def baseline(cases, version):
    return dict(version=version,
                passed=sorted(c.path for c in cases if c.passed),
                page_failures=sorted(c.path for c in cases if not c.path.startswith('/')
                                     and c.page and c.page != 'PASS'))


def select(cases, base, args):
    previous = set(base['passed'])
    page_failures = set(base['page_failures'])
    gained, eligible, focus = [], [], []
    for c in cases:
        c.band, c.reason = c.classify(args.short_ms, args.long_ms)
        if c.band == '辅助':
            continue
        if ((c.failed and c.passed and c.path not in previous) or
                (c.path in page_failures and c.page == 'PASS')):
            gained.append(c.path)
        if c.cached or c.band == '跳过':
            continue
        if c.passed and c.path in previous and c.band == '短测':
            eligible.append(c)
        if args.fresh and (c.local or c.expanded):
            continue
        if not args.include_passed and (c.passed or (not c.local and c.page == 'PASS')):
            continue
        if any(c.path == p or c.path.startswith(p + '/') for p in args.focus):
            focus.append(c)
    eligible.sort(key=lambda c: (c.ms, c.path))
    focus.sort(key=lambda c: (c.passed, c.ms is None, c.ms or 0, c.path))
    ready = len(gained) >= args.threshold
    selected = eligible if args.short and ready else focus
    return dict(gained=sorted(gained), ready=ready, short_count=len(eligible),
                candidates=[c.path for c in eligible],
                selected=[c.path for c in selected])


def execute(paths, args, binary, version):
    extra = ['--file-timeout', str(args.file_timeout)] if args.file_timeout else []
    for offset in range(0, len(paths), 200):
        batch = paths[offset:offset + 200]
        with tempfile.TemporaryDirectory(dir=STATE) as tmp:
            dest = Path(tmp) / 'report.json'
            result = subprocess.run([sys.executable, RUNNER / 'run.py', args.binary, SUITE,
                                     *batch, '--bytecode', *extra, '--report', dest])
            if result.returncode not in (0, 1) or not dest.exists():
                raise RuntimeError('test262/run.py did not produce a complete report')
            doc = read(dest)
            if (doc['binary_sha256'] != binary or {r['test'] for r in doc['results']} != set(batch)
                    or [doc['suite_revision'], doc['test262_revision']] != version):
                raise RuntimeError('unexpected build, suite or batch in report')
            dest.replace(REPORTS / f'timing-{uuid4().hex}.json')


def main():
    from test262_workbook import write_book
    parser = argparse.ArgumentParser(description=__doc__)
    select_mode = parser.add_mutually_exclusive_group()
    select_mode.add_argument('--focus', nargs='+', default=[], metavar='PATH',
                             help='test-relative files or directories, non-passes first')
    select_mode.add_argument('--short', action='store_true', help='select a due short regression')
    parser.add_argument('--fresh', action='store_true', help='only files with no standalone report')
    parser.add_argument('--file-timeout', type=float, default=1, help='seconds shared across all modes of a file')
    parser.add_argument('--include-passed', action='store_true',
                        help='also select previously passing files in the focus area')
    parser.add_argument('--execute', action='store_true', help='run only the selected files')
    parser.add_argument('--threshold', type=int, default=500)
    parser.add_argument('--short-ms', type=float, default=25)
    parser.add_argument('--long-ms', type=float, default=250)
    parser.add_argument('--binary', type=Path,
                        default=REPORTS / 'release/bin/vecjs-test262/test262')
    parser.add_argument('--output', type=Path, default=ROOT / 'record/vecjs/wpt-test262-timing.xlsx')
    args = parser.parse_args()
    if (args.include_passed or args.fresh) and not args.focus:
        parser.error('--include-passed and --fresh require --focus')
    if args.file_timeout is not None and not 0 < args.file_timeout < math.inf:
        parser.error('file timeout must be finite and positive')
    if args.execute and not (args.focus or args.short):
        parser.error('execution requires --focus or --short')
    if not 0 < args.short_ms < args.long_ms < math.inf or args.threshold < 1:
        parser.error('expected 0 < short-ms < long-ms and threshold >= 1')
    args.focus = [p.rstrip('/') for p in args.focus]
    snapshot, upstream, pages = inventory()
    version = [snapshot['revision'], upstream]
    cases = {k: Case(k) for k in pages.values()}
    for prefix in args.focus:
        if not prefix or prefix.startswith('/') or not any(
                k == prefix or k.startswith(prefix + '/') for k in cases):
            parser.error(f'not a Test262 file or directory: {prefix}')
    binary = sha256(args.binary.read_bytes()).hexdigest()
    import_pages(cases, snapshot, pages)
    sources = import_runs(cases, REPORTS.glob('*.json'), *version, binary)
    checkpoint = STATE / f'{upstream}-{version[0]}.json'
    if not checkpoint.exists():
        save(checkpoint, baseline(cases.values(), version))
    base = read(checkpoint)
    if base['version'] != version:
        parser.error('checkpoint belongs to a different suite')
    plan = select(cases.values(), base, args)
    failures = []
    if args.execute and (plan['selected'] or (args.short and plan['ready'])):
        paths = plan['selected']
        execute(paths, args, binary, version)
        sources = import_runs(cases, REPORTS.glob('*.json'), *version, binary)
        failures = [p for p in paths if not cases[p].passed]
        if args.focus:
            save(STATE / 'last-focus.json', dict(version=version, binary=binary, files=paths,
                file_timeout=args.file_timeout, failures=failures,
                timeouts=[p for p in failures if 'timeout' in cases[p].local.status.split(',')],
                limits=[p for p in failures if 'resource_limit' in cases[p].local.status.split(',')]))
        if args.short:
            save(STATE / 'last-short.json', dict(binary=binary, files=paths, failures=failures))
            base = baseline(cases.values(), version)
            save(checkpoint, base)
        plan = select(cases.values(), base, args)
        print(f'ran {len(paths)} files, {len(failures)} not passing')
    save(STATE / 'selection.json', dict(version=version, binary=binary, **plan))
    previous_focus = STATE / 'last-focus.json'
    last = read(previous_focus) if previous_focus.exists() else {}
    if last.get('version') == version:
        plan['recent'] = last['files']
    write_book(args, cases.values(), version, binary, plan)
    print(args.output, dict(sources), dict(Counter(c.band for c in cases.values())))
    print(f"gained {len(plan['gained'])}/{args.threshold}, short candidates {plan['short_count']}, "
          f"ready {plan['ready']}, selected {len(plan['selected'])}")
    return int(bool(failures))


if __name__ == '__main__':
    sys.exit(main())
