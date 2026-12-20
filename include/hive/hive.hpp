// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// hive.hpp — mmj::containers::hive<T, Allocator, Layout>: C++26 std::hive with
// constant-time get_iterator(). Part of Scalable Containers.
//
// hive is a container for objects that must stay where they are: inserting or
// erasing never moves other elements, so pointers, references and iterators to
// them stay valid, and erased slots are reused by later inserts. It implements
// C++26 std::hive and strengthens it: get_iterator() turns a pointer back into
// an iterator in constant time at any size, so plain pointers can serve as
// handles. Use it for large pools of objects that are created and destroyed
// often and referred to from elsewhere, such as particles, mesh elements or
// entities. hive<T> and hive<T, Allocator> are drop-in replacements for
// std::hive<T> and std::hive<T, Allocator>, using the bitmap layout, the best
// all-round choice. An optional third template argument picks the skipfield
// layout instead, the fastest to traverse with plain loops over full hives.
//
// In detail: C++26 makes insertion, erasure and iteration constant time, but
// allows get_iterator(p), which turns a pointer to an element into its
// iterator, time linear in the number of active blocks, and implementations
// may search their blocks one by one.
//
// This hive strengthens that requirement: get_iterator() is constant time,
// one memory read however large the hive (assuming a flat address space). At
// 10M elements a lookup takes 35-47 ns, against about 80 ns for hive_simple,
// which searches an address-ordered index in O(log B), and 291 us for plf::hive,
// which search.
//
// So client code can store plain element pointers (8 bytes) instead of larger
// iterators (16 or 24 bytes), and cheaply recover an iterator whenever it
// needs one, for example to erase the element. Handles held by other objects,
// back-references from other data structures and entries in lookup tables can
// all be ordinary pointers.
//
// The other operations keep the standard's guarantees: advance(), distance()
// and splice() still walk the blocks they cross, and clear(), copy and
// destruction visit every element. Small hives take more memory than a hive
// without the constant-time lookup.
//
// Choosing the layout
//
//   hive<T, Allocator, Layout = hive_layout::bitmap>
//
//   hive_layout::bitmap (the default)
//                       a live bitmap and a free bitmap per block. The best
//                       all-rounder: least memory for large hives (about 6%
//                       over the elements at 1M 8-byte elements), fastest
//                       refilling of erased slots, scattered iteration as fast
//                       as any. Blocks hold up to 4,096 slots. Iterators are
//                       24 bytes.
//
//   hive_layout::skipfield
//                       a jump-counting skipfield and a free list of runs. The
//                       fastest dense plain-loop iteration, about 2x the
//                       bitmap, and 16-byte iterators. Costs more to refill
//                       erased slots (about 4x) and more memory (about 28% at
//                       1M 8-byte elements).
//
//   bitmap is the default because in the large workloads (mesh refinement,
//   particles, mixed churn) it is as fast as skipfield or faster, and uses less
//   memory. Choose skipfield on purpose, as hive<T, std::allocator<T>,
//   hive_layout::skipfield>, for code dominated by plain-loop traversal of full
//   or nearly full hives; through for_each() the two traverse at about the same
//   speed. The layout comes after the allocator so that hive<T, Allocator>
//   means what std::hive<T, Allocator> does. Both layouts have the same
//   interface, so switching is one template argument.
//   The implementations are detail::hive_bitmap and detail::hive_skipfield
//   (hive_bitmap.hpp and hive_skipfield.hpp, each with a folder); compiler
//   messages name them.
//
//   hive is an alias, so it does not support class template
//   argument deduction: write the element type.
//
// Allocators
//
//   hive<T, Allocator> takes any standard allocator, stateful ones
//   included. pmr::hive<T> (or pmr::hive<T, Layout>) uses std::pmr::polymorphic_allocator, as
//   std::pmr::hive is to std::hive.
//
//   Fancy-pointer allocators work too, such as boost::interprocess
//   allocators, whose offset pointers let a hive live in shared memory or a
//   memory-mapped file and be used from processes that map it at different
//   addresses (EXTENSION). The links the hive keeps in memory then use the
//   allocator's pointer type or self-relative offsets, so the whole hive can
//   also be written to a file and read back elsewhere as one block of bytes.
//   Three rules:
//     * the memory may only move by a multiple of
//       hive_relocation_granularity<Allocator> (4096 by default, which page-
//       aligned mappings always are), and the marker spacing is capped at it;
//       elements larger than half of it are rejected at compile time;
//     * iterators hold ordinary addresses, so they belong to one process:
//       keep element pointers (the allocator's pointer type) and turn them
//       into iterators with get_iterator(), in constant time;
//     * pointers that carry more than an address (capability hardware such
//       as CHERI, segment-plus-offset pointers) are not supported, because
//       the lookup treats addresses as integers.
//
// How the lookup works (an implementation detail): every M bytes of block
// memory (a power of two) holds a marker that leads from any element's
// address to its block. Each marker costs a dead slot. See marker_spacing()
// and hive_marker_spacing<T> for tuning M.
//
// hive_simple.hpp holds hive_simple, the simple reference implementation and
// the baseline for tests and benchmarks.
//
/// @file
/// @brief hive: C++26 std::hive with constant-time get_iterator(), in two layouts. The header to include for hives.
#ifndef MMJ_HIVE_HPP
#define MMJ_HIVE_HPP

