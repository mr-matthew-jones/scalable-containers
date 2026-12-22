// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
//
// fancy_pointer_check.cpp — the three hives with a fancy-pointer allocator
// (offset pointers, tests/hive/support/offset_arena.hpp).
//
//   in place     the hive object lives in ordinary memory and only its blocks
//                come from the arena; nothing moves. The whole interface.
//   relocate     the hive object itself is built inside the arena, which is
//                then copied to another address and the old copy revoked, as
//                when a second process maps the same shared memory.
//   save/load    the arena is written to a file and read back at another
//                address: binary serialisation of a whole hive, with no
//                per-element work. Twice, with changes in between.
//   large        elements of 1024 and 2048 bytes, whose automatic marker
//                spacing would exceed the page size, so the relocation
//                granularity cap must apply (moves are 4096 bytes more than a
//                multiple of 65536, the worst a page-aligned mapping does).
//   skewed       a move that is not a multiple of a page: hive_simple has no
//                markers and still works; the scalable hives do not support
//                it, so they are not run.
//
// Each case is a test; save/load writes its arena to a file in the temporary folder.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

#include "hive/hive.hpp"
#include "hive/hive_simple.hpp"
#include "support/offset_arena.hpp"

namespace mc = mmj::containers;
using mmj_test::arena;
using mmj_test::arena_allocator;

// An element of `Bytes` bytes: a key and padding.
template <std::size_t Bytes>
struct item {
    long key = 0;
    std::array<char, Bytes - sizeof(long)> pad{};
    item() = default;
    explicit item(long k) : key(k) { pad[0] = char(k); }
    friend bool operator==(const item& a, const item& b) { return a.key == b.key; }
    friend bool operator<(const item& a, const item& b) { return a.key < b.key; }
};

template <class T, class A>
using bitmap_hive = mc::detail::hive_bitmap<T, A>;
template <class T, class A>
using skipfield_hive = mc::detail::hive_skipfield<T, A>;
template <class T, class A>
using simple_hive = mc::hive_simple<T, A>;

template <class H>
long sum_of(const H& h) {
    long s = 0;
    for (const auto& x : h) {
        s += x.key;
        EXPECT_TRUE(x.pad[0] == char(x.key));
    }
    return s;
}

// Insert 0..n-1, erase multiples of 3; return the sum of what is left.
template <class H>
long populate(H& h, long n) {
    for (long i = 0; i < n; ++i) {
        h.emplace(i);
    }
    long sum = 0;
    for (auto it = h.begin(); it != h.end();) {
        if (it->key % 3 == 0) {
            it = h.erase(it);
        } else {
            sum += it->key;
            ++it;
        }
    }
    return sum;
}

template <class H>
typename H::const_pointer fancy(const typename H::value_type* p) {
    return std::pointer_traits<typename H::const_pointer>::pointer_to(*p);
}

