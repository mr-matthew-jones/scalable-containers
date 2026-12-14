// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// graph_gen.hpp: the mesh graph shared by the graph workloads.
//
// The vertex graph of a triangle mesh with holes: a W x W triangular lattice where each vertex is
// kept with probability `keep`, so the mesh falls into one giant piece and many small ones, like
// a scene made of many shells. Vertices are numbered patch by patch, 64 x 64 patches in random
// order, as a mesh assembled from pieces would be. Adjacency in compressed rows (CSR). Each
// vertex has up to six neighbours. W is chosen so that about `target` vertices are kept.
#ifndef MMJ_WORKLOAD_GRAPH_GEN_HPP
#define MMJ_WORKLOAD_GRAPH_GEN_HPP

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "workload_common.hpp"

namespace wl {

using u32 = std::uint32_t;

struct graph {
    std::vector<std::uint64_t> off;   // CSR row offsets, n + 1
    std::vector<u32> adj;
    std::size_t n() const { return off.size() - 1; }
    template <class F> void neighbours(u32 v, F&& f) const {
        for (std::uint64_t e = off[v], end = off[v + 1]; e < end; ++e) f(adj[e]);
    }
};

inline graph make_graph(std::uint64_t target, double keep, std::uint64_t seed) {
    const std::uint64_t W = std::uint64_t(std::ceil(std::sqrt(double(target) / keep)));
    const std::uint64_t T = 64, tiles = (W + T - 1) / T;
    std::vector<u32> order(tiles * tiles);
    for (u32 i = 0; i < order.size(); ++i) order[i] = i;
    wl::rng r(seed);
    for (std::size_t k = order.size(); k > 1; --k) std::swap(order[k - 1], order[r.below(u32(k))]);
    auto kept = [&](std::uint64_t x, std::uint64_t y) {
        wl::rng h(seed * 0x9e3779b97f4a7c15ull ^ (y * W + x));
        return h.uniform() < keep;
    };
    // Number the kept sites patch by patch, then build the rows in the same order.
    constexpr u32 none = 0xFFFFFFFF;
    std::vector<u32> id(W * W, none);
    u32 n = 0;
    auto for_each_site = [&](auto&& f) {
        for (u32 t : order) {
            const std::uint64_t tx = t % tiles * T, ty = t / tiles * T;
            for (std::uint64_t y = ty; y < std::min(ty + T, W); ++y)
                for (std::uint64_t x = tx; x < std::min(tx + T, W); ++x) f(x, y);
        }
    };
    for_each_site([&](std::uint64_t x, std::uint64_t y) {
        if (kept(x, y)) { WL_CHECK(n < none); id[y * W + x] = n++; }
    });
    graph g;
    g.off.reserve(std::size_t(n) + 1);
    g.adj.reserve(std::size_t(n) * 6 * std::size_t(keep * 100) / 100 + 64);
    g.off.push_back(0);
    static constexpr int dx[6] = {1, -1, 0, 0, 1, -1}, dy[6] = {0, 0, 1, -1, -1, 1};
    for_each_site([&](std::uint64_t x, std::uint64_t y) {
        if (id[y * W + x] == none) return;
        for (int k = 0; k < 6; ++k) {
            const std::int64_t nx = std::int64_t(x) + dx[k], ny = std::int64_t(y) + dy[k];
            if (nx < 0 || ny < 0 || nx >= std::int64_t(W) || ny >= std::int64_t(W)) continue;
            const u32 u = id[std::uint64_t(ny) * W + std::uint64_t(nx)];
            if (u != none) g.adj.push_back(u);
        }
        g.off.push_back(g.adj.size());
    });
    return g;
}

}  // namespace wl

#endif  // MMJ_WORKLOAD_GRAPH_GEN_HPP
