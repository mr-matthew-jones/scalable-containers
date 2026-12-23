# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 Matthew Jones
"""Copy benchmark results from benchmarks/results/metrics.json into the docs.

Each number in the docs that comes from a benchmark sits between two comment markers that
name the metric, so it can be found and replaced:

    <!--m:hive.ops.iterate_dense.8B.skipfield-->0.9 ns<!--/m-->

In Markdown files the same marker is written so that every renderer hides it:

    [](#m:hive.ops.iterate_dense.8B.skipfield)0.9 ns[](#/m)
    [](#m:hive.memory.1M_elements.8B.bitmap?pct)6%[](#/m)      (a format follows "?")

and a generated block is wrapped in link reference definitions, each on its own line with a
blank line around it:

    [//]: # (gen:intro)

    ...

    [//]: # (/gen:intro)

The text between the markers is generated: edit metrics.json (by rerunning the benchmarks),
never the text. The marker takes an expression and an optional format:

    <!--m:ID-->                      one value, in the metric's own unit ("47 ns", "1.5 µs")
    <!--m:ID1,ID2 ns-->              the range of several values ("35–47 ns")
    <!--m:ID1/ID2 x-->               a ratio ("2.3×"); either side may be min(A,B) or max(A,B)
    <!--m:meta.hive.compiler-->      a text fact about a run (date, compiler, machine)

Formats: ns (time, switching to µs and ms as needed), us, ms, pct ("6%"), x (ratio), num
(the number alone), num1 and num2 (fixed decimals), and int. Without one, a time uses ns and
a percentage pct.

A whole generated block sits between <!--gen:NAME--> and <!--/gen:NAME-->; the tables (and
the hive-occupancy chart, drawn by occupancy_chart.py, and the hive-large chart, by large_chart.py) are defined in TABLES below. Files listed
in GENERATED_FILES are written whole (the same chart as an SVG file, for the Markdown pages). The intro block (in README.md) copies the introduction of
docs/index.html, so the two always read the same. The workloads-* blocks copy the Verdicts table of
benchmarks/workloads/RESULTS.md, row by row, for one container.

    python3 tools/bench/fill_docs.py [--check] [files...]

--check changes nothing; it lists every marker whose text differs from metrics.json or that
names an unknown metric, and exits 1 if there are any.
"""
import argparse
import html
import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import occupancy_chart  # noqa: E402
import large_chart  # noqa: E402

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))
DEFAULT_FILES = ['README.md', 'docs/index.html', 'docs/hive/hive_reference.html',
                 'docs/index_set/index_containers_reference.html', 'docs/hive/README.md',
                 'docs/index_set/README.md', 'docs/hive/hive_variants_and_features.md',
                 'benchmarks/README.md']

MARK = re.compile(r'<!--m:([^ >]+)(?: ([a-z0-9]+))?-->(.*?)<!--/m-->', re.S)
GEN = re.compile(r'<!--gen:([a-z0-9_-]+)-->(.*?)<!--/gen:\1-->', re.S)
# Markdown files use markers that every CommonMark renderer hides, since some (on phones, for
# example) show HTML comments as text: an empty link around a number, and a link reference
# definition on its own line, with blank lines around it, for a block.
MARK_MD = re.compile(r'\[\]\(#m:([^ ?)]+)(?:\?([a-z0-9]+))?\)(.*?)\[\]\(#/m\)', re.S)
GEN_MD = re.compile(r'^\[//\]: # \(gen:([a-z0-9_-]+)\)\n(.*?)\n\[//\]: # \(/gen:\1\)$', re.S | re.M)


class Unknown(Exception):
    pass


def lookup(metrics, ident):
    m = re.fullmatch(r'(min|max)\((.*)\)', ident)
    if m:
        vals = [lookup(metrics, i)[0] for i in m.group(2).split(';')]
        return (min if m.group(1) == 'min' else max)(vals), lookup(metrics, m.group(2).split(';')[0])[1]
    if ident not in metrics:
        raise Unknown(ident)
    return metrics[ident]['value'], metrics[ident]['unit']


def decimals(v):
    a = abs(v)
    return 2 if a < 1 else 1 if a < 10 else 0


