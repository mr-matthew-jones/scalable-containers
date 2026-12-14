// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
#include "index_map/index_map.hpp"
#include <cstdio>
using namespace mmj::containers;
// Short names for the two layouts with 32-bit keys.
template <class V> using dense_map  = mmj::containers::index_map<std::uint32_t, V, mmj::containers::index_map_layout::dense>;
template <class V> using packed_map = mmj::containers::index_map<std::uint32_t, V, mmj::containers::index_map_layout::packed>;
int fails = 0;
#define CHECK(c) do { if (!(c)) { ++fails; std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)
void probe(index_set& s) {   // every query and modification on a moved-from set
    CHECK(s.capacity() == 0 && s.empty() && s.size() == 0 && !s.min() && !s.max());
    CHECK(!s.contains(0) && !s.contains(12345) && s.count(7) == 0 && s.erase(3) == 0 && s.erase(1u << 31) == 0);
    CHECK(s.begin() == s.end() && s.lower_bound(5) == s.end() && s.validate());
    int n = 0; s.for_each([&](uint32_t) { ++n; }); s.for_each_block([&](index_set::block_t) { ++n; });
    CHECK(n == 0 && s.blocks().empty() && (s & s).empty() && (s | s).to_set().capacity() == 0);
    s.clear(); s.shrink_to_fit(); CHECK(s.extract().empty() && s.erase_if([](uint32_t) { return true; }) == 0);
    index_set c = s.clone(); CHECK(c.capacity() == 0 && c.empty());
    index_set d = s.clone(200); CHECK(d.capacity() == 200);
    s.reserve(1000); s.insert(999); s.insert(5); CHECK(s.size() == 2 && *s.min() == 5 && *s.max() == 999 && s.validate());
}
int main() {
    for (size_t cap : {0ul, 10ul, 64ul, 65ul, 100000ul}) {
        index_set a(cap); if (cap) a.insert(cap - 1);
        index_set b(std::move(a)); probe(a);
        index_set c(cap); c = std::move(b); probe(b);
        index_set& alias = c; c = std::move(alias); CHECK(c.capacity() == cap);   // self-move keeps the set
        CHECK(c.erase(cap + 70) == 0 && c.erase(cap * 3 + 1000) == 0);   // out of range erase is total
    }
    dense_map<std::string> m(100); m.try_emplace(7, "x");
    dense_map<std::string> m2(std::move(m));
    CHECK(m.empty() && m.capacity() == 0 && m.begin() == m.end() && !m.contains(7));
    m.reserve(50); m.try_emplace(3, "y"); CHECK(m.at(3) == "y" && m2.at(7) == "x");
    std::printf("moved-from: %s\n", fails ? "FAILED" : "all passed");
    return fails;
}
