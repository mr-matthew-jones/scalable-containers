# Workload results, 13 Dec 2026

4 logical CPUs (Intel Xeon @ 2.10 GHz), 15 GB RAM, GCC 13.3 `-O2 -march=native`, oneTBB 2021.11,
plf::hive at the pinned commit. One run each, on a shared cloud machine: treat gaps under about
20% as noise. 149 runs and 1,074 metrics, all named as in `README.md`; the tables at the end are
generated from them. Every run that checks its result passed: the mesh (Euler's formula, area,
neighbour symmetry, Delaunay across every edge, up to 100M triangles), the shortest-path
distances (exact), and the selection and BFS counts (equal across implementations).

## Verdicts

Each workload, and each operation mix, is rated for how well it suits the container under test,
before looking at the result. **Good**: it relies on what the container is built for. **Neutral**:
nothing in it favours or penalises the container. **Bad**: it uses none of the container's
strengths and still pays for them. "Why" gives the reason in one line. "Pick" is what I would use
for that job, on these measurements, including when it is not ours.

| Workload | For | Suitability | Why | Result at 100M | Pick |
|---|---|---|---|---|---|
| mesh_refine | hive | Good | Triangles are created and destroyed constantly while their neighbours hold pointers to them. | bitmap hive 20% faster than skipfield and a deque free list, 17% less memory than the deque | **hive bitmap** |
| particles | hive | Good | Steady spawn and death into freed slots, with outside pointers that must stay valid. | bitmap hive refills 2.2x faster than any other; update/render 23% behind a vector that cannot keep references | **hive bitmap** (skipfield if the frame is mostly read passes) |
| mixed_hive, churn | hive | Good | Erase and refill in place is what a hive is built around (erasing through a pointer adds a get_iterator() lookup). | plf::hive 1.4x faster than the bitmap hive; vector 1.8x, without stable references | plf::hive for speed; **hive bitmap** when memory or 8-byte handles matter |
| mixed_hive, grow | hive | Good | Mostly inserts, which a hive places in freed slots or new blocks without moving anything. | plf::hive 1.4x faster than the bitmap hive, level with a vector | plf::hive for speed; **hive bitmap** when memory or 8-byte handles matter |
| mixed_hive, read_mostly | hive | Neutral | A read through a handle is a pointer dereference in any container. | plf::hive 1.5x faster than the bitmap hive; mostly cache misses | any; vector if references need not stay valid |
| mixed_hive, scan_heavy | hive | Bad | Short walks from random starting points pay for skipping erased slots and gain nothing from block-wise iteration. | plf::hive 1.8x faster than the bitmap hive, vector 2.3x | vector if references need not stay valid, else plf::hive |
| selection, 0.1% and 1% | index_set | Good | Sparse members, concurrent marking with duplicates, set algebra and a clear that touches only the members. | index_set 3.4x faster than an atomic bitmap at 0.1%, 1.7x at 1%; 3.5-100x faster than sorted vectors and byte flags | **index_set** |
| selection, 10% | index_set | Neutral | Dense enough that walking every word of a plain bitmap wastes little. | atomic bitmap 12% faster | atomic bitmap, or index_set at no real cost |
| worklist | index_set | Good | Many threads add the same vertices at once, then only the members are walked and cleared, every round. | index_set 2x faster than the usual bitmap-plus-vectors worklist (3.5x on narrow fronts) with 5.5x less working memory, but 15-20% behind a bitmap scanned in full every round | **index_set**; a hand-written full-scan bitmap if the last 15% matters |
| mixed_index_set, scan_heavy | index_set | Good | Ordered walks from lower_bound skip empty words through the summary levels. | 2.3x faster than vector<bool> (4x at low density), 18x faster than std::set with 190x less memory | **index_set** |
| mixed_index_set, read_mostly | index_set | Neutral | A lookup is one word read, as in vector<bool>. | level with vector<bool> | either |
| mixed_index_set, churn | index_set | Bad | Every insert and erase pays for the summary levels, and nothing here reads them. | vector<bool> 1.7x faster | vector<bool> |
| mixed_index_set, grow | index_set | Bad | Mostly inserts, each paying for the summary levels that nothing here reads. | vector<bool> 2.3x faster | vector<bool> |
| graph_bfs, multi-source parallel | index_set | Neutral | Wide frontiers suit ordered walks over members, but every visited check is still a random read. | atomic bitmap with per-thread vectors 1.6x faster; index_set_par about 2x faster than a sequential BFS | atomic bitmap + vectors |
| graph_bfs, one seed, sequential | index_set | Bad | Random visited checks and thin frontiers: the summary levels cost on every insert and are never used. | vector<bool> 1.5x faster | vector<bool> or bytes |

