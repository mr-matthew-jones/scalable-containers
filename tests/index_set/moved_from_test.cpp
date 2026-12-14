// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
#include "index_map/index_map.hpp"
#include <gtest/gtest.h>
#include <string>
using namespace mmj::containers;
// Short names for the two layouts with 32-bit keys.
template <class V> using dense_map  = mmj::containers::index_map<std::uint32_t, V, mmj::containers::index_map_layout::dense>;
template <class V> using packed_map = mmj::containers::index_map<std::uint32_t, V, mmj::containers::index_map_layout::packed>;
void probe(index_set& s) {   // every query and modification on a moved-from set
    EXPECT_TRUE(s.capacity() == 0 && s.empty() && s.size() == 0 && !s.min() && !s.max());
    EXPECT_TRUE(!s.contains(0) && !s.contains(12345) && s.count(7) == 0 && s.erase(3) == 0 && s.erase(1u << 31) == 0);
    EXPECT_TRUE(s.begin() == s.end() && s.lower_bound(5) == s.end() && s.validate());
    int n = 0; s.for_each([&](uint32_t) { ++n; }); s.for_each_block([&](index_set::block_t) { ++n; });
    EXPECT_TRUE(n == 0 && s.blocks().empty() && (s & s).empty() && (s | s).to_set().capacity() == 0);
    s.clear(); s.shrink_to_fit(); EXPECT_TRUE(s.extract().empty() && s.erase_if([](uint32_t) { return true; }) == 0);
    index_set c = s.clone(); EXPECT_TRUE(c.capacity() == 0 && c.empty());
    index_set d = s.clone(200); EXPECT_EQ(d.capacity(), 200u);
    s.reserve(1000); s.insert(999); s.insert(5); EXPECT_TRUE(s.size() == 2 && *s.min() == 5 && *s.max() == 999 && s.validate());
}
class MovedFromSet : public ::testing::TestWithParam<size_t> {};

TEST_P(MovedFromSet, IsEmptyAndUsable) {
    const size_t cap = GetParam();
    {
        index_set a(cap); if (cap) a.insert(uint32_t(cap - 1));
        index_set b(std::move(a));
        { SCOPED_TRACE("move-constructed from"); probe(a); }
        index_set c(cap); c = std::move(b);
        { SCOPED_TRACE("move-assigned from"); probe(b); }
        index_set& alias = c; c = std::move(alias); EXPECT_EQ(c.capacity(), cap);   // self-move keeps the set
        EXPECT_TRUE(c.erase(cap + 70) == 0 && c.erase(cap * 3 + 1000) == 0);   // out of range erase is total
    }
}
INSTANTIATE_TEST_SUITE_P(Capacities, MovedFromSet,
    ::testing::Values(size_t{0}, size_t{10}, size_t{64}, size_t{65}, size_t{100000}));

TEST(MovedFromMap, IsEmptyAndUsable) {
    dense_map<std::string> m(100); m.try_emplace(7, "x");
    dense_map<std::string> m2(std::move(m));
    EXPECT_TRUE(m.empty() && m.capacity() == 0 && m.begin() == m.end() && !m.contains(7));
    m.reserve(50); m.try_emplace(3, "y"); EXPECT_TRUE(m.at(3) == "y" && m2.at(7) == "x");
}
