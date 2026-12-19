// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// index_set: block traversal. block_t, for_each_block(), the loop over blocks(), and
// block_range_t as a TBB Range: splitting serially (both split tags) and on threads. Described
// under WORDS AND BLOCKS and FAST AND PARALLEL TRAVERSAL in index_set.hpp.
//
// There is no standard container with blocks; the Range promises are TBB's (the Range named
// requirement: copy constructible, empty(), is_divisible(), R(R&, split)), and the loop over
// blocks() is a [range.refinements] input range.
//
// Sections
//   1. block_t                 a word holding at least one member: size, front, back, iteration
//   2. for_each_block()        one call per block, ascending, members grouped by 64-index word
//   3. Loop over blocks()      the same blocks as for_each_block()
//   4. Serial splitting        pieces are ordered, never share a word, and cover every member
//   5. Threaded splitting      every member visited exactly once
//   6. Shapes                  clustered, first-and-last, single member, single word
#include "support/set_test_support.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <random>
#include <vector>

using namespace mmj::containers;
using namespace set_test;

namespace {

// Each check below takes a set and compares one traversal with the set's iteration order.

void check_for_each_block(const index_set& s) {
    const List ref = members(s);
    List seen;
    s.for_each_block([&](index_set::block_t b) {
        EXPECT_GE(b.size(), 1u);
        EXPECT_LE(b.size(), 64u);
        EXPECT_EQ(b.front() / 64, b.back() / 64);   // a block is one word
        std::size_t n = 0;
        std::uint32_t last = 0;
        for (std::uint32_t v : b) { seen.push_back(v); ++n; last = v; }
        EXPECT_EQ(n, b.size());
        EXPECT_EQ(*b.begin(), b.front());
        EXPECT_EQ(last, b.back());
        List viaForEach;
        b.for_each([&](std::uint32_t v) { viaForEach.push_back(v); });
        EXPECT_TRUE(std::equal(viaForEach.begin(), viaForEach.end(), seen.end() - std::ptrdiff_t(n)));
    });
    EXPECT_EQ(seen, ref);
}

void check_blocks_loop(const index_set& s) {
    List seen;
    std::size_t loopBlocks = 0, callbackBlocks = 0;
    for (index_set::block_t b : s.blocks()) {
        ++loopBlocks;
        EXPECT_GE(b.size(), 1u);
        for (auto v : b) seen.push_back(v);
    }
    s.for_each_block([&](index_set::block_t) { ++callbackBlocks; });
    EXPECT_EQ(seen, members(s));
    EXPECT_EQ(loopBlocks, callbackBlocks);
}

template <class Split>
void check_serial_split(const index_set& s, std::size_t grain) {
    const List ref = members(s);
    std::size_t words = 0;
    s.for_each_block([&](index_set::block_t) { ++words; });
    std::vector<List> pieces;
    int splits = 0;
    auto body = [&](const index_set::block_range_t& r) {
        if (r.empty()) return;
        List viaForEach;
        r.for_each([&](std::uint32_t v) { viaForEach.push_back(v); });
        List viaBlocks;
        r.for_each_block([&](index_set::block_t b) { for (auto v : b) viaBlocks.push_back(v); });
        List viaLoop;
        for (index_set::block_t b : r) for (auto v : b) viaLoop.push_back(v);
        EXPECT_FALSE(viaForEach.empty());   // a non-empty piece has members
        EXPECT_EQ(viaForEach, viaBlocks);
        EXPECT_EQ(viaForEach, viaLoop);
        pieces.push_back(viaForEach);
    };
    auto r = s.blocks(grain);
    EXPECT_EQ(r.empty(), s.empty());
    run_serial<Split>(r, body, splits);
    List all;
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        if (i) { EXPECT_LT(pieces[i - 1].back() / 64, pieces[i].front() / 64); }   // ordered, no shared word
        all.insert(all.end(), pieces[i].begin(), pieces[i].end());
    }
    EXPECT_EQ(all, ref);
    EXPECT_LE(splits, 64 * 2 + int(2 * words));   // loose bound on wasted splits
}

void check_threaded_split(const index_set& s, std::size_t grain) {
    std::vector<std::atomic<int>> hits(s.capacity());
    auto body = [&](const index_set::block_range_t& r) {
        r.for_each([&](std::uint32_t v) { hits[v].fetch_add(1, std::memory_order_relaxed); });
    };
    run_threads(s.blocks(grain), body);
    for (std::size_t i = 0; i < s.capacity(); ++i) ASSERT_EQ(hits[i].load(), s.contains(i) ? 1 : 0) << "index " << i;
}

void check_all(const index_set& s, std::size_t grain) {
    { SCOPED_TRACE("for_each_block"); check_for_each_block(s); }
    { SCOPED_TRACE("loop over blocks()"); check_blocks_loop(s); }
    { SCOPED_TRACE("serial split"); check_serial_split<split>(s, grain); }
    { SCOPED_TRACE("serial proportional split"); check_serial_split<proportional_split>(s, grain); }
    { SCOPED_TRACE("threaded split"); check_threaded_split(s, grain); }
}

}  // namespace

