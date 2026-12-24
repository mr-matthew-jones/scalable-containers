// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// hive_skipfield/iterator.hpp — the iterator of hive_skipfield (namespace
// mmj::containers::detail).
//
// Part of hive_skipfield.hpp; include that rather than this file. It relies on
// hive_skipfield/block.hpp for the block layout, and is used by hive_skipfield/container.hpp.
//
// The iterator depends only on the element type, not on the allocator, so
// hives of the same T share one iterator type (difference_type aside).
//
// An iterator is { p, q }: the element's slot and the element's skip entry.
// Dereference uses p directly; ++ and -- read q[-1] and q[1] and move both
// pointers together. The block's BASE is not stored: both reflections share
// it, so in bytes q = BASE - 2 - 2e and p = BASE + e*S, which gives
//
//     p - q - 2 = e * (S + 2)      (exactly)      BASE = p - e*S
//
// BASE (and through it the header) is needed only to change blocks, compare
// across blocks, or erase.
//
// Bit 0 of p is a speed hint: set when the iterator enters a sparse block
// (more than one erased run per 8 elements), so ++ uses the branch-free
// step there. Slots are at least 4-byte aligned, so the bit is otherwise
// zero. It affects speed only: a stale or missing hint is still correct.
//
#ifndef MMJ_HIVE_SKIPFIELD_ITERATOR_HPP
#define MMJ_HIVE_SKIPFIELD_ITERATOR_HPP

#include <bit>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <new>
#include <type_traits>

#include "block.hpp"

// MMJ_HIVE_NATIVE_VECTORISED: 1 (the default) lets for_each() on a skipfield hive build
// live-slot masks with the target's vector instructions where it has them: SSE2 (every x86-64
// target) or NEON (every ARM64 target). 0 keeps to portable code, which is correct everywhere
// but slower inside for_each() on hives with holes.
#ifndef MMJ_HIVE_NATIVE_VECTORISED
#define MMJ_HIVE_NATIVE_VECTORISED 1
#endif
#if MMJ_HIVE_NATIVE_VECTORISED && \
    (defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2))
#define MMJ_HIVE_DETAIL_VEC 1
#define MMJ_HIVE_DETAIL_VEC_SSE2 1
#include <emmintrin.h>
#elif MMJ_HIVE_NATIVE_VECTORISED && (defined(__aarch64__) || defined(_M_ARM64)) && \
    (defined(__ARM_NEON) || defined(_M_ARM64))
#define MMJ_HIVE_DETAIL_VEC 1
#define MMJ_HIVE_DETAIL_VEC_NEON 1
#include <arm_neon.h>
#else
#define MMJ_HIVE_DETAIL_VEC 0
#endif

namespace mmj::containers {

namespace detail {
template <class T, class Allocator>
class hive_skipfield;
}  // namespace detail

namespace skipfield_detail {

template <class T, class Difference, bool Const, class Storage = detail::raw_storage>
class hive_iterator : private block<T, Storage> {
    // The block's types and helpers, by their short names.
    using typename block<T, Storage>::slot;
    using typename block<T, Storage>::skip_t;
    using typename block<T, Storage>::group;
    using block<T, Storage>::S;
    using block<T, Storage>::BEGIN;
    using block<T, Storage>::group_of;
    using block<T, Storage>::number_of;
    using block<T, Storage>::live_before;
    using block<T, Storage>::index_of_rank;

    // The container builds iterators from (block, index) and reads slot_ and skip_.
    template <class, class>
    friend class mmj::containers::detail::hive_skipfield;
    template <class, class, bool, class>
    friend class hive_iterator;

    std::uintptr_t slot_ = 0;  // slot address | sparse hint
    skip_t* skip_ = nullptr;

    hive_iterator(slot* p, skip_t* q) noexcept
        : slot_(reinterpret_cast<std::uintptr_t>(p)), skip_(q) {}
    hive_iterator(std::uintptr_t p, skip_t* q) noexcept : slot_(p), skip_(q) {}  // keeps a hint bit
    hive_iterator(group* g, std::size_t i) noexcept { set(g, i); }

