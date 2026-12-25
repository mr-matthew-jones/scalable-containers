// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// selection: a sparse selection on a 100M+ vertex mesh, marked by many threads at once, combined
// with other sets, and iterated. Suits index_set well: concurrent inserts with duplicates,
// lazy set algebra, and iteration that touches only the members.
//
// On the mesh graph of graph_gen.hpp (vertices numbered patch by patch, so a selected region is a
// few runs of nearby numbers), one "frame" of a selection tool or a solver restricted to a region:
//
//   mark    the user's selection (runs of 4,096 vertex numbers covering --frac of the mesh, 1% by
//           default) is grown by one ring on all threads: each selected vertex marks itself and
//           its neighbours, so most vertices are marked by several threads.
//   query   10 passes over (selected - locked) & visible, adding to a per-vertex value on all
//           threads. locked is 0.5% of the mesh in runs; visible is 75%, scattered.
//   clear   empty the selection for the next frame.
//
// Implementations (--impl), all on oneTBB:
//   index_set_par   selected, locked and visible are index_sets; mark with insert<concurrent>;
//                   query with parallel_for_each over the lazy expression (nothing is built);
//                   clear() in time proportional to the members.
//   atomic_bitmap   bitmaps of 64-bit words, marked with an atomic fetch_or; query and clear walk
//                   every word of the mesh.
//   byte_flags      one byte per vertex (plain relaxed atomic stores); query and clear walk every
//                   byte. 8x the memory of a bitmap.
//   sorted_vector   per-thread lists of marks, concatenated, sorted and deduplicated; the query
//                   result is built once with set_difference and a visible test, then iterated.
//                   locked is a sorted list, visible a bitmap.
//
// Usage: selection --impl=index_set_par --n=100M [--frac=0.01] [--seed=1]
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "graph_gen.hpp"
#include <mmj/containers/index_set.hpp>
#include "workload_common.hpp"

#ifndef WL_HAVE_TBB
int main() {
    std::fprintf(stderr, "selection: needs oneTBB (build with -DWL_HAVE_TBB)\n");
    return 3;
}
#else
#include <oneapi/tbb/blocked_range.h>
#include <oneapi/tbb/combinable.h>
#include <oneapi/tbb/enumerable_thread_specific.h>
#include <oneapi/tbb/parallel_for.h>
#include <oneapi/tbb/parallel_sort.h>
#include <mmj/containers/index_set/parallel.hpp>

