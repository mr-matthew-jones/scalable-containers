// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
//
// fancy_pointer_too_large.cpp — must NOT compile. With a fancy-pointer
// allocator the marker spacing is capped at the relocation granularity (4096
// by default), and an element needs 2 * sizeof(T) <= the spacing, so a
// 4096-byte element is rejected with a static_assert that names
// hive_relocation_granularity. Built by the tests only to check that it fails;
// FANCY_TOO_LARGE_LAYOUT picks the hive (0 bitmap, 1 skipfield).
#include <array>

#include <mmj/containers/hive.hpp>
#include "support/offset_arena.hpp"

using big = std::array<char, 4096>;
using A = mmj_test::arena_allocator<big>;
#if FANCY_TOO_LARGE_LAYOUT == 1
using H = mmj::containers::detail::hive_skipfield<big, A>;
#else
using H = mmj::containers::detail::hive_bitmap<big, A>;
#endif

int main() {
    return int(H::marker_spacing());
}
