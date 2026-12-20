// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
//
// counting.hpp — instruments for complexity tests (namespace mmj_complexity). Not part of the
// library.
//
// The complexity tests check how much work an operation does by counting it from outside, never
// by timing it, so they give the same answer on every machine and in every build type, sanitizers
// included. Three instruments:
//
//   counted       an element type that counts its constructions, assignments, destructions and
//                 comparisons (operator< and operator==).
//   counting_allocator<T>
//                 a standard allocator that counts allocate and deallocate calls and the bytes
//                 live. Stateful: allocators with different ids compare unequal, to reach the
//                 "unequal allocators" branches of move construction and move assignment.
//   probe_allocator<T>
//                 the same, but its pointer type is probe_ptr<T>, a fancy pointer that counts
//                 each time it is followed (operator->, operator*). The hives store their links
//                 between blocks with the allocator's pointer type (hive_link.hpp), so with this
//                 allocator the count of "hops" (dereferences of pointers to block headers) is
//                 the number of block links followed: a measure
//                 of how many blocks an operation touches, which the standard bounds in
//                 several clauses ("linear in the number of active blocks", "linear in the
//                 number of reserved blocks deallocated", ...).
//
// All counters live in one global op_counts, `ops`. measure(f) runs f and returns what it
// changed.
//
// A complexity clause is a statement about growth, so each test runs the operation at three
// sizes, n, 2n and 4n, and expect_growth() checks that the counts grow no faster than the clause
// allows: flat for constant, at most doubling per doubling for linear, about n log n for sort.
// It reports every count on failure; set MMJ_COMPLEXITY_VERBOSE=1 to print them all.
#ifndef MMJ_COMPLEXITY_COUNTING_HPP
#define MMJ_COMPLEXITY_COUNTING_HPP

#include <gtest/gtest.h>

#include <cmath>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iterator>
#include <memory>
#include <sstream>
#include <string>
#include <type_traits>
#include <vector>

namespace mmj_complexity {

// ---------------------------------------------------------------------------- counters
struct op_counts {
    long long default_ctor = 0, value_ctor = 0, copy_ctor = 0, move_ctor = 0;
    long long copy_assign = 0, move_assign = 0, dtor = 0;
    long long compare = 0;    // counted::operator< and operator==, and counting predicates
    long long allocs = 0, deallocs = 0;  // allocate and deallocate calls
    long long live_bytes = 0;            // allocated and not yet deallocated
    long long hops = 0;    // probe_ptr dereferences of links to blocks: block links followed
    long long derefs = 0;  // other probe_ptr dereferences (a block's slots, say)
    long long words = 0;   // index_set word accesses, where a test counts them
    long long news = 0, new_bytes = 0;  // global operator new calls and bytes, where a test
                                        // replaces operator new

    long long constructions() const { return default_ctor + value_ctor + copy_ctor + move_ctor; }
    long long assignments() const { return copy_assign + move_assign; }
    // Every operation on an element: what "linear in the number of elements" bounds.
    long long element_ops() const { return constructions() + assignments() + dtor; }

    friend op_counts operator-(op_counts a, const op_counts& b) {
        a.default_ctor -= b.default_ctor; a.value_ctor -= b.value_ctor;
        a.copy_ctor -= b.copy_ctor;       a.move_ctor -= b.move_ctor;
        a.copy_assign -= b.copy_assign;   a.move_assign -= b.move_assign;
        a.dtor -= b.dtor;                 a.compare -= b.compare;
        a.allocs -= b.allocs;             a.deallocs -= b.deallocs;
        a.live_bytes -= b.live_bytes;     a.hops -= b.hops;
        a.derefs -= b.derefs;             a.words -= b.words;
        a.news -= b.news;                 a.new_bytes -= b.new_bytes;
        return a;
    }
};

inline op_counts ops;

// What f() changed in the counters.
template <class F>
op_counts measure(F&& f) {
    const op_counts before = ops;
    std::forward<F>(f)();
    return ops - before;
}

// ---------------------------------------------------------------------------- counted
// An element that counts everything done to it. 8 bytes, like a pointer or a double, so the
// block layouts are the ones real code gets.
struct counted {
    std::int64_t v = 0;

    counted() noexcept { ++ops.default_ctor; }
    counted(std::int64_t x) noexcept : v(x) { ++ops.value_ctor; }  // NOLINT: implicit on purpose
    counted(const counted& o) noexcept : v(o.v) { ++ops.copy_ctor; }
    counted(counted&& o) noexcept : v(o.v) { ++ops.move_ctor; }
    counted& operator=(const counted& o) noexcept { v = o.v; ++ops.copy_assign; return *this; }
    counted& operator=(counted&& o) noexcept { v = o.v; ++ops.move_assign; return *this; }
    ~counted() { ++ops.dtor; }