    std::uintptr_t address() const noexcept { return slot_ & ~std::uintptr_t(1); }  // hint dropped
    slot* ptr() const noexcept { return reinterpret_cast<slot*>(address()); }
    bool sparse_hint() const noexcept { return slot_ & 1; }

    // ------------------------------------------------- finding BASE again
    //
    // The iterator stores only two addresses: p, the element, and q, its
    // skip counter.
    // It does not store BASE, the fold point of its block.
    // BASE is needed only occasionally: to find the block header (when
    // moving to another block or erasing), and to compare iterators in
    // different blocks.
    // At those moments BASE is worked out from p and q, as follows.
    //
    // Step 1: where p and q sit.
    // Let e be the element's position counted in slots from BASE.
    // e is positive in layout U (slots above BASE) and negative in layout L.
    // In bytes, the element is e slots from BASE:
    //
    //     p = BASE + e*S
    //
    // The counters mirror the slots through BASE, 2 bytes each, starting
    // just below BASE for e = 0:
    //
    //     q = BASE - 2 - 2*e
    //
    // Step 2: subtract to cancel BASE.
    //
    //     p - q - 2 = e*S + 2*e = e * (S + 2)
    //
    // So e is (p - q - 2) divided by D = S + 2, and then BASE = p - e*S.
    //
    // Step 3: divide without a division instruction.
    // Division is slow, so we use the fact that this division is always
    // exact: p - q - 2 is a whole multiple of D, never anything in between.
    // Exact division by a constant can be done with a shift and a multiply:
    //
    //   * Split D into a power of two times an odd number: D = 2^DZ * d.
    //   * Shifting right by DZ divides by the power of two.
    //   * Multiplying by DINV divides by d.
    //     DINV is the number for which d * DINV == 1 in 64-bit arithmetic,
    //     where results wrap around modulo 2^64.
    //     Every odd number has such a partner.
    //     So for any whole k, (k * d) * DINV == k * (d * DINV) == k.
    //
    // This only works because the division is exact.
    // A value that is not a multiple of d would come out as a large,
    // meaningless number, not a rounded quotient.
    // It also works for negative e (layout L), because two's-complement
    // arithmetic wraps the same way.
    //
    // Worked example: S = 10, so D = 12 = 4 * 3, DZ = 2, d = 3.
    // DINV = 0xAAAAAAAAAAAAAAAB, because 3 * DINV = 0x2_0000000000000001,
    // which wraps to 1.
    // With BASE = 1000, the element at e = 2 has p = 1020 and q = 994.
    // p - q - 2 = 24; shifted right by 2 that is 6; 6 * DINV wraps to 2 = e.
    // Then BASE = 1020 - 2 * 10 = 1000.
    //
    // How DINV is found: start with x = d, which is already correct in its
    // lowest 3 bits (d * d ends in binary 001 for any odd d).
    // Each step x = x * (2 - d * x) doubles the number of correct low bits
    // (Newton's method, in wrap-around arithmetic): 3, 6, 12, 24, 48, 96.
    // Five steps are enough for all 64 bits.
    // This runs at compile time, so DINV is just a constant.
    static constexpr std::size_t D = S + 2;
    static constexpr int DZ = std::countr_zero(D);  // D = 2^DZ * odd
    static constexpr std::uint64_t DINV = [] {
        const std::uint64_t d = D >> DZ;  // the odd part of D
        std::uint64_t x = d;              // correct in the lowest 3 bits
        for (int k = 0; k < 5; ++k) {
            x *= 2 - d * x;  // doubles the number of correct bits
        }
        return x;
    }();
    static_assert((D >> DZ) * DINV == 1, "DINV must be the inverse of D's odd part");

    // e, the element's position in slots from BASE (negative in layout L).
    std::ptrdiff_t pos() const noexcept {
        const auto p = static_cast<std::intptr_t>(slot_ & ~std::uintptr_t(1));  // drop the hint
        const auto q = reinterpret_cast<std::intptr_t>(skip_);
        const std::intptr_t multiple = p - q - 2;      // e * D, exactly
        const std::intptr_t shifted = multiple >> DZ;  // e * d (the shift keeps the sign)
        return static_cast<std::ptrdiff_t>(static_cast<std::uint64_t>(shifted) * DINV);
    }