def num(v, d=None):
    d = decimals(v) if d is None else d
    return f'{v:,.{d}f}'


def time_unit(ns):
    """The divisor and unit to show a time of ns nanoseconds in."""
    for div, unit in ((1e6, 'ms'), (1e3, 'µs')):
        if ns >= div * 0.9995:
            return div, unit
    return 1, 'ns'


def fmt_values(vals, unit, fmt, is_html):
    """Format one value or a range of values that share a unit."""
    dash = '&ndash;' if is_html else '–'
    fmt = fmt or {'ns': 'ns', 'us': 'us', 'ms': 'ms', 'pct': 'pct'}.get(unit, 'num')
    lo, hi = min(vals), max(vals)
    if fmt in ('ns', 'us', 'ms'):
        scale = {'ns': 1, 'us': 1e3, 'ms': 1e6}.get(unit, 1)
        div, u = time_unit(lo * scale)
        a, b = num(lo * scale / div), num(hi * scale / div, decimals(lo * scale / div))
        u = u.replace('µ', '&micro;') if is_html else u
        return f'{a} {u}' if a == b else f'{a}{dash}{b} {u}'
    if fmt == 'pct':
        a, b = f'{lo:.0f}', f'{hi:.0f}'
        return f'{a}%' if a == b else f'{a}{dash}{b}%'
    if fmt == 'int':
        a, b = f'{lo:,.0f}', f'{hi:,.0f}'
    elif fmt in ('num1', 'num2'):
        d = int(fmt[-1])
        a, b = f'{lo:.{d}f}', f'{hi:.{d}f}'
    else:
        a, b = num(lo), num(hi, decimals(lo))
    return a if a == b else f'{a}{dash}{b}'


def render(metrics, meta, expr, fmt, is_html):
    if expr.startswith('meta.'):
        node = meta
        for part in expr[5:].split('.'):
            if not isinstance(node, dict) or part not in node:
                raise Unknown(expr)
            node = node[part]
        return html.escape(str(node)) if is_html else str(node)
    if '/' in expr:
        top, bottom = expr.split('/', 1)
        r = lookup(metrics, top)[0] / lookup(metrics, bottom)[0]
        text = f'{r:.1f}' if r < 10 else f'{r:.0f}'
        return text + ('&times;' if is_html else '×') if fmt in (None, 'x') else text
    parts = [lookup(metrics, i) for i in expr.split(',')]
    units = {u for _, u in parts}
    if len(units) != 1:
        raise Unknown(f'{expr} (mixed units {sorted(units)})')
    return fmt_values([v for v, _ in parts], units.pop(), fmt, is_html)


# ---- generated tables ----------------------------------------------------------------------

HIVE_LAYOUTS = ('bitmap', 'skipfield', 'simple')


def hive_measured(metrics, meta):
    rows = [
        ('Dense iteration, ns per element', 'hive.ops.iterate_dense.8B', 'num2'),
        ('Iteration at 75% occupancy (random holes), ns per element', 'hive.ops.iterate_75pct_occupancy_scattered.8B', 'num2'),
        ('Iteration at 50% occupancy (random holes), ns per element', 'hive.ops.iterate_50pct_occupancy_scattered.8B', 'num2'),
        ('Insert into erased slots, ns', 'hive.ops.insert_into_erased_slots.8B', 'num1'),
        ('Pointer to iterator at 10M elements', 'hive.get_iterator.10M_elements.8B', 'ns'),
        ('Memory overhead at 1M elements', 'hive.memory.1M_elements.8B', 'pct'),
        ('Memory overhead at 100K elements', 'hive.memory.100k_elements.8B', 'pct'),
        ('Build a 100-element hive, ns per element', 'hive.build_small.100_element_hive.8B', 'num1'),
        ('Build a 1M-element hive, ns per element', 'hive.build_large.1M_element_hive.8B', 'num1'),
        ('Build a 100M-element hive, ns per element', 'hive.build_large.100M_element_hive.8B', 'num1'),
    ]
    out = ['<table class="mx stack"><thead><tr><th>Measure</th><th>bitmap</th><th>skipfield</th>'
           '<th>simple</th><th class="plf">plf::hive</th></tr></thead><tbody>']
    for label, base, fmt in rows:
        vals = {l: lookup(metrics, f'{base}.{l}') for l in HIVE_LAYOUTS}
        text = {l: fmt_values([v], u, fmt, True) for l, (v, u) in vals.items()}
        best = min(v for v, _ in vals.values())
        worst = max(v for v, _ in vals.values())
        best_t = {text[l] for l in HIVE_LAYOUTS if vals[l][0] == best}
        worst_t = {text[l] for l in HIVE_LAYOUTS if vals[l][0] == worst}
        cells = []
        for l in HIVE_LAYOUTS:
            cls = ' class="good"' if text[l] in best_t else ' class="bad"' if text[l] in worst_t else ''
            cells.append(f'<td{cls}><!--m:{base}.{l} {fmt}-->{text[l]}<!--/m--></td>')
        if f'{base}.plf' in metrics:
            v, u = lookup(metrics, f'{base}.plf')
            cells.append(f'<td class="plf"><!--m:{base}.plf {fmt}-->{fmt_values([v], u, fmt, True)}<!--/m--></td>')
        else:
            cells.append('<td class="plf">&mdash;</td>')
        out.append(f'<tr><td>{html.escape(label)}</td>{"".join(cells)}</tr>')
    out.append('</tbody></table>')
    return '\n'.join(out)


