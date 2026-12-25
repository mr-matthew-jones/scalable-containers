// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// The cost of stored offset pointers: the same arena allocator (tests/hive/support), handing out
// raw pointers (arena_raw_allocator) or offset_ptr (mmj_test::arena_allocator), for each hive
// layout. One scenario per iteration, in a fresh arena: insert 1M, erase half at random through
// get_iterator(), iterate what is left, refill. Each benchmark times one of the four phases, in
// ns per element:
//
//   hive.fancy.<insert|get_iterator_erase|scattered_iterate|refill>.<layout>.<raw|offset>
//
// Google Benchmark; build the CMake target hive_bench_fancy (configure with
// -DMMJ_BUILD_BENCHMARKS=ON) and run it. See ../gbench.hpp.
#include <algorithm>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include <mmj/containers/hive.hpp>
#include <mmj/containers/hive/simple.hpp>
#include "../../tests/hive/support/offset_arena.hpp"
#include "../gbench.hpp"

namespace mc = mmj::containers;
using mmj_bench::keep;
using mmj_bench::per_op;
using mmj_bench::timed;

namespace {

template <class T>
struct arena_raw_allocator {
    using value_type = T;
    mmj_test::arena::header* a;
    explicit arena_raw_allocator(mmj_test::arena::header* h) : a(h) {}
    template <class U>
    arena_raw_allocator(const arena_raw_allocator<U>& o) : a(o.a) {}
    T* allocate(std::size_t n) {
        return static_cast<T*>(mmj_test::arena::allocate(a, n * sizeof(T), alignof(T)));
    }
    void deallocate(T*, std::size_t n) { mmj_test::arena::deallocate(a, n * sizeof(T)); }
    template <class U>
    bool operator==(const arena_raw_allocator<U>& o) const {
        return a == o.a;
    }
};

enum phase { INSERT, ERASE, ITERATE, REFILL };
constexpr long N = 1'000'000;

template <template <class, class> class Hive, template <class> class Alloc>
void scenario(benchmark::State& s, phase timed_phase) {
    double ops = 0;
    for (auto _ : s) {
        auto* ar = mmj_test::arena::create(std::size_t(1) << 28);
        {
            using H = Hive<long, Alloc<long>>;
            H h{Alloc<long>(ar)};
            // Run every phase; time only the one this benchmark measures.
            auto phase_run = [&](phase p, double n, auto&& f) {
                if (p == timed_phase) {
                    timed(s, f);
                    ops += n;
                } else {
                    f();
                }
            };
            phase_run(INSERT, N, [&] {
                for (long i = 0; i < N; ++i) h.insert(i);
            });
            std::vector<const long*> ptrs;
            ptrs.reserve(std::size_t(N));
            for (auto& x : h) ptrs.push_back(&x);
            std::mt19937 rng(1);
            std::shuffle(ptrs.begin(), ptrs.end(), rng);
            phase_run(ERASE, N / 2, [&] {
                for (long i = 0; i < N / 2; ++i) {
                    h.erase(h.get_iterator(
                        std::pointer_traits<typename H::const_pointer>::pointer_to(*ptrs[i])));
                }
            });
            phase_run(ITERATE, 20.0 * double(h.size()), [&] {
                long sum = 0;
                for (int r = 0; r < 20; ++r) {
                    for (long x : h) sum += x;
                }
                keep(sum);
            });
            phase_run(REFILL, N / 2, [&] {
                for (long i = 0; i < N / 2; ++i) h.insert(i);
            });
        }
        mmj_test::arena::destroy(ar);
    }
    per_op(s, ops);
}

template <class T, class A>
using bitmap = mc::detail::hive_bitmap<T, A>;
template <class T, class A>
using skipfield = mc::detail::hive_skipfield<T, A>;

template <template <class, class> class Hive>
void register_layout(const char* layout) {
    const char* names[] = {"insert", "get_iterator_erase", "scattered_iterate", "refill"};
    for (phase p : {INSERT, ERASE, ITERATE, REFILL}) {
        const std::string tail = std::string(".") + layout + ".";
        mmj_bench::reg(std::string("hive.fancy.") + names[p] + tail + "raw",
                       [p](benchmark::State& s) { scenario<Hive, arena_raw_allocator>(s, p); },
                       3, mmj_bench::clock::manual)
            ->Iterations(3);
        mmj_bench::reg(std::string("hive.fancy.") + names[p] + tail + "offset",
                       [p](benchmark::State& s) {
                           scenario<Hive, mmj_test::arena_allocator>(s, p);
                       },
                       3, mmj_bench::clock::manual)
            ->Iterations(3);
    }
}

const bool registered = [] {
    register_layout<mc::hive_simple>("simple");
    register_layout<bitmap>("bitmap");
    register_layout<skipfield>("skipfield");
    return true;
}();

}  // namespace

BENCHMARK_MAIN();