namespace {

using wl::graph;
using wl::u32;
using mmj::containers::index_set;
using mmj::containers::concurrent;
constexpr int kPasses = 10;

// Runs of 4,096 numbers covering about `frac` of [0, n), sorted and disjoint.
std::vector<std::pair<u32, u32>> runs(std::size_t n, double frac, std::uint64_t seed) {
    wl::rng r(seed);
    const std::size_t len = 4096, slots = std::max<std::size_t>(1, n / len);
    const std::size_t want = std::max<std::size_t>(1, std::size_t(double(slots) * frac));
    std::vector<u32> pick(slots);
    for (u32 i = 0; i < slots; ++i) pick[i] = i;
    for (std::size_t k = 0; k < want; ++k) std::swap(pick[k], pick[k + r.below(u32(slots - k))]);
    pick.resize(want);
    std::sort(pick.begin(), pick.end());
    std::vector<std::pair<u32, u32>> out;
    for (u32 p : pick) out.push_back({u32(p * len), u32(std::min(n, (p + 1) * len))});
    return out;
}

inline bool visible(u32 v) { return (v * 0x9E3779B1u >> 30) != 0; }   // about 75%

// Calls f(v) on all threads for every v in the runs.
template <class F>
void for_runs(const std::vector<std::pair<u32, u32>>& rs, F&& f) {
    tbb::parallel_for(tbb::blocked_range<std::size_t>(0, rs.size(), 1), [&](auto r) {
        for (std::size_t i = r.begin(); i != r.end(); ++i)
            for (u32 v = rs[i].first; v < rs[i].second; ++v) f(v);
    });
}

struct timings { double mark = 0, query = 0, clear = 0; std::uint64_t members = 0; };

// ---- index_set ----
timings run_index_set(const graph& g, const std::vector<std::pair<u32, u32>>& sel,
                      const std::vector<std::pair<u32, u32>>& lock, std::vector<float>& data) {
    index_set selected(g.n()), locked(g.n()), vis(g.n());
    for (auto [a, b] : lock) for (u32 v = a; v < b; ++v) locked.insert(v);
    for (u32 v = 0; v < g.n(); ++v) if (visible(v)) vis.insert(v);
    timings t;
    wl::timer tm;
    for_runs(sel, [&](u32 v) {
        selected.insert<concurrent>(v);
        g.neighbours(v, [&](u32 u) { selected.insert<concurrent>(u); });
    });
    t.mark = tm.seconds();
    tm.reset();
    tbb::combinable<std::uint64_t> count(0);
    for (int p = 0; p < kPasses; ++p)
        mmj::containers::parallel_for_each((selected - locked) & vis, [&](u32 v) {
            data[v] += 1.0f;
            if (p == 0) ++count.local();
        });
    t.query = tm.seconds();
    t.members = count.combine(std::plus<>());
    tm.reset();
    selected.clear();
    t.clear = tm.seconds();
    WL_CHECK(selected.empty());
    return t;
}

// ---- atomic bitmap ----
timings run_bitmap(const graph& g, const std::vector<std::pair<u32, u32>>& sel,
                   const std::vector<std::pair<u32, u32>>& lock, std::vector<float>& data) {
    const std::size_t W = (g.n() + 63) / 64;
    std::vector<std::uint64_t> selected(W, 0), locked(W, 0), vis(W, 0);
    for (auto [a, b] : lock) for (u32 v = a; v < b; ++v) locked[v / 64] |= 1ull << (v % 64);
    for (u32 v = 0; v < g.n(); ++v) if (visible(v)) vis[v / 64] |= 1ull << (v % 64);
    auto mark = [&](u32 u) {
        std::atomic_ref<std::uint64_t> w(selected[u / 64]);
        const std::uint64_t m = 1ull << (u % 64);
        if (!(w.load(std::memory_order_relaxed) & m)) w.fetch_or(m, std::memory_order_relaxed);
    };
    timings t;
    wl::timer tm;
    for_runs(sel, [&](u32 v) { mark(v); g.neighbours(v, mark); });
    t.mark = tm.seconds();
    tm.reset();
    tbb::combinable<std::uint64_t> count(0);
    for (int p = 0; p < kPasses; ++p)
        tbb::parallel_for(tbb::blocked_range<std::size_t>(0, W, 1024), [&](auto r) {
            for (std::size_t w = r.begin(); w != r.end(); ++w)
                for (std::uint64_t m = selected[w] & ~locked[w] & vis[w]; m; m &= m - 1) {
                    data[w * 64 + std::countr_zero(m)] += 1.0f;
                    if (p == 0) ++count.local();
                }
        });
    t.query = tm.seconds();
    t.members = count.combine(std::plus<>());
    tm.reset();
    tbb::parallel_for(tbb::blocked_range<std::size_t>(0, W, 16384), [&](auto r) {
        std::memset(&selected[r.begin()], 0, (r.end() - r.begin()) * 8);
    });
    t.clear = tm.seconds();
    return t;
}

// ---- byte flags ----
timings run_bytes(const graph& g, const std::vector<std::pair<u32, u32>>& sel,
                  const std::vector<std::pair<u32, u32>>& lock, std::vector<float>& data) {
    const std::size_t n = g.n();
    std::vector<std::uint8_t> selected(n, 0), locked(n, 0), vis(n, 0);
    for (auto [a, b] : lock) for (u32 v = a; v < b; ++v) locked[v] = 1;
    for (u32 v = 0; v < n; ++v) vis[v] = visible(v);
    auto mark = [&](u32 u) { std::atomic_ref<std::uint8_t>(selected[u]).store(1, std::memory_order_relaxed); };
    timings t;
    wl::timer tm;
    for_runs(sel, [&](u32 v) { mark(v); g.neighbours(v, mark); });
    t.mark = tm.seconds();
    tm.reset();
    tbb::combinable<std::uint64_t> count(0);
    for (int p = 0; p < kPasses; ++p)
        tbb::parallel_for(tbb::blocked_range<std::size_t>(0, n, 65536), [&](auto r) {
            for (std::size_t v = r.begin(); v != r.end(); ++v)
                if (selected[v] & ~locked[v] & vis[v]) {
                    data[v] += 1.0f;
                    if (p == 0) ++count.local();
                }
        });
    t.query = tm.seconds();
    t.members = count.combine(std::plus<>());
    tm.reset();
    tbb::parallel_for(tbb::blocked_range<std::size_t>(0, n, 1 << 20), [&](auto r) {
        std::memset(&selected[r.begin()], 0, r.end() - r.begin());
    });
    t.clear = tm.seconds();
    return t;
}

// ---- sorted vectors ----
timings run_sorted(const graph& g, const std::vector<std::pair<u32, u32>>& sel,
                   const std::vector<std::pair<u32, u32>>& lock, std::vector<float>& data) {
    std::vector<u32> locked;
    for (auto [a, b] : lock) for (u32 v = a; v < b; ++v) locked.push_back(v);
    const std::size_t W = (g.n() + 63) / 64;
    std::vector<std::uint64_t> vis(W, 0);
    for (u32 v = 0; v < g.n(); ++v) if (visible(v)) vis[v / 64] |= 1ull << (v % 64);
    timings t;
    wl::timer tm;
    tbb::enumerable_thread_specific<std::vector<u32>> local;
    for_runs(sel, [&](u32 v) {
        auto& out = local.local();
        out.push_back(v);
        g.neighbours(v, [&](u32 u) { out.push_back(u); });
    });
    std::vector<u32> selected;
    for (auto& l : local) selected.insert(selected.end(), l.begin(), l.end());
    tbb::parallel_sort(selected.begin(), selected.end());
    selected.erase(std::unique(selected.begin(), selected.end()), selected.end());
    t.mark = tm.seconds();
    tm.reset();
    std::vector<u32> result;   // built once: (selected - locked) & visible
    std::set_difference(selected.begin(), selected.end(), locked.begin(), locked.end(), std::back_inserter(result));
    std::erase_if(result, [&](u32 v) { return !(vis[v / 64] >> (v % 64) & 1); });
    for (int p = 0; p < kPasses; ++p)
        tbb::parallel_for(tbb::blocked_range<std::size_t>(0, result.size(), 4096), [&](auto r) {
            for (std::size_t i = r.begin(); i != r.end(); ++i) data[result[i]] += 1.0f;
        });
    t.query = tm.seconds();
    t.members = result.size();
    tm.reset();
    selected.clear();
    selected.shrink_to_fit();
    t.clear = tm.seconds();
    return t;
}

}  // namespace