// =============================================================================================
// 1. block_t
// =============================================================================================

TEST(Block, MembersAtWordEdgesGroupIntoOneBlockPerWord) {
    index_set s(200);
    for (std::uint32_t i : {0u, 5u, 63u, 64u, 130u, 199u}) s.insert(i);
    std::vector<List> blocks;
    s.for_each_block([&](index_set::block_t b) { blocks.emplace_back(b.begin(), b.end()); });
    EXPECT_EQ(blocks, (std::vector<List>{{0, 5, 63}, {64}, {130}, {199}}));
}

TEST(Block, SizeFrontAndBack) {
    index_set s(128);
    for (std::uint32_t i : {65u, 70u, 127u}) s.insert(i);
    int n = 0;
    s.for_each_block([&](index_set::block_t b) {
        ++n;
        EXPECT_EQ(b.size(), 3u);
        EXPECT_EQ(b.front(), 65u);
        EXPECT_EQ(b.back(), 127u);
    });
    EXPECT_EQ(n, 1);
}

TEST(Block, IsACopyUnaffectedByLaterChanges) {
    index_set s(64);
    s.insert(1);
    s.insert(2);
    std::vector<index_set::block_t> kept;
    s.for_each_block([&](index_set::block_t b) { kept.push_back(b); });
    s.erase(1);
    s.insert(3);
    ASSERT_EQ(kept.size(), 1u);
    EXPECT_EQ(List(kept[0].begin(), kept[0].end()), (List{1, 2}));
}

// =============================================================================================
// 2-5. for_each_block(), the blocks() loop and splitting, on random sets
// =============================================================================================
// Random sets at each capacity, at several densities and grains.

class Blocks : public ::testing::TestWithParam<std::size_t> {};

TEST_P(Blocks, ForEachBlockGroupsMembersByWord) {
    std::mt19937_64 rng(42 + GetParam());
    for (double d : {0.0, 1e-4, 0.01, 0.3, 1.0}) {
        SCOPED_TRACE(::testing::Message() << "density " << d);
        check_for_each_block(random_set_with_density(rng, GetParam(), d));
    }
}

TEST_P(Blocks, LoopOverBlocksMatchesForEachBlock) {
    std::mt19937_64 rng(43 + GetParam());
    for (double d : {0.0, 1e-4, 0.01, 0.3, 1.0}) {
        SCOPED_TRACE(::testing::Message() << "density " << d);
        check_blocks_loop(random_set_with_density(rng, GetParam(), d));
    }
}

TEST_P(Blocks, SerialSplittingCoversEveryMemberInOrder) {
    std::mt19937_64 rng(44 + GetParam());
    for (double d : {0.0, 1e-4, 0.01, 0.3, 1.0}) for (std::size_t g : {1, 2, 16}) {
        SCOPED_TRACE(::testing::Message() << "density " << d << ", grain " << g);
        const index_set s = random_set_with_density(rng, GetParam(), d);
        check_serial_split<split>(s, g);
        check_serial_split<proportional_split>(s, g);
    }
}

TEST_P(Blocks, ThreadedSplittingVisitsEachMemberOnce) {
    std::mt19937_64 rng(45 + GetParam());
    for (double d : {0.0, 1e-4, 0.01, 0.3, 1.0}) for (std::size_t g : {1, 2, 16}) {
        SCOPED_TRACE(::testing::Message() << "density " << d << ", grain " << g);
        check_threaded_split(random_set_with_density(rng, GetParam(), d), g);
    }
}

INSTANTIATE_TEST_SUITE_P(Capacities, Blocks,
    ::testing::Values(std::size_t{0}, std::size_t{1}, std::size_t{63}, std::size_t{64}, std::size_t{65},
                      std::size_t{128}, std::size_t{4095}, std::size_t{4096}, std::size_t{4097},
                      std::size_t{262144}, std::size_t{262145}, std::size_t{1} << 20));

// =============================================================================================
// 6. Shapes
// =============================================================================================

TEST(BlockShapes, ClusteredAtBottom) {
    index_set s(1 << 22);
    for (int i = 0; i < 500; ++i) s.insert(std::size_t(i) * 3);
    check_all(s, 1);
}
TEST(BlockShapes, ClusteredAtTop) {
    index_set s(1 << 22);
    for (int i = 0; i < 500; ++i) s.insert((std::size_t{1} << 22) - 1 - std::size_t(i) * 5);
    check_all(s, 1);
}
TEST(BlockShapes, FirstAndLast) {
    index_set s(1 << 22);
    s.insert(0);
    s.insert((1 << 22) - 1);
    check_all(s, 1);
}
TEST(BlockShapes, SingleMember) {
    index_set s(1 << 22);
    s.insert(123456);
    check_all(s, 1);
}
TEST(BlockShapes, SingleWordSetWithNoSummary) {
    index_set s(64);
    s.insert(0);
    s.insert(63);
    check_all(s, 1);
}
