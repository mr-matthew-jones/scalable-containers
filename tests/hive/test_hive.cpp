// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Build with -DHIVE_SKIPFIELD or -DHIVE_BITMAP for hive<T, A, hive_layout::skipfield> or hive<T>, or -DHIVE_PLF for plf_hive.h (on the
// include path); the default is hive_simple.hpp. With -DMMJ_HIVE_EXTENSIONS=0 it checks the standard
// interface alone: the tests of extensions (blocks(), for_each, marker spacing) are left out.
#if defined(HIVE_PLF)
#include "plf_hive.h"
namespace plf_impl {
using plf::hive;
// plf's smallest block capacity is 3; raise smaller limits used by these tests.
struct hive_limits : plf::hive_limits {
    constexpr hive_limits(std::size_t lo, std::size_t hi)
        : plf::hive_limits(lo < 3 ? 3 : lo, hi < 3 ? 3 : hi) {}
    constexpr hive_limits(plf::hive_limits l) : plf::hive_limits(l) {}
};
}  // namespace plf_impl
namespace impl = plf_impl;
#elif defined(HIVE_BITMAP)
#include "hive/hive.hpp"
namespace bitmap_impl {
template <class T, class A = std::allocator<T>>
using hive = mmj::containers::detail::hive_bitmap<T, A>;
using mmj::containers::from_range;
using mmj::containers::hive_limits;
}  // namespace bitmap_impl
namespace impl = bitmap_impl;
#define HIVE_SCALABLE
#if MMJ_HIVE_EXTENSIONS
#define HIVE_MARKERS mmj::containers
#endif
#define HIVE_CAPPED  // blocks hold at most 4096 slots
#elif defined(HIVE_SKIPFIELD)
#include "hive/hive.hpp"
namespace skipfield_impl {
template <class T, class A = std::allocator<T>>
using hive = mmj::containers::detail::hive_skipfield<T, A>;
using mmj::containers::from_range;
using mmj::containers::hive_limits;
}  // namespace skipfield_impl
namespace impl = skipfield_impl;
#define HIVE_SCALABLE
#if MMJ_HIVE_EXTENSIONS
#define HIVE_MARKERS mmj::containers
#endif
#else
#include "hive/hive_simple.hpp"
namespace reference_impl {
template <class T, class A = std::allocator<T>>
using hive = mmj::containers::hive_simple<T, A>;
using mmj::containers::from_range;
using mmj::containers::hive_limits;
}  // namespace reference_impl
namespace impl = reference_impl;
#endif

// The extensions beyond std::hive: blocks(), hive_block and for_each(h, f).
#ifndef HIVE_PLF
#if MMJ_HIVE_EXTENSIONS
#define HIVE_EXTENSIONS
#endif
#endif
// distance(first, last) with last before first, found by ADL: negative, where std::distance on
// bidirectional iterators would be undefined.
#if defined(HIVE_PLF) || defined(HIVE_EXTENSIONS)
#define HIVE_NEGATIVE_DISTANCE
#endif

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <gtest/gtest.h>
#include <list>
#include <map>
#include <random>
#include <ranges>
#include <set>
#include <string>
#include <vector>

using impl::hive;
using impl::hive_limits;

// Every check reports its failure and the test carries on (also when surveying a foreign
// implementation, which may throw where ours would not: GoogleTest reports that too).
#ifdef HIVE_PLF
#define LIMIT_ERROR std::exception
#else
#define LIMIT_ERROR std::length_error
#endif

// ------------------------------------------------------------------ helpers
struct Obj;
#ifdef HIVE_MARKERS
template <> struct HIVE_MARKERS::hive_marker_spacing<Obj> : std::integral_constant<std::size_t, 1> {};
template <> struct HIVE_MARKERS::hive_marker_spacing<int> : std::integral_constant<std::size_t, 1> {};
template <> struct HIVE_MARKERS::hive_marker_spacing<char> : std::integral_constant<std::size_t, 1> {};
#endif
static long live_objects = 0;
static long throw_countdown = -1;  // when it hits 0, the next construction throws

struct Obj {
    int id;
    std::string pad;  // non-trivial destructor, heap allocation for ASan to watch
    explicit Obj(int i) : id(i), pad(32, char('a' + i % 26)) { maybe_throw(); ++live_objects; }
    Obj(const Obj& o) : id(o.id), pad(o.pad) { maybe_throw(); ++live_objects; }
    Obj(Obj&& o) noexcept : id(o.id), pad(std::move(o.pad)) { ++live_objects; }
    Obj& operator=(const Obj&) = default;
    Obj& operator=(Obj&&) noexcept = default;
    ~Obj() { --live_objects; }
    static void maybe_throw() {
        if (throw_countdown > 0 && --throw_countdown == 0) throw 42;
    }
    friend bool operator==(const Obj& a, const Obj& b) { return a.id == b.id; }
    friend bool operator<(const Obj& a, const Obj& b) { return a.id < b.id; }
};