def hive_measured_md(metrics, meta):
    cols = [('Dense iteration (ns/element)', 'hive.ops.iterate_dense.8B', 'num2'),
            ('Iteration, 75% occupancy (ns/element)', 'hive.ops.iterate_75pct_occupancy_scattered.8B', 'num2'),
            ('Iteration, 50% occupancy (ns/element)', 'hive.ops.iterate_50pct_occupancy_scattered.8B', 'num2'),
            ('Insert into erased slots (ns)', 'hive.ops.insert_into_erased_slots.8B', 'num1'),
            ('Pointer to iterator, 10M elements (ns)', 'hive.get_iterator.10M_elements.8B', 'int'),
            ('Memory overhead, 1M elements (%)', 'hive.memory.1M_elements.8B', 'int'),
            ('Memory overhead, 100K elements (%)', 'hive.memory.100k_elements.8B', 'int'),
            ('Build a 100-element hive (ns/element)', 'hive.build_small.100_element_hive.8B', 'num1'),
            ('Build a 1M-element hive (ns/element)', 'hive.build_large.1M_element_hive.8B', 'num1'),
            ('Build a 100M-element hive (ns/element)', 'hive.build_large.100M_element_hive.8B', 'num1')]
    rows = [('reference', 'simple'), ('hive\\_skipfield', 'skipfield'), ('hive\\_bitmap', 'bitmap'), ('plf::hive', 'plf')]
    out = ['| Variant | ' + ' | '.join(c for c, _, _ in cols) + ' |', '| --- ' * (len(cols) + 1) + '|']
    for name, key in rows:
        if f'{cols[0][1]}.{key}' not in metrics:
            continue
        cells = [fmt_values([lookup(metrics, f'{b}.{key}')[0]], '', f, False) for _, b, f in cols]
        out.append(f'| {name} | ' + ' | '.join(cells) + ' |')
    return '\n'.join(out)


def hive_traversal_md(metrics, meta):
    """The ways to visit every element of a hive, side by side (benchmarks/hive/bench_blocks.cpp)."""
    cols = [('plain loop', 'plain'), ('`blocks() \\| views::join`', 'blocks_join'),
            ('`blocks()` + `b.for_each`', 'blocks_for_each'), ('`h.for_each`', 'for_each'),
            ('`parallel_for_each`', 'parallel_cheap')]
    out = ['| Layout, occupancy | ' + ' | '.join(c for c, _ in cols) + ' |',
           '| --- ' + '| ---: ' * len(cols) + '|']
    for layout in HIVE_LAYOUTS:
        for pct in (100, 50, 10):
            cells = [num(lookup(metrics, f'hive.blocks.{layout}.{pct}pct_occupancy.{k}')[0], 2) for _, k in cols]
            out.append(f'| {layout}, {pct}% | ' + ' | '.join(cells) + ' |')
    return '\n'.join(out)


