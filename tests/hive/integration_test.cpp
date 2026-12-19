// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Integration tests: whole workloads that combine many operations the way programs use a hive,
// and randomised runs checked step by step against a reference model (a std::multiset of ids
// plus a map of element addresses).
//
// The unit tests in the other files check one promise each; these check that the promises hold
// together over long sequences: pointer stability ([hive.overview]/1), get_iterator round trips
// ([hive.operations]), capacity reuse ([hive.overview]/2) and the leak-free fixture.
#include "support/hive_test.hpp"

#include <map>
#include <random>
#include <unordered_map>

namespace {

using HiveWorkload = HiveTest;
using HiveChurn = HiveTest;

// ------------------------------------------------------------------------------------------------
// Randomised operations against a multiset of ids and a map id -> address
// ------------------------------------------------------------------------------------------------
void random_test(hive_limits lim, unsigned seed, int steps) {
    std::mt19937 rng(seed);
    auto rnd = [&](int n) { return int(rng() % unsigned(n)); };

    hive<Obj> h(lim);
    std::multiset<int> ref;
    std::map<int, const Obj*> where;   // pointer stability: id -> address
    int next_id = 0;

    auto random_iter = [&](auto& c) {
        auto it = c.begin();
        using std::advance;
        advance(it, rnd(int(c.size())));
        return it;
    };
    auto relocate_all = [&] { where.clear(); for (auto& x : h) where[x.id] = &x; };

    for (int step = 0; step < steps; ++step) {
        int op = rnd(100);
        if (op < 45 || h.empty()) {                       // emplace
            int id = next_id++;
            auto it = h.emplace(id);
            EXPECT_EQ(it->id, id);
            ref.insert(id);
            where[id] = &*it;
        } else if (op < 80) {                             // erase one
            auto it = random_iter(h);
            int id = it->id;
            auto nx = std::next(it);
            int nx_id = nx == h.end() ? -1 : nx->id;
            auto r = h.erase(it);
            EXPECT_TRUE(r == h.end() ? nx_id == -1 : r->id == nx_id);
            ref.erase(ref.find(id));
            where.erase(id);
        } else if (op < 84) {                             // erase a range
            auto a = random_iter(h), b = random_iter(h);
            if (b < a) std::swap(a, b);
            for (auto i = a; i != b; ++i) { ref.erase(ref.find(i->id)); where.erase(i->id); }
            auto r = h.erase(a, b);
            EXPECT_TRUE(r == b || (b == h.end() && r == h.end()));
        } else if (op < 87) {                             // bulk insert
            int n = rnd(40);
            std::vector<Obj> src;
            for (int i = 0; i < n; ++i) src.emplace_back(next_id++);
            h.insert(src.begin(), src.end());
            for (auto& o : src) ref.insert(o.id);
            relocate_all();
        } else if (op < 89) {                             // splice in a holey donor
            hive<Obj> other(lim);
            int n = rnd(60);
            for (int i = 0; i < n; ++i) other.emplace(next_id++);
            for (auto it = other.begin(); it != other.end();) it = rnd(3) ? std::next(it) : other.erase(it);
            for (auto& x : other) { ref.insert(x.id); where[x.id] = &x; }
            auto cap = h.capacity() + other.capacity();
            h.splice(other);
            EXPECT_TRUE(other.empty());
            EXPECT_EQ(h.capacity() + other.capacity(), cap);
        } else if (op < 90) {
            h.reserve(h.size() + std::size_t(rnd(200)));
        } else if (op < 91) {
            h.trim_capacity();
        } else if (op < 92) {
            h.shrink_to_fit();
            relocate_all();
        } else if (op < 93) {                             // reshape and back
            auto hard = hive<Obj>::block_capacity_hard_limits();
#ifdef HIVE_PLF
            std::size_t mn = 3 + std::size_t(rnd(18)), mx = mn + std::size_t(rnd(50));
#else
            std::size_t mn = 1 + std::size_t(rnd(20)), mx = mn + std::size_t(rnd(50));
#endif
            EXPECT_LE(mx, hard.max);
            h.reshape({mn, mx});
            EXPECT_TRUE(h.block_capacity_limits().min == mn && h.block_capacity_limits().max == mx);
            h.reshape(lim);
            relocate_all();
        } else if (op < 94) {
            h.sort();
            auto v = ids(h);
            EXPECT_TRUE(std::is_sorted(v.begin(), v.end()));
            relocate_all();
        } else if (op < 95) {                             // copy and move round trip
            hive<Obj> copy(h);
            validate(copy, ref);
            hive<Obj> moved(std::move(copy));
            validate(moved, ref);
            EXPECT_TRUE(copy.empty());
        } else if (op < 96) {                             // iterator arithmetic
            if (h.size() > 1) {
                int a = rnd(int(h.size())), b = rnd(int(h.size()) + 1);
                auto ia = h.begin(); for (int i = 0; i < a; ++i) ++ia;
                auto ib = h.begin(); for (int i = 0; i < b; ++i) ++ib;
                using std::next; using std::prev; using std::distance;
                EXPECT_TRUE(next(h.begin(), a) == ia);
                EXPECT_TRUE(next(h.begin(), b) == ib);
                EXPECT_TRUE(prev(h.end(), long(h.size()) - a) == ia);
#ifdef HIVE_NEGATIVE_DISTANCE
                EXPECT_EQ(distance(ia, ib), b - a);
#else
                EXPECT_TRUE(a <= b ? distance(ia, ib) == b - a : distance(ib, ia) == a - b);
#endif
                auto t = ib; using std::advance; advance(t, a - b); EXPECT_TRUE(t == ia);
            }
        } else if (op < 97) {                             // erase_if
            int k = rnd(5);
            auto removed = erase_if(h, [&](const Obj& o) { return o.id % 5 == k; });
            std::size_t want = 0;
            for (auto it = ref.begin(); it != ref.end();)
                if (*it % 5 == k) { where.erase(*it); it = ref.erase(it); ++want; } else ++it;
            EXPECT_EQ(removed, want);
        } else if (op < 98) {
            if (rnd(4) == 0) { h.clear(); ref.clear(); where.clear(); }
        } else {                                          // throwing emplace: no effect
            auto before = ids(h);
            auto sz = h.size();
            throw_countdown = 1;
            bool threw = false;
            try { h.emplace(next_id); } catch (int) { threw = true; }
            throw_countdown = -1;
            EXPECT_TRUE(threw);
            EXPECT_TRUE(h.size() == sz && ids(h) == before);
        }

        for (auto& [id, p] : where) EXPECT_EQ(p->id, id);
        if (step % 16 == 0) validate(h, ref);
    }
    validate(h, ref);
}

// ------------------------------------------------------------------------------------------------
// Heavy churn on one slot size: every live element maps back through get_iterator, and erasing
// through a looked-up iterator returns the next element.
// ------------------------------------------------------------------------------------------------
template <class T, class Make>
void churn_get_iterator(Make make, unsigned seed) {
    std::mt19937 rng(seed);
    for (hive_limits lim : {hive_limits(1, 1), hive_limits(2, 7), hive_limits(5, 40), hive_limits(30, 300)}) {
        lim = clamp_to_hard<T>(lim);
        hive<T> h(lim);
        for (int step = 0; step < 6000; ++step) {
            if (h.empty() || rng() % 100 < 55) h.insert(make(step));
            else h.erase(std::next(h.begin(), long(rng() % h.size())));
            if (step % 500 == 0) {
                hive<T> other(lim);
                for (int i = 0; i < int(rng() % 50); ++i) other.insert(make(-i));
                h.splice(other);
            }
            if (step % 97 == 0)
                for (auto it = h.begin(); it != h.end(); ++it) {
                    auto g = h.get_iterator(&*it);
                    EXPECT_TRUE(g == it && std::next(g) == std::next(it));
                    if (it != h.begin()) { EXPECT_TRUE(std::prev(g) == std::prev(it) && std::prev(it) < g); }
                }
            if (step % 7 == 0 && !h.empty()) {
                auto it = std::next(h.begin(), long(rng() % h.size()));
                auto nx = std::next(it);
                bool at_end = nx == h.end();
                auto r = h.erase(h.get_iterator(&*it));
                EXPECT_TRUE(at_end ? r == h.end() : r == nx);
            }
        }
        std::size_t n = 0;
        for (auto it = h.begin(); it != h.end(); ++it, ++n) EXPECT_TRUE(h.get_iterator(&*it) == it);
        EXPECT_EQ(n, h.size());
    }
}

}  // namespace

