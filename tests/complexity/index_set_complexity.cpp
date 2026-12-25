// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
//
// Complexity tests for index_set and index_map against the COMPLEXITY tables in their headers
// (index_set.hpp, index_map/detail/dense.hpp, index_map/detail/packed.hpp) and the reference
// (docs/index_set/index_containers_reference.html).
//
// The tables count time in 64-bit word reads and writes. This program defines the test hook
// MMJ_INDEX_SET_WORD_STORAGE (index_set.hpp) as a word vector whose operator[] counts its calls,
// so ops.words is the number of word accesses an operation makes; growth checks use it. Where a
// table bounds the words a modification touches ("at most L words"), distinct_words() counts the
// different words accessed, since a read and a write of one word touch it once. Reads alone are
// checked as accesses against the table's numbers as they stand (one word for contains,
// 2L - 1 = 11 for an iterator step).
//
// The program also replaces global operator new, to count allocations (ops.news, ops.new_bytes):
// memory is in the tables too ("nothing is allocated" for set expressions, O(E) memory for
// extract), and the constructors' O(C) is the C/8 bytes they zero.
//
// Notation as in index_set.hpp: C capacity, E members, W blocks (words holding a member),
// L levels (at most 6).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>
#include <vector>

#include "counting.hpp"

namespace mmj_complexity {
// While distinct_words() runs: the address of every word accessed.
inline std::vector<const std::uint64_t*>* touched = nullptr;

// index_set's word storage, counting every access.
struct counting_words : std::vector<std::uint64_t> {
    using base = std::vector<std::uint64_t>;
    using base::base;
    std::uint64_t& operator[](std::size_t i) { note(i); return base::operator[](i); }
    const std::uint64_t& operator[](std::size_t i) const { note(i); return base::operator[](i); }

private:
    void note(std::size_t i) const {
        ++ops.words;
        if (touched) touched->push_back(base::data() + i);
    }
};

// The number of different words f() accesses: what the tables mean by the words an operation
// "touches" (a read and a write of one word are one word).
template <class F>
long long distinct_words(F&& f) {
    std::vector<const std::uint64_t*> t;
    t.reserve(1024);
    touched = &t;
    std::forward<F>(f)();
    touched = nullptr;
    std::sort(t.begin(), t.end());
    return std::unique(t.begin(), t.end()) - t.begin();
}
}  // namespace mmj_complexity
#define MMJ_INDEX_SET_WORD_STORAGE ::mmj_complexity::counting_words

#include <mmj/containers/index_map.hpp>
#include <mmj/containers/index_set.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <optional>
#include <string>

