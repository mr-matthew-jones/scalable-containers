// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// index_set: size and capacity. size(), empty(), capacity(), max_size(), levels(), reserve(),
// shrink_to_fit(), the padding bits of the last word, and the full 32-bit index range.
//
// Clause labels name the analogous promise of a standard container (C++23, N4950). index_set's
// capacity is the index range [0, capacity()), so reserve() and shrink_to_fit() follow
// std::vector's capacity rules more than std::set's.
//
// Sections
//   1. size() and empty()      [container.reqmts]  a.size() == distance(a.begin(), a.end());
//                              a.empty() == (a.begin() == a.end())
//   2. max_size() and levels   [container.reqmts]  a.max_size(); 32-bit targets via -m32
//   3. reserve()               [vector.capacity]  capacity() >= n afterwards, elements kept,
//                              length_error if n > max_size(), no effect on failure
//   4. shrink_to_fit()         [vector.capacity]  (non-binding there; exact here: max + 1)
//   5. Padding bits            implementation promise relied on by reserve() and clone(n)
//   6. The full index range    capacity 2^32 with index 0xFFFFFFFF as a member (64-bit only)
#include "support/set_test_support.hpp"

#include <cstdint>
#include <iterator>
#include <limits>
#include <stdexcept>

using namespace mmj::containers;
using namespace set_test;

// =============================================================================================
// 1. size() and empty()
// =============================================================================================

TEST(Size, EqualsTheDistanceFromBeginToEnd) {
    for (std::size_t cap : kCapacities) {
        Ref ref;
        const index_set s = random_set(cap, std::min<std::size_t>(cap, 300), unsigned(cap) + 3, ref);
        EXPECT_EQ(s.size(), std::size_t(std::distance(s.begin(), s.end()))) << cap;
        EXPECT_EQ(s.size(), ref.size()) << cap;
    }
}

TEST(Size, EmptyIsTrueExactlyWhenBeginEqualsEnd) {
    index_set s(5000);
    EXPECT_TRUE(s.empty());
    EXPECT_TRUE(s.begin() == s.end());
    s.insert(4999);
    EXPECT_FALSE(s.empty());
    EXPECT_FALSE(s.begin() == s.end());
    s.erase(4999);
    EXPECT_TRUE(s.empty());
    EXPECT_TRUE(s.begin() == s.end());
}

TEST(Size, NeverExceedsCapacity) {
    const std::uint32_t n = 5000;
    index_set s(n);
    for (std::uint32_t i = 0; i < n; ++i) s.insert(i);
    for (std::uint32_t i = 0; i < n; ++i) s.insert(i);   // duplicates add nothing
    EXPECT_EQ(s.size(), s.capacity());
}

// =============================================================================================
// 2. max_size() and levels
// =============================================================================================
// On 64-bit targets the full 32-bit range works: max_size() is 2^32. Where size_t is 32 bits,
// 2^32 does not fit, so max_size() is SIZE_MAX (2^32 - 1) and the one index 0xFFFFFFFF is
// unusable; the static_asserts below check this when built with -m32 (run_tests.sh does).

[[maybe_unused]] constexpr std::size_t kSizeMax = std::numeric_limits<std::size_t>::max();
#if SIZE_MAX > UINT32_MAX
static_assert(index_set::max_size() == std::size_t{1} << 32);
#else
static_assert(index_set::max_size() == kSizeMax && kSizeMax == 0xFFFFFFFFu);   // 2^32 - 1, not 0
#endif
static_assert(index_set::levels(index_set::max_size()) == 6);

TEST(Levels, FollowCapacity) {
    EXPECT_EQ(index_set::levels(0), 1u);
    EXPECT_EQ(index_set::levels(1), 1u);
    EXPECT_EQ(index_set::levels(64), 1u);
    EXPECT_EQ(index_set::levels(65), 2u);
    EXPECT_EQ(index_set::levels(4096), 2u);
    EXPECT_EQ(index_set::levels(4097), 3u);
    EXPECT_EQ(index_set::levels(262144), 3u);
    EXPECT_EQ(index_set::levels(262145), 4u);
}

TEST(Levels, OfASetMatchTheStaticFunction) {
    for (std::size_t cap : kCapacities) EXPECT_EQ(index_set(cap).levels(), index_set::levels(cap)) << cap;
}

// =============================================================================================
// 3. reserve()
// =============================================================================================

TEST(Reserve, GrowsToExactlyNAndKeepsMembers) {
    for (std::size_t from : {std::size_t{10}, std::size_t{64}, std::size_t{100}, std::size_t{5000}}) {
        for (std::size_t to : {std::size_t{65}, std::size_t{200}, std::size_t{4097}, std::size_t{100000}, std::size_t{300000}}) {
            if (to <= from) continue;
            SCOPED_TRACE(::testing::Message() << "from " << from << " to " << to);
            Ref ref;
            index_set s = random_set(from, std::min<std::size_t>(from, 20), unsigned(from + to), ref);
            s.insert(0);
            ref.insert(0);
            s.insert(std::uint32_t(from - 1));
            ref.insert(std::uint32_t(from - 1));
            s.reserve(to);
            EXPECT_EQ(s.capacity(), to);
            EXPECT_EQ(s.levels(), index_set::levels(to));
            expect_same(s, ref);
        }
    }
}

TEST(Reserve, NewIndicesAreUsable) {
    index_set s(100);
    s.insert(50);
    s.reserve(300000);
    s.insert(299999);
    EXPECT_EQ(members(s), (List{50, 299999}));
    EXPECT_TRUE(s.validate());
}