static long live_bytes = 0;
template <class T>
struct counting_alloc {
    using value_type = T;
    int tag = 0;
    counting_alloc() = default;
    explicit counting_alloc(int t) : tag(t) {}
    template <class U> counting_alloc(const counting_alloc<U>& o) : tag(o.tag) {}
    T* allocate(std::size_t n) { live_bytes += long(n * sizeof(T)); return std::allocator<T>().allocate(n); }
    void deallocate(T* p, std::size_t n) { live_bytes -= long(n * sizeof(T)); std::allocator<T>().deallocate(p, n); }
    template <class U> bool operator==(const counting_alloc<U>& o) const { return tag == o.tag; }
    using propagate_on_container_move_assignment = std::false_type;
    using propagate_on_container_copy_assignment = std::false_type;
    using propagate_on_container_swap = std::false_type;
    using is_always_equal = std::false_type;
};

template <class H>
std::vector<int> ids(const H& h) {
    std::vector<int> v;
    for (auto& x : h) v.push_back(x.id);
    return v;
}

// Validate everything observable about a hive against a multiset of ids.
template <class H>
void validate(const H& h, const std::multiset<int>& ref) {
    EXPECT_TRUE(h.size() == ref.size());
    EXPECT_TRUE(h.empty() == ref.empty());
    EXPECT_TRUE(h.capacity() >= h.size());

    std::vector<int> fwd = ids(h);
    EXPECT_TRUE(fwd.size() == ref.size());
    std::multiset<int> got(fwd.begin(), fwd.end());
    EXPECT_TRUE(got == ref);

    std::vector<int> bwd;
    for (auto it = h.rbegin(); it != h.rend(); ++it) bwd.push_back(it->id);
    std::reverse(bwd.begin(), bwd.end());
    EXPECT_TRUE(bwd == fwd);

    using std::distance;
    EXPECT_TRUE(distance(h.begin(), h.end()) == (long)h.size());
#ifdef HIVE_NEGATIVE_DISTANCE
    EXPECT_TRUE(distance(h.end(), h.begin()) == -(long)h.size());
#endif

    // strict ordering, get_iterator round trip
    auto prev = h.end();
    for (auto it = h.begin(); it != h.end(); ++it) {
        if (prev != h.end()) { EXPECT_TRUE(prev < it && it > prev && (prev <=> it) < 0); }
        EXPECT_TRUE(h.get_iterator(&*it) == it);
        prev = it;
    }
}

// ---------------------------------------------------------- randomised test
void random_test(hive_limits lim, unsigned seed, int steps) {
    std::mt19937 rng(seed);
    auto rnd = [&](int n) { return int(rng() % unsigned(n)); };

    hive<Obj> h(lim);
    std::multiset<int> ref;
    std::map<int, const Obj*> where;  // pointer stability: id -> address
    int next_id = 0;

    auto random_iter = [&](auto& c) {
        auto it = c.begin();
        using std::advance;
        advance(it, rnd(int(c.size())));
        return it;
    };

    for (int step = 0; step < steps; ++step) {
        int op = rnd(100);
        if (op < 45 || h.empty()) {
            int id = next_id++;
            auto it = h.emplace(id);
            EXPECT_TRUE(it->id == id);
            ref.insert(id);
            where[id] = &*it;
        } else if (op < 80) {
            auto it = random_iter(h);
            int id = it->id;
            auto nx = std::next(it);
            int nx_id = nx == h.end() ? -1 : nx->id;
            auto r = h.erase(it);
            EXPECT_TRUE(r == h.end() ? nx_id == -1 : r->id == nx_id);
            ref.erase(ref.find(id));
            where.erase(id);
        } else if (op < 84) {
            auto a = random_iter(h), b = random_iter(h);
            if (b < a) std::swap(a, b);
            for (auto i = a; i != b; ++i) { ref.erase(ref.find(i->id)); where.erase(i->id); }
            auto r = h.erase(a, b);
            EXPECT_TRUE(r == b || (b == h.end() && r == h.end()));
        } else if (op < 87) {
            int n = rnd(40);
            std::vector<Obj> src;
            for (int i = 0; i < n; ++i) src.emplace_back(next_id++);
            h.insert(src.begin(), src.end());
            for (auto& o : src) ref.insert(o.id);
            where.clear();
            for (auto& x : h) where[x.id] = &x;  // new elements' addresses
        } else if (op < 89) {
            hive<Obj> other(lim);
            int n = rnd(60);
            for (int i = 0; i < n; ++i) other.emplace(next_id++);
            // erase a few in the donor so spliced groups carry runs
            for (auto it = other.begin(); it != other.end();) it = rnd(3) ? std::next(it) : other.erase(it);
            for (auto& x : other) { ref.insert(x.id); where[x.id] = &x; }
            auto cap = h.capacity() + other.capacity();
            h.splice(other);
            EXPECT_TRUE(other.empty());
            EXPECT_TRUE(h.capacity() + other.capacity() == cap);
        } else if (op < 90) {
            h.reserve(h.size() + rnd(200));
        } else if (op < 91) {
            h.trim_capacity();
        } else if (op < 92) {
            h.shrink_to_fit();
            where.clear();
            for (auto& x : h) where[x.id] = &x;
        } else if (op < 93) {
            auto hard = hive<Obj>::block_capacity_hard_limits();
#ifdef HIVE_PLF
            std::size_t mn = 3 + rnd(18), mx = mn + rnd(50);  // plf: smallest block is 3
#else
            std::size_t mn = 1 + rnd(20), mx = mn + rnd(50);
#endif
            EXPECT_TRUE(mx <= hard.max);
            h.reshape({mn, mx});
            EXPECT_TRUE(h.block_capacity_limits().min == mn && h.block_capacity_limits().max == mx);
            h.reshape(lim);
            where.clear();
            for (auto& x : h) where[x.id] = &x;
        } else if (op < 94) {
            h.sort();
            auto v = ids(h);
            EXPECT_TRUE(std::is_sorted(v.begin(), v.end()));
            where.clear();
            for (auto& x : h) where[x.id] = &x;
        } else if (op < 95) {
            hive<Obj> copy(h);
            validate(copy, ref);
            hive<Obj> moved(std::move(copy));
            validate(moved, ref);
            EXPECT_TRUE(copy.empty());
        } else if (op < 96) {
            // advance/next/prev/distance agree with single steps
            if (h.size() > 1) {
                int a = rnd(int(h.size())), b = rnd(int(h.size()) + 1);
                auto ia = h.begin(); for (int i = 0; i < a; ++i) ++ia;
                auto ib = h.begin(); for (int i = 0; i < b; ++i) ++ib;
                using std::next; using std::prev; using std::distance;
                EXPECT_TRUE(next(h.begin(), a) == ia);
                EXPECT_TRUE(next(h.begin(), b) == ib);
                EXPECT_TRUE(prev(h.end(), long(h.size()) - a) == ia);
#ifdef HIVE_NEGATIVE_DISTANCE
                EXPECT_TRUE(distance(ia, ib) == b - a);
#else
                EXPECT_TRUE(a <= b ? distance(ia, ib) == b - a : distance(ib, ia) == a - b);
#endif
                auto t = ib; using std::advance; advance(t, a - b); EXPECT_TRUE(t == ia);
            }
        } else if (op < 97) {
            int k = rnd(5);
            auto removed = erase_if(h, [&](const Obj& o) { return o.id % 5 == k; });
            std::size_t want = 0;
            for (auto it = ref.begin(); it != ref.end();)
                if (*it % 5 == k) { where.erase(*it); it = ref.erase(it); ++want; } else ++it;
            EXPECT_TRUE(removed == want);
        } else if (op < 98) {
            if (rnd(4) == 0) { h.clear(); ref.clear(); where.clear(); }
        } else {
            // exception safety of emplace: nothing changes
            auto before = ids(h);
            auto sz = h.size();
            throw_countdown = 1;
            bool threw = false;
            try { h.emplace(next_id); } catch (int) { threw = true; }
            throw_countdown = -1;
            EXPECT_TRUE(threw);
            EXPECT_TRUE(h.size() == sz && ids(h) == before);
        }

        for (auto& [id, p] : where) EXPECT_TRUE(p->id == id);
        if (step % 16 == 0) validate(h, ref);
    }
    validate(h, ref);
}

