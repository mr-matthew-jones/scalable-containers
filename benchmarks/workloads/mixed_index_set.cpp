// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// mixed_index_set: YCSB-style operation mixes on a set of 32-bit indices, swept over sizes up
// to 100M+ members.
//
// The set starts with n members spread over a capacity of n / density (default density 0.5,
// capped at 2^32). Operations draw a uniformly random index in the capacity, so inserts and
// erases hit and miss as they would in a selection or a dirty set:
//
//   insert    insert(i)
//   erase     erase(i)
//   contains  contains(i)
//   scan      from lower_bound(i), visit the next 64 members in ascending order (YCSB "scan")
//
// Mixes (insert/erase/contains/scan, percent):
//   churn        50/50/0/0
//   read_mostly   5/5/90/0
//   scan_heavy   25/25/0/50
//   grow         80/20/0/0
//
// Implementations (--impl):
//   index_set       mmj::containers::index_set
//   vector_bool     std::vector<bool>; scan steps bit by bit
//   std_set         std::set<uint32_t>
//   unordered_set   std::unordered_set<uint32_t>; no ordered scan, so scan_heavy is skipped
//
// Memory: set_mb is the growth of the resident set while the set was filled (the peak RSS is
// reset first), so it covers allocator overhead for node-based sets.
//
// Usage: mixed_index_set --impl=index_set --n=100M [--density=0.5] [--ops=10M] [--seed=1]
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <set>
#include <string>
#include <unordered_set>
#include <vector>

#include <mmj/containers/index_set.hpp>
#include "workload_common.hpp"

namespace {

using u32 = std::uint32_t;

struct idx_set {
    static constexpr bool ordered = true;
    mmj::containers::index_set s;
    explicit idx_set(std::size_t cap) : s(cap) {}
    void insert(u32 i) { s.insert(i); }
    void erase(u32 i) { s.erase(i); }
    bool contains(u32 i) const { return s.contains(i); }
    template <class F> void scan(u32 i, int n, F&& f) const {
        for (auto it = s.lower_bound(i); n-- > 0 && it != s.end(); ++it) f(*it);
    }
};

struct vbool_set {
    static constexpr bool ordered = true;
    std::vector<bool> b;
    explicit vbool_set(std::size_t cap) : b(cap) {}
    void insert(u32 i) { b[i] = true; }
    void erase(u32 i) { b[i] = false; }
    bool contains(u32 i) const { return b[i]; }
    template <class F> void scan(u32 i, int n, F&& f) const {
        for (std::size_t k = i; n > 0 && k < b.size(); ++k)
            if (b[k]) { f(u32(k)); --n; }
    }
};

struct std_set {
    static constexpr bool ordered = true;
    std::set<u32> s;
    explicit std_set(std::size_t) {}
    void insert(u32 i) { s.insert(i); }
    void erase(u32 i) { s.erase(i); }
    bool contains(u32 i) const { return s.count(i) != 0; }
    template <class F> void scan(u32 i, int n, F&& f) const {
        for (auto it = s.lower_bound(i); n-- > 0 && it != s.end(); ++it) f(*it);
    }
};

struct unordered {
    static constexpr bool ordered = false;
    std::unordered_set<u32> s;
    explicit unordered(std::size_t) {}
    void insert(u32 i) { s.insert(i); }
    void erase(u32 i) { s.erase(i); }
    bool contains(u32 i) const { return s.count(i) != 0; }
    template <class F> void scan(u32, int, F&&) const {}
};

struct mix { const char* name; int insert, erase, contains, scan; };
constexpr mix kMixes[] = {
    {"churn", 50, 50, 0, 0},
    {"read_mostly", 5, 5, 90, 0},
    {"scan_heavy", 25, 25, 0, 50},
    {"grow", 80, 20, 0, 0},
};

template <class S>
void run(const wl::args& args, const std::string& name) {
    using namespace wl;
    const std::uint64_t n = args.count("n", 10'000'000);
    const double density = args.num("density", 0.5);
    const std::uint64_t ops = args.count("ops", 10'000'000);
    const std::uint64_t seed = args.count("seed", 1);
    const std::uint64_t cap = std::min<std::uint64_t>(std::uint64_t(double(n) / density), 0xFFFFFFFFull);
    // Metric names carry the density when it is not the default.
    std::string cname = name;
    if (density != 0.5) {   // e.g. index_set_d1pct for density 0.01 (no dots: names are dotted)
        char b[32];
        std::snprintf(b, sizeof b, "_d%gpct", density * 100);
        for (char* c = b; *c; ++c) if (*c == '.') *c = 'p';
        cname += b;
    }
    report rep("mixed_index_set", cname, n);
    rep.info("capacity", double(cap));
    rep.info("density", density);
    rep.info("ops_per_mix", double(ops));

    reset_peak_rss();
    const std::int64_t rss0 = rss_bytes();
    rng r(seed);
    timer t;
    S s(cap);
    // About n members, inserted in ascending order.
    const double p = double(n) / double(cap);
    std::uint64_t filled = 0;
    // Gaps between members are geometric, so each member is kept with probability p.
    const double lq = std::log1p(-std::min(p, 0.999999));
    for (std::uint64_t i = std::uint64_t(std::log(1 - r.uniform()) / lq); i < cap;
         i += 1 + std::uint64_t(std::log(1 - r.uniform()) / lq)) {
        s.insert(u32(i));
        ++filled;
    }
    rep.metric("fill_ns_per_member", t.seconds() * 1e9 / double(filled), "ns");
    rep.metric("set_mb", double(rss_bytes() - rss0) / 1048576.0, "MiB");
    rep.info("members", double(filled));

    std::uint64_t sink = 0;
    for (const mix& m : kMixes) {
        if (m.scan && !S::ordered) continue;
        const int ti = m.insert, te = ti + m.erase, tc = te + m.contains;
        t.reset();
        for (std::uint64_t i = 0; i < ops; ++i) {
            const int q = int(r.below(100));
            const u32 k = r.below(u32(cap));
            if (q < ti) s.insert(k);
            else if (q < te) s.erase(k);
            else if (q < tc) sink += s.contains(k);
            else s.scan(k, 64, [&](u32 v) { sink += v; });
        }
        rep.metric(std::string(m.name) + "_ns_per_op", t.seconds() * 1e9 / double(ops), "ns");
    }
    rep.info("checksum", double(sink));
    rep.metric("peak_rss_mb", double(peak_rss_bytes()) / 1048576.0, "MiB");
    rep.print();
}

}  // namespace

int main(int argc, char** argv) {
    wl::args args(argc, argv);
    const std::string impl = args.str("impl", "index_set");
    if (impl == "index_set") run<idx_set>(args, impl);
    else if (impl == "vector_bool") run<vbool_set>(args, impl);
    else if (impl == "std_set") run<std_set>(args, impl);
    else if (impl == "unordered_set") run<unordered>(args, impl);
    else { std::fprintf(stderr, "mixed_index_set: unknown implementation '%s'\n", impl.c_str()); return 1; }
}
