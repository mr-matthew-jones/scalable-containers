// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
//
// Complexity tests for the three hives (hive_simple, hive_bitmap, hive_skipfield) against the
// Complexity clauses of C++26 [hive], and against get_iterator()'s stronger guarantee in hive.hpp.
//
// Nothing here is timed. Each test counts work from outside (counting.hpp): element
// constructions, assignments and destructions with `counted`, comparisons with counting
// predicates, allocate and deallocate calls with counting_allocator, and block links followed
// ("hops") with probe_allocator, whose fancy pointer the hives use for their links between
// blocks. Each runs the operation at n, 2n and 4n and checks that the counts grow as the clause
// allows. Where the clause gives an exact count ("exactly one object of type T is constructed"),
// the test checks that number.
//
// What cannot be counted from outside is the work inside one block: how many skipfield entries
// or bitmap words ++ reads to skip erased slots. [hive.overview] makes that constant per step.
// hive_timing.cpp checks it with a timing ratio, outside CI.
//
// Most tests use blocks of a fixed capacity (kBlock), so that the number of blocks is
// proportional to the number of elements and "linear in the number of blocks" has a definite
// meaning. Tests of the form "...FlatInBlockSize" instead keep the number of blocks fixed and
// grow each block, to show that a count depends on blocks and not on elements.
#include <mmj/containers/hive.hpp>
#include <mmj/containers/hive/simple.hpp>

#include "counting.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <iterator>
#include <optional>
#include <vector>

