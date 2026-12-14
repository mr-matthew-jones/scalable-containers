// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// index_set_parallel.hpp
//
// parallel_for_each(set, f[, grainWords]): calls f(member) for every member of an index_set, or of a
// set expression such as a & b, on many threads, through tbb::parallel_for. Kept apart so that
// index_set.hpp does not depend on TBB. The index_map version is in index_map/index_map_parallel.hpp.
//
//   parallel_for_each(pending, [&](VertexIndex v) { process(v); });
//   parallel_for_each(pending - done, [&](VertexIndex v) { process(v); });
//
// * f is called concurrently from several threads, so it must be thread-safe. The order of the
//   calls is unspecified (each thread sees its own members in ascending order).
// * The set (or the expression's operands) must not be modified, moved or destroyed until the
//   call returns.
// * The work is split between blocks, never inside one (a task gets whole words), and
//   empty regions are skipped. TBB balances the load across regions of different density or cost.
// * grainWords: ranges of that many words (64 indices each) or fewer are not split. Lower it when
//   the work per member is large or uneven; raise it when f is very cheap.
// Complexity: O(E) work in total, plus O(1) per split.
#pragma once
#include "index_set.hpp"
#include <oneapi/tbb/parallel_for.h>

namespace mmj::containers {

// S is index_set or a set expression: anything with blocks().
template <class S, class F>
    requires requires(const S& s) { s.blocks(std::size_t{}); }
void parallel_for_each(const S& set, F&& f, std::size_t grainWords = 16) {
    tbb::parallel_for(set.blocks(grainWords), [&](const auto& r) { r.for_each(f); });
}

}  // namespace mmj::containers