// ---------------------------------------------------------------- in place
template <template <class, class> class Hive, std::size_t Bytes>
void in_place() {
    using T = item<Bytes>;
    using A = arena_allocator<T>;
    using H = Hive<T, A>;
    static_assert(!std::is_pointer_v<typename H::pointer>);
    auto* ar = arena::create(std::size_t(1) << 30);
    {
        H h{A(ar)};
        EXPECT_TRUE(h.get_allocator() == A(ar));
        const long n = 30000;
        const long sum = populate(h, n);
        EXPECT_TRUE(sum_of(h) == sum);
        EXPECT_TRUE(h.size() == std::size_t(n - (n + 2) / 3));

        // get_iterator through the allocator's const_pointer type, and back.
        std::vector<typename H::iterator> walk;
        for (auto it = h.begin(); it != h.end(); ++it) {
            walk.push_back(it);
        }
        for (std::size_t k = 0; k < walk.size(); k += 37) {
            auto it = h.get_iterator(fancy<H>(&*walk[k]));
            EXPECT_TRUE(it == walk[k]);
        }
        EXPECT_TRUE(std::distance(h.begin(), h.end()) == std::ptrdiff_t(h.size()));
        EXPECT_TRUE(std::next(h.begin(), 1000) == walk[1000]);

        // blocks() and for_each, as for any hive.
        std::size_t in_blocks = 0;
        for (auto b : h.blocks()) {
            in_blocks += b.size();
        }
        EXPECT_TRUE(in_blocks == h.size());
        long fe = 0;
        h.for_each([&](T& x) { fe += x.key; });
        EXPECT_TRUE(fe == sum);
        long by_range = 0;
        for (T& x : h.blockwise_elements()) by_range += x.key;
        EXPECT_TRUE(by_range == sum);

        // Refill erased slots; copy, move, swap, splice, assign.
        for (long i = 0; i < 5000; ++i) {
            h.emplace(-1);
        }
        H c(h);
        EXPECT_TRUE(sum_of(c) == sum_of(h));
        H m(std::move(c));
        EXPECT_TRUE(sum_of(m) == sum_of(h));
        H other{A(ar)};
        populate(other, 3000);
        const long both = sum_of(h) + sum_of(other);
        h.splice(other);
        EXPECT_TRUE(other.empty());
        EXPECT_TRUE(sum_of(h) == both);
        other = h;
        EXPECT_TRUE(sum_of(other) == both);
        other.swap(m);
        other.assign(10, T(5));
        EXPECT_TRUE(sum_of(other) == 50);

        // erase_if, sort, unique, shrink, reshape, trim, reserve.
        const auto erased = erase_if(h, [](const T& x) { return x.key == -1; });
        EXPECT_TRUE(erased == 5000);
        h.sort();
        EXPECT_TRUE(std::is_sorted(h.begin(), h.end()));
        h.unique();
        h.shrink_to_fit();
        h.reshape({100, 1000});
        h.trim_capacity();
        h.reserve(h.size() + 5000);
        long prev = -2;
        bool ascending = true;
        for (const T& x : h) {
            ascending = ascending && x.key > prev;
            prev = x.key;
        }
        EXPECT_TRUE(ascending);
        h.clear();
        EXPECT_TRUE(h.empty());
    }
    EXPECT_TRUE(ar->live_bytes == 0);
}

// ------------------------------------------- relocate and save/load helpers
// What a client keeps about some elements: their offsets in the arena (as an
// offset_ptr would) and their keys, in iteration order.
struct sample {
    std::vector<std::size_t> offsets;
    std::vector<long> keys;
    std::vector<std::size_t> ranks;  // position in iteration order
};

template <class H>
sample take_sample(H& h, arena::header* ar, std::size_t every) {
    sample s;
    std::size_t k = 0;
    for (auto& x : h) {
        if (k % every == 0) {
            s.offsets.push_back(
                std::size_t(reinterpret_cast<char*>(&x) - reinterpret_cast<char*>(ar)));
            s.keys.push_back(x.key);
            s.ranks.push_back(k);
        }
        ++k;
    }
    return s;
}

// After a move: the hive must give the same contents, real iterators from
// get_iterator (equal to the walked ones, able to step, good for erase), and
// keep working: refill, grow, erase_if. Returns the new expected sum.
template <class H>
long check_after_move(H& h, arena::header* ar, const sample& s, std::size_t size, long sum) {
    using T = typename H::value_type;
    EXPECT_TRUE(h.size() == size);
    EXPECT_TRUE(sum_of(h) == sum);
    std::vector<typename H::iterator> walk;
    for (auto it = h.begin(); it != h.end(); ++it) {
        walk.push_back(it);
    }
    EXPECT_TRUE(walk.size() == size);
    std::size_t in_blocks = 0;
    for (auto b : h.blocks()) {
        in_blocks += b.size();
    }
    EXPECT_TRUE(in_blocks == size);
    for (std::size_t j = 0; j < s.offsets.size(); ++j) {
        auto* p = reinterpret_cast<const T*>(reinterpret_cast<char*>(ar) + s.offsets[j]);
        EXPECT_TRUE(p->key == s.keys[j]);
        auto it = h.get_iterator(fancy<H>(p));
        const std::size_t r = s.ranks[j];
        EXPECT_TRUE(it == walk[r]);
        if (r + 1 < walk.size()) {
            EXPECT_TRUE(std::next(it) == walk[r + 1]);
        }
        if (r > 0) {
            EXPECT_TRUE(std::prev(it) == walk[r - 1]);
        }
    }
    long erased = 0;
    for (std::size_t j = 0; j < s.offsets.size(); ++j) {
        auto* p = reinterpret_cast<const T*>(reinterpret_cast<char*>(ar) + s.offsets[j]);
        erased += p->key;
        h.erase(h.get_iterator(fancy<H>(p)));
    }
    sum -= erased;
    EXPECT_TRUE(h.size() == size - s.offsets.size());
    EXPECT_TRUE(sum_of(h) == sum);
    for (long i = 0; i < 4000; ++i) {
        h.emplace(-7);
    }
    EXPECT_TRUE(sum_of(h) == sum - 7 * 4000);
    const auto n = erase_if(h, [](const T& x) { return x.key == -7; });
    EXPECT_TRUE(n == 4000);
    EXPECT_TRUE(sum_of(h) == sum);
    return sum;
}

