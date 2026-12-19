// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Operations: splice, unique and sort ([hive.operations]). get_iterator, also in that subclause,
// is tested with the iterators in iterators_test.cpp.
#include "support/hive_test.hpp"

#include <map>
#include <random>

namespace {

using HiveSplice = HiveTest;
using HiveUnique = HiveTest;
using HiveSort = HiveTest;

}  // namespace

// ================================================================================================
// [hive.operations]: splice
// ================================================================================================

// "inserts the contents of x into *this and x becomes empty."
TEST_F(HiveSplice, MovesAllElementsAndEmptiesSource) {
    hive<Obj> a = holey_hive(60, 3, hive_limits(4, 8));
    hive<Obj> b(hive_limits(4, 8));
    for (int i = 0; i < 50; ++i) b.emplace(1000 + i);
    auto want = id_set(a);
    for (auto& x : b) want.insert(x.id);
    a.splice(b);
    EXPECT_TRUE(b.empty());
    EXPECT_TRUE(b.begin() == b.end());
    validate(a, want);
    validate(b, {});
}

// "Pointers and references to the moved elements of x now refer to those same elements but as
// members of *this. Iterators referring to the moved elements continue to refer to their
// elements, but they now behave as iterators into *this."
TEST_F(HiveSplice, MovedElementsKeepTheirAddressesAndIterators) {
    hive<Obj> a = holey_hive(40, 0, hive_limits(4, 8));
    hive<Obj> b = holey_hive(40, 3, hive_limits(4, 8));
    std::map<int, std::pair<const Obj*, hive<Obj>::iterator>> held;
    for (auto it = b.begin(); it != b.end(); ++it) held[it->id] = {&*it, it};
    const long built = constructions;
    a.splice(b);
    EXPECT_EQ(constructions, built) << "splice moves blocks, not elements";
    for (auto& [id, p] : held) {
        EXPECT_EQ(p.first->id, id);
        EXPECT_TRUE(&*p.second == p.first);
        EXPECT_TRUE(a.get_iterator(p.first) == p.second);
    }
    // The spliced iterators work as iterators into a: stepping from one reaches a.end().
    auto it = held.begin()->second.second;
    long steps = 0;
    while (it != a.end()) { ++it; ++steps; }
    EXPECT_LE(steps, long(a.size()));
}

// The rvalue overload does the same.
TEST_F(HiveSplice, RvalueOverloadSplicesToo) {
    hive<int> a{1, 2};
    a.splice(hive<int>{3, 4, 5});
    EXPECT_EQ(std::multiset<int>(a.begin(), a.end()), (std::multiset<int>{1, 2, 3, 4, 5}));
}

// Splicing into an empty hive, and from an empty hive.
TEST_F(HiveSplice, WithEmptyHivesOnEitherSide) {
    hive<Obj> a(hive_limits(4, 8)), b = holey_hive(30, 4, hive_limits(4, 8));
    const auto want = id_set(b);
    a.splice(b);
    validate(a, want);
    hive<Obj> empty(hive_limits(4, 8));
    a.splice(empty);
    validate(a, want);
    EXPECT_TRUE(empty.empty());
}

// "Throws: length_error if any of x's active blocks are not within the bounds of current-limits";
// "If an exception is thrown, there are no effects."
TEST_F(HiveSplice, BlocksOutsideLimitsThrowAndChangeNothing) {
    hive<int> small(hive_limits(2, 2)), big(hive_limits(50, 50));
    small.insert(1);
    big.insert(10, 1);
    EXPECT_THROW(small.splice(big), LIMIT_ERROR);
    EXPECT_EQ(big.size(), 10u);
    EXPECT_EQ(small.size(), 1u);
}

