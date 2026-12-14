// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Typical and worst-case timings of index_set's constant-time operations, at the largest
// capacity, 2^32 indices (6 levels, 512 MiB of bits). Prints one line per case, in ns per
// operation, best of 5 runs. Build with -O2; needs about 1 GB of memory.
//
//   g++ -std=c++20 -O2 -Iinclude benchmarks/index_set/bench_index_set.cpp -o /tmp/bench_index_set
//
// Each result is also recorded as a named metric (see ../metrics.hpp).
#include "index_set/index_set.hpp"
#include "../metrics.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

using namespace mmj::containers;
using Clock = std::chrono::steady_clock;

static volatile std::uint64_t sink;

template <class F>
double best_ns(int reps, std::size_t ops, F&& f) {
    double best = 1e300;
    for (int r = 0; r < reps; ++r) {
        auto t0 = Clock::now();
        f();
        double ns = std::chrono::duration<double, std::nano>(Clock::now() - t0).count() / double(ops);
        best = std::min(best, ns);
    }
    return best;
}

int main() {
    const std::size_t C = std::size_t(1) << 32;
    std::mt19937_64 rng(42);
    std::printf("capacity 2^32, %zu levels\n\n", index_set(C).levels());

    // ---- insert -----------------------------------------------------------------
    const std::uint32_t N = 100'000'000;
    {
        index_set s(C);
        double t = best_ns(5, N, [&] {
            s.clear();
            for (std::uint32_t i = 0; i < N; ++i) s.insert(i);
        });
        std::printf("insert, sequential (typical dense)          %6.2f ns\n", t);
        mmj_bench::metric("index_set.insert.sequential", t, "ns");
        t = best_ns(5, N, [&] {
            for (std::uint32_t i = 0; i < N; ++i) s.insert(i);
        });
        std::printf("insert, already present                     %6.2f ns\n", t);
        mmj_bench::metric("index_set.insert.present", t, "ns");
    }
    {
        // Random indices over the whole 2^32 range: nearly every insert lands in a cold,
        // previously empty word, so it writes 2-3 levels and misses the cache.
        const std::size_t K = 10'000'000;
        std::vector<std::uint32_t> idx(K);
        for (auto& v : idx) v = std::uint32_t(rng());
        index_set s(C);
        double t = best_ns(5, K, [&] {
            s.clear();
            for (auto v : idx) s.insert(v);
        });
        std::printf("insert, random over 2^32 (cache-cold)       %6.2f ns\n", t);
        mmj_bench::metric("index_set.insert.random", t, "ns");
    }
    {
        // Structural worst case: every level's word is empty, so insert writes all 6 levels
        // and erase clears them again. Lower words differ each round so they are cache-cold.
        index_set s(C);
        const int rounds = 20000;
        std::vector<std::uint32_t> base(rounds);
        for (auto& b : base) b = std::uint32_t(rng() % (std::uint64_t(1) << 18)) * 64;
        double t = best_ns(5, std::size_t(rounds) * 256 * 2, [&] {
            for (int r = 0; r < rounds; ++r) {
                for (std::uint64_t k = 0; k < 256; ++k) s.insert(std::uint32_t((k << 24) + base[r]));
                for (std::uint64_t k = 0; k < 256; ++k) s.erase(std::uint32_t((k << 24) + base[r]));
            }
        });
        std::printf("insert or erase, worst case (all 6 levels)  %6.2f ns\n\n", t);
        mmj_bench::metric("index_set.insert.worst", t, "ns");
    }

    // ---- lookup -----------------------------------------------------------------
    {
        index_set s(C);
        for (int i = 0; i < 100'000'000; ++i) s.insert(std::uint32_t(rng()));
        const std::size_t K = 10'000'000;
        std::vector<std::uint32_t> q(K);
        for (auto& v : q) v = std::uint32_t(rng());
        double t = best_ns(5, K, [&] {
            std::uint64_t hits = 0;
            for (auto v : q) hits += s.contains(v);
            sink = hits;
        });
        std::printf("contains, random over 2^32 (cache-cold)     %6.2f ns\n", t);
        mmj_bench::metric("index_set.contains.random", t, "ns");
        std::uint32_t local = 0;
        t = best_ns(5, K, [&] {
            std::uint64_t hits = 0;
            for (std::size_t i = 0; i < K; ++i) hits += s.contains((local += 7) & 0xFFFFF);
            sink = hits;
        });
        std::printf("contains, cache-hot region                  %6.2f ns\n\n", t);
        mmj_bench::metric("index_set.contains.hot", t, "ns");
    }

    // ---- iteration --------------------------------------------------------------
    {
        index_set s(C);
        for (std::uint32_t i = 0; i < N; ++i) s.insert(i);
        double t = best_ns(5, N, [&] {
            std::uint64_t sum = 0;
            for (std::uint32_t v : s) sum += v;
            sink = sum;
        });
        std::printf("iterator ++, dense (typical)                %6.2f ns\n", t);
        mmj_bench::metric("index_set.iterate.dense", t, "ns");
        t = best_ns(5, N, [&] {
            std::uint64_t sum = 0;
            s.for_each([&](std::uint32_t v) { sum += v; });
            sink = sum;
        });
        std::printf("for_each, dense                             %6.2f ns\n", t);
        mmj_bench::metric("index_set.for_each.dense", t, "ns");
    }
    {
        // 1M random members over 2^32: about one member per 4,096 indices.
        index_set s(C);
        for (int i = 0; i < 1'000'000; ++i) s.insert(std::uint32_t(rng()));
        std::size_t n = 0;
        s.for_each([&](std::uint32_t) { ++n; });
        double t = best_ns(5, n, [&] {
            std::uint64_t sum = 0;
            for (std::uint32_t v : s) sum += v;
            sink = sum;
        });
        std::printf("iterator ++, sparse random (1 in 4,096)     %6.2f ns\n", t);
        mmj_bench::metric("index_set.iterate.sparse", t, "ns");
    }
    {
        // Structural worst case: members 2^24 apart, so every ++ climbs all 6 levels and
        // descends again (the 11-word bound).
        index_set s(C);
        for (std::uint64_t k = 0; k < 256; ++k) s.insert(std::uint32_t((k << 24) + 12345));
        const int rounds = 20000;
        double t = best_ns(5, std::size_t(rounds) * 256, [&] {
            std::uint64_t sum = 0;
            for (int r = 0; r < rounds; ++r)
                for (std::uint32_t v : s) sum += v;
            sink = sum;
        });
        std::printf("iterator ++, worst case (11 words, cached)  %6.2f ns\n", t);
        mmj_bench::metric("index_set.iterate.worst", t, "ns");
    }

    // ---- per-block traversal: for_each_block(f) against a loop over blocks() --------------
    {
        std::printf("\nper-block traversal, ns per block (sum of popcounts):\n");
        auto run = [&](const char* name, const char* key, const index_set& s) {
            std::size_t blocks = 0;
            s.for_each_block([&](index_set::block_t) { ++blocks; });
            double cb = best_ns(5, blocks, [&] {
                std::uint64_t sum = 0;
                s.for_each_block([&](index_set::block_t b) { sum += b.size(); });
                sink = sum;
            });
            double lp = best_ns(5, blocks, [&] {
                std::uint64_t sum = 0;
                for (index_set::block_t b : s.blocks()) sum += b.size();
                sink = sum;
            });
            std::printf("  %-34s %9zu blocks   for_each_block %6.2f   loop %6.2f\n", name, blocks, cb, lp);
            std::string id = std::string("index_set.blocks.") + key;
            mmj_bench::metric((id + ".for_each_block").c_str(), cb, "ns");
            mmj_bench::metric((id + ".loop").c_str(), lp, "ns");
        };
        {
            index_set s(C);
            for (std::uint32_t i = 0; i < 100'000'000; ++i) s.insert(i);
            run("dense: 100M sequential members", "dense", s);
        }
        {
            index_set s(C);
            for (int i = 0; i < 1'000'000; ++i) s.insert(std::uint32_t(rng()));
            run("sparse: 1M random over 2^32", "sparse", s);
        }
        {
            index_set a(C), b(C);
            for (std::uint32_t i = 0; i < 50'000'000; ++i) { a.insert(2 * i); b.insert(2 * i + (i % 64 == 0)); }
            std::size_t blocks = 0;
            (a & b).for_each_block([&](index_set::block_t) { ++blocks; });
            double cb = best_ns(5, blocks, [&] {
                std::uint64_t sum = 0;
                (a & b).for_each_block([&](index_set::block_t w) { sum += w.size(); });
                sink = sum;
            });
            double lp = best_ns(5, blocks, [&] {
                std::uint64_t sum = 0;
                for (index_set::block_t w : (a & b).blocks()) sum += w.size();
                sink = sum;
            });
            std::printf("  %-34s %9zu blocks   for_each_block %6.2f   loop %6.2f\n", "expression a & b, 100M words", blocks, cb, lp);
            mmj_bench::metric("index_set.blocks.expression.for_each_block", cb, "ns");
            mmj_bench::metric("index_set.blocks.expression.loop", lp, "ns");
        }
    }
}
