// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// hive/detail/skipfield/container.hpp — detail::hive_skipfield, the implementation behind
// hive<T, Allocator, hive_layout::skipfield>: C++26 std::hive tuned for iteration
// and pointer lookup (namespace mmj::containers::detail). Use it through hive.hpp,
// which explains how it compares with hive_bitmap; hive/simple.hpp is the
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
//   hive_simple                  The reference. Short and straightforward:
//                                each iterator is a block pointer and an index,
//                                block headers sit in their own allocations,
//                                and get_iterator(p) searches an address-ordered
//                                index of the blocks, O(log B). Read this one to learn how a hive works,
//                                or use it when simplicity, small hives or
//                                insert/erase speed matter most.
//
//   hive_skipfield               Tuned for the operations hives are usually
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
// Interface in brief (namespace mmj::containers::detail; use it as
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
//   void parallel_for_each(hive&, F&& f);  // EXTENSION, in hive/parallel.hpp (oneTBB)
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
// Where the code is (in this folder)
//
//   block.hpp      one block: memory layout, geometry, markers, the
//                  skipfield's fixed parts, choosing a layout
//   iterator.hpp   the iterator: ++, --, advance, distance, ordering, and
//                  finding BASE again from its two pointers
//   container.hpp  this file, what involves the whole hive: block lists, insert
//                  and erase, splice, sort, allocation
//
// SYNOPSIS
//   class hive_skipfield<T, Allocator>     the container (std::hive interface)
//
//     == IMPLEMENTATION NOTES ==           free lists of erased runs; lazy markers
//
//     -- Block helpers and allocator types  short names for block.hpp; allocator rebinds
//
//     -- Member types and block limits
//       block_capacity_hard_limits()       the widest limits this layout allows
//       is_within_hard_limits(lim)         true if lim is valid here
//       block_capacity_default_limits()    limits used when none are given (~1 MiB blocks)
//       marker_spacing()                   bytes between markers (extension)
//
//     -- Data members
//       head_, tail_                       active blocks, in iteration order
//       erased_                            active blocks with at least one erased run
//       reserved_                          empty blocks kept for reuse
//       size_, blocks_, capacity_          element, active block and slot counts
//       limits_, alloc_                    block capacity limits; the allocator
//
//     == PUBLIC INTERFACE ==
//
//     -- Construct, assign, destroy
//       hive_skipfield(...)                default, (n), (n, v), (first, last), from_range,
//                                          initializer_list, copy, move; each also with limits
//       ~hive_skipfield()                  destroys the elements and frees every block
//       operator=, assign, assign_range    replace the contents (limits stay this hive's)
//       get_allocator()                    a copy of the allocator
//
//     -- Iterators
//       begin, end, cbegin, cend           bidirectional iteration over live elements
//       rbegin, rend, crbegin, crend       the same, reversed
//       blocks()                           the active blocks as views (extension)
//       block(pos)                         the view of the block holding *pos, O(1) (extension)
//       for_each(f)                        f(x) for every element, block by block (extension)
//
//     -- Capacity
//       empty, size, max_size, capacity    counts; all O(1)
//       reserve(n)                         allocate reserved blocks until capacity >= n
//       shrink_to_fit()                    free reserved blocks, then compact if that saves space
//       trim_capacity([n])                 free reserved blocks (down to capacity n)
//       block_capacity_limits()            the limits in use
//       reshape(l)                         adopt new limits, moving only blocks outside them
//
//     -- Modifiers
//       emplace(args...)                   construct in a free slot, else a new block; O(1)
//       emplace_hint, insert, insert_range  forward to emplace (the hint is ignored)
//       erase(pos), erase(first, last)     destroy elements; return the next iterator
//       swap(o)                            exchange contents in O(1)
//       clear()                            destroy all elements; blocks become reserved
//
//     -- Operations
//       splice(x)                          move x's blocks onto the end; no element moves
//       unique(pred)                       erase consecutive equal elements
//       sort(comp)                         sort by index permutation, then move in place
//       get_iterator(p)                    iterator for an element's address, O(1)
//
//     == PRIVATE HELPERS ==
//
//     -- Iterator helpers
//       first(), past_end()                begin and end positions
//       block_begin(g)                     first live element of block g
//       mutable_iter(it)                   const_iterator to iterator
//       find(p)                            behind get_iterator: read the marker below p
//
//     -- Limits and sizing
//       within(cap, l), checked(l)         test limits; throw if outside the hard limits
//       adopt_limits(l)                    set limits, dropping reserved blocks outside them
//       relocate_outside(l, moving)        reshape's slow path: move out-of-limit blocks
//       give_reserved(to, pred)            hand reserved blocks to another hive
//       free_active(g)                     destroy, unlink and free an active block
//       next_capacity()                    capacity for the next new block
//       rebuild(l, only_if_smaller)        move everything into fresh compact blocks
//       reserve_blocks(n, tight)           allocate reserved blocks up to capacity n
//
//     -- Bulk insertion
//       make_room(n)                       reserve for n more, growing as emplace() does
//       insert_n(n, src)                   insert n elements from src: every counted bulk insert
//       append_run(g, n, src)              append to g's unused slots, up to a dead slot
//       mark_run_live(g, count)            record the elements append_run made
//
//     -- Elements
//       element(g, i)                      the element in slot i of g
//       construct(g, i, args...)           construct the element in slot i of g
//
//     -- Erased runs and the erased_ list
//       push_run(g, k), drop_run(g, n)     add or remove a run in g's free list
//       skip_slot(g, i)                    mark slot i erased, merging adjacent runs
//       emplace_into_run(g, args...)       construct in g's first free run
//       seal_tail()                        make the tail's unused slots a run (for splice)
//
//     -- Block lists
//       link_back(g), unlink(g)            add to / remove from the active list
//       renumber()                         renumber blocks from 0 when numbers run out
//       list_erased(g), unlist_erased(g)   add to / remove from erased_
//       push_reserved(g)                   reset an empty block and keep it for reuse
//       drop_reserved_if(pred)             free reserved blocks that match pred
//
//     -- Allocation
//       allocate_group(cap, cmax)          allocate and format a block
//       deallocate_group(g)                free a block
//       steal(o)                           take o's blocks (move construct and assign)
//       release()                          clear and free every block
//
//   == OUT-OF-CLASS DEFINITIONS ==         rebuild, reserve_blocks, skip_slot, seal_tail,
//                                          emplace_into_run, allocate_group, deallocate_group
//
//   -- Free functions
//     swap(a, b)                           a.swap(b)
//     erase_if(h, pred), erase(h, v)       erase matching elements; return the count
//
//   -- Deduction guides                    from iterators or a range, with or without limits
//
/// @file
/// @brief The hive_skipfield container: the skipfield layout of hive. Include mmj/containers/hive.hpp.
#pragma once

#include <cassert>
#include <algorithm>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <memory>
#include <memory_resource>
#include <new>
#include <numeric>
#include <ranges>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

#include "block.hpp"
#include "iterator.hpp"

namespace mmj::containers::detail {

/// @brief C++26 std::hive with a jump-counting skipfield per block, and O(1) get_iterator(): the `hive_layout::skipfield` layout of hive.
///
/// Use it as `hive<T, std::allocator<T>, hive_layout::skipfield>` (hive.hpp). Elements and
/// their 16-bit skip counters sit on opposite sides of a per-block fold point, so one iterator
/// pointer locates both; erased slots form runs kept on a free list. A marker every
/// marker_spacing() bytes leads from an element's address to its block, so get_iterator() is
/// one memory read.
///
/// The fastest dense plain-loop iteration, about twice the bitmap layout, and 16-byte
/// iterators. It costs more to refill erased slots (about 4 times) and more memory (about 28%
/// over the elements at 1M 8-byte elements, against 6%). Through for_each() the two layouts
/// traverse at about the same speed.
///
/// It has the std::hive interface, with the same guarantees: inserting or erasing never moves
/// another element, so pointers, references and iterators to the others stay valid; insert and
/// erase are O(1), and erased slots are reused by later inserts. Iteration visits the elements
/// block by block, which is not insertion order once slots are reused.
///
/// The extensions beyond std::hive (blocks(), block(), for_each() and marker_spacing(), and
/// `advance`, `next`, `prev` and `distance` found by ADL on its iterators, which skip whole
/// blocks at once) are compiled only when `MMJ_HIVE_EXTENSIONS` is 1, the default.
///
/// [Benchmark results for hive](results.html#hive)
/// @tparam T The element type. Any object type that can be destroyed.
/// @tparam Allocator A standard allocator for `T`, stateful and fancy-pointer allocators included.
/// @see hive, hive_bitmap, hive_simple
template <class T, class Allocator = std::allocator<T>>
class hive_skipfield : private skipfield::block<T, detail::storage_for<Allocator>> {
    // Fancy-pointer allocators (such as offset pointers into shared memory)
    // are supported: links kept in memory use the allocator's pointer type,
    // the header word in block memory is a self-relative offset (markers
    // already are), and the marker spacing is capped at
    // hive_relocation_granularity<Allocator> (hive/detail/link.hpp, hive/detail/common.hpp).

