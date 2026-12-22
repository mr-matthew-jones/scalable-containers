// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// With MMJ_HIVE_EXTENSIONS=0 the hives offer the C++26 std::hive interface and nothing more:
// every extension is gone, and the standard operations still work, std::advance and friends
// included. Built with MMJ_HIVE_EXTENSIONS=0 (CMakeLists.txt); the main suite (tests/hive/README.md),
// built the same way, covers the standard interface in depth.
#ifndef MMJ_HIVE_EXTENSIONS
#define MMJ_HIVE_EXTENSIONS 0
#endif
#include "hive/hive.hpp"
#include "hive/hive_simple.hpp"

#include <gtest/gtest.h>

#include <iterator>
#include <numeric>
#include <type_traits>
#include <vector>

static_assert(MMJ_HIVE_EXTENSIONS == 0, "build this test with MMJ_HIVE_EXTENSIONS=0");

namespace mc = mmj::containers;

namespace probe {
// Each is true when an unqualified call finds a candidate. The using-declarations name dummies,
// so only argument-dependent lookup can find the hives' own functions, and std's are not found.
struct none {};
void advance(none, int);
void distance(none, none);
void next(none);
void prev(none);
void hive_visit_block(none);
// An allocator outside std, so that std is not an associated namespace of the iterators (it is
// when std::allocator is a template argument of the hive), and std::advance is not found.
template <class T>
struct alloc {
    using value_type = T;
    alloc() = default;
    template <class U>
    alloc(const alloc<U>&) noexcept {}
    T* allocate(std::size_t n) { return std::allocator<T>().allocate(n); }
    void deallocate(T* p, std::size_t n) noexcept { std::allocator<T>().deallocate(p, n); }
    template <class U>
    bool operator==(const alloc<U>&) const noexcept { return true; }
};
template <class It>
concept adl_advance = requires(It it) { advance(it, 1); };
template <class It>
concept adl_next = requires(It it) { next(it, 1); };
template <class It>
concept adl_prev = requires(It it) { prev(it, 1); };
template <class It>
concept adl_distance = requires(It it) { distance(it, it); };
template <class It>
concept adl_visit = requires(It it, void (*f)(int&)) { hive_visit_block(it, f); };
}  // namespace probe

// The global names a hive brings with it, looked up in mmj::containers. A requires-expression
// cannot test for a namespace member, so each is a type or variable that would clash if present.
namespace mmj::containers {
struct hive_block {};
struct hive_marker_spacing {};
struct hive_relocation_granularity {};
inline constexpr int is_hive_block_v = 0;
inline constexpr int for_each = 0;
inline constexpr int parallel_for_each = 0;
}  // namespace mmj::containers

template <template <class, class> class Hive>
constexpr void check_no_extensions() {
    using H = Hive<int, probe::alloc<int>>;
    using It = typename H::iterator;
    using CIt = typename H::const_iterator;
    static_assert(!requires(H& h) { h.blocks(); });
    static_assert(!requires(H& h) { h.blockwise_elements(); });
    static_assert(!requires(const H& h) { h.blockwise_elements(); });
    static_assert(!requires(const H& h) { h.blocks(); });
    static_assert(!requires(H& h, CIt it) { h.block(it); });
    static_assert(!requires(const H& h, CIt it) { h.block(it); });
    static_assert(!requires { H::marker_spacing(); });
    static_assert(!probe::adl_advance<It> && !probe::adl_advance<CIt>);
    static_assert(!probe::adl_next<It> && !probe::adl_prev<It>);
    static_assert(!probe::adl_distance<It> && !probe::adl_distance<CIt>);
    static_assert(!requires(H& h) { h.for_each([](int&) {}); });
    static_assert(!requires(const H& h) { h.for_each([](const int&) {}); });
    static_assert(!probe::adl_visit<It>);
    static_assert(std::bidirectional_iterator<It> && std::bidirectional_iterator<CIt>);
}

template <class H>
void run_standard_ops() {
    H h;
    for (int i = 0; i < 1000; ++i) h.insert(i);
    for (auto it = h.begin(); it != h.end();) it = (*it % 3 == 0) ? h.erase(it) : std::next(it);
    EXPECT_EQ(h.size(), 666u);
    EXPECT_EQ(std::distance(h.begin(), h.end()), 666);
    auto it = h.begin();
    std::advance(it, 10);
    EXPECT_EQ(std::ranges::distance(h.begin(), it), 10);
    EXPECT_EQ(std::prev(h.end(), 666), h.begin());
    EXPECT_EQ(h.get_iterator(&*it), it);
    EXPECT_EQ(std::accumulate(h.begin(), h.end(), 0L), 332667L);  // 0..999 less multiples of 3
    h.sort(std::greater<int>());
    EXPECT_EQ(*h.begin(), 998);
    EXPECT_EQ(erase_if(h, [](int x) { return x % 2 == 0; }), 333u);
    H other{1, 2, 3};
    h.splice(other);
    EXPECT_EQ(h.size(), 336u);
}

template <class T, class A>
using bitmap_hive = mc::hive<T, A>;
template <class T, class A>
using skipfield_hive = mc::hive<T, A, mc::hive_layout::skipfield>;

TEST(NoExtensions, InterfaceIsStandard) {
    check_no_extensions<bitmap_hive>();
    check_no_extensions<skipfield_hive>();
    check_no_extensions<mc::hive_simple>();
}
TEST(NoExtensions, Bitmap) { run_standard_ops<mc::hive<int>>(); }
TEST(NoExtensions, Skipfield) {
    run_standard_ops<mc::hive<int, std::allocator<int>, mc::hive_layout::skipfield>>();
}
TEST(NoExtensions, Reference) { run_standard_ops<mc::hive_simple<int>>(); }
TEST(NoExtensions, Pmr) { run_standard_ops<mc::pmr::hive<int, mc::hive_layout::bitmap>>(); }
