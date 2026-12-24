// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// hive_bitmap/iterator.hpp — the iterator of hive_bitmap
// (namespace mmj::containers::bitmap_detail).
//
// Part of hive_bitmap.hpp; include that rather than this file. It
// relies on hive_bitmap/block.hpp for the block layout, and is used
// by hive_bitmap/container.hpp. It depends only on the element type,
// not on the allocator, so hives of the same T share one iterator type
// (difference_type aside).
//
// Iterator
//
//   {p, g, c}, 24 bytes: a pointer to the element's slot, a pointer to its
//   block header, and a cached copy of the element's bitmap word from the
//   element's own bit upward. * reads p directly. ++ predicts the next element
//   from the cached word (clear the lowest bit; the next one is the new
//   lowest) and checks the prediction against the real word, redoing the step
//   from the real word if they differ. Elements inserted or erased since the
//   copy was taken are therefore always seen: iterators stay valid exactly as
//   the standard requires, and a stale copy costs one mispredicted branch.
//   -- and the container's operations use the real bitmap directly.
//
#ifndef MMJ_HIVE_BITMAP_ITERATOR_HPP
#define MMJ_HIVE_BITMAP_ITERATOR_HPP

#include <bit>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <new>
#include <type_traits>

#include "block.hpp"

namespace mmj::containers {

namespace detail {
template <class T, class Allocator>
class hive_bitmap;
}  // namespace detail

namespace bitmap_detail {

template <class T, class Difference, bool Const, class Storage = detail::raw_storage>
class hive_iterator : private block<T, Storage> {
    // The block's types and helpers, by their short names.
    using typename block<T, Storage>::word_t;
    using typename block<T, Storage>::slot;
    using typename block<T, Storage>::group;
    using block<T, Storage>::WORD_BITS;
    using block<T, Storage>::low_bits;
    using block<T, Storage>::count_live;
    using block<T, Storage>::live_from;
    using block<T, Storage>::select_live;
    using block<T, Storage>::first_live;
    using block<T, Storage>::last_live;

    // The container builds iterators from (slot, block) and reads slot_ and group_.
    template <class, class>
    friend class mmj::containers::detail::hive_bitmap;
    template <class, class, bool, class>
    friend class hive_iterator;

    slot* slot_ = nullptr;   // the element's slot (end(): one past the tail's slots)
    group* group_ = nullptr;  // its block
    word_t live_bits_ = 0;        // cached live bits of slot_'s word, from slot_'s own bit upward

    // The cache: a copy of the bitmap word holding this position, with the
    // bits below the position cleared, so its lowest set bit is this
    // element. ++ steps along the copy, which is already in a register,
    // instead of waiting for the bitmap load each time; it still loads the
    // real word and redoes the step from it if the two differ (an insert or
    // erase in this word since the copy was taken). So a stale cache costs
    // a mispredicted branch, never a wrong answer.
    //
    // An iterator made by the container (insert, erase, get_iterator,
    // begin) starts with an empty cache, live_bits_ == 0, which never passes the
    // check (the real bits always include the element's own). Its first
    // ++ takes the slow path, which fills the cache. Filling it here
    // instead would make that first step wait for the bitmap load, which
    // after get_iterator is usually a cache miss.
    hive_iterator(slot* p, group* g) noexcept : slot_(p), group_(g) {}

    std::size_t index() const noexcept { return static_cast<std::size_t>(slot_ - group_->slots); }

    // The real bitmap bits of slot i's word, from bit i upward.
    static word_t live_from_bit(const group* g, std::size_t i) noexcept {
        return g->words[i / WORD_BITS] & (~word_t(0) << (i % WORD_BITS));
    }
    void enter(group* g, std::size_t i) noexcept {
        group_ = g;
        slot_ = g->slots + i;
        live_bits_ = live_from_bit(g, i);
    }

