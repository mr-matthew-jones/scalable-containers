// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Benchmarks: hive/simple.hpp against the two scalable hives (and plf::hive): operations,
// workloads, get_iterator(), iterator ordering, building small and large hives, memory and allocation.
//
// Google Benchmark; build the CMake target hive_bench (configure with -DMMJ_BUILD_BENCHMARKS=ON,
// and -DMMJ_PLF_COMPARISON=ON for plf::hive) and run it, e.g.
//
//   build/benchmarks/hive_bench --benchmark_filter='hive\.ops\..*\.8B\.'
//
// Each benchmark is named by its metric, hive.<group>.<measurement>.<element size>.<layout>
// (see ../gbench.hpp), and labelled with the row it adds to results.csv
// (group,metric,element,variant,value,unit), which tools/bench/run_benchmarks.py writes and
// tools/bench/hive_csv.py names: the two names always agree.
#include <mmj/containers/hive/simple.hpp>
#include <mmj/containers/hive.hpp>
#ifdef WITH_PLF  // build with -DWITH_PLF and plf_hive.h on the include path
#include "plf_hive.h"
#endif
#include "../gbench.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace mc = mmj::containers;
using mmj_bench::keep;
using mmj_bench::per_op;
using mmj_bench::per_op_each;
using mmj_bench::timed;
using state = benchmark::State;

