# Scalable Containers {#mainpage}

C++ containers for large, dense datasets of up to billions of elements, with fast, predictable
insertion, erasure, lookup and iteration. Every common operation takes constant time, actual or
amortised, and that constant is small. Header-only C++20 in namespace `mmj::containers`,
depending only on the standard library, with optional oneTBB for parallel loops.

This reference is generated from the comments in the headers, which are the source of truth for
the API: each function documents its inputs, its result, its cost and its caveats.

## The containers

- **hive** (`mmj/containers/hive.hpp`): C++26 `std::hive`, balancing fast insertion, erasure and iteration
  with compact memory and stable pointers, plus constant-time `get_iterator()`, so plain element
  pointers can serve as handles, and optimised block traversal. Two layouts behind one interface:
  mmj::containers::detail::hive_bitmap (the default and best all-rounder) and
  mmj::containers::detail::hive_skipfield (the fastest plain loops over full hives). Also
  mmj::containers::hive_simple, the short reference implementation, and
  mmj::containers::hive_checked, a wrapper that checks every iterator, for debugging.
- **index_set** (`mmj/containers/index_set.hpp`): mmj::containers::index_set, a set of 32-bit indices
  in one bit each, with ordered traversal, lazy set algebra and lock-free concurrent insert.
- **index_map** (`mmj/containers/index_map.hpp`): a map from 32-bit indices to values, in a dense
  layout (mmj::containers::detail::index_map_dense) or a packed one
  (mmj::containers::detail::index_map_packed).
- **Parallel loops** (`mmj/containers/hive/parallel.hpp`, `mmj/containers/index_set/parallel.hpp`,
  `mmj/containers/index_map/parallel.hpp`): `parallel_for_each()` on oneTBB.

## Results

[Benchmark results](results.html) is an interactive page with every number the benchmarks
measured: operations, `get_iterator()`, memory, block access, occupancy and whole workloads, each
container next to the alternatives. Each class's documentation links to its own section, and the
page links back here. See @ref benchmark_results.

## Design notes and guides

- @ref hive_README : building, testing and the fancy-pointer allocator support.
- @ref hive_hive_variants_and_features : the hive implementations compared, feature by feature.
- @ref hive_storage_layout_skipfield_hive : the skipfield hive's memory layout, slot by slot.
- @ref index_set_README : building and testing the index containers.
- The hand-written guides, with worked comparisons and charts:
  [Overview](overview.html), [hive reference](hive/hive_reference.html),
  [index containers reference](index_set/index_containers_reference.html), and
  [all of it in one file](scalable_containers.html).
- Two proposals for `std::hive`:
  [logarithmic get_iterator](proposal/hive-get-iterator.html) and
  [block traversal](proposal/hive-block-traversal.html).

## Example

```cpp
#include <mmj/containers/hive.hpp>
#include <mmj/containers/index_set.hpp>
using namespace mmj::containers;

hive<particle> ps;
particle* p = &*ps.emplace();        // a plain pointer as a handle
ps.erase(ps.get_iterator(p));        // back to an iterator in O(1), then erase

index_set pending(vertexCount);
pending.insert(v);
for (std::uint32_t i : pending) { /* ascending */ }
```

---

Copyright © 2026–2027 Matthew Jones