    friend bool operator<(const counted& a, const counted& b) noexcept { ++ops.compare; return a.v < b.v; }
    friend bool operator==(const counted& a, const counted& b) noexcept { ++ops.compare; return a.v == b.v; }
};

// A predicate or comparator that counts its applications.
template <class F>
struct counting_pred {
    F f;
    template <class... A>
    bool operator()(A&&... a) const { ++ops.compare; return f(std::forward<A>(a)...); }
};
template <class F> counting_pred(F) -> counting_pred<F>;

// ---------------------------------------------------------------------------- probe_ptr
// A fancy pointer that holds an ordinary address and counts each time it is followed. A pointer
// to a block header (a type with prev and next links, as every hive's block header has) counts
// as a hop; any other (to a block's slots or skipfield, as hive_simple keeps) as a deref.
template <class T>
class probe_ptr {
    T* ptr_ = nullptr;

    static void count() noexcept {
        if constexpr (requires { &T::prev; &T::next; }) ++ops.hops;
        else ++ops.derefs;
    }

public:
    using element_type = T;
    using difference_type = std::ptrdiff_t;
    using value_type = std::remove_cv_t<T>;
    using pointer = T*;
    using reference = std::add_lvalue_reference_t<T>;
    using iterator_category = std::random_access_iterator_tag;
    template <class U> using rebind = probe_ptr<U>;

    probe_ptr() noexcept = default;
    probe_ptr(std::nullptr_t) noexcept {}
    explicit probe_ptr(T* p) noexcept : ptr_(p) {}
    template <class U>
        requires std::is_convertible_v<U*, T*>
    probe_ptr(const probe_ptr<U>& o) noexcept : ptr_(o.raw()) {}
    template <class U>
        requires(!std::is_convertible_v<U*, T*> && std::is_void_v<std::remove_cv_t<U>>)
    explicit probe_ptr(const probe_ptr<U>& o) noexcept : ptr_(static_cast<T*>(o.raw())) {}

    T* raw() const noexcept { return ptr_; }  // uncounted, for the pointer's own plumbing
    T* operator->() const noexcept { count(); return ptr_; }
    template <class U = T>
        requires(!std::is_void_v<U>)
    U& operator*() const noexcept { count(); return *ptr_; }
    template <class U = T>
        requires(!std::is_void_v<U>)
    U& operator[](std::ptrdiff_t i) const noexcept { count(); return ptr_[i]; }
    explicit operator bool() const noexcept { return ptr_ != nullptr; }

    template <class U = T>
        requires(!std::is_void_v<U>)
    static probe_ptr pointer_to(U& r) noexcept { return probe_ptr(std::addressof(r)); }

    probe_ptr& operator+=(std::ptrdiff_t n) noexcept { ptr_ += n; return *this; }
    probe_ptr& operator-=(std::ptrdiff_t n) noexcept { ptr_ -= n; return *this; }
    probe_ptr& operator++() noexcept { ++ptr_; return *this; }
    probe_ptr& operator--() noexcept { --ptr_; return *this; }
    probe_ptr operator++(int) noexcept { probe_ptr t = *this; ++ptr_; return t; }
    probe_ptr operator--(int) noexcept { probe_ptr t = *this; --ptr_; return t; }
    friend probe_ptr operator+(probe_ptr p, std::ptrdiff_t n) noexcept { return p += n; }
    friend probe_ptr operator+(std::ptrdiff_t n, probe_ptr p) noexcept { return p += n; }
    friend probe_ptr operator-(probe_ptr p, std::ptrdiff_t n) noexcept { return p -= n; }
    friend std::ptrdiff_t operator-(const probe_ptr& a, const probe_ptr& b) noexcept { return a.ptr_ - b.ptr_; }
    friend bool operator==(const probe_ptr& a, const probe_ptr& b) noexcept { return a.ptr_ == b.ptr_; }
    friend bool operator==(const probe_ptr& a, std::nullptr_t) noexcept { return a.ptr_ == nullptr; }
    friend std::strong_ordering operator<=>(const probe_ptr& a, const probe_ptr& b) noexcept {
        return std::compare_three_way()(a.ptr_, b.ptr_);
    }
};

// ---------------------------------------------------------------------------- allocators
// Counts allocate and deallocate calls. Pointer selects raw pointers (the production path) or
// probe_ptr (to count block hops). Allocators with different ids are unequal and do not
// propagate, as std::pmr allocators.
template <class T, bool Probe = false>
struct counting_allocator {
    using value_type = T;
    using pointer = std::conditional_t<Probe, probe_ptr<T>, T*>;
    using propagate_on_container_copy_assignment = std::false_type;
    using propagate_on_container_move_assignment = std::false_type;
    using propagate_on_container_swap = std::false_type;
    using is_always_equal = std::false_type;
    template <class U> struct rebind { using other = counting_allocator<U, Probe>; };