namespace {

template <std::size_t N>
struct B {
    B() = default;
    explicit B(long x) : v(x) {}
    long v;
    char pad[N - sizeof(long)];
};
template <>
struct B<8> {
    B() = default;
    explicit B(long x) : v(x) {}
    long v;
};

// ---- the implementations under test ------------------------------------------------------
// Calls f.template operator()<H>(variant name, metric key) for each, with allocator A<T>.
template <class T, template <class> class A, class F>
void each_variant(F&& f) {
    f.template operator()<mc::hive_simple<T, A<T>>>("hive_simple", "simple");
    f.template operator()<mc::detail::hive_skipfield<T, A<T>>>("hive_skipfield", "skipfield");
    f.template operator()<mc::detail::hive_bitmap<T, A<T>>>("hive_bitmap", "bitmap");
#ifdef WITH_PLF
    f.template operator()<plf::hive<T, A<T>>>("plf::hive", "plf");
#endif
}

// Register one benchmark: its metric name and the results.csv row it fills.
struct row {
    const char* group;       // results.csv group
    const char* group_key;   // metric group
    std::string metric;      // results.csv measurement
    std::string metric_key;  // metric measurement
    const char* element;     // 8B, 64B, 32B
    const char* unit;        // results.csv unit: ns/element, us/frame, ms, % over payload, ...
};
template <class F>
auto* reg(const row& r, const char* variant, const char* variant_key, F&& f, int reps = 5,
          mmj_bench::clock c = mmj_bench::clock::wall) {
    const std::string name = std::string("hive.") + r.group_key + "." + r.metric_key + "." +
                             r.element + "." + variant_key;
    const std::string label = std::string("csv|") + r.group + "|" + r.metric + "|" + r.element +
                              "|" + variant + "|" + r.unit;
    auto* b = mmj_bench::reg(
        name, [f = std::forward<F>(f), label](state& s) {
            f(s);
            s.SetLabel(label);
        },
        reps, c);
    const std::string u = std::string(r.unit).substr(0, 2);
    b->Unit(u == "us" ? benchmark::kMicrosecond
                      : u == "ms" ? benchmark::kMillisecond : benchmark::kNanosecond);
    return b;
}
template <class T>
using std_alloc = std::allocator<T>;

// ---- per-operation, at 1M elements ---------------------------------------------------------
constexpr std::size_t OPS_N = 1'000'000;

template <class H>
H filled(std::size_t n) {
    using T = typename H::value_type;
    H h;
    for (std::size_t i = 0; i < n; ++i) h.insert(T{long(i)});
    return h;
}
template <class H>
H make_erased(std::size_t n, int pct, bool clustered) {
    H h = filled<H>(n);
    std::mt19937 rng(7);
    std::size_t i = 0;
    for (auto it = h.begin(); it != h.end(); ++i) {
        bool kill = clustered ? (((i / 32) * 2654435761u) % 100) < std::size_t(pct)
                              : int(rng() % 100) < pct;
        it = kill ? h.erase(it) : std::next(it);
    }
    return h;
}
template <class H>
void iterate(state& s, const H& h) {
    for (auto _ : s) {
        long sum = 0;
        for (auto& x : h) sum += x.v;
        keep(sum);
    }
    per_op_each(s, double(h.size()));
}
// The same visit through h.for_each(f), which hands each block to the layout's bulk visit
// (no per-step end-of-block checks; contiguous stretches in blocks with no erased slots).
// plf::hive has no blocks(): its own bulk visit, plf::for_each_while, is measured instead.
template <class H>
void visit(state& s, const H& h) {
    for (auto _ : s) {
        long sum = 0;
        if constexpr (requires { h.blocks(); }) {
            h.for_each([&](const auto& x) { sum += x.v; });
        } else {
#ifdef WITH_PLF
            plf::for_each_while(h, [&](const auto& x) { sum += x.v; return true; });
#endif
        }
        keep(sum);
    }
    per_op_each(s, double(h.size()));
}
// Erase about half at random; returns how many it erased.
template <class H>
std::size_t erase_half(H& h, std::mt19937& rng) {
    std::size_t er = 0;
    for (auto it = h.begin(); it != h.end();) {
        if (rng() & 1) {
            it = h.erase(it);
            ++er;
        } else {
            ++it;
        }
    }
    return er;
}

template <class T>
void register_ops(const char* el) {
    using mmj_bench::clock;
    auto op = [el](const char* metric, const char* key, const char* unit) {
        return row{"operations (1M elements)", "ops", metric, key, el, unit};
    };
    each_variant<T, std_alloc>([&]<class H>(const char* v, const char* vk) {
        reg(op("insert", "insert", "ns/element"), v, vk, [](state& s) {
            for (auto _ : s) {
                auto h = std::make_unique<H>();
                timed(s, [&] {
                    for (std::size_t i = 0; i < OPS_N; ++i) h->insert(T{long(i)});
                });
            }
            per_op_each(s, OPS_N);
        }, 5, clock::manual);
        reg(op("iterate: dense", "iterate_dense", "ns/element"), v, vk,
            [](state& s) { iterate(s, filled<H>(OPS_N)); });
        reg(op("dereference stored iterator (random)", "dereference_stored_iterator_random",
               "ns/op"), v, vk, [](state& s) {
            H h = filled<H>(OPS_N);
            std::vector<typename H::iterator> its;
            for (auto it = h.begin(); it != h.end(); ++it) its.push_back(it);
            std::mt19937 rng(42);
            std::shuffle(its.begin(), its.end(), rng);
            its.resize(std::min<std::size_t>(OPS_N, 300000));
            for (auto _ : s) {
                long sum = 0;
                for (auto it : its) sum += it->v;
                keep(sum);
            }
            per_op_each(s, double(its.size()));
        });
        reg(op("next(begin, k) (random k)", "next_begin_k_random_k", "ns/op"), v, vk,
            [](state& s) {
                H h = filled<H>(OPS_N);
                std::mt19937 rng(42);
                std::vector<long> ks(2000);
                for (auto& k : ks) k = long(rng() % OPS_N);
                for (auto _ : s) {
                    long sum = 0;
                    for (long k : ks) {
                        using std::next;
                        sum += next(h.begin(), k)->v;
                    }
                    keep(sum);
                }
                per_op_each(s, double(ks.size()));
            });
        reg(op("copy construct", "copy_construct", "ns/element"), v, vk, [](state& s) {
            const H h = filled<H>(OPS_N);
            for (auto _ : s) {
                std::unique_ptr<H> c;
                timed(s, [&] { c = std::make_unique<H>(h); });
                keep(c->size());
            }
            per_op_each(s, OPS_N);
        }, 5, clock::manual);
        reg(op("erase 50% (random)", "erase_50pct_random", "ns/element"), v, vk, [](state& s) {
            for (auto _ : s) {
                H h = filled<H>(OPS_N);
                std::mt19937 rng(42);
                timed(s, [&] { keep(erase_half(h, rng)); });
            }
            per_op_each(s, OPS_N);
        }, 5, clock::manual);
        reg(op("insert into erased slots", "insert_into_erased_slots", "ns/element"), v, vk,
            [](state& s) {
                double total = 0;
                for (auto _ : s) {
                    H h = filled<H>(OPS_N);
                    std::mt19937 rng(42);
                    const std::size_t er = erase_half(h, rng);
                    timed(s, [&] {
                        for (std::size_t i = 0; i < er; ++i) h.insert(T{long(i)});
                    });
                    total += double(er);
                }
                per_op(s, total);
            }, 5, clock::manual);
        reg(op("splice 25% of N", "splice_25pct_of_n", "us"), v, vk, [](state& s) {
            for (auto _ : s) {
                H h = filled<H>(OPS_N);  // with erased slots refilled, as after the above
                std::mt19937 rng(42);
                const std::size_t er = erase_half(h, rng);
                for (std::size_t i = 0; i < er; ++i) h.insert(T{long(i)});
                H other = filled<H>(OPS_N / 4);
                timed(s, [&] { h.splice(other); });
                keep(h.size());
            }
            per_op_each(s, 1);
        }, 5, clock::manual)
            ->Iterations(10);  // the setup takes thousands of times longer than the splice
        struct erased_case {
            const char* metric;
            const char* key;
            int pct;  // erased, so the occupancy in the name is 100 - pct
            bool clustered;
        };
        for (auto c : {erased_case{"iterate: 90% occupancy (scattered)",
                                   "iterate_90pct_occupancy_scattered", 10, false},
                       erased_case{"iterate: 75% occupancy (scattered)",
                                   "iterate_75pct_occupancy_scattered", 25, false},
                       erased_case{"iterate: 50% occupancy (scattered)",
                                   "iterate_50pct_occupancy_scattered", 50, false},
                       erased_case{"iterate: 50% occupancy (clustered runs of 32)",
                                   "iterate_50pct_occupancy_clustered_runs_of_32", 50, true}}) {
            reg(op(c.metric, c.key, "ns/element"), v, vk,
                [c](state& s) { iterate(s, make_erased<H>(OPS_N, c.pct, c.clustered)); });
        }
        reg(op("for_each: dense", "for_each_dense", "ns/element"), v, vk,
            [](state& s) { visit(s, filled<H>(OPS_N)); });
        for (auto c : {erased_case{"for_each: 99% occupancy (scattered)",
                                   "for_each_99pct_occupancy_scattered", 1, false},
                       erased_case{"for_each: 90% occupancy (scattered)",
                                   "for_each_90pct_occupancy_scattered", 10, false},
                       erased_case{"for_each: 50% occupancy (scattered)",
                                   "for_each_50pct_occupancy_scattered", 50, false},
                       erased_case{"for_each: 50% occupancy (clustered runs of 32)",
                                   "for_each_50pct_occupancy_clustered_runs_of_32", 50, true}}) {
            reg(op(c.metric, c.key, "ns/element"), v, vk,
                [c](state& s) { visit(s, make_erased<H>(OPS_N, c.pct, c.clustered)); });
        }
    });
}

// ---- workloads ---------------------------------------------------------------------------
struct Ent {
    float x, y, vx, vy;
    long id, pad;
};
// Entity frames: update every entity, erase `churn` of them by pointer, insert as many.
template <class H>
void entities(state& s, std::size_t n, double churn, int frames) {
    for (auto _ : s) {
        H h;
        std::vector<Ent*> live;
        live.reserve(n);
        for (std::size_t i = 0; i < n; ++i) {
            live.push_back(&*h.insert(Ent{float(i), 0, 1, 1, long(i), 0}));
        }
        std::mt19937 rng(11);
        const std::size_t k = std::size_t(double(n) * churn);
        timed(s, [&] {
            for (int f = 0; f < frames; ++f) {
                for (auto& e : h) {
                    e.x += e.vx;
                    e.y += e.vy;
                }
                for (std::size_t j = 0; j < k; ++j) {
                    std::size_t r = rng() % live.size();
                    h.erase(h.get_iterator(live[r]));
                    live[r] = live.back();
                    live.pop_back();
                }
                for (std::size_t j = 0; j < k; ++j) {
                    live.push_back(&*h.insert(Ent{0, 0, 1, 1, long(j), 0}));
                }
            }
        });
        keep(h.size());
    }
    per_op_each(s, frames);
}
// Handle pool: erase a random object by pointer, insert a replacement.
template <class H>
void pool(state& s, std::size_t n, std::size_t nops) {
    for (auto _ : s) {
        H h;
        std::vector<Ent*> live;
        live.reserve(n);
        for (std::size_t i = 0; i < n; ++i) live.push_back(&*h.insert(Ent{0, 0, 0, 0, long(i), 0}));
        std::mt19937 rng(13);
        long sum = 0;
        timed(s, [&] {
            for (std::size_t j = 0; j < nops; ++j) {
                std::size_t r = rng() % live.size();
                sum += live[r]->id;
                h.erase(h.get_iterator(live[r]));
                live[r] = &*h.insert(Ent{0, 0, 0, 0, long(j), 0});
            }
        });
        keep(sum);
    }
    per_op_each(s, double(nops));
}
// The population shrinks 60% at random, then one update pass.
template <class H>
void shrink_iter(state& s, std::size_t n) {
    H h;
    for (std::size_t i = 0; i < n; ++i) h.insert(Ent{0, 0, 1, 1, long(i), 0});
    std::mt19937 rng(17);
    for (auto it = h.begin(); it != h.end();) it = (rng() % 100 < 60) ? h.erase(it) : std::next(it);
    for (auto _ : s) {
        for (auto& e : h) e.x += e.vx;
        benchmark::ClobberMemory();
    }
    per_op_each(s, 1);
}

void register_workloads() {
    using mmj_bench::clock;
    auto wl = [](const char* metric, const char* key, const char* unit) {
        return row{"workloads", "workload", metric, key, "32B", unit};
    };
    struct frame_case {
        const char* metric;
        const char* key;
        std::size_t n;
        double churn;
        int frames;
    };
    each_variant<Ent, std_alloc>([&]<class H>(const char* v, const char* vk) {
        for (auto c : {frame_case{"entity frame: 10k entities, 1% churn",
                                  "entity_frame_10k_entities_1pct_churn", 10000, 0.01, 300},
                       frame_case{"entity frame: 10k entities, 10% churn",
                                  "entity_frame_10k_entities_10pct_churn", 10000, 0.10, 300},
                       frame_case{"entity frame: 200k entities, 1% churn",
                                  "entity_frame_200k_entities_1pct_churn", 200000, 0.01, 100},
                       frame_case{"entity frame: 200k entities, 10% churn",
                                  "entity_frame_200k_entities_10pct_churn", 200000, 0.10, 100}}) {
            reg(wl(c.metric, c.key, "us/frame"), v, vk,
                [c](state& s) { entities<H>(s, c.n, c.churn, c.frames); }, 3, clock::manual);
        }
        reg(wl("handle pool: 10k objects, erase by pointer + insert",
               "handle_pool_10k_objects_erase_by_pointer_insert", "ns/op"),
            v, vk, [](state& s) { pool<H>(s, 10000, 1000000); }, 3, clock::manual);
        reg(wl("handle pool: 1M objects, erase by pointer + insert",
               "handle_pool_1M_objects_erase_by_pointer_insert", "ns/op"),
            v, vk, [](state& s) { pool<H>(s, 1000000, 1000000); }, 3, clock::manual);
        reg(wl("update pass after population shrank 60% (1M to ~400k)",
               "update_pass_after_population_shrank_60pct_1M_to_400k", "us/pass"),
            v, vk, [](state& s) { shrink_iter<H>(s, 1000000); }, 3);
    });
}

// ---- get_iterator ------------------------------------------------------------------------
// Random element pointer -> get_iterator -> ++ (step to the neighbour). The hive gets n
// insertions; then all but `occupancy` percent of them are erased at random positions, leaving
// a sparse hive with the same blocks. Pointers are sampled from the survivors in one pass, so
// no n-sized array is needed (100M elements would not fit alongside the hive).
template <class H>
void lookup(state& s, std::size_t n, int occupancy) {
    H h;
    for (std::size_t i = 0; i < n; ++i) h.insert(long(i));
    std::mt19937 rng(3);
    if (occupancy < 100) {
        for (auto it = h.begin(); it != h.end();) {
            it = int(rng() % 100) < occupancy ? std::next(it) : h.erase(it);
        }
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
    const auto e = h.end();
    for (auto _ : s) {
        long sum = 0;
        for (auto p : qs) {
            auto it = h.get_iterator(p);
            ++it;
            if (it != e) sum += *it;
        }
        keep(sum);
    }
    per_op_each(s, double(qs.size()));
}
// "10000 elements" -> "10k_elements", as tools/bench/hive_csv.py names it.
std::string count_key(std::size_t n) {
    if (n % 1'000'000 == 0) return std::to_string(n / 1'000'000) + "M";
    if (n % 1'000 == 0) return std::to_string(n / 1'000) + "k";
    return std::to_string(n);
}
void register_get_iterator() {
    each_variant<long, std_alloc>([&]<class H>(const char* v, const char* vk) {
        for (std::size_t n : {10'000u, 100'000u, 1'000'000u, 10'000'000u, 100'000'000u}) {
            reg(row{"get_iterator scaling", "get_iterator",
                    "get_iterator then ++, " + std::to_string(n) + " elements",
                    count_key(n) + "_elements", "8B", "ns/op"},
                v, vk, [n](state& s) { lookup<H>(s, n, 100); }, 3);
        }
        // The same lookup in a hive of 10M insertions with 100%, 50% or 10% still live.
        for (int occ : {100, 50, 10}) {
            reg(row{"get_iterator occupancy", "get_iterator_occupancy",
                    "get_iterator then ++, 10M slots, " + std::to_string(occ) + "% occupied",
                    "10M_slots_" + std::to_string(occ) + "pct_occupied", "8B", "ns/op"},
                v, vk, [occ](state& s) { lookup<H>(s, 10'000'000, occ); }, 3);
        }
    });
}

// ---- iterator ordering -------------------------------------------------------------------
// Sort 1M iterators taken in shuffled order; blocks capped at `cap` elements.
template <class H>
void sort_iters(state& s, std::size_t cap) {
    using limits = decltype(std::declval<H&>().block_capacity_limits());
    const std::size_t hard = H::block_capacity_hard_limits().max;  // plf caps small types at 255
    H h(limits{8, std::min(cap, hard)});
    for (long i = 0; i < 1'000'000; ++i) h.insert(i);
    std::vector<typename H::iterator> shuffled;
    for (auto it = h.begin(); it != h.end(); ++it) shuffled.push_back(it);
    std::mt19937 rng(5);
    std::shuffle(shuffled.begin(), shuffled.end(), rng);
    for (auto _ : s) {
        auto v = shuffled;
        timed(s, [&] { std::sort(v.begin(), v.end()); });
        if (v.front() != h.begin()) std::abort();
    }
    per_op_each(s, 1);
}
void register_ordering() {
    each_variant<long, std_alloc>([&]<class H>(const char* v, const char* vk) {
        for (std::size_t cap : {64u, 512u, 8192u}) {
            reg(row{"iterator ordering", "ordering",
                    "sort 1M iterators, blocks of up to " + std::to_string(cap),
                    "sort_1M_iterators_blocks_of_up_to_" + std::to_string(cap), "8B", "ms"},
                v, vk, [cap](state& s) { sort_iters<H>(s, cap); }, 3, mmj_bench::clock::manual);
        }
    });
}

// ---- building hives ----------------------------------------------------------------------
// Build a hive of n elements with insert(), one at a time and without reserve(), and destroy it.
// Small hives are dominated by block allocation, large ones by the insert path and, once they
// outgrow the cache, by memory: first touches of new pages, and freeing the blocks.
template <class H>
void build(state& s, std::size_t n) {
    for (auto _ : s) {
        H h;
        for (std::size_t i = 0; i < n; ++i) h.insert(long(i));
        keep(h.size());
    }
    per_op_each(s, double(n));
}
void register_builds() {
    auto add = [](const char* group, const char* group_key,
                  std::initializer_list<std::size_t> sizes) {
        each_variant<long, std_alloc>([&]<class H>(const char* v, const char* vk) {
            for (std::size_t n : sizes) {
                reg(row{group, group_key, "build " + std::to_string(n) + "-element hive",
                        count_key(n) + "_element_hive", "8B", "ns/element"},
                    v, vk, [n](state& s) { build<H>(s, n); });
            }
        });
    };
    add("building small hives", "build_small", {100, 1'000, 10'000});
    add("building large hives", "build_large", {1'000'000, 10'000'000, 100'000'000});
}

// ---- memory ------------------------------------------------------------------------------
// Bytes and calls through the allocator, building n elements; the mean of 40 heap states
// (live padding allocations, so block addresses vary). Not times: reported with value().
long bytes = 0, allocs = 0;
template <class T>
struct counting_alloc {
    using value_type = T;
    counting_alloc() = default;
    template <class U>
    counting_alloc(const counting_alloc<U>&) {}
    T* allocate(std::size_t n) {
        bytes += long(n * sizeof(T));
        ++allocs;
        return std::allocator<T>().allocate(n);
    }
    void deallocate(T* p, std::size_t n) {
        bytes -= long(n * sizeof(T));
        std::allocator<T>().deallocate(p, n);
    }
    template <class U>
    bool operator==(const counting_alloc<U>&) const {
        return true;
    }
};
template <class H>
void memory(state& s, std::size_t n, bool calls) {
    using T = typename H::value_type;
    double over = 0, nalloc = 0;
    for (auto _ : s) {
        std::mt19937 mrng(12345);
        over = nalloc = 0;
        for (int t = 0; t < 40; ++t) {
            std::vector<void*> pad;
            const int k = int(mrng() % 64);
            for (int i = 0; i < k; ++i) pad.push_back(std::malloc(16 + mrng() % 8192));
            bytes = allocs = 0;
            {
                H h;
                for (std::size_t i = 0; i < n; ++i) h.insert(T{long(i)});
                over += 100.0 * (double(bytes) - double(n * sizeof(T))) / double(n * sizeof(T)) / 40;
                nalloc += double(allocs) / 40;
            }
            for (void* p : pad) std::free(p);
        }
    }
    s.counters["value"] = calls ? nalloc : over;
}
template <class T>
void register_memory(const char* el) {
    each_variant<T, counting_alloc>([&]<class H>(const char* v, const char* vk) {
        for (std::size_t n : {100u, 1000u, 10000u, 100000u, 1000000u}) {
            const std::string key = count_key(n) + "_elements";
            for (bool calls : {false, true}) {
                const row r = calls ? row{"allocation calls (mean of 40 heap states)",
                                          "alloc_calls",
                                          "allocation calls to build " + std::to_string(n) +
                                              " elements",
                                          key, el, "calls"}
                                    : row{"memory (mean of 40 heap states)", "memory",
                                          "overhead at " + std::to_string(n) + " elements", key,
                                          el, "% over payload"};
                reg(r, v, vk, [n, calls](state& s) { memory<H>(s, n, calls); }, 1)
                    ->Iterations(1);
            }
        }
    });
}

const bool registered = [] {
    register_ops<B<8>>("8B");
    register_ops<B<64>>("64B");
    register_workloads();
    register_get_iterator();
    register_ordering();
    register_builds();
    register_memory<B<8>>("8B");
    register_memory<B<64>>("64B");
    return true;
}();

}  // namespace

int main(int argc, char** argv) {
    {  // pre-grow the heap, as every run did before
        mc::hive_simple<long> w;
        for (int i = 0; i < 20'000'000; ++i) w.insert(i);
    }
    benchmark::Initialize(&argc, argv);
    if (benchmark::ReportUnrecognizedArguments(argc, argv)) return 1;
    benchmark::RunSpecifiedBenchmarks();
    benchmark::Shutdown();
}
