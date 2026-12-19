// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Delaunay triangulation by the Bowyer-Watson algorithm, with the triangles in a hive.
//
// A triangulation of a set of points is Delaunay when no point lies inside the circle through
// the corners of any triangle (its circumcircle). Bowyer and Watson build one point at a time:
//
//   1. Start with one huge "super triangle" that contains every point.
//   2. For each new point p, find the triangles whose circumcircle contains p. They form a
//      connected hole around p (the cavity). Walk to the triangle under p along neighbour
//      links, then spread out from it to its neighbours.
//   3. Replace the cavity with a fan of new triangles, each joining p to one edge of the
//      cavity's boundary, and link the new triangles to their neighbours.
//   4. At the end, remove the triangles that touch a corner of the super triangle.
//
// Each triangle points at its three neighbours, so the triangles must stay where they are
// while others come and go: that is what a hive guarantees. Erased triangles leave free slots,
// and the next new triangles refill them, so memory stays compact. And a hive can turn a
// pointer back into an iterator in constant time (get_iterator), so a triangle can be erased
// through the pointers that the neighbour links already hold.
//
// The geometry uses plain doubles, which is fine for random points; production code would use
// robust predicates (exact orientation and in-circle tests).
#include "hive/hive.hpp"
#include <cmath>
#include <cstdio>
#include <random>
#include <unordered_map>
#include <vector>

using namespace mmj::containers;

struct Point { double x, y; };

struct Triangle {
    int v[3];                // corners, as indices into the points, counter-clockwise
    Triangle* nb[3];         // nb[i] is the neighbour across the edge opposite v[i], or null
    bool inCavity = false;
};

