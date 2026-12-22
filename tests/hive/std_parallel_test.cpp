// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// h.blockwise_elements() under the standard parallel algorithms, for every hive layout and
// hive_simple. With libstdc++ they run on oneTBB. Libraries without them skip the tests.
#include "hive/hive.hpp"
#include "hive/hive_simple.hpp"
#include <gtest/gtest.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <execution>
#include <mutex>
#include <numeric>
#include <random>
#include <set>
#include <thread>
#include <vector>

using namespace mmj::containers;

#ifdef __cpp_lib_execution

template <class H>
H with_holes(int n, unsigned percent_erased) {
    H h;
    std::mt19937 r(static_cast<unsigned>(n));
    for (int i = 0; i < n; ++i) h.insert(i);
    for (auto it = h.begin(); it != h.end();) it = (r() % 100 < percent_erased) ? h.erase(it) : std::next(it);
    return h;
}

template <class H>
void visits_each_once() {
    for (int n : {0, 1, 7, 1000, 200000}) {
        for (unsigned percent : {0u, 33u, 90u}) {
            SCOPED_TRACE(::testing::Message() << n << " elements, " << percent << "% erased");
            H h = with_holes<H>(n, percent);
            const std::vector<int> before(h.begin(), h.end());
            auto add = [](int& x) { x += 1; };

            std::for_each(std::execution::par_unseq, h.blockwise_elements().begin(),
                          h.blockwise_elements().end(), add);
            auto r = h.blockwise_elements();
            std::for_each(std::execution::par, r.begin(), r.end(), add);

            std::vector<int> after(before.size());
            const H& ch = h;
            auto cr = ch.blockwise_elements();
            std::transform(std::execution::par_unseq, cr.begin(), cr.end(), after.begin(),
                           [](const int& x) { return x - 2; });
            EXPECT_EQ(after, before);
            EXPECT_EQ(std::transform_reduce(std::execution::par, cr.begin(), cr.end(), 0LL, std::plus<>{},
                                            [](const int& x) { return (long long)x - 2; }),
                      std::accumulate(before.begin(), before.end(), 0LL));
        }
    }
}

TEST(HiveStdParallel, Bitmap) { visits_each_once<hive<int>>(); }
TEST(HiveStdParallel, Skipfield) {
    visits_each_once<hive<int, std::allocator<int>, hive_layout::skipfield>>();
}
TEST(HiveStdParallel, Simple) { visits_each_once<hive_simple<int>>(); }

// More than one thread takes part, which is the point of the range: with iterators that are not
// random access, libstdc++ runs the loop on the calling thread alone.
TEST(HiveStdParallel, UsesSeveralThreads) {
    if (std::thread::hardware_concurrency() < 2) GTEST_SKIP() << "one hardware thread";
    hive<int> h = with_holes<hive<int>>(2000, 0);
    std::mutex m;
    std::set<std::thread::id> threads;
    auto r = h.blockwise_elements();
    std::for_each(std::execution::par, r.begin(), r.end(), [&](int&) {
        std::this_thread::sleep_for(std::chrono::microseconds(100));
        std::lock_guard lock(m);
        threads.insert(std::this_thread::get_id());
    });
    EXPECT_GT(threads.size(), 1u);
}

// Threads may index one shared const iterator.
TEST(HiveStdParallel, SharedIteratorIndexing) {
    hive<int> h = with_holes<hive<int>>(20000, 40);
    auto r = h.blockwise_elements();
    const auto first = r.begin();
    const std::vector<int> expect(h.begin(), h.end());
    std::atomic<int> wrong{0};
    std::vector<std::thread> ts;
    for (std::size_t t = 0; t < 4; ++t) {
        ts.emplace_back([&, t] {
            for (std::size_t i = t; i < expect.size(); i += 4) wrong += first[std::ptrdiff_t(i)] != expect[i];
        });
    }
    for (auto& t : ts) t.join();
    EXPECT_EQ(wrong.load(), 0);
}

#else
TEST(HiveStdParallel, NotAvailable) { GTEST_SKIP() << "no parallel algorithms in this standard library"; }
#endif
