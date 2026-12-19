// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// mixed_hive: YCSB-style operation mixes on a pool of objects, swept over sizes up to 100M+.
//
// Sits between the single-operation microbenchmarks and the realistic workloads: a population
// of n objects, a table of handles to them (as other data structures would hold), and a random
// stream of operations drawn in fixed ratios:
//
//   insert   add an object, keep its handle
//   erase    erase the object behind a random handle
//   read     read the object behind a random handle (a lookup through a reference)
//   scan     from a random handle, visit the next 64 objects in container order (YCSB "scan")
//
// Mixes (insert/erase/read/scan, percent):
//   churn        50/50/0/0     steady state, every slot recycled
//   grow         80/20/0/0     a growing population
//   read_mostly   5/5/90/0     mostly lookups through handles
//   scan_heavy   25/25/0/50    short ordered walks mixed with churn
// They run in this order on one population, after filling it to n; grow runs last.
//
// Containers and their handles:
//   hive_bitmap, hive_skipfield   T* (8 bytes); erase and scan go through get_iterator(), O(1)
//   hive_bitmap_iter, hive_skipfield_iter   the same hives with iterator handles
//   plf_hive                      plf::hive iterator (its get_iterator searches, so a pointer
//                                 handle would be linear)
//   list                          std::list iterator
//   vector                        index; erase moves the last element into the hole and fixes
//                                 the moved element's handle (no stable references)
//
// Usage: mixed_hive --container=hive_bitmap --n=100M [--ops=10M] [--seed=1]
#include <cstdint>
#include <cstdio>
#include <list>
#include <string>
#include <vector>

#include "pools.hpp"
#include "workload_common.hpp"

