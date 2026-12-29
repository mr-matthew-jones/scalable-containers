# Scalable Containers

[//]: # (gen:intro)

C++ containers for large, dense datasets of up to billions of elements, with fast, predictable
insertion, erasure, lookup and iteration. Every common operation takes constant time, actual or
amortised, and that constant is small: compact bit-level storage and cache-friendly layouts keep
operations to a few nanoseconds typically and rarely more than about 100, tens of millions per
second on one thread, whether a container holds a thousand elements or a billion.

The library has two families. The **hives** implement C++26 `std::hive`, which balances fast
insertion, erasure and iteration with compact memory and stable pointers: inserting or erasing never
moves other elements. Many uses need only the speed and the compact memory. For those that also keep
pointers to elements, the cost of turning a pointer back into an iterator (`get_iterator()`)
matters: C++26 allows time linear in the number of active blocks, but it is logarithmic in
`hive_simple` and constant in `hive`, so plain element pointers can serve as handles even in very
large hives. The hives also extend the standard with optimised block traversal, through `for_each()`
and `blocks()`, for faster loops and easy splitting across threads.

The **index containers** hold sets and maps of unsigned indices of up to 32 bits, such as vertex,
element or particle numbers, in compact bit-level storage with ordered traversal and parallel loops.

Everything is header-only C++20 in namespace `mmj::containers` (C++23 library features are used
where available), and depends only on the standard library, with optional oneTBB for parallel loops.
It is tested with GCC 11 and later, Clang 16 and later, and MSVC from Visual Studio 2022. libc++ has
`std::atomic_ref` only from version 19 (Xcode 16.3 or later on macOS), so the hives work with older
libc++ but `index_set` needs libc++ 19 or later there.

[//]: # (/gen:intro)

The documentation is online at
[mr-matthew-jones.github.io/scalable-containers](https://mr-matthew-jones.github.io/scalable-containers/):
the [API reference](https://mr-matthew-jones.github.io/scalable-containers/), the
[benchmark results](https://mr-matthew-jones.github.io/scalable-containers/results.html), the
[overview](https://mr-matthew-jones.github.io/scalable-containers/overview.html), the
[hive reference](https://mr-matthew-jones.github.io/scalable-containers/hive/hive_reference.html) and the
[index containers reference](https://mr-matthew-jones.github.io/scalable-containers/index_set/index_containers_reference.html).
The same pages are in this repository, starting at [docs/index.html](docs/index.html), or all in
one file: [docs/scalable_containers.html](docs/scalable_containers.html).

## Containers

| Container | Full name | Layouts |
|---|---|---|
| hive | `mmj::containers::hive<T, Allocator, Layout>` | `hive_layout::bitmap` (the default) or `hive_layout::skipfield` |
| index set | `mmj::containers::index_set` | one layout |
| index map | `mmj::containers::index_map<K, V, Layout>` | `index_map_layout::dense` or `index_map_layout::packed`, always written out |

For example, `hive<Particle>` is a bitmap hive, `hive<Particle, std::allocator<Particle>,
hive_layout::skipfield>` a skipfield one, and `index_map<std::uint32_t, double,
index_map_layout::dense>` maps vertex numbers to weights.

## Highlights

- **Constant time at any size.** Insert, erase, lookup and stepping stay constant time, actual or
  amortised, from thousands of elements to billions.
- **Two tuned layouts each.** `hive` comes bitmap or skipfield, and `index_map` comes dense or
  packed. Each suits a different workload, and switching is one template argument.
- **Pointers make good handles.** A hive turns an element pointer back into an iterator in
  constant time, a stronger guarantee than C++26 asks for.
- **Fast whole-container loops.** Loop block by block, use a `for_each()` that can beat an ordinary
  loop, or spread the work over threads with oneTBB, for both the hives and the index containers.
- **Standard where it can be.** The hives follow C++26 `std::hive`, and every extension is clearly
  marked, in the code and in the docs. Define `MMJ_HIVE_EXTENSIONS=0` (CMake:
  `-DMMJ_HIVE_EXTENSIONS=OFF`) to compile the extensions out and keep to the standard interface.
- **Compact.** An `index_set` takes about one bit per possible index, so 100 million indices fit in
  12.7 MB.

## Layout

```
include/mmj/containers/  the headers: #include <mmj/containers/hive.hpp>
  hive.hpp               hive and pmr::hive
  hive/                  simple.hpp (hive_simple), checked.hpp (hive_checked),
                         parallel.hpp (parallel_for_each, oneTBB)
  index_set.hpp          index_set
  index_set/             parallel.hpp (parallel_for_each, oneTBB)
  index_map.hpp          index_map
  index_map/             parallel.hpp (parallel_for_each, oneTBB)
  */detail/              private implementation headers: do not include them directly
tests/hive/            hive tests, and a Makefile for quick runs (make test, stress, bench)
tests/index_set/       index_set tests, run_tests.sh (runs the index_map tests too), support/stub (a TBB stand-in)
tests/index_map/       index_map tests
tests/all_headers.cpp  every header in one translation unit
examples/              the examples shown in the reference pages, and short tutorials, per library
benchmarks/            the benchmarks, and their latest results (results/metrics.json); see benchmarks/README.md
docs/                  index.html (overview), scalable_containers.html (everything in one file),
                       hive/ and index_set/ (reference pages, READMEs, design notes), tools/
tools/                 bench/ (runs the benchmarks and fills the docs), hive/ (codegen_diff.sh, dashboard)
third_party/plf_hive/  README only: plf::hive is downloaded for the comparison benchmark
```

Add the include folder to your include path (CMake: link `mmj::containers`, or one of
`mmj::index_set`, `mmj::index_set_tbb`, `mmj::hive`, `mmj::hive_tbb`) and include headers by their
full path, as above. A new container gets one main header, `include/mmj/containers/<name>.hpp`, with
any optional public headers in `<name>/` and private ones in `<name>/detail/`, in namespaces
`mmj::containers` and `mmj::containers::detail`. File names drop the container's name (the folder
says it); class names keep it, as in `hive/simple.hpp` for `hive_simple`. Give it matching `tests/`,
`examples/` and `benchmarks/` folders.

## Tutorials

Short, complete programs that solve a classic problem with one of the containers, each about a
page long and commented as a walkthrough. Each checks its own answer, so they also run as tests.

| Tutorial | Container | What it shows |
| --- | --- | --- |
| [Sieve of Eratosthenes](examples/index_set/sieve.cpp) | `index_set` | cross out composites while iterating over the same set; one bit per number |
| [Independent set and graph colouring](examples/index_set/independent_set.cpp) | `index_set` | Luby's parallel algorithm: threads mark with `insert<concurrent>`, then set difference |
| [Delaunay triangulation](examples/hive/delaunay.cpp) | `hive` | Bowyer–Watson: triangles erased and inserted while neighbours point at each other |
| [Game entities](examples/hive/entities.cpp) | `hive` | entities spawn and die every frame; pointers to the living stay valid |
| [Load balancing by block](examples/hive/load_balance.cpp) | `hive` | 100M elements, unevenly full blocks, 10 threads: balance by summing each block's O(1) `size()` |
| [32-bit near pointers](examples/hive/near_pointers.cpp) | `hive` | a 100M-vertex mesh whose triangles hold 4-byte vertex handles (BASE + 16 × index, from a fancy-pointer arena allocator); erases through them with `get_iterator`, and measures the memory saved over `Vertex*` |

`benchmarks/examples/bench_examples.cpp` times the two `index_set` tutorials at a larger size,
calling the same functions, so the tutorials themselves carry no timing code.

## Documentation

The documentation is one site, published to
[GitHub Pages](https://mr-matthew-jones.github.io/scalable-containers/) on every push to `main`
(`.github/workflows/pages.yml`):

- **The API reference**, generated by [Doxygen](https://www.doxygen.nl/) (with the
  [doxygen-awesome-css](https://github.com/jothepro/doxygen-awesome-css) theme) from the comments
  in the headers, which are the source of truth for the API. The comments use only commands that
  [MrDocs](https://www.mrdocs.com/) also reads (`@brief`, `@param`, `@tparam`, `@return`, `@pre`,
  `@note`, `@see`, `@code`) and Markdown. Build it with
  `cmake -S . -B build-docs -DMMJ_BUILD_DOCS=ON && cmake --build build-docs --target docs`, which
  writes `build-docs/docs/html/index.html`. Doxygen warnings are errors, so an undocumented
  public declaration fails the build, and CI builds it on every push and pull request. The design
  notes in `docs/hive/` and `docs/index_set/` are pages in it (`docs/Doxyfile.in` lists them).
- **The benchmark results** (`docs/results.html`), an interactive page built by
  `tools/docs/build_results.py` from `benchmarks/results/metrics.json` and shipped inside the
  reference as `results.html`. Each class's documentation links to its section, and each section
  links back. `tools/bench/run_benchmarks.py` rebuilds it, and CI checks that it matches the
  committed JSON (`python3 tools/docs/build_results.py --check`).
- **The hand-written guides**, published beside the reference:

Start at `docs/index.html` (published as `overview.html`), the Scalable Containers overview, which links to the reference pages
(cppreference style, open in a browser): `docs/index_set/index_containers_reference.html` and
`docs/hive/hive_reference.html` (with a "which hive do I want" guide and a colour-coded comparison
of the three hives). `docs/scalable_containers.html` holds all of it in one self-contained file, so
its links work in any viewer, such as a phone or a file preview; regenerate it with
`python3 docs/tools/combine_docs.py .` after editing the pages. Per-library notes are in
`docs/hive/README.md` and `docs/index_set/README.md`.

## Build and test

C++20 or later (C++23 library features are used where available). Tested with GCC 11+ and
Clang 16+, and with MSVC from Visual Studio 2022 (in CI). With libc++, `index_set` needs version
19 or later (Xcode 16.3 or later on macOS), the first with `std::atomic_ref`; the hives work with
older libc++. CMake 3.21+, Ninja. oneTBB is optional (needed only for `parallel_for_each`).

```
cmake --preset asan     && cmake --build --preset asan     && ctest --preset asan
cmake --preset tsan     && cmake --build --preset tsan     && ctest --preset tsan
cmake --preset release  && cmake --build --preset release  && ctest --preset release
```

The tests use [GoogleTest](https://github.com/google/googletest), which CMake downloads at
configure time (release 1.17.0, checked against its SHA-256); for offline builds, set
`FETCHCONTENT_SOURCE_DIR_GOOGLETEST` to a local copy of that release. Each GoogleTest case is a
CTest test named `<program>.<Suite>.<Test>`, such as `hive.test_bitmap.Hive.Interface`, so
`ctest -R` picks single cases. `ctest -L index_set`, `-L hive` or `-L parallel` runs one group.
The examples run as tests too, and pass when they exit with 0. In another project, link
`mmj::containers` (or `mmj::index_set`, `mmj::index_map`, `mmj::hive`, or their `_tbb` versions).

Shortcuts over the presets: `tests/index_set/run_tests.sh`, and in `tests/hive/` the Makefile
(`make test`, `make stress`, `make bench`, `make bench-plf`, `make test-plf`).

The benchmarks use [Google Benchmark](https://github.com/google/benchmark) and build only with
`-DMMJ_BUILD_BENCHMARKS=ON` (off by default, so using the library never downloads it). To rerun
them and update every number in the docs, run `python3 tools/bench/run_benchmarks.py` (add
`--plf` to include plf::hive), or build the CMake target `benchmarks`. See
[benchmarks/README.md](benchmarks/README.md).

CTAD does not work through the alias templates in every compiler, so write the element type:
`hive<int> h{1, 2, 3}`.

plf::hive (third-party, zlib licence) is used only to compare against in the hive benchmark and a
test run. It is not committed: configure with `-DMMJ_PLF_COMPARISON=ON`, or run `make bench-plf` in
`tests/hive/`, and the pinned version is downloaded and hash-checked. For offline builds, put
`plf_hive.h` in `third_party/plf_hive/` or set `MMJ_PLF_DIR` (CMake) or `PLF` (Makefile). See
`third_party/plf_hive/README.md`. The library and its tests never need it.

## License

Scalable Containers is licensed under the Apache License v2.0 with LLVM Exceptions, the same
licence as LLVM and libc++. The full text is in `LICENSE.txt`, and every source file starts with

```
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
```

plf::hive, used only by benchmarks and an optional test run, is downloaded rather than committed,
and keeps its own zlib licence (see `third_party/plf_hive/README.md`).

Copyright © 2026–2027 Matthew Jones

## Credits

Ideas: Matthew Jones\
Execution: Claude (Anthropic)
