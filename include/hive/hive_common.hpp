// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// hive_common.hpp — what all the hives share (namespace mmj::containers):
// from_range, hive_limits, hive_layout, hive_marker_spacing and the
// compatible_range concept.
//
// All three hives live in one namespace, so these are defined once here, as
// std::hive shares std::hive_limits. Include one of the hive headers rather
// than this file.
//
// MMJ_HIVE_EXTENSIONS
//
//   The hives implement the C++26 std::hive interface and add a few things it
//   does not have. Every such addition is marked EXTENSION in the headers and
//   is compiled only when MMJ_HIVE_EXTENSIONS is 1, the default. Define it as
//   0 to get the standard interface alone, so that code which builds against
//   these hives also builds against std::hive:
//
//     hive_block, is_hive_block_v, blocks()   block-by-block access
//     h.for_each(f), parallel_for_each(h, f) whole-hive visits (the second
//                                             in hive_parallel.hpp)
//     advance, next, prev, distance           found by ADL on the iterators,
//                                             skipping whole blocks at once;
//                                             std::advance and the others
//                                             still work, one step at a time
//     marker_spacing(), hive_marker_spacing   marker spacing, and tuning it
//     hive_relocation_granularity             tuning for fancy-pointer
//                                             allocators (they still work,
//                                             with the default granularity)
//
//   Two things stay whatever the setting, because a hive cannot be named
//   without them: the Layout parameter of hive<T, Allocator, Layout> and the
//   hive_layout enum. hive_simple<T, Allocator> has no layout parameter.
//   Behaviour is the same either way: get_iterator() is constant time and
//   fancy-pointer allocators work.
//
//   Use one setting for the whole program: the hives' members differ between
//   the two, so mixing them across translation units breaks the one-definition
//   rule. The CMake option MMJ_HIVE_EXTENSIONS sets it for every target that
//   links mmj::hive.
//
#ifndef MMJ_CONTAINERS_HIVE_COMMON_HPP
#define MMJ_CONTAINERS_HIVE_COMMON_HPP

#include <cassert>
#include <concepts>
#include <utility>
#include <iterator>
#include <memory>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <type_traits>
#include <version>

#include "hive_link.hpp"

#ifndef MMJ_HIVE_EXTENSIONS
#define MMJ_HIVE_EXTENSIONS 1
#endif
#if MMJ_HIVE_EXTENSIONS != 0 && MMJ_HIVE_EXTENSIONS != 1
#error "MMJ_HIVE_EXTENSIONS must be 0 or 1"
#endif

// Portability macros. MSVC ignores [[no_unique_address]] (it keeps the attribute for ABI
// compatibility) and needs [[msvc::no_unique_address]]; clang-cl follows MSVC here.
#if defined(_MSC_VER)
#define MMJ_NO_UNIQUE_ADDRESS [[msvc::no_unique_address]]
#define MMJ_NOINLINE __declspec(noinline)
#else
#define MMJ_NO_UNIQUE_ADDRESS [[no_unique_address]]
#define MMJ_NOINLINE [[gnu::noinline]]
#endif

// MMJ_HIVE_CACHE_PREFETCH: 1 (the default) lets for_each() issue software prefetches a fixed
// distance ahead while it visits a block that is more than half full. Hardware prefetchers
// generally stop at 4 KiB page boundaries; running ahead across them keeps memory busy on
// large, dense hives (measured about 1.5 times faster for a trivial visitor at 100M elements).
// Sparse blocks are not prefetched, since most of the lines would hold no live elements.
// Define it as 0 to turn prefetching off; results are the same.
#ifndef MMJ_HIVE_CACHE_PREFETCH
#define MMJ_HIVE_CACHE_PREFETCH 1
#endif
#if MMJ_HIVE_CACHE_PREFETCH != 0 && MMJ_HIVE_CACHE_PREFETCH != 1
#error "MMJ_HIVE_CACHE_PREFETCH must be 0 or 1"
#endif
#if MMJ_HIVE_CACHE_PREFETCH && defined(_MSC_VER) && !defined(__clang__)
#if defined(_M_X64) || defined(_M_IX86)
#include <xmmintrin.h>
#elif defined(_M_ARM64)
#include <intrin.h>
#endif
#endif