namespace {

struct elem {
    std::uint64_t key;
    std::uint32_t slot;   // where this object's handle is in the handle table
    std::uint32_t pad;
    double a, b;
};
static_assert(sizeof(elem) == 32);

namespace mc = mmj::containers;

template <mc::hive_layout L, const char* Name>
struct mmj_hive {
    static constexpr std::string_view name = Name;
    using handle = elem*;
    mc::hive<elem, wl::counting_allocator<elem>, L> h;
    handle insert(const elem& e) { return &*h.insert(e); }
    elem& get(handle p) { return *p; }
    template <class Fix> void erase(handle p, Fix&&) { h.erase(h.get_iterator(p)); }
    template <class F> void scan(handle p, int n, F&& f) {
        for (auto it = h.get_iterator(p); n-- > 0 && it != h.end(); ++it) f(*it);
    }
};

// The same hive with iterator handles, as plf_hive uses: separates the cost of get_iterator()
// from the cost of the hive's own operations.
template <mc::hive_layout L, const char* Name>
struct mmj_hive_iter {
    static constexpr std::string_view name = Name;
    using C = mc::hive<elem, wl::counting_allocator<elem>, L>;
    using handle = typename C::iterator;
    C h;
    handle insert(const elem& e) { return h.insert(e); }
    elem& get(handle it) { return *it; }
    template <class Fix> void erase(handle it, Fix&&) { h.erase(it); }
    template <class F> void scan(handle it, int n, F&& f) {
        for (; n-- > 0 && it != h.end(); ++it) f(*it);
    }
};
constexpr char kBitmapIter[] = "hive_bitmap_iter";
constexpr char kSkipfieldIter[] = "hive_skipfield_iter";

#ifdef WL_HAVE_PLF
struct plf_hive_c {
    static constexpr std::string_view name = "plf_hive";
    using C = plf::hive<elem, wl::counting_allocator<elem>>;
    using handle = C::iterator;
    C h;
    handle insert(const elem& e) { return h.insert(e); }
    elem& get(handle it) { return *it; }
    template <class Fix> void erase(handle it, Fix&&) { h.erase(it); }
    template <class F> void scan(handle it, int n, F&& f) {
        for (; n-- > 0 && it != h.end(); ++it) f(*it);
    }
};
#endif

struct list_c {
    static constexpr std::string_view name = "list";
    using C = std::list<elem, wl::counting_allocator<elem>>;
    using handle = C::iterator;
    C l;
    handle insert(const elem& e) { l.push_back(e); return std::prev(l.end()); }
    elem& get(handle it) { return *it; }
    template <class Fix> void erase(handle it, Fix&&) { l.erase(it); }
    template <class F> void scan(handle it, int n, F&& f) {
        for (; n-- > 0 && it != l.end(); ++it) f(*it);
    }
};

struct vector_c {
    static constexpr std::string_view name = "vector";
    using handle = std::uint32_t;
    std::vector<elem, wl::counting_allocator<elem>> v;
    handle insert(const elem& e) { v.push_back(e); return handle(v.size() - 1); }
    elem& get(handle i) { return v[i]; }
    // Moves the last element into the hole; fix(moved, new_index) updates its handle.
    template <class Fix> void erase(handle i, Fix&& fix) {
        if (i + 1 != v.size()) { v[i] = v.back(); fix(v[i], i); }
        v.pop_back();
    }
    template <class F> void scan(handle i, int n, F&& f) {
        for (std::size_t k = i, end = std::min<std::size_t>(v.size(), std::size_t(i) + n); k < end; ++k) f(v[k]);
    }
};

struct mix { const char* name; int insert, erase, read, scan; };
constexpr mix kMixes[] = {
    {"churn", 50, 50, 0, 0},
    {"read_mostly", 5, 5, 90, 0},
    {"scan_heavy", 25, 25, 0, 50},
    {"grow", 80, 20, 0, 0},
};

template <class C>
void run(const wl::args& args) {
    using namespace wl;
    const std::uint64_t n = args.count("n", 10'000'000);
    const std::uint64_t ops = args.count("ops", 10'000'000);
    const std::uint64_t seed = args.count("seed", 1);
    report rep("mixed_hive", std::string(C::name), n);
    rep.info("ops_per_mix", double(ops));

    auto c = std::make_unique<C>();
    std::vector<typename C::handle> handles;
    handles.reserve(n + ops);
    rng r(seed);
    std::uint64_t next_key = 0;

    auto do_insert = [&] {
        elem e{next_key++, std::uint32_t(handles.size()), 0, 1.0, 2.0};
        handles.push_back(c->insert(e));
    };
    auto do_erase = [&] {
        const std::uint32_t k = r.below(std::uint32_t(handles.size()));
        c->erase(handles[k], [&](elem& moved, typename C::handle nh) { handles[moved.slot] = nh; });
        // The handle may have been rewritten by fix (vector): re-read the last one afterwards.
        const std::uint32_t last = std::uint32_t(handles.size() - 1);
        if (k != last) {
            handles[k] = handles[last];
            c->get(handles[k]).slot = k;
        }
        handles.pop_back();
    };

    timer t;
    for (std::uint64_t i = 0; i < n; ++i) do_insert();
    rep.metric("fill_ns_per_elem", t.seconds() * 1e9 / double(n), "ns");

    double sink = 0;
    for (const mix& m : kMixes) {
        const int ti = m.insert, te = ti + m.erase, tr = te + m.read;
        t.reset();
        for (std::uint64_t i = 0; i < ops; ++i) {
            const int p = int(r.below(100));
            if (p < ti) do_insert();
            else if (p < te) do_erase();
            else if (p < tr) sink += c->get(handles[r.below(std::uint32_t(handles.size()))]).a;
            else c->scan(handles[r.below(std::uint32_t(handles.size()))], 64, [&](const elem& e) { sink += double(e.key); });
        }
        rep.metric(std::string(m.name) + "_ns_per_op", t.seconds() * 1e9 / double(ops), "ns");
    }
    // Every handle still reaches the object that names it.
    for (std::size_t k = 0; k < handles.size(); ++k) WL_CHECK(c->get(handles[k]).slot == k);
    rep.info("final_size", double(handles.size()));
    rep.info("checksum", sink);
    rep.metric("container_mb", double(g_alloc_now.load()) / 1048576.0, "MiB");
    rep.metric("handles_mb", double(handles.capacity() * sizeof(typename C::handle)) / 1048576.0, "MiB");
    rep.metric("bytes_per_elem", double(g_alloc_now.load() + std::int64_t(handles.size() * sizeof(typename C::handle))) / double(handles.size()), "B");
    rep.memory();
    rep.print();
}

}  // namespace

int main(int argc, char** argv) {
    wl::args args(argc, argv);
    const std::string c = args.str("container", "hive_bitmap");
    if (c == "hive_bitmap") run<mmj_hive<mc::hive_layout::bitmap, wl::kBitmap>>(args);
    else if (c == "hive_skipfield") run<mmj_hive<mc::hive_layout::skipfield, wl::kSkipfield>>(args);
    else if (c == "hive_bitmap_iter") run<mmj_hive_iter<mc::hive_layout::bitmap, kBitmapIter>>(args);
    else if (c == "hive_skipfield_iter") run<mmj_hive_iter<mc::hive_layout::skipfield, kSkipfieldIter>>(args);
#ifdef WL_HAVE_PLF
    else if (c == "plf_hive") run<plf_hive_c>(args);
#endif
    else if (c == "list") run<list_c>(args);
    else if (c == "vector") run<vector_c>(args);
    else { std::fprintf(stderr, "mixed_hive: unknown container '%s'\n", c.c_str()); return 1; }
}