## What the numbers say

### hive

**Mesh refinement (the production case).** At 100M triangles the bitmap hive refines in 23.4 s
(479 ns per split, including about 2.5 Lawson flips each), against 29.5 s for the skipfield hive
and 28.7 s for a hand-written deque with a free list: about 20% faster. It also uses the least
memory: 41.2 bytes per 40-byte triangle (3.9 GB), against 43.0 for skipfield and 49.7 for the
deque (4.7 GB). At 1M to 10M all three are within noise of each other; the gap opens only once
the mesh is far bigger than the caches. hive_simple and plf::hive were run only at 1M, because
erasing through a pointer searches their blocks (plf was already 50% slower at 1M).
Point-location walks (pure neighbour-pointer chasing) cost the same in every container,
350-380 ns per step at 100M: that is memory latency, which the container cannot change.

**Particles.** Steady 100M particles, 1.8% dying and respawning per frame. The bitmap hive
refills freed slots more than twice as fast as everything else (146 ms a frame against
320-330 ms for skipfield, plf, hive_simple and the deque). Its update and render passes run
about 23% behind a plain vector, which cannot keep the 1M tracked pointers valid, but its cull
(`erase_if`) beats the vector's compaction at 100M (393 against 481 ms). plf, hive_simple and
the deque are 20-45% behind the bitmap hive on update, cull and render; the skipfield hive has
the fastest render pass of the hives (436 ms). Memory: 33.6 bytes per 32-byte
particle, against 41.7 for the deque and 43 (6 GB peak during growth) for the vector.

**Mixed hive operations.** Through a handle table, plf::hive beats the mmj hives on churn at
100M (196 ns against 277 for bitmap and 382 for skipfield) and on 64-element scans (569 against
986-1041). The iterator-handle variants show part of the gap is `get_iterator()` (bitmap churn
135 → 106 ns at 10M), and part is in erase/insert and iterator `++` themselves. In exchange the
pointer handles save 16 bytes each: 41.6 bytes per element in total against 58.0 for plf with
its iterators (4.1 GB against 5.7 GB peak at 100M). `std::list` matches the hives on churn at
100M but uses 56 bytes per element and is 3-10x slower to scan at 1M-10M. A swap-and-pop vector
is the fastest at everything, but has no stable references.

### index_set

**Selection (good suitability).** A selection grown by one ring on all threads, then 10 parallel passes
over `(selected - locked) & visible`, then cleared, on a 100M-vertex mesh. At 0.1% selected
a frame takes 3.2 ms with index_set against 11.0 ms with an atomic bitmap, 11.4 ms with sorted
vectors and 311 ms with byte flags; at 1%, 15 ms against 25, 102 and 303. The difference is in the
query and the clear: index_set's lazy expression visits only words that have members (1.0 ms for
10 passes at 0.1%, against 8.9 ms for walking every bitmap word), and its clear takes 18 us
against 210 us. Marking costs the same as an atomic bitmap. At 10% selected the bitmap's full walk
is no longer waste, and it is 12% faster.

