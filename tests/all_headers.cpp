// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Includes every container header in one translation unit and uses each type once, so that a
// name clash inside mmj::containers fails the build.
#include "index_set/index_set_parallel.hpp"
#include "index_map/index_map_parallel.hpp"
#include "hive/hive_simple.hpp"
#include "hive/hive.hpp"
#include "hive/hive_parallel.hpp"

#include <atomic>
#include <cstdio>

int main() {
    namespace mc = mmj::containers;

    mc::index_set set(100);
    set.insert(3);
    mc::index_map<std::uint32_t, int, mc::index_map_layout::dense> map(100);
    map[4] = 1;
    mc::index_map<std::uint32_t, int, mc::index_map_layout::packed> packed(100);
    packed[5] = 2;

    mc::hive_simple<int> reference{1, 2, 3};
    mc::hive<int, mc::hive_layout::bitmap> bitmap{1, 2, 3};
    mc::hive<int, mc::hive_layout::skipfield> skipfield(mc::hive_limits(8, 64));
    skipfield.insert(1);
    mc::pmr::hive<int, mc::hive_layout::bitmap> pmrHive;

    // Both parallel_for_each overload sets together: each picks its own container.
    int setSum = 0, mapSum = 0, hiveSum = 0;
    std::atomic<int> a{0}, b{0}, c{0};
    mc::parallel_for_each(set, [&](std::uint32_t v) { a += int(v); });
    mc::parallel_for_each(map, [&](std::uint32_t, int& v) { b += v; });
    mc::parallel_for_each(bitmap, [&](int& x) { c += x; });
    setSum = a; mapSum = b; hiveSum = c;

    const bool ok = setSum == 3 && mapSum == 1 && hiveSum == 6 && set.levels() == mc::index_set::levels(set.capacity()) && set.contains(3) && map.at(4) == 1 && packed.at(5) == 2 && reference.size() == 3 &&
                    bitmap.size() == 3 && skipfield.size() == 1 && pmrHive.empty();
    std::puts(ok ? "all headers: ok" : "all headers: FAILED");
    return ok ? 0 : 1;
}
