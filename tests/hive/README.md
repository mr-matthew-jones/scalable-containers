# hive tests

## The main suite

One GoogleTest program per implementation, built from the files below. Each file covers one
subclause of the C++26 `[hive]` specification (or one cross-cutting concern), and each test checks
one promise. The test's comment quotes or cites the clause it checks, so a failure points straight
at the requirement that broke. Test names read `<Category>.<Contract>`, for example
`HiveClear.DestroysEveryElementAndEmptiesTheRanges`, and CTest prefixes them with the program, for
example `hive.test_bitmap.HiveClear.DestroysEveryElementAndEmptiesTheRanges`.

| File | Standard | Categories (test suites) |
|---|---|---|
| `construction_test.cpp` | [hive.cons], [hive.overview], [container.alloc.reqmts] | `HiveInterface`, `HiveCons`, `HiveAssign`, `HiveAllocator` |
| `iterators_test.cpp` | [container.reqmts], [container.rev.reqmts], [hive.overview]/1, /3, /6, get_iterator in [hive.operations] | `HiveIterators`, `HiveIteratorOrder`, `HiveIteratorArithmetic`, `HiveStability`, `HiveGetIterator` |
| `capacity_test.cpp` | [hive.capacity], [hive.overview]/4 | `HiveSize`, `HiveReserve`, `HiveShrinkToFit`, `HiveTrimCapacity`, `HiveLimits`, `HiveReshape` |
| `modifiers_test.cpp` | [hive.modifiers], clear from [sequence.reqmts] | `HiveEmplace`, `HiveInsert`, `HiveErase`, `HiveSwap`, `HiveClear` |
| `operations_test.cpp` | [hive.operations] | `HiveSplice`, `HiveUnique`, `HiveSort` |
| `erasure_test.cpp` | [hive.erasure] | `HiveErasure` |
| `exception_safety_test.cpp` | the guarantees stated across the subclauses above | `HiveExceptionSafety` |
| `extensions_test.cpp` | not standard: `blocks()`, `block()`, `blockwise_elements()`, `for_each`, marker spacing | `HiveBlocks`, `HiveBlockOf`, `HiveElements`, `HiveForEach`, `HiveMarkers` |
| `integration_test.cpp` | whole workloads; randomised runs against a reference model | `HiveWorkload`, `HiveChurn`, `HiveRandom` |

Section names are those of the working draft, <https://eel.is/c++draft/hive>.

`support/hive_test.hpp` holds what the files share: which hive is under test, `Obj` (an element
that counts live objects and can be made to throw), a counting stateful allocator, `validate()`
(every observable property against a multiset of ids), `holey_hive()` and the `HiveTest` fixture,
which fails any test that leaves an element alive.

### Implementations

The same sources build against each hive (`CMakeLists.txt`, `HIVE_SUITE`):

| Program | Hive |
|---|---|
| `hive.test_reference` | `hive_simple`, the reference |
| `hive.test_bitmap` | `hive<T>` (bitmap layout) |
| `hive.test_skipfield`, `_force1`, `_force2` | `hive<T, std::allocator<T>, hive_layout::skipfield>`, natural, lower and upper block layout |
| `hive.test_skipfield_portable` | skipfield, `for_each` without SSE2 or NEON |
| `hive.test_bitmap_noprefetch`, `hive.test_skipfield_noprefetch` | `for_each` without software prefetch |
| `hive.std.test_*` | the three hives with `MMJ_HIVE_EXTENSIONS=0`: `extensions_test.cpp` compiles to nothing |
| `hive_test_plf` (not a CTest test) | `plf::hive`, a survey: `make test-plf` in this folder |

### Adding a test

Put it in the file of the subclause that states the promise, in the matching category, with a
comment that quotes or cites the clause. One promise per test; use `holey_hive()` for a hive with
erased slots across several blocks, and `validate()` when the test changes the hive. Behaviour
the standard leaves open but every implementation here provides goes in the same place, with a
comment saying it is not a standard guarantee. Guard what an implementation lacks with
`HIVE_EXTENSIONS`, `HIVE_SCALABLE`, `HIVE_MARKERS` or `HIVE_PLF` (see the support header).

## Other checks

| File | What it checks |
|---|---|
| `allocator_check.cpp` | `std::pmr` allocators with all three hives, and the `pmr` aliases |
| `cached_iterator_check.cpp` | `hive_bitmap` iterators held across nearby inserts and erases step like fresh ones |
| `order_check.cpp` | skipfield iterator ordering across renumbering (small `MMJ_HIVE_SKIPFIELD_NUMBER_LIMIT`) |
| `contract_check.cpp` | death tests: `for_each` and `erase_if` abort when `f` or `pred` modify the hive |
| `no_extensions_check.cpp` | with `MMJ_HIVE_EXTENSIONS=0`, every extension is gone |
| `fancy_pointer_check.cpp`, `fancy_pointer_too_large.cpp` | offset-pointer allocators: in place, relocated, saved and loaded; oversized elements rejected at compile time |
| `parallel_tbb_test.cpp` | `parallel_for_each` with oneTBB |
| `stress_bitmap.cpp` | white-box stress of `hive_bitmap` internals (`make stress`, not a CTest test) |
