// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
#include <mmj/containers/index_map.hpp>
#include <cstdio>
#include <string>
using mmj::containers::index_map;
using mmj::containers::index_map_layout;

struct Tag { std::string name; int region; };

int main() {
    index_map<std::uint32_t, Tag, index_map_layout::packed> tags(1'000'000);   // 4 MB slot table
    tags.try_emplace(500'000, "middle", 2);
    tags.try_emplace(12, "start", 1);
    tags.try_emplace(999'999, "end", 3);
    tags.erase(500'000);                         // the last value moves into the hole

    for (auto [k, t] : tags)                     // ascending keys
        std::printf("%u=%s ", k, t.name.c_str());

    int sum = 0;                                 // contiguous walk, packed order
    tags.for_each_unordered([&](std::uint32_t, const Tag& t) { sum += t.region; });
    std::printf("\nsize %zu (O(1)), region sum %d, packed %zu values\n",
                tags.size(), sum, tags.packed_values().size());
}