    // =================================== IMPLEMENTATION NOTES ====================================
    //
    // Block layout, markers and the skipfield: see block.hpp.
    // Iterators: see iterator.hpp.
    //
    // Free lists. Each block keeps a doubly linked list of its erased runs;
    // the links live inside the erased slots themselves. Blocks with any
    // erased run are on the hive's erased_ list, which insert tries first.
    // Blocks that become empty move to reserved_ and are reused before any
    // new allocation (reserve() fills it, trim_capacity() empties it).
    //
    // Laziness. Markers are written when appends reach them (next_dead), or
    // when space sealed by splice is first reused (sealed_from), so creating
    // a block and splicing cost O(1) per block.

    // ---- Block helpers and allocator types ------------------------------------------------------
    // The block's types, geometry and helpers (block.hpp), by their
    // short names.
    using storage = detail::storage_for<Allocator>;
    using block_base = skipfield::block<T, storage>;
    using typename block_base::skip_t;
    using typename block_base::free_node;
    using typename block_base::slot;
    using typename block_base::rskip;
    using typename block_base::unit;
    using typename block_base::group;
    using typename block_base::layout;
    using block_base::none;
    using block_base::S;
    using block_base::M;
    using block_base::OU;
    using block_base::PH;
    using block_base::up_index_of_rank;
    using block_base::max_usable;
    using block_base::dead;
    using block_base::next_dead_from;
    using block_base::boundary_below;
    using block_base::tail_len;
    using block_base::set_number;
    using block_base::listed;
    using block_base::key;
    using block_base::node;
    using block_base::put_node;
    using block_base::relink;
    using block_base::move_run;
    using block_base::write_marker;
    using block_base::pass_dead_slot;
    using block_base::reset;
    using block_base::below_u;
    using block_base::plan;
    using block_base::format;

    using alloc_traits = std::allocator_traits<Allocator>;
    using unit_alloc = typename alloc_traits::template rebind_alloc<unit>;
    using unit_traits = std::allocator_traits<unit_alloc>;
    using group_alloc = typename alloc_traits::template rebind_alloc<group>;
    using group_traits = std::allocator_traits<group_alloc>;

    template <bool C>
    using basic_iterator =
        skipfield::hive_iterator<T, typename alloc_traits::difference_type, C, storage>;

public:
    // ---- Member types and block limits ----------------------------------------------------------
    using value_type = T;  ///< The element type, `T`.
    using allocator_type = Allocator;  ///< The allocator type.
    using pointer = typename alloc_traits::pointer;  ///< The allocator's pointer type (a fancy pointer for some allocators).
    using const_pointer = typename alloc_traits::const_pointer;  ///< The allocator's const pointer type.
    using reference = T&;  ///< `T&`.
    using const_reference = const T&;  ///< `const T&`.
    using size_type = typename alloc_traits::size_type;  ///< The allocator's size type.
    using difference_type = typename alloc_traits::difference_type;  ///< The allocator's difference type.
    using iterator = basic_iterator<false>;  ///< A bidirectional iterator over the elements, in block order.
    using const_iterator = basic_iterator<true>;  ///< A bidirectional iterator over const elements.
    using reverse_iterator = std::reverse_iterator<iterator>;  ///< `std::reverse_iterator<iterator>`.
    using const_reverse_iterator = std::reverse_iterator<const_iterator>;  ///< `std::reverse_iterator<const_iterator>`.

    /// @brief The widest block capacity limits this layout allows.
    /// @return `{1, max}`, where max is the most slots one block can hold for `T`.
    static constexpr hive_limits block_capacity_hard_limits() noexcept { return {1, max_usable()}; }
    /// @brief Whether `lim` is valid for this hive: within block_capacity_hard_limits(), with `min <= max`, as in std::hive.
    /// @param lim The limits to test.
    /// @return true if a hive can be constructed or reshaped with `lim`.
    static constexpr bool is_within_hard_limits(hive_limits lim) noexcept {
        constexpr hive_limits hl = block_capacity_hard_limits();
        return hl.min <= lim.min && lim.min <= lim.max && lim.max <= hl.max;
    }

#if MMJ_HIVE_EXTENSIONS
    /// @brief The bytes between markers in each block, a power of two (extension).
    ///
    /// Every marker leads from an element's address to its block, which is what makes get_iterator()
    /// constant time; each costs one dead slot. Specialise hive_marker_spacing to tune it.
    /// @return The marker spacing in bytes.
    static constexpr std::size_t marker_spacing() noexcept { return M; }  // EXTENSION
#endif

    /// @brief The limits used when none are given.
    ///
    /// Blocks grow from 8 slots (fewer for very large `T`) to about 1 MiB, capped at the hard limit.
    /// @return The default block capacity limits.
    static constexpr hive_limits block_capacity_default_limits() noexcept {
        constexpr std::size_t fit = (std::size_t(1) << 20) / S;  // ~1 MiB blocks
        return {8, std::clamp<std::size_t>(fit, 8, std::min<std::size_t>(8192, max_usable()))};
    }

private:
    // ---- Data members ---------------------------------------------------------------------------
    using group_link = typename block_base::template stored<group>;
    group_link head_ = nullptr;
    group_link tail_ = nullptr;
    group_link erased_ = nullptr;
    group_link reserved_ = nullptr;
    size_type size_ = 0;
    size_type blocks_ = 0;  // active blocks, for blocks().size()
    size_type capacity_ = 0;
    hive_limits limits_ = block_capacity_default_limits();
    MMJ_NO_UNIQUE_ADDRESS Allocator alloc_;

    // =================== PUBLIC INTERFACE: std::hive, in the standard's order ====================
public:
    // ---- Construct, assign, destroy -------------------------------------------------------------
    /// @brief An empty hive with a default-constructed allocator and the default limits. Allocates nothing.
    constexpr hive_skipfield() noexcept(noexcept(Allocator())) : hive_skipfield(Allocator()) {}
    /// @brief An empty hive using allocator `a`. Allocates nothing.
    /// @param a The allocator.
    constexpr explicit hive_skipfield(const Allocator& a) noexcept : alloc_(a) {}
    /// @brief An empty hive with block capacity limits `l`. Allocates nothing.
    /// @param l Block capacity limits for this hive. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    constexpr explicit hive_skipfield(hive_limits l) : hive_skipfield(l, Allocator()) {}
    /// @brief An empty hive with block capacity limits `l` and allocator `a`.
    /// @param l Block capacity limits for this hive. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    /// @param a The allocator.
    constexpr hive_skipfield(hive_limits l, const Allocator& a) : limits_(checked(l)), alloc_(a) {}

    /// @brief A hive of `n` value-initialised elements. Linear in `n`.
    /// @param n The number of elements.
    /// @param a The allocator.
    explicit hive_skipfield(size_type n, const Allocator& a = Allocator()) : hive_skipfield(n, block_capacity_default_limits(), a) {}
    /// @brief A hive of `n` value-initialised elements, with block capacity limits `l`. Linear in `n`.
    /// @param n The number of elements.
    /// @param l Block capacity limits for this hive. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    /// @param a The allocator.
    hive_skipfield(size_type n, hive_limits l, const Allocator& a = Allocator()) : hive_skipfield(l, a) {
        insert_n(n, detail::default_source{});
    }
    /// @brief A hive of `n` copies of `v`. Linear in `n`.
    /// @param n The number of elements.
    /// @param v The value to copy.
    /// @param a The allocator.
    hive_skipfield(size_type n, const T& v, const Allocator& a = Allocator())
        : hive_skipfield(n, v, block_capacity_default_limits(), a) {}
    /// @brief A hive of `n` copies of `v`, with block capacity limits `l`. Linear in `n`.
    /// @param n The number of elements.
    /// @param v The value to copy.
    /// @param l Block capacity limits for this hive. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    /// @param a The allocator.
    hive_skipfield(size_type n, const T& v, hive_limits l, const Allocator& a = Allocator()) : hive_skipfield(l, a) {
        insert(n, v);
    }

    /// @brief A hive holding a copy of each element of `[first, last)`. Linear in their number.
    /// @tparam It An input iterator whose value converts to `T`.
    /// @param first The first element to copy.
    /// @param last The end of the elements to copy.
    /// @param a The allocator.
    template <std::input_iterator It>
    hive_skipfield(It first, It last, const Allocator& a = Allocator())
        : hive_skipfield(first, last, block_capacity_default_limits(), a) {}
    /// @brief A hive holding a copy of each element of `[first, last)`, with block capacity limits `l`.
    /// @tparam It An input iterator whose value converts to `T`.
    /// @param first The first element to copy.
    /// @param last The end of the elements to copy.
    /// @param l Block capacity limits for this hive. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    /// @param a The allocator.
    template <std::input_iterator It>
    hive_skipfield(It first, It last, hive_limits l, const Allocator& a = Allocator()) : hive_skipfield(l, a) {
        insert(first, last);
    }

    /// @brief A hive holding each element of range `rg`, as `std::hive(std::from_range, rg)`. Linear in its size.
    /// @tparam R An input range whose reference type converts to `T`.
    /// @param rg The elements to insert.
    /// @param a The allocator.
    template <detail::compatible_range<T> R>
    hive_skipfield(from_range_t, R&& rg, const Allocator& a = Allocator())
        : hive_skipfield(from_range, std::forward<R>(rg), block_capacity_default_limits(), a) {}
    /// @brief A hive holding each element of range `rg`, with block capacity limits `l`.
    /// @tparam R An input range whose reference type converts to `T`.
    /// @param rg The elements to insert.
    /// @param l Block capacity limits for this hive. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    /// @param a The allocator.
    template <detail::compatible_range<T> R>
    hive_skipfield(from_range_t, R&& rg, hive_limits l, const Allocator& a = Allocator()) : hive_skipfield(l, a) {
        insert_range(std::forward<R>(rg));
    }