    // The address of BASE: e slots back from the element.
    // Worked out in integers, because an empty hive's iterators hold null
    // pointers: any offset from null is undefined on pointers, but plain
    // wrap-around arithmetic here. The result is then not a real address,
    // only equal for two such iterators.
    std::uintptr_t base_address() const noexcept {
        return address() - static_cast<std::uintptr_t>(pos()) * S;
    }
    // BASE itself. The iterator must have a block.
    slot* base() const noexcept { return ptr() - pos(); }

    // True if this iterator's block uses layout U.
    // The iterator stores no layout flag, so it reads the layout from the
    // element's position: slots lie above BASE in layout U (e > 0) and
    // below it in layout L (e < 0).
    // The block number and header pointer sit on the matching side of BASE.
    // pos() is shared with base(), so this costs nothing extra.
    bool upper_layout() const noexcept { return pos() > 0; }
    group* grp() const noexcept { return group_of(base(), upper_layout()); }
    std::size_t idx(const group* g) const noexcept {
        return static_cast<std::size_t>(ptr() - g->slots);
    }
    // A block is "sparse" for the hint when stepping through it would often
    // hop: more than one erased run per 8 elements. That measures how
    // unpredictable the dense guess would be, not how many slots are erased:
    // a few long runs are as predictable as none.
    static bool sparse(const group* g) noexcept { return 8 * std::size_t(g->runs) > g->size; }
    void set(group* g, std::size_t i) noexcept {
        slot_ = reinterpret_cast<std::uintptr_t>(g->slots + i) | std::uintptr_t(sparse(g));
        skip_ = &g->skip[i];
    }
    void enter(group* g) noexcept { set(g, g->skip[0]); }

    // Leave this block: go to the next block's first element, or become
    // end() (index `last`) if this is the last block.
    void next_block() noexcept {
        group* g = grp();
        if (g->next) {
            enter(g->next);
        } else {
            set(g, g->last);
        }
    }

    // A block is dense when it has no erased slots below `last`: then every
    // non-dead slot below `last` is live, and element positions follow from
    // ranks by arithmetic.
    static bool dense(const group* g) noexcept { return g->size == live_before(g, g->last); }

    // Number of elements in slots [from, to) of block g.
    // `from` is an element, or equals `to`.
    //
    // In a dense block, elements are exactly the non-dead slots, so the count
    // is a difference of ranks, with no memory reads.
    // Otherwise walk the skipfield one element at a time.
    // Each step moves past the next slot's gap, if it starts one.
    // If `to` is `last`, the final step hops over the tail gap and lands
    // beyond `to`, which ends the loop.
    static std::size_t count(const group* g, std::size_t from, std::size_t to) noexcept {
        if (dense(g)) {
            return live_before(g, to) - live_before(g, from);
        }

        std::size_t n = 0;
        while (from < to) {
            from += 1 + g->skip[from + 1];
            ++n;
        }
        return n;
    }

