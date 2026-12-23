// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Modifiers: emplace, insert in all its forms, erase, swap ([hive.modifiers]) and clear
// ([sequence.reqmts]).
#include "support/hive_test.hpp"

#include <list>
#include <limits>
#include <map>
#include <random>
#include <ranges>
#include <sstream>

namespace {

using HiveEmplace = HiveTest;
using HiveInsert = HiveTest;
using HiveErase = HiveTest;
using HiveSwap = HiveTest;
using HiveClear = HiveTest;

}  // namespace

// ================================================================================================
// [hive.modifiers]: emplace, emplace_hint
// ================================================================================================

// "Inserts an object of type T constructed with std::forward<Args>(args)..."; "Returns: An
// iterator that points to the new element."
TEST_F(HiveEmplace, ReturnsIteratorToTheNewElement) {
    hive<Obj> h = holey_hive(40, 3);
    const auto n = h.size();
    auto it = h.emplace(777);
    EXPECT_EQ(it->id, 777);
    EXPECT_EQ(h.size(), n + 1);
    EXPECT_EQ(id_set(h).count(777), 1u);
}

// "Exactly one object of type T is constructed": no copies or moves of the new element, and no
// existing element is moved or assigned.
TEST_F(HiveEmplace, ConstructsExactlyOneObject) {
    hive<Obj> h = holey_hive(40, 3);
    constructions = 0;
    assignments = 0;
    h.emplace(1);
    EXPECT_EQ(constructions, 1);
    EXPECT_EQ(assignments, 0);
}

// "The hint parameter is ignored": emplace_hint with any hint behaves like emplace.
TEST_F(HiveEmplace, HintIsIgnored) {
    hive<Obj> h = holey_hive(40, 3);
    auto a = h.emplace_hint(h.begin(), 101);
    auto b = h.emplace_hint(h.end(), 102);
    EXPECT_EQ(a->id, 101);
    EXPECT_EQ(b->id, 102);
    EXPECT_EQ(h.size(), 28u);
    validate(h);
}

// "args can directly or indirectly refer to a value in *this."
TEST_F(HiveEmplace, ArgumentMayReferToAnElement) {
    hive<Obj> h(hive_limits(2, 2));
    h.emplace(5);
    h.emplace(6);                       // the only block is full: the next emplace allocates
    const Obj& first = *h.begin();
    auto it = h.emplace(first);
    EXPECT_EQ(it->id, 5);
    EXPECT_EQ(h.begin()->id, 5);
}

// Erased slots are reused ([hive.overview]/1: "insertion may re-use the memory locations of
// erased elements"): emplace after erase does not grow capacity.
TEST_F(HiveEmplace, ReusesErasedSlots) {
    hive<int> h(hive_limits(8, 8));
    for (int i = 0; i < 64; ++i) h.insert(i);
    const auto cap = h.capacity();
    for (int round = 0; round < 20; ++round) {
        for (auto it = h.begin(); it != h.end();) it = (*it % 3 == 0) ? h.erase(it) : std::next(it);
        while (h.size() < 64) h.insert(int(h.size()) * 3 + 1 + round);
        EXPECT_EQ(h.capacity(), cap);
    }
}

// ================================================================================================
// [hive.modifiers]: insert
// ================================================================================================

// insert(const T&) and insert(T&&) are emplace(x): they return the new element; the rvalue
// form moves.
TEST_F(HiveInsert, SingleValueCopiesOrMoves) {
    hive<Obj> h;
    Obj a(1);
    auto i1 = h.insert(a);
    EXPECT_EQ(i1->id, 1);
    EXPECT_EQ(a.pad.size(), 32u);                 // copied from
    Obj b(2);
    auto i2 = h.insert(std::move(b));
    EXPECT_EQ(i2->id, 2);
    EXPECT_EQ(i2->pad.size(), 32u);
    EXPECT_EQ(h.size(), 2u);
}

// insert(hint, x): "The hint parameter is ignored."
TEST_F(HiveInsert, HintFormsIgnoreTheHint) {
    hive<int> h{1, 2, 3};
    const int v = 4;
    auto a = h.insert(h.begin(), v);
    auto b = h.insert(h.cend(), 5);
    EXPECT_EQ(*a, 4);
    EXPECT_EQ(*b, 5);
    EXPECT_EQ(h.size(), 5u);
}