    /// @brief A hive holding a copy of each element of `il`.
    /// @param il The elements to copy.
    /// @param a The allocator.
    hive_skipfield(std::initializer_list<T> il, const Allocator& a = Allocator())
        : hive_skipfield(il, block_capacity_default_limits(), a) {}
    /// @brief A hive holding a copy of each element of `il`, with block capacity limits `l`.
    /// @param il The elements to copy.
    /// @param l Block capacity limits for this hive. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    /// @param a The allocator.
    hive_skipfield(std::initializer_list<T> il, hive_limits l, const Allocator& a = Allocator())
        : hive_skipfield(l, a) {
        insert_range(il);
    }

    /// @brief A copy of `o`, with `o`'s limits and an allocator from `select_on_container_copy_construction`. Linear in `o.size()`.
    ///
    /// The copy is compact: its blocks are new, so the order of elements is kept but erased slots are not.
    /// @param o The hive to copy.
    hive_skipfield(const hive_skipfield& o) : hive_skipfield(o, alloc_traits::select_on_container_copy_construction(o.alloc_)) {}
    /// @brief A copy of `o` using allocator `a`. Linear in `o.size()`.
    /// @param o The hive to copy.
    /// @param a The allocator.
    hive_skipfield(const hive_skipfield& o, const std::type_identity_t<Allocator>& a) : hive_skipfield(o.limits_, a) {
        insert_range(o);
    }
    /// @brief Takes `o`'s blocks, elements and limits in O(1); `o` is left empty.
    ///
    /// Pointers, references and iterators to `o`'s elements stay valid and now refer into this hive.
    /// @param o The hive to move from.
    hive_skipfield(hive_skipfield&& o) noexcept : limits_(o.limits_), alloc_(std::move(o.alloc_)) { steal(o); }
    /// @brief Moves `o` into a hive using allocator `a`.
    ///
    /// O(1) if `a == o.get_allocator()`, taking `o`'s blocks; otherwise each element is moved into new
    /// blocks, linear in `o.size()`. Either way `o` is empty afterwards.
    /// @param o The hive to move from.
    /// @param a The allocator.
    hive_skipfield(hive_skipfield&& o, const std::type_identity_t<Allocator>& a) : hive_skipfield(o.limits_, a) {
        if (alloc_ == o.alloc_) {
            steal(o);
        } else {
            insert(std::make_move_iterator(o.begin()), std::make_move_iterator(o.end()));
            o.clear();   // [hive.cons]: x.empty() is true afterwards
        }
    }

    /// @brief Destroys every element and frees every block. Linear in size() and the number of blocks.
    ~hive_skipfield() { release(); }

    /// @brief Replaces the contents with a copy of `o`'s elements. Linear in size() and `o.size()`.
    ///
    /// This hive keeps its own block capacity limits, as in std::hive. The allocator is copied if it
    /// propagates on copy assignment.
    /// @param o The hive to copy.
    /// @return `*this`.
    hive_skipfield& operator=(const hive_skipfield& o) {
        if (this == &o) {
            return *this;
        }
        if constexpr (alloc_traits::propagate_on_container_copy_assignment::value) {
            if (alloc_ != o.alloc_) {
                release();
            }
            alloc_ = o.alloc_;
        }
        clear();   // the limits stay this hive's own, as in std::hive
        insert_range(o);
        return *this;
    }

    /// @brief Replaces the contents with `o`'s.
    ///
    /// O(1), taking `o`'s blocks, if the allocator propagates on move assignment or the two allocators
    /// are equal; otherwise each element is moved, keeping this hive's limits. `o` is empty afterwards.
    /// @param o The hive to move from.
    /// @return `*this`.
    hive_skipfield& operator=(hive_skipfield&& o) noexcept(
        alloc_traits::propagate_on_container_move_assignment::value ||
        alloc_traits::is_always_equal::value) {
        if (this == &o) {
            return *this;
        }
        constexpr bool pocma = alloc_traits::propagate_on_container_move_assignment::value;
        if (pocma || alloc_ == o.alloc_) {
            release();
            if constexpr (pocma) {
                alloc_ = std::move(o.alloc_);
            }
            steal(o);
        } else {
            clear();   // the limits stay this hive's own, as in std::hive
            insert(std::make_move_iterator(o.begin()), std::make_move_iterator(o.end()));
            o.clear();   // std::hive: the source is empty afterwards
        }
        return *this;
    }

    /// @brief Replaces the contents with a copy of each element of `il`.
    /// @param il The new elements.
    /// @return `*this`.
    hive_skipfield& operator=(std::initializer_list<T> il) {
        assign(il);
        return *this;
    }

    /// @brief Replaces the contents with a copy of each element of `[first, last)`.
    /// @tparam It An input iterator whose value converts to `T`.
    /// @param first The first new element.
    /// @param last The end of the new elements.
    template <std::input_iterator It>
    void assign(It first, It last) {
        clear();
        insert(first, last);
    }
    /// @brief Replaces the contents with the elements of range `rg`.
    /// @tparam R An input range whose reference type converts to `T`.
    /// @param rg The new elements.
    template <detail::compatible_range<T> R>
    void assign_range(R&& rg) {
        clear();
        insert_range(std::forward<R>(rg));
    }
    /// @brief Replaces the contents with `n` copies of `v`.
    /// @param n The number of elements.
    /// @param v The value to copy.
    void assign(size_type n, const T& v) {
        clear();
        insert(n, v);
    }
    /// @brief Replaces the contents with a copy of each element of `il`.
    /// @param il The new elements.
    void assign(std::initializer_list<T> il) {
        clear();
        insert_range(il);
    }

    /// @brief A copy of the allocator.
    /// @return The allocator.
    allocator_type get_allocator() const noexcept { return alloc_; }

    // ---- Iterators ------------------------------------------------------------------------------
    /// @brief An iterator to the first element, or end() if the hive is empty. O(1).
    /// @return The first element's iterator.
    iterator begin() noexcept { return first<false>(); }
    /// @brief A const iterator to the first element, or end() if the hive is empty. O(1).
    /// @return The first element's iterator.
    const_iterator begin() const noexcept { return first<true>(); }
    /// @brief The iterator past the last element. O(1).
    /// @return The end iterator.
    iterator end() noexcept { return past_end<false>(); }
    /// @brief The const iterator past the last element. O(1).
    /// @return The end iterator.
    const_iterator end() const noexcept { return past_end<true>(); }

#if MMJ_HIVE_EXTENSIONS
    /// @brief The active blocks, in iteration order, as hive_block views (extension). O(1).
    ///
    /// Iterating every block and every element of each visits exactly what `begin()`..`end()` visits:
    /// @code
    /// for (auto b : h.blocks())
    ///     for (auto& x : b) use(x);
    /// @endcode
    /// The range is a sized forward range, a view and a borrowed range; `size()` is the number of
    /// active blocks, O(1). Reserved (empty) blocks are not included.
    /// @return A view of the active blocks.
    detail::hive_block_range<hive_skipfield, false> blocks() noexcept {  // EXTENSION
        return detail::hive_block_range<hive_skipfield, false>(this);
    }
    /// @brief The active blocks, in iteration order, as hive_block views of const elements (extension). O(1).
    ///
    /// Iterating every block and every element of each visits exactly what `begin()`..`end()` visits:
    /// @code
    /// for (auto b : h.blocks())
    ///     for (auto& x : b) use(x);
    /// @endcode
    /// The range is a sized forward range, a view and a borrowed range; `size()` is the number of
    /// active blocks, O(1). Reserved (empty) blocks are not included.
    /// @return A view of the active blocks.
    detail::hive_block_range<hive_skipfield, true> blocks() const noexcept {  // EXTENSION
        return detail::hive_block_range<hive_skipfield, true>(this);
    }
    /// @brief The view of the block holding `*pos`, the same view blocks() gives for that block (extension). O(1).
    /// @param pos An iterator to an element of this hive.
    /// @pre `pos` is dereferenceable (not end()).
    /// @return The block's view.
    hive_block<iterator> block(const_iterator pos) noexcept {  // EXTENSION
        return detail::hive_block_range<hive_skipfield, false>::make(this, pos.grp());
    }
    /// @brief The view of the block holding `*pos`, the same view blocks() gives for that block (extension). O(1).
    /// @param pos An iterator to an element of this hive.
    /// @pre `pos` is dereferenceable (not end()).
    /// @return The block's view.
    hive_block<const_iterator> block(const_iterator pos) const noexcept {  // EXTENSION
        return detail::hive_block_range<hive_skipfield, true>::make(this, pos.grp());
    }
    /// @brief Calls `f(x)` for every element, in iteration order, and returns `f`, like std::for_each (extension).
    ///
    /// The same as `for (auto& x : *this) f(x)`, but each block is visited directly: the skipfield layout visits a block with no erased slots as one contiguous run, and other blocks without per-step end-of-block checks, with software prefetching in blocks over half full.
    /// It is a member, as in index_set, because std::ranges::for_each never finds a free overload.
    /// For several threads use parallel_for_each() in hive/parallel.hpp.
    /// @tparam F A callable taking `T&`.
    /// @param f The function to call.
    /// @pre `f` may modify the element it is given, but must not insert into or erase from the hive.
    /// @return `f`, after the last call.
    template <class F>
    F for_each(F f) {  // EXTENSION
        return detail::hive_for_each(*this, std::move(f));
    }
    /// @brief Calls `f(x)` for every element, in iteration order, and returns `f`, like std::for_each (extension).
    ///
    /// The same as `for (auto& x : *this) f(x)`, but each block is visited directly: the skipfield layout visits a block with no erased slots as one contiguous run, and other blocks without per-step end-of-block checks, with software prefetching in blocks over half full.
    /// It is a member, as in index_set, because std::ranges::for_each never finds a free overload.
    /// For several threads use parallel_for_each() in hive/parallel.hpp.
    /// @tparam F A callable taking `const T&`.
    /// @param f The function to call.
    /// @pre `f` may modify the element it is given, but must not insert into or erase from the hive.
    /// @return `f`, after the last call.
    template <class F>
    F for_each(F f) const {  // EXTENSION
        return detail::hive_for_each(*this, std::move(f));
    }
#endif
    /// @brief A reverse iterator to the last element.
    /// @return `reverse_iterator(end())`.
    reverse_iterator rbegin() noexcept { return reverse_iterator(end()); }
    /// @brief A const reverse iterator to the last element.
    /// @return `const_reverse_iterator(end())`.
    const_reverse_iterator rbegin() const noexcept { return const_reverse_iterator(end()); }
    /// @brief The reverse iterator before the first element.
    /// @return `reverse_iterator(begin())`.
    reverse_iterator rend() noexcept { return reverse_iterator(begin()); }
    /// @brief The const reverse iterator before the first element.
    /// @return `const_reverse_iterator(begin())`.
    const_reverse_iterator rend() const noexcept { return const_reverse_iterator(begin()); }
    /// @brief A const iterator to the first element.
    /// @return `begin()`.
    const_iterator cbegin() const noexcept { return begin(); }
    /// @brief The const iterator past the last element.
    /// @return `end()`.
    const_iterator cend() const noexcept { return end(); }
    /// @brief A const reverse iterator to the last element.
    /// @return `rbegin()`.
    const_reverse_iterator crbegin() const noexcept { return rbegin(); }
    /// @brief The const reverse iterator before the first element.
    /// @return `rend()`.
    const_reverse_iterator crend() const noexcept { return rend(); }

