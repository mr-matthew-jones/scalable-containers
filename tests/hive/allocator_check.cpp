// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Allocator checks: polymorphic allocators with all three hives, and the
// mmj::containers::pmr aliases.
#include <mmj/containers/hive/simple.hpp>
#include <mmj/containers/hive.hpp>
#include <gtest/gtest.h>
#include <memory_resource>
#include <string>

struct counting_resource : std::pmr::memory_resource {
    std::pmr::memory_resource* up = std::pmr::new_delete_resource();
    long live = 0, calls = 0;
    void* do_allocate(std::size_t n, std::size_t a) override { live += long(n); ++calls; return up->allocate(n, a); }
    void do_deallocate(void* p, std::size_t n, std::size_t a) override { live -= long(n); up->deallocate(p, n, a); }
    bool do_is_equal(const memory_resource& o) const noexcept override { return this == &o; }
};

template <template <class, class> class H> void run() {
    using A = std::pmr::polymorphic_allocator<std::pmr::string>;
    counting_resource r1, r2;
    {
        H<std::pmr::string, A> h{A(&r1)};
        for (int i = 0; i < 2000; ++i) h.emplace("a string long enough to allocate its own buffer #" + std::to_string(i));
        // Uses-allocator construction: each element's string must use the hive's resource.
        for (auto& s : h) EXPECT_EQ(s.get_allocator().resource(), &r1);
        for (auto it = h.begin(); it != h.end();) it = (it->back() & 1) ? h.erase(it) : std::next(it);
        // Copy with another resource (allocator-extended), and move between unequal resources.
        H<std::pmr::string, A> c(h, A(&r2));
        for (auto& s : c) EXPECT_EQ(s.get_allocator().resource(), &r2);
        H<std::pmr::string, A> m{A(&r2)};
        m = std::move(h);  // pmr does not propagate: elements are moved one by one into r2
        for (auto& s : m) EXPECT_EQ(s.get_allocator().resource(), &r2);
        EXPECT_EQ(m.size(), c.size());
        EXPECT_GT(r1.calls, 0);
        EXPECT_GT(r2.calls, 0);
        // get_iterator on a pmr hive
        EXPECT_TRUE(c.get_iterator(&*std::next(c.begin(), 7)) == std::next(c.begin(), 7));
    }
    EXPECT_EQ(r1.live, 0);  // everything returned to its resource
    EXPECT_EQ(r2.live, 0);
}
using PA = std::pmr::polymorphic_allocator<int>;
static_assert(std::is_same_v<mmj::containers::pmr::hive<int, mmj::containers::hive_layout::bitmap>, mmj::containers::detail::hive_bitmap<int, PA>>);
static_assert(std::is_same_v<mmj::containers::pmr::hive<int, mmj::containers::hive_layout::skipfield>, mmj::containers::detail::hive_skipfield<int, PA>>);
// The defaults and the parameter order: hive<T> and hive<T, Allocator> mean what std::hive<T>
// and std::hive<T, Allocator> do (bitmap layout), and the layout is the optional third argument.
namespace hive_order {
namespace mc = mmj::containers;
using SA = std::allocator<int>;
static_assert(std::is_same_v<mc::hive<int>, mc::detail::hive_bitmap<int, SA>>);
static_assert(std::is_same_v<mc::hive<int, PA>, mc::detail::hive_bitmap<int, PA>>);
static_assert(std::is_same_v<mc::hive<int, PA, mc::hive_layout::bitmap>, mc::detail::hive_bitmap<int, PA>>);
static_assert(std::is_same_v<mc::hive<int, PA, mc::hive_layout::skipfield>, mc::detail::hive_skipfield<int, PA>>);
static_assert(std::is_same_v<mc::pmr::hive<int>, mc::hive<int, PA>>);
template <class T, class A> using std_style_hive = mc::hive<T, A>;  // as std::hive<T, A>
}  // namespace hive_order
TEST(PmrAllocator, HiveAliasWithAllocator) { run<hive_order::std_style_hive>(); }
TEST(PmrAllocator, HiveSimple) { run<mmj::containers::hive_simple>(); }
TEST(PmrAllocator, HiveBitmap) { run<mmj::containers::detail::hive_bitmap>(); }
TEST(PmrAllocator, HiveSkipfield) { run<mmj::containers::detail::hive_skipfield>(); }

TEST(PmrAllocator, MonotonicBuffer) {
    // A monotonic buffer: allocation from a stack buffer, deallocation a no-op.
    char buf[1 << 16]; std::pmr::monotonic_buffer_resource mono(buf, sizeof buf);
    mmj::containers::detail::hive_bitmap<int, std::pmr::polymorphic_allocator<int>> h{std::pmr::polymorphic_allocator<int>(&mono)};
    for (int i = 0; i < 1000; ++i) h.insert(i);
    long sum = 0; for (int x : h) sum += x;
    EXPECT_EQ(sum, 499500);
}