// insert(n, x): "Inserts n copies of x."
TEST_F(HiveInsert, CountInsertsNCopies) {
    hive<int> h{1};
    h.insert(10, 7);
    EXPECT_EQ(h.size(), 11u);
    EXPECT_EQ(std::ranges::count(h, 7), 10);
    h.insert(0, 9);
    EXPECT_EQ(h.size(), 11u);
}

// insert(first, last) is insert_range(subrange(first, last)): inserts a copy of each element,
// single-pass input iterators included.
TEST_F(HiveInsert, IteratorRangeInsertsEachElement) {
    hive<int> h{100};
    const std::vector<int> v{1, 2, 3, 4};
    h.insert(v.begin(), v.end());
    EXPECT_EQ(h.size(), 5u);
    std::istringstream in("7 8 9");
    h.insert(std::istream_iterator<int>(in), std::istream_iterator<int>());
    std::multiset<int> got(h.begin(), h.end());
    EXPECT_EQ(got, (std::multiset<int>{100, 1, 2, 3, 4, 7, 8, 9}));
}

// insert_range(rg): "Inserts copies of elements in rg. Each iterator in the range rg is
// dereferenced exactly once." Exactly one T constructed per element.
TEST_F(HiveInsert, InsertRangeDereferencesEachIteratorOnce) {
    hive<int> h;
    int derefs = 0;
    auto counted = std::views::iota(0, 25) | std::views::transform([&](int i) { ++derefs; return i; });
    h.insert_range(counted);
    EXPECT_EQ(derefs, 25);
    EXPECT_EQ(h.size(), 25u);
}

TEST_F(HiveInsert, InsertRangeConstructsOneObjectPerElement) {
    std::vector<Obj> src;
    for (int i = 0; i < 25; ++i) src.emplace_back(i);
    hive<Obj> h;
    constructions = 0;
    h.insert_range(src);
    EXPECT_EQ(constructions, 25);
    EXPECT_EQ(id_set(h), id_set(src));
}

// insert(initializer_list) inserts each element.
TEST_F(HiveInsert, InitializerListInsertsEachElement) {
    hive<int> h{1};
    h.insert({2, 3, 4});
    EXPECT_EQ(std::multiset<int>(h.begin(), h.end()), (std::multiset<int>{1, 2, 3, 4}));
}

// Inserting an empty range changes nothing.
TEST_F(HiveInsert, EmptyRangeChangesNothing) {
    hive<Obj> h = holey_hive(20, 3);
    const auto before = ids(h);
    std::vector<Obj> none;
    h.insert(none.begin(), none.end());
    h.insert_range(none);
    EXPECT_EQ(ids(h), before);
}

// Bulk inserts fill erased slots and fresh blocks alike, and every element arrives.
TEST_F(HiveInsert, BulkInsertIntoAHiveWithHoles) {
    hive<Obj> h = holey_hive(200, 2, hive_limits(4, 16));
    std::vector<Obj> src;
    for (int i = 0; i < 300; ++i) src.emplace_back(1000 + i);
    auto want = id_set(h);
    for (auto& o : src) want.insert(o.id);
    h.insert(src.begin(), src.end());
    validate(h, want);
}

// hive(n) needs only a default constructor: the elements are made in place.
TEST_F(HiveInsert, CountConstructorNeedsNoCopyOrMove) {
    struct Fixed {
        Fixed() = default;
        Fixed(const Fixed&) = delete;
        Fixed& operator=(const Fixed&) = delete;
        int v = 3;
    };
    const hive<Fixed> h(500);
    EXPECT_EQ(h.size(), 500u);
    EXPECT_TRUE(std::ranges::all_of(h, [](const Fixed& f) { return f.v == 3; }));
}

