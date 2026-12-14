// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Allocator checks: polymorphic allocators with all three hives, and the
// mmj::containers::pmr aliases. Run by make test.
#include "hive/hive_simple.hpp"
#include "hive/hive.hpp"
#include <cstdio>
#include <memory_resource>
#include <string>

struct counting_resource : std::pmr::memory_resource {
    std::pmr::memory_resource* up = std::pmr::new_delete_resource();
    long live = 0, calls = 0;
    void* do_allocate(std::size_t n, std::size_t a) override { live += long(n); ++calls; return up->allocate(n, a); }
    void do_deallocate(void* p, std::size_t n, std::size_t a) override { live -= long(n); up->deallocate(p, n, a); }
    bool do_is_equal(const memory_resource& o) const noexcept override { return this == &o; }
};

template <template <class, class> class H> bool run(const char* name) {
    using A = std::pmr::polymorphic_allocator<std::pmr::string>;
    counting_resource r1, r2;
    bool ok = true;
    {
        H<std::pmr::string, A> h{A(&r1)};
        for (int i = 0; i < 2000; ++i) h.emplace("a string long enough to allocate its own buffer #" + std::to_string(i));
        // Uses-allocator construction: each element's string must use the hive's resource.
        for (auto& s : h) ok &= s.get_allocator().resource() == &r1;
        for (auto it = h.begin(); it != h.end();) it = (it->back() & 1) ? h.erase(it) : std::next(it);
        // Copy with another resource (allocator-extended), and move between unequal resources.
        H<std::pmr::string, A> c(h, A(&r2));
        for (auto& s : c) ok &= s.get_allocator().resource() == &r2;
        H<std::pmr::string, A> m{A(&r2)};
        m = std::move(h);  // pmr does not propagate: elements are moved one by one into r2
        for (auto& s : m) ok &= s.get_allocator().resource() == &r2;
        ok &= m.size() == c.size() && r1.calls > 0 && r2.calls > 0;
        // get_iterator on a pmr hive
        ok &= c.get_iterator(&*std::next(c.begin(), 7)) == std::next(c.begin(), 7);
    }
    ok &= r1.live == 0 && r2.live == 0;  // everything returned to its resource
    std::printf("%-24s %s (resource 1: %ld calls, resource 2: %ld calls)\n", name, ok ? "ok" : "FAILED", r1.calls, r2.calls);
    return ok;
}
using PA = std::pmr::polymorphic_allocator<int>;
static_assert(std::is_same_v<mmj::containers::pmr::hive<int, mmj::containers::hive_layout::bitmap>, mmj::containers::detail::hive_bitmap<int, PA>>);
static_assert(std::is_same_v<mmj::containers::pmr::hive<int, mmj::containers::hive_layout::skipfield>, mmj::containers::detail::hive_skipfield<int, PA>>);
int main() {
    bool ok = run<mmj::containers::hive_simple>("hive_simple");
    ok &= run<mmj::containers::detail::hive_bitmap>("hive_bitmap");
    ok &= run<mmj::containers::detail::hive_skipfield>("hive_skipfield");
    // A monotonic buffer: allocation from a stack buffer, deallocation a no-op.
    char buf[1 << 16]; std::pmr::monotonic_buffer_resource mono(buf, sizeof buf);
    mmj::containers::detail::hive_bitmap<int, std::pmr::polymorphic_allocator<int>> h{std::pmr::polymorphic_allocator<int>(&mono)};
    for (int i = 0; i < 1000; ++i) h.insert(i);
    long sum = 0; for (int x : h) sum += x;
    std::printf("monotonic buffer: sum %ld %s\n", sum, sum == 499500 ? "ok" : "FAILED");
    return ok ? 0 : 1;
}
