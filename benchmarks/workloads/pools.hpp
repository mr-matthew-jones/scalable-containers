// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// pools.hpp: the containers the workloads compare, behind one small interface.
//
//   T*     insert(const T&)        pointer to the new element
//   void   erase(T*)               only where pointers are stable (stable == true)
//   void   for_each(f)             every live element, f(T&)
//   size_t erase_if(pred)          like std::erase_if
//   size_t size()
//   void   parallel_for_each(f)    oneTBB, where WL_HAVE_TBB is defined
//
// Every container allocates through wl::counting_allocator, so the workloads report the bytes
// each one asks for. The pools:
//
//   hive_bitmap      mmj::containers::hive<T>
//   hive_skipfield   mmj::containers::hive<T, std::allocator<T>, hive_layout::skipfield>
//   hive_simple      mmj::containers::hive_simple<T>, the reference (get_iterator is linear)
//   plf_hive         plf::hive<T>, third-party, when WL_HAVE_PLF is defined (get_iterator is linear)
//   deque_freelist   std::deque of slots with an alive flag and an intrusive free list: the
//                    hand-written pool most code bases have. Stable pointers, O(1) erase.
//   vector           std::vector, erase by compaction (std::erase_if). Pointers are NOT stable,
//                    so only workloads that never keep pointers can use it. The lower bound.
#ifndef MMJ_WORKLOAD_POOLS_HPP
#define MMJ_WORKLOAD_POOLS_HPP

#include <algorithm>
#include <deque>
#include <string_view>
#include <type_traits>
#include <vector>

#include <mmj/containers/hive.hpp>
#include <mmj/containers/hive/simple.hpp>
#include "workload_common.hpp"

#ifdef WL_HAVE_TBB
#include <oneapi/tbb/blocked_range.h>
#include <oneapi/tbb/parallel_for.h>
#include <mmj/containers/hive/parallel.hpp>
#endif
#ifdef WL_HAVE_PLF
#include "plf_hive.h"
#endif

namespace wl {

namespace mc = mmj::containers;

namespace detail {
// The hives' erase_if is a free function found by argument-dependent lookup (std::erase_if
// for hive_simple and plf::hive as for mmj's hives); a member named erase_if would hide it.
template <class C, class P> std::size_t erase_if_adl(C& c, P& p) {
    using std::erase_if;   // plf::hive declares its erase_if in namespace std
    return erase_if(c, p);
}
}  // namespace detail

// ---- The hives: one wrapper for every hive-like container ---------------------------------

template <class H, bool HasBlocks, const char* Name>
struct hive_pool {
    using value_type = typename H::value_type;
    static constexpr bool stable = true;
    static constexpr std::string_view name = Name;
    H h;

    value_type* insert(const value_type& v) { return &*h.insert(v); }
    void erase(value_type* p) { h.erase(h.get_iterator(p)); }
    template <class F> void for_each(F&& f) {
        if constexpr (HasBlocks) h.for_each(f);
        else for (auto& x : h) f(x);
    }
    template <class P> std::size_t erase_if(P&& p) { return detail::erase_if_adl(h, p); }
    std::size_t size() const { return h.size(); }
#ifdef WL_HAVE_TBB
    static constexpr bool has_parallel = HasBlocks;
    template <class F> void parallel_for_each(F&& f) {
        if constexpr (HasBlocks) mc::parallel_for_each(h, f);
    }
#endif
};

inline constexpr char kBitmap[] = "hive_bitmap";
inline constexpr char kSkipfield[] = "hive_skipfield";
inline constexpr char kSimple[] = "hive_simple";
inline constexpr char kPlf[] = "plf_hive";

template <class T>
using bitmap_pool = hive_pool<mc::hive<T, counting_allocator<T>>, true, kBitmap>;
template <class T>
using skipfield_pool =
    hive_pool<mc::hive<T, counting_allocator<T>, mc::hive_layout::skipfield>, true, kSkipfield>;
template <class T>
using simple_pool = hive_pool<mc::hive_simple<T, counting_allocator<T>>, true, kSimple>;
#ifdef WL_HAVE_PLF
template <class T>
using plf_pool = hive_pool<plf::hive<T, counting_allocator<T>>, false, kPlf>;
#endif

// ---- deque with a free list ---------------------------------------------------------------

template <class T>
struct deque_freelist_pool {
    using value_type = T;
    static constexpr bool stable = true;
    static constexpr std::string_view name = "deque_freelist";
    static_assert(std::is_trivially_copyable_v<T>, "the free list reuses the element's bytes");

