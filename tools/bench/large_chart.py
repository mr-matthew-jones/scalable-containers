# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 Matthew Jones
"""The iteration-at-scale chart, from the hive.large.* metrics (benchmarks/hive/bench_large.cpp):
ns per live element against occupancy for 100M slots of 16-byte elements, with a trivial visitor.
Colour is the container, line style how it is walked: for_each with its prefetching, for_each
without it, or a plain loop. A std::vector of only the live elements, walked by a plain loop,
is the packed-array reference.

fill_docs.py puts it in the hive reference (the hive-large block) and writes it as
docs/hive/hive_large.svg for the Markdown pages. The y axis is logarithmic, since the cost per
live element grows about twentyfold from a full hive to one 5% full. Standard library only.
Colours follow the docs' CSS variables, as in occupancy_chart.py."""
import html
import math

from occupancy_chart import Missing

# Container: (metric name, label, colour in the page, colour standing alone).
CONTAINERS = (('skipfield', 'skipfield', 'light-dark(#257de0,#338ced)', '#257de0'),
              ('bitmap', 'bitmap', 'light-dark(#f47230,#e76624)', '#f47230'),
              ('plf', 'plf::hive', 'light-dark(#7a52c7,#9a76e0)', '#7a52c7'),
              ('vector', 'vector (live only)', 'light-dark(#2e9e5b,#3fb56e)', '#2e9e5b'))
# How it is walked: (metric suffix, label, dash pattern or '').
LOOPS = (('for_each', 'for_each', ''),
         ('for_each_noprefetch', 'for_each, no prefetch', '6 4'),
         ('plain', 'plain loop', '2 4'))
SERIES = (('skipfield', 'for_each'), ('skipfield', 'for_each_noprefetch'), ('skipfield', 'plain'),
          ('bitmap', 'for_each'), ('bitmap', 'for_each_noprefetch'), ('bitmap', 'plain'),
          ('plf', 'plain'), ('vector', 'plain'))
ID = 'hive.large.{pct}pct.16B.{c}.{loop}'


def points(metrics):
    """{(container, loop): [(occupancy %, ns), ...]} sorted by occupancy; plf is optional."""
    out = {}
    for c, loop in SERIES:
        prefix, suffix = 'hive.large.', f'pct.16B.{c}.{loop}'
        pts = sorted((int(k[len(prefix):-len(suffix)]), v['value'])
                     for k, v in metrics.items() if k.startswith(prefix) and k.endswith(suffix))
        if pts:
            out[c, loop] = pts
        elif c != 'plf':
            raise Missing(ID.format(pct='*', c=c, loop=loop))
    return out


