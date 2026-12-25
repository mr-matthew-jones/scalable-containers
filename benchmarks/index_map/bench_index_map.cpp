// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// index_map, both layouts, against std::unordered_map and a plain std::vector indexed by key
// (with a presence flag): insert, find (hit and miss), erase, ordered iteration and, for the
// packed layout, its contiguous for_each_unordered. Keys are a random half of [0, 4M), values
// are 8 bytes; times are ns per operation.
//
// Google Benchmark; build the CMake target index_map_bench (configure with
// -DMMJ_BUILD_BENCHMARKS=ON) and run it. Each benchmark is named by its metric,
//   index_map.<operation>.4M_keys_50pct.<container>
// (see ../gbench.hpp).
#include <mmj/containers/index_map.hpp>
#include "../gbench.hpp"
#include "../shared_fixture.hpp"

#include <algorithm>
#include <memory>
#include <cstdint>
#include <optional>
#include <random>
#include <string>
#include <typeinfo>
#include <unordered_map>
#include <vector>

using namespace mmj::containers;
using mmj_bench::keep;
using mmj_bench::per_op_each;
using mmj_bench::reg;
using mmj_bench::timed;

namespace {

constexpr std::uint32_t CAP = 1u << 22;  // 4M keys
using V = std::uint64_t;

// Each container behind the same small interface.
struct dense_map {
    index_map<std::uint32_t, V, index_map_layout::dense> m{CAP};
    void insert(std::uint32_t k, V v) { m.try_emplace(k, v); }
    const V* find(std::uint32_t k) const {
        auto it = m.find(k);
        return it == m.end() ? nullptr : &(*it).second;
    }
    void erase(std::uint32_t k) { m.erase(k); }
    template <class F> void ordered(F&& f) const {
        for (auto [k, v] : m) f(k, v);
    }
    template <class F> void any_order(F&& f) const { m.for_each(f); }
};
struct packed_map {
    index_map<std::uint32_t, V, index_map_layout::packed> m{CAP};
    void insert(std::uint32_t k, V v) { m.try_emplace(k, v); }
    const V* find(std::uint32_t k) const {
        auto it = m.find(k);
        return it == m.end() ? nullptr : &(*it).second;
    }
    void erase(std::uint32_t k) { m.erase(k); }
    template <class F> void ordered(F&& f) const {
        for (auto [k, v] : m) f(k, v);
    }
    template <class F> void any_order(F&& f) const { m.for_each_unordered(f); }
};
struct unordered {
    std::unordered_map<std::uint32_t, V> m;
    void insert(std::uint32_t k, V v) { m.try_emplace(k, v); }
    const V* find(std::uint32_t k) const {
        auto it = m.find(k);
        return it == m.end() ? nullptr : &it->second;
    }
    void erase(std::uint32_t k) { m.erase(k); }
    template <class F> void ordered(F&& f) const {  // sort the keys first, as a caller must
        std::vector<std::uint32_t> keys;
        keys.reserve(m.size());
        for (auto& kv : m) keys.push_back(kv.first);
        std::sort(keys.begin(), keys.end());
        for (auto k : keys) f(k, m.at(k));
    }
    template <class F> void any_order(F&& f) const {
        for (auto& [k, v] : m) f(k, v);
    }
};
struct vector_optional {  // the simplest alternative: a slot for every key
    std::vector<std::optional<V>> m = std::vector<std::optional<V>>(CAP);
    void insert(std::uint32_t k, V v) {
        if (!m[k]) m[k] = v;
    }
    const V* find(std::uint32_t k) const { return m[k] ? &*m[k] : nullptr; }
    void erase(std::uint32_t k) { m[k].reset(); }
    template <class F> void ordered(F&& f) const {
        for (std::uint32_t k = 0; k < CAP; ++k) {
            if (m[k]) f(k, *m[k]);
        }
    }
    template <class F> void any_order(F&& f) const { ordered(f); }
};

// A random half of the keys, in random order, and as many absent keys.
struct key_sets {
    std::vector<std::uint32_t> present, absent;
};
const key_sets& keys() {
    static const key_sets ks = [] {
        std::vector<std::uint32_t> all(CAP);
        for (std::uint32_t k = 0; k < CAP; ++k) all[k] = k;
        std::mt19937 rng(5);
        std::shuffle(all.begin(), all.end(), rng);
        key_sets r;
        r.present.assign(all.begin(), all.begin() + CAP / 2);
        r.absent.assign(all.begin() + CAP / 2, all.end());
        return r;
    }();
    return ks;
}
template <class M>
void fill(M& m) {
    for (auto k : keys().present) m.insert(k, V(k));
}

// One filled map of each kind, shared by the read-only benchmarks.
template <class M>
const M& filled() {
    return mmj_bench::shared<M>(typeid(M).name(), [] {
        M m;
        fill(m);
        return m;
    });
}

template <class M>
void bm_insert(benchmark::State& s) {
    for (auto _ : s) {
        auto m = std::make_unique<M>();  // built and freed outside the timed region
        timed(s, [&] { fill(*m); });
        m.reset();
    }
    per_op_each(s, double(keys().present.size()));
}
template <class M>
void bm_find(benchmark::State& s, bool hit) {
    const M* m = &filled<M>();
    const auto& q = hit ? keys().present : keys().absent;
    for (auto _ : s) {
        V sum = 0;
        for (auto k : q) {
            if (const V* v = m->find(k)) sum += *v;
        }
        keep(sum);
    }
    per_op_each(s, double(q.size()));
}
template <class M>
void bm_erase(benchmark::State& s) {
    for (auto _ : s) {
        auto m = std::make_unique<M>();
        fill(*m);
        timed(s, [&] {
            for (auto k : keys().present) m->erase(k);
        });
        m.reset();
    }
    per_op_each(s, double(keys().present.size()));
}
template <class M>
void bm_iterate(benchmark::State& s, bool ordered) {
    const M* m = &filled<M>();
    for (auto _ : s) {
        V sum = 0;
        auto f = [&](std::uint32_t k, V v) { sum += k ^ v; };
        if (ordered) {
            m->ordered(f);
        } else {
            m->any_order(f);
        }
        keep(sum);
    }
    per_op_each(s, double(keys().present.size()));
}

template <class M>
void register_all(const char* name) {
    const std::string tail = std::string(".4M_keys_50pct.") + name;
    // insert and erase time only the operations, so the clock is manual.
    reg("index_map.insert" + tail, bm_insert<M>, 5, mmj_bench::clock::manual);
    reg("index_map.erase" + tail, bm_erase<M>, 5, mmj_bench::clock::manual);
    reg("index_map.find_hit" + tail, [](benchmark::State& s) { bm_find<M>(s, true); });
    reg("index_map.find_miss" + tail, [](benchmark::State& s) { bm_find<M>(s, false); });
    reg("index_map.iterate_ordered" + tail, [](benchmark::State& s) { bm_iterate<M>(s, true); });
    reg("index_map.iterate_any_order" + tail,
        [](benchmark::State& s) { bm_iterate<M>(s, false); });
}

const bool registered = [] {
    register_all<dense_map>("dense");
    register_all<packed_map>("packed");
    register_all<unordered>("unordered_map");
    register_all<vector_optional>("vector_optional");
    return true;
}();

}  // namespace

BENCHMARK_MAIN();
