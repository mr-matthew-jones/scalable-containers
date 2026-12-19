// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Construction, copy, move and assignment: [hive.cons], with the allocator rules of
// [container.alloc.reqmts] and the interface requirements of [hive.overview].
//
// One test per promise: each constructor's contents and limits, copy and move keeping order,
// move leaving its source empty and its elements where they were, assignment keeping or taking
// the limits as the standard says, and allocator propagation.
#include "support/hive_test.hpp"

#include <list>
#include <ranges>
#include <sstream>

namespace {

using HiveInterface = HiveTest;
using HiveCons = HiveTest;
using HiveAssign = HiveTest;
using HiveAllocator = HiveTest;

}  // namespace

// ================================================================================================
// [hive.overview]: the class interface
// ================================================================================================

// [hive.overview]/5: hive meets the container, reversible container and allocator-aware
// container requirements; /6: its iterators are bidirectional and three-way comparable.
TEST_F(HiveInterface, MeetsContainerAndRangeConcepts) {
    static_assert(std::bidirectional_iterator<hive<int>::iterator>);
    static_assert(std::bidirectional_iterator<hive<int>::const_iterator>);
    static_assert(std::three_way_comparable<hive<int>::iterator, std::strong_ordering>);
    static_assert(std::ranges::bidirectional_range<hive<int>>);
    static_assert(std::ranges::sized_range<hive<int>>);
    static_assert(std::ranges::common_range<hive<int>>);
    static_assert(std::is_same_v<hive<int>::value_type, int>);
    static_assert(std::is_same_v<hive<int>::reference, int&>);
    static_assert(std::is_same_v<hive<int>::const_reference, const int&>);
#ifndef HIVE_PLF   // plf::hive has reverse iterator classes of its own
    static_assert(std::is_same_v<hive<int>::reverse_iterator, std::reverse_iterator<hive<int>::iterator>>);
    static_assert(std::is_same_v<hive<int>::const_reverse_iterator, std::reverse_iterator<hive<int>::const_iterator>>);
#endif
    static_assert(std::is_unsigned_v<hive<int>::size_type>);
    static_assert(std::is_signed_v<hive<int>::difference_type>);
}

// [container.reqmts]: iterator converts to const_iterator, not the other way round.
TEST_F(HiveInterface, IteratorConvertsToConstIteratorOnly) {
    static_assert(std::is_convertible_v<hive<int>::iterator, hive<int>::const_iterator>);
    static_assert(!std::is_convertible_v<hive<int>::const_iterator, hive<int>::iterator>);
    hive<int> h{1, 2, 3};
    hive<int>::iterator it = h.begin();
    hive<int>::const_iterator cit = it;
    EXPECT_TRUE(it == cit && cit == it && !(it < cit) && !(it != cit));
}

// [hive.cons]: the move constructor is noexcept; move assignment is noexcept when the allocator
// propagates or is always equal (std::allocator).
TEST_F(HiveInterface, MoveIsNoexceptWithStdAllocator) {
    static_assert(std::is_nothrow_move_constructible_v<hive<int>>);
    static_assert(std::is_nothrow_move_assignable_v<hive<int>>);
    static_assert(std::is_nothrow_default_constructible_v<hive<int>>);
}

// ================================================================================================
// [hive.cons]: constructors
// ================================================================================================

// hive() and hive(const Allocator&): "Constructs an empty hive", with the default limits
// ([hive.overview]/4: "the implementation's default limits are used").
TEST_F(HiveCons, DefaultIsEmptyWithDefaultLimits) {
    hive<int> h;
    EXPECT_TRUE(h.empty());
    EXPECT_EQ(h.size(), 0u);
    EXPECT_TRUE(h.begin() == h.end());
    EXPECT_EQ(h.capacity(), 0u);
    const hive_limits d = hive<int>::block_capacity_default_limits();
    EXPECT_EQ(h.block_capacity_limits().min, d.min);
    EXPECT_EQ(h.block_capacity_limits().max, d.max);
}

TEST_F(HiveCons, AllocatorConstructorUsesThatAllocator) {
    using A = counting_alloc<int>;
    hive<int, A> h{A(7)};
    EXPECT_TRUE(h.empty());
    EXPECT_EQ(h.get_allocator().tag, 7);
}

// hive(hive_limits, const Allocator&): empty, "Initializes current-limits with block_limits".
TEST_F(HiveCons, LimitsConstructorStoresLimits) {
    hive<int> h(hive_limits(5, 20));
    EXPECT_TRUE(h.empty());
    EXPECT_EQ(h.block_capacity_limits().min, 5u);
    EXPECT_EQ(h.block_capacity_limits().max, 20u);
}

