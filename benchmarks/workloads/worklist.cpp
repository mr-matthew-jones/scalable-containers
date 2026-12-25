// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// worklist: a parallel worklist of pending work, filled by many threads at once. Suits
// index_set well: concurrent inserts with many duplicates, a pending set that is emptied and refilled
// every round, and iteration over only its members.
//
// The algorithm is label-correcting shortest paths (parallel Bellman-Ford, as in distance fields,
// geodesics and propagation solvers on meshes): on the mesh graph of graph_gen.hpp, with edge
// weights 1-16 and one source per 10,000 vertices (--spacing; with --spacing=1M the results are
// named <impl>_sparse), every round takes the pending vertices, relaxes
// their edges with an atomic minimum, and marks each neighbour whose distance dropped as pending
// for the next round. A vertex can be marked by several threads in a round and can become
// pending again in a later round, so the pending set must deduplicate and must be cleared.
//
// Implementations (--impl):
//   index_set_par         pending sets are index_sets: insert<concurrent>, parallel_for_each over
//                         the members in ascending order, clear() in time proportional to them.
//   atomic_flags_vectors  an atomic bitmap deduplicates (fetch_or), per-thread vectors collect the
//                         pending vertices, which are then concatenated; flags are cleared through
//                         the list. The usual hand-written worklist.
//   atomic_flags_scan     an atomic bitmap only; each round scans all its words in parallel,
//                         clearing as it goes. Simple, but every round costs n/64 words.
//   dijkstra_seq          one thread, Dijkstra with a binary heap: what you would write without
//                         threads, for reference.
//
// The result is checked exactly: every source is 0, no edge can shorten any distance, and every
// other reached vertex has a neighbour that gives its distance; the distance checksum must match
// across implementations.
//
// Usage: worklist --impl=index_set_par --n=100M [--spacing=10k] [--keep=0.6] [--seed=1]
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <queue>
#include <vector>

#include "graph_gen.hpp"
#include <mmj/containers/index_set.hpp>
#include "workload_common.hpp"

#ifdef WL_HAVE_TBB
#include <oneapi/tbb/blocked_range.h>
#include <oneapi/tbb/combinable.h>
#include <oneapi/tbb/enumerable_thread_specific.h>
#include <oneapi/tbb/parallel_for.h>
#include <mmj/containers/index_set/parallel.hpp>
#endif

