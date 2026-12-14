// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Checks iterator ordering against iteration order, across many blocks, splices,
// block reuse and (with a small MMJ_HIVE_SKIPFIELD_NUMBER_LIMIT) renumbering.
#include <cstdio>
#include <random>
#include <vector>
#include "hive/hive_skipfield.hpp"
template <class T>
int check(const char* name, unsigned seed) {
    using H = mmj::containers::detail::hive_skipfield<T>;
    std::mt19937 rng(seed);
    H h(mmj::containers::hive_limits{8, 16});
    int bad = 0;
    for (int round = 0; round < 40; ++round) {
        for (int i = 0; i < 200; ++i) h.insert(T(i));
        // churn: empty the front blocks (to reserved), refill (relinked at the
        // tail with new numbers), so numbers grow while few blocks are alive
        for (int c = 0; c < 30; ++c) {
            for (int i = 0; i < 48 && !h.empty(); ++i) h.erase(h.begin());
            for (int i = 0; i < 48; ++i) h.insert(T(i));
        }
        // erase a scattered share, sometimes whole blocks (moves them to reserved)
        for (auto it = h.begin(); it != h.end();) it = (rng() % 3 == 0) ? h.erase(it) : std::next(it);
        if (round % 5 == 4) {  // splice another hive in
            H x(mmj::containers::hive_limits{8, 16});
            for (int i = 0; i < 100; ++i) x.insert(T(i));
            h.splice(x);
        }
        std::vector<typename H::iterator> its;
        for (auto it = h.begin(); it != h.end(); ++it) its.push_back(it);
        its.push_back(h.end());
        for (int k = 0; k < 2000; ++k) {
            size_t i = rng() % its.size(), j = rng() % its.size();
            bool lt = its[i] < its[j], eq = its[i] == its[j], gt = its[i] > its[j];
            if (lt != (i < j) || eq != (i == j) || gt != (i > j)) ++bad;
        }
    }
    std::printf("%s: %s (%zu elements)\n", name, bad ? "FAIL" : "ok", h.size());
    return bad;
}
struct Twelve { int a, b, c; Twelve(int v = 0) : a(v), b(v), c(v) {} };
int main() {
    int bad = 0;
    for (unsigned s = 1; s <= 3; ++s)
        bad += check<int>("int", s) + check<long>("long", s) + check<Twelve>("Twelve", s);
    return bad != 0;
}
