// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Named benchmark results. metric("index_set.insert.sequential", 2.1, "ns") appends one JSON
// line to the file named by the environment variable MMJ_METRICS_FILE, if it is set.
// tools/bench/run_benchmarks.py merges those lines into benchmarks/results/metrics.json, and
// tools/bench/fill_docs.py copies the values into the docs. Metric names are stable: the
// docs refer to them, so rename one only together with the docs.
#pragma once
#include <cstdio>
#include <cstdlib>

namespace mmj_bench {
inline void metric(const char* id, double value, const char* unit) {
    static std::FILE* out = [] {
        const char* path = std::getenv("MMJ_METRICS_FILE");
        return path && *path ? std::fopen(path, "a") : nullptr;
    }();
    if (!out) return;
    std::fprintf(out, "{\"id\": \"%s\", \"value\": %.4g, \"unit\": \"%s\"}\n", id, value, unit);
    std::fflush(out);
}
}  // namespace mmj_bench
