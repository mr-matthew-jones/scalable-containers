// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// particles: a particle system at a steady 100M+ particles, with spawn and death every frame.
//
// Each frame:
//   update    integrate every particle (gravity, a bounce at the floor) and age it.
//   cull      erase the particles whose life has run out (about 2% a frame), with erase_if.
//   spawn     emit as many new ones as died, so the population stays level. A hive puts them
//             into the freed slots; a vector appends them after compacting.
//   render    a read-only pass: bounding box and kinetic energy, as a renderer's culling or
//             bucketing pass would read the particles.
// and, where oneTBB is available, update_par: the update on all threads.
//
// Tracked particles: --tracked=K (default 1M) particles are followed by pointer from outside the
// container, as an effect or a camera follows particles. Every frame the workload reads them
// through their pointers and, when one dies, re-targets the handle to a newly spawned particle.
// So this needs stable pointers, and vector, which moves its elements, is run with --tracked=0:
// it is the lower bound for a container that does not keep pointers valid.
//
// Usage: particles --container=hive_bitmap --n=100M [--frames=30] [--tracked=1M] [--seed=1]
// Containers: hive_bitmap hive_skipfield hive_simple plf_hive deque_freelist vector.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "pools.hpp"
#include "workload_common.hpp"

namespace {

struct particle {
    float px, py, pz;
    float vx, vy, vz;
    float life;          // seconds left
    std::uint32_t id;    // never reused, so a handle can tell its particle was replaced
};
static_assert(sizeof(particle) == 32);

struct emitter {
    std::uint64_t next_id = 0;
    wl::rng r;
    explicit emitter(std::uint64_t seed) : r(seed) {}
    particle make() {
        // A ring of 64 fountains; speed and direction vary, life is 0.2 to 1.0 s.
        const std::uint32_t k = r.below(64);
        const float ang = float(k) * 0.0981748f;   // 2 pi / 64
        const float s = float(r.uniform()) * 2 + 4;
        return particle{std::cos(ang) * 10, 0, std::sin(ang) * 10,
                        float(r.uniform() - 0.5) * s, s * 2, float(r.uniform() - 0.5) * s,
                        0.2f + 0.8f * float(r.uniform()), std::uint32_t(next_id++)};
    }
};

template <class Pool>
void run(const wl::args& args) {
    using namespace wl;
    const std::uint64_t n = args.count("n", 10'000'000);
    const int frames = int(args.count("frames", 30));
    const std::uint64_t seed = args.count("seed", 1);
    std::uint64_t tracked = args.count("tracked", 1'000'000);
    if constexpr (!Pool::stable) tracked = 0;
    tracked = std::min(tracked, n);

    report rep("particles", std::string(Pool::name), n);
    rep.info("frames", double(frames));
    rep.info("tracked", double(tracked));

    auto pool = std::make_unique<Pool>();
    emitter em(seed);
    std::vector<particle*> handles(tracked);
    std::vector<std::uint32_t> handle_id(tracked);

    timer t;
    for (std::uint64_t i = 0; i < n; ++i) {
        particle p = em.make();
        p.life = float(em.r.uniform());          // staggered ages, so deaths are spread out
        particle* q = pool->insert(p);
        if (i < tracked) { handles[i] = q; handle_id[i] = q->id; }
    }
    rep.metric("fill_s", t.seconds(), "s");

    const float dt = 1.0f / 60;
    int seq_frames = 0, par_frames = 0;
    double update_s = 0, update_par_s = 0, cull_s = 0, spawn_s = 0, render_s = 0, track_s = 0;
    std::uint64_t died_total = 0, retargeted = 0;
    double energy_check = 0;
    // A handle whose particle died must be re-targeted before the slot is reused. Deaths are
    // found in the cull: the predicate marks the tracked ones by id, which the handle remembers.
    std::vector<std::uint8_t> dead_tracked(tracked);
    for (int f = 0; f < frames; ++f) {
        auto integrate = [dt](particle& p) {
            p.vy -= 9.81f * dt;
            p.px += p.vx * dt;
            p.py += p.vy * dt;
            p.pz += p.vz * dt;
            if (p.py < 0) { p.py = -p.py; p.vy = -0.6f * p.vy; }
            p.life -= dt;
        };
#ifdef WL_HAVE_TBB
        if constexpr (Pool::has_parallel) {
            // The parallel update replaces the sequential one on even frames, so both are timed on
            // the same population and the simulation stays identical across containers.
            if (f % 2 == 0) {
                t.reset();
                pool->parallel_for_each(integrate);
                update_par_s += t.seconds();
                ++par_frames;
            } else {
                t.reset();
                pool->for_each(integrate);
                update_s += t.seconds();
                ++seq_frames;
            }
        } else
#endif
        {
            t.reset();
            pool->for_each(integrate);
            update_s += t.seconds();
            ++seq_frames;
        }

        // Tracked particles: read each through its pointer (a renderer following them).
        t.reset();
        for (std::uint64_t k = 0; k < tracked; ++k) {
            const particle& p = *handles[k];
            WL_CHECK(p.id == handle_id[k]);
            dead_tracked[k] = p.life <= 0;
        }
        track_s += t.seconds();

        t.reset();
        const std::size_t died = pool->erase_if([](const particle& p) { return p.life <= 0; });
        cull_s += t.seconds();
        died_total += died;

        t.reset();
        std::size_t k = 0;
        for (std::size_t i = 0; i < died; ++i) {
            particle* q = pool->insert(em.make());
            // Re-target dead handles to new particles (cheap: dead_tracked is scanned once).
            while (k < tracked && !dead_tracked[k]) ++k;
            if (k < tracked) { handles[k] = q; handle_id[k] = q->id; dead_tracked[k] = 0; ++retargeted; ++k; }
        }
        spawn_s += t.seconds();
        WL_CHECK(pool->size() == n);

        t.reset();
        float lo = 1e30f, hi = -1e30f;
        double energy = 0;
        pool->for_each([&](const particle& p) {
            lo = std::min(lo, p.py);
            hi = std::max(hi, p.py);
            energy += double(p.vx * p.vx + p.vy * p.vy + p.vz * p.vz);
        });
        render_s += t.seconds();
        energy_check += energy + lo + hi;
    }
    const double fs = frames;
    if (seq_frames) rep.metric("update_ms_per_frame", update_s * 1e3 / seq_frames, "ms");
    if (par_frames) rep.metric("update_par_ms_per_frame", update_par_s * 1e3 / par_frames, "ms");
    rep.metric("cull_ms_per_frame", cull_s * 1e3 / fs, "ms");
    rep.metric("spawn_ms_per_frame", spawn_s * 1e3 / fs, "ms");
    rep.metric("render_ms_per_frame", render_s * 1e3 / fs, "ms");
    if (tracked) rep.metric("track_ms_per_frame", track_s * 1e3 / fs, "ms");
    rep.info("died_per_frame", double(died_total) / fs);
    rep.info("retargeted", double(retargeted));
    rep.info("checksum", energy_check);
    rep.metric("container_mb", double(g_alloc_now.load()) / 1048576.0, "MiB");
    rep.metric("container_bytes_per_particle", double(g_alloc_now.load()) / double(n), "B");
    rep.memory();
    rep.print();
}

}  // namespace

int main(int argc, char** argv) {
    wl::args args(argc, argv);
    const std::string c = args.str("container", "hive_bitmap");
    if (!wl::with_pool<particle, false>(c, [&]<class P>() { run<P>(args); })) {
        std::fprintf(stderr, "particles: unknown container '%s'\n", c.c_str());
        return 1;
    }
}
