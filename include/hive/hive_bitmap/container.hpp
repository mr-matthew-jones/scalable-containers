// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// hive_bitmap/container.hpp — the hive_bitmap container
// (namespace mmj::containers::detail).
//
// OVERVIEW
// Part of hive_bitmap.hpp; include that rather than this file. The
// block layout is in hive_bitmap/block.hpp and the iterator in
// hive_bitmap/iterator.hpp; this file holds what involves the whole
// hive: the lists of blocks, insert and erase, splice, and allocation through
// the allocator. What the container is and how it compares with the other
// layouts is in hive.hpp and hive_bitmap.hpp.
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
#ifndef MMJ_HIVE_BITMAP_CONTAINER_HPP
#define MMJ_HIVE_BITMAP_CONTAINER_HPP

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

#include "../hive_common.hpp"

#include "block.hpp"
#include "iterator.hpp"

namespace mmj::containers::detail {

template <class T, class Allocator = std::allocator<T>>
class hive_bitmap : private bitmap_detail::block<T, detail::storage_for<Allocator>> {
    // Fancy-pointer allocators (such as offset pointers into shared memory)
    // are supported: links kept in memory use the allocator's pointer type,
    // markers hold self-relative offsets, and the marker spacing is capped at
    // hive_relocation_granularity<Allocator> (hive_link.hpp, hive_common.hpp).

    // ---- Block helpers and allocator types ------------------------------------------------------
    // The block's types, geometry and helpers (hive_bitmap/block.hpp),
    // by their short names.
    using storage = detail::storage_for<Allocator>;
    using block_base = bitmap_detail::block<T, storage>;
    using block_base::clear_live;
    using block_base::first_live;
    using block_base::format;
    using block_base::HARD_MAX;
    using block_base::header_at;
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
        bitmap_detail::hive_iterator<T, typename alloc_traits::difference_type, C, storage>;

public:
    // ---- Member types and block limits ----------------------------------------------------------
    using value_type = T;
    using allocator_type = Allocator;
    using pointer = typename alloc_traits::pointer;
    using const_pointer = typename alloc_traits::const_pointer;
    using reference = T&;
    using const_reference = const T&;
    using size_type = typename alloc_traits::size_type;
    using difference_type = typename alloc_traits::difference_type;
    using iterator = basic_iterator<false>;
    using const_iterator = basic_iterator<true>;
    using reverse_iterator = std::reverse_iterator<iterator>;
    using const_reverse_iterator = std::reverse_iterator<const_iterator>;

    static constexpr hive_limits block_capacity_hard_limits() noexcept { return {1, HARD_MAX}; }
    // True if lim is valid here: within the hard limits, with min <= max (as in std::hive).
    static constexpr bool is_within_hard_limits(hive_limits lim) noexcept {
        constexpr hive_limits hl = block_capacity_hard_limits();
        return hl.min <= lim.min && lim.min <= lim.max && lim.max <= hl.max;
    }

#if MMJ_HIVE_EXTENSIONS
    // Bytes between markers (an extension, for tests and tuning).
    static constexpr std::size_t marker_spacing() noexcept { return M; }  // EXTENSION
#endif

    // The limits used when none are given: blocks grow from 8 slots (fewer for huge T) to about
    // 1 MiB, at most the hard limit.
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
    constexpr hive_bitmap() noexcept(noexcept(Allocator())) : hive_bitmap(Allocator()) {}
    constexpr explicit hive_bitmap(const Allocator& a) noexcept : alloc_(a) {}
    constexpr explicit hive_bitmap(hive_limits l) : hive_bitmap(l, Allocator()) {}
    constexpr hive_bitmap(hive_limits l, const Allocator& a) : limits_(checked(l)), alloc_(a) {}

