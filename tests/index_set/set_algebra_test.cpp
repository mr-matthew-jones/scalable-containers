// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// index_set: set algebra. The in-place operators |=, &= and -=, and the lazy expressions
// a & b, a | b, a ^ b and a - b (SET EXPRESSIONS in index_set.hpp): their compile-time interface,
// their results against the std set algorithms, their capacities, and every way of traversing
// them (for_each, for_each_block, the blocks() loop, to_set(), and splitting serially and on
// threads).
//
// The reference results come from the standard set algorithms (C++23, N4950):
//   [set.union] std::set_union, [set.intersection] std::set_intersection,
//   [set.difference] std::set_difference, [set.symmetric.difference] std::set_symmetric_difference.
//
// Sections
//   1. In-place algebra          |=, &=, -= against std::set; self, empty operand, chaining
//   2. Expression interface      compile-time: temporaries refused, no word access, copyable
//   3. Expression results        every operator and some nested expressions at many capacities
//   4. Sparse expressions        huge, sparse operands are skipped through the summaries
#include "support/set_test_support.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <iterator>
#include <random>
#include <string>
#include <utility>
#include <vector>

using namespace mmj::containers;
using namespace set_test;

// =============================================================================================
// 1. In-place algebra
// =============================================================================================

class InPlaceAlgebra : public ::testing::TestWithParam<std::size_t> {
protected:
    void SetUp() override {
        const std::size_t cap = GetParam();
        const std::size_t n = std::max<std::size_t>(1, cap / 5);
        a = random_set(cap, n, unsigned(cap), ra);
        b = random_set(cap, n, unsigned(cap) + 1, rb);
    }
    Ref ra, rb;
    index_set a, b;
};

TEST_P(InPlaceAlgebra, UnionMatchesStdSetUnion) {
    a |= b;
    Ref expected;
    std::set_union(ra.begin(), ra.end(), rb.begin(), rb.end(), std::inserter(expected, expected.end()));
    expect_same(a, expected);
}

TEST_P(InPlaceAlgebra, IntersectionMatchesStdSetIntersection) {
    a &= b;
    Ref expected;
    std::set_intersection(ra.begin(), ra.end(), rb.begin(), rb.end(), std::inserter(expected, expected.end()));
    expect_same(a, expected);
}

TEST_P(InPlaceAlgebra, DifferenceMatchesStdSetDifference) {
    a -= b;
    Ref expected;
    std::set_difference(ra.begin(), ra.end(), rb.begin(), rb.end(), std::inserter(expected, expected.end()));
    expect_same(a, expected);
}

TEST_P(InPlaceAlgebra, LeavesTheRightOperandUnchanged) {
    a |= b;
    a &= b;
    a -= b;
    expect_same(b, rb);
}

INSTANTIATE_TEST_SUITE_P(Capacities, InPlaceAlgebra,
                         ::testing::Values(std::size_t{50}, std::size_t{64}, std::size_t{5000}, std::size_t{70000}));

