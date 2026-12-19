// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Iteration at scale: 100M slots of 16-byte elements, far larger than any cache, at 5 to 100%
// occupancy (100M inserted, then each erased with probability 100% - occupancy). The visitor is
// trivial, clearing one member, so the times show the traversal itself:
//
//   plain                a range-for loop over the container's iterators
//   for_each             for_each(h, f), with for_each's software prefetching (the default)
//   for_each_noprefetch  the same, built with MMJ_HIVE_CACHE_PREFETCH=0 (a separate program,
//                        hive_bench_large_noprefetch, since the setting is per program)
//
// for both scalable hive layouts, against plf::hive (plain loop; with -DWITH_PLF) and a
// std::vector holding only the live elements (plain loop), as the packed-array reference. Times
// are ns per live element. The docs draw these as a chart (the hive-large block of
// tools/bench/fill_docs.py). Needs about 2 GB of memory.
//
// Google Benchmark; build the CMake targets hive_bench_large and hive_bench_large_noprefetch
// (configure with -DMMJ_BUILD_BENCHMARKS=ON) and run them. Each benchmark is named by its metric,
//   hive.large.<pct>pct.16B.<container>.<loop>
// (see ../gbench.hpp).
#include "hive/hive.hpp"
#ifdef WITH_PLF  // build with -DWITH_PLF and plf_hive.h on the include path
#include "plf_hive.h"
#endif
#include "../gbench.hpp"
#include "../shared_fixture.hpp"

#include <random>
#include <string>
#include <vector>

namespace mc = mmj::containers;
using mmj_bench::keep;
using mmj_bench::per_op_each;
using state = benchmark::State;

namespace {

constexpr std::size_t N = 100'000'000;

struct E {
    explicit E(long x) : key(x), flag(1) {}
    long key;
    long flag;
};

// N inserted, then each erased with probability 100% - live_pct.
template <class H>
H populate(int live_pct) {
    H h;
    for (std::size_t i = 0; i < N; ++i) h.insert(E(long(i)));
    std::mt19937 r(7);
    for (auto it = h.begin(); it != h.end();) {
        it = int(r() % 100) >= live_pct ? h.erase(it) : std::next(it);
    }
    return h;
}
// The hive for this container and occupancy, built once for the benchmarks registered next to
// each other that use it (only one is kept, so they all fit in memory).
template <class H>
H& population(const std::string& key, int live_pct) {
    return const_cast<H&>(mmj_bench::shared<H>(key + std::to_string(live_pct),
                                               [live_pct] { return populate<H>(live_pct); }));
}

std::string id(int pct, const char* container, const char* loop) {
    return "hive.large." + std::to_string(pct) + "pct.16B." + container + "." + loop;
}

template <class H>
void register_plain(const char* key, int pct) {
    mmj_bench::reg(id(pct, key, "plain"), [key, pct](state& s) {
        H& h = population<H>(key, pct);
        for (auto _ : s) {
            for (E& x : h) x.flag = 0;
            benchmark::ClobberMemory();
        }
        per_op_each(s, double(h.size()));
    });
}

template <class H>
void register_for_each(const char* key, int pct, const char* loop) {
    mmj_bench::reg(id(pct, key, loop), [key, pct](state& s) {
        H& h = population<H>(key, pct);
        for (auto _ : s) {
            mc::for_each(h, [](E& x) { x.flag = 0; });
            benchmark::ClobberMemory();
        }
        per_op_each(s, double(h.size()));
    });
}

// The live elements of the hive at this occupancy, packed into a vector.
void register_vector(int pct) {
    mmj_bench::reg(id(pct, "vector", "plain"), [pct](state& s) {
        using V = std::vector<E>;
        V& v = const_cast<V&>(mmj_bench::shared<V>("vector" + std::to_string(pct), [pct] {
            auto h = populate<mc::hive<E, mc::hive_layout::bitmap>>(pct);
            return V(h.begin(), h.end());
        }));
        for (auto _ : s) {
            for (E& x : v) x.flag = 0;
            benchmark::ClobberMemory();
        }
        per_op_each(s, double(v.size()));
    });
}

}  // namespace

int main(int argc, char** argv) {
    using skipfield = mc::hive<E, mc::hive_layout::skipfield>;
    using bitmap = mc::hive<E, mc::hive_layout::bitmap>;
    for (int pct : {5, 10, 25, 50, 75, 90, 100}) {
#if MMJ_HIVE_CACHE_PREFETCH
        register_plain<skipfield>("skipfield", pct);
        register_for_each<skipfield>("skipfield", pct, "for_each");
        register_plain<bitmap>("bitmap", pct);
        register_for_each<bitmap>("bitmap", pct, "for_each");
#ifdef WITH_PLF
        register_plain<plf::hive<E>>("plf", pct);
#endif
        register_vector(pct);
#else
        register_for_each<skipfield>("skipfield", pct, "for_each_noprefetch");
        register_for_each<bitmap>("bitmap", pct, "for_each_noprefetch");
#endif
    }
    benchmark::Initialize(&argc, argv);
    benchmark::RunSpecifiedBenchmarks();
    benchmark::Shutdown();
}
