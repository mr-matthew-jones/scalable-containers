// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// hive_skipfield/block.hpp — one block of a hive_skipfield hive: its memory layout,
// geometry and markers (namespace mmj::containers::detail).
//
// Part of hive_skipfield.hpp; include that rather than this file. The pieces are:
//
//   hive_skipfield.hpp            the public header: overview, synopsis, includes
//   hive_skipfield/block.hpp      this file: what one block looks like in memory
//   hive_skipfield/iterator.hpp   the iterator: stepping through blocks
//   hive_skipfield/container.hpp       the container: block lists, insert, erase, allocation
//
// Everything here is static: block<T> is a namespace-like class holding the
// types and functions that describe a block of T, shared by the iterator and
// the container. Nothing here depends on the allocator.
//
// ================================================================ the design
//
// Blocks. Elements live in blocks ("groups") of up to about 65,000 slots,
// linked in iteration order. A block's header (struct group) is a small
// separate allocation, so walking the block list touches compact memory.
// Block sizes grow geometrically up to the hive's block-capacity limits.
//
// Skipfield. Each slot has a 16-bit skip entry: 0 for a live slot. A run of
// non-live slots stores its length in its first and last entries, so ++
// and -- cross a whole run in one step (a "jump-counting" skipfield).
//
// Block ends. The unused tail [last, n] is always a run (index n is a
// phantom position, so the tail is never empty), and skip[n + 1] holds a
// fixed nonzero GUARD. So the entry after any element is 0 or a length,
// and a hop always lands on either a live slot (entry 0) or something
// nonzero, the tail start or the guard, which means "end of block".
// skip[-1] == BEGIN marks the start for --. Neither needs the header.
//
// Reflection. Slots always ascend in memory and skip entries always
// descend, mirrored through a per-block point BASE. With e = (p - BASE) / S:
//
//     skip entry of position e  =  ((uint16_t*)BASE)[-1 - e]
//
// Each block takes whichever of two mirrored layouts fits best in the
// memory the allocator actually returned; no alignment slack is requested
// up front:
//
//   U:  [skip ... skip[0] BEGIN][BASE: root][pad][slot 0, slot 1, ...]
//   L:  [marker][slot 0, slot 1, ...][phantom][BASE][... skip[0] BEGIN]
//
// In U, BASE lies on an M boundary and the root there holds marker 0, the
// block number (BASE + 4) and the header pointer (BASE + 8). Slot 0 starts
// a whole number of slots above BASE, so (p - BASE) / S is exact. In L, the
// phantom slots below BASE hold the block number (BASE - 12) and the header
// pointer (BASE - 8).
//
// Markers. Every M bytes (M is a power of two), the slot covering the
// boundary is "dead": it holds a 4-byte marker, the signed byte offset from
// the boundary to BASE. So get_iterator(p) is
//
//     m = p & ~(M - 1);   BASE = m + *(int32_t*)m;   iterator{p, BASE}
//
// Slot states:   live    - holds a T                     skip == 0
//                erased  - reusable, on the free list    skip != 0
//                dead    - holds a marker, never reused  skip != 0
// Iteration only asks "live or not", so erased and dead slots merge into
// the same runs. Whether a slot is dead follows from its address relative
// to the block's first boundary m0, so it is computed (Dp, deadp), never
// stored. Dead slots are never adjacent and never first or last in a
// block, which keeps the run rules small:
//   * a run's free-list node lives in its first erased slot: key(run)
//   * a run of length 1 holding a dead slot is not on the free list
//
#ifndef MMJ_HIVE_SKIPFIELD_BLOCK_HPP
#define MMJ_HIVE_SKIPFIELD_BLOCK_HPP

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <ranges>
#include <type_traits>
#include <version>

#include "../hive_common.hpp"