// hive(n): "n default-inserted elements" (value-initialised).
TEST_F(HiveCons, CountConstructorDefaultInsertsN) {
    hive<Defaulted> h(6);
    EXPECT_EQ(h.size(), 6u);
    EXPECT_TRUE(std::ranges::all_of(h, [](const Defaulted& d) { return d.v == 17; }));
    hive<int> z(4);
    EXPECT_EQ(z.size(), 4u);
    EXPECT_TRUE(std::ranges::all_of(z, [](int x) { return x == 0; }));
    hive<int> lim(4, hive_limits(2, 3));
    EXPECT_EQ(lim.size(), 4u);
    EXPECT_EQ(lim.block_capacity_limits().max, 3u);
}

// hive(n, value): "n copies of value".
TEST_F(HiveCons, CountValueConstructorCopiesValueNTimes) {
    hive<int> h(5, 7);
    EXPECT_EQ(h.size(), 5u);
    EXPECT_TRUE(std::ranges::all_of(h, [](int x) { return x == 7; }));
    hive<int> lim(5, 7, hive_limits(3, 4));
    EXPECT_EQ(lim.size(), 5u);
    EXPECT_EQ(lim.block_capacity_limits().min, 3u);
    hive<int> none(0, 7);
    EXPECT_TRUE(none.empty());
}

// hive(first, last): "Constructs a hive equal to the range [first, last)": same elements in the
// same order.
TEST_F(HiveCons, IteratorRangeConstructorEqualsRange) {
    const std::vector<int> v{5, 1, 4, 1, 5, 9, 2, 6};
    hive<int> h(v.begin(), v.end());
    EXPECT_EQ(values(h), v);
    hive<int> lim(v.begin(), v.end(), hive_limits(3, 3));
    EXPECT_EQ(values(lim), v);
    EXPECT_EQ(lim.block_capacity_limits().max, 3u);
}

// The iterator-pair constructor accepts single-pass input iterators.
TEST_F(HiveCons, IteratorRangeConstructorAcceptsInputIterators) {
    std::istringstream in("3 1 4 1 5");
    hive<int> h{std::istream_iterator<int>(in), std::istream_iterator<int>()};
    EXPECT_EQ(values(h), (std::vector<int>{3, 1, 4, 1, 5}));
}

// hive(from_range, rg): "a hive object equal to the range rg". (plf_hive.h has no from_range
// with GCC 13's library.)
#ifndef HIVE_PLF
TEST_F(HiveCons, FromRangeConstructorEqualsRange) {
    const std::list<int> l{8, 6, 7, 5, 3, 0, 9};
    hive<int> h(impl::from_range, l);
    EXPECT_EQ(values(h), std::vector<int>(l.begin(), l.end()));
    hive<int> lim(impl::from_range, l, hive_limits(4, 4));
    EXPECT_EQ(values(lim), std::vector<int>(l.begin(), l.end()));
    EXPECT_EQ(lim.block_capacity_limits().min, 4u);
    hive<int> view(impl::from_range, std::views::iota(0, 5));
    EXPECT_EQ(values(view), (std::vector<int>{0, 1, 2, 3, 4}));
}
#endif

// hive(initializer_list): "a hive object equal to il".
TEST_F(HiveCons, InitializerListConstructorEqualsList) {
    hive<int> h{3, 1, 2};
    EXPECT_EQ(values(h), (std::vector<int>{3, 1, 2}));
    hive<int> lim({10, 3}, hive_limits(2, 4));
    EXPECT_EQ(values(lim), (std::vector<int>{10, 3}));
    EXPECT_EQ(lim.block_capacity_limits().max, 4u);
}

// Deduction guides ([hive.overview] synopsis). plf_hive.h has none; the test reaches each hive
// through an alias template, so CTAD needs C++20 alias deduction (GCC 10+, Clang 19+). MSVC
// (VS 2022) advertises it but cannot deduce through these aliases (C2641).
#if !defined(HIVE_PLF) && __cpp_deduction_guides >= 201907L && !(defined(_MSC_VER) && !defined(__clang__))
TEST_F(HiveCons, DeductionGuidesDeduceTheElementType) {
    hive<int> a{1, 2, 3};
    std::vector<int> v{4, 5, 6};
    hive b(a.begin(), a.end());
    static_assert(std::is_same_v<decltype(b), hive<int>>);
    hive c(impl::from_range, v);
    static_assert(std::is_same_v<decltype(c), hive<int>>);
    EXPECT_EQ(c.size(), 3u);
}
#endif