TEST(InPlaceAlgebraEdges, WithItselfIsWellDefined) {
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

TEST(InPlaceAlgebraEdges, OperatorsReturnTheLeftOperandSoTheyChain) {
    Ref ra, rb, rc;
    index_set a = random_set(5000, 700, 131, ra);
    const index_set b = random_set(5000, 700, 132, rb);
    const index_set c = random_set(5000, 700, 133, rc);
    EXPECT_EQ(&(a |= b), &a);
    ((a |= b) -= c) &= b;
    Ref expected;
    for (std::uint32_t v : rb) if (!rc.count(v)) expected.insert(v);     // ((a | b) - c) & b == b - c
    expect_same(a, expected);
}

TEST(InPlaceAlgebraEdges, WithAnEmptyOperand) {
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

// =============================================================================================
// 2. Expression interface (compile time)
// =============================================================================================
// An expression holds references, like std::string_view, so a temporary set is refused.

template <class L, class R> concept CanAnd   = requires(L&& l, R&& r) { std::forward<L>(l) & std::forward<R>(r); };
template <class L, class R> concept CanMinus = requires(L&& l, R&& r) { std::forward<L>(l) - std::forward<R>(r); };
using E = decltype(std::declval<const index_set&>() & std::declval<const index_set&>());
static_assert(CanAnd<const index_set&, const index_set&>);
static_assert(!CanAnd<index_set, const index_set&>);       // temporary set refused
static_assert(!CanAnd<const index_set&, index_set>);
static_assert(!CanMinus<index_set, index_set>);
static_assert(CanAnd<E, const index_set&> && CanAnd<const index_set&, E> && CanAnd<E, E>);   // they nest
static_assert(!CanAnd<E, index_set> && !CanAnd<index_set, E>);
template <class T> concept HasWord = requires(const T& t) { t.word(0); };
template <class T> concept HasNext = requires(const T& t) { t.next(0); };
template <class T> concept HasData = requires(const T& t) { t.data(); };
static_assert(!HasWord<E> && !HasNext<E>);                 // the word interface stays private
static_assert(!HasWord<index_set> && !HasNext<index_set> && !HasData<index_set>);
static_assert(std::is_copy_assignable_v<E>);

// =============================================================================================
// 3. Expression results
// =============================================================================================

namespace {

template <class X>
List via_for_each(const X& x) {
    List v;
    x.for_each([&](std::uint32_t i) { v.push_back(i); });
    return v;
}

// Every traversal of expression x gives `ref`, and its capacity is `cap`.
template <class X>
void check_expr(const X& x, const List& ref, std::size_t cap) {
    EXPECT_EQ(via_for_each(x), ref);
    EXPECT_EQ(x.capacity(), cap);
    EXPECT_EQ(x.empty(), ref.empty());

    List w;
    x.for_each_block([&](index_set::block_t b) { EXPECT_GT(b.size(), 0u); for (auto i : b) w.push_back(i); });
    EXPECT_EQ(w, ref);

    List l;   // the loop skips candidate words whose computed word is empty (a & b)
    for (index_set::block_t b : x.blocks()) { EXPECT_GT(b.size(), 0u); for (auto i : b) l.push_back(i); }
    EXPECT_EQ(l, ref);

    const index_set t = x.to_set();
    EXPECT_EQ(t.capacity(), cap);
    EXPECT_TRUE(t.validate());
    EXPECT_EQ(members(t), ref);

    for (std::size_t g : {1, 3, 16}) {
        List p;
        std::vector<List> pieces;
        auto body = [&](const auto& r) { List q; r.for_each([&](std::uint32_t i) { q.push_back(i); }); pieces.push_back(q); };
        run_serial(x.blocks(g), body);
        for (std::size_t k = 0; k < pieces.size(); ++k) {
            if (k && !pieces[k - 1].empty() && !pieces[k].empty()) { EXPECT_LT(pieces[k - 1].back() / 64, pieces[k].front() / 64); }
            p.insert(p.end(), pieces[k].begin(), pieces[k].end());
        }
        EXPECT_EQ(p, ref) << "grain " << g;
    }

    std::vector<std::atomic<int>> hits(cap + 1);
    auto tb = [&](const auto& r) { r.for_each([&](std::uint32_t i) { hits[i].fetch_add(1, std::memory_order_relaxed); }); };
    run_threads(x.blocks(1), tb);
    std::size_t k = 0;
    for (std::size_t i = 0; i < cap; ++i) {
        const int want = (k < ref.size() && ref[k] == i) ? 1 : 0;
        k += std::size_t(want);
        ASSERT_EQ(hits[i].load(), want) << "index " << i;
    }
}

List set_op(const List& a, const List& b, char op) {
    List r;
    if (op == '&') std::set_intersection(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(r));
    if (op == '|') std::set_union(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(r));
    if (op == '^') std::set_symmetric_difference(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(r));
    if (op == '-') std::set_difference(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(r));
    return r;
}

}  // namespace

// One test per capacity of the left operand; the right operand's capacity is the same, 4097 or
// 100000. The result's capacity is the smaller one for &, the larger for | and ^, and a's for a - b.
class Expressions : public ::testing::TestWithParam<std::size_t> {};

TEST_P(Expressions, OperatorsMatchTheStdSetAlgorithms) {
    const std::size_t ca = GetParam();
    std::mt19937_64 rng(7 + ca);
    for (int rep = 0; rep < 3; ++rep)
    for (std::size_t cb : {ca, std::size_t(4097), std::size_t(100000)})
    for (double da : {0.0, 0.0005, 0.05, 0.5, 1.0})
    for (double db : {0.0005, 0.5}) {
        SCOPED_TRACE(::testing::Message() << "rep " << rep << ", capacity b " << cb << ", density a " << da << ", density b " << db);
        const index_set a = random_set_with_density(rng, ca, da);
        const index_set b = random_set_with_density(rng, cb, db);
        const index_set c = random_set_with_density(rng, std::max(ca, cb), 0.3);
        const List A = members(a), B = members(b), C = members(c);
        const std::size_t mn = std::min(ca, cb), mx = std::max(ca, cb);
        { SCOPED_TRACE("a & b"); check_expr(a & b, set_op(A, B, '&'), mn); }
        { SCOPED_TRACE("a | b"); check_expr(a | b, set_op(A, B, '|'), mx); }
        { SCOPED_TRACE("a ^ b"); check_expr(a ^ b, set_op(A, B, '^'), mx); }
        { SCOPED_TRACE("a - b"); check_expr(a - b, set_op(A, B, '-'), ca); }
        { SCOPED_TRACE("b - a"); check_expr(b - a, set_op(B, A, '-'), cb); }
    }
}

TEST_P(Expressions, NestedExpressionsMatchTheStdSetAlgorithms) {
    const std::size_t ca = GetParam();
    std::mt19937_64 rng(1007 + ca);
    for (int rep = 0; rep < 3; ++rep)
    for (std::size_t cb : {ca, std::size_t(4097), std::size_t(100000)})
    for (double da : {0.0, 0.0005, 0.05, 0.5, 1.0})
    for (double db : {0.0005, 0.5}) {
        SCOPED_TRACE(::testing::Message() << "rep " << rep << ", capacity b " << cb << ", density a " << da << ", density b " << db);
        const index_set a = random_set_with_density(rng, ca, da);
        const index_set b = random_set_with_density(rng, cb, db);
        const index_set c = random_set_with_density(rng, std::max(ca, cb), 0.3);
        const List A = members(a), B = members(b), C = members(c);
        const std::size_t mn = std::min(ca, cb), mx = std::max(ca, cb);
        { SCOPED_TRACE("(a | b) - c"); check_expr((a | b) - c, set_op(set_op(A, B, '|'), C, '-'), mx); }
        { SCOPED_TRACE("a & (b | c)"); check_expr(a & (b | c), set_op(A, set_op(B, C, '|'), '&'), std::min(ca, mx)); }
        { SCOPED_TRACE("(a & b) ^ (b - c)"); check_expr((a & b) ^ (b - c), set_op(set_op(A, B, '&'), set_op(B, C, '-'), '^'), std::max(mn, cb)); }
    }
}

TEST_P(Expressions, WithItselfGiveTheSetOrNothing) {
    const std::size_t ca = GetParam();
    std::mt19937_64 rng(2007 + ca);
    for (double da : {0.0, 0.0005, 0.05, 0.5, 1.0}) {
        SCOPED_TRACE(::testing::Message() << "density " << da);
        const index_set a = random_set_with_density(rng, ca, da);
        const List A = members(a);
        { SCOPED_TRACE("a & a"); check_expr(a & a, A, ca); }
        { SCOPED_TRACE("a | a"); check_expr(a | a, A, ca); }
        { SCOPED_TRACE("a ^ a"); check_expr(a ^ a, List{}, ca); }
        { SCOPED_TRACE("a - a"); check_expr(a - a, List{}, ca); }
    }
}

INSTANTIATE_TEST_SUITE_P(Capacities, Expressions,
    ::testing::Values(std::size_t{0}, std::size_t{1}, std::size_t{64}, std::size_t{65}, std::size_t{4096},
                      std::size_t{4097}, std::size_t{100000}, std::size_t{300000}));

TEST(ExpressionUse, EmptyTellsWhetherTwoSetsIntersect) {
    index_set a(1000), b(1000);
    a.insert(10);
    b.insert(11);
    EXPECT_TRUE((a & b).empty());
    b.insert(10);
    EXPECT_FALSE((a & b).empty());
}

TEST(ExpressionUse, ReflectsTheOperandsAtTraversalTime) {
    index_set a(1000), b(1000);
    a.insert(1);
    a.insert(2);
    const auto diff = a - b;                // lazy: nothing is computed yet
    b.insert(1);
    EXPECT_EQ(via_for_each(diff), (List{2}));
}

// =============================================================================================
// 4. Sparse expressions
// =============================================================================================

// Leapfrog and summaries on huge, sparse sets: should take microseconds.
TEST(SparseExpressions, HugeSparseOperandsAreSkippedThroughTheSummaries) {
    index_set x(1u << 31), y(1u << 31);
    for (std::uint32_t i = 0; i < 1000; ++i) {
        x.insert(i * 2);
        y.insert((1u << 31) - 1 - i * 2);
    }
    x.insert(1u << 30);
    y.insert(1u << 30);
    const auto t0 = std::chrono::steady_clock::now();
    const List r = via_for_each(x & y);
    const bool e = (x - x).empty();
    const List u = via_for_each(x | y);
    const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
    EXPECT_EQ(r, List{1u << 30});
    EXPECT_TRUE(e);
    EXPECT_EQ(u.size(), 2001u);
    RecordProperty("microseconds", std::to_string(us));
}
