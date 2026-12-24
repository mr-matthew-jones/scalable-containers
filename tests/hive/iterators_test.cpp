// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Iteration and element access: the container and reversible-container requirements
// ([container.reqmts], [container.rev.reqmts]), the iterator guarantees of [hive.overview]/6
// (bidirectional, strongly ordered), iterator stability under insertion and erasure
// ([hive.overview]/1 and /3, [hive.modifiers]), and get_iterator ([hive.operations]).
#include "support/hive_test.hpp"

#include <map>

namespace {

using HiveIterators = HiveTest;
using HiveIteratorOrder = HiveTest;
using HiveIteratorArithmetic = HiveTest;
using HiveStability = HiveTest;
using HiveGetIterator = HiveTest;

}  // namespace

// ================================================================================================
// [container.reqmts], [container.rev.reqmts]: begin, end and the reverse range
// ================================================================================================

// An empty hive's ranges are empty: begin() == end(), rbegin() == rend(), cbegin() == cend().
TEST_F(HiveIterators, EmptyHiveHasEmptyRanges) {
    hive<int> h;
    EXPECT_TRUE(h.begin() == h.end());
    EXPECT_TRUE(h.cbegin() == h.cend());
    EXPECT_TRUE(h.rbegin() == h.rend());
    EXPECT_TRUE(h.crbegin() == h.crend());
}

// distance(begin(), end()) == size(), for hives with holes and over many blocks.
TEST_F(HiveIterators, DistanceFromBeginToEndIsSize) {
    for (int k : {0, 2, 3, 7}) {
        hive<Obj> h = holey_hive(500, k);
        EXPECT_EQ(std::distance(h.begin(), h.end()), (long)h.size()) << "erased every " << k;
    }
}

// Iteration visits each element exactly once, skipping erased ones ([hive.overview]/3).
TEST_F(HiveIterators, IterationVisitsEachLiveElementOnce) {
    hive<Obj> h = holey_hive(300, 3);
    std::multiset<int> want;
    for (int i = 0; i < 300; ++i) if (i % 3 != 0) want.insert(i);
    EXPECT_EQ(id_set(h), want);
    EXPECT_EQ(ids(h).size(), want.size());
}

// cbegin/cend give const_iterators to the same positions as begin/end.
TEST_F(HiveIterators, ConstIteratorsMatchMutableOnes) {
    hive<int> h{1, 2, 3, 4};
    const hive<int>& c = h;
    static_assert(std::is_same_v<decltype(h.cbegin()), hive<int>::const_iterator>);
    static_assert(std::is_same_v<decltype(c.begin()), hive<int>::const_iterator>);
    static_assert(std::is_same_v<decltype(h.crbegin()), hive<int>::const_reverse_iterator>);
    EXPECT_TRUE(h.cbegin() == h.begin() && h.cend() == h.end());
    EXPECT_TRUE(c.begin() == h.begin() && c.end() == h.end());
}

// [container.rev.reqmts]: rbegin() is reverse_iterator(end()); the reverse range visits the
// forward range backwards.
TEST_F(HiveIterators, ReverseRangeMirrorsForwardRange) {
    hive<Obj> h = holey_hive(200, 4);
    EXPECT_TRUE(h.rbegin() == hive<Obj>::reverse_iterator(h.end()));
    EXPECT_TRUE(h.rend() == hive<Obj>::reverse_iterator(h.begin()));
    std::vector<int> fwd = ids(h), bwd;
    for (auto it = h.rbegin(); it != h.rend(); ++it) bwd.push_back(it->id);
    std::reverse(bwd.begin(), bwd.end());
    EXPECT_EQ(bwd, fwd);
}

// Dereference gives a mutable reference through iterator, const through const_iterator.
TEST_F(HiveIterators, DereferenceGivesTheElement) {
    hive<int> h{10};
    static_assert(std::is_same_v<decltype(*h.begin()), int&>);
    static_assert(std::is_same_v<decltype(*h.cbegin()), const int&>);
    *h.begin() = 11;
    EXPECT_EQ(*h.cbegin(), 11);
    hive<Obj> o;
    o.emplace(5);
    EXPECT_EQ(o.begin()->id, 5);
}

