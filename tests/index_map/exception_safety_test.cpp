// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// index_map (both layouts): exception safety. When a value's constructor or copy throws, the
// operation either completes or leaves the map exactly as it was (the strong guarantee), and no
// value is leaked or destroyed twice. Values are Tracked<false>: their move may throw, so
// reallocation copies them (std::move_if_noexcept), and throwIn picks which construction throws.
//
// Clause labels (C++23, N4950):
//   [associative.reqmts.except]   for std::map: a throwing insert of one element has no effect
//   [res.on.exception.handling]   library functions give at least the basic guarantee
//   [vector.modifiers]            the move_if_noexcept rule that packed's value vector follows
//
// Sections
//   1. Insertion        try_emplace, operator[], insert_or_assign (insert path)
//   2. Reallocation     reserve, shrink_to_fit
//   3. Copies           clone
#include "support/map_test_support.hpp"

#include <stdexcept>
#include <type_traits>

using namespace mmj::containers;
using namespace map_test;

using T = Tracked<false>;

// A map with keys 0, 3, 6, ... below 1000, each holding its key.
template <class L>
map_of<L, T> sample() {
    map_of<L, T> m(1000);
    for (std::uint32_t k = 0; k < 1000; k += 3) m.try_emplace(k, int(k));
    return m;
}

// The map still holds exactly sample()'s entries, with no extra live values.
template <class M>
void expect_unchanged(const M& m, int liveBefore) {
    EXPECT_EQ(T::live, liveBefore);
    EXPECT_EQ(m.capacity(), 1000u);
    std::map<std::uint32_t, int> ref;
    for (std::uint32_t k = 0; k < 1000; k += 3) ref[k] = int(k);
    EXPECT_TRUE(same(m, ref));
}

// =============================================================================================
// 1. Insertion
// =============================================================================================

LAYOUT_TEST(ExceptionSafety, ThrowingTryEmplaceLeavesTheMapUnchanged) {
    LeakCheck<T> leaks;
    auto m = sample<TestLayout>();
    const int live = T::live;
    T::throwIn = 0;                              // the new value's construction throws
    EXPECT_THROW(m.try_emplace(1, 5), std::runtime_error);
    EXPECT_FALSE(m.contains(1));
    expect_unchanged(m, live);
}

LAYOUT_TEST(ExceptionSafety, ThrowingSubscriptLeavesTheMapUnchanged) {
    LeakCheck<T> leaks;
    auto m = sample<TestLayout>();
    const int live = T::live;
    T::throwIn = 0;
    EXPECT_THROW(m[2], std::runtime_error);
    EXPECT_FALSE(m.contains(2));
    expect_unchanged(m, live);
}

LAYOUT_TEST(ExceptionSafety, ThrowingInsertOrAssignOfANewKeyLeavesTheMapUnchanged) {
    LeakCheck<T> leaks;
    auto m = sample<TestLayout>();
    const T value(7);
    const int live = T::live;
    T::throwIn = 0;                              // copying `value` into the map throws
    EXPECT_THROW(m.insert_or_assign(4, value), std::runtime_error);
    EXPECT_FALSE(m.contains(4));
    T::throwIn = -1;
    EXPECT_EQ(T::live, live);
}

// =============================================================================================
// 2. Reallocation
// =============================================================================================
// Dense moves (here: copies) every value on reallocation; packed's reserve does not touch the
// values. Either way the call must succeed or change nothing.

LAYOUT_TEST(ExceptionSafety, ThrowingReserveLeavesTheMapUnchanged) {
    LeakCheck<T> leaks;
    auto m = sample<TestLayout>();
    const int live = T::live;
    T::throwIn = 4;                              // the fifth value construction throws
    bool threw = false;
    try { m.reserve(50000); } catch (const std::runtime_error&) { threw = true; }
    T::throwIn = -1;
    if (threw) {
        expect_unchanged(m, live);
    } else {
        EXPECT_EQ(m.capacity(), 50000u);
        EXPECT_EQ(m.size(), 334u);
    }
}

// Dense copies every value on reallocation, so the test above does take its throw path there.
TEST(ExceptionSafetyDense, ReserveThrowsWhenACopyThrows) {
    LeakCheck<T> leaks;
    dense_map<T> m(1000);
    for (std::uint32_t k = 0; k < 1000; k += 3) m.try_emplace(k, int(k));
    T::throwIn = 4;
    EXPECT_THROW(m.reserve(50000), std::runtime_error);
    EXPECT_EQ(m.capacity(), 1000u);
}

LAYOUT_TEST(ExceptionSafety, ThrowingShrinkToFitLeavesTheEntries) {
    LeakCheck<T> leaks;
    auto m = sample<TestLayout>();
    m.reserve(100000);
    const int live = T::live;
    T::throwIn = 4;
    bool threw = false;
    try { m.shrink_to_fit(); } catch (const std::runtime_error&) { threw = true; }
    T::throwIn = -1;
    EXPECT_EQ(T::live, live);
    if (!threw) { EXPECT_EQ(m.capacity(), 1000u); }    // max key 999
    else if (std::is_same_v<TestLayout, DenseLayout>) { EXPECT_EQ(m.capacity(), 100000u); }   // rolled back
    EXPECT_EQ(m.size(), 334u);
    bool ok = true;
    m.for_each([&](std::uint32_t k, const T& v) { ok = ok && v.v == int(k); });
    EXPECT_TRUE(ok);
    EXPECT_TRUE(valid(m));
}

// =============================================================================================
// 3. Copies
// =============================================================================================

LAYOUT_TEST(ExceptionSafety, ThrowingCloneLeavesTheSourceUnchangedAndLeaksNothing) {
    LeakCheck<T> leaks;
    auto m = sample<TestLayout>();
    const int live = T::live;
    T::throwIn = 10;
    EXPECT_THROW((void)m.clone(), std::runtime_error);
    T::throwIn = -1;
    expect_unchanged(m, live);
}