// ------------------------------------------------------------------ targeted
void test_interface() {
    static_assert(std::bidirectional_iterator<hive<int>::iterator>);
    static_assert(std::bidirectional_iterator<hive<int>::const_iterator>);
    static_assert(std::ranges::bidirectional_range<hive<int>>);
    static_assert(std::ranges::sized_range<hive<int>>);
    static_assert(std::is_nothrow_move_constructible_v<hive<int>>);
    static_assert(std::is_nothrow_move_assignable_v<hive<int>>);
    static_assert(std::is_convertible_v<hive<int>::iterator, hive<int>::const_iterator>);
    static_assert(!std::is_convertible_v<hive<int>::const_iterator, hive<int>::iterator>);

    hive<int> a{1, 2, 3};
    std::vector<int> v{4, 5, 6};
// plf_hive.h has no deduction guides, and no from_range with GCC 13's library. The test reaches each
// hive through an alias template, so CTAD needs C++20 alias deduction (GCC 10+, Clang 19+). MSVC
// (VS 2022) advertises it but cannot deduce through these aliases (C2641), so it is skipped there.
#if !defined(HIVE_PLF) && __cpp_deduction_guides >= 201907L && !(defined(_MSC_VER) && !defined(__clang__))
    hive b(a.begin(), a.end());  // CTAD
    static_assert(std::is_same_v<decltype(b), hive<int>>);
    hive c(impl::from_range, v);
    static_assert(std::is_same_v<decltype(c), hive<int>>);
    EXPECT_TRUE(c.size() == 3);
#endif
    hive<int> d(5, 7);
    EXPECT_TRUE(d.size() == 5 && std::ranges::all_of(d, [](int x) { return x == 7; }));
    hive<int> e(4);
    EXPECT_TRUE(e.size() == 4);
    hive<int> f({10, 3}, hive_limits(2, 4));
    EXPECT_TRUE(f.block_capacity_limits().max == 4);

    hive<int>::iterator it = a.begin();
    hive<int>::const_iterator cit = it;
    EXPECT_TRUE(it == cit && cit == it && !(it < cit));

    a.assign({9, 9, 8, 8, 8, 7});
    EXPECT_TRUE(a.unique() == 3 && a.size() == 3);
    a.assign(3, 1);
    EXPECT_TRUE(a.size() == 3);
    a.assign_range(v);
    EXPECT_TRUE(a.size() == 3);
    a = {1, 2};
    EXPECT_TRUE(a.size() == 2);
    EXPECT_TRUE(erase(a, 1) == 1 && a.size() == 1);

#ifndef HIVE_PLF
    {   // is_within_hard_limits matches what the constructors accept
        constexpr hive_limits hl = hive<int>::block_capacity_hard_limits();
        static_assert(hive<int>::is_within_hard_limits(hl));
        static_assert(!hive<int>::is_within_hard_limits(hive_limits(hl.min + 1, hl.min)));
        static_assert(!hive<int>::is_within_hard_limits(hive_limits(hl.min, hl.max + 1)));
        static_assert(hive<int>::is_within_hard_limits(hive<int>::block_capacity_default_limits()));
    }
#endif
    {   // default limits: static, constexpr, within the hard limits, and used when none are given
        constexpr hive_limits d = hive<int>::block_capacity_default_limits();
        constexpr hive_limits hl = hive<int>::block_capacity_hard_limits();
        static_assert(hl.min <= d.min && d.min <= d.max && d.max <= hl.max);
        hive<int> dflt;
        EXPECT_TRUE(dflt.block_capacity_limits().min == d.min && dflt.block_capacity_limits().max == d.max);
        hive<int> sized(100);
        EXPECT_TRUE(sized.block_capacity_limits().min == d.min && sized.block_capacity_limits().max == d.max);
        constexpr hive_limits dbig = hive<std::array<char, 4096>>::block_capacity_default_limits();
        static_assert(dbig.min <= dbig.max && dbig.max <= hive<std::array<char, 4096>>::block_capacity_hard_limits().max);
    }
    bool threw = false;
    try { hive<int> bad(hive_limits(10, 5)); } catch (const LIMIT_ERROR&) { threw = true; }
    EXPECT_TRUE(threw);
    threw = false;
    try { hive<int> bad(hive_limits(1, 1u << 20)); } catch (const LIMIT_ERROR&) { threw = true; }
    EXPECT_TRUE(threw);

    // splice limit check
    hive<int> small(hive_limits(2, 2)), big(hive_limits(50, 50));
    big.insert(10, 1);
    threw = false;
    try { small.splice(big); } catch (const LIMIT_ERROR&) { threw = true; }
    EXPECT_TRUE(threw && big.size() == 10);

    // reverse iteration over an empty hive
    hive<int> empty;
    EXPECT_TRUE(empty.begin() == empty.end() && empty.rbegin() == empty.rend());
    empty.shrink_to_fit();
    empty.sort();
    EXPECT_TRUE(empty.unique() == 0);
}

