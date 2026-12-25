// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// graph_bfs: breadth-first search over a 100M+ vertex mesh graph, with index_set as the visited
// set and the frontiers, against the usual alternatives.
//
// The graph is the vertex graph of a triangle mesh (each vertex has up to six neighbours) with
// holes: a W x W triangular lattice where each vertex is kept with probability --keep (default
// 0.6), so the mesh falls into one giant piece and many small ones, like a scene made of many
// shells. Vertices are numbered patch by patch, 64 x 64 patches in random order, as a mesh
// assembled from pieces would be, so neighbours are near in number only within a patch.
// The adjacency is in compressed rows (CSR).
//
//   components   label every connected piece: scan for an unvisited vertex, BFS from it, repeat.
//                The scan and the BFS share the visited set. (Sequential implementations.)
//   bfs_giant    BFS from a vertex of the largest piece, summing the BFS depths as a check.
//                A mesh BFS from one seed has thousands of thin levels.
//   bfs_multi    BFS from one seed per 10,000 vertices at once, as when growing clusters or
//                meshlets, or a distance field from many features: wide frontiers, few levels.
//
// Implementations (--impl):
//   index_set          visited, current and next frontier are index_sets; level by level, each
//                      frontier walked in ascending order and cleared in time proportional to
//                      its members.
//   vector_bool        std::vector<bool> visited, std::queue<uint32_t> FIFO: the textbook BFS.
//   bytes              std::vector<uint8_t> visited (8x the memory, no bit masking), std::queue.
//   unordered_set      std::unordered_set<uint32_t> visited, std::queue: the generic choice.
//   index_set_par      bfs_giant and bfs_multi only, oneTBB: parallel_for_each over the frontier, the next
//                      frontier filled with insert<concurrent> (lock-free, duplicates free),
//                      then visited |= next.
//   atomic_bitmap_par  bfs_giant and bfs_multi only, oneTBB: atomic fetch_or on a bitmap claims each vertex,
//                      per-thread vectors collect the next frontier, then are concatenated.
//
// Memory: the peak RSS is reset after the graph is built, so work_peak_mb is what the search
// itself needed on top of the graph.
//
// Usage: graph_bfs --impl=index_set --n=100M [--keep=0.6] [--seed=1]
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <queue>
#include <span>
#include <unordered_set>
#include <vector>

#include <mmj/containers/index_set.hpp>
#include "graph_gen.hpp"
#include "workload_common.hpp"

#ifdef WL_HAVE_TBB
#include <oneapi/tbb/enumerable_thread_specific.h>
#include <oneapi/tbb/parallel_for.h>
#include <mmj/containers/index_set/parallel.hpp>
#endif

