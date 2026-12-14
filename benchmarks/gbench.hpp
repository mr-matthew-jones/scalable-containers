// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Conventions shared by the Google Benchmark benchmarks in this folder.
//
// Each benchmark is named by its metric, a stable dotted name such as
// "index_set.insert.sequential" (see README.md): the docs refer to these names, so rename one
// only together with the docs. A benchmark reports exactly one value, in one of two ways:
//
//   per_op(state, ops)       time per operation: the timed time divided by `ops`, the number of
//                            operations done in all iterations. Shown as the counter per_op and
//                            recorded in the benchmark's time unit (->Unit(...): ns, us or ms).
//   value(state, x, unit)    a value that is not a time, such as a memory overhead in percent.
//
// Every benchmark registered through reg() repeats its measurement and also reports the best
// (lowest) repetition as the aggregate "min", which is what goes into the docs: the benchmarks
// run on shared machines, where noise only ever adds time.
//
// tools/bench/gbench_json.py reads the JSON these binaries write with --benchmark_out and turns
// it into metric records for tools/bench/run_benchmarks.py.
#pragma once
#include <benchmark/benchmark.h>

#include <algorithm>
#include <chrono>
#include <string>
#include <utility>
#include <vector>

namespace mmj_bench {

using state = benchmark::State;

// Time per operation, over `total_ops` operations in all iterations of this run.
inline void per_op(state& s, double total_ops) {
    s.counters["per_op"] =
        benchmark::Counter(total_ops, benchmark::Counter::kIsRate | benchmark::Counter::kInvert);
}
// The same, for a fixed number of operations in every iteration.
inline void per_op_each(state& s, double ops_per_iteration) {
    per_op(s, ops_per_iteration * double(s.iterations()));
}
// A value that is not a time. The label carries the unit unless the caller set one.
inline void value(state& s, double x, const char* unit) {
    s.counters["value"] = x;
    s.SetLabel(unit);
}

// For benchmarks registered with clock::manual: time f() alone and add it to this iteration's time.
template <class F>
void timed(state& s, F&& f) {
    const auto t0 = std::chrono::steady_clock::now();
    std::forward<F>(f)();
    s.SetIterationTime(std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
}

inline double min_of(const std::vector<double>& v) {
    return v.empty() ? 0.0 : *std::min_element(v.begin(), v.end());
}

enum class clock { wall, manual };

// Register a benchmark under its metric name, repeated `reps` times with the "min" aggregate.
// Times are wall-clock (some benchmarks run on many threads), or with clock::manual only the
// regions timed with timed(); in nanoseconds unless ->Unit() says otherwise.
template <class F>
auto* reg(const std::string& metric, F&& f, int reps = 5,
          clock c = clock::wall) {
    auto* b = benchmark::RegisterBenchmark(metric, std::forward<F>(f));
    if (c == clock::manual) {
        b->UseManualTime();
    } else {
        b->UseRealTime();
    }
    b->Unit(benchmark::kNanosecond);
    if (reps > 1) {
        b->Repetitions(reps)->ComputeStatistics("min", min_of)->ReportAggregatesOnly(true);
    }
    return b;
}

// Keep a value alive so the optimiser cannot drop the work that computed it.
template <class T>
inline void keep(T&& v) {
    benchmark::DoNotOptimize(v);
}

}  // namespace mmj_bench