void test_reserve_and_capacity() {
    hive<int> h(hive_limits(4, 16));
    h.reserve(100);
    EXPECT_TRUE(h.capacity() >= 100);
    auto cap = h.capacity();
    for (int i = 0; i < 100; ++i) h.insert(i);
    EXPECT_TRUE(h.capacity() == cap);  // reserved blocks are used before allocating
    h.clear();
    EXPECT_TRUE(h.capacity() == cap);  // clear keeps blocks as reserved
    h.trim_capacity(50);
    EXPECT_TRUE(h.capacity() >= 50 && h.capacity() < cap);
    h.trim_capacity();
    EXPECT_TRUE(h.capacity() == 0);

    // erase-reuse keeps the hive's footprint flat
    for (int i = 0; i < 1000; ++i) h.insert(i);
    cap = h.capacity();
    for (int round = 0; round < 50; ++round) {
        for (auto it = h.begin(); it != h.end();) it = (*it % 3 == 0) ? h.erase(it) : std::next(it);
        while (h.size() < 1000) h.insert(int(h.size()) * 7 + round);
    }
    EXPECT_TRUE(h.capacity() == cap);

    h.shrink_to_fit();
#if defined(HIVE_SCALABLE) && !defined(HIVE_MARKERS)
    // At the default marker spacing hive_bitmap can already be as compact as shrink_to_fit can
    // make it (1,008 slots for 1,000 elements); the standard makes shrinking non-binding, but it
    // must never grow the hive.
    EXPECT_TRUE(h.capacity() <= cap);
#else
    EXPECT_TRUE(h.capacity() == h.size() || h.capacity() < cap);
#endif
}

void test_hard_limit_blocks() {
    // Exercise the largest representable block and runs spanning it.
    auto hard = hive<char>::block_capacity_hard_limits();
    hive<char> h(hive_limits(hard.max, hard.max));
    for (std::size_t i = 0; i < hard.max; ++i) h.insert(char(i));
    EXPECT_TRUE(h.capacity() == hard.max);
    auto it = h.begin();
    ++it;
    while (std::next(it) != h.end()) it = h.erase(it);  // erase all but first and last
    EXPECT_TRUE(h.size() == 2);
    EXPECT_TRUE(std::distance(h.begin(), h.end()) == 2);
    EXPECT_TRUE(*std::prev(h.end()) == char(hard.max - 1));
    for (std::size_t i = 0; i < hard.max - 2; ++i) h.insert('x');  // refill the run
    EXPECT_TRUE(h.capacity() == hard.max && h.size() == hard.max);
}

