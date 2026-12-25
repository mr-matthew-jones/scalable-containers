// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Building hives in bulk, 1M to 100M 8-byte elements: how fast each layout, and plf::hive (with
// -DWITH_PLF), takes many elements in one call. hive_bench's builds call insert() per element.
//
//   range     H h(v.begin(), v.end()) from a std::vector
//   count     H h(n, value)
//   copy      H h(other), other being a full hive
//   batches   insert(first, last) with 100 elements at a time, without reserve()
//   refill    insert(first, last) of n/2 elements into a hive of n with half erased at random:
//             all gaps, no new blocks
//
// std::vector is timed for range, count and copy as the packed-array floor. Only the insertion is
// timed, not destruction or making the holes. Times are ns per element inserted. The 100M rows
// need about 3 GB of memory.
//
// Google Benchmark; build the CMake target hive_bench_bulk (configure with
// -DMMJ_BUILD_BENCHMARKS=ON, and -DMMJ_PLF_COMPARISON=ON for plf::hive) and run it, e.g.
//
//   build/bench/benchmarks/hive_bench_bulk --benchmark_filter='\.(1M|10M)\.'
//
// Each benchmark is named by its metric, hive.bulk.<operation>.<n>.8B.<container> (see
// ../gbench.hpp).
#include <mmj/containers/hive.hpp>
#ifdef WITH_PLF  // build with -DWITH_PLF and plf_hive.h on the include path
#include "plf_hive.h"
#endif
#include "../gbench.hpp"
#include "../shared_fixture.hpp"

#include <cstddef>
#include <iterator>
#include <numeric>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace mc = mmj::containers;
using mmj_bench::keep;
using mmj_bench::per_op_each;
using mmj_bench::timed;
using state = benchmark::State;

namespace {

std::string size_name(std::size_t n) { return std::to_string(n / 1'000'000) + "M"; }

const std::vector<long>& input(std::size_t n) {
    return mmj_bench::shared<std::vector<long>>("input" + size_name(n), [n] {
        std::vector<long> v(n);
        std::iota(v.begin(), v.end(), 0L);
        return v;
    });
}

template <class F>
void add(const char* op, std::size_t n, const char* key, F f) {
    mmj_bench::reg("hive.bulk." + std::string(op) + "." + size_name(n) + ".8B." + key, f, 3,
                   mmj_bench::clock::manual);
}

// Times make(), which returns a new container, and destroys the container untimed.
template <class Make>
void time_build(state& s, std::size_t n, Make make) {
    using C = decltype(make());
    for (auto _ : s) {
        std::optional<C> c;
        timed(s, [&] { c.emplace(make()); });
        keep(c->size());
    }
    per_op_each(s, double(n));
}

template <class C>
void add_whole(std::size_t n, const char* key) {
    add("range", n, key, [n](state& s) {
        const auto& v = input(n);
        time_build(s, n, [&] { return C(v.begin(), v.end()); });
    });
    add("count", n, key, [n](state& s) { time_build(s, n, [n] { return C(n, 42L); }); });
    add("copy", n, key, [n, key](state& s) {
        const C* from = &mmj_bench::shared<C>("copy" + size_name(n) + key, [n] {
            std::vector<long> v(n, 7L);
            return C(v.begin(), v.end());
        });
        time_build(s, n, [&] { return C(*from); });
    });
}

template <class H>
void add_partial(std::size_t n, const char* key) {
    add("batches", n, key, [n](state& s) {
        const auto& v = input(n);
        constexpr std::ptrdiff_t batch = 100;
        time_build(s, n, [&] {
            H h;
            for (auto p = v.begin(); p != v.end(); p += batch) h.insert(p, p + batch);
            return h;
        });
    });
    add("refill", n, key, [n](state& s) {
        const auto& v = input(n);
        std::mt19937 r(7);
        std::size_t inserted = 0;
        for (auto _ : s) {
            H h(v.begin(), v.end());
            for (auto it = h.begin(); it != h.end();) it = r() & 1 ? h.erase(it) : std::next(it);
            const std::size_t holes = n - h.size();
            timed(s, [&] { h.insert(v.begin(), v.begin() + std::ptrdiff_t(holes)); });
            keep(h.size());
            inserted += holes;
        }
        mmj_bench::per_op(s, double(inserted));
    });
}

template <class H>
void add_hive(std::size_t n, const char* key) {
    add_whole<H>(n, key);
    add_partial<H>(n, key);
}

}  // namespace

int main(int argc, char** argv) {
    for (std::size_t n : {1'000'000u, 10'000'000u, 100'000'000u}) {
        add_hive<mc::hive<long>>(n, "bitmap");
        add_hive<mc::hive<long, std::allocator<long>, mc::hive_layout::skipfield>>(n, "skipfield");
#ifdef WITH_PLF
        add_hive<plf::hive<long>>(n, "plf");
#endif
        add_whole<std::vector<long>>(n, "vector");
    }
    benchmark::Initialize(&argc, argv);
    benchmark::RunSpecifiedBenchmarks();
    benchmark::Shutdown();
}
