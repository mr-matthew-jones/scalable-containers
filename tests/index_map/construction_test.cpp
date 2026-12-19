// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// index_map (both layouts): construction, move, the moved-from state and clone().
// Every typed test runs once per layout (Dense, Packed).
//
// Clause labels name the analogous promise of std::map (C++23, N4950). index_map is move-only:
// clone() stands in for the copy constructor.
//
// Sections
//   1. Default construction          [container.reqmts]  X u;  postcondition u.empty()
//   2. Construction with a capacity  explicit; length_error past max_size() as [vector.capacity]
//   3. Move                          [container.reqmts]  X u(rv); a = rv;  old values destroyed
//   4. Moved-from state              stronger than [lib.types.movedfrom]: empty, capacity 0, usable
//   5. clone()                       [container.reqmts]  X u(a);  u == a, independent; only for
//                                    copyable values
#include "support/map_test_support.hpp"

#include <memory>
#include <string>
#include <type_traits>
#include <utility>

using namespace mmj::containers;
using namespace map_test;


template <class M> concept CanClone = requires(const M& m) { m.clone(); };

// =============================================================================================
// 1. Default construction
// =============================================================================================

LAYOUT_TEST(Construction, DefaultIsEmptyWithZeroCapacity) {
    using M = map_of<TestLayout, int>;
    const M m;
    EXPECT_EQ(m.capacity(), 0u);
    EXPECT_TRUE(m.empty());
    EXPECT_EQ(m.size(), 0u);
    EXPECT_TRUE(m.begin() == m.end());
    EXPECT_FALSE(m.contains(0));
}

// =============================================================================================
// 2. Construction with a capacity
// =============================================================================================

LAYOUT_TEST(Construction, CapacityConstructorGivesThatCapacityAndNoEntries) {
    using M = map_of<TestLayout, std::string>;
    for (std::size_t cap : {std::size_t{1}, std::size_t{64}, std::size_t{65}, std::size_t{100000}}) {
        const M m(cap);
        EXPECT_EQ(m.capacity(), cap);
        EXPECT_EQ(m.keys().capacity(), cap);
        EXPECT_TRUE(m.empty());
        EXPECT_TRUE(m.begin() == m.end());
    }
}

LAYOUT_TEST(Construction, CapacityConstructorIsExplicit) {
    using M = map_of<TestLayout, int>;
    static_assert(std::is_constructible_v<M, std::size_t>);
    static_assert(!std::is_convertible_v<std::size_t, M>);
}

#if SIZE_MAX > UINT32_MAX   // max_size() + 1 must fit in size_t
LAYOUT_TEST(Construction, CapacityAboveMaxSizeThrowsLengthError) {
    using M = map_of<TestLayout, int>;
    EXPECT_THROW(M(M::max_size() + 1), std::length_error);
}
#endif

TEST(ConstructionKeyType, SixteenBitKeysRefuseACapacityTheyCannotIndex) {
    EXPECT_THROW((index_map<std::uint16_t, int, index_map_layout::dense>(70000)), std::length_error);
    EXPECT_THROW((index_map<std::uint16_t, int, index_map_layout::packed>(70000)), std::length_error);
}

// =============================================================================================
// 3. Move
// =============================================================================================

LAYOUT_TEST(Construction, IsMoveOnlyWithNoexceptMoves) {
    using M = map_of<TestLayout, int>;
    static_assert(std::is_nothrow_move_constructible_v<M> && std::is_nothrow_move_assignable_v<M>);
    static_assert(!std::is_copy_constructible_v<M> && !std::is_copy_assignable_v<M>);
}

LAYOUT_TEST(Construction, MoveConstructionTransfersTheEntries) {
    using M = map_of<TestLayout, std::string>;
    M a(100);
    a.try_emplace(7, "x");
    a.try_emplace(70, "y");
    M b(std::move(a));
    EXPECT_EQ(b.capacity(), 100u);
    EXPECT_EQ(b.size(), 2u);
    EXPECT_EQ(b.at(7), "x");
    EXPECT_EQ(b.at(70), "y");
}