def svg(metrics, meta=None):
    data = points(metrics)
    W, H = 800, 470
    L, R, T, B = 52, 230, 92, 50
    pw, ph = W - L - R, H - T - B
    vals = [v for pts in data.values() for _, v in pts]
    lo = 10 ** math.floor(math.log10(min(vals)))
    hi = 10 ** math.ceil(math.log10(max(vals)))
    X = lambda v: L + v / 100 * pw
    Y = lambda v: T + ph - (math.log10(v) - math.log10(lo)) / (math.log10(hi) - math.log10(lo)) * ph
    colour = {c: col for c, _, col, _ in CONTAINERS}
    label_of = {c: name for c, name, _, _ in CONTAINERS}
    loop_of = {loop: (name, dash) for loop, name, dash in LOOPS}

    o = [f'<svg class="lrg" xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {H}" '
         f'style="max-width:100%;height:auto" role="img" aria-labelledby="lrg-title">',
         '<style>.lrg text{font:12px "Noto Sans",system-ui,sans-serif;fill:var(--mute,#62656b)}'
         '.lrg .ink{fill:var(--ink,#1b1b1b)}.lrg .bg{fill:var(--bg,#fff)}'
         '.lrg .grid{stroke:var(--line,#d7d9de);stroke-width:1}'
         + ''.join(f'.lrg .l-{c}{{stroke:{col};fill:none}}.lrg .d-{c}{{stroke:{col};fill:{col}}}'
                   for c, _, col, _ in CONTAINERS)
         + '.lrg polyline{stroke-width:2;stroke-linejoin:round;stroke-linecap:round}</style>',
         '<title id="lrg-title">Iteration cost per live element against occupancy at 100M slots: '
         'hive_skipfield and hive_bitmap through for_each with and without prefetching and a plain '
         'loop, plf::hive, and a vector of the live elements</title>',
         f'<rect class="bg" width="{W}" height="{H}"/>',
         f'<text class="ink" x="{L}" y="24" style="font-size:16px;font-weight:600">'
         'Iteration at scale: 100M slots</text>',
         f'<text x="{L}" y="42">ns per live element, log scale, lower is better. 100M 16-byte '
         'elements inserted, then erased at</text>',
         f'<text x="{L}" y="57">random down to the occupancy shown. The visitor clears one member. '
         'The vector holds only the live</text>',
         f'<text x="{L}" y="72">elements, walked by a plain loop: the packed-array reference.</text>']
    v = lo
    while v <= hi * 1.0001:
        for m in (1, 2, 5):
            t = v * m
            if t > hi * 1.0001:
                break
            y = Y(t)
            o.append(f'<line class="grid" x1="{L}" x2="{L + pw}" y1="{y:.1f}" y2="{y:.1f}"'
                     + ('' if m == 1 else ' style="stroke-dasharray:2 3"') + '/>')
            o.append(f'<text x="{L - 8}" y="{y + 4:.1f}" text-anchor="end">{t:g}</text>')
        v *= 10
    for p in range(0, 101, 10):
        o.append(f'<text x="{X(p):.1f}" y="{T + ph + 20}" text-anchor="middle">{p}%</text>')
    o.append(f'<text x="{L + pw / 2:.0f}" y="{H - 8}" text-anchor="middle">'
             'occupancy (live elements as a share of slots)</text>')
    o.append(f'<text x="14" y="{T + ph / 2:.0f}" text-anchor="middle" '
             f'transform="rotate(-90 14 {T + ph / 2:.0f})">ns / live element</text>')

    ends = []
    for c, loop in SERIES:
        if (c, loop) not in data:
            continue
        pts = data[c, loop]
        xy = [(X(p), Y(val)) for p, val in pts]
        name, dash = loop_of[loop]
        d = f' stroke-dasharray="{dash}"' if dash else ''
        o.append(f'<polyline class="l-{c}" points="' + ' '.join(f'{x:.1f},{y:.1f}' for x, y in xy)
                 + f'"{d}/>')
        label = label_of[c] if c in ('plf', 'vector') else f'{label_of[c]}, {name}'
        for (x, y), (p, val) in zip(xy, pts):
            o.append(f'<circle class="d-{c}" cx="{x:.1f}" cy="{y:.1f}" r="3">'
                     f'<title>{html.escape(label)} at {p}% occupancy: {val:.2f} ns</title></circle>')
        ends.append([xy[-1][1], label])
    ends.sort()  # end labels, spread at least 15 px apart, kept inside the plot
    for i in range(1, len(ends)):
        ends[i][0] = max(ends[i][0], ends[i - 1][0] + 15)
    ends[-1][0] = min(ends[-1][0], T + ph - 4)
    for i in range(len(ends) - 2, -1, -1):
        ends[i][0] = min(ends[i][0], ends[i + 1][0] - 15)
    for y, label in ends:
        o.append(f'<text class="ink" x="{X(100) + 10:.1f}" y="{y + 4:.1f}">{html.escape(label)}</text>')

    lx, ly = L + pw - 440, T + 4  # legend, top right: line style is how the container is walked
    for i, (_, name, dash) in enumerate(LOOPS):
        x = lx + i * 165
        d = f' stroke-dasharray="{dash}"' if dash else ''
        o.append(f'<line style="stroke:var(--mute,#62656b);stroke-width:2" x1="{x}" x2="{x + 22}" '
                 f'y1="{ly + 6}" y2="{ly + 6}"{d}/><text class="ink" x="{x + 28}" y="{ly + 10}">'
                 f'{html.escape(name)}</text>')
    o.append('</svg>')
    return '\n'.join(o)
