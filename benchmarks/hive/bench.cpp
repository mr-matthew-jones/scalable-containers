// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Benchmarks: hive_simple.hpp against the two scalable hives (and plf::hive).
// Writes CSV rows to stdout: group,metric,element,variant,value,unit
// Build: g++ -std=c++20 -O2 bench.cpp -o bench && ./bench > results.csv
#include "hive/hive_simple.hpp"
#include "hive/hive.hpp"
#ifdef WITH_PLF  // build with -DWITH_PLF and plf_hive.h on the include path
#include "plf_hive.h"
#endif
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <utility>
#include <vector>

using clk = std::chrono::steady_clock;
static double since(clk::time_point t) { return std::chrono::duration<double, std::nano>(clk::now() - t).count(); }
static long sink = 0;
template <std::size_t N> struct B { long v; char pad[N - sizeof(long)]; };
template <> struct B<8> { long v; };

#ifdef WITH_PLF
constexpr int NV = 4;
const char* VN[NV] = {"hive_simple", "hive_skipfield", "hive_bitmap", "plf::hive"};
#else
constexpr int NV = 3;
const char* VN[NV] = {"hive_simple", "hive_skipfield", "hive_bitmap"};
#endif
static void row(const char* grp, const std::string& metric, const char* el, int v, double x, const char* unit) {
  std::printf("\"%s\",\"%s\",%s,\"%s\",%.3f,\"%s\"\n", grp, metric.c_str(), el, VN[v], x, unit);
  std::fflush(stdout);
}
// Run f.template operator()<H>() for each implementation, `reps` times interleaved; keep the best.
template <class T, class F> void best_of(int reps, F f, double* best) {
  std::fill(best, best + NV, 1e18);
  for (int t = 0; t < reps; ++t) {
    best[0] = std::min(best[0], f.template operator()<mmj::containers::hive_simple<T>>());
    best[1] = std::min(best[1], f.template operator()<mmj::containers::detail::hive_skipfield<T>>());
    best[2] = std::min(best[2], f.template operator()<mmj::containers::detail::hive_bitmap<T>>());
#ifdef WITH_PLF
    best[3] = std::min(best[3], f.template operator()<plf::hive<T>>());
#endif
  }
}

// ---------------------------------------------------------------- per-operation
enum { INS, IT0, IT10, IT25, IT50, ITC50, ERASE, REFILL, DEREF, NEXT, COPY, SPLICE, NOPS };
const char* ON[NOPS] = {"insert", "iterate: dense", "iterate: 10% erased (scattered)", "iterate: 25% erased (scattered)",
  "iterate: 50% erased (scattered)", "iterate: 50% erased (clustered runs of 32)", "erase 50% (random)", "insert into erased slots",
  "dereference stored iterator (random)", "next(begin, k) (random k)", "copy construct", "splice 25% of N"};
const char* OU[NOPS] = {"ns/element","ns/element","ns/element","ns/element","ns/element","ns/element","ns/element","ns/element","ns/op","ns/op","ns/element","us"};