namespace mmj::containers {

#if defined(__cpp_lib_containers_ranges)
using std::from_range;
using std::from_range_t;
#else  // pre-C++23 library fallback
struct from_range_t {
    explicit from_range_t() = default;
};
inline constexpr from_range_t from_range{};
#endif

namespace detail {
// Software prefetch for for_each(): a hint only, never faults, and compiles to nothing where
// the platform has no prefetch instruction or MMJ_HIVE_CACHE_PREFETCH is 0.
inline constexpr std::size_t prefetch_distance = 2048;  // bytes ahead of the element visited
inline constexpr std::size_t prefetch_line = 64;

inline void prefetch(const void* p) noexcept {
#if MMJ_HIVE_CACHE_PREFETCH
#if defined(__GNUC__) || defined(__clang__)
    __builtin_prefetch(p, 0, 3);
#elif defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
    _mm_prefetch(static_cast<const char*>(p), _MM_HINT_T0);
#elif defined(_MSC_VER) && defined(_M_ARM64)
    __prefetch(p);
#else
    (void)p;
#endif
#else
    (void)p;
#endif
}

// Prefetch the lines that lie prefetch_distance bytes beyond [p, p + bytes). Uses integer
// addresses, since the lines may be past the end of the block's allocation.
inline void prefetch_ahead(const void* p, std::size_t bytes) noexcept {
#if MMJ_HIVE_CACHE_PREFETCH
    const std::uintptr_t a = reinterpret_cast<std::uintptr_t>(p) + prefetch_distance;
    for (std::size_t off = 0; off < bytes; off += prefetch_line) {
        prefetch(reinterpret_cast<const void*>(a + off));
    }
#else
    (void)p;
    (void)bytes;
#endif
}
}  // namespace detail

// Block capacity limits, as in std::hive.
struct hive_limits {
    std::size_t min;
    std::size_t max;
    constexpr hive_limits(std::size_t minimum, std::size_t maximum) noexcept
        : min(minimum), max(maximum) {}
};

namespace detail {
// The next step of reserve(n) for a hive with capacity cap < n and limits l, which adds
// whole blocks of l.min to l.max slots each. The fewest blocks that reach n is
// k = ceil((n - cap) / l.max), and k blocks hold at least k * l.min, which overshoots n
// when the limits are tight. So `total` is the least capacity reserve() can end with, and
// reserve() throws length_error when it exceeds max_size() (LWG4379). `block` is the size
// to request next: an even share of total - cap over the k blocks, so that every block,
// the last included, stays within l.
struct reserve_step {
    std::size_t total;
    std::size_t block;
};
constexpr reserve_step next_reserve_step(std::size_t cap, std::size_t n, hive_limits l) noexcept {
    const std::size_t need = n - cap;
    const std::size_t k = need / l.max + (need % l.max != 0);
    const std::size_t lo = k * l.min;  // no overflow: k * l.min <= k * l.max < need + l.max
    const std::size_t add = lo > need ? lo : need;
    return {cap + add, add / k + (add % k != 0)};
}

template <class R, class T>
concept compatible_range =
    std::ranges::input_range<R> && std::convertible_to<std::ranges::range_reference_t<R>, T>;
}  // namespace detail

#if MMJ_HIVE_EXTENSIONS
namespace detail {
// Base of the block range and block view types: each is a cheap, non-owning handle whose
// iterators refer into the hive, not into the handle, so each is a std::ranges::view (by
// deriving from view_base) and a borrowed range (by the enable_borrowed_range specialisation
// after this namespace). Its iterators stay valid after the handle is gone, for as long as the
// hive's own iterators would.
struct hive_borrowed_view : std::ranges::view_base {};
}  // namespace detail
}  // namespace mmj::containers

// Block ranges and block views are borrowed ranges: see detail::hive_borrowed_view. Declared
// here, before any use, so that no enable_borrowed_range is instantiated before it.
template <class R>
    requires std::derived_from<R, mmj::containers::detail::hive_borrowed_view>
inline constexpr bool std::ranges::enable_borrowed_range<R> = true;