    // ++ when the cache had no later bit in this word, or was stale:
    // work it out from the real bitmap.
    void next_from_bitmap(std::size_t i) noexcept {
        const std::size_t w = i / WORD_BITS;

        // A live slot later in the same word. Commonly the very next slot:
        // testing that first lets the processor guess the step and run
        // ahead without waiting for this load (after get_iterator, it is
        // usually a cache miss).
        const word_t later_bits = group_->words[w] & ~low_bits(i % WORD_BITS + 1);
        if ((later_bits >> (i % WORD_BITS)) & 2) {
            ++slot_;
            live_bits_ = later_bits;  // the cache for the next slot: its own bit upward
            return;
        }
        if (later_bits != 0) {
            enter(group_, w * WORD_BITS + std::countr_zero(later_bits));
            return;
        }

        // The first later word with a live slot, from the summary.
        const word_t later = group_->live_summary & ~low_bits(w + 1);
        if (later != 0) {
            const std::size_t w2 = std::countr_zero(later);
            enter(group_, w2 * WORD_BITS + std::countr_zero(group_->words[w2]));
        } else if (group_->next) {
            // None left in this block: move to the next one.
            enter(group_->next, first_live(group_->next));
        } else {
            // None left at all: end(), one past the tail's slots.
            enter(group_, group_->n);
        }
    }

    // Linear in the number of blocks crossed: whole blocks are skipped
    // using their size alone, so only the first and last block's bits
    // are read.
    void step_forward(std::size_t n) noexcept {
        group* g = group_;
        const std::size_t i = index();

        // Live elements from here to the end of this block, this one included.
        const std::size_t here = live_from(g, i);
        if (n < here) {
            enter(g, select_live(g, i, n));
            return;
        }
        n -= here;
        for (;;) {
            if (!g->next) {
                enter(g, g->n);  // n is 0 here: exactly end()
                return;
            }
            g = g->next;
            if (n < g->size) {
                enter(g, select_live(g, 0, n));
                return;
            }
            n -= g->size;
        }
    }

    void step_back(std::size_t n) noexcept {
        group* g = group_;
        // Live elements before this position in its block.
        const std::size_t before = g->size - live_from(g, index());
        if (n <= before) {
            enter(g, select_live(g, 0, before - n));
            return;
        }
        n -= before;
        for (;;) {
            g = g->prev;
            if (n <= g->size) {
                enter(g, select_live(g, 0, g->size - n));
                return;
            }
            n -= g->size;
        }
    }

public:
    using iterator_category = std::bidirectional_iterator_tag;
    using iterator_concept = std::bidirectional_iterator_tag;
    using value_type = T;
    using difference_type = Difference;
    using pointer = std::conditional_t<Const, const T*, T*>;
    using reference = std::conditional_t<Const, const T&, T&>;

    hive_iterator() noexcept = default;

    template <bool C>
        requires(Const && !C)
    hive_iterator(const hive_iterator<T, Difference, C, Storage>& o) noexcept
        : slot_(o.slot_), group_(o.group_), live_bits_(o.live_bits_) {}

    reference operator*() const noexcept { return *operator->(); }
    pointer operator->() const noexcept { return std::launder(reinterpret_cast<T*>(slot_)); }

    hive_iterator& operator++() noexcept {
        const word_t c = live_bits_;

        // The prediction, from the cache alone: clear this element's bit
        // (the lowest), and the next live slot in the word is the new
        // lowest bit. The step from one cache value to the next is a
        // single instruction, so the processor can run ahead.
        const word_t rest = c & (c - 1);

        // The check, from the real bitmap: the same bits, loaded fresh.
        // It decides only whether the prediction stands, so its load is
        // not on the path from one step to the next.
        const std::size_t i = index();
        const word_t real = live_from_bit(group_, i);

        if (real == c && rest != 0) [[likely]] {
            // Step by the distance between the cache's lowest bit (this
            // element) and its next one. Both come from the cache, not
            // from slot_, so consecutive steps do not wait on each other.
            slot_ += std::countr_zero(rest) - std::countr_zero(c);
            live_bits_ = rest;
            return *this;
        }

        // Stale cache, or no later live slot in this word.
        next_from_bitmap(i);
        return *this;
    }

