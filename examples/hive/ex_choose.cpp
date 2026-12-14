// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
#include "hive/hive_simple.hpp"
#include "hive/hive.hpp"
#include <cstdio>
#include <memory_resource>
using namespace mmj::containers;

int main() {
    hive<long, hive_layout::bitmap> a;               // bitmaps: steady speed, any size
    hive<long, hive_layout::skipfield> b;            // skipfield: fastest dense iteration
    hive<int, hive_layout::bitmap> c{1, 2, 3};       // initializer lists work as usual
    pmr::hive<long, hive_layout::bitmap> d(std::pmr::new_delete_resource());

    std::printf("bitmap:    largest block %zu slots, marker every %zu bytes\n",
                a.block_capacity_hard_limits().max, a.marker_spacing());
    std::printf("skipfield: largest block %zu slots, marker every %zu bytes\n",
                b.block_capacity_hard_limits().max, b.marker_spacing());
    std::printf("reference: largest block %zu slots\n",
                hive_simple<long>::block_capacity_hard_limits().max);
    std::printf("c holds %zu, d is empty: %d\n", c.size(), d.empty());
}