def workload_verdicts(container):
    """The rows of the Verdicts table in benchmarks/workloads/RESULTS.md for one container."""
    def build(metrics, meta):
        path = os.path.join(ROOT, 'benchmarks', 'workloads', 'RESULTS.md')
        with open(path, encoding='utf-8') as f:
            text = f.read()
        part = text.split('## Verdicts', 1)[1].split('\n## ', 1)[0]
        rows = [r.strip().strip('|').split('|') for r in part.splitlines() if r.startswith('|')]
        head, body = [c.strip() for c in rows[0]], rows[2:]

        def md(t):
            t = html.escape(t.strip())
            return re.sub(r'\*\*(.+?)\*\*', r'<strong>\1</strong>', t)

        out = ['<table class="stack"><thead><tr><th>Workload</th><th>Suitability</th><th>Why</th>'
               '<th>Result at 100M</th><th>Best pick</th></tr></thead><tbody>']
        for r in body:
            c = dict(zip(head, (x.strip() for x in r)))
            if c.get('For') != container:
                continue
            label = c['Suitability']
            if label not in ('Good', 'Neutral', 'Bad'):
                raise Unknown(f'suitability must be Good, Neutral or Bad, not {label!r}, in {path}')
            cls = {'Good': ' class="good"', 'Bad': ' class="bad"'}.get(label, '')
            out.append(f'<tr><td>{md(c["Workload"])}</td><td{cls}>{md(label)}</td><td>{md(c["Why"])}</td>'
                       f'<td>{md(c["Result at 100M"])}</td><td>{md(c["Pick"])}</td></tr>')
        out.append('</tbody></table>')
        if len(out) == 2:
            raise Unknown(f'no {container} rows in the Verdicts table of {path}')
        return '\n'.join(out)
    return build


def overview_intro(metrics, meta):
    """The introduction of docs/index.html (the paragraphs after its <h1>), as Markdown."""
    import textwrap
    with open(os.path.join(ROOT, 'docs', 'index.html'), encoding='utf-8') as f:
        text = f.read()
    body = text.split('<h1>', 1)[1].split('</h1>', 1)[1]
    paras = []
    for m in re.finditer(r'\s*<p>(.*?)</p>', body, re.S):
        if body[:m.start()].strip() and not paras:
            break
        if paras and body[paras[-1][1]:m.start()].strip():
            break
        paras.append((m.group(1), m.end()))
    out = []
    for t, _ in paras:
        t = re.sub(r'<code>(.*?)</code>', r'`\1`', t)
        t = re.sub(r'</?strong>', '**', t)
        t = re.sub(r'</?em>', '*', t)
        t = re.sub(r'<a href="(?!https?:)([^"]*)">(.*?)</a>', r'[\2](docs/\1)', t)
        t = re.sub(r'<a href="([^"]*)">(.*?)</a>', r'[\2](\1)', t)
        t = html.unescape(re.sub(r'<[^>]+>', '', t))
        out.append(textwrap.fill(t, 100, break_long_words=False, break_on_hyphens=False))
    if not out:
        raise Unknown('no introduction in docs/index.html')
    return '\n\n'.join(out)


def hive_occupancy(metrics, meta):
    try:
        return occupancy_chart.svg(metrics, meta)
    except occupancy_chart.Missing as e:
        raise Unknown(str(e))


def hive_occupancy_ops(metrics, meta):
    try:
        return occupancy_chart.ops_svg(metrics, meta)
    except occupancy_chart.Missing as e:
        raise Unknown(str(e))


def hive_large(metrics, meta):
    try:
        return large_chart.svg(metrics, meta)
    except occupancy_chart.Missing as e:
        raise Unknown(str(e))


TABLES = {'intro': overview_intro, 'hive-occupancy': hive_occupancy, 'hive-occupancy-ops': hive_occupancy_ops, 'hive-large': hive_large, 'hive-measured': hive_measured, 'hive-measured-md': hive_measured_md,
          'hive-traversal-md': hive_traversal_md,
          'workloads-hive': workload_verdicts('hive'), 'workloads-index-set': workload_verdicts('index_set')}