// ------------------------------------------------------------------ relocate
template <template <class, class> class Hive, std::size_t Bytes>
void relocate(std::size_t skew = 0) {
    using T = item<Bytes>;
    using A = arena_allocator<T>;
    using H = Hive<T, A>;
    auto* ar = arena::create(std::size_t(1) << 28);
    H* h = ::new (arena::allocate(ar, sizeof(H), alignof(H))) H{A(ar)};
    arena::set_root(ar, h);
    const long n = Bytes > 64 ? 6000 : 60000;
    long sum = populate(*h, n);
    const std::size_t size = h->size();
    const sample s = take_sample(*h, ar, 41);

    ar = arena::relocate(ar, skew);  // "open the segment in another process"
    h = arena::root<H>(ar);
    check_after_move(*h, ar, s, size, sum);

    h->~H();
    EXPECT_TRUE(ar->live_bytes == long(sizeof(H)));
}

// ----------------------------------------------------------------- save/load
template <template <class, class> class Hive, std::size_t Bytes>
void save_load() {
    using T = item<Bytes>;
    using A = arena_allocator<T>;
    using H = Hive<T, A>;
    // A file of its own, so that tests running at the same time do not share one.
    const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
    const std::string file = ::testing::TempDir() + "hive_" + info->test_suite_name() + "_" + info->name() + ".arena";
    auto* ar = arena::create(std::size_t(1) << 28);
    H* h = ::new (arena::allocate(ar, sizeof(H), alignof(H))) H{A(ar)};
    arena::set_root(ar, h);
    const long n = Bytes > 64 ? 6000 : 60000;
    long sum = populate(*h, n);

    for (int round = 0; round < 2; ++round) {
        const std::size_t size = h->size();
        const sample s = take_sample(*h, ar, 53);
        const void* old = ar;
        EXPECT_TRUE(arena::save(ar, file.c_str()));
        ar = arena::load(file.c_str(), old);
        EXPECT_TRUE(ar != nullptr);
        if (ar == nullptr) {
            break;
        }
        EXPECT_TRUE(static_cast<const void*>(ar) != old);
        h = arena::root<H>(ar);
        sum = check_after_move(*h, ar, s, size, sum);
        // Change it before the next round trip: new elements and a sort.
        for (long i = 0; i < 1000; ++i) {
            h->emplace(n + i);
            sum += n + i;
        }
        h->sort();
    }
    h->~H();
    EXPECT_TRUE(ar->live_bytes == long(sizeof(H)));
    std::remove(file.c_str());
}

// --------------------------------------------------------- compile-time facts
// The cap applies only to fancy pointers: std::allocator keeps its spacing.
using big = item<1024>;
static_assert(mc::detail::hive_bitmap<big>::marker_spacing() > 4096);
static_assert(mc::detail::hive_skipfield<big>::marker_spacing() > 4096);
static_assert(mc::detail::hive_bitmap<big, arena_allocator<big>>::marker_spacing() == 4096);
static_assert(mc::detail::hive_skipfield<big, arena_allocator<big>>::marker_spacing() == 4096);
static_assert(mc::hive_relocation_granularity<std::allocator<int>>::value == 0);
static_assert(mc::hive_relocation_granularity<arena_allocator<int>>::value == 4096);

#define FANCY_POINTER_TESTS(Suite, Hive)                          \
    TEST(Suite, InPlace16) { in_place<Hive, 16>(); }              \
    TEST(Suite, Relocate16) { relocate<Hive, 16>(); }             \
    TEST(Suite, SaveLoad16) { save_load<Hive, 16>(); }            \
    TEST(Suite, Relocate1024) { relocate<Hive, 1024>(); }         \
    TEST(Suite, SaveLoad2048) { save_load<Hive, 2048>(); }

FANCY_POINTER_TESTS(FancyPointerSimple, simple_hive)
FANCY_POINTER_TESTS(FancyPointerBitmap, bitmap_hive)
FANCY_POINTER_TESTS(FancyPointerSkipfield, skipfield_hive)
// A move that is not a multiple of a page: only hive_simple, which has no markers, supports it.
TEST(FancyPointerSimple, RelocateSkewed16) { relocate<simple_hive, 16>(64); }