namespace mmj::containers {


namespace skipfield_detail {

// Balance dead-slot cost (S/M) against the per-block gap (M/B); then enforce
// that slot 0 precedes the first boundary and dead slots are never adjacent.
constexpr std::size_t pick_spacing(std::size_t s, std::size_t h, std::size_t align,
                                   std::size_t want) {
    if (want == 0) {
        std::size_t cap = std::clamp<std::size_t>((std::size_t(1) << 20) / s, 8, 8192), r = 1;
        while ((r + 1) * (r + 1) <= cap) {
            ++r;
        }
        want = s * r;
    }
    return std::bit_ceil(std::max({want, h + s, 2 * s, align}));
}

// Storage: what the allocator means for the layout (hive_link.hpp). With the
// default, raw_storage, links are plain pointers and nothing below changes.
template <class T, class Storage = detail::raw_storage>
struct block {
    // Links kept in memory: raw pointers, or the allocator's fancy pointers.
    // The header pointer written into block memory (the root in U, a phantom
    // slot in L) is a header_word: a self-relative offset for fancy pointers.
    static constexpr bool RELOCATABLE = Storage::relocatable;
    template <class U>
    using stored = typename Storage::template link<U>;
    template <class U>
    using block_link = typename Storage::template block_link<U>;
    struct group;
    using header_word = typename Storage::template header_word<group>;
    static_assert(sizeof(header_word) == 8, "the header word is 8 bytes");
    static header_word encode_header(group* g, const void* at) noexcept {
        return Storage::encode_header(g, at);
    }
    static group* decode_header(header_word w, const void* at) noexcept {
        return Storage::template decode_header<group>(w, at);
    }
    // ------------------------------------------------------------------ storage
    using skip_t = std::uint16_t;
    static constexpr skip_t none = std::numeric_limits<skip_t>::max();

    struct free_node {
        skip_t prev, next;  // neighbouring run keys in this group's free list
    };

    // Alignment >= 4 makes the size a multiple of 4, so a 4-byte marker at an
    // M boundary always lies inside exactly one slot.
    struct alignas(std::max<std::size_t>(alignof(T), 4)) slot {
        std::byte bytes[std::max(sizeof(T), sizeof(free_node))];
    };

    // Skipfield stored downwards from `top` (the root): skip[i] = top[-(i + 1)].
    struct rskip {
        block_link<skip_t> top = nullptr;
        skip_t& operator[](std::size_t i) const noexcept {
            return top[-static_cast<std::ptrdiff_t>(i) - 1];
        }
    };

    struct alignas(16) unit {  // allocation granule
        std::byte bytes[16];
    };

    struct group {
        skip_t n = 0;         // index slots (usable + dead)
        skip_t capacity = 0;  // usable slots
        skip_t last = 0;      // one past the highest index ever used
        skip_t size = 0;
        skip_t free_head = none;
        skip_t next_dead = 0;    // first dead index >= last (or n): appends compare against it
        skip_t sealed_from = 0;  // markers at indices >= this are written lazily, on reuse
        skip_t runs = 0;         // erased runs on the free list (iteration-hint input)
        block_link<slot> slots = nullptr;  // slot 0
        block_link<slot> base = nullptr;   // BASE: the reflection point
        rskip skip;              // skip[i] = top[-(i + 1)]; skip[-1] = BEGIN
        std::size_t org = 0;     // slot 0's offset above m0 (dead-slot geometry)
        stored<group> prev = nullptr;
        stored<group> next = nullptr;
        stored<group> prev_erased = nullptr;
        stored<group> next_erased = nullptr;
        std::uint32_t number = 0;  // order along the list; mirrored in block memory (number_at)
        block_link<std::byte> m0 =
            nullptr;                 // the block's first M boundary (markers count from here)
        stored<unit> raw = nullptr;  // storage allocation to hand back
        std::size_t raw_units = 0;
    };

    struct root {  // U blocks: at BASE (= m0), marker 0, block number, header pointer at +8
        std::uint32_t back;
        std::uint32_t number;
        header_word g;
    };

