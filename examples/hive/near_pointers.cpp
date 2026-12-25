// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// 32-bit "near" pointers into a hive: a mesh whose triangles refer to their vertices with
// 4-byte handles instead of 8-byte pointers.
//
// The idea
//
//   A large mesh holds many more references to vertices than vertices: each triangle names
//   three, and a structured grid has about two triangles per vertex, so six references per
//   vertex. With 8-byte pointers the references outweigh the vertices themselves.
//
//   All the hive's memory comes from one arena: a single region of at most 64 GiB with a
//   fixed BASE, handing out memory in 16-byte units. Any address in it is then
//   BASE + 16 * index for a 32-bit index (2^32 * 16 bytes = 64 GiB), so a pointer into the
//   arena fits in 4 bytes. near_ptr<T> below is that pointer, and near_allocator<T> hands
//   it out as its `pointer` type. hive<Vertex, near_allocator<Vertex>>::pointer is then
//   near_ptr<Vertex>, 4 bytes, and get_iterator() takes it directly, in constant time.
//
//   This is the real-mode MS-DOS segment register (a 16-byte "paragraph" number) used as a
//   near pointer with an implicit base, or the JVM's compressed object pointers.
//
// What else comes from the arena
//
//   The hive allocates more than elements. It rebinds the allocator
//   (allocator_traits::rebind_alloc) to its block header type and to its storage unit, and
//   asks for two allocations per block: the header, and one buffer for the slots with their
//   bitmaps (or skipfield) and markers. So every byte the hive uses is in the arena, and
//   every allocation must be 16-byte aligned: near_allocator rounds every request up to 16.
//
//   The links kept in memory between allocations (block list links, header to storage) are
//   stored as the allocator's pointer rebound to their target, near_ptr<group> and
//   near_ptr<unit>, so they shrink to 4 bytes too. Each targets the start of an allocation,
//   which is 16-byte aligned, so the 16-byte resolution can always represent it. Links
//   inside one block (the markers that lead from an element to its block) are self-relative
//   byte offsets and never use near_ptr. Iterators hold ordinary addresses, which is why
//   they stay 16 bytes: store near_ptrs, not iterators.
//
// Limits of 16-byte resolution
//
//   near_ptr<T> can only point at 16-byte boundaries, so the element type must be 16-byte
//   aligned with a size that is a multiple of 16 (a 16-byte vertex here). The check in
//   near_ptr aborts on any other address. That rules out hive::sort(), whose temporary
//   std::vectors of T* and size_type use the rebound allocator and step 8 bytes at a time.
//   (A coarser element, 32 or 64 bytes, works the same way with a larger arena.)
//
// What this program does
//
//   1. Builds a grid mesh of about N vertices (100M by default, `near_pointers <N>`), with
//      the vertex handles in grid order and two triangles per grid cell.
//   2. Cuts a round hole in the middle: drops the triangles that touch it, then erases its
//      vertices through their 4-byte handles, hive.erase(hive.get_iterator(handle)).
//   3. Inserts as many new vertices, which reuse the freed slots: the arena does not grow.
//   4. Checks that every remaining handle still refers to its vertex.
//
//   It does all of this twice: with near_allocator (4-byte handles) and with an ordinary
//   allocator (8-byte Vertex*), and prints the memory each uses and the time each pass takes.
#include <mmj/containers/hive.hpp>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

using namespace mmj::containers;

// ------------------------------------------------------------------ the arena
// One region, reserved once, whose start is the BASE of every near_ptr. A bump allocator:
// the hive keeps and reuses its own blocks, so freed memory is only counted, not reused.
struct near_arena {
    static constexpr std::size_t UNIT = 16;               // the pointer resolution
    static constexpr std::size_t MAX_BYTES = UNIT << 32;  // 64 GiB: a 32-bit index of units

    static inline std::byte* base = nullptr;
    static inline std::size_t size = 0;
    static inline std::size_t used = 0;  // bump offset from base, a multiple of UNIT
    static inline std::size_t live = 0;  // allocated and not yet freed