void test_allocator() {
    live_bytes = 0;
    {
        using A = counting_alloc<Obj>;
        hive<Obj, A> a(hive_limits(3, 7), A(1));
        for (int i = 0; i < 100; ++i) a.emplace(i);
        hive<Obj, A> b(hive_limits(3, 7), A(2));  // the target keeps its own limits
        b = std::move(a);  // unequal, non-propagating: element-wise move
        EXPECT_TRUE(b.size() == 100 && b.get_allocator().tag == 2);
        hive<Obj, A> c(std::move(b), A(2));  // equal: steal
        EXPECT_TRUE(c.size() == 100 && b.empty());
        hive<Obj, A> d(c, A(3));
        EXPECT_TRUE(d.size() == 100);
        d = c;
        EXPECT_TRUE(d.size() == 100 && d.get_allocator().tag == 3);
        hive<Obj, A> e(hive_limits(3, 7), A(3));
        e.splice(d);
        EXPECT_TRUE(e.size() == 100 && d.empty());
    }
    {   // std::hive: copy assignment and unequal-allocator move assignment keep the target's
        // limits, and the move leaves its source empty
        using A = counting_alloc<Obj>;
        hive<Obj, A> src(hive_limits(3, 7), A(1)), dst(hive_limits(5, 9), A(2)), cpy(hive_limits(4, 8), A(2));
        for (int i = 0; i < 50; ++i) src.emplace(i);
        cpy = src;
        EXPECT_TRUE(cpy.size() == 50 && cpy.block_capacity_limits().min == 4 && cpy.block_capacity_limits().max == 8);
        dst = std::move(src);
        EXPECT_TRUE(dst.size() == 50 && src.empty());
        EXPECT_TRUE(dst.block_capacity_limits().min == 5 && dst.block_capacity_limits().max == 9);
    }
    EXPECT_TRUE(live_bytes == 0);
    EXPECT_TRUE(live_objects == 0);
}

void test_exceptions_in_bulk() {
    hive<Obj> h(hive_limits(2, 5));
    for (int i = 0; i < 20; ++i) h.emplace(i);
    std::vector<Obj> src;
    for (int i = 100; i < 140; ++i) src.emplace_back(i);
    throw_countdown = 10;
    try { h.insert(src.begin(), src.end()); ADD_FAILURE() << "expected an exception"; } catch (int) {}
    throw_countdown = -1;
    EXPECT_TRUE(h.size() == 29);  // basic guarantee: the first 9 made it, nothing leaked
    std::multiset<int> ref;
    for (auto& x : h) ref.insert(x.id);
    validate(h, ref);

    // throwing copy during copy-construction must not leak
    throw_countdown = 15;
    try { hive<Obj> copy(h); ADD_FAILURE() << "expected an exception"; } catch (int) {}
    throw_countdown = -1;
}

void test_throw_at_every_append_position() {
    for (int k = 0; k < 150; ++k) {
        hive<Obj> h(hive_limits(64, 64));
        for (int i = 0; i < k; ++i) h.emplace(i);
        throw_countdown = 1;
        try { h.emplace(-1); ADD_FAILURE() << "expected an exception"; } catch (int) {}
        throw_countdown = -1;
        EXPECT_TRUE(h.size() == std::size_t(k));
        std::size_t n = 0;
        for (auto it = h.begin(); it != h.end(); ++it, ++n) EXPECT_TRUE(it->id == int(n));
        EXPECT_TRUE(n == std::size_t(k));
        h.emplace(k);  // and the hive keeps working
        EXPECT_TRUE(h.size() == std::size_t(k + 1));
    }
}

void test_sort_unique() {
    std::mt19937 rng(7);
    hive<int> h(hive_limits(3, 9));
    std::vector<int> ref;
    for (int i = 0; i < 5000; ++i) { int x = int(rng() % 300); h.insert(x); ref.push_back(x); }
    for (auto it = h.begin(); it != h.end();) it = (*it & 1) ? h.erase(it) : std::next(it);
    std::erase_if(ref, [](int x) { return x & 1; });
    std::vector<const int*> addrs;
    for (auto& x : h) addrs.push_back(&x);
    h.sort(std::greater<>());
    std::sort(ref.begin(), ref.end(), std::greater<>());
    EXPECT_TRUE(std::ranges::equal(h, ref));
    std::size_t i = 0;
    for (auto& x : h) EXPECT_TRUE(&x == addrs[i++]);  // sort moves values, not slots
    auto removed = h.unique();
    ref.erase(std::unique(ref.begin(), ref.end()), ref.end());
    EXPECT_TRUE(std::ranges::equal(h, ref));
    EXPECT_TRUE(removed == addrs.size() - ref.size());
}

void test_splice_reuses_space() {
    // The destination's partly filled tail must stay usable after a splice.
    hive<int> a(hive_limits(10, 10)), b(hive_limits(10, 10));
    a.insert(3, 1);                       // tail block: 3 of 10 used
    b.insert(10, 2);
    a.splice(b);
    EXPECT_TRUE(a.size() == 13 && a.capacity() == 20);
    for (int i = 0; i < 7; ++i) a.insert(3);  // fills the old tail's free space
    EXPECT_TRUE(a.capacity() == 20);
    std::multiset<int> ref;
    for (int x : a) ref.insert(x);
    EXPECT_TRUE(ref.count(1) == 3 && ref.count(2) == 10 && ref.count(3) == 7);
}

struct Twelve { int a, b, c; };
#ifdef HIVE_MARKERS
template <> struct HIVE_MARKERS::hive_marker_spacing<Twelve> : std::integral_constant<std::size_t, 1> {};
#endif

