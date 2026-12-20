// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Size and capacity: empty, size and max_size ([container.reqmts]), and capacity, reserve,
// shrink_to_fit, trim_capacity, the block capacity limits and reshape ([hive.capacity]).
#include "support/hive_test.hpp"

#include <map>

namespace {

using HiveSize = HiveTest;
using HiveReserve = HiveTest;
using HiveShrinkToFit = HiveTest;
using HiveTrimCapacity = HiveTest;
using HiveLimits = HiveTest;
using HiveReshape = HiveTest;

// Pointers to every element, by id: to check that an operation did not move anything.
std::map<int, const Obj*> addresses(const hive<Obj>& h) {
    std::map<int, const Obj*> m;
    for (auto& x : h) m[x.id] = &x;
    return m;
}

void expect_unmoved(const hive<Obj>& h, const std::map<int, const Obj*>& before) {
    EXPECT_EQ(addresses(h), before);
}

}  // namespace

// ================================================================================================
// [container.reqmts]: size, empty, max_size
// ================================================================================================

// size() counts the elements and empty() is size() == 0, through inserts and erases.
TEST_F(HiveSize, SizeAndEmptyTrackInsertAndErase) {
    hive<int> h;
    EXPECT_TRUE(h.empty());
    for (int i = 1; i <= 50; ++i) {
        h.insert(i);
        EXPECT_EQ(h.size(), std::size_t(i));
        EXPECT_FALSE(h.empty());
    }
    for (int i = 49; i >= 0; --i) {
        h.erase(h.begin());
        EXPECT_EQ(h.size(), std::size_t(i));
    }
    EXPECT_TRUE(h.empty());
}

// max_size() is at least size() and no larger than the difference type can count.
TEST_F(HiveSize, MaxSizeBoundsSize) {
    hive<int> h(100, 1);
    EXPECT_GE(h.max_size(), h.size());
    EXPECT_LE(h.max_size(), std::size_t(std::numeric_limits<hive<int>::difference_type>::max()));
    static_assert(noexcept(h.max_size()) && noexcept(h.size()) && noexcept(h.empty()));
}

// capacity() is never less than size().
TEST_F(HiveSize, CapacityIsAtLeastSize) {
    hive<Obj> h = holey_hive(500, 3);
    EXPECT_GE(h.capacity(), h.size());
    h.emplace(1);
    EXPECT_GE(h.capacity(), h.size());
    static_assert(noexcept(h.capacity()));
}

// ================================================================================================
// [hive.capacity]: reserve
// ================================================================================================

// "Ensures: capacity() >= n is true."
TEST_F(HiveReserve, CapacityIsAtLeastN) {
    hive<int> h(hive_limits(4, 16));
    h.reserve(100);
    EXPECT_GE(h.capacity(), 100u);
    EXPECT_TRUE(h.empty());
}

// "If n <= capacity() is true, there are no effects."
TEST_F(HiveReserve, SmallerNHasNoEffect) {
    hive<int> h(hive_limits(4, 16));
    h.reserve(100);
    const auto cap = h.capacity();
    h.reserve(10);
    h.reserve(cap);
    EXPECT_EQ(h.capacity(), cap);
}

// Reserved blocks hold later inserts: up to n elements need no new block ([hive.overview]/2).
TEST_F(HiveReserve, ReservedCapacityIsUsedBeforeAllocating) {
    hive<int> h(hive_limits(4, 16));
    h.reserve(100);
    const auto cap = h.capacity();
    for (int i = 0; i < 100; ++i) h.insert(i);
    EXPECT_EQ(h.capacity(), cap);
}

// "All references, pointers, and iterators referring to elements in *this ... remain valid."
TEST_F(HiveReserve, KeepsElementsInPlace) {
    hive<Obj> h = holey_hive(50, 3);
    const auto before = addresses(h);
    h.reserve(h.capacity() + 1000);
    expect_unmoved(h, before);
}

