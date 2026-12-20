# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 Matthew Jones
"""Run the benchmarks, save the results as named metrics, and copy them into the docs.

    python3 tools/bench/run_benchmarks.py                  # build in build/bench, run all
    python3 tools/bench/run_benchmarks.py --plf            # also measure plf::hive (fetched)
    python3 tools/bench/run_benchmarks.py --only index_set # rerun one benchmark, keep the rest
    python3 tools/bench/run_benchmarks.py --docs-only      # refill the docs from metrics.json
    python3 tools/bench/run_benchmarks.py --workloads --scales="1M 10M"   # opt-in large workloads
    python3 tools/bench/run_benchmarks.py --only hive --benchmark_filter=hive.ops.

or, from a CMake build configured with -DMMJ_BUILD_BENCHMARKS=ON,
cmake --build <dir> --target benchmarks.

The benchmarks are Google Benchmark programs (benchmarks/gbench.hpp gives the conventions); each
writes JSON with --benchmark_out, which gbench_json.py turns into named metrics. Arguments that
start with --benchmark_ are passed to every benchmark program run, so a --benchmark_filter run
replaces only the metrics it measured.

Writes benchmarks/results/metrics.json (every metric, with a note of where and when it was
measured), benchmarks/hive/results.csv (the hive benchmark's own table, also read by the
dashboard in tools/hive/dashboard), then runs fill_docs.py and rebuilds
docs/scalable_containers.html and the interactive results page, docs/results.html. Benchmarks that are not rerun keep their earlier results.
"""
import argparse
import csv
import datetime
import json
import os
import platform
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..'))
sys.path.insert(0, HERE)
import fill_docs  # noqa: E402
import gbench_json  # noqa: E402
import hive_csv  # noqa: E402

METRICS = os.path.join(ROOT, 'benchmarks', 'results', 'metrics.json')
HIVE_CSV = os.path.join(ROOT, 'benchmarks', 'hive', 'results.csv')

# Each benchmark, the executable it runs, and the metric names it owns (replaced on a rerun).
BENCHES = {
    'hive': ('hive_bench', lambda i: i.startswith('hive.') and not i.startswith(('hive.blocks.', 'hive.fancy.', 'hive.occupancy.', 'hive.large.'))),
    # Plain loop and for_each against occupancy: drawn as a chart in the docs.
    'hive_occupancy': ('hive_bench_occupancy', lambda i: i.startswith('hive.occupancy.')),
    # Iteration at 100M slots, with and without for_each's prefetching: drawn as a chart in the
    # docs. Opt-in (--only hive_large --only hive_large_noprefetch): about 2 GB and 15 minutes.
    'hive_large': ('hive_bench_large', lambda i: i.startswith('hive.large.') and not i.endswith('.for_each_noprefetch')),
    'hive_large_noprefetch': ('hive_bench_large_noprefetch', lambda i: i.startswith('hive.large.') and i.endswith('.for_each_noprefetch')),
    'hive_blocks': ('hive_bench_blocks', lambda i: i.startswith('hive.blocks.')),
    'index_set': ('index_set_bench', lambda i: i.startswith('index_set.')),
    'index_map': ('index_map_bench', lambda i: i.startswith('index_map.')),
    # Offset pointers against raw pointers in one arena: opt-in (--only hive_fancy).
    'hive_fancy': ('hive_bench_fancy', lambda i: i.startswith('hive.fancy.')),
    # The index_set tutorial examples at a larger size: opt-in (--only examples).
    'examples': ('examples_bench', lambda i: i.startswith('examples.')),
    # Large-scale workloads: opt-in (--workloads), about 10 GB of memory and over an hour.
    # benchmarks/workloads/run.sh builds and runs them itself.
    'workloads': (None, lambda i: i.startswith('workloads.')),
}
DEFAULT = ['hive', 'hive_occupancy', 'hive_blocks', 'index_set', 'index_map']
WORKLOADS_SH = os.path.join(ROOT, 'benchmarks', 'workloads', 'run.sh')


def sh(cmd, **kw):
    print('+', ' '.join(cmd), flush=True)
    return subprocess.run(cmd, check=True, **kw)


def machine():
    cpu = platform.processor() or platform.machine()
    try:
        with open('/proc/cpuinfo') as f:
            m = re.search(r'^model name\s*:\s*(.+)$', f.read(), re.M)
            if m:
                cpu = re.sub(r'\s+', ' ', m.group(1)).replace('(R)', '').replace('(TM)', '')
    except OSError:
        pass
    return f'{os.cpu_count()} logical CPUs, {cpu.strip()}'


