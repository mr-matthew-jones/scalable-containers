// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Typical and worst-case timings of index_set's constant-time operations, at the largest
// capacity, 2^32 indices (6 levels, 512 MiB of bits), in ns per operation, plus set algebra and
// smaller capacities. Google Benchmark; build the CMake target index_set_bench (configure with
// -DMMJ_BUILD_BENCHMARKS=ON) and run it, e.g.
//
//   build/benchmarks/index_set_bench --benchmark_filter='index_set\.insert'
//
// Needs about 1.5 GB of memory. Each benchmark is named by its metric (see ../gbench.hpp).
#include <mmj/containers/index_set.hpp>
#include "../gbench.hpp"
#include "../shared_fixture.hpp"

#include <cstdint>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace mmj::containers;
using mmj_bench::keep;
using mmj_bench::per_op_each;
using mmj_bench::reg;

namespace {

constexpr std::size_t C = std::size_t(1) << 32;
constexpr std::uint32_t N = 100'000'000;

// ---- insert -----------------------------------------------------------------------------
void insert_sequential(benchmark::State& s) {
    index_set set(C);
    for (auto _ : s) {
        set.clear();
        for (std::uint32_t i = 0; i < N; ++i) set.insert(i);
    }
    per_op_each(s, N);
}
void insert_present(benchmark::State& s) {
    index_set set(C);
    for (std::uint32_t i = 0; i < N; ++i) set.insert(i);
    for (auto _ : s) {
        for (std::uint32_t i = 0; i < N; ++i) set.insert(i);
    }
    per_op_each(s, N);
}
// Random indices over the whole 2^32 range: nearly every insert lands in a cold, previously
// empty word, so it writes 2-3 levels and misses the cache.
void insert_random(benchmark::State& s) {
    const std::size_t K = 10'000'000;
    std::mt19937_64 rng(42);
    std::vector<std::uint32_t> idx(K);
    for (auto& v : idx) v = std::uint32_t(rng());
    index_set set(C);
    for (auto _ : s) {
        set.clear();
        for (auto v : idx) set.insert(v);
    }
    per_op_each(s, double(K));
}
// Structural worst case: every level's word is empty, so insert writes all 6 levels and erase
// clears them again. Lower words differ each round so they are cache-cold.
void insert_worst(benchmark::State& s) {
    std::mt19937_64 rng(42);
    index_set set(C);
    const int rounds = 20000;
    std::vector<std::uint32_t> base(rounds);
    for (auto& b : base) b = std::uint32_t(rng() % (std::uint64_t(1) << 18)) * 64;
    for (auto _ : s) {
        for (int r = 0; r < rounds; ++r) {
            for (std::uint64_t k = 0; k < 256; ++k) set.insert(std::uint32_t((k << 24) + base[r]));
            for (std::uint64_t k = 0; k < 256; ++k) set.erase(std::uint32_t((k << 24) + base[r]));
        }
    }
    per_op_each(s, double(rounds) * 256 * 2);
}
// insert<concurrent> from every hardware thread into one set (each thread its own stride).
void insert_concurrent(benchmark::State& s) {
    const unsigned T = std::max(2u, std::thread::hardware_concurrency());
    const std::uint32_t n = 10'000'000;
    index_set set(n);
    for (auto _ : s) {
        set.clear();
        std::vector<std::thread> threads;
        for (unsigned t = 0; t < T; ++t) {
            threads.emplace_back([&set, t, T] {
                for (std::uint32_t i = t; i < n; i += T) set.insert<concurrent>(i);
            });
        }
        for (auto& th : threads) th.join();
    }
    per_op_each(s, n);
}

// ---- lookup -----------------------------------------------------------------------------
// 100M random members over 2^32, shared by the contains benchmarks.
const index_set& random_100M() {
    return mmj_bench::shared<index_set>("random_100M", [] {
        std::mt19937_64 rng(42);
        index_set set(C);
        for (int i = 0; i < 100'000'000; ++i) set.insert(std::uint32_t(rng()));
        return set;
    });
}
void contains_random(benchmark::State& s) {
    const index_set& set = random_100M();
    const std::size_t K = 10'000'000;
    std::mt19937_64 rng(7);
    std::vector<std::uint32_t> q(K);
    for (auto& v : q) v = std::uint32_t(rng());
    for (auto _ : s) {
        std::uint64_t hits = 0;
        for (auto v : q) hits += set.contains(v);
        keep(hits);
    }
    per_op_each(s, double(K));
}
void contains_hot(benchmark::State& s) {
    const index_set& set = random_100M();
    const std::size_t K = 10'000'000;
    std::uint32_t local = 0;
    for (auto _ : s) {
        std::uint64_t hits = 0;
        for (std::size_t i = 0; i < K; ++i) hits += set.contains((local += 7) & 0xFFFFF);
        keep(hits);
    }
    per_op_each(s, double(K));
}
// lower_bound from random points: the "next member" query the iterator is built on.
void lower_bound_random(benchmark::State& s) {
    const index_set& set = random_100M();
    const std::size_t K = 10'000'000;
    std::mt19937_64 rng(9);
    std::vector<std::uint32_t> q(K);
    for (auto& v : q) v = std::uint32_t(rng());
    for (auto _ : s) {
        std::uint64_t sum = 0;
        for (auto v : q) {
            auto it = set.lower_bound(v);
            if (it != set.end()) sum += *it;
        }
        keep(sum);
    }
    per_op_each(s, double(K));
}

// ---- iteration --------------------------------------------------------------------------
const index_set& dense_100M() {
    return mmj_bench::shared<index_set>("dense_100M", [] {
        index_set set(C);
        for (std::uint32_t i = 0; i < N; ++i) set.insert(i);
        return set;
    });
}
void iterate_dense(benchmark::State& s) {
    const index_set& set = dense_100M();
    for (auto _ : s) {
        std::uint64_t sum = 0;
        for (std::uint32_t v : set) sum += v;
        keep(sum);
    }
    per_op_each(s, N);
}
void for_each_dense(benchmark::State& s) {
    const index_set& set = dense_100M();
    for (auto _ : s) {
        std::uint64_t sum = 0;
        set.for_each([&](std::uint32_t v) { sum += v; });
        keep(sum);
    }
    per_op_each(s, N);
}
// 1M random members over 2^32: about one member per 4,096 indices.
const index_set& sparse_1M() {
    return mmj_bench::shared<index_set>("sparse_1M", [] {
        std::mt19937_64 rng(43);
        index_set set(C);
        for (int i = 0; i < 1'000'000; ++i) set.insert(std::uint32_t(rng()));
        return set;
    });
}
void iterate_sparse(benchmark::State& s) {
    const index_set& set = sparse_1M();
    std::size_t n = 0;
    set.for_each([&](std::uint32_t) { ++n; });
    for (auto _ : s) {
        std::uint64_t sum = 0;
        for (std::uint32_t v : set) sum += v;
        keep(sum);
    }
    per_op_each(s, double(n));
}
// Structural worst case: members 2^24 apart, so every ++ climbs all 6 levels and descends
// again (the 11-word bound).
void iterate_worst(benchmark::State& s) {
    index_set set(C);
    for (std::uint64_t k = 0; k < 256; ++k) set.insert(std::uint32_t((k << 24) + 12345));
    for (auto _ : s) {
        std::uint64_t sum = 0;
        for (std::uint32_t v : set) sum += v;
        keep(sum);
    }
    per_op_each(s, 256);
}

// ---- per-block traversal: for_each_block(f) against a loop over blocks() ------------------
std::size_t block_count(const index_set& set) {
    std::size_t blocks = 0;
    set.for_each_block([&](index_set::block_t) { ++blocks; });
    return blocks;
}
template <const index_set& (*Make)()>
void blocks_callback(benchmark::State& s) {
    const index_set& set = Make();
    const std::size_t blocks = block_count(set);
    for (auto _ : s) {
        std::uint64_t sum = 0;
        set.for_each_block([&](index_set::block_t b) { sum += b.size(); });
        keep(sum);
    }
    per_op_each(s, double(blocks));
}
template <const index_set& (*Make)()>
void blocks_loop(benchmark::State& s) {
    const index_set& set = Make();
    const std::size_t blocks = block_count(set);
    for (auto _ : s) {
        std::uint64_t sum = 0;
        for (index_set::block_t b : set.blocks()) sum += b.size();
        keep(sum);
    }
    per_op_each(s, double(blocks));
}
// Two sets of 50M even indices; b also holds every 64th odd one. a & b: 100M words.
struct pair_of_sets {
    index_set a{C}, b{C};
};
const pair_of_sets& expr_pair() {
    return mmj_bench::shared<pair_of_sets>("expr_pair", [] {
        pair_of_sets p;
        for (std::uint32_t i = 0; i < 50'000'000; ++i) {
            p.a.insert(2 * i);
            p.b.insert(2 * i + (i % 64 == 0));
        }
        return p;
    });
}
void blocks_expr_callback(benchmark::State& s) {
    const auto& [a, b] = expr_pair();
    std::size_t blocks = 0;
    (a & b).for_each_block([&](index_set::block_t) { ++blocks; });
    for (auto _ : s) {
        std::uint64_t sum = 0;
        (a & b).for_each_block([&](index_set::block_t w) { sum += w.size(); });
        keep(sum);
    }
    per_op_each(s, double(blocks));
}
void blocks_expr_loop(benchmark::State& s) {
    const auto& [a, b] = expr_pair();
    std::size_t blocks = 0;
    (a & b).for_each_block([&](index_set::block_t) { ++blocks; });
    for (auto _ : s) {
        std::uint64_t sum = 0;
        for (index_set::block_t w : (a & b).blocks()) sum += w.size();
        keep(sum);
    }
    per_op_each(s, double(blocks));
}

// ---- set algebra (new coverage), per 64-index word of the operands -----------------------
// Lazy expressions are walked without building a set; to_set() materialises one; |= works in
// place. Both operands are 2^27 indices (2M words), half full in different patterns.
constexpr std::size_t ALG = std::size_t(1) << 27;
const pair_of_sets& algebra_pair() {
    return mmj_bench::shared<pair_of_sets>("algebra_pair", [] {
        pair_of_sets p{index_set(ALG), index_set(ALG)};
        for (std::uint32_t i = 0; i < ALG; i += 2) p.a.insert(i);
        for (std::uint32_t i = 0; i < ALG; i += 3) p.b.insert(i);
        return p;
    });
}
// Even and odd indices: disjoint, so (a & b).empty() cannot stop early.
const pair_of_sets& disjoint_pair() {
    return mmj_bench::shared<pair_of_sets>("disjoint_pair", [] {
        pair_of_sets p{index_set(ALG), index_set(ALG)};
        for (std::uint32_t i = 0; i < ALG; i += 2) p.a.insert(i);
        for (std::uint32_t i = 1; i < ALG; i += 2) p.b.insert(i);
        return p;
    });
}
template <int Op>
void algebra(benchmark::State& s) {
    const auto& [a, b] = Op == 3 ? disjoint_pair() : algebra_pair();
    for (auto _ : s) {
        std::uint64_t n = 0;
        if constexpr (Op == 0) {  // (a & b).for_each: lazy, nothing allocated
            (a & b).for_each([&](std::uint32_t) { ++n; });
        } else if constexpr (Op == 1) {  // (a - b).to_set(): materialise
            n = (a - b).to_set().empty();
        } else if constexpr (Op == 2) {  // a.clone() |= b: in place (includes the clone)
            index_set c = a.clone();
            c |= b;
            n = c.empty();
        } else {  // (a & b).empty() where nothing intersects: the query reads every word
            n = (a & b).empty();
        }
        keep(n);
    }
    per_op_each(s, double(ALG / 64));
}

// ---- small capacities (new coverage): the same set, cache-resident -----------------------
// insert every third index then iterate, at 4k, 64k and 1M indices: L1- to L2-sized.
void small_fill_iterate(benchmark::State& s, std::uint32_t n) {
    index_set set(n);
    for (auto _ : s) {
        set.clear();
        for (std::uint32_t i = 0; i < n; i += 3) set.insert(i);
        std::uint64_t sum = 0;
        for (std::uint32_t v : set) sum += v;
        keep(sum);
    }
    per_op_each(s, double(n / 3 + 1));
}

const bool registered = [] {
    reg("index_set.insert.sequential", insert_sequential);
    reg("index_set.insert.present", insert_present);
    reg("index_set.insert.random", insert_random);
    reg("index_set.insert.worst", insert_worst);
    reg("index_set.insert.concurrent_10M", insert_concurrent);
    reg("index_set.contains.random", contains_random);
    reg("index_set.contains.hot", contains_hot);
    reg("index_set.lower_bound.random", lower_bound_random);
    reg("index_set.iterate.dense", iterate_dense);
    reg("index_set.for_each.dense", for_each_dense);
    reg("index_set.iterate.sparse", iterate_sparse);
    reg("index_set.iterate.worst", iterate_worst);
    reg("index_set.blocks.dense.for_each_block", blocks_callback<dense_100M>);
    reg("index_set.blocks.dense.loop", blocks_loop<dense_100M>);
    reg("index_set.blocks.sparse.for_each_block", blocks_callback<sparse_1M>);
    reg("index_set.blocks.sparse.loop", blocks_loop<sparse_1M>);
    reg("index_set.blocks.expression.for_each_block", blocks_expr_callback);
    reg("index_set.blocks.expression.loop", blocks_expr_loop);
    reg("index_set.algebra.and_for_each", algebra<0>);
    reg("index_set.algebra.minus_to_set", algebra<1>);
    reg("index_set.algebra.clone_or_assign", algebra<2>);
    reg("index_set.algebra.and_empty", algebra<3>);
    for (auto [name, n] : {std::pair{"4k", 1u << 12}, {"64k", 1u << 16}, {"1M", 1u << 20}}) {
        reg(std::string("index_set.small.fill_iterate.") + name,
            [n](benchmark::State& s) { small_fill_iterate(s, n); });
    }
    return true;
}();

}  // namespace

BENCHMARK_MAIN();
