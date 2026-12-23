// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// hive_bitmap/block.hpp — one block of a hive_bitmap: its
// memory layout, bitmaps and markers (namespace mmj::containers::bitmap_detail).
//
// Part of hive_bitmap.hpp; include that rather than this file. The
// pieces are:
//
//   hive_bitmap.hpp            overview; includes the rest
//   hive_bitmap/block.hpp      this file: what one block looks like
//   hive_bitmap/iterator.hpp   the cached-word iterator
//   hive_bitmap/container.hpp  block lists, insert, erase, allocation
//
// Everything here is static: block<T> is a namespace-like class holding the
// types and functions that describe a block of T, shared by the iterator and
// the container. Nothing here depends on the allocator.
//
// How it works
//
//   A hive is a doubly linked list of blocks. Each block has a small header,
//   allocated on its own, and one storage allocation holding:
//
//     slots[n]     element storage, starting at an M-aligned address m0
//     live[]       one bit per slot: 1 = live element
//     free[]       one bit per slot: 1 = usable and empty (not live, not dead)
//     markers      one 8-byte copy of the header pointer per M boundary
//
//   The header keeps two 64-bit summary words over the bitmaps:
//     live_summary  bit w set when live[w] has any bit set
//     free_summary  bit w set when free[w] has any bit set
//   so finding the next live slot, or a free slot, is at most two bit scans.
//   Two summary levels of 64 bits cover 64 x 64 = 4096 slots, which is the
//   largest block. (A fixed cap does not affect complexity: a hive never moves
//   elements, so it needs no geometric growth; see the notes in the reply.)
//
// Markers: get_iterator(p) in O(1)
//
//   Every M bytes (M a power of two) there is a boundary. The 8 bytes just
//   below each boundary hold the block's header pointer. To find the block of
//   an element pointer p:
//
//     boundary = p rounded down to a multiple of M
//     header   = the pointer stored at boundary - 8
//
//   Slot 0 sits exactly on the first boundary m0, so the marker for it is
//   just below the slots. Later boundaries fall inside the slot array: the
//   slots their 8 marker bytes overlap are *dead*: never used for elements,
//   their bits always 0, so iteration skips them like erased slots. Which
//   slots are dead depends only on S and M, because m0 is M-aligned, so one
//   compile-time table describes every block.
//
//   Block storage (decimal example, S = 10, M = 100, low addresses at top):
//
//     raw allocation start
//     [bitmap words]           (here, or after the slots: whichever fits)
//     [marker: header ptr]     m0 - 8 .. m0
//     slot 0                   m0 = 1000 (a multiple of M)
//     slot 1 .. slot 8         1010 .. 1089
//     slot 9  DEAD             1090 .. 1099 holds the marker for 1100
//     slot 10                  1100
//     ...
//
#ifndef MMJ_HIVE_BITMAP_BLOCK_HPP
#define MMJ_HIVE_BITMAP_BLOCK_HPP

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

namespace mmj::containers {
namespace bitmap_detail {

constexpr std::size_t isqrt(std::size_t x) {
    std::size_t r = 0;
    while ((r + 1) * (r + 1) <= x) {
        ++r;
    }
    return r;
}

// Marker spacing. Automatic: balance the marker cost per block (8 bytes per
// M) against the alignment slack a block may lose below its first boundary
// (up to M), for a full-size block of 4096 slots: M ~ sqrt(8 * 4096 * S).
// Always at least room for one slot and a marker between boundaries.
constexpr std::size_t pick_spacing(std::size_t s, std::size_t align, std::size_t want) {
    if (want == 0) {
        want = isqrt(8 * 4096 * s);
    }
    return std::bit_ceil(std::max({want, s + 8, 2 * s, align, std::size_t(16)}));
}

// Storage: what the allocator means for the layout (hive_link.hpp). With the
// default, raw_storage, links are plain pointers and nothing below changes.
template <class T, class Storage = detail::raw_storage>
struct block {
    // Links kept in memory: raw pointers, or the allocator's fancy pointers.
    static constexpr bool RELOCATABLE = Storage::relocatable;
    template <class U>
    using stored = typename Storage::template link<U>;
    template <class U>
    using block_link = typename Storage::template block_link<U>;
    // ------------------------------------------------------------------ storage
    using word_t = std::uint64_t;
    static constexpr std::size_t WORD_BITS = 64;
    static constexpr std::size_t MAX_SLOTS = WORD_BITS * WORD_BITS;  // two summary levels

