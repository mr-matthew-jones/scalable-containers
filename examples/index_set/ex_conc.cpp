// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
#include <mmj/containers/index_set.hpp>
#include <cstdio>
#include <thread>
#include <vector>
using namespace mmj::containers;

int main() {
    index_set touched(1'000'000);
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t)                       // phase 1: concurrent inserts only
        threads.emplace_back([&touched, t] {
            for (std::uint32_t i = t; i < 1'000'000; i += 3)
                touched.insert<concurrent>(i);        // overlapping indices are fine
        });
    for (auto& th : threads) th.join();               // barrier between the phases
    std::printf("%zu members\n", touched.size());     // phase 2: ordinary calls
}
