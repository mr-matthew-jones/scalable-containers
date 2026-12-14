// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// workload_common.hpp: shared support for the large-scale workload benchmarks.
//
//   * Timer and phase timing.
//   * Memory: a counting allocator (exact bytes a container asks for, current and peak), and the
//     process's resident set (VmRSS) and high-water mark (VmHWM) from /proc on Linux.
//   * Command line: --key=value options.
//   * Output: one JSON object per run on stdout, and, when MMJ_METRICS_FILE is set, one
//     {"id", "value", "unit"} line per metric in that file, which the project's benchmark runner
//     (tools/bench/run_benchmarks.py --workloads) collects. Names are dotted like the other benchmarks' (group,
//     measurement, size, variant): "workloads.mesh_refine.refine_s.100M.hive_bitmap".
//
// Each run measures one container in its own process, so peak memory is that container's.
#ifndef MMJ_WORKLOAD_COMMON_HPP
#define MMJ_WORKLOAD_COMMON_HPP

#include <atomic>
#include <chrono>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace wl {

// ---- Time -------------------------------------------------------------------------------

using clock = std::chrono::steady_clock;

struct timer {
    clock::time_point t0 = clock::now();
    double seconds() const { return std::chrono::duration<double>(clock::now() - t0).count(); }
    void reset() { t0 = clock::now(); }
};

// ---- Memory -----------------------------------------------------------------------------

// Bytes currently and at most held through counting_allocator, over all containers using it.
inline std::atomic<std::int64_t> g_alloc_now{0};
inline std::atomic<std::int64_t> g_alloc_peak{0};

inline void note_alloc(std::int64_t n) {
    const std::int64_t now = g_alloc_now.fetch_add(n, std::memory_order_relaxed) + n;
    std::int64_t peak = g_alloc_peak.load(std::memory_order_relaxed);
    while (now > peak && !g_alloc_peak.compare_exchange_weak(peak, now, std::memory_order_relaxed)) {}
}

template <class T>
struct counting_allocator {
    using value_type = T;
    counting_allocator() = default;
    template <class U> counting_allocator(const counting_allocator<U>&) noexcept {}
    T* allocate(std::size_t n) {
        note_alloc(std::int64_t(n * sizeof(T)));
        return std::allocator<T>{}.allocate(n);
    }
    void deallocate(T* p, std::size_t n) noexcept {
        g_alloc_now.fetch_sub(std::int64_t(n * sizeof(T)), std::memory_order_relaxed);
        std::allocator<T>{}.deallocate(p, n);
    }
    template <class U> bool operator==(const counting_allocator<U>&) const noexcept { return true; }
};

// Reads a "Key:   123 kB" line of /proc/self/status, in bytes; 0 where unavailable.
inline std::int64_t proc_status_bytes(const char* key) {
    std::ifstream f("/proc/self/status");
    std::string line;
    const std::size_t klen = std::strlen(key);
    while (std::getline(f, line))
        if (line.compare(0, klen, key) == 0 && line.size() > klen && line[klen] == ':')
            return std::atoll(line.c_str() + klen + 1) * 1024;
    return 0;
}
inline std::int64_t rss_bytes() { return proc_status_bytes("VmRSS"); }
inline std::int64_t peak_rss_bytes() { return proc_status_bytes("VmHWM"); }

// Resets the peak (VmHWM) to the current RSS, so a later peak_rss_bytes() covers only what came
// after (Linux 4.0+). Returns false where that is not supported.
inline bool reset_peak_rss() {
    std::ofstream f("/proc/self/clear_refs");
    if (!f) return false;
    f << "5";
    f.flush();
    return bool(f);
}

// ---- Command line -----------------------------------------------------------------------

struct args {
    std::map<std::string, std::string> kv;
    args(int argc, char** argv) {
        for (int i = 1; i < argc; ++i) {
            std::string a = argv[i];
            if (a.rfind("--", 0) != 0) continue;
            const auto eq = a.find('=');
            if (eq == std::string::npos) kv[a.substr(2)] = "1";
            else kv[a.substr(2, eq - 2)] = a.substr(eq + 1);
        }
    }
    std::string str(const std::string& k, std::string d) const {
        auto it = kv.find(k);
        return it == kv.end() ? d : it->second;
    }
    // Accepts 100M, 1G, 250k, 1e8.
    std::uint64_t count(const std::string& k, std::uint64_t d) const {
        auto it = kv.find(k);
        if (it == kv.end()) return d;
        char* end = nullptr;
        double v = std::strtod(it->second.c_str(), &end);
        if (end && (*end == 'k' || *end == 'K')) v *= 1e3;
        if (end && (*end == 'm' || *end == 'M')) v *= 1e6;
        if (end && (*end == 'g' || *end == 'G' || *end == 'b' || *end == 'B')) v *= 1e9;
        return std::uint64_t(v);
    }
    double num(const std::string& k, double d) const {
        auto it = kv.find(k);
        return it == kv.end() ? d : std::strtod(it->second.c_str(), nullptr);
    }
    bool flag(const std::string& k) const { return kv.count(k) != 0; }
};

