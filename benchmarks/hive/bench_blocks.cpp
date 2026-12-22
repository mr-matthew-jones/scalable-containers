// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Plain iteration against h.blocks(), h.blockwise_elements(), h.for_each(f), erase_if(h, pred),
// parallel_for_each(h, f) and std::for_each(std::execution::par, ...), for each hive layout, at 10M elements with 100%, 50% or 10% occupancy
// (0%, 50% or 90% erased).
// Times are ns per live element.
//
// Google Benchmark, needs oneTBB; build the CMake target hive_bench_blocks (configure with
// -DMMJ_BUILD_BENCHMARKS=ON) and run it. Each benchmark is named by its metric,
//   hive.blocks.<layout>.<occupancy>pct_occupancy.<loop>
// (see ../gbench.hpp).
#include "hive/hive.hpp"
#include "hive/hive_simple.hpp"
#include "hive/hive_parallel.hpp"
#include "../gbench.hpp"
#include "../shared_fixture.hpp"

#include <algorithm>
#include <execution>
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

// Heavier work (about 50 ns serial): shows the parallel speedup.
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
    // Flattened by the standard library, and with each block's own for_each.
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
    // The same loop over the flattened range, the table it builds included.
    add("elements", [](state&, H& h) {
        double sum = 0;
        for (double x : h.blockwise_elements()) sum += x;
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
#ifdef __cpp_lib_execution
    // The standard parallel for_each over blockwise_elements(). libstdc++ steps through each
    // thread's share with ++ for par, and with it[n] for par_unseq.
    add("std_par_cheap", [](state&, H& h) {
        auto r = h.blockwise_elements();
        std::for_each(std::execution::par, r.begin(), r.end(), [](double& x) { x += 1.0; });
    });
    add("std_par_unseq_cheap", [](state&, H& h) {
        auto r = h.blockwise_elements();
        std::for_each(std::execution::par_unseq, r.begin(), r.end(), [](double& x) { x += 1.0; });
    });
    add("std_par_heavy", [](state&, H& h) {
        auto r = h.blockwise_elements();
        std::for_each(std::execution::par, r.begin(), r.end(), heavy);
    });
#endif
}

const bool registered = [] {
    for (int pct : {0, 50, 90}) {
        register_layout<hive<double>>("bitmap", pct);
        using skipfield = hive<double, std::allocator<double>, hive_layout::skipfield>;
        register_layout<skipfield>("skipfield", pct);
        register_layout<hive_simple<double>>("simple", pct);
    }
    return true;
}();

}  // namespace

BENCHMARK_MAIN();
