#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 Matthew Jones
"""Draw chart.svg from results.csv (written by sweep.cpp): iteration cost per live element
against the fraction erased at random, for both scalable hive layouts, plain loop and for_each.
Standard library only.  Usage: python3 plot.py [results.csv] [chart.svg]"""
import csv
import sys
from pathlib import Path

here = Path(__file__).resolve().parent
src = Path(sys.argv[1]) if len(sys.argv) > 1 else here / "results.csv"
out = Path(sys.argv[2]) if len(sys.argv) > 2 else here / "chart.svg"
rows = list(csv.DictReader(src.open()))
xs = [float(r["erased_pct"]) for r in rows]

BLUE, ORANGE = "#257de0", "#f47230"  # skipfield, bitmap
series = [  # column, label, colour, dashed
    ("skipfield_loop", "skipfield, plain loop", BLUE, True),
    ("skipfield_for_each", "skipfield, for_each", BLUE, False),
    ("bitmap_loop", "bitmap, plain loop", ORANGE, True),
    ("bitmap_for_each", "bitmap, for_each", ORANGE, False),
]
W, H = 760, 460
L, R, T, B = 56, 170, 78, 52  # plot margins
pw, ph = W - L - R, H - T - B
ymax = max(8.0, max(float(r[c]) for r in rows for c, *_ in series))
ymax = float(int(ymax + 0.999))
X = lambda v: L + v / 100 * pw
Y = lambda v: T + ph - v / ymax * ph

o = [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {H}" width="{W}" height="{H}" '
     'font-family="system-ui, -apple-system, Segoe UI, sans-serif" role="img" '
     'aria-label="Iteration cost per element against fraction erased, hive_skipfield and hive_bitmap">',
     f'<rect width="{W}" height="{H}" fill="#ffffff"/>',
     f'<text x="{L}" y="28" font-size="17" font-weight="600" fill="#191919">'
     'Hive iteration cost vs. fraction erased at random</text>',
     f'<text x="{L}" y="50" font-size="12.5" fill="#666666">'
     'ns per live element (lower is better) · 1M 8-byte elements inserted, then erased at random · '
     'best of 75 runs</text>']
for v in range(0, int(ymax) + 1):  # grid and y labels
    y = Y(v)
    o.append(f'<line x1="{L}" x2="{L + pw}" y1="{y:.1f}" y2="{y:.1f}" stroke="#e6e6e6" stroke-width="1"/>')
    o.append(f'<text x="{L - 8}" y="{y + 4:.1f}" font-size="12" fill="#666666" text-anchor="end">{v}</text>')
for v in range(0, 101, 10):  # x labels
    o.append(f'<text x="{X(v):.1f}" y="{T + ph + 20}" font-size="12" fill="#666666" '
             f'text-anchor="middle">{v}%</text>')
o.append(f'<line x1="{L}" x2="{L + pw}" y1="{T + ph}" y2="{T + ph}" stroke="#999999" stroke-width="1"/>')
o.append(f'<text x="{L + pw / 2}" y="{H - 10}" font-size="12.5" fill="#666666" text-anchor="middle">'
         'erased at random (100% leaves no elements, so the last point is 95%)</text>')
o.append(f'<text x="14" y="{T + ph / 2}" font-size="12.5" fill="#666666" text-anchor="middle" '
         f'transform="rotate(-90 14 {T + ph / 2})">ns / element</text>')

ends = []
for col, label, colour, dashed in series:
    pts = [(X(x), Y(float(r[col]))) for x, r in zip(xs, rows)]
    d = " ".join(f"{px:.1f},{py:.1f}" for px, py in pts)
    dash = ' stroke-dasharray="6 4"' if dashed else ""
    o.append(f'<polyline points="{d}" fill="none" stroke="{colour}" stroke-width="2"{dash} '
             'stroke-linejoin="round" stroke-linecap="round"/>')
    for (px, py), r in zip(pts, rows):
        fill = "#ffffff" if dashed else colour
        o.append(f'<circle cx="{px:.1f}" cy="{py:.1f}" r="4" fill="{fill}" stroke="{colour}" '
                 f'stroke-width="2"><title>{label}, {r["erased_pct"]}% erased: '
                 f'{float(r[col]):.2f} ns</title></circle>')
    ends.append([pts[-1][1], label, colour])

ends.sort()  # spread the end labels at least 16 px apart
for i in range(1, len(ends)):
    ends[i][0] = max(ends[i][0], ends[i - 1][0] + 16)
for y, label, colour in ends:
    o.append(f'<text x="{X(xs[-1]) + 12:.1f}" y="{y + 4:.1f}" font-size="12.5" fill="#191919">{label}</text>')

lx = L + 8  # legend: line style = method, colour = layout
o.append(f'<g font-size="12" fill="#444444">'
         f'<line x1="{lx}" x2="{lx + 22}" y1="{T + 6}" y2="{T + 6}" stroke="#666" stroke-width="2"/>'
         f'<text x="{lx + 28}" y="{T + 10}">for_each</text>'
         f'<line x1="{lx + 96}" x2="{lx + 118}" y1="{T + 6}" y2="{T + 6}" stroke="#666" stroke-width="2" '
         f'stroke-dasharray="6 4"/><text x="{lx + 124}" y="{T + 10}">plain loop</text>'
         f'<rect x="{lx + 204}" y="{T}" width="12" height="12" rx="2" fill="{BLUE}"/>'
         f'<text x="{lx + 222}" y="{T + 10}">skipfield</text>'
         f'<rect x="{lx + 290}" y="{T}" width="12" height="12" rx="2" fill="{ORANGE}"/>'
         f'<text x="{lx + 308}" y="{T + 10}">bitmap</text></g>')
o.append("</svg>")
out.write_text("\n".join(o) + "\n")
print(f"wrote {out}")
