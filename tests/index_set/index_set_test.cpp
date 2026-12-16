// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Unit tests for the core index_set interface: insert, erase, queries, iteration and its
// guarantees, erase_if, clear and extract, capacity changes, clone, in-place set algebra, and
// insert<concurrent>. (Block traversal is in blocks_test, lazy expressions in expr_test, the
// capacity limit in limits_test and moved-from sets in moved_from_test.)
//
// Most tests compare the set with a std::set<uint32_t> that receives the same operations, and call
// validate() so that the internal levels are checked as well as the visible members. The capacities
// used in the tests straddle the sizes where the number of levels changes: 64, 4096, 262144 (64^3).
// Asserts can be on or off (NDEBUG), so no test relies on an assert firing.
#include "index_set/index_set.hpp"
#include <gtest/gtest.h>
#include <algorithm>
#include <cstdint>
#include <iterator>
#include <numeric>
#include <optional>
#include <random>
#include <set>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <vector>

using namespace mmj::containers;

namespace {

using Ref = std::set<std::uint32_t>;
using List = std::vector<std::uint32_t>;

// The members in iteration order.
List members(const index_set& s) {
    List out;
    for (std::uint32_t m : s) out.push_back(m);
    return out;
}

List list_of(const Ref& r) { return List(r.begin(), r.end()); }

// Checks every query of `s` against the reference model.
void expect_same(const index_set& s, const Ref& ref) {
    EXPECT_TRUE(s.validate());
    EXPECT_EQ(members(s), list_of(ref));
    EXPECT_EQ(s.size(), ref.size());
    EXPECT_EQ(s.empty(), ref.empty());
    if (ref.empty()) {
        EXPECT_FALSE(s.min().has_value());
        EXPECT_FALSE(s.max().has_value());
    } else {
        ASSERT_TRUE(s.min().has_value());
        ASSERT_TRUE(s.max().has_value());
        EXPECT_EQ(*s.min(), *ref.begin());
        EXPECT_EQ(*s.max(), *ref.rbegin());
    }
    if (s.capacity() <= (std::size_t{1} << 16)) {       // small enough to test every index
        for (std::size_t i = 0; i < s.capacity(); ++i) {
            ASSERT_EQ(s.contains(i), ref.count(std::uint32_t(i)) == 1) << "index " << i;
            ASSERT_EQ(s[i], s.contains(i)) << "index " << i;
        }
    } else {
        for (std::uint32_t m : ref) EXPECT_TRUE(s.contains(m)) << "member " << m;
    }
    EXPECT_FALSE(s.contains(s.capacity()));
    EXPECT_FALSE(s.contains(s.capacity() + 1000));
}

// A set of the given capacity with `n` pseudo-random members, mirrored into `ref`.
index_set random_set(std::size_t capacity, std::size_t n, unsigned seed, Ref& ref) {
    std::mt19937 rng(seed);
    index_set s(capacity);
    for (std::size_t k = 0; k < n; ++k) {
        const std::uint32_t v = std::uint32_t(rng() % capacity);
        s.insert(v);
        ref.insert(v);
    }
    return s;
}

// Capacities around the points where the number of levels changes.
const std::size_t kCapacities[] = {1, 2, 63, 64, 65, 127, 128, 129, 4095, 4096, 4097, 70000, 262144, 262145};

}  // namespace

static_assert(std::is_move_constructible_v<index_set> && std::is_move_assignable_v<index_set>);
static_assert(!std::is_copy_constructible_v<index_set> && !std::is_copy_assignable_v<index_set>);

// ---- Construction and layout ---------------------------------------------------------------

TEST(IndexSet, DefaultIsEmptyWithZeroCapacity) {
    index_set s;
    EXPECT_EQ(s.capacity(), 0u);
    EXPECT_TRUE(s.empty());
    EXPECT_EQ(s.size(), 0u);
    EXPECT_FALSE(s.contains(0));
    EXPECT_EQ(s.count(0), 0u);
    EXPECT_FALSE(s.min().has_value());
    EXPECT_FALSE(s.max().has_value());
    EXPECT_TRUE(s.begin() == s.end());
    EXPECT_TRUE(s.validate());
    EXPECT_TRUE(s.extract().empty());
}

