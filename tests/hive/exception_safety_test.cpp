// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Exception guarantees stated across [hive.cons], [hive.modifiers] and [hive.operations], and
// the general rule of [container.reqmts] that a throwing operation leaks nothing.
//
// Obj's value constructor and copy constructor throw 42 when throw_countdown reaches zero; the
// fixture checks after every test that no Obj is left alive.
#include "support/hive_test.hpp"

#include <cstddef>
#include <ranges>
#include <vector>

namespace {

using HiveExceptionSafety = HiveTest;

// Runs f with the n-th throwing construction from now set to throw, and reports whether it did.
template <class F>
bool throws_at(long n, F f) {
    throw_countdown = n;
    bool threw = false;
    try { f(); } catch (int) { threw = true; }
    throw_countdown = -1;
    return threw;
}

}  // namespace

// ================================================================================================
// [hive.modifiers]: emplace and insert, "If an exception is thrown, there are no effects."
// ================================================================================================

TEST_F(HiveExceptionSafety, ThrowingEmplaceHasNoEffect) {
    hive<Obj> h = holey_hive(100, 3);
    const auto before = ids(h);
    const auto cap = h.capacity();
    EXPECT_TRUE(throws_at(1, [&] { h.emplace(-1); }));
    EXPECT_EQ(ids(h), before);
    EXPECT_EQ(h.capacity(), cap);
    validate(h);
}

TEST_F(HiveExceptionSafety, ThrowingInsertCopyHasNoEffect) {
    hive<Obj> h = holey_hive(50, 0);
    const auto before = ids(h);
    const Obj src(9);
    EXPECT_TRUE(throws_at(1, [&] { h.insert(src); }));
    EXPECT_EQ(ids(h), before);
}

// At every position in a block (start, middle, the slot before a new block is needed), a
// throwing emplace leaves the hive as it was and still working.
TEST_F(HiveExceptionSafety, ThrowAtEveryAppendPositionHasNoEffect) {
    for (int k = 0; k < 150; ++k) {
        hive<Obj> h(hive_limits(64, 64));
        for (int i = 0; i < k; ++i) h.emplace(i);
        EXPECT_TRUE(throws_at(1, [&] { h.emplace(-1); }));
        EXPECT_EQ(h.size(), std::size_t(k));
        std::size_t n = 0;
        for (auto it = h.begin(); it != h.end(); ++it, ++n) EXPECT_EQ(it->id, int(n));
        EXPECT_EQ(n, std::size_t(k));
        h.emplace(k);
        EXPECT_EQ(h.size(), std::size_t(k + 1));
    }
}

// A throwing emplace into an erased slot (rather than at the end) has no effect either.
TEST_F(HiveExceptionSafety, ThrowWhileReusingAnErasedSlotHasNoEffect) {
    hive<Obj> h = holey_hive(64, 2, hive_limits(8, 8));
    const auto before = ids(h);
    EXPECT_TRUE(throws_at(1, [&] { h.emplace(-1); }));
    EXPECT_EQ(ids(h), before);
    h.emplace(-2);
    validate(h);
}

// ================================================================================================
// Bulk insertion: the basic guarantee (the elements inserted before the throw stay, nothing leaks)
// ================================================================================================

TEST_F(HiveExceptionSafety, ThrowDuringRangeInsertKeepsAValidHive) {
    hive<Obj> h(hive_limits(2, 5));
    for (int i = 0; i < 20; ++i) h.emplace(i);
    std::vector<Obj> src;
    for (int i = 100; i < 140; ++i) src.emplace_back(i);
    EXPECT_TRUE(throws_at(10, [&] { h.insert(src.begin(), src.end()); }));
    EXPECT_EQ(h.size(), 29u);   // the first 9 copies made it
    validate(h);
}