// ================================================================================================
// Workloads
// ================================================================================================

// An entity store: other code holds plain pointers to entities as handles. Entities spawn and
// despawn in waves; despawning goes through get_iterator(handle). Every handle stays valid until
// its own entity is despawned, and the store never holds anything the handle table does not.
TEST_F(HiveWorkload, EntityStoreHandlesStayValid) {
    std::mt19937 rng(21);
    hive<Obj> store(hive_limits(8, 64));
    std::unordered_map<int, Obj*> handles;
    int next_id = 0;
    for (int wave = 0; wave < 60; ++wave) {
        const int spawn = 50 + int(rng() % 150);
        for (int i = 0; i < spawn; ++i) { auto it = store.emplace(next_id); handles[next_id++] = &*it; }
        std::vector<int> alive;
        for (auto& [id, p] : handles) alive.push_back(id);
        std::shuffle(alive.begin(), alive.end(), rng);
        const std::size_t despawn = alive.size() * (20 + rng() % 60) / 100;
        for (std::size_t i = 0; i < despawn; ++i) {
            Obj* p = handles[alive[i]];
            ASSERT_EQ(p->id, alive[i]);
            store.erase(store.get_iterator(p));
            handles.erase(alive[i]);
        }
        ASSERT_EQ(store.size(), handles.size());
        for (auto& [id, p] : handles) ASSERT_EQ(p->id, id);
        if (wave % 10 == 9) validate(store);
    }
    std::multiset<int> want;
    for (auto& [id, p] : handles) want.insert(id);
    validate(store, want);
}

