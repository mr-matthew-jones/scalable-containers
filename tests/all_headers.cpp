// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Includes every container header in one translation unit and uses each type once, so that a
// name clash inside mmj::containers fails the build.
#include <mmj/containers/index_set/parallel.hpp>
#include <mmj/containers/index_map/parallel.hpp>
#include <mmj/containers/hive/simple.hpp>
#include <mmj/containers/hive.hpp>
#include <mmj/containers/hive/parallel.hpp>
#include <mmj/containers/hive/checked.hpp>

#include <gtest/gtest.h>

#include <atomic>

TEST(AllHeaders, EachTypeOnce) {
    namespace mc = mmj::containers;

    mc::index_set set(100);
    set.insert(3);
    mc::index_map<std::uint32_t, int, mc::index_map_layout::dense> map(100);
    map[4] = 1;
    mc::index_map<std::uint32_t, int, mc::index_map_layout::packed> packed(100);
    packed[5] = 2;

    mc::hive_simple<int> reference{1, 2, 3};
    mc::hive<int> bitmap{1, 2, 3};
    mc::hive<int, std::allocator<int>, mc::hive_layout::skipfield> skipfield(
        mc::hive_limits(8, 64));
    skipfield.insert(1);
    mc::pmr::hive<int, mc::hive_layout::bitmap> pmrHive;
    mc::hive_checked<mc::hive<int, std::allocator<int>, mc::hive_layout::skipfield>> checked{4, 5};

    // Both parallel_for_each overload sets together: each picks its own container.
    int setSum = 0, mapSum = 0, hiveSum = 0;
    std::atomic<int> a{0}, b{0}, c{0};
    mc::parallel_for_each(set, [&](std::uint32_t v) { a += int(v); });
    mc::parallel_for_each(map, [&](std::uint32_t, int& v) { b += v; });
    mc::parallel_for_each(bitmap, [&](int& x) { c += x; });
    setSum = a; mapSum = b; hiveSum = c;

    EXPECT_EQ(setSum, 3);
    EXPECT_EQ(mapSum, 1);
    EXPECT_EQ(hiveSum, 6);
    EXPECT_EQ(set.levels(), mc::index_set::levels(set.capacity()));
    EXPECT_TRUE(set.contains(3));
    EXPECT_EQ(map.at(4), 1);
    EXPECT_EQ(packed.at(5), 2);
    EXPECT_EQ(reference.size(), 3u);
    EXPECT_EQ(bitmap.size(), 3u);
    EXPECT_EQ(skipfield.size(), 1u);
    EXPECT_TRUE(pmrHive.empty());
    EXPECT_EQ(checked.size(), 2u);
}