    // ------------------------------------------------- slot geometry (static)
    static constexpr std::size_t S = sizeof(slot);
    static constexpr std::size_t E0 =
        (sizeof(root) + S - 1) / S;                   // U: first element is E0 slots above BASE
    static constexpr std::size_t OU = E0 * S;         // U: slot 0 offset from m0 (= BASE)
    static constexpr std::size_t OL = alignof(slot);  // L: slot 0 offset from m0 (after its marker)
    // L: phantom slots below BASE: they hold the block number (at BASE - 12)
    // and the header pointer (at BASE - 8), and their skip entries hold skip[n]
    // (tail) and skip[n + 1] (guard), hence at least two.
    static constexpr std::size_t PH = std::max<std::size_t>(2, (4 + sizeof(void*) + S - 1) / S);

    static constexpr std::size_t M = Storage::cap_spacing(
        skipfield_detail::pick_spacing(S, OU, alignof(slot), hive_marker_spacing<T>::value));
    static_assert(M >= std::max({OU + S, 2 * S, alignof(slot)}),
                  "hive_skipfield: this element type is too large for the allocator's "
                  "relocation granularity (it needs about 2 * sizeof(T) <= granularity); "
                  "specialise hive_relocation_granularity for the allocator");
    static constexpr int LOG_M = std::countr_zero(M);

    // Geometry. In both layouts slot i starts at byte m0 + O + i*S, where m0 is
    // the block's first M boundary and O is OU (layout U) or OL (layout L),
    // stored per block as `org`. A slot is dead when it covers a boundary k*M
    // with k >= 1 (boundary 0 is below slot 0 and holds the root or m0 marker).
    //
    // Dp(O, i): dead slots among indices [0, i). The boundaries strictly below
    //   the start of slot i are k*M <= O + i*S - 1, i.e. k = 1 .. (O+i*S-1)/M,
    //   and each lies inside a distinct earlier slot (slots are smaller than M).
    // deadp(O, i): slot i is dead iff one more boundary starts before slot i+1.
    static constexpr std::size_t Dp(std::size_t O, std::size_t i) noexcept {
        return (O + i * S - 1) >> LOG_M;
    }
    static constexpr bool deadp(std::size_t O, std::size_t i) noexcept {
        return Dp(O, i + 1) != Dp(O, i);
    }

    // Index of the r-th non-dead slot ("rank" r) in layout U; used only to size
    // allocation requests. We need the smallest i with i - Dp(OU, i) == r, i.e.
    // the fixed point of i = r + Dp(OU, i). Start at i = r and keep adding the
    // dead slots found below i until no new ones appear: each round only adds
    // dead slots for the newly covered span, which is at most S/M <= 1/2 of the
    // previous span, so it converges in a few rounds. If i itself is dead, the
    // slot of rank r is the next one (dead slots are never adjacent).
    static constexpr std::size_t up_index_of_rank(std::size_t r) noexcept {
        std::size_t i = r;
        for (std::size_t j; (j = r + Dp(OU, i)) != i;) {
            i = j;
        }
        return i + deadp(OU, i);
    }
    static constexpr std::size_t max_usable() noexcept {
        // skip values must stay below BEGIN and END; marker offsets are 32-bit
        std::size_t n =
            std::min<std::size_t>(std::numeric_limits<skip_t>::max() - 2,
                                  (std::numeric_limits<std::int32_t>::max() - 4 * OU) / S);
        return n - Dp(OU, n) - 1;
    }