    int id = 0;

    counting_allocator() noexcept = default;
    explicit counting_allocator(int i) noexcept : id(i) {}
    template <class U>
    counting_allocator(const counting_allocator<U, Probe>& o) noexcept : id(o.id) {}

    pointer allocate(std::size_t n) {
        ++ops.allocs;
        ops.live_bytes += static_cast<long long>(n * sizeof(T));
        T* p = std::allocator<T>().allocate(n);
        if constexpr (Probe) return pointer(p); else return p;
    }
    void deallocate(pointer p, std::size_t n) noexcept {
        ++ops.deallocs;
        ops.live_bytes -= static_cast<long long>(n * sizeof(T));
        if constexpr (Probe) std::allocator<T>().deallocate(p.raw(), n);
        else std::allocator<T>().deallocate(p, n);
    }
    template <class U>
    friend bool operator==(const counting_allocator& a, const counting_allocator<U, Probe>& b) noexcept {
        return a.id == b.id;
    }
};
template <class T> using probe_allocator = counting_allocator<T, true>;

// ---------------------------------------------------------------------------- growth
enum class growth {
    constant,  // flat: the count at 4n is no more than at n (within slack)
    logarithmic,  // at most proportional to log2 n
    linear,    // at most proportional to n
    n_log_n,   // at most proportional to n log2 n
};

inline const char* name(growth g) {
    switch (g) {
        case growth::constant: return "constant";
        case growth::logarithmic: return "log n";
        case growth::linear: return "linear";
        case growth::n_log_n: return "n log n";
    }
    return "?";
}

inline double model(growth g, double n) {
    switch (g) {
        case growth::constant: return 1;
        case growth::logarithmic: return std::log2(n);
        case growth::linear: return n;
        case growth::n_log_n: return n * std::log2(n);
    }
    return 1;
}

// The sizes every growth check uses: n, 2n, 4n.
inline constexpr int kSteps = 3;

// Checks that count(n) grows no faster than g allows, over n = base, 2 base, 4 base:
//   count(n_i) <= count(base) * model(n_i) / model(base) * (1 + rel) + abs
// rel absorbs rounding (block counts are rounded up, a hive's last block is partly full) and abs
// a fixed few operations, so that a count of 0 at base does not demand exactly 0 above it.
// count is called once per size and should do its own setup.
template <class F>
void expect_growth(const std::string& what, growth g, std::size_t base, F&& count,
                   double rel = 0.25, double abs = 4) {
    std::vector<std::size_t> n;
    std::vector<long long> c;
    for (int i = 0; i < kSteps; ++i) {
        n.push_back(base << i);
        c.push_back(static_cast<long long>(count(n.back())));
    }
    std::ostringstream counts;
    for (int i = 0; i < kSteps; ++i) counts << (i ? ", " : "") << c[i] << " at n=" << n[i];
    bool ok = true;
    for (int i = 1; i < kSteps; ++i) {
        const double limit = double(c[0]) * model(g, double(n[i])) / model(g, double(n[0])) * (1 + rel) + abs;
        if (double(c[i]) > limit) ok = false;
    }
    EXPECT_TRUE(ok) << what << ": grows faster than " << name(g) << " (" << counts.str() << ")";
    if (std::getenv("MMJ_COMPLEXITY_VERBOSE")) std::printf("  %-60s %-8s %s\n", what.c_str(), name(g), counts.str().c_str());
}

// count(n) must stay within a fixed bound at every size.
template <class F>
void expect_at_most(const std::string& what, long long bound, std::size_t base, F&& count) {
    for (int i = 0; i < kSteps; ++i) {
        const std::size_t n = base << i;
        const long long c = static_cast<long long>(count(n));
        EXPECT_LE(c, bound) << what << " at n=" << n;
    }
}

}  // namespace mmj_complexity

#endif  // MMJ_COMPLEXITY_COUNTING_HPP
