// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// hive/parallel.hpp
//
// parallel_for_each(h, f): calls f(element) for every element of a hive (any layout, or
// hive_simple) on many threads, through tbb::parallel_for_each over h.blocks(). Kept apart so
// that the hive headers do not depend on TBB. An extension beyond C++26 std::hive.
//
//   parallel_for_each(particles, [&](particle& p) { p.advance(dt); });
//
// * f is called concurrently from several threads, so it must be thread-safe. Each element is
//   visited exactly once, so f may modify the element it is given.
// * Precondition: f must not insert into or erase from h. Debug builds, without NDEBUG, check
//   after each call that h's size and block count are unchanged. The order of the calls is unspecified (each task sees one block in order).
// * The hive must not be modified, moved or destroyed until the call returns.
// * The work is split between blocks, never inside one. The block list is linked, so blocks are
//   handed out one at a time as TBB asks for them; this suits blocks of a few hundred elements
//   or more and a cost per element that is not tiny.
// Complexity: O(size() + number of blocks) work in total.
/// @file
/// @brief parallel_for_each() for hives, on oneTBB (extension). Link mmj::hive_tbb.
#pragma once
#include "detail/common.hpp"
#if !MMJ_HIVE_EXTENSIONS
#error "hive/parallel.hpp holds only an extension, parallel_for_each; it needs MMJ_HIVE_EXTENSIONS=1"
#endif
#include <oneapi/tbb/parallel_for_each.h>
#include <type_traits>
#include <cassert>
#include <utility>

namespace mmj::containers {

/// @brief Calls `f(x)` for every element of a hive on many threads, through `tbb::parallel_for_each` over `h.blocks()` (extension).
///
/// @code
/// parallel_for_each(particles, [&](particle& p) { p.advance(dt); });
/// @endcode
/// Each element is visited exactly once, so `f` may modify the element it is given. The work
/// is split between blocks, never inside one, and the blocks are handed out one at a time as
/// TBB asks for them; this suits blocks of a few hundred elements or more and a cost per
/// element that is not tiny. The order of the calls is unspecified. O(size() + number of
/// blocks) work in total. Debug builds, without NDEBUG, check after each call that the hive's
/// size and block count are unchanged.
/// @tparam H A hive or hive_simple, const or not.
/// @tparam F A callable taking a reference to the element.
/// @param h The hive. It must not be modified, moved or destroyed until the call returns.
/// @param f The function to call, concurrently from several threads, so it must be thread-safe.
/// @pre `f` must not insert into or erase from `h`.
template <class H, class F>
    requires is_hive_block_v<std::remove_cvref_t<decltype(*std::declval<H&>().blocks().begin())>>
void parallel_for_each(H& h, F&& f) {  // EXTENSION
    auto r = h.blocks();
#ifndef NDEBUG
    const std::size_t n0 = h.size(), b0 = r.size();
    tbb::parallel_for_each(r.begin(), r.end(), [&](auto b) {
        b.for_each([&](auto& x) {
            f(x);
            assert(h.size() == n0 && h.blocks().size() == b0 &&
                   "parallel_for_each(h, f): f must not insert into or erase from h");
        });
    });
#else
    tbb::parallel_for_each(r.begin(), r.end(), [&](auto b) { b.for_each(f); });
#endif
}

}  // namespace mmj::containers
