// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
//
// hive_link.hpp — how the hives store their internal links, so that they work
// with fancy-pointer allocators (namespace mmj::containers::detail).
//
// Include one of the hive headers rather than this file.
//
// What it is for
//
//   An allocator may hand out "fancy" pointers: a class type instead of T*.
//   The common case is boost::interprocess::offset_ptr, which stores the
//   distance from itself to its target, so that a data structure in shared
//   memory (or a memory-mapped file) stays valid when another process maps
//   the memory at a different address.
//
//   For that to work, every pointer the hive keeps *in memory* (the
//   container's list heads, the block headers' links, the header pointers in
//   block memory) must survive the move. The hive's algorithms, and its
//   iterators, can still work on ordinary addresses: those live in registers
//   and on the stack of one process.
//
// The pieces
//
//   stored_ptr<U, VoidPointer>
//     The type of a link to a U kept in memory. For an allocator with raw
//     pointers (std::allocator, std::pmr) it is plain U*, so nothing changes,
//     down to the machine code. For a fancy-pointer allocator it is
//     fancy_link<P>, which holds the allocator's own pointer P and converts
//     implicitly to and from U*.
//
//   hive_storage<VoidPointer, Granularity>
//     Everything the block layout needs to know about the allocator: whether
//     links are fancy (relocatable), and the relocation granularity, which
//     caps the marker spacing (see hive_relocation_granularity in
//     hive_common.hpp).
//
//   header_word
//     How a header pointer is written into block memory: an ordinary pointer
//     for raw allocators, and for fancy ones the signed distance from where it
//     is written to the header, which does not change when the memory moves.
//
// Example: a block's `next` link with an offset-pointer allocator
//
//   block header at 5000 (this process), its `next` field at 5032;
//   next block's header at 9000.
//   stored: 9000 - 5032 = 3968.
//   Another process maps the memory 1,000,000 bytes higher: the field is at
//   1005032, and 1005032 + 3968 = 1009000, the next header there.
//
#ifndef MMJ_CONTAINERS_HIVE_LINK_HPP
#define MMJ_CONTAINERS_HIVE_LINK_HPP

#include <cstddef>
#include <cstdint>
#include <memory>
#include <type_traits>

namespace mmj::containers::detail {

// A link stored with the allocator's fancy pointer type P, used as a U*.
template <class P>
class fancy_link {
    using U = typename std::pointer_traits<P>::element_type;
    P ptr_ = nullptr;

public:
    using element_type = U;
    using pointer = P;

    fancy_link() noexcept = default;
    fancy_link(std::nullptr_t) noexcept {}
    fancy_link(U* r) noexcept { assign(r); }
    fancy_link& operator=(U* r) noexcept {
        assign(r);
        return *this;
    }
    fancy_link& operator=(std::nullptr_t) noexcept {
        ptr_ = nullptr;
        return *this;
    }
    // Keep exactly the pointer the allocator returned.
    fancy_link& operator=(const P& p) noexcept {
        ptr_ = p;
        return *this;
    }

    operator U*() const noexcept { return get(); }
    U* operator->() const noexcept { return get(); }
    U* get() const noexcept {
        if (!ptr_) {
            return nullptr;
        }
        return std::to_address(ptr_);
    }

    // The allocator's own pointer: handed back to deallocate unchanged.
    const P& fancy() const noexcept { return ptr_; }

private:
    void assign(U* r) noexcept {
        if (r == nullptr) {
            ptr_ = nullptr;
        } else {
            ptr_ = std::pointer_traits<P>::pointer_to(*r);
        }
    }
};

// A pointer stored as its target's distance from the pointer itself, like an
// offset pointer but with no null value, so reading it is a single add with no
// branch. For the hot links inside one block (its slots and bitmaps), which are
// set when the block is formatted and never null while it exists. Valid when
// the pointer and its target move together, the same assumption the header
// words make.
template <class U>
class self_relative {
    std::intptr_t offset_ = 0;

