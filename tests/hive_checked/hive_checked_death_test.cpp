// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// hive_checked<H> misused: each test breaks one rule and expects the process to abort with
// hive_checked's message, for both layouts and hive_simple. The checks do not depend on NDEBUG.
// Built with MMJ_HIVE_CHECKED=1, so maybe_hive_checked is hive_checked here.
#define MMJ_HIVE_CHECKED 1
#include <mmj/containers/hive.hpp>
#include <mmj/containers/hive/checked.hpp>
#include <mmj/containers/hive/simple.hpp>

#include <gtest/gtest.h>

#include <iterator>
#include <memory>
#include <type_traits>
#ifdef _WIN32
#include <crtdbg.h>
#include <stdlib.h>
#endif

namespace mc = mmj::containers;

static_assert(std::is_same_v<mc::maybe_hive_checked<mc::hive<int, std::allocator<int>, mc::hive_layout::skipfield>>,
                             mc::hive_checked<mc::hive<int, std::allocator<int>, mc::hive_layout::skipfield>>>);

namespace {

// The Windows CRT would otherwise show a dialog box for the abort, which hangs an unattended
// run. Report to stderr instead. (Called in the child process that dies.)
void quiet_abort() {
#ifdef _WIN32
    _set_error_mode(_OUT_TO_STDERR);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
}

template <class D>
D filled(int n = 100) {
    D h;
    for (int i = 0; i < n; ++i) h.insert(i);
    return h;
}

}  // namespace

template <class H>
class DebugHiveDeathTest : public ::testing::Test {
protected:
    void SetUp() override { GTEST_FLAG_SET(death_test_style, "threadsafe"); }
};
using Hives = ::testing::Types<mc::hive_checked<mc::hive<int>>,
                               mc::hive_checked<mc::hive<int, std::allocator<int>, mc::hive_layout::skipfield>>,
                               mc::hive_checked<mc::hive_simple<int>>>;
TYPED_TEST_SUITE(DebugHiveDeathTest, Hives);

// Iterators of another hive -------------------------------------------------------------

TYPED_TEST(DebugHiveDeathTest, EraseWithIteratorOfAnotherHive) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        auto b = filled<TypeParam>();
        a.erase(b.begin());
    }, "erase\\(pos\\): the iterator belongs to a different hive");
}

TYPED_TEST(DebugHiveDeathTest, InsertWithHintOfAnotherHive) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        auto b = filled<TypeParam>();
        a.insert(b.begin(), 1);
    }, "insert\\(hint, v\\): the iterator belongs to a different hive");
}

TYPED_TEST(DebugHiveDeathTest, EmplaceHintWithEndOfAnotherHive) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        auto b = filled<TypeParam>();
        a.emplace_hint(b.end(), 1);
    }, "emplace_hint\\(hint, ...\\): the iterator belongs to a different hive");
}

TYPED_TEST(DebugHiveDeathTest, EraseRangeWithIteratorsOfAnotherHive) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        auto b = filled<TypeParam>();
        a.erase(a.begin(), b.end());
    }, "erase\\(first, last\\): the iterator belongs to a different hive");
}

TYPED_TEST(DebugHiveDeathTest, CompareIteratorsOfDifferentHives) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        auto b = filled<TypeParam>();
        (void)(a.begin() == b.begin());
    }, "operator==: the iterators belong to different hives");
}

TYPED_TEST(DebugHiveDeathTest, OrderIteratorsOfDifferentHives) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        auto b = filled<TypeParam>();
        (void)(a.begin() < b.end());
    }, "operator<=>: the iterators belong to different hives");
}

TYPED_TEST(DebugHiveDeathTest, SplicedIteratorUsedWithItsOldHive) {
    // After a.splice(b), b's iterators are a's: erasing through b is a mistake.
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        auto b = filled<TypeParam>();
        auto it = b.begin();
        a.splice(b);
        b.erase(it);
    }, "erase\\(pos\\): the iterator belongs to a different hive");
}

TYPED_TEST(DebugHiveDeathTest, GetIteratorOfForeignPointer) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        int x = 0;
        (void)a.get_iterator(&x);
    }, "get_iterator\\(p\\): p does not point to an element of this hive");
}

TYPED_TEST(DebugHiveDeathTest, GetIteratorOfErasedElement) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        const int* p = &*a.begin();
        a.erase(a.begin());
        (void)a.get_iterator(p);
    }, "get_iterator\\(p\\): p does not point to an element of this hive");
}

// end() and begin() ----------------------------------------------------------------------

