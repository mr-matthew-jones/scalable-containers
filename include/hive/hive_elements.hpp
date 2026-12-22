// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// hive_elements.hpp: what h.blockwise_elements() returns, for every hive (EXTENSION).
//
// Part of the hive headers; include hive/hive.hpp or hive/hive_simple.hpp rather than this file.
//
// blockwise_elements() is a random-access range over the elements, so that the standard parallel
// algorithms split it between threads:
//
//   auto r = h.blockwise_elements();
//   std::for_each(std::execution::par, r.begin(), r.end(), [](particle& p) { p.advance(dt); });
//
// (The hive's own iterators and blocks() are not random access, and libstdc++ and libc++ run a
// parallel algorithm serially on such iterators, without a warning.)
//
// Two loops in one iterator
//
//   for each block: for each live element. The iterator keeps the state of both loops: which
//   block, and in it a window of up to 64 slots with one bit for each element still to visit.
//   ++ clears the lowest bit; when none is left it fetches the next window, from this block or the
//   next. This does less work than the hive's own ++ on the bitmap layout, which must notice
//   elements inserted or erased since the last step: here the hive must not change while the
//   range is in use. h.for_each(f), which controls its loops, is still faster, by about a quarter
//   to a half for a trivial f.
//
// Random access
//
//   Every iterator knows its rank, its position counted in elements, so - and the comparisons are
//   one subtraction or comparison. The range holds a table of the blocks with the rank of each
//   one's first element, built by one walk along the block list. it += n finds the block by binary
//   search in it, then the element by counting live slots in that block only.
//
//   it[n] must be cheap when called with n = 0, 1, 2, ..., since that is how libstdc++ runs a
//   par_unseq loop (for par it uses ++, which is cheaper: prefer par for light work). The iterator therefore remembers where its last it[n] ended, and the next
//   call continues from there. The memory is one relaxed atomic word, so threads may share a const
//   iterator, as for any iterator; at worst they lose the short cut.
//
// What a hive provides
//
//   It declares hive_element_range a friend and has head_, size_, blocks_, group::next, size,
//   capacity and slots, and these private static functions on a block g and a slot index i:
//     live_window window_from(g, i)   the first live slots at or after i (none: bits == 0)
//     size_t live_after(g, i)         the next live slot after live slot i, which must exist
//     size_t live_before_slot(g, i)   the last live slot before i, which must exist; i is a live
//                                     slot or slots_end(g)
//     size_t slots_end(g)             one past the last slot that may be live
#ifndef MMJ_HIVE_ELEMENTS_HPP
#define MMJ_HIVE_ELEMENTS_HPP

#include <algorithm>
#include <atomic>
#include <bit>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <new>
#include <type_traits>
#include <vector>

namespace mmj::containers::detail {

// Bit k of bits is set when slot base + k is live. Slots before `next` have been looked at: the
// following window is window_from(g, next).
struct live_window {
    std::uint64_t bits = 0;
    std::size_t base = 0;
    std::size_t next = 0;
};

// The window starting at live slot i of a block without a bitmap, or at the start of a run of
// free slots: hops along the skip counters skip(i), for slots below last.
template <class Skip>
live_window window_by_hops(std::size_t i, std::size_t last, const Skip& skip) noexcept {
    if (i >= last || (i += skip(i)) >= last) {
        return {};
    }
    live_window w{0, i, i};
    do {
        w.bits |= std::uint64_t(1) << (w.next - i);
        w.next += 1 + std::size_t(skip(w.next + 1));
    } while (w.next < last && w.next - i < 64);
    return w;
}

// What h.blockwise_elements() returns.
template <class Hive, bool Const>
class hive_element_range {  // EXTENSION
    using group = typename Hive::group;
    using slot = typename Hive::slot;

    struct entry {
        const group* g;     // null in the last entry, which marks the end
        std::size_t first;  // rank of the block's first element; in the last entry, the size
    };
    using table = std::vector<entry>;

public:
    using value_type = typename Hive::value_type;

    class iterator {
    public:
        using iterator_concept = std::random_access_iterator_tag;
        using iterator_category = std::random_access_iterator_tag;
        using value_type = typename Hive::value_type;
        using difference_type = std::ptrdiff_t;
        using pointer = std::conditional_t<Const, const value_type*, value_type*>;
        using reference = std::conditional_t<Const, const value_type&, value_type&>;