**Worklist (good suitability).** Parallel label-correcting distances from many sources: each round,
threads add every vertex whose distance dropped to the pending set, with many duplicates, and the
set is walked and cleared. At 100M, index_set takes 112 ns per vertex against 224 for the usual
hand-written worklist (an atomic bitmap to deduplicate plus per-thread vectors), and 506 against
1,758 with narrow fronts. The vector worklist processes 1.8x more vertices, because its rounds
are in no particular order, and needs 137-158 MB of lists against 25 MB. A bitmap scanned in full
every round is the fastest (95 and 423 ns): at this size the scan costs less than index_set's
summary upkeep. Sequential Dijkstra is 6x slower than index_set on wide fronts, and only 10% slower
on narrow ones, where there is little to do in parallel.

**Graph BFS.** Two cases now. From one seed, a mesh BFS has thousands of thin levels and does
little more than random visited checks, which suits index_set badly: sequentially,
`vector<bool>` takes 55 ns per vertex against 81. From one seed per 10,000 vertices (wide
frontiers, as when growing clusters or meshlets), the parallel index_set BFS takes 47 ns per
vertex, about 2x faster than the sequential BFSs, but an atomic bitmap with per-thread vectors still
leads at 29 ns. Profiling shows the gap is inside the parallel pass, not in the per-level
`|=`, `size()` and `clear()`; a coarser grain did not help.

**Mixed index_set operations.** index_set scans (64 members from `lower_bound`) are 2.3x faster
than `vector<bool>` at 50% density and 4x faster at 1% density, and 18x faster than `std::set`,
using 190x less memory than `std::set` (24 MB against 4.6 GB for 100M members). Point lookups
match `vector<bool>`. Insert/erase churn costs about 1.7x `vector<bool>` (37 against 22 ns at
100M), the price of keeping the summary levels; it is 7x faster than `unordered_set` and 90x
faster than `std::set`. At 1% density and 100M members the capacity is capped at 2^32, so the
real density there is 2.3%.

## Worth following up

- index_set parallel BFS: the per-member cost of the frontier walk plus `insert<concurrent>` is
  about 1.6x an atomic bitmap claim plus a `push_back`. Worth a profile with perf on a real
  machine; a `test_and_insert<concurrent>` returning whether the index was new would let a BFS
  claim visited vertices directly, as the bitmap version does.
- index_set worklist: closing the 15-20% gap to a full bitmap scan would make it the outright pick.
- Bitmap hive erase and iterator `++` in scattered, cache-cold use (the mixed churn and scan
  cases), where plf::hive is 1.4-1.8x faster at 100M.
- Skipfield refill is the slow part of its particle and mesh numbers, as the hive README's
  ideas list already says.

## Tables

### mesh_refine

`refine_ns_per_split` (ns)

| scale | hive_bitmap | hive_skipfield | deque_freelist | hive_simple | plf_hive |
|---|---|---|---|---|---|
| 1M | 341 | 314 | 313 | 324 | 500 |
| 10M | 302 | 276 | 298 | – | – |
| 100M | 479 | 602 | 586 | – | – |

`container_bytes_per_tri` (B)

| scale | hive_bitmap | hive_skipfield | deque_freelist | hive_simple | plf_hive |
|---|---|---|---|---|---|
| 1M | 41.2 | 43.2 | 49.3 | 42.3 | 42.3 |
| 10M | 41.2 | 43 | 50.1 | – | – |
| 100M | 41.2 | 43 | 49.7 | – | – |

`peak_rss_mb` (MiB)

| scale | hive_bitmap | hive_skipfield | deque_freelist | hive_simple | plf_hive |
|---|---|---|---|---|---|
| 1M | 69.1 | 70.8 | 77.8 | 69.9 | 69.3 |
| 10M | 562 | 578 | 649 | – | – |
| 100M | 5,236 | 5,402 | 6,111 | – | – |

`traverse_s` (s)

| scale | hive_bitmap | hive_skipfield | deque_freelist | hive_simple | plf_hive |
|---|---|---|---|---|---|
| 1M | 0.0106 | 0.00878 | 0.0109 | 0.0101 | 0.00863 |
| 10M | 0.131 | 0.136 | 0.138 | – | – |
| 100M | 1.93 | 1.93 | 2.39 | – | – |

`traverse_par_s` (s)