template <class H> double iter_best(H& h) {
  double best = 1e18;
  for (int t = 0; t < 3; ++t) { auto t0 = clk::now(); for (auto& x : h) sink += x.v; best = std::min(best, since(t0) / double(h.size())); }
  return best;
}
template <class H> H make_erased(std::size_t n, int pct, bool clustered) {
  using T = typename H::value_type;
  H h; for (std::size_t i = 0; i < n; ++i) h.insert(T{long(i)});
  std::mt19937 rng(7); std::size_t i = 0;
  for (auto it = h.begin(); it != h.end(); ++i) {
    bool kill = clustered ? (((i / 32) * 2654435761u) % 100) < std::size_t(pct) : int(rng() % 100) < pct;
    it = kill ? h.erase(it) : std::next(it);
  }
  return h;
}
template <class H> void trial(std::size_t n, double* r) {
  using T = typename H::value_type;
  std::mt19937 rng(42);
  H h;
  { auto t0 = clk::now(); for (std::size_t i = 0; i < n; ++i) h.insert(T{long(i)}); r[INS] = since(t0) / double(n); }
  r[IT0] = iter_best(h);
  { std::vector<typename H::iterator> its; for (auto it = h.begin(); it != h.end(); ++it) its.push_back(it);
    std::shuffle(its.begin(), its.end(), rng); its.resize(std::min<std::size_t>(n, 300000));
    auto t0 = clk::now(); for (auto it : its) sink += it->v; r[DEREF] = since(t0) / double(its.size()); }
  { std::vector<long> ks(2000); for (auto& k : ks) k = long(rng() % n);
    auto t0 = clk::now(); for (long k : ks) { using std::next; sink += next(h.begin(), k)->v; } r[NEXT] = since(t0) / double(ks.size()); }
  { auto t0 = clk::now(); H c(h); sink += long(c.size()); r[COPY] = since(t0) / double(n); }
  std::size_t er = 0;
  { auto t0 = clk::now(); for (auto it = h.begin(); it != h.end();) if (rng() & 1) { it = h.erase(it); ++er; } else ++it; r[ERASE] = since(t0) / double(n); }
  { auto t0 = clk::now(); for (std::size_t i = 0; i < er; ++i) h.insert(T{long(i)}); r[REFILL] = since(t0) / double(er); }
  { H other; for (std::size_t i = 0; i < n / 4; ++i) other.insert(T{long(i)});
    auto t0 = clk::now(); h.splice(other); r[SPLICE] = since(t0) / 1000.0; }
  { auto e = make_erased<H>(n, 10, false); r[IT10] = iter_best(e); }
  { auto e = make_erased<H>(n, 25, false); r[IT25] = iter_best(e); }
  { auto e = make_erased<H>(n, 50, false); r[IT50] = iter_best(e); }
  { auto e = make_erased<H>(n, 50, true); r[ITC50] = iter_best(e); }
}
template <class T> void ops(const char* el, std::size_t n) {
  double best[NV][NOPS]; for (auto& v : best) std::fill(std::begin(v), std::end(v), 1e18);
  for (int t = 0; t < 5; ++t) {
    double r[NOPS];
    trial<mmj::containers::hive_simple<T>>(n, r);     for (int i = 0; i < NOPS; ++i) best[0][i] = std::min(best[0][i], r[i]);
    trial<mmj::containers::detail::hive_skipfield<T>>(n, r); for (int i = 0; i < NOPS; ++i) best[1][i] = std::min(best[1][i], r[i]);
    trial<mmj::containers::detail::hive_bitmap<T>>(n, r); for (int i = 0; i < NOPS; ++i) best[2][i] = std::min(best[2][i], r[i]);
#ifdef WITH_PLF
    trial<plf::hive<T>>(n, r); for (int i = 0; i < NOPS; ++i) best[3][i] = std::min(best[3][i], r[i]);
#endif
  }
  for (int i = 0; i < NOPS; ++i) for (int v = 0; v < NV; ++v) row("operations (1M elements)", ON[i], el, v, best[v][i], OU[i]);
}

// ---------------------------------------------------------------- workloads
struct Ent { float x, y, vx, vy; long id, pad; };
template <class H> double entities(std::size_t n, double churn, int frames) {
  H h; std::vector<Ent*> live; live.reserve(n);
  for (std::size_t i = 0; i < n; ++i) live.push_back(&*h.insert(Ent{float(i), 0, 1, 1, long(i), 0}));
  std::mt19937 rng(11); const std::size_t k = std::size_t(double(n) * churn);
  auto t0 = clk::now();
  for (int f = 0; f < frames; ++f) {
    for (auto& e : h) { e.x += e.vx; e.y += e.vy; }
    for (std::size_t j = 0; j < k; ++j) { std::size_t r = rng() % live.size(); h.erase(h.get_iterator(live[r])); live[r] = live.back(); live.pop_back(); }
    for (std::size_t j = 0; j < k; ++j) live.push_back(&*h.insert(Ent{0, 0, 1, 1, long(j), 0}));
  }
  for (auto& e : h) sink += long(e.x);
  return since(t0) / frames / 1000.0;
}
template <class H> double pool(std::size_t n, std::size_t nops) {
  H h; std::vector<Ent*> live; live.reserve(n);
  for (std::size_t i = 0; i < n; ++i) live.push_back(&*h.insert(Ent{0, 0, 0, 0, long(i), 0}));
  std::mt19937 rng(13);
  auto t0 = clk::now();
  for (std::size_t j = 0; j < nops; ++j) { std::size_t r = rng() % live.size(); sink += live[r]->id; h.erase(h.get_iterator(live[r])); live[r] = &*h.insert(Ent{0, 0, 0, 0, long(j), 0}); }
  return since(t0) / double(nops);
}
template <class H> double shrink_iter(std::size_t n) {  // population shrinks 60% at random, then iterate
  H h; for (std::size_t i = 0; i < n; ++i) h.insert(Ent{0, 0, 1, 1, long(i), 0});
  std::mt19937 rng(17); for (auto it = h.begin(); it != h.end();) it = (rng() % 100 < 60) ? h.erase(it) : std::next(it);
  double best = 1e18;
  for (int t = 0; t < 5; ++t) { auto t0 = clk::now(); for (auto& e : h) { e.x += e.vx; } best = std::min(best, since(t0) / 1000.0); }
  return best;
}
template <class F> void workload(const char* metric, const char* unit, F f) {
  double b[NV]; best_of<Ent>(3, f, b);
  for (int v = 0; v < NV; ++v) row("workloads", metric, "32B", v, b[v], unit);
}
void workloads() {
  workload("entity frame: 10k entities, 1% churn", "us/frame", []<class H>() { return entities<H>(10000, 0.01, 300); });
  workload("entity frame: 10k entities, 10% churn", "us/frame", []<class H>() { return entities<H>(10000, 0.10, 300); });
  workload("entity frame: 200k entities, 1% churn", "us/frame", []<class H>() { return entities<H>(200000, 0.01, 100); });
  workload("entity frame: 200k entities, 10% churn", "us/frame", []<class H>() { return entities<H>(200000, 0.10, 100); });
  workload("handle pool: 10k objects, erase by pointer + insert", "ns/op", []<class H>() { return pool<H>(10000, 1000000); });
  workload("handle pool: 1M objects, erase by pointer + insert", "ns/op", []<class H>() { return pool<H>(1000000, 1000000); });
  workload("update pass after population shrank 60% (1M to ~400k)", "us/pass", []<class H>() { return shrink_iter<H>(1000000); });
}

