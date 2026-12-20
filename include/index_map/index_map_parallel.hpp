// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// index_map_parallel.hpp
//
// parallel_for_each(map, f[, grainWords]): calls f(key, value) for every entry of an index_map
// (either layout) on many threads, through tbb::parallel_for. Also provides the index_set version
// (see index_set/index_set_parallel.hpp for the rules both share). Kept apart so that
// index_map.hpp does not depend on TBB.
//
//   parallel_for_each(weight, [&](VertexIndex v, double& w) { w = compute(v); });
//
// Tasks own disjoint keys, so f may modify the values it is given, but must not insert or erase.
// Complexity: O(E) work in total, plus O(1) per split.
/// @file
/// @brief parallel_for_each() for index_map, on oneTBB. Link mmj::index_map_tbb.
#pragma once
#include "../index_set/index_set_parallel.hpp"
#include "index_map.hpp"

namespace mmj::containers {

/// @brief Calls `f(key, value)` for every entry of an index_map (either layout) on many threads, through `tbb::parallel_for` over `map.keys().blocks()`.
///
/// @code
/// parallel_for_each(weight, [&](std::uint32_t v, double& w) { w = compute(v); });
/// @endcode
/// Tasks own disjoint keys, so `f` may modify the values it is given. Other rules as for the
/// index_set version. O(entries) work in total, plus O(1) per split.
/// @tparam Map An index_map, const or not.
/// @tparam F A callable taking a key and a reference to the value.
/// @param map The map. It must not be modified, moved or destroyed until the call returns.
/// @param f The function to call, concurrently; it must be thread-safe and must not insert or erase.
/// @param grainWords Ranges of that many words (64 keys each) or fewer are not split.
template <class Map, class F>
    requires requires(Map& m) { m.keys().blocks(); }
void parallel_for_each(Map& map, F&& f, std::size_t grainWords = 16) {
    tbb::parallel_for(map.keys().blocks(grainWords),
                      [&](const index_set::block_range_t& r) { map.for_each(r, f); });
}

}  // namespace mmj::containers