namespace {

using mmj::containers::index_set;
using wl::u32;
using wl::graph;

struct result {
    std::uint64_t components = 0, largest = 0, largest_seed = 0, size_sq = 0;
};

// ---- Sequential implementations ---------------------------------------------------------

// Level-synchronous BFS on index_sets. Returns the number of vertices reached; adds depths.
std::uint64_t bfs_index_set(const graph& g, std::span<const u32> seeds, index_set& visited, index_set& cur, index_set& next,
                            std::uint64_t* depth_sum) {
    for (u32 s : seeds) { visited.insert(s); cur.insert(s); }
    std::uint64_t reached = seeds.size(), level = 0;
    while (!cur.empty()) {
        ++level;
        std::uint64_t added = 0;
        cur.for_each([&](u32 v) {
            g.neighbours(v, [&](u32 u) {
                if (!visited[u]) { visited.insert(u); next.insert(u); ++added; }
            });
        });
        cur.clear();
        std::swap(cur, next);
        reached += added;
        if (depth_sum) *depth_sum += added * level;
    }
    return reached;
}

// Textbook FIFO BFS; Visited has test(u) and set(u).
template <class Visited>
std::uint64_t bfs_queue(const graph& g, std::span<const u32> seeds, Visited& vis, std::queue<u32>& q, std::uint64_t* depth_sum) {
    // Depths: the queue holds vertices in level order; count down the current level's size.
    for (u32 s : seeds) { vis.set(s); q.push(s); }
    std::uint64_t reached = seeds.size(), level = 0, left_in_level = seeds.size(), next_level = 0;
    while (!q.empty()) {
        const u32 v = q.front();
        q.pop();
        g.neighbours(v, [&](u32 u) {
            if (!vis.test(u)) { vis.set(u); q.push(u); ++next_level; }
        });
        if (--left_in_level == 0) {
            ++level;
            reached += next_level;
            if (depth_sum) *depth_sum += next_level * level;
            left_in_level = next_level;
            next_level = 0;
        }
    }
    return reached;
}

struct vis_vector_bool {
    std::vector<bool> b;
    explicit vis_vector_bool(std::size_t n) : b(n) {}
    bool test(u32 u) const { return b[u]; }
    void set(u32 u) { b[u] = true; }
};
struct vis_bytes {
    std::vector<std::uint8_t> b;
    explicit vis_bytes(std::size_t n) : b(n) {}
    bool test(u32 u) const { return b[u]; }
    void set(u32 u) { b[u] = 1; }
};
struct vis_unordered {
    std::unordered_set<u32> s;
    explicit vis_unordered(std::size_t) {}
    bool test(u32 u) const { return s.count(u) != 0; }
    void set(u32 u) { s.insert(u); }
};

template <class Bfs, class Test>
result components(const graph& g, Bfs&& bfs, Test&& visited) {
    result r;
    for (u32 v = 0; v < g.n(); ++v) {
        if (visited(v)) continue;
        const std::uint64_t size = bfs(v);
        ++r.components;
        r.size_sq += size * size;
        if (size > r.largest) { r.largest = size; r.largest_seed = v; }
    }
    return r;
}

// ---- Parallel implementations (bfs_giant only) --------------------------------------------

#ifdef WL_HAVE_TBB
std::uint64_t bfs_index_set_par(const graph& g, std::span<const u32> seeds, std::uint64_t* depth_sum) {
    index_set visited(g.n()), cur(g.n()), next(g.n());
    for (u32 s : seeds) { visited.insert(s); cur.insert(s); }
    std::uint64_t reached = seeds.size(), level = 0;
    while (!cur.empty()) {
        ++level;
        mmj::containers::parallel_for_each(cur, [&](u32 v) {
            g.neighbours(v, [&](u32 u) {
                if (!visited[u]) next.insert<mmj::containers::concurrent>(u);
            });
        });
        visited |= next;
        const std::uint64_t added = next.size();
        reached += added;
        *depth_sum += added * level;
        cur.clear();
        std::swap(cur, next);
    }
    return reached;
}

std::uint64_t bfs_atomic_bitmap_par(const graph& g, std::span<const u32> seeds, std::uint64_t* depth_sum) {
    std::vector<std::atomic<std::uint64_t>> bits((g.n() + 63) / 64);
    for (auto& w : bits) w.store(0, std::memory_order_relaxed);
    auto claim = [&](u32 u) {
        const std::uint64_t m = 1ull << (u % 64);
        auto& w = bits[u / 64];
        return !(w.load(std::memory_order_relaxed) & m) && !(w.fetch_or(m, std::memory_order_relaxed) & m);
    };
    std::vector<u32> cur, next;
    for (u32 s : seeds) if (claim(s)) cur.push_back(s);
    tbb::enumerable_thread_specific<std::vector<u32>> local;
    std::uint64_t reached = cur.size(), level = 0;
    while (!cur.empty()) {
        ++level;
        tbb::parallel_for(tbb::blocked_range<std::size_t>(0, cur.size(), 256), [&](auto r) {
            auto& out = local.local();
            for (std::size_t i = r.begin(); i != r.end(); ++i)
                g.neighbours(cur[i], [&](u32 u) { if (claim(u)) out.push_back(u); });
        });
        next.clear();
        for (auto& l : local) { next.insert(next.end(), l.begin(), l.end()); l.clear(); }
        reached += next.size();
        *depth_sum += next.size() * level;
        std::swap(cur, next);
    }
    return reached;
}
#endif

}  // namespace

