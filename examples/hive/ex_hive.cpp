// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
#include "hive/hive.hpp"
#include <cstdio>
using mmj::containers::hive;
using mmj::containers::hive_layout;

int main() {
    hive<int, hive_layout::bitmap> h{10, 20, 30, 40};
    int* p = &*h.begin();                  // a plain pointer to the first element

    for (int i = 0; i < 1000; ++i)         // grow the hive: elements never move
        h.insert(i);
    std::printf("still at the same address: %d\n", *p);

    h.erase(h.get_iterator(p));            // pointer back to iterator, O(1)
    erase_if(h, [](int v) { return v >= 10; });   // free erase_if, found by ADL

    long sum = 0;
    for (int v : h)                        // visits live elements only
        sum += v;
    std::printf("%zu elements, sum %ld\n", h.size(), sum);
}
