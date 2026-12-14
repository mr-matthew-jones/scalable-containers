// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// parallel_for_each(h, f) for every hive layout and hive_simple, with real oneTBB.
#include "hive/hive.hpp"
#include "hive/hive_simple.hpp"
#include "hive/hive_parallel.hpp"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <random>

using namespace mmj::containers;
static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

template <class H>
void run(const char* name) {
    for (int n : {0, 1, 7, 1000, 200000}) {
        H h;
        std::mt19937 r(n);
        for (int i = 0; i < n; ++i) h.insert(i);
        for (auto it = h.begin(); it != h.end();) it = (r() % 3 == 0) ? h.erase(it) : std::next(it);
        long long expect = 0;
        for (int x : h) expect += x;

        std::atomic<long long> sum{0};
        std::atomic<std::size_t> count{0};
        parallel_for_each(h, [&](int& x) { sum += x; ++count; x = -x; });  // may modify
        CHECK(count == h.size());
        CHECK(sum == expect);
        long long after = 0;
        for (int x : h) after += x;
        CHECK(after == -expect);

        const H& ch = h;
        std::atomic<long long> csum{0};
        parallel_for_each(ch, [&](const int& x) { csum += x; });
        CHECK(csum == -expect);
    }
    std::printf("%s: %s\n", name, failures ? "FAILED" : "ok");
}

int main() {
    run<hive<int, hive_layout::bitmap>>("hive_bitmap");
    run<hive<int, hive_layout::skipfield>>("hive_skipfield");
    run<hive_simple<int>>("hive_simple");
    if (failures) { std::printf("%d failures\n", failures); return EXIT_FAILURE; }
    std::printf("hive parallel_for_each: all tests passed\n");
}
