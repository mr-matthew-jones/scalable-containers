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
// Google Benchmark; build the CMake target examples_bench (configure with
// -DMMJ_BUILD_BENCHMARKS=ON) and run it, or python3 tools/bench/run_benchmarks.py --only examples.
// Without oneTBB, the build uses the sequential stand-in, so the parallel number is then a
// one-thread number. Each benchmark is named by its metric (see ../gbench.hpp), in ms per run.
#define main sieve_example_main
#include "../../examples/index_set/sieve.cpp"
#undef main
#define main independent_set_example_main
#include "../../examples/index_set/independent_set.cpp"
#undef main

#include "../gbench.hpp"

#include <vector>

namespace {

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

constexpr std::uint32_t SIEVE_N = 100'000'000;  // 5,761,455 primes
constexpr std::uint32_t VERTICES = 10'000'000;

template <class F>
void sieve_bench(benchmark::State& s, F count_primes) {
    for (auto _ : s) {
        const std::size_t primes = count_primes();
        if (primes != 5'761'455) s.SkipWithError("wrong prime count");
    }
    mmj_bench::per_op_each(s, 1);
}

struct mis_input {
    Graph g = random_graph(VERTICES, 4, 1);
    index_set everyone{VERTICES};
    mis_input() {
        for (std::uint32_t v = 0; v < VERTICES; ++v) everyone.insert(v);
    }
};
const mis_input& graph() {
    static const mis_input in;
    return in;
}

const bool registered = [] {
    using benchmark::kMillisecond;
    mmj_bench::reg("examples.sieve.100M.index_set", [](benchmark::State& s) {
        sieve_bench(s, [] { return sieve(SIEVE_N).size(); });
    }, 3)->Unit(kMillisecond);
    mmj_bench::reg("examples.sieve.100M.vector_bool", [](benchmark::State& s) {
        sieve_bench(s, [] { return sieve_vector_bool(SIEVE_N); });
    }, 3)->Unit(kMillisecond);
    mmj_bench::reg("examples.mis.10M.index_set_par", [](benchmark::State& s) {
        const mis_input& in = graph();
        for (auto _ : s) mmj_bench::keep(maximal_independent_set(in.g, in.everyone.clone()).size());
        mmj_bench::per_op_each(s, 1);
    }, 3)->Unit(kMillisecond);
    mmj_bench::reg("examples.mis.10M.greedy_vector_bool", [](benchmark::State& s) {
        const mis_input& in = graph();
        for (auto _ : s) mmj_bench::keep(greedy_mis(in.g));
        mmj_bench::per_op_each(s, 1);
    }, 3)->Unit(kMillisecond);
    return true;
}();

}  // namespace

BENCHMARK_MAIN();