// Whichever copy throws, in an erased slot, the rest of the last block or a new block, the
// elements before it stay, nothing leaks, and the hive goes on working.
TEST_F(HiveExceptionSafety, ThrowAtEveryRangeInsertPositionKeepsTheElementsBefore) {
    std::vector<Obj> src;
    for (int i = 0; i < 90; ++i) src.emplace_back(1000 + i);
    for (int at = 1; at <= 90; ++at) {
        hive<Obj> h = holey_hive(70, 4, hive_limits(30, 30));
        auto want = id_set(h);
        for (int i = 0; i < at - 1; ++i) want.insert(1000 + i);
        EXPECT_TRUE(throws_at(at, [&] { h.insert(src.begin(), src.end()); }));
        validate(h, want);
        h.insert(src.begin(), src.end());
        for (auto& o : src) want.insert(o.id);
        validate(h, want);
    }
}

// An iterator over 0, 1, 2, ... whose increment to `bad` throws: the element read before that
// increment was already inserted.
struct ThrowingIncrement {
    using value_type = int;
    using difference_type = std::ptrdiff_t;
    int i = 0, bad = -1;
    int operator*() const { return i; }
    ThrowingIncrement& operator++() {
        if (i + 1 == bad) throw 42;
        ++i;
        return *this;
    }
    ThrowingIncrement operator++(int) { auto t = *this; ++*this; return t; }
    friend bool operator==(const ThrowingIncrement& a, const ThrowingIncrement& b) { return a.i == b.i; }
    friend std::ptrdiff_t operator-(const ThrowingIncrement& a, const ThrowingIncrement& b) { return a.i - b.i; }
};
#ifndef HIVE_PLF
TEST_F(HiveExceptionSafety, ThrowingIteratorIncrementKeepsTheElementsBefore) {
    for (int bad = 1; bad <= 90; ++bad) {
        hive<Obj> h = holey_hive(70, 4, hive_limits(30, 30));
        auto want = id_set(h);
        for (int i = 0; i < bad; ++i) want.insert(i);
        EXPECT_THROW(h.insert_range(std::ranges::subrange(ThrowingIncrement{0, bad}, ThrowingIncrement{100})
                                    | std::views::transform([](int i) { return Obj(i); })), int);
        validate(h, want);
    }
}
#endif

TEST_F(HiveExceptionSafety, ThrowDuringCountInsertKeepsAValidHive) {
    hive<Obj> h = holey_hive(30, 3);
    const auto n = h.size();
    const Obj v(5);
    EXPECT_TRUE(throws_at(7, [&] { h.insert(20, v); }));
    EXPECT_GE(h.size(), n);
    EXPECT_LE(h.size(), n + 6);
    validate(h);
}

// ================================================================================================
// [hive.cons]: a throwing constructor or assignment leaks nothing
// ================================================================================================

TEST_F(HiveExceptionSafety, ThrowDuringCopyConstructionLeaksNothing) {
    hive<Obj> h = holey_hive(60, 4);
    EXPECT_TRUE(throws_at(15, [&] { hive<Obj> copy(h); }));
    validate(h);
}

TEST_F(HiveExceptionSafety, ThrowDuringRangeConstructionLeaksNothing) {
    std::vector<Obj> src;
    for (int i = 0; i < 40; ++i) src.emplace_back(i);
    EXPECT_TRUE(throws_at(20, [&] { hive<Obj> h(src.begin(), src.end(), hive_limits(3, 7)); }));
}

TEST_F(HiveExceptionSafety, ThrowDuringCopyAssignmentLeavesAValidHive) {
    hive<Obj> src = holey_hive(60, 4), dst = holey_hive(30, 0);
    EXPECT_TRUE(throws_at(15, [&] { dst = src; }));
    validate(dst);
    validate(src);
}

// ================================================================================================
// [hive.operations]: splice, "If an exception is thrown, there are no effects."
// ================================================================================================

TEST_F(HiveExceptionSafety, FailedSpliceChangesNeitherHive) {
    hive<Obj> a = holey_hive(20, 0, hive_limits(2, 3));
    hive<Obj> b = holey_hive(40, 3, clamp_to_hard<Obj>(hive_limits(30, 30)));
    const auto ia = ids(a), ib = ids(b);
    EXPECT_THROW(a.splice(b), LIMIT_ERROR);
    EXPECT_EQ(ids(a), ia);
    EXPECT_EQ(ids(b), ib);
}