    // Advance by n elements, crossing whole blocks without visiting their
    // slots where possible. Cost: O(blocks crossed) plus at most one sparse
    // block's worth of single steps. Each round takes one of three paths:
    //
    //   1. Dense block. r = rank of slot i (elements before it in this
    //      block); room = elements from i to the block's end. If n < room the
    //      target is the element of rank r + n, found by index_of_rank (which
    //      skips dead marker slots). Otherwise consume `room` and continue at
    //      the next block's first element; if there is no next block, n was
    //      exactly `room` and the result is end(), index `last`.
    //   2. Sparse block, at its first element, and n covers the whole block:
    //      consume its element count and move to the next block.
    //   3. Otherwise one jump-counting step: slot i + 1 is either live
    //      (skip == 0) or starts a run whose length skip[i + 1] we hop over.
    //      Landing on `last` means this block is finished, so move to the
    //      next block's first element (or stay at `last` = end()).
    //
    // We walk with a local (group, index) and form the {p, q} iterator once
    // at the end, so crossing blocks touches only their headers.
    // A block's first element is at index skip[0]: 0 if slot 0 is live,
    // otherwise the length of the gap at the block's start.
    void step_forward(std::size_t n) noexcept {
        group* g = grp();
        std::size_t i = idx(g);

        while (n != 0) {
            if (dense(g)) {
                // Path 1: dense block, so ranks give positions directly.
                const std::size_t r = live_before(g, i);  // elements before i
                const std::size_t room = g->size - r;     // elements from i on

                if (n < room) {
                    i = index_of_rank(g, r + n);
                    break;
                }
                if (!g->next) {
                    // n == room: the target is end(), one past the last element.
                    i = g->last;
                    break;
                }
                n -= room;
                g = g->next;
                i = g->skip[0];
            } else if (i == g->skip[0] && g->next && n >= g->size) {
                // Path 2: at a sparse block's first element, and the target is
                // past this block: skip the block by its element count.
                n -= g->size;
                g = g->next;
                i = g->skip[0];
            } else {
                // Path 3: one step through the skipfield.
                // This may hop past `last`, over the tail gap.
                i += 1 + g->skip[i + 1];
                --n;

                if (i >= g->last) {
                    if (!g->next) {
                        i = g->last;  // end()
                        break;
                    }
                    g = g->next;
                    i = g->skip[0];
                }
            }
        }
        set(g, i);
    }

