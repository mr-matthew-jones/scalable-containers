# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 Matthew Jones
"""Names for the rows of the hive benchmark's CSV (benchmarks/hive/results.csv).

Each row becomes one metric, hive.<group>.<measurement>.<element size>.<layout>, for example
hive.ops.iterate_dense.8B.skipfield or hive.memory.1M_elements.8B.bitmap.
"""
import csv
import re

GROUPS = {
    'operations (1M elements)': 'ops',
    'workloads': 'workload',
    'memory (mean of 40 heap states)': 'memory',
    'allocation calls (mean of 40 heap states)': 'alloc_calls',
    'building small hives': 'build_small',
    'building large hives': 'build_large',
    'get_iterator scaling': 'get_iterator',
    'get_iterator occupancy': 'get_iterator_occupancy',
    'iterator ordering': 'ordering',
}
VARIANTS = {'hive_bitmap': 'bitmap', 'hive_skipfield': 'skipfield', 'hive_simple': 'simple', 'plf::hive': 'plf'}
# Wording dropped from measurement names, because the group already says it.
DROP = ('get_iterator then ++, ', 'allocation calls to build ', 'overhead at ')


def unit(u):
    """'ns/element' -> 'ns', 'us/frame' -> 'us', '% over payload' -> 'pct'."""
    u = u.split('/')[0].split(' ')[0]
    return 'pct' if u == '%' else u


def _abbrev(m):
    n = int(m.group(0).replace(',', ''))
    for div, suffix in ((10**9, 'G'), (10**6, 'M'), (10**3, 'k')):
        if n >= div and n % div == 0:
            return f'{n // div}{suffix}'
    return str(n)


def slug(text):
    """'iterate: 50% occupancy (scattered)' -> 'iterate_50pct_occupancy_scattered'; 1000000 -> 1M."""
    for d in DROP:
        text = text.replace(d, '')
    text = re.sub(r'^build ', '', text).lower()
    text = re.sub(r'\d[\d,]*\d|\d', _abbrev, text)
    text = re.sub(r'(\d)([mg])\b', lambda m: m.group(1) + m.group(2).upper(), text)
    text = text.replace('%', 'pct').replace('++', 'next')
    return re.sub(r'[^A-Za-z0-9]+', '_', text).strip('_')


def metric_id(row):
    return '.'.join(['hive', GROUPS.get(row['group'], slug(row['group'])), slug(row['metric']),
                     row['element'], VARIANTS.get(row['variant'], slug(row['variant']))])


def read(path):
    out = []
    with open(path, newline='') as f:
        for row in csv.DictReader(f):
            out.append({'id': metric_id(row), 'value': float(row['value']),
                        'unit': unit(row['unit']),
                        'label': f"{row['group']}: {row['metric']} ({row['element']}, {row['variant']})"})
    return out