    // The same geometry for a particular block. live_before(g, i) is the rank of
    // slot i: how many non-dead slots precede it.
    static bool dead(const group* g, std::size_t i) noexcept { return deadp(g->org, i); }
    static std::size_t dead_before(const group* g, std::size_t i) noexcept { return Dp(g->org, i); }
    static std::size_t live_before(const group* g, std::size_t i) noexcept {
        return i - Dp(g->org, i);
    }
    // Index of the non-dead slot with rank r in block g (see up_index_of_rank).
    static std::size_t index_of_rank(const group* g, std::size_t r) noexcept {
        std::size_t i = r;
        for (std::size_t j; (j = r + dead_before(g, i)) != i;) {
            i = j;
        }
        return i + dead(g, i);
    }
    // Smallest dead index >= i, or n if none. Dp(org, i) boundaries lie below
    // slot i, so the next one is k = Dp + 1, inside the slot whose index is
    // (k*M - org) / S.
    static skip_t next_dead_from(const group* g, std::size_t i) noexcept {
        const std::size_t k = Dp(g->org, i) + 1;
        return skip_t(std::min<std::size_t>(g->n, ((k << LOG_M) - g->org) / S));
    }
    // The boundary at or below the start of slot i: its marker is the one
    // get_iterator reads for an element in slot i. 0 means the block's first
    // boundary, whose marker always exists (U's root, L's marker at m0).
    static std::size_t boundary_below(const group* g, std::size_t i) noexcept {
        return (g->org + i * S) >> LOG_M;
    }

    // skip[n + 1] == GUARD (any nonzero value) ends every block; skip[-1] == BEGIN
    // starts it. skip[last] is the tail run's length, n + 1 - last (>= 1).
    static constexpr skip_t GUARD = none;
    static constexpr skip_t BEGIN = none - 1;
    static skip_t tail_len(const group* g) noexcept { return skip_t(g->n + 1 - g->last); }
    // A block's header pointer sits at BASE + 8 in layout U and BASE - 8 in L;
    // `upper` (layout U, p > BASE) says which. Compiles to a conditional move, not a branch.
    static group* group_of(const slot* base, bool upper) noexcept {
        if constexpr (RELOCATABLE) {
            const std::byte* at = reinterpret_cast<const std::byte*>(base) + (upper ? 8 : -8);
            header_word w;
            std::memcpy(&w, at, sizeof w);
            return decode_header(w, at);
        } else {
            // Raw pointers: exactly the code without fancy-pointer support.
            group* g;
            std::memcpy(&g, reinterpret_cast<const std::byte*>(base) + (upper ? 8 : -8), sizeof g);
            return g;
        }
    }
    // The block number is also kept in block memory, next to the header
    // pointer (U: BASE + 4, in the root; L: BASE - 12, in a phantom slot), so
    // ordering iterators in different blocks needs no header read.
    static std::byte* number_at(const slot* base, bool upper) noexcept {
        return const_cast<std::byte*>(reinterpret_cast<const std::byte*>(base)) + (upper ? 4 : -12);
    }
    static std::uint32_t number_of(const slot* base, bool upper) noexcept {
        std::uint32_t v;
        std::memcpy(&v, number_at(base, upper), sizeof v);
        return v;
    }
    static void set_number(group* g, std::uint32_t v) noexcept {
#ifdef MMJ_HIVE_SKIPFIELD_NUMBER_LIMIT  // testing only: wrap like a full uint32 would
        v %= std::uint32_t(MMJ_HIVE_SKIPFIELD_NUMBER_LIMIT + 1);
#endif
        g->number = v;
        std::memcpy(number_at(g->base, upper_layout(g)), &v, sizeof v);
    }

    // True if block g uses layout U, with its slots above BASE.
    static bool upper_layout(const group* g) noexcept { return g->slots > g->base; }

    // A run [start, start+len) is on the free list unless it is a lone dead slot.
    static bool listed(const group* g, std::size_t start, std::size_t len) noexcept {
        return len > 1 || (len == 1 && !dead(g, start));
    }
    static std::size_t key(const group* g, std::size_t start) noexcept {
        return start + dead(g, start);
    }