// "Throws: length_error if satisfying the postcondition would cause capacity() to exceed
// max_size()."
TEST_F(HiveReserve, AboveMaxSizeThrowsLengthError) {
    hive<int> h{1, 2, 3};
    EXPECT_THROW(h.reserve(h.max_size() + 1), std::length_error);
    EXPECT_EQ(h.size(), 3u);
}

#ifndef HIVE_PLF
namespace {
// std::allocator with a small max_size(), so that reserve() can reach it.
template <class T>
struct CappedAllocator {
    using value_type = T;
    CappedAllocator() = default;
    template <class U>
    CappedAllocator(const CappedAllocator<U>&) noexcept {}
    T* allocate(std::size_t n) { return std::allocator<T>().allocate(n); }
    void deallocate(T* p, std::size_t n) noexcept { std::allocator<T>().deallocate(p, n); }
    std::size_t max_size() const noexcept { return (std::size_t(1) << 20) / sizeof(T); }
    friend bool operator==(const CappedAllocator&, const CappedAllocator&) noexcept { return true; }
};
}  // namespace

// LWG4379: reserve() adds whole blocks, so with tight limits it can overshoot n. It throws
// when the least capacity it can reach would exceed max_size(), even though n does not.
TEST_F(HiveReserve, ThrowsWhenWholeBlocksWouldExceedMaxSize) {
    using H = hive<int, CappedAllocator<int>>;
    const std::size_t most = H().max_size();
    std::size_t l = 100;
    while (most % l == 0) ++l;
    ASSERT_TRUE(H::is_within_hard_limits(hive_limits(l, l)));
    const std::size_t fit = most / l * l;  // the most whole blocks of l slots allow

    H h(hive_limits(l, l));
    EXPECT_THROW(h.reserve(fit + 1), std::length_error);  // fit + 1 <= max_size()
    EXPECT_EQ(h.capacity(), 0u);

    h.reserve(fit);
    EXPECT_GE(h.capacity(), fit);
    EXPECT_LE(h.capacity(), h.max_size());
}

// With limits wider than one size, reserve() splits what it adds so the last block is no
// smaller than min, and ends with no more capacity than the limits force.
TEST_F(HiveReserve, ReachesTheLeastCapacityTheLimitsAllow) {
    using H = hive<int, CappedAllocator<int>>;
    H h(hive_limits(300, 400));
    h.reserve(500);  // two blocks are needed, and two blocks hold at least 600
    EXPECT_GE(h.capacity(), 600u);
    EXPECT_LE(h.capacity(), 800u);
}
#endif

// ================================================================================================
// [hive.capacity]: shrink_to_fit
// ================================================================================================

// "It does not increase capacity(), but may reduce capacity()"; size and elements are kept.
TEST_F(HiveShrinkToFit, NeverGrowsAndKeepsElements) {
    hive<Obj> h = holey_hive(400, 2);
    h.reserve(2000);
    const auto cap = h.capacity();
    const auto before = id_set(h);
    h.shrink_to_fit();
    EXPECT_LE(h.capacity(), cap);
    EXPECT_EQ(id_set(h), before);
    validate(h);
}

// A hive with spare blocks and sparse blocks is made smaller.
TEST_F(HiveShrinkToFit, ReducesCapacityOfASparseHive) {
    hive<int> h(hive_limits(4, 16));
    for (int i = 0; i < 1000; ++i) h.insert(i);
    for (auto it = h.begin(); it != h.end();) it = (*it % 4 != 0) ? h.erase(it) : std::next(it);
    h.reserve(3000);
    const auto cap = h.capacity();
    h.shrink_to_fit();
    EXPECT_LT(h.capacity(), cap);
    EXPECT_EQ(h.size(), 250u);
}

// On an empty hive it leaves nothing allocated to elements.
TEST_F(HiveShrinkToFit, EmptyHiveShrinksToNothing) {
    hive<int> h;
    h.shrink_to_fit();
    EXPECT_EQ(h.capacity(), 0u);
    h.reserve(100);
    h.shrink_to_fit();
    EXPECT_EQ(h.capacity(), 0u);
}

