# Complexity tests

These tests check the complexity guarantees of the containers without timing anything. Each
test counts the work an operation does from outside the container, runs it at n, 2n and 4n, and
checks that the counts grow no faster than the guarantee allows: flat for constant, at most
doubling per doubling for linear, about n log n for sort. Where a guarantee gives an exact number
("exactly one object of type T is constructed", "size() - 1 applications of the predicate"),
the test checks that number. Counts are the same on every machine and in every build type, so the
tests run in CI with the rest of the suite (CTest label `complexity`).

Set `MMJ_COMPLEXITY_VERBOSE=1` to print every count, not only those of a failing check.

| File | What it covers |
|---|---|
| `counting.hpp` | The instruments: `counted` (counts constructions, assignments, destructions, comparisons), `counting_allocator` (allocate and deallocate calls; stateful, so unequal allocators can be tested), `probe_allocator` (a fancy pointer that counts each block link the hive follows), and `expect_growth`. |
| `hive_complexity.cpp` | `hive_simple`, `hive_bitmap` and `hive_skipfield` against the Complexity clauses of C++26 [hive], and `get_iterator()`'s constant-time guarantee in `hive.hpp`. |
| `hive_timing.cpp` | Not a CTest test. The one hive guarantee that counting cannot reach, timed as a ratio. |

## What is counted

* **Element operations and comparisons**, through `counted` and counting predicates.
* **Allocations**, through `counting_allocator` for the hives.
* **Blocks touched by a hive.** The hives store their links between blocks with the allocator's
  pointer type (`include/hive/hive_link.hpp`). `probe_allocator`'s pointer counts each time a link
  to a block header is followed ("hops"), which shows whether an operation walks the blocks.
  hive_simple's own pointer to each block's slots counts separately, so it does not blur the
  block count. Tests named "...growing in capacity" keep the number of blocks fixed and grow each
  block, to show that a count depends on blocks and not on elements.

## What is not counted

The work ++ does inside one hive block to skip erased slots (skipfield entries or bitmap words
read) is invisible from outside. [hive.overview] makes it constant per step. `hive_timing.cpp`
checks it by timing: with the number of slots fixed and in cache, it spaces the live elements g
slots apart, for g up to 4096, and checks that the time per step stays within a fixed multiple of
the time at g = 2, far from the g-fold growth of linear skipping. Build and run it by hand, in a
Release build:

```
cmake --build <dir> --target complexity.hive_timing && <dir>/tests/complexity/complexity.hive_timing
```

## Coverage

**hive**, per [hive.cons], [hive.capacity], [hive.modifiers] and [hive.operations]: every
constructor (empty, sized, fill, range, from_range, copy, move, move with equal and unequal
allocators); copy and move assignment (both allocator cases); `capacity()`, `size()`,
`empty()`, `block_capacity_limits()`; `reserve`, `shrink_to_fit`, both `trim_capacity`
overloads, `reshape` (with and without reallocation); `emplace` and `insert` (into full hives
and into hives with erased slots in every block); `insert(n, x)`, `insert_range`,
`insert(first, last)`; `erase(position)` (with and without emptying a block),
`erase(first, last)`; `swap`; `clear`; `erase_if`; `splice`; `unique`; `sort`;
`get_iterator`; `begin()`/`end()` after the first blocks are emptied; full traversal in both
directions, over sparse blocks, reserved blocks and emptied blocks. With hive extensions on:
ADL `advance`, `prev` and `distance`, `for_each(h, f)`, `blocks()` and `block(pos)`.