namespace mmj::containers {

// One block of a hive (an extension: std::hive has no block access): the block's live elements,
// as a pair of the hive's own iterators, their number, and the block's capacity. Iterate it like
// any range:
//   for (auto b : h.blocks()) for (auto& x : b) ...
// It is a sized, common, bidirectional range (as bidirectional as the hive's iterators), a
// std::ranges::view and a borrowed range.
// b.size() and b.capacity() are O(1). A block view is a small value; it is invalidated by anything that invalidates
// its iterators, and by inserting into or erasing from its block or the next one.
template <class It>
class hive_block : public detail::hive_borrowed_view {  // EXTENSION
public:
    hive_block() = default;
    hive_block(It first, It last, std::size_t n, std::size_t cap) noexcept
        : first_(first), last_(last), size_(n), capacity_(cap) {}
    It begin() const noexcept { return first_; }
    It end() const noexcept { return last_; }
    std::size_t size() const noexcept { return size_; }
    bool empty() const noexcept { return size_ == 0; }
    // How many elements the block can hold: size() plus its free slots (slots the bitmap layout
    // gives up to its markers are not counted). Summed over blocks() this is h.capacity() less
    // the capacity of reserved blocks, which are empty and so not in blocks().
    std::size_t capacity() const noexcept { return capacity_; }

    // f(x) for every element of the block, in order: the same as for (auto& x : *this) f(x),
    // but the bitmap layout walks its bitmap words directly, about two to three times faster,
    // and the skipfield layout visits a block with no erased slots as contiguous stretches
    // (about 1.5 to 2 times faster for small elements) and other blocks without per-step
    // end-of-block checks.
    // f must not insert into or erase from the hive.
    template <class F>
    void for_each(F&& f) const {  // EXTENSION
        if constexpr (requires { hive_visit_block(first_, f); }) {
            if (size_ != 0) hive_visit_block(first_, f);
        } else {
            for (It it = first_; it != last_; ++it) f(*it);
        }
    }

private:
    It first_{}, last_{};
    std::size_t size_ = 0, capacity_ = 0;
};

static_assert(std::ranges::view<hive_block<int*>> && std::ranges::borrowed_range<hive_block<int*>> &&
              std::ranges::sized_range<hive_block<int*>> && std::ranges::common_range<hive_block<int*>> &&
              std::is_trivially_copyable_v<hive_block<int*>>);

template <class T> inline constexpr bool is_hive_block_v = false;  // EXTENSION
template <class It> inline constexpr bool is_hive_block_v<hive_block<It>> = true;

namespace detail {
// What h.for_each(f) does, for every hive (either layout, hive_simple): each hive's for_each
// member forwards here. f(x) for every element of h, in iteration order, a block at a time.
// Debug builds, without NDEBUG, check after each call that h's size and block count are
// unchanged.
template <class H, class F>
F hive_for_each(H& h, F f) {
#ifndef NDEBUG
    const std::size_t n0 = h.size(), b0 = h.blocks().size();
    auto checked = [&](auto& x) {
        f(x);
        assert(h.size() == n0 && h.blocks().size() == b0 &&
               "h.for_each(f): f must not insert into or erase from h");
    };
    for (auto b : h.blocks()) b.for_each(checked);
#else
    for (auto b : h.blocks()) b.for_each(f);
#endif
    return f;
}
}  // namespace detail

namespace detail {
// What h.blocks() returns, and what makes h.block(pos): a sized forward range over the active blocks of a hive, in iteration order,
// as hive_block values. It is also a common range, a std::ranges::view and a borrowed range; it
// is forward only because blocks are singly linked. Each block's end is the next block's first element (or end()), so the
// blocks reuse the hive's iterators and together visit exactly what begin()..end() visits.
// A hive opts in by declaring this template a friend and providing, privately:
//   head_ (the first active block), blocks_ (how many there are), group::next, group::size,
//   group::capacity,
//   template <bool C> block_begin(group*) const  (the first live element of a block) and
//   template <bool C> past_end() const           (end()).
template <class Hive, bool Const>
class hive_block_range : public hive_borrowed_view {  // EXTENSION: what blocks() returns
    using group_ptr = typename Hive::group*;  // raw, even when the hive stores fancy links
    using It = std::conditional_t<Const, typename Hive::const_iterator, typename Hive::iterator>;

public:
    using value_type = hive_block<It>;

    class iterator {
    public:
        using iterator_concept  = std::forward_iterator_tag;
        using iterator_category = std::forward_iterator_tag;
        using value_type        = hive_block<It>;
        using reference         = hive_block<It>;
        using difference_type   = std::ptrdiff_t;

