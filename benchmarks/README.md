# Benchmarks

Every benchmark number in the docs comes from these benchmarks, through one file:
`benchmarks/results/metrics.json`. Nothing in the docs is typed in by hand.

## Running them

```sh
python3 tools/bench/run_benchmarks.py           # build in build/bench, run all, update the docs
python3 tools/bench/run_benchmarks.py --plf     # also measure plf::hive (downloaded, see third_party/plf_hive)
python3 tools/bench/run_benchmarks.py --only index_set   # rerun one benchmark, keep the others' results
python3 tools/bench/run_benchmarks.py --docs-only        # refill the docs from metrics.json
```

or, from a configured CMake build, `cmake --build <dir> --target benchmarks`. A full run takes
about 15 minutes and needs about 1 GB of memory. `hive_blocks` needs oneTBB; without it that
benchmark keeps its earlier results.

| Benchmark | Source | Measures |
| --- | --- | --- |
| `hive` | `hive/bench.cpp` | operations, workloads, `get_iterator()`, memory and allocation, for each hive layout and optionally plf::hive; also writes `hive/results.csv` |
| `hive_blocks` | `hive/bench_blocks.cpp` | plain loops against `blocks()`, `for_each()`, `erase_if()` and `parallel_for_each()` |
| `index_set` | `index_set/bench_index_set.cpp` | typical and worst-case insert, `contains()` and iteration at capacity 2<sup>32</sup> |
| `examples` (opt-in) | `examples/bench_examples.cpp` | the `index_set` tutorials (sieve, independent set) at 100M and 10M, next to a `vector<bool>` version; run with `--only examples` |
| `workloads` (opt-in) | `workloads/run.sh` | large-scale workloads up to 100M elements, metrics named `workloads.*`; run with `--workloads` (and `--scales="1M 10M"`), needs about 10 GB and over an hour |

## Metric names

Each result has a stable dotted name, such as

- `index_set.insert.sequential`, `index_set.iterate.worst`
- `hive.ops.iterate_dense.8B.skipfield`: group, measurement, element size, layout
- `hive.get_iterator.10M_elements.8B.bitmap`, `hive.memory.1M_elements.8B.simple`
- `hive.blocks.bitmap.50pct_erased.for_each`

`metrics.json` lists them all, with their units. Benchmarks written in C++ name their results with
`mmj_bench::metric()` from `metrics.hpp`; the hive benchmark's CSV rows are named by
`tools/bench/hive_csv.py`. The docs refer to these names, so rename a metric only together
with the docs.

## How the docs refer to them

A number in a doc sits between two comment markers naming its metric:

```html
dense iteration takes about <!--m:hive.ops.iterate_dense.8B.skipfield-->0.9 ns<!--/m--> per element
```

`tools/bench/fill_docs.py` replaces the text between the markers. A marker can also give a
range (`<!--m:A,B-->` gives "35–47 ns"), a ratio (`<!--m:A/B-->` gives "2.3×"), a format
(`<!--m:A pct-->`), or a fact about the run (`<!--m:meta.hive.date-->`). Whole tables sit
between `<!--gen:NAME-->` and `<!--/gen:NAME-->` and are defined in `fill_docs.py`. See the
top of `fill_docs.py` for the full syntax.

The CTest test `docs.benchmark_numbers` runs `fill_docs.py --check`, which fails if any number
in the docs differs from `metrics.json` or names an unknown metric.

Timings vary by 10–30% between runs on a shared machine, so treat small gaps as noise.