// [hive.overview]/4: limits outside the hard limits, or min > max, are erroneous with
// implementation-defined effects. Ours throw length_error.
TEST_F(HiveCons, InvalidLimitsThrowLengthError) {
    EXPECT_THROW(hive<int>(hive_limits(10, 5)), LIMIT_ERROR);
    EXPECT_THROW(hive<int>(hive_limits(1, std::size_t(1) << 30)), LIMIT_ERROR);
    EXPECT_THROW(hive<int>(3, 1, hive_limits(10, 5)), LIMIT_ERROR);
}

// hive(const hive& x): "equal to x", "Initializes current-limits with x.current-limits".
TEST_F(HiveCons, CopyEqualsSourceAndTakesItsLimits) {
    hive<Obj> src = holey_hive(100, 3, hive_limits(5, 9));
    hive<Obj> copy(src);
    EXPECT_EQ(ids(copy), ids(src));
    EXPECT_EQ(copy.block_capacity_limits().min, 5u);
    EXPECT_EQ(copy.block_capacity_limits().max, 9u);
    validate(copy);
}

// A copy is independent: changing one does not change the other.
TEST_F(HiveCons, CopyIsIndependentOfSource) {
    hive<int> src{1, 2, 3};
    hive<int> copy(src);
    *copy.begin() = 99;
    copy.insert(4);
    src.erase(std::next(src.begin()));
    EXPECT_EQ(values(src), (std::vector<int>{1, 3}));
    EXPECT_EQ(copy.size(), 4u);
    EXPECT_EQ(*copy.begin(), 99);
}

// hive(hive&& x): "x.empty() is true"; "Pointers and references to the elements of x now refer
// to those same elements but as members of *this"; "The relative order ... is the same"; limits
// are taken from x.
TEST_F(HiveCons, MoveStealsBlocksKeepsOrderAndEmptiesSource) {
    hive<Obj> src = holey_hive(200, 4, hive_limits(6, 12));
    const std::vector<int> order = ids(src);
    std::vector<const Obj*> addrs;
    for (auto& x : src) addrs.push_back(&x);
    auto it = std::next(src.begin(), 10);
    const long built = constructions;

    hive<Obj> dst(std::move(src));
    EXPECT_TRUE(src.empty());
    EXPECT_EQ(ids(dst), order);
    EXPECT_EQ(constructions, built) << "a move construction moves blocks, not elements";
    std::size_t i = 0;
    for (auto& x : dst) EXPECT_EQ(&x, addrs[i++]);
    EXPECT_EQ(&*it, addrs[10]);                      // the iterator now behaves as one into dst
    EXPECT_TRUE(dst.get_iterator(addrs[10]) == it);
    EXPECT_EQ(dst.block_capacity_limits().min, 6u);
    EXPECT_EQ(dst.block_capacity_limits().max, 12u);
    validate(dst);
}

// hive(hive&&, alloc) with an equal allocator steals the blocks.
TEST_F(HiveCons, AllocatorExtendedMoveWithEqualAllocatorSteals) {
    using A = counting_alloc<Obj>;
    hive<Obj, A> src(hive_limits(3, 7), A(2));
    for (int i = 0; i < 40; ++i) src.emplace(i);
    const Obj* first = &*src.begin();
    hive<Obj, A> dst(std::move(src), A(2));
    EXPECT_TRUE(src.empty());
    EXPECT_EQ(dst.size(), 40u);
    EXPECT_EQ(&*dst.begin(), first);
}

// hive(hive&&, alloc) with an unequal allocator moves each element; x is still left empty, and
// the order is kept.
TEST_F(HiveCons, AllocatorExtendedMoveWithUnequalAllocatorMovesElements) {
    using A = counting_alloc<Obj>;
    hive<Obj, A> src(hive_limits(3, 7), A(1));
    for (int i = 0; i < 40; ++i) src.emplace(i);
    const std::vector<int> order = ids(src);
    hive<Obj, A> dst(std::move(src), A(2));
    EXPECT_TRUE(src.empty());
    EXPECT_EQ(ids(dst), order);
    EXPECT_EQ(dst.get_allocator().tag, 2);
}