// ================================================================================================
// [hive.overview]/6: iterators are bidirectional and model three_way_comparable<strong_ordering>
// ================================================================================================

// ++ then -- (and -- then ++) returns to the same position; the postfix forms return the old one.
TEST_F(HiveIteratorOrder, IncrementAndDecrementAreInverse) {
    hive<Obj> h = holey_hive(150, 3);
    for (auto it = h.begin(); it != h.end(); ++it) {
        auto n = std::next(it);
        EXPECT_TRUE(std::prev(n) == it);
        if (it != h.begin()) { EXPECT_TRUE(std::next(std::prev(it)) == it); }
        auto copy = it;
        EXPECT_TRUE(copy++ == it && copy == n);
        EXPECT_TRUE(copy-- == n && copy == it);
    }
    EXPECT_TRUE(std::prev(h.end()) == std::next(h.begin(), long(h.size()) - 1));
}

// Iterators compare in iteration order: a < b exactly when a comes before b, and <=> agrees with
// <, ==, > (strong ordering).
TEST_F(HiveIteratorOrder, OrderingFollowsIterationOrder) {
    hive<Obj> h = holey_hive(120, 5, hive_limits(3, 6));
    std::vector<hive<Obj>::iterator> its;
    for (auto it = h.begin(); it != h.end(); ++it) its.push_back(it);
    its.push_back(h.end());
    for (std::size_t i = 0; i < its.size(); i += 3)
        for (std::size_t j = 0; j < its.size(); j += 5) {
            EXPECT_EQ(its[i] < its[j], i < j);
            EXPECT_EQ(its[i] > its[j], i > j);
            EXPECT_EQ(its[i] <= its[j], i <= j);
            EXPECT_EQ(its[i] >= its[j], i >= j);
            EXPECT_EQ(its[i] == its[j], i == j);
            EXPECT_TRUE((its[i] <=> its[j]) == (i <=> j));
        }
}

// Mixed iterator / const_iterator comparisons agree with iterator ones.
TEST_F(HiveIteratorOrder, MixedConstComparisonsAgree) {
    hive<int> h{1, 2, 3};
    auto a = h.begin();
    hive<int>::const_iterator b = std::next(h.cbegin());
    EXPECT_TRUE(a < b && b > a && a != b && (a <=> b) < 0);
}

// Every pair of positions, end() included, compares as their places in iteration order, after
// every operation that relinks, reuses, renumbers or reallocates blocks. (validate() only checks
// neighbours; this checks all pairs, so a block ordered wrongly against a distant one shows.)
TEST_F(HiveIteratorOrder, AllPairsFollowIterationOrderAfterBlockChanges) {
    for (auto& [name, h] : ordering_scenarios()) {
        SCOPED_TRACE(name);
        std::vector<hive<int>::const_iterator> its;
        for (auto it = h.cbegin(); it != h.cend(); ++it) its.push_back(it);
        its.push_back(h.cend());
        for (std::size_t i = 0; i < its.size(); ++i)
            for (std::size_t j = 0; j < its.size(); ++j) {
                ASSERT_EQ(its[i] < its[j], i < j) << i << " vs " << j;
                ASSERT_TRUE((its[i] <=> its[j]) == (i <=> j)) << i << " vs " << j;
            }
    }
}

// begin() is the least position and end() the greatest; mutable and const iterators agree.
TEST_F(HiveIteratorOrder, BeginIsLeastAndEndIsGreatest) {
    for (auto& [name, h] : ordering_scenarios()) {
        SCOPED_TRACE(name);
        for (auto it = h.begin(); it != h.end(); ++it) {
            EXPECT_TRUE(h.begin() <= it && it < h.end());
            EXPECT_TRUE(h.cbegin() <= it && it < h.cend());
        }
    }
    hive<int> e;
    EXPECT_TRUE(e.begin() == e.end() && !(e.begin() < e.end()) && (e.begin() <=> e.end()) == 0);
}

