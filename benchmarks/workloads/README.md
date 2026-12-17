# Large-scale workloads

Benchmarks that run whole algorithms at production scale (100M+ elements) rather than one
operation at a time, and report memory as well as time. They complement the microbenchmarks in
`benchmarks/hive` and `benchmarks/index_set`.

| Workload | Container under test | Suitability | What it does |
| --- | --- | --- | --- |
| `mesh_refine` | hive | Good | Adaptive Delaunay refinement of a 2D triangle mesh to the target number of triangles. Triangles hold neighbour pointers; each split erases a triangle through its pointer and inserts three, then Lawson flips rewrite triangles in place. Validated (Euler, area, adjacency, Delaunay) after every run. Also a full quality pass, its parallel version, and point-location walks along neighbour pointers. |
| `particles` | hive | Good | A particle system held at n particles: per frame update, cull about 2% with `erase_if`, respawn into the freed slots, and a read-only render pass; 1M particles are followed through pointers and re-targeted when they die. |
| `graph_bfs` | index_set | Bad (one seed), neutral (many seeds) | Connected components and a BFS over the vertex graph of a 100M-vertex mesh with holes (site percolation on a triangular lattice, numbered patch by patch). index_set as visited and frontier sets, against `vector<bool>`, bytes and `unordered_set` with a FIFO queue, and a parallel BFS (`insert<concurrent>`) against an atomic bitmap, from one seed (thin frontiers) and from one seed per 10k vertices (wide frontiers). |
| `worklist` | index_set | Good | Parallel label-correcting shortest paths (a distance field from many sources) on the mesh graph. Each round, many threads add vertices whose distance dropped to the pending set at once, with heavy duplication; the set is walked and cleared every round. index_set against an atomic bitmap with per-thread vectors, an atomic bitmap scanned in full every round, and sequential Dijkstra. Wide fronts (a source per 10k vertices) and narrow ones (`_sparse`, one per 1M). Checked exactly. |
| `selection` | index_set | Good (0.1-1%), neutral (10%) | A selection of 0.1%, 1% or 10% of the mesh grown by one ring on all threads, then 10 parallel passes over `(selected - locked) & visible`, then cleared. index_set (lazy expression, nothing built) against an atomic bitmap, byte flags and sorted vectors. |
| `mixed_hive` | hive | Good (churn, grow), neutral (read_mostly), bad (scan_heavy) | YCSB-style mixes of insert / erase / read / 64-element scan through a table of handles: churn 50/50, grow 80/20, read_mostly 90% reads, scan_heavy 50% scans. Against plf::hive, `std::list` and `std::vector` (swap-and-pop), and against the same hives with iterator handles to separate out `get_iterator()`. |
| `mixed_index_set` | index_set | Good (scan_heavy), neutral (read_mostly), bad (churn, grow) | The same mixes on a set of indices (insert / erase / contains / 64-member scan from `lower_bound`), at density 50% and 1%, against `vector<bool>`, `std::set` and `std::unordered_set`. |

Suitability: **good** relies on what the container is built for; **neutral** neither favours nor
penalises it; **bad** uses none of its strengths and still pays for them. `RESULTS.md` rates each
workload and operation mix with a one-line reason, and names the container I would pick for the
job, ours or not.

## Running

```sh
bash benchmarks/workloads/run.sh                         # 1M, 10M and 100M: over an hour, ~10 GB
bash benchmarks/workloads/run.sh --scales="1M 10M"       # smaller
bash benchmarks/workloads/run.sh --only=mesh_refine --scales=100M
python3 tools/bench/run_benchmarks.py --workloads --scales="1M 10M"   # into metrics.json
```

Each binary can be run on its own, e.g. `mesh_refine --container=hive_bitmap --n=100M`; the
top of each source file lists its options. One process measures one container at one scale, so
the peak memory is that container's. `run.sh` builds with `-O2 -march=native`, uses oneTBB when
it is installed (the `*_par` measurements) and plf::hive when `plf_hive.h` is in
`third_party/plf_hive/` or `PLF_DIR`.

## Results and metric names

Every run prints one JSON line; `run.sh` merges them into `results.json` in its output folder
(default `/tmp/mmj-workloads-build/results`). With `MMJ_METRICS_FILE` set, each metric is also
appended there as an `{"id", "value", "unit"}` line, which is how
`tools/bench/run_benchmarks.py --workloads` collects them into `benchmarks/results/metrics.json`.

Names follow the other benchmarks (group, measurement, size, variant):

```
workloads.mesh_refine.refine_s.100M.hive_bitmap
workloads.particles.cull_ms_per_frame.100M.vector
workloads.graph_bfs.bfs_giant_ns_per_vertex.100M.index_set_par
workloads.worklist.solve_ns_per_vertex.100M.atomic_flags_vectors_sparse
workloads.selection.frame_ms.100M.index_set_par_f0p1pct
workloads.mixed_hive.churn_ns_per_op.10M.plf_hive
workloads.mixed_index_set.scan_heavy_ns_per_op.100M.index_set_d1pct
```

Memory metrics: `alloc_peak_mb` and `container_mb` count the bytes the container asked its
allocator for (all hives, deque, list and vector use a counting allocator); `peak_rss_mb` is the
process's high-water mark; `graph_bfs` reports `work_peak_mb`, the memory the search needed on
top of the graph, and `mixed_index_set` reports `set_mb`, the resident-set growth while filling.

## Notes on fairness

- `hive_simple` and `plf_hive` find an element's block by searching, so erasing through a
  pointer is linear in the number of blocks. `mesh_refine` runs them only up to 4M triangles;
  `mixed_hive` gives `plf_hive` iterator handles (24 bytes) instead of pointers.
- `vector` in `particles` and `mixed_hive` does not keep references valid, so it cannot serve the
  tracked-particle or mesh use; it is the lower bound for a container that need not.
- Timings on a shared 4-core machine vary by 10-30% between runs.
