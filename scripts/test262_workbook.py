"""Render the Test262 timing index as a filterable Excel workbook."""

from collections import Counter, defaultdict
from datetime import datetime
from pathlib import Path
from tempfile import TemporaryDirectory

import xlsxwriter


def group(path):
    if path.startswith('/'):
        return 'WPT 辅助'
    parts = path.split('/')[:-1]
    depth = 3 if parts[0] == 'annexB' or parts[:2] in (
        ['language', 'expressions'], ['language', 'statements'], ['built-ins', 'Temporal']) else 2
    return '/'.join(parts[:depth])


def write_book(args, cases, version, binary, plan):
    dest = args.output.resolve()
    dest.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=dest.parent) as tmp:
        path = Path(tmp) / 'timing.xlsx'
        with xlsxwriter.Workbook(path, {'constant_memory': True, 'strings_to_formulas': False,
                                       'strings_to_urls': False, 'tmpdir': tmp}) as book:
            book.set_properties({'title': 'VecJS · Test262 耗时与回归',
                                 'created': datetime(2000, 1, 1)})
            render(book, args, list(cases), version, binary, plan)
        path.replace(dest)


def render(book, args, cases, version, binary, plan):
    navy, teal, amber = '#16334B', '#087F79', '#B9581A'

    def style(**options):
        return book.add_format({'font_name': 'Microsoft YaHei', 'font_size': 10,
                                'font_color': navy, 'valign': 'vcenter', **options})

    title = style(bold=True, font_size=15, bg_color=navy, font_color='white', indent=1)
    note = style(bg_color='#E8F2F6', indent=1)
    header = style(bold=True, bg_color=teal, font_color='white', indent=1)
    label = style(bold=True, bg_color='#EDF4F7', indent=1)
    value = style(bold=True, font_size=12, font_color=teal, num_format='#,##0', align='center')
    ms = style(num_format='#,##0.00')
    integer = style(num_format='#,##0')
    colors = {k: style(bold=True, font_color=fg, bg_color=bg, align='center')
              for k, fg, bg in [('跳过', amber, '#FCEBDC'), ('短测', teal, '#DBF2E9'),
                                ('常规', '#316898', '#E9F1FC'), ('待测', '#546679', '#F0F3F7'),
                                ('辅助', '#766989', '#F3EEF8')]}
    measured = sorted((c for c in cases if c.local or c.expanded),
                      key=lambda c: (-(c.peak or 0), c.path))
    bands = Counter(c.band for c in cases)
    votes = set(plan['gained'])
    by_path = {c.path:c for c in cases}
    queued = set(plan['selected'])
    recent = set(plan.get('recent', []))
    groups = defaultdict(list)
    for c in cases:
        groups[group(c.path)].append(c)

    def sheet(name, heading, subtitle, widths, columns=(), frozen=0):
        tab = book.add_worksheet(name)
        tab.hide_gridlines(2)
        tab.set_tab_color(teal if name != '日常跳过' else amber)
        tab.set_default_row(19)
        tab.set_row(0, 35)
        tab.set_row(1, 26)
        tab.merge_range(0, 0, 0, len(widths) - 1, heading, title)
        tab.merge_range(1, 0, 1, len(widths) - 1, subtitle, note)
        for i, width in enumerate(widths):
            tab.set_column(i, i, width, ms if columns and 'ms' in columns[i] else None)
        if columns:
            tab.set_row(2, 24)
            tab.write_row(2, 0, columns, header)
            tab.freeze_panes(3, frozen)
        return tab

    def table(tab, rows, columns, numeric):
        count = 0
        for count, row in enumerate(rows, 1):
            for index, item in enumerate(row):
                fmt = colors.get(item) if index == 0 else None
                tab.write(count + 2, index, item, fmt or (integer if index in numeric else None))
        if count:
            tab.autofilter(2, 0, count + 2, len(columns) - 1)
            tab.conditional_format(3, 1, count + 2, 1,
                                   {'type': 'data_bar', 'bar_color': '#A6DAD0'})

    tab = sheet('总览', 'VecJS    /    Test262     耗时与回归',
                '历史报告按文件合并    ·    独立运行器和浏览器分开统计    ·    耗时单位为毫秒',
                [24, 16, 23, 16, 24, 16])
    metrics = [
        ('Test262 文件', len(cases) - bands['辅助'], '独立实测', sum(c.ms is not None for c in cases),
         'WPT 辅助页', bands['辅助']),
        ('短测', bands['短测'], '常规', bands['常规'], '日常跳过', bands['跳过']),
        ('待测', bands['待测'], '当前构建已测', sum(c.cached for c in cases), '已选文件', len(queued)),
        ('新通过文件', len(votes), '开放门槛', args.threshold, '短测候选', plan['short_count'])]
    for i, row in enumerate(metrics, 3):
        tab.set_row(i, 29)
        for j, item in enumerate(row):
            tab.write(i, j, item, label if j % 2 == 0 else value)
    tab.merge_range('A9:F9', '回归条件已满足，等待显式执行' if plan['ready'] else
                    f"暂缓短测回归    /    还需 {args.threshold - len(votes)} 个新通过文件", header)
    instructions = [
        ('独立耗时', '各模式耗时求和。按常规与扩预算两列中的较大值降序排列，扩预算结果不计入默认通过。'),
        ('目录耗时', '按已测文件的默认预算耗时总和降序排列。查看覆盖文件数，空白表示缺少测量。'),
        ('日常跳过', f'独立耗时 ≥ {args.long_ms:g} ms、超时或超限。无独立耗时时，WPT 超时或 ≥ 1000 ms 也暂缓。'),
        ('短测候选', f'上轮通过、目前仍通过、默认耗时 ≤ {args.short_ms:g} ms 且当前构建未测。只在满足门槛后开放。'),
        ('新通过文件', '独立语义失败或未支持转通过，或 WPT 新通过。仅去掉资源配额不计为功能修复。'),
        ('页面耗时', '按每页最新 WPT 记录降序排列，包含浏览器开销。各页来自不同批次，不代表一次全量结果。'),
        ('峰值内存', '按独立进程峰值 RSS 降序，文件取执行模式最大值。地址空间上限另列。缺测保留空白。'),
        ('刷新', '重新运行 test262_timing.py 更新报表。仅显式指定 --execute 时执行所选测试。'),
        ('WPT 版本', version[0]), ('Test262 版本', version[1]), ('Release SHA-256', binary)]
    for i, (key, text) in enumerate(instructions, 10):
        tab.set_row(i, 32)
        tab.write(i, 0, key, label)
        tab.merge_range(i, 1, i, 5, text, style(text_wrap=True, indent=1))

    columns = ['目录', '默认总计 ms', '文件数', '默认实测', '默认通过', '短测', '常规', '日常跳过',
               '待测', '最长 ms', 'WPT 页数', 'WPT 总计 ms']
    tab = sheet('目录耗时', '01    /    目录耗时', '默认总计只累计已有独立实测的文件。最长耗时包含扩预算诊断。',
                [47, 19, 12, 14, 14, 12, 12, 14, 12, 16, 15, 19], columns, 1)
    summary = []
    for key, items in groups.items():
        times = [c.ms for c in items if c.ms is not None]
        pages = [c.page_ms for c in items if c.page_ms is not None]
        bins = Counter(c.band for c in items)
        summary.append([key, sum(times) if times else None, len(items), len(times),
                        sum(c.passed for c in items), bins['短测'], bins['常规'], bins['跳过'],
                        bins['待测'], max((c.peak for c in items if c.peak is not None), default=None),
                        len(pages), sum(pages) if pages else None])
    table(tab, sorted(summary, key=lambda x: (-(x[1] or 0), x[0])), columns, [2,3,4,5,6,7,8,10])

    def details(c):
        a, b = c.local, c.expanded
        return [c.band, c.peak, c.ms, b.ms if b else None, a.status if a else None,
                b.status if b else None, c.path, c.reason, '已测' if c.cached else '',
                '是' if c.path in queued else '', '是' if c.path in votes else '',
                a.modes if a else None, a.report if a else None, a.binary[:12] if a else None,
                b.report if b else None, c.page_ms, c.page, c.audit, a.file_timeout if a else None,
                a.peak_rss_kib if a else None, a.memory_mib if a else None,
                ('不限' if a.steps is None else a.steps) if a else None]

    columns = ['分组', '较大值 ms', '默认 ms', '扩预算 ms', '默认状态', '扩预算状态', '测试文件', '分组依据',
               '当前构建', '本次选中', '新通过', '模式与状态', '默认报告', '构建摘要', '扩预算报告',
               'WPT ms', '页面状态', 'WPT 批次', '文件限时 s', '峰值 RSS KiB', '地址空间 MiB', '步数上限']
    widths = [12, 16, 14, 15, 20, 18, 88, 33, 14, 14, 13, 49, 36, 19, 34, 14, 23, 23, 16, 20, 20, 17]
    for name, heading, subtitle, items in [
            ('独立耗时', '02    /    独立运行器', '按每个文件的较大耗时降序排列。旧版和新版报告分别标明步数上限和文件限时。', measured),
            ('日常跳过', '03    /    长耗时与资源边界', '此处的文件不进入日常选择或短测回归。空白耗时表示没有相应实测。',
             sorted((c for c in cases if c.band == '跳过'), key=lambda c: (-(c.peak or 0), c.path))),
            ('短测候选', '04    /    短测候选', '按默认预算耗时升序排列。候选清单仅供查看，达到门槛后需显式执行。',
             [by_path[k] for k in plan['candidates']]),
            ('最近补测', '05    /    最近补测', '最近一次定向补测涉及的文件，展示最新独立结果。可按分组依据筛选执行超时或资源超限。',
             [c for c in measured if c.path in recent]),
            ('本次选择', '06    /    选择结果', '根据当前命令生成的待执行队列。默认刷新不选择测试。',
             [by_path[k] for k in plan['selected']])]:
        tab = sheet(name, heading, subtitle, widths, columns, 2)
        table(tab, map(details, items), columns, [19, 20, 21])

    peaks = sorted((c for c in measured if c.local and c.local.peak_rss_kib is not None),
                   key=lambda c: (-c.local.peak_rss_kib, c.path))
    columns = ['分组', '峰值 RSS MiB', '峰值 RSS KiB', '耗时 ms', '状态', '测试文件',
               '模式与状态', '地址空间 MiB', '文件限时 s', '构建摘要', '独立报告']
    tab = sheet('峰值内存', '07    /    测试进程峰值内存',
                '各模式独立运行，按最大 RSS 降序。包含运行时和线程，非 JS 堆大小。缺测文件不参与排名。',
                [12, 20, 20, 15, 22, 88, 49, 21, 17, 18, 35], columns, 2)
    tab.set_column(1, 1, 20, ms)
    table(tab, ([c.band, c.local.peak_rss_kib / 1024, c.local.peak_rss_kib,
                 c.ms, c.local.status, c.path, c.local.modes, c.local.memory_mib,
                 c.local.file_timeout, c.local.binary[:12], c.local.report] for c in peaks),
          columns, [2,7])

    columns = ['分组', 'WPT ms', '页面状态', '默认 ms', '默认状态', '测试文件', 'WPT 批次', '目录', '新通过']
    tab = sheet('页面耗时', '08    /    WPT 页面', '页面耗时包含浏览器及测试框架开销。辅助页不进入独立运行器。',
                [12, 15, 24, 15, 21, 91, 25, 53, 14], columns, 2)
    ordered = sorted(cases, key=lambda c: (-(c.page_ms or 0), c.path))
    table(tab, ([c.band, c.page_ms, c.page, c.ms, c.local.status if c.local else None, c.path,
                 c.audit, group(c.path), '是' if c.path in votes else ''] for c in ordered), columns, [])