    // ---- Capacity -------------------------------------------------------------------------------
    /// @brief Whether the hive has no elements. O(1).
    /// @return `size() == 0`.
    bool empty() const noexcept { return size_ == 0; }
    /// @brief The number of elements. O(1).
    /// @return The element count.
    size_type size() const noexcept { return size_; }
    /// @brief The largest number of elements the hive could hold, as far as the allocator and the difference type allow.
    /// @return The maximum size.
    size_type max_size() const noexcept {
        return std::min<size_type>(unit_traits::max_size(unit_alloc(alloc_)),
                                   std::numeric_limits<difference_type>::max());
    }
    /// @brief The number of slots in all blocks, active and reserved. O(1).
    ///
    /// Slots the scalable layouts give up to markers are not counted, so `size() <= capacity()` and
    /// inserting `capacity() - size()` elements allocates nothing.
    /// @return The total capacity.
    size_type capacity() const noexcept { return capacity_; }

    /// @brief Allocates reserved (empty) blocks until capacity() is at least `n`.
    ///
    /// No element moves and no iterator is invalidated. Throws `std::length_error` if `n > max_size()`.
    /// @param n The capacity wanted.
    void reserve(size_type n) { reserve_blocks(n, false); }

    /// @brief Frees the reserved blocks, then moves the elements into fresh compact blocks if that lowers capacity().
    ///
    /// The elements move only if compacting saves space, and then every pointer, reference and
    /// iterator is invalidated. Linear in size() when they move.
    // Free reserved blocks, then rebuild into compact blocks if that would
    // lower capacity.
    // `target` estimates the compact capacity: full blocks of limits_.max for
    // most elements, plus one block for the remainder (at least limits_.min).
    // rebuild() checks the real figure before moving any element.
    void shrink_to_fit() {
        trim_capacity();
        const size_type rem = size_ % limits_.max;
        const size_type last_block = rem ? std::max<size_type>(rem, limits_.min) : 0;
        const size_type target = size_ - rem + last_block;
        if (target < capacity_) {
            rebuild(limits_, true);
        }
    }

    /// @brief Frees every reserved (empty) block. No element moves.
    void trim_capacity() noexcept {
        drop_reserved_if([](const group*) { return true; });
    }
    /// @brief Frees reserved (empty) blocks while capacity() stays at least `n`. No element moves.
    /// @param n The capacity to keep.
    void trim_capacity(size_type n) noexcept {
        drop_reserved_if([&](const group* g) { return capacity_ - g->capacity >= n; });
    }

    /// @brief The block capacity limits in use. O(1).
    /// @return The limits.
    constexpr hive_limits block_capacity_limits() const noexcept { return limits_; }

    /// @brief Adopts block capacity limits `l`.
    ///
    /// Only the elements of active blocks whose capacity lies outside `l` move, into new blocks within
    /// `l`; blocks within `l` keep their elements in place, and reserved blocks within `l` are kept.
    /// Pointers, references and iterators to moved elements are invalidated. If an allocation throws,
    /// nothing changes.
    /// @param l The new limits. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    void reshape(hive_limits l) {
        checked(l);
        size_type moving = 0;  // elements in active blocks outside l
        for (group* g = head_; g; g = g->next) {
            if (!within(g->capacity, l)) {
                moving += g->size;
            }
        }
        if (moving == 0) {  // every active block fits (none is empty): nothing moves
            adopt_limits(l);
        } else {
            relocate_outside(l, moving);
        }
    }

    // ---- Modifiers ------------------------------------------------------------------------------
    /// @brief Constructs an element from `args` in a free slot, reusing an erased slot first, and returns its iterator. O(1) amortised.
    ///
    /// No other element moves, and no pointer, reference or iterator is invalidated. If `T`'s
    /// constructor throws, the hive is unchanged.
    /// @tparam Args The constructor argument types.
    /// @param args The arguments for `T`'s constructor.
    /// @return An iterator to the new element.
    // Insert, preferring in order: an erased slot in any block; the next slot
    // of the tail block (stepping over a dead marker slot first if appending
    // has reached one); a reserved block; a newly allocated block.
    // Strong exception guarantee: if T's constructor throws, nothing changes
    // that anyone can observe.
    template <class... Args>
    iterator emplace(Args&&... args) {
        if (erased_) {
            return emplace_into_run(erased_, std::forward<Args>(args)...);
        }

        group* g = tail_;
        const bool new_group = !g || g->last == g->n;
        const bool fresh = new_group && !reserved_;
        if (new_group) {
            g = fresh ? allocate_group(next_capacity()) : static_cast<group*>(reserved_);
        } else if (g->last == g->next_dead) {
            pass_dead_slot(g);  // no observable change if construct throws
        }
        try {
            construct(g, g->last, std::forward<Args>(args)...);
        } catch (...) {
            if (fresh) {
                deallocate_group(g);
            }
            throw;
        }
        if (new_group) {
            if (!fresh) {
                reserved_ = g->next;
            }
            link_back(g);
        }
        // The new element takes slot `last`, which was the first slot of the tail
        // gap. Its counter becomes 0 (live), and the tail gap now starts one slot
        // later, one slot shorter.
        // The counters are written through local copies: they have the type of the
        // header's fields, so the compiler would reload those after each write.
        const std::size_t i = g->last;
        const rskip skip = g->skip;
        const skip_t tail = skip_t(g->n - i);  // tail_len(g) once last is i + 1
        g->last = skip_t(i + 1);
        skip[i] = 0;
        skip[i + 1] = tail;
        ++g->size;
        ++size_;
        return {g, i};
    }

    /// @brief As emplace(); the hint is ignored, as std::hive allows.
    /// @tparam Args The constructor argument types.
    /// @param args The arguments for `T`'s constructor.
    /// @return An iterator to the new element.
    template <class... Args>
    iterator emplace_hint(const_iterator, Args&&... args) {
        return emplace(std::forward<Args>(args)...);
    }

    /// @brief Inserts a copy of `v`, as emplace(). O(1) amortised.
    /// @param v The value to copy.
    /// @return An iterator to the new element.
    iterator insert(const T& v) { return emplace(v); }
    /// @brief Inserts `v` by moving it, as emplace(). O(1) amortised.
    /// @param v The value to move.
    /// @return An iterator to the new element.
    iterator insert(T&& v) { return emplace(std::move(v)); }
    /// @brief Inserts a copy of `v`; the hint is ignored.
    /// @param v The value to copy.
    /// @return An iterator to the new element.
    iterator insert(const_iterator, const T& v) { return emplace(v); }
    /// @brief Inserts `v` by moving it; the hint is ignored.
    /// @param v The value to move.
    /// @return An iterator to the new element.
    iterator insert(const_iterator, T&& v) { return emplace(std::move(v)); }
    /// @brief Inserts a copy of each element of `il`.
    /// @param il The elements to insert.
    void insert(std::initializer_list<T> il) { insert_range(il); }

