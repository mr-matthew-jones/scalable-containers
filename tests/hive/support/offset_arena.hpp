// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
//
// offset_arena.hpp — a fancy-pointer allocator for testing the hives
// (namespace mmj_test). Not part of the library.
//
// offset_ptr<T>
//   A self-relative pointer, in the style of boost::interprocess::offset_ptr:
//   it stores the distance from its own address to its target, so it stays
//   valid when the memory holding both is moved as a whole.
//
// arena
//   One page-aligned region with a bump allocator and a header at its start,
//   which also records the arena's "root" object (here, a hive). Moving the
//   whole arena models what a fancy-pointer allocator is for:
//     relocate(h)       copy to a new address and revoke the old one, as a
//                       second process mapping the same shared memory sees it;
//     save(h, file) and load(file)
//                       write the used bytes to a file and read them back
//                       somewhere else: binary serialisation with no
//                       per-element work.
//   The old copy is made inaccessible, so a raw pointer kept across a move
//   faults at once instead of quietly reading stale memory.
//
// arena_allocator<T>
//   pointer = offset_ptr<T>. It refers to its arena through an offset_ptr,
//   so the allocator, and a hive holding it, can live inside the arena.
#ifndef MMJ_TEST_OFFSET_ARENA_HPP
#define MMJ_TEST_OFFSET_ARENA_HPP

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

#include <compare>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <memory>
#include <type_traits>

namespace mmj_test {

template <class T>
class offset_ptr {
    // 1 means null (as in Boost): 0 would be "points at itself".
    std::ptrdiff_t offset_ = 1;

    // Through integers, as boost::interprocess::offset_ptr does: pointer
    // arithmetic from `this` to an unrelated object is undefined, and GCC at
    // -O2 does exploit it.
    void set(const volatile void* p) noexcept {
        if (p == nullptr) {
            offset_ = 1;
        } else {
            offset_ = std::ptrdiff_t(reinterpret_cast<std::uintptr_t>(p) -
                                  reinterpret_cast<std::uintptr_t>(this));
        }
    }

public:
    using element_type = T;
    using difference_type = std::ptrdiff_t;
    using value_type = std::remove_cv_t<T>;
    using pointer = T*;
    using reference = std::add_lvalue_reference_t<T>;
    using iterator_category = std::random_access_iterator_tag;
    template <class U>
    using rebind = offset_ptr<U>;

    offset_ptr() noexcept = default;
    offset_ptr(std::nullptr_t) noexcept {}
    // Raw to fancy is explicit, so a container cannot convert by accident:
    // the standard route is pointer_traits::pointer_to.
    explicit offset_ptr(T* p) noexcept { set(p); }
    offset_ptr(const offset_ptr& o) noexcept { set(o.get()); }
    offset_ptr& operator=(const offset_ptr& o) noexcept {
        set(o.get());
        return *this;
    }
    offset_ptr& operator=(std::nullptr_t) noexcept {
        offset_ = 1;
        return *this;
    }
    // T* -> const T*, T* -> void*: implicit, as for raw pointers.
    template <class U>
        requires std::is_convertible_v<U*, T*>
    offset_ptr(const offset_ptr<U>& o) noexcept {
        set(o.get());
    }
    // void* -> T*: explicit (static_cast), as the allocator requirements ask.
    template <class U>
        requires(!std::is_convertible_v<U*, T*> && std::is_void_v<std::remove_cv_t<U>>)
    explicit offset_ptr(const offset_ptr<U>& o) noexcept {
        set(static_cast<T*>(o.get()));
    }

    T* get() const noexcept {
        if (offset_ == 1) {
            return nullptr;
        }
        return reinterpret_cast<T*>(reinterpret_cast<std::uintptr_t>(this) + std::uintptr_t(offset_));
    }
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
    explicit operator bool() const noexcept { return offset_ != 1; }

    template <class U = T>
        requires(!std::is_void_v<U>)
    static offset_ptr pointer_to(U& r) noexcept {
        return offset_ptr(std::addressof(r));
    }

