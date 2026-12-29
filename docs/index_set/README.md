# index_set and index_map

Containers for unsigned integer keys of up to 32 bits (indices such as vertex or element
numbers, up to 2^32 of them), in namespace `mmj::containers`.

**Requirements:** C++20 (GCC 11+, Clang 16+, Visual Studio 2022). With libc++, version 19 or
later (Xcode 16.3+ on macOS), the first with `std::atomic_ref`. oneTBB only for
the two `parallel.hpp` headers.

**Platform limit:** where `size_t` is 32 bits, 2^32 does not fit, so `max_size()` is 2^32 − 1 and
index `0xFFFFFFFF` cannot be used. 32-bit targets are not a goal; they work with that one index
fewer. `tests/index_set/capacity_test.cpp` checks both cases (the 32-bit one with `-m32`).

| Header | What it is |
|---|---|
| `include/mmj/containers/index_set.hpp` | `index_set`: an ordered set with one bit per index plus about 1.6%. Constant-time insert, erase and lookup, sorted iteration, iterators that survive any modification, lock-free `insert<concurrent>`, and lazy set expressions (`& \| ^ -`). |
| `include/mmj/containers/index_map.hpp` | `index_map<K, V, index_map_layout>`, with no default layout. `dense` keeps one value slot per possible key; `packed` keeps values packed in a vector. Both are checked against the `index_map_interface` concept. |
| `include/mmj/containers/index_set/parallel.hpp` | `parallel_for_each` for sets and expressions. Needs oneTBB. |
| `include/mmj/containers/index_map/parallel.hpp` | `parallel_for_each` for maps (and includes the set version). Needs oneTBB. |

Headers are in `include/mmj/containers/`; include them as
`<mmj/containers/index_set.hpp>` and `<mmj/containers/index_map.hpp>`. Reference:
`index_containers_reference.html`, beside this README. The `ex_*.cpp` examples in
`examples/index_set/` and `examples/index_map/` are the ones shown there; the map tests are in
`tests/index_map/`.

Tutorials, each a complete, commented program that checks its own answer (and runs as a test):

- [`examples/index_set/sieve.cpp`](../../examples/index_set/sieve.cpp): the Sieve of Eratosthenes.
  Walk the set and erase multiples ahead of the iterator, which stays valid.
- [`examples/index_set/independent_set.cpp`](../../examples/index_set/independent_set.cpp): a
  maximal independent set by Luby's parallel algorithm (`parallel_for_each`,
  `insert<concurrent>`, `-=`), then a graph colouring built from it.

## Build and test

The top-level CMake build runs every test (see `../../README.md`); the tests are GoogleTest programs.
`tests/index_set/run_tests.sh` builds through CMake and runs the index_set and index_map tests and examples with
ASan/UBSan, TSan and clang -O2; `./run_tests.sh quick` runs ASan/UBSan only. The full run also builds the tests
with `-m32` when `g++-multilib` is installed. The tests are grouped by category (construction, capacity, lookup,
modifiers, iteration, ...), one program per category; `tests/index_set/README.md` and `tests/index_map/README.md`
list the categories and the C++ standard clauses each one checks against.
`benchmarks/index_set/bench_index_set.cpp` times typical and worst-case operations at capacity 2^32.

## Ideas, not started

- A faster climb in `next()` for sparse iteration (a worst-case `++` takes [](#m:index_set.iterate.worst)117 ns[](#/m)).
- In-place algebra taking expressions: `s |= a & b`.
- Level-by-level AND for large sparse intersections.
- A compile-time-capacity `index_set<N>` with inline storage.
- Tune the default grain of `parallel_for_each`.

---

Copyright © 2026–2027 Matthew Jones
