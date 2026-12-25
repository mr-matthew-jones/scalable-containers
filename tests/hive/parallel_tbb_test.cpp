// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// parallel_for_each(h, f) for every hive layout and hive_simple, with real oneTBB.
#include <mmj/containers/hive.hpp>
#include <mmj/containers/hive/simple.hpp>
#include <mmj/containers/hive/parallel.hpp>
#include <gtest/gtest.h>
#include <atomic>
#include <random>

using namespace mmj::containers;

template <class H>
void run() {
    for (int n : {0, 1, 7, 1000, 200000}) {
        SCOPED_TRACE(::testing::Message() << n << " elements");
        H h;
        std::mt19937 r(n);
        for (int i = 0; i < n; ++i) h.insert(i);
        for (auto it = h.begin(); it != h.end();) it = (r() % 3 == 0) ? h.erase(it) : std::next(it);
        long long expect = 0;
        for (int x : h) expect += x;

        std::atomic<long long> sum{0};
        std::atomic<std::size_t> count{0};
        parallel_for_each(h, [&](int& x) { sum += x; ++count; x = -x; });  // may modify
        EXPECT_EQ(count.load(), h.size());
        EXPECT_EQ(sum.load(), expect);
        long long after = 0;
        for (int x : h) after += x;
        EXPECT_EQ(after, -expect);

        const H& ch = h;
        std::atomic<long long> csum{0};
        parallel_for_each(ch, [&](const int& x) { csum += x; });
        EXPECT_EQ(csum.load(), -expect);
    }
}

TEST(HiveParallelForEach, Bitmap) { run<hive<int>>(); }
TEST(HiveParallelForEach, Skipfield) {
    run<hive<int, std::allocator<int>, hive_layout::skipfield>>();
}
TEST(HiveParallelForEach, Simple) { run<hive_simple<int>>(); }