    /// @brief Inserts each element of range `rg`. Linear in its size.
    /// @tparam R An input range whose reference type converts to `T`.
    /// @param rg The elements to insert.
    template <detail::compatible_range<T> R>
    void insert_range(R&& rg) {
        if constexpr (std::ranges::forward_range<R> || std::ranges::sized_range<R>) {
            const auto n = static_cast<size_type>(std::ranges::distance(rg));
            insert_n(n, detail::range_source<std::ranges::iterator_t<R>>{std::ranges::begin(rg)});
        } else {
            for (auto&& x : rg) {
                emplace(std::forward<decltype(x)>(x));
            }
        }
    }

    /// @brief Inserts a copy of each element of `[first, last)`. Linear in their number.
    /// @tparam It An input iterator whose value converts to `T`.
    /// @param first The first element to insert.
    /// @param last The end of the elements to insert.
    template <std::input_iterator It>
    void insert(It first, It last) {
        insert_range(std::ranges::subrange(std::move(first), std::move(last)));
    }

    /// @brief Inserts `n` copies of `v`. Linear in `n`.
    /// @param n The number of copies.
    /// @param v The value to copy.
    void insert(size_type n, const T& v) {
        insert_n(n, detail::value_source<T>{v});
    }

    /// @brief Destroys the element at `pos` and returns the iterator after it. O(1).
    ///
    /// Only pointers, references and iterators to the erased element are invalidated (and end(), if
    /// the last element is erased). The slot is reused by a later insert. A block left empty becomes a
    /// reserved block.
    /// @param pos The element to erase.
    /// @pre `pos` is a dereferenceable iterator of this hive.
    /// @return An iterator to the element after the erased one, or end().
    // Erase: destroy the element; if its block is now empty, retire the block to
    // reserved_; otherwise mark the slot erased (skip_slot). The successor is
    // computed before the slot is marked, while the skipfield still shows it live.
    iterator erase(const_iterator pos) {
        group* g = pos.grp();
        const std::size_t i = pos.idx(g);
        alloc_traits::destroy(alloc_, element(g, i));
        --size_;
        if (--g->size == 0) {
            group* next = g->next;
            if (g->free_head != none) {
                unlist_erased(g);
            }
            unlink(g);
            push_reserved(g);
            return next ? iterator(next, next->skip[0]) : end();
        }
        iterator next(g, i);
        ++next;
        skip_slot(g, i);
        return next;
    }

    /// @brief Destroys the elements of `[first, last)`. Linear in their number.
    /// @param first The first element to erase.
    /// @param last The end of the elements to erase.
    /// @pre `[first, last)` is a valid range of this hive.
    /// @return `last`, as an iterator.
    iterator erase(const_iterator first, const_iterator last) {
        const bool to_end = last == cend();
        iterator it = mutable_iter(first);
        while (to_end ? it != end() : it != last) {
            it = erase(it);
        }
        return to_end ? end() : mutable_iter(last);
    }

    /// @brief Exchanges the contents, limits and (if it propagates) the allocator with `o`, in O(1).
    ///
    /// No element moves; pointers, references and iterators stay valid and now refer into the other hive.
    /// @param o The hive to swap with.
    void swap(hive_skipfield& o) noexcept(alloc_traits::propagate_on_container_swap::value ||
                                alloc_traits::is_always_equal::value) {
        using std::swap;
        if constexpr (alloc_traits::propagate_on_container_swap::value) {
            swap(alloc_, o.alloc_);
        }
        swap(head_, o.head_);
        swap(blocks_, o.blocks_);
        swap(tail_, o.tail_);
        swap(erased_, o.erased_);
        swap(reserved_, o.reserved_);
        swap(size_, o.size_);
        swap(capacity_, o.capacity_);
        swap(limits_, o.limits_);
    }

    /// @brief Destroys every element. Linear in size().
    ///
    /// The blocks become reserved blocks, so capacity() is unchanged; trim_capacity() frees them.
    void clear() noexcept {
        for (group* g = head_; g;) {
            group* next = g->next;
            if constexpr (!std::is_trivially_destructible_v<T>) {
                // Visit each element: start at the first, and from each one step
                // past the next slot's gap (if any) to the following element.
                for (std::size_t i = g->skip[0]; i < g->last; i += 1 + g->skip[i + 1]) {
                    alloc_traits::destroy(alloc_, element(g, i));
                }
            }
            push_reserved(g);
            g = next;
        }
        head_ = nullptr;
        tail_ = nullptr;
        erased_ = nullptr;
        size_ = 0;
        blocks_ = 0;
    }

    // ---- Operations -----------------------------------------------------------------------------
    /// @brief Moves all of `x`'s elements to the end of this hive by transferring its blocks. Linear in the number of blocks of `x`.
    ///
    /// No element moves in memory, so pointers and references to them stay valid and now refer into
    /// this hive. `x` is left empty, keeping its reserved blocks. Throws `std::length_error`, changing
    /// neither hive, if a block of `x` has a capacity outside this hive's limits.
    /// @param x The hive to take elements from.
    /// @pre The two allocators are equal.
    // Move all of x's blocks to the end of this hive, without moving elements.
    // Cost is linear in the number of blocks of x.
    void splice(hive_skipfield& x) {
        if (this == &x || !x.head_) {
            return;
        }

        // Check first, so that a throw leaves both hives unchanged.
        for (group* g = x.head_; g; g = g->next) {
            if (!within(g->capacity, limits_)) {
                throw std::length_error("hive_skipfield::splice: source block capacity outside limits");
            }
        }

        // Our tail block will no longer be the last, so its unused slots must
        // become an ordinary erased gap that later inserts can reuse.
        if (tail_ && tail_->last < tail_->n) {
            seal_tail();
        }

        size_type moved = 0;    // capacity changing hands
        size_type xblocks = 0;  // blocks changing hands
        for (group* g = x.head_; g; g = g->next) {
            moved += g->capacity;
            ++xblocks;
        }

        // Number x's blocks after ours, so iterator ordering stays correct.
        std::size_t number = tail_ ? std::size_t(tail_->number) + 1 : 0;
        if (number + xblocks > number_limit) {
            number = renumber();  // rare: numbers ran out
        }
        for (group* g = x.head_; g; g = g->next) {
            set_number(g, std::uint32_t(number++));
        }

        // x's blocks with free gaps join our list of such blocks.
        for (group* g = x.erased_; g;) {
            group* next = g->next_erased;
            list_erased(g);
            g = next;
        }

        // Link x's block list after ours (or make it ours, if we are empty).
        group_link& link = tail_ ? tail_->next : head_;
        link = x.head_;
        x.head_->prev = tail_;
        tail_ = x.tail_;
        size_ += x.size_;
        blocks_ += x.blocks_;
        capacity_ += moved;
        x.capacity_ -= moved;
        x.head_ = nullptr;
        x.tail_ = nullptr;
        x.erased_ = nullptr;
        x.size_ = 0;
        x.blocks_ = 0;
    }
    /// @brief As splice(HIVE&), for an rvalue.
    /// @param x The hive to take elements from.
    void splice(hive_skipfield&& x) { splice(x); }

    /// @brief Erases every element equal to the element before it, keeping the first of each run. Linear in size().
    /// @tparam BinaryPredicate The equality test; `std::equal_to<T>` by default.
    /// @param pred Returns true if its two arguments count as equal.
    /// @return The number of elements erased.
    template <class BinaryPredicate = std::equal_to<T>>
    size_type unique(BinaryPredicate pred = BinaryPredicate()) {
        const size_type before = size_;
        if (size_ < 2) {
            return 0;
        }
        for (iterator kept = begin(), it = std::next(kept); it != end();) {
            if (pred(*kept, *it)) {
                it = erase(it);
            } else {
                kept = it++;
            }
        }
        return before - size_;
    }

    /// @brief Sorts the elements in place, in O(n log n) comparisons and O(n) moves.
    ///
    /// The elements stay in their slots, which receive new values: no block is allocated or freed.
    /// Indices are sorted rather than the elements, so a throwing comparison leaves the hive unchanged.
    /// The sort is not stable.
    /// @tparam Compare The ordering; `std::less<T>` by default.
    /// @param comp A strict weak ordering on `T`.
    template <class Compare = std::less<T>>
    void sort(Compare comp = Compare()) {
        if (size_ < 2) {
            return;
        }
        // Elements cannot move between slots, so sort their values in place.
        // at[i] is the address of the i-th element in iteration order.
        using ptr_alloc = typename alloc_traits::template rebind_alloc<T*>;
        using idx_alloc = typename alloc_traits::template rebind_alloc<size_type>;
        std::vector<T*, ptr_alloc> at{ptr_alloc(alloc_)};
        at.reserve(size_);
        for (T& x : *this) {
            at.push_back(std::addressof(x));
        }

        // Sort indices, not values: after this, position i should receive the
        // value currently at position from[i].
        std::vector<size_type, idx_alloc> from(size_, idx_alloc(alloc_));
        std::iota(from.begin(), from.end(), size_type(0));
        std::sort(from.begin(), from.end(),
                  [&](size_type a, size_type b) { return comp(*at[a], *at[b]); });

        // Apply that permutation one cycle at a time, moving each value once.
        // Save the value at the start of a cycle, pull each value into place
        // along the cycle, then drop the saved value into the last gap.
        // from[j] = j marks a position as done.
        for (size_type i = 0; i < size_; ++i) {
            if (from[i] == i) {
                continue;
            }
            T tmp(std::move(*at[i]));
            size_type j = i;
            while (from[j] != i) {
                const size_type k = from[j];
                *at[j] = std::move(*at[k]);
                from[j] = j;
                j = k;
            }
            *at[j] = std::move(tmp);
            from[j] = j;
        }
    }