    struct alignas(T) slot {
        std::byte bytes[sizeof(T)];
    };
    static constexpr std::size_t S = sizeof(slot);
    static constexpr std::size_t M = Storage::cap_spacing(
        bitmap_detail::pick_spacing(S, alignof(slot), detail::marker_spacing_v<T>));
    static_assert(M >= std::max({S + 8, 2 * S, alignof(slot), std::size_t(16)}),
                  "hive_bitmap: this element type is too large for the allocator's "
                  "relocation granularity (it needs 2 * sizeof(T) <= granularity); "
                  "specialise hive_relocation_granularity for the allocator");

    // Raw storage is allocated in units aligned for both slots and words.
    static constexpr std::size_t UNIT = std::max(alignof(slot), alignof(word_t));
    struct alignas(UNIT) unit {
        std::byte bytes[UNIT];
    };

    struct group {
        block_link<slot> slots = nullptr;    // slot 0, at an M boundary
        block_link<word_t> words = nullptr;  // live bits, plus one spare zero word at the end
        block_link<word_t> frees =
            nullptr;                   // free bits, the same length, right after the live bits
        stored<group> prev = nullptr;  // active list (reserved list uses next only)
        stored<group> next = nullptr;
        stored<group> prev_free = nullptr;  // list of active blocks with a usable free slot
        stored<group> next_free = nullptr;
        std::size_t number = 0;  // increasing along the active list
        word_t live_summary = 0;
        word_t free_summary = 0;
        std::uint16_t n = 0;         // slots, dead ones included
        std::uint16_t capacity = 0;  // usable slots: n minus the dead ones
        std::uint16_t size = 0;      // live elements
        stored<unit> raw = nullptr;  // the storage allocation, for deallocation
        std::size_t units = 0;
    };

    // ------------------------------------------------------------ bit helpers
    // The lowest k bits set (all bits when k >= 64).
    static constexpr word_t low_bits(std::size_t k) noexcept {
        return k >= WORD_BITS ? ~word_t(0) : (word_t(1) << k) - 1;
    }
    static constexpr std::size_t word_count(std::size_t n) noexcept {
        return n / WORD_BITS + 1;  // the extra word keeps bit n (one past the end) readable
    }
    // The index of the lowest set bit of w, which must not be 0. std::countr_zero also has to
    // give an answer for 0, which without BMI costs a test and a conditional move or branch.
    static constexpr std::size_t lowest_bit(word_t w) noexcept {
#if defined(__GNUC__) || defined(__clang__)
        return std::size_t(__builtin_ctzll(w));
#else
        return std::size_t(std::countr_zero(w));
#endif
    }
    // Bits of word w that are real slot indices below n.
    static constexpr word_t valid_bits(std::size_t n, std::size_t w) noexcept {
        return w * WORD_BITS >= n ? 0 : low_bits(n - w * WORD_BITS);
    }

    // Dead slots. Slot i covers bytes [i*S, (i+1)*S) from m0. The first
    // boundary above its start is j*M with j = i*S/M + 1; the slot is dead
    // when it overlaps that boundary's marker bytes [j*M - 8, j*M).
    static constexpr bool is_dead(std::size_t i) noexcept {
        const std::size_t boundary = (i * S / M + 1) * M;
        return boundary - 8 < (i + 1) * S;
    }
    static constexpr std::array<word_t, WORD_BITS + 1> make_dead_table() noexcept {
        std::array<word_t, WORD_BITS + 1> t{};
        for (std::size_t i = 0; i < MAX_SLOTS; ++i) {
            if (is_dead(i)) {
                t[i / WORD_BITS] |= word_t(1) << (i % WORD_BITS);
            }
        }
        return t;
    }
    static constexpr std::array<word_t, WORD_BITS + 1> DEAD = make_dead_table();

    // USABLE[n]: usable (not dead) slots among [0, n), for every n.
    static constexpr std::array<std::uint16_t, MAX_SLOTS + 1> make_usable_table() noexcept {
        std::array<std::uint16_t, MAX_SLOTS + 1> t{};
        for (std::size_t i = 0; i < MAX_SLOTS; ++i) {
            t[i + 1] = std::uint16_t(t[i] + (is_dead(i) ? 0 : 1));
        }
        return t;
    }
    static constexpr std::array<std::uint16_t, MAX_SLOTS + 1> USABLE = make_usable_table();

    static constexpr std::size_t usable(std::size_t n) noexcept { return USABLE[n]; }

    // The fewest slots holding `cap` usable ones (USABLE is non-decreasing).
    static constexpr std::size_t slots_for(std::size_t cap) noexcept {
        return std::size_t(std::lower_bound(USABLE.begin(), USABLE.end(), cap) - USABLE.begin());
    }
    static constexpr std::size_t HARD_MAX = usable(MAX_SLOTS);