// Heavy churn on several slot sizes; every live element must map back via get_iterator.
template <class T, class Make>
void churn_get_iterator(Make make, unsigned seed) {
    std::mt19937 rng(seed);
    for (hive_limits lim : {hive_limits(1, 1), hive_limits(2, 7), hive_limits(5, 40), hive_limits(30, 300)}) {
#if defined(HIVE_PLF) || defined(HIVE_CAPPED)  // plf caps small types at 255, hive_bitmap at 4096 slots
        const std::size_t cap = hive<T>::block_capacity_hard_limits().max;
        lim = hive_limits(std::min(lim.min, cap), std::min(lim.max, cap));
#endif
        hive<T> h(lim);
        for (int step = 0; step < 6000; ++step) {
            if (h.empty() || rng() % 100 < 55) h.insert(make(step));
            else {
                auto it = h.begin();
                std::advance(it, rng() % h.size());
                h.erase(it);
            }
            if (step % 500 == 0) {
                hive<T> other(lim);
                for (int i = 0; i < int(rng() % 50); ++i) other.insert(make(-i));
                h.splice(other);
            }
            if (step % 97 == 0)
                for (auto it = h.begin(); it != h.end(); ++it) {
                    auto g = h.get_iterator(&*it);
                    EXPECT_TRUE(g == it && std::next(g) == std::next(it));
                    if (it != h.begin()) { EXPECT_TRUE(std::prev(g) == std::prev(it) && std::prev(it) < g); }
                }
            if (step % 7 == 0 && !h.empty()) {  // erase through a looked-up iterator
                auto it = h.begin();
                std::advance(it, rng() % h.size());
                auto nx = std::next(it);
                bool at_end = nx == h.end();
                auto r = h.erase(h.get_iterator(&*it));
                EXPECT_TRUE(at_end ? r == h.end() : r == nx);
            }
        }
        std::size_t n = 0;
        for (auto it = h.begin(); it != h.end(); ++it, ++n) EXPECT_TRUE(h.get_iterator(&*it) == it);
        EXPECT_TRUE(n == h.size());
    }
}

#ifdef HIVE_EXTENSIONS
// for_each(h, f), hive_block::for_each() and erase_if(): the same elements in the same order as
// plain iteration, through erasure, splice and reshape; erase_if() calls pred once per element,
// in order, and leaves a hive that still works for insert and erase.
void test_for_each_and_erase_if() {
    using mmj::containers::for_each;
    std::mt19937_64 r(11);
    for (int round = 0; round < 120; ++round) {
        const std::size_t hard_max = hive<int>::block_capacity_hard_limits().max;
        hive<int> h(hive_limits(1 + r() % 8, (round % 3 == 0) ? 64 : std::min<std::size_t>(16 + r() % 4000, hard_max)));
        const int n = int(r() % 6000);
        for (int i = 0; i < n; ++i) h.insert(i);
        // Erase none (dense blocks), about 1 in 64 (a few runs per block), or 1 in 2..6
        // (sparse blocks): the bulk visits treat the three differently.
        const int keep = round % 4 == 0 ? 0 : round % 4 == 1 ? 64 : 2 + int(r() % 5);
        for (auto it = h.begin(); it != h.end();) it = (keep != 0 && r() % keep == 0) ? h.erase(it) : std::next(it);
        if (round % 8 == 3) {  // erase half in random order, so runs also merge from both sides
            std::vector<int*> ps;
            for (int& x : h) ps.push_back(&x);
            std::shuffle(ps.begin(), ps.end(), r);
            for (std::size_t j = 0; j < ps.size() / 2; ++j) h.erase(h.get_iterator(ps[j]));
        }
        if (round % 5 == 0) { hive<int> o(h.block_capacity_limits()); for (int i = 0; i < 300; ++i) o.insert(-1 - i); h.splice(o); }
        if (round % 7 == 0) h.reshape(hive_limits(4, 64));

        std::vector<int> a(h.begin(), h.end()), b;
        for_each(h, [&](int& x) { b.push_back(x); });
        EXPECT_TRUE(a == b);
        b.clear();
        const hive<int>& ch = h;
        for_each(ch, [&](const int& x) { b.push_back(x); });
        EXPECT_TRUE(a == b);
        b.clear();
        for (auto blk : h.blocks()) blk.for_each([&](int& x) { b.push_back(x); });
        EXPECT_TRUE(a == b);
        auto counter = for_each(h, [k = 0](int&) mutable { ++k; return k; });  // returns f
        (void)counter;

        const int m = 1 + int(r() % 7);
        std::vector<int> kept, seen;
        for (int x : a) if (x % m != 0) kept.push_back(x);
        const auto erased = erase_if(h, [&](const int& x) { seen.push_back(x); return x % m == 0; });
        EXPECT_TRUE(seen == a);
        EXPECT_TRUE(erased == a.size() - kept.size());
        EXPECT_TRUE(std::vector<int>(h.begin(), h.end()) == kept && h.size() == kept.size());
        for (int i = 0; i < 200; ++i) h.insert(100000 + i);
        EXPECT_TRUE(h.size() == kept.size() + 200);
        EXPECT_TRUE(erase_if(h, [](const int&) { return true; }) == kept.size() + 200);
        EXPECT_TRUE(h.empty() && h.begin() == h.end());
        h.insert(5);
        EXPECT_TRUE(h.size() == 1 && *h.begin() == 5);
    }
}

