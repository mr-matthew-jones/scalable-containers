// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// mesh_refine: adaptive Delaunay refinement of a 2D triangle mesh, to 100M+ triangles.
//
// The workload a hive is designed for: elements that are created and destroyed constantly and
// that point at each other. Each triangle holds its three vertex indices and three pointers to
// its neighbours, and those pointers must stay valid while the mesh changes around them.
//
//   build      a G x G grid of squares, two triangles each, neighbours linked.
//   refine     passes over the mesh. Each pass collects the triangles larger than a size field
//              allows (finer near a circular feature) and splits each one at its centroid:
//              the triangle is erased through its pointer (get_iterator) and three new ones are
//              inserted, which refill the freed slots. Lawson edge flips then restore the
//              Delaunay property; a flip rewrites two triangles in place. This is incremental
//              Delaunay insertion, as in Delaunay refinement, without a point-location walk
//              because each new point lies inside the triangle being split. Passes halve the
//              size limit until the mesh reaches the target number of triangles.
//   validate   (untimed) Euler's formula, total area, every neighbour pointer has its
//              back-pointer, and the Delaunay empty-circle test across every edge.
//   traverse   one pass over all triangles computing area and a quality measure.
//   traverse_par  the same on all threads (oneTBB), where the container supports it.
//   walks      point location by visibility walks: from a random triangle, follow neighbour
//              pointers to the triangle holding a nearby random point. Pure pointer chasing.
//
// Usage: mesh_refine --container=hive_bitmap --n=100M [--grid=1000] [--walks=2M] [--seed=1]
// Containers: hive_bitmap hive_skipfield hive_simple plf_hive deque_freelist (not vector:
// the mesh keeps pointers). hive_simple and plf_hive find an element's block by searching, so
// erasing through a pointer costs time linear in the number of blocks; they refuse n > 4M
// unless --force is given.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "pools.hpp"
#include "workload_common.hpp"

