// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
#include "index_map/index_map.hpp"
#include <gtest/gtest.h>
#include <atomic>
#include <concepts>
#include <stdexcept>
#include <map>
#include <random>
#include <string>
#include <thread>
#include <functional>
using namespace mmj::containers;
// Short names for the two layouts with 32-bit keys.
template <class V> using dense_map  = mmj::containers::index_map<std::uint32_t, V, mmj::containers::index_map_layout::dense>;
template <class V> using packed_map = mmj::containers::index_map<std::uint32_t, V, mmj::containers::index_map_layout::packed>;
template <class M> concept CanClone = requires(const M& m) { m.clone(); };
template <class M> concept CanSubscript = requires(M& m) { m[0]; };
struct NoDefault { explicit NoDefault(int) {} };

// A value that counts live objects and can be told to throw from its Nth construction.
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

template <class M> bool valid(const M&) { return true; }
template <class T> bool valid(const detail::index_map_packed<std::uint32_t, T>& m) {
    if (!m.validate() || m.packed_keys().size() != m.packed_values().size()) return false;
    size_t n = 0; bool ok = true;
    m.for_each_unordered([&](uint32_t k, const T& v) { ok = ok && &m.at(k) == &v; ++n; });
    return ok && n == m.size();
}
template <class M>
bool same(const M& m, const std::map<uint32_t, int>& ref) {
    using T = typename M::mapped_type;
    std::vector<std::pair<uint32_t, int>> a, b(ref.begin(), ref.end());
    for (auto [k, v] : m) a.emplace_back(k, v.v);
    std::vector<std::pair<uint32_t, int>> c;
    m.for_each([&](uint32_t k, const T& v) { c.emplace_back(k, v.v); });
    return a == b && c == b && m.size() == ref.size() && m.empty() == ref.empty() && m.keys().validate() && valid(m);
}

template <template <class> class Map, class T>
void random_ops(uint64_t seed) {
    std::mt19937_64 rng(seed);
    size_t cap = std::uniform_int_distribution<size_t>(1, 20000)(rng);
    {
        Map<T> m(cap);
        std::map<uint32_t, int> ref;
        auto key = [&] { return uint32_t(std::uniform_int_distribution<size_t>(0, m.capacity() - 1)(rng)); };
        for (int step = 0; step < 4000; ++step) {
            int op = int(rng() % 100);
            uint32_t k = key(); int v = int(rng() % 1000);
            if (op < 25) { auto [it, ins] = m.try_emplace(k, v); bool rins = ref.try_emplace(k, v).second;
                           EXPECT_TRUE(ins == rins && it.key() == k && (*it).second.v == ref[k]); }
            else if (op < 35) { m.insert_or_assign(k, T(v)); ref[k] = v; }
            else if (op < 45) { m[k].v += v; ref[k] += v; }
            else if (op < 60) { EXPECT_TRUE(m.erase(k) == ref.erase(k)); }
            else if (op < 70) { auto it = m.find(k); EXPECT_TRUE((it != m.end()) == ref.count(k));
                                if (it != m.end()) { EXPECT_TRUE(it->first == k && it->second.v == ref[k]); it->second.v = v; ref[k] = v; } }
            else if (op < 75) { bool threw = false; try { EXPECT_TRUE(m.at(k).v == ref.at(k)); } catch (const std::out_of_range&) { threw = true; }
                                EXPECT_TRUE(threw == !ref.count(k)); }
            else if (op < 80) { auto it = m.lower_bound(k); auto rit = ref.lower_bound(k);
                                EXPECT_TRUE((it == m.end()) == (rit == ref.end())); if (rit != ref.end()) { EXPECT_TRUE(it.key() == rit->first); } }
            else if (op < 83) { int mod = 3 + int(rng() % 5);   // erase-while-iterating idiom
                                for (auto it = m.begin(); it != m.end(); ) it = (it->second.v % mod == 0) ? m.erase(it) : std::next(it);
                                std::erase_if(ref, [&](auto& p) { return p.second % mod == 0; }); }
            else if (op < 86) { int mod = 3 + int(rng() % 5);
                                size_t n = m.erase_if([&](uint32_t, T& x) { return x.v % mod == 1; });
                                EXPECT_TRUE(n == std::erase_if(ref, [&](auto& p) { return p.second % mod == 1; })); }
            else if (op < 88) { m.reserve(m.capacity() + 1 + rng() % 5000); }
            else if (op < 89) { m.shrink_to_fit(); if (m.capacity() == 0) { m.reserve(100); } }
            else if (op < 91) { Map<T> c = m.clone(); EXPECT_TRUE(same(c, ref)); m = std::move(c); }
            else if (op < 92) { Map<T> moved(std::move(m)); m = std::move(moved); }
            else if (op < 93) { auto out = m.extract(); EXPECT_TRUE(m.empty() && out.size() == ref.size());
                                size_t i = 0; for (auto& [rk, rv] : ref) { EXPECT_TRUE(out[i].first == rk && out[i].second.v == rv); ++i; }
                                for (auto& [ok, ov] : out) m.try_emplace(ok, ov); }
            else if (op < 94) { m.clear(); ref.clear(); }
            else { for (auto [kk, vv] : m) { vv.v += 1; ref[kk] += 1; } }   // structured binding writes through
            if (step % 97 == 0) { EXPECT_TRUE(same(m, ref)) << "step " << step; }
            EXPECT_EQ(T::live, int(ref.size())) << "step " << step;
        }
        EXPECT_TRUE(same(m, ref));
    }
    EXPECT_EQ(T::live, 0);
}

