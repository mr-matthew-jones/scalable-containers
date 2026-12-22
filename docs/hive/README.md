# hive

Implementations of C++26 `std::hive` in namespace `mmj::containers`.

**Requirements:** C++20 (GCC 11+, Clang 16+, Visual Studio 2022); works with any recent libc++.
Under C++23 `from_range` is `std::from_range`, under C++20 an equivalent type of our own, so don't
mix C++20 and C++23 translation units in one program. oneTBB only for `hive_parallel.hpp`.

| Header | What it is |
|---|---|
| `include/hive/hive.hpp` | The main header: `hive<T, Allocator, Layout>` and `pmr::hive<T, Layout>`. The layout comes last and defaults to bitmap, so `hive<T>` and `hive<T, Allocator>` are drop-in replacements for `std::hive`. |
| `hive_bitmap.hpp` and `hive_bitmap/` (same folder) | `hive<T>`: live and free bitmaps per block. Fastest refill, smallest memory. The default choice. |
| `hive_skipfield.hpp` and `hive_skipfield/` | `hive<T, Allocator, hive_layout::skipfield>`: jump-counting skipfield. Fastest dense iteration. |
| `hive_simple.hpp` | `hive_simple<T>`: a simple, readable reference, and the baseline for tests and benchmarks. |
| `hive_checked.hpp` | `hive_checked<H>`: an opt-in checked wrapper around any of the hives, for debugging (see below). |
| `hive_common.hpp` | `hive_limits`, `from_range`, `hive_layout`, the marker spacing and the relocation granularity, shared by all three. |
| `hive_elements.hpp` | What `blockwise_elements()` returns (see below). |
| `hive_link.hpp` | How the hives store their internal links, so that fancy-pointer allocators work (see below). |

Everything is C++26 `std::hive` except what the headers mark `// STRONGER` or `// EXTENSION`.
Biggest first: O(1) `get_iterator()` (`// STRONGER`), `h.for_each(f)` and `parallel_for_each(h, f)`
(in `hive_parallel.hpp`), `blocks()`, `blockwise_elements()`, then the marker-spacing tuning, the `hive_layout` parameter,
fancy-pointer support and `hive_relocation_granularity`. The reference page lists them in one table.

The extensions compile only when `MMJ_HIVE_EXTENSIONS` is 1, the default. Define it as 0 (in
CMake, `-DMMJ_HIVE_EXTENSIONS=OFF`, which sets it for everything that links `mmj::hive`) to get the
standard interface alone, so that code written against these hives also builds against
`std::hive`. That removes `blocks()`, `hive_block`, `blockwise_elements()`, `h.for_each(f)`, `parallel_for_each(h, f)`,
the ADL `advance`/`next`/`prev`/`distance` (`std::advance` and the rest still work),
`marker_spacing()`, `hive_marker_spacing` and `hive_relocation_granularity`. The `hive_layout`
parameter stays, since `hive<T, Layout>` cannot be named without it, and behaviour does not change:
`get_iterator()` stays O(1) and fancy-pointer allocators still work, with the default granularity.
Use one setting for the whole program. `tests/hive/no_extensions_check.cpp` checks that each
extension is gone, and the `hive.std.*` tests run the main suite that way.

`for_each`, `parallel_for_each` and `erase_if` require that `f` or `pred` does not
insert into or erase from the hive; debug builds check this (`tests/hive/contract_check.cpp`).

For checked iterators, wrap a hive in `hive_checked<H>` from `hive_checked.hpp`, for example
`hive_checked<hive<particle>>`, or use `maybe_hive_checked<H>`, which is `H` unless
`MMJ_HIVE_CHECKED` is 1. It forwards every call to the hive and aborts with a message when an iterator
of another hive is passed to `erase` or `insert(hint, v)`, when `end()` is dereferenced or stepped
past (or `begin()` stepped before), when an iterator is used after its element was erased (even if
the slot was reused) or an `end()` after it was invalidated, when `get_iterator(p)` gets a foreign
pointer, and when the hive is changed inside `for_each`, `erase_if`, `unique` or `sort`. The checks
are always on, whatever `NDEBUG` says, and the hive code itself has no debug paths. Each check costs
a hash-table lookup, so it is for tests and debugging. Tests are in `tests/hive_checked/`.

`blockwise_elements()` is a random-access range over the elements, for the standard parallel algorithms:

```cpp
auto r = h.blockwise_elements();
std::for_each(std::execution::par, r.begin(), r.end(), [](particle& p) { p.advance(dt); });
```

libstdc++ and libc++ run a parallel algorithm serially, without a warning, on iterators that are not
random access, such as the hive's own and those of `blocks()`. Making the range walks the block list
once and stores 16 bytes per block; inserting or erasing invalidates it. Prefer `par` to `par_unseq`
for light work: libstdc++ steps through each thread's share with `++` for the first and `it[n]` for
the second, which costs more here. In a serial loop `h.for_each(f)` remains the fastest.