// The hive keeps working after a reallocating shrink.
TEST_F(HiveShrinkToFit, HiveIsUsableAfterwards) {
    hive<Obj> h = holey_hive(300, 2);
    h.shrink_to_fit();
    for (int i = 0; i < 100; ++i) h.emplace(1000 + i);
    h.erase(h.begin());
    validate(h);
}

// ================================================================================================
// [hive.capacity]: trim_capacity
// ================================================================================================

// trim_capacity(): "all reserved blocks are deallocated, and capacity() is reduced accordingly".
TEST_F(HiveTrimCapacity, FreesAllReservedBlocks) {
    hive<int> h(hive_limits(4, 16));
    h.reserve(200);
    h.trim_capacity();
    EXPECT_EQ(h.capacity(), 0u);
    for (int i = 0; i < 100; ++i) h.insert(i);
    h.clear();                         // active blocks become reserved
    h.trim_capacity();
    EXPECT_EQ(h.capacity(), 0u);
}

// trim_capacity(n): "if n >= capacity() is true, there are no effects; otherwise, capacity() is
// reduced to no less than n".
TEST_F(HiveTrimCapacity, WithNReducesToNoLessThanN) {
    hive<int> h(hive_limits(4, 16));
    h.reserve(200);
    const auto cap = h.capacity();
    h.trim_capacity(cap + 10);
    EXPECT_EQ(h.capacity(), cap);
    h.trim_capacity(50);
    EXPECT_GE(h.capacity(), 50u);
    EXPECT_LT(h.capacity(), cap);
}

// Active blocks are never freed, so capacity stays at least size().
TEST_F(HiveTrimCapacity, KeepsActiveBlocks) {
    hive<int> h(hive_limits(4, 16));
    for (int i = 0; i < 100; ++i) h.insert(i);
    h.trim_capacity();
    EXPECT_GE(h.capacity(), 100u);
    EXPECT_EQ(h.size(), 100u);
}

// "All references, pointers, and iterators referring to elements in *this, as well as the
// past-the-end iterator, remain valid."
TEST_F(HiveTrimCapacity, KeepsElementsAndIteratorsValid) {
    hive<Obj> h = holey_hive(200, 3);
    h.reserve(1000);
    const auto before = addresses(h);
    auto end = h.end();
    h.trim_capacity();
    expect_unmoved(h, before);
    EXPECT_TRUE(end == h.end());
    static_assert(noexcept(h.trim_capacity()) && noexcept(h.trim_capacity(1)));
}

// ================================================================================================
// [hive.capacity], [hive.overview]/4: block capacity limits
// ================================================================================================

// The default limits are static, constexpr, ordered, within the hard limits, and are what a hive
// constructed without limits reports.
TEST_F(HiveLimits, DefaultLimitsAreWithinHardLimitsAndUsedByDefault) {
    constexpr hive_limits d = hive<int>::block_capacity_default_limits();
    constexpr hive_limits hl = hive<int>::block_capacity_hard_limits();
    static_assert(hl.min <= d.min && d.min <= d.max && d.max <= hl.max);
    hive<int> dflt;
    EXPECT_EQ(dflt.block_capacity_limits().min, d.min);
    EXPECT_EQ(dflt.block_capacity_limits().max, d.max);
    hive<int> sized(100);
    EXPECT_EQ(sized.block_capacity_limits().min, d.min);
    EXPECT_EQ(sized.block_capacity_limits().max, d.max);
    constexpr hive_limits dbig = hive<std::array<char, 4096>>::block_capacity_default_limits();
    static_assert(dbig.min <= dbig.max && dbig.max <= hive<std::array<char, 4096>>::block_capacity_hard_limits().max);
}

