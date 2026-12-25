// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// hive/detail/bitmap/container.hpp — detail::hive_bitmap, the implementation behind
// hive<T> (the default layout): C++26 std::hive with a bitmap per block and
// O(1) get_iterator() (namespace mmj::containers::detail).
//
// Use it through hive.hpp, which also explains how it compares with
// hive_skipfield; hive/simple.hpp is the simple reference. Same interface as
// both.
//
// Where the code is (in this folder)
//
//   block.hpp      one block: slots, the live and free bitmaps with their
//                  summary words, dead slots and markers, layout planning
//   iterator.hpp   the cached-word iterator: ++, --, advance(), distance(),
//                  ordering
//   container.hpp  this file, what involves the whole hive: block lists, insert
//                  and erase, splice(), sort(), allocation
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
// SYNOPSIS
//   class hive_bitmap<T, Allocator>        the container (std::hive interface)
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
//       free_                              active blocks with a usable free slot
//       reserved_                          empty blocks kept for reuse
//       size_, blocks_, capacity_          element, active block and slot counts
//       limits_, alloc_                    block capacity limits; the allocator
//
//     == PUBLIC INTERFACE ==
//
//     -- Construct, assign, destroy
//       hive_bitmap(...)                   default, (n), (n, v), (first, last), from_range,
//                                          initializer_list, copy, move; each also with limits
//       ~hive_bitmap()                     destroys the elements and frees every block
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
//
//     -- Bulk insertion
//       make_room(n)                       reserve for n more, growing as emplace() does
//       insert_n(n, src)                   insert n elements from src: every counted bulk insert
//       copy_source                        another hive's elements, read a run at a time
//       fill_block(g, n, src)              fill g's free slots, a bitmap word at a time
//       mark_word_live(g, w, made)         record the elements made in one bitmap word
//
//     -- Elements
//       emplace_into_new_block(args...)    emplace's slow path: start a block at the back
//       element(g, i)                      the element in slot i of g
//       for_each_slot(g, f)                f(i) for each live slot of g
//       destroy_all(g)                     destroy every element of g
//
//     -- Block lists
//       link_back(g), unlink(g)            add to / remove from the active list
//       list_free(g), unlist_free(g)       add to / remove from free_
//       erase_slot(g, i)                   destroy slot i; retire g if it empties
//       erase_if_impl(pred)                erase_if over each block's bitmap words
//       push_reserved(g)                   reset an empty block and keep it for reuse
//       drop_reserved_if(pred)             free reserved blocks that match pred
//
//     -- Allocation
//       fancy(p)                           the allocator's pointer for a raw address
//       allocate_group(cap, cmax)          allocate and format a block
//       deallocate_group(g)                free a block
//       steal(o)                           take o's blocks (move construct and assign)
//       release()                          clear and free every block
//
//   -- Free functions
//     swap(a, b)                           a.swap(b)
//     erase_if(h, pred), erase(h, v)       erase matching elements; return the count
//
//   -- Deduction guides                    from iterators or a range, with or without limits
//
// INVARIANTS
//   * every active block has size > 0
//   * an active block is in the free list exactly when free_summary != 0
//   * block numbers increase along the active list (iterator ordering)
//
/// @file
/// @brief The hive_bitmap container: the default layout of hive. Include mmj/containers/hive.hpp.
#pragma once

#include <cassert>
#include <algorithm>
#include <array>
#include <bit>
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
#include <version>

#include "../common.hpp"

#include "block.hpp"
#include "iterator.hpp"

namespace mmj::containers::detail {

/// @brief C++26 std::hive with a live bitmap and a free bitmap per block, and O(1) get_iterator(): the default layout of hive.
///
/// Use it as `hive<T>` or `hive<T, Allocator>` (hive.hpp). Each block has a live bitmap and a
/// free bitmap with a 64-bit summary word each, so finding the next element or a free slot is
/// at most two bit scans; blocks hold up to 4,096 slots. A marker every marker_spacing() bytes
/// leads from an element's address to its block, so get_iterator() is one memory read.
///
/// The best all-round layout: the least memory for large hives, the fastest refilling of erased
/// slots, and scattered iteration as fast as any. Iterators are 24 bytes.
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
/// @see hive, hive_skipfield, hive_simple
template <class T, class Allocator = std::allocator<T>>
class hive_bitmap : private bitmap::block<T, detail::storage_for<Allocator>> {
    // Fancy-pointer allocators (such as offset pointers into shared memory)
    // are supported: links kept in memory use the allocator's pointer type,
    // markers hold self-relative offsets, and the marker spacing is capped at
    // hive_relocation_granularity<Allocator> (hive/detail/link.hpp, hive/detail/common.hpp).

    // ---- Block helpers and allocator types ------------------------------------------------------
    // The block's types, geometry and helpers (block.hpp),
    // by their short names.
    using storage = detail::storage_for<Allocator>;
    using block_base = bitmap::block<T, storage>;
    using block_base::clear_live;
    using block_base::first_live;
    using block_base::format;
    using block_base::HARD_MAX;
    using block_base::header_at;
    using block_base::low_bits;
    using block_base::lowest_bit;
    using block_base::M;
    using block_base::mark_live;
    using block_base::plan;
    using block_base::reset_bits;
    using block_base::S;
    using block_base::slots_for;
    using block_base::take_lowest_free;
    using block_base::UNIT;
    using block_base::usable;
    using block_base::WORD_BITS;
    using block_base::word_count;
    using typename block_base::group;
    using typename block_base::layout;
    using typename block_base::slot;
    using typename block_base::unit;
    using typename block_base::word_t;

