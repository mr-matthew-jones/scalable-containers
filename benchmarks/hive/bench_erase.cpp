// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Erasing through stored pointers, for (T* p : dead) h.erase(h.get_iterator(p)): the loop that
// docs/proposal/hive-get-iterator.md is about. `dead` is every tenth element of a full hive, in
// random order. Times are ns per erasure, lookup and erasure together.
//
// get_iterator() finds the block in constant time in both layouts of hive (markers), in
// logarithmic time in hive_simple (a tree of blocks) and by searching the blocks in plf::hive.
// plf::hive's blocks hold at most 255 elements of 8 bytes but 8,192 of 16 bytes, so the two
// element sizes show the search with many small blocks and with fewer large ones.
//
// Every iteration builds a new hive, untimed, so each pointer is used once: a benchmark that
// looks the same few pointers up again and again finds their blocks already in cache.
//
// Google Benchmark; build the CMake target hive_bench_erase (configure with
// -DMMJ_BUILD_BENCHMARKS=ON, and -DMMJ_PLF_COMPARISON=ON for plf::hive) and run it. Each
// benchmark is named by its metric,
//   hive.erase_pointers.<size>_elements.<element size>.<layout>
// (see ../gbench.hpp). 100M elements need about 2.5 GB.
#include <mmj/containers/hive.hpp>
#include <mmj/containers/hive/simple.hpp>
#ifdef WITH_PLF
#include "plf_hive.h"
#endif
#include "../gbench.hpp"

#include <algorithm>
#include <cstddef>
#include <random>
#include <string>
#include <vector>

using namespace mmj::containers;
using mmj_bench::state;

namespace {

template <std::size_t Size>
struct element {
    explicit element(long x) : key(x) {}
    long key;
    std::byte rest[Size - sizeof(long)] = {};
};
template <>
struct element<8> {
    explicit element(long x) : key(x) {}
    long key;
};

// Erases min(max_erased, n / 10) elements per iteration.
template <class H>
void erase_pointers(state& s, std::size_t n, std::size_t max_erased) {
    using T = typename H::value_type;
    std::size_t erased = 0;
    for (auto _ : s) {
        H h;
        for (std::size_t i = 0; i < n; ++i) h.insert(T(long(i)));
        std::vector<T*> dead;
        dead.reserve(n / 10);
        std::size_t i = 0;
        for (T& x : h) {
            if (i++ % 10 == 0) dead.push_back(&x);
        }
        std::mt19937_64 rng(7);
        std::shuffle(dead.begin(), dead.end(), rng);
        dead.resize(std::min(dead.size(), max_erased));
        mmj_bench::timed(s, [&] {
            for (T* p : dead) h.erase(h.get_iterator(p));
        });
        if (h.size() != n - dead.size()) {
            s.SkipWithError("wrong size after erasing");
            break;
        }
        erased += dead.size();
    }
    mmj_bench::per_op(s, double(erased));
}

struct scale {
    std::size_t n;
    const char* name;
    int iterations;          // per repetition
    std::size_t search_cap;  // erasures per iteration with a block search, to bound the run
};
constexpr scale scales[] = {{1'000'000, "1M", 10, 10'000},
                            {10'000'000, "10M", 2, 10'000},
                            {100'000'000, "100M", 1, 1'000}};

template <class H>
void add(const char* key, bool searches_blocks) {
    for (const scale& c : scales) {
        const std::size_t cap = searches_blocks ? c.search_cap : c.n;
        mmj_bench::reg("hive.erase_pointers." + std::string(c.name) + "_elements." +
                           std::to_string(sizeof(typename H::value_type)) + "B." + key,
                       [c, cap](state& s) { erase_pointers<H>(s, c.n, cap); }, 5,
                       mmj_bench::clock::manual)
            ->Iterations(c.iterations);
    }
}

template <class T>
void add_all() {
    add<hive<T>>("bitmap", false);
    add<hive<T, std::allocator<T>, hive_layout::skipfield>>("skipfield", false);
    add<hive_simple<T>>("simple", false);
#ifdef WITH_PLF
    add<plf::hive<T>>("plf", true);
#endif
}

const bool registered = [] {
    add_all<element<8>>();
    add_all<element<16>>();
    return true;
}();

}  // namespace

BENCHMARK_MAIN();
