// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// parallel_for_each and insert<concurrent> on real oneTBB threads. Built only when oneTBB is
// found. Checks that every member is visited exactly once, for sets and expressions at several
// grains, that maps get disjoint writes, and that concurrent inserts leave a valid set.
#include "index_map/index_map_parallel.hpp"  // also the index_set version

#include <oneapi/tbb/blocked_range.h>

#include <atomic>
#include <cstdio>
#include <random>
#include <vector>

using namespace mmj::containers;
// Short names for the two layouts with 32-bit keys.
template <class V> using dense_map  = mmj::containers::index_map<std::uint32_t, V, mmj::containers::index_map_layout::dense>;
template <class V> using packed_map = mmj::containers::index_map<std::uint32_t, V, mmj::containers::index_map_layout::packed>;

static int fails = 0;
#define CHECK(c)                                                  \
    do {                                                          \
        if (!(c)) {                                               \
            std::printf("FAIL line %d: %s\n", __LINE__, #c);      \
            ++fails;                                              \
        }                                                         \
    } while (0)

template <class M>
void map_run() {
    M w(50000);
    for (std::uint32_t k = 0; k < 50000; k += 5) {
        w[k] = k;
    }
    parallel_for_each(w, [](std::uint32_t k, double& v) { v = v * 2 + (k % 2); });

    const M& cw = w;
    std::atomic<long long> sum{0};
    std::atomic<long long> count{0};
    parallel_for_each(cw, [&](std::uint32_t, const double& v) {
        sum += static_cast<long long>(v);
        ++count;
    });
    CHECK(sum == 499955000LL);
    CHECK(count == 10000);
    for (std::uint32_t k = 0; k < 50000; k += 5) {
        CHECK(w.at(k) == k * 2.0 + (k % 2));
    }
}

void expression_runs() {
    std::mt19937 rng(1);
    for (int trial = 0; trial < 20; ++trial) {
        const std::uint32_t cap = 1u << (10 + trial % 12);
        index_set a(cap);
        index_set b(cap);
        for (std::uint32_t i = 0; i < cap / 3; ++i) {
            a.insert(rng() % cap);
            b.insert(rng() % cap);
        }
        for (std::size_t grain : {1, 4, 16, 1000}) {
            std::vector<std::atomic<int>> hits(cap);
            parallel_for_each(a - b, [&](std::uint32_t i) { hits[i] += 1; }, grain);
            parallel_for_each(a & b, [&](std::uint32_t i) { hits[i] += 10; }, grain);
            for (std::uint32_t i = 0; i < cap; ++i) {
                int want = 0;
                if (a.contains(i)) {
                    want = b.contains(i) ? 10 : 1;
                }
                if (hits[i] != want) {
                    CHECK(hits[i] == want);
                    break;
                }
            }
        }
    }
}

void concurrent_insert() {
    const std::uint32_t n = 1u << 22;
    index_set c(n);
    tbb::parallel_for(tbb::blocked_range<std::uint32_t>(0, n), [&](const auto& r) {
        for (auto i = r.begin(); i != r.end(); ++i) {
            if (i % 3 == 0) {
                c.insert<concurrent>(i);
            }
        }
    });
    CHECK(c.validate());
    long count = 0;
    c.for_each([&](std::uint32_t) { ++count; });
    CHECK(count == (n + 2) / 3);
}

int main() {
    map_run<dense_map<double>>();
    map_run<packed_map<double>>();
    expression_runs();
    concurrent_insert();
    std::printf("parallel (oneTBB): %s (%d failures)\n", fails ? "FAILED" : "all passed", fails);
    return fails != 0;
}
