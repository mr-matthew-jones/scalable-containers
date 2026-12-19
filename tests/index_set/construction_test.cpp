// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// index_set: construction, move, the moved-from state and clone().
//
// Each test checks one promise. Where a standard container makes the same promise, the clause is
// named in [brackets] (C++23, N4950; paragraph numbers are left out because they move between
// editions). index_set is move-only: clone() stands in for the copy constructor.
//
// Sections
//   1. Default construction          [container.reqmts]  X u;  postcondition u.empty()
//   2. Construction with a capacity  [vector.cons], [vector.capacity] (length_error past max_size())
//   3. from_span                     [associative.reqmts.general]  X(i, j): inserts each element,
//                                    duplicates ignored for unique keys
//   4. Move construction/assignment  [container.reqmts]  X u(rv); a = rv;  [lib.types.movedfrom]
//   5. Moved-from state              stronger than [lib.types.movedfrom]: empty, capacity 0, usable
//   6. clone()                       [container.reqmts]  X u(a);  postcondition u == a
#include "support/set_test_support.hpp"

#include <cstdint>
#include <stdexcept>
#include <type_traits>
#include <utility>

using namespace mmj::containers;
using namespace set_test;

// =============================================================================================
// 1. Default construction
// =============================================================================================

TEST(Construction, DefaultIsEmptyWithZeroCapacity) {
    index_set s;
    EXPECT_EQ(s.capacity(), 0u);
    EXPECT_TRUE(s.empty());
    EXPECT_EQ(s.size(), 0u);
    EXPECT_TRUE(s.begin() == s.end());          // [container.reqmts] empty() <=> begin() == end()
    EXPECT_TRUE(s.validate());
}

TEST(Construction, DefaultAnswersEveryQueryAsEmpty) {
    index_set s;
    EXPECT_FALSE(s.contains(0));
    EXPECT_EQ(s.count(0), 0u);
    EXPECT_FALSE(s.min().has_value());
    EXPECT_FALSE(s.max().has_value());
    EXPECT_TRUE(s.lower_bound(0) == s.end());
    EXPECT_TRUE(s.extract().empty());
}

// =============================================================================================
// 2. Construction with a capacity
// =============================================================================================

TEST(Construction, CapacityConstructorGivesThatCapacityAndNoMembers) {
    for (std::size_t cap : kCapacities) {
        index_set s(cap);
        EXPECT_EQ(s.capacity(), cap);
        EXPECT_TRUE(s.empty()) << cap;
        EXPECT_EQ(s.size(), 0u) << cap;
        EXPECT_TRUE(s.begin() == s.end()) << cap;
        EXPECT_TRUE(s.validate()) << cap;
    }
}

TEST(Construction, CapacityConstructorIsExplicit) {
    static_assert(std::is_constructible_v<index_set, std::size_t>);
    static_assert(!std::is_convertible_v<std::size_t, index_set>);   // no index_set s = 100;
}

#if SIZE_MAX > UINT32_MAX   // max_size() + 1 must fit in size_t
// As std::vector(n) does for n > max_size(): length_error.
TEST(Construction, CapacityAboveMaxSizeThrowsLengthError) {
    EXPECT_THROW(index_set(index_set::max_size() + 1), std::length_error);
}
#endif

// =============================================================================================
// 3. from_span
// =============================================================================================

TEST(Construction, FromSpanIgnoresDuplicatesAndDefaultsToCapacityMaxPlusOne) {
    const List ids = {5, 3, 9, 3};
    index_set s = index_set::from_span(ids);
    EXPECT_EQ(s.capacity(), 10u);
    EXPECT_EQ(members(s), (List{3, 5, 9}));
    EXPECT_TRUE(s.validate());
}

TEST(Construction, FromSpanWithExplicitCapacity) {
    const List ids = {5, 3, 9};
    index_set s = index_set::from_span(ids, 1000);
    EXPECT_EQ(s.capacity(), 1000u);
    EXPECT_EQ(members(s), (List{3, 5, 9}));
}