    using alloc_traits = std::allocator_traits<Allocator>;
    using group_alloc = typename alloc_traits::template rebind_alloc<group>;
    using unit_alloc = typename alloc_traits::template rebind_alloc<unit>;
    using group_traits = std::allocator_traits<group_alloc>;
    using unit_traits = std::allocator_traits<unit_alloc>;

    template <bool C>
    using basic_iterator =
        bitmap::hive_iterator<T, typename alloc_traits::difference_type, C, storage>;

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
    static constexpr hive_limits block_capacity_hard_limits() noexcept { return {1, HARD_MAX}; }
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
        constexpr std::size_t max = std::clamp<std::size_t>(fit, 1, HARD_MAX);
        return {std::min<std::size_t>(8, max), max};
    }

private:
    // ---- Data members ---------------------------------------------------------------------------
    using group_link = typename block_base::template stored<group>;
    group_link head_ = nullptr;
    group_link tail_ = nullptr;
    group_link free_ = nullptr;      // active blocks with a usable free slot
    group_link reserved_ = nullptr;  // empty blocks kept for reuse
    size_type size_ = 0;
    size_type blocks_ = 0;  // active blocks, for blocks().size()
    size_type capacity_ = 0;
    hive_limits limits_ = block_capacity_default_limits();
    MMJ_NO_UNIQUE_ADDRESS Allocator alloc_;

    // =================== PUBLIC INTERFACE: std::hive, in the standard's order ====================
public:
    // ---- Construct, assign, destroy -------------------------------------------------------------
    /// @brief An empty hive with a default-constructed allocator and the default limits. Allocates nothing.
    constexpr hive_bitmap() noexcept(noexcept(Allocator())) : hive_bitmap(Allocator()) {}
    /// @brief An empty hive using allocator `a`. Allocates nothing.
    /// @param a The allocator.
    constexpr explicit hive_bitmap(const Allocator& a) noexcept : alloc_(a) {}
    /// @brief An empty hive with block capacity limits `l`. Allocates nothing.
    /// @param l Block capacity limits for this hive. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    constexpr explicit hive_bitmap(hive_limits l) : hive_bitmap(l, Allocator()) {}
    /// @brief An empty hive with block capacity limits `l` and allocator `a`.
    /// @param l Block capacity limits for this hive. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    /// @param a The allocator.
    constexpr hive_bitmap(hive_limits l, const Allocator& a) : limits_(checked(l)), alloc_(a) {}

    /// @brief A hive of `n` value-initialised elements. Linear in `n`.
    /// @param n The number of elements.
    /// @param a The allocator.
    explicit hive_bitmap(size_type n, const Allocator& a = Allocator())
        : hive_bitmap(n, block_capacity_default_limits(), a) {}
    /// @brief A hive of `n` value-initialised elements, with block capacity limits `l`. Linear in `n`.
    /// @param n The number of elements.
    /// @param l Block capacity limits for this hive. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    /// @param a The allocator.
    hive_bitmap(size_type n, hive_limits l, const Allocator& a = Allocator())
        : hive_bitmap(l, a) {
        insert_n(n, detail::default_source{});
    }
    /// @brief A hive of `n` copies of `v`. Linear in `n`.
    /// @param n The number of elements.
    /// @param v The value to copy.
    /// @param a The allocator.
    hive_bitmap(size_type n, const T& v, const Allocator& a = Allocator())
        : hive_bitmap(n, v, block_capacity_default_limits(), a) {}
    /// @brief A hive of `n` copies of `v`, with block capacity limits `l`. Linear in `n`.
    /// @param n The number of elements.
    /// @param v The value to copy.
    /// @param l Block capacity limits for this hive. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    /// @param a The allocator.
    hive_bitmap(size_type n, const T& v, hive_limits l, const Allocator& a = Allocator())
        : hive_bitmap(l, a) {
        insert(n, v);
    }

    /// @brief A hive holding a copy of each element of `[first, last)`. Linear in their number.
    /// @tparam It An input iterator whose value converts to `T`.
    /// @param first The first element to copy.
    /// @param last The end of the elements to copy.
    /// @param a The allocator.
    template <std::input_iterator It>
    hive_bitmap(It first, It last, const Allocator& a = Allocator())
        : hive_bitmap(first, last, block_capacity_default_limits(), a) {}
    /// @brief A hive holding a copy of each element of `[first, last)`, with block capacity limits `l`.
    /// @tparam It An input iterator whose value converts to `T`.
    /// @param first The first element to copy.
    /// @param last The end of the elements to copy.
    /// @param l Block capacity limits for this hive. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    /// @param a The allocator.
    template <std::input_iterator It>
    hive_bitmap(It first, It last, hive_limits l, const Allocator& a = Allocator())
        : hive_bitmap(l, a) {
        insert(first, last);
    }

    /// @brief A hive holding each element of range `rg`, as `std::hive(std::from_range, rg)`. Linear in its size.
    /// @tparam R An input range whose reference type converts to `T`.
    /// @param rg The elements to insert.
    /// @param a The allocator.
    template <detail::compatible_range<T> R>
    hive_bitmap(from_range_t, R&& rg, const Allocator& a = Allocator())
        : hive_bitmap(from_range, std::forward<R>(rg), block_capacity_default_limits(), a) {}
    /// @brief A hive holding each element of range `rg`, with block capacity limits `l`.
    /// @tparam R An input range whose reference type converts to `T`.
    /// @param rg The elements to insert.
    /// @param l Block capacity limits for this hive. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    /// @param a The allocator.
    template <detail::compatible_range<T> R>
    hive_bitmap(from_range_t, R&& rg, hive_limits l, const Allocator& a = Allocator())
        : hive_bitmap(l, a) {
        insert_range(std::forward<R>(rg));
    }