// hive(const hive&, alloc): equal to x, using alloc.
TEST_F(HiveCons, AllocatorExtendedCopyUsesGivenAllocator) {
    using A = counting_alloc<Obj>;
    hive<Obj, A> src(hive_limits(3, 7), A(1));
    for (int i = 0; i < 30; ++i) src.emplace(i);
    hive<Obj, A> copy(src, A(5));
    EXPECT_EQ(ids(copy), ids(src));
    EXPECT_EQ(copy.get_allocator().tag, 5);
    EXPECT_EQ(copy.block_capacity_limits().min, 3u);
}

// The destructor destroys every element and frees every block (checked by the fixture and by
// the byte count).
TEST_F(HiveCons, DestructorReleasesElementsAndMemory) {
    live_bytes = 0;
    {
        using A = counting_alloc<Obj>;
        hive<Obj, A> h(hive_limits(4, 8), A(1));
        for (int i = 0; i < 100; ++i) h.emplace(i);
        for (auto it = h.begin(); it != h.end();) it = (it->id % 3) ? std::next(it) : h.erase(it);
        h.reserve(300);
    }
    EXPECT_EQ(live_bytes, 0);
}

// ================================================================================================
// [hive.cons]: assignment
// ================================================================================================

// operator=(const hive&): "All elements in x are copied into *this, maintaining their relative
// order"; "current-limits is unchanged".
TEST_F(HiveAssign, CopyAssignmentCopiesInOrderAndKeepsOwnLimits) {
    hive<Obj> src = holey_hive(60, 5, hive_limits(3, 7));
    hive<Obj> dst(hive_limits(4, 8));
    for (int i = 0; i < 10; ++i) dst.emplace(1000 + i);
    dst = src;
    EXPECT_EQ(ids(dst), ids(src));
    EXPECT_EQ(dst.block_capacity_limits().min, 4u);
    EXPECT_EQ(dst.block_capacity_limits().max, 8u);
    validate(dst);
}

// Self-assignment leaves the hive as it was ([container.reqmts]: CopyAssignable). plf::hive
// asserts &source != this, which would end the survey run, so it is left out there.
#ifndef HIVE_PLF
TEST_F(HiveAssign, SelfCopyAssignmentChangesNothing) {
    hive<Obj> h = holey_hive(30, 4);
    const auto before = ids(h);
    const hive<Obj>& alias = h;
    h = alias;
    EXPECT_EQ(ids(h), before);
}
#endif

// operator=(hive&&) with equal allocators: current-limits set to x's, blocks moved (element
// addresses kept), order kept, "x.empty() is true".
TEST_F(HiveAssign, MoveAssignmentStealsBlocksAndTakesLimits) {
    hive<Obj> src = holey_hive(80, 3, hive_limits(5, 10));
    const std::vector<int> order = ids(src);
    const Obj* first = &*src.begin();
    hive<Obj> dst(hive_limits(4, 8));
    for (int i = 0; i < 10; ++i) dst.emplace(1000 + i);
    dst = std::move(src);
    EXPECT_TRUE(src.empty());
    EXPECT_EQ(ids(dst), order);
    EXPECT_EQ(&*dst.begin(), first);
    EXPECT_EQ(dst.block_capacity_limits().min, 5u);
    EXPECT_EQ(dst.block_capacity_limits().max, 10u);
}

// operator=(hive&&) with unequal, non-propagating allocators: each element is moved, the
// target's limits are kept, order kept, x is left empty.
TEST_F(HiveAssign, MoveAssignmentWithUnequalAllocatorMovesElementsAndKeepsLimits) {
    using A = counting_alloc<Obj>;
    hive<Obj, A> src(hive_limits(3, 7), A(1)), dst(hive_limits(5, 9), A(2));
    for (int i = 0; i < 50; ++i) src.emplace(i);
    const std::vector<int> order = ids(src);
    dst = std::move(src);
    EXPECT_TRUE(src.empty());
    EXPECT_EQ(ids(dst), order);
    EXPECT_EQ(dst.get_allocator().tag, 2);
    EXPECT_EQ(dst.block_capacity_limits().min, 5u);
    EXPECT_EQ(dst.block_capacity_limits().max, 9u);
}

// operator=(initializer_list) replaces the contents.
TEST_F(HiveAssign, InitializerListAssignmentReplacesContents) {
    hive<int> h{9, 9, 9, 9};
    h = {1, 2};
    EXPECT_EQ(values(h), (std::vector<int>{1, 2}));
}

