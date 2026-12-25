# index_set tests

GoogleTest programs, one per category. Each test checks one promise of the interface
(documented in `include/mmj/containers/index_set.hpp`), and is named after it, so a failure says which
promise broke. Where a standard container makes the same promise, the file names the clause in
`[brackets]`: C++23 (N4950) stable names, without paragraph numbers, which move between editions.
`integration_test` holds the longer scenarios that combine many operations.

Every file is split into numbered sections with `=====` dividers; its header comment lists them.

| File (CTest prefix `index_set.<file>.`) | Category | Standard clauses it follows |
|---|---|---|
| `construction_test.cpp` | default and capacity constructors, `from_span`, move, the moved-from state, `clone()` | [container.reqmts], [associative.reqmts.general] (range constructor), [lib.types.movedfrom], [vector.capacity] (`length_error`) |
| `capacity_test.cpp` | `size()`, `empty()`, `max_size()`, `levels()`, `reserve()`, `shrink_to_fit()`, padding bits, the full 2^32 range (and 32-bit targets via `-m32`) | [container.reqmts], [vector.capacity] |
| `lookup_test.cpp` | `contains()`, `count()`, `operator[]`, `min()`, `max()`, `lower_bound()` | [associative.reqmts.general], [bitset.members] |
| `modifiers_test.cpp` | `insert()` (both modes), `erase()` by key and by iterator, `erase_if()`, `clear()`, `extract()` | [associative.reqmts.general], [set.erasure] |
| `iteration_test.cpp` | iterator concept, ascending order, iterator stability under every modification, `for_each()` | [iterator.concept.forward], [forward.iterators], [range.refinements], [associative.reqmts.general] |
| `blocks_test.cpp` | `block_t`, `for_each_block()`, the loop over `blocks()`, `block_range_t` splitting (serial and threaded) | TBB's Range requirement |
| `set_algebra_test.cpp` | in-place `\|=`, `&=`, `-=`; lazy `&`, `\|`, `^`, `-` expressions and every way to traverse them | [set.union], [set.intersection], [set.difference], [set.symmetric.difference] |
| `concurrency_test.cpp` | `insert<concurrent>` from many threads, overlapping const calls (run under TSan by the `tsan` preset) | [res.on.data.races], [container.requirements.dataraces] |
| `integration_test.cpp` | random operations against `std::set`, five levels, worklist rounds, BFS with expressions, a sieve, a growing set | |
| `parallel_stub_test.cpp` | `parallel_for_each` on sets, expressions and maps; built against `support/stub` and, if installed, oneTBB | [res.on.data.races] |
| `parallel_tbb_test.cpp` | the same on real oneTBB threads, plus `insert<concurrent>` from `tbb::parallel_for` (oneTBB only) | |

`support/set_test_support.hpp` has the shared helpers: a `std::set` reference model and
`expect_same()`, which checks every query of a set against it; random sets; the capacities
where the number of levels changes; and serial and threaded drivers for TBB-style ranges.

index_set has no allocator parameter, so there is no allocator category; the index_map tests
(`tests/index_map/`) cover exception safety, which index_set only needs for `reserve()`
(in `capacity_test`).

## Running

```
cmake --preset asan && cmake --build --preset asan
ctest --preset asan -L index_set                  # every index_set and index_map test
ctest --preset asan -R 'index_set\.modifiers_test' # one category
ctest --preset asan -R 'EraseIf'                   # one feature, across categories
```

or `./run_tests.sh` (ASan/UBSan, TSan, `-m32` and clang) and `./run_tests.sh quick`.
