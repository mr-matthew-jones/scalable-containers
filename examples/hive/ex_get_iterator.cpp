// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
#include "hive/hive.hpp"
#include <cstdio>
#include <vector>
using namespace mmj::containers;

struct Particle { double x, v; };

int main() {
    hive<Particle, hive_layout::bitmap> particles;
    std::vector<Particle*> handles;        // 8-byte handles instead of 24-byte iterators
    for (int i = 0; i < 1'000'000; ++i)
        handles.push_back(&*particles.insert({double(i), 1.0}));

    // Erase every third particle through its handle: get_iterator() is one memory read.
    for (std::size_t k = 0; k < handles.size(); k += 3)
        particles.erase(particles.get_iterator(handles[k]));

    // The other handles still point at their particles.
    std::printf("%zu left, handle 1 -> x = %g\n", particles.size(), handles[1]->x);
}