    offset_ptr& operator+=(std::ptrdiff_t n) noexcept {
        set(get() + n);
        return *this;
    }
    offset_ptr& operator-=(std::ptrdiff_t n) noexcept {
        set(get() - n);
        return *this;
    }
    offset_ptr& operator++() noexcept { return *this += 1; }
    offset_ptr& operator--() noexcept { return *this -= 1; }
    offset_ptr operator++(int) noexcept {
        offset_ptr t = *this;
        ++*this;
        return t;
    }
    offset_ptr operator--(int) noexcept {
        offset_ptr t = *this;
        --*this;
        return t;
    }
    friend offset_ptr operator+(offset_ptr p, std::ptrdiff_t n) noexcept { return p += n; }
    friend offset_ptr operator+(std::ptrdiff_t n, offset_ptr p) noexcept { return p += n; }
    friend offset_ptr operator-(offset_ptr p, std::ptrdiff_t n) noexcept { return p -= n; }
    friend std::ptrdiff_t operator-(const offset_ptr& a, const offset_ptr& b) noexcept {
        return a.get() - b.get();
    }
    friend bool operator==(const offset_ptr& a, const offset_ptr& b) noexcept {
        return a.get() == b.get();
    }
    friend bool operator==(const offset_ptr& a, std::nullptr_t) noexcept { return !a; }
    friend std::strong_ordering operator<=>(const offset_ptr& a, const offset_ptr& b) noexcept {
        return std::compare_three_way()(a.get(), b.get());
    }
};

// ------------------------------------------------------------------ arena
struct arena {
    static constexpr std::size_t PAGE = 4096;
    // relocate() and load() move the arena by a distance that is a multiple
    // of a page but not of anything larger (4096 more than a multiple of
    // 65536): the worst a page-aligned mapping can do, so a hive that relied
    // on a marker spacing above the page size would fail.
    static constexpr std::size_t MOVE_SPAN = 65536;

    // Lives at the start of the region, so it moves with it.
    struct header {
        std::size_t size;  // bytes in the region
        std::size_t used;  // bump pointer, as an offset from the header
        std::size_t root;  // offset of the root object (0: none)
        long live_bytes;   // allocated and not yet deallocated
        long allocations;
    };

    static void* map(std::size_t bytes) {
#ifdef _WIN32
        void* m = ::VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (m == nullptr) {
            std::fprintf(stderr, "VirtualAlloc failed\n");
            std::abort();
        }
#else
        void* m =
            ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (m == MAP_FAILED) {
            std::perror("mmap");
            std::abort();
        }
#endif
        return m;
    }
    // Make the old copy inaccessible (it is never unmapped: tests are short).
    static void revoke(void* m, std::size_t bytes) {
#ifdef _WIN32
        DWORD old;
        ::VirtualProtect(m, bytes, PAGE_NOACCESS, &old);
#else
        ::mprotect(m, bytes, PROT_NONE);
#endif
    }

    static header* create(std::size_t bytes) {
        return ::new (map(bytes)) header{bytes, sizeof(header), 0, 0, 0};
    }
    // Unmap an arena made by create() (the benchmarks make many; the tests never need this).
    static void destroy(header* h) {
#ifdef _WIN32
        ::VirtualFree(h, 0, MEM_RELEASE);
#else
        ::munmap(h, h->size);
#endif
    }

    // A fresh region for a copy of `old`, placed so that it lies `skew` bytes
    // past a page boundary and the move from `old` is MOVE_SPAN-awkward.
    static char* place(const void* old, std::size_t bytes, std::size_t skew) {
        char* m = static_cast<char*>(map(bytes + 2 * MOVE_SPAN));
        const auto from = reinterpret_cast<std::uintptr_t>(old);
        auto at = reinterpret_cast<std::uintptr_t>(m);
        // Advance to the next address with (at - from) % MOVE_SPAN == PAGE.
        while ((at - from) % MOVE_SPAN != PAGE) {
            at += PAGE;
        }
        return reinterpret_cast<char*>(at + skew);
    }