TEST(IndexSet, NewSetIsEmptyAtEveryCapacity) {
    for (std::size_t cap : kCapacities) {
        index_set s(cap);
        EXPECT_EQ(s.capacity(), cap);
        EXPECT_TRUE(s.empty()) << cap;
        EXPECT_EQ(s.size(), 0u) << cap;
        EXPECT_TRUE(s.begin() == s.end()) << cap;
        EXPECT_TRUE(s.validate()) << cap;
    }
}

TEST(IndexSet, LevelsFollowCapacity) {
    EXPECT_EQ(index_set::levels(0), 1u);
    EXPECT_EQ(index_set::levels(1), 1u);
    EXPECT_EQ(index_set::levels(64), 1u);
    EXPECT_EQ(index_set::levels(65), 2u);
    EXPECT_EQ(index_set::levels(4096), 2u);
    EXPECT_EQ(index_set::levels(4097), 3u);
    EXPECT_EQ(index_set::levels(262144), 3u);
    EXPECT_EQ(index_set::levels(262145), 4u);
    for (std::size_t cap : kCapacities) EXPECT_EQ(index_set(cap).levels(), index_set::levels(cap)) << cap;
}

TEST(IndexSet, MembersAtWordEdgesGroupIntoBlocks) {
    index_set s(200);
    for (std::uint32_t i : {0u, 5u, 63u, 64u, 130u, 199u}) s.insert(i);
    for (std::size_t i = 0; i < s.capacity(); ++i)
        EXPECT_EQ(s.contains(i), i == 0 || i == 5 || i == 63 || i == 64 || i == 130 || i == 199) << i;
    std::vector<List> blocks;                   // one block per 64-index word that holds a member
    s.for_each_block([&](index_set::block_t b) { blocks.emplace_back(b.begin(), b.end()); });
    EXPECT_EQ(blocks, (std::vector<List>{{0, 5, 63}, {64}, {130}, {199}}));
}

