# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 Matthew Jones
"""The occupancy chart: iteration cost per live element against occupancy, for both scalable hive
layouts, plain loop and for_each, from the hive.occupancy.* metrics (benchmarks/hive/
bench_occupancy.cpp). fill_docs.py puts it in the hive reference (the hive-occupancy block) and
writes it as docs/hive/hive_occupancy.svg for the Markdown pages. Standard library only.

The colours come from the page's own CSS variables where there are any (--ink, --mute, --line,
--bg), so the chart follows the docs' light and dark themes; standing alone it uses the light
fallbacks."""
import html

LAYOUTS = (('skipfield', 'light-dark(#257de0,#338ced)', '#257de0'),
           ('bitmap', 'light-dark(#f47230,#e76624)', '#f47230'))
LOOPS = (('for_each', 'for_each', False), ('plain', 'plain loop', True))
ID = 'hive.occupancy.{pct}pct.8B.{layout}.{loop}'


class Missing(KeyError):
    pass


def points(metrics):
    """{(layout, loop): [(occupancy %, ns), ...]} sorted by occupancy."""
    out = {}
    for layout, _, _ in LAYOUTS:
        for loop, _, _ in LOOPS:
            prefix, suffix = 'hive.occupancy.', f'pct.8B.{layout}.{loop}'
            pts = sorted((int(k[len(prefix):-len(suffix)]), v['value'])
                         for k, v in metrics.items() if k.startswith(prefix) and k.endswith(suffix))
            if not pts:
                raise Missing(ID.format(pct='*', layout=layout, loop=loop))
            out[layout, loop] = pts
    return out


def svg(metrics, meta=None):
    data = points(metrics)
    W, H = 760, 450
    L, R, T, B = 52, 150, 74, 50
    pw, ph = W - L - R, H - T - B
    top = max(v for pts in data.values() for _, v in pts)
    step = 1 if top <= 10 else 2
    ymax = step * -(-top // step)
    X = lambda v: L + v / 100 * pw
    Y = lambda v: T + ph - v / ymax * ph

    o = [f'<svg class="occ" xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {H}" '
         f'style="max-width:100%;height:auto" role="img" aria-labelledby="occ-title">',
         '<style>.occ text{font:12px "Noto Sans",system-ui,sans-serif;fill:var(--mute,#62656b)}'
         '.occ .ink{fill:var(--ink,#1b1b1b)}.occ .bg{fill:var(--bg,#fff)}'
         '.occ .grid{stroke:var(--line,#d7d9de);stroke-width:1}'
         + ''.join(f'.occ .l-{n}{{stroke:{c};fill:none}}.occ .d-{n}{{stroke:{c};fill:{c}}}'
                   f'.occ .o-{n}{{stroke:{c};fill:var(--bg,#fff)}}' for n, c, _ in LAYOUTS)
         + '.occ polyline{stroke-width:2;stroke-linejoin:round;stroke-linecap:round}</style>',
         '<title id="occ-title">Iteration cost per live element against occupancy, '
         'hive_skipfield and hive_bitmap, plain loop and for_each</title>',
         f'<rect class="bg" width="{W}" height="{H}"/>',
         f'<text class="ink" x="{L}" y="24" style="font-size:16px;font-weight:600">'
         'Iteration cost against occupancy</text>',
         f'<text x="{L}" y="42">ns per live element, lower is better. 1M 8-byte elements inserted, '
         'then erased at random</text>',
         f'<text x="{L}" y="57">down to the occupancy shown; 100% is a full, dense hive.</text>']
    v = 0
    while v <= ymax:
        y = Y(v)
        o.append(f'<line class="grid" x1="{L}" x2="{L + pw}" y1="{y:.1f}" y2="{y:.1f}"/>')
        o.append(f'<text x="{L - 8}" y="{y + 4:.1f}" text-anchor="end">{v:g}</text>')
        v += step
    for v in range(0, 101, 10):
        o.append(f'<text x="{X(v):.1f}" y="{T + ph + 20}" text-anchor="middle">{v}%</text>')
    o.append(f'<text x="{L + pw / 2:.0f}" y="{H - 8}" text-anchor="middle">'
             'occupancy (live elements as a share of slots)</text>')
    o.append(f'<text x="14" y="{T + ph / 2:.0f}" text-anchor="middle" '
             f'transform="rotate(-90 14 {T + ph / 2:.0f})">ns / element</text>')

    ends = []
    for layout, _, _ in LAYOUTS:
        for loop, loop_name, dashed in LOOPS:
            pts = data[layout, loop]
            xy = [(X(p), Y(val)) for p, val in pts]
            dash = ' stroke-dasharray="6 4"' if dashed else ''
            o.append(f'<polyline class="l-{layout}" points="'
                     + ' '.join(f'{x:.1f},{y:.1f}' for x, y in xy) + f'"{dash}/>')
            label = f'{layout}, {loop_name}'
            for (x, y), (p, val) in zip(xy, pts):
                cls = f'o-{layout}' if dashed else f'd-{layout}'
                o.append(f'<circle class="{cls}" cx="{x:.1f}" cy="{y:.1f}" r="3.5" stroke-width="2">'
                         f'<title>{html.escape(label)} at {p}% occupancy: {val:.2f} ns</title></circle>')
            ends.append([xy[-1][1], label])
    ends.sort()  # end labels, spread at least 15 px apart, kept above the axis
    for i in range(1, len(ends)):
        ends[i][0] = max(ends[i][0], ends[i - 1][0] + 15)
    ends[-1][0] = min(ends[-1][0], T + ph - 4)
    for i in range(len(ends) - 2, -1, -1):
        ends[i][0] = min(ends[i][0], ends[i + 1][0] - 15)
    for y, label in ends:
        o.append(f'<text class="ink" x="{X(100) + 10:.1f}" y="{y + 4:.1f}">{html.escape(label)}</text>')

    lx, ly = L + pw - 380, T + 4  # legend, top right: colour is the layout, line style the loop
    o.append(f'<line class="l-skipfield" x1="{lx}" x2="{lx + 22}" y1="{ly + 6}" y2="{ly + 6}" stroke-width="2"/>'
             f'<text class="ink" x="{lx + 28}" y="{ly + 10}">skipfield</text>'
             f'<line class="l-bitmap" x1="{lx + 96}" x2="{lx + 118}" y1="{ly + 6}" y2="{ly + 6}" stroke-width="2"/>'
             f'<text class="ink" x="{lx + 124}" y="{ly + 10}">bitmap</text>'
             f'<line class="grid" style="stroke:var(--mute,#62656b);stroke-width:2" x1="{lx + 186}" '
             f'x2="{lx + 208}" y1="{ly + 6}" y2="{ly + 6}"/>'
             f'<text class="ink" x="{lx + 214}" y="{ly + 10}">for_each</text>'
             f'<line class="grid" style="stroke:var(--mute,#62656b);stroke-width:2" stroke-dasharray="6 4" '
             f'x1="{lx + 284}" x2="{lx + 306}" y1="{ly + 6}" y2="{ly + 6}"/>'
             f'<text class="ink" x="{lx + 312}" y="{ly + 10}">plain loop</text>')
    o.append('</svg>')
    return '\n'.join(o)