// blocks().size(): O(1) count of active blocks, checked against a walk of the list after
// every kind of operation that adds, removes or moves blocks.
template <class H>
std::size_t walked_blocks(const H& h) {
    std::size_t n = 0;
    for (auto blk : h.blocks()) { (void)blk; ++n; }
    return n;
}
void test_block_count() {
    static_assert(std::ranges::sized_range<decltype(std::declval<hive<int>&>().blocks())>);
    static_assert(std::ranges::sized_range<decltype(std::declval<const hive<int>&>().blocks())>);
    std::mt19937_64 r(13);
#define CHECK_BLOCKS(h) EXPECT_TRUE((h).blocks().size() == walked_blocks(h) && (h).blocks().empty() == ((h).blocks().size() == 0))
    hive<int> e;
    EXPECT_TRUE(e.blocks().size() == 0 && e.blocks().empty());
    for (int round = 0; round < 60; ++round) {
        hive<int> h(hive_limits(4, 16 + r() % 48));
        for (int i = 0; i < 2000; ++i) h.insert(int(r() % 500));
        CHECK_BLOCKS(h);
        for (auto it = h.begin(); it != h.end();) it = (r() % 3 == 0) ? h.erase(it) : std::next(it);
        CHECK_BLOCKS(h);
        erase_if(h, [&](int x) { return x % 5 == 0; });  // empties some blocks
        CHECK_BLOCKS(h);
        { auto first = std::next(h.begin(), h.size() / 4), last = std::next(first, h.size() / 2); h.erase(first, last); }
        CHECK_BLOCKS(h);
        for (int i = 0; i < 300; ++i) h.insert(i);  // reuses reserved blocks
        CHECK_BLOCKS(h);
        hive<int> o(h.block_capacity_limits());
        for (int i = 0; i < 400; ++i) o.insert(-i);
        h.splice(o);
        CHECK_BLOCKS(h); CHECK_BLOCKS(o); EXPECT_TRUE(o.blocks().size() == 0);
        switch (round % 6) {
            case 0: h.reshape(hive_limits(8, 8)); break;
            case 1: h.shrink_to_fit(); break;
            case 2: h.sort(); h.unique(); break;
            case 3: h.trim_capacity(); break;
            case 4: { hive<int> c(h); CHECK_BLOCKS(c); hive<int> m(std::move(c)); CHECK_BLOCKS(m); CHECK_BLOCKS(c);
                      hive<int> t; t = m; CHECK_BLOCKS(t); t.swap(h); CHECK_BLOCKS(t); CHECK_BLOCKS(h);
                      hive<int> u; u = std::move(t); CHECK_BLOCKS(u); CHECK_BLOCKS(t); break; }
            case 5: h.assign(std::size_t(r() % 3000), 7); break;
        }
        CHECK_BLOCKS(h);
        h.clear();
        CHECK_BLOCKS(h); EXPECT_TRUE(h.blocks().empty());
        h.insert(1);
        EXPECT_TRUE(h.blocks().size() == 1);
    }
#undef CHECK_BLOCKS
}

// blocks(): the block views together visit exactly begin()..end(), in order, with correct sizes,
// through every pattern of erasure, splice and reshape.
void test_blocks() {
    std::mt19937_64 r(7);
    for (int round = 0; round < 40; ++round) {
        hive<int> h(hive_limits(1 + r() % 8, 16 + r() % 200));
        for (int i = 0; i < 3000; ++i) h.insert(i);
        const int keep = 2 + int(r() % 5);   // erase about 1 in keep
        for (auto it = h.begin(); it != h.end();) it = (r() % keep == 0) ? h.erase(it) : std::next(it);
        if (round % 3 == 0) { hive<int> o(h.block_capacity_limits()); for (int i = 0; i < 500; ++i) o.insert(-i); h.splice(o); }
        if (round % 7 == 0) h.reshape(hive_limits(4, 64));
        std::vector<int> a(h.begin(), h.end()), b;
        std::size_t total = 0, cap = 0;
        const hive_limits lim = h.block_capacity_limits();
        for (auto blk : h.blocks()) {
            std::size_t n = 0;
            for (int& x : blk) { b.push_back(x); ++n; }
            EXPECT_TRUE(n == blk.size() && !blk.empty());
            EXPECT_TRUE(blk.size() <= blk.capacity() && blk.capacity() <= lim.max);
            total += blk.size();
            cap += blk.capacity();
        }
        EXPECT_TRUE(a == b && total == h.size());
        EXPECT_TRUE(cap <= h.capacity());  // reserved blocks count in h.capacity() only
        h.trim_capacity();                 // frees the reserved blocks, so now the two agree
        cap = 0;
        for (auto blk : h.blocks()) cap += blk.capacity();
        EXPECT_TRUE(cap == h.capacity());
        // block(pos): every element maps to the view blocks() gives for its block.
        for (auto blk : h.blocks()) {
            for (auto it = blk.begin(); it != blk.end(); ++it) {
                auto mine = h.block(it);
                EXPECT_TRUE(mine.begin() == blk.begin() && mine.end() == blk.end() &&
                            mine.size() == blk.size() && mine.capacity() == blk.capacity());
            }
            auto cb = std::as_const(h).block(blk.begin());
            static_assert(std::is_same_v<decltype(cb.begin()), hive<int>::const_iterator>);
            static_assert(std::is_same_v<decltype(h.block(blk.begin()).begin()), hive<int>::iterator>);
            EXPECT_TRUE(cb.begin() == blk.begin() && cb.size() == blk.size());
        }
        const hive<int>& c = h;
        std::size_t cn = 0;
        for (auto blk : c.blocks()) for (const int& x : blk) { (void)x; ++cn; }
        EXPECT_TRUE(cn == h.size());
        for (auto blk : h.blocks()) for (int& x : blk) x += 1;   // mutable through a block view
        EXPECT_TRUE(a.empty() || *h.begin() == a.front() + 1);
    }
    hive<int> empty;
    EXPECT_TRUE(empty.blocks().empty() && empty.blocks().begin() == empty.blocks().end());
    static_assert(std::forward_iterator<decltype(empty.blocks().begin())>);
}
#endif