`for_each` on a skipfield hive uses SSE2 (x86-64) or NEON (ARM64) where the target has them, to
build masks of live slots from the skipfield. Define `MMJ_HIVE_NATIVE_VECTORISED=0` (CMake:
`-DMMJ_HIVE_NATIVE_VECTORISED=OFF`) to keep to portable code; results are the same, only slower
inside `for_each` on hives with holes.

`for_each` on either layout also prefetches about 2 KiB ahead while it visits a block that is more
than half full, which makes a light visitor about 1.5 times faster on large, dense hives that do not
fit in cache. Define `MMJ_HIVE_CACHE_PREFETCH=0` (CMake: `-DMMJ_HIVE_CACHE_PREFETCH=OFF`) to turn
it off; results are the same.

Both scalable hives turn an element pointer back into an iterator in constant time
(`get_iterator`), using a marker every M bytes that leads from any element address to its block.

Iteration cost against occupancy, as a plain loop and through `for_each` (generated from
`benchmarks/results/metrics.json` with the other benchmark numbers):

![Iteration cost against occupancy for hive_skipfield and hive_bitmap, plain loop and for_each](hive_occupancy.svg)

![Erase and insert cost against occupancy for hive_skipfield and hive_bitmap](hive_occupancy_ops.svg)

At 100M slots the hive no longer fits in cache, and `for_each` with its prefetching is where the
design pays off: on a full hive a light visitor runs about 1.4 times faster than a plain loop and
1.6 times faster than `plf::hive`, and even ahead of a plain loop over a `std::vector` of the live
elements, which has no software prefetching. Without
prefetching `for_each` is no faster than the loop. Below about half occupancy all the hives cost the
same. Measured on a shared cloud machine, so differences under about 10% are noise (details in
[the reference](hive_reference.html#cmp-large)):

![Iteration cost per live element against occupancy at 100M slots: both hive layouts through for_each with and without prefetching and a plain loop, plf::hive, and a vector of the live elements](hive_large.svg)

Headers are in `include/hive/`; include them as `"hive/hive.hpp"`. Documentation, beside this README
in `docs/hive/`: `hive_reference.html` (reference, choosing a hive, comparison), and the design
notes `hive_variants_and_features.md` and `storage_layout_skipfield_hive.md`. Tests are in
`tests/hive/`, examples in `examples/hive/`, benchmarks in `benchmarks/hive/`.

Tutorials, each a complete, commented program that checks its own answer (and runs as a test):

- [`examples/hive/delaunay.cpp`](../../examples/hive/delaunay.cpp): Delaunay triangulation by
  Bowyer–Watson. Triangles hold pointers to their neighbours, the cavity around each new point
  is erased through those pointers (`get_iterator`), and new triangles refill the slots.
- [`examples/hive/entities.cpp`](../../examples/hive/entities.cpp): a tiny game world. Rocks
  and missiles spawn and die every frame, missiles point at their rocks, and the pointer to the
  ship stays valid all game.
- [`examples/hive/load_balance.cpp`](../../examples/hive/load_balance.cpp): splitting a 100M-element
  hive whose blocks are unevenly full across 10 threads. Equal numbers of blocks per thread give
  some threads almost twice the average work; summing each block's O(1) `size()` from
  `blocks()` cuts runs of whole blocks with equal numbers of elements, to within one block.
- [`examples/hive/near_pointers.cpp`](../../examples/hive/near_pointers.cpp): 32-bit "near"
  pointers. An arena allocator whose `pointer` is a 4-byte index of 16-byte units from one base
  (64 GiB of address space), so `hive::pointer` is 4 bytes. A 100M-vertex grid mesh keeps its
  triangles' vertex references in it, erases a hole through them with `get_iterator`, and
  compares memory and time with 8-byte `Vertex*`: 4.16 against 6.77 GiB, 38% less.
  The comments explain how the hive's block headers and storage come from the same arena.

## Fancy-pointer allocators (EXTENSION)

All three hives accept allocators whose `pointer` is a class type, such as
`boost::interprocess` allocators with `offset_ptr`. A hive can then live in shared memory or a
memory-mapped file and be used by processes that map it at different addresses, or be written to
a file as one block of bytes and loaded somewhere else.

- **Links.** Everything the hive keeps in memory that points somewhere is position-independent:
  list links (container heads, block `prev`/`next`, the free and reserved lists) use the
  allocator's pointer type; links inside a block (its slots, bitmaps, skipfield) are self-relative
  offsets with no null check; the header pointers written into block memory (bitmap markers, the
  skipfield's root and phantom slot) are self-relative too. The skipfield's markers already were.
  `include/hive/hive_link.hpp` holds the types (`stored_ptr`, `self_relative`, `hive_storage`).
- **Raw allocators are untouched.** With `std::allocator` or `std::pmr` every one of these types is
  the plain pointer it was, and the generated code is identical, function by function, for every
  test program and the benchmark (`tools/hive/codegen_tree_diff.sh`, or `make codegen OLD=...`).
- **Relocation granularity.** The scalable hives find a block by rounding an address down to the
  marker spacing M, which survives a move only if the distance is a multiple of M. So with a fancy
  allocator M is capped at `hive_relocation_granularity<Allocator>`, 4096 by default (page-aligned
  mappings always move by whole pages). Elements over half of it are rejected at compile time;
  specialise the trait for a larger power of two (for example 65536 for Windows views) to allow
  them, or 0 if the memory never moves.
- **Iterators stay raw** and belong to one process. Keep element pointers and call
  `get_iterator()`, which is constant time.
- **Not supported:** pointers carrying more than an address (CHERI capabilities, segment-plus-offset
  pointers), because markers treat addresses as integers. Elements must themselves be valid after
  a move: trivially copyable data, or types that use offset pointers too.
- **Cost** (`benchmarks/hive/bench_fancy.cpp`, the same arena with raw and with offset pointers):
  the bitmap hive is within run-to-run noise on every measure (refill about 3 ns either way). The
  skipfield hive's erase is slower, 31 against 42 ns (median of 15 interleaved runs): its erase
  merges runs, updates the block's free list and reads the header, each through a stored link.
  Part of that gap stays even when every link is a raw pointer and the erase machine code is
  identical, so it is code and data placement, not pointers; the pointer share is about 10-20%.
  Iteration, insert and refill are within noise; `hive_simple` iterates about 10% slower. These
  were measured on a shared 4-vCPU cloud VM, where single runs vary by 10-30%.

## Build and test

The top-level CMake build runs every test (see `../../README.md`); the tests are GoogleTest
programs. `tests/hive/Makefile` is for quick runs from that folder. Its test targets build with
the CMake `asan` preset (ASan and UBSan) in `build/asan`:

```
make test        # every hive test: hive_simple, skipfield in 3 layout modes (each with
                 # order_check), bitmap, allocator_check, cached_iterator_check, contract_check,
                 # and the fancy-pointer tests
make fancy       # fancy-pointer allocators: in place, relocated, saved and loaded, too-large
                 # rejection, with sanitizers and at -O2 (the release preset)
make codegen OLD=<tree>   # machine code with std::allocator, function by function, against another tree
make stress      # white-box stress test of the bitmap hive, about half a minute
make bench       # benchmark -> benchmarks/hive/results.csv (the docs are not updated;
                 # for that, run tools/bench/run_benchmarks.py: see benchmarks/README.md)
make bench-plf   # adds plf::hive (downloads the pinned version first if needed)
make test-plf    # runs the main hive suite against plf::hive, reporting every failure
```

plf::hive is third-party (zlib) and not committed: `make bench-plf` and `make test-plf` download
the pinned version into `third_party/plf_hive/` first (`make fetch-plf`), or set `PLF` to a
local copy. In CMake, configure with `-DMMJ_PLF_COMPARISON=ON`. See
`third_party/plf_hive/README.md`.

The main suite is one file per C++26 `[hive]` subclause, plus exception safety, extensions and
integration tests; [`tests/hive/README.md`](../../tests/hive/README.md) lists them. It tests
`hive_simple` by default; `-DHIVE_SKIPFIELD`, `-DHIVE_BITMAP` or `-DHIVE_PLF` select another. For the skipfield hive,
`MMJ_HIVE_SKIPFIELD_FORCE=1` or `2` forces the lower or upper block layout, and
`MMJ_HIVE_SKIPFIELD_NUMBER_LIMIT` makes block numbers wrap early.

`make stress` (the CMake target `hive.stress_bitmap`) reads private state: at configure time,
CMake copies the bitmap headers to `<build>/hive_open_headers` and turns `private:` into
`public:`. If you rename classes or members, update those replacements in `CMakeLists.txt`.

To check that a refactor leaves the generated code unchanged, use `tools/codegen_diff.sh` with the
old header taken from git.

## Ideas, not started

- **O(log B) get_iterator without markers**, for platforms where markers cannot work, such as CHERI
  capability hardware, which does not allow treating addresses as integers. Keep a vector of the
  blocks' address ranges sorted by address and binary-search it. The table changes only when
  blocks are allocated, freed or spliced, so concurrent const calls stay data-race free. An early
  prototype worked; markers replaced it.
- Skipfield refill that takes slots from the end of a run (refill is the skipfield hive's weak spot:
  about [](#m:hive.ops.insert_into_erased_slots.8B.skipfield)9.6 ns[](#/m), against about [](#m:hive.ops.insert_into_erased_slots.8B.bitmap)3.4 ns[](#/m) for the bitmap hive; a free bitmap did not help).
- A three-level summary to lift the bitmap hive's 4096-slot block cap.
- Smaller marker spacing for small types; smaller `char` slots, with markers spanning several dead slots.
- A speed or compact policy.
- A shared private base for the forwarding members the two `detail` hives repeat.
- ~~A compile-fail test for fancy-pointer allocators.~~ Done: `fancy_pointer_too_large.cpp`.