int main(int argc, char** argv) {
    using namespace wl;
    args a(argc, argv);
    const std::string impl = a.str("impl", "index_set_par");
    const std::uint64_t target = a.count("n", 10'000'000);
    const double frac = a.num("frac", 0.01);
    const std::uint64_t seed = a.count("seed", 1);
    std::string name = impl;
    if (frac != 0.01) {   // e.g. index_set_par_f10pct (no dots: metric names are dotted)
        char b[32];
        std::snprintf(b, sizeof b, "_f%gpct", frac * 100);
        for (char* c = b; *c; ++c) if (*c == '.') *c = 'p';
        name += b;
    }
    report rep("selection", name, target);
    timer tm;
    const graph g = make_graph(target, a.num("keep", 0.6), seed);
    rep.info("build_graph_s", tm.seconds());
    rep.info("vertices", double(g.n()));
    const auto sel = runs(g.n(), frac, seed + 1);
    const auto lock = runs(g.n(), 0.005, seed + 2);
    std::vector<float> data(g.n(), 0.0f);

    reset_peak_rss();
    const std::int64_t rss0 = rss_bytes();
    timings t;
    if (impl == "index_set_par") t = run_index_set(g, sel, lock, data);
    else if (impl == "atomic_bitmap") t = run_bitmap(g, sel, lock, data);
    else if (impl == "byte_flags") t = run_bytes(g, sel, lock, data);
    else if (impl == "sorted_vector") t = run_sorted(g, sel, lock, data);
    else {
        std::fprintf(stderr, "selection: unknown implementation '%s'\n", impl.c_str());
        return 1;
    }
    const std::int64_t work = peak_rss_bytes() - rss0;
    double sum = 0;
    for (float x : data) sum += x;
    WL_CHECK(sum == double(t.members) * kPasses);

    rep.metric("mark_ms", t.mark * 1e3, "ms");
    rep.metric("query_ms", t.query * 1e3, "ms");
    rep.metric("clear_ms", t.clear * 1e3, "ms");
    rep.metric("frame_ms", (t.mark + t.query + t.clear) * 1e3, "ms");
    rep.metric("work_peak_mb", double(work) / 1048576.0, "MiB");
    rep.info("members", double(t.members));
    rep.info("passes", double(kPasses));
    rep.print();
}
#endif