    /// @brief A hive holding a copy of each element of `il`.
    /// @param il The elements to copy.
    /// @param a The allocator.
    hive_bitmap(std::initializer_list<T> il, const Allocator& a = Allocator())
        : hive_bitmap(il, block_capacity_default_limits(), a) {}
    /// @brief A hive holding a copy of each element of `il`, with block capacity limits `l`.
    /// @param il The elements to copy.
    /// @param l Block capacity limits for this hive. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    /// @param a The allocator.
    hive_bitmap(std::initializer_list<T> il, hive_limits l,
                         const Allocator& a = Allocator())
        : hive_bitmap(l, a) {
        insert_range(il);
    }

    /// @brief A copy of `o`, with `o`'s limits and an allocator from `select_on_container_copy_construction`. Linear in `o.size()`.
    ///
    /// The copy is compact: its blocks are new, so the order of elements is kept but erased slots are not.
    /// @param o The hive to copy.
    hive_bitmap(const hive_bitmap& o)
        : hive_bitmap(o, alloc_traits::select_on_container_copy_construction(o.alloc_)) {}
    /// @brief A copy of `o` using allocator `a`. Linear in `o.size()`.
    /// @param o The hive to copy.
    /// @param a The allocator.
    hive_bitmap(const hive_bitmap& o, const std::type_identity_t<Allocator>& a)
        : hive_bitmap(o.limits_, a) {
        insert_n(o.size_, copy_source(o));
    }
    /// @brief Takes `o`'s blocks, elements and limits in O(1); `o` is left empty.
    ///
    /// Pointers, references and iterators to `o`'s elements stay valid and now refer into this hive.
    /// @param o The hive to move from.
    hive_bitmap(hive_bitmap&& o) noexcept
        : limits_(o.limits_), alloc_(std::move(o.alloc_)) {
        steal(o);
    }
    /// @brief Moves `o` into a hive using allocator `a`.
    ///
    /// O(1) if `a == o.get_allocator()`, taking `o`'s blocks; otherwise each element is moved into new
    /// blocks, linear in `o.size()`. Either way `o` is empty afterwards.
    /// @param o The hive to move from.
    /// @param a The allocator.
    hive_bitmap(hive_bitmap&& o, const std::type_identity_t<Allocator>& a)
        : hive_bitmap(o.limits_, a) {
        if (alloc_ == o.alloc_) {
            steal(o);
        } else {
            insert(std::make_move_iterator(o.begin()), std::make_move_iterator(o.end()));
            o.clear();   // [hive.cons]: x.empty() is true afterwards
        }
    }

    /// @brief Destroys every element and frees every block. Linear in size() and the number of blocks.
    ~hive_bitmap() { release(); }

    /// @brief Replaces the contents with a copy of `o`'s elements. Linear in size() and `o.size()`.
    ///
    /// This hive keeps its own block capacity limits, as in std::hive. The allocator is copied if it
    /// propagates on copy assignment.
    /// @param o The hive to copy.
    /// @return `*this`.
    hive_bitmap& operator=(const hive_bitmap& o) {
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
        insert_n(o.size_, copy_source(o));
        return *this;
    }