| scale | hive_bitmap | hive_skipfield | deque_freelist | hive_simple | plf_hive |
|---|---|---|---|---|---|
| 1M | 0.00472 | 0.0067 | 0.00484 | 0.00411 | – |
| 10M | 0.035 | 0.0383 | 0.0462 | – | – |
| 100M | 0.532 | 0.487 | 0.749 | – | – |

`walk_ns_per_step` (ns)

| scale | hive_bitmap | hive_skipfield | deque_freelist | hive_simple | plf_hive |
|---|---|---|---|---|---|
| 1M | 179 | 161 | 185 | 176 | 167 |
| 10M | 236 | 234 | 238 | – | – |
| 100M | 360 | 352 | 378 | – | – |

### particles

`update_ms_per_frame` (ms)

| scale | hive_bitmap | hive_skipfield | hive_simple | plf_hive | deque_freelist | vector |
|---|---|---|---|---|---|---|
| 1M | 2.88 | 2.8 | 3.36 | 3.28 | 3.3 | 2.5 |
| 10M | 50.8 | 50.3 | 56.5 | 57.3 | 61 | 39.4 |
| 100M | 489 | 533 | 640 | 645 | 704 | 398 |

`update_par_ms_per_frame` (ms)

| scale | hive_bitmap | hive_skipfield | hive_simple | plf_hive | deque_freelist | vector |
|---|---|---|---|---|---|---|
| 1M | 1.24 | 1.09 | 1.22 | – | 1.35 | 0.909 |
| 10M | 16.2 | 15.6 | 16.5 | – | 19.4 | 11.4 |
| 100M | 157 | 155 | 187 | – | 209 | 119 |

`cull_ms_per_frame` (ms)

| scale | hive_bitmap | hive_skipfield | hive_simple | plf_hive | deque_freelist | vector |
|---|---|---|---|---|---|---|
| 1M | 2.36 | 2.58 | 3.13 | 2.88 | 2.36 | 2.01 |
| 10M | 40.5 | 41.1 | 46.3 | 42.7 | 49.5 | 36 |
| 100M | 393 | 423 | 508 | 507 | 577 | 481 |

`spawn_ms_per_frame` (ms)

| scale | hive_bitmap | hive_skipfield | hive_simple | plf_hive | deque_freelist | vector |
|---|---|---|---|---|---|---|
| 1M | 2.62 | 2.61 | 2.71 | 2.7 | 2.58 | 0.406 |
| 10M | 15.3 | 32.9 | 30.8 | 30.8 | 32 | 3.79 |
| 100M | 146 | 332 | 326 | 320 | 324 | 45.1 |

`render_ms_per_frame` (ms)

| scale | hive_bitmap | hive_skipfield | hive_simple | plf_hive | deque_freelist | vector |
|---|---|---|---|---|---|---|
| 1M | 2.79 | 2.67 | 3.06 | 3.09 | 3 | 2.4 |
| 10M | 50.6 | 41.5 | 56 | 57.4 | 56.8 | 39.1 |
| 100M | 498 | 436 | 615 | 603 | 650 | 401 |

`track_ms_per_frame` (ms)

| scale | hive_bitmap | hive_skipfield | hive_simple | plf_hive | deque_freelist | vector |
|---|---|---|---|---|---|---|
| 1M | 3.74 | 3.58 | 3.77 | 3.55 | 3.82 | – |
| 10M | 6.83 | 6.62 | 6.09 | 6.53 | 7.17 | – |
| 100M | 6.76 | 6.66 | 7.51 | 7.62 | 8.61 | – |

`container_bytes_per_particle` (B)

| scale | hive_bitmap | hive_skipfield | hive_simple | plf_hive | deque_freelist | vector |
|---|---|---|---|---|---|---|
| 1M | 33.6 | 35 | 34.3 | 34 | 41.3 | 33.6 |
| 10M | 33.6 | 34.8 | 34 | 34 | 41 | 53.7 |
| 100M | 33.6 | 34.8 | 34 | 34 | 41.7 | 42.9 |

`peak_rss_mb` (MiB)

