// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Times the index_set tutorial examples at a larger size, next to the simplest usual
// alternative. The examples stay free of timing code: this file includes them as they are,
// renaming each one's main(), and calls the very functions the tutorials explain.
//
//   examples.sieve.100M.index_set           sieve() from examples/index_set/sieve.cpp
//   examples.sieve.100M.vector_bool         the textbook sieve on std::vector<bool>
//   examples.mis.10M.index_set_par          maximal_independent_set() from
//                                           examples/index_set/independent_set.cpp (oneTBB)
//   examples.mis.10M.greedy_vector_bool     one sequential greedy pass with std::vector<bool>
//                                           (a different, equally valid, independent set)
//
// The hive tutorials (delaunay.cpp, entities.cpp) are not timed here: the large-scale workloads
// mesh_refine and particles in benchmarks/workloads measure the same patterns.
//
// Build the CMake target examples_bench and run it, or
// python3 tools/bench/run_benchmarks.py --only examples. Without oneTBB, the build uses the
// sequential stand-in, so the parallel number is then a one-thread number.
#include "../metrics.hpp"

#define main sieve_example_main
#include "../../examples/index_set/sieve.cpp"
#undef main
#define main independent_set_example_main
#include "../../examples/index_set/independent_set.cpp"
#undef main

#include <chrono>
#include <cstdio>
#include <vector>

namespace {

template <class F>
double time_ms(F&& f) {                    // best of three runs
    double best = 1e300;
    for (int run = 0; run < 3; ++run) {
        const auto t0 = std::chrono::steady_clock::now();
        f();
        const std::chrono::duration<double, std::milli> d = std::chrono::steady_clock::now() - t0;
        best = std::min(best, d.count());
    }
    return best;
}

void report(const char* id, double ms) {
    std::printf("%-42s %10.1f ms\n", id, ms);
    mmj_bench::metric(id, ms, "ms");
}

std::size_t sieve_vector_bool(std::uint32_t n) {
    std::vector<bool> composite(std::size_t(n) + 1);
    for (std::uint64_t p = 2; p * p <= n; ++p)
        if (!composite[p])
            for (std::uint64_t m = p * p; m <= n; m += p) composite[m] = true;
    std::size_t count = 0;
    for (std::uint32_t i = 2; i <= n; ++i) count += !composite[i];
    return count;
}

std::size_t greedy_mis(const Graph& g) {
    std::vector<bool> blocked(g.size());
    std::size_t count = 0;
    for (std::uint32_t v = 0; v < g.size(); ++v)
        if (!blocked[v]) {
            ++count;
            for (std::uint32_t u : g[v]) blocked[u] = true;
        }
    return count;
}

}  // namespace

int main() {
    const std::uint32_t n = 100'000'000;   // 5,761,455 primes
    std::size_t a = 0, b = 0;
    report("examples.sieve.100M.index_set", time_ms([&] { a = sieve(n).size(); }));
    report("examples.sieve.100M.vector_bool", time_ms([&] { b = sieve_vector_bool(n); }));
    if (a != 5'761'455 || b != a) {
        std::printf("wrong prime count: %zu, %zu\n", a, b);
        return 1;
    }

    const std::uint32_t vertices = 10'000'000;
    const Graph g = random_graph(vertices, 4, 1);
    index_set everyone(vertices);
    for (std::uint32_t v = 0; v < vertices; ++v) everyone.insert(v);
    std::size_t mis = 0, greedy = 0;
    report("examples.mis.10M.index_set_par",
           time_ms([&] { mis = maximal_independent_set(g, everyone.clone()).size(); }));
    report("examples.mis.10M.greedy_vector_bool", time_ms([&] { greedy = greedy_mis(g); }));
    std::printf("independent sets of %zu and %zu vertices\n", mis, greedy);
}