    /// @brief Replaces the contents with `o`'s.
    ///
    /// O(1), taking `o`'s blocks, if the allocator propagates on move assignment or the two allocators
    /// are equal; otherwise each element is moved, keeping this hive's limits. `o` is empty afterwards.
    /// @param o The hive to move from.
    /// @return `*this`.
    hive_bitmap& operator=(hive_bitmap&& o) noexcept(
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
    hive_bitmap& operator=(std::initializer_list<T> il) {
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
    detail::hive_block_range<hive_bitmap, false> blocks() noexcept {  // EXTENSION
        return detail::hive_block_range<hive_bitmap, false>(this);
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
    detail::hive_block_range<hive_bitmap, true> blocks() const noexcept {  // EXTENSION
        return detail::hive_block_range<hive_bitmap, true>(this);
    }
    /// @brief The view of the block holding `*pos`, the same view blocks() gives for that block (extension). O(1).
    /// @param pos An iterator to an element of this hive.
    /// @pre `pos` is dereferenceable (not end()).
    /// @return The block's view.
    hive_block<iterator> block(const_iterator pos) noexcept {  // EXTENSION
        return detail::hive_block_range<hive_bitmap, false>::make(this, pos.group_);
    }
    /// @brief The view of the block holding `*pos`, the same view blocks() gives for that block (extension). O(1).
    /// @param pos An iterator to an element of this hive.
    /// @pre `pos` is dereferenceable (not end()).
    /// @return The block's view.
    hive_block<const_iterator> block(const_iterator pos) const noexcept {  // EXTENSION
        return detail::hive_block_range<hive_bitmap, true>::make(this, pos.group_);
    }
    /// @brief Calls `f(x)` for every element, in iteration order, and returns `f`, like std::for_each (extension).
    ///
    /// The same as `for (auto& x : *this) f(x)`, but each block is visited directly: the bitmap layout walks each block's bitmap words, about two to three times faster than iterating, with software prefetching in blocks over half full.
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
    /// The same as `for (auto& x : *this) f(x)`, but each block is visited directly: the bitmap layout walks each block's bitmap words, about two to three times faster than iterating, with software prefetching in blocks over half full.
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
        return std::min<size_type>(unit_traits::max_size(unit_alloc(alloc_)) / (S + 1),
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
    void reserve(size_type n) {
        if (n <= capacity_) {
            return;
        }
        const size_type most = max_size();
        while (capacity_ < n) {
            const detail::reserve_step step = detail::next_reserve_step(capacity_, n, limits_);
            if (n > most || step.total > most) {
                throw std::length_error("hive_bitmap::reserve: capacity would exceed max_size()");
            }
            // Bonus slots may fill the block up to limits_.max, but never past max_size().
            const size_type room = most - (step.total - step.block);
            push_reserved(allocate_group(step.block, std::min<size_type>(limits_.max, room)));
        }
    }

    /// @brief Frees the reserved blocks, then moves the elements into fresh compact blocks if that lowers capacity().
    ///
    /// The elements move only if compacting saves space, and then every pointer, reference and
    /// iterator is invalidated. Linear in size() when they move.
    void shrink_to_fit() {
        trim_capacity();
        // Capacity a compacted copy would have: full blocks plus one remainder block.
        size_type rem = size_ % limits_.max;
        size_type target = size_ - rem + (rem ? std::max<size_type>(rem, limits_.min) : 0);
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
    template <class... Args>
    iterator emplace(Args&&... args) {
        group* g = free_;
        if (!g) [[unlikely]] {
            return emplace_into_new_block(std::forward<Args>(args)...);
        }

        // The lowest free slot: the first word with room, then its lowest free bit.
        const std::size_t w = lowest_bit(g->free_summary);
        const word_t f = g->frees[w];
        const std::size_t i = w * WORD_BITS + lowest_bit(f);
        alloc_traits::construct(alloc_, reinterpret_cast<T*>(g->slots + i),
                                std::forward<Args>(args)...);
        if (take_lowest_free(g, w, f)) {
            unlist_free(g);  // block now full
        }
        ++g->size;
        ++size_;
        return {g->slots + i, g};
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
    iterator erase(const_iterator pos) {
        group* g = pos.group_;
        const std::size_t i = pos.index();
        if (g->size == 1) {  // erasing retires the block: the successor is the next block's first
            group* next = g->next;
            erase_slot(g, i);
            return next ? iterator(next->slots + first_live(next), next) : end();
        }
        iterator next(pos.slot_, g);
        ++next;  // bit i is still set here, so this is the ordinary successor
        erase_slot(g, i);
        return next;
    }

    /// @brief Destroys the elements of `[first, last)`. Linear in their number.
    /// @param first The first element to erase.
    /// @param last The end of the elements to erase.
    /// @pre `[first, last)` is a valid range of this hive.
    /// @return `last`, as an iterator.
    iterator erase(const_iterator first, const_iterator last) {
        // `last` stays valid unless it is end(), which may move when the tail block retires.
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
    void swap(hive_bitmap& o) noexcept(alloc_traits::propagate_on_container_swap::value ||
                                                alloc_traits::is_always_equal::value) {
        using std::swap;
        if constexpr (alloc_traits::propagate_on_container_swap::value) {
            swap(alloc_, o.alloc_);
        }
        swap(head_, o.head_);
        swap(blocks_, o.blocks_);
        swap(tail_, o.tail_);
        swap(free_, o.free_);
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
                destroy_all(g);
            }
            push_reserved(g);
            g = next;
        }
        head_ = nullptr;
        tail_ = nullptr;
        free_ = nullptr;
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
    void splice(hive_bitmap& x) {
        if (this == &x || !x.head_) {
            return;
        }
        for (group* g = x.head_; g; g = g->next) {
            if (!within(g->capacity, limits_)) {
                throw std::length_error(
                    "hive_bitmap::splice: source block capacity outside limits");
            }
        }

        // Renumber the incoming blocks to follow ours, and count their capacity.
        std::size_t number = tail_ ? tail_->number + 1 : 0;
        size_type moved = 0;
        for (group* g = x.head_; g; g = g->next) {
            g->number = number++;
            moved += g->capacity;
        }
        // Their free slots become ours. Markers need no change: they point to
        // the block headers, which move with the blocks.
        for (group* g = x.free_; g;) {
            group* next = g->next_free;
            list_free(g);
            g = next;
        }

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
        x.free_ = nullptr;
        x.size_ = 0;
        x.blocks_ = 0;
    }
    /// @brief As splice(HIVE&), for an rvalue.
    /// @param x The hive to take elements from.
    void splice(hive_bitmap&& x) { splice(x); }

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
        using ptr_alloc = typename alloc_traits::template rebind_alloc<T*>;
        using idx_alloc = typename alloc_traits::template rebind_alloc<size_type>;

        // Sort indices rather than elements: a throwing comparison leaves the hive untouched.
        std::vector<T*, ptr_alloc> at{ptr_alloc(alloc_)};
        at.reserve(size_);
        for (T& x : *this) {
            at.push_back(std::addressof(x));
        }
        std::vector<size_type, idx_alloc> from(size_, idx_alloc(alloc_));
        std::iota(from.begin(), from.end(), size_type(0));
        std::sort(from.begin(), from.end(),
                  [&](size_type a, size_type b) { return comp(*at[a], *at[b]); });

        // Apply the permutation in place, cycle by cycle: slot j receives the value at from[j].
        for (size_type i = 0; i < size_; ++i) {
            if (from[i] == i) {
                continue;
            }
            T tmp(std::move(*at[i]));
            size_type j = i;
            for (size_type k; (k = from[j]) != i; j = k) {
                *at[j] = std::move(*at[k]);
                from[j] = j;
            }
            *at[j] = std::move(tmp);
            from[j] = j;
        }
    }

    /// @brief The iterator for the element at address `p`. O(1): one memory read, however large the hive (stronger than C++26, which allows time linear in the number of blocks).
    /// @param p A pointer to an element of this hive.
    /// @pre `p` points to an element of this hive, as in std::hive.
    /// @return An iterator to that element.
    // O(1): round p down to its marker boundary and read the header pointer
    // stored just below it. p must point to an element of this hive.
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
        if (!head_) {
            return {};
        }
        return {head_->slots + first_live(head_), head_};
    }
#if MMJ_HIVE_EXTENSIONS
    template <class, bool> friend class detail::hive_block_range;
#endif
    // The first live element of active block g (an active block is never empty).
    template <bool C>
    basic_iterator<C> block_begin(group* g) const noexcept {
        return {g->slots + first_live(g), g};
    }
    template <bool C>
    basic_iterator<C> past_end() const noexcept {
        if (!tail_) {
            return {};
        }
        return {tail_->slots + tail_->n, tail_};
    }
    static iterator mutable_iter(const_iterator it) noexcept {
        return {it.slot_, it.group_};
    }  // empty cache

    template <bool C>
    static basic_iterator<C> find(const_pointer p) noexcept {
        const auto address = reinterpret_cast<std::uintptr_t>(std::to_address(p));
        slot* s = const_cast<slot*>(reinterpret_cast<const slot*>(std::to_address(p)));
        return {s, header_at(address)};
    }

    // ---- Limits and sizing ----------------------------------------------------------------------
    static bool within(std::size_t cap, hive_limits l) noexcept {
        return l.min <= cap && cap <= l.max;
    }
    static constexpr hive_limits checked(hive_limits l) {
        constexpr hive_limits hard = block_capacity_hard_limits();
        if (l.min > l.max || l.min < hard.min || l.max > hard.max) {
            throw std::length_error(
                "hive_bitmap: block capacity limits outside hard limits");
        }
        return l;
    }
    // Precondition: no active block lies outside `l`.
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
        hive_bitmap tmp(l, alloc_);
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
                    for_each_slot(g, [&](std::size_t i) {
                        tmp.emplace(std::move_if_noexcept(*element(g, i)));
                    });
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
    void give_reserved(hive_bitmap& to, Pred pred) noexcept {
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
            destroy_all(g);
        }
        if (g->free_summary != 0) {
            unlist_free(g);
        }
        unlink(g);
        size_ -= g->size;
        deallocate_group(g);
    }
    size_type next_capacity() const noexcept {
        return std::clamp<size_type>(size_, limits_.min, limits_.max);
    }

    // Move every element into fresh, compact storage with limits `l`.
    // Moves every element into blocks newly allocated under l. With only_if_smaller (from
    // shrink_to_fit), gives up before moving anything unless the new blocks hold less: block
    // capacities depend on where the allocator places them and on the markers, so the estimate
    // in shrink_to_fit can be wrong, and shrinking must never grow the hive.
    void rebuild(hive_limits l, bool only_if_smaller = false) {
        hive_bitmap tmp(l, alloc_);
        tmp.reserve(size_);
        if (only_if_smaller && tmp.capacity() >= capacity_) {
            return;
        }
        for (T& x : *this) {
            tmp.emplace(std::move_if_noexcept(x));
        }
        swap(tmp);  // same allocator, so only the contents move
    }

    // ---- Bulk insertion -------------------------------------------------------------------------
    // Reserve room for n more elements. Like emplace(), grows by at least next_capacity() slots,
    // so that many small bulk inserts do not each allocate a small block.
    void make_room(size_type n) {
        if (n <= capacity_ - size_) {
            return;
        }
        const size_type most = max_size();
        if (n > most - size_) {
            throw std::length_error("hive_bitmap: bulk insert would exceed max_size()");
        }
        const size_type grown = capacity_ + next_capacity();
        reserve(grown <= most ? std::max(size_ + n, grown) : size_ + n);
    }
    // Every bulk insertion with a known count: insert n elements from src (../common.hpp), into
    // the slots repeated emplace() calls would choose. emplace() starts each new block, and
    // fill_block() does the rest. If a constructor or src throws, the elements already made stay.
    template <class Source>
    void insert_n(size_type n, Source src) {
        make_room(n);
        while (n != 0) {
            // A block has free slots: fill as many of them as we need. Otherwise start a new block
            // with one element, and fill the rest of it next time round.
            if (free_) {
                n -= fill_block(free_, n, src);
            } else {
                src([&](auto&&... args) { emplace(std::forward<decltype(args)>(args)...); });
                --n;
            }
        }
    }
    // Hands out the elements of another hive one by one, in iteration order, for copying it whole.
    //
    // An iterator would look at the bitmap again for every element. This finds a run of
    // neighbouring live slots once, then just walks along it: in a full hive a run is about 60
    // elements long.
    class copy_source {
    public:
        // Start before the first block; the first call finds the first run.
        explicit copy_source(const hive_bitmap& o) noexcept : next_(o.head_) {}

        // Give the next element to put, and move on to the one after.
        template <class Put>
        void operator()(Put&& put) {
            // Reached the end of this run: find the next one.
            if (at_ == end_) {
                next_run();
            }
            put(*std::launder(reinterpret_cast<const T*>(at_)));
            ++at_;
        }

    private:
        // Find the next run of neighbouring live slots. Precondition: an element is left.
        void next_run() noexcept {
            // No live slots left in this bitmap word: go to the next word that has some.
            if (bits_ == 0) {
                // No such word left in this block: go to the next block. Every active block has
                // at least one element, so it has at least one such word.
                if (words_left_ == 0) {
                    g_ = next_;
                    next_ = g_->next;
                    words_left_ = g_->live_summary;
                }
                // Take the first word on the list, and cross it off (x & (x - 1) clears the
                // lowest set bit of x).
                w_ = lowest_bit(words_left_);
                words_left_ &= words_left_ - 1;
                bits_ = g_->words[w_];
            }

            // The run starts at the first live slot, and is as long as the row of 1s there.
            const std::size_t b = lowest_bit(bits_);
            const std::size_t run = std::countr_one(bits_ >> b);

            // Turn those bit positions into slot addresses to walk along.
            at_ = g_->slots + w_ * WORD_BITS + b;
            end_ = at_ + run;

            // Cross this run off, so that the next call finds the one after it.
            bits_ &= ~(low_bits(run) << b);
        }

        const slot* at_ = nullptr;   // the next element to hand out
        const slot* end_ = nullptr;  // the end of its run
        const group* g_ = nullptr;   // the block being read
        const group* next_;          // the block after it
        word_t words_left_ = 0;      // which bitmap words of g_ with live slots are still to read
        word_t bits_ = 0;            // which live slots of the current word are still to hand out
        std::size_t w_ = 0;          // the current word's index
    };

    // Fill block g's free slots, lowest first, with up to n elements from src. Returns how many
    // it made: fewer than n if the block fills up first.
    //
    // It works through the block one bitmap word (64 slots) at a time: read which slots are free,
    // construct elements in them, then mark them all live in one go. Within a word there are two
    // cases:
    //   * never-used space, as in a new block: long rows of free slots, filled row by row in a
    //     plain loop, which the compiler can turn into a block copy;
    //   * gaps left by erased elements: usually short and scattered, so filled one at a time.
    // Precondition: g has a free slot, and n > 0.
    template <class Source>
    size_type fill_block(group* g, size_type n, Source& src) {
        size_type left = n;  // elements still to insert

        // Construct an element in slot p.
        const auto put = [&](slot* p, auto&&... args) {
            alloc_traits::construct(alloc_, reinterpret_cast<T*>(p),
                                    std::forward<decltype(args)>(args)...);
        };

        do {
            // The first bitmap word with a free slot, and the address of that word's first slot.
            const std::size_t w = lowest_bit(g->free_summary);
            slot* const first = g->slots + w * WORD_BITS;

            word_t todo = g->frees[w];  // this word's free slots, one bit each, still to fill
            word_t made = 0;            // the slots filled so far, one bit each

            // The row being filled is [start, at) so far. It joins `made` when it is complete, so
            // that the loop below only has to move a pointer. If a constructor throws half way,
            // these say how far it got.
            slot* start = first;
            slot* at = first;

            try {
                // Is every slot above the first free one also unused? Then this is new space.
                if (g->words[w] >> lowest_bit(todo) == 0) {
                    do {
                        // The next row of free slots: where it starts, and how long it is (or
                        // how much of it we need). Rows end at the slots that hold markers.
                        const std::size_t b = lowest_bit(todo);
                        const std::size_t run =
                            std::min<size_type>(std::countr_one(todo >> b), left);

                        // Construct an element in each slot of the row.
                        start = at = first + b;
                        for (slot* const end = start + run; at != end;) {
                            src([&](auto&&... args) {
                                put(at, std::forward<decltype(args)>(args)...);
                                ++at;
                            });
                        }

                        // Row complete: note its slots as filled, and cross them off.
                        const word_t bits = low_bits(run) << b;
                        made |= bits;
                        todo &= ~bits;
                        left -= run;
                    } while (todo != 0 && left != 0);
                } else {
                    // Some slots above are in use, so these are gaps: fill one slot at a time.
                    do {
                        src([&](auto&&... args) {
                            // Construct in the lowest free slot, then note it as filled
                            // (x & (~x + 1) is the lowest set bit of x).
                            put(first + lowest_bit(todo),
                                std::forward<decltype(args)>(args)...);
                            made |= todo & (~todo + 1);
                        });
                        todo &= todo - 1;  // cross that slot off
                        --left;
                    } while (todo != 0 && left != 0);
                }
            } catch (...) {
                // A constructor or src threw. Keep the elements already made: add the part of the
                // row that was finished, mark everything made as live, and pass the error on.
                made |= low_bits(std::size_t(at - start)) << (start - first);
                if (made != 0) {
                    mark_word_live(g, w, made);
                }
                throw;
            }

            // This word is done: its new elements become part of the hive.
            mark_word_live(g, w, made);
        } while (left != 0 && g->free_summary != 0);  // until all inserted, or the block is full

        return n - left;
    }

    // Record that the slots in `made` (one bit each, at least one) of block g's bitmap word w now
    // hold elements.
    void mark_word_live(group* g, std::size_t w, word_t made) noexcept {
        // Mark the slots live, and note that this word has live slots.
        g->words[w] |= made;
        g->live_summary |= word_t(1) << w;

        // Count the new elements, in the block and in the hive.
        const std::size_t count = std::popcount(made);
        g->size = std::uint16_t(g->size + count);
        size_ += count;

        // The slots are no longer free. If that was the word's last free slot, note that; if it
        // was the block's last one, take the block off the list of blocks with room.
        if ((g->frees[w] &= ~made) == 0) {
            g->free_summary &= ~(word_t(1) << w);
            if (g->free_summary == 0) {
                unlist_free(g);
            }
        }
    }

    // ---- Elements -------------------------------------------------------------------------------
    // No block has room: start a new one at the back, reusing a reserved
    // block before allocating. Kept out of line so emplace stays small.
    template <class... Args>
    MMJ_NOINLINE iterator emplace_into_new_block(Args&&... args) {
        const bool fresh = !reserved_;
        group* g =
            fresh ? allocate_group(next_capacity(), limits_.max) : static_cast<group*>(reserved_);
        const std::size_t w = std::countr_zero(g->free_summary);
        const std::size_t i = w * WORD_BITS + std::countr_zero(g->frees[w]);
        try {
            alloc_traits::construct(alloc_, reinterpret_cast<T*>(g->slots + i),
                                    std::forward<Args>(args)...);
        } catch (...) {
            if (fresh) {
                deallocate_group(g);
            }
            throw;
        }
        if (!fresh) {
            reserved_ = g->next;
        }
        link_back(g);
        list_free(g);
        mark_live(g, i);
        if (g->free_summary == 0) {
            unlist_free(g);  // a one-slot block is full at once
        }
        ++g->size;
        ++size_;
        return {g->slots + i, g};
    }
    static T* element(group* g, std::size_t i) noexcept {
        return std::launder(reinterpret_cast<T*>(g->slots + i));
    }
    // Call f(i) for each live slot i of g, in slot order.
    template <class F>
    static void for_each_slot(group* g, F&& f) {
        for (std::size_t w = 0; w * WORD_BITS < g->n; ++w) {
            for (word_t bits = g->words[w]; bits != 0; bits &= bits - 1) {
                f(w * WORD_BITS + std::countr_zero(bits));
            }
        }
    }
    void destroy_all(group* g) noexcept {
        for_each_slot(g, [&](std::size_t i) { alloc_traits::destroy(alloc_, element(g, i)); });
    }

    // ---- Block lists ----------------------------------------------------------------------------
    void link_back(group* g) noexcept {
        g->prev = tail_;
        g->next = nullptr;
        g->number = tail_ ? tail_->number + 1 : 0;
        group_link& link = tail_ ? tail_->next : head_;
        link = g;
        tail_ = g;
        ++blocks_;
    }
    void unlink(group* g) noexcept {
        // At either end of the list, the hive's own head_ or tail_ is the link.
        group_link& from_before = g->prev ? g->prev->next : head_;
        group_link& from_after = g->next ? g->next->prev : tail_;
        from_before = g->next;
        from_after = g->prev;
        --blocks_;
    }
    void list_free(group* g) noexcept {
        g->prev_free = nullptr;
        g->next_free = free_;
        if (free_) {
            free_->prev_free = g;
        }
        free_ = g;
    }
    void unlist_free(group* g) noexcept {
        group_link& link = g->prev_free ? g->prev_free->next_free : free_;
        link = g->next_free;
        if (g->next_free) {
            g->next_free->prev_free = g->prev_free;
        }
    }
    // Destroys the element in slot i of g and frees the slot; retires g if it empties.
    void erase_slot(group* g, std::size_t i) {
        alloc_traits::destroy(alloc_, element(g, i));
        --size_;
        if (--g->size == 0) {  // retire the now-empty block
            if (g->free_summary != 0) {
                unlist_free(g);
            }
            unlink(g);
            push_reserved(g);
            return;
        }
        const bool was_full = g->free_summary == 0;
        clear_live(g, i);
        if (was_full) {
            list_free(g);
        }
    }

    // erase_if(): walks each block's bitmap words, as for_each() does, and erases in place.
    // Reads a block's words from local copies and stops at its last element, so it never
    // looks at a block after erasing its last element retires it.
    template <class Pred>
    size_type erase_if_impl(Pred& pred) {
        const size_type before = size_;
        [[maybe_unused]] size_type erased = 0;
        for (group* g = head_; g;) {
            group* next = g->next;
            std::size_t left = g->size;
            word_t sum = g->live_summary;
            while (left != 0) {
                const std::size_t w = std::countr_zero(sum);
                sum &= sum - 1;
                word_t bits = g->words[w];
                while (bits != 0 && left != 0) {
                    const std::size_t i = w * WORD_BITS + std::countr_zero(bits);
                    bits &= bits - 1;
                    --left;
                    const bool erase_it = pred(*element(g, i));
                    assert(size_ == before - erased &&
                           "erase_if(h, pred): pred must not insert into or erase from h");
                    if (erase_it) {
                        erase_slot(g, i);
                        ++erased;
                    }
                }
            }
            g = next;
        }
        return before - size_;
    }
    template <class T2, class A2, class P2>
    friend typename hive_bitmap<T2, A2>::size_type erase_if(hive_bitmap<T2, A2>&, P2);

    void push_reserved(group* g) noexcept {
        reset_bits(g);
        g->size = 0;
        g->prev = nullptr;
        g->prev_free = nullptr;
        g->next_free = nullptr;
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
    // The allocator's pointer for an address it handed out (the identity for
    // raw pointers; pointer_to for fancy ones).
    template <class Traits, class U>
    static typename Traits::pointer fancy(U* p) noexcept {
        return std::pointer_traits<typename Traits::pointer>::pointer_to(*p);
    }
    // Allocate a block for `cap` usable slots (up to cmax if the memory allows).
    // First request exactly what an M-aligned allocation would need; keep it
    // if wherever it landed still holds 7/8 of cap (and limits.min). Otherwise
    // free it and request enough slack for the worst alignment.
    group* allocate_group(size_type cap, size_type cmax) {
        const std::size_t n = slots_for(cap);
        const std::size_t exact = sizeof(group*) + n * S + 2 * word_count(n) * sizeof(word_t) + 8;
        const std::size_t enough = std::max<std::size_t>({limits_.min, 1, cap - cap / 8});
        cmax = std::max<std::size_t>(cmax, cap);

        group_alloc ga(alloc_);
        unit_alloc ua(alloc_);
        group* header = std::to_address(group_traits::allocate(ga, 1));
        unit* raw = nullptr;
        std::size_t units = 0;
        layout L;
        try {
            const std::size_t attempts[] = {exact, exact + M + sizeof(group*)};
            for (std::size_t bytes : attempts) {
                units = (bytes + UNIT - 1) / UNIT;
                raw = std::to_address(unit_traits::allocate(ua, units));
                L = plan(reinterpret_cast<std::uintptr_t>(raw), units * UNIT, cmax);
                if (usable(L.n) >= enough || bytes == attempts[1]) {
                    break;
                }
                unit_traits::deallocate(ua, fancy<unit_traits>(raw), units);
            }
        } catch (...) {
            group_traits::deallocate(ga, fancy<group_traits>(header), 1);
            throw;
        }

        group* g = format(header, L, raw, units);
        capacity_ += g->capacity;
        return g;
    }
    void deallocate_group(group* g) noexcept {
        group_alloc ga(alloc_);
        unit_alloc ua(alloc_);
        capacity_ -= g->capacity;
        unit_traits::deallocate(ua, fancy<unit_traits>(static_cast<unit*>(g->raw)), g->units);
        group_traits::deallocate(ga, fancy<group_traits>(g), 1);
    }

    void steal(hive_bitmap& o) noexcept {
        head_ = std::exchange(o.head_, nullptr);
        tail_ = std::exchange(o.tail_, nullptr);
        blocks_ = std::exchange(o.blocks_, 0);
        free_ = std::exchange(o.free_, nullptr);
        reserved_ = std::exchange(o.reserved_, nullptr);
        size_ = std::exchange(o.size_, 0);
        capacity_ = std::exchange(o.capacity_, 0);
        limits_ = o.limits_;
    }

    // Destroy every element and free every block. The active blocks are freed directly, not
    // through clear(), which would first reset their bitmaps for reuse.
    void release() noexcept {
        for (group* g = head_; g;) {
            group* next = g->next;
            if constexpr (!std::is_trivially_destructible_v<T>) {
                destroy_all(g);
            }
            deallocate_group(g);
            g = next;
        }
        head_ = nullptr;
        tail_ = nullptr;
        free_ = nullptr;
        size_ = 0;
        blocks_ = 0;
        trim_capacity();
    }
};

// ---- Free functions -----------------------------------------------------------------------------
///
/// @brief Exchanges the contents of two hives, as `a.swap(b)`.
/// @tparam T The element type.
/// @tparam A The allocator type.
/// @param a The first hive.
/// @param b The second hive.
template <class T, class A>
void swap(hive_bitmap<T, A>& a,
          hive_bitmap<T, A>& b) noexcept(noexcept(a.swap(b))) {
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
typename hive_bitmap<T, A>::size_type erase_if(hive_bitmap<T, A>& c, Pred pred) {
    return c.erase_if_impl(pred);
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
typename hive_bitmap<T, A>::size_type erase(hive_bitmap<T, A>& c,
                                                     const U& value) {
    return erase_if(c, [&](const T& e) -> bool { return e == value; });
}

// ---- Deduction guides ---------------------------------------------------------------------------
/// @brief Deduces the element type from an iterator pair: `hive_bitmap(first, last)` holds `std::iter_value_t<It>`.
/// @tparam It The input iterator type.
/// @tparam A The allocator type.
template <std::input_iterator It, class A = std::allocator<std::iter_value_t<It>>>
hive_bitmap(It, It, A = A()) -> hive_bitmap<std::iter_value_t<It>, A>;

/// @brief Deduces the element type from an iterator pair: `hive_bitmap(first, last)` holds `std::iter_value_t<It>`.
/// @tparam It The input iterator type.
/// @tparam A The allocator type.
template <std::input_iterator It, class A = std::allocator<std::iter_value_t<It>>>
hive_bitmap(It, It, hive_limits,
                     A = A()) -> hive_bitmap<std::iter_value_t<It>, A>;

/// @brief Deduces the element type from a range: `hive_bitmap(from_range, rg)` holds `std::ranges::range_value_t<R>`.
/// @tparam R The input range type.
/// @tparam A The allocator type.
template <std::ranges::input_range R, class A = std::allocator<std::ranges::range_value_t<R>>>
hive_bitmap(from_range_t, R&&,
                     A = A()) -> hive_bitmap<std::ranges::range_value_t<R>, A>;

/// @brief Deduces the element type from a range: `hive_bitmap(from_range, rg)` holds `std::ranges::range_value_t<R>`.
/// @tparam R The input range type.
/// @tparam A The allocator type.
template <std::ranges::input_range R, class A = std::allocator<std::ranges::range_value_t<R>>>
hive_bitmap(from_range_t, R&&, hive_limits,
                     A = A()) -> hive_bitmap<std::ranges::range_value_t<R>, A>;

}  // namespace mmj::containers::detail