// An empty hive's begin() and end(), and value-initialized iterators, compare equal with every
// operator. They may hold null pointers, so under UBSan this also checks that comparing them does
// no arithmetic on null.
TEST_F(HiveIteratorOrder, EmptyHiveIteratorsCompareEqual) {
    const auto expect_equal = [](auto a, auto b) {
        EXPECT_TRUE(a == b && !(a != b));
        EXPECT_TRUE(!(a < b) && !(a > b) && a <= b && a >= b);
        EXPECT_TRUE((a <=> b) == 0);
    };
    hive<int> h;
    expect_equal(h.begin(), h.end());
    expect_equal(h.cbegin(), h.cend());
    expect_equal(h.begin(), h.cend());
    expect_equal(hive<int>::iterator(), hive<int>::iterator());
    expect_equal(hive<int>::const_iterator(), hive<int>::const_iterator());
    h.insert(1);
    h.erase(h.begin());  // empty again, now with a reserved block
    expect_equal(h.begin(), h.end());
}

// Comparison is unaffected by inserting and erasing elsewhere: iterators held across changes
// keep their relative order, and order correctly against new elements.
TEST_F(HiveIteratorOrder, HeldIteratorsKeepTheirOrderAcrossChanges) {
    hive<int> h(hive_limits(4, 16));
    for (int i = 0; i < 200; ++i) h.insert(i);
    std::vector<hive<int>::iterator> held;
    for (auto it = h.begin(); it != h.end(); ++it) if (*it % 10 == 0) held.push_back(it);
    for (auto it = h.begin(); it != h.end();) it = (*it % 10 != 0 && *it % 3 == 0) ? h.erase(it) : std::next(it);
    for (int i = 0; i < 300; ++i) h.insert(1000 + i);
    for (std::size_t i = 1; i < held.size(); ++i) EXPECT_TRUE(held[i - 1] < held[i]);
    std::vector<hive<int>::iterator> its;
    for (auto it = h.begin(); it != h.end(); ++it) its.push_back(it);
    for (auto& x : held) {
        const auto pos = std::size_t(std::find(its.begin(), its.end(), x) - its.begin());
        ASSERT_LT(pos, its.size());
        for (std::size_t j = 0; j < its.size(); j += 7) ASSERT_EQ(x < its[j], pos < j);
    }
}

// ================================================================================================
// [hive.operations]/1: i + n means next(i, n), i - n means prev(i, n); advance, next, prev and
// distance agree with single steps
// ================================================================================================

TEST_F(HiveIteratorArithmetic, NextAndPrevMatchRepeatedSteps) {
    hive<Obj> h = holey_hive(400, 3, hive_limits(4, 32));
    const long n = long(h.size());
    for (long a = 0; a <= n; a += 17) {
        auto step = h.begin();
        for (long i = 0; i < a; ++i) ++step;
        using std::next; using std::prev;
        EXPECT_TRUE(next(h.begin(), a) == step);
        EXPECT_TRUE(prev(h.end(), n - a) == step);
    }
}

TEST_F(HiveIteratorArithmetic, AdvanceForwardAndBackwardMatchSteps) {
    hive<Obj> h = holey_hive(400, 4, hive_limits(4, 32));
    const long n = long(h.size());
    for (long a = 0; a < n; a += 23)
        for (long b = 0; b <= n; b += 29) {
            auto t = std::next(h.begin(), b);
            using std::advance;
            advance(t, a - b);
            EXPECT_TRUE(t == std::next(h.begin(), a)) << a << " from " << b;
        }
}