TYPED_TEST(DebugHiveDeathTest, DereferenceEnd) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        (void)*a.end();
    }, "operator\\*: dereferencing end\\(\\)");
}

TYPED_TEST(DebugHiveDeathTest, DereferenceEndOfEmptyHive) {
    EXPECT_DEATH({
        quiet_abort();
        TypeParam a;
        (void)*a.begin();
    }, "operator\\*: dereferencing end\\(\\)");
}

TYPED_TEST(DebugHiveDeathTest, ArrowOnEnd) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        (void)a.cend().operator->();
    }, "operator->: dereferencing end\\(\\)");
}

TYPED_TEST(DebugHiveDeathTest, IncrementEnd) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        auto it = a.end();
        ++it;
    }, "operator\\+\\+: incrementing end\\(\\)");
}

TYPED_TEST(DebugHiveDeathTest, DecrementBegin) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        auto it = a.begin();
        it--;
    }, "operator--: decrementing begin\\(\\)");
}

TYPED_TEST(DebugHiveDeathTest, ReverseIteratorPastTheEnd) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>(3);
        (void)*a.rend();
    }, "operator--: decrementing begin\\(\\)");
}

TYPED_TEST(DebugHiveDeathTest, EraseEnd) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        a.erase(a.end());
    }, "erase\\(pos\\): end\\(\\) is not an element");
}

TYPED_TEST(DebugHiveDeathTest, EraseRangeBackwards) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        a.erase(std::next(a.begin(), 5), a.begin());
    }, "erase\\(first, last\\): first is after last");
}

// Invalidated iterators ------------------------------------------------------------------

TYPED_TEST(DebugHiveDeathTest, DereferenceErased) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        auto it = std::next(a.begin(), 10);
        a.erase(it);
        (void)*it;
    }, "operator\\*: invalidated iterator: its element was erased");
}

TYPED_TEST(DebugHiveDeathTest, ErasedSlotReusedIsStillStale) {
    // The classic hive trap: the erased slot is refilled, so the old iterator points at a live
    // element again, but not its own.
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        auto it = std::next(a.begin(), 10);
        const int* slot = &*it;
        a.erase(it);
        auto fresh = a.insert(-1);
        if (&*fresh != slot) std::abort();  // all three hives refill the slot just freed
        ++it;
    }, "operator\\+\\+: invalidated iterator: its element was erased");
}

TYPED_TEST(DebugHiveDeathTest, EraseTwice) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        auto it = a.begin();
        a.erase(it);
        a.erase(it);
    }, "erase\\(pos\\): invalidated iterator: its element was erased");
}

TYPED_TEST(DebugHiveDeathTest, EndTakenBeforeInsert) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        auto e = a.end();
        a.insert(1);
        for (auto it = a.begin(); it != e; ++it) {}
    }, "invalidated end\\(\\) iterator");
}

TYPED_TEST(DebugHiveDeathTest, EndTakenBeforeErasingTheLastElement) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        auto e = a.end();
        a.erase(std::prev(a.end()));
        (void)(a.begin() == e);
    }, "operator==: invalidated end\\(\\) iterator");
}

TYPED_TEST(DebugHiveDeathTest, IteratorAfterClear) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        auto it = a.begin();
        a.clear();
        a.insert(5);
        (void)*it;
    }, "operator\\*: invalidated iterator");
}

TYPED_TEST(DebugHiveDeathTest, IteratorAfterSort) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        auto it = a.begin();
        a.sort();
        (void)*it;
    }, "operator\\*: invalidated iterator");
}

TYPED_TEST(DebugHiveDeathTest, IteratorAfterEraseIf) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        auto it = a.begin();  // holds 0
        erase_if(a, [](int v) { return v == 0; });
        (void)*it;
    }, "operator\\*: invalidated iterator: its element was erased");
}

TYPED_TEST(DebugHiveDeathTest, IteratorAfterHiveDestroyed) {
    EXPECT_DEATH({
        quiet_abort();
        typename TypeParam::iterator it;
        {
            auto a = filled<TypeParam>();
            it = a.begin();
        }
        (void)*it;
    }, "operator\\*: the iterator's hive was destroyed or assigned to");
}

TYPED_TEST(DebugHiveDeathTest, IteratorAfterHiveMovedOver) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        auto b = filled<TypeParam>();
        auto it = a.begin();
        a = std::move(b);  // a's old elements are gone
        (void)*it;
    }, "operator\\*: the iterator's hive was destroyed or assigned to");
}

TYPED_TEST(DebugHiveDeathTest, SingularIterator) {
    EXPECT_DEATH({
        quiet_abort();
        typename TypeParam::iterator it;
        ++it;
    }, "operator\\+\\+: default-constructed \\(singular\\) iterator");
}