int main(int argc, char** argv) {
    using namespace wl;
    args a(argc, argv);
    const std::string impl = a.str("impl", "index_set");
    const std::uint64_t target = a.count("n", 10'000'000);
    const double keep = a.num("keep", 0.6);
    const std::uint64_t seed = a.count("seed", 1);

    report rep("graph_bfs", impl, target);
    timer t;
    const graph g = make_graph(target, keep, seed);
    rep.info("build_graph_s", t.seconds());
    rep.info("vertices", double(g.n()));
    rep.info("edges", double(g.adj.size()));
    rep.metric("graph_mb", double(g.off.capacity() * 8 + g.adj.capacity() * 4) / 1048576.0, "MiB");
    WL_CHECK(g.n() <= index_set::max_size());

    // The giant piece's seed: found by a quick labelling, untimed, so every implementation searches
    // from the same vertex. (The component results are checked against it below.)
    u32 giant_seed = 0;
    std::uint64_t giant_size = 0;
    {
        index_set v(g.n()), c(g.n()), nx(g.n());
        const result r = components(g, [&](u32 s) { return bfs_index_set(g, {&s, 1}, v, c, nx, nullptr); },
                                    [&](u32 s) { return v[s]; });
        giant_seed = u32(r.largest_seed);
        giant_size = r.largest;
        rep.info("components", double(r.components));
        rep.info("largest", double(r.largest));
        rep.info("size_sq_checksum", double(r.size_sq));
    }

    // Multi-source BFS: one seed per 10,000 vertices, as when growing clusters (meshlets,
    // patches) or a distance field from many features. Wide frontiers, few levels.
    std::vector<u32> seeds;
    {
        rng r(seed + 7);
        const std::size_t k = std::max<std::size_t>(1, g.n() / 10'000);
        index_set chosen(g.n());
        while (seeds.size() < k) {
            const u32 v = r.below(u32(g.n()));
            if (!chosen.contains(v)) { chosen.insert(v); seeds.push_back(v); }
        }
    }
    std::uint64_t multi_expected = 0, multi_depth_expected = 0;
    {
        index_set v(g.n()), c(g.n()), nx(g.n());
        multi_expected = bfs_index_set(g, seeds, v, c, nx, &multi_depth_expected);
    }
    rep.info("multi_seeds", double(seeds.size()));
    rep.info("multi_reached", double(multi_expected));

    reset_peak_rss();
    const std::int64_t rss0 = rss_bytes();
    const std::span<const u32> giant{&giant_seed, 1};
    result comp;
    bool sequential = true;
    double comp_s = 0;
    // search(seeds, &depth_sum) -> vertices reached; fresh state for every call.
    std::function<std::uint64_t(std::span<const u32>, std::uint64_t*)> search;

    auto queue_impl = [&](auto make_vis) {
        {
            auto vis = make_vis();
            std::queue<u32> q;
            t.reset();
            comp = components(g, [&](u32 s) { return bfs_queue(g, {&s, 1}, vis, q, nullptr); },
                              [&](u32 s) { return vis.test(s); });
            comp_s = t.seconds();
        }
        search = [&g, make_vis](std::span<const u32> ss, std::uint64_t* d) {
            auto vis = make_vis();
            std::queue<u32> q;
            return bfs_queue(g, ss, vis, q, d);
        };
    };

    if (impl == "index_set") {
        {
            index_set v(g.n()), c(g.n()), nx(g.n());
            t.reset();
            comp = components(g, [&](u32 s) { return bfs_index_set(g, {&s, 1}, v, c, nx, nullptr); },
                              [&](u32 s) { return v[s]; });
            comp_s = t.seconds();
        }
        search = [&g](std::span<const u32> ss, std::uint64_t* d) {
            index_set v(g.n()), c(g.n()), nx(g.n());
            return bfs_index_set(g, ss, v, c, nx, d);
        };
    } else if (impl == "vector_bool") {
        queue_impl([&g] { return vis_vector_bool(g.n()); });
    } else if (impl == "bytes") {
        queue_impl([&g] { return vis_bytes(g.n()); });
    } else if (impl == "unordered_set") {
        queue_impl([&g] { return vis_unordered(g.n()); });
#ifdef WL_HAVE_TBB
    } else if (impl == "index_set_par") {
        sequential = false;
        search = [&g](std::span<const u32> ss, std::uint64_t* d) { return bfs_index_set_par(g, ss, d); };
    } else if (impl == "atomic_bitmap_par") {
        sequential = false;
        search = [&g](std::span<const u32> ss, std::uint64_t* d) { return bfs_atomic_bitmap_par(g, ss, d); };
#endif
    } else {
        std::fprintf(stderr, "graph_bfs: unknown implementation '%s'\n", impl.c_str());
        return 1;
    }

    if (sequential) {
        WL_CHECK(comp.largest == giant_size);
        rep.metric("components_s", comp_s, "s");
        rep.metric("components_ns_per_vertex", comp_s * 1e9 / double(g.n()), "ns");
    }
    std::uint64_t depth_sum = 0;
    t.reset();
    WL_CHECK(search(giant, &depth_sum) == giant_size);
    const double giant_s = t.seconds();
    rep.metric("bfs_giant_s", giant_s, "s");
    rep.metric("bfs_giant_ns_per_vertex", giant_s * 1e9 / double(giant_size), "ns");
    rep.info("giant_depth_sum", double(depth_sum));

    std::uint64_t multi_depth = 0;
    t.reset();
    WL_CHECK(search(seeds, &multi_depth) == multi_expected);
    const double multi_s = t.seconds();
    WL_CHECK(multi_depth == multi_depth_expected);
    rep.metric("bfs_multi_s", multi_s, "s");
    rep.metric("bfs_multi_ns_per_vertex", multi_s * 1e9 / double(multi_expected), "ns");
    rep.metric("work_peak_mb", double(peak_rss_bytes() - rss0) / 1048576.0, "MiB");
    rep.print();
}