// assign(first, last), assign(n, v), assign(il) and assign_range(rg) ([sequence.reqmts]):
// replace the contents with the given elements; the limits are unchanged.
TEST_F(HiveAssign, AssignFormsReplaceContents) {
    hive<int> h({7, 7, 7}, hive_limits(3, 5));
    const std::vector<int> v{4, 5, 6, 7};
    h.assign(v.begin(), v.end());
    EXPECT_EQ(values(h), v);
    h.assign(3, 1);
    EXPECT_EQ(values(h), (std::vector<int>{1, 1, 1}));
    h.assign({9, 8});
    EXPECT_EQ(values(h), (std::vector<int>{9, 8}));
    h.assign_range(std::views::iota(0, 6));
    EXPECT_EQ(values(h), (std::vector<int>{0, 1, 2, 3, 4, 5}));
    EXPECT_EQ(h.block_capacity_limits().min, 3u);
    EXPECT_EQ(h.block_capacity_limits().max, 5u);
}

TEST_F(HiveAssign, AssignOfNothingEmptiesTheHive) {
    hive<Obj> h = holey_hive(20, 0);
    std::vector<Obj> none;
    h.assign(none.begin(), none.end());
    EXPECT_TRUE(h.empty());
}

// ================================================================================================
// [container.alloc.reqmts]: allocator propagation
// ================================================================================================

TEST_F(HiveAllocator, GetAllocatorReturnsTheConstructionAllocator) {
    using A = counting_alloc<int>;
    hive<int, A> h(hive_limits(3, 7), A(4));
    EXPECT_EQ(h.get_allocator().tag, 4);
#ifndef HIVE_PLF   // plf::hive names no allocator_type
    static_assert(std::is_same_v<hive<int, A>::allocator_type, A>);
#endif
}

// Copy construction uses select_on_container_copy_construction (here: a copy of the source's).
TEST_F(HiveAllocator, CopyConstructionCopiesTheAllocator) {
    using A = counting_alloc<int>;
    hive<int, A> src(hive_limits(3, 7), A(4));
    src.insert(1);
    hive<int, A> copy(src);
    EXPECT_EQ(copy.get_allocator().tag, 4);
}

// Non-propagating allocators stay with their hive through copy and move assignment and swap.
TEST_F(HiveAllocator, NonPropagatingAllocatorStaysPut) {
    using A = counting_alloc<Obj>;
    hive<Obj, A> a(hive_limits(3, 7), A(1)), b(hive_limits(3, 7), A(3));
    for (int i = 0; i < 20; ++i) a.emplace(i);
    b = a;
    EXPECT_EQ(b.get_allocator().tag, 3);
    b = std::move(a);
    EXPECT_EQ(b.get_allocator().tag, 3);
}

// Propagating allocators follow the contents on copy assignment, move assignment and swap.
TEST_F(HiveAllocator, PropagatingAllocatorFollowsContents) {
    using A = counting_alloc<Obj, true>;
    live_bytes = 0;
    {
        hive<Obj, A> a(hive_limits(3, 7), A(1)), b(hive_limits(3, 7), A(2));
        for (int i = 0; i < 20; ++i) a.emplace(i);
        b = a;
        EXPECT_EQ(b.get_allocator().tag, 1);
        EXPECT_EQ(ids(b), ids(a));
        hive<Obj, A> c(hive_limits(3, 7), A(3));
        const Obj* first = &*a.begin();
        c = std::move(a);
        EXPECT_EQ(c.get_allocator().tag, 1);
        EXPECT_EQ(&*c.begin(), first);
        hive<Obj, A> d(hive_limits(3, 7), A(4));
        d.swap(c);
        EXPECT_EQ(d.get_allocator().tag, 1);
        EXPECT_EQ(c.get_allocator().tag, 4);
        EXPECT_EQ(d.size(), 20u);
    }
    EXPECT_EQ(live_bytes, 0);
}

// Everything allocated through a stateful allocator is given back to it.
TEST_F(HiveAllocator, AllMemoryReturnedThroughEveryOperation) {
    live_bytes = 0;
    {
        using A = counting_alloc<Obj>;
        hive<Obj, A> a(hive_limits(3, 7), A(1));
        for (int i = 0; i < 100; ++i) a.emplace(i);
        hive<Obj, A> b(hive_limits(3, 7), A(2));
        b = std::move(a);
        hive<Obj, A> c(std::move(b), A(2));
        hive<Obj, A> d(c, A(3));
        d = c;
        hive<Obj, A> e(hive_limits(3, 7), A(3));
        e.splice(d);
        EXPECT_EQ(e.size(), 100u);
        EXPECT_TRUE(d.empty());
        e.reserve(500);
        e.shrink_to_fit();
        e.reshape(hive_limits(5, 6));
    }
    EXPECT_EQ(live_bytes, 0);
}
