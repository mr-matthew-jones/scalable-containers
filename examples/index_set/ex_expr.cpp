// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
#include <mmj/containers/index_set.hpp>
#include <cstdio>
using mmj::containers::index_set;

int main() {
    index_set even(1000), triple(1000);
    for (std::uint32_t i = 0; i < 1000; i += 2) even.insert(i);
    for (std::uint32_t i = 0; i < 1000; i += 3) triple.insert(i);

    std::size_t both = 0;
    (even & triple).for_each([&](std::uint32_t) { ++both; });   // nothing is allocated

    index_set onlyEven = (even - triple).to_set();               // materialise a result
    std::printf("%zu multiples of 6, %zu even non-multiples of 3\n", both, onlyEven.size());
    std::printf("intersect: %s\n", (even & triple).empty() ? "no" : "yes");

    even |= triple;                                             // in-place union
    std::printf("union has %zu members\n", even.size());
}