// > 0 when a, b, c turn counter-clockwise (c is left of the line a -> b).
double orient(Point a, Point b, Point c) {
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

// True when p is strictly inside the circumcircle of the counter-clockwise triangle a, b, c.
bool in_circle(Point a, Point b, Point c, Point p) {
    const double ax = a.x - p.x, ay = a.y - p.y, bx = b.x - p.x, by = b.y - p.y;
    const double cx = c.x - p.x, cy = c.y - p.y;
    return (ax * ax + ay * ay) * (bx * cy - cx * by) - (bx * bx + by * by) * (ax * cy - cx * ay) +
           (cx * cx + cy * cy) * (ax * by - bx * ay) > 0;
}

class Delaunay {
public:
    using Triangles = hive<Triangle, hive_layout::bitmap>;

    // Triangulates the points. Room for three more points is used for the super triangle.
    explicit Delaunay(std::vector<Point> points) : points_(std::move(points)) {
        const int n = int(points_.size());
        points_.push_back({-1e3, -1e3});                        // 1. a super triangle far around
        points_.push_back({+1e3, -1e3});                        //    the unit square
        points_.push_back({0, +1e3});
        last_ = &*triangles_.insert(Triangle{{n, n + 1, n + 2}, {nullptr, nullptr, nullptr}});

        for (int p = 0; p < n; ++p)
            insert(p);

        // 4. Drop the triangles that touch the super triangle, and the links to them.
        auto touchesSuper = [n](const Triangle& t) { return t.v[0] >= n || t.v[1] >= n || t.v[2] >= n; };
        for (Triangle& t : triangles_)
            for (Triangle*& nb : t.nb)
                if (nb && touchesSuper(*nb)) nb = nullptr;
        erase_if(triangles_, touchesSuper);
        points_.resize(n);
    }

    const Triangles& triangles() const { return triangles_; }
    const std::vector<Point>& points() const { return points_; }

private:
    Point at(int v) const { return points_[v]; }
    bool in_circumcircle(const Triangle& t, Point p) const {
        return in_circle(at(t.v[0]), at(t.v[1]), at(t.v[2]), p);
    }

    // Walks from the last new triangle towards p, crossing any edge that p lies beyond.
    Triangle* locate(Point p) const {
        Triangle* t = last_;
        for (int i = 0; i < 3;)
            if (orient(at(t->v[(i + 1) % 3]), at(t->v[(i + 2) % 3]), p) < 0) {
                t = t->nb[i];                                // p is on the far side of edge i
                i = 0;
            } else {
                ++i;
            }
        return t;
    }

    void insert(int p) {
        const Point pt = at(p);

        // 2. The cavity: spread from the triangle under p to neighbours whose circle holds p.
        std::vector<Triangle*> cavity{locate(pt)};
        cavity[0]->inCavity = true;
        for (std::size_t k = 0; k < cavity.size(); ++k)
            for (Triangle* nb : cavity[k]->nb)
                if (nb && !nb->inCavity && in_circumcircle(*nb, pt)) {
                    nb->inCavity = true;
                    cavity.push_back(nb);
                }

        // 3. One new triangle (p, a, b) for each boundary edge a -> b of the cavity. Its outer
        //    neighbour is the one the old triangle had across that edge.
        std::unordered_map<int, Triangle*> startingAt;      // new triangle by its corner a
        for (Triangle* old : cavity)
            for (int i = 0; i < 3; ++i) {
                Triangle* outside = old->nb[i];
                if (outside && outside->inCavity) continue;  // an inner edge, not the boundary
                const int a = old->v[(i + 1) % 3], b = old->v[(i + 2) % 3];
                Triangle* t = &*triangles_.insert(Triangle{{p, a, b}, {outside, nullptr, nullptr}});
                if (outside)                                 // point the outside back at t
                    for (Triangle*& back : outside->nb)
                        if (back == old) back = t;
                startingAt[a] = t;
            }
        // The fan goes around p: the triangle (p, a, b) and the one starting at b share edge p-b.
        for (auto [a, t] : startingAt) {
            Triangle* next = startingAt.at(t->v[2]);
            t->nb[1] = next;                                 // across p-b, opposite corner a
            next->nb[2] = t;                                 // across p-a of `next`
        }

        // Erase the cavity through the pointers we hold: get_iterator() is O(1).
        for (Triangle* old : cavity)
            triangles_.erase(triangles_.get_iterator(old));
        last_ = startingAt.begin()->second;
    }

    std::vector<Point> points_;
    Triangles triangles_;
    Triangle* last_ = nullptr;
};

int main() {
    // The four corners of the unit square, and random points well inside it. (A point very
    // close to an edge of the square would need a triangle with a vast circumcircle, one that
    // reaches the super triangle's corners; that triangle would then be missing. A super
    // triangle further out, or the special rules some implementations add, avoid that.)
    std::vector<Point> points{{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    std::mt19937 rng(7);
    auto coordinate = [&] { return 0.05 + 0.9 * (rng() % 1'000'000) / 1e6; };
    while (points.size() < 2000)
        points.push_back({coordinate(), coordinate()});

    const Delaunay mesh(points);
    const auto& tris = mesh.triangles();
    const auto& pts = mesh.points();

    // Check the result. The triangles must cover the square exactly once, and no point may be
    // inside any triangle's circumcircle (the Delaunay property).
    double area = 0;
    int nonDelaunay = 0;
    for (const Triangle& t : tris) {
        const Point a = pts[t.v[0]], b = pts[t.v[1]], c = pts[t.v[2]];
        area += orient(a, b, c) / 2;
        for (const Point& p : pts)
            nonDelaunay += in_circle(a, b, c, p);
    }
    std::printf("%zu points, %zu triangles, total area %.9f, non-Delaunay %d\n",
                pts.size(), tris.size(), area, nonDelaunay);

    // The known answer: n points whose convex hull has 4 corners (and no other point on the
    // hull) make 2n - 6 triangles, of total area 1. (This example is also a test.)
    const bool ok = tris.size() == 2 * pts.size() - 6 && std::abs(area - 1) < 1e-9 && nonDelaunay == 0;
    std::printf("%s\n", ok ? "correct" : "wrong");
    return ok ? 0 : 1;
}