TEST(Construction, FromSpanOfNothingIsEmpty) {
    const List ids;
    index_set s = index_set::from_span(ids);
    EXPECT_EQ(s.capacity(), 0u);
    EXPECT_TRUE(s.empty());
    index_set t = index_set::from_span(ids, 100);
    EXPECT_EQ(t.capacity(), 100u);
    EXPECT_TRUE(t.empty());
}

// =============================================================================================
// 4. Move construction and move assignment
// =============================================================================================

static_assert(std::is_nothrow_move_constructible_v<index_set>);
static_assert(std::is_nothrow_move_assignable_v<index_set>);
static_assert(!std::is_copy_constructible_v<index_set>);   // move-only: copy with clone()
static_assert(!std::is_copy_assignable_v<index_set>);

TEST(Construction, MoveConstructionTransfersTheContents) {
    Ref ref;
    index_set a = random_set(70000, 500, 151, ref);
    index_set b(std::move(a));
    EXPECT_EQ(b.capacity(), 70000u);
    expect_same(b, ref);
}

TEST(Construction, MoveAssignmentReplacesTheTargetsContents) {
    Ref ref;
    index_set a = random_set(70000, 500, 152, ref);
    index_set c(300);
    c.insert(7);
    c.insert(299);
    c = std::move(a);
    EXPECT_EQ(c.capacity(), 70000u);
    expect_same(c, ref);                        // nothing of the old contents survives
}

TEST(Construction, SelfMoveAssignmentKeepsTheSet) {
    index_set c(500);
    c.insert(42);
    index_set& alias = c;                       // an alias, so that the compiler does not flag a self-move
    c = std::move(alias);
    EXPECT_EQ(c.capacity(), 500u);
    EXPECT_EQ(members(c), (List{42}));
    EXPECT_TRUE(c.validate());
}

// =============================================================================================
// 5. Moved-from state
// =============================================================================================
// [lib.types.movedfrom] only promises "valid but unspecified". index_set promises more: the
// moved-from set is empty with capacity 0, every query works, and reserve() makes it usable again.

namespace {

void expect_moved_from_state(index_set& s) {
    // queries
    EXPECT_EQ(s.capacity(), 0u);
    EXPECT_TRUE(s.empty());
    EXPECT_EQ(s.size(), 0u);
    EXPECT_FALSE(s.min().has_value());
    EXPECT_FALSE(s.max().has_value());
    EXPECT_FALSE(s.contains(0));
    EXPECT_FALSE(s.contains(12345));
    EXPECT_EQ(s.count(7), 0u);
    EXPECT_TRUE(s.begin() == s.end());
    EXPECT_TRUE(s.lower_bound(5) == s.end());
    EXPECT_TRUE(s.validate());
    // traversal and expressions
    int n = 0;
    s.for_each([&](std::uint32_t) { ++n; });
    s.for_each_block([&](index_set::block_t) { ++n; });
    EXPECT_EQ(n, 0);
    EXPECT_TRUE(s.blocks().empty());
    EXPECT_TRUE((s & s).empty());
    EXPECT_EQ((s | s).to_set().capacity(), 0u);
    // modifiers that need no capacity
    EXPECT_EQ(s.erase(3), 0u);
    EXPECT_EQ(s.erase(1u << 31), 0u);
    s.clear();
    s.shrink_to_fit();
    EXPECT_TRUE(s.extract().empty());
    EXPECT_EQ(s.erase_if([](std::uint32_t) { return true; }), 0u);
    // copies
    index_set c = s.clone();
    EXPECT_EQ(c.capacity(), 0u);
    EXPECT_TRUE(c.empty());
    index_set d = s.clone(200);
    EXPECT_EQ(d.capacity(), 200u);
    // and it can be revived
    s.reserve(1000);
    s.insert(999);
    s.insert(5);
    EXPECT_EQ(s.size(), 2u);
    EXPECT_EQ(*s.min(), 5u);
    EXPECT_EQ(*s.max(), 999u);
    EXPECT_TRUE(s.validate());
}

}  // namespace