// Global operator new and delete, counting allocations. Every replaceable form but the aligned
// ones, so that no allocation made by one runtime is freed by another (AddressSanitizer checks).
namespace {
void* counted_new(std::size_t n) {
    ++mmj_complexity::ops.news;
    mmj_complexity::ops.new_bytes += static_cast<long long>(n);
    return std::malloc(n ? n : 1);
}
void* counted_new_or_throw(std::size_t n) {
    if (void* p = counted_new(n)) return p;
    throw std::bad_alloc();
}
}  // namespace
void* operator new(std::size_t n) { return counted_new_or_throw(n); }
void* operator new[](std::size_t n) { return counted_new_or_throw(n); }
void* operator new(std::size_t n, const std::nothrow_t&) noexcept { return counted_new(n); }
void* operator new[](std::size_t n, const std::nothrow_t&) noexcept { return counted_new(n); }
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"  // malloc above, free here: they match
#endif
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept { std::free(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { std::free(p); }
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

namespace {

namespace mc = mmj::containers;
using namespace mmj_complexity;
using mc::index_set;

// Capacities: 2^20, 2^21, 2^22. All three use 4 levels, so the per-operation bounds, which are
// in L, are the same at each.
constexpr std::size_t kCap = std::size_t(1) << 20;
constexpr std::size_t kOps = 1024;  // operations per measurement of a constant-time call

std::size_t levels(std::size_t c) { return index_set::levels(c); }

// Deterministic pseudo-random indices below c.
struct rng {
    std::uint64_t x = 88172645463325252u;
    std::size_t operator()(std::size_t c) {
        x ^= x << 13; x ^= x >> 7; x ^= x << 17;
        return std::size_t(x % c);
    }
};

// A set of capacity c with about one index in `every` a member, at random.
index_set random_set(std::size_t c, std::size_t every) {
    index_set s(c);
    rng r;
    for (std::size_t i = 0; i < c / every; ++i) s.insert(r(c));
    return s;
}

// A set of capacity c with m members, each in its own word, spread evenly: E = W = m.
index_set spread_set(std::size_t c, std::size_t m) {
    index_set s(c);
    for (std::size_t k = 0; k < m; ++k) s.insert(k * (c / m) + 7);
    return s;
}

std::size_t blocks_of(const index_set& s) {
    std::size_t w = 0;
    s.for_each_block([&](index_set::block_t) { ++w; });
    return w;
}

// ================================================================== construction, capacity

// index_set(C): O(C), the C/64 words zeroed (and 1/64 of that per summary level).
TEST(IndexSetComplexity, ConstructionLinearInCapacity) {
    expect_growth("index_set(C) bytes allocated", growth::linear, kCap, [](std::size_t c) {
        std::optional<index_set> s;
        const op_counts o = measure([&] { s.emplace(c); });
        // C/8 bytes for the words, times 64/63 for the summaries, plus rounding and small
        // allocations (MSVC's debug containers allocate a 16-byte proxy each).
        EXPECT_LE(double(o.new_bytes), double(c) / 8 * 64 / 63 + 1024);
        // Per level: a word vector, a summary set, and in MSVC debug builds the vector's proxy.
        EXPECT_LE(o.news, 3 * (long long)levels(c));
        return o.new_bytes;
    }, 0.01, 0);
}

// Move construction and move assignment: O(1), nothing allocated.
TEST(IndexSetComplexity, MoveConstant) {
    expect_growth("move construct and assign: word accesses + allocations", growth::constant, kCap,
                  [](std::size_t c) {
                      index_set a = random_set(c, 16);
                      std::optional<index_set> b;
                      index_set d(64);
                      const op_counts o = measure([&] { b.emplace(std::move(a)); d = std::move(*b); });
                      return o.words + o.news;
                  }, 0, 0);
}

// reserve(n): O(n); O(1) if n <= C. shrink_to_fit: O(c + W). clone(), clone(n): O(C + W).
TEST(IndexSetComplexity, CapacityChanges) {
    expect_growth("reserve(n <= C) word accesses + allocations", growth::constant, kCap, [](std::size_t c) {
        index_set s = random_set(c, 16);
        const op_counts o = measure([&] { s.reserve(c / 2); s.reserve(c); });
        return o.words + o.news;
    }, 0, 0);
    expect_growth("reserve(n) bytes allocated, n growing", growth::linear, kCap, [](std::size_t n) {
        index_set s = random_set(kCap / 4, 16);
        const op_counts o = measure([&] { s.reserve(n); });
        EXPECT_EQ(s.capacity(), n);
        return o.new_bytes;
    }, 0.05);
    expect_growth("clone() bytes allocated", growth::linear, kCap, [](std::size_t c) {
        index_set s = spread_set(c, 256);
        return measure([&] { index_set t = s.clone(); EXPECT_TRUE(t.contains(7)); }).new_bytes;
    }, 0.05);
    // Copying the members is O(W): with W fixed, the words read and written do not grow with C.
    expect_growth("clone() word accesses, C growing, W fixed", growth::constant, kCap, [](std::size_t c) {
        index_set s = spread_set(c, 256);
        return measure([&] { index_set t = s.clone(); }).words;
    });
    expect_growth("clone() word accesses, W growing", growth::linear, 256, [](std::size_t m) {
        index_set s = spread_set(kCap, m);
        return measure([&] { index_set t = s.clone(); }).words;
    });
    expect_growth("clone(n) bytes allocated, n growing", growth::linear, kCap, [](std::size_t n) {
        index_set s = spread_set(kCap, 256);
        return measure([&] { index_set t = s.clone(n); }).new_bytes;
    }, 0.05);
    // shrink_to_fit: O(c + W), c the capacity after shrinking; not O(C).
    expect_growth("shrink_to_fit() bytes allocated, C growing, members fixed", growth::constant, kCap,
                  [](std::size_t c) {
                      index_set s = spread_set(kCap / 16, 256);
                      s.reserve(c);
                      const op_counts o = measure([&] { s.shrink_to_fit(); });
                      EXPECT_LT(s.capacity(), kCap / 16);
                      return o.new_bytes;
                  }, 0, 0);
}

// ================================================================== modification

// insert, insert<concurrent>: O(1), at most L words; a member already present costs one read.
TEST(IndexSetComplexity, InsertConstant) {
    expect_growth("insert() word accesses", growth::constant, kCap, [](std::size_t c) {
        index_set s = random_set(c, 64);
        rng r;
        r.x ^= 12345;
        long long worst = 0;
        long long total = 0;
        for (std::size_t k = 0; k < kOps; ++k) {
            const std::size_t i = r(c);
            long long words = 0;
            worst = std::max(worst, distinct_words([&] { words = measure([&] { s.insert(i); }).words; }));
            total += words;
        }
        EXPECT_LE(worst, (long long)levels(c)) << "at most L words";
        return total;
    });
    expect_growth("insert<concurrent>() word accesses", growth::constant, kCap, [](std::size_t c) {
        index_set s = random_set(c, 64);
        rng r;
        r.x ^= 999;
        long long worst = 0, total = 0;
        for (std::size_t k = 0; k < kOps; ++k) {
            const std::size_t i = r(c);
            long long words = 0;
            worst = std::max(worst, distinct_words([&] { words = measure([&] { s.insert<mc::concurrent>(i); }).words; }));
            total += words;
        }
        EXPECT_LE(worst, (long long)levels(c));
        return total;
    });
    // Inserting into an empty set climbs every level: the worst case.
    expect_at_most("insert() into an empty set, words touched", (long long)levels(kCap), kCap,
                   [](std::size_t c) {
                       index_set s(c);
                       return distinct_words([&] { s.insert(c - 1); });
                   });
    expect_at_most("insert() of a member, word accesses", 1, kCap, [](std::size_t c) {
        index_set s = random_set(c, 64);
        const std::size_t i = *s.lower_bound(c / 2);
        return measure([&] { s.insert(i); s.insert<mc::concurrent>(i); }).words / 2;
    });
    // Nothing is allocated per member.
    EXPECT_EQ(measure([] {}).news, 0);
    index_set s(kCap);
    EXPECT_EQ(measure([&] { for (std::size_t i = 0; i < kCap; i += 3) s.insert(i); }).news, 0);
}

// erase(i), erase(iterator): O(1), at most L words.
TEST(IndexSetComplexity, EraseConstant) {
    expect_growth("erase(i) word accesses", growth::constant, kCap, [](std::size_t c) {
        index_set s = random_set(c, 64);
        rng r;
        long long worst = 0, total = 0;
        for (std::size_t k = 0; k < kOps; ++k) {
            const std::size_t i = r(c);  // the same sequence random_set inserted: members
            long long words = 0;
            worst = std::max(worst, distinct_words([&] { words = measure([&] { s.erase(i); }).words; }));
            total += words;
        }
        EXPECT_LE(worst, (long long)levels(c)) << "at most L words";
        return total;
    });
    // Erasing the only member empties every level: the worst case.
    expect_at_most("erase(i) of the only member, words touched", (long long)levels(kCap), kCap,
                   [](std::size_t c) {
                       index_set s(c);
                       s.insert(c / 3);
                       return distinct_words([&] { EXPECT_EQ(s.erase(c / 3), 1u); });
                   });
    // erase(iterator) is an erase and a lower_bound: L words touched plus 2L - 1 reads.
    expect_at_most("erase(iterator) of the only member, words touched", 3 * (long long)levels(kCap) - 1,
                   kCap, [](std::size_t c) {
                       index_set s(c);
                       s.insert(c / 3);
                       auto it = s.begin();
                       return distinct_words([&] { EXPECT_TRUE(s.erase(it) == s.end()); });
                   });
}

// clear: O(W), independent of C. erase_if: O(E), one predicate call per member.
TEST(IndexSetComplexity, ClearAndEraseIf) {
    expect_growth("clear() word accesses, C growing, W fixed", growth::constant, kCap, [](std::size_t c) {
        index_set s = spread_set(c, 256);
        const op_counts o = measure([&] { s.clear(); });
        EXPECT_TRUE(s.empty());
        EXPECT_EQ(o.news, 0);
        return o.words;
    });
    expect_growth("clear() word accesses, W growing", growth::linear, 256, [](std::size_t m) {
        index_set s = spread_set(kCap, m);
        return measure([&] { s.clear(); }).words;
    });
    expect_growth("erase_if() predicate calls", growth::linear, kCap, [](std::size_t c) {
        index_set s = random_set(c, 8);
        const std::size_t e = s.size();
        long long calls = 0;
        measure([&] { s.erase_if([&](std::uint32_t i) { ++calls; return i % 2 == 0; }); });
        EXPECT_EQ(calls, (long long)e);
        return calls;
    });
    expect_growth("erase_if() word accesses, C growing, E fixed", growth::constant, kCap, [](std::size_t c) {
        index_set s = spread_set(c, 256);
        return measure([&] { s.erase_if([](std::uint32_t) { return true; }); }).words;
    });
}

// extract: O(E) time and memory.
TEST(IndexSetComplexity, ExtractLinearInMembers) {
    expect_growth("extract() bytes allocated, E growing", growth::linear, kCap / 64, [](std::size_t e) {
        index_set s = spread_set(kCap, e);
        std::vector<std::uint32_t> v;
        const op_counts o = measure([&] { v = s.extract(); });
        EXPECT_EQ(v.size(), e);
        EXPECT_GE(o.new_bytes, (long long)(e * sizeof(std::uint32_t)));
        return o.new_bytes;
    }, 0.05);
    expect_growth("extract() word accesses, C growing, E fixed", growth::constant, kCap, [](std::size_t c) {
        index_set s = spread_set(c, 256);
        return measure([&] { (void)s.extract(); }).words;
    });
}

// |=: O(W') (the other set's blocks). &=, -=: O(W) (this set's blocks).
TEST(IndexSetComplexity, InPlaceAlgebra) {
    expect_growth("|= word accesses, this set's W growing", growth::constant, 256, [](std::size_t m) {
        index_set a = spread_set(kCap, m), b = spread_set(kCap, 64);
        return measure([&] { a |= b; }).words;
    });
    expect_growth("|= word accesses, other set's W growing", growth::linear, 256, [](std::size_t m) {
        index_set a = spread_set(kCap, 64), b = spread_set(kCap, m);
        return measure([&] { a |= b; }).words;
    });
    expect_growth("&= word accesses, other set's W growing", growth::constant, 256, [](std::size_t m) {
        index_set a = spread_set(kCap, 64), b = spread_set(kCap, m);
        return measure([&] { a &= b; }).words;
    });
    expect_growth("&= word accesses, this set's W growing", growth::linear, 256, [](std::size_t m) {
        index_set a = spread_set(kCap, m), b = spread_set(kCap, 64);
        return measure([&] { a &= b; }).words;
    });
    expect_growth("-= word accesses, other set's W growing", growth::constant, 256, [](std::size_t m) {
        index_set a = spread_set(kCap, 64), b = spread_set(kCap, m);
        return measure([&] { a -= b; }).words;
    });
    expect_growth("-= word accesses, this set's W growing", growth::linear, 256, [](std::size_t m) {
        index_set a = spread_set(kCap, m), b = spread_set(kCap, 64);
        return measure([&] { a -= b; }).words;
    });
}

// ================================================================== queries

// contains, operator[], count: O(1), one word. empty, min, max: O(1), at most L word reads.
TEST(IndexSetComplexity, QueriesConstant) {
    expect_at_most("contains(), operator[], count(): word reads per call", 1, kCap, [](std::size_t c) {
        index_set s = random_set(c, 16);
        rng r;
        long long worst = 0;
        for (std::size_t k = 0; k < kOps; ++k) {
            const std::size_t i = r(c);
            worst = std::max(worst, measure([&] { (void)s.contains(i); }).words);
            worst = std::max(worst, measure([&] { (void)s[i]; }).words);
            worst = std::max(worst, measure([&] { (void)s.count(i); }).words);
        }
        EXPECT_EQ(measure([&] { (void)s.contains(c); }).words, 0);  // out of range: no read
        return worst;
    });
    // One member at the far end: min() descends every level, max() too, and empty() reads the top.
    expect_at_most("empty(), min(), max(): word reads each", (long long)levels(kCap), kCap, [](std::size_t c) {
        index_set s(c);
        s.insert(c - 1);
        long long worst = 0;
        worst = std::max(worst, measure([&] { EXPECT_FALSE(s.empty()); }).words);
        worst = std::max(worst, measure([&] { EXPECT_EQ(*s.min(), c - 1); }).words);
        worst = std::max(worst, measure([&] { EXPECT_EQ(*s.max(), c - 1); }).words);
        index_set empty(c);
        worst = std::max(worst, measure([&] { EXPECT_FALSE(empty.min()); }).words);
        return worst;
    });
}

// size: O(W), NOT O(1); one popcount per block.
TEST(IndexSetComplexity, SizeLinearInBlocks) {
    expect_growth("size() word accesses, C growing, W fixed", growth::constant, kCap, [](std::size_t c) {
        index_set s = spread_set(c, 256);
        return measure([&] { EXPECT_EQ(s.size(), 256u); }).words;
    });
    expect_growth("size() word accesses, W growing", growth::linear, 256, [](std::size_t m) {
        index_set s = spread_set(kCap, m);
        return measure([&] { EXPECT_EQ(s.size(), m); }).words;
    });
}

// ================================================================== traversal

// begin, lower_bound, ++: O(1), at most 2L - 1 word reads. Visiting all E members: O(E).
TEST(IndexSetComplexity, IteratorStepBounded) {
    const long long bound = 2 * (long long)levels(kCap) - 1;
    // Two members at opposite ends: ++ from the first climbs to the top and descends again.
    expect_at_most("begin(), ++, lower_bound(): word reads, members at the ends", bound, kCap,
                   [](std::size_t c) {
                       index_set s(c);
                       s.insert(0);
                       s.insert(c - 1);
                       long long worst = 0;
                       auto it = s.begin();
                       worst = std::max(worst, measure([&] { it = s.begin(); }).words);
                       worst = std::max(worst, measure([&] { ++it; }).words);
                       EXPECT_EQ(*it, c - 1);
                       worst = std::max(worst, measure([&] { ++it; }).words);
                       EXPECT_TRUE(it == s.end());
                       worst = std::max(worst, measure([&] { it = s.lower_bound(1); }).words);
                       EXPECT_EQ(*it, c - 1);
                       return worst;
                   });
    expect_at_most("begin(): word reads, one member at the far end", bound, kCap, [](std::size_t c) {
        index_set s(c);
        s.insert(c - 1);
        return measure([&] { EXPECT_EQ(*s.begin(), c - 1); }).words;
    });
    // Every step of a random walk.
    expect_at_most("++: word reads, worst step over random sets", bound, kCap, [](std::size_t c) {
        long long worst = 0;
        for (std::size_t every : {2, 64, 4096, 262144}) {
            index_set s = random_set(c, every);
            for (auto it = s.begin(); it != s.end();) worst = std::max(worst, measure([&] { ++it; }).words);
        }
        return worst;
    });
    // A full traversal of E members is O(E): with E fixed, it does not grow with C, however far
    // apart the members are.
    expect_growth("++ over all members, word reads, C growing, E fixed", growth::constant, kCap,
                  [](std::size_t c) {
                      index_set s = spread_set(c, 256);
                      return measure([&] {
                          std::size_t k = 0;
                          for (auto it = s.begin(); it != s.end(); ++it) ++k;
                          EXPECT_EQ(k, 256u);
                      }).words;
                  });
    expect_growth("++ over all members, word reads, E growing", growth::linear, kCap / 64, [](std::size_t e) {
        index_set s = random_set(kCap, kCap / e);
        return measure([&] { for (auto it = s.begin(); it != s.end(); ++it) {} }).words;
    });
}

// for_each: O(E), one call per member. for_each_block: O(W), one call per block. blocks() and
// splitting: O(1). block_range_t iteration: O(1) per block.
TEST(IndexSetComplexity, FastTraversal) {
    expect_growth("for_each() calls", growth::linear, kCap, [](std::size_t c) {
        index_set s = random_set(c, 8);
        const std::size_t e = s.size();
        long long calls = 0;
        measure([&] { s.for_each([&](std::uint32_t) { ++calls; }); });
        EXPECT_EQ(calls, (long long)e);
        return calls;
    });
    expect_growth("for_each() word accesses, C growing, E fixed", growth::constant, kCap, [](std::size_t c) {
        index_set s = spread_set(c, 256);
        return measure([&] { s.for_each([](std::uint32_t) {}); }).words;
    });
    expect_growth("for_each_block() calls", growth::linear, kCap, [](std::size_t c) {
        index_set s = random_set(c, 512);
        const std::size_t w = blocks_of(s);
        long long calls = 0;
        measure([&] { s.for_each_block([&](index_set::block_t) { ++calls; }); });
        EXPECT_EQ(calls, (long long)w);
        return calls;
    });
    expect_growth("for_each_block() word accesses, C growing, W fixed", growth::constant, kCap,
                  [](std::size_t c) {
                      index_set s = spread_set(c, 256);
                      return measure([&] { s.for_each_block([](index_set::block_t) {}); }).words;
                  });
    // blocks(), is_divisible() and the splitting constructor: at most 2L - 1 reads each.
    struct tbb_split {};  // any tag: the range takes TBB's split tag without depending on TBB
    expect_at_most("blocks(), is_divisible(), split: word reads", 3 * (2 * (long long)levels(kCap) - 1), kCap,
                   [](std::size_t c) {
                       index_set s = spread_set(c, 256);
                       return measure([&] {
                           auto r = s.blocks(1);
                           if (r.is_divisible()) {
                               index_set::block_range_t r2(r, tbb_split{});
                               (void)r2;
                           }
                       }).words;
                   });
    expect_growth("blocks() loop over every block: word reads, C growing, W fixed", growth::constant, kCap,
                  [](std::size_t c) {
                      index_set s = spread_set(c, 256);
                      return measure([&] {
                          std::size_t k = 0;
                          for (index_set::block_t b : s.blocks()) k += b.size();
                          EXPECT_EQ(k, 256u);
                      }).words;
                  });
}

// a & b, a | b, a ^ b, a - b: O(1) to build, nothing allocated. Traversal: a | b and a ^ b in
// O(W_a + W_b), a & b in O(min(W_a, W_b)) steps, a - b in O(W_a).
TEST(IndexSetComplexity, SetExpressions) {
    {
        index_set a = random_set(kCap, 16), b = random_set(kCap, 32);
        const op_counts o = measure([&] {
            auto e = ((a | b) - (a & b)) ^ a;
            (void)e;
        });
        EXPECT_EQ(o.words, 0);
        EXPECT_EQ(o.news, 0);
    }
    auto traverse = [](const auto& e) {
        return measure([&] { e.for_each([](std::uint32_t) {}); });
    };
    expect_growth("traversing a | b: word accesses, C growing, W fixed", growth::constant, kCap,
                  [&](std::size_t c) {
                      index_set a = spread_set(c, 256), b = spread_set(c, 128);
                      const op_counts o = traverse(a | b);
                      EXPECT_EQ(o.news, 0);
                      return o.words;
                  });
    expect_growth("traversing a | b: word accesses, W_a + W_b growing", growth::linear, 256, [&](std::size_t m) {
        index_set a = spread_set(kCap, m), b = spread_set(kCap, m / 2);
        return traverse(a | b).words;
    });
    expect_growth("traversing a ^ b: word accesses, W_a + W_b growing", growth::linear, 256, [&](std::size_t m) {
        index_set a = spread_set(kCap, m), b = spread_set(kCap, m / 2);
        return traverse(a ^ b).words;
    });
    // a & b: the smaller set bounds the work, however large the other one grows.
    expect_growth("traversing a & b: word accesses, W_a growing, W_b fixed", growth::constant, 512,
                  [&](std::size_t m) {
                      index_set a = spread_set(kCap, m), b = spread_set(kCap, 64);
                      return traverse(a & b).words;
                  });
    expect_growth("traversing b & a: word accesses, W_a growing, W_b fixed", growth::constant, 512,
                  [&](std::size_t m) {
                      index_set a = spread_set(kCap, m), b = spread_set(kCap, 64);
                      return traverse(b & a).words;
                  });
    // a - b: the work follows a, not b.
    expect_growth("traversing a - b: word accesses, W_b growing", growth::constant, 512, [&](std::size_t m) {
        index_set a = spread_set(kCap, 64), b = random_set(kCap, kCap / m);
        return traverse(a - b).words;
    });
    expect_growth("traversing a - b: word accesses, W_a growing", growth::linear, 256, [&](std::size_t m) {
        index_set a = spread_set(kCap, m), b = spread_set(kCap, 64);
        return traverse(a - b).words;
    });
    // to_set(): O(c + candidate words), c its capacity (zeroed).
    expect_growth("(a | b).to_set() bytes allocated", growth::linear, kCap, [](std::size_t c) {
        index_set a = spread_set(c, 256), b = spread_set(c, 128);
        return measure([&] { index_set t = (a | b).to_set(); }).new_bytes;
    }, 0.05);
    expect_growth("(a | b).to_set() word accesses, C growing, W fixed", growth::constant, kCap,
                  [](std::size_t c) {
                      index_set a = spread_set(c, 256), b = spread_set(c, 128);
                      return measure([&] { index_set t = (a | b).to_set(); }).words;
                  });
}

// ================================================================== index_map

template <mc::index_map_layout Layout>
struct layout {
    static constexpr mc::index_map_layout value = Layout;
};
using layouts = ::testing::Types<layout<mc::index_map_layout::dense>, layout<mc::index_map_layout::packed>>;
struct layout_names {
    template <class T>
    static std::string GetName(int i) { return i == 0 ? "dense" : "packed"; }
};
template <class L>
class IndexMapComplexity : public ::testing::Test {
public:
    using M = mc::index_map<std::uint32_t, counted, L::value>;
    static constexpr bool dense = L::value == mc::index_map_layout::dense;
};
TYPED_TEST_SUITE(IndexMapComplexity, layouts, layout_names);

template <class M>
M spread_map(std::size_t c, std::size_t m) {
    M map(c);
    for (std::size_t k = 0; k < m; ++k) map.try_emplace(std::uint32_t(k * (c / m) + 7), std::int64_t(k));
    return map;
}

// constructor(C): O(C/64); value slots are not touched.
TYPED_TEST(IndexMapComplexity, ConstructionTouchesNoValues) {
    using M = typename TestFixture::M;
    expect_growth("index_map(C) bytes allocated", growth::linear, kCap, [](std::size_t c) {
        std::optional<M> m;
        const op_counts o = measure([&] { m.emplace(c); });
        EXPECT_EQ(o.element_ops(), 0);
        EXPECT_EQ(o.words, 0);  // the key words are zeroed by allocation, not written one by one
        return o.new_bytes;
    }, 0.05);
}

// try_emplace, emplace, insert, insert_or_assign, operator[]: O(1) plus one value construction
// (or assignment). The packed layout's is amortised: its value vector may grow.
TYPED_TEST(IndexMapComplexity, InsertConstant) {
    using M = typename TestFixture::M;
    constexpr bool dense = TestFixture::dense;
    expect_growth("try_emplace() word accesses, C growing", growth::constant, kCap, [](std::size_t c) {
        M m = spread_map<M>(c, 4096);
        rng r;
        return measure([&] {
            for (std::size_t k = 0; k < kOps; ++k) m.try_emplace(std::uint32_t(r(c)), std::int64_t(k));
        }).words;
    });
    expect_growth("try_emplace() element ops, inserts growing", growth::linear, 4096, [](std::size_t n) {
        M m(kCap);
        const op_counts o = measure([&] {
            for (std::size_t k = 0; k < n; ++k) m.try_emplace(std::uint32_t(k * 16), std::int64_t(k));
        });
        EXPECT_EQ(o.value_ctor, (long long)n);  // exactly one value constructed per insert
        if constexpr (dense) {
            EXPECT_EQ(o.element_ops(), (long long)n);
        } else {
            // packed: vector growth moves each value O(1) times on average, and destroys the
            // moved-from copies. With growth factor g the moves total at most n * g / (g - 1):
            // 2n for g = 2 (libstdc++, libc++), 3n for g = 1.5 (MSVC). So at most 7n in all.
            EXPECT_LE(o.element_ops(), (long long)(7 * n));
        }
        return o.element_ops();
    });
    if constexpr (dense) {
        M m(kCap);
        const counted x(3);
        const op_counts o = measure([&] {
            m.emplace(1, std::int64_t(1));
            m.insert(std::pair<std::uint32_t, counted>(2, x));  // the pair's copy, then one move into the map
            m.insert_or_assign(1, x);                           // present: one assignment
            m.insert_or_assign(3, x);                           // absent: one construction
            m[4];                                               // absent: one construction
            m[4];                                               // present: nothing
        });
        EXPECT_EQ(o.value_ctor, 1);
        EXPECT_EQ(o.copy_assign, 1);
        EXPECT_EQ(o.default_ctor, 1);
        EXPECT_EQ(o.copy_ctor, 2);  // the pair, and insert_or_assign(3, x)
        EXPECT_EQ(o.move_ctor, 1);  // insert's pair (taken by value, elided), moved into the slot
    }
}

// find, contains, count, at: O(1), no value touched. begin, ++, lower_bound: O(1), as
// index_set iterators.
TYPED_TEST(IndexMapComplexity, LookupAndIterationConstant) {
    using M = typename TestFixture::M;
    expect_growth("find(), contains(), count(), at() word accesses", growth::constant, kCap, [](std::size_t c) {
        M m = spread_map<M>(c, 4096);
        const op_counts o = measure([&] {
            for (std::size_t k = 0; k < kOps; ++k) {
                const auto key = std::uint32_t((k % 4096) * (c / 4096) + 7);
                EXPECT_TRUE(m.find(key) != m.end());
                EXPECT_TRUE(m.contains(key));
                EXPECT_EQ(m.count(key + 1), 0u);
                EXPECT_EQ(m.at(key).v, std::int64_t(k % 4096));
            }
        });
        EXPECT_EQ(o.element_ops(), 0);
        return o.words;
    });
    expect_growth("iterating all entries: word accesses, C growing, E fixed", growth::constant, kCap,
                  [](std::size_t c) {
                      M m = spread_map<M>(c, 256);
                      const op_counts o = measure([&] {
                          std::size_t k = 0;
                          for (auto [key, v] : m) { (void)key; (void)v; ++k; }
                          EXPECT_EQ(k, 256u);
                      });
                      EXPECT_EQ(o.element_ops(), 0);
                      return o.words;
                  });
    expect_growth("for_each() calls", growth::linear, 4096, [](std::size_t e) {
        M m = spread_map<M>(kCap, e);
        long long calls = 0;
        measure([&] { m.for_each([&](std::uint32_t, counted&) { ++calls; }); });
        EXPECT_EQ(calls, (long long)e);
        return calls;
    });
}

// erase(key), erase(iterator): O(1), plus one destructor (dense) or one move assignment and one
// destructor (packed).
TYPED_TEST(IndexMapComplexity, EraseConstant) {
    using M = typename TestFixture::M;
    constexpr bool dense = TestFixture::dense;
    expect_growth("erase(key) word accesses", growth::constant, kCap, [](std::size_t c) {
        M m = spread_map<M>(c, 4096);
        const op_counts o = measure([&] {
            for (std::size_t k = 0; k < kOps; ++k) EXPECT_EQ(m.erase(std::uint32_t(k * (c / 4096) + 7)), 1u);
        });
        EXPECT_EQ(o.dtor, (long long)kOps);
        if constexpr (dense) {
            EXPECT_EQ(o.element_ops(), (long long)kOps);  // one destructor each
        } else {
            EXPECT_LE(o.move_assign, (long long)kOps);  // and at most one move assignment each
            EXPECT_EQ(o.element_ops(), o.dtor + o.move_assign);
        }
        return o.words;
    });
    expect_growth("erase(iterator) word accesses", growth::constant, kCap, [](std::size_t c) {
        M m = spread_map<M>(c, 4096);
        const op_counts o = measure([&] {
            for (std::size_t k = 0; k < kOps; ++k) m.erase(m.find(std::uint32_t(k * (c / 4096) + 7)));
        });
        EXPECT_EQ(o.dtor, (long long)kOps);
        return o.words;
    });
}

// size: O(W) for dense, O(1) for packed. clear: O(E) destructors (and O(W) words). erase_if:
// one predicate call per entry. extract: O(E).
TYPED_TEST(IndexMapComplexity, WholeMapOperations) {
    using M = typename TestFixture::M;
    constexpr bool dense = TestFixture::dense;
    expect_growth(dense ? "size() word accesses, W growing (O(W))" : "size() word accesses (O(1))",
                  dense ? growth::linear : growth::constant, 256, [](std::size_t m) {
                      M map = spread_map<M>(kCap, m);
                      return measure([&] { EXPECT_EQ(map.size(), m); }).words;
                  }, 0.25, dense ? 4 : 0);
    expect_growth("clear() destructors", growth::linear, 4096, [](std::size_t e) {
        M m = spread_map<M>(kCap, e);
        const op_counts o = measure([&] { m.clear(); });
        EXPECT_EQ(o.dtor, (long long)e);
        EXPECT_EQ(o.element_ops(), (long long)e);
        return o.dtor;
    });
    expect_growth("clear() word accesses, C growing, E fixed", growth::constant, kCap, [](std::size_t c) {
        M m = spread_map<M>(c, 256);
        return measure([&] { m.clear(); }).words;
    });
    expect_growth("erase_if() predicate calls", growth::linear, 4096, [](std::size_t e) {
        M m = spread_map<M>(kCap, e);
        long long calls = 0;
        measure([&] { m.erase_if([&](std::uint32_t, counted& v) { ++calls; return v.v % 2 == 0; }); });
        EXPECT_EQ(calls, (long long)e);
        return calls;
    });
    expect_growth("extract() element ops", growth::linear, 4096, [](std::size_t e) {
        M m = spread_map<M>(kCap, e);
        std::vector<std::pair<std::uint32_t, counted>> v;
        const op_counts o = measure([&] { v = m.extract(); });
        EXPECT_EQ(v.size(), e);
        EXPECT_LE(o.element_ops(), (long long)(3 * e));  // a move out and a destruction each
        return o.element_ops();
    });
}

// clone: O(C/64 + E), E copies. reserve(n), shrink_to_fit: O(n/64 + E); the dense layout moves
// each value, the packed layout's reserve moves none.
TYPED_TEST(IndexMapComplexity, CloneAndCapacity) {
    using M = typename TestFixture::M;
    constexpr bool dense = TestFixture::dense;
    expect_growth("clone() element ops", growth::linear, 4096, [](std::size_t e) {
        M m = spread_map<M>(kCap, e);
        std::optional<M> c;
        const op_counts o = measure([&] { c.emplace(m.clone()); });
        EXPECT_EQ(o.copy_ctor, (long long)e);  // exactly E copies
        EXPECT_EQ(o.element_ops(), (long long)e);
        return o.element_ops();
    });
    expect_growth("reserve(n) element ops", dense ? growth::linear : growth::constant, 4096, [](std::size_t e) {
        M m = spread_map<M>(kCap, e);
        const op_counts o = measure([&] { m.reserve(2 * kCap); });
        if constexpr (dense) {
            EXPECT_EQ(o.move_ctor, (long long)e);  // each value moved once
        } else {
            EXPECT_EQ(o.element_ops(), 0);  // values stay put
        }
        return o.element_ops();
    }, 0.25, 0);
    expect_growth("reserve(n) bytes allocated, n growing", growth::linear, kCap, [](std::size_t n) {
        M m = spread_map<M>(kCap / 2, 256);
        return measure([&] { m.reserve(n); }).new_bytes;
    }, 0.25);
    expect_growth("shrink_to_fit() element ops", growth::linear, 4096, [](std::size_t e) {
        M m = spread_map<M>(kCap / 2, e);
        m.reserve(kCap);
        const op_counts o = measure([&] { m.shrink_to_fit(); });
        EXPECT_LE(o.element_ops(), (long long)(2 * e));
        return o.element_ops();
    }, 0.25, 0);
}

// packed: for_each_unordered is O(E), one contiguous pass, with no key words read.
TEST(IndexMapComplexityPacked, ForEachUnordered) {
    using M = mc::index_map<std::uint32_t, counted, mc::index_map_layout::packed>;
    expect_growth("for_each_unordered() calls", growth::linear, 4096, [](std::size_t e) {
        M m = spread_map<M>(kCap, e);
        long long calls = 0;
        const op_counts o = measure([&] { m.for_each_unordered([&](std::uint32_t, counted&) { ++calls; }); });
        EXPECT_EQ(calls, (long long)e);
        EXPECT_EQ(o.words, 0);
        EXPECT_EQ(o.element_ops(), 0);
        return calls;
    });
}

}  // namespace