TYPED_TEST(DebugHiveDeathTest, SingularIteratorComparedWithReal) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        (void)(typename TypeParam::iterator() == a.begin());
    }, "operator==: default-constructed \\(singular\\) iterator");
}

// Changes from inside callbacks, and operation preconditions ---------------------------

TYPED_TEST(DebugHiveDeathTest, EraseInsideEraseIf) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        erase_if(a, [&](int v) { if (v == 50) a.insert(1); return false; });
    }, "insert: the hive was changed from inside for_each, erase_if, unique or sort on it");
}

TYPED_TEST(DebugHiveDeathTest, InsertInsideSortComparator) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        a.sort([&](int x, int y) { a.erase(a.begin()); return x < y; });
    }, "erase: the hive was changed from inside");
}

TYPED_TEST(DebugHiveDeathTest, SpliceIntoItself) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        a.splice(a);
    }, "splice\\(x\\): x is \\*this");
}

#if MMJ_HIVE_EXTENSIONS
TYPED_TEST(DebugHiveDeathTest, InsertInsideForEach) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        a.for_each([&](int& v) { if (v == 50) a.insert(1); });
    }, "insert: the hive was changed from inside");
}

TYPED_TEST(DebugHiveDeathTest, AdvancePastEnd) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        auto it = a.begin();
        advance(it, 101);
    }, "advance: advancing past end\\(\\)");
}

TYPED_TEST(DebugHiveDeathTest, PrevBeforeBegin) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        (void)prev(a.end(), 101);
    }, "advance: advancing before begin\\(\\)");
}

TYPED_TEST(DebugHiveDeathTest, DistanceAcrossHives) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        auto b = filled<TypeParam>();
        (void)distance(a.begin(), b.end());
    }, "distance: the iterators belong to different hives");
}

TYPED_TEST(DebugHiveDeathTest, BlockOfEnd) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        (void)a.block(a.end());
    }, "block\\(pos\\): end\\(\\) is not an element");
}

TYPED_TEST(DebugHiveDeathTest, BlockViewAfterErase) {
    EXPECT_DEATH({
        quiet_abort();
        auto a = filled<TypeParam>();
        auto b = *a.blocks().begin();
        a.erase(a.begin());
        for (int v : b) (void)v;
    }, "invalidated iterator: its element was erased");
}
#endif

// A stateful allocator whose instances never compare equal: splice must refuse them.
template <class T>
struct unequal_alloc {
    using value_type = T;
    using propagate_on_container_swap = std::false_type;
    using is_always_equal = std::false_type;
    int id = 0;
    unequal_alloc() = default;
    explicit unequal_alloc(int i) : id(i) {}
    template <class U>
    unequal_alloc(const unequal_alloc<U>& o) noexcept : id(o.id) {}
    T* allocate(std::size_t n) { return std::allocator<T>().allocate(n); }
    void deallocate(T* p, std::size_t n) noexcept { std::allocator<T>().deallocate(p, n); }
    template <class U>
    friend bool operator==(const unequal_alloc& a, const unequal_alloc<U>& b) noexcept { return a.id == b.id; }
};

TEST(DebugHiveAllocatorDeathTest, SpliceWithUnequalAllocators) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    using D = mc::hive_checked<mc::hive<int, unequal_alloc<int>>>;
    EXPECT_DEATH({
        quiet_abort();
        D a{unequal_alloc<int>(1)};
        D b{unequal_alloc<int>(2)};
        b.insert(1);
        a.splice(b);
    }, "splice\\(x\\): the allocators differ");
}

TEST(DebugHiveAllocatorDeathTest, SwapWithUnequalAllocators) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    using D = mc::hive_checked<mc::hive<int, unequal_alloc<int>, mc::hive_layout::skipfield>>;
    EXPECT_DEATH({
        quiet_abort();
        D a{unequal_alloc<int>(1)};
        D b{unequal_alloc<int>(2)};
        a.swap(b);
    }, "swap: the allocators differ and do not propagate");
}

TEST(DebugHiveAllocator, MoveWithUnequalAllocatorsRenewsIterators) {
    using D = mc::hive_checked<mc::hive<int, unequal_alloc<int>>>;
    D a{unequal_alloc<int>(1)};
    for (int i = 0; i < 10; ++i) a.insert(i);
    D b(std::move(a), unequal_alloc<int>(2));  // elements moved one by one: new iterators
    EXPECT_EQ(b.size(), 10u);
    int sum = 0;
    for (int v : b) sum += v;
    EXPECT_EQ(sum, 45);
}