// Random operations against std::map, for each layout, with values whose move is noexcept or
// may throw. One test per seed.
class MapRandomOps : public ::testing::TestWithParam<uint64_t> {};
TEST_P(MapRandomOps, DenseNoexceptMove) { random_ops<dense_map, Tracked<true>>(GetParam()); }
TEST_P(MapRandomOps, DenseThrowingMove) { random_ops<dense_map, Tracked<false>>(GetParam() + 1000); }
TEST_P(MapRandomOps, PackedNoexceptMove) { random_ops<packed_map, Tracked<true>>(GetParam()); }
TEST_P(MapRandomOps, PackedThrowingMove) { random_ops<packed_map, Tracked<false>>(GetParam() + 1000); }
INSTANTIATE_TEST_SUITE_P(Seeds, MapRandomOps, ::testing::Range(uint64_t{1}, uint64_t{31}));

TEST(PackedMap, Specifics) {
    {
        using P = Tracked<false>;
        packed_map<P> m(5000); for (uint32_t k = 0; k < 5000; k += 2) m.try_emplace(k, int(k));
        int live = P::live;
        P::throwIn = 0; bool threw = false; try { m.try_emplace(1, 5); } catch (...) { threw = true; }
        EXPECT_TRUE(threw && !m.contains(1) && P::live == live && m.validate());
        P::throwIn = -1;
        auto it = m.find(4998);                     // iterator survives the value moving
        m.erase(10); m.erase(20); m.erase(0);
        EXPECT_TRUE(it->first == 4998 && it->second.v == 4998 && m.validate());
        m.reserve(100000); EXPECT_TRUE(it->second.v == 4998 && m.try_emplace(99999, 1).second && m.validate());
        m.shrink_to_fit(); EXPECT_TRUE(m.capacity() == 100000 && m.validate());
        m.erase(99999); m.shrink_to_fit(); EXPECT_TRUE(m.capacity() == 4999 && m.validate() && m.size() == 2497);
        long sum = 0; for (auto& v : m.packed_values()) sum += v.v;
        long ref = 0; m.for_each([&](uint32_t k, const P&) { ref += k; }); EXPECT_TRUE(sum == ref);
        packed_map<P> moved(std::move(m));
        EXPECT_TRUE(m.empty() && m.size() == 0 && m.capacity() == 0 && m.validate() && moved.validate());
        m.reserve(10); m.try_emplace(3, 3); EXPECT_TRUE(m.size() == 1 && m.validate());
        m = std::move(moved); EXPECT_TRUE(m.size() == 2497 && moved.empty() && moved.validate());
    }
    EXPECT_EQ(Tracked<false>::live, 0);
}

TEST(PackedMap, MoveOnlyValues) {
    {
        packed_map<std::unique_ptr<int>> m(100);
        for (uint32_t k = 0; k < 100; ++k) m.try_emplace(k, std::make_unique<int>(int(k)));
        for (uint32_t k = 0; k < 100; k += 3) m.erase(k);
        bool ok = true; m.for_each([&](uint32_t k, const std::unique_ptr<int>& p) { ok = ok && *p == int(k); });
        EXPECT_TRUE(ok && m.validate() && m.size() == 66);
        static_assert(!CanClone<decltype(m)>);
    }
}