    explicit hive_bitmap(size_type n, const Allocator& a = Allocator())
        : hive_bitmap(n, block_capacity_default_limits(), a) {}
    hive_bitmap(size_type n, hive_limits l, const Allocator& a = Allocator())
        : hive_bitmap(l, a) {
        reserve(n);
        while (n--) {
            emplace();
        }
    }
    hive_bitmap(size_type n, const T& v, const Allocator& a = Allocator())
        : hive_bitmap(n, v, block_capacity_default_limits(), a) {}
    hive_bitmap(size_type n, const T& v, hive_limits l, const Allocator& a = Allocator())
        : hive_bitmap(l, a) {
        insert(n, v);
    }

    template <std::input_iterator It>
    hive_bitmap(It first, It last, const Allocator& a = Allocator())
        : hive_bitmap(first, last, block_capacity_default_limits(), a) {}
    template <std::input_iterator It>
    hive_bitmap(It first, It last, hive_limits l, const Allocator& a = Allocator())
        : hive_bitmap(l, a) {
        insert(first, last);
    }

    template <detail::compatible_range<T> R>
    hive_bitmap(from_range_t, R&& rg, const Allocator& a = Allocator())
        : hive_bitmap(from_range, std::forward<R>(rg), block_capacity_default_limits(), a) {}
    template <detail::compatible_range<T> R>
    hive_bitmap(from_range_t, R&& rg, hive_limits l, const Allocator& a = Allocator())
        : hive_bitmap(l, a) {
        insert_range(std::forward<R>(rg));
    }

    hive_bitmap(std::initializer_list<T> il, const Allocator& a = Allocator())
        : hive_bitmap(il, block_capacity_default_limits(), a) {}
    hive_bitmap(std::initializer_list<T> il, hive_limits l,
                         const Allocator& a = Allocator())
        : hive_bitmap(l, a) {
        insert_range(il);
    }

    hive_bitmap(const hive_bitmap& o)
        : hive_bitmap(o, alloc_traits::select_on_container_copy_construction(o.alloc_)) {}
    hive_bitmap(const hive_bitmap& o, const std::type_identity_t<Allocator>& a)
        : hive_bitmap(o.limits_, a) {
        insert_range(o);
    }
    hive_bitmap(hive_bitmap&& o) noexcept
        : limits_(o.limits_), alloc_(std::move(o.alloc_)) {
        steal(o);
    }
    hive_bitmap(hive_bitmap&& o, const std::type_identity_t<Allocator>& a)
        : hive_bitmap(o.limits_, a) {
        if (alloc_ == o.alloc_) {
            steal(o);
        } else {
            insert(std::make_move_iterator(o.begin()), std::make_move_iterator(o.end()));
            o.clear();   // [hive.cons]: x.empty() is true afterwards
        }
    }

    ~hive_bitmap() { release(); }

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
        insert_range(o);
        return *this;
    }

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

    hive_bitmap& operator=(std::initializer_list<T> il) {
        assign(il);
        return *this;
    }

    template <std::input_iterator It>
    void assign(It first, It last) {
        clear();
        insert(first, last);
    }
    template <detail::compatible_range<T> R>
    void assign_range(R&& rg) {
        clear();
        insert_range(std::forward<R>(rg));
    }
    void assign(size_type n, const T& v) {
        clear();
        insert(n, v);
    }
    void assign(std::initializer_list<T> il) {
        clear();
        insert_range(il);
    }

    allocator_type get_allocator() const noexcept { return alloc_; }