TEST_F(HiveIteratorArithmetic, DistanceMatchesSteps) {
    hive<Obj> h = holey_hive(400, 5, hive_limits(4, 32));
    const long n = long(h.size());
    for (long a = 0; a <= n; a += 19)
        for (long b = a; b <= n; b += 31) {
            using std::distance;
            EXPECT_EQ(distance(std::next(h.begin(), a), std::next(h.begin(), b)), b - a);
#ifdef HIVE_NEGATIVE_DISTANCE
            // Extension: distance(last, first) is negative rather than undefined.
            EXPECT_EQ(distance(std::next(h.begin(), b), std::next(h.begin(), a)), a - b);
#endif
        }
}

TEST_F(HiveIteratorArithmetic, AdvanceByZeroStaysPut) {
    hive<int> h{1, 2, 3};
    auto it = std::next(h.begin());
    std::advance(it, 0);
    EXPECT_EQ(*it, 2);
}

// ================================================================================================
// [hive.overview]/1, [hive.modifiers]: insertion and erasure never move other elements
// ================================================================================================

// Inserting invalidates only the past-the-end iterator: pointers and iterators to every
// existing element still refer to it.
TEST_F(HiveStability, InsertKeepsPointersAndIteratorsToOtherElements) {
    hive<Obj> h = holey_hive(100, 3);
    std::map<int, std::pair<const Obj*, hive<Obj>::iterator>> held;
    for (auto it = h.begin(); it != h.end(); ++it) held[it->id] = {&*it, it};
    for (int i = 0; i < 500; ++i) h.emplace(1000 + i);
    for (auto& [id, p] : held) {
        EXPECT_EQ(p.first->id, id);
        EXPECT_TRUE(&*p.second == p.first);
    }
}

// Erasing invalidates only the erased element's references, pointers and iterators.
TEST_F(HiveStability, EraseKeepsPointersAndIteratorsToOtherElements) {
    hive<Obj> h = holey_hive(300, 0);
    std::map<int, std::pair<const Obj*, hive<Obj>::iterator>> held;
    for (auto it = h.begin(); it != h.end(); ++it) held[it->id] = {&*it, it};
    for (auto it = h.begin(); it != h.end();) it = (it->id % 4 == 1) ? h.erase(it) : std::next(it);
    for (auto& [id, p] : held) {
        if (id % 4 == 1) continue;
        EXPECT_EQ(p.first->id, id);
        EXPECT_TRUE(&*p.second == p.first);
    }
    validate(h);
}

// Iteration order of the surviving elements is not changed by erasing others.
TEST_F(HiveStability, EraseKeepsRelativeOrderOfOthers) {
    hive<Obj> h = holey_hive(200, 0, hive_limits(3, 9));
    std::vector<int> before = ids(h);
    for (auto it = h.begin(); it != h.end();) it = (it->id % 3 == 0) ? h.erase(it) : std::next(it);
    std::erase_if(before, [](int id) { return id % 3 == 0; });
    EXPECT_EQ(ids(h), before);
}

// Inserting into a fresh hive appends: iteration order is insertion order. (Not promised by the
// standard in general, but by every implementation here for a hive that has never erased.)
TEST_F(HiveStability, FreshHiveIteratesInInsertionOrder) {
    hive<int> h(hive_limits(3, 7));
    for (int i = 0; i < 100; ++i) h.insert(i);
    std::vector<int> want(100);
    for (int i = 0; i < 100; ++i) want[std::size_t(i)] = i;
    EXPECT_EQ(values(h), want);
}

// ================================================================================================
// [hive.operations]: get_iterator(p) returns an iterator pointing to the same element as p
// ================================================================================================

TEST_F(HiveGetIterator, ReturnsIteratorToTheSameElement) {
    hive<Obj> h = holey_hive(500, 3);
    for (auto it = h.begin(); it != h.end(); ++it) {
        auto g = h.get_iterator(&*it);
        EXPECT_TRUE(g == it);
        EXPECT_EQ(&*g, &*it);
    }
}