// "Reserved blocks in x are not transferred into *this": capacity moves with the active blocks
// only, and x keeps its reserved ones. (Total capacity is conserved.)
TEST_F(HiveSplice, ConservesTotalCapacity) {
    hive<Obj> a = holey_hive(30, 0, hive_limits(4, 8));
    hive<Obj> b = holey_hive(50, 2, hive_limits(4, 8));
    b.reserve(b.capacity() + 40);
    const auto total = a.capacity() + b.capacity();
    a.splice(b);
    EXPECT_EQ(a.capacity() + b.capacity(), total);
    EXPECT_GE(a.capacity(), a.size());
}

// "If addressof(x) == this is true, the behavior is erroneous and there are no effects."
// (Erroneous behaviour may be diagnosed: plf::hive asserts, so it is left out there.)
#ifndef HIVE_PLF
TEST_F(HiveSplice, SelfSpliceHasNoEffect) {
    hive<Obj> h = holey_hive(40, 3);
    const auto before = ids(h);
    h.splice(h);
    EXPECT_EQ(ids(h), before);
}
#endif

// The destination's partly filled tail block stays usable after a splice.
TEST_F(HiveSplice, DestinationTailSpaceIsStillUsed) {
    hive<int> a(hive_limits(10, 10)), b(hive_limits(10, 10));
    a.insert(3, 1);                         // tail block: 3 of 10 used
    b.insert(10, 2);
    a.splice(b);
    EXPECT_EQ(a.size(), 13u);
    EXPECT_EQ(a.capacity(), 20u);
    for (int i = 0; i < 7; ++i) a.insert(3);   // fills the old tail's free space
    EXPECT_EQ(a.capacity(), 20u);
    std::multiset<int> got(a.begin(), a.end());
    EXPECT_EQ(got.count(1), 3u);
    EXPECT_EQ(got.count(2), 10u);
    EXPECT_EQ(got.count(3), 7u);
}

// The source is usable after a splice.
TEST_F(HiveSplice, SourceIsReusableAfterwards) {
    hive<Obj> a(hive_limits(4, 8)), b = holey_hive(20, 0, hive_limits(4, 8));
    a.splice(b);
    for (int i = 0; i < 10; ++i) b.emplace(500 + i);
    validate(b);
    EXPECT_EQ(a.size(), 20u);
}

// ================================================================================================
// [hive.operations]: unique
// ================================================================================================

// "Erases all but the first element from every consecutive group of equivalent elements";
// "Returns: The number of elements erased."
TEST_F(HiveUnique, RemovesConsecutiveDuplicatesAndCountsThem) {
    hive<int> h{1, 1, 2, 2, 2, 3, 1, 1};
    EXPECT_EQ(h.unique(), 4u);
    EXPECT_EQ(values(h), (std::vector<int>{1, 2, 3, 1}));
}

// The first of each group is the one kept (by address).
TEST_F(HiveUnique, KeepsTheFirstOfEachGroup) {
    hive<Obj> h;
    for (int id : {4, 4, 4, 5, 5, 6}) h.emplace(id);
    std::vector<const Obj*> firsts{&*h.begin(), &*std::next(h.begin(), 3), &*std::next(h.begin(), 5)};
    h.unique();
    std::vector<const Obj*> kept;
    for (auto& x : h) kept.push_back(&x);
    EXPECT_EQ(kept, firsts);
}

// With a predicate: binary_pred(*i, *(i - 1)) decides; exactly size() - 1 applications.
TEST_F(HiveUnique, UsesThePredicateExactlySizeMinusOneTimes) {
    hive<int> h{10, 11, 12, 20, 21, 30};
    int calls = 0;
    auto removed = h.unique([&](int a, int b) { ++calls; return a / 10 == b / 10; });
    EXPECT_EQ(calls, 5);
    EXPECT_EQ(removed, 3u);
    EXPECT_EQ(values(h), (std::vector<int>{10, 20, 30}));
}

