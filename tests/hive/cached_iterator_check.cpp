// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Cached-word iterator check for hive_bitmap: iterators held while
// nearby elements are inserted and erased must step exactly like fresh ones.
#include <mmj/containers/hive/detail/bitmap/container.hpp>
#include <gtest/gtest.h>
#include <random>
#include <vector>
TEST(CachedIterator, StepsLikeAFreshOne) {
    std::mt19937 rng(7);
    long checks = 0;
    for (int round = 0; round < 3000; ++round) {
        mmj::containers::detail::hive_bitmap<long> h(mmj::containers::hive_limits(8, 64 + rng() % 300));
        const int n = 50 + rng() % 600;
        for (int i = 0; i < n; ++i) h.insert(i);
        for (auto it = h.begin(); it != h.end();) it = rng() % 3 == 0 ? h.erase(it) : std::next(it);
        if (h.size() < 4) continue;
        // Hold several iterators, taken now (their caches are fresh).
        std::vector<mmj::containers::detail::hive_bitmap<long>::iterator> held;
        for (int k = 0; k < 8; ++k) { auto it = h.begin(); std::advance(it, rng() % (h.size() - 1)); held.push_back(it); }
        // Change the hive near them: erase elements that are not held, insert new ones (refilling holes).
        for (int k = 0; k < 20; ++k) {
            auto it = h.begin(); std::advance(it, rng() % h.size());
            bool is_held = false; for (auto& x : held) is_held |= (x == it);
            if (!is_held && rng() % 2) h.erase(it); else h.insert(-1 - k);
        }
        // Every held iterator must now step exactly like a fresh one at the same element.
        for (auto it : held) {
            auto fresh = h.get_iterator(&*it);
            for (int steps = 0; steps < 70 && fresh != h.end(); ++steps) {
                ASSERT_TRUE(it == fresh) << "round " << round << ", step " << steps;
                ++it; ++fresh; ++checks;
            }
            ASSERT_TRUE(it == fresh) << "round " << round;
        }
        // And a full walk from a held copy of begin() taken before more changes.
        auto b = h.begin();
        for (int k = 0; k < 10; ++k) { auto it = h.begin(); std::advance(it, rng() % h.size()); if (it != b) h.erase(it); h.insert(1000 + k); }
        std::size_t count = 0;
        for (auto it = b; it != h.end(); ++it) ++count;
        std::size_t want = 0;
        for (auto it = h.get_iterator(&*b); it != h.end(); ++it) ++want;
        ASSERT_EQ(count, want) << "round " << round;
    }
    RecordProperty("steps_compared", std::to_string(checks));
}