| scale | hive_bitmap | hive_skipfield | hive_simple | plf_hive | deque_freelist | vector |
|---|---|---|---|---|---|---|
| 1M | 49.9 | 50.5 | 50 | 49.3 | 57.1 | 36.1 |
| 10M | 345 | 351 | 346 | 346 | 418 | 516 |
| 100M | 3,291 | 3,357 | 3,308 | 3,308 | 4,023 | 4,100 |

### worklist

`solve_ns_per_vertex` (ns)

| scale | index_set_par | atomic_flags_vectors | atomic_flags_scan | dijkstra_seq |
|---|---|---|---|---|
| 1M | 95 | 170 | 81.3 | 276 |
| 10M | 83.7 | 174 | 78.1 | 505 |
| 100M | 112 | 224 | 95 | 697 |

`work_peak_mb` (MiB)

| scale | index_set_par | atomic_flags_vectors | atomic_flags_scan | dijkstra_seq |
|---|---|---|---|---|
| 1M | 0.863 | 2.02 | 0.852 | 0.176 |
| 10M | 3.14 | 15 | 2.89 | 3.09 |
| 100M | 24.7 | 137 | 24.4 | 26.9 |

`solve_ns_per_vertex` (ns)

| scale | index_set_par_sparse | atomic_flags_vectors_sparse | atomic_flags_scan_sparse | dijkstra_seq_sparse |
|---|---|---|---|---|
| 1M | 330 | 1,124 | 296 | 148 |
| 10M | 499 | 1,372 | 446 | 286 |
| 100M | 506 | 1,758 | 423 | 555 |

`work_peak_mb` (MiB)

| scale | index_set_par_sparse | atomic_flags_vectors_sparse | atomic_flags_scan_sparse | dijkstra_seq_sparse |
|---|---|---|---|---|
| 1M | 0.863 | 2.39 | 0.852 | 0 |
| 10M | 3 | 13.1 | 3 | 0.227 |
| 100M | 25 | 158 | 24.6 | 3.29 |

### selection, 0.1% selected

`frame_ms` (ms)

| scale | index_set_par_f0p1pct | atomic_bitmap_f0p1pct | byte_flags_f0p1pct | sorted_vector_f0p1pct |
|---|---|---|---|---|
| 1M | 0.801 | 1.02 | 6.18 | 1.3 |
| 10M | 1.06 | 1.89 | 43.5 | 1.96 |
| 100M | 3.24 | 11 | 311 | 11.4 |

`mark_ms` (ms)

| scale | index_set_par_f0p1pct | atomic_bitmap_f0p1pct | byte_flags_f0p1pct | sorted_vector_f0p1pct |
|---|---|---|---|---|
| 1M | 0.577 | 0.635 | 0.622 | 1.25 |
| 10M | 0.864 | 0.775 | 0.774 | 1.78 |
| 100M | 2.19 | 1.88 | 1.98 | 9.92 |

`query_ms` (ms)

| scale | index_set_par_f0p1pct | atomic_bitmap_f0p1pct | byte_flags_f0p1pct | sorted_vector_f0p1pct |
|---|---|---|---|---|
| 1M | 0.223 | 0.371 | 5.49 | 0.0442 |
| 10M | 0.195 | 1.06 | 42.5 | 0.143 |
| 100M | 1.03 | 8.92 | 307 | 1.37 |

`clear_ms` (ms)

| scale | index_set_par_f0p1pct | atomic_bitmap_f0p1pct | byte_flags_f0p1pct | sorted_vector_f0p1pct |
|---|---|---|---|---|
| 1M | 0.000609 | 0.0104 | 0.0674 | 0.000187 |
| 10M | 0.00113 | 0.0583 | 0.212 | 0.0367 |
| 100M | 0.0179 | 0.212 | 2.82 | 0.104 |

`work_peak_mb` (MiB)

