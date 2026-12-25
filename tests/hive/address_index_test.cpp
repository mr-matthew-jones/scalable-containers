// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// detail::address_index (hive/detail/address_index.hpp), the block index behind hive_simple's
// O(log B) get_iterator(): random insertions, erasures and merges checked against std::set,
// with the scapegoat height bound checked after every step.
#include <mmj/containers/hive/detail/address_index.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <cstddef>
#include <iterator>
#include <random>
#include <set>
#include <vector>

namespace {

struct node {
    node* index_left = nullptr;
    node* index_right = nullptr;
    bool moves = false;
};
struct key {
    const std::byte* operator()(const node* n) const noexcept { return reinterpret_cast<const std::byte*>(n); }
};
using addr_index = mmj::containers::detail::address_index<node, node*, key>;

const std::byte* addr(const node* n) { return reinterpret_cast<const std::byte*>(n); }

// floor(p) for p at, just past and just before each node, against the reference set.
void expect_matches(const addr_index& ix, const std::set<node*, std::less<node*>>& ref) {
    ASSERT_EQ(ix.size(), ref.size());
    const double n = double(ref.size());
    if (n > 1) {
        EXPECT_LE(double(ix.height()), std::floor(std::log(1.5 * n) / std::log(1.5)) + 1);  // max_n <= 1.5 n
    }
    for (node* x : ref) {
        EXPECT_EQ(ix.floor(addr(x)), x);
        EXPECT_EQ(ix.floor(addr(x) + 1), x);
        auto it = ref.find(x);
        node* before = it == ref.begin() ? nullptr : *std::prev(it);
        EXPECT_EQ(ix.floor(addr(x) - 1), before);
    }
}

}  // namespace

TEST(AddressIndex, EmptyFindsNothing) {
    addr_index ix;
    node a;
    EXPECT_EQ(ix.floor(addr(&a)), nullptr);
    EXPECT_EQ(ix.size(), 0u);
}

TEST(AddressIndex, RandomInsertEraseMatchesASet) {
    std::vector<node> pool(600);
    std::mt19937 rng(7);
    addr_index ix;
    std::set<node*, std::less<node*>> ref;
    for (int step = 0; step < 4000; ++step) {
        node* x = &pool[rng() % pool.size()];
        if (ref.count(x)) {
            ix.erase(x);
            ref.erase(x);
        } else {
            ix.insert(x);
            ref.insert(x);
        }
        if (step % 97 == 0) expect_matches(ix, ref);
    }
    expect_matches(ix, ref);
}

// Ascending insertion is the worst case for an unbalanced tree.
TEST(AddressIndex, AscendingInsertionStaysShallow) {
    std::vector<node> pool(5000);
    addr_index ix;
    std::set<node*, std::less<node*>> ref;
    for (node& x : pool) {
        ix.insert(&x);
        ref.insert(&x);
    }
    expect_matches(ix, ref);
    for (std::size_t i = 0; i < pool.size(); i += 2) {
        ix.erase(&pool[i]);
        ref.erase(&pool[i]);
    }
    expect_matches(ix, ref);
}

TEST(AddressIndex, TakeFromMovesOnlyTheChosenNodes) {
    std::vector<node> pool(400);
    std::mt19937 rng(11);
    addr_index a, b;
    std::set<node*, std::less<node*>> ra, rb;
    for (node& x : pool) {
        if (rng() % 2) {
            a.insert(&x);
            ra.insert(&x);
        } else {
            x.moves = rng() % 3 != 0;
            b.insert(&x);
            rb.insert(&x);
        }
    }
    a.take_from(b, [](const node* x) { return x->moves; });
    for (auto it = rb.begin(); it != rb.end();) {
        if ((*it)->moves) {
            ra.insert(*it);
            it = rb.erase(it);
        } else {
            ++it;
        }
    }
    expect_matches(a, ra);
    expect_matches(b, rb);
}