    /// @brief The iterator for the element at address `p`. O(1): one memory read, however large the hive (stronger than C++26, which allows time linear in the number of blocks).
    /// @param p A pointer to an element of this hive.
    /// @pre `p` points to an element of this hive, as in std::hive.
    /// @return An iterator to that element.
    iterator get_iterator(const_pointer p) noexcept { return find<false>(p); }
    /// @brief The const iterator for the element at address `p`. O(1): one memory read, however large the hive (stronger than C++26, which allows time linear in the number of blocks).
    /// @param p A pointer to an element of this hive.
    /// @pre `p` points to an element of this hive, as in std::hive.
    /// @return An iterator to that element.
    const_iterator get_iterator(const_pointer p) const noexcept { return find<true>(p); }

    // ====================================== PRIVATE HELPERS ======================================
private:
    // ---- Iterator helpers -----------------------------------------------------------------------
    template <bool C>
    basic_iterator<C> first() const noexcept {
        return head_ ? basic_iterator<C>(head_, head_->skip[0]) : basic_iterator<C>();
    }
#if MMJ_HIVE_EXTENSIONS
    template <class, bool> friend class detail::hive_block_range;
#endif
    // The first live element of active block g (an active block is never empty).
    template <bool C>
    basic_iterator<C> block_begin(group* g) const noexcept {
        return basic_iterator<C>(g, g->skip[0]);
    }
    template <bool C>
    basic_iterator<C> past_end() const noexcept {
        return tail_ ? basic_iterator<C>(tail_, tail_->last) : basic_iterator<C>();
    }
    static iterator mutable_iter(const_iterator it) noexcept { return {it.slot_, it.skip_}; }

    // get_iterator(p): turn an element's address into an iterator, with one
    // memory read: the marker on the M boundary at or below p gives BASE, and
    // the element's counter is its mirror image through BASE.
    // p must point to a live element of this hive.
    // No sparse hint: the first ++ uses the dense step, which is correct
    // either way.
    template <bool C>
    static basic_iterator<C> find(const_pointer p) noexcept {
        const auto addr = reinterpret_cast<std::uintptr_t>(std::to_address(p));
        slot* base = block_base::base_from_marker(addr);
        slot* elem = reinterpret_cast<slot*>(addr);
        return {elem, block_base::counter_of(base, elem)};
    }

    // ---- Limits and sizing ----------------------------------------------------------------------
    static bool within(std::size_t cap, hive_limits l) noexcept {
        return l.min <= cap && cap <= l.max;
    }
    static constexpr hive_limits checked(hive_limits l) {
        constexpr hive_limits hard = block_capacity_hard_limits();
        if (l.min > l.max || l.min < hard.min || l.max > hard.max) {
            throw std::length_error("hive_skipfield: block capacity limits outside hard limits");
        }
        return l;
    }
    void adopt_limits(hive_limits l) noexcept {
        limits_ = l;
        drop_reserved_if([&](const group* g) { return !within(g->capacity, l); });
    }
    // reshape() when some active blocks lie outside l: move just their elements (`moving` in
    // all) into blocks within l, which are then spliced on at the back, and free the emptied
    // blocks. Blocks already within l keep their elements where they are. Reserved blocks
    // within l are lent to the new blocks' hive, so they are used before anything is
    // allocated, and whatever is left of them comes back as reserved capacity.
    // Every allocation happens before any element moves, so if one throws nothing has
    // changed. T's constructor can only throw when move_if_noexcept copies; then the copies
    // are destroyed, and the elements, their addresses and the limits stay as they were
    // (reserved capacity may differ).
    void relocate_outside(hive_limits l, size_type moving) {
        const auto fits_new = [l](const group* g) { return within(g->capacity, l); };
        hive_skipfield tmp(l, alloc_);
        size_type lent = 0;
        for (group* g = reserved_; g; g = g->next) {
            if (fits_new(g)) {
                lent += g->capacity;
            }
        }
        if (moving > lent) {
            tmp.reserve(moving - lent);
        }
        give_reserved(tmp, fits_new);
        try {
            for (group* g = head_; g; g = g->next) {
                if (!fits_new(g)) {
                    for (std::size_t i = g->skip[0]; i < g->last; i += 1 + g->skip[i + 1]) {
                        tmp.emplace(std::move_if_noexcept(*element(g, i)));
                    }
                }
            }
        } catch (...) {
            tmp.clear();
            const hive_limits old = limits_;
            tmp.give_reserved(*this, [old](const group* g) { return within(g->capacity, old); });
            throw;
        }
        for (group* g = head_; g;) {
            group* next = g->next;
            if (!fits_new(g)) {
                free_active(g);
            }
            g = next;
        }
        adopt_limits(l);
        splice(tmp);  // cannot throw: all of tmp's blocks are within l
        tmp.give_reserved(*this, [](const group*) { return true; });
    }
    // Move the reserved blocks that satisfy pred to to's reserved list.
    template <class Pred>
    void give_reserved(hive_skipfield& to, Pred pred) noexcept {
        for (group_link* p = &reserved_; *p;) {
            group* g = *p;
            if (pred(g)) {
                *p = g->next;
                capacity_ -= g->capacity;
                to.capacity_ += g->capacity;
                g->next = to.reserved_;
                to.reserved_ = g;
            } else {
                p = &g->next;
            }
        }
    }
    // Destroy an active block's elements, unlink it and free it.
    void free_active(group* g) noexcept {
        if constexpr (!std::is_trivially_destructible_v<T>) {
            for (std::size_t i = g->skip[0]; i < g->last; i += 1 + g->skip[i + 1]) {
                alloc_traits::destroy(alloc_, element(g, i));
            }
        }
        if (g->free_head != none) {
            unlist_erased(g);
        }
        unlink(g);
        size_ -= g->size;
        deallocate_group(g);
    }
    size_type next_capacity() const noexcept {
        return std::clamp<size_type>(size_, limits_.min, limits_.max);
    }
    // Move every element into fresh compact blocks with limits l.
    void rebuild(hive_limits l, bool only_if_smaller = false);

    // Allocate reserved blocks until capacity reaches n.
    void reserve_blocks(size_type n, bool tight);

    // ---- Bulk insertion -------------------------------------------------------------------------
    // Reserve room for n more elements. Like emplace(), grows by at least next_capacity() slots,
    // so that many small bulk inserts do not each allocate a small block.
    void make_room(size_type n) {
        if (n <= capacity_ - size_) {
            return;
        }
        const size_type most = max_size();
        if (n > most - size_) {
            throw std::length_error("hive_skipfield: bulk insert would exceed max_size()");
        }
        const size_type grown = capacity_ + next_capacity();
        reserve(grown <= most ? std::max(size_ + n, grown) : size_ + n);
    }
    // Every bulk insertion with a known count: insert n elements from src (../common.hpp), into
    // the slots repeated emplace() calls would choose. emplace() fills erased slots and starts
    // each new block, and append_run() does the rest. If a constructor or src throws, the elements
    // already made stay.
    template <class Source>
    void insert_n(size_type n, Source src) {
        make_room(n);
        while (n != 0) {
            // No erased slots to reuse, and unused slots at the end of the last block: fill those
            // together. Otherwise insert one element, into an erased slot or a new block.
            if (!erased_ && tail_ && tail_->last != tail_->n) {
                n -= append_run(tail_, n, src);
            } else {
                src([&](auto&&... args) { emplace(std::forward<decltype(args)>(args)...); });
                --n;
            }
        }
    }
    // Append up to n elements from src to the tail block g, as far as its next dead slot, and
    // return how many. Those slots are contiguous and their counters all become 0, so the elements
    // are constructed in a plain loop and the counters cleared together.
    // Precondition: g has unused slots at the end, and n > 0.
    template <class Source>
    size_type append_run(group* g, size_type n, Source& src) {
        // The next unused slot holds a marker, not elements: step over it first.
        if (g->last == g->next_dead) {
            pass_dead_slot(g);  // no observable change if construct throws
        }

        // The row to fill: from the first unused slot up to the next marker, or as much of that as
        // we need.
        const std::size_t from = g->last;
        const std::size_t run = std::min<size_type>(n, g->next_dead - from);
        slot* const first = g->slots + from;
        slot* const end = first + run;
        slot* at = first;  // the next slot to fill

        // Construct an element in each slot of the row.
        try {
            while (at != end) {
                src([&](auto&&... args) {
                    alloc_traits::construct(alloc_, reinterpret_cast<T*>(at),
                                            std::forward<decltype(args)>(args)...);
                    ++at;
                });
            }
        } catch (...) {
            // A constructor or src threw: keep the elements already made, and pass the error on.
            mark_run_live(g, std::size_t(at - first));
            throw;
        }

        // The whole row is done: its elements become part of the hive.
        mark_run_live(g, run);
        return run;
    }
    // The first `count` unused slots at the end of g now hold elements: clear their counters, and
    // start the tail gap after them.
    void mark_run_live(group* g, std::size_t count) noexcept {
        if (count == 0) {
            return;
        }
        // A counter of 0 means "live". The counters are stored downwards in memory, so the last
        // slot's counter comes first.
        const std::size_t to = g->last + count;
        std::fill_n(&g->skip[to - 1], count, skip_t(0));

        // The unused slots now start after the new elements.
        g->last = skip_t(to);
        g->skip[to] = tail_len(g);

        // Count the new elements, in the block and in the hive.
        g->size = skip_t(g->size + count);
        size_ += count;
    }