TEST(DenseMap, StrongGuarantee) {
    using T = Tracked<false>;   // move may throw, so reallocation copies
    {   // strong guarantee: throwing constructor in try_emplace / operator[] / insert_or_assign
        dense_map<T> m(1000); for (uint32_t k = 0; k < 1000; k += 3) m.try_emplace(k, int(k));
        int live = T::live;
        T::throwIn = 0; bool threw = false; try { m.try_emplace(1, 5); } catch (...) { threw = true; }
        EXPECT_TRUE(threw && !m.contains(1) && T::live == live && m.keys().validate());
        T::throwIn = 0; threw = false; try { m[2]; } catch (...) { threw = true; }
        EXPECT_TRUE(threw && !m.contains(2) && T::live == live);
        // strong guarantee: reserve whose 5th copy throws
        T::throwIn = 4; threw = false; try { m.reserve(50000); } catch (...) { threw = true; }
        EXPECT_TRUE(threw && m.capacity() == 1000 && T::live == live && m.size() == 334);
        bool ok = true; m.for_each([&](uint32_t k, const T& v) { ok = ok && v.v == int(k); }); EXPECT_TRUE(ok);
        // clone that throws leaves the source intact
        T::throwIn = 10; threw = false; try { auto c = m.clone(); } catch (...) { threw = true; }
        EXPECT_TRUE(threw && T::live == live && m.size() == 334);
        T::throwIn = -1;
        // references are stable across inserts and erases of other keys
        T* p = &m.at(3); for (uint32_t k = 1; k < 1000; k += 3) m.try_emplace(k, 0); m.erase(6); EXPECT_TRUE(p == &m.at(3));
        // iterators survive reserve
        auto it = m.find(999); m.reserve(100000); EXPECT_TRUE(it.key() == 999 && it->second.v == 999);
        EXPECT_TRUE(m.try_emplace(99999, 1).second && m.capacity() == 100000);
    }
    EXPECT_EQ(T::live, 0);
}

TEST(DenseMap, MoveOnlyValues) {
    {
        dense_map<std::unique_ptr<std::string>> m(300);
        for (uint32_t k = 0; k < 300; k += 7) m.try_emplace(k, std::make_unique<std::string>(std::to_string(k)));
        m.reserve(1000); EXPECT_TRUE(*m.at(294) == "294");
        static_assert(!CanClone<decltype(m)>);
        auto out = m.extract(); EXPECT_TRUE(out.size() == 43 && *out[1].second == "7" && m.empty());
    }
}

TEST(DenseMap, NonDefaultConstructibleValues) {
    {   // operator[] is unavailable, try_emplace works
        dense_map<NoDefault> m(10); m.try_emplace(3, 1);
        static_assert(!CanSubscript<decltype(m)> && CanSubscript<dense_map<int>>);
        EXPECT_TRUE(m.contains(3));
    }
}

TEST(DenseMap, ParallelDisjointWrites) {
    {   // tasks on threads write disjoint values
        dense_map<long> m(200000);
        for (uint32_t k = 0; k < 200000; k += 3) m[k] = k;
        std::vector<std::thread> ts; std::vector<index_set::block_range_t> pieces;
        std::function<void(index_set::block_range_t, int)> split = [&](index_set::block_range_t r, int d) {
            if (d == 3 || !r.is_divisible()) { pieces.push_back(r); return; }
            struct S {}; index_set::block_range_t right(r, S{}); split(r, d + 1); split(right, d + 1); };
        split(m.keys().blocks(1), 0);
        for (auto& r : pieces) ts.emplace_back([&m, r] { m.for_each(r, [](uint32_t k, long& v) { v = 2 * long(k) + 1; }); });
        for (auto& t : ts) t.join();
        bool ok = true; size_t n = 0; std::as_const(m).for_each([&](uint32_t k, const long& v) { ok = ok && v == 2 * long(k) + 1; ++n; });
        EXPECT_TRUE(ok && n == 66667 && pieces.size() > 1);
    }
}

TEST(IndexMap, SixteenBitKeys) {
    {   // narrower keys: max_size() follows the key type, and keys come back as that type
        auto check16 = [&]<index_map_layout S>() {
            using M = index_map<std::uint16_t, int, S>;
            static_assert(std::same_as<typename M::key_type, std::uint16_t>);
            static_assert(M::max_size() == 65536);
            M m(65536);
            m.try_emplace(65535, 1); m.try_emplace(3, 2);
            std::uint16_t sum = 0; for (auto [k, v] : m) { static_assert(std::same_as<decltype(k), const std::uint16_t>); sum = std::uint16_t(sum + k); }
            EXPECT_TRUE(sum == std::uint16_t(65535 + 3) && m.begin().key() == 3 && m.at(65535) == 1);
            bool threw = false; try { m.reserve(65537); } catch (const std::length_error&) { threw = true; }
            EXPECT_TRUE(threw && m.capacity() == 65536);
            threw = false; try { M big(70000); } catch (const std::length_error&) { threw = true; }
            EXPECT_TRUE(threw);
            EXPECT_TRUE(m.erase_if([](std::uint16_t k, int&) { return k == 3; }) == 1 && m.size() == 1 && !m.empty());
            m.erase(65535); EXPECT_TRUE(m.empty());
        };
        check16.template operator()<index_map_layout::dense>();
        check16.template operator()<index_map_layout::packed>();
    }
}