    // Reserve `bytes` of address space. Pages are only backed by memory when first written.
    static void create(std::size_t bytes) {
        bytes = std::min((bytes + 4095) & ~std::size_t(4095), MAX_BYTES);
#ifdef _WIN32
        void* m = ::VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (m == nullptr) {
            std::fprintf(stderr, "VirtualAlloc failed\n");
            std::abort();
        }
#else
        void* m = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (m == MAP_FAILED) {
            std::perror("mmap");
            std::abort();
        }
#endif
        base = static_cast<std::byte*>(m);
        size = bytes;
        used = UNIT;  // index 0 is never handed out, so it can mean null
        live = 0;
    }
    static void destroy() {
#ifdef _WIN32
        ::VirtualFree(base, 0, MEM_RELEASE);
#else
        ::munmap(base, size);
#endif
        base = nullptr;
    }

    static void* allocate(std::size_t bytes, std::size_t align) {
        // Every allocation starts on a unit boundary, so near_ptr can point at it: the hive's
        // block headers and storage buffers as well as its elements.
        align = std::max(align, UNIT);
        const std::size_t at = (used + align - 1) & ~(align - 1);
        const std::size_t rounded = (bytes + UNIT - 1) & ~(UNIT - 1);
        if (at + rounded > size) {
            std::fprintf(stderr, "near_arena: full (%zu bytes reserved)\n", size);
            std::abort();
        }
        used = at + rounded;
        live += rounded;
        return base + at;
    }
    static void deallocate(std::size_t bytes) noexcept { live -= (bytes + UNIT - 1) & ~(UNIT - 1); }
};

// ------------------------------------------------------------------ near_ptr<T>
// A 32-bit index of 16-byte units from near_arena::base. 0 is null.
template <class T>
class near_ptr {
    template <class>
    friend class near_ptr;
    std::uint32_t index_ = 0;

    static std::uint32_t encode(const volatile void* p) noexcept {
        if (p == nullptr) {
            return 0;
        }
        // Through integers: pointer arithmetic between unrelated objects is undefined.
        const std::uintptr_t offset = reinterpret_cast<std::uintptr_t>(p) -
                                      reinterpret_cast<std::uintptr_t>(near_arena::base);
        if (offset % near_arena::UNIT != 0 || offset == 0 || offset >= near_arena::size) {
            std::fprintf(stderr, "near_ptr: address not on a 16-byte boundary in the arena\n");
            std::abort();
        }
        return std::uint32_t(offset / near_arena::UNIT);
    }

public:
    using element_type = T;
    using difference_type = std::ptrdiff_t;
    using value_type = std::remove_cv_t<T>;
    using pointer = T*;
    using reference = std::add_lvalue_reference_t<T>;
    using iterator_category = std::random_access_iterator_tag;
    // How the hive gets near_ptr<group>, near_ptr<unit> and so on for its own links.
    template <class U>
    using rebind = near_ptr<U>;

    near_ptr() noexcept = default;
    near_ptr(std::nullptr_t) noexcept {}
    // Raw to near is explicit, as for any fancy pointer: the standard route is pointer_to.
    explicit near_ptr(T* p) noexcept : index_(encode(p)) {}
    // T* -> const T*, T* -> void*: implicit. The address is the same, so is the index.
    template <class U>
        requires std::is_convertible_v<U*, T*>
    near_ptr(const near_ptr<U>& o) noexcept : index_(o.index_) {}
    // void* -> T*: explicit (static_cast), as the allocator requirements ask.
    template <class U>
        requires(!std::is_convertible_v<U*, T*> && std::is_void_v<std::remove_cv_t<U>>)
    explicit near_ptr(const near_ptr<U>& o) noexcept : index_(o.index_) {}

    // BASE + 16 * index: one shift and one add.
    T* get() const noexcept {
        if (index_ == 0) {
            return nullptr;
        }
        return reinterpret_cast<T*>(near_arena::base + std::size_t(index_) * near_arena::UNIT);
    }
    std::uint32_t index() const noexcept { return index_; }