    // Bits of word w that an empty block may use: real slots, not dead.
    static word_t usable_bits(std::size_t n, std::size_t w) noexcept {
        return valid_bits(n, w) & ~DEAD[w];
    }

    // Live elements among slot indices [from, to) of one block.
    static std::size_t count_live(const group* g, std::size_t from, std::size_t to) noexcept {
        if (from >= to) {
            return 0;
        }
        std::size_t total = 0;
        const std::size_t first = from / WORD_BITS;
        const std::size_t last = (to - 1) / WORD_BITS;
        for (std::size_t w = first; w <= last; ++w) {
            word_t bits = g->words[w];
            if (w == first) {
                bits &= ~low_bits(from % WORD_BITS);
            }
            if (w == last) {
                bits &= low_bits(to - last * WORD_BITS);
            }
            total += std::popcount(bits);
        }
        return total;
    }

    // Live elements at index i or above. Counts the shorter side of i, so
    // entering a block at either end costs nothing.
    static std::size_t live_from(const group* g, std::size_t i) noexcept {
        if (i >= g->n) {
            return 0;
        }
        if (i < g->n - i) {
            return g->size - count_live(g, 0, i);
        }
        return count_live(g, i, g->n);
    }

    // Index of the k-th (from 0) live element at or after slot `from`.
    // Precondition: there are more than k of them in this block.
    static std::size_t select_live(const group* g, std::size_t from, std::size_t k) noexcept {
        std::size_t w = from / WORD_BITS;
        word_t bits = g->words[w] & ~low_bits(from % WORD_BITS);
        for (;;) {
            const std::size_t here = std::popcount(bits);
            if (k < here) {
                break;
            }
            k -= here;
            ++w;
            bits = g->words[w];
        }
        // Drop the k lowest set bits; the lowest remaining one is the answer.
        for (; k != 0; --k) {
            bits &= bits - 1;
        }
        return w * WORD_BITS + std::countr_zero(bits);
    }

    static std::size_t first_live(const group* g) noexcept {
        const std::size_t w = std::countr_zero(g->live_summary);
        return w * WORD_BITS + std::countr_zero(g->words[w]);
    }
    static std::size_t last_live(const group* g) noexcept {
        const std::size_t w = WORD_BITS - 1 - std::countl_zero(g->live_summary);
        return w * WORD_BITS + (WORD_BITS - 1 - std::countl_zero(g->words[w]));
    }

    // ----------------------------------------------------------------- markers
    // get_iterator's half: the header of the block holding address addr.
    // Round down to the marker spacing M; the 8 bytes just below that
    // boundary hold the block's header pointer. (With a fancy-pointer
    // allocator they hold the header's distance from the marker itself, which
    // stays right when the memory moves: see header_word in hive_link.hpp.)
    using header_word = typename Storage::template header_word<group>;
    static_assert(sizeof(header_word) == 8, "a marker is 8 bytes");
    static group* header_at(std::uintptr_t addr) noexcept {
        const std::uintptr_t boundary = addr & ~std::uintptr_t(M - 1);
        const void* at = reinterpret_cast<const void*>(boundary - sizeof(header_word));
        if constexpr (RELOCATABLE) {
            header_word w;
            std::memcpy(&w, at, sizeof w);
            return Storage::template decode_header<group>(w, at);
        } else {
            group* g;
            std::memcpy(&g, at, sizeof g);
            return g;
        }
    }

    // ------------------------------------------------------------------ bitmap
    // The lowest free slot of word w (whose free bits are f) becomes live.
    // f & (f - 1) clears the lowest set bit and f & -f isolates it, without
    // waiting for the bit index: consecutive inserts into one word form a
    // chain, so keeping each step short matters. Returns true when that was
    // the block's last free slot (the container then takes it off its list).
    // The summaries are written only when the word's first slot becomes live
    // or its last free one is taken, not on every insert.
    static bool take_lowest_free(group* g, std::size_t w, word_t f) noexcept {
        const word_t rest = f & (f - 1);
        g->frees[w] = rest;
        const word_t live = g->words[w];
        g->words[w] = live | (f & (~f + 1));
        if (live == 0) [[unlikely]] {
            g->live_summary |= word_t(1) << w;
        }
        if (rest == 0) [[unlikely]] {
            g->free_summary &= ~(word_t(1) << w);
            return g->free_summary == 0;
        }
        return false;
    }