    void set(const U* p) noexcept {
        offset_ = std::intptr_t(reinterpret_cast<std::uintptr_t>(p) -
                             reinterpret_cast<std::uintptr_t>(this));
    }

public:
    self_relative() noexcept = default;
    self_relative(std::nullptr_t) noexcept {}
    self_relative(U* p) noexcept { set(p); }
    self_relative(const self_relative& o) noexcept { set(o); }
    self_relative& operator=(const self_relative& o) noexcept {
        set(o);
        return *this;
    }
    self_relative& operator=(U* p) noexcept {
        set(p);
        return *this;
    }
    operator U*() const noexcept {
        return reinterpret_cast<U*>(reinterpret_cast<std::uintptr_t>(this) + std::uintptr_t(offset_));
    }
    U* operator->() const noexcept { return *this; }
};

template <class U, class VoidPointer>
using stored_ptr =
    std::conditional_t<std::is_pointer_v<VoidPointer>, U*,
                       fancy_link<typename std::pointer_traits<VoidPointer>::template rebind<U>>>;

// The allocator pointer for a stored link, for deallocate. A fancy link gives
// back exactly the pointer the allocator returned; a raw one is converted.
template <class Pointer, class Link>
Pointer allocator_pointer(const Link& link) noexcept {
    if constexpr (std::is_same_v<Link, fancy_link<Pointer>>) {
        return link.fancy();
    } else if constexpr (std::is_pointer_v<Pointer>) {
        return static_cast<Pointer>(link);
    } else {
        return std::pointer_traits<Pointer>::pointer_to(
            *static_cast<typename std::pointer_traits<Pointer>::element_type*>(link));
    }
}

// What a block's layout needs to know about its allocator.
//   VoidPointer   the allocator's void_pointer
//   Granularity   the relocation granularity in bytes: 0 when the memory
//                 never moves, else the marker spacing is capped at it
template <class VoidPointer, std::size_t Granularity>
struct hive_storage {
    using void_pointer = VoidPointer;
    static constexpr bool relocatable = !std::is_pointer_v<VoidPointer>;
    static constexpr std::size_t granularity = Granularity;
    static_assert(Granularity == 0 || (Granularity & (Granularity - 1)) == 0,
                  "hive_relocation_granularity must be 0 or a power of two");

    template <class U>
    using link = stored_ptr<U, VoidPointer>;
    // A link inside one block's memory, never null once the block is set up.
    template <class U>
    using block_link = std::conditional_t<relocatable, self_relative<U>, U*>;

    // A header pointer written into block memory at address `at`.
    template <class Group>
    using header_word = std::conditional_t<relocatable, std::intptr_t, Group*>;

    template <class Group>
    static header_word<Group> encode_header(Group* g, const void* at) noexcept {
        if constexpr (relocatable) {
            return std::intptr_t(reinterpret_cast<std::uintptr_t>(g) -
                                 reinterpret_cast<std::uintptr_t>(at));
        } else {
            (void)at;
            return g;
        }
    }
    template <class Group>
    static Group* decode_header(header_word<Group> w, const void* at) noexcept {
        if constexpr (relocatable) {
            return reinterpret_cast<Group*>(reinterpret_cast<std::uintptr_t>(at) +
                                            std::uintptr_t(w));
        } else {
            (void)at;
            return w;
        }
    }

    // Caps an automatic or requested marker spacing at the granularity.
    static constexpr std::size_t cap_spacing(std::size_t m) noexcept {
        if (Granularity != 0 && m > Granularity) {
            return Granularity;
        }
        return m;
    }
};

// Ordinary allocators: raw links, memory that never moves.
using raw_storage = hive_storage<void*, 0>;

}  // namespace mmj::containers::detail

#endif  // MMJ_CONTAINERS_HIVE_LINK_HPP
