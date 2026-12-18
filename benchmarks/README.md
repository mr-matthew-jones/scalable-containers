# Benchmarks

Every benchmark number in the docs comes from these benchmarks, through one file:
`benchmarks/results/metrics.json`. Nothing in the docs is typed in by hand.

## Running them

The benchmarks are [Google Benchmark](https://github.com/google/benchmark) programs. They are
built only when CMake is configured with `-DMMJ_BUILD_BENCHMARKS=ON` (off by default, so a project
using the library never downloads Google Benchmark). Google Benchmark comes from an installed
package when there is one, else it is downloaded at configure time, pinned to one release
(`benchmarks/CMakeLists.txt`).

```sh
python3 tools/bench/run_benchmarks.py           # build in build/bench, run all, update the docs
python3 tools/bench/run_benchmarks.py --plf     # also measure plf::hive (downloaded, see third_party/plf_hive)
python3 tools/bench/run_benchmarks.py --only index_set   # rerun one benchmark, keep the others' results
python3 tools/bench/run_benchmarks.py --only hive --benchmark_filter='hive\.ops\.'   # rerun some of one
python3 tools/bench/run_benchmarks.py --docs-only        # refill the docs from metrics.json
```

or, from a CMake build configured with `-DMMJ_BUILD_BENCHMARKS=ON`,
`cmake --build <dir> --target benchmarks`. A full run takes about half an hour and needs about
1.5 GB of memory. `hive_blocks` needs oneTBB; without it that benchmark keeps its earlier results.
Arguments starting with `--benchmark_` go to every benchmark program run; with a filter, only the
metrics measured are replaced.

Each program also runs on its own, with the usual Google Benchmark options:

```sh
cmake --preset bench && cmake --build --preset bench    # = Release, -DMMJ_BUILD_BENCHMARKS=ON
build/bench/benchmarks/hive_bench --benchmark_filter='get_iterator'
build/bench/benchmarks/index_map_bench --benchmark_format=json
```

| Benchmark | Target | Source | Measures |
| --- | --- | --- | --- |
| `hive` | `hive_bench` | `hive/bench.cpp` | operations, workloads, `get_iterator()`, memory and allocation, for each hive layout and optionally plf::hive; also writes `hive/results.csv` |
| `hive_blocks` | `hive_bench_blocks` | `hive/bench_blocks.cpp` | plain loops against `blocks()`, `for_each()`, `erase_if()` and `parallel_for_each()` |
| `index_set` | `index_set_bench` | `index_set/bench_index_set.cpp` | typical and worst-case insert, `contains()`, `lower_bound()` and iteration at capacity 2<sup>32</sup>; `insert<concurrent>`; set algebra; small, cache-resident sets |
| `index_map` | `index_map_bench` | `index_map/bench_index_map.cpp` | insert, find (hit and miss), erase and iteration, both layouts, next to `std::unordered_map` and `vector<optional>` |
| `hive_fancy` (opt-in) | `hive_bench_fancy` | `hive/bench_fancy.cpp` | each hive layout with an offset-pointer (fancy pointer) allocator against the same arena handing out raw pointers; run with `--only hive_fancy` |
| `examples` (opt-in) | `examples_bench` | `examples/bench_examples.cpp` | the `index_set` tutorials (sieve, independent set) at 100M and 10M, next to a `vector<bool>` version; run with `--only examples` |
| `workloads` (opt-in) | (`run.sh`) | `workloads/` | large-scale workloads up to 100M elements, metrics named `workloads.*`; run with `--workloads` (and `--scales="1M 10M"`), needs about 10 GB and over an hour |

## Iteration cost against erasure

![Hive iteration cost vs. fraction erased at random](hive/erasure_sweep/chart.svg)

`hive/erasure_sweep/` holds a sweep of iteration cost per live element for both scalable layouts,
as a plain loop and through `for_each(h, f)`, with 0 to 95% of 1M 8-byte elements erased at
random. `sweep.cpp` (target `hive_bench_erasure_sweep`) writes `results.csv`, and `plot.py` draws
`chart.svg` from it. Unlike the numbers elsewhere in the docs, this chart is not filled from
`metrics.json`: rerun both steps to refresh it. The committed run is GCC 13 `-O3 -march=native`
on a 4-core cloud VM.

The workloads are not Google Benchmark programs: each is a whole algorithm run once, in its own
process per container and scale, so that it can report that container's peak memory.

## Writing a benchmark

`gbench.hpp` holds the conventions (and `shared_fixture.hpp` a helper for large shared inputs):

- Register the benchmark under its metric name with `mmj_bench::reg("index_set.insert.random", f)`.
  It repeats the measurement (5 times by default) and adds a `min` aggregate: the docs take the
  best repetition, since noise on a shared machine only ever adds time.
- Report one value: `mmj_bench::per_op_each(state, ops)` for a time per operation (in the
  benchmark's time unit, `->Unit(...)`, nanoseconds by default), or `mmj_bench::value(state, x,
  "pct")` for anything else.
- Where setup has to be redone inside the loop, register with `mmj_bench::clock::manual` and time
  only the measured part with `mmj_bench::timed(state, f)`.

`tools/bench/gbench_json.py` reads the JSON output and gives the metric records.

## Metric names

Each result has a stable dotted name, its benchmark's name, such as

- `index_set.insert.sequential`, `index_set.iterate.worst`
- `hive.ops.iterate_dense.8B.skipfield`: group, measurement, element size, layout
- `hive.get_iterator.10M_elements.8B.bitmap`, `hive.memory.1M_elements.8B.simple`
- `hive.blocks.bitmap.50pct_erased.for_each`
- `index_map.find_hit.4M_keys_50pct.packed`

`metrics.json` lists them all, with their units. The hive benchmarks are also labelled with
their row of `hive/results.csv`, and `tools/bench/hive_csv.py` names the rows: the run stops if a
benchmark's name and its row's name ever disagree. The docs refer to these names, so rename a
metric only together with the docs.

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