// ---------------------------------------------------------------- get_iterator scaling
// Random element pointer -> get_iterator -> ++ (step to the neighbour).
// The hive gets n insertions; then all but `occupancy` percent of them are
// erased at random positions, leaving a sparse hive with the same blocks.
// Pointers are sampled from the survivors in one pass, so no n-sized array
// is needed (100M elements would not fit alongside the hive).
template <class H> double lookup(std::size_t n, int occupancy = 100) {
  H h;
  for (std::size_t i = 0; i < n; ++i) h.insert(long(i));
  std::mt19937 rng(3);
  if (occupancy < 100) {
    for (auto it = h.begin(); it != h.end();) it = int(rng() % 100) < occupancy ? std::next(it) : h.erase(it);
  }
  const std::size_t q = n >= 100'000'000 ? 2'000 : n >= 10'000'000 ? 20'000 : 200'000;
  std::vector<const long*> qs;
  qs.reserve(q);
  const std::size_t stride = std::max<std::size_t>(1, h.size() / q);
  std::size_t k = 0;
  for (auto& x : h) {
    if (k++ % stride == 0 && qs.size() < q) qs.push_back(&x);
  }
  std::shuffle(qs.begin(), qs.end(), rng);
  auto e = h.end();
  auto t0 = clk::now();
  for (auto p : qs) { auto it = h.get_iterator(p); ++it; if (it != e) sink += *it; }
  return since(t0) / double(qs.size());
}
void lookups(bool huge) {
  std::vector<std::size_t> sizes = {10'000u, 100'000u, 1'000'000u, 10'000'000u};
  if (huge) sizes = {100'000'000u};
  for (std::size_t n : sizes) {
    double b[NV]; best_of<long>(3, [n]<class H>() { return lookup<H>(n); }, b);
    for (int v = 0; v < NV; ++v)
      row("get_iterator scaling", "get_iterator then ++, " + std::to_string(n) + " elements", "8B", v, b[v], "ns/op");
  }
}
// The same lookup in a hive of 10M insertions with 100%, 50% or 10% of them still live.
void lookup_occupancy() {
  for (int occ : {100, 50, 10}) {
    double b[NV]; best_of<long>(3, [occ]<class H>() { return lookup<H>(10'000'000, occ); }, b);
    for (int v = 0; v < NV; ++v)
      row("get_iterator occupancy", "get_iterator then ++, 10M slots, " + std::to_string(occ) + "% occupied", "8B", v, b[v], "ns/op");
  }
}

// ---------------------------------------------------------------- iterator ordering
// Sort 1M iterators taken in shuffled order; blocks capped at `cap` elements.
template <class H> double sort_iters(std::size_t cap) {
  using limits = decltype(std::declval<H&>().block_capacity_limits());
  const std::size_t hard = H::block_capacity_hard_limits().max;  // plf caps small types at 255
  H h(limits{8, std::min(cap, hard)});
  for (long i = 0; i < 1'000'000; ++i) h.insert(i);
  std::vector<typename H::iterator> v; for (auto it = h.begin(); it != h.end(); ++it) v.push_back(it);
  std::mt19937 rng(5); std::shuffle(v.begin(), v.end(), rng);
  auto t0 = clk::now(); std::sort(v.begin(), v.end());
  double t = since(t0) / 1e6;
  if (v.front() != h.begin()) std::abort();
  return t;
}
void ordering() {
  for (std::size_t cap : {64u, 512u, 8192u}) {
    double b[NV]; best_of<long>(3, [cap]<class H>() { return sort_iters<H>(cap); }, b);
    for (int v = 0; v < NV; ++v)
      row("iterator ordering", "sort 1M iterators, blocks of up to " + std::to_string(cap), "8B", v, b[v], "ms");
  }
}

