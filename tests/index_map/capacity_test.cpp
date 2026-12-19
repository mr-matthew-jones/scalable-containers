// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// index_map (both layouts): size and capacity. size(), empty(), max_size() for each key type,
// reserve() and shrink_to_fit().
//
// Clause labels name the analogous promise of a standard container (C++23, N4950).
//
// Sections
//   1. size() and empty()   [container.reqmts]  size() == distance(begin(), end())
//   2. max_size()           follows the key type: 2^32 for uint32_t (2^32 - 1 with 32-bit size_t),
//                           65536 for uint16_t
//   3. reserve()            [vector.capacity]  keeps entries; length_error past max_size(), no change
//   4. shrink_to_fit()      capacity becomes max key + 1 (0 when empty)
#include "support/map_test_support.hpp"

#include <iterator>
#include <limits>
#include <stdexcept>

using namespace mmj::containers;
using namespace map_test;


// =============================================================================================
// 1. size() and empty()
// =============================================================================================

LAYOUT_TEST(Capacity, SizeEqualsTheDistanceFromBeginToEnd) {
    using M = map_of<TestLayout, int>;
    M m(10000);
    for (std::uint32_t k = 0; k < 10000; k += 7) m.try_emplace(k, 0);
    EXPECT_EQ(m.size(), std::size_t(std::distance(m.begin(), m.end())));
    EXPECT_EQ(m.size(), 1429u);
}

LAYOUT_TEST(Capacity, EmptyIsTrueExactlyWhenThereAreNoEntries) {
    using M = map_of<TestLayout, int>;
    M m(100);
    EXPECT_TRUE(m.empty());
    m[99] = 1;
    EXPECT_FALSE(m.empty());
    m.erase(99);
    EXPECT_TRUE(m.empty());
}

// =============================================================================================
// 2. max_size()
// =============================================================================================

using dense32  = index_map<std::uint32_t, int, index_map_layout::dense>;
using packed32 = index_map<std::uint32_t, int, index_map_layout::packed>;
using dense16  = index_map<std::uint16_t, int, index_map_layout::dense>;
using packed16 = index_map<std::uint16_t, int, index_map_layout::packed>;
static_assert(dense16::max_size() == 65536 && packed16::max_size() == 65536);
#if SIZE_MAX > UINT32_MAX
static_assert(dense32::max_size() == std::size_t{1} << 32);
static_assert(packed32::max_size() == std::size_t{1} << 32);
#else
static_assert(dense32::max_size() == std::numeric_limits<std::size_t>::max());
static_assert(packed32::max_size() == std::numeric_limits<std::size_t>::max());
#endif
// The maps share index_set's limit; a full-range map is not built here, since both layouts keep
// a slot per possible key (16 GiB for 2^32 keys).
static_assert(dense32::max_size() == index_set::max_size());

TEST(CapacityKeyType, SixteenBitKeysReachTheirWholeRange) {
    auto check = []<index_map_layout S>() {
        using M = index_map<std::uint16_t, int, S>;
        M m(65536);
        m.try_emplace(65535, 1);
        EXPECT_EQ(m.at(65535), 1);
        EXPECT_THROW(m.reserve(65537), std::length_error);
        EXPECT_EQ(m.capacity(), 65536u);        // unchanged by the failed reserve
        EXPECT_EQ(m.at(65535), 1);
        m.try_emplace(3, 2);
        EXPECT_EQ(m.erase_if([](std::uint16_t k, int&) { return k == 3; }), 1u);
        m.erase(65535);
        EXPECT_TRUE(m.empty());
    };
    check.template operator()<index_map_layout::dense>();
    check.template operator()<index_map_layout::packed>();
}

// =============================================================================================
// 3. reserve()
// =============================================================================================

LAYOUT_TEST(Capacity, ReserveGrowsAndKeepsEntries) {
    using M = map_of<TestLayout, int>;
    M m(1000);
    for (std::uint32_t k = 0; k < 1000; k += 3) m.try_emplace(k, int(k));
    m.reserve(100000);
    EXPECT_EQ(m.capacity(), 100000u);
    EXPECT_EQ(m.size(), 334u);
    bool ok = true;
    m.for_each([&](std::uint32_t k, const int& v) { ok = ok && v == int(k); });
    EXPECT_TRUE(ok);
    EXPECT_TRUE(m.try_emplace(99999, 1).second);   // the new keys are usable
    EXPECT_TRUE(valid(m));
}

LAYOUT_TEST(Capacity, ReserveNeverShrinks) {
    using M = map_of<TestLayout, int>;
    M m(1000);
    m.try_emplace(900, 9);
    m.reserve(10);
    EXPECT_EQ(m.capacity(), 1000u);
    EXPECT_EQ(m.at(900), 9);
}

#if SIZE_MAX > UINT32_MAX
LAYOUT_TEST(Capacity, ReserveAboveMaxSizeThrowsAndChangesNothing) {
    using M = map_of<TestLayout, int>;
    M m(100);
    m.try_emplace(5, 5);
    EXPECT_THROW(m.reserve(M::max_size() + 1), std::length_error);
    EXPECT_EQ(m.capacity(), 100u);
    EXPECT_EQ(m.at(5), 5);
}
#endif

// =============================================================================================
// 4. shrink_to_fit()
// =============================================================================================

LAYOUT_TEST(Capacity, ShrinkToFitReducesCapacityToMaxKeyPlusOne) {
    using M = map_of<TestLayout, int>;
    M m(100000);
    for (std::uint32_t k = 0; k < 5000; k += 2) m.try_emplace(k, int(k));
    m.try_emplace(99999, 1);
    m.shrink_to_fit();
    EXPECT_EQ(m.capacity(), 100000u);           // 99999 is a key: already tight
    m.erase(99999);
    m.shrink_to_fit();
    EXPECT_EQ(m.capacity(), 4999u);
    EXPECT_EQ(m.size(), 2500u);
    EXPECT_EQ(m.at(4998), 4998);
    EXPECT_TRUE(valid(m));
}

LAYOUT_TEST(Capacity, ShrinkToFitOnAnEmptyMapGivesCapacityZero) {
    using M = map_of<TestLayout, int>;
    M m(5000);
    m.shrink_to_fit();
    EXPECT_EQ(m.capacity(), 0u);
    m.reserve(10);
    m.try_emplace(9, 9);
    EXPECT_EQ(m.at(9), 9);
}