// A particle system: each frame ages every particle, removes the dead with erase_if and emits new
// ones. Once the population is steady, erased slots are reused and capacity stops growing.
TEST_F(HiveWorkload, ParticleFramesReachSteadyCapacity) {
    struct Particle { int life; float x; };
    std::mt19937 rng(5);
    hive<Particle> ps(clamp_to_hard<Particle>(hive_limits(32, 256)));
    std::size_t cap_at_warmup = 0;
    for (int frame = 0; frame < 400; ++frame) {
        for (auto& p : ps) { --p.life; p.x += 1.0f; }
        erase_if(ps, [](const Particle& p) { return p.life <= 0; });
        for (int i = 0; i < 100; ++i) ps.insert(Particle{1 + int(rng() % 20), 0.0f});
        if (frame == 100) cap_at_warmup = ps.capacity();
        if (frame > 100) { ASSERT_LE(ps.capacity(), cap_at_warmup + 2 * 256) << "frame " << frame; }
        ASSERT_TRUE(std::ranges::all_of(ps, [](const Particle& p) { return p.life > 0; }));
    }
    EXPECT_LE(ps.size(), 2100u);   // at most 20 frames' worth of 100 alive
}

// Sharded build then merge: several worker hives are filled and thinned independently, copied for
// a snapshot, spliced into one, sorted and deduplicated. The result matches the same pipeline on
// std::vector, the snapshot is untouched, and every merged element was spliced, not copied.
TEST_F(HiveWorkload, ShardMergeSortUnique) {
    std::mt19937 rng(17);
    const hive_limits lim(4, 32);
    std::vector<hive<Obj>> shards;
    std::vector<int> ref;
    for (int s = 0; s < 6; ++s) {
        hive<Obj> h(lim);
        for (int i = 0; i < 300; ++i) h.emplace(int(rng() % 400));
        erase_if(h, [&](const Obj& o) { return o.id % (s + 2) == 0; });
        for (auto& x : h) ref.push_back(x.id);
        shards.push_back(std::move(h));
    }
    std::vector<hive<Obj>> snapshot(shards);
    std::vector<const Obj*> addrs;
    for (auto& sh : shards) for (auto& x : sh) addrs.push_back(&x);

    hive<Obj> merged(lim);
    for (auto& sh : shards) { merged.splice(sh); EXPECT_TRUE(sh.empty()); }
    std::vector<const Obj*> merged_addrs;
    for (auto& x : merged) merged_addrs.push_back(&x);
    std::sort(addrs.begin(), addrs.end());
    std::sort(merged_addrs.begin(), merged_addrs.end());
    EXPECT_EQ(merged_addrs, addrs);

    merged.sort();
    merged.unique();
    std::sort(ref.begin(), ref.end());
    ref.erase(std::unique(ref.begin(), ref.end()), ref.end());
    EXPECT_EQ(ids(merged), ref);
    for (auto& sh : snapshot) validate(sh);
}

