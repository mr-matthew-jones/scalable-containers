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
| `hive` | `hive_bench` | `hive/bench.cpp` | operations, workloads, `get_iterator()`, building small (100 to 10k) and large (1M to 100M) hives, memory and allocation, for each hive layout and optionally plf::hive; also writes `hive/results.csv` |
| `hive_occupancy` | `hive_bench_occupancy` | `hive/bench_occupancy.cpp` | plain loop and `for_each()`, and random erase and insert, for both scalable layouts at 5 to 100% occupancy, drawn as the two occupancy charts in the hive docs (`docs/hive/hive_occupancy.svg`, `docs/hive/hive_occupancy_ops.svg`) |
| `hive_blocks` | `hive_bench_blocks` | `hive/bench_blocks.cpp` | plain loops against `blocks()` (nested loops, `views::join`, each block's `for_each()`), `for_each()`, `erase_if()` and `parallel_for_each()`; see [the table](#ways-to-traverse-a-hive) |
| (proposals) | `hive_bench_erase` | `hive/bench_erase.cpp` | erasing through stored pointers, up to 100M elements, for each hive layout and optionally plf::hive; run on its own, not by `run_benchmarks.py` |
| (proposals) | `hive_bench_visit`, `hive_bench_visit_noprefetch` | `hive/bench_visit.cpp` | a loop over iterators against `for_each()`, with and without prefetching, for elements of 4 to 64 bytes and handles to heap data, and for inlined and out-of-line visitors, on both optimised layouts; run on its own, needs about 2 GB |
| (bulk insert) | `hive_bench_bulk` | `hive/bench_bulk.cpp` | building hives of 1M, 10M and 100M elements in one call (range, count, copy), in batches of 100, and refilling erased slots, for both scalable layouts, a `std::vector` and optionally plf::hive; run on its own, not by `run_benchmarks.py`; needs about 3 GB |
| `index_set` | `index_set_bench` | `index_set/bench_index_set.cpp` | typical and worst-case insert, `contains()`, `lower_bound()` and iteration at capacity 2<sup>32</sup>; `insert<concurrent>`; set algebra; small, cache-resident sets |
| `index_map` | `index_map_bench` | `index_map/bench_index_map.cpp` | insert, find (hit and miss), erase and iteration, both layouts, next to `std::unordered_map` and `vector<optional>` |
| `hive_fancy` (opt-in) | `hive_bench_fancy` | `hive/bench_fancy.cpp` | each hive layout with an offset-pointer (fancy pointer) allocator against the same arena handing out raw pointers; run with `--only hive_fancy` |
| `hive_large`, `hive_large_noprefetch` (opt-in) | `hive_bench_large`, `hive_bench_large_noprefetch` | `hive/bench_large.cpp` | iteration at 100M slots, 5 to 100% occupancy: both layouts through `for_each()` with and without prefetching and a plain loop, plf::hive, and a vector of the live elements, drawn as `docs/hive/hive_large.svg`; run with `--only hive_large --only hive_large_noprefetch`, needs about 2 GB and 15 minutes |
| `examples` (opt-in) | `examples_bench` | `examples/bench_examples.cpp` | the `index_set` tutorials (sieve, independent set) at 100M and 10M, next to a `vector<bool>` version; run with `--only examples` |
| `workloads` (opt-in) | (`run.sh`) | `workloads/` | large-scale workloads up to 100M elements, metrics named `workloads.*`; run with `--workloads` (and `--scales="1M 10M"`), needs about 10 GB and over an hour |

The workloads are not Google Benchmark programs: each is a whole algorithm run once, in its own
process per container and scale, so that it can report that container's peak memory.

## Ways to traverse a hive

Time per live element, in ns, for hives of `double` at 10M slots, from `hive/bench_blocks.cpp`:

[//]: # (gen:hive-traversal-md)

| Layout, occupancy | plain loop | `blocks() \| views::join` | `blocks()` + `b.for_each` | `h.for_each` | `parallel_for_each` |
| --- | ---: | ---: | ---: | ---: | ---: |
| bitmap, 100% | 4.02 | 3.94 | 0.90 | 0.88 | 0.27 |
| bitmap, 50% | 3.25 | 4.21 | 1.83 | 1.99 | 0.43 |
| bitmap, 10% | 13.04 | 12.49 | 4.10 | 4.86 | 1.50 |
| skipfield, 100% | 1.91 | 1.91 | 1.02 | 1.00 | 0.18 |
| skipfield, 50% | 4.70 | 4.55 | 2.52 | 2.53 | 0.41 |
| skipfield, 10% | 9.53 | 9.45 | 7.37 | 6.08 | 1.38 |
| simple, 100% | 2.88 | 2.95 | 3.04 | 3.03 | 0.77 |
| simple, 50% | 3.24 | 3.43 | 3.30 | 3.25 | 0.74 |
| simple, 10% | 8.75 | 9.07 | 9.09 | 8.77 | 1.40 |

[//]: # (/gen:hive-traversal-md)

The serial columns sum the elements; `parallel_for_each` adds 1 to each, on every core, so compare
it with the others only loosely. In full, the serial forms are `for (double x : h)`,
`for (double x : h.blocks() | std::views::join)`, `for (auto b : h.blocks()) b.for_each(f)` and
`h.for_each(f)`.

Best of 5 runs, measured on [](#m:meta.hive_blocks.date)22 Dec 2026[](#/m) on a shared cloud machine
([](#m:meta.hive_blocks.machine)4 logical CPUs, Intel Xeon Processor @ 2.10GHz[](#/m),
[](#m:meta.hive_blocks.compiler)GCC 13.3[](#/m)), so treat small gaps as noise. The 10% rows are the least
repeatable, since those loops mostly wait for memory: an immediate rerun gave up to 1.7 times the
`for_each` times shown for them.

## x86-64 and ARM

[results/platforms.md](results/platforms.md) compares the two architectures on the benchmarks behind
the [proposals](../docs/proposal/README.md). They run on GitHub-hosted machines, in the workflow
`.github/workflows/benchmark-results.yml`; `tools/bench/platform_results.py` turns its logs into the
tables. These results are separate from `metrics.json`.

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
- `hive.blocks.bitmap.50pct_occupancy.for_each`
- `hive.occupancy.50pct.8B.skipfield.for_each`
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
between `<!--gen:NAME-->` and `<!--/gen:NAME-->` and are defined in `fill_docs.py`; one of
them, `hive-occupancy` and `hive-occupancy-ops`, are charts (`tools/bench/occupancy_chart.py`),
which `fill_docs.py` also writes as `docs/hive/hive_occupancy.svg` and
`docs/hive/hive_occupancy_ops.svg` for the Markdown pages; `hive-large` is drawn by
`tools/bench/large_chart.py` and written as `docs/hive/hive_large.svg`. See the top of `fill_docs.py` for
the full syntax.

The CTest test `docs.benchmark_numbers` runs `fill_docs.py --check`, which fails if any number
in the docs differs from `metrics.json` or names an unknown metric.

Timings vary by 10–30% between runs on a shared machine, so treat small gaps as noise.
Slow spells can last minutes, longer than one benchmark's repetitions, and do not hit every layout
equally: `--benchmark_enable_random_interleaving=true` spreads the repetitions over the run. The
hive rows for building hives and `insert` (23 Dec 2026) are the best of four runs; the other hive
rows are from the full run of 20 Dec 2026.