#ifdef HIVE_SCALABLE  // hive_simple inserts ranges one element at a time
// Not a standard guarantee: a bulk insert puts each element where inserting one at a time would.
// Two hives with blocks of one size get the same random history, one in bulk and one through
// emplace(), and must iterate in the same order throughout.
template <class T, class Make>
void bulk_matches_single(std::size_t block, unsigned seed, Make make) {
    const hive_limits lim(block, block);
    hive<T> bulk(lim), single(lim);
    std::mt19937 r(seed);
    int next = 0;
    for (int step = 0; step < 60; ++step) {
        const std::size_t n = r() % (r() % 4 ? block : 5 * block);
        std::vector<T> src;
        for (std::size_t i = 0; i < n; ++i) src.push_back(make(next++));
        switch (r() % 8) {
        case 0:  // blocks joined with their unused slots, which later inserts fill
            if (n != 0) {
                hive<T> a(lim), b(lim);
                a.insert_range(src);
                for (const T& x : src) b.emplace(x);
                bulk.splice(a);
                single.splice(b);
            }
            break;
        case 1:
            bulk.insert(n, make(next));
            for (std::size_t i = 0; i < n; ++i) single.emplace(make(next));
            ++next;
            break;
        case 2:
            bulk.clear();
            single.clear();
            break;
        default:
            bulk.insert(src.begin(), src.end());
            for (const T& x : src) single.emplace(x);
        }
        const unsigned one_in = 1 + r() % 6;
        const std::mt19937 same = r;
        for (hive<T>* h : {&bulk, &single}) {
            std::mt19937 e = same;
            for (auto it = h->begin(); it != h->end();) it = e() % one_in == 1 ? h->erase(it) : std::next(it);
        }
        r.discard(1);
        ASSERT_EQ(bulk.size(), single.size());
        ASSERT_TRUE(std::equal(bulk.begin(), bulk.end(), single.begin(), single.end()))
            << "block " << block << " seed " << seed << " step " << step;
        for (auto it = bulk.begin(); it != bulk.end(); ++it) ASSERT_TRUE(bulk.get_iterator(&*it) == it);
    }
}
template <std::size_t N>
struct Sized {  // default marker spacing: dead slots at every position within a bitmap word
    int id;
    char pad[N - sizeof(int)];
    explicit Sized(int i) : id(i), pad{} {}
    bool operator==(const Sized& o) const { return id == o.id; }
};
TEST_F(HiveInsert, BulkInsertPlacesElementsAsEmplaceWould) {
    for (unsigned seed = 0; seed < 4; ++seed) {
        for (std::size_t block : {5, 64, 200}) {  // int and Obj: tiny marker spacing, many dead slots
            bulk_matches_single<int>(block, seed, [](int i) { return i; });
            bulk_matches_single<Obj>(block, seed, [](int i) { return Obj(i); });
        }
        bulk_matches_single<long>(700, seed, [](int i) { return long(i); });
        bulk_matches_single<Sized<24>>(700, seed, [](int i) { return Sized<24>(i); });
        bulk_matches_single<Sized<100>>(300, seed, [](int i) { return Sized<100>(i); });
    }
}

// Not a standard guarantee: copying keeps the order of iteration, whatever the gaps in the source.
TEST_F(HiveInsert, CopyingKeepsIterationOrder) {
    std::mt19937 r(5);
    for (int n : {1, 63, 64, 65, 500, 9000}) {
        for (unsigned one_in : {0u, 2u, 7u, 40u}) {
            hive<int> a;
            for (int i = 0; i < n; ++i) a.insert(i);
            for (auto it = a.begin(); one_in != 0 && it != a.end();) {
                it = r() % one_in == 0 ? a.erase(it) : std::next(it);
            }
            const hive<int> b(a);
            hive<int> c{1, 2, 3};
            c = a;
            EXPECT_EQ(values(b), values(a));
            EXPECT_EQ(values(c), values(a));
        }
    }
}