namespace {

using wl::graph;
using wl::u32;
using mmj::containers::index_set;
constexpr u32 kInf = 0xFFFFFFFF;

inline u32 weight(u32 a, u32 b) {   // symmetric, 1 to 16
    const std::uint64_t k = std::uint64_t(std::min(a, b)) << 32 | std::max(a, b);
    std::uint64_t z = k * 0x9e3779b97f4a7c15ull;
    z ^= z >> 29;
    return 1 + u32(z >> 60);
}

using dist_t = std::vector<std::atomic<u32>>;

// Lowers d to nd if smaller; true if this call lowered it.
inline bool relax(std::atomic<u32>& d, u32 nd) {
    u32 old = d.load(std::memory_order_relaxed);
    while (nd < old)
        if (d.compare_exchange_weak(old, nd, std::memory_order_relaxed)) return true;
    return false;
}

struct stats { std::uint64_t rounds = 0, processed = 0; };

#ifdef WL_HAVE_TBB
stats run_index_set(const graph& g, dist_t& dist, const std::vector<u32>& sources) {
    index_set cur(g.n()), next(g.n());
    for (u32 s : sources) cur.insert(s);
    stats st;
    tbb::combinable<std::uint64_t> processed(0);
    while (!cur.empty()) {
        ++st.rounds;
        mmj::containers::parallel_for_each(cur, [&](u32 v) {
            const u32 dv = dist[v].load(std::memory_order_relaxed);
            g.neighbours(v, [&](u32 u) {
                if (relax(dist[u], dv + weight(v, u))) next.insert<mmj::containers::concurrent>(u);
            });
            ++processed.local();
        });
        cur.clear();
        std::swap(cur, next);
    }
    st.processed = processed.combine(std::plus<>());
    return st;
}

struct atomic_bitmap {
    std::vector<std::atomic<std::uint64_t>> w;
    explicit atomic_bitmap(std::size_t n) : w((n + 63) / 64) {
        for (auto& x : w) x.store(0, std::memory_order_relaxed);
    }
    bool claim(u32 u) {   // true if this call set the bit
        const std::uint64_t m = 1ull << (u % 64);
        auto& x = w[u / 64];
        return !(x.load(std::memory_order_relaxed) & m) && !(x.fetch_or(m, std::memory_order_relaxed) & m);
    }
    void set(u32 u) { w[u / 64].fetch_or(1ull << (u % 64), std::memory_order_relaxed); }
    void reset(u32 u) { w[u / 64].fetch_and(~(1ull << (u % 64)), std::memory_order_relaxed); }
};

stats run_flags_vectors(const graph& g, dist_t& dist, const std::vector<u32>& sources) {
    atomic_bitmap flags(g.n());
    std::vector<u32> cur(sources), next;
    tbb::enumerable_thread_specific<std::vector<u32>> local;
    stats st;
    while (!cur.empty()) {
        ++st.rounds;
        st.processed += cur.size();
        // Flags mark "pending for the next round": clear the ones of this round's list first,
        // so a vertex processed now can be marked again.
        tbb::parallel_for(tbb::blocked_range<std::size_t>(0, cur.size(), 1024), [&](auto r) {
            for (std::size_t i = r.begin(); i != r.end(); ++i) flags.reset(cur[i]);
        });
        tbb::parallel_for(tbb::blocked_range<std::size_t>(0, cur.size(), 256), [&](auto r) {
            auto& out = local.local();
            for (std::size_t i = r.begin(); i != r.end(); ++i) {
                const u32 v = cur[i];
                const u32 dv = dist[v].load(std::memory_order_relaxed);
                g.neighbours(v, [&](u32 u) {
                    if (relax(dist[u], dv + weight(v, u)) && flags.claim(u)) out.push_back(u);
                });
            }
        });
        next.clear();
        for (auto& l : local) { next.insert(next.end(), l.begin(), l.end()); l.clear(); }
        std::swap(cur, next);
    }
    return st;
}

stats run_flags_scan(const graph& g, dist_t& dist, const std::vector<u32>& sources) {
    atomic_bitmap cur(g.n()), next(g.n());
    for (u32 s : sources) cur.set(s);
    stats st;
    tbb::combinable<std::uint64_t> processed(0);
    for (;;) {
        std::atomic<bool> any{false};
        tbb::parallel_for(tbb::blocked_range<std::size_t>(0, cur.w.size(), 1024), [&](auto r) {
            bool found = false;
            for (std::size_t wi = r.begin(); wi != r.end(); ++wi) {
                std::uint64_t m = cur.w[wi].load(std::memory_order_relaxed);
                if (!m) continue;
                cur.w[wi].store(0, std::memory_order_relaxed);   // cleared as it is scanned
                found = true;
                for (; m; m &= m - 1) {
                    const u32 v = u32(wi * 64 + std::countr_zero(m));
                    const u32 dv = dist[v].load(std::memory_order_relaxed);
                    g.neighbours(v, [&](u32 u) {
                        if (relax(dist[u], dv + weight(v, u))) next.set(u);
                    });
                    ++processed.local();
                }
            }
            if (found) any.store(true, std::memory_order_relaxed);
        });
        if (!any.load()) break;
        ++st.rounds;
        std::swap(cur.w, next.w);
    }
    st.processed = processed.combine(std::plus<>());
    return st;
}
#endif

stats run_dijkstra(const graph& g, dist_t& dist, const std::vector<u32>& sources) {
    using item = std::pair<u32, u32>;   // distance, vertex
    std::priority_queue<item, std::vector<item>, std::greater<>> pq;
    for (u32 s : sources) pq.push({0, s});
    stats st;
    while (!pq.empty()) {
        const auto [d, v] = pq.top();
        pq.pop();
        if (d != dist[v].load(std::memory_order_relaxed)) continue;   // stale entry
        ++st.processed;
        g.neighbours(v, [&](u32 u) {
            const u32 nd = d + weight(v, u);
            if (nd < dist[u].load(std::memory_order_relaxed)) {
                dist[u].store(nd, std::memory_order_relaxed);
                pq.push({nd, u});
            }
        });
    }
    st.rounds = 1;
    return st;
}

}  // namespace