// ---------------------------------------------------------------- small hives
// Build and destroy a hive of n elements, repeatedly: dominated by block allocation.
template <class H> double build(std::size_t n) {
  const int reps = int(2'000'000 / n);
  auto t0 = clk::now();
  for (int r = 0; r < reps; ++r) { H h; for (std::size_t i = 0; i < n; ++i) h.insert(long(i)); sink += long(h.size()); }
  return since(t0) / (double(n) * reps);
}
void small_hives() {
  for (std::size_t n : {100u, 1000u, 10000u}) {
    double b[NV]; best_of<long>(5, [n]<class H>() { return build<H>(n); }, b);
    for (int v = 0; v < NV; ++v)
      row("building small hives", "build " + std::to_string(n) + "-element hive", "8B", v, b[v], "ns/element");
  }
}

// ---------------------------------------------------------------- memory
static long bytes = 0, allocs = 0;
template <class T> struct A {
  using value_type = T; A() = default; template <class U> A(const A<U>&) {}
  T* allocate(std::size_t n) { bytes += long(n * sizeof(T)); ++allocs; return std::allocator<T>().allocate(n); }
  void deallocate(T* p, std::size_t n) { bytes -= long(n * sizeof(T)); std::allocator<T>().deallocate(p, n); }
  template <class U> bool operator==(const A<U>&) const { return true; }
};
static std::mt19937 mrng(12345);
// Perturb the heap with live padding allocations, so block addresses vary between runs.
template <template <class, class> class H, class T> void mem_one(std::size_t n, double& over, double& calls) {
  std::vector<void*> pad; int k = int(mrng() % 64); for (int i = 0; i < k; ++i) pad.push_back(std::malloc(16 + mrng() % 8192));
  bytes = 0; allocs = 0;
  { H<T, A<T>> h; for (std::size_t i = 0; i < n; ++i) h.insert(T{long(i)});
    over = 100.0 * (double(bytes) - double(n * sizeof(T))) / double(n * sizeof(T)); calls = double(allocs); }
  for (void* p : pad) std::free(p);
}
template <class T> void memory(const char* el) {
  for (std::size_t n : {std::size_t(100), std::size_t(1000), std::size_t(10000), std::size_t(100000), std::size_t(1000000)}) {
    double o[NV] = {}, c[NV] = {};
    for (int t = 0; t < 40; ++t) {
      double x, y;
      mem_one<mmj::containers::hive_simple, T>(n, x, y); o[0] += x / 40; c[0] += y / 40;
      mem_one<mmj::containers::detail::hive_skipfield, T>(n, x, y); o[1] += x / 40; c[1] += y / 40;
      mem_one<mmj::containers::detail::hive_bitmap, T>(n, x, y); o[2] += x / 40; c[2] += y / 40;
#ifdef WITH_PLF
      mem_one<plf::hive, T>(n, x, y); o[3] += x / 40; c[3] += y / 40;
#endif
    }
    for (int v = 0; v < NV; ++v) {
      row("memory (mean of 40 heap states)", "overhead at " + std::to_string(n) + " elements", el, v, o[v], "% over payload");
      row("allocation calls (mean of 40 heap states)", "allocation calls to build " + std::to_string(n) + " elements", el, v, c[v], "calls");
    }
  }
}

int main(int argc, char** argv) {
  // "lookups-extra": only the 100M-element lookup and the occupancy lookups, without
  // the header line, for appending to an existing results file.
  if (argc > 1 && std::string(argv[1]) == "lookups-extra") {
    lookups(true);
    lookup_occupancy();
    std::fprintf(stderr, "%ld\n", sink & 1);
    return 0;
  }
  std::puts("group,metric,element,variant,value,unit");
  { mmj::containers::hive_simple<long> w; for (int i = 0; i < 20'000'000; ++i) w.insert(i); }  // pre-grow the heap
  ops<B<8>>("8B", 1'000'000);
  ops<B<64>>("64B", 1'000'000);
  workloads();
  lookups(false);
  lookups(true);
  lookup_occupancy();
  ordering();
  small_hives();
  memory<B<8>>("8B");
  memory<B<64>>("64B");
  std::fprintf(stderr, "%ld\n", sink & 1);
}
