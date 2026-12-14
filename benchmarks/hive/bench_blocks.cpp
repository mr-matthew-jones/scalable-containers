// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Plain iteration against h.blocks() and parallel_for_each(h, f), for each hive layout.
// Build: g++ -std=c++20 -O2 -Iinclude benchmarks/hive/bench_blocks.cpp -ltbb   (needs oneTBB)
// Each result is also recorded as a named metric (see ../metrics.hpp).
#include "hive/hive.hpp"
#include "hive/hive_simple.hpp"
#include "hive/hive_parallel.hpp"
#include "../metrics.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <random>
#include <string>

using namespace mmj::containers;
using clk = std::chrono::steady_clock;

template <class Fn>
double best_ns_per_elem(Fn fn, std::size_t n) {
    double best = 1e30;
    for (int rep = 0; rep < 7; ++rep) {
        auto t0 = clk::now();
        fn();
        double ns = std::chrono::duration<double, std::nano>(clk::now() - t0).count() / double(n);
        if (ns < best) best = ns;
    }
    return best;
}

template <class H>
void run(const char* name, const char* key, std::size_t n, int erase_pct) {
    H h;
    for (std::size_t i = 0; i < n; ++i) h.insert(double(i));
    std::mt19937 r(1);
    for (auto it = h.begin(); it != h.end();) it = (int(r() % 100) < erase_pct) ? h.erase(it) : std::next(it);
    std::size_t live = h.size();
    volatile double sink;

    double plain = best_ns_per_elem([&] { double s = 0; for (double x : h) s += x; sink = s; }, live);
    double blk = best_ns_per_elem([&] {
        double s = 0;
        for (auto b : h.blocks()) for (double x : b) s += x;
        sink = s;
    }, live);
    // Cheap work per element: shows the overhead of handing out blocks.
    // The free for_each(h, f), and erase_if(h, pred) with a predicate that erases nothing:
    // the bitmap layout walks its bitmap words in both.
    double fe = best_ns_per_elem([&] { double s = 0; for_each(h, [&](double x) { s += x; }); sink = s; }, live);
    double ei = best_ns_per_elem([&] { erase_if(h, [](double x) { return x < -1.0; }); }, live);
    double par_cheap = best_ns_per_elem([&] { parallel_for_each(h, [](double& x) { x += 1.0; }); }, live);
    // Heavier work (about 50 ns serial): shows the speedup.
    auto heavy = [](double& x) { double y = x; for (int k = 0; k < 20; ++k) y = y * 1.0000001 + 0.5; x = y * 1e-30; };
    double ser_heavy = best_ns_per_elem([&] { for (double& x : h) heavy(x); }, live);
    double par_heavy = best_ns_per_elem([&] { parallel_for_each(h, heavy); }, live);
    (void)sink;
    std::printf("%-15s %9zu live, %2d%% erased: plain %.2f  blocks %.2f  for_each %.2f  erase_if scan %.2f  parallel(cheap) %.2f  "
                "serial(heavy) %.2f  parallel(heavy) %.2f ns/elem\n",
                name, live, erase_pct, plain, blk, fe, ei, par_cheap, ser_heavy, par_heavy);
    const std::string id = std::string("hive.blocks.") + key + "." + std::to_string(erase_pct) + "pct_erased.";
    mmj_bench::metric((id + "plain").c_str(), plain, "ns");
    mmj_bench::metric((id + "blocks").c_str(), blk, "ns");
    mmj_bench::metric((id + "for_each").c_str(), fe, "ns");
    mmj_bench::metric((id + "erase_if_scan").c_str(), ei, "ns");
    mmj_bench::metric((id + "parallel_cheap").c_str(), par_cheap, "ns");
    mmj_bench::metric((id + "serial_heavy").c_str(), ser_heavy, "ns");
    mmj_bench::metric((id + "parallel_heavy").c_str(), par_heavy, "ns");
}

int main() {
    for (int pct : {0, 50, 90}) {
        run<hive<double, hive_layout::bitmap>>("hive bitmap", "bitmap", 10'000'000, pct);
        run<hive<double, hive_layout::skipfield>>("hive skipfield", "skipfield", 10'000'000, pct);
        run<hive_simple<double>>("hive_simple", "simple", 10'000'000, pct);
    }
}