# Whole files generated from metrics.json (the occupancy charts, for the Markdown pages).
GENERATED_FILES = {'docs/hive/hive_occupancy.svg': lambda m, meta: occupancy_chart.svg(m, meta) + '\n',
                   'docs/hive/hive_occupancy_ops.svg': lambda m, meta: occupancy_chart.ops_svg(m, meta) + '\n',
                   'docs/hive/hive_large.svg': lambda m, meta: large_chart.svg(m, meta) + '\n'}


# ---- driver ------------------------------------------------------------------------------

def fill_text(text, metrics, meta, is_html, problems, name):
    def gen(m):
        if m.group(1) not in TABLES:
            problems.append(f'{name}: unknown generated block {m.group(1)}')
            return m.group(0)
        try:
            body = TABLES[m.group(1)](metrics, meta)
        except Unknown as e:
            problems.append(f'{name}: block {m.group(1)} needs unknown metric {e}')
            return m.group(0)
        if body.strip() != m.group(2).strip():
            problems.append(f'{name}: block {m.group(1)} differs from metrics.json')
        if not is_html:
            return f'[//]: # (gen:{m.group(1)})\n\n{body}\n\n[//]: # (/gen:{m.group(1)})'
        return f'<!--gen:{m.group(1)}-->\n{body}\n<!--/gen:{m.group(1)}-->'

    def mark(m):
        try:
            new = render(metrics, meta, m.group(1), m.group(2), is_html)
        except Unknown as e:
            problems.append(f'{name}: unknown metric {e}')
            return m.group(0)
        if new != m.group(3):
            problems.append(f'{name}: {m.group(1)}: "{m.group(3)}" -> "{new}"')
        if not is_html:
            fmt = f'?{m.group(2)}' if m.group(2) else ''
            return f'[](#m:{m.group(1)}{fmt}){new}[](#/m)'
        fmt = f' {m.group(2)}' if m.group(2) else ''
        return f'<!--m:{m.group(1)}{fmt}-->{new}<!--/m-->'

    if is_html:
        return MARK.sub(mark, GEN.sub(gen, text))
    return MARK_MD.sub(mark, GEN_MD.sub(gen, text))


def load(path):
    with open(path) as f:
        data = json.load(f)
    return data['metrics'], data.get('meta', {})


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('files', nargs='*', help='files to fill (default: the docs and READMEs)')
    ap.add_argument('--metrics', default=os.path.join(ROOT, 'benchmarks', 'results', 'metrics.json'))
    ap.add_argument('--check', action='store_true', help='report differences, change nothing')
    args = ap.parse_args(argv)
    metrics, meta = load(args.metrics)
    files = args.files or [os.path.join(ROOT, f) for f in DEFAULT_FILES]
    problems, changed, marks = [], 0, 0
    for path in files:
        with open(path, encoding='utf-8') as f:
            old = f.read()
        before = len(problems)
        new = fill_text(old, metrics, meta, not path.endswith('.md'), problems, os.path.relpath(path, ROOT))
        html_file = not path.endswith('.md')
        marks += len((MARK if html_file else MARK_MD).findall(new)) + len((GEN if html_file else GEN_MD).findall(new))
        if not args.check and new != old:
            with open(path, 'w', encoding='utf-8') as f:
                f.write(new)
            changed += 1
        if args.check is False:
            # Only unknown metrics are problems when filling; differences are what we fix.
            problems[before:] = [p for p in problems[before:] if 'unknown' in p]
    if not args.files:
        for rel, make in GENERATED_FILES.items():
            path = os.path.join(ROOT, rel)
            try:
                body = make(metrics, meta)
            except occupancy_chart.Missing as e:
                problems.append(f'{rel}: needs unknown metric {e}')
                continue
            old = open(path, encoding='utf-8').read() if os.path.exists(path) else None
            if body != old:
                if args.check:
                    problems.append(f'{rel}: differs from metrics.json')
                else:
                    with open(path, 'w', encoding='utf-8') as f:
                        f.write(body)
                    changed += 1
    for p in problems:
        print(p)
    if args.check:
        print(f'{marks} markers in {len(files)} files; {len(problems)} differ from metrics.json')
    else:
        print(f'{marks} markers in {len(files)} files; {changed} files updated')
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
