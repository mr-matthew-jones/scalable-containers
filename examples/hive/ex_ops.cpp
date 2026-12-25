// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
#include <mmj/containers/hive.hpp>
#include <cstdio>
using namespace mmj::containers;

int main() {
    hive<int, std::allocator<int>, hive_layout::skipfield> a{5, 3, 3, 1}, b{4, 2, 2};
    a.splice(b);                          // moves b's blocks into a, no element is copied
    a.sort();                             // ascending iteration order
    std::size_t removed = a.unique();     // drops consecutive duplicates
    std::printf("removed %zu, b empty %d:", removed, b.empty());
    for (int v : a)
        std::printf(" %d", v);
    std::printf("\n");

    auto it = a.begin();
    advance(it, 3);                       // unqualified: found by ADL, skips whole blocks
    std::printf("4th element %d, distance to end %td\n", *it, distance(it, a.end()));
}