int main(int argc, char** argv) {
    using namespace wl;
    args a(argc, argv);
    const std::string impl = a.str("impl", "index_set_par");
    const std::uint64_t target = a.count("n", 10'000'000);
    const double keep = a.num("keep", 0.6);
    const std::uint64_t seed = a.count("seed", 1);

    // One source per `spacing` vertices: 10k (default) gives wide fronts and few rounds; 1M
    // gives narrow fronts over many rounds, where scanning all of a bitmap each round is waste.
    const std::uint64_t spacing = a.count("spacing", 10'000);
    report rep("worklist", spacing == 10'000 ? impl : impl + "_sparse", target);
    rep.info("spacing", double(spacing));
    timer t;
    const graph g = make_graph(target, keep, seed);
    rep.info("build_graph_s", t.seconds());
    rep.info("vertices", double(g.n()));
    rep.metric("graph_mb", double(g.off.capacity() * 8 + g.adj.capacity() * 4) / 1048576.0, "MiB");

    std::vector<u32> sources;
    {
        rng r(seed + 11);
        const std::size_t k = std::max<std::size_t>(1, g.n() / spacing);
        index_set chosen(g.n());
        while (sources.size() < k) {
            const u32 v = r.below(u32(g.n()));
            if (!chosen.contains(v)) { chosen.insert(v); sources.push_back(v); }
        }
    }
    rep.info("sources", double(sources.size()));

    dist_t dist(g.n());
    for (auto& d : dist) d.store(kInf, std::memory_order_relaxed);
    for (u32 s : sources) dist[s].store(0, std::memory_order_relaxed);

    std::function<stats(const graph&, dist_t&, const std::vector<u32>&)> fn;
    if (impl == "dijkstra_seq") fn = run_dijkstra;
#ifdef WL_HAVE_TBB
    else if (impl == "index_set_par") fn = run_index_set;
    else if (impl == "atomic_flags_vectors") fn = run_flags_vectors;
    else if (impl == "atomic_flags_scan") fn = run_flags_scan;
#endif
    else {
        std::fprintf(stderr, "worklist: unknown implementation '%s'\n", impl.c_str());
        return 1;
    }

    reset_peak_rss();
    const std::int64_t rss0 = rss_bytes();
    t.reset();
    const stats st = fn(g, dist, sources);
    const double s = t.seconds();
    const std::int64_t work = peak_rss_bytes() - rss0;

    // Exact check of the shortest-path distances.
    std::uint64_t reached = 0, checksum = 0;
    for (u32 v = 0; v < g.n(); ++v) {
        const u32 dv = dist[v].load(std::memory_order_relaxed);
        if (dv == kInf) continue;
        ++reached;
        checksum += dv;
        bool tight = dv == 0;
        g.neighbours(v, [&](u32 u) {
            const u32 du = dist[u].load(std::memory_order_relaxed);
            WL_CHECK(du != kInf);                              // a neighbour of a reached vertex is reached
            WL_CHECK(du <= dv + weight(v, u));                 // no edge shortens a distance
            if (du + weight(v, u) == dv) tight = true;         // some neighbour gives this distance
        });
        WL_CHECK(tight);
    }
    for (u32 src : sources) WL_CHECK(dist[src].load() == 0);

    rep.metric("solve_s", s, "s");
    rep.metric("solve_ns_per_vertex", s * 1e9 / double(reached), "ns");
    rep.metric("work_peak_mb", double(work) / 1048576.0, "MiB");
    rep.info("rounds", double(st.rounds));
    rep.info("processed", double(st.processed));
    rep.info("reached", double(reached));
    rep.info("dist_checksum", double(checksum));
    rep.print();
}