    // Copy the whole arena to another address and revoke the old one.
    // With `skew` != 0 the copy is placed `skew` bytes past a page boundary:
    // a move that is not a multiple of the relocation granularity, which the
    // scalable hives do not support (hive_simple does).
    static header* relocate(header* old, std::size_t skew = 0) {
        const std::size_t bytes = old->size;
        char* dst = place(old, bytes, skew);
        std::memcpy(dst, old, old->used);
        revoke(old, bytes);
        return reinterpret_cast<header*>(dst);
    }

    // Write the used part of the arena to a file, and revoke the original.
    static bool save(header* h, const char* path) {
        std::FILE* f = std::fopen(path, "wb");
        if (f == nullptr) {
            return false;
        }
        const bool ok = std::fwrite(h, 1, h->used, f) == h->used;
        std::fclose(f);
        revoke(h, h->size);
        return ok;
    }
    // Read a saved arena into a fresh region at a different address.
    // `hint` is the old address, only to choose an awkward distance from it.
    static header* load(const char* path, const void* hint) {
        std::FILE* f = std::fopen(path, "rb");
        if (f == nullptr) {
            return nullptr;
        }
        header first;
        if (std::fread(&first, sizeof first, 1, f) != 1) {
            std::fclose(f);
            return nullptr;
        }
        char* dst = place(hint, first.size, 0);
        std::memcpy(dst, &first, sizeof first);
        const std::size_t rest = first.used - sizeof first;
        const bool ok = std::fread(dst + sizeof first, 1, rest, f) == rest;
        std::fclose(f);
        return ok ? reinterpret_cast<header*>(dst) : nullptr;
    }

    static void* allocate(header* h, std::size_t bytes, std::size_t align) {
        const std::size_t at = (h->used + align - 1) & ~(align - 1);
        if (at + bytes > h->size) {
            std::fprintf(stderr, "arena full\n");
            std::abort();
        }
        h->used = at + bytes;
        h->live_bytes += long(bytes);
        ++h->allocations;
        return reinterpret_cast<char*>(h) + at;
    }
    static void deallocate(header* h, std::size_t bytes) noexcept { h->live_bytes -= long(bytes); }

    template <class T>
    static T* root(header* h) noexcept {
        return h->root == 0 ? nullptr : reinterpret_cast<T*>(reinterpret_cast<char*>(h) + h->root);
    }
    template <class T>
    static void set_root(header* h, T* p) noexcept {
        h->root = std::size_t(reinterpret_cast<char*>(p) - reinterpret_cast<char*>(h));
    }
};

template <class T>
class arena_allocator {
    template <class>
    friend class arena_allocator;
    offset_ptr<arena::header> arena_;

public:
    using value_type = T;
    using pointer = offset_ptr<T>;
    using const_pointer = offset_ptr<const T>;
    using void_pointer = offset_ptr<void>;
    using const_void_pointer = offset_ptr<const void>;
    using size_type = std::size_t;
    using difference_type = std::ptrdiff_t;
    using propagate_on_container_copy_assignment = std::true_type;
    using propagate_on_container_move_assignment = std::true_type;
    using propagate_on_container_swap = std::true_type;
    using is_always_equal = std::false_type;

    explicit arena_allocator(arena::header* h) noexcept : arena_(h) {}
    arena_allocator(const arena_allocator& o) noexcept = default;
    arena_allocator& operator=(const arena_allocator& o) noexcept = default;
    template <class U>
    arena_allocator(const arena_allocator<U>& o) noexcept : arena_(o.arena_) {}

    pointer allocate(std::size_t n) {
        void* p = arena::allocate(arena_.get(), n * sizeof(T), alignof(T));
        return pointer(static_cast<T*>(p));
    }
    void deallocate(pointer p, std::size_t n) noexcept {
        (void)p;
        arena::deallocate(arena_.get(), n * sizeof(T));
    }
    arena::header* resource() const noexcept { return arena_.get(); }

    template <class U>
    friend bool operator==(const arena_allocator& a, const arena_allocator<U>& b) noexcept {
        return a.arena_.get() == b.arena_.get();
    }
};

}  // namespace mmj_test

#endif  // MMJ_TEST_OFFSET_ARENA_HPP