    // ---- Elements -------------------------------------------------------------------------------
    static T* element(group* g, std::size_t i) noexcept {
        return std::launder(reinterpret_cast<T*>(g->slots + i));
    }
    template <class... Args>
    void construct(group* g, std::size_t i, Args&&... args) {
        alloc_traits::construct(alloc_, reinterpret_cast<T*>(g->slots + i),
                                std::forward<Args>(args)...);
    }

    // ---- Erased runs and the erased_ list -------------------------------------------------------
    // A block's free list of runs is described in block.hpp. Adding
    // the first run puts the block on erased_; removing the last takes it off.
    void push_run(group* g, std::size_t k) noexcept {
        ++g->runs;
        put_node(g, k, {none, g->free_head});
        if (g->free_head == none) {
            list_erased(g);
        } else {
            node(g, g->free_head).prev = skip_t(k);
        }
        g->free_head = skip_t(k);
    }
    void drop_run(group* g, free_node n) noexcept {
        --g->runs;
        relink(g, n, n.next, n.prev);
        if (g->free_head == none) {
            unlist_erased(g);
        }
    }

    // Mark live slot i erased, merging it with neighbouring gaps.
    void skip_slot(group* g, std::size_t i) noexcept;

    // Construct an element in block g's first free gap.
    template <class... Args>
    iterator emplace_into_run(group* g, Args&&... args);

    // Turn the tail block's unused slots into a reusable gap (for splice).
    void seal_tail() noexcept;

    // ---- Block lists ----------------------------------------------------------------------------
    void link_back(group* g) noexcept {
        g->prev = tail_;
        g->next = nullptr;
        std::size_t number = tail_ ? std::size_t(tail_->number) + 1 : 0;
        if (number > number_limit) {
            number = renumber();  // rare: numbers ran out
        }
        set_number(g, std::uint32_t(number));
        group_link& link = tail_ ? tail_->next : head_;
        link = g;
        tail_ = g;
        ++blocks_;
    }
    // Block numbers only grow as blocks are appended. When they would pass
    // number_limit, number the list afresh from 0 and return the next free
    // number: O(blocks), at most once per ~4 billion appended blocks.
#ifdef MMJ_HIVE_SKIPFIELD_NUMBER_LIMIT  // testing only: force early renumbering
    static constexpr std::size_t number_limit = MMJ_HIVE_SKIPFIELD_NUMBER_LIMIT;
#else
    static constexpr std::size_t number_limit = std::numeric_limits<std::uint32_t>::max();
#endif
    std::size_t renumber() noexcept {
        std::size_t k = 0;
        for (group* h = head_; h; h = h->next) {
            set_number(h, std::uint32_t(k++));
        }
        return k;
    }
    // Remove g from the block list. At either end of the list, the hive's own
    // head_ or tail_ pointer is the link to update.
    void unlink(group* g) noexcept {
        group_link& from_before = g->prev ? g->prev->next : head_;
        group_link& from_after = g->next ? g->next->prev : tail_;
        from_before = g->next;
        from_after = g->prev;
        --blocks_;
    }
    void list_erased(group* g) noexcept {
        g->prev_erased = nullptr;
        g->next_erased = erased_;
        if (erased_) {
            erased_->prev_erased = g;
        }
        erased_ = g;
    }
    void unlist_erased(group* g) noexcept {
        group_link& from_before = g->prev_erased ? g->prev_erased->next_erased : erased_;
        from_before = g->next_erased;
        if (g->next_erased) {
            g->next_erased->prev_erased = g->prev_erased;
        }
    }
    // Reset an empty block to its just-allocated state and put it on the
    // reserved list.
    void push_reserved(group* g) noexcept {
        reset(g);
        g->prev = nullptr;
        g->prev_erased = nullptr;
        g->next_erased = nullptr;
        g->next = reserved_;
        reserved_ = g;
    }
    template <class Pred>
    void drop_reserved_if(Pred pred) noexcept {
        for (group_link* p = &reserved_; *p;) {
            group* g = *p;
            if (pred(g)) {
                *p = g->next;
                deallocate_group(g);
            } else {
                p = &g->next;
            }
        }
    }

    // ---- Allocation -----------------------------------------------------------------------------
    group* allocate_group(size_type cap) { return allocate_group(cap, limits_.max); }

    // Allocate a block for cap elements (up to cmax_in with leftover room).
    group* allocate_group(size_type cap, size_type cmax_in);

    // Free a block's storage and its header.
    void deallocate_group(group* g) noexcept;

    void steal(hive_skipfield& o) noexcept {
        head_ = std::exchange(o.head_, nullptr);
        tail_ = std::exchange(o.tail_, nullptr);
        blocks_ = std::exchange(o.blocks_, 0);
        erased_ = std::exchange(o.erased_, nullptr);
        reserved_ = std::exchange(o.reserved_, nullptr);
        size_ = std::exchange(o.size_, 0);
        capacity_ = std::exchange(o.capacity_, 0);
        limits_ = o.limits_;
    }

    void release() noexcept {
        clear();
        trim_capacity();
    }
};

// =================================== OUT-OF-CLASS DEFINITIONS ====================================
//
// The longer private member functions, defined here so the class body reads as
// an overview.

// Move every element into fresh, compact storage with limits `l`. With
// only_if_smaller, give up (before moving anything) unless capacity shrinks.
template <class T, class Allocator>
void hive_skipfield<T, Allocator>::rebuild(hive_limits l, bool only_if_smaller) {
    hive_skipfield tmp(l, alloc_);
    tmp.reserve_blocks(size_, true);  // compacting: no bonus capacity
    if (only_if_smaller && tmp.capacity_ >= capacity_) {
        return;
    }
    for (T& x : *this) {
        tmp.emplace(std::move_if_noexcept(x));
    }
    swap(tmp);
}

// tight: blocks take exactly the capacity asked for, never leftover bonus slots.
template <class T, class Allocator>
void hive_skipfield<T, Allocator>::reserve_blocks(size_type n, bool tight) {
    if (n <= capacity_) {
        return;
    }
    const size_type most = max_size();
    while (capacity_ < n) {
        const detail::reserve_step step = detail::next_reserve_step(capacity_, n, limits_);
        if (n > most || step.total > most) {
            throw std::length_error("hive_skipfield::reserve: capacity would exceed max_size()");
        }
        // Bonus slots may fill the block up to limits_.max, but never past max_size().
        const size_type room = most - (step.total - step.block);
        const size_type c = step.block;
        push_reserved(allocate_group(c, tight ? c : std::min<size_type>(limits_.max, room)));
    }
}

// Mark live slot i erased, merging it with neighbouring runs.
//   left  = length of a run ending at i - 1 (0 if that slot is live or i == 0)
//   right = length of a run starting at i + 1 (0 if live or at `last`)
// The merged run [i - left, i + right] gets its length at both ends. Then
// the free list (a run is "listed" unless it is a lone dead slot):
//   left listed,  right listed   drop the right run; the left run's key stands
//   left listed,  right not      nothing to do; the left run's key stands
//   left not,     right listed   move the right run's node to i, now the
//                                merged run's first erased slot
//   neither listed               push a new run keyed at i
template <class T, class Allocator>
void hive_skipfield<T, Allocator>::skip_slot(group* g, std::size_t i) noexcept {
    const rskip s = g->skip;

    // A nonzero counter just before i ends a gap; just after i, starts one.
    // The tail gap after `last` is never merged: it is not an erased run.
    const std::size_t left = i ? s[i - 1] : 0;
    const std::size_t right = i + 1 < g->last ? s[i + 1] : 0;

    // The merged gap runs from i - left to i + right; record its length at
    // both ends.
    const skip_t len = skip_t(left + 1 + right);
    s[i - left] = len;
    s[i + right] = len;
    s[i] = len;  // inside the run when both neighbours are gaps: keeps "0 means live" exact

    const bool in_l = listed(g, i - left, left);
    const bool in_r = listed(g, i + 1, right);
    if (in_l) {
        if (in_r) {
            drop_run(g, node(g, key(g, i + 1)));  // left run's key stays
        }
    } else if (in_r) {
        move_run(g, node(g, key(g, i + 1)), i);  // i is now the first erased slot
    } else {
        push_run(g, i);
    }
}

