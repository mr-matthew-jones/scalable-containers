// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Is h.for_each(f) faster than a loop over iterators in general? The two against each other for
// several element types and visitors, at 10M slots with 100%, 80%, 60%, 40% or 20% occupancy
// (the rest erased at random), for the bitmap and skipfield layouts.
//
//   element types   int (4 bytes), double (8), short std::string (32 on most platforms), and a
//                   64-byte struct of which the visitors use one member; and std::unique_ptr
//                   to a double elsewhere on the heap, allocated in iteration order (handle)
//                   or in random order (handle_random), where the visitors use the double
//   visitors        read    inlined, adds the element to a sum
//                   write   inlined, updates the element
//                   heavy   inlined, about 10 ns of arithmetic per element
//                   call    a function that the compiler cannot see, called through a pointer
//
// Times are ns per live element.
//
// Google Benchmark; build the CMake target hive_bench_visit (configure with
// -DMMJ_BUILD_BENCHMARKS=ON) and run it. Each benchmark is named by its metric,
//   hive.visit.<type>.<visitor>.<layout>.<occupancy>pct_occupancy.<loop>
// where <loop> is plain or for_each (see ../gbench.hpp). Built with MMJ_HIVE_CACHE_PREFETCH=0
// (the target hive_bench_visit_noprefetch) it measures only for_each, as for_each_noprefetch.
#include <mmj/containers/hive.hpp>
#include "../gbench.hpp"
#include "../shared_fixture.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <memory>
#include <random>
#include <string>
#include <typeinfo>
#include <utility>
#include <vector>

using namespace mmj::containers;
using mmj_bench::keep;
using mmj_bench::per_op_each;
using state = benchmark::State;

namespace {

constexpr std::size_t N = 10'000'000;

struct record {
    double key;
    double rest[7];
};
static_assert(sizeof(record) == 64);

// Owns a double elsewhere on the heap.
template <bool Random>
struct handle {
    std::unique_ptr<double> data;
};

// What the visitors need from an element: make all of them, read one, and update one cheaply.
template <class T>
struct element {
    template <class H>
    static void fill(H& h) {
        for (std::size_t i = 0; i < N; ++i) h.insert(T(i));
    }
    static double read(const T& x) { return double(x); }
    static void write(T& x) { x = T(x + 1); }
    static void set(T& x, double y) { x = T(y); }
};
template <>
struct element<record> {
    template <class H>
    static void fill(H& h) {
        for (std::size_t i = 0; i < N; ++i) h.insert(record{double(i), {}});
    }
    static double read(const record& x) { return x.key; }
    static void write(record& x) { x.key += 1; }
    static void set(record& x, double y) { x.key = y; }
};
template <>
struct element<std::string> {
    template <class H>
    static void fill(H& h) {
        for (std::size_t i = 0; i < N; ++i) h.insert(std::to_string(i));
    }
    static double read(const std::string& x) { return double(x.size()); }
    static void write(std::string& x) { x[0] ^= 1; }
    static void set(std::string& x, double y) { x[0] = char('0' + (y > 0.5)); }
};

template <bool Random>
struct element<handle<Random>> {
    template <class H>
    static void fill(H& h) {
        std::vector<std::unique_ptr<double>> data(N);
        for (std::size_t i = 0; i < N; ++i) data[i] = std::make_unique<double>(double(i));
        if (Random) std::shuffle(data.begin(), data.end(), std::mt19937(2));
        for (auto& d : data) h.insert(handle<Random>{std::move(d)});
    }
    static double read(const handle<Random>& x) { return *x.data; }
    static void write(handle<Random>& x) { *x.data += 1; }
    static void set(handle<Random>& x, double y) { *x.data = y; }
};

template <class T>
void heavy(T& x) {
    double y = element<T>::read(x);
    for (int k = 0; k < 20; ++k) y = y * 1.0000001 + 0.5;
    element<T>::set(x, y * 1e-30);
}

// Read through a volatile pointer, so the compiler cannot tell which function a loop calls.
template <class T>
void (*volatile hidden_write)(T&) = [](T& x) { element<T>::write(x); };

template <class H>
H& population(int erase_pct) {
    // Shared by the benchmarks of one element type, layout and occupancy. Some visitors write
    // the elements: the timings do not depend on the values.
    using T = typename H::value_type;
    return const_cast<H&>(mmj_bench::shared<H>(
        std::string(typeid(H).name()) + std::to_string(erase_pct), [erase_pct] {
            H h;
            element<T>::fill(h);
            std::mt19937 r(1);
            for (auto it = h.begin(); it != h.end();) {
                it = (int(r() % 100) < erase_pct) ? h.erase(it) : std::next(it);
            }
            return h;
        }));
}

template <class T, hive_layout Layout>
void register_layout(const std::string& type, const std::string& layout, int pct) {
    using H = hive<T, std::allocator<T>, Layout>;
    auto add = [&](const char* visitor, std::string loop, void (*f)(H&)) {
#if !MMJ_HIVE_CACHE_PREFETCH
        if (loop != "for_each") return;
        loop = "for_each_noprefetch";
#endif
        mmj_bench::reg("hive.visit." + type + "." + visitor + "." + layout + "." +
                           std::to_string(100 - pct) + "pct_occupancy." + loop,
                       [pct, f](state& s) {
                           H& h = population<H>(pct);
                           for (auto _ : s) f(h);
                           per_op_each(s, double(h.size()));
                       });
    };
    add("read", "plain", [](H& h) {
        double sum = 0;
        for (T& x : h) sum += element<T>::read(x);
        keep(sum);
    });
    add("read", "for_each", [](H& h) {
        double sum = 0;
        h.for_each([&](T& x) { sum += element<T>::read(x); });
        keep(sum);
    });
    add("write", "plain", [](H& h) {
        for (T& x : h) element<T>::write(x);
        benchmark::ClobberMemory();
    });
    add("write", "for_each", [](H& h) {
        h.for_each([](T& x) { element<T>::write(x); });
        benchmark::ClobberMemory();
    });
    add("heavy", "plain", [](H& h) {
        for (T& x : h) heavy(x);
        benchmark::ClobberMemory();
    });
    add("heavy", "for_each", [](H& h) {
        h.for_each([](T& x) { heavy(x); });
        benchmark::ClobberMemory();
    });
    add("call", "plain", [](H& h) {
        auto f = hidden_write<T>;
        for (T& x : h) f(x);
    });
    add("call", "for_each", [](H& h) {
        auto f = hidden_write<T>;
        h.for_each(f);
    });
}

template <class T>
void register_type(const char* type) {
    for (int pct : {0, 20, 40, 60, 80}) {  // percent erased
        register_layout<T, hive_layout::bitmap>(type, "bitmap", pct);
        register_layout<T, hive_layout::skipfield>(type, "skipfield", pct);
    }
}

const bool registered = [] {
    register_type<int>("int");
    register_type<double>("double");
    register_type<std::string>("string");
    register_type<record>("record64");
    register_type<handle<false>>("handle");
    register_type<handle<true>>("handle_random");
    return true;
}();

}  // namespace

BENCHMARK_MAIN();