    T* operator->() const noexcept { return get(); }
    template <class U = T>
        requires(!std::is_void_v<U>)
    U& operator*() const noexcept {
        return *get();
    }
    template <class U = T>
        requires(!std::is_void_v<U>)
    U& operator[](std::ptrdiff_t i) const noexcept {
        return get()[i];
    }
    explicit operator bool() const noexcept { return index_ != 0; }

    template <class U = T>
        requires(!std::is_void_v<U>)
    static near_ptr pointer_to(U& r) noexcept {
        return near_ptr(std::addressof(r));
    }

    // Arithmetic in elements, through the address (aborts if it leaves a 16-byte boundary).
    near_ptr& operator+=(std::ptrdiff_t n) noexcept {
        index_ = encode(get() + n);
        return *this;
    }
    near_ptr& operator-=(std::ptrdiff_t n) noexcept { return *this += -n; }
    near_ptr& operator++() noexcept { return *this += 1; }
    near_ptr& operator--() noexcept { return *this -= 1; }
    near_ptr operator++(int) noexcept {
        near_ptr t = *this;
        ++*this;
        return t;
    }
    near_ptr operator--(int) noexcept {
        near_ptr t = *this;
        --*this;
        return t;
    }
    friend near_ptr operator+(near_ptr p, std::ptrdiff_t n) noexcept { return p += n; }
    friend near_ptr operator+(std::ptrdiff_t n, near_ptr p) noexcept { return p += n; }
    friend near_ptr operator-(near_ptr p, std::ptrdiff_t n) noexcept { return p -= n; }
    friend std::ptrdiff_t operator-(const near_ptr& a, const near_ptr& b) noexcept {
        return a.get() - b.get();
    }
    friend bool operator==(const near_ptr& a, const near_ptr& b) noexcept {
        return a.index_ == b.index_;
    }
    friend bool operator==(const near_ptr& a, std::nullptr_t) noexcept { return !a; }
    friend std::strong_ordering operator<=>(const near_ptr& a, const near_ptr& b) noexcept {
        return a.index_ <=> b.index_;  // same order as the addresses
    }
};

// ------------------------------------------------------------------ near_allocator<T>
// Stateless: there is one arena, so every near_allocator is equal.
template <class T>
struct near_allocator {
    using value_type = T;
    using pointer = near_ptr<T>;
    using const_pointer = near_ptr<const T>;
    using void_pointer = near_ptr<void>;
    using const_void_pointer = near_ptr<const void>;
    using size_type = std::size_t;
    using difference_type = std::ptrdiff_t;
    using is_always_equal = std::true_type;

    near_allocator() noexcept = default;
    template <class U>
    near_allocator(const near_allocator<U>&) noexcept {}

    // The hive never calls this with T = Vertex: it allocates only through the rebound
    // near_allocator<group> (block headers) and near_allocator<unit> (storage buffers).
    pointer allocate(std::size_t n) {
        return pointer(static_cast<T*>(near_arena::allocate(n * sizeof(T), alignof(T))));
    }
    void deallocate(pointer, std::size_t n) noexcept { near_arena::deallocate(n * sizeof(T)); }

    template <class U>
    friend bool operator==(const near_allocator&, const near_allocator<U>&) noexcept {
        return true;
    }
};

// ------------------------------------------------------------------ the comparison
// An ordinary allocator that counts its bytes, for the 8-byte-pointer version of the mesh.
inline std::size_t counted_live = 0;
template <class T>
struct counting_allocator {
    using value_type = T;
    counting_allocator() noexcept = default;
    template <class U>
    counting_allocator(const counting_allocator<U>&) noexcept {}
    T* allocate(std::size_t n) {
        counted_live += n * sizeof(T);
        return std::allocator<T>().allocate(n);
    }
    void deallocate(T* p, std::size_t n) noexcept {
        counted_live -= n * sizeof(T);
        std::allocator<T>().deallocate(p, n);
    }
    template <class U>
    friend bool operator==(const counting_allocator&, const counting_allocator<U>&) noexcept {
        return true;
    }
};

// ------------------------------------------------------------------ the mesh
struct alignas(16) Vertex {
    float x, y, z;
    std::uint32_t id;  // position in the grid, to check the handles at the end
};
static_assert(sizeof(Vertex) == 16);