        iterator() = default;
        value_type operator*() const noexcept { return hive_block_range::make(hive_, group_); }
        iterator& operator++() noexcept { group_ = group_->next; return *this; }
        iterator operator++(int) noexcept { iterator t = *this; group_ = group_->next; return t; }
        friend bool operator==(const iterator& a, const iterator& b) noexcept { return a.group_ == b.group_; }

    private:
        friend class hive_block_range;
        iterator(const Hive* h, group_ptr g) noexcept : hive_(h), group_(g) {}
        const Hive* hive_ = nullptr;
        group_ptr group_ = nullptr;
    };

    explicit hive_block_range(const Hive* h) noexcept : hive_(h) {}
    // The view of active block g of h: what both *it and h.block(pos) return.
    static value_type make(const Hive* h, group_ptr g) noexcept {
        return value_type(h->template block_begin<Const>(g),
                          g->next ? h->template block_begin<Const>(g->next)
                                  : h->template past_end<Const>(),
                          g->size, g->capacity);
    }
    iterator begin() const noexcept { return iterator(hive_, hive_->head_); }
    iterator end() const noexcept { return iterator(hive_, nullptr); }
    bool empty() const noexcept { return hive_->head_ == nullptr; }
    // The number of active blocks, O(1): each hive keeps the count as blocks join and leave.
    std::size_t size() const noexcept { return hive_->blocks_; }

private:
    const Hive* hive_;
};
}  // namespace detail
#endif  // MMJ_HIVE_EXTENSIONS

// Marker spacing in bytes for the scalable hives, rounded up to a valid power
// of two. 0 = automatic. An implementation detail exposed for tuning:
// specialise to trade memory against block size, or to stress-test with tiny
// spacing.
#if MMJ_HIVE_EXTENSIONS
template <class T>
struct hive_marker_spacing : std::integral_constant<std::size_t, 0> {};  // EXTENSION
#endif

// Selects the implementation behind hive<T, Layout>: how each block indexes
// its slots, which are live and which free.
//   bitmap     a live bitmap and a free bitmap per block (detail::hive_bitmap)
//   skipfield  a jump-counting skipfield and a free list (detail::hive_skipfield)
enum class hive_layout { bitmap, skipfield };  // EXTENSION, always on: hive<T, Layout> needs it

namespace detail {
template <class Allocator>
struct default_relocation_granularity
    : std::integral_constant<
          std::size_t,
          std::is_pointer_v<typename std::allocator_traits<Allocator>::pointer> ? 0 : 4096> {};
}  // namespace detail

// Relocation granularity in bytes, for allocators with fancy pointers
// (EXTENSION). Such an allocator may place the hive's memory somewhere that
// is later seen at another address, as shared memory is in another process.
// The scalable hives find a block by rounding an element's address down to a
// multiple of the marker spacing M, which gives the same answer after a move
// only if the memory moved by a multiple of M. So M is capped at this value,
// which must divide every distance the memory can move by.
//
//   4096 (the default for fancy pointers)  shared memory and mapped files,
//        which are mapped at page-aligned addresses on every common system;
//   0    the memory never moves: no cap (the default for raw pointers);
//   larger powers of two, for example 65536 for Windows views or huge pages:
//        fewer markers for large elements.
//
// Elements larger than half the granularity cannot be placed, and are
// rejected at compile time; specialise this for the allocator to allow them.
#if MMJ_HIVE_EXTENSIONS
template <class Allocator>
struct hive_relocation_granularity  // EXTENSION
    : detail::default_relocation_granularity<Allocator> {};
#endif

namespace detail {
// What the implementations read: the traits above when the extensions are on, and their
// defaults when they are off.
#if MMJ_HIVE_EXTENSIONS
template <class T>
inline constexpr std::size_t marker_spacing_v = hive_marker_spacing<T>::value;
template <class Allocator>
inline constexpr std::size_t relocation_granularity_v =
    hive_relocation_granularity<Allocator>::value;
#else
template <class T>
inline constexpr std::size_t marker_spacing_v = 0;
template <class Allocator>
inline constexpr std::size_t relocation_granularity_v =
    default_relocation_granularity<Allocator>::value;
#endif

// The storage policy (hive_link.hpp) for an allocator.
template <class Allocator>
using storage_for = hive_storage<typename std::allocator_traits<Allocator>::void_pointer,
                                 relocation_granularity_v<Allocator>>;
}  // namespace detail

}  // namespace mmj::containers


#endif  // MMJ_CONTAINERS_HIVE_COMMON_HPP
