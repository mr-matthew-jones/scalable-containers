// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
#include <mmj/containers/index_map/parallel.hpp>  // also the index_set version
#include <atomic>
#include <cstdio>
using namespace mmj::containers;

int main() {
    index_set pending(1'000'000), done(1'000'000);
    for (std::uint32_t i = 0; i < 1'000'000; i += 7)  pending.insert(i);
    for (std::uint32_t i = 0; i < 1'000'000; i += 14) done.insert(i);

    std::atomic<long> count{0};
    parallel_for_each(pending - done, [&](std::uint32_t) { ++count; });   // f runs on many threads

    index_map<std::uint32_t, double, index_map_layout::dense> weight(1'000'000);
    pending.for_each([&](std::uint32_t v) { weight[v] = 1.0; });
    parallel_for_each(weight, [](std::uint32_t v, double& w) { w = v * 0.5; });   // disjoint values

    std::printf("%ld left, weight[7] = %g\n", count.load(), weight.at(7));
}