// A long-lived pool through reserve / fill / drain / trim cycles: everything allocated through a
// stateful allocator is returned, and an empty trimmed pool holds no memory.
TEST_F(HiveWorkload, PoolCyclesReturnAllMemory) {
    live_bytes = 0;
    {
        using A = counting_alloc<Obj>;
        hive<Obj, A> pool(hive_limits(16, 128), A(1));
        for (int cycle = 0; cycle < 8; ++cycle) {
            pool.reserve(1000 + std::size_t(cycle) * 200);
            const auto cap = pool.capacity();
            for (int i = 0; i < 1000 + cycle * 200; ++i) pool.emplace(i);
            EXPECT_EQ(pool.capacity(), cap) << "reserved space is used first";
            for (auto it = pool.begin(); it != pool.end();) it = (it->id % 2 == 0) ? pool.erase(it) : std::next(it);
            for (auto it = pool.begin(); it != pool.end();) it = pool.erase(it);
            EXPECT_TRUE(pool.empty());
            pool.trim_capacity();
            EXPECT_EQ(pool.capacity(), 0u);
        }
    }
    EXPECT_EQ(live_bytes, 0);
}

// Ownership moves between containers of hives (vector growth, swap, move assignment) without
// moving any element: pointers taken at the start stay valid to the end.
TEST_F(HiveWorkload, HivesMoveBetweenOwnersWithoutMovingElements) {
    std::vector<hive<Obj>> owners;
    std::map<int, const Obj*> where;
    for (int k = 0; k < 20; ++k) {
        hive<Obj> h(hive_limits(4, 16));
        for (int i = 0; i < 30; ++i) { auto it = h.emplace(k * 100 + i); where[k * 100 + i] = &*it; }
        owners.push_back(std::move(h));   // vector reallocations move the hives
    }
    std::swap(owners[0], owners[19]);
    owners[5] = std::move(owners[6]);
    for (int i = 0; i < 30; ++i) where.erase(500 + i);   // owners[5]'s old elements are gone
    std::size_t live = 0;
    for (auto& h : owners) {
        live += h.size();
        for (auto& x : h) EXPECT_EQ(where.at(x.id), &x);
    }
    EXPECT_EQ(live, where.size());
}

// ================================================================================================
// Churn and randomised runs against the reference model
// ================================================================================================

TEST_F(HiveChurn, GetIteratorInt) { churn_get_iterator<int>([](int i) { return i; }, 1); }
TEST_F(HiveChurn, GetIteratorTwelve) { churn_get_iterator<Twelve>([](int i) { return Twelve{i, i, i}; }, 2); }
TEST_F(HiveChurn, GetIteratorObj) { churn_get_iterator<Obj>([](int i) { return Obj(i); }, 3); }

// Random operations against a multiset, six seeds each, at the block capacity limits that the
// parameter (0 to 5) picks from this list.
class HiveRandom : public HiveTest, public ::testing::WithParamInterface<int> {};
TEST_P(HiveRandom, AgainstMultiset) {
    static const hive_limits limits[] = {{1, 1}, {1, 2}, {2, 3}, {3, 8}, {8, 64}, {8, 8192}};
    const hive_limits lim = clamp_to_hard<Obj>(limits[GetParam()]);
    for (int rep = 0; rep < 6; ++rep) {
        const unsigned seed = unsigned(GetParam() * 6 + rep + 1);
        SCOPED_TRACE(::testing::Message() << "seed " << seed);
        random_test(lim, seed, 4000);
    }
}
INSTANTIATE_TEST_SUITE_P(Limits, HiveRandom, ::testing::Range(0, 6));