    hive_iterator& operator--() noexcept {
        const std::size_t i = index();
        if (i != 0) {
            const std::size_t j = i - 1;
            const std::size_t w = j / WORD_BITS;

            // The live bits from slot j downward, within j's word, shifted
            // so bit j lands on the top bit.
            const word_t rest = group_->words[w] << (WORD_BITS - 1 - j % WORD_BITS);
            if (rest != 0) {
                enter(group_, j - std::countl_zero(rest));
                return *this;
            }

            // The last earlier word with a live slot, from the summary.
            const word_t earlier = group_->live_summary & low_bits(w);
            if (earlier != 0) {
                const std::size_t w2 = WORD_BITS - 1 - std::countl_zero(earlier);
                const std::size_t top = WORD_BITS - 1 - std::countl_zero(group_->words[w2]);
                enter(group_, w2 * WORD_BITS + top);
                return *this;
            }
        }
        // Nothing earlier in this block: the last element of the previous one.
        enter(group_->prev, last_live(group_->prev));
        return *this;
    }

    hive_iterator operator++(int) noexcept {
        auto t = *this;
        ++*this;
        return t;
    }

#if MMJ_HIVE_EXTENSIONS  // for hive_block::for_each()
    // f(element) for every live element of first's block, in iteration order, by walking the
    // block's bitmap words: one bit scan per element, and no per-step check, because nothing may
    // insert or erase meanwhile. hive_block::for_each() finds this by argument-dependent lookup.
    template <class F>
    friend void hive_visit_block(const hive_iterator& first, F& f) {
        const group* g = first.group_;
        // More than half full: prefetch ahead of each word's slots (MMJ_HIVE_CACHE_PREFETCH).
        const bool ahead = detail::prefetch_slots<slot> && 2 * std::size_t(g->size) > g->capacity;
        word_t sum = g->live_summary;
        while (sum != 0) {
            const std::size_t w = std::countr_zero(sum);
            sum &= sum - 1;
            word_t bits = g->words[w];
            slot* base = g->slots + w * WORD_BITS;
            if (ahead) detail::prefetch_ahead(base, WORD_BITS * sizeof(slot));
            while (bits != 0) {
                f(*std::launder(reinterpret_cast<pointer>(base + std::countr_zero(bits))));
                bits &= bits - 1;
            }
        }
    }
#endif
    hive_iterator operator--(int) noexcept {
        auto t = *this;
        --*this;
        return t;
    }

    // The slot pointer alone identifies a position: blocks never overlap,
    // and end() (one past the tail's slots) is never another block's slot,
    // because every block's slots start at least 8 bytes into its own
    // allocation.
    friend bool operator==(const hive_iterator& a, const hive_iterator& b) noexcept {
        return a.slot_ == b.slot_;
    }
    friend std::strong_ordering operator<=>(const hive_iterator& a,
                                            const hive_iterator& b) noexcept {
        if (a.group_ == b.group_) {
            return std::compare_three_way()(a.slot_, b.slot_);
        }
        return a.group_->number <=> b.group_->number;
    }

#if MMJ_HIVE_EXTENSIONS  // ADL advance/next/prev/distance are extensions
    // Fast advance/next/prev/distance, found by ADL (`using std::next; next(it, n);`).
    template <std::integral D>
    friend void advance(hive_iterator& it, D n) noexcept {
        if (n > 0) {
            it.step_forward(static_cast<std::size_t>(n));
        } else if (n < 0) {
            it.step_back(static_cast<std::size_t>(-static_cast<difference_type>(n)));
        }
    }
    friend hive_iterator next(hive_iterator it, difference_type n = 1) noexcept {
        advance(it, n);
        return it;
    }
    friend hive_iterator prev(hive_iterator it, difference_type n = 1) noexcept {
        advance(it, -n);
        return it;
    }
    friend difference_type distance(const hive_iterator& first,
                                    const hive_iterator& last) noexcept {
        if (first == last) {
            return 0;
        }
        if (last < first) {
            return -distance(last, first);
        }
        if (first.group_ == last.group_) {
            return difference_type(count_live(first.group_, first.index(), last.index()));
        }
        std::size_t n = live_from(first.group_, first.index());
        for (group* g = first.group_->next; g != last.group_; g = g->next) {
            n += g->size;
        }
        return difference_type(n + last.group_->size - live_from(last.group_, last.index()));
    }
#endif
};

}  // namespace bitmap_detail
}  // namespace mmj::containers

#endif  // MMJ_HIVE_BITMAP_ITERATOR_HPP
