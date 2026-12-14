// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
#include "hive/hive.hpp"
#include <cstdio>
using namespace mmj::containers;

int main() {
    hive<int, hive_layout::bitmap> h(hive_limits(64, 1024));   // blocks of 64 to 1,024 slots
    h.reserve(5000);                               // allocate ahead, no elements yet
    std::printf("size %zu, capacity >= 5000: %d\n", h.size(), h.capacity() >= 5000);

    for (int i = 0; i < 5000; ++i)
        h.insert(i);
    erase_if(h, [](int v) { return v % 2 == 0; });   // leaves holes in every block
    h.shrink_to_fit();                             // repacks: dense again, less memory
    std::printf("size %zu, capacity < 5000: %d\n", h.size(), h.capacity() < 5000);

    h.reshape(hive_limits(16, 256));               // new limits; moves elements if needed
    auto l = h.block_capacity_limits();
    std::printf("limits now %zu..%zu\n", l.min, l.max);
}
