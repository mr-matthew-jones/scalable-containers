// bench_fancy.cpp — cost of stored offset pointers: the same arena, with
// raw pointers (arena_raw_allocator) and with offset_ptr (arena_allocator).
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <random>
#include <vector>

#include "hive/hive.hpp"
#include "hive/hive_simple.hpp"
#include "../../tests/hive/support/offset_arena.hpp"

namespace mc = mmj::containers;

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

static double now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

template <template <class, class> class Hive, template <class> class Alloc>
void run(const char* name, const char* alloc) {
    auto* ar = mmj_test::arena::create(std::size_t(1) << 31);
    using H = Hive<long, Alloc<long>>;
    H h{Alloc<long>(ar)};
    const long N = 1000000;
    double t0 = now();
    for (long i = 0; i < N; ++i) {
        h.insert(i);
    }
    double t_ins = (now() - t0) / N * 1e9;
    std::vector<const long*> ptrs;
    for (auto& x : h) {
        ptrs.push_back(&x);
    }
    std::mt19937 rng(1);
    std::shuffle(ptrs.begin(), ptrs.end(), rng);
    // erase half at random via get_iterator
    t0 = now();
    for (long i = 0; i < N / 2; ++i) {
        h.erase(
            h.get_iterator(std::pointer_traits<typename H::const_pointer>::pointer_to(*ptrs[i])));
    }
    double t_erase = (now() - t0) / (N / 2) * 1e9;
    long s = 0;
    t0 = now();
    for (int r = 0; r < 20; ++r) {
        for (long x : h) {
            s += x;
        }
    }
    double t_iter = (now() - t0) / (20.0 * h.size()) * 1e9;
    t0 = now();
    for (long i = 0; i < N / 2; ++i) {
        h.insert(i);
    }
    double t_refill = (now() - t0) / (N / 2) * 1e9;
    std::printf(
        "%-10s %-7s insert %5.2f  get_iterator+erase %6.2f  scattered iter %5.2f  refill %5.2f ns  "
        "(%ld)\n",
        name, alloc, t_ins, t_erase, t_iter, t_refill, s & 1);
}
template <class T, class A>
using bm = mc::detail::hive_bitmap<T, A>;
template <class T, class A>
using sf = mc::detail::hive_skipfield<T, A>;
int main() {
    for (int rep = 0; rep < 2; ++rep) {
        run<mc::hive_simple, arena_raw_allocator>("simple", "raw");
        run<mc::hive_simple, mmj_test::arena_allocator>("simple", "offset");
        run<bm, arena_raw_allocator>("bitmap", "raw");
        run<bm, mmj_test::arena_allocator>("bitmap", "offset");
        run<sf, arena_raw_allocator>("skipfield", "raw");
        run<sf, mmj_test::arena_allocator>("skipfield", "offset");
    }
}
