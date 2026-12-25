// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Iteration cost against occupancy: a plain range-for loop and h.for_each(f), for both
// scalable hive layouts, at 5 to 100% occupancy (1M 8-byte elements inserted, then each erased
// with probability 100% - occupancy; 100% is a full, dense hive). Times are ns per live
// element. The docs draw these as a chart (the hive-occupancy block of tools/bench/fill_docs.py).
//
// Erase and insert against occupancy, on the same populations: 10,000 erasures of live elements
// picked at random and erased in random order through stored iterators, or 10,000 insertions,
// which refill erased slots while there are any (at 100% they start new blocks). Times are ns
// per operation; the docs draw them as a second chart (the hive-occupancy-ops block).
//
// Google Benchmark; build the CMake target hive_bench_occupancy (configure with
// -DMMJ_BUILD_BENCHMARKS=ON) and run it. Each benchmark is named by its metric,
//   hive.occupancy.<pct>pct.8B.<layout>.<loop>      loop = plain or for_each
//   hive.occupancy.<pct>pct.8B.<layout>.<op>        op = erase or insert
// (see ../gbench.hpp).
#include <mmj/containers/hive.hpp>
#include "../gbench.hpp"
#include "../shared_fixture.hpp"

#include <algorithm>
#include <random>
#include <vector>
#include <string>

namespace mc = mmj::containers;
using mmj_bench::keep;
using mmj_bench::per_op_each;
using mmj_bench::timed;
using state = benchmark::State;

namespace {

constexpr std::size_t N = 1'000'000;

struct E {
    explicit E(long x) : v(x) {}
    long v;
};

// N inserted, then each erased with probability 100% - live_pct.
template <class H>
void populate(H& h, int live_pct) {
    for (std::size_t i = 0; i < N; ++i) h.insert(E(long(i)));
    std::mt19937 r(7);
    for (auto it = h.begin(); it != h.end();) {
        it = int(r() % 100) >= live_pct ? h.erase(it) : std::next(it);
    }
}
template <class H>
const H& population(const char* key, int live_pct) {
    return mmj_bench::shared<H>(std::string(key) + std::to_string(live_pct), [live_pct] {
        H h;
        populate(h, live_pct);
        return h;
    });
}

// Operations per measurement for erase and insert: few enough that the occupancy barely moves
// (at 5%, 10,000 of the 50,000 live elements is the most it moves), so each point is the cost
// at that occupancy. The population is rebuilt for every iteration, outside the timing.
constexpr std::size_t OPS = 10'000;
constexpr int OP_ITERATIONS = 30;

template <class H>
void register_layout(const char* key, int pct) {
    const std::string id = "hive.occupancy." + std::to_string(pct) + "pct.8B." + key + ".";
    mmj_bench::reg(id + "plain", [key, pct](state& s) {
        const H& h = population<H>(key, pct);
        for (auto _ : s) {
            long sum = 0;
            for (const E& x : h) sum += x.v;
            keep(sum);
        }
        per_op_each(s, double(h.size()));
    });
    mmj_bench::reg(id + "for_each", [key, pct](state& s) {
        const H& h = population<H>(key, pct);
        for (auto _ : s) {
            long sum = 0;
            h.for_each([&](const E& x) { sum += x.v; });
            keep(sum);
        }
        per_op_each(s, double(h.size()));
    });
    mmj_bench::reg(id + "erase", [pct](state& s) {
        std::mt19937 r(42);
        std::size_t n = 0;  // the same every iteration, since the population is the same
        for (auto _ : s) {
            H h;
            populate(h, pct);
            std::vector<typename H::iterator> its;
            its.reserve(h.size());
            for (auto it = h.begin(); it != h.end(); ++it) its.push_back(it);
            std::shuffle(its.begin(), its.end(), r);
            its.resize(std::min(OPS, its.size() / 5));
            timed(s, [&] {
                for (auto it : its) h.erase(it);
            });
            keep(h.size());
            n = its.size();
        }
        per_op_each(s, double(n));
    }, 5, mmj_bench::clock::manual)->Iterations(OP_ITERATIONS);
    mmj_bench::reg(id + "insert", [pct](state& s) {
        for (auto _ : s) {
            H h;
            populate(h, pct);
            timed(s, [&] {
                for (std::size_t i = 0; i < OPS; ++i) h.insert(E(long(i)));
            });
            keep(h.size());
        }
        per_op_each(s, double(OPS));
    }, 5, mmj_bench::clock::manual)->Iterations(OP_ITERATIONS);
}

}  // namespace

int main(int argc, char** argv) {
    for (int pct : {5, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100}) {
        register_layout<mc::detail::hive_skipfield<E, std::allocator<E>>>("skipfield", pct);
        register_layout<mc::detail::hive_bitmap<E, std::allocator<E>>>("bitmap", pct);
    }
    benchmark::Initialize(&argc, argv);
    benchmark::RunSpecifiedBenchmarks();
    benchmark::Shutdown();
}