// Not a standard guarantee: many small bulk inserts share growing blocks, as single inserts do,
// rather than each allocating a small one.
#ifdef HIVE_EXTENSIONS
TEST_F(HiveInsert, SmallBulkInsertsShareBlocks) {
    const std::vector<long> v(10, 1);
    hive<long> h;
    for (int i = 0; i < 1000; ++i) h.insert(v.begin(), v.end());
    EXPECT_EQ(h.size(), 10'000u);
    EXPECT_LT(h.blocks().size(), 20u);
}
#endif

// A count that cannot fit throws length_error before inserting anything, even when adding it to
// size() would wrap around.
TEST_F(HiveInsert, ImpossibleCountThrowsLengthError) {
    hive<int> h{1, 2, 3};
    EXPECT_THROW(h.insert(std::numeric_limits<std::size_t>::max(), 7), std::length_error);
    EXPECT_THROW(h.insert(h.max_size(), 7), std::length_error);
    EXPECT_EQ(h.size(), 3u);
}
#endif

// ================================================================================================
// [hive.modifiers]: erase
// ================================================================================================

// erase(position) removes that element and returns the iterator following it ([sequence.reqmts]).
TEST_F(HiveErase, SingleReturnsTheFollowingIterator) {
    hive<Obj> h = holey_hive(100, 3);
    for (int k = 0; k < 20 && !h.empty(); ++k) {
        auto it = std::next(h.begin(), long(h.size()) / 2);
        const int id = it->id;
        auto next = std::next(it);
        const bool last = next == h.end();
        const int next_id = last ? -1 : next->id;
        auto r = h.erase(it);
        EXPECT_TRUE(last ? r == h.end() : r->id == next_id);
        EXPECT_EQ(id_set(h).count(id), 0u);
    }
    validate(h);
}

// Erasing the last element returns end().
TEST_F(HiveErase, LastElementReturnsEnd) {
    hive<int> h{1, 2, 3};
    EXPECT_TRUE(h.erase(std::prev(h.end())) == h.end());
    EXPECT_EQ(h.size(), 2u);
}

// Erasing every element, front to back, leaves an empty hive.
TEST_F(HiveErase, EverythingFromTheFrontEmptiesTheHive) {
    hive<Obj> h = holey_hive(150, 4, hive_limits(3, 7));
    auto it = h.begin();
    while (it != h.end()) it = h.erase(it);
    EXPECT_TRUE(h.empty());
    EXPECT_TRUE(h.begin() == h.end());
}

// Erasing every element back to front works too.
TEST_F(HiveErase, EverythingFromTheBackEmptiesTheHive) {
    hive<Obj> h = holey_hive(150, 4, hive_limits(3, 7));
    while (!h.empty()) h.erase(std::prev(h.end()));
    EXPECT_TRUE(h.begin() == h.end());
}

// erase(first, last) removes exactly [first, last) and returns last.
TEST_F(HiveErase, RangeRemovesExactlyTheRangeAndReturnsLast) {
    for (int a : {0, 5, 30}) {
        for (int len : {0, 1, 7, 40}) {
            hive<Obj> h = holey_hive(120, 3, hive_limits(4, 8));
            std::vector<int> order = ids(h);
            auto first = std::next(h.begin(), a);
            auto last = std::next(first, len);
            const bool to_end = last == h.end();
            const int last_id = to_end ? -1 : last->id;
            auto r = h.erase(first, last);
            EXPECT_TRUE(to_end ? r == h.end() : r->id == last_id);
            order.erase(order.begin() + a, order.begin() + a + len);
            EXPECT_EQ(ids(h), order) << "a=" << a << " len=" << len;
            validate(h);
        }
    }
}

// erase(first, first) is a no-op that returns first.
TEST_F(HiveErase, EmptyRangeIsANoOp) {
    hive<int> h{1, 2, 3};
    auto it = std::next(h.begin());
    EXPECT_TRUE(h.erase(it, it) == it);
    EXPECT_EQ(h.size(), 3u);
}

// erase(begin(), end()) empties the hive.
TEST_F(HiveErase, WholeRangeEmptiesTheHive) {
    hive<Obj> h = holey_hive(200, 3);
    auto r = h.erase(h.begin(), h.end());   // erasing the last element invalidates the old end()
    EXPECT_TRUE(r == h.end());
    EXPECT_TRUE(h.empty());
}

// Erasing destroys the element (and nothing else).
TEST_F(HiveErase, DestroysOnlyTheErasedElements) {
    hive<Obj> h = holey_hive(50, 0);
    const long live = live_objects;
    h.erase(h.begin());
    h.erase(std::next(h.begin(), 3), std::next(h.begin(), 8));
    EXPECT_EQ(live_objects, live - 6);
}

// Erasing all elements of a block, then inserting, works: the block is reused or freed
// ([hive.overview]/2: "Active blocks which become empty ... are either deallocated or become
// reserved blocks").
TEST_F(HiveErase, EmptiedBlocksBecomeReservedOrAreFreed) {
    hive<int> h(hive_limits(4, 4));
    for (int i = 0; i < 40; ++i) h.insert(i);
    const auto cap = h.capacity();
    h.erase(std::next(h.begin(), 8), std::next(h.begin(), 20));   // three whole blocks
    EXPECT_LE(h.capacity(), cap);
    EXPECT_EQ(h.size(), 28u);
    for (int i = 0; i < 12; ++i) h.insert(100 + i);
    EXPECT_EQ(h.capacity(), cap);
}

// ================================================================================================
// [hive.modifiers]: swap
// ================================================================================================

// "Exchanges the contents, capacity(), and current-limits of *this with that of x." Elements
// stay where they are: pointers to them follow to the other hive.
TEST_F(HiveSwap, ExchangesContentsCapacityAndLimits) {
    hive<Obj> a = holey_hive(50, 3, hive_limits(3, 6));
    hive<Obj> b = holey_hive(80, 0, hive_limits(7, 9));
    const auto ia = ids(a), ib = ids(b);
    const auto ca = a.capacity(), cb = b.capacity();
    const Obj* pa = &*a.begin();
    a.swap(b);
    EXPECT_EQ(ids(a), ib);
    EXPECT_EQ(ids(b), ia);
    EXPECT_EQ(a.capacity(), cb);
    EXPECT_EQ(b.capacity(), ca);
    EXPECT_EQ(a.block_capacity_limits().min, 7u);
    EXPECT_EQ(b.block_capacity_limits().max, 6u);
    EXPECT_EQ(&*b.begin(), pa);
    EXPECT_TRUE(b.get_iterator(pa) == b.begin());
}

// The non-member swap does the same, and swap is noexcept with std::allocator.
TEST_F(HiveSwap, NonMemberSwapMatchesMember) {
    hive<int> a{1, 2}, b{3};
    static_assert(noexcept(a.swap(b)));
    using std::swap;
    swap(a, b);
    EXPECT_EQ(values(a), (std::vector<int>{3}));
    EXPECT_EQ(values(b), (std::vector<int>{1, 2}));
}

TEST_F(HiveSwap, WithAnEmptyHive) {
    hive<Obj> a = holey_hive(30, 0), b;
    a.swap(b);
    EXPECT_TRUE(a.empty());
    EXPECT_EQ(b.size(), 30u);
    a.emplace(1);
    EXPECT_EQ(a.size(), 1u);
}

// ================================================================================================
// [sequence.reqmts]: clear
// ================================================================================================

// clear(): "Destroys all elements"; "Ensures: empty() is true"; the begin/end range is empty.
TEST_F(HiveClear, DestroysEveryElementAndEmptiesTheRanges) {
    hive<Obj> h = holey_hive(300, 3);
    h.clear();
    EXPECT_EQ(live_objects, 0);
    EXPECT_TRUE(h.empty());
    EXPECT_EQ(h.size(), 0u);
    EXPECT_TRUE(h.begin() == h.end());
    EXPECT_TRUE(h.rbegin() == h.rend());
    EXPECT_EQ(std::distance(h.begin(), h.end()), 0);
    static_assert(noexcept(h.clear()));
}

// The limits are unchanged, and the blocks are kept as reserved ([hive.overview]/2), so capacity
// is unchanged here.
TEST_F(HiveClear, KeepsLimitsAndBlocks) {
    hive<int> h(hive_limits(4, 16));
    for (int i = 0; i < 200; ++i) h.insert(i);
    const auto cap = h.capacity();
    h.clear();
    EXPECT_EQ(h.capacity(), cap);
    EXPECT_EQ(h.block_capacity_limits().min, 4u);
    EXPECT_EQ(h.block_capacity_limits().max, 16u);
}

// After clear the hive is fully usable, and refilling reuses the kept blocks.
TEST_F(HiveClear, HiveIsReusableAfterwards) {
    hive<Obj> h = holey_hive(100, 0, hive_limits(4, 16));
    const auto cap = h.capacity();
    h.clear();
    for (int i = 0; i < 100; ++i) h.emplace(i);
    EXPECT_EQ(h.capacity(), cap);
    validate(h);
}

// Clearing an empty hive is harmless.
TEST_F(HiveClear, OnAnEmptyHiveIsHarmless) {
    hive<int> h;
    h.clear();
    h.clear();
    EXPECT_TRUE(h.empty());
}
