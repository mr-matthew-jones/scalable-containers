// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Exception guarantees stated across [hive.cons], [hive.modifiers] and [hive.operations], and
// the general rule of [container.reqmts] that a throwing operation leaks nothing.
//
// Obj's value constructor and copy constructor throw 42 when throw_countdown reaches zero; the
// fixture checks after every test that no Obj is left alive.
#include "support/hive_test.hpp"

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
