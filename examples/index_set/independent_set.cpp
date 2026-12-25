// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// A maximal independent set, found in parallel, and a graph colouring built from it.
//
// An independent set is a set of vertices with no edge between any two of them. It is maximal
// when no other vertex can join it. Luby's algorithm finds one in a few rounds, and every round
// is two parallel loops over sets of vertices:
//
//   1. Each undecided vertex looks at its undecided neighbours. If it beats all of them (it has
//      the highest priority), it joins the set. Two neighbours can never both win.
//   2. The winners and all their neighbours are now decided: remove them from the undecided set.
//
// Repeat until no vertex is undecided. Then colour the graph: an independent set can share one
// colour, so take one set, give it colour 0, find another among the rest, give it colour 1, ...
//
// index_set fits this well. Each set costs one bit per vertex. The threads mark winners with
// insert<concurrent>, which is lock-free, and a vertex marked twice is simply already a member.
// "What is still undecided" is a set difference, one word (64 vertices) at a time.
//
// parallel_for_each needs oneTBB. Two rules keep the threads apart: while threads call
// insert<concurrent> on a set, nothing else may touch that set, and the sets the threads only
// read are not changed until the loop ends.
#include <mmj/containers/index_set/parallel.hpp>
#include <cstdint>
#include <cstdio>
#include <random>
#include <utility>
#include <vector>

using namespace mmj::containers;

using Graph = std::vector<std::vector<std::uint32_t>>;   // the neighbours of each vertex

// A random graph: each vertex is joined to `links` others picked at random.
Graph random_graph(std::uint32_t vertices, int links, unsigned seed) {
    Graph g(vertices);
    std::mt19937 rng(seed);
    for (std::uint32_t v = 0; v < vertices; ++v)
        for (int k = 0; k < links; ++k) {
            std::uint32_t u = rng() % vertices;
            if (u == v) continue;
            g[v].push_back(u);
            g[u].push_back(v);
        }
    return g;
}

// A fixed, random-looking priority for each vertex. It is one-to-one, so there are no ties.
std::uint32_t priority(std::uint32_t v) {
    v ^= v >> 16; v *= 0x7feb352dU;
    v ^= v >> 15; v *= 0x846ca68bU;
    return v ^ (v >> 16);
}

// A maximal independent set of the graph, using only the vertices in `undecided` (the set is
// taken by value, since the algorithm empties it; index_set is move-only, so pass a clone()).
index_set maximal_independent_set(const Graph& g, index_set undecided) {
    index_set chosen(g.size());
    while (!undecided.empty()) {
        index_set winners(g.size()), decided(g.size());

        // 1. Vertices that beat every undecided neighbour win. (Threads read `undecided`.)
        parallel_for_each(undecided, [&](std::uint32_t v) {
            for (std::uint32_t u : g[v])
                if (undecided.contains(u) && priority(u) > priority(v))
                    return;                                  // a neighbour beats v
            winners.insert<concurrent>(v);
        });

        // 2. Winners and their neighbours are decided. (Threads read `winners`.)
        parallel_for_each(winners, [&](std::uint32_t v) {
            decided.insert<concurrent>(v);
            for (std::uint32_t u : g[v])
                decided.insert<concurrent>(u);               // duplicates are harmless
        });

        chosen |= winners;
        undecided -= decided;
    }
    return chosen;
}

int main() {
    const std::uint32_t n = 100'000;
    const Graph g = random_graph(n, 4, 1);                   // 8 neighbours per vertex on average

    index_set everyone(n);
    for (std::uint32_t v = 0; v < n; ++v) everyone.insert(v);

    // The independent set, and a check that it is one: no edge inside it, and every vertex
    // outside it has a neighbour inside it (otherwise it could have joined).
    const index_set mis = maximal_independent_set(g, everyone.clone());
    bool ok = true;
    for (std::uint32_t v = 0; v < n; ++v) {
        bool neighbourInSet = false;
        for (std::uint32_t u : g[v]) neighbourInSet |= mis.contains(u);
        ok &= mis.contains(v) ? !neighbourInSet : neighbourInSet;
    }
    std::printf("independent set: %zu of %u vertices, valid: %s\n", mis.size(), n, ok ? "yes" : "no");

    // Colouring: peel off one independent set per colour until every vertex has a colour.
    std::vector<int> colour(n, -1);
    index_set uncoloured = std::move(everyone);
    int colours = 0;
    while (!uncoloured.empty()) {
        const index_set layer = maximal_independent_set(g, uncoloured.clone());
        layer.for_each([&](std::uint32_t v) { colour[v] = colours; });
        uncoloured -= layer;
        ++colours;
    }

    bool proper = true;                                      // no edge joins two equal colours
    for (std::uint32_t v = 0; v < n; ++v)
        for (std::uint32_t u : g[v]) proper &= colour[u] != colour[v];
    std::printf("colouring: %d colours, proper: %s\n", colours, proper ? "yes" : "no");

    return ok && proper ? 0 : 1;                             // this example is also a test
}
