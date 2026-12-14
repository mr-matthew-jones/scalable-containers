// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
#include "index_set/index_set.hpp"
#include <gtest/gtest.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <random>
#include <thread>
using namespace mmj::containers;
using V = std::vector<uint32_t>;
struct split {};

template <class R, class Body> void run_serial(R r, Body& body) {
    if (!r.is_divisible()) { body(r); return; }
    R right(r, split{}); run_serial(r, body); run_serial(right, body);
}
template <class R, class Body> void run_threads(R r, Body& body, int depth) {
    if (!r.is_divisible()) { body(r); return; }
    R right(r, split{});
    if (depth < 4) { std::thread t([&] { run_threads(right, body, depth + 1); }); run_threads(r, body, depth + 1); t.join(); }
    else { run_threads(r, body, depth + 1); run_threads(right, body, depth + 1); }
}

// Compile-time interface checks.
template <class L, class R> concept CanAnd   = requires(L&& l, R&& r) { std::forward<L>(l) & std::forward<R>(r); };
template <class L, class R> concept CanMinus = requires(L&& l, R&& r) { std::forward<L>(l) - std::forward<R>(r); };
using E = decltype(std::declval<const index_set&>() & std::declval<const index_set&>());
static_assert(CanAnd<const index_set&, const index_set&>);
static_assert(!CanAnd<index_set, const index_set&>);       // temporary set refused
static_assert(!CanAnd<const index_set&, index_set>);
static_assert(!CanMinus<index_set, index_set>);
static_assert(CanAnd<E, const index_set&> && CanAnd<const index_set&, E> && CanAnd<E, E>);
static_assert(!CanAnd<E, index_set> && !CanAnd<index_set, E>);
template <class T> concept HasWord = requires(const T& t) { t.word(0); };
template <class T> concept HasNext = requires(const T& t) { t.next(0); };
template <class T> concept HasData = requires(const T& t) { t.data(); };
static_assert(!HasWord<E> && !HasNext<E>);              // no word interface on expressions
static_assert(!HasWord<index_set> && !HasNext<index_set> && !HasData<index_set>);
static_assert(std::is_copy_assignable_v<E>);

V members(const index_set& s) { return V(s.begin(), s.end()); }
template <class X> V via_for_each(const X& x) { V v; x.for_each([&](uint32_t i) { v.push_back(i); }); return v; }

template <class X>
void check_expr(const X& x, const V& ref, size_t cap) {
    EXPECT_EQ(via_for_each(x), ref);
    EXPECT_EQ(x.capacity(), cap);
    EXPECT_EQ(x.empty(), ref.empty());
    V w; x.for_each_block([&](index_set::block_t ws) { EXPECT_TRUE(ws.size() > 0); for (auto i : ws) w.push_back(i); });
    EXPECT_EQ(w, ref);
    V l; for (index_set::block_t ws : x.blocks()) { EXPECT_TRUE(ws.size() > 0); for (auto i : ws) l.push_back(i); }
    EXPECT_EQ(l, ref);   // the loop skips candidate words whose computed word is empty (a & b)
    index_set t = x.to_set();
    EXPECT_TRUE(t.capacity() == cap && t.validate() && members(t) == ref);
    for (size_t g : {1, 3, 16}) {
        V p; std::vector<V> pieces;
        auto body = [&](const auto& r) { V q; r.for_each([&](uint32_t i) { q.push_back(i); }); pieces.push_back(q); };
        run_serial(x.blocks(g), body);
        for (size_t k = 0; k < pieces.size(); ++k) {
            if (k && !pieces[k - 1].empty() && !pieces[k].empty()) { EXPECT_TRUE(pieces[k - 1].back() / 64 < pieces[k].front() / 64); }
            p.insert(p.end(), pieces[k].begin(), pieces[k].end());
        }
        EXPECT_EQ(p, ref);
    }
    std::vector<std::atomic<int>> hits(cap + 1);
    auto tb = [&](const auto& r) { r.for_each([&](uint32_t i) { hits[i].fetch_add(1, std::memory_order_relaxed); }); };
    run_threads(x.blocks(1), tb, 0);
    size_t k = 0;
    for (size_t i = 0; i < cap; ++i) { int want = (k < ref.size() && ref[k] == i) ? 1 : 0; k += want; EXPECT_EQ(hits[i].load(), want) << "index " << i; }
}