LAYOUT_TEST(Construction, MoveAssignmentReplacesAndDestroysTheOldEntries) {
    using T = Tracked<true>;
    LeakCheck<T> leaks;
    using M = map_of<TestLayout, T>;
    M a(100), b(50);
    a.try_emplace(1, 10);
    b.try_emplace(2, 20);
    b.try_emplace(3, 30);
    EXPECT_EQ(T::live, 3);
    b = std::move(a);
    EXPECT_EQ(T::live, 1);                      // b's two old values were destroyed
    EXPECT_EQ(b.capacity(), 100u);
    EXPECT_EQ(b.at(1).v, 10);
    EXPECT_FALSE(b.contains(2));
}

LAYOUT_TEST(Construction, SelfMoveAssignmentKeepsTheMap) {
    using M = map_of<TestLayout, int>;
    M m(100);
    m.try_emplace(4, 40);
    M& alias = m;
    m = std::move(alias);
    EXPECT_EQ(m.capacity(), 100u);
    EXPECT_EQ(m.at(4), 40);
    EXPECT_TRUE(valid(m));
}

// =============================================================================================
// 4. Moved-from state
// =============================================================================================

LAYOUT_TEST(Construction, MovedFromIsEmptyWithZeroCapacity) {
    using M = map_of<TestLayout, std::string>;
    M m(100);
    m.try_emplace(7, "x");
    M m2(std::move(m));
    EXPECT_TRUE(m.empty());
    EXPECT_EQ(m.size(), 0u);
    EXPECT_EQ(m.capacity(), 0u);
    EXPECT_TRUE(m.begin() == m.end());
    EXPECT_FALSE(m.contains(7));
    EXPECT_TRUE(valid(m));
    EXPECT_EQ(m2.at(7), "x");
}

LAYOUT_TEST(Construction, MovedFromIsUsableAfterReserve) {
    using M = map_of<TestLayout, std::string>;
    M m(100);
    m.try_emplace(7, "x");
    M m2(std::move(m));
    m.reserve(50);
    m.try_emplace(3, "y");
    EXPECT_EQ(m.at(3), "y");
    EXPECT_EQ(m.size(), 1u);
    EXPECT_TRUE(valid(m));
}

LAYOUT_TEST(Construction, MoveAssignedFromIsEmptyAndUsable) {
    using M = map_of<TestLayout, int>;
    M a(100), b(10);
    a.try_emplace(5, 1);
    b = std::move(a);
    EXPECT_TRUE(a.empty());
    EXPECT_EQ(a.capacity(), 0u);
    EXPECT_TRUE(valid(a));
    a.reserve(10);
    a.try_emplace(3, 3);
    EXPECT_EQ(a.size(), 1u);
    EXPECT_TRUE(valid(a));
}

// =============================================================================================
// 5. clone()
// =============================================================================================

LAYOUT_TEST(Construction, CloneIsEqualAndIndependent) {
    using T = Tracked<true>;
    LeakCheck<T> leaks;
    using M = map_of<TestLayout, T>;
    M m(1000);
    for (std::uint32_t k = 0; k < 1000; k += 3) m.try_emplace(k, int(k));
    M c = m.clone();
    EXPECT_EQ(c.capacity(), m.capacity());
    std::map<std::uint32_t, int> ref;
    for (std::uint32_t k = 0; k < 1000; k += 3) ref[k] = int(k);
    EXPECT_TRUE(same(c, ref));
    c.at(3).v = -1;                             // changing the copy leaves the source alone
    c.erase(6);
    EXPECT_TRUE(same(m, ref));
}

LAYOUT_TEST(Construction, CloneNeedsCopyableValues) {
    static_assert(!CanClone<map_of<TestLayout, std::unique_ptr<int>>>);
    static_assert(CanClone<map_of<TestLayout, int>>);
}
