// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// hive_skipfield/container.hpp — the hive_skipfield container (namespace mmj::containers::detail).
//
// OVERVIEW
// Part of hive_skipfield.hpp; include that rather than this file. The block layout
// is in hive_skipfield/block.hpp and the iterator in hive_skipfield/iterator.hpp; this
// file holds what involves the whole hive: the lists of blocks, insert and
// erase, splice, and allocation through the allocator. What the container is and
// how it compares with the other layouts is in hive.hpp and hive_skipfield.hpp.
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
#ifndef MMJ_HIVE_SKIPFIELD_HIVE_HPP
#define MMJ_HIVE_SKIPFIELD_HIVE_HPP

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

template <class T, class Allocator = std::allocator<T>>
class hive_skipfield : private skipfield_detail::block<T, detail::storage_for<Allocator>> {
    // Fancy-pointer allocators (such as offset pointers into shared memory)
    // are supported: links kept in memory use the allocator's pointer type,
    // the header word in block memory is a self-relative offset (markers
    // already are), and the marker spacing is capped at
    // hive_relocation_granularity<Allocator> (hive_link.hpp, hive_common.hpp).

    // =================================== IMPLEMENTATION NOTES ====================================
    //
    // Block layout, markers and the skipfield: see hive_skipfield/block.hpp.
    // Iterators: see hive_skipfield/iterator.hpp.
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
    // The block's types, geometry and helpers (hive_skipfield/block.hpp), by their
    // short names.
    using storage = detail::storage_for<Allocator>;
    using block_base = skipfield_detail::block<T, storage>;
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
        skipfield_detail::hive_iterator<T, typename alloc_traits::difference_type, C, storage>;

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

    static constexpr hive_limits block_capacity_hard_limits() noexcept { return {1, max_usable()}; }
    // True if lim is valid here: within the hard limits, with min <= max (as in std::hive).
    static constexpr bool is_within_hard_limits(hive_limits lim) noexcept {
        constexpr hive_limits hl = block_capacity_hard_limits();
        return hl.min <= lim.min && lim.min <= lim.max && lim.max <= hl.max;
    }

    // Not part of std::hive: the marker spacing in use, for diagnostics and tuning.
#if MMJ_HIVE_EXTENSIONS
    static constexpr std::size_t marker_spacing() noexcept { return M; }  // EXTENSION
#endif

    // The limits used when none are given: blocks grow from 8 slots to about 1 MiB, at most 8,192 slots.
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
    constexpr hive_skipfield() noexcept(noexcept(Allocator())) : hive_skipfield(Allocator()) {}
    constexpr explicit hive_skipfield(const Allocator& a) noexcept : alloc_(a) {}
    constexpr explicit hive_skipfield(hive_limits l) : hive_skipfield(l, Allocator()) {}
    constexpr hive_skipfield(hive_limits l, const Allocator& a) : limits_(checked(l)), alloc_(a) {}

    explicit hive_skipfield(size_type n, const Allocator& a = Allocator()) : hive_skipfield(n, block_capacity_default_limits(), a) {}
    hive_skipfield(size_type n, hive_limits l, const Allocator& a = Allocator()) : hive_skipfield(l, a) {
        reserve(n);
        while (n--) {
            emplace();
        }
    }
    hive_skipfield(size_type n, const T& v, const Allocator& a = Allocator())
        : hive_skipfield(n, v, block_capacity_default_limits(), a) {}
    hive_skipfield(size_type n, const T& v, hive_limits l, const Allocator& a = Allocator()) : hive_skipfield(l, a) {
        insert(n, v);
    }

    template <std::input_iterator It>
    hive_skipfield(It first, It last, const Allocator& a = Allocator())
        : hive_skipfield(first, last, block_capacity_default_limits(), a) {}
    template <std::input_iterator It>
    hive_skipfield(It first, It last, hive_limits l, const Allocator& a = Allocator()) : hive_skipfield(l, a) {
        insert(first, last);
    }

    template <detail::compatible_range<T> R>
    hive_skipfield(from_range_t, R&& rg, const Allocator& a = Allocator())
        : hive_skipfield(from_range, std::forward<R>(rg), block_capacity_default_limits(), a) {}
    template <detail::compatible_range<T> R>
    hive_skipfield(from_range_t, R&& rg, hive_limits l, const Allocator& a = Allocator()) : hive_skipfield(l, a) {
        insert_range(std::forward<R>(rg));
    }

    hive_skipfield(std::initializer_list<T> il, const Allocator& a = Allocator())
        : hive_skipfield(il, block_capacity_default_limits(), a) {}
    hive_skipfield(std::initializer_list<T> il, hive_limits l, const Allocator& a = Allocator())
        : hive_skipfield(l, a) {
        insert_range(il);
    }