#include <memory>
#include <memory_resource>
#include <type_traits>

#include "hive_bitmap.hpp"
#include "hive_common.hpp"
#include "hive_skipfield.hpp"

/// @brief Scalable Containers: hives, index sets and index maps.
namespace mmj::containers {

/// @brief The hive implementations and other internals. hive_bitmap, hive_skipfield, index_map_dense and index_map_packed are documented, since compiler messages and the aliases name them; use them through hive and index_map.
namespace detail {}

/// @brief C++26 std::hive with constant-time get_iterator(): a container for objects that must stay where they are.
///
/// Inserting or erasing never moves other elements, so pointers, references and iterators to
/// them stay valid, and erased slots are reused by later inserts. It strengthens C++26:
/// get_iterator() turns a pointer back into an iterator in constant time at any size (35 to
/// 47 ns at 10M elements, against about 1.5 µs for hive_simple), so plain element pointers can
/// serve as handles. Use it for large pools of objects that are created and destroyed often and
/// referred to from elsewhere, such as particles, mesh elements or entities.
///
/// `hive<T>` and `hive<T, Allocator>` are drop-in replacements for `std::hive<T>` and
/// `std::hive<T, Allocator>`, using the bitmap layout (hive_bitmap), the best all-round
/// choice. The third argument, an extension, picks the skipfield layout (hive_skipfield)
/// instead, the fastest to traverse with plain loops over full hives:
/// @code
/// #include "hive/hive.hpp"
/// using namespace mmj::containers;
///
/// hive<particle> ps;
/// particle* p = &*ps.emplace(1.0, 2.0);   // a plain pointer as a handle
/// ps.erase(ps.get_iterator(p));           // back to an iterator, O(1)
///
/// hive<int, std::allocator<int>, hive_layout::skipfield> dense;
/// @endcode
/// Both layouts have the same interface, documented on each class. hive is an alias, so it does
/// not support class template argument deduction: write the element type. Any standard
/// allocator works, stateful and fancy-pointer ones included (see hive_relocation_granularity).
///
/// [Benchmark results for hive](results.html#hive)
/// @tparam T The element type.
/// @tparam Allocator A standard allocator for `T`.
/// @tparam Layout hive_layout::bitmap (the default) or hive_layout::skipfield.
/// @see hive_bitmap, hive_skipfield, hive_simple, hive_checked
template <class T, class Allocator = std::allocator<T>, hive_layout Layout = hive_layout::bitmap>
using hive = std::conditional_t<Layout == hive_layout::bitmap,
                                detail::hive_bitmap<T, Allocator>,
                                detail::hive_skipfield<T, Allocator>>;

/// @brief Aliases using `std::pmr::polymorphic_allocator`, as namespace std::pmr.
namespace pmr {
/// @brief hive with a polymorphic allocator, so the memory resource is chosen at run time, as std::pmr::hive.
/// @tparam T The element type.
/// @tparam Layout hive_layout::bitmap (the default) or hive_layout::skipfield.
template <class T, hive_layout Layout = hive_layout::bitmap>
using hive = mmj::containers::hive<T, std::pmr::polymorphic_allocator<T>, Layout>;
}  // namespace pmr

}  // namespace mmj::containers

#endif  // MMJ_HIVE_HPP
