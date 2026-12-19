// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// hive_bitmap.hpp — detail::hive_bitmap, the implementation behind
// hive<T> (the default layout): C++26 std::hive with a bitmap per block and
// O(1) get_iterator() (namespace mmj::containers::detail).
//
// Use it through hive.hpp, which also explains how it compares with
// hive_skipfield; hive_simple.hpp is the simple reference. Same interface as
// both.
//
// Where the code is
//
//   hive_bitmap.hpp            this file
//   hive_bitmap/block.hpp      one block: slots, the live and free bitmaps
//                              with their summary words, dead slots and
//                              markers, layout planning
//   hive_bitmap/iterator.hpp   the cached-word iterator: ++, --, advance(),
//                              distance(), ordering
//   hive_bitmap/container.hpp  block lists, insert and erase, splice(),
//                              sort(), allocation
//
// In brief
//
//   Each block has a live bitmap and a free bitmap, one bit per slot, each
//   with a 64-bit summary word, so finding the next element or a free slot is
//   at most two bit scans; blocks hold up to 4,096 slots. A marker every M
//   bytes holds the block's header pointer, so get_iterator(p) is one memory
//   read. The iterator caches the bitmap word it is stepping through and
//   checks it against the real one each step. The details are in each file's
//   own notes.
//
#ifndef MMJ_HIVE_BITMAP_HPP
#define MMJ_HIVE_BITMAP_HPP

#include "hive_bitmap/container.hpp"

#endif  // MMJ_HIVE_BITMAP_HPP