    // Retreat by n elements; the mirror image of step_forward:
    //
    //   1. Dense block and not at its first element: r = elements before i in
    //      this block; jump back k = min(n, r) of them by rank.
    //   2. At this block's first element, and n covers the whole previous
    //      block: consume its size and move to its first element.
    //   3. Otherwise one step back. skip[i - 1] is 0 if the previous slot is
    //      live, or the length b of a run ending at i - 1. If i > b, the
    //      previous element is at i - b - 1. If not, the run reaches the
    //      block's start, so step to the previous block's last element: its
    //      last used slot is last - 1, minus the length of a run ending there.
    void step_back(std::size_t n) noexcept {
        group* g = grp();
        std::size_t i = idx(g);

        while (n != 0) {
            const std::size_t r = dense(g) ? live_before(g, i) : 0;  // elements before i

            if (r != 0) {
                // Path 1: dense block with elements before i: jump back by rank.
                const std::size_t k = std::min(n, r);
                i = index_of_rank(g, r - k);
                n -= k;
            } else if (i == g->skip[0] && g->prev && n >= g->prev->size) {
                // Path 2: at this block's first element, and the target is at or
                // before the previous block's first: skip that block whole.
                n -= g->prev->size;
                g = g->prev;
                i = g->skip[0];
            } else {
                // Path 3: one step back through the skipfield.
                --n;
                if (i != 0) {
                    const std::size_t b = g->skip[i - 1];  // gap ending at i - 1, or 0
                    if (i > b) {
                        i -= b + 1;
                        continue;
                    }
                }
                // The gap reaches the block's start: go to the previous block's
                // last element, stepping back over a gap that ends at last - 1.
                g = g->prev;
                i = g->last - 1;
                i -= g->skip[i];
            }
        }
        set(g, i);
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
        : slot_(o.slot_), skip_(o.skip_) {}  // keeps the hint

    reference operator*() const noexcept { return *operator->(); }
    pointer operator->() const noexcept { return std::launder(reinterpret_cast<T*>(ptr())); }

    // ++: move to the next live element, in this block or the next one.
    //
    // The iterator holds two pointers.
    // slot_ is the address of the current element's slot, with the sparse hint
    // in bit 0.
    // skip_ is the address of the current element's skip counter.
    // Counters run downward in memory, so the next slot's counter is skip_[-1].
    //
    // The next slot's counter v is always 0 or the length of a gap, never a
    // flag.
    // That holds even at the end of the block, because the unused tail is a
    // gap too.
    // If v is 0, the next slot holds an element.
    // Otherwise the next slot starts a gap of v slots, so the slot after the
    // gap is 1 + v slots ahead.
    // That slot's counter, *f, is 0 if the slot holds an element.
    // A nonzero *f means the hop ran off the used part of the block, into
    // the tail or onto the guard.
    // In that case the iterator moves to the next block.
    //
    // slot_ always moves by a whole number of slots, k * S bytes.
    // S is a multiple of 4, so adding k * S never changes bit 0 of slot_.
    // That is how the sparse hint carries along unchanged within a block.
    // The 1 + v below is ordinary arithmetic, the slot count, not a bit
    // operation.
    //
    // There are two versions of the step, chosen by the hint.
    // The hint is the same for every step in a block, so the branch on it
    // predicts well.
    hive_iterator& operator++() noexcept {
        const skip_t v = skip_[-1];  // the next slot's counter

        if (!sparse_hint()) {
            // Dense block: most next slots hold elements, so test that first.
            // This branch is nearly always taken, and its step does not wait
            // for any further load.
            if (v == 0) {
                slot_ += S;
                --skip_;
                return *this;
            }

            // The next slot starts a gap.
            // f is the counter of the slot just past the gap.
            skip_t* f = skip_ - 1 - v;

            // If that slot holds an element, jump over the gap to it.
            // The cast widens the 16-bit v to the type of slot_ before the
            // multiply.
            if (*f == 0) {
                skip_ = f;
                slot_ += (1 + std::uintptr_t(v)) * S;
                return *this;
            }
        } else {
            // Sparse block: gaps are common, so guessing "the next slot is
            // live" would often mispredict.
            // Instead always hop by k = 1 + v slots, which is a single step
            // when v is 0.
            // Each step waits for its counter load, but no branch
            // mispredicts.
            const std::size_t k = 1 + std::size_t(v);
            skip_t* f = skip_ - k;  // the counter of the slot we land on

            if (*f == 0) [[likely]] {
                skip_ = f;
                slot_ += k * S;
                return *this;
            }
        }

        // The hop landed on the tail gap or the guard, so this block has no
        // more elements.
        // next_block() reads the block header to find the next block, and
        // sets the hint for it.
        next_block();
        return *this;
    }

    // --: move to the previous live element, in this block or the one
    // before.
    //
    // Counters run downward in memory, so the previous slot's counter is
    // skip_[1].
    // Its value v is one of three things.
    // 0 means the previous slot holds an element.
    // BEGIN means the current slot is the block's first.
    // Any other value is the length of a gap that ends at the previous slot,
    // so the slot before the gap is 1 + v slots back.
    // That slot's counter holds BEGIN when the gap reaches the start of the
    // block.
    // As in ++, slot_ moves by whole slots, so the hint in bit 0 is kept.
    hive_iterator& operator--() noexcept {
        const skip_t v = skip_[1];  // the previous slot's counter

        if (v == 0) {
            slot_ -= S;
            ++skip_;
            return *this;
        }

        if (v != BEGIN) {
            // f is the counter of the slot just before the gap.
            skip_t* f = skip_ + 1 + v;

            if (*f != BEGIN) {
                skip_ = f;
                slot_ -= (1 + std::uintptr_t(v)) * S;
                return *this;
            }
        }

        // No earlier element in this block.
        // Move to the previous block's last element: its last used slot,
        // stepping back over a gap if that slot was erased.
        group* g = grp()->prev;
        std::size_t j = g->last - 1;
        j -= g->skip[j];
        set(g, j);
        return *this;
    }

    hive_iterator operator++(int) noexcept {
        auto t = *this;
        ++*this;
        return t;
    }
    hive_iterator operator--(int) noexcept {
        auto t = *this;
        --*this;
        return t;
    }

#if MMJ_HIVE_EXTENSIONS  // for hive_block::for_each()
    // f(element) for every live element of first's block, in iteration order, without going
    // through ++: nothing may insert or erase meanwhile, so the end of the block is fixed and
    // no step needs an end-of-block check against the skipfield.
    // hive_block::for_each() finds this by argument-dependent lookup.
    //
    // Dense block (no erased slots below `last`): the elements are exactly the non-dead slots
    // of [0, last), so visit them as contiguous stretches between the marker slots, whose
    // indices follow from the block's geometry. Each stretch is a plain counted loop over
    // adjacent slots, with no skipfield reads, which the compiler can unroll and vectorize.
    //
    // Block with erased slots: step as ++ does (a predicted "next slot is live" branch, or a
    // branch-free hop in a sparse block), but test the index against `last` instead of
    // checking each landing slot for the end of the block; the hop over the tail run lands
    // past `last`.
    //
    // The one dense-or-not test is per block, not per element.
#if MMJ_HIVE_DETAIL_VEC
    // Live-slot mask of slots i .. i + 63, from their 64 skip entries, which start at the
    // lowest address `lo` (counters run downward, so lo[63 - k] is slot i + k's entry): bit k
    // is set when slot i + k is live (its entry is 0).
    static std::uint64_t live_mask64(const skip_t* lo) noexcept {
#if MMJ_HIVE_DETAIL_VEC_NEON
        // Eight entries per load. Narrowed to bytes (0xFF where the entry is 0) and weighted so
        // the entry at p[l] lands on bit 7 - l of the byte, the sum of the lanes is that
        // vector's 8 mask bits in slot order; the vector at lo + 8v covers bits 56 - 8v and up.
        static constexpr std::uint8_t w[8] = {128, 64, 32, 16, 8, 4, 2, 1};
        const uint8x8_t weights = vld1_u8(w);
        std::uint64_t m = 0;
        for (int v = 0; v < 8; ++v) {
            const uint8x8_t z = vmovn_u16(vceqzq_u16(vld1q_u16(lo + 8 * v)));
            m |= std::uint64_t(vaddv_u8(vand_u8(z, weights))) << (56 - 8 * v);
        }
        return m;
#else
        const __m128i zero = _mm_setzero_si128();
        // 8 entries in reverse order: lane l of the result is the entry at p[7 - l].
        const auto rev = [zero](const skip_t* p) {
            __m128i v = _mm_cmpeq_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p)), zero);
            v = _mm_shufflelo_epi16(v, 0x1B);
            v = _mm_shufflehi_epi16(v, 0x1B);
            return _mm_shuffle_epi32(v, 0x4E);
        };
        std::uint64_t m = 0;
        for (int c = 0; c < 4; ++c) {  // bits 16c .. 16c + 15: slots i + 16c ..
            const __m128i z = _mm_packs_epi16(rev(lo + 8 * (7 - 2 * c)), rev(lo + 8 * (6 - 2 * c)));
            m |= std::uint64_t(std::uint16_t(_mm_movemask_epi8(z))) << (16 * c);
        }
        return m;
#endif
    }
    // f(slot i + k) for every bit k set in m, in increasing k.
    template <class F, class At>
    static void visit_mask(F& f, const At& at, std::size_t i, std::uint64_t m) {
        while (m != 0) {
            f(*at(i + std::size_t(std::countr_zero(m))));
            m &= m - 1;
        }
    }
#endif
    template <class F>
    friend void hive_visit_block(const hive_iterator& first, F& f) {
        const group* g = first.grp();
        slot* const s = static_cast<slot*>(g->slots);
        const std::size_t last = g->last;
        const auto at = [s](std::size_t i) {
            return std::launder(reinterpret_cast<pointer>(s + i));
        };

        // More than half full: prefetch ahead of each run of up to 64 slots visited
        // (MMJ_HIVE_CACHE_PREFETCH).
        const bool ahead = detail::prefetch_slots<slot> && 2 * std::size_t(g->size) > last;

        if (dense(g)) {
            for (std::size_t i = 0; i < last;) {
                const std::size_t d = block<T, Storage>::next_dead_from(g, i);  // n if none
                const std::size_t e = d < last ? d : last;
                while (i < e) {
                    const std::size_t c = e - i < 64 ? e : i + 64;
                    if (ahead) detail::prefetch_ahead(s + i, (c - i) * sizeof(slot));
                    for (; i < c; ++i) {
                        f(*at(i));
                    }
                }
                i = e + 1;  // past the marker slot
            }
            return;
        }

        const skip_t* const q = &g->skip[0];  // skip[i] == q[-i]
        const auto skip = [q](std::size_t i) { return std::size_t(q[-std::ptrdiff_t(i)]); };


#if MMJ_HIVE_DETAIL_VEC
        // Slots [0, last) of an unsealed block have skip == 0 exactly when live (skip_slot
        // writes every erased slot's entry, appends write every dead slot's), so the
        // skipfield can be turned into live-slot masks 64 entries at a time, as the bitmap
        // layout stores them, and visited by bit scans: no serial dependence on skip loads
        // and no mispredicted "is the next slot live" branches. (SSE2 or NEON; see
        // MMJ_HIVE_NATIVE_VECTORISED.)
        //
        // A block below a quarter full has more dead weight in the scan than mispredicts to
        // save, so it hops over its runs instead (below). Space sealed by splice may hold stale
        // entries inside runs, so a block with any keeps to the hops too.
        if (g->sealed_from >= last && 4 * std::size_t(g->size) >= last) {
            std::size_t i = 0;
            for (; i + 64 <= last; i += 64) {
                if (ahead) detail::prefetch_ahead(s + i, 64 * sizeof(slot));
                visit_mask(f, at, i, live_mask64(q - (i + 63)));
            }
            if (i < last) {
                std::uint64_t m = 0;  // the last < 64 slots
                for (std::size_t k = 0; i + k < last; ++k) {
                    m |= std::uint64_t(skip(i + k) == 0) << k;
                }
                visit_mask(f, at, i, m);
            }
            return;
        }
#endif

        if (sparse(g)) {
            // Many short runs: hop by 1 + skip[i + 1] every time, as ++ does in a sparse
            // block, so no branch mispredicts.
            for (std::size_t i = skip(0); i < last; i += 1 + skip(i + 1)) {
                f(*at(i));
            }
            return;
        }

        // Few runs: the next slot is usually live, so test that first, as ++ does in a
        // dense-hinted block. The predicted branch keeps the loop from waiting on each skip
        // load. (Finding each live stretch first and visiting it as a counted loop measured
        // slower: the extra pass over the skipfield costs more than the counted loop saves.)
        for (std::size_t i = skip(0); i < last;) {
            f(*at(i));
            const std::size_t v = skip(i + 1);
            if (v == 0) [[likely]] {
                ++i;
            } else {
                i += 1 + v;
            }
        }
    }
#endif