    // ----------------------------------------------------------------- markers
    // Write the marker on boundary k (k >= 1) of block g: the signed byte offset
    // from that boundary to the block's BASE. Boundary 0 is written when the
    // block is created (U: the root at BASE; L: the marker at m0).
    static void write_marker(group* g, std::size_t k) noexcept {
        std::byte* at = g->m0 + (k << LOG_M);
        const std::int32_t to_base =
            std::int32_t(reinterpret_cast<std::byte*>(static_cast<slot*>(g->base)) - at);
        std::memcpy(at, &to_base, sizeof to_base);
    }

    // get_iterator's half: the BASE of the block holding address addr. Round
    // down to the marker spacing M; the marker on that boundary holds the
    // signed distance in bytes from the boundary to BASE.
    static slot* base_from_marker(std::uintptr_t addr) noexcept {
        const auto m = addr & ~std::uintptr_t(M - 1);
        std::int32_t to_base;
        std::memcpy(&to_base, reinterpret_cast<const void*>(m), sizeof to_base);
        return reinterpret_cast<slot*>(m + to_base);
    }
    // The skip counter of the element in slot elem: its mirror image through
    // BASE, ((uint16_t*)BASE)[-1 - e] with e = elem - base (negative in L).
    static skip_t* counter_of(slot* base, slot* elem) noexcept {
        return reinterpret_cast<skip_t*>(base) - 1 - (elem - base);
    }

    // Appending has reached a marker slot: step over it.
    static void pass_dead_slot(group* g) noexcept;

    // --------------------------------------------- per-group free list of runs
    // Each block's erased runs form a doubly linked list keyed by each run's
    // first erased slot; the links (free_node) live in that slot. relink points
    // a node's neighbours at new targets: a = the predecessor's `next` (or the
    // list head), b = the successor's `prev`. That serves both for unlinking
    // (a = n.next, b = n.prev) and for moving a node to a new slot (a = b = to).
    // Adding and removing runs also updates the hive's list of blocks with
    // runs, so those two steps (push_run, drop_run) live in the container.
    static free_node& node(group* g, std::size_t i) noexcept {
        return *std::launder(reinterpret_cast<free_node*>(g->slots + i));
    }
    static void put_node(group* g, std::size_t i, free_node n) noexcept {
        ::new (static_cast<void*>(g->slots + i)) free_node(n);
    }
    static void relink(group* g, free_node n, skip_t a, skip_t b) noexcept {
        // The link that points at this node is either the list head (if the
        // node is first) or its predecessor's `next`.
        skip_t& into = n.prev == none ? g->free_head : node(g, n.prev).next;
        into = a;
        if (n.next != none) {
            node(g, n.next).prev = b;
        }
    }
    static void move_run(group* g, free_node n, std::size_t to) noexcept {
        put_node(g, to, n);
        relink(g, n, skip_t(to), skip_t(to));
    }

    // ---------------------------------------------------------- empty blocks
    // Reset an empty block's own state to just-allocated: no elements, the
    // whole block one tail gap. Markers already written stay valid, since the
    // layout does not change. The list links are the container's business.
    static void reset(group* g) noexcept {
        g->last = 0;
        g->size = 0;
        g->next_dead = next_dead_from(g, 0);
        g->sealed_from = g->n;     // appends write their own markers again
        g->skip[0] = tail_len(g);  // empty: the whole block is the tail gap
        g->free_head = none;
        g->runs = 0;
    }

    // ------------------------------------------------------------ layout
    struct layout {
        bool low = false;       // layout L (else U)
        std::size_t n = 0;      // slot positions, including dead ones
        std::size_t cap = 0;    // usable slots: n minus the dead ones
        std::uintptr_t m0 = 0;  // the block's first boundary (BASE itself in U)
    };

    // Trim a candidate layout to a usable last slot and at most cmax slots.
    static void fit(layout& L, std::size_t cmax) noexcept;
    // Bytes layout U needs below BASE: one counter for each root slot, each of
    // the n slots, the phantom slot n and the guard.
    static constexpr std::size_t below_u(std::size_t n) noexcept { return 2 * (E0 + n + 2); }
    // Bytes layout L needs from m0: the first marker, n slots and PH phantom
    // slots, then one counter each for those slots plus BEGIN.
    static constexpr std::size_t span_l(std::size_t n) noexcept {
        return OL + (n + PH) * S + 2 * (n + PH + 1);
    }

