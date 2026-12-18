// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Erasure sweep: iteration cost per live element for hive_skipfield and hive_bitmap, as a plain
// range-for loop and through for_each(h, f), with 0..95% of 1M 8-byte elements erased at random.
// Prints CSV (results.csv); plot.py draws chart.svg from it. Not a Google Benchmark program: it
// times each case 25 times, three rounds interleaved across layouts, and keeps the best.
//
//   cmake --build --preset bench --target hive_bench_erasure_sweep
//   build/bench/benchmarks/hive_bench_erasure_sweep > benchmarks/hive/erasure_sweep/results.csv
//   python3 benchmarks/hive/erasure_sweep/plot.py
#include "hive/hive.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <random>
namespace mc = mmj::containers;
struct E { long v; explicit E(long x) : v(x) {} };
template <class H> H make(std::size_t n, int pct) {
    H h; for (std::size_t i = 0; i < n; ++i) h.insert(E(long(i)));
    std::mt19937 rng(7);
    for (auto it = h.begin(); it != h.end();) it = int(rng() % 100) < pct ? h.erase(it) : std::next(it);
    return h;
}
template <class F> double best(F f) {
    double b = 1e30;
    for (int r = 0; r < 25; ++r) {
        auto t0 = std::chrono::steady_clock::now(); f();
        b = std::min(b, std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count());
    }
    return b;
}
volatile long sink;
template <class H> void row(int pct, double& loop, double& each) {
    H h = make<H>(1000000, pct);
    const double n = double(h.size());
    loop = best([&] { long s = 0; for (auto& x : h) s += x.v; sink = s; }) / n;
    each = best([&] { long s = 0; mc::for_each(h, [&](const E& x) { s += x.v; }); sink = s; }) / n;
}
int main() {
    std::printf("erased_pct,skipfield_loop,skipfield_for_each,bitmap_loop,bitmap_for_each\n");
    for (int pct : {0, 10, 20, 30, 40, 50, 60, 70, 80, 90, 95}) {
        double a = 1e30, b = 1e30, c = 1e30, d = 1e30;
        for (int rep = 0; rep < 3; ++rep) {  // interleave, keep the best of each
            double x, y;
            row<mc::detail::hive_skipfield<E, std::allocator<E>>>(pct, x, y); a = std::min(a, x); b = std::min(b, y);
            row<mc::detail::hive_bitmap<E, std::allocator<E>>>(pct, x, y); c = std::min(c, x); d = std::min(d, y);
        }
        std::printf("%d,%.3f,%.3f,%.3f,%.3f\n", pct, a, b, c, d);
        std::fflush(stdout);
    }
}