def compiler(build_dir):
    # The binaries are in <build>/benchmarks (or <build>/benchmarks/<config>): find the cache.
    cache = os.path.join(build_dir, 'CMakeCache.txt')
    for up in ('..', os.path.join('..', '..')):
        if not os.path.exists(cache):
            cache = os.path.join(build_dir, up, 'CMakeCache.txt')
    cxx = 'c++'
    if os.path.exists(cache):
        with open(cache) as f:
            m = re.search(r'^CMAKE_CXX_COMPILER:\w+=(.+)$', f.read(), re.M)
            if m:
                cxx = m.group(1)
    try:
        text = subprocess.run([cxx, '--version'], capture_output=True, text=True).stdout
    except OSError:
        return os.path.basename(cxx)
    first = (text.splitlines() or [''])[0]
    m = re.search(r'version (\d+\.\d+)', first)
    if 'clang' in first.lower() and m:
        return ('Apple Clang ' if 'Apple' in first else 'Clang ') + m.group(1)
    m = re.search(r'(\d+\.\d+)\.\d+\s*$', first)
    if 'Free Software Foundation' in text and m:
        return 'GCC ' + m.group(1)
    m = re.search(r'Version (\d+\.\d+)', text)
    if 'Microsoft' in text and m:
        return 'MSVC ' + m.group(1)
    return first.strip() or os.path.basename(cxx)


def configure_and_build(build_dir, plf, targets):
    args = ['cmake', '-S', ROOT, '-B', build_dir, '-DCMAKE_BUILD_TYPE=Release',
            '-DMMJ_BUILD_BENCHMARKS=ON', f'-DMMJ_PLF_COMPARISON={"ON" if plf else "OFF"}']
    sh(args)
    sh(['cmake', '--build', build_dir, '--target', *targets, '-j', str(os.cpu_count() or 2)])


def run_gbench(exe, bench_args):
    """Run a Google Benchmark program; return its JSON output."""
    with tempfile.NamedTemporaryFile('r', suffix='.json', delete=False) as f:
        path = f.name
    try:
        sh([exe, f'--benchmark_out={path}', '--benchmark_out_format=json', *bench_args])
        return gbench_json.load(path)
    finally:
        os.unlink(path)


def run_metric_bench(exe, bench_args):
    return gbench_json.records(run_gbench(exe, bench_args))


def run_workloads(scales, plf_dir):
    with tempfile.NamedTemporaryFile('r', suffix='.jsonl', delete=False) as f:
        path = f.name
    env = {**os.environ, 'MMJ_METRICS_FILE': path, 'MMJ_ROOT': ROOT}
    if plf_dir:
        env['PLF_DIR'] = plf_dir
    try:
        sh(['bash', WORKLOADS_SH] + ([f'--scales={scales}'] if scales else []), env=env)
        with open(path) as f:
            return [json.loads(line) for line in f if line.strip()]
    finally:
        os.unlink(path)