    struct slot {
        union { T value; slot* next_free; };
        bool alive;
        slot() : next_free(nullptr), alive(false) {}
    };
    std::deque<slot, counting_allocator<slot>> d;
    slot* free_ = nullptr;
    std::size_t size_ = 0;

    T* insert(const T& v) {
        slot* s;
        if (free_) { s = free_; free_ = s->next_free; }
        else s = &d.emplace_back();
        s->value = v;
        s->alive = true;
        ++size_;
        return &s->value;
    }
    void erase(T* p) {
        slot* s = reinterpret_cast<slot*>(p);   // value is the first member of the union
        s->alive = false;
        s->next_free = free_;
        free_ = s;
        --size_;
    }
    template <class F> void for_each(F&& f) {
        for (slot& s : d) if (s.alive) f(s.value);
    }
    template <class P> std::size_t erase_if(P&& pred) {
        std::size_t n = 0;
        for (slot& s : d)
            if (s.alive && pred(s.value)) { erase(&s.value); ++n; }
        return n;
    }
    std::size_t size() const { return size_; }
#ifdef WL_HAVE_TBB
    static constexpr bool has_parallel = true;
    template <class F> void parallel_for_each(F&& f) {
        tbb::parallel_for(tbb::blocked_range<std::size_t>(0, d.size(), 4096), [&](auto r) {
            for (std::size_t i = r.begin(); i != r.end(); ++i)
                if (d[i].alive) f(d[i].value);
        });
    }
#endif
};

// ---- vector (no stable pointers) ------------------------------------------------------------

template <class T>
struct vector_pool {
    using value_type = T;
    static constexpr bool stable = false;
    static constexpr std::string_view name = "vector";
    std::vector<T, counting_allocator<T>> v;

    T* insert(const T& x) { v.push_back(x); return &v.back(); }   // invalidated by the next insert
    template <class F> void for_each(F&& f) { for (T& x : v) f(x); }
    template <class P> std::size_t erase_if(P&& p) { return std::erase_if(v, p); }
    std::size_t size() const { return v.size(); }
#ifdef WL_HAVE_TBB
    static constexpr bool has_parallel = true;
    template <class F> void parallel_for_each(F&& f) {
        tbb::parallel_for(tbb::blocked_range<std::size_t>(0, v.size(), 4096), [&](auto r) {
            for (std::size_t i = r.begin(); i != r.end(); ++i) f(v[i]);
        });
    }
#endif
};

// ---- Choosing a pool by name ---------------------------------------------------------------

// Calls run.template operator()<Pool>() for the pool named `name`; returns false for an unknown
// name, or one that `Accept<Pool>` rejects (such as vector for workloads that keep pointers).
template <class T, bool NeedStable, class Run>
bool with_pool(std::string_view name, Run&& run) {
    auto go = [&]<class P>() {
        if constexpr (NeedStable && !P::stable) return false;
        else { run.template operator()<P>(); return true; }
    };
    if (name == "hive_bitmap") return go.template operator()<bitmap_pool<T>>();
    if (name == "hive_skipfield") return go.template operator()<skipfield_pool<T>>();
    if (name == "hive_simple") return go.template operator()<simple_pool<T>>();
#ifdef WL_HAVE_PLF
    if (name == "plf_hive") return go.template operator()<plf_pool<T>>();
#endif
    if (name == "deque_freelist") return go.template operator()<deque_freelist_pool<T>>();
    if (name == "vector") return go.template operator()<vector_pool<T>>();
    return false;
}

}  // namespace wl

#endif  // MMJ_WORKLOAD_POOLS_HPP
