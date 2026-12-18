// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Iteration cost against occupancy: a plain range-for loop and for_each(h, f), for both
// scalable hive layouts, at 5 to 100% occupancy (1M 8-byte elements inserted, then each erased
// with probability 100% - occupancy; 100% is a full, dense hive). Times are ns per live
// element. The docs draw these as a chart (the hive-occupancy block of tools/bench/fill_docs.py).
//
// Google Benchmark; build the CMake target hive_bench_occupancy (configure with
// -DMMJ_BUILD_BENCHMARKS=ON) and run it. Each benchmark is named by its metric,
//   hive.occupancy.<pct>pct.8B.<layout>.<loop>      loop = plain or for_each
// (see ../gbench.hpp).
#include "hive/hive.hpp"
#include "../gbench.hpp"
#include "../shared_fixture.hpp"

#include <random>
#include <string>

namespace mc = mmj::containers;
using mmj_bench::keep;
using mmj_bench::per_op_each;
using state = benchmark::State;

namespace {

constexpr std::size_t N = 1'000'000;

struct E {
    explicit E(long x) : v(x) {}
    long v;
};

template <class H>
const H& population(const char* key, int live_pct) {
    return mmj_bench::shared<H>(std::string(key) + std::to_string(live_pct), [live_pct] {
        H h;
        for (std::size_t i = 0; i < N; ++i) h.insert(E(long(i)));
        std::mt19937 r(7);
        for (auto it = h.begin(); it != h.end();) {
            it = int(r() % 100) >= live_pct ? h.erase(it) : std::next(it);
        }
        return h;
    });
}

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
            mc::for_each(h, [&](const E& x) { sum += x.v; });
            keep(sum);
        }
        per_op_each(s, double(h.size()));
    });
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