    friend bool operator==(const hive_iterator& a, const hive_iterator& b) noexcept {
        return a.skip_ == b.skip_;  // the hint bit lives in p, so compare q
    }
    // Ordering follows iteration order.
    // Two iterators in the same block share a BASE, and so do the null
    // iterators of an empty hive, which are equal.
    // There, the one further along has the lower counter address, because
    // counters run downward in memory in both layouts.
    // Iterators in different blocks compare by block number, which increases
    // along the block list.
    // The number is read from beside the header pointer, so no header is
    // touched.
    friend std::strong_ordering operator<=>(const hive_iterator& a,
                                            const hive_iterator& b) noexcept {
        const std::uintptr_t a_base = a.base_address();
        const std::uintptr_t b_base = b.base_address();

        if (a_base == b_base) {
            return std::compare_three_way{}(b.skip_, a.skip_);
        }
        // An element above BASE means layout U, as in upper_layout().
        return number_of(reinterpret_cast<const slot*>(a_base), a.address() > a_base) <=>
               number_of(reinterpret_cast<const slot*>(b_base), b.address() > b_base);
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
    // Elements from first to last (negative if last comes first): the rest
    // of first's block, whole blocks in between by their sizes, then the
    // start of last's block.
    friend difference_type distance(const hive_iterator& first,
                                    const hive_iterator& last) noexcept {
        if (first == last) {
            return 0;
        }
        if (last < first) {
            return -distance(last, first);
        }
        group* fg = first.grp();
        group* lg = last.grp();
        if (fg == lg) {
            return difference_type(count(fg, first.idx(fg), last.idx(lg)));
        }
        std::size_t n = count(fg, first.idx(fg), fg->last);
        for (group* g = fg->next; g != lg; g = g->next) {
            n += g->size;
        }
        return difference_type(n + count(lg, lg->skip[0], last.idx(lg)));
    }
#endif
};

}  // namespace skipfield_detail
}  // namespace mmj::containers

#endif  // MMJ_HIVE_SKIPFIELD_ITERATOR_HPP