def run_hive_bench(exe, bench_args):
    """Run the hive benchmark and write benchmarks/hive/results.csv from the rows its benchmarks
    are labelled with (with a filter, rows it did not rerun keep their earlier values)."""
    rows = {}
    if bench_args and os.path.exists(HIVE_CSV):
        with open(HIVE_CSV, newline='') as f:
            for row in csv.DictReader(f):
                rows[hive_csv.metric_id(row)] = row
    for name, row, value in gbench_json.csv_rows(run_gbench(exe, bench_args)):
        if hive_csv.metric_id(row) != name:
            raise SystemExit(f'{name}: its results.csv row would be named {hive_csv.metric_id(row)}')
        rows[name] = dict(row, value=value)
    print('>', os.path.relpath(HIVE_CSV, ROOT), flush=True)
    with open(HIVE_CSV, 'w', newline='') as out:
        out.write('group,metric,element,variant,value,unit\n')
        for r in rows.values():
            out.write(f'"{r["group"]}","{r["metric"]}",{r["element"]},"{r["variant"]}",'
                      f'{float(r["value"]):.3f},"{r["unit"]}"\n')
    return hive_csv.read(HIVE_CSV)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('--only', action='append', choices=sorted(BENCHES), help='run only these benchmarks')
    ap.add_argument('--plf', action='store_true', help='include plf::hive in the hive benchmark')
    ap.add_argument('--workloads', action='store_true',
                    help='also run the large-scale workloads (benchmarks/workloads; ~10 GB, over an hour)')
    ap.add_argument('--scales', help='workload scales, e.g. "1M 10M" (passed to benchmarks/workloads/run.sh)')
    ap.add_argument('--build-dir', default=os.path.join(ROOT, 'build', 'bench'))
    ap.add_argument('--binaries', help='use executables already built in this folder; build nothing')
    ap.add_argument('--docs-only', action='store_true', help='only refill the docs from metrics.json')
    args, bench_args = ap.parse_known_args()
    unknown = [a for a in bench_args if not a.startswith('--benchmark_')]
    if unknown:
        ap.error(f'unrecognized arguments: {" ".join(unknown)}')

    data = {'meta': {}, 'metrics': {}}
    if os.path.exists(METRICS):
        with open(METRICS) as f:
            data = json.load(f)

    if not args.docs_only:
        wanted = list(args.only or DEFAULT)
        if args.workloads and 'workloads' not in wanted:
            wanted.append('workloads')
        builds = [b for b in wanted if BENCHES[b][0]]
        bindir = args.binaries
        if not bindir:
            targets = [BENCHES[b][0] for b in builds]
            if not targets:
                pass
            elif 'hive_blocks' in wanted and not args.only:
                # Needs oneTBB; skip it quietly when the target does not exist.
                configure_and_build(args.build_dir, args.plf, [t for t in targets if t != 'hive_bench_blocks'])
                try:
                    sh(['cmake', '--build', args.build_dir, '--target', 'hive_bench_blocks'])
                except subprocess.CalledProcessError:
                    print('hive_bench_blocks not built (needs oneTBB); keeping its earlier results')
                    wanted.remove('hive_blocks')
            else:
                configure_and_build(args.build_dir, args.plf, targets)
            bindir = os.path.join(args.build_dir, 'benchmarks')
        when = {'date': datetime.date.today().strftime('%-d %b %Y'),
                'compiler': compiler(bindir),
                'machine': machine()}
        for name in wanted:
            if name == 'workloads':
                if not os.path.exists(WORKLOADS_SH):
                    print('benchmarks/workloads/run.sh not found; keeping the earlier workload results')
                    continue
                plf_dir = os.path.join(ROOT, 'third_party', 'plf_hive') if args.plf else None
                results = run_workloads(args.scales, plf_dir)
                data['metrics'] = {k: v for k, v in data['metrics'].items() if not BENCHES[name][1](k)}
                for r in results:
                    data['metrics'][r['id']] = {'value': r['value'], 'unit': r['unit']}
                data['meta'][name] = dict(when, scales=args.scales or 'run.sh default')
                continue
            exe = os.path.join(bindir, BENCHES[name][0])
            if not os.path.exists(exe):
                print(f'{exe} not found; keeping the earlier {name} results')
                continue
            results = (run_hive_bench if name == 'hive' else run_metric_bench)(exe, bench_args)
            owns = BENCHES[name][1]
            if bench_args:  # e.g. a filter: replace only what was measured
                rerun = {r['id'] for r in results}
                data['metrics'] = {k: v for k, v in data['metrics'].items() if k not in rerun}
            else:
                data['metrics'] = {k: v for k, v in data['metrics'].items() if not owns(k)}
            for r in results:
                data['metrics'][r['id']] = {'value': r['value'], 'unit': r['unit']}
            data['meta'][name] = dict(when, plf=bool(name == 'hive' and any(
                r['id'].endswith('.plf') for r in results))) if name == 'hive' else when
        data['metrics'] = dict(sorted(data['metrics'].items()))
        os.makedirs(os.path.dirname(METRICS), exist_ok=True)
        with open(METRICS, 'w') as f:
            json.dump(data, f, indent=1, ensure_ascii=False)
            f.write('\n')
        print(f'{len(data["metrics"])} metrics in {os.path.relpath(METRICS, ROOT)}')

    status = fill_docs.main([])
    sh([sys.executable, '-I', os.path.join(ROOT, 'docs', 'tools', 'combine_docs.py'), ROOT])
    sh([sys.executable, '-I', os.path.join(ROOT, 'tools', 'docs', 'build_results.py')])
    return status


if __name__ == '__main__':
    sys.exit(main())