template <template <class> class Alloc>
struct Mesh {
    using vertex_hive = hive<Vertex, Alloc<Vertex>>;
    using handle = typename vertex_hive::pointer;  // near_ptr<Vertex> or Vertex*
    struct Triangle {
        handle v[3];
    };

    vertex_hive vertices;
    std::vector<handle> grid;         // grid[i * side + j]: vertex (i, j), or null once erased
    std::vector<Triangle> triangles;  // two per grid cell
};

static_assert(sizeof(Mesh<near_allocator>::handle) == 4);
static_assert(sizeof(Mesh<near_allocator>::Triangle) == 12);
static_assert(sizeof(Mesh<counting_allocator>::Triangle) == 24);

struct Report {
    std::size_t hive_bytes = 0, grid_bytes = 0, triangle_bytes = 0;
    std::size_t erased = 0, triangles_left = 0;
    double build_s = 0, walk_s = 0, erase_s = 0;
    bool ok = true;
    std::size_t total() const { return hive_bytes + grid_bytes + triangle_bytes; }
};

using clock_type = std::chrono::steady_clock;
static double since(clock_type::time_point t) {
    return std::chrono::duration<double>(clock_type::now() - t).count();
}

// hive_bytes(): what the hive's allocator holds, block headers included.
template <template <class> class Alloc>
Report run(std::uint32_t side, std::size_t (*hive_bytes)()) {
    using M = Mesh<Alloc>;
    using handle = typename M::handle;
    Report r;
    M m;
    const std::size_t n = std::size_t(side) * side;

    // 1. Build. A handle is made from the element's address with pointer_to, the standard
    //    route from a reference to an allocator pointer (for Vertex*, it is &v).
    auto t = clock_type::now();
    m.grid.reserve(n);
    for (std::uint32_t i = 0; i < side; ++i) {
        for (std::uint32_t j = 0; j < side; ++j) {
            Vertex& v = *m.vertices.insert(Vertex{float(j), float(i), 0.0f, i * side + j});
            m.grid.push_back(std::pointer_traits<handle>::pointer_to(v));
        }
    }
    m.triangles.reserve(2 * std::size_t(side - 1) * (side - 1));
    for (std::uint32_t i = 0; i + 1 < side; ++i) {
        for (std::uint32_t j = 0; j + 1 < side; ++j) {
            const handle a = m.grid[i * side + j], b = m.grid[i * side + j + 1];
            const handle c = m.grid[(i + 1) * side + j], d = m.grid[(i + 1) * side + j + 1];
            m.triangles.push_back({{a, b, d}});
            m.triangles.push_back({{a, d, c}});
        }
    }
    r.build_s = since(t);
    r.hive_bytes = hive_bytes();
    r.grid_bytes = m.grid.capacity() * sizeof(handle);
    r.triangle_bytes = m.triangles.capacity() * sizeof(typename M::Triangle);

    // A pass over every triangle through its handles: the cost of decoding them.
    t = clock_type::now();
    double area = 0;
    for (const auto& tr : m.triangles) {
        const Vertex &p = *tr.v[0], &q = *tr.v[1], &s = *tr.v[2];
        area += 0.5 * std::fabs(double(q.x - p.x) * (s.y - p.y) - double(s.x - p.x) * (q.y - p.y));
    }
    r.walk_s = since(t);
    const double side1 = double(side - 1);
    r.ok &= std::fabs(area - side1 * side1) <= 1e-6 * side1 * side1;

    // 2. Cut a round hole in the middle. The triangles that touch it go first, while their
    //    handles still refer to live vertices; then the hole's vertices are erased through
    //    their handles. get_iterator() takes the allocator's pointer type, so a 4-byte
    //    near_ptr goes straight in.
    const float cx = float(side) / 2, cy = float(side) / 2, rad = float(side) / 4;
    auto in_hole = [&](const Vertex& v) {
        return (v.x - cx) * (v.x - cx) + (v.y - cy) * (v.y - cy) < rad * rad;
    };
    std::erase_if(m.triangles, [&](const typename M::Triangle& tr) {
        return in_hole(*tr.v[0]) || in_hole(*tr.v[1]) || in_hole(*tr.v[2]);
    });
    r.triangles_left = m.triangles.size();

    t = clock_type::now();
    for (handle& h : m.grid) {
        if (in_hole(*h)) {
            m.vertices.erase(m.vertices.get_iterator(h));
            h = nullptr;
            ++r.erased;
        }
    }
    r.erase_s = since(t);
    r.ok &= m.vertices.size() == n - r.erased;

    // 3. Refill: as many new vertices, which take the freed slots. Nothing is allocated.
    const std::size_t capacity = m.vertices.capacity(), before = hive_bytes();
    for (std::size_t k = 0; k < r.erased; ++k) {
        m.vertices.insert(Vertex{-1.0f, -1.0f, 0.0f, std::uint32_t(-1)});
    }
    r.ok &= m.vertices.capacity() == capacity && hive_bytes() == before;

    // 4. Every remaining handle still refers to its own vertex.
    for (std::size_t k = 0; k < n; ++k) {
        if (m.grid[k]) {
            r.ok &= m.grid[k]->id == k;
        }
    }
    for (const auto& tr : m.triangles) {
        for (const handle& h : tr.v) {
            r.ok &= !in_hole(*h) && m.grid[h->id] == h;
        }
    }
    return r;
}