| scale | index_set_par_f0p1pct | atomic_bitmap_f0p1pct | byte_flags_f0p1pct | sorted_vector_f0p1pct |
|---|---|---|---|---|
| 1M | 1.01 | 1.07 | 3.59 | 1.09 |
| 10M | 4.14 | 4.14 | 29.1 | 2.33 |
| 100M | 36.8 | 36.2 | 287 | 21.4 |

### selection, 1% selected

`frame_ms` (ms)

| scale | index_set_par | atomic_bitmap | byte_flags | sorted_vector |
|---|---|---|---|---|
| 1M | 0.888 | 0.856 | 4.27 | 1.97 |
| 10M | 2.72 | 5.01 | 38.1 | 11.3 |
| 100M | 15.3 | 25.4 | 303 | 102 |

`mark_ms` (ms)

| scale | index_set_par | atomic_bitmap | byte_flags | sorted_vector |
|---|---|---|---|---|
| 1M | 0.716 | 0.675 | 0.79 | 1.86 |
| 10M | 1.72 | 3.25 | 1.34 | 10.1 |
| 100M | 7.94 | 9.56 | 5.6 | 89.7 |

`query_ms` (ms)

| scale | index_set_par | atomic_bitmap | byte_flags | sorted_vector |
|---|---|---|---|---|
| 1M | 0.172 | 0.171 | 3.35 | 0.106 |
| 10M | 0.987 | 1.7 | 36.6 | 1.09 |
| 100M | 7.22 | 15.7 | 295 | 11.3 |

`clear_ms` (ms)

| scale | index_set_par | atomic_bitmap | byte_flags | sorted_vector |
|---|---|---|---|---|
| 1M | 0.000731 | 0.0107 | 0.128 | 0.000348 |
| 10M | 0.0129 | 0.0682 | 0.155 | 0.0925 |
| 100M | 0.0988 | 0.181 | 2.65 | 0.722 |

`work_peak_mb` (MiB)

| scale | index_set_par | atomic_bitmap | byte_flags | sorted_vector |
|---|---|---|---|---|
| 1M | 1.11 | 1.09 | 3.59 | 1.41 |
| 10M | 4.14 | 4.14 | 29.1 | 7.25 |
| 100M | 36.8 | 36.2 | 287 | 67.3 |

### selection, 10% selected

`frame_ms` (ms)

| scale | index_set_par_f10pct | atomic_bitmap_f10pct | byte_flags_f10pct | sorted_vector_f10pct |
|---|---|---|---|---|
| 1M | 2.21 | 2 | 4.56 | 8.52 |
| 10M | 15.5 | 14.9 | 53 | 104 |
| 100M | 134 | 119 | 384 | 1,117 |

`mark_ms` (ms)

| scale | index_set_par_f10pct | atomic_bitmap_f10pct | byte_flags_f10pct | sorted_vector_f10pct |
|---|---|---|---|---|
| 1M | 1.42 | 1.35 | 1.05 | 8 |
| 10M | 8.91 | 8.51 | 4.7 | 92.5 |
| 100M | 68.4 | 60.7 | 33.8 | 1,015 |

`query_ms` (ms)

| scale | index_set_par_f10pct | atomic_bitmap_f10pct | byte_flags_f10pct | sorted_vector_f10pct |
|---|---|---|---|---|
| 1M | 0.781 | 0.641 | 3.43 | 0.516 |
| 10M | 6.55 | 6.38 | 48.2 | 11 |
| 100M | 65.4 | 57.9 | 348 | 96.1 |

`clear_ms` (ms)

| scale | index_set_par_f10pct | atomic_bitmap_f10pct | byte_flags_f10pct | sorted_vector_f10pct |
|---|---|---|---|---|
| 1M | 0.00736 | 0.0113 | 0.0733 | 0.000606 |
| 10M | 0.0586 | 0.0429 | 0.151 | 0.562 |
| 100M | 0.629 | 0.177 | 2.44 | 5.38 |

`work_peak_mb` (MiB)

| scale | index_set_par_f10pct | atomic_bitmap_f10pct | byte_flags_f10pct | sorted_vector_f10pct |
|---|---|---|---|---|
| 1M | 1.09 | 1.09 | 3.54 | 7.84 |
| 10M | 4.14 | 4.14 | 29.1 | 49.8 |
| 100M | 36.8 | 36.3 | 287 | 508 |