// "If empty() is false, exactly size() - 1 applications ... otherwise no applications."
TEST_F(HiveUnique, EmptyAndSingleElementHivesCallNothing) {
    int calls = 0;
    auto pred = [&](int, int) { ++calls; return true; };
    hive<int> e;
    EXPECT_EQ(e.unique(pred), 0u);
    hive<int> one{1};
    EXPECT_EQ(one.unique(pred), 0u);
    EXPECT_EQ(calls, 0);
}

// Elements that survive are not moved.
TEST_F(HiveUnique, SurvivorsStayInPlace) {
    hive<Obj> h;
    for (int i = 0; i < 100; ++i) h.emplace(i / 3);
    std::vector<const Obj*> survivors;
    int last = -1;
    for (auto& x : h) if (x.id != last) { survivors.push_back(&x); last = x.id; }
    h.unique();
    std::vector<const Obj*> after;
    for (auto& x : h) after.push_back(&x);
    EXPECT_EQ(after, survivors);
}

// ================================================================================================
// [hive.operations]: sort
// ================================================================================================

// "Sorts *this according to the comp function object", with less<T> by default.
TEST_F(HiveSort, SortsAscendingByDefault) {
    std::mt19937 rng(3);
    hive<int> h(hive_limits(3, 9));
    std::vector<int> ref;
    for (int i = 0; i < 2000; ++i) { int x = int(rng() % 500); h.insert(x); ref.push_back(x); }
    h.sort();
    std::sort(ref.begin(), ref.end());
    EXPECT_EQ(values(h), ref);
}

TEST_F(HiveSort, SortsByTheGivenComparison) {
    hive<Obj> h = holey_hive(300, 4, hive_limits(4, 16));
    h.sort([](const Obj& a, const Obj& b) { return a.id > b.id; });
    auto v = ids(h);
    EXPECT_TRUE(std::is_sorted(v.begin(), v.end(), std::greater<>()));
    validate(h);
}

// Sorting keeps the multiset of elements (equal elements may be reordered: not required to be
// stable).
TEST_F(HiveSort, KeepsTheSameElements) {
    hive<Obj> h = holey_hive(250, 3);
    for (int i = 0; i < 50; ++i) h.emplace(i % 7);
    const auto before = id_set(h);
    h.sort();
    EXPECT_EQ(id_set(h), before);
    EXPECT_EQ(live_objects, long(h.size()));
}

// Sorting moves values between the existing slots: the set of element addresses is unchanged
// and the hive's structure (size, capacity) is the same. (The standard allows invalidation; all
// implementations here sort in place.)
TEST_F(HiveSort, MovesValuesNotSlots) {
    std::mt19937 rng(7);
    hive<int> h(hive_limits(3, 9));
    for (int i = 0; i < 3000; ++i) h.insert(int(rng() % 300));
    for (auto it = h.begin(); it != h.end();) it = (*it & 1) ? h.erase(it) : std::next(it);
    std::vector<const int*> addrs;
    for (auto& x : h) addrs.push_back(&x);
    const auto cap = h.capacity();
    h.sort(std::greater<>());
    std::size_t i = 0;
    for (auto& x : h) EXPECT_EQ(&x, addrs[i++]);
    EXPECT_EQ(h.capacity(), cap);
}

TEST_F(HiveSort, EmptyAndSingleElementHives) {
    hive<int> e;
    e.sort();
    EXPECT_TRUE(e.empty());
    hive<int> one{5};
    one.sort();
    EXPECT_EQ(values(one), std::vector<int>{5});
}

// sort then unique leaves each value once, in order: the classic pairing.
TEST_F(HiveSort, SortThenUniqueDeduplicates) {
    std::mt19937 rng(11);
    hive<int> h(hive_limits(3, 9));
    std::set<int> ref;
    for (int i = 0; i < 1000; ++i) { int x = int(rng() % 100); h.insert(x); ref.insert(x); }
    h.sort();
    const auto removed = h.unique();
    EXPECT_EQ(values(h), std::vector<int>(ref.begin(), ref.end()));
    EXPECT_EQ(removed, 1000u - ref.size());
}