        iterator() noexcept = default;
        // A copy starts with no memory of the last it[n]. Not reading the original's keeps copying
        // an iterator that another thread is indexing free of races on anything but an atomic.
        iterator(const iterator& o) noexcept
            : bits_(o.bits_), base_(o.base_), rank_(o.rank_), blocks_(o.blocks_),
              block_(o.block_), next_(o.next_) {}
        iterator& operator=(const iterator& o) noexcept {
            bits_ = o.bits_;
            base_ = o.base_;
            rank_ = o.rank_;
            blocks_ = o.blocks_;
            block_ = o.block_;
            next_ = o.next_;
            last_index_.store(no_index, std::memory_order_relaxed);
            return *this;
        }

        reference operator*() const noexcept { return *operator->(); }
        pointer operator->() const noexcept { return element(base_ + std::countr_zero(bits_)); }

        iterator& operator++() noexcept {
            ++rank_;
            bits_ &= bits_ - 1;
            if (bits_ == 0) [[unlikely]] {
                next_window();
            }
            return *this;
        }
        iterator& operator--() noexcept {
            const table& t = *blocks_;
            std::size_t i;  // a live slot or the block's end; the element before it is wanted
            if (rank_ == t[block_].first) {
                --block_;
                i = Hive::slots_end(t[block_].g);
            } else {
                i = slot_index();
            }
            --rank_;
            stand_on(Hive::live_before_slot(t[block_].g, i));
            return *this;
        }
        iterator operator++(int) noexcept {
            iterator t = *this;
            ++*this;
            return t;
        }
        iterator operator--(int) noexcept {
            iterator t = *this;
            --*this;
            return t;
        }

        iterator& operator+=(difference_type n) noexcept {
            if (n != 0) {
                seek(rank_ + static_cast<std::size_t>(n));
            }
            return *this;
        }
        iterator& operator-=(difference_type n) noexcept { return *this += -n; }
        friend iterator operator+(iterator it, difference_type n) noexcept { return it += n; }
        friend iterator operator+(difference_type n, iterator it) noexcept { return it += n; }
        friend iterator operator-(iterator it, difference_type n) noexcept { return it -= n; }
        friend difference_type operator-(const iterator& a, const iterator& b) noexcept {
            return static_cast<difference_type>(a.rank_ - b.rank_);
        }
        reference operator[](difference_type n) const noexcept {
            return *at_rank(rank_ + static_cast<std::size_t>(n));
        }

        // Iterators into the same hive compare by rank, even when they come from two calls of
        // blockwise_elements(), as in for_each(par, h.blockwise_elements().begin(),
        // h.blockwise_elements().end(), f).
        friend bool operator==(const iterator& a, const iterator& b) noexcept {
            return a.rank_ == b.rank_;
        }
        friend std::strong_ordering operator<=>(const iterator& a, const iterator& b) noexcept {
            return a.rank_ <=> b.rank_;
        }

    private:
        friend class hive_element_range;

        static pointer element(const slot* s) noexcept {
            return std::launder(reinterpret_cast<pointer>(const_cast<slot*>(s)));
        }
        static const slot* slots(const group* g) noexcept { return static_cast<const slot*>(g->slots); }

        // The index in its block of the slot this iterator is at.
        std::size_t slot_index() const noexcept {
            return static_cast<std::size_t>(base_ - slots((*blocks_)[block_].g)) +
                   static_cast<std::size_t>(std::countr_zero(bits_));
        }
        // Be at live slot i of the current block, with a window of that slot alone.
        void stand_on(std::size_t i) noexcept {
            bits_ = 1;
            base_ = slots((*blocks_)[block_].g) + i;
            next_ = i + 1;
        }
        void take(const group* g, const live_window& w) noexcept {
            bits_ = w.bits;
            base_ = slots(g) + w.base;
            next_ = w.next;
        }

        // The window is used up: fetch the next, from this block or the following one.
        void next_window() noexcept {
            const table& t = *blocks_;
            if (rank_ == t[block_ + 1].first) {
                ++block_;
                next_ = 0;
                if (t[block_].g == nullptr) {
                    return;  // the end
                }
            }
            const group* g = t[block_].g;
            take(g, Hive::window_from(g, next_));
            // More than half full: prefetch ahead, as for_each does (MMJ_HIVE_CACHE_PREFETCH).
            if (MMJ_HIVE_CACHE_PREFETCH && 2 * std::size_t(g->size) > g->capacity) {
                prefetch_ahead(base_, 64 * sizeof(slot));
            }
        }

        // The block holding the element of rank r (r less than the size): `near` or a later one
        // close by if possible, else by binary search.
        static std::size_t block_of(const table& t, std::size_t r, std::size_t near) noexcept {
            if (r >= t[near].first) {
                if (r < t[near + 1].first) {
                    return near;
                }
                if (r < t[near + 2].first) {  // r < size, so block near + 1 exists
                    return near + 1;
                }
            }
            const auto after = std::upper_bound(
                t.begin(), t.end(), r, [](std::size_t x, const entry& e) { return x < e.first; });
            return static_cast<std::size_t>(after - t.begin()) - 1;
        }

