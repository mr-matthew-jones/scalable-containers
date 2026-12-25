// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
#include <mmj/containers/index_map.hpp>
#include <cstdio>
using mmj::containers::index_map;
using mmj::containers::index_map_layout;

int main() {
    index_map<std::uint32_t, double, index_map_layout::dense> weight(10);   // keys in [0, 10)
    weight[3] += 1.5;                            // inserts 0.0, then adds
    weight.try_emplace(7, 2.0);
    weight.try_emplace(3, 9.0);                  // 3 is present: no effect
    weight.insert_or_assign(5, 0.25);

    for (auto [k, w] : weight)                   // ascending keys; w is a double&
        std::printf("%u:%g ", k, w);

    if (auto it = weight.find(7); it != weight.end())
        it->second *= 10;
    std::printf("\nat(7) = %g, size = %zu\n", weight.at(7), weight.size());

    auto n = weight.erase_if([](std::uint32_t, double w) { return w < 1.0; });
    std::printf("erased %zu, keys from %u to %u\n", n, *weight.keys().min(), *weight.keys().max());
}