namespace {

struct vec2 { double x, y; };

struct tri {
    std::uint32_t v[3];   // counter-clockwise vertex indices
    std::uint32_t mark;   // unused by the algorithm; keeps the layout a realistic 40 bytes
    tri* n[3];            // n[i] is the neighbour across the edge opposite v[i], or null
};
static_assert(sizeof(tri) == 40);

inline double orient(const vec2& a, const vec2& b, const vec2& c) {
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

// > 0 when d lies inside the circumcircle of the counter-clockwise triangle abc.
inline double in_circle(const vec2& a, const vec2& b, const vec2& c, const vec2& d) {
    const double adx = a.x - d.x, ady = a.y - d.y;
    const double bdx = b.x - d.x, bdy = b.y - d.y;
    const double cdx = c.x - d.x, cdy = c.y - d.y;
    const double ad = adx * adx + ady * ady, bd = bdx * bdx + bdy * bdy, cd = cdx * cdx + cdy * cdy;
    return adx * (bdy * cd - bd * cdy) - ady * (bdx * cd - bd * cdx) + ad * (bdx * cdy - bdy * cdx);
}

inline void replace_neighbour(tri* t, tri* from, tri* to) {
    if (!t) return;
    for (int k = 0; k < 3; ++k)
        if (t->n[k] == from) { t->n[k] = to; return; }
}

// Size field: the largest area allowed at (x, y) is limit * weight(x, y). The weight is 0.1 on
// a circle of radius 0.3 about the centre and rises to 1 at distance 0.2 from it, so the mesh is
// ten times finer near the feature, as near a silhouette or a detailed region.
inline double weight(double x, double y) {
    const double d = std::fabs(std::hypot(x - 0.5, y - 0.5) - 0.3);
    return 0.1 + 0.9 * std::min(1.0, d / 0.2);
}

template <class Pool>
struct mesh {
    Pool pool;
    std::vector<vec2> pts;
    std::vector<tri*> stack;
    std::uint64_t flips = 0, splits = 0;

    const vec2& P(std::uint32_t i) const { return pts[i]; }
    double area(const tri& t) const { return 0.5 * orient(P(t.v[0]), P(t.v[1]), P(t.v[2])); }

    tri* add(std::uint32_t a, std::uint32_t b, std::uint32_t c) {
        return pool.insert(tri{{a, b, c}, 0, {nullptr, nullptr, nullptr}});
    }

    void build_grid(std::uint32_t G) {
        const std::uint32_t W = G + 1;
        pts.reserve(std::size_t(W) * W);
        for (std::uint32_t j = 0; j < W; ++j)
            for (std::uint32_t i = 0; i < W; ++i) pts.push_back({double(i) / G, double(j) / G});
        std::vector<tri*> L(std::size_t(G) * G), U(std::size_t(G) * G);
        for (std::uint32_t j = 0; j < G; ++j)
            for (std::uint32_t i = 0; i < G; ++i) {
                const std::uint32_t a = j * W + i, b = a + 1, c = a + W + 1, d = a + W;
                L[std::size_t(j) * G + i] = add(a, b, c);   // lower right
                U[std::size_t(j) * G + i] = add(a, c, d);   // upper left
            }
        for (std::uint32_t j = 0; j < G; ++j)
            for (std::uint32_t i = 0; i < G; ++i) {
                tri* l = L[std::size_t(j) * G + i];
                tri* u = U[std::size_t(j) * G + i];
                l->n[0] = i + 1 < G ? U[std::size_t(j) * G + i + 1] : nullptr;   // right edge
                l->n[1] = u;                                                     // diagonal
                l->n[2] = j > 0 ? U[std::size_t(j - 1) * G + i] : nullptr;       // bottom edge
                u->n[0] = j + 1 < G ? L[std::size_t(j + 1) * G + i] : nullptr;   // top edge
                u->n[1] = i > 0 ? L[std::size_t(j) * G + i - 1] : nullptr;       // left edge
                u->n[2] = l;                                                     // diagonal
            }
    }

    // Splits t at its centroid, then restores the Delaunay property around the new point.
    void split(tri* t) {
        const std::uint32_t a = t->v[0], b = t->v[1], c = t->v[2];
        tri *na = t->n[0], *nb = t->n[1], *nc = t->n[2];
        const std::uint32_t p = std::uint32_t(pts.size());
        pts.push_back({(P(a).x + P(b).x + P(c).x) / 3, (P(a).y + P(b).y + P(c).y) / 3});
        pool.erase(t);                                 // through the pointer: get_iterator()
        tri* t0 = add(p, b, c);                        // the new point is v[0] of each
        tri* t1 = add(p, c, a);
        tri* t2 = add(p, a, b);
        *t0 = tri{{p, b, c}, 0, {na, t1, t2}};
        *t1 = tri{{p, c, a}, 0, {nb, t2, t0}};
        *t2 = tri{{p, a, b}, 0, {nc, t0, t1}};
        replace_neighbour(na, t, t0);
        replace_neighbour(nb, t, t1);
        replace_neighbour(nc, t, t2);
        ++splits;
        stack.push_back(t0);
        stack.push_back(t1);
        stack.push_back(t2);
        legalize();
    }

    // Lawson flips. Every triangle on the stack has the new point at v[0]; the edge to test is
    // the one opposite it.
    void legalize() {
        while (!stack.empty()) {
            tri* t = stack.back();
            stack.pop_back();
            tri* u = t->n[0];
            if (!u) continue;
            const int j = u->n[0] == t ? 0 : u->n[1] == t ? 1 : 2;
            const std::uint32_t p = t->v[0], q = t->v[1], r = t->v[2], d = u->v[j];
            if (in_circle(P(p), P(q), P(r), P(d)) <= 0) continue;
            tri *A = t->n[1], *B = t->n[2], *C = u->n[(j + 1) % 3], *D = u->n[(j + 2) % 3];
            *t = tri{{p, q, d}, 0, {C, u, B}};
            *u = tri{{p, d, r}, 0, {D, A, t}};
            replace_neighbour(C, u, t);
            replace_neighbour(A, t, u);
            ++flips;
            stack.push_back(t);
            stack.push_back(u);
        }
    }

    // One refinement pass; returns the number of splits.
    std::size_t refine_pass(double limit, std::size_t target, std::vector<tri*>& cand) {
        cand.clear();
        pool.for_each([&](tri& t) {
            const vec2 &a = P(t.v[0]), &b = P(t.v[1]), &c = P(t.v[2]);
            if (area(t) > limit * weight((a.x + b.x + c.x) / 3, (a.y + b.y + c.y) / 3)) cand.push_back(&t);
        });
        std::size_t done = 0;
        for (tri* t : cand) {
            if (pool.size() >= target) break;
            const vec2 &a = P(t->v[0]), &b = P(t->v[1]), &c = P(t->v[2]);   // flips may have changed it
            if (area(*t) > limit * weight((a.x + b.x + c.x) / 3, (a.y + b.y + c.y) / 3)) {
                split(t);
                ++done;
            }
        }
        return done;
    }

    std::uint64_t walk(tri* t, vec2 target, wl::rng& r) const {
        std::uint64_t steps = 0;
        for (;;) {
            const int k0 = int(r.below(3));            // a random first edge avoids cycles
            int k = 0;
            for (; k < 3; ++k) {
                const int e = (k0 + k) % 3;
                if (orient(P(t->v[(e + 1) % 3]), P(t->v[(e + 2) % 3]), target) < 0) {
                    if (!t->n[e]) return steps;         // outside the domain
                    t = t->n[e];
                    ++steps;
                    break;
                }
            }
            if (k == 3) return steps;                   // t contains target
        }
    }
};

template <class Pool>
void run(const wl::args& args) {
    using namespace wl;
    const std::uint64_t target = args.count("n", 10'000'000);
    const std::uint32_t G = std::uint32_t(args.count("grid", std::min<std::uint64_t>(1000, target / 40 > 0 ? std::uint64_t(std::sqrt(double(target) / 40)) : 1)));
    const std::uint64_t nwalks = args.count("walks", 2'000'000);
    const std::uint64_t seed = args.count("seed", 1);
    if constexpr (Pool::name == "hive_simple" || Pool::name == "plf_hive") {
        if (target > 4'000'000 && !args.flag("force")) {
            std::fprintf(stderr, "%s: erase through a pointer searches the blocks, so n > 4M takes hours; "
                                 "use --force to run anyway\n", Pool::name.data());
            std::exit(3);
        }
    }

    report rep("mesh_refine", std::string(Pool::name), target);
    rep.info("grid", double(G));
    auto m = std::make_unique<mesh<Pool>>();
    m->pts.reserve(target / 2 + std::size_t(G + 1) * (G + 1) + 16);

    timer t;
    m->build_grid(G);
    rep.metric("build_s", t.seconds(), "s");

    t.reset();
    std::vector<tri*> cand;
    double limit = 1.0 / (2.0 * G * G);
    int passes = 0;
    while (m->pool.size() < target) {
        limit *= 0.5;
        m->refine_pass(limit, target, cand);
        ++passes;
        WL_CHECK(passes < 200);
    }
    cand = {};
    const double refine_s = t.seconds();
    rep.metric("refine_s", refine_s, "s");
    rep.metric("refine_ns_per_split", refine_s * 1e9 / double(m->splits), "ns");
    rep.info("passes", double(passes));
    rep.info("splits", double(m->splits));
    rep.info("flips", double(m->flips));
    rep.info("triangles", double(m->pool.size()));
    rep.info("vertices", double(m->pts.size()));
    rep.metric("container_mb", double(g_alloc_now.load()) / 1048576.0, "MiB");
    rep.metric("container_bytes_per_tri", double(g_alloc_now.load()) / double(m->pool.size()), "B");

    // ---- Validate (untimed) ----
    {
        timer tv;
        std::uint64_t count = 0, asym = 0, nondelaunay = 0, inverted = 0, boundary_edges = 0;
        double total = 0;
        m->pool.for_each([&](tri& x) {
            ++count;
            const double a = m->area(x);
            total += a;
            if (a <= 0) ++inverted;
            for (int k = 0; k < 3; ++k) {
                tri* u = x.n[k];
                if (!u) { ++boundary_edges; continue; }
                if (u->n[0] != &x && u->n[1] != &x && u->n[2] != &x) { ++asym; continue; }
                const int j = u->n[0] == &x ? 0 : u->n[1] == &x ? 1 : 2;
                const vec2 &p = m->P(x.v[0]), &q = m->P(x.v[1]), &r = m->P(x.v[2]);
                double len2 = 0;
                for (auto [s, e] : {std::pair{&p, &q}, {&q, &r}, {&r, &p}})
                    len2 = std::max(len2, (s->x - e->x) * (s->x - e->x) + (s->y - e->y) * (s->y - e->y));
                if (in_circle(p, q, r, m->P(u->v[j])) > 1e-9 * len2 * len2) ++nondelaunay;
            }
        });
        const std::uint64_t V = m->pts.size(), h = 4ull * G;   // boundary vertices: the grid's edge
        WL_CHECK(count == m->pool.size());
        WL_CHECK(asym == 0);
        WL_CHECK(inverted == 0);
        WL_CHECK(boundary_edges == h);
        WL_CHECK(count == 2 * V - h - 2);                     // Euler's formula for a triangulation
        WL_CHECK(std::fabs(total - 1.0) < 1e-9);
        WL_CHECK(nondelaunay == 0);
        std::fprintf(stderr, "  validated in %.1f s: %llu triangles, %llu vertices, Delaunay\n",
                     tv.seconds(), (unsigned long long)count, (unsigned long long)V);
    }

    // ---- Traverse ----
    auto quality_pass = [&](auto&& for_each) {
        std::atomic<std::uint64_t> poor{0};
        for_each([&](tri& x) {
            const vec2 &p = m->P(x.v[0]), &q = m->P(x.v[1]), &r = m->P(x.v[2]);
            const double a = 0.5 * orient(p, q, r);
            const double l2 = (p.x - q.x) * (p.x - q.x) + (p.y - q.y) * (p.y - q.y) +
                              (q.x - r.x) * (q.x - r.x) + (q.y - r.y) * (q.y - r.y) +
                              (r.x - p.x) * (r.x - p.x) + (r.y - p.y) * (r.y - p.y);
            // 4*sqrt(3)*area / sum of squared edges: 1 for equilateral, 0 for degenerate.
            if (6.928203230275509 * a < 0.3 * l2) poor.fetch_add(1, std::memory_order_relaxed);
            x.mark = 1;
        });
        return poor.load();
    };
    t.reset();
    std::uint64_t poor = 0;
    {
        std::uint64_t local = 0;   // sequential: no atomics in the hot loop
        m->pool.for_each([&](tri& x) {
            const vec2 &p = m->P(x.v[0]), &q = m->P(x.v[1]), &r = m->P(x.v[2]);
            const double a = 0.5 * orient(p, q, r);
            const double l2 = (p.x - q.x) * (p.x - q.x) + (p.y - q.y) * (p.y - q.y) +
                              (q.x - r.x) * (q.x - r.x) + (q.y - r.y) * (q.y - r.y) +
                              (r.x - p.x) * (r.x - p.x) + (r.y - p.y) * (r.y - p.y);
            local += 6.928203230275509 * a < 0.3 * l2;
            x.mark = 1;
        });
        poor = local;
    }
    rep.metric("traverse_s", t.seconds(), "s");
    rep.info("poor_quality_tris", double(poor));
#ifdef WL_HAVE_TBB
    if constexpr (Pool::has_parallel) {
        t.reset();
        const std::uint64_t poor_par = quality_pass([&](auto&& f) { m->pool.parallel_for_each(f); });
        rep.metric("traverse_par_s", t.seconds(), "s");
        WL_CHECK(poor_par == poor);
    }
#else
    (void)quality_pass;
#endif

    // ---- Walks ----
    {
        std::vector<tri*> starts;
        const std::uint64_t stride = std::max<std::uint64_t>(1, m->pool.size() / std::max<std::uint64_t>(1, nwalks));
        std::uint64_t i = 0;
        m->pool.for_each([&](tri& x) { if (i++ % stride == 0 && starts.size() < nwalks) starts.push_back(&x); });
        rng r(seed);
        for (std::size_t k = starts.size(); k > 1; --k) std::swap(starts[k - 1], starts[r.below(std::uint32_t(k))]);
        t.reset();
        std::uint64_t steps = 0;
        for (tri* s : starts) {
            const vec2 &a = m->P(s->v[0]), &b = m->P(s->v[1]), &c = m->P(s->v[2]);
            const double reach = 20 * std::sqrt(m->area(*s));   // about 20 triangles away
            const double ang = r.uniform() * 6.283185307179586;
            vec2 goal{(a.x + b.x + c.x) / 3 + reach * std::cos(ang), (a.y + b.y + c.y) / 3 + reach * std::sin(ang)};
            goal.x = std::clamp(goal.x, 1e-9, 1 - 1e-9);
            goal.y = std::clamp(goal.y, 1e-9, 1 - 1e-9);
            steps += m->walk(s, goal, r);
        }
        const double ws = t.seconds();
        rep.metric("walks_s", ws, "s");
        rep.metric("walk_ns_per_step", ws * 1e9 / double(steps), "ns");
        rep.info("walks", double(starts.size()));
        rep.info("walk_steps", double(steps));
    }

    rep.memory();
    m.reset();
    rep.print();
}

}  // namespace

int main(int argc, char** argv) {
    wl::args args(argc, argv);
    const std::string c = args.str("container", "hive_bitmap");
    if (!wl::with_pool<tri, true>(c, [&]<class P>() { run<P>(args); })) {
        std::fprintf(stderr, "mesh_refine: unknown container '%s', or one without stable pointers\n", c.c_str());
        return 1;
    }
}
