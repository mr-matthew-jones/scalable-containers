// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Plain iteration against h.blocks() (as a nested loop, through std::views::join, and with each
// block's own for_each), h.for_each(f), erase_if(h, pred), parallel_for_each(h, f) and oneTBB's
// parallel_for_each over the hive's own iterators, for each hive layout, at 10M elements with
// 100%, 80%, 60%, 50%, 40%, 20% or 10% occupancy (the rest erased at random).
// Times are ns per live element.
//
// Google Benchmark, needs oneTBB; build the CMake target hive_bench_blocks (configure with
// -DMMJ_BUILD_BENCHMARKS=ON) and run it. Each benchmark is named by its metric,
//   hive.blocks.<layout>.<occupancy>pct_occupancy.<loop>
// (see ../gbench.hpp).
#include <mmj/containers/hive.hpp>
#include <mmj/containers/hive/simple.hpp>
#include <mmj/containers/hive/parallel.hpp>
#include "../gbench.hpp"
#include "../shared_fixture.hpp"

#include <tbb/parallel_for_each.h>

#include <random>
#include <ranges>
#include <string>
#include <typeinfo>

using namespace mmj::containers;
using mmj_bench::keep;
using mmj_bench::per_op_each;
using state = benchmark::State;

namespace {

constexpr std::size_t N = 10'000'000;

template <class H>
H& population(int erase_pct) {
    // Shared by every loop over the same layout and erase percentage. Some loops write the
    // elements (parallel_for_each adds 1, the heavy work rescales them): the timings do not
    // depend on the values.
    return const_cast<H&>(mmj_bench::shared<H>(
        std::string(typeid(H).name()) + std::to_string(erase_pct), [erase_pct] {
            H h;
            for (std::size_t i = 0; i < N; ++i) h.insert(double(i));
            std::mt19937 r(1);
            for (auto it = h.begin(); it != h.end();) {
                it = (int(r() % 100) < erase_pct) ? h.erase(it) : std::next(it);
            }
            return h;
        }));
}

// Heavier work (about 10 ns serial): shows the parallel speedup.
void heavy(double& x) {
    double y = x;
    for (int k = 0; k < 20; ++k) y = y * 1.0000001 + 0.5;
    x = y * 1e-30;
}

template <class H>
void register_layout(const char* key, int pct) {
    const std::string id =
        std::string("hive.blocks.") + key + "." + std::to_string(100 - pct) + "pct_occupancy.";
    auto add = [&](const char* loop, void (*f)(state&, H&)) {
        mmj_bench::reg(id + loop, [pct, f](state& s) {
            H& h = population<H>(pct);
            for (auto _ : s) f(s, h);
            per_op_each(s, double(h.size()));
        });
    };
    add("plain", [](state&, H& h) {
        double sum = 0;
        for (double x : h) sum += x;
        keep(sum);
    });
    add("blocks", [](state&, H& h) {
        double sum = 0;
        for (auto b : h.blocks()) {
            for (double x : b) sum += x;
        }
        keep(sum);
    });
    // The same blocks flattened by the standard library, and with each block's own for_each.
    add("blocks_join", [](state&, H& h) {
        double sum = 0;
        for (double x : h.blocks() | std::views::join) sum += x;
        keep(sum);
    });
    add("blocks_for_each", [](state&, H& h) {
        double sum = 0;
        for (auto b : h.blocks()) b.for_each([&](double x) { sum += x; });
        keep(sum);
    });
    // Cheap work per element: shows the overhead of handing out blocks. The free
    // h.for_each(f), and erase_if(h, pred) with a predicate that erases nothing: the bitmap
    // layout walks its bitmap words in both.
    add("for_each", [](state&, H& h) {
        double sum = 0;
        h.for_each([&](double x) { sum += x; });
        keep(sum);
    });
    add("erase_if_scan", [](state&, H& h) { erase_if(h, [](double x) { return x < -1.0; }); });
    add("parallel_cheap", [](state&, H& h) { parallel_for_each(h, [](double& x) { x += 1.0; }); });
    add("serial_heavy", [](state&, H& h) {
        for (double& x : h) heavy(x);
    });
    add("parallel_heavy", [](state&, H& h) { parallel_for_each(h, heavy); });
    // The same work without blocks: oneTBB can only step through the hive's iterators, handing
    // out a few elements at a time.
    add("parallel_iterators_heavy",
        [](state&, H& h) { tbb::parallel_for_each(h.begin(), h.end(), heavy); });
}

const bool registered = [] {
    for (int pct : {0, 20, 40, 50, 60, 80, 90}) {  // percent erased
        register_layout<hive<double>>("bitmap", pct);
        using skipfield = hive<double, std::allocator<double>, hive_layout::skipfield>;
        register_layout<skipfield>("skipfield", pct);
        register_layout<hive_simple<double>>("simple", pct);
    }
    return true;
}();

}  // namespace

BENCHMARK_MAIN();