class MovedFrom : public ::testing::TestWithParam<std::size_t> {};

TEST_P(MovedFrom, MoveConstructedFromIsEmptyAndUsable) {
    const std::size_t cap = GetParam();
    index_set a(cap);
    if (cap) a.insert(std::uint32_t(cap - 1));
    index_set b(std::move(a));
    expect_moved_from_state(a);
}

TEST_P(MovedFrom, MoveAssignedFromIsEmptyAndUsable) {
    const std::size_t cap = GetParam();
    index_set a(cap);
    if (cap) a.insert(std::uint32_t(cap - 1));
    index_set c(cap);
    c = std::move(a);
    expect_moved_from_state(a);
}

// erase(i) is total, like std::set::erase(key): out-of-range indices are simply not members.
TEST_P(MovedFrom, OutOfRangeEraseOnTheTargetReturnsZero) {
    const std::size_t cap = GetParam();
    index_set a(cap);
    index_set c(std::move(a));
    EXPECT_EQ(c.capacity(), cap);
    EXPECT_EQ(c.erase(cap + 70), 0u);
    EXPECT_EQ(c.erase(cap * 3 + 1000), 0u);
}

INSTANTIATE_TEST_SUITE_P(Capacities, MovedFrom,
                         ::testing::Values(std::size_t{0}, std::size_t{10}, std::size_t{64}, std::size_t{65},
                                           std::size_t{100000}));

// =============================================================================================
// 6. clone()
// =============================================================================================

TEST(Clone, IsEqualToTheSource) {
    Ref ref;
    const index_set s = random_set(70000, 1000, 111, ref);
    const index_set c = s.clone();
    EXPECT_EQ(c.capacity(), s.capacity());
    expect_same(c, ref);
}

TEST(Clone, IsIndependentOfTheSource) {
    Ref ref;
    index_set s = random_set(70000, 1000, 112, ref);
    index_set c = s.clone();
    const Ref original = ref;

    s.insert(1);                                 // changing the source does not change the copy
    s.erase(*ref.begin());
    expect_same(c, original);

    c.insert(2);                                 // and changing the copy does not change the source
    Ref changedCopy = original;
    changedCopy.insert(2);
    Ref changedSource = ref;
    changedSource.insert(1);
    changedSource.erase(*ref.begin());
    expect_same(c, changedCopy);
    expect_same(s, changedSource);
}

TEST(Clone, ToASmallerCapacityDropsMembersAboveIt) {
    index_set s(300);
    for (std::uint32_t i : {5u, 69u, 70u, 99u, 250u}) s.insert(i);
    index_set c = s.clone(70);
    EXPECT_EQ(c.capacity(), 70u);
    EXPECT_EQ(members(c), (List{5, 69}));
    EXPECT_TRUE(c.validate());
    c.reserve(128);                                      // the padding bits 70..127 were zero
    EXPECT_EQ(members(c), (List{5, 69}));
    EXPECT_EQ(members(s), (List{5, 69, 70, 99, 250}));   // the source is untouched
}

TEST(Clone, ToALargerCapacityKeepsMembers) {
    index_set s(100);
    for (std::uint32_t i : {0u, 63u, 99u}) s.insert(i);
    index_set c = s.clone(100000);
    EXPECT_EQ(c.capacity(), 100000u);
    EXPECT_EQ(members(c), (List{0, 63, 99}));
    EXPECT_TRUE(c.validate());
    c.insert(99999);
    EXPECT_TRUE(c.contains(99999));
}

TEST(Clone, ToCapacityZeroIsEmpty) {
    index_set s(100);
    s.insert(3);
    index_set c = s.clone(0);
    EXPECT_EQ(c.capacity(), 0u);
    EXPECT_TRUE(c.empty());
    EXPECT_TRUE(c.validate());
}