### graph_bfs

`components_ns_per_vertex` (ns)

| scale | index_set | vector_bool | bytes | unordered_set | index_set_par | atomic_bitmap_par |
|---|---|---|---|---|---|---|
| 1M | 47.3 | 32 | 32.7 | 146 | – | – |
| 10M | 59 | 43.7 | 36.8 | 233 | – | – |
| 100M | 86.7 | 54.3 | 59.4 | 304 | – | – |

`bfs_giant_ns_per_vertex` (ns)

| scale | index_set | vector_bool | bytes | unordered_set | index_set_par | atomic_bitmap_par |
|---|---|---|---|---|---|---|
| 1M | 46.2 | 33.5 | 30.6 | 184 | 46.3 | 33.1 |
| 10M | 56.2 | 39.9 | 34.2 | 270 | 36.5 | 23.7 |
| 100M | 81.2 | 55.4 | 55.6 | 378 | 47.9 | 22.6 |

`bfs_multi_ns_per_vertex` (ns)

| scale | index_set | vector_bool | bytes | unordered_set | index_set_par | atomic_bitmap_par |
|---|---|---|---|---|---|---|
| 1M | 62 | 44.6 | 43.5 | 233 | 25.7 | 18.8 |
| 10M | 78.4 | 62.8 | 52.6 | 405 | 30.9 | 20.2 |
| 100M | 112 | 102 | 93.6 | 530 | 46.6 | 28.9 |

`work_peak_mb` (MiB)

| scale | index_set | vector_bool | bytes | unordered_set | index_set_par | atomic_bitmap_par |
|---|---|---|---|---|---|---|
| 1M | 0.117 | 0 | 0.949 | 41.2 | 0.734 | 0.828 |
| 10M | 2.14 | 0.23 | 9.5 | 396 | 2.8 | 2.79 |
| 100M | 24 | 3.61 | 95.4 | 3,814 | 24.6 | 24.4 |

### mixed_hive

`churn_ns_per_op` (ns)

| scale | hive_bitmap | hive_skipfield | hive_bitmap_iter | hive_skipfield_iter | plf_hive | list | vector |
|---|---|---|---|---|---|---|---|
| 1M | 83.1 | 98.5 | 69.6 | 95.5 | 71.1 | 140 | 38.7 |
| 10M | 135 | 187 | 106 | 132 | 99.5 | 167 | 56.3 |
| 100M | 277 | 382 | 290 | 319 | 196 | 288 | 151 |

`grow_ns_per_op` (ns)

| scale | hive_bitmap | hive_skipfield | hive_bitmap_iter | hive_skipfield_iter | plf_hive | list | vector |
|---|---|---|---|---|---|---|---|
| 1M | 84 | 85 | 76.9 | 82 | 65.6 | 128 | 54.2 |
| 10M | 111 | 144 | 97.3 | 91.1 | 80.8 | 150 | 53.7 |
| 100M | 154 | 250 | 168 | 143 | 109 | 161 | 105 |

`read_mostly_ns_per_op` (ns)

| scale | hive_bitmap | hive_skipfield | hive_bitmap_iter | hive_skipfield_iter | plf_hive | list | vector |
|---|---|---|---|---|---|---|---|
| 1M | 39.8 | 38.6 | 45.2 | 47.1 | 42.7 | 46.6 | 31.5 |
| 10M | 70.1 | 82.9 | 78.9 | 78.2 | 79.6 | 81.8 | 64.1 |
| 100M | 138 | 177 | 152 | 97.8 | 94.9 | 132 | 114 |

`scan_heavy_ns_per_op` (ns)

| scale | hive_bitmap | hive_skipfield | hive_bitmap_iter | hive_skipfield_iter | plf_hive | list | vector |
|---|---|---|---|---|---|---|---|
| 1M | 301 | 212 | 314 | 233 | 217 | 2,952 | 101 |
| 10M | 665 | 561 | 556 | 456 | 464 | 2,087 | 265 |
| 100M | 1,041 | 986 | 844 | 887 | 569 | 1,015 | 445 |

