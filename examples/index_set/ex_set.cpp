// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
#include <mmj/containers/index_set.hpp>
#include <cstdio>
using mmj::containers::index_set;

int main() {
    index_set pending(100);                       // members are indices in [0, 100)
    for (std::uint32_t v : {42, 7, 99, 7, 13})
        pending.insert(v);                       // the second 7 is ignored
    pending.erase(13);

    for (std::uint32_t v : pending)              // ascending order
        std::printf("%u ", v);
    std::printf("\nmin %u, max %u, contains(42) %d\n",
                *pending.min(), *pending.max(), pending.contains(42));

    // Erase while iterating: iterators stay valid across erase.
    for (auto it = pending.begin(); it != pending.end(); )
        it = (*it % 2 == 1) ? pending.erase(it) : std::next(it);

    auto work = pending.extract();               // removes and returns every member
    std::printf("extracted %zu (first %u), empty now: %d\n",
                work.size(), work[0], pending.empty());
}