// Construct into g's first free run. Its key k is the run's first erased
// slot; the run itself is [start, end), where start = k - 1 if a dead slot
// sits just before k (it belongs to the same run), else k. After taking k:
//   * a dead slot in front of k is left as a lone run of length 1, unlisted;
//   * the remainder [k + 1, end), if any, becomes a run with its length at
//     both ends. Its node moves to the remainder's own key, or is dropped if
//     the remainder is just a lone dead slot.
// If k lies in space sealed by splice, its governing marker may not exist
// yet, so write it. The free-list node stored in slot k is saved before
// construction and restored if T's constructor throws.
template <class T, class Allocator>
template <class... Args>
typename hive_skipfield<T, Allocator>::iterator hive_skipfield<T, Allocator>::emplace_into_run(
    group* g, Args&&... args) {
    const rskip s = g->skip;
    const std::size_t k = g->free_head;  // the slot we will fill
    const free_node n = node(g, k);      // its free-list links, saved
    const std::size_t start = (k && dead(g, k - 1)) ? k - 1 : k;
    const std::size_t end = start + s[start];  // one past the run

    // Constructing overwrites the links stored in slot k; restore them if
    // the constructor throws.
    try {
        construct(g, k, std::forward<Args>(args)...);
    } catch (...) {
        put_node(g, k, n);
        throw;
    }

    // In space sealed by splice, markers were not written in advance.
    // Boundary 0 needs nothing: its marker (U's root, L's m0 marker) always
    // exists.
    if (k >= g->sealed_from) {
        const std::size_t b = boundary_below(g, k);
        if (b) {
            write_marker(g, b);
        }
    }

    // A dead slot in front of k stays behind as a gap of one.
    if (start < k) {
        s[start] = 1;
    }

    // What is left of the run after k, if anything, becomes its own gap.
    const std::size_t len = end - k - 1;
    if (len != 0) {
        s[k + 1] = skip_t(len);
        s[end - 1] = skip_t(len);
        if (listed(g, k + 1, len)) {
            move_run(g, n, key(g, k + 1));
        } else {
            drop_run(g, n);  // only a lone dead slot is left
        }
    } else {
        drop_run(g, n);
    }

    s[k] = 0;  // slot k now holds an element
    ++g->size;
    ++size_;
    return {g, k};
}

// splice: once another block is linked after the tail, appends no longer
// reach the tail's unused slots [last, n). Turn them into an erased run
// (merged with a run ending at last - 1, if any) so inserts can reuse
// them, and record sealed_from so their markers are written on reuse
// instead of now.
template <class T, class Allocator>
void hive_skipfield<T, Allocator>::seal_tail() noexcept {
    group* g = tail_;
    const std::size_t from = g->last;  // first unused slot
    const std::size_t end = g->n;      // one past the last real slot
    g->sealed_from = skip_t(from);     // markers past here are written when slots are reused

    // The unused slots join any gap ending just before them.
    const std::size_t left = g->skip[from - 1];
    const skip_t len = skip_t(left + end - from);
    g->skip[from - left] = len;
    g->skip[end - 1] = len;

    // If that gap was already listed, its node stands; otherwise list the
    // new gap.
    if (!listed(g, from - left, left)) {
        push_run(g, key(g, from));
    }

    // Every slot now counts as used; the tail gap is just the phantom slot n.
    g->last = g->n;
    g->skip[end] = tail_len(g);
}

// Allocate a block for `cap` elements: its header separately, then storage,
// then let block_base::format lay it out.
// Headers stay separate so walks along the block list (advance, distance,
// splice, clear) touch compact memory rather than one far-apart block each.
// First request exactly what layout U needs, with no alignment slack, and
// take the best layout that fits wherever that memory landed; keep it if
// it holds at least 7/8 of cap (and limits.min), so a block never ends up
// much smaller than its allocation. Otherwise free it and request enough slack
// that either layout is guaranteed to reach cap. Leftover room becomes
// extra capacity, up to cmax; compaction passes cmax == cap and goes
// straight to the slack request, so it gets exactly cap.
template <class T, class Allocator>
auto hive_skipfield<T, Allocator>::allocate_group(size_type cap, size_type cmax_in) -> group* {
    const std::size_t want = up_index_of_rank(cap - 1) + 1;  // U-layout slots for cap
    const std::size_t exact = OU + want * S + below_u(want);
    const std::size_t cmax = std::max<std::size_t>(cap, cmax_in);
    const std::size_t enough = std::max<std::size_t>({limits_.min, 1, cap - cap / 8});

    group_alloc ga(alloc_);
    unit_alloc ua(alloc_);
    void* header = std::to_address(group_traits::allocate(ga, 1));
    unit* raw = nullptr;
    std::size_t units = 0;
    layout L;
    try {
        // No slack first; the retry has enough for either form to reach cap.
        // Its slack covers the worst alignment (M - 1 bytes before the first
        // boundary) plus layout L's extra phantom slots and counters.
        // Compaction (cmax == cap) wants exactly cap, so it starts with the retry.
        const std::size_t attempts[] = {exact, exact + (M - 1) + (PH + 4) * S + 2 * PH};
        for (std::size_t bytes : attempts) {
            if (cmax_in == cap && bytes == attempts[0]) {
                continue;
            }
            units = (bytes + sizeof(unit) - 1) / sizeof(unit);
            raw = std::to_address(unit_traits::allocate(ua, units));
            L = plan(reinterpret_cast<std::uintptr_t>(raw), units * sizeof(unit), cmax);
            if (L.cap >= enough || bytes == attempts[1]) {
                break;
            }
            unit_traits::deallocate(
                ua, std::pointer_traits<typename unit_traits::pointer>::pointer_to(*raw), units);
        }
    } catch (...) {
        group_traits::deallocate(
            ga, std::pointer_traits<typename group_traits::pointer>::pointer_to(
                    *static_cast<group*>(header)), 1);
        throw;
    }

    group* g = format(header, L, raw, units);
    capacity_ += L.cap;
    return g;
}

template <class T, class Allocator>
void hive_skipfield<T, Allocator>::deallocate_group(group* g) noexcept {
    unit_alloc ua(alloc_);
    capacity_ -= g->capacity;
    unit* raw = g->raw;
    std::size_t units = g->raw_units;
    unit_traits::deallocate(
        ua, std::pointer_traits<typename unit_traits::pointer>::pointer_to(*raw), units);
    group_alloc ga(alloc_);
    group_traits::deallocate(
        ga, std::pointer_traits<typename group_traits::pointer>::pointer_to(*g), 1);
}

// ---- Free functions -----------------------------------------------------------------------------
///
/// @brief Exchanges the contents of two hives, as `a.swap(b)`.
/// @tparam T The element type.
/// @tparam A The allocator type.
/// @param a The first hive.
/// @param b The second hive.
template <class T, class A>
void swap(hive_skipfield<T, A>& a, hive_skipfield<T, A>& b) noexcept(noexcept(a.swap(b))) {
    a.swap(b);
}

///
/// @brief Erases every element for which `pred` returns true, as std::erase_if. Linear in size().
/// @tparam T The element type.
/// @tparam A The allocator type.
/// @tparam Pred A predicate on `const T&`.
/// @param c The hive.
/// @param pred Returns true for the elements to erase.
/// @return The number of elements erased.
template <class T, class A, class Pred>
typename hive_skipfield<T, A>::size_type erase_if(hive_skipfield<T, A>& c, Pred pred) {
    const auto before = c.size();
    [[maybe_unused]] decltype(c.size()) erased = 0;
    for (auto it = c.begin(); it != c.end();) {
        const bool erase_it = pred(*it);
        assert(c.size() == before - erased &&
               "erase_if(h, pred): pred must not insert into or erase from h");
        if (erase_it) {
            it = c.erase(it);
            ++erased;
        } else {
            ++it;
        }
    }
    return before - c.size();
}

///
/// @brief Erases every element equal to `value`, as std::erase. Linear in size().
/// @tparam T The element type.
/// @tparam A The allocator type.
/// @tparam U The type of the value compared with.
/// @param c The hive.
/// @param value The value to erase.
/// @return The number of elements erased.
template <class T, class A, class U = T>
typename hive_skipfield<T, A>::size_type erase(hive_skipfield<T, A>& c, const U& value) {
    return erase_if(c, [&](const T& e) -> bool { return e == value; });
}

// ---- Deduction guides ---------------------------------------------------------------------------
/// @brief Deduces the element type from an iterator pair: `hive_skipfield(first, last)` holds `std::iter_value_t<It>`.
/// @tparam It The input iterator type.
/// @tparam A The allocator type.
template <std::input_iterator It, class A = std::allocator<std::iter_value_t<It>>>
hive_skipfield(It, It, A = A()) -> hive_skipfield<std::iter_value_t<It>, A>;

/// @brief Deduces the element type from an iterator pair: `hive_skipfield(first, last)` holds `std::iter_value_t<It>`.
/// @tparam It The input iterator type.
/// @tparam A The allocator type.
template <std::input_iterator It, class A = std::allocator<std::iter_value_t<It>>>
hive_skipfield(It, It, hive_limits, A = A()) -> hive_skipfield<std::iter_value_t<It>, A>;

/// @brief Deduces the element type from a range: `hive_skipfield(from_range, rg)` holds `std::ranges::range_value_t<R>`.
/// @tparam R The input range type.
/// @tparam A The allocator type.
template <std::ranges::input_range R, class A = std::allocator<std::ranges::range_value_t<R>>>
hive_skipfield(from_range_t, R&&, A = A()) -> hive_skipfield<std::ranges::range_value_t<R>, A>;

/// @brief Deduces the element type from a range: `hive_skipfield(from_range, rg)` holds `std::ranges::range_value_t<R>`.
/// @tparam R The input range type.
/// @tparam A The allocator type.
template <std::ranges::input_range R, class A = std::allocator<std::ranges::range_value_t<R>>>
hive_skipfield(from_range_t, R&&, hive_limits, A = A()) -> hive_skipfield<std::ranges::range_value_t<R>, A>;

}  // namespace mmj::containers::detail