    // Free slot i becomes live: move its bit from free to live, and keep
    // both summaries in step.
    static void mark_live(group* g, std::size_t i) noexcept {
        const std::size_t w = i / WORD_BITS;
        const word_t bit = word_t(1) << (i % WORD_BITS);
        g->words[w] |= bit;
        g->live_summary |= word_t(1) << w;
        g->frees[w] &= ~bit;
        if (g->frees[w] == 0) {
            g->free_summary &= ~(word_t(1) << w);
        }
    }
    // Live slot i becomes free again.
    static void clear_live(group* g, std::size_t i) noexcept {
        const std::size_t w = i / WORD_BITS;
        const word_t bit = word_t(1) << (i % WORD_BITS);
        g->words[w] &= ~bit;
        if (g->words[w] == 0) {
            g->live_summary &= ~(word_t(1) << w);
        }
        g->frees[w] |= bit;
        g->free_summary |= word_t(1) << w;
    }
    // An empty block: no live bits, and every usable slot free.
    static void reset_bits(group* g) noexcept {
        const std::size_t count = word_count(g->n);
        g->live_summary = 0;
        g->free_summary = 0;
        for (std::size_t w = 0; w < count; ++w) {
            g->words[w] = 0;
            g->frees[w] = usable_bits(g->n, w);
            if (g->frees[w] != 0) {
                g->free_summary |= word_t(1) << w;
            }
        }
    }

    // ------------------------------------------------------------------ layout
    // Where a block goes inside the memory [a, a + bytes).
    struct layout {
        std::uintptr_t m0 = 0;     // slot 0, on an M boundary
        std::uintptr_t words = 0;  // bitmap
        std::size_t n = 0;         // slots
    };

    // Choose the layout with the most usable slots, at most cmax of them.
    // m0 is the first boundary with room below it for the first marker; the
    // bitmap goes in the gap below that marker if it fits, or else after the slots.
    static layout plan(std::uintptr_t a, std::size_t bytes, std::size_t cmax) noexcept {
        const std::uintptr_t end = a + bytes;
        const std::uintptr_t m0 = (a + sizeof(group*) + M - 1) & ~std::uintptr_t(M - 1);
        layout best;
        if (m0 + S > end) {
            return best;
        }
        const std::size_t slot_room = std::min<std::size_t>((end - m0) / S, MAX_SLOTS);
        const std::size_t limit = std::min(slot_room, slots_for(std::min(cmax, HARD_MAX)));

        // Bitmap in the gap below the first marker.
        const std::uintptr_t marker = m0 - sizeof(group*);
        // Two bitmaps of word_count(n) words each, and word_count(n) = n/64 + 1.
        const std::size_t gap_words = (marker - a) / sizeof(word_t);
        if (gap_words >= 2) {
            const std::size_t n = std::min(limit, (gap_words / 2) * WORD_BITS - 1);
            best = {m0, marker - 2 * word_count(n) * sizeof(word_t), n};
        }

        // Bitmap after the slots: shrink n until both fit.
        auto words_after = [&](std::size_t n) {
            return (m0 + n * S + alignof(word_t) - 1) & ~std::uintptr_t(alignof(word_t) - 1);
        };
        std::size_t n = limit;
        while (n > best.n && words_after(n) + 2 * word_count(n) * sizeof(word_t) > end) {
            --n;
        }
        if (n > best.n) {
            best = {m0, words_after(n), n};
        }
        return best;
    }

    // Set up a new block in the storage [raw, raw + units) according to layout
    // L: construct its header in `header` (raw memory for one group), clear its
    // bitmaps, and write a marker below every boundary that has a slot
    // starting at or above it: the first just below slot 0, the rest in dead
    // slots.
    static group* format(void* header, const layout& L, unit* raw, std::size_t units) noexcept {
        group* g = ::new (header) group{};
        g->slots = reinterpret_cast<slot*>(L.m0);
        g->words = reinterpret_cast<word_t*>(L.words);
        g->frees = g->words + word_count(L.n);
        g->n = std::uint16_t(L.n);
        g->capacity = std::uint16_t(usable(L.n));
        g->raw = raw;
        g->units = units;
        reset_bits(g);

        const std::uintptr_t last_slot = L.m0 + (L.n - 1) * S;
        for (std::uintptr_t b = L.m0; b <= last_slot; b += M) {
            void* at = reinterpret_cast<void*>(b - sizeof(header_word));
            if constexpr (RELOCATABLE) {
                const header_word w = Storage::encode_header(g, at);
                std::memcpy(at, &w, sizeof w);
            } else {
                std::memcpy(at, &g, sizeof g);
            }
        }
        return g;
    }
};

}  // namespace bitmap_detail
}  // namespace mmj::containers

#endif  // MMJ_HIVE_BITMAP_BLOCK_HPP