V set_op(const V& a, const V& b, char op) {
    V r;
    if (op == '&') std::set_intersection(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(r));
    if (op == '|') std::set_union(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(r));
    if (op == '^') std::set_symmetric_difference(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(r));
    if (op == '-') std::set_difference(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(r));
    return r;
}

index_set random_set(std::mt19937_64& rng, size_t cap, double d) {
    index_set s(cap); std::bernoulli_distribution keep(d);
    if (d < 0.01) { std::uniform_int_distribution<size_t> u(0, cap ? cap - 1 : 0); for (size_t n = size_t(cap * d) + 1; cap && n--; ) s.insert(u(rng)); }
    else for (size_t i = 0; i < cap; ++i) if (keep(rng)) s.insert(i);
    return s;
}

// Every operator, and some nested expressions, against std::set_* on the member lists. One test
// per capacity of the left operand; the right operand's capacity is the same, 4097 or 100000.
class ExprTest : public ::testing::TestWithParam<size_t> {};

TEST_P(ExprTest, OperatorsMatchSetAlgorithms) {
    const size_t ca = GetParam();
    std::mt19937_64 rng(7 + ca);
    for (int rep = 0; rep < 3; ++rep)
    for (size_t cb : {ca, size_t(4097), size_t(100000)}) for (double da : {0.0, 0.0005, 0.05, 0.5, 1.0}) for (double db : {0.0005, 0.5}) {
        SCOPED_TRACE(::testing::Message() << "rep " << rep << ", capacity b " << cb << ", density a " << da << ", density b " << db);
        index_set a = random_set(rng, ca, da), b = random_set(rng, cb, db), c = random_set(rng, std::max(ca, cb), 0.3);
        V A = members(a), B = members(b), C = members(c);
        size_t mn = std::min(ca, cb), mx = std::max(ca, cb);
        { SCOPED_TRACE("a & b"); check_expr(a & b, set_op(A, B, '&'), mn); }
        { SCOPED_TRACE("a | b"); check_expr(a | b, set_op(A, B, '|'), mx); }
        { SCOPED_TRACE("a ^ b"); check_expr(a ^ b, set_op(A, B, '^'), mx); }
        { SCOPED_TRACE("a - b"); check_expr(a - b, set_op(A, B, '-'), ca); }
        { SCOPED_TRACE("b - a"); check_expr(b - a, set_op(B, A, '-'), cb); }
        { SCOPED_TRACE("(a | b) - c"); check_expr((a | b) - c, set_op(set_op(A, B, '|'), C, '-'), mx); }
        { SCOPED_TRACE("a & (b | c)"); check_expr(a & (b | c), set_op(A, set_op(B, C, '|'), '&'), std::min(ca, mx)); }
        { SCOPED_TRACE("(a & b) ^ (b - c)"); check_expr((a & b) ^ (b - c), set_op(set_op(A, B, '&'), set_op(B, C, '-'), '^'), std::max(mn, cb)); }
        { SCOPED_TRACE("a & a"); check_expr(a & a, A, ca); }
        { SCOPED_TRACE("a - a"); check_expr(a - a, V{}, ca); }
    }
}
INSTANTIATE_TEST_SUITE_P(Capacities, ExprTest,
    ::testing::Values(size_t{0}, size_t{1}, size_t{64}, size_t{65}, size_t{4096}, size_t{4097}, size_t{100000}, size_t{300000}));

// Leapfrog and summaries on huge, sparse sets: should take microseconds.
TEST(Expr, HugeSparse) {
    index_set x(1u << 31), y(1u << 31);
    for (uint32_t i = 0; i < 1000; ++i) { x.insert(i * 2); y.insert((1u << 31) - 1 - i * 2); }
    x.insert(1u << 30); y.insert(1u << 30);
    auto t0 = std::chrono::steady_clock::now();
    V r = via_for_each(x & y); bool e = (x - x).empty(); V u = via_for_each(x | y);
    double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
    EXPECT_EQ(r, V{1u << 30});
    EXPECT_TRUE(e);
    EXPECT_EQ(u.size(), 2001u);
    RecordProperty("microseconds", std::to_string(us));
}
