// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Shared support for the hive test suite: which hive is under test, element and allocator types
// that count what they do, a reference-model validator, and the fixture every test uses.
//
// The suite is one program per implementation, built from these files (tests/hive/README.md):
//   construction_test.cpp     [hive.cons], [container.alloc.reqmts]
//   iterators_test.cpp        [hive.overview], [container.reqmts], [container.rev.reqmts],
//                             get_iterator from [hive.operations]
//   capacity_test.cpp         [hive.capacity]
//   modifiers_test.cpp        [hive.modifiers]
//   operations_test.cpp       [hive.operations]: splice, unique, sort
//   erasure_test.cpp          [hive.erasure]: erase, erase_if
//   exception_safety_test.cpp the exception guarantees stated across those subclauses
//   extensions_test.cpp       beyond std::hive: blocks(), block(), for_each, marker spacing
//   integration_test.cpp      whole workloads and randomised runs against a reference model
//
// Pick the implementation with a definition (the default is hive_simple, the reference):
//   -DHIVE_BITMAP     detail::hive_bitmap       (hive<T>)
//   -DHIVE_SKIPFIELD  detail::hive_skipfield    (hive<T, std::allocator<T>, hive_layout::skipfield>)
//   -DHIVE_PLF        plf::hive, plf_hive.h on the include path (a survey: plf fails a few checks)
// With -DMMJ_HIVE_EXTENSIONS=0 the suite checks the standard interface alone: the tests of
// extensions are left out.
//
// Section references are to the C++26 working draft (https://eel.is/c++draft/hive).
#pragma once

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
#include <mmj/containers/hive.hpp>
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
#include <mmj/containers/hive.hpp>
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
#include <mmj/containers/hive/simple.hpp>
namespace reference_impl {
template <class T, class A = std::allocator<T>>
using hive = mmj::containers::hive_simple<T, A>;
using mmj::containers::from_range;
using mmj::containers::hive_limits;
}  // namespace reference_impl
namespace impl = reference_impl;
#endif

// The extensions beyond std::hive: blocks(), hive_block and h.for_each(f).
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

// [hive.overview]/4: limits outside the hard limits, or min > max, are erroneous with
// implementation-defined effects. Ours throw std::length_error; plf throws its own exception.
#ifdef HIVE_PLF
#define LIMIT_ERROR std::exception
#else
#define LIMIT_ERROR std::length_error
#endif

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <iterator>
#include <set>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

using impl::hive;
using impl::hive_limits;

// ------------------------------------------------------------------------------------------------
// Element types
// ------------------------------------------------------------------------------------------------

struct Obj;
struct Twelve { int a, b, c; };
// Markers on every slot, so get_iterator's marker path is exercised on small hives too.
#ifdef HIVE_MARKERS
template <> struct HIVE_MARKERS::hive_marker_spacing<Obj> : std::integral_constant<std::size_t, 1> {};
template <> struct HIVE_MARKERS::hive_marker_spacing<int> : std::integral_constant<std::size_t, 1> {};
template <> struct HIVE_MARKERS::hive_marker_spacing<char> : std::integral_constant<std::size_t, 1> {};
template <> struct HIVE_MARKERS::hive_marker_spacing<Twelve> : std::integral_constant<std::size_t, 1> {};
#endif

// Live Obj count, checked by the fixture after every test: no leak, no double destruction.
inline long live_objects = 0;
// When it counts down to 0, the next throwing construction of an Obj throws 42 (-1: never).
inline long throw_countdown = -1;
// Constructions and assignments, for "exactly one object is constructed" contracts.
inline long constructions = 0;
inline long assignments = 0;

// An element with a non-trivial destructor, a heap allocation for ASan to watch, a value
// constructor and copy that can be made to throw, and a noexcept move.
struct Obj {
    int id;
    std::string pad;
    explicit Obj(int i) : id(i), pad(32, char('a' + (i % 26 + 26) % 26)) { maybe_throw(); ++live_objects; ++constructions; }
    Obj(const Obj& o) : id(o.id), pad(o.pad) { maybe_throw(); ++live_objects; ++constructions; }
    Obj(Obj&& o) noexcept : id(o.id), pad(std::move(o.pad)) { ++live_objects; ++constructions; }
    Obj& operator=(const Obj& o) { id = o.id; pad = o.pad; ++assignments; return *this; }
    Obj& operator=(Obj&& o) noexcept { id = o.id; pad = std::move(o.pad); ++assignments; return *this; }
    ~Obj() { --live_objects; }
    static void maybe_throw() {
        if (throw_countdown > 0 && --throw_countdown == 0) throw 42;
    }
    friend bool operator==(const Obj& a, const Obj& b) { return a.id == b.id; }
    friend bool operator<(const Obj& a, const Obj& b) { return a.id < b.id; }
};