// The const overload returns a const_iterator.
TEST_F(HiveGetIterator, ConstOverloadReturnsConstIterator) {
    hive<int> h{1, 2, 3};
    const hive<int>& c = h;
    const int* p = &*std::next(h.begin());
#ifndef HIVE_PLF   // plf's get_iterator overloads differ: not noexcept, other return types
    static_assert(std::is_same_v<decltype(h.get_iterator(p)), hive<int>::iterator>);
    static_assert(std::is_same_v<decltype(c.get_iterator(p)), hive<int>::const_iterator>);
    static_assert(noexcept(h.get_iterator(p)));
#endif
    EXPECT_TRUE(c.get_iterator(p) == std::next(h.cbegin()));
}

// The returned iterator is a full iterator: it steps, compares and erases like one from begin().
TEST_F(HiveGetIterator, ResultStepsComparesAndErasesLikeAnyIterator) {
    hive<Obj> h = holey_hive(200, 4, hive_limits(3, 8));
    for (auto it = h.begin(); it != h.end(); ++it) {
        auto g = h.get_iterator(&*it);
        EXPECT_TRUE(std::next(g) == std::next(it));
        if (it != h.begin()) { EXPECT_TRUE(std::prev(g) == std::prev(it) && std::prev(it) < g); }
    }
    auto victim = std::next(h.begin(), 20);
    auto after = std::next(victim);
    EXPECT_TRUE(h.erase(h.get_iterator(&*victim)) == after);
}

// Still correct after the element's block was reused and after blocks were spliced in.
TEST_F(HiveGetIterator, CorrectAfterReuseAndSplice) {
    hive<Obj> h = holey_hive(100, 2, hive_limits(4, 8));
    for (int i = 0; i < 60; ++i) h.emplace(500 + i);       // fills the erased slots
    hive<Obj> other = holey_hive(40, 3, hive_limits(4, 8));
    const Obj* moved = &*std::next(other.begin(), 7);
    h.splice(other);
    EXPECT_TRUE(h.get_iterator(moved) != h.end() && &*h.get_iterator(moved) == moved);
    for (auto it = h.begin(); it != h.end(); ++it) EXPECT_TRUE(h.get_iterator(&*it) == it);
}

#ifndef HIVE_SCALABLE
// hive_simple (and plf) search their blocks, so a pointer that is not to a live element of this
// hive is reported as end() rather than being undefined. (The standard makes this a
// precondition; hive<T, Layout> relies on it for constant time.)
TEST_F(HiveGetIterator, ForeignErasedAndMovedPointersGiveEnd) {
    hive<int> h{1, 2, 3}, other{4};
    int local = 0;
    EXPECT_TRUE(h.get_iterator(&local) == h.end());
    EXPECT_TRUE(h.get_iterator(&*other.begin()) == h.end());
    const int* gone = &*h.begin();
    h.erase(h.begin());
    EXPECT_TRUE(h.get_iterator(gone) == h.end());
    h.clear();
    EXPECT_TRUE(h.get_iterator(gone) == h.end());

    // pointer into a freed block (ASan flags any read of the dead header)
    hive<int> f(hive_limits(4, 4));
    for (int i = 0; i < 40; ++i) f.insert(i);
    const int* freed = &*std::next(f.begin(), 21);
    f.clear();
    f.trim_capacity();
    for (int i = 0; i < 40; ++i) f.insert(i);
    EXPECT_TRUE(f.get_iterator(freed) == f.end() || *f.get_iterator(freed) >= 0);

    // after splice, the source no longer claims the moved elements
    hive<int> a(hive_limits(4, 4)), b(hive_limits(4, 4));
    for (int i = 0; i < 20; ++i) b.insert(i);
    const int* moved = &*std::next(b.begin(), 9);
    a.splice(b);
    EXPECT_TRUE(b.get_iterator(moved) == b.end());
    EXPECT_TRUE(a.get_iterator(moved) != a.end() && *a.get_iterator(moved) == *moved);
}
#endif