        // Go to the element of rank r, or the end.
        void seek(std::size_t r) noexcept {
            const table& t = *blocks_;
            if (r == t.back().first) {
                rank_ = r;
                block_ = t.size() - 1;
                bits_ = 0;
                next_ = 0;
                return;
            }
            // Ahead in this block: count on from the window in hand. Otherwise from the start
            // of the block.
            const bool ahead = r >= rank_ && r < t[block_ + (t[block_].g != nullptr)].first;
            std::size_t skip;
            if (ahead) {
                skip = r - rank_;
            } else {
                block_ = block_of(t, r, t[block_].g != nullptr ? block_ : 0);
                skip = r - t[block_].first;
                take(t[block_].g, Hive::window_from(t[block_].g, 0));
            }
            rank_ = r;
            for (std::size_t n; (n = static_cast<std::size_t>(std::popcount(bits_))) <= skip;) {
                skip -= n;
                take(t[block_].g, Hive::window_from(t[block_].g, next_));
            }
            for (; skip != 0; --skip) {
                bits_ &= bits_ - 1;
            }
        }

        // it[n]: the element of rank r. last_index_ packs where the previous call ended: the
        // block (32 bits), and in it the element's rank and slot (16 bits each; no layout has
        // blocks of more than 65,535 slots). All in one word, so it is always consistent.
        static constexpr std::uint64_t no_index = ~std::uint64_t(0);
        static constexpr std::size_t near_enough = 16;  // steps worth taking one at a time

        pointer at_rank(std::size_t r) const noexcept {
            const table& t = *blocks_;
            const std::uint64_t last = last_index_.load(std::memory_order_relaxed);
            std::size_t b, i;
            if (last != no_index) [[likely]] {
                b = static_cast<std::size_t>(last >> 32);
                const std::size_t from = t[b].first + ((last >> 16) & 0xffff);
                i = static_cast<std::size_t>(last & 0xffff);
                if (r - from <= near_enough && r < t[b + 1].first) [[likely]] {
                    for (std::size_t k = r - from; k != 0; --k) {
                        i = Hive::live_after(t[b].g, i);
                    }
                    return remember(b, r, i);
                }
            }
            iterator it = *this;
            it.seek(r);
            return remember(it.block_, r, it.slot_index());
        }
        pointer remember(std::size_t b, std::size_t r, std::size_t i) const noexcept {
            const entry& e = (*blocks_)[b];
            if (b < 0xffffffff) [[likely]] {
                last_index_.store(std::uint64_t(b) << 32 | std::uint64_t(r - e.first) << 16 | i,
                                  std::memory_order_relaxed);
            }
            return element(slots(e.g) + i);
        }

        std::uint64_t bits_ = 0;        // the window: bit k for slot base_ + k, from here onward
        const slot* base_ = nullptr;
        std::size_t rank_ = 0;          // elements before this one in the hive
        const table* blocks_ = nullptr;
        std::size_t block_ = 0;         // index in *blocks_; the last entry at the end
        std::size_t next_ = 0;          // the slot where the next window starts
        mutable std::atomic<std::uint64_t> last_index_{no_index};
    };
    using const_iterator = iterator;

    // Walks the block list once: O(number of blocks), and 16 bytes for each.
    explicit hive_element_range(const Hive* h) : blocks_(std::make_unique<table>()) {
        blocks_->reserve(h->blocks_ + 1);
        std::size_t n = 0;
        const group* g = h->head_ ? static_cast<const group*>(std::to_address(h->head_)) : nullptr;
        for (; g != nullptr; g = g->next ? static_cast<const group*>(std::to_address(g->next)) : nullptr) {
            blocks_->push_back({g, n});
            n += g->size;
        }
        blocks_->push_back({nullptr, n});
    }

    iterator begin() const noexcept {
        iterator it;
        it.blocks_ = blocks_.get();
        if (const group* g = blocks_->front().g) {
            it.take(g, Hive::window_from(g, 0));
        }
        return it;
    }
    iterator end() const noexcept {
        iterator it;
        it.blocks_ = blocks_.get();
        it.rank_ = size();
        it.block_ = blocks_->size() - 1;
        return it;
    }
    std::size_t size() const noexcept { return blocks_->back().first; }
    bool empty() const noexcept { return size() == 0; }
    decltype(auto) operator[](std::ptrdiff_t n) const noexcept { return *(begin() + n); }

private:
    std::unique_ptr<table> blocks_;  // on the heap, so that iterators survive moving the range
};

}  // namespace mmj::containers::detail

#endif  // MMJ_HIVE_ELEMENTS_HPP