    hive_skipfield(const hive_skipfield& o) : hive_skipfield(o, alloc_traits::select_on_container_copy_construction(o.alloc_)) {}
    hive_skipfield(const hive_skipfield& o, const std::type_identity_t<Allocator>& a) : hive_skipfield(o.limits_, a) {
        insert_range(o);
    }
    hive_skipfield(hive_skipfield&& o) noexcept : limits_(o.limits_), alloc_(std::move(o.alloc_)) { steal(o); }
    hive_skipfield(hive_skipfield&& o, const std::type_identity_t<Allocator>& a) : hive_skipfield(o.limits_, a) {
        if (alloc_ == o.alloc_) {
            steal(o);
        } else {
            insert(std::make_move_iterator(o.begin()), std::make_move_iterator(o.end()));
            o.clear();   // [hive.cons]: x.empty() is true afterwards
        }
    }

    ~hive_skipfield() { release(); }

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

    hive_skipfield& operator=(std::initializer_list<T> il) {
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
    detail::hive_block_range<hive_skipfield, false> blocks() noexcept {  // EXTENSION
        return detail::hive_block_range<hive_skipfield, false>(this);
    }
    detail::hive_block_range<hive_skipfield, true> blocks() const noexcept {  // EXTENSION
        return detail::hive_block_range<hive_skipfield, true>(this);
    }
    // Extension: the view of the block holding *pos, O(1); the same view blocks() gives for it.
    // Precondition: pos is dereferenceable (not end()).
    hive_block<iterator> block(const_iterator pos) noexcept {  // EXTENSION
        return detail::hive_block_range<hive_skipfield, false>::make(this, pos.grp());
    }
    hive_block<const_iterator> block(const_iterator pos) const noexcept {  // EXTENSION
        return detail::hive_block_range<hive_skipfield, true>::make(this, pos.grp());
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
        return std::min<size_type>(unit_traits::max_size(unit_alloc(alloc_)),
                                   std::numeric_limits<difference_type>::max());
    }
    size_type capacity() const noexcept { return capacity_; }

    void reserve(size_type n) { reserve_blocks(n, false); }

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
        std::size_t i = g->last++;
        g->skip[i] = 0;
        g->skip[g->last] = tail_len(g);
        ++g->size;
        ++size_;
        return {g, i};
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

    iterator erase(const_iterator first, const_iterator last) {
        const bool to_end = last == cend();
        iterator it = mutable_iter(first);
        while (to_end ? it != end() : it != last) {
            it = erase(it);
        }
        return to_end ? end() : mutable_iter(last);
    }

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
    void splice(hive_skipfield&& x) { splice(x); }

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

    // O(1). Precondition (as in the standard): p points to an element of *this.
    // STRONGER than C++26: O(1), one memory read; the standard allows time linear in blocks.
    iterator get_iterator(const_pointer p) noexcept { return find<false>(p); }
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
    // A block's free list of runs is described in hive_skipfield/block.hpp. Adding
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
auto hive_skipfield<T, Allocator>::emplace_into_run(group* g, Args&&... args) -> iterator {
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
template <class T, class A>
void swap(hive_skipfield<T, A>& a, hive_skipfield<T, A>& b) noexcept(noexcept(a.swap(b))) {
    a.swap(b);
}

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

template <class T, class A, class U = T>
typename hive_skipfield<T, A>::size_type erase(hive_skipfield<T, A>& c, const U& value) {
    return erase_if(c, [&](const T& e) -> bool { return e == value; });
}

// ---- Deduction guides ---------------------------------------------------------------------------
template <std::input_iterator It, class A = std::allocator<std::iter_value_t<It>>>
hive_skipfield(It, It, A = A()) -> hive_skipfield<std::iter_value_t<It>, A>;

template <std::input_iterator It, class A = std::allocator<std::iter_value_t<It>>>
hive_skipfield(It, It, hive_limits, A = A()) -> hive_skipfield<std::iter_value_t<It>, A>;

template <std::ranges::input_range R, class A = std::allocator<std::ranges::range_value_t<R>>>
hive_skipfield(from_range_t, R&&, A = A()) -> hive_skipfield<std::ranges::range_value_t<R>, A>;

template <std::ranges::input_range R, class A = std::allocator<std::ranges::range_value_t<R>>>
hive_skipfield(from_range_t, R&&, hive_limits, A = A()) -> hive_skipfield<std::ranges::range_value_t<R>, A>;

}  // namespace mmj::containers::detail

#endif  // MMJ_HIVE_SKIPFIELD_HIVE_HPP
