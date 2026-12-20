// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// The non-member erasure functions erase(c, value) and erase_if(c, pred) ([hive.erasure]).
#include "support/hive_test.hpp"

namespace {

using HiveErasure = HiveTest;

}  // namespace

// ================================================================================================
// [hive.erasure]: erase_if
// ================================================================================================

// erase_if(c, pred) erases every element for which pred is true and returns how many it erased
// (original_size - c.size()).
TEST_F(HiveErasure, EraseIfRemovesMatchesAndReturnsTheCount) {
    hive<Obj> h = holey_hive(300, 0, hive_limits(4, 16));
    std::multiset<int> want;
    for (int i = 0; i < 300; ++i) if (i % 5 != 2) want.insert(i);
    const auto removed = erase_if(h, [](const Obj& o) { return o.id % 5 == 2; });
    EXPECT_EQ(removed, 60u);
    validate(h, want);
}

// The specification is a loop over begin()..end(): pred is called once per element, in
// iteration order.
TEST_F(HiveErasure, EraseIfCallsPredOncePerElementInOrder) {
    hive<Obj> h = holey_hive(200, 3, hive_limits(3, 9));
    const auto order = ids(h);
    std::vector<int> seen;
    erase_if(h, [&](const Obj& o) { seen.push_back(o.id); return o.id % 2 == 0; });
    EXPECT_EQ(seen, order);
}

// The survivors keep their addresses and relative order.
TEST_F(HiveErasure, EraseIfKeepsSurvivorsInPlaceAndInOrder) {
    hive<Obj> h = holey_hive(200, 0, hive_limits(3, 9));
    std::vector<const Obj*> survivors;
    for (auto& x : h) if (x.id % 3 != 0) survivors.push_back(&x);
    erase_if(h, [](const Obj& o) { return o.id % 3 == 0; });
    std::vector<const Obj*> after;
    for (auto& x : h) after.push_back(&x);
    EXPECT_EQ(after, survivors);
}

TEST_F(HiveErasure, EraseIfMatchingNothingOrEverything) {
    hive<Obj> h = holey_hive(100, 4);
    const auto n = h.size();
    EXPECT_EQ(erase_if(h, [](const Obj&) { return false; }), 0u);
    EXPECT_EQ(h.size(), n);
    EXPECT_EQ(erase_if(h, [](const Obj&) { return true; }), n);
    EXPECT_TRUE(h.empty());
    EXPECT_TRUE(h.begin() == h.end());
    hive<int> e;
    EXPECT_EQ(erase_if(e, [](int) { return true; }), 0u);
}

// The hive keeps working after erase_if, for insert and erase.
TEST_F(HiveErasure, HiveIsUsableAfterEraseIf) {
    hive<Obj> h = holey_hive(300, 0, hive_limits(4, 16));
    erase_if(h, [](const Obj& o) { return o.id % 2 == 0; });
    for (int i = 0; i < 100; ++i) h.emplace(1000 + i);
    h.erase(h.begin());
    validate(h);
}

// ================================================================================================
// [hive.erasure]: erase
// ================================================================================================

// erase(c, value) is erase_if(c, [&](const auto& elem) { return elem == value; }).
TEST_F(HiveErasure, EraseRemovesEveryEqualElement) {
    hive<int> h{1, 2, 1, 3, 1, 4};
    EXPECT_EQ(erase(h, 1), 3u);
    EXPECT_EQ(values(h), (std::vector<int>{2, 3, 4}));
    EXPECT_EQ(erase(h, 9), 0u);
    EXPECT_EQ(h.size(), 3u);
}

// LWG4233: erase(c, value) works when == returns a type that only converts to bool.
namespace {
struct Truthy {
    bool v;
    operator bool() const noexcept { return v; }
};
struct Tagged {
    int x;
    friend Truthy operator==(const Tagged& a, const Tagged& b) noexcept { return {a.x == b.x}; }
};
}  // namespace

TEST_F(HiveErasure, EraseAcceptsAnEqualityThatReturnsABooleanLikeType) {
    hive<Tagged> h{Tagged{1}, Tagged{2}, Tagged{1}};
    EXPECT_EQ(erase(h, Tagged{1}), 2u);
    ASSERT_EQ(h.size(), 1u);
    EXPECT_EQ(h.begin()->x, 2);
}

// The value type U may differ from T, compared with == (plf::hive takes only T).
#ifndef HIVE_PLF
TEST_F(HiveErasure, EraseAcceptsAComparableValueOfAnotherType) {
    hive<long> h{1, 2, 3, 2};
    EXPECT_EQ(erase(h, 2), 2u);
    EXPECT_EQ(values(h), (std::vector<long>{1, 3}));
}
#endif
