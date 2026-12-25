// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Splitting a large hive evenly across threads, using its blocks.
//
// After many erasures a hive's blocks are unevenly full: some hold a few elements, others are
// packed. Giving each thread the same number of blocks then gives threads very different amounts
// of work, and the slowest thread sets the time. blocks() and each block's O(1) size() let a
// program balance by elements instead, in one pass over the blocks, without touching an element:
//
//   1. Gather the block views (h.blocks().size() of them, a few words each).
//   2. Walk them, adding up b.size(), and cut a new chunk each time the running total passes
//      the next multiple of h.size() / threads. Each chunk is a run of whole blocks.
//   3. Hand each chunk to a thread, which calls b.for_each(f) on its blocks.
//
// Cuts fall on block boundaries, so each chunk is within one block's size of the ideal: a few
// thousand elements out of millions. With std::hive's interface the only way to split by
// elements is a linear pass with std::next, and the pieces it produces cut through blocks.
//
// The program builds a hive of 100M elements (or argv[1]) whose occupancy varies smoothly from
// about 5% to 100% across the hive, then runs the same work twice on 10 threads (or argv[2]):
// split by equal block counts, then balanced by elements. It prints each split and how long
// each took.
#include <mmj/containers/hive.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <thread>
#include <vector>

using namespace mmj::containers;

struct particle {
    float x, y, vx, vy;
};
using block = hive_block<hive<particle>::iterator>;
using chunk = std::vector<block>;

// The work per element: a few steps of a damped spring, enough arithmetic to be compute bound.
void step(particle& p) {
    for (int i = 0; i < 32; ++i) {
        p.vx = 0.99f * p.vx - 0.01f * p.x;
        p.vy = 0.99f * p.vy - 0.01f * p.y;
        p.x += p.vx;
        p.y += p.vy;
    }
}

std::size_t elements(const chunk& c) {
    std::size_t n = 0;
    for (const block& b : c) n += b.size();
    return n;
}

// Equal numbers of blocks per thread: the naive split.
std::vector<chunk> split_by_blocks(const std::vector<block>& blocks, std::size_t threads) {
    std::vector<chunk> chunks(threads);
    for (std::size_t i = 0; i < blocks.size(); ++i)
        chunks[i * threads / blocks.size()].push_back(blocks[i]);
    return chunks;
}

// Runs of whole blocks with roughly equal numbers of elements: cut each time the running total
// passes the next multiple of total / threads. O(number of blocks), reading only b.size().
std::vector<chunk> split_by_elements(const std::vector<block>& blocks, std::size_t total,
                                     std::size_t threads) {
    std::vector<chunk> chunks(threads);
    std::size_t done = 0, k = 0;
    for (const block& b : blocks) {
        chunks[k].push_back(b);
        done += b.size();
        // Move on once this chunk reaches its share; the last chunk takes the rest.
        if (k + 1 < threads && done >= (k + 1) * total / threads) ++k;
    }
    return chunks;
}

// Runs each chunk on its own thread; returns the wall time and prints each thread's share.
double run(const char* name, const std::vector<chunk>& chunks, std::size_t total) {
    std::vector<double> secs(chunks.size());
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<std::thread> pool;
    for (std::size_t t = 0; t < chunks.size(); ++t) {
        pool.emplace_back([&, t] {
            const auto s = std::chrono::steady_clock::now();
            for (const block& b : chunks[t]) b.for_each(step);
            secs[t] = std::chrono::duration<double>(std::chrono::steady_clock::now() - s).count();
        });
    }
    for (std::thread& th : pool) th.join();
    const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();

    std::size_t most = 0, least = total;
    std::printf("\n%s\n  thread  blocks     elements   share   seconds\n", name);
    for (std::size_t t = 0; t < chunks.size(); ++t) {
        const std::size_t n = elements(chunks[t]);
        most = std::max(most, n);
        least = std::min(least, n);
        std::printf("  %6zu %7zu %12zu %6.1f%% %9.3f\n", t, chunks[t].size(), n,
                    100.0 * double(n) / double(total), secs[t]);
    }
    const double mean = double(total) / double(chunks.size());
    std::printf("  largest share / mean share: %.3f   (smallest %zu, largest %zu elements)\n",
                double(most) / mean, least, most);
    std::printf("  wall time: %.3f s\n", wall);
    return wall;
}

int main(int argc, char** argv) {
    const std::size_t n = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 100'000'000;
    const std::size_t threads = argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 10;

    // Fill, then erase so that occupancy varies across the hive: element i survives with a
    // probability that follows a slow wave from about 5% to 100% over the whole hive.
    hive<particle> h;
    h.reserve(n);
    for (std::size_t i = 0; i < n; ++i) h.insert(particle{float(i % 1000), 0.0f, 0.0f, 1.0f});
    std::mt19937_64 rng(1);
    std::uniform_real_distribution<double> u(0.0, 1.0);
    std::size_t i = 0;
    for (auto it = h.begin(); it != h.end(); ++i) {
        const double keep = 0.05 + 0.95 * 0.5 * (1.0 + std::sin(6.0 * 3.14159265358979 * double(i) / double(n)));
        it = u(rng) < keep ? std::next(it) : h.erase(it);
    }

    // Step 1: the block views, gathered in one pass over the blocks (no element is touched).
    std::vector<block> blocks;
    blocks.reserve(h.blocks().size());
    for (block b : h.blocks()) blocks.push_back(b);

    std::size_t emptiest = n, fullest = 0;
    for (const block& b : blocks) {
        emptiest = std::min(emptiest, b.size());
        fullest = std::max(fullest, b.size());
    }
    std::printf("%zu elements in %zu blocks, %zu to %zu elements per block; %zu threads\n",
                h.size(), blocks.size(), emptiest, fullest, threads);

    const double naive = run("Equal blocks per thread", split_by_blocks(blocks, threads), h.size());
    const double balanced =
        run("Balanced by elements", split_by_elements(blocks, h.size(), threads), h.size());
    std::printf("\nBalanced split: %.2fx the speed of the equal-blocks split\n", naive / balanced);
    // With fewer cores than threads the operating system shares the cores among the threads,
    // which hides most of the imbalance; with a core per thread the wall time follows the
    // largest share.
    if (const unsigned cores = std::thread::hardware_concurrency(); cores != 0 && cores < threads)
        std::printf("(Only %u cores for %zu threads, so the timings understate the difference.)\n",
                    cores, threads);
}
