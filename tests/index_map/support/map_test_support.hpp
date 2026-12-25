// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Helpers shared by the index_map test files: short names for both layouts, a typed-test list
// that runs a test on each, a value type that counts live objects and can throw on demand, and a
// checker that compares a map with a std::map reference.
#pragma once

#include <mmj/containers/index_map.hpp>

#include <gtest/gtest.h>

#include <cstdint>
#include <map>
#include <stdexcept>
#include <utility>
#include <vector>

namespace map_test {

using mmj::containers::index_map;
using mmj::containers::index_map_layout;
using mmj::containers::index_set;

// Short names for the two layouts with 32-bit keys.
template <class V> using dense_map  = index_map<std::uint32_t, V, index_map_layout::dense>;
template <class V> using packed_map = index_map<std::uint32_t, V, index_map_layout::packed>;

// Layout tags, and the map of a layout with value type V: map_of<DenseLayout, int>.
template <template <class> class M>
struct Layout {
    template <class V> using map = M<V>;
};
using DenseLayout  = Layout<dense_map>;
using PackedLayout = Layout<packed_map>;
template <class L, class V> using map_of = typename L::template map<V>;

// LAYOUT_TEST(Suite, Name) { ... } defines one test body, templated on `TestLayout`, and runs it
// as two tests: SuiteDense.Name and SuitePacked.Name. (Plain TESTs rather than GoogleTest typed
// tests, so that the CTest names stay readable: CMake's test discovery mangles named typed tests.)
#define LAYOUT_TEST(Suite, Name)                                                         \
    template <class TestLayout> static void Suite##_##Name##_body();                     \
    TEST(Suite##Dense, Name) { Suite##_##Name##_body<::map_test::DenseLayout>(); }      \
    TEST(Suite##Packed, Name) { Suite##_##Name##_body<::map_test::PackedLayout>(); }    \
    template <class TestLayout> static void Suite##_##Name##_body()

// A value that counts live objects and can be told to throw from its Nth construction
// (throwIn = N counts down; -1 never throws). With NoexceptMove = false its move may throw, so
// containers that use std::move_if_noexcept copy it instead.
template <bool NoexceptMove>
struct Tracked {
    static inline int live = 0, throwIn = -1;
    static void maybe_throw() { if (throwIn >= 0 && throwIn-- == 0) throw std::runtime_error("boom"); }
    int v;
    Tracked(int x = 0) : v(x) { maybe_throw(); ++live; }
    Tracked(const Tracked& o) : v(o.v) { maybe_throw(); ++live; }
    Tracked(Tracked&& o) noexcept(NoexceptMove) : v(o.v) { if (!NoexceptMove) maybe_throw(); ++live; }
    Tracked& operator=(const Tracked& o) { v = o.v; return *this; }
    ~Tracked() { --live; }
};

// Resets Tracked's counters around a test and checks that nothing leaked.
template <class T>
struct LeakCheck {
    LeakCheck() { T::live = 0; T::throwIn = -1; }
    ~LeakCheck() { T::throwIn = -1; EXPECT_EQ(T::live, 0) << "live objects left behind"; }
};

struct NoDefault { explicit NoDefault(int) {} };

// Layout-specific invariants: none for dense beyond its keys; packed checks its packed arrays.
template <class M> bool valid(const M& m) { return m.keys().validate(); }
template <class T> bool valid(const mmj::containers::detail::index_map_packed<std::uint32_t, T>& m) {
    if (!m.validate() || !m.keys().validate() || m.packed_keys().size() != m.packed_values().size()) return false;
    std::size_t n = 0;
    bool ok = true;
    m.for_each_unordered([&](std::uint32_t k, const T& v) { ok = ok && &m.at(k) == &v; ++n; });
    return ok && n == m.size();
}

// Value of an int or a Tracked.
inline int value_of(int v) { return v; }
template <bool B> int value_of(const Tracked<B>& t) { return t.v; }

// The map holds exactly `ref`, by iteration and by for_each, and its invariants hold.
template <class M>
::testing::AssertionResult same(const M& m, const std::map<std::uint32_t, int>& ref) {
    using T = typename M::mapped_type;
    const std::vector<std::pair<std::uint32_t, int>> want(ref.begin(), ref.end());
    std::vector<std::pair<std::uint32_t, int>> viaIter, viaForEach;
    for (auto [k, v] : m) viaIter.emplace_back(k, value_of(v));
    m.for_each([&](std::uint32_t k, const T& v) { viaForEach.emplace_back(k, value_of(v)); });
    if (viaIter != want) return ::testing::AssertionFailure() << "iteration differs from the reference";
    if (viaForEach != want) return ::testing::AssertionFailure() << "for_each differs from the reference";
    if (m.size() != ref.size()) return ::testing::AssertionFailure() << "size " << m.size() << ", want " << ref.size();
    if (m.empty() != ref.empty()) return ::testing::AssertionFailure() << "empty() is wrong";
    if (!valid(m)) return ::testing::AssertionFailure() << "invariants broken";
    return ::testing::AssertionSuccess();
}

}  // namespace map_test