// Bits of the last word at or above capacity() (padding) are never members, even after the
// capacity is raised over them: reserve() relies on their being zero.
TEST(IndexSet, PaddingBitsStayZero) {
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

// ---- Insert, contains, erase ---------------------------------------------------------------

TEST(IndexSet, InsertContainsErase) {
    index_set s(200);
    const std::uint32_t at[] = {0, 1, 62, 63, 64, 65, 127, 128, 198, 199};     // word edges and both ends
    for (std::uint32_t i : at) {
        EXPECT_FALSE(s.contains(i));
        s.insert(i);
        EXPECT_TRUE(s.contains(i));
        EXPECT_TRUE(s[i]);
        EXPECT_EQ(s.count(i), 1u);
        EXPECT_TRUE(s.validate());
    }
    EXPECT_EQ(s.size(), std::size(at));
    for (std::uint32_t i : at) {
        EXPECT_EQ(s.erase(i), 1u);
        EXPECT_FALSE(s.contains(i));
        EXPECT_EQ(s.count(i), 0u);
        EXPECT_TRUE(s.validate());
    }
    EXPECT_TRUE(s.empty());
}

TEST(IndexSet, InsertingADuplicateChangesNothing) {
    index_set s(1000);
    s.insert(500);
    s.insert(500);
    s.insert<exclusive>(500);
    s.insert<concurrent>(500);
    EXPECT_EQ(s.size(), 1u);
    EXPECT_EQ(s.erase(500), 1u);
    EXPECT_TRUE(s.empty());                 // one erase is enough: there was only ever one member
    EXPECT_TRUE(s.validate());
}

TEST(IndexSet, EraseOfANonMemberReturnsZero) {
    index_set s(300);
    s.insert(10);
    EXPECT_EQ(s.erase(11), 0u);             // same word, not a member
    EXPECT_EQ(s.erase(200), 0u);            // empty word
    EXPECT_EQ(s.size(), 1u);
    EXPECT_TRUE(s.validate());
}

TEST(IndexSet, ContainsAndCountAreFalseOutOfRange) {
    index_set s(100);
    s.insert(99);
    EXPECT_TRUE(s.contains(99));
    EXPECT_FALSE(s.contains(100));
    EXPECT_FALSE(s.contains(127));          // inside the last word, beyond the capacity
    EXPECT_FALSE(s.contains(1000000));
    EXPECT_EQ(s.count(100), 0u);
    EXPECT_EQ(s.count(1000000), 0u);
}

TEST(IndexSet, ExplicitInsertModesAgree) {
    index_set a(5000), b(5000), c(5000);
    for (std::uint32_t i = 0; i < 5000; i += 7) {
        a.insert(i);
        b.insert<exclusive>(i);
        c.insert<concurrent>(i);
    }
    EXPECT_EQ(members(a), members(b));
    EXPECT_EQ(members(a), members(c));
    EXPECT_TRUE(c.validate());
}

TEST(IndexSet, DenseFillAndDrain) {
    const std::uint32_t n = 5000;
    index_set s(n);
    for (std::uint32_t i = 0; i < n; ++i) s.insert(i);
    EXPECT_EQ(s.size(), n);
    EXPECT_EQ(*s.min(), 0u);
    EXPECT_EQ(*s.max(), n - 1);
    EXPECT_TRUE(s.validate());
    List all(n);
    std::iota(all.begin(), all.end(), 0u);
    EXPECT_EQ(members(s), all);
    for (std::uint32_t i = 0; i < n; ++i) ASSERT_EQ(s.erase(i), 1u);
    EXPECT_TRUE(s.empty());
    EXPECT_TRUE(s.validate());
}

// ---- Min, max, size ------------------------------------------------------------------------

TEST(IndexSet, MinAndMaxTrackInsertsAndErases) {
    index_set s(100000);
    EXPECT_FALSE(s.min().has_value());
    s.insert(500);
    EXPECT_EQ(*s.min(), 500u);
    EXPECT_EQ(*s.max(), 500u);
    s.insert(70000);
    s.insert(3);
    EXPECT_EQ(*s.min(), 3u);
    EXPECT_EQ(*s.max(), 70000u);
    s.erase(3);
    EXPECT_EQ(*s.min(), 500u);
    s.erase(70000);
    EXPECT_EQ(*s.max(), 500u);
    s.erase(500);
    EXPECT_FALSE(s.min().has_value());
    EXPECT_FALSE(s.max().has_value());
}

TEST(IndexSet, MinAndMaxAtTheLastIndexOfAWord) {
    index_set s(256);
    s.insert(63);
    EXPECT_EQ(*s.min(), 63u);
    EXPECT_EQ(*s.max(), 63u);
    s.insert(64);
    EXPECT_EQ(*s.max(), 64u);
    s.insert(255);
    EXPECT_EQ(*s.max(), 255u);
}

// ---- Iteration -----------------------------------------------------------------------------

TEST(IndexSet, IterationIsAscendingAtEveryCapacity) {
    for (std::size_t cap : kCapacities) {
        Ref ref;
        index_set s = random_set(cap, std::min<std::size_t>(cap, 300), unsigned(cap), ref);
        expect_same(s, ref);
    }
}

TEST(IndexSet, IteratorBasics) {
    index_set s(1000);
    for (std::uint32_t i : {7u, 64u, 900u}) s.insert(i);
    auto it = s.begin();
    EXPECT_EQ(*it, 7u);
    EXPECT_EQ(*it++, 7u);                   // post-increment returns the old position
    EXPECT_EQ(*it, 64u);
    ++it;
    EXPECT_EQ(*it, 900u);
    ++it;
    EXPECT_TRUE(it == s.end());
    EXPECT_TRUE(s.begin() != s.end());
    EXPECT_TRUE(index_set::const_iterator() == index_set::const_iterator());   // value-initialised iterators are end()
}

TEST(IndexSet, LowerBound) {
    index_set s(256);
    for (std::uint32_t i : {3u, 64u, 200u}) s.insert(i);
    EXPECT_EQ(*s.lower_bound(0), 3u);
    EXPECT_EQ(*s.lower_bound(3), 3u);
    EXPECT_EQ(*s.lower_bound(4), 64u);
    EXPECT_EQ(*s.lower_bound(64), 64u);
    EXPECT_EQ(*s.lower_bound(65), 200u);
    EXPECT_EQ(*s.lower_bound(200), 200u);
    EXPECT_TRUE(s.lower_bound(201) == s.end());
    EXPECT_TRUE(s.lower_bound(255) == s.end());
    EXPECT_TRUE(s.lower_bound(256) == s.end());        // at the capacity
    EXPECT_TRUE(s.lower_bound(100000) == s.end());     // far beyond it
}

TEST(IndexSet, LowerBoundMatchesStdSet) {
    Ref ref;
    index_set s = random_set(70000, 400, 11, ref);
    std::mt19937 rng(5);
    for (int k = 0; k < 2000; ++k) {
        const std::uint32_t q = std::uint32_t(rng() % 71000);
        const auto expected = ref.lower_bound(q);
        const auto got = s.lower_bound(q);
        if (expected == ref.end()) EXPECT_TRUE(got == s.end()) << q;
        else { ASSERT_FALSE(got == s.end()) << q; EXPECT_EQ(*got, *expected) << q; }
    }
}

TEST(IndexSet, IteratorsSurviveModification) {
    index_set s(1000);
    for (std::uint32_t i : {10u, 20u, 30u}) s.insert(i);

    auto it = s.begin();                    // at 10
    s.erase(10);                            // erasing the member under the iterator
    EXPECT_EQ(*it, 10u);                    // still reads its index
    ++it;
    EXPECT_EQ(*it, 20u);

    s.insert(25);                           // inserted ahead of the iterator: visited
    ++it;
    EXPECT_EQ(*it, 25u);

    s.insert(5);                            // inserted behind it: not visited
    s.erase(30);                            // erased ahead: not visited
    ++it;
    EXPECT_TRUE(it == s.end());
}

TEST(IndexSet, IteratorsSurviveReserveAndClear) {
    index_set s(100);
    s.insert(40);
    s.insert(60);
    auto it = s.begin();                    // at 40
    s.reserve(100000);
    s.insert(90000);
    ++it;
    EXPECT_EQ(*it, 60u);
    ++it;
    EXPECT_EQ(*it, 90000u);
    s.clear();
    ++it;
    EXPECT_TRUE(it == s.end());
}

TEST(IndexSet, EraseByIteratorReturnsTheNextMember) {
    index_set s(500);
    for (std::uint32_t i : {1u, 64u, 300u}) s.insert(i);
    auto next = s.erase(s.begin());
    EXPECT_EQ(*next, 64u);
    EXPECT_FALSE(s.contains(1));
    next = s.erase(next);
    EXPECT_EQ(*next, 300u);
    next = s.erase(next);
    EXPECT_TRUE(next == s.end());
    EXPECT_TRUE(s.empty());
    EXPECT_TRUE(s.validate());
}

TEST(IndexSet, EraseWhileIteratingIdiom) {
    Ref ref;
    index_set s = random_set(20000, 3000, 21, ref);
    for (auto it = s.begin(); it != s.end();) it = (*it % 3 == 0) ? s.erase(it) : std::next(it);
    for (auto it = ref.begin(); it != ref.end();) it = (*it % 3 == 0) ? ref.erase(it) : std::next(it);
    expect_same(s, ref);
}

TEST(IndexSet, InsertDuringIterationIsVisitedAhead) {
    index_set s(1000);
    s.insert(0);
    List seen;
    for (auto it = s.begin(); it != s.end(); ++it) {
        seen.push_back(*it);
        if (*it < 5) s.insert(*it + 1);     // each member adds the next, so the loop walks 0..5
    }
    EXPECT_EQ(seen, (List{0, 1, 2, 3, 4, 5}));
}

// ---- Fast traversal ------------------------------------------------------------------------

TEST(IndexSet, ForEachVisitsMembersInOrder) {
    Ref ref;
    index_set s = random_set(70000, 2000, 31, ref);
    List seen;
    s.for_each([&](std::uint32_t v) { seen.push_back(v); });
    EXPECT_EQ(seen, list_of(ref));
}

// ---- Clear and extract ---------------------------------------------------------------------

TEST(IndexSet, ClearKeepsCapacityAndAllowsReuse) {
    Ref ref;
    index_set s = random_set(300000, 500, 61, ref);
    s.insert(0);
    s.insert(299999);
    s.clear();
    EXPECT_EQ(s.capacity(), 300000u);
    EXPECT_TRUE(s.empty());
    EXPECT_EQ(s.size(), 0u);
    EXPECT_TRUE(s.validate());
    EXPECT_TRUE(s.begin() == s.end());
    EXPECT_FALSE(s.min().has_value());
    s.insert(12345);
    EXPECT_EQ(members(s), (List{12345}));
}

TEST(IndexSet, ClearOnAnEmptySetIsHarmless) {
    index_set s(1000);
    s.clear();
    EXPECT_TRUE(s.empty());
    index_set t;
    t.clear();
    EXPECT_TRUE(t.empty());
}

TEST(IndexSet, ExtractReturnsSortedMembersAndEmptiesTheSet) {
    Ref ref;
    index_set s = random_set(100000, 1500, 71, ref);
    const List out = s.extract();
    EXPECT_EQ(out, list_of(ref));
    EXPECT_TRUE(s.empty());
    EXPECT_TRUE(s.validate());
    EXPECT_EQ(s.capacity(), 100000u);
    EXPECT_TRUE(s.extract().empty());       // a second extract has nothing to return
}

// ---- erase_if ------------------------------------------------------------------------------

TEST(IndexSet, EraseIfRemovesMatchingMembersAndCountsThem) {
    Ref ref;
    index_set s = random_set(70000, 4000, 81, ref);
    std::size_t expectedErased = 0;
    for (auto it = ref.begin(); it != ref.end();) {
        if (*it % 2) { it = ref.erase(it); ++expectedErased; } else ++it;
    }
    EXPECT_EQ(s.erase_if([](std::uint32_t v) { return v % 2 != 0; }), expectedErased);
    expect_same(s, ref);
}

TEST(IndexSet, EraseIfCallsThePredicateOncePerMemberInOrder) {
    Ref ref;
    index_set s = random_set(5000, 300, 91, ref);
    List called;
    EXPECT_EQ(s.erase_if([&](std::uint32_t v) { called.push_back(v); return false; }), 0u);
    EXPECT_EQ(called, list_of(ref));
    expect_same(s, ref);
}

TEST(IndexSet, EraseIfPredicateSeesEarlierErasuresOnly) {
    index_set s(200);
    for (std::uint32_t i : {1u, 2u, 3u, 70u, 71u}) s.insert(i);
    // Erase a member when its predecessor is absent. Each erasure makes the next member's
    // predecessor absent, so the whole chain goes, one at a time.
    const std::size_t n = s.erase_if([&](std::uint32_t v) { return v == 1 || v == 70 || !s.contains(v - 1); });
    EXPECT_EQ(n, 5u);
    EXPECT_TRUE(s.empty());
    EXPECT_TRUE(s.validate());
}

TEST(IndexSet, EraseIfCanKeepEverythingOrRemoveEverything) {
    Ref ref;
    index_set s = random_set(10000, 800, 101, ref);
    EXPECT_EQ(s.erase_if([](std::uint32_t) { return false; }), 0u);
    expect_same(s, ref);
    EXPECT_EQ(s.erase_if([](std::uint32_t) { return true; }), ref.size());
    expect_same(s, Ref{});
}

// ---- Capacity changes ----------------------------------------------------------------------

TEST(IndexSet, ReserveGrowsAndKeepsMembers) {
    for (std::size_t from : {std::size_t{10}, std::size_t{64}, std::size_t{100}, std::size_t{5000}}) {
        for (std::size_t to : {std::size_t{65}, std::size_t{200}, std::size_t{4097}, std::size_t{100000}, std::size_t{300000}}) {
            if (to <= from) continue;
            Ref ref;
            index_set s = random_set(from, std::min<std::size_t>(from, 20), unsigned(from + to), ref);
            s.insert(0); ref.insert(0);
            s.insert(std::uint32_t(from - 1)); ref.insert(std::uint32_t(from - 1));
            s.reserve(to);
            EXPECT_EQ(s.capacity(), to);
            EXPECT_EQ(s.levels(), index_set::levels(to));
            expect_same(s, ref);
            s.insert(std::uint32_t(to - 1));            // the new indices are usable
            ref.insert(std::uint32_t(to - 1));
            expect_same(s, ref);
        }
    }
}

TEST(IndexSet, ReserveOnAnEmptySingleWordSetCreatesTheSummary) {
    index_set s(10);
    s.reserve(1000);
    EXPECT_EQ(s.levels(), 2u);
    EXPECT_TRUE(s.validate());
    s.insert(999);
    EXPECT_EQ(members(s), (List{999}));
}

TEST(IndexSet, ReserveWithAMemberInWordZeroSetsTheSummaryBit) {
    index_set s(10);
    s.insert(3);
    s.reserve(1000);
    EXPECT_TRUE(s.validate());              // the summary must say that word 0 is occupied
    EXPECT_EQ(*s.min(), 3u);
    EXPECT_EQ(*s.max(), 3u);
    EXPECT_EQ(members(s), (List{3}));
}

TEST(IndexSet, ReserveNeverShrinks) {
    index_set s(1000);
    s.insert(900);
    s.reserve(10);
    s.reserve(1000);
    EXPECT_EQ(s.capacity(), 1000u);
    EXPECT_TRUE(s.contains(900));
    EXPECT_TRUE(s.validate());
}

#if SIZE_MAX > UINT32_MAX   // max_size() + 1 must fit in size_t
TEST(IndexSet, ReserveAboveMaxSizeThrowsAndLeavesTheSetUnchanged) {
    index_set s(100);
    s.insert(50);
    EXPECT_THROW(s.reserve(index_set::max_size() + 1), std::length_error);
    EXPECT_EQ(s.capacity(), 100u);
    EXPECT_EQ(members(s), (List{50}));
    EXPECT_TRUE(s.validate());
}
#endif

TEST(IndexSet, ShrinkToFitReducesCapacityToMaxPlusOne) {
    index_set s(100000);
    s.insert(5);
    s.insert(700);
    s.shrink_to_fit();
    EXPECT_EQ(s.capacity(), 701u);
    EXPECT_EQ(s.levels(), index_set::levels(701));
    EXPECT_EQ(members(s), (List{5, 700}));
    EXPECT_TRUE(s.validate());
    s.shrink_to_fit();                      // already tight: nothing changes
    EXPECT_EQ(s.capacity(), 701u);
    s.erase(700);
    s.shrink_to_fit();
    EXPECT_EQ(s.capacity(), 6u);
    EXPECT_EQ(members(s), (List{5}));
}

TEST(IndexSet, ShrinkToFitOnAnEmptySetGivesCapacityZero) {
    index_set s(5000);
    s.shrink_to_fit();
    EXPECT_EQ(s.capacity(), 0u);
    EXPECT_TRUE(s.empty());
    EXPECT_TRUE(s.validate());
    s.reserve(10);                          // and it can grow again
    s.insert(9);
    EXPECT_TRUE(s.contains(9));
}

// ---- Clone ---------------------------------------------------------------------------------

TEST(IndexSet, CloneIsAnIndependentCopy) {
    Ref ref;
    index_set s = random_set(70000, 1000, 111, ref);
    index_set c = s.clone();
    EXPECT_EQ(c.capacity(), s.capacity());
    expect_same(c, ref);
    Ref original = ref;
    s.insert(1);
    s.erase(*ref.begin());
    expect_same(c, original);                // changing the source did not change the copy
    c.insert(2);
    original.insert(2);
    Ref changedSource = ref;
    changedSource.insert(1);
    changedSource.erase(*ref.begin());
    expect_same(c, original);
    expect_same(s, changedSource);           // and changing the copy did not change the source
}

TEST(IndexSet, CloneToASmallerCapacityDropsMembersAboveIt) {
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

TEST(IndexSet, CloneToALargerCapacityKeepsMembers) {
    index_set s(100);
    for (std::uint32_t i : {0u, 63u, 99u}) s.insert(i);
    index_set c = s.clone(100000);
    EXPECT_EQ(c.capacity(), 100000u);
    EXPECT_EQ(members(c), (List{0, 63, 99}));
    EXPECT_TRUE(c.validate());
    c.insert(99999);
    EXPECT_TRUE(c.contains(99999));
}

TEST(IndexSet, CloneToCapacityZero) {
    index_set s(100);
    s.insert(3);
    index_set c = s.clone(0);
    EXPECT_EQ(c.capacity(), 0u);
    EXPECT_TRUE(c.empty());
    EXPECT_TRUE(c.validate());
}

// ---- Set algebra ---------------------------------------------------------------------------

TEST(IndexSet, UnionIntersectionDifferenceMatchStdSet) {
    for (std::size_t cap : {std::size_t{50}, std::size_t{64}, std::size_t{5000}, std::size_t{70000}}) {
        Ref ra, rb;
        const std::size_t n = std::max<std::size_t>(1, cap / 5);
        const index_set a = random_set(cap, n, unsigned(cap), ra);
        const index_set b = random_set(cap, n, unsigned(cap) + 1, rb);

        {   // union
            index_set x = a.clone();
            x |= b;
            Ref expected = ra;
            expected.insert(rb.begin(), rb.end());
            expect_same(x, expected);
        }
        {   // intersection
            index_set x = a.clone();
            x &= b;
            Ref expected;
            std::set_intersection(ra.begin(), ra.end(), rb.begin(), rb.end(), std::inserter(expected, expected.end()));
            expect_same(x, expected);
        }
        {   // difference
            index_set x = a.clone();
            x -= b;
            Ref expected;
            std::set_difference(ra.begin(), ra.end(), rb.begin(), rb.end(), std::inserter(expected, expected.end()));
            expect_same(x, expected);
        }
    }
}

TEST(IndexSet, SetAlgebraWithItselfIsWellDefined) {
    Ref ref;
    index_set s = random_set(5000, 600, 121, ref);
    const index_set& self = s;               // an alias, so that the compiler does not flag a self-assignment
    s |= self;
    expect_same(s, ref);
    s &= self;
    expect_same(s, ref);
    s -= self;
    expect_same(s, Ref{});
}

TEST(IndexSet, SetAlgebraOperatorsChain) {
    Ref ra, rb, rc;
    index_set a = random_set(5000, 700, 131, ra);
    const index_set b = random_set(5000, 700, 132, rb);
    const index_set c = random_set(5000, 700, 133, rc);
    ((a |= b) -= c) &= b;
    Ref expected;
    for (std::uint32_t v : rb) if (!rc.count(v)) expected.insert(v);     // ((a | b) - c) & b == b - c
    expect_same(a, expected);
}

TEST(IndexSet, SetAlgebraWithAnEmptyOperand) {
    Ref ref;
    index_set s = random_set(5000, 600, 141, ref);
    const index_set empty(5000);
    s |= empty;
    expect_same(s, ref);
    s -= empty;
    expect_same(s, ref);
    s &= empty;
    expect_same(s, Ref{});
}

// ---- Construction from a list, and move ----------------------------------------------------

TEST(IndexSet, FromSpanDefaultsToCapacityMaxPlusOne) {
    const List ids = {5, 3, 9, 3};
    index_set s = index_set::from_span(ids);
    EXPECT_EQ(s.capacity(), 10u);
    EXPECT_EQ(members(s), (List{3, 5, 9}));
    EXPECT_TRUE(s.validate());
}

TEST(IndexSet, FromSpanWithExplicitCapacity) {
    const List ids = {5, 3, 9};
    index_set s = index_set::from_span(ids, 1000);
    EXPECT_EQ(s.capacity(), 1000u);
    EXPECT_EQ(members(s), (List{3, 5, 9}));
}

TEST(IndexSet, FromSpanOfNothingIsEmptyWithCapacityZero) {
    const List ids;
    index_set s = index_set::from_span(ids);
    EXPECT_EQ(s.capacity(), 0u);
    EXPECT_TRUE(s.empty());
    index_set t = index_set::from_span(ids, 100);
    EXPECT_EQ(t.capacity(), 100u);
    EXPECT_TRUE(t.empty());
}

TEST(IndexSet, MoveTransfersTheContents) {
    Ref ref;
    index_set a = random_set(70000, 500, 151, ref);
    index_set b(std::move(a));
    expect_same(b, ref);
    index_set c;
    c = std::move(b);
    EXPECT_EQ(c.capacity(), 70000u);
    expect_same(c, ref);
}

// ---- Large capacity ------------------------------------------------------------------------

TEST(IndexSet, LargeCapacityWithFiveLevels) {
    const std::size_t cap = std::size_t{1} << 26;        // 8 MB of words
    index_set s(cap);
    EXPECT_EQ(s.levels(), 5u);
    const std::uint32_t at[] = {0, 63, 64, 4095, 4096, 262143, 262144, 16777215, 16777216, std::uint32_t(cap - 1)};
    for (std::uint32_t i : at) s.insert(i);
    EXPECT_TRUE(s.validate());
    EXPECT_EQ(members(s), List(std::begin(at), std::end(at)));
    EXPECT_EQ(*s.min(), 0u);
    EXPECT_EQ(*s.max(), cap - 1);
    EXPECT_EQ(s.size(), std::size(at));
    for (std::uint32_t i : at) EXPECT_EQ(s.erase(i), 1u);
    EXPECT_TRUE(s.empty());
    EXPECT_TRUE(s.validate());
}

// ---- Randomised comparison with std::set ---------------------------------------------------

TEST(IndexSet, RandomOperationsMatchStdSet) {
    for (std::size_t cap : {std::size_t{1}, std::size_t{64}, std::size_t{65}, std::size_t{5000}, std::size_t{70000}}) {
        std::mt19937 rng(unsigned(cap) * 7 + 1);
        index_set s(cap);
        Ref ref;
        for (int step = 0; step < 20000; ++step) {
            const std::uint32_t v = std::uint32_t(rng() % cap);
            switch (rng() % 8) {
            case 0: case 1: case 2:
                s.insert(v); ref.insert(v);
                break;
            case 3: case 4:
                ASSERT_EQ(s.erase(v), ref.erase(v)) << "step " << step;
                break;
            case 5:
                ASSERT_EQ(s.contains(v), ref.count(v) == 1) << "step " << step;
                break;
            case 6: {
                const auto expected = ref.lower_bound(v);
                const auto got = s.lower_bound(v);
                if (expected == ref.end()) ASSERT_TRUE(got == s.end()) << "step " << step;
                else { ASSERT_FALSE(got == s.end()) << "step " << step; ASSERT_EQ(*got, *expected) << "step " << step; }
                break;
            }
            default:
                if (rng() % 200 == 0) { s.clear(); ref.clear(); }
                break;
            }
            if (step % 2500 == 0) {
                ASSERT_TRUE(s.validate()) << "step " << step;
            }
        }
        expect_same(s, ref);
    }
}

// ---- Concurrent insert ---------------------------------------------------------------------

TEST(IndexSet, ConcurrentInsertsFromManyThreads) {
    const std::size_t cap = std::size_t{1} << 20;
    const unsigned threads = 8;
    const std::size_t perThread = 40000;

    index_set s(cap);
    {
        std::vector<std::thread> pool;
        for (unsigned t = 0; t < threads; ++t) {
            pool.emplace_back([&s, t] {
                std::mt19937 rng(t);
                for (std::size_t k = 0; k < perThread; ++k) s.insert<concurrent>(rng() % cap);
            });
        }
        for (auto& th : pool) th.join();         // the barrier that ends the concurrent phase
    }

    Ref ref;
    for (unsigned t = 0; t < threads; ++t) {
        std::mt19937 rng(t);
        for (std::size_t k = 0; k < perThread; ++k) ref.insert(std::uint32_t(rng() % cap));
    }
    expect_same(s, ref);
}

TEST(IndexSet, ConcurrentInsertsOfTheSameIndices) {
    const std::size_t cap = 10000;
    index_set s(cap);
    {
        std::vector<std::thread> pool;
        for (unsigned t = 0; t < 8; ++t)
            pool.emplace_back([&s] { for (std::size_t i = 0; i < cap; ++i) s.insert<concurrent>(i); });
        for (auto& th : pool) th.join();
    }
    EXPECT_EQ(s.size(), cap);
    EXPECT_TRUE(s.validate());
}

TEST(IndexSet, ConcurrentInsertsIntoOneWord) {
    index_set s(64);                             // every thread hits the same word and the same empty-to-occupied change
    {
        std::vector<std::thread> pool;
        for (unsigned t = 0; t < 8; ++t)
            pool.emplace_back([&s, t] { for (std::size_t i = t; i < 64; i += 8) s.insert<concurrent>(i); });
        for (auto& th : pool) th.join();
    }
    EXPECT_EQ(s.size(), 64u);
    List all(64);
    std::iota(all.begin(), all.end(), 0u);
    EXPECT_EQ(members(s), all);
    EXPECT_TRUE(s.validate());
}