namespace {

namespace mc = mmj::containers;
using namespace mmj_complexity;

constexpr std::size_t kBlock = 64;           // block capacity in most tests
constexpr std::size_t kBase = 64 * kBlock;   // n at the first of the three sizes: 64 blocks
constexpr std::size_t kOps = 256;            // operations per measurement of a constant-time call

template <class T, class A> using simple_hive = mc::hive_simple<T, A>;
template <class T, class A> using bitmap_hive = mc::detail::hive_bitmap<T, A>;
template <class T, class A> using skipfield_hive = mc::detail::hive_skipfield<T, A>;

template <template <class, class> class H, bool ConstantGetIterator>
struct impl {
    template <class T, class A> using hive = H<T, A>;
    // hive.hpp: get_iterator() is constant time. hive_simple searches an address index, O(log B).
    static constexpr bool constant_get_iterator = ConstantGetIterator;
};
using impls = ::testing::Types<impl<simple_hive, false>, impl<bitmap_hive, true>,
                               impl<skipfield_hive, true>>;
struct impl_names {
    template <class T>
    static std::string GetName(int i) {
        return i == 0 ? "simple" : i == 1 ? "bitmap" : "skipfield";
    }
};

// hive_simple keeps every block in an address index (hive/detail/address_index.hpp), updated when a
// block is allocated or freed. An update follows O(log B) links amortised, but one that
// rebalances rebuilds a subtree, so a single measurement can include work linear in the
// blocks. None of it touches an element, so the clauses, which count operations on elements
// ([container.requirements.pre]), still hold; the hop checks of operations that allocate or
// free blocks allow for it.
//
// A growth check on one measurement per size is too strict for that: whether a rebuild lands
// inside the measurement depends on block addresses, so it differs by platform and build. For
// hive_simple each count is instead held to an absolute bound: the count at the smallest size
// (the operation's own work), plus `updates` index updates of O(log B) links each, plus up to two
// rebuilds of the whole tree of B blocks at a few links per block.
template <class Impl, class F>
void expect_block_hops(const std::string& what, growth g, std::size_t base, std::size_t updates, F&& count) {
    if constexpr (Impl::constant_get_iterator) {
        expect_growth(what, g, base, count);
    } else {
        const long long first = static_cast<long long>(count(base));
        for (int i = 1; i < kSteps; ++i) {
            const std::size_t n = base << i;
            const double blocks = double(n / kBlock + updates);
            const double depth = std::log(1.5 * blocks) / std::log(1.5) + 2;
            const double bound = double(first) + 2.0 * double(updates) * depth + 2 * 4 * blocks;
            const long long c = static_cast<long long>(count(n));
            EXPECT_LE(double(c), bound) << what << " (index hops, O(log B) amortised) at n=" << n;
        }
    }
}

template <class Impl>
class HiveComplexity : public ::testing::Test {
public:
    using H = typename Impl::template hive<counted, counting_allocator<counted>>;  // raw pointers
    using P = typename Impl::template hive<counted, probe_allocator<counted>>;     // counts hops
};
TYPED_TEST_SUITE(HiveComplexity, impls, impl_names);

mc::hive_limits fixed(std::size_t k) { return mc::hive_limits(k, k); }

// A hive holding 0 .. n-1 in blocks of capacity k.
template <class H>
H filled(std::size_t n, std::size_t k = kBlock, typename H::allocator_type a = {}) {
    H h(fixed(k), a);
    for (std::size_t i = 0; i < n; ++i) h.insert(counted(std::int64_t(i)));
    return h;
}

// Erases every element for which pred(value) is true.
template <class H, class Pred>
void erase_where(H& h, Pred pred) {
    for (auto it = h.begin(); it != h.end();) it = pred(it->v) ? h.erase(it) : std::next(it);
}

// Iterators to kOps elements of a hive made by filled(n, k), none of them the last in its block.
// For k >= 64: four elements in each of 64 blocks spread evenly over the hive, so that every size
// touches the same number of blocks the same way. For smaller k: kOps elements spread evenly.
template <class H>
std::vector<typename H::iterator> spread(H& h, std::size_t n, std::size_t k = kBlock) {
    std::vector<typename H::iterator> its;
    auto pick = [&](std::size_t v) {
        if (k < 64) return v % (n / kOps) == 0;
        const std::size_t stride = n / k / 64, off = v % k;
        return (v / k) % stride == 0 && (off == 1 || off == 17 || off == 33 || off == 49);
    };
    for (auto it = h.begin(); it != h.end() && its.size() < kOps; ++it)
        if (pick(std::size_t(it->v))) its.push_back(it);
    EXPECT_EQ(its.size(), kOps);
    return its;
}

// ================================================================== [hive.cons]

// hive(const Allocator&), hive(hive_limits, const Allocator&): constant.
TYPED_TEST(HiveComplexity, EmptyConstructionConstant) {
    using H = typename TestFixture::H;
    std::optional<H> h;
    const op_counts c = measure([&] { h.emplace(fixed(kBlock), counting_allocator<counted>()); });
    EXPECT_EQ(c.element_ops(), 0);
    EXPECT_EQ(c.allocs, 0);
}

// hive(n, ...): linear in n; n default-inserted elements.
TYPED_TEST(HiveComplexity, SizedConstructionLinear) {
    using H = typename TestFixture::H;
    expect_growth("hive(n) element ops", growth::linear, kBase, [](std::size_t n) {
        std::optional<H> h;
        const op_counts c = measure([&] { h.emplace(n, fixed(kBlock)); });
        EXPECT_EQ(c.default_ctor, (long long)n);
        EXPECT_EQ(c.constructions(), (long long)n);  // no copies or moves on top
        return c.element_ops();
    });
    expect_growth("hive(n) allocations", growth::linear, kBase, [](std::size_t n) {
        std::optional<H> h;
        return measure([&] { h.emplace(n, fixed(kBlock)); }).allocs;
    });
}

// hive(n, value, ...): linear in n; n copies.
TYPED_TEST(HiveComplexity, FillConstructionLinear) {
    using H = typename TestFixture::H;
    const counted x(7);
    expect_growth("hive(n, x) element ops", growth::linear, kBase, [&](std::size_t n) {
        std::optional<H> h;
        const op_counts c = measure([&] { h.emplace(n, x, fixed(kBlock)); });
        EXPECT_EQ(c.copy_ctor, (long long)n);
        EXPECT_EQ(c.constructions(), (long long)n);
        return c.element_ops();
    });
}

// hive(first, last, ...), hive(from_range, rg, ...): linear in the length of the range.
TYPED_TEST(HiveComplexity, RangeConstructionLinear) {
    using H = typename TestFixture::H;
    expect_growth("hive(first, last) element ops", growth::linear, kBase, [](std::size_t n) {
        std::vector<counted> v(n);
        std::optional<H> h;
        const op_counts c = measure([&] { h.emplace(v.begin(), v.end(), fixed(kBlock)); });
        EXPECT_EQ(c.copy_ctor, (long long)n);
        EXPECT_EQ(c.constructions(), (long long)n);
        return c.element_ops();
    });
    expect_growth("hive(from_range, rg) element ops", growth::linear, kBase, [](std::size_t n) {
        std::vector<counted> v(n);
        std::optional<H> h;
        const op_counts c = measure([&] { h.emplace(mc::from_range, v, fixed(kBlock)); });
        EXPECT_EQ(c.copy_ctor, (long long)n);
        EXPECT_EQ(c.constructions(), (long long)n);
        return c.element_ops();
    });
}

// hive(const hive& x): linear in x.size(). Erased slots and reserved blocks of x are not copied.
TYPED_TEST(HiveComplexity, CopyConstructionLinearInSize) {
    using H = typename TestFixture::H;
    using P = typename TestFixture::P;
    expect_growth("hive(const hive&) element ops", growth::linear, kBase, [](std::size_t n) {
        H x = filled<H>(n);
        erase_where(x, [](auto v) { return v % 4 != 0; });  // 3 in 4 erased
        std::optional<H> h;
        const op_counts c = measure([&] { h.emplace(x); });
        EXPECT_EQ(c.copy_ctor, (long long)x.size());
        EXPECT_EQ(c.constructions(), (long long)x.size());
        return c.element_ops();
    });
    // Reserved blocks of x: growing them must not make the copy follow more links.
    expect_growth("hive(const hive&) hops, x's reserved blocks growing", growth::constant, kBase,
                  [](std::size_t n) {
                      P x = filled<P>(kBase);
                      x.reserve(x.capacity() + n);  // n more slots of reserved blocks
                      std::optional<P> h;
                      return measure([&] { h.emplace(x); }).hops;
                  });
}

// hive(hive&&): constant. hive(hive&&, alloc): constant if alloc == x.get_allocator(), else
// linear in x.size().
TYPED_TEST(HiveComplexity, MoveConstruction) {
    using H = typename TestFixture::H;
    using P = typename TestFixture::P;
    expect_growth("hive(hive&&) element ops", growth::constant, kBase, [](std::size_t n) {
        H x = filled<H>(n);
        std::optional<H> h;
        const op_counts c = measure([&] { h.emplace(std::move(x)); });
        EXPECT_EQ(c.allocs, 0);
        return c.element_ops();
    }, 0, 0);
    expect_growth("hive(hive&&) hops", growth::constant, kBase, [](std::size_t n) {
        P x = filled<P>(n);
        std::optional<P> h;
        return measure([&] { h.emplace(std::move(x)); }).hops;
    });
    expect_growth("hive(hive&&, equal alloc) element ops", growth::constant, kBase, [](std::size_t n) {
        H x = filled<H>(n, kBlock, counting_allocator<counted>(1));
        std::optional<H> h;
        return measure([&] { h.emplace(std::move(x), counting_allocator<counted>(1)); }).element_ops();
    }, 0, 0);
    expect_growth("hive(hive&&, unequal alloc) element ops", growth::linear, kBase, [](std::size_t n) {
        H x = filled<H>(n, kBlock, counting_allocator<counted>(1));
        std::optional<H> h;
        const op_counts c = measure([&] { h.emplace(std::move(x), counting_allocator<counted>(2)); });
        EXPECT_EQ(c.move_ctor, (long long)n);  // each element moved
        return c.element_ops();
    });
}

// operator=(const hive& x): linear in size() + x.size().
TYPED_TEST(HiveComplexity, CopyAssignmentLinear) {
    using H = typename TestFixture::H;
    expect_growth("operator=(const hive&) element ops", growth::linear, kBase, [](std::size_t n) {
        H h = filled<H>(n);
        H x = filled<H>(n / 2);
        erase_where(x, [](auto v) { return v % 3 == 0; });
        const op_counts c = measure([&] { h = x; });
        // Each element of *this is assigned to or destroyed, and each of x copied once.
        EXPECT_LE(c.element_ops(), (long long)(n + x.size()));
        EXPECT_EQ(h.size(), x.size());
        return c.element_ops();
    });
}

// operator=(hive&& x): linear in size(); plus linear in x.size() when the allocators are unequal
// and do not propagate.
TYPED_TEST(HiveComplexity, MoveAssignment) {
    using H = typename TestFixture::H;
    // Equal allocators: only the old elements of *this are touched (destroyed).
    expect_growth("operator=(hive&&) element ops, x growing", growth::constant, kBase, [](std::size_t n) {
        H h = filled<H>(kBlock);
        H x = filled<H>(n);
        const op_counts c = measure([&] { h = std::move(x); });
        EXPECT_EQ(c.constructions(), 0);
        EXPECT_EQ(c.dtor, (long long)kBlock);
        return c.element_ops();
    }, 0, 0);
    expect_growth("operator=(hive&&) element ops, *this growing", growth::linear, kBase, [](std::size_t n) {
        H h = filled<H>(n);
        H x = filled<H>(kBlock);
        return measure([&] { h = std::move(x); }).element_ops();
    });
    // Unequal allocators: each element of x is moved.
    expect_growth("operator=(hive&&, unequal alloc) element ops", growth::linear, kBase, [](std::size_t n) {
        H h = filled<H>(n, kBlock, counting_allocator<counted>(1));
        H x = filled<H>(n, kBlock, counting_allocator<counted>(2));
        const op_counts c = measure([&] { h = std::move(x); });
        // The old elements destroyed; each of x's moved, then destroyed in x, which ends empty.
        EXPECT_LE(c.element_ops(), (long long)(3 * n));
        EXPECT_TRUE(x.empty());
        return c.element_ops();
    });
}

// ================================================================== [hive.capacity]

// capacity(), block_capacity_limits(), and the container requirements' size() and empty():
// constant.
TYPED_TEST(HiveComplexity, ObserversConstant) {
    using P = typename TestFixture::P;
    expect_growth("size(), capacity(), empty(), block_capacity_limits() hops", growth::constant, kBase,
                  [](std::size_t n) {
                      P h = filled<P>(n);
                      erase_where(h, [](auto v) { return v % 2 == 0; });
                      return measure([&] {
                          volatile std::size_t s = h.size() + h.capacity() + h.empty() +
                                                   h.block_capacity_limits().max;
                          (void)s;
                      }).hops;
                  }, 0, 0);
}

// reserve(n): linear in the number of reserved blocks allocated.
TYPED_TEST(HiveComplexity, ReserveLinearInBlocksAllocated) {
    using H = typename TestFixture::H;
    using P = typename TestFixture::P;
    expect_growth("reserve(n) allocations, empty hive", growth::linear, kBase, [](std::size_t n) {
        H h(fixed(kBlock));
        const op_counts c = measure([&] { h.reserve(n); });
        EXPECT_EQ(c.element_ops(), 0);
        EXPECT_GE(h.capacity(), n);
        return c.allocs;
    });
    // A fixed number of new blocks: the work must not grow with the elements already there.
    expect_growth("reserve(capacity() + 8 blocks) allocations, size growing", growth::constant, kBase,
                  [](std::size_t n) {
                      H h = filled<H>(n);
                      return measure([&] { h.reserve(h.capacity() + 8 * kBlock); }).allocs;
                  });
    expect_block_hops<TypeParam>("reserve(capacity() + 8 blocks) hops, size growing",
                  growth::constant, kBase, 8,
                  [](std::size_t n) {
                      P h = filled<P>(n);
                      return measure([&] { h.reserve(h.capacity() + 8 * kBlock); }).hops;
                  });
}

// shrink_to_fit(): if reallocation happens, linear in the size of the sequence.
TYPED_TEST(HiveComplexity, ShrinkToFitLinear) {
    using H = typename TestFixture::H;
    expect_growth("shrink_to_fit() element ops", growth::linear, kBase, [](std::size_t n) {
        H h = filled<H>(n);
        erase_where(h, [](auto v) { return v % 2 == 0; });  // half full: worth reallocating
        h.reserve(h.capacity() + n);
        const std::size_t size = h.size();
        const op_counts c = measure([&] { h.shrink_to_fit(); });
        EXPECT_EQ(h.size(), size);
        EXPECT_LE(c.element_ops(), (long long)(2 * size));  // at most a move and a destruction each
        return c.element_ops();
    });
}

// trim_capacity(), trim_capacity(n): linear in the number of reserved blocks deallocated.
TYPED_TEST(HiveComplexity, TrimCapacityLinearInBlocksDeallocated) {
    using H = typename TestFixture::H;
    using P = typename TestFixture::P;
    expect_growth("trim_capacity() deallocations, reserved blocks growing", growth::linear, kBase,
                  [](std::size_t n) {
                      H h = filled<H>(kBase);
                      h.reserve(h.capacity() + n);
                      const op_counts c = measure([&] { h.trim_capacity(); });
                      EXPECT_EQ(c.element_ops(), 0);
                      return c.deallocs;
                  });
    // A fixed number of reserved blocks: the active blocks, however many, are not visited.
    expect_block_hops<TypeParam>("trim_capacity() hops, active blocks growing", growth::constant, kBase, 8,
                  [](std::size_t n) {
                      P h = filled<P>(n);
                      h.reserve(h.capacity() + 8 * kBlock);
                      return measure([&] { h.trim_capacity(); }).hops;
                  });
    expect_block_hops<TypeParam>("trim_capacity(n) hops, active blocks growing", growth::constant, kBase, 8,
                  [](std::size_t n) {
                      P h = filled<P>(n);
                      h.reserve(h.capacity() + 8 * kBlock);
                      return measure([&] { h.trim_capacity(h.capacity() - 4 * kBlock); }).hops;
                  });
}

// reshape(limits): linear in the number of element blocks; if reallocation happens, also
// linear in the number of elements reallocated.
TYPED_TEST(HiveComplexity, ReshapeLinear) {
    using H = typename TestFixture::H;
    using P = typename TestFixture::P;
    expect_growth("reshape() element ops", growth::linear, kBase, [](std::size_t n) {
        H h = filled<H>(n);
        const op_counts c = measure([&] { h.reshape(fixed(4 * kBlock)); });  // must reallocate
        EXPECT_LE(c.element_ops(), (long long)(2 * n));
        return c.element_ops();
    });
    expect_growth("reshape() hops", growth::linear, kBase, [](std::size_t n) {
        P h = filled<P>(n);
        return measure([&] { h.reshape(fixed(4 * kBlock)); }).hops;
    });
    // Limits every block already satisfies: no element is touched.
    expect_growth("reshape() hops, no reallocation", growth::linear, kBase, [](std::size_t n) {
        P h = filled<P>(n);
        const op_counts c = measure([&] { h.reshape(mc::hive_limits(kBlock / 2, 2 * kBlock)); });
        EXPECT_EQ(c.element_ops(), 0);
        return c.hops;
    });
}

// ================================================================== [hive.modifiers]

// emplace, insert(x): constant; exactly one object of type T is constructed. Checked on a full
// hive (insertion at the end) and on one with erased slots in every block (insertion reuses
// them), with kOps inserts per measurement.
TYPED_TEST(HiveComplexity, InsertConstant) {
    using H = typename TestFixture::H;
    using P = typename TestFixture::P;
    for (int holes = 0; holes < 2; ++holes) {
        const std::string where = holes ? ", erased slots in every block" : ", full hive";
        auto make = [&](auto tag, std::size_t n) {
            using Hv = typename decltype(tag)::type;
            Hv h = filled<Hv>(n);
            if (holes) erase_where(h, [](auto v) { return v % 8 == 3; });
            return h;
        };
        expect_growth("emplace() element ops" + where, growth::constant, kBase, [&](std::size_t n) {
            H h = make(std::type_identity<H>{}, n);
            const op_counts c = measure([&] {
                for (std::size_t i = 0; i < kOps; ++i) h.emplace(std::int64_t(i));
            });
            EXPECT_EQ(c.value_ctor, (long long)kOps);  // exactly one construction each
            EXPECT_EQ(c.element_ops(), (long long)kOps);  // and nothing else moves
            return c.element_ops();
        }, 0, 0);
        expect_growth("insert(const T&) element ops" + where, growth::constant, kBase, [&](std::size_t n) {
            H h = make(std::type_identity<H>{}, n);
            const counted x(1);
            const op_counts c = measure([&] {
                for (std::size_t i = 0; i < kOps; ++i) h.insert(x);
            });
            EXPECT_EQ(c.copy_ctor, (long long)kOps);
            EXPECT_EQ(c.element_ops(), (long long)kOps);
            return c.element_ops();
        }, 0, 0);
        expect_block_hops<TypeParam>("emplace() hops" + where, growth::constant, kBase, kOps / kBlock + 1, [&](std::size_t n) {
            P h = make(std::type_identity<P>{}, n);
            return measure([&] {
                for (std::size_t i = 0; i < kOps; ++i) h.emplace(std::int64_t(i));
            }).hops;
        });
        expect_growth("emplace() allocations" + where, growth::constant, kBase, [&](std::size_t n) {
            H h = make(std::type_identity<H>{}, n);
            return measure([&] {
                for (std::size_t i = 0; i < kOps; ++i) h.emplace(std::int64_t(i));
            }).allocs;
        });
    }
}

// insert(n, x), insert_range(rg), insert(first, last): linear in the number of elements
// inserted; exactly one object of type T is constructed for each.
TYPED_TEST(HiveComplexity, InsertManyLinear) {
    using H = typename TestFixture::H;
    using P = typename TestFixture::P;
    expect_growth("insert(n, x) element ops", growth::linear, kBase, [](std::size_t n) {
        H h = filled<H>(kBase);
        const counted x(1);
        const op_counts c = measure([&] { h.insert(n, x); });
        EXPECT_EQ(c.copy_ctor, (long long)n);
        EXPECT_EQ(c.element_ops(), (long long)n);
        return c.element_ops();
    });
    expect_growth("insert_range(rg) element ops", growth::linear, kBase, [](std::size_t n) {
        H h = filled<H>(kBase);
        erase_where(h, [](auto v) { return v % 2 == 0; });
        std::vector<counted> v(n);
        const op_counts c = measure([&] { h.insert_range(v); });
        EXPECT_EQ(c.copy_ctor, (long long)n);
        EXPECT_EQ(c.element_ops(), (long long)n);
        return c.element_ops();
    });
    expect_growth("insert(first, last) element ops", growth::linear, kBase, [](std::size_t n) {
        H h = filled<H>(kBase);
        std::vector<counted> v(n);
        const op_counts c = measure([&] { h.insert(v.begin(), v.end()); });
        EXPECT_EQ(c.copy_ctor, (long long)n);
        return c.element_ops();
    });
    // A fixed number of elements into a growing hive: the existing blocks are not walked.
    expect_block_hops<TypeParam>("insert(n, x) hops, n fixed, hive growing", growth::constant, kBase, kOps / kBlock + 1, [](std::size_t n) {
        P h = filled<P>(n);
        erase_where(h, [](auto v) { return v % 8 == 3; });
        const counted x(1);
        return measure([&] { h.insert(kOps, x); }).hops;
    });
}

// erase(position): linear in the number of elements erased (here one), when no block becomes
// empty.
TYPED_TEST(HiveComplexity, EraseConstant) {
    using H = typename TestFixture::H;
    using P = typename TestFixture::P;
    expect_growth("erase(position) element ops", growth::constant, kBase, [](std::size_t n) {
        H h = filled<H>(n);
        auto its = spread(h, n);
        const op_counts c = measure([&] { for (auto it : its) h.erase(it); });
        EXPECT_EQ(c.dtor, (long long)kOps);  // exactly the erased elements are destroyed
        EXPECT_EQ(c.element_ops(), (long long)kOps);
        return c.element_ops();
    }, 0, 0);
    expect_growth("erase(position) hops", growth::constant, kBase, [](std::size_t n) {
        P h = filled<P>(n);
        auto its = spread(h, n);
        return measure([&] { for (auto it : its) h.erase(it); }).hops;
    });
}

// erase(position) that empties a block: additionally at worst linear in the number of element
// blocks.
TYPED_TEST(HiveComplexity, EraseEmptyingBlockAtWorstLinearInBlocks) {
    using H = typename TestFixture::H;
    using P = typename TestFixture::P;
    // Blocks of one element: every erase empties one. Erase kOps of them, spread over the hive.
    expect_growth("erase(position) emptying a block, element ops", growth::constant, kBase,
                  [](std::size_t n) {
                      H h = filled<H>(n, 1);
                      auto its = spread(h, n, 1);
                      const op_counts c = measure([&] { for (auto it : its) h.erase(it); });
                      EXPECT_EQ(c.dtor, (long long)kOps);
                      return c.element_ops();
                  }, 0, 0);
    expect_growth("erase(position) emptying a block, hops", growth::linear, kBase, [](std::size_t n) {
        P h = filled<P>(n, 1);
        auto its = spread(h, n, 1);
        return measure([&] { for (auto it : its) h.erase(it); }).hops;
    });
}

// erase(first, last): linear in the number of elements erased; blocks emptied add at worst a
// term linear in the number of blocks.
TYPED_TEST(HiveComplexity, EraseRangeLinearInErased) {
    using H = typename TestFixture::H;
    using P = typename TestFixture::P;
    expect_growth("erase(first, last) element ops, range growing", growth::linear, kBase, [](std::size_t n) {
        H h = filled<H>(4 * n);
        auto first = std::next(h.begin(), std::ptrdiff_t(n + kBlock / 2));  // not block-aligned
        auto last = std::next(first, std::ptrdiff_t(n));
        const op_counts c = measure([&] { h.erase(first, last); });
        EXPECT_EQ(c.dtor, (long long)n);
        EXPECT_EQ(c.element_ops(), (long long)n);
        return c.element_ops();
    });
    // A fixed range in a growing hive: neither the elements nor the links followed grow.
    expect_growth("erase(first, last) element ops, hive growing", growth::constant, kBase, [](std::size_t n) {
        H h = filled<H>(n);
        auto first = std::next(h.begin(), std::ptrdiff_t(kBlock / 2));
        auto last = std::next(first, std::ptrdiff_t(kBlock / 2));  // within one block
        return measure([&] { h.erase(first, last); }).element_ops();
    }, 0, 0);
    expect_growth("erase(first, last) hops, within a block, hive growing", growth::constant, kBase,
                  [](std::size_t n) {
                      P h = filled<P>(n);
                      auto first = std::next(h.begin(), std::ptrdiff_t(kBlock / 4));
                      auto last = std::next(first, std::ptrdiff_t(kBlock / 2));
                      return measure([&] { h.erase(first, last); }).hops;
                  });
    // Emptying whole blocks: at worst linear in the number of blocks.
    expect_growth("erase(first, last) hops, emptying blocks, hive growing", growth::linear, kBase,
                  [](std::size_t n) {
                      P h = filled<P>(n);
                      auto first = std::next(h.begin(), std::ptrdiff_t(kBlock / 2));
                      auto last = std::next(first, std::ptrdiff_t(4 * kBlock));
                      return measure([&] { h.erase(first, last); }).hops;
                  });
}

// swap: constant.
TYPED_TEST(HiveComplexity, SwapConstant) {
    using H = typename TestFixture::H;
    using P = typename TestFixture::P;
    expect_growth("swap() element ops", growth::constant, kBase, [](std::size_t n) {
        H a = filled<H>(n), b = filled<H>(n / 2);
        const op_counts c = measure([&] { a.swap(b); });
        EXPECT_EQ(c.allocs, 0);
        return c.element_ops();
    }, 0, 0);
    expect_growth("swap() hops", growth::constant, kBase, [](std::size_t n) {
        P a = filled<P>(n), b = filled<P>(n / 2);
        return measure([&] { a.swap(b); }).hops;
    });
}

// clear(): linear in size() ([sequence.reqmts]); each element destroyed once.
TYPED_TEST(HiveComplexity, ClearLinear) {
    using H = typename TestFixture::H;
    expect_growth("clear() element ops", growth::linear, kBase, [](std::size_t n) {
        H h = filled<H>(n);
        erase_where(h, [](auto v) { return v % 3 == 0; });
        const std::size_t size = h.size();
        const op_counts c = measure([&] { h.clear(); });
        EXPECT_EQ(c.dtor, (long long)size);
        EXPECT_EQ(c.element_ops(), (long long)size);
        return c.element_ops();
    });
}

// erase(hive&, value), erase_if(hive&, pred): linear; one application of pred per element.
TYPED_TEST(HiveComplexity, EraseIfLinear) {
    using H = typename TestFixture::H;
    expect_growth("erase_if() predicate calls", growth::linear, kBase, [](std::size_t n) {
        H h = filled<H>(n);
        long long calls = 0;
        const std::size_t size = h.size();
        const op_counts c = measure([&] {
            erase_if(h, [&](const counted& x) { ++calls; return x.v % 2 == 0; });
        });
        EXPECT_EQ(calls, (long long)size);
        EXPECT_EQ(c.dtor, (long long)(size / 2));
        return calls;
    });
}

// ================================================================== [hive.operations]

// splice(x): linear in the sum of all element blocks in x plus all element blocks in *this.
// No element is constructed, moved or destroyed.
TYPED_TEST(HiveComplexity, SpliceLinearInBlocks) {
    using H = typename TestFixture::H;
    using P = typename TestFixture::P;
    expect_growth("splice() element ops", growth::constant, kBase, [](std::size_t n) {
        H a = filled<H>(n), b = filled<H>(n);
        const op_counts c = measure([&] { a.splice(b); });
        EXPECT_EQ(c.allocs, 0);
        EXPECT_EQ(a.size(), 2 * n);
        return c.element_ops();
    }, 0, 0);
    expect_growth("splice() hops, both growing", growth::linear, kBase, [](std::size_t n) {
        P a = filled<P>(n), b = filled<P>(n);
        erase_where(a, [](auto v) { return v % 5 == 0; });
        return measure([&] { a.splice(b); }).hops;
    });
}

// unique(pred): exactly size() - 1 applications of the predicate if not empty, else none.
TYPED_TEST(HiveComplexity, UniqueExactApplications) {
    using H = typename TestFixture::H;
    expect_growth("unique() predicate calls", growth::linear, kBase, [](std::size_t n) {
        H h(fixed(kBlock));
        for (std::size_t i = 0; i < n; ++i) h.insert(counted(std::int64_t(i / 3)));  // runs of three
        const std::size_t size = h.size();
        std::size_t removed = 0;
        const op_counts c = measure([&] {
            removed = h.unique(counting_pred{[](const counted& a, const counted& b) { return a.v == b.v; }});
        });
        EXPECT_EQ(c.compare, (long long)size - 1);
        EXPECT_EQ(c.dtor, (long long)removed);
        EXPECT_EQ(h.size(), size - removed);
        return c.compare;
    });
    H empty(fixed(kBlock));
    const op_counts c = measure([&] { empty.unique(counting_pred{std::equal_to<counted>()}); });
    EXPECT_EQ(c.compare, 0);
    // The default predicate, std::equal_to, through counted::operator==.
    H h = filled<H>(kBase);
    EXPECT_EQ(measure([&] { h.unique(); }).compare, (long long)kBase - 1);
}

// sort(comp): O(N log N) comparisons, N = size().
TYPED_TEST(HiveComplexity, SortNLogN) {
    using H = typename TestFixture::H;
    auto scrambled = [](std::size_t n) {
        H h(fixed(kBlock));
        std::uint64_t x = 88172645463325252u;  // xorshift: the same order every run
        for (std::size_t i = 0; i < n; ++i) {
            x ^= x << 13; x ^= x >> 7; x ^= x << 17;
            h.insert(counted(std::int64_t(x % (4 * n))));
        }
        erase_where(h, [](auto v) { return v % 7 == 0; });
        return h;
    };
    expect_growth("sort(comp) comparisons", growth::n_log_n, kBase, [&](std::size_t n) {
        H h = scrambled(n);
        const op_counts c = measure([&] { h.sort(counting_pred{[](const counted& a, const counted& b) { return a.v < b.v; }}); });
        EXPECT_TRUE(std::is_sorted(h.begin(), h.end(), [](auto& a, auto& b) { return a.v < b.v; }));
        // A comparison sort needs about N log2 N; allow three times that.
        EXPECT_LE(double(c.compare), 3 * double(h.size()) * std::log2(double(h.size())));
        return c.compare;
    }, 0.15);
    expect_growth("sort() comparisons (operator<)", growth::n_log_n, kBase, [&](std::size_t n) {
        H h = scrambled(n);
        return measure([&] { h.sort(); }).compare;
    }, 0.15);
}

// get_iterator(p): linear in the number of active blocks ([hive.operations]); logarithmic in
// hive_simple, through its address index, and constant time in hive.hpp, both stronger.
TYPED_TEST(HiveComplexity, GetIterator) {
    using P = typename TestFixture::P;
    constexpr bool constant = TypeParam::constant_get_iterator;
    // The hops of kOps lookups at n, 2n and 4n elements.
    auto lookups = [](std::size_t n) {
        P h = filled<P>(n);
        using cp = typename P::const_pointer;  // probe_ptr<const counted>
        std::vector<cp> ptrs;
        for (auto it : spread(h, n)) ptrs.push_back(std::pointer_traits<cp>::pointer_to(*it));
        return measure([&] {
            for (const cp& p : ptrs) EXPECT_EQ(&*h.get_iterator(p), p.raw());
        }).hops;
    };
    if constexpr (constant) {
        expect_growth("get_iterator() hops (constant in hive.hpp)", growth::constant, kBase, lookups);
    } else {
        // A search of the address index: no more steps than the tree is deep, and a scapegoat
        // tree of B nodes is at most log base 3/2 of B deep (plus slack for its largest size
        // since the last rebuild, at most 1.5 B).
        for (int i = 0; i < kSteps; ++i) {
            const std::size_t n = kBase << i;
            const double blocks = double(n / kBlock);
            const double depth = std::log(1.5 * blocks) / std::log(1.5) + 2;
            const long long hops = static_cast<long long>(lookups(n));
            EXPECT_LE(double(hops), double(kOps) * depth)
                << "get_iterator() hops (log B in hive_simple) at n=" << n;
            if (std::getenv("MMJ_COMPLEXITY_VERBOSE"))
                std::printf("  get_iterator() hops at n=%zu: %lld (%.1f per lookup, bound %.1f)\n", n, hops,
                            double(hops) / double(kOps), depth);
        }
    }
}

// ================================================================== iteration

// begin() and end(): constant ([container.reqmts]), even when the first blocks have been
// emptied.
TYPED_TEST(HiveComplexity, BeginEndConstant) {
    using P = typename TestFixture::P;
    expect_growth("begin(), end() hops, first half of the blocks emptied", growth::constant, kBase,
                  [](std::size_t n) {
                      P h = filled<P>(n);
                      erase_where(h, [n](auto v) { return std::size_t(v) < n / 2; });
                      return measure([&] {
                          for (std::size_t i = 0; i < kOps; ++i) {
                              auto b = h.begin();
                              auto e = h.end();
                              EXPECT_TRUE(b != e);
                          }
                      }).hops;
                  });
}

// A full traversal follows each active block's links a fixed number of times: linear in the
// active blocks, independent of the elements per block and of reserved blocks. (The work
// inside a block is in hive_timing.cpp.)
TYPED_TEST(HiveComplexity, IterationLinearInActiveBlocks) {
    using P = typename TestFixture::P;
    auto walk = [](P& h) {
        return measure([&] {
            std::size_t k = 0;
            for (auto it = h.begin(), e = h.end(); it != e; ++it) ++k;
            EXPECT_EQ(k, h.size());
        }).hops;
    };
    auto walk_back = [](P& h) {
        return measure([&] {
            std::size_t k = 0;
            for (auto it = h.end(), b = h.begin(); it != b;) { --it; ++k; }
            EXPECT_EQ(k, h.size());
        }).hops;
    };
    expect_growth("++ over the hive, hops, blocks growing", growth::linear, kBase, [&](std::size_t n) {
        P h = filled<P>(n);
        return walk(h);
    });
    expect_growth("++ over the hive, hops, 32 blocks growing in capacity", growth::constant, kBlock,
                  [&](std::size_t k) {
                      P h = filled<P>(32 * k, k);
                      return walk(h);
                  });
    expect_growth("-- over the hive, hops, 32 blocks growing in capacity", growth::constant, kBlock,
                  [&](std::size_t k) {
                      P h = filled<P>(32 * k, k);
                      return walk_back(h);
                  });
    expect_growth("++ over the hive, hops, sparse blocks growing in capacity", growth::constant, kBlock,
                  [&](std::size_t k) {
                      P h = filled<P>(32 * k, k);
                      erase_where(h, [k](auto v) { return std::size_t(v) % k != k / 2; });  // one per block
                      return walk(h);
                  });
    expect_growth("++ over the hive, hops, reserved blocks growing", growth::constant, kBase,
                  [&](std::size_t n) {
                      P h = filled<P>(kBase);
                      h.reserve(h.capacity() + n);
                      return walk(h);
                  });
    expect_growth("++ over the hive, hops, emptied blocks growing", growth::constant, kBase,
                  [&](std::size_t n) {
                      P h = filled<P>(kBase + n);
                      erase_where(h, [](auto v) { return std::size_t(v) >= kBase; });
                      return walk(h);
                  });
}

#if MMJ_HIVE_EXTENSIONS
// EXTENSIONS: advance, next, prev and distance, found by ADL, skip whole blocks: their work
// depends on the blocks crossed, not on the elements.
TYPED_TEST(HiveComplexity, AdvanceDistanceSkipBlocks) {
    using P = typename TestFixture::P;
    expect_growth("distance(begin, end) hops, 32 blocks growing in capacity", growth::constant, kBlock,
                  [](std::size_t k) {
                      P h = filled<P>(32 * k, k);
                      erase_where(h, [](auto v) { return v % 3 == 0; });
                      return measure([&] {
                          EXPECT_EQ(std::size_t(distance(h.begin(), h.end())), h.size());
                      }).hops;
                  });
    expect_growth("advance(begin, size) hops, 32 blocks growing in capacity", growth::constant, kBlock,
                  [](std::size_t k) {
                      P h = filled<P>(32 * k, k);
                      erase_where(h, [](auto v) { return v % 3 == 0; });
                      return measure([&] {
                          auto it = h.begin();
                          advance(it, std::ptrdiff_t(h.size()));
                          EXPECT_TRUE(it == h.end());
                          it = prev(it, std::ptrdiff_t(h.size()));
                          EXPECT_TRUE(it == h.begin());
                      }).hops;
                  });
    expect_growth("distance(begin, end) hops, blocks growing", growth::linear, kBase, [](std::size_t n) {
        P h = filled<P>(n);
        return measure([&] { (void)distance(h.begin(), h.end()); }).hops;
    });
}

// EXTENSIONS: h.for_each(f) and blocks() visit each active block once; blocks().size() and
// block(pos) are O(1).
TYPED_TEST(HiveComplexity, BlockAccess) {
    using P = typename TestFixture::P;
    expect_growth("h.for_each(f) hops, 32 blocks growing in capacity", growth::constant, kBlock,
                  [](std::size_t k) {
                      P h = filled<P>(32 * k, k);
                      long long calls = 0;
                      const op_counts c = measure([&] { h.for_each([&](counted&) { ++calls; }); });
                      EXPECT_EQ(calls, (long long)h.size());
                      return c.hops;
                  });
    expect_growth("blocks().size(), block(pos) hops", growth::constant, kBase, [](std::size_t n) {
        P h = filled<P>(n);
        auto its = spread(h, n);
        return measure([&] {
            EXPECT_EQ(h.blocks().size(), n / kBlock);
            for (auto it : its) EXPECT_GE(h.block(it).size(), 1u);
        }).hops;
    });
}
#endif  // MMJ_HIVE_EXTENSIONS

}  // namespace