`bytes_per_elem` (B)

| scale | hive_bitmap | hive_skipfield | hive_bitmap_iter | hive_skipfield_iter | plf_hive | list | vector |
|---|---|---|---|---|---|---|---|
| 1M | 41.6 | 42.8 | 57.6 | 50.9 | 58 | 56 | 43.5 |
| 10M | 41.6 | 42.8 | 57.6 | 50.8 | 58 | 56 | 47.3 |
| 100M | 41.6 | 42.8 | 57.6 | 50.8 | 58 | 56 | 45.9 |

`peak_rss_mb` (MiB)

| scale | hive_bitmap | hive_skipfield | hive_bitmap_iter | hive_skipfield_iter | plf_hive | list | vector |
|---|---|---|---|---|---|---|---|
| 1M | 141 | 143 | 193 | 169 | 193 | 237 | 140 |
| 10M | 504 | 512 | 694 | 607 | 696 | 855 | 548 |
| 100M | 4,138 | 4,204 | 5,700 | 4,986 | 5,717 | 7,035 | 4,356 |

### mixed_index_set

`churn_ns_per_op` (ns)

| scale | index_set | vector_bool | std_set | unordered_set | index_set_d1pct | vector_bool_d1pct | std_set_d1pct |
|---|---|---|---|---|---|---|---|
| 1M | 17.1 | 6.61 | 851 | 132 | 23.3 | 13.7 | 1,270 |
| 10M | 23.9 | 11 | 1,739 | 207 | 38.3 | 30.5 | 2,070 |
| 100M | 36.9 | 21.7 | 3,370 | 253 | 55 | 60.1 | 3,916 |

`grow_ns_per_op` (ns)

| scale | index_set | vector_bool | std_set | unordered_set | index_set_d1pct | vector_bool_d1pct | std_set_d1pct |
|---|---|---|---|---|---|---|---|
| 1M | 11.7 | 4.81 | 839 | 177 | 19.7 | 13.5 | 1,984 |
| 10M | 18.5 | 9.49 | 1,656 | 209 | 42.4 | 32 | 2,338 |
| 100M | 31.4 | 13.8 | 3,222 | 277 | 50 | 36.9 | 3,692 |

`read_mostly_ns_per_op` (ns)

| scale | index_set | vector_bool | std_set | unordered_set | index_set_d1pct | vector_bool_d1pct | std_set_d1pct |
|---|---|---|---|---|---|---|---|
| 1M | 5.32 | 3.27 | 1,217 | 86.7 | 16.7 | 15.4 | 1,699 |
| 10M | 11.5 | 9.01 | 1,987 | 135 | 31.5 | 28.5 | 2,309 |
| 100M | 18.9 | 18 | 3,295 | 161 | 39.2 | 38.4 | 3,761 |

`scan_heavy_ns_per_op` (ns)

| scale | index_set | vector_bool | std_set | unordered_set | index_set_d1pct | vector_bool_d1pct | std_set_d1pct |
|---|---|---|---|---|---|---|---|
| 1M | 148 | 329 | 5,792 | – | 352 | 1,789 | 7,404 |
| 10M | 172 | 415 | 4,076 | – | 553 | 3,854 | 4,942 |
| 100M | 245 | 559 | 4,475 | – | 567 | 2,386 | 5,216 |

`set_mb` (MiB)

| scale | index_set | vector_bool | std_set | unordered_set | index_set_d1pct | vector_bool_d1pct | std_set_d1pct |
|---|---|---|---|---|---|---|---|
| 1M | 0.484 | 0.48 | 45.9 | 41.7 | 12.4 | 12.2 | 45.9 |
| 10M | 2.66 | 2.62 | 458 | 398 | 121 | 119 | 458 |
| 100M | 24.4 | 24 | 4,578 | 3,826 | 520 | 512 | 4,578 |