static double gib(std::size_t b) {
    return double(b) / double(std::size_t(1) << 30);
}
static void print(const char* name, const Report& r) {
    std::printf("  %-22s %9.3f %9.3f %9.3f %9.3f   %6.2f s  %6.3f s  %6.3f s\n", name,
                gib(r.hive_bytes), gib(r.grid_bytes), gib(r.triangle_bytes), gib(r.total()),
                r.build_s, r.walk_s, r.erase_s);
}

int main(int argc, char** argv) {
    const std::size_t want = argc > 1 ? std::stoull(argv[1]) : 100'000'000;
    const auto side = std::uint32_t(std::max(2.0, std::floor(std::sqrt(double(want)))));
    const std::size_t n = std::size_t(side) * side;

    // Address space for the vertices with room for block overhead and growth. Only the
    // pages the hive writes are ever backed by memory.
    near_arena::create(n * sizeof(Vertex) * 2 + (std::size_t(64) << 20));
    // Not named `near`: <windows.h> defines near and far as empty macros (16-bit Windows).
    const Report compact = run<near_allocator>(side, [] { return near_arena::live; });
    std::printf("arena: %.3f GiB reserved at %p, %.3f GiB handed out\n", gib(near_arena::size),
                static_cast<void*>(near_arena::base), gib(near_arena::used));
    near_arena::destroy();
    const Report wide = run<counting_allocator>(side, [] { return counted_live; });

    std::printf(
        "%u x %u grid: %zu vertices, %zu triangles; hole of %zu vertices erased "
        "through their handles, %zu triangles left\n",
        side, side, n, 2 * std::size_t(side - 1) * (side - 1), compact.erased,
        compact.triangles_left);
    std::printf("handle: %zu bytes (near_ptr) vs %zu (Vertex*); iterator: %zu bytes either way\n",
                sizeof(Mesh<near_allocator>::handle), sizeof(Mesh<counting_allocator>::handle),
                sizeof(Mesh<near_allocator>::vertex_hive::iterator));
    std::printf("  %-22s %9s %9s %9s %9s   %8s  %8s  %8s\n", "GiB", "hive", "handles", "triangles",
                "total", "build", "walk", "erase");
    print("near_ptr (4 bytes)", compact);
    print("Vertex* (8 bytes)", wide);
    const std::size_t saved = wide.total() - compact.total();
    std::printf("saved: %.3f GiB, %.1f%% of the 8-byte version\n", gib(saved),
                100.0 * double(saved) / double(wide.total()));

    const bool ok = compact.ok && wide.ok && compact.erased == wide.erased;
    std::printf("%s\n", ok ? "all handles check out" : "FAILED");
    return ok ? 0 : 1;
}