// "The maximum hard limit shall be no larger than allocator_traits<Allocator>::max_size()."
TEST_F(HiveLimits, HardLimitsAreOrderedAndAllocatable) {
    constexpr hive_limits hl = hive<int>::block_capacity_hard_limits();
    static_assert(hl.min >= 1 && hl.min <= hl.max);
    EXPECT_LE(hl.max, std::allocator_traits<std::allocator<int>>::max_size(std::allocator<int>()));
}

// block_capacity_limits() returns current-limits.
TEST_F(HiveLimits, LimitsReportWhatWasGiven) {
    hive<int> h(hive_limits(3, 11));
    static_assert(noexcept(h.block_capacity_limits()));
    EXPECT_EQ(h.block_capacity_limits().min, 3u);
    EXPECT_EQ(h.block_capacity_limits().max, 11u);
}

#ifndef HIVE_PLF
// is_within_hard_limits(lim): hl.min <= lim.min && lim.min <= lim.max && lim.max <= hl.max.
TEST_F(HiveLimits, IsWithinHardLimitsMatchesItsDefinition) {
    constexpr hive_limits hl = hive<int>::block_capacity_hard_limits();
    static_assert(hive<int>::is_within_hard_limits(hl));
    static_assert(hive<int>::is_within_hard_limits(hive<int>::block_capacity_default_limits()));
    static_assert(!hive<int>::is_within_hard_limits(hive_limits(hl.min + 1, hl.min)));
    static_assert(!hive<int>::is_within_hard_limits(hive_limits(hl.min, hl.max + 1)));
    if (hl.min > 0) { EXPECT_FALSE(hive<int>::is_within_hard_limits(hive_limits(hl.min - 1, hl.max))); }
}
#endif

// No active block is smaller than min or larger than max ([hive.overview]/4, "within the
// bounds"), observed through capacity: every block is filled in turn.
TEST_F(HiveLimits, BlocksStayWithinLimits) {
    hive<int> h(hive_limits(5, 5));
    for (int i = 0; i < 23; ++i) h.insert(i);
    EXPECT_EQ(h.capacity(), 25u);   // five blocks of exactly five
}

// The largest block the implementation allows can be filled, emptied in the middle and refilled.
TEST_F(HiveLimits, HardMaximumBlockWorks) {
    const auto hard = hive<char>::block_capacity_hard_limits();
    hive<char> h(hive_limits(hard.max, hard.max));
    for (std::size_t i = 0; i < hard.max; ++i) h.insert(char(i));
    EXPECT_EQ(h.capacity(), hard.max);
    auto it = std::next(h.begin());
    while (std::next(it) != h.end()) it = h.erase(it);   // all but the first and last
    EXPECT_EQ(h.size(), 2u);
    EXPECT_EQ(std::distance(h.begin(), h.end()), 2);
    EXPECT_EQ(*std::prev(h.end()), char(hard.max - 1));
    for (std::size_t i = 0; i < hard.max - 2; ++i) h.insert('x');   // refills the run
    EXPECT_EQ(h.capacity(), hard.max);
    EXPECT_EQ(h.size(), hard.max);
}

// ================================================================================================
// [hive.capacity]: reshape
// ================================================================================================

// "block_limits is assigned to current-limits"; "Ensures: size() is unchanged".
TEST_F(HiveReshape, SetsLimitsAndKeepsSize) {
    hive<Obj> h = holey_hive(300, 3, hive_limits(4, 16));
    const auto before = id_set(h);
    h.reshape(hive_limits(8, 8));
    EXPECT_EQ(h.block_capacity_limits().min, 8u);
    EXPECT_EQ(h.block_capacity_limits().max, 8u);
    EXPECT_EQ(id_set(h), before);
    validate(h);
}

// Blocks outside the new bounds are replaced: afterwards every block is within them.
TEST_F(HiveReshape, ReallocatesBlocksOutsideTheNewBounds) {
    hive<int> h(hive_limits(16, 16));
    for (int i = 0; i < 100; ++i) h.insert(i);
    h.reshape(hive_limits(5, 5));
    EXPECT_EQ(h.capacity() % 5, 0u);
    EXPECT_GE(h.capacity(), h.size());
    for (int i = 0; i < 20; ++i) h.insert(i);
    EXPECT_EQ(h.capacity() % 5, 0u);
}

