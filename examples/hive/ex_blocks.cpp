// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
#include "hive/hive.hpp"
#include <cstdio>

using namespace mmj::containers;

int main() {
    hive<int, hive_layout::bitmap> h(hive_limits(4, 4));  // small blocks, to show several
    for (int i = 0; i < 10; ++i) h.insert(i);
    erase_if(h, [](int x) { return x % 3 == 0; });

    for (auto b : h.blocks()) {  // each active block: its live elements, and how many
        std::printf("block of %zu:", b.size());
        for (int x : b) std::printf(" %d", x);
        std::printf("\n");
    }
}
