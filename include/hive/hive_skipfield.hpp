// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// hive_skipfield.hpp — detail::hive_skipfield, the implementation behind
// hive<T, Allocator, hive_layout::skipfield>: C++26 std::hive tuned for iteration
// and pointer lookup (namespace mmj::containers::detail). Use it through hive.hpp,
// which explains how it compares with hive_bitmap; hive_simple.hpp is the
// simple reference.
//
// What a hive is
//
//   An unordered container for objects that must stay where they are, such as
//   entities in a game or nodes owned by a pool:
//
//   * Stable addresses: inserting or erasing never moves other elements, so
//     pointers, references and iterators to them stay valid.
//   * O(1) insert and erase; erased slots are reused by later inserts.
//   * Iteration visits only live elements, skipping erased ones in O(1) per
//     step.
//
// Which one to use
//
//   hive_simple.hpp           The reference. Short and straightforward:
//                                each iterator is a block pointer and an index,
//                                block headers sit in their own allocations,
//                                and get_iterator(p) searches an address-ordered
//                                index of the blocks, O(log B). Read this one to learn how a hive works,
//                                or use it when simplicity, small hives or
//                                insert/erase speed matter most.
//
//   hive_skipfield.hpp  Tuned for the operations hives are usually
//                                chosen for: iterating, and finding and erasing
//                                objects through pointers the program holds.
//                                Same interface, more machinery.
//
// Measured against each other (GCC 13, -O2, one 2-vCPU machine, so treat
// gaps under ~15% as noise), hive_skipfield is:
//
//   faster   get_iterator(p): one memory load instead of a search over blocks
//            (12x at 10k elements, ~45x at 10M); dense iteration of small
//            elements (~2.5x); entity-update loops with churn (20-50%);
//            erasing through held pointers in large pools (~2.3x)
//   slower   single insert and erase (20-30%); iteration after ~25% or more
//            of the elements were erased at scattered positions and not
//            refilled (~25%); ordering iterators from different blocks with <
//            (30-45%); building many tiny hives (up to ~50%)
//   bigger   hives under ~1000 elements, which can take up to twice the memory;
//            large hives are within a few percent of the reference
//
// Both implement the full C++26 std::hive interface and pass the same tests.
//
// What hive_skipfield guarantees beyond the standard
//
//   * get_iterator(p) is O(1). The standard allows time linear in the number
//     of blocks. p must point to a live element of this hive; anything else
//     is undefined behaviour, as in the standard.
//   * Iterators are 16 bytes: a pointer to the element and a pointer to its
//     skip counter. * and == use only those two pointers. ++ and -- read only
//     the skip counters while they stay inside a block; the block header is
//     read only when stepping into the next or previous block, once per
//     block crossed.
//
// Practical advice
//
//   * To sort or deduplicate a collection of elements, sort their addresses
//     (std::less<T*>) rather than iterators: it is cheaper, and get_iterator
//     turns an address back into an iterator in O(1). The order is memory
//     order, not iteration order, and differs between runs.
//   * After a large scattered shrink, shrink_to_fit() restores dense, fast
//     iteration. Steady insert/erase churn keeps a hive dense on its own,
//     because inserts refill holes.
//   * Addresses are treated as integers, so a flat address space is assumed:
//     no capability hardware (CHERI). Fancy-pointer allocators that point
//     into memory which moves as a whole (offset pointers, shared memory)
//     work; see the Allocators section of hive.hpp.
//
// Extensions
//
//   * Specialise hive_marker_spacing<T> to trade memory for lookup locality;
//     marker_spacing() reports the value in effect.
//   * Call advance(), next(), prev() and distance() unqualified (found by ADL) to skip
//     whole blocks at once.
//
// Synopsis (namespace mmj::containers::detail; use it as
// hive<T, Allocator, hive_layout::skipfield>)
//
//   struct hive_limits { std::size_t min, max; };  // block capacity limits
//   template <class T> struct hive_marker_spacing;  // EXTENSION: marker spacing in
//                                                   // bytes (0 = automatic)
//
//   template <class T, class Allocator = std::allocator<T>>
//   class hive {
//   public:
//       // types: value_type, allocator_type, size_type, difference_type,
//       //        reference, const_reference, pointer, const_pointer,
//       //        iterator, const_iterator (bidirectional),
//       //        reverse_iterator, const_reverse_iterator
//
//       // construct, copy, move, destroy
//       hive();  explicit hive(const Allocator&);
//       explicit hive(hive_limits, const Allocator& = Allocator());
//       explicit hive(size_type n, [hive_limits,] const Allocator& = Allocator());
//       hive(size_type n, const T& value, [hive_limits,] const Allocator& = Allocator());
//       hive(InputIt first, InputIt last, [hive_limits,] const Allocator& = Allocator());
//       hive(from_range_t, R&& range, [hive_limits,] const Allocator& = Allocator());
//       hive(initializer_list<T>, [hive_limits,] const Allocator& = Allocator());
//       hive(const hive&);  hive(hive&&) noexcept;  (and allocator-extended forms)
//       ~hive();
//       hive& operator=(const hive&);  hive& operator=(hive&&);
//       hive& operator=(initializer_list<T>);
//       void assign(InputIt first, InputIt last);  void assign_range(R&& range);
//       void assign(size_type n, const T& value);  void assign(initializer_list<T>);
//       allocator_type get_allocator() const noexcept;
//
//       // iterators
//       begin, end, cbegin, cend, rbegin, rend, crbegin, crend
//       block_range blocks() noexcept;  block_range blocks() const noexcept;  // EXTENSION
//       element_range blockwise_elements();  element_range blockwise_elements() const;  // EXTENSION
//       template <class F> F for_each(F f);  template <class F> F for_each(F f) const;  // EXTENSION
//       hive_block<iterator> block(const_iterator);  // EXTENSION, O(1); also const
//
//       // size and capacity
//       bool empty() const noexcept;  size_type size() const noexcept;
//       size_type max_size() const noexcept;  size_type capacity() const noexcept;
//       void reserve(size_type n);
//       void shrink_to_fit();
//       void trim_capacity() noexcept;  void trim_capacity(size_type n) noexcept;
//       hive_limits block_capacity_limits() const noexcept;
//       static constexpr hive_limits block_capacity_default_limits() noexcept;
//       static constexpr bool is_within_hard_limits(hive_limits) noexcept;
//       static constexpr hive_limits block_capacity_hard_limits() noexcept;
//       void reshape(hive_limits);
//       static constexpr std::size_t marker_spacing() noexcept;  // EXTENSION
//
//       // modifiers
//       iterator emplace(Args&&...);  iterator emplace_hint(const_iterator, Args&&...);
//       iterator insert(const T&);  iterator insert(T&&);  (and hinted forms)
//       void insert(initializer_list<T>);  void insert_range(R&& range);
//       void insert(InputIt first, InputIt last);  void insert(size_type n, const T&);
//       iterator erase(const_iterator);  iterator erase(const_iterator, const_iterator);
//       void swap(hive&);  void clear() noexcept;
//
//       // operations
//       void splice(hive&);  void splice(hive&&);
//       size_type unique(BinaryPredicate = equal_to<T>());
//       void sort(Compare = less<T>());
//       iterator get_iterator(const_pointer) noexcept;  // STRONGER: O(1), std allows O(blocks)
//       const_iterator get_iterator(const_pointer) const noexcept;
//   };
//
//   // free functions
//   void swap(hive&, hive&);
//   size_type erase(hive&, const U& value);  size_type erase_if(hive&, Pred);
//   void parallel_for_each(hive&, F&& f);  // EXTENSION, in "hive_parallel.hpp" (oneTBB)
//
//   // iterator functions, found by ADL when called unqualified;
//   // they skip whole blocks at once
//   void advance(iterator&, n);  next(iterator, n);  prev(iterator, n);
//   difference_type distance(iterator first, iterator last);
//
// How it works
//
//   Elements and their 16-bit skip counters sit on opposite sides of a
//   per-block fold point, BASE, so one iterator pointer locates the other.
//   Every M bytes (a power of two) a slot holds a marker giving the distance
//   to BASE, so rounding any element's address down to a multiple of M finds
//   its block. The "hive_skipfield: implementation storage layout" doc draws both
//   block layouts slot by slot.
//
// Where the code is
//
//   hive_skipfield.hpp            this file: overview and synopsis; include this one
//   hive_skipfield/block.hpp      one block: memory layout, geometry, markers, the
//                            skipfield's fixed parts, choosing a layout
//   hive_skipfield/iterator.hpp   the iterator: ++, --, advance, distance, ordering,
//                            and finding BASE again from its two pointers
//   hive_skipfield/container.hpp       the container: block lists, insert and erase,
//                            splice, sort, allocation
//
#ifndef MMJ_HIVE_SKIPFIELD_HPP
#define MMJ_HIVE_SKIPFIELD_HPP

#include "hive_skipfield/container.hpp"

#endif  // MMJ_HIVE_SKIPFIELD_HPP