// "If no reallocation happens, [references, pointers and iterators] remain valid": limits that
// every block already fits move nothing.
TEST_F(HiveReshape, LimitsEveryBlockFitsMoveNothing) {
    hive<Obj> h = holey_hive(100, 4, hive_limits(8, 8));
    const auto before = addresses(h);
    h.reshape(hive_limits(4, 16));
    expect_unmoved(h, before);
    EXPECT_EQ(h.block_capacity_limits().min, 4u);
}

// [hive.overview]/4: limits outside the hard limits are erroneous; ours throw length_error and
// leave the hive as it was.
TEST_F(HiveReshape, InvalidLimitsThrowAndChangeNothing) {
    hive<Obj> h = holey_hive(50, 3, hive_limits(4, 16));
    const auto before = ids(h);
    EXPECT_THROW(h.reshape(hive_limits(10, 5)), LIMIT_ERROR);
    EXPECT_THROW(h.reshape(hive_limits(4, std::size_t(1) << 30)), LIMIT_ERROR);
    EXPECT_EQ(ids(h), before);
    EXPECT_EQ(h.block_capacity_limits().min, 4u);
    EXPECT_EQ(h.block_capacity_limits().max, 16u);
}

// The hive keeps working after a reallocating reshape, under the new limits.
TEST_F(HiveReshape, HiveIsUsableAfterwards) {
    hive<Obj> h = holey_hive(200, 2, hive_limits(4, 16));
    h.reshape(hive_limits(3, 3));
    for (int i = 0; i < 50; ++i) h.emplace(1000 + i);
    for (auto it = h.begin(); it != h.end();) it = (it->id % 5 == 0) ? h.erase(it) : std::next(it);
    validate(h);
}

// Beyond the standard's requirements (plf::hive moves every element instead): reshape moves
// only the elements of blocks outside the new limits, keeps reserved blocks that fit them, and
// changes nothing if it throws.
#ifndef HIVE_PLF
namespace {

// Two blocks of 8 slots holding ids 0..15, then a block of 32 holding ids 100..131, spliced on.
hive<Obj> mixed_blocks() {
    hive<Obj> h(hive_limits(8, 8));
    for (int i = 0; i < 16; ++i) h.emplace(i);
    h.reshape(hive_limits(8, 32));  // every block fits: nothing moves
    hive<Obj> big(hive_limits(32, 32));
    for (int i = 0; i < 32; ++i) big.emplace(100 + i);
    h.splice(big);
    return h;
}

// An Obj whose move constructor may throw, so reshape must copy it (std::move_if_noexcept),
// and the copy throws when throw_countdown runs out.
struct CopiedObj : Obj {
    using Obj::Obj;
    CopiedObj(const CopiedObj&) = default;
    CopiedObj(CopiedObj&& o) noexcept(false) : Obj(static_cast<const Obj&>(o)) {}
    CopiedObj& operator=(const CopiedObj&) = default;
};

// An allocator that counts allocations, and whose allocations throw std::bad_alloc once
// alloc_countdown reaches 0.
inline long alloc_countdown = -1;
inline long allocations = 0;
template <class T>
struct failing_alloc {
    using value_type = T;
    failing_alloc() = default;
    template <class U> failing_alloc(const failing_alloc<U>&) {}
    T* allocate(std::size_t n) {
        if (alloc_countdown >= 0 && alloc_countdown-- == 0) throw std::bad_alloc();
        ++allocations;
        return std::allocator<T>().allocate(n);
    }
    void deallocate(T* p, std::size_t n) { std::allocator<T>().deallocate(p, n); }
    template <class U> bool operator==(const failing_alloc<U>&) const { return true; }
};

template <class H>
std::map<int, const void*> element_addresses(const H& h) {
    std::map<int, const void*> m;
    for (auto& x : h) m[x.id] = &x;
    return m;
}

}  // namespace