TEST(Reserve, OnAnEmptySingleWordSetCreatesTheSummary) {
    index_set s(10);
    s.reserve(1000);
    EXPECT_EQ(s.levels(), 2u);
    EXPECT_TRUE(s.validate());
    s.insert(999);
    EXPECT_EQ(members(s), (List{999}));
}

TEST(Reserve, WithAMemberInWordZeroSetsTheSummaryBit) {
    index_set s(10);
    s.insert(3);
    s.reserve(1000);
    EXPECT_TRUE(s.validate());                  // the summary must say that word 0 is occupied
    EXPECT_EQ(*s.min(), 3u);
    EXPECT_EQ(*s.max(), 3u);
    EXPECT_EQ(members(s), (List{3}));
}

TEST(Reserve, NeverShrinks) {
    index_set s(1000);
    s.insert(900);
    s.reserve(10);
    s.reserve(1000);
    EXPECT_EQ(s.capacity(), 1000u);
    EXPECT_TRUE(s.contains(900));
    EXPECT_TRUE(s.validate());
}

#if SIZE_MAX > UINT32_MAX   // max_size() + 1 must fit in size_t
TEST(Reserve, AboveMaxSizeThrowsLengthErrorAndChangesNothing) {
    index_set s(100);
    s.insert(50);
    EXPECT_THROW(s.reserve(index_set::max_size() + 1), std::length_error);
    EXPECT_EQ(s.capacity(), 100u);
    EXPECT_EQ(members(s), (List{50}));
    EXPECT_TRUE(s.validate());
}
#endif

// =============================================================================================
// 4. shrink_to_fit()
// =============================================================================================

TEST(ShrinkToFit, ReducesCapacityToMaxPlusOne) {
    index_set s(100000);
    s.insert(5);
    s.insert(700);
    s.shrink_to_fit();
    EXPECT_EQ(s.capacity(), 701u);
    EXPECT_EQ(s.levels(), index_set::levels(701));
    EXPECT_EQ(members(s), (List{5, 700}));
    EXPECT_TRUE(s.validate());
}

TEST(ShrinkToFit, OnATightSetChangesNothing) {
    index_set s(701);
    s.insert(5);
    s.insert(700);
    s.shrink_to_fit();
    EXPECT_EQ(s.capacity(), 701u);
    EXPECT_EQ(members(s), (List{5, 700}));
}

TEST(ShrinkToFit, FollowsTheNewMaximumAfterAnErase) {
    index_set s(1000);
    s.insert(5);
    s.insert(700);
    s.erase(700);
    s.shrink_to_fit();
    EXPECT_EQ(s.capacity(), 6u);
    EXPECT_EQ(members(s), (List{5}));
}

TEST(ShrinkToFit, OnAnEmptySetGivesCapacityZeroAndCanGrowAgain) {
    index_set s(5000);
    s.shrink_to_fit();
    EXPECT_EQ(s.capacity(), 0u);
    EXPECT_TRUE(s.empty());
    EXPECT_TRUE(s.validate());
    s.reserve(10);
    s.insert(9);
    EXPECT_TRUE(s.contains(9));
}

// =============================================================================================
// 5. Padding bits
// =============================================================================================
// Bits of the last word at or above capacity() are never members, even after the capacity is
// raised over them: reserve() relies on their being zero.

TEST(Padding, BitsStayZeroWhenTheCapacityIsRaisedOverThem) {
    index_set s(100);                       // the last word holds indices 64..99; bits for 100..127 are padding
    for (std::uint32_t i = 0; i < 100; ++i) s.insert(i);
    s.reserve(128);
    EXPECT_EQ(s.size(), 100u);
    for (std::size_t i = 100; i < 128; ++i) EXPECT_FALSE(s.contains(i)) << i;
    EXPECT_EQ(*s.max(), 99u);
    EXPECT_TRUE(s.validate());
    s.clear();
    EXPECT_TRUE(s.empty());
    EXPECT_TRUE(s.validate());
}

// =============================================================================================
// 6. The full index range
// =============================================================================================

#if SIZE_MAX > UINT32_MAX
// Capacity 2^32 (512 MiB of bits), with the last index as a member.
TEST(FullRange, LastIndexCanBeInsertedFoundIteratedAndErased) {
    constexpr std::uint32_t last = 0xFFFFFFFFu;
    index_set s(index_set::max_size());
    EXPECT_EQ(s.capacity(), std::size_t{1} << 32);
    EXPECT_TRUE(s.empty());
    EXPECT_FALSE(s.contains(last));

    for (std::uint32_t i : {0u, 1u, 0x80000000u, last - 1, last}) s.insert(i);
    EXPECT_TRUE(s.contains(last));
    EXPECT_EQ(s.size(), 5u);
    EXPECT_EQ(members(s), (List{0u, 1u, 0x80000000u, last - 1, last}));

    std::size_t blocks = 0;
    for (auto b : s.blocks()) { (void)b; ++blocks; }
    EXPECT_EQ(blocks, 3u);                  // {0, 1}, {2^31}, {last - 1, last}

    s.erase(last);
    EXPECT_FALSE(s.contains(last));
    EXPECT_EQ(s.size(), 4u);
    EXPECT_EQ(members(s).back(), last - 1);

    s.insert(last);
    s.erase(last - 1);
    EXPECT_EQ(members(s).back(), last);
    EXPECT_EQ(s.size(), 4u);
}
#endif