    // ---- Iterators ------------------------------------------------------------------------------
    iterator begin() noexcept { return first<false>(); }
    const_iterator begin() const noexcept { return first<true>(); }
    iterator end() noexcept { return past_end<false>(); }
    const_iterator end() const noexcept { return past_end<true>(); }

#if MMJ_HIVE_EXTENSIONS
    // Extension, not in std::hive: the active blocks, in iteration order, as hive_block views (a
    // pair of iterators and a size). for (auto b : h.blocks()) for (auto& x : b) ... visits what
    // begin()..end() visits. b.size() is O(1). See hive_common.hpp.
    detail::hive_block_range<hive_bitmap, false> blocks() noexcept {  // EXTENSION
        return detail::hive_block_range<hive_bitmap, false>(this);
    }
    detail::hive_block_range<hive_bitmap, true> blocks() const noexcept {  // EXTENSION
        return detail::hive_block_range<hive_bitmap, true>(this);
    }
    // Extension: the view of the block holding *pos, O(1); the same view blocks() gives for it.
    // Precondition: pos is dereferenceable (not end()).
    hive_block<iterator> block(const_iterator pos) noexcept {  // EXTENSION
        return detail::hive_block_range<hive_bitmap, false>::make(this, pos.group_);
    }
    hive_block<const_iterator> block(const_iterator pos) const noexcept {  // EXTENSION
        return detail::hive_block_range<hive_bitmap, true>::make(this, pos.group_);
    }
    // Extension: f(x) for every element, in iteration order. The same as
    // for (auto& x : *this) f(x), but each block is visited directly: the bitmap layout walks
    // its bitmap words and the skipfield layout visits full blocks as contiguous runs, both
    // with software prefetching in blocks over half full. Returns f, like std::for_each.
    // A member, as in index_set, since std::ranges::for_each never finds a free overload.
    // Precondition: f may modify the element it is given, but must not insert into or erase
    // from the hive.
    template <class F>
    F for_each(F f) {  // EXTENSION
        return detail::hive_for_each(*this, std::move(f));
    }
    template <class F>
    F for_each(F f) const {  // EXTENSION
        return detail::hive_for_each(*this, std::move(f));
    }
#endif
    reverse_iterator rbegin() noexcept { return reverse_iterator(end()); }
    const_reverse_iterator rbegin() const noexcept { return const_reverse_iterator(end()); }
    reverse_iterator rend() noexcept { return reverse_iterator(begin()); }
    const_reverse_iterator rend() const noexcept { return const_reverse_iterator(begin()); }
    const_iterator cbegin() const noexcept { return begin(); }
    const_iterator cend() const noexcept { return end(); }
    const_reverse_iterator crbegin() const noexcept { return rbegin(); }
    const_reverse_iterator crend() const noexcept { return rend(); }

    // ---- Capacity -------------------------------------------------------------------------------
    bool empty() const noexcept { return size_ == 0; }
    size_type size() const noexcept { return size_; }
    size_type max_size() const noexcept {
        return std::min<size_type>(unit_traits::max_size(unit_alloc(alloc_)) / (S + 1),
                                   std::numeric_limits<difference_type>::max());
    }
    size_type capacity() const noexcept { return capacity_; }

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

    void shrink_to_fit() {
        trim_capacity();
        // Capacity a compacted copy would have: full blocks plus one remainder block.
        size_type rem = size_ % limits_.max;
        size_type target = size_ - rem + (rem ? std::max<size_type>(rem, limits_.min) : 0);
        if (target < capacity_) {
            rebuild(limits_, true);
        }
    }

    void trim_capacity() noexcept {
        drop_reserved_if([](const group*) { return true; });
    }
    void trim_capacity(size_type n) noexcept {
        drop_reserved_if([&](const group* g) { return capacity_ - g->capacity >= n; });
    }

    constexpr hive_limits block_capacity_limits() const noexcept { return limits_; }

    // Only the elements of active blocks outside l move (see relocate_outside); blocks within
    // l keep theirs in place, and reserved blocks within l are kept and reused.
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
    template <class... Args>
    iterator emplace(Args&&... args) {
        group* g = free_;
        if (!g) [[unlikely]] {
            return emplace_into_new_block(std::forward<Args>(args)...);
        }

        // The lowest free slot: the first word with room, then its lowest free bit.
        const std::size_t w = std::countr_zero(g->free_summary);
        const word_t f = g->frees[w];
        const std::size_t i = w * WORD_BITS + std::countr_zero(f);
        alloc_traits::construct(alloc_, reinterpret_cast<T*>(g->slots + i),
                                std::forward<Args>(args)...);
        if (take_lowest_free(g, w, f)) {
            unlist_free(g);  // block now full
        }
        ++g->size;
        ++size_;
        return {g->slots + i, g};
    }