// "100M", "1G", "2.5M", "800k": the scale suffix used in metric names.
inline std::string scale_name(std::uint64_t n) {
    char buf[32];
    auto fmt = [&](double v, const char* s) {
        if (v == double(std::uint64_t(v))) std::snprintf(buf, sizeof buf, "%" PRIu64 "%s", std::uint64_t(v), s);
        else std::snprintf(buf, sizeof buf, "%.3g%s", v, s);
    };
    if (n >= 1'000'000'000 && n % 100'000'000 == 0) fmt(n / 1e9, "G");
    else if (n >= 1'000'000) fmt(double(n / 100'000) / 10.0, "M");
    else if (n >= 1'000) fmt(double(n / 100) / 10.0, "k");
    else fmt(double(n), "");
    return buf;
}

// ---- Output -----------------------------------------------------------------------------

// Collects metrics for one run and prints them as one JSON object:
//   {"workload": ..., "container": ..., "scale": ..., "metrics": {"<dotted name>": value, ...},
//    "units": {...}, "info": {...}}
// Metric names are workloads.<workload>.<metric>.<scale>.<container>, so results from several
// runs merge into one flat map.
class report {
public:
    report(std::string workload, std::string container, std::uint64_t scale)
        : workload_(std::move(workload)), container_(std::move(container)), scale_(scale_name(scale)) {}

    void metric(const std::string& name, double value, const std::string& unit) {
        const std::string full = "workloads." + workload_ + "." + name + "." + scale_ + "." + container_;
        metrics_.emplace_back(full, value);
        // The project's benchmark runner collects {"id", "value", "unit"} lines from the file
        // named by MMJ_METRICS_FILE (see tools/bench/run_benchmarks.py).
        static std::FILE* out = [] {
            const char* path = std::getenv("MMJ_METRICS_FILE");
            return path && *path ? std::fopen(path, "a") : nullptr;
        }();
        if (out) {
            std::fprintf(out, "{\"id\": \"%s\", \"value\": %.4g, \"unit\": \"%s\"}\n", full.c_str(), value, unit.c_str());
            std::fflush(out);
        }
        units_[name] = unit;
        std::fprintf(stderr, "  %-28s %14.4f %s\n", name.c_str(), value, unit.c_str());
    }
    void info(const std::string& k, const std::string& v) { info_.emplace_back(k, v); }
    void info(const std::string& k, double v) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "%.17g", v);
        info_.emplace_back(k, buf);
    }

    // Adds the process-wide memory figures: container bytes (counting allocator) and RSS.
    void memory(const char* prefix = "") {
        const std::string p = prefix;
        metric(p + "alloc_peak_mb", double(g_alloc_peak.load()) / 1048576.0, "MiB");
        metric(p + "peak_rss_mb", double(peak_rss_bytes()) / 1048576.0, "MiB");
    }

    void print(std::FILE* out = stdout) const {
        std::fprintf(out, "{\"workload\": \"%s\", \"container\": \"%s\", \"scale\": \"%s\", \"metrics\": {",
                     workload_.c_str(), container_.c_str(), scale_.c_str());
        for (std::size_t i = 0; i < metrics_.size(); ++i)
            std::fprintf(out, "%s\"%s\": %.6g", i ? ", " : "", metrics_[i].first.c_str(), metrics_[i].second);
        std::fprintf(out, "}, \"units\": {");
        bool first = true;
        for (auto& [k, u] : units_) {
            std::fprintf(out, "%s\"%s\": \"%s\"", first ? "" : ", ", k.c_str(), u.c_str());
            first = false;
        }
        std::fprintf(out, "}, \"info\": {");
        for (std::size_t i = 0; i < info_.size(); ++i)
            std::fprintf(out, "%s\"%s\": \"%s\"", i ? ", " : "", info_[i].first.c_str(), info_[i].second.c_str());
        std::fprintf(out, "}}\n");
        std::fflush(out);
    }

private:
    std::string workload_, container_, scale_;
    std::vector<std::pair<std::string, double>> metrics_;
    std::map<std::string, std::string> units_;
    std::vector<std::pair<std::string, std::string>> info_;
};

// Aborts with a message when a correctness check fails, even in release builds: a benchmark
// whose result is wrong must not report a time.
#define WL_CHECK(cond)                                                                          \
    do {                                                                                        \
        if (!(cond)) {                                                                          \
            std::fprintf(stderr, "CHECK failed: %s (%s:%d)\n", #cond, __FILE__, __LINE__);      \
            std::exit(2);                                                                       \
        }                                                                                       \
    } while (0)

// Small fast PRNG (splitmix64), so every container sees the same random sequence.
struct rng {
    std::uint64_t s;
    explicit rng(std::uint64_t seed) : s(seed) {}
    std::uint64_t next() {
        std::uint64_t z = (s += 0x9e3779b97f4a7c15ull);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        return z ^ (z >> 31);
    }
    double uniform() { return double(next() >> 11) * 0x1.0p-53; }                 // [0, 1)
    std::uint32_t below(std::uint32_t n) { return std::uint32_t(((next() >> 32) * n) >> 32); }   // [0, n)
};

}  // namespace wl

#endif  // MMJ_WORKLOAD_COMMON_HPP
