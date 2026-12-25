# index_map tests

GoogleTest programs, one per category, for both layouts. A test written with `LAYOUT_TEST(Suite,
Name)` runs twice, as `SuiteDense.Name` and `SuitePacked.Name`; tests of one layout's own
promises use a plain `TEST(SuiteDense, ...)` or `TEST(SuitePacked, ...)`. Each test checks one
promise (documented in `include/mmj/containers/index_map/detail/dense.hpp` and `index_map/detail/packed.hpp`), and
the file names the analogous `std::map` clause in `[brackets]` (C++23, N4950 stable names).
`integration_test` holds the longer scenarios.

Every file is split into numbered sections with `=====` dividers; its header comment lists them.

| File (CTest prefix `index_map.<file>.`) | Category | Standard clauses it follows |
|---|---|---|
| `construction_test.cpp` | default and capacity constructors, move, the moved-from state, `clone()` | [container.reqmts], [lib.types.movedfrom] |
| `capacity_test.cpp` | `size()`, `empty()`, `max_size()` per key type, `reserve()`, `shrink_to_fit()` | [container.reqmts], [vector.capacity] |
| `lookup_test.cpp` | `find()`, `contains()`, `count()`, `at()`, `lower_bound()`, `keys()` | [associative.reqmts.general], [map.access] |
| `modifiers_test.cpp` | `try_emplace()`, `emplace()`, `insert()`, `insert_or_assign()`, `operator[]`, `erase()`, `erase_if()`, `clear()`, `extract()`; move-only and non-default-constructible values | [map.modifiers], [map.access], [associative.reqmts.general], [map.erasure] |
| `iteration_test.cpp` | iterator types, ascending order, writing through `*it`, iterator and reference stability, `for_each()`, packed's unordered traversal | [iterator.concept.forward], [container.reqmts], [associative.reqmts.general] |
| `exception_safety_test.cpp` | a throwing value constructor or copy leaves the map unchanged and leaks nothing | [associative.reqmts.except], [res.on.exception.handling] |
| `integration_test.cpp` | random operations against `std::map` (both layouts, noexcept and throwing moves, 30 seeds each), threaded writes through block ranges | |

`parallel_for_each` on maps is tested with the sets, in `tests/index_set/parallel_*_test.cpp`.

`support/map_test_support.hpp` has the shared helpers: short names for both layouts,
`LAYOUT_TEST`, `Tracked` (a value that counts live objects and throws on demand), `LeakCheck`,
and `same()`, which compares a map with a `std::map`.

Neither layout takes an allocator, so there is no allocator category.