    // Choose the best block layout in the memory [a, a + bytes).
    static layout plan(std::uintptr_t a, std::size_t bytes, std::size_t cmax) noexcept;

    // Set up a new block in the storage [raw, raw + units) according to layout
    // L: construct its header in `header` (raw memory for one group), and write
    // the in-block parts: the root or first marker, the header pointer, and
    // the skipfield's fixed BEGIN and GUARD entries.
    static group* format(void* header, const layout& L, unit* raw, std::size_t units) noexcept;
};

// ============================================================== out of class

// Appending has reached a dead slot (last == next_dead). Write its marker,
// find the next dead slot, and make this slot part of a run: it extends a
// run ending at i - 1 if there is one (i > 0, as slot 0 is never dead). A
// dead slot is never listed, so the free list does not change.
template <class T, class Storage>
void block<T, Storage>::pass_dead_slot(group* g) noexcept {
    const std::size_t i = g->last;
    write_marker(g, boundary_below(g, i + 1));  // the boundary inside slot i
    g->next_dead = next_dead_from(g, i + 1);
    // The dead slot joins any gap ending just before it.
    const std::size_t left = g->skip[i - 1];  // i > 0: slot 0 is never dead
    g->skip[i - left] = skip_t(left + 1);
    g->skip[i] = skip_t(left + 1);

    // Appending continues after it; the tail gap starts one slot later.
    g->last = skip_t(i + 1);
    g->skip[i + 1] = tail_len(g);
}

// Trim a candidate layout: its top slot must not be dead (so a block's last
// index is usable), and its usable slots must not exceed cmax. Removing
// slots can remove dead slots too, so repeat until both hold.
template <class T, class Storage>
void block<T, Storage>::fit(layout& L, std::size_t cmax) noexcept {
    const std::size_t O = L.low ? OL : OU;
    L.n = std::min<std::size_t>(L.n, std::numeric_limits<skip_t>::max() - 2);
    for (;;) {
        if (L.n && deadp(O, L.n - 1)) {
            --L.n;
        }
        L.cap = L.n - Dp(O, L.n);
        if (L.cap <= cmax) {
            return;
        }
        L.n -= L.cap - cmax;
    }
}

// Choose the layout with the most usable slots in the memory [a, a + bytes)
// the allocator returned. m0 is the first M boundary at or above a.
//   U, gap:     BASE = m0, with the skipfield in the gap [a, m0) below it.
//   L:          marker at m0; slots, phantom, BASE and skipfield above it.
//   U, raised:  BASE on the first boundary with room below it for the
//               skipfield. That room grows with n, so binary-search the
//               largest n whose layout still fits.
// Each candidate is trimmed by fit(); the most usable slots wins.
template <class T, class Storage>
auto block<T, Storage>::plan(std::uintptr_t a, std::size_t bytes,
                             std::size_t cmax) noexcept -> layout {
    const std::uintptr_t end = a + bytes;
    const std::uintptr_t mask = ~std::uintptr_t(M - 1);
    const std::uintptr_t m0 = (a + M - 1) & mask;  // first boundary at or above a
    layout best;

    auto consider = [&](layout L) {
#ifdef MMJ_HIVE_SKIPFIELD_FORCE  // testing only: 1 = U blocks only, 2 = L blocks only
        if (L.low != (MMJ_HIVE_SKIPFIELD_FORCE == 2)) {
            return;
        }
#endif
        fit(L, cmax);
        if (L.cap > best.cap) {
            best = L;
        }
    };

    // U with BASE at m0 and the counters in the gap below it.
    // n is limited both by the slot room above BASE and by the counter room
    // below it.
    if (m0 + OU + S <= end && m0 - a >= below_u(1)) {
        const std::size_t slot_room = (end - m0 - OU) / S;
        const std::size_t counter_room = (m0 - a) / 2 - E0 - 2;
        consider({false, std::min(slot_room, counter_room), 0, m0});
    }

    // L starting at m0.
    // Each slot costs S bytes plus a 2-byte counter; take off the fixed
    // parts of span_l first.
    if (m0 + span_l(1) <= end) {
        const std::size_t fixed = OL + PH * S + 2 * PH + 2;
        consider({true, (end - m0 - fixed) / (S + 2), 0, m0});
    }

    // U with BASE raised to the first boundary that leaves room below it for
    // the counters.
    // More slots need more counter room, which can push BASE up a boundary,
    // so binary-search for the largest n that still fits.
    std::size_t lo = 0;
    std::size_t hi = std::numeric_limits<skip_t>::max() - 2;
    while (lo < hi) {
        const std::size_t mid = (lo + hi + 1) / 2;
        const std::uintptr_t m = (a + below_u(mid) + M - 1) & mask;
        if (m + OU + mid * S <= end) {
            lo = mid;
        } else {
            hi = mid - 1;
        }
    }
    if (lo) {
        consider({false, lo, 0, (a + below_u(lo) + M - 1) & mask});
    }
    return best;
}

template <class T, class Storage>
auto block<T, Storage>::format(void* header, const layout& L, unit* raw,
                               std::size_t units) noexcept -> group* {
    group* g = ::new (header) group{};
    auto* m0 = reinterpret_cast<std::byte*>(L.m0);
    const std::size_t n = L.n;
    g->m0 = m0;
    g->n = skip_t(n);
    skip_t* top;
    if (!L.low) {
        // U: [counters][BASE = m0: root][slots]
        // The root holds marker 0 (distance 0 to BASE), the block number and
        // the header pointer. set_number fills in the number when the block
        // is linked.
        if constexpr (RELOCATABLE) {
            ::new (static_cast<void*>(m0)) root{0, 0, encode_header(g, m0 + 8)};
        } else {
            ::new (static_cast<void*>(m0)) root{0, 0, g};
        }
        g->base = reinterpret_cast<slot*>(m0);
        g->slots = reinterpret_cast<slot*>(m0 + OU);
        g->org = OU;
        top = reinterpret_cast<skip_t*>(m0) - E0;
    } else {
        // L: [marker at m0][slots][phantom slots: number, header pointer][BASE][counters]
        // The marker at m0 holds the distance up to BASE.
        std::byte* base = m0 + OL + (n + PH) * S;
        if constexpr (RELOCATABLE) {
            const header_word w = encode_header(g, base - sizeof w);
            std::memcpy(base - sizeof w, &w, sizeof w);
        } else {
            std::memcpy(base - sizeof g, &g, sizeof g);
        }
        const std::int32_t to_base = std::int32_t(base - m0);
        std::memcpy(m0, &to_base, sizeof to_base);
        g->base = reinterpret_cast<slot*>(base);
        g->slots = reinterpret_cast<slot*>(m0 + OL);
        g->org = OL;
        top = reinterpret_cast<skip_t*>(base) + PH + n;
    }
    // The counters' fixed flags: BEGIN before slot 0, GUARD after phantom n.
    // An empty block is one tail gap, starting at slot 0.
    g->skip = rskip{top};
    top[0] = BEGIN;          // skip[-1]
    g->skip[n + 1] = GUARD;  // permanent
    g->skip[0] = tail_len(g);
    g->next_dead = next_dead_from(g, 0);
    g->sealed_from = g->n;
    g->capacity = skip_t(L.cap);
    g->raw = raw;
    g->raw_units = units;
    return g;
}

}  // namespace skipfield_detail
}  // namespace mmj::containers

#endif  // MMJ_HIVE_SKIPFIELD_BLOCK_HPP