// Default-constructible, to check value-initialisation in hive(n).
struct Defaulted {
    int v = 17;
};

// ------------------------------------------------------------------------------------------------
// A stateful allocator that counts bytes and carries a tag; equal only to allocators with the
// same tag, and propagates on nothing (the hard case for [container.alloc.reqmts]).
// ------------------------------------------------------------------------------------------------

inline long live_bytes = 0;
template <class T, bool Propagate = false>
struct counting_alloc {
    using value_type = T;
    int tag = 0;
    counting_alloc() = default;
    explicit counting_alloc(int t) : tag(t) {}
    template <class U> counting_alloc(const counting_alloc<U, Propagate>& o) : tag(o.tag) {}
    template <class U> struct rebind { using other = counting_alloc<U, Propagate>; };
    T* allocate(std::size_t n) { live_bytes += long(n * sizeof(T)); return std::allocator<T>().allocate(n); }
    void deallocate(T* p, std::size_t n) { live_bytes -= long(n * sizeof(T)); std::allocator<T>().deallocate(p, n); }
    template <class U> bool operator==(const counting_alloc<U, Propagate>& o) const { return tag == o.tag; }
    using propagate_on_container_move_assignment = std::bool_constant<Propagate>;
    using propagate_on_container_copy_assignment = std::bool_constant<Propagate>;
    using propagate_on_container_swap = std::bool_constant<Propagate>;
    using is_always_equal = std::false_type;
};

// ------------------------------------------------------------------------------------------------
// Observers and the reference-model check
// ------------------------------------------------------------------------------------------------

// Element ids in iteration order.
template <class H>
std::vector<int> ids(const H& h) {
    std::vector<int> v;
    for (auto& x : h) v.push_back(x.id);
    return v;
}

// Elements in iteration order (for hives of plain values).
template <class H>
std::vector<typename H::value_type> values(const H& h) {
    return std::vector<typename H::value_type>(h.begin(), h.end());
}

// The elements as a multiset: what a hive holds, whatever their order.
template <class H>
std::multiset<int> id_set(const H& h) {
    std::multiset<int> s;
    for (auto& x : h) s.insert(x.id);
    return s;
}

// Every observable property of a hive of Obj against a multiset of ids: size and empty agree
// with the model, capacity covers size, forward and reverse iteration visit the same elements in
// mirror order, distance matches size, iterators are strictly ordered in iteration order
// ([hive.overview]/6), and get_iterator round-trips every element.
template <class H>
void validate(const H& h, const std::multiset<int>& ref) {
    EXPECT_EQ(h.size(), ref.size());
    EXPECT_EQ(h.empty(), ref.empty());
    EXPECT_GE(h.capacity(), h.size());

    std::vector<int> fwd = ids(h);
    EXPECT_EQ(fwd.size(), ref.size());
    EXPECT_EQ(std::multiset<int>(fwd.begin(), fwd.end()), ref);

    std::vector<int> bwd;
    for (auto it = h.rbegin(); it != h.rend(); ++it) bwd.push_back(it->id);
    std::reverse(bwd.begin(), bwd.end());
    EXPECT_EQ(bwd, fwd);

    using std::distance;
    EXPECT_EQ(distance(h.begin(), h.end()), (long)h.size());
#ifdef HIVE_NEGATIVE_DISTANCE
    EXPECT_EQ(distance(h.end(), h.begin()), -(long)h.size());
#endif

    auto prev = h.end();
    for (auto it = h.begin(); it != h.end(); ++it) {
        if (prev != h.end()) { EXPECT_TRUE(prev < it && it > prev && (prev <=> it) < 0); }
        EXPECT_TRUE(h.get_iterator(&*it) == it);
        prev = it;
    }
}