// Each test must leave no element alive and no construction set to throw.
class Hive : public ::testing::Test {
  protected:
    void SetUp() override { live_objects = 0; throw_countdown = -1; }
    void TearDown() override {
        EXPECT_EQ(live_objects, 0) << "elements leaked or destroyed twice";
        throw_countdown = -1;
    }
};

#ifdef HIVE_SCALABLE
#ifdef HIVE_MARKERS
TEST_F(Hive, MarkerSpacing) {
    std::printf("marker spacing: int %zu, Twelve %zu, Obj %zu (default for long: %zu, 64B: %zu)\n",
                hive<int>::marker_spacing(), hive<Twelve>::marker_spacing(), hive<Obj>::marker_spacing(),
                hive<long>::marker_spacing(), hive<std::array<char, 64>>::marker_spacing());
}
#endif
#else
TEST_F(Hive, GetIteratorRejectsForeignPointers) {
    {   // foreign, erased and reserved-block pointers are rejected safely
        hive<int> h{1, 2, 3}, other{4};
        int local = 0;
        EXPECT_TRUE(h.get_iterator(&local) == h.end());
        EXPECT_TRUE(h.get_iterator(&*other.begin()) == h.end());
        const int* gone = &*h.begin();
        h.erase(h.begin());
        EXPECT_TRUE(h.get_iterator(gone) == h.end());
        h.clear();
        EXPECT_TRUE(h.get_iterator(gone) == h.end());

        // pointer into a freed block (ASan flags any read of the dead header)
        hive<int> f(hive_limits(4, 4));
        for (int i = 0; i < 40; ++i) f.insert(i);
        const int* freed = &*std::next(f.begin(), 21);
        f.clear();
        f.trim_capacity();
        for (int i = 0; i < 40; ++i) f.insert(i);
        EXPECT_TRUE(f.get_iterator(freed) == f.end() || *f.get_iterator(freed) >= 0);

        // after splice, the source must no longer claim the moved elements
        hive<int> a(hive_limits(4, 4)), b(hive_limits(4, 4));
        for (int i = 0; i < 20; ++i) b.insert(i);
        const int* moved = &*std::next(b.begin(), 9);
        a.splice(b);
        EXPECT_TRUE(b.get_iterator(moved) == b.end());
        EXPECT_TRUE(a.get_iterator(moved) != a.end() && *a.get_iterator(moved) == *moved);
    }
}
#endif

TEST_F(Hive, ChurnGetIteratorInt) { churn_get_iterator<int>([](int i) { return i; }, 1); }
TEST_F(Hive, ChurnGetIteratorTwelve) { churn_get_iterator<Twelve>([](int i) { return Twelve{i, i, i}; }, 2); }
TEST_F(Hive, ChurnGetIteratorObj) { churn_get_iterator<Obj>([](int i) { return Obj(i); }, 3); }
TEST_F(Hive, SpliceReusesSpace) { test_splice_reuses_space(); }
#ifdef HIVE_EXTENSIONS
TEST_F(Hive, Blocks) { test_blocks(); }
TEST_F(Hive, ForEachAndEraseIf) { test_for_each_and_erase_if(); }
TEST_F(Hive, BlockCount) { test_block_count(); }
#endif
TEST_F(Hive, Interface) { test_interface(); }
TEST_F(Hive, ReserveAndCapacity) { test_reserve_and_capacity(); }
TEST_F(Hive, HardLimitBlocks) { test_hard_limit_blocks(); }
TEST_F(Hive, SortUnique) { test_sort_unique(); }
TEST_F(Hive, ThrowAtEveryAppendPosition) { test_throw_at_every_append_position(); }
TEST_F(Hive, ExceptionsInBulk) { test_exceptions_in_bulk(); }
TEST_F(Hive, Allocator) { test_allocator(); }

// Random operations against a multiset, six seeds each, at the block capacity limits that the
// parameter (0 to 5) picks from this list.
class HiveRandom : public Hive, public ::testing::WithParamInterface<int> {};
TEST_P(HiveRandom, AgainstMultiset) {
    static const hive_limits limits[] = {{1, 1}, {1, 2}, {2, 3}, {3, 8}, {8, 64}, {8, 8192}};
    hive_limits lim = limits[GetParam()];
#ifdef HIVE_CAPPED
    const std::size_t hard = hive<Obj>::block_capacity_hard_limits().max;
    lim = hive_limits(std::min(lim.min, hard), std::min(lim.max, hard));
#endif
    for (int rep = 0; rep < 6; ++rep) {
        const unsigned seed = unsigned(GetParam() * 6 + rep + 1);
        SCOPED_TRACE(::testing::Message() << "seed " << seed);
        random_test(lim, seed, 4000);
    }
}
INSTANTIATE_TEST_SUITE_P(Limits, HiveRandom, ::testing::Range(0, 6));