// Elements in blocks within the new limits stay where they are; only the others move.
TEST_F(HiveReshape, OnlyBlocksOutsideTheNewBoundsMove) {
    hive<Obj> h = mixed_blocks();
    const auto before = id_set(h);
    const auto where = addresses(h);
    h.reshape(hive_limits(16, 32));  // the two 8-slot blocks no longer fit
    EXPECT_EQ(id_set(h), before);
    const auto after = addresses(h);
    for (int i = 100; i < 132; ++i) EXPECT_EQ(after.at(i), where.at(i)) << "id " << i;
    EXPECT_EQ(h.block_capacity_limits().min, 16u);
    validate(h);
    for (int i = 0; i < 40; ++i) h.emplace(200 + i);
    validate(h);
}

// Reserved blocks within the new limits are kept, and used for the moving elements before
// anything is allocated.
TEST_F(HiveReshape, ReservedBlocksThatFitAreReused) {
    hive<Obj, failing_alloc<Obj>> h(hive_limits(8, 8));
    for (int i = 0; i < 16; ++i) h.emplace(i);
    h.reshape(hive_limits(8, 32));
    h.reserve(h.capacity() + 32);  // reserved blocks, the first of at least 28 slots
    const std::size_t before = h.capacity();
    allocations = 0;
    h.reshape(hive_limits(16, 32));
    EXPECT_EQ(allocations, 0) << "the moving elements go into the reserved block";
    EXPECT_LE(h.capacity(), before - 16) << "the two 8-slot blocks are freed";
    EXPECT_GE(h.capacity(), h.size() + 12) << "the reserved block is kept";
    EXPECT_EQ(h.size(), 16u);
    validate(h);
}

// If allocation throws, nothing changes: elements, addresses, limits and capacity.
TEST_F(HiveReshape, AllocationFailureChangesNothing) {
    using FH = hive<Obj, failing_alloc<Obj>>;
    bool succeeded = false;
    for (long k = 0; !succeeded && k < 64; ++k) {
        FH h(hive_limits(8, 8));
        for (int i = 0; i < 40; ++i) h.emplace(i);
        h.erase(std::next(h.begin(), 3));
        const auto ids_before = ids(h);
        const auto where = element_addresses(h);
        const std::size_t cap = h.capacity();
        alloc_countdown = k;
        try {
            h.reshape(hive_limits(16, 64));
            succeeded = true;
        } catch (const std::bad_alloc&) {
            alloc_countdown = -1;
            EXPECT_EQ(ids(h), ids_before) << "failing allocation " << k;
            EXPECT_EQ(element_addresses(h), where);
            EXPECT_EQ(h.capacity(), cap);
            EXPECT_EQ(h.block_capacity_limits().min, 8u);
            EXPECT_EQ(h.block_capacity_limits().max, 8u);
            validate(h);
        }
        alloc_countdown = -1;
    }
    EXPECT_TRUE(succeeded);
}

// If copying an element throws (move_if_noexcept copies when T's move may throw), the elements,
// their addresses and the limits are unchanged.
TEST_F(HiveReshape, ThrowingCopyLeavesElementsInPlace) {
    hive<CopiedObj> h(hive_limits(8, 8));
    for (int i = 0; i < 24; ++i) h.emplace(i);
    const auto ids_before = ids(h);
    const auto where = element_addresses(h);
    throw_countdown = 10;  // the tenth copy throws
    EXPECT_THROW(h.reshape(hive_limits(16, 32)), int);
    throw_countdown = -1;
    EXPECT_EQ(ids(h), ids_before);
    EXPECT_EQ(element_addresses(h), where);
    EXPECT_EQ(h.block_capacity_limits().max, 8u);
    for (int i = 0; i < 10; ++i) h.emplace(100 + i);
    EXPECT_EQ(h.size(), 34u);
    h.reshape(hive_limits(16, 32));  // and then succeeds
    EXPECT_EQ(h.size(), 34u);
}
#endif