template <class H>
void validate(const H& h) { validate(h, id_set(h)); }

// A hive of Obj ids 0..n-1 with every k-th element erased (k = 0: none), so blocks have holes.
inline hive<Obj> holey_hive(int n, int k, hive_limits lim = hive_limits(4, 16)) {
    hive<Obj> h(lim);
    for (int i = 0; i < n; ++i) h.emplace(i);
    if (k > 0)
        for (auto it = h.begin(); it != h.end();) it = (it->id % k == 0) ? h.erase(it) : std::next(it);
    return h;
}

// Clamp test limits to the implementation's hard limits (hive_bitmap caps blocks at 4096 slots,
// plf small types at 255).
template <class T>
hive_limits clamp_to_hard(hive_limits lim) {
    const auto hard = hive<T>::block_capacity_hard_limits();
    return hive_limits(std::clamp<std::size_t>(lim.min, hard.min, hard.max),
                       std::clamp<std::size_t>(lim.max, hard.min, hard.max));
}

// Hives of int whose iteration order differs from allocation order in every way the
// implementations allow, for the ordering tests: holes in every block; front blocks emptied and
// refilled, so reserved blocks are reused at the tail; whole middle blocks erased; holey donors
// spliced in (before and after further inserts); a reallocating reshape; and sort plus unique.
// Each comes with a name for failure messages.
inline std::vector<std::pair<const char*, hive<int>>> ordering_scenarios() {
    std::vector<std::pair<const char*, hive<int>>> out;
    const hive_limits lim(4, 16);
    auto filled = [&](int n) { hive<int> h(lim); for (int i = 0; i < n; ++i) h.insert(i); return h; };
    {
        hive<int> h = filled(300);
        for (auto it = h.begin(); it != h.end();) it = (*it % 3 == 0) ? h.erase(it) : std::next(it);
        out.emplace_back("holes in every block", std::move(h));
    }
    {
        hive<int> h = filled(200);
        for (int round = 0; round < 6; ++round) {
            for (int i = 0; i < 40 && !h.empty(); ++i) h.erase(h.begin());   // empty the front blocks
            for (int i = 0; i < 40; ++i) h.insert(1000 * (round + 1) + i);   // reuse them at the tail
        }
        out.emplace_back("front blocks reused at the tail", std::move(h));
    }
    {
        hive<int> h = filled(200);
        h.erase(std::next(h.begin(), 50), std::next(h.begin(), 150));
        for (int i = 0; i < 120; ++i) h.insert(-i);
        out.emplace_back("middle blocks erased, then refilled", std::move(h));
    }
    {
        hive<int> h = filled(100);
        for (int k = 0; k < 3; ++k) {
            hive<int> donor = filled(60);
            for (auto it = donor.begin(); it != donor.end();) it = (*it % 4 == 1) ? donor.erase(it) : std::next(it);
            h.splice(donor);
            for (int i = 0; i < 25; ++i) h.insert(5000 + k * 100 + i);
        }
        out.emplace_back("holey donors spliced in", std::move(h));
    }
    {
        hive<int> h = filled(150);
        for (auto it = h.begin(); it != h.end();) it = (*it % 5 == 0) ? h.erase(it) : std::next(it);
        h.reshape(hive_limits(3, 5));
        for (int i = 0; i < 30; ++i) h.insert(-i);
        out.emplace_back("reshaped to smaller blocks", std::move(h));
    }
    {
        hive<int> h(lim);
        for (int i = 0; i < 300; ++i) h.insert((i * 37) % 101);
        for (auto it = h.begin(); it != h.end();) it = (*it % 7 == 0) ? h.erase(it) : std::next(it);
        h.sort();
        h.unique();
        out.emplace_back("sorted and made unique", std::move(h));
    }
    return out;
}

// ------------------------------------------------------------------------------------------------
// Fixture: each test must leave no element alive and no construction set to throw. Every test
// suite is an alias of it, so test names read <Category>.<Contract>.
// ------------------------------------------------------------------------------------------------

class HiveTest : public ::testing::Test {
  protected:
    void SetUp() override { live_objects = 0; throw_countdown = -1; constructions = 0; assignments = 0; }
    void TearDown() override {
        EXPECT_EQ(live_objects, 0) << "elements leaked or destroyed twice";
        throw_countdown = -1;
    }
};
