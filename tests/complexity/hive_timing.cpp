// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
//
// Timing-ratio check for the one hive guarantee that cannot be counted from outside: ++ skips
// erased elements in constant time ([hive.overview]: "Erasures use unspecified techniques of
// constant time complexity to identify the memory locations of erased elements, which are
// subsequently skipped during iteration"). hive_complexity.cpp counts the block links ++
// follows; this measures the work inside a block, which reads skipfield entries or bitmap words.
//
// Not a CTest test, and not run in CI: timings depend on the machine and its load. Build and run
// it by hand, in a Release build:
//   cmake --build <dir> --target complexity.hive_timing && <dir>/tests/complexity/complexity.hive_timing
//
// It keeps the slot count fixed (kSlots, small enough to stay in cache, so that memory speed
// does not swamp the result) and spaces the live elements g slots apart, for g from 1 (dense) to
// 4096, then times many traversals and reports nanoseconds per ++. If skipping cost time in
// proportion to the slots skipped, the time per step would grow like g. Constant time per step
// means it stays within a fixed multiple of the time at g = 2, where every step skips one slot.
// (Not of the dense time: a dense traversal takes a faster path, 0.7 ns per step for the
// skipfield layout.) The check allows max(MMJ_TIMING_RATIO, g / 16) times the g = 2 time
// (MMJ_TIMING_RATIO defaults to 4): generous, because a sparse step still touches a new cache
// line, and because the bitmap layout scans up to 64 words of a 4096-slot block, a bounded cost
// that is not 1.
#include <mmj/containers/hive.hpp>
#include <mmj/containers/hive/simple.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

namespace mc = mmj::containers;

double limit() {
    const char* s = std::getenv("MMJ_TIMING_RATIO");
    return s ? std::atof(s) : 4.0;
}

constexpr std::size_t kSlots = std::size_t(1) << 16;  // 512 KiB of 8-byte elements

// A hive of kSlots slots in which every g-th is live (slots 0, g, 2g, ...), the rest erased.
template <class H>
H build(std::size_t g) {
    H h;
    for (std::size_t i = 0; i < kSlots; ++i) h.insert(std::int64_t(i));
    for (auto it = h.begin(); it != h.end();) it = std::size_t(*it) % g == 0 ? std::next(it) : h.erase(it);
    return h;
}

// Best of several samples, each repeating the traversal for at least ~2 ms, in ns per ++.
template <class H>
double ns_per_step(const H& h) {
    using clock = std::chrono::steady_clock;
    const std::size_t reps = std::max<std::size_t>(1, (std::size_t(1) << 20) / h.size());
    double best = 1e300;
    for (int sample = 0; sample < 7; ++sample) {
        std::int64_t sum = 0;
        const auto t0 = clock::now();
        for (std::size_t r = 0; r < reps; ++r)
            for (auto it = h.begin(), e = h.end(); it != e; ++it) sum += *it;
        const auto t1 = clock::now();
        volatile std::int64_t sink = sum;
        (void)sink;
        best = std::min(best, std::chrono::duration<double, std::nano>(t1 - t0).count());
    }
    return best / double(reps * h.size());
}

template <class H>
void check(const char* hive_name) {
    double base = 0;
    for (std::size_t g : {1, 2, 16, 256, 4096}) {
        const H h = build<H>(g);
        const double t = ns_per_step(h);
        if (g == 1) {
            std::printf("  %-10s dense:                    %7.2f ns per ++\n", hive_name, t);
            continue;
        }
        if (g == 2) base = t;
        const double allowed = std::max(limit(), double(g) / 16);
        std::printf("  %-10s every %4zu-th slot live: %7.2f ns per ++   %6.2f x every 2nd (allowed %.0f x;"
                    " linear skipping would be %zu x)\n",
                    hive_name, g, t, t / base, allowed, g / 2);
        EXPECT_LT(t / base, allowed) << hive_name << ", every " << g << "-th slot live";
    }
}

TEST(HiveTiming, IncrementConstantSimple) { check<mc::hive_simple<std::int64_t>>("simple"); }
TEST(HiveTiming, IncrementConstantBitmap) { check<mc::hive<std::int64_t>>("bitmap"); }
TEST(HiveTiming, IncrementConstantSkipfield) { check<mc::hive<std::int64_t, std::allocator<std::int64_t>, mc::hive_layout::skipfield>>("skipfield"); }

}  // namespace