    template <class... Args>
    iterator emplace_hint(const_iterator, Args&&... args) {
        return emplace(std::forward<Args>(args)...);
    }

    iterator insert(const T& v) { return emplace(v); }
    iterator insert(T&& v) { return emplace(std::move(v)); }
    iterator insert(const_iterator, const T& v) { return emplace(v); }
    iterator insert(const_iterator, T&& v) { return emplace(std::move(v)); }
    void insert(std::initializer_list<T> il) { insert_range(il); }

    template <detail::compatible_range<T> R>
    void insert_range(R&& rg) {
        if constexpr (std::ranges::forward_range<R> || std::ranges::sized_range<R>) {
            reserve(size_ + static_cast<size_type>(std::ranges::distance(rg)));
        }
        for (auto&& x : rg) {
            emplace(std::forward<decltype(x)>(x));
        }
    }

    template <std::input_iterator It>
    void insert(It first, It last) {
        insert_range(std::ranges::subrange(std::move(first), std::move(last)));
    }

    void insert(size_type n, const T& v) {
        reserve(size_ + n);
        while (n--) {
            emplace(v);
        }
    }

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

    iterator erase(const_iterator first, const_iterator last) {
        // `last` stays valid unless it is end(), which may move when the tail block retires.
        const bool to_end = last == cend();
        iterator it = mutable_iter(first);
        while (to_end ? it != end() : it != last) {
            it = erase(it);
        }
        return to_end ? end() : mutable_iter(last);
    }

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
    void splice(hive_bitmap&& x) { splice(x); }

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

    // O(1): round p down to its marker boundary and read the header pointer
    // stored just below it. p must point to an element of this hive.
    // STRONGER than C++26: O(1), one memory read; the standard allows time linear in blocks.
    iterator get_iterator(const_pointer p) noexcept { return find<false>(p); }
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

    void release() noexcept {
        clear();
        trim_capacity();
    }
};

// ---- Free functions -----------------------------------------------------------------------------
template <class T, class A>
void swap(hive_bitmap<T, A>& a,
          hive_bitmap<T, A>& b) noexcept(noexcept(a.swap(b))) {
    a.swap(b);
}

template <class T, class A, class Pred>
typename hive_bitmap<T, A>::size_type erase_if(hive_bitmap<T, A>& c, Pred pred) {
    return c.erase_if_impl(pred);
}

template <class T, class A, class U = T>
typename hive_bitmap<T, A>::size_type erase(hive_bitmap<T, A>& c,
                                                     const U& value) {
    return erase_if(c, [&](const T& e) -> bool { return e == value; });
}

// ---- Deduction guides ---------------------------------------------------------------------------
template <std::input_iterator It, class A = std::allocator<std::iter_value_t<It>>>
hive_bitmap(It, It, A = A()) -> hive_bitmap<std::iter_value_t<It>, A>;

template <std::input_iterator It, class A = std::allocator<std::iter_value_t<It>>>
hive_bitmap(It, It, hive_limits,
                     A = A()) -> hive_bitmap<std::iter_value_t<It>, A>;

template <std::ranges::input_range R, class A = std::allocator<std::ranges::range_value_t<R>>>
hive_bitmap(from_range_t, R&&,
                     A = A()) -> hive_bitmap<std::ranges::range_value_t<R>, A>;

template <std::ranges::input_range R, class A = std::allocator<std::ranges::range_value_t<R>>>
hive_bitmap(from_range_t, R&&, hive_limits,
                     A = A()) -> hive_bitmap<std::ranges::range_value_t<R>, A>;

}  // namespace mmj::containers::detail

#endif  // MMJ_HIVE_BITMAP_CONTAINER_HPP
