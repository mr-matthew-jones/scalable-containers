// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// hive_checked.hpp — mmj::containers::hive_checked<H>: an opt-in checked wrapper around any hive,
// for debugging. Part of Scalable Containers.
//
// hive_checked<H> holds an H (hive<T>, hive<T, std::allocator<T>, hive_layout::skipfield> or
// hive_simple<T>) and forwards every call to it. Its iterators wrap H's iterators, and every
// operation checks what the standard leaves undefined, and aborts with a message on stderr if
// it is broken:
//
//   * using a default-constructed iterator, or one whose hive was destroyed;
//   * passing an iterator of another hive to erase(), insert(hint, ...), emplace_hint() or
//     block(), comparing or measuring the distance between iterators of different hives;
//   * dereferencing end(), erasing end(), stepping past end() or before begin(), advancing
//     past either;
//   * using an invalidated iterator: one whose element was erased (even if a later insert has
//     reused its slot), or an end() taken before an insert, before erasing the last element,
//     or before a swap or splice;
//   * get_iterator(p) with a p that is not an element of this hive;
//   * inserting into or erasing from the hive inside for_each, erase_if, unique or sort;
//   * splice(x) with x == *this or with unequal allocators, and swap with unequal allocators
//     that do not propagate.
//
// The checks are always on, whatever NDEBUG says: choosing hive_checked is the switch. The hive
// code itself has no debug paths. Opt in per type:
//
//   using particles = hive_checked<hive<particle>>;
//
// or for a whole build, with a macro, through maybe_hive_checked, which is H itself unless
// MMJ_HIVE_CHECKED is 1:
//
//   using particles = maybe_hive_checked<hive<particle>>;   // -DMMJ_HIVE_CHECKED=1
//
// How it knows (none of this touches H): hive_checked keeps a table from each element's address
// to a generation number, unique across the program, given when the element is inserted. An
// iterator carries the generation of its element, so it is stale when the table no longer
// holds that number for that address. The end iterator carries a generation of its own,
// renewed whenever the standard invalidates end(). Iterators reach their hive through a small
// shared "anchor", which follows the elements when the hive is moved, swapped or spliced, so
// iterators keep working as the standard says they do, and which outlives the hive, so a
// dangling iterator is reported instead of read.
//
// What it costs: a hash-table lookup on every iterator step, comparison and dereference, a
// table entry per element, and O(size()) work for range inserts, unique, reshape and
// shrink_to_fit, and when a hive is moved with unequal allocators. Use it for testing, not in
// production.
//
// Where it is stricter than the standard (so a pass here is a pass everywhere): copy
// assignment, assign, sort and clear invalidate every iterator; reshape and shrink_to_fit do
// unless no element moved. Where it cannot check: references and raw pointers to erased
// elements, iterators shared between threads without synchronisation (the checks read the
// table, as H's const operations read H), and parallel_for_each, which hive_checked does not
// offer (use for_each). hive_checked itself is an ordinary object: it cannot be placed in shared
// memory, even when H can.
//
/// @file
/// @brief hive_checked: a wrapper around any hive that checks every iterator, for debugging.
#ifndef MMJ_HIVE_CHECKED_HPP
#define MMJ_HIVE_CHECKED_HPP

#include <atomic>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "hive_common.hpp"

#ifndef MMJ_HIVE_CHECKED
/// @brief 1 makes maybe_hive_checked<H> mean hive_checked<H>, checking a whole build; 0, the default, makes it H. Define it the same way in every translation unit.
#define MMJ_HIVE_CHECKED 0
#endif
#if MMJ_HIVE_CHECKED != 0 && MMJ_HIVE_CHECKED != 1
#error "MMJ_HIVE_CHECKED must be 0 or 1"
#endif

namespace mmj::containers {

template <class H>
class hive_checked;

/// @brief True if `T` is a hive_checked.
/// @tparam T The type to test.
template <class T> inline constexpr bool is_hive_checked_v = false;
/// @brief True for every hive_checked.
/// @tparam H The wrapped hive type.
template <class H> inline constexpr bool is_hive_checked_v<hive_checked<H>> = true;

/// @brief What hive_checked needs of H: the std::hive interface, enough to tell a hive from other containers (get_iterator, block limits, reshape, splice, trim_capacity), with strongly ordered bidirectional iterators.
/// @tparam H The type to test.
template <class H>
concept hive_type =
    requires(H& h, const H& ch, typename H::const_iterator ci, typename H::const_pointer p) {
        typename H::value_type;
        typename H::allocator_type;
        { h.get_iterator(p) } -> std::same_as<typename H::iterator>;
        { ch.get_iterator(p) } -> std::same_as<typename H::const_iterator>;
        { h.erase(ci) } -> std::same_as<typename H::iterator>;
        h.reshape(ch.block_capacity_limits());
        H::block_capacity_hard_limits();
        h.splice(h);
        h.trim_capacity();
    } &&
    std::bidirectional_iterator<typename H::iterator> &&
    std::bidirectional_iterator<typename H::const_iterator> &&
    std::three_way_comparable<typename H::iterator, std::strong_ordering>;

namespace detail {
// Prints what went wrong and aborts: every failed check ends here.
[[noreturn]] inline void hive_checked_fail(const char* op, const char* problem) noexcept {
    std::fprintf(stderr, "mmj::containers::hive_checked: %s: %s\n", op, problem);
    std::fflush(stderr);
    std::abort();
}
// Generation numbers, unique across the program, never 0.
inline std::uint64_t hive_checked_next_generation() noexcept {
    static std::atomic<std::uint64_t> counter{0};
    return counter.fetch_add(1, std::memory_order_relaxed) + 1;
}
}  // namespace detail

/// @brief A wrapper around any hive that checks every use of an iterator and aborts with a message on stderr when one breaks the rules, for debugging.
///
/// hive_checked<H> holds an H (`hive<T>`, the skipfield layout or hive_simple<T>) and forwards
/// every call to it, so each member does what H's does; see hive_bitmap for the full
/// documentation of each. Every operation also checks what the standard leaves undefined:
///
/// - using a default-constructed iterator, or one whose hive was destroyed;
/// - using an iterator of another hive in erase(), insert() with a hint, emplace_hint() or
///   block(), or comparing or measuring the distance between iterators of different hives;
/// - dereferencing, erasing or stepping past end(), stepping before begin();
/// - using an invalidated iterator, even if a later insert has reused its slot;
/// - get_iterator(p) with a `p` that is not an element of this hive;
/// - inserting into or erasing from the hive inside for_each(), erase_if(), unique() or sort();
/// - splice() with itself or unequal allocators, and swap() with unequal allocators that do
///   not propagate.
///
/// The checks are always on, whatever NDEBUG says. Opt in per type, or for a whole build
/// through maybe_hive_checked:
/// @code
/// using particles = hive_checked<hive<particle>>;
/// @endcode
/// It costs a hash-table lookup on every iterator step, comparison and dereference, and a table
/// entry per element: use it for testing, not in production. It is stricter than the standard
/// in places (copy assignment, assign, sort and clear invalidate every iterator), so a pass here
/// is a pass everywhere. It cannot check references and raw pointers to erased elements, and it
/// has no parallel_for_each().
/// @tparam H The hive type to wrap.
template <class H>
class hive_checked {
    static_assert(!is_hive_checked_v<H>, "hive_checked<hive_checked<H>>: H is already checked");
    static_assert(hive_type<H>,
                  "hive_checked<H>: H must be a hive, such as hive<T>, "
                  "hive<T, std::allocator<T>, hive_layout::skipfield> or hive_simple<T>");

    template <bool C>
    using base_iter = std::conditional_t<C, typename H::const_iterator, typename H::iterator>;
    using alloc_traits = std::allocator_traits<typename H::allocator_type>;

    // How iterators find their hive. Each hive has one anchor at a time. When a hive dies, its
    // anchor's self becomes null; when its elements move to another hive (splice), the old
    // anchor forwards to the other hive's anchor and the hive gets a new one; when a hive is
    // moved, the new hive takes over the anchor.
    struct anchor {
        explicit anchor(const hive_checked* s) noexcept : self(s) {}
        const hive_checked* self;
        std::shared_ptr<anchor> into;
    };

public:
    using base_type = H;  ///< The wrapped hive type.
    using value_type = typename H::value_type;  ///< The element type, `T`.
    using allocator_type = typename H::allocator_type;  ///< The allocator type.
    using pointer = typename H::pointer;  ///< The allocator's pointer type (a fancy pointer for some allocators).
    using const_pointer = typename H::const_pointer;  ///< The allocator's const pointer type.
    using reference = typename H::reference;  ///< `T&`.
    using const_reference = typename H::const_reference;  ///< `const T&`.
    using size_type = typename H::size_type;  ///< The allocator's size type.
    using difference_type = typename H::difference_type;  ///< The allocator's difference type.
    using limits_type = decltype(H::block_capacity_hard_limits());  ///< hive_limits.

    template <bool Const>
    class basic_iterator;
    using iterator = basic_iterator<false>;  ///< A bidirectional iterator over the elements, in block order.
    using const_iterator = basic_iterator<true>;  ///< A bidirectional iterator over const elements.
    using reverse_iterator = std::reverse_iterator<iterator>;  ///< `std::reverse_iterator<iterator>`.
    using const_reverse_iterator = std::reverse_iterator<const_iterator>;  ///< `std::reverse_iterator<const_iterator>`.

    // ---------------------------------------------------------------------------- iterators
    // H's iterator, the anchor of its hive, and the generation and address of its element (a
    // null address for end()). Every operation first checks that it is still valid.
    /// @brief The checked iterator: H's iterator, with every operation checked first.
    /// @tparam Const true for const_iterator.
    template <bool Const>
    class basic_iterator {
    public:
        using iterator_category = std::bidirectional_iterator_tag;  ///< Bidirectional.
        using iterator_concept = std::bidirectional_iterator_tag;  ///< Bidirectional.
        using value_type = typename hive_checked::value_type;  ///< The element type.
        using difference_type = typename hive_checked::difference_type;  ///< The difference type.
        using pointer = typename std::iterator_traits<base_iter<Const>>::pointer;  ///< H's iterator's pointer type.
        using reference = typename std::iterator_traits<base_iter<Const>>::reference;  ///< H's iterator's reference type.

        /// @brief A singular iterator; two of them compare equal, and any other use aborts.
        basic_iterator() = default;
        /// @brief Converts an iterator to a const_iterator.
        /// @tparam C false: the source is an iterator.
        /// @param o The iterator to convert.
        template <bool C>  // iterator to const_iterator (a template, so never the copy constructor)
            requires(Const && !C)
        basic_iterator(const basic_iterator<C>& o) noexcept
            : base_(o.base_), anchor_(o.anchor_), generation_(o.generation_), address_(o.address_) {}

        /// @brief The element, after checking that the iterator is valid and not end().
        /// @return A reference to the element.
        reference operator*() const { return *dereferenceable("operator*").base_; }
        /// @brief A pointer to the element, after checking that the iterator is valid and not end().
        /// @return A pointer to the element.
        pointer operator->() const { return dereferenceable("operator->").base_.operator->(); }

        /// @brief Steps to the next element, aborting at end().
        /// @return `*this`.
        basic_iterator& operator++() {
            const hive_checked& h = valid("operator++");
            if (!address_) detail::hive_checked_fail("operator++", "incrementing end()");
            ++base_;
            h.locate(*this);
            return *this;
        }
        /// @brief Steps to the previous element, aborting at begin().
        /// @return `*this`.
        basic_iterator& operator--() {
            const hive_checked& h = valid("operator--");
            if (base_iter<true>(base_) == h.hive_.cbegin())
                detail::hive_checked_fail("operator--", "decrementing begin()");
            --base_;
            h.locate(*this);
            return *this;
        }
        /// @brief Steps to the next element, aborting at end().
        /// @return The iterator before the step.
        basic_iterator operator++(int) { basic_iterator t = *this; ++*this; return t; }
        /// @brief Steps to the previous element, aborting at begin().
        /// @return The iterator before the step.
        basic_iterator operator--(int) { basic_iterator t = *this; --*this; return t; }

        // Two default-constructed iterators are equal; otherwise both must be valid iterators
        // of one hive. (Mixed iterator and const_iterator compare through the conversion.)
        friend bool operator==(const basic_iterator& a, const basic_iterator& b) {
            if (!a.anchor_ && !b.anchor_) return true;
            same_hive(a, b, "operator==");
            return a.base_ == b.base_;
        }
        friend std::strong_ordering operator<=>(const basic_iterator& a, const basic_iterator& b) {
            same_hive(a, b, "operator<=>");
            return a.base_ <=> b.base_;
        }

#if MMJ_HIVE_EXTENSIONS
        // H's fast advance, next, prev and distance (found by ADL), checked against the ends.
        template <std::integral D>
        friend void advance(basic_iterator& it, D n) {
            it.advance_by(static_cast<difference_type>(n));
        }
        friend basic_iterator next(basic_iterator it, difference_type n = 1) {
            advance(it, n);
            return it;
        }
        friend basic_iterator prev(basic_iterator it, difference_type n = 1) {
            advance(it, -n);
            return it;
        }
        friend difference_type distance(const basic_iterator& first, const basic_iterator& last) {
            same_hive(first, last, "distance");
            if (last.base_ < first.base_) return -base_distance(last.base_, first.base_);
            return base_distance(first.base_, last.base_);
        }
#endif

    private:
        friend class hive_checked;
        friend class basic_iterator<!Const>;

        // The hive this iterator now belongs to, following the anchors; null if it is gone.
        const hive_checked* owner() const noexcept {
            const anchor* a = anchor_.get();
            while (a && !a->self && a->into) a = a->into.get();
            return a ? a->self : nullptr;
        }
        // Aborts unless this is a valid iterator (end() included); returns its hive.
        const hive_checked& valid(const char* op) const {
            if (!anchor_) detail::hive_checked_fail(op, "default-constructed (singular) iterator");
            const hive_checked* h = owner();
            if (!h) detail::hive_checked_fail(op, "the iterator's hive was destroyed or assigned to");
            if (!address_) {
                if (generation_ != h->end_generation_)
                    detail::hive_checked_fail(op, "invalidated end() iterator: the hive was "
                                                "inserted into, or its last element erased, "
                                                "since end() was taken");
            } else {
                auto f = h->live_.find(address_);
                if (f == h->live_.end() || f->second != generation_)
                    detail::hive_checked_fail(op, "invalidated iterator: its element was erased, "
                                                "or the hive was cleared, assigned, sorted or "
                                                "reshaped");
            }
            return *h;
        }
        const basic_iterator& dereferenceable(const char* op) const {
            valid(op);
            if (!address_) detail::hive_checked_fail(op, "dereferencing end()");
            return *this;
        }
        static void same_hive(const basic_iterator& a, const basic_iterator& b, const char* op) {
            if (&a.valid(op) != &b.valid(op))
                detail::hive_checked_fail(op, "the iterators belong to different hives");
        }
#if MMJ_HIVE_EXTENSIONS
        // A member, not the friend itself: a friend of this class has no access to hive_checked.
        void advance_by(difference_type n) {
            const hive_checked& h = valid("advance");
            const base_iter<true> here = base_;
            if (n > 0 && n > base_distance(here, h.hive_.cend()))
                detail::hive_checked_fail("advance", "advancing past end()");
            if (n < 0 && -n > base_distance(h.hive_.cbegin(), here))
                detail::hive_checked_fail("advance", "advancing before begin()");
            using std::advance;
            advance(base_, n);
            h.locate(*this);
        }
        // H's distance from a to b, where a <= b.
        static difference_type base_distance(const base_iter<true>& a, const base_iter<true>& b) {
            using std::distance;
            return static_cast<difference_type>(distance(a, b));
        }
#endif

        base_iter<Const> base_{};
        std::shared_ptr<anchor> anchor_;
        std::uint64_t generation_ = 0;
        const void* address_ = nullptr;
    };

    // ------------------------------------------------------------- construct, copy, destroy
    /// @brief An empty hive with a default-constructed allocator and the default limits. Allocates nothing.
    // Each forwards to H's constructor of the same form.
    hive_checked() { renew(); }
    /// @brief An empty hive using allocator `a`.
    /// @param a The allocator.
    explicit hive_checked(const allocator_type& a) : hive_(a) { renew(); }
    /// @brief An empty hive with block capacity limits `l`. Allocates nothing.
    /// @param l Block capacity limits for this hive. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    explicit hive_checked(limits_type l) : hive_(l) { renew(); }
    /// @brief An empty hive with block capacity limits `l` and allocator `a`.
    /// @param l Block capacity limits for this hive. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    /// @param a The allocator.
    hive_checked(limits_type l, const allocator_type& a) : hive_(l, a) { renew(); }
    /// @brief A hive of `n` value-initialised elements. Linear in `n`.
    /// @param n The number of elements.
    /// @param a The allocator.
    explicit hive_checked(size_type n, const allocator_type& a = allocator_type()) : hive_(n, a) {
        renew();
    }
    /// @brief A hive of `n` value-initialised elements, with block capacity limits `l`. Linear in `n`.
    /// @param n The number of elements.
    /// @param l Block capacity limits for this hive. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    /// @param a The allocator.
    hive_checked(size_type n, limits_type l, const allocator_type& a = allocator_type())
        : hive_(n, l, a) {
        renew();
    }
    /// @brief A hive of `n` copies of `v`. Linear in `n`.
    /// @param n The number of elements.
    /// @param v The value to copy.
    /// @param a The allocator.
    hive_checked(size_type n, const value_type& v, const allocator_type& a = allocator_type())
        : hive_(n, v, a) {
        renew();
    }
    /// @brief A hive of `n` copies of `v`, with block capacity limits `l`.
    /// @param n The number of elements.
    /// @param v The value to copy.
    /// @param l Block capacity limits for this hive.
    /// @param a The allocator.
    hive_checked(size_type n, const value_type& v, limits_type l,
               const allocator_type& a = allocator_type())
        : hive_(n, v, l, a) {
        renew();
    }
    /// @brief A hive holding a copy of each element of `[first, last)`. Linear in their number.
    /// @tparam It An input iterator whose value converts to the element type.
    /// @param first The first element to copy.
    /// @param last The end of the elements to copy.
    /// @param a The allocator.
    template <std::input_iterator It>
    hive_checked(It first, It last, const allocator_type& a = allocator_type())
        : hive_(first, last, a) {
        renew();
    }
    /// @brief A hive holding a copy of each element of `[first, last)`, with block capacity limits `l`.
    /// @tparam It An input iterator whose value converts to the element type.
    /// @param first The first element to copy.
    /// @param last The end of the elements to copy.
    /// @param l Block capacity limits for this hive. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    /// @param a The allocator.
    template <std::input_iterator It>
    hive_checked(It first, It last, limits_type l, const allocator_type& a = allocator_type())
        : hive_(first, last, l, a) {
        renew();
    }
    /// @brief A hive holding each element of range `rg`, as `std::hive(std::from_range, rg)`. Linear in its size.
    /// @tparam R An input range whose reference type converts to the element type.
    /// @param rg The elements to insert.
    /// @param a The allocator.
    template <detail::compatible_range<value_type> R>
    hive_checked(from_range_t, R&& rg, const allocator_type& a = allocator_type())
        : hive_(from_range, std::forward<R>(rg), a) {
        renew();
    }
    /// @brief A hive holding each element of range `rg`, with block capacity limits `l`.
    /// @tparam R An input range whose reference type converts to the element type.
    /// @param rg The elements to insert.
    /// @param l Block capacity limits for this hive. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    /// @param a The allocator.
    template <detail::compatible_range<value_type> R>
    hive_checked(from_range_t, R&& rg, limits_type l, const allocator_type& a = allocator_type())
        : hive_(from_range, std::forward<R>(rg), l, a) {
        renew();
    }
    /// @brief A hive holding a copy of each element of `il`.
    /// @param il The elements to copy.
    /// @param a The allocator.
    hive_checked(std::initializer_list<value_type> il, const allocator_type& a = allocator_type())
        : hive_(il, a) {
        renew();
    }
    /// @brief A hive holding a copy of each element of `il`, with block capacity limits `l`.
    /// @param il The elements to copy.
    /// @param l Block capacity limits for this hive. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    /// @param a The allocator.
    hive_checked(std::initializer_list<value_type> il, limits_type l,
               const allocator_type& a = allocator_type())
        : hive_(il, l, a) {
        renew();
    }
    /// @brief A copy of `o`, with `o`'s limits and an allocator from `select_on_container_copy_construction`. Linear in `o.size()`.
    ///
    /// The copy is compact: its blocks are new, so the order of elements is kept but erased slots are not.
    /// @param o The hive to copy.
    hive_checked(const hive_checked& o) : hive_(o.hive_) { renew(); }
    /// @brief A copy of `o` using allocator `a`. Linear in `o.size()`.
    /// @param o The hive to copy.
    /// @param a The allocator.
    hive_checked(const hive_checked& o, const std::type_identity_t<allocator_type>& a)
        : hive_(o.hive_, a) {
        renew();
    }
    /// @brief Takes `o`'s blocks, elements and limits in O(1); `o` is left empty.
    ///
    /// Pointers, references and iterators to `o`'s elements stay valid and now refer into this hive.
    /// @param o The hive to move from.
    // As the standard says: when the blocks move (always here, and when the allocators are
    // equal below), iterators to o's elements become iterators into *this.
    hive_checked(hive_checked&& o) noexcept : hive_(std::move(o.hive_)) { take_over(o); }
    /// @brief Moves `o` into a hive using allocator `a`.
    ///
    /// O(1) if `a == o.get_allocator()`, taking `o`'s blocks; otherwise each element is moved into new
    /// blocks, linear in `o.size()`. Either way `o` is empty afterwards.
    /// @param o The hive to move from.
    /// @param a The allocator.
    hive_checked(hive_checked&& o, const std::type_identity_t<allocator_type>& a)
        : hive_checked(std::move(o), a, a == o.get_allocator()) {}

    /// @brief Destroys every element and frees every block. Linear in size() and the number of blocks.
    ~hive_checked() { anchor_->self = nullptr; }

    /// @brief Replaces the contents with a copy of `o`'s elements. Linear in size() and `o.size()`.
    ///
    /// This hive keeps its own block capacity limits, as in std::hive. The allocator is copied if it
    /// propagates on copy assignment.
    /// @param o The hive to copy.
    /// @return `*this`.
    hive_checked& operator=(const hive_checked& o) {
        check_not_busy("operator=");
        if (this != &o) {
            hive_ = o.hive_;
            renew();
        }
        return *this;
    }
    /// @brief Replaces the contents with `o`'s.
    ///
    /// O(1), taking `o`'s blocks, if the allocator propagates on move assignment or the two allocators
    /// are equal; otherwise each element is moved, keeping this hive's limits. `o` is empty afterwards.
    /// @param o The hive to move from.
    /// @return `*this`.
    hive_checked& operator=(hive_checked&& o) noexcept(noexcept(std::declval<H&>() = std::declval<H&&>())) {
        check_not_busy("operator=");
        o.check_not_busy("operator=");
        if (this == &o) return *this;
        const bool blocks_move = alloc_traits::propagate_on_container_move_assignment::value ||
                                 get_allocator() == o.get_allocator();
        hive_ = std::move(o.hive_);
        if (blocks_move) {
            anchor_->self = nullptr;  // iterators to the old elements: their hive is gone
            take_over(o);
        } else {
            renew();
            o.renew();
        }
        return *this;
    }
    /// @brief Replaces the contents with a copy of each element of `il`.
    /// @param il The new elements.
    /// @return `*this`.
    hive_checked& operator=(std::initializer_list<value_type> il) {
        check_not_busy("operator=");
        hive_ = il;
        renew();
        return *this;
    }
    /// @brief Replaces the contents with a copy of each element of `[first, last)`.
    /// @tparam It An input iterator whose value converts to the element type.
    /// @param first The first new element.
    /// @param last The end of the new elements.
    template <std::input_iterator It>
    void assign(It first, It last) {
        check_not_busy("assign");
        hive_.assign(first, last);
        renew();
    }
    /// @brief Replaces the contents with the elements of range `rg`.
    /// @tparam R An input range whose reference type converts to the element type.
    /// @param rg The new elements.
    template <detail::compatible_range<value_type> R>
    void assign_range(R&& rg) {
        check_not_busy("assign_range");
        hive_.assign_range(std::forward<R>(rg));
        renew();
    }
    /// @brief Replaces the contents with `n` copies of `v`.
    /// @param n The number of elements.
    /// @param v The value to copy.
    void assign(size_type n, const value_type& v) {
        check_not_busy("assign");
        hive_.assign(n, v);
        renew();
    }
    /// @brief Replaces the contents with a copy of each element of `il`.
    /// @param il The new elements.
    void assign(std::initializer_list<value_type> il) {
        check_not_busy("assign");
        hive_.assign(il);
        renew();
    }
    /// @brief A copy of the allocator.
    /// @return The allocator.
    allocator_type get_allocator() const noexcept { return hive_.get_allocator(); }

    /// @brief The wrapped hive, read-only: writing to it directly would bypass the checks.
    /// @return The wrapped hive.
    // The wrapped hive, read-only (writing to it directly would bypass the checks).
    const H& base() const noexcept { return hive_; }

    // ----------------------------------------------------------------------------- iterators
    /// @brief An iterator to the first element, or end() if the hive is empty. O(1).
    /// @return The first element's iterator.
    iterator begin() noexcept { return wrap<false>(hive_.begin()); }
    /// @brief A const iterator to the first element, or end() if the hive is empty. O(1).
    /// @return The first element's iterator.
    const_iterator begin() const noexcept { return wrap<true>(hive_.begin()); }
    /// @brief The iterator past the last element. O(1).
    /// @return The end iterator.
    iterator end() noexcept { return wrap<false>(hive_.end()); }
    /// @brief The const iterator past the last element. O(1).
    /// @return The end iterator.
    const_iterator end() const noexcept { return wrap<true>(hive_.end()); }
    /// @brief A reverse iterator to the last element.
    /// @return `reverse_iterator(end())`.
    reverse_iterator rbegin() noexcept { return reverse_iterator(end()); }
    /// @brief A const reverse iterator to the last element.
    /// @return `const_reverse_iterator(end())`.
    const_reverse_iterator rbegin() const noexcept { return const_reverse_iterator(end()); }
    /// @brief The reverse iterator before the first element.
    /// @return `reverse_iterator(begin())`.
    reverse_iterator rend() noexcept { return reverse_iterator(begin()); }
    /// @brief The const reverse iterator before the first element.
    /// @return `const_reverse_iterator(begin())`.
    const_reverse_iterator rend() const noexcept { return const_reverse_iterator(begin()); }
    /// @brief A const iterator to the first element.
    /// @return `begin()`.
    const_iterator cbegin() const noexcept { return begin(); }
    /// @brief The const iterator past the last element.
    /// @return `end()`.
    const_iterator cend() const noexcept { return end(); }
    /// @brief A const reverse iterator to the last element.
    /// @return `rbegin()`.
    const_reverse_iterator crbegin() const noexcept { return rbegin(); }
    /// @brief The const reverse iterator before the first element.
    /// @return `rend()`.
    const_reverse_iterator crend() const noexcept { return rend(); }

    // ------------------------------------------------------------------------------ capacity
    /// @brief Whether the hive has no elements. O(1).
    /// @return `size() == 0`.
    bool empty() const noexcept { return hive_.empty(); }
    /// @brief The number of elements. O(1).
    /// @return The element count.
    size_type size() const noexcept { return hive_.size(); }
    /// @brief The largest number of elements the hive could hold, as far as the allocator and the difference type allow.
    /// @return The maximum size.
    size_type max_size() const noexcept { return hive_.max_size(); }
    /// @brief The number of slots in all blocks, active and reserved. O(1).
    ///
    /// Slots the scalable layouts give up to markers are not counted, so `size() <= capacity()` and
    /// inserting `capacity() - size()` elements allocates nothing.
    /// @return The total capacity.
    size_type capacity() const noexcept { return hive_.capacity(); }
    /// @brief Allocates reserved (empty) blocks until capacity() is at least `n`.
    ///
    /// No element moves and no iterator is invalidated. Throws `std::length_error` if `n > max_size()`.
    /// @param n The capacity wanted.
    void reserve(size_type n) { hive_.reserve(n); }  // invalidates nothing
    /// @brief Frees the reserved blocks, then moves the elements into fresh compact blocks if that lowers capacity().
    ///
    /// The elements move only if compacting saves space, and then every pointer, reference and
    /// iterator is invalidated. Linear in size() when they move.
    void shrink_to_fit() {
        check_not_busy("shrink_to_fit");
        renew_if_moved([&] { hive_.shrink_to_fit(); });
    }
    /// @brief Frees every reserved (empty) block. No element moves.
    void trim_capacity() noexcept { hive_.trim_capacity(); }  // invalidates nothing
    /// @brief Frees reserved (empty) blocks while capacity() stays at least `n`. No element moves.
    /// @param n The capacity to keep.
    void trim_capacity(size_type n) noexcept { hive_.trim_capacity(n); }
    /// @brief The block capacity limits in use. O(1).
    /// @return The limits.
    constexpr limits_type block_capacity_limits() const noexcept { return hive_.block_capacity_limits(); }
    /// @brief The limits used when none are given.
    ///
    /// Blocks grow from 8 slots (fewer for very large the element type) to about 1 MiB, capped at the hard limit.
    /// @return The default block capacity limits.
    static constexpr limits_type block_capacity_default_limits() noexcept {
        return H::block_capacity_default_limits();
    }
    /// @brief The widest block capacity limits this layout allows.
    /// @return `{1, max}`, where max is the most slots one block can hold for the element type.
    static constexpr limits_type block_capacity_hard_limits() noexcept {
        return H::block_capacity_hard_limits();
    }
    /// @brief Whether `l` is valid for H.
    /// @param l The limits to test.
    /// @return `H::is_within_hard_limits(l)`.
    static constexpr bool is_within_hard_limits(limits_type l) noexcept {
        return H::is_within_hard_limits(l);
    }
    /// @brief Adopts block capacity limits `l`.
    ///
    /// Only the elements of active blocks whose capacity lies outside `l` move, into new blocks within
    /// `l`; blocks within `l` keep their elements in place, and reserved blocks within `l` are kept.
    /// Pointers, references and iterators to moved elements are invalidated. If an allocation throws,
    /// nothing changes.
    /// @param l The new limits. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    void reshape(limits_type l) {
        check_not_busy("reshape");
        renew_if_moved([&] { hive_.reshape(l); });
    }

    // ----------------------------------------------------------------------------- modifiers
    /// @brief Constructs an element from `args` in a free slot, reusing an erased slot first, and returns its iterator. O(1) amortised.
    ///
    /// No other element moves, and no pointer, reference or iterator is invalidated. If the element's
    /// constructor throws, the hive is unchanged.
    /// @tparam Args The constructor argument types.
    /// @param args The arguments for the element's constructor.
    /// @return An iterator to the new element.
    template <class... Args>
    iterator emplace(Args&&... args) {
        check_not_busy("emplace");
        return inserted(hive_.emplace(std::forward<Args>(args)...));
    }
    /// @brief As emplace(), checking that the hint is a valid iterator of this hive; the hint is otherwise ignored.
    /// @tparam Args The constructor argument types.
    /// @param hint A valid iterator of this hive.
    /// @param args The arguments for the element's constructor.
    /// @return An iterator to the new element.
    template <class... Args>
    iterator emplace_hint(const_iterator hint, Args&&... args) {
        check_not_busy("emplace_hint");
        check_mine(hint, "emplace_hint(hint, ...)", true);
        return inserted(hive_.emplace_hint(hint.base_, std::forward<Args>(args)...));
    }
    /// @brief Inserts a copy of `v`, as emplace(). O(1) amortised.
    /// @param v The value to copy.
    /// @return An iterator to the new element.
    iterator insert(const value_type& v) {
        check_not_busy("insert");
        return inserted(hive_.insert(v));
    }
    /// @brief Inserts `v` by moving it, as emplace(). O(1) amortised.
    /// @param v The value to move.
    /// @return An iterator to the new element.
    iterator insert(value_type&& v) {
        check_not_busy("insert");
        return inserted(hive_.insert(std::move(v)));
    }
    /// @brief Inserts a copy of `v`, checking that the hint is a valid iterator of this hive.
    /// @param hint A valid iterator of this hive.
    /// @param v The value to copy.
    /// @return An iterator to the new element.
    iterator insert(const_iterator hint, const value_type& v) {
        check_not_busy("insert");
        check_mine(hint, "insert(hint, v)", true);
        return inserted(hive_.insert(hint.base_, v));
    }
    /// @brief Inserts `v` by moving it, checking that the hint is a valid iterator of this hive.
    /// @param hint A valid iterator of this hive.
    /// @param v The value to move.
    /// @return An iterator to the new element.
    iterator insert(const_iterator hint, value_type&& v) {
        check_not_busy("insert");
        check_mine(hint, "insert(hint, v)", true);
        return inserted(hive_.insert(hint.base_, std::move(v)));
    }
    /// @brief Inserts a copy of each element of `il`.
    /// @param il The elements to insert.
    void insert(std::initializer_list<value_type> il) {
        check_not_busy("insert");
        hive_.insert(il);
        record_new();
    }
    /// @brief Inserts each element of range `rg`. Linear in its size.
    /// @tparam R An input range whose reference type converts to the element type.
    /// @param rg The elements to insert.
    template <detail::compatible_range<value_type> R>
    void insert_range(R&& rg) {
        check_not_busy("insert_range");
        hive_.insert_range(std::forward<R>(rg));
        record_new();
    }
    /// @brief Inserts a copy of each element of `[first, last)`. Linear in their number.
    /// @tparam It An input iterator whose value converts to the element type.
    /// @param first The first element to insert.
    /// @param last The end of the elements to insert.
    template <std::input_iterator It>
    void insert(It first, It last) {
        check_not_busy("insert");
        hive_.insert(first, last);
        record_new();
    }
    /// @brief Inserts `n` copies of `v`. Linear in `n`.
    /// @param n The number of copies.
    /// @param v The value to copy.
    void insert(size_type n, const value_type& v) {
        check_not_busy("insert");
        hive_.insert(n, v);
        record_new();
    }

    /// @brief Destroys the element at `pos` and returns the iterator after it. O(1).
    ///
    /// Only pointers, references and iterators to the erased element are invalidated (and end(), if
    /// the last element is erased). The slot is reused by a later insert. A block left empty becomes a
    /// reserved block.
    /// @param pos The element to erase.
    /// @pre `pos` is a dereferenceable iterator of this hive.
    /// @return An iterator to the element after the erased one, or end().
    iterator erase(const_iterator pos) {
        check_not_busy("erase");
        check_mine(pos, "erase(pos)", false);
        const bool last = pos.address_ == last_address();
        live_.erase(pos.address_);
        auto next = hive_.erase(pos.base_);
        if (last) end_generation_ = detail::hive_checked_next_generation();
        return wrap<false>(next);
    }
    /// @brief Destroys the elements of `[first, last)`. Linear in their number.
    /// @param first The first element to erase.
    /// @param last The end of the elements to erase.
    /// @pre `[first, last)` is a valid range of this hive.
    /// @return `last`, as an iterator.
    iterator erase(const_iterator first, const_iterator last) {
        check_not_busy("erase");
        check_mine(first, "erase(first, last)", true);
        check_mine(last, "erase(first, last)", true);
        if (last.base_ < first.base_) detail::hive_checked_fail("erase(first, last)", "first is after last");
        const bool to_end = last.address_ == nullptr && first.base_ != last.base_;
        for (auto it = first.base_; it != last.base_; ++it) live_.erase(address(*it));
        auto next = hive_.erase(first.base_, last.base_);
        if (to_end) end_generation_ = detail::hive_checked_next_generation();
        return wrap<false>(next);
    }

    /// @brief Exchanges the contents, limits and (if it propagates) the allocator with `o`, in O(1).
    ///
    /// No element moves; pointers, references and iterators stay valid and now refer into the other hive.
    /// @param o The hive to swap with.
    void swap(hive_checked& o) noexcept(noexcept(std::declval<H&>().swap(std::declval<H&>()))) {
        check_not_busy("swap");
        o.check_not_busy("swap");
        if constexpr (!alloc_traits::propagate_on_container_swap::value &&
                      !alloc_traits::is_always_equal::value) {
            if (!(get_allocator() == o.get_allocator()))
                detail::hive_checked_fail("swap", "the allocators differ and do not propagate");
        }
        hive_.swap(o.hive_);
        std::swap(anchor_, o.anchor_);
        anchor_->self = this;
        o.anchor_->self = &o;
        live_.swap(o.live_);
        end_generation_ = detail::hive_checked_next_generation();
        o.end_generation_ = detail::hive_checked_next_generation();
    }
    /// @brief Exchanges two checked hives, as `a.swap(b)`.
    /// @param a The first hive.
    /// @param b The second hive.
    friend void swap(hive_checked& a, hive_checked& b) noexcept(noexcept(a.swap(b))) { a.swap(b); }

    /// @brief Destroys every element. Linear in size().
    ///
    /// The blocks become reserved blocks, so capacity() is unchanged; trim_capacity() frees them.
    void clear() noexcept {
        check_not_busy("clear");
        hive_.clear();
        live_.clear();
        end_generation_ = detail::hive_checked_next_generation();
    }

    // ---------------------------------------------------------------------------- operations
    /// @brief Moves all of `x`'s elements to the end of this hive by transferring its blocks. Linear in the number of blocks of `x`.
    ///
    /// No element moves in memory, so pointers and references to them stay valid and now refer into
    /// this hive. `x` is left empty, keeping its reserved blocks. Throws `std::length_error`, changing
    /// neither hive, if a block of `x` has a capacity outside this hive's limits.
    /// @param x The hive to take elements from.
    /// @pre The two allocators are equal.
    void splice(hive_checked& x) {
        check_not_busy("splice");
        x.check_not_busy("splice");
        if (&x == this) detail::hive_checked_fail("splice(x)", "x is *this");
        if (!(get_allocator() == x.get_allocator()))
            detail::hive_checked_fail("splice(x)", "the allocators differ");
        hive_.splice(x.hive_);  // if this throws, nothing has changed
        live_.merge(x.live_);
        // Iterators to x's elements now behave as iterators into *this.
        x.anchor_->self = nullptr;
        x.anchor_->into = anchor_;
        x.anchor_ = std::make_shared<anchor>(&x);
        end_generation_ = detail::hive_checked_next_generation();
        x.end_generation_ = detail::hive_checked_next_generation();
    }
    /// @brief As splice(HIVE&), for an rvalue.
    /// @param x The hive to take elements from.
    void splice(hive_checked&& x) { splice(x); }

    /// @brief Erases every element equal to the element before it, keeping the first of each run. Linear in size().
    /// @tparam BinaryPredicate The equality test; `std::equal_to<value_type>` by default.
    /// @param pred Returns true if its two arguments count as equal.
    /// @return The number of elements erased.
    template <class BinaryPredicate = std::equal_to<value_type>>
    size_type unique(BinaryPredicate pred = BinaryPredicate()) {
        check_not_busy("unique");
        const void* last = last_address();
        size_type n;
        {
            busy_guard g(*this);
            n = hive_.unique(std::move(pred));
        }
        if (n) {
            forget_erased();
            if (last && !live_.contains(last)) end_generation_ = detail::hive_checked_next_generation();
        }
        return n;
    }
    /// @brief Sorts the elements in place, in O(n log n) comparisons and O(n) moves.
    ///
    /// The elements stay in their slots, which receive new values: no block is allocated or freed.
    /// Indices are sorted rather than the elements, so a throwing comparison leaves the hive unchanged.
    /// The sort is not stable.
    /// @tparam Compare The ordering; `std::less<value_type>` by default.
    /// @param comp A strict weak ordering on the element type.
    template <class Compare = std::less<value_type>>
    void sort(Compare comp = Compare()) {
        check_not_busy("sort");
        {
            busy_guard g(*this);
            hive_.sort(std::move(comp));
        }
        renew();  // the standard: iterators may be invalidated
    }

    /// @brief The iterator for the element at address `p`. As H's, after checking that `p` is an element of this hive.
    /// @param p A pointer to an element of this hive.
    /// @pre `p` points to an element of this hive, as in std::hive.
    /// @return An iterator to that element.
    // p must point to an element of this hive.
    iterator get_iterator(const_pointer p) noexcept {
        check_element(p);
        return wrap<false>(hive_.get_iterator(p));
    }
    /// @brief The const iterator for the element at address `p`. As H's, after checking that `p` is an element of this hive.
    /// @param p A pointer to an element of this hive.
    /// @pre `p` points to an element of this hive, as in std::hive.
    /// @return An iterator to that element.
    const_iterator get_iterator(const_pointer p) const noexcept {
        check_element(p);
        return wrap<true>(hive_.get_iterator(p));
    }

    // ---------------------------------------------------------------------------- erasure
    ///
    /// @brief Erases every element for which `pred` returns true, as std::erase_if. Linear in size().
    /// @tparam Pred A predicate on `const T&`.
    /// @param c The hive.
    /// @param pred Returns true for the elements to erase.
    /// @return The number of elements erased.
    template <class Pred>
    friend size_type erase_if(hive_checked& c, Pred pred) {
        c.check_not_busy("erase_if");
        const void* last = c.last_address();
        bool last_erased = false;
        size_type n;
        {
            busy_guard g(c);
            n = erase_if(c.hive_, [&](auto& e) -> bool {
                if (!pred(e)) return false;
                const void* a = hive_checked::address(e);
                c.live_.erase(a);
                last_erased = last_erased || a == last;
                return true;
            });
        }
        if (last_erased) c.end_generation_ = detail::hive_checked_next_generation();
        return n;
    }
    ///
    /// @brief Erases every element equal to `value`, as std::erase. Linear in size().
    /// @tparam U The type of the value compared with.
    /// @param c The hive.
    /// @param value The value to erase.
    /// @return The number of elements erased.
    template <class U = value_type>
    friend size_type erase(hive_checked& c, const U& value) {
        return erase_if(c, [&](const auto& e) -> bool { return e == value; });
    }

    // --------------------------------------------------------------------------- extensions
#if MMJ_HIVE_EXTENSIONS
    template <bool C>
    class block_range;

    /// @brief The active blocks, in iteration order, as hive_block views (extension). O(1).
    ///
    /// Iterating every block and every element of each visits exactly what `begin()`..`end()` visits:
    /// @code
    /// for (auto b : h.blocks())
    ///     for (auto& x : b) use(x);
    /// @endcode
    /// The range is a sized forward range, a view and a borrowed range; `size()` is the number of
    /// active blocks, O(1). Reserved (empty) blocks are not included.
    /// @return A view of the active blocks.
    block_range<false> blocks() noexcept
        requires requires(H& h) { h.blocks(); }
    {
        return block_range<false>(this, hive_.blocks());
    }
    /// @brief The active blocks, in iteration order, as hive_block views of const elements (extension). O(1).
    ///
    /// Iterating every block and every element of each visits exactly what `begin()`..`end()` visits:
    /// @code
    /// for (auto b : h.blocks())
    ///     for (auto& x : b) use(x);
    /// @endcode
    /// The range is a sized forward range, a view and a borrowed range; `size()` is the number of
    /// active blocks, O(1). Reserved (empty) blocks are not included.
    /// @return A view of the active blocks.
    block_range<true> blocks() const noexcept
        requires requires(const H& h) { h.blocks(); }
    {
        return block_range<true>(this, hive_.blocks());
    }
    /// @brief The view of the block holding `*pos`, the same view blocks() gives for that block (extension). O(1).
    /// @param pos An iterator to an element of this hive.
    /// @pre `pos` is dereferenceable (not end()).
    /// @return The block's view.
    // pos must be dereferenceable.
    hive_block<iterator> block(const_iterator pos)
        requires requires(H& h, typename H::const_iterator i) { h.block(i); }
    {
        check_mine(pos, "block(pos)", false);
        return make_block<false>(hive_.block(pos.base_));
    }
    /// @brief The view of the block holding `*pos`, the same view blocks() gives for that block (extension). O(1).
    /// @param pos An iterator to an element of this hive.
    /// @pre `pos` is dereferenceable (not end()).
    /// @return The block's view.
    hive_block<const_iterator> block(const_iterator pos) const
        requires requires(const H& h, typename H::const_iterator i) { h.block(i); }
    {
        check_mine(pos, "block(pos)", false);
        return make_block<true>(hive_.block(pos.base_));
    }
    /// @brief The bytes between markers in each block, a power of two (extension).
    ///
    /// Every marker leads from an element's address to its block, which is what makes get_iterator()
    /// constant time; each costs one dead slot. Specialise hive_marker_spacing to tune it.
    /// @return The marker spacing in bytes.
    static constexpr std::size_t marker_spacing() noexcept
        requires requires { H::marker_spacing(); }
    {
        return H::marker_spacing();
    }

    /// @brief The elements as a random-access range, for the standard parallel algorithms and fast plain loops (extension).
    ///
    /// Same elements, same order as `begin()`..`end()`, but the iterators also support `it + n`,
    /// `it[n]` and O(1) `last - first`, so that `std::for_each(std::execution::par, ...)` can split
    /// the work, inside blocks too. (On the hive's own iterators libstdc++ and libc++ run it serially.)
    /// @code
    /// auto r = h.blockwise_elements();
    /// std::for_each(std::execution::par, r.begin(), r.end(), [](auto& x) { update(x); });
    /// for (auto& x : r) update(x);
    /// @endcode
    /// Making the range walks the block list once and stores 16 bytes per block: keep it in a
    /// variable rather than calling this for each end. `++` and `*` are O(1); `it + n` is
    /// O(log B) for B blocks plus a count of live slots within one block.
    /// Prefer `par` to `par_unseq` for light work: libstdc++ then steps with `++` rather than `it[n]`,
    /// which costs a few nanoseconds more per element. h.for_each(f) is the fastest serial loop.
    /// The range owns the table its iterators use, so it must outlive them. Any insertion, erasure
    /// or other change to the hive's structure invalidates both; modifying elements is fine.
    /// @return A sized, common, random-access range; it can be moved but not copied.
    /// @note This is the wrapped hive's own range: use after a change to the hive is not caught.
    auto blockwise_elements() 
        requires requires(H& h) { h.blockwise_elements(); }
    {
        return hive_.blockwise_elements();
    }
    /// @brief The elements as a random-access range, for the standard parallel algorithms and fast plain loops (extension).
    ///
    /// Same elements, same order as `begin()`..`end()`, but the iterators also support `it + n`,
    /// `it[n]` and O(1) `last - first`, so that `std::for_each(std::execution::par, ...)` can split
    /// the work, inside blocks too. (On the hive's own iterators libstdc++ and libc++ run it serially.)
    /// @code
    /// auto r = h.blockwise_elements();
    /// std::for_each(std::execution::par, r.begin(), r.end(), [](auto& x) { update(x); });
    /// for (auto& x : r) update(x);
    /// @endcode
    /// Making the range walks the block list once and stores 16 bytes per block: keep it in a
    /// variable rather than calling this for each end. `++` and `*` are O(1); `it + n` is
    /// O(log B) for B blocks plus a count of live slots within one block.
    /// Prefer `par` to `par_unseq` for light work: libstdc++ then steps with `++` rather than `it[n]`,
    /// which costs a few nanoseconds more per element. h.for_each(f) is the fastest serial loop.
    /// The range owns the table its iterators use, so it must outlive them. Any insertion, erasure
    /// or other change to the hive's structure invalidates both; modifying elements is fine.
    /// @return A sized, common, random-access range of const elements; it can be moved but not copied.
    /// @note This is the wrapped hive's own range: use after a change to the hive is not caught.
    auto blockwise_elements() const 
        requires requires(const H& h) { h.blockwise_elements(); }
    {
        return hive_.blockwise_elements();
    }
    /// @brief Calls `f(x)` for every element, in iteration order, and returns `f`, like std::for_each (extension).
    ///
    /// The same as `for (auto& x : *this) f(x)`, but each block is visited directly: here H's own for_each(), with inserting or erasing inside `f` caught.
    /// It is a member, as in index_set, because std::ranges::for_each never finds a free overload.
    /// For several threads use parallel_for_each() in hive_parallel.hpp.
    /// @tparam F A callable taking `value_type&`.
    /// @param f The function to call.
    /// @pre `f` may modify the element it is given, but must not insert into or erase from the hive.
    /// @return `f`, after the last call.
    // H's for_each, with inserting or erasing inside f caught.
    template <class F>
    F for_each(F f) {
        busy_guard g(*this);
        return hive_.for_each(std::move(f));
    }
    /// @brief Calls `f(x)` for every element, in iteration order, and returns `f`, like std::for_each (extension).
    ///
    /// The same as `for (auto& x : *this) f(x)`, but each block is visited directly: here H's own for_each(), with inserting or erasing inside `f` caught.
    /// It is a member, as in index_set, because std::ranges::for_each never finds a free overload.
    /// For several threads use parallel_for_each() in hive_parallel.hpp.
    /// @tparam F A callable taking `const value_type&`.
    /// @param f The function to call.
    /// @pre `f` may modify the element it is given, but must not insert into or erase from the hive.
    /// @return `f`, after the last call.
    template <class F>
    F for_each(F f) const {
        busy_guard g(*this);
        return hive_.for_each(std::move(f));
    }

    // What blocks() returns: H's blocks, each as a hive_block of checked iterators. Like H's, a
    // sized, common forward range, a std::ranges::view and a borrowed range.
    /// @brief What blocks() returns: H's blocks, each as a hive_block of checked iterators; a sized, common forward range, a view and a borrowed range.
    /// @tparam C true for the blocks of a const hive.
    template <bool C>
    class block_range : public detail::hive_borrowed_view {
        using base_range =
            decltype(std::declval<std::conditional_t<C, const H&, H&>>().blocks());
        using base_iterator = decltype(std::declval<const base_range&>().begin());

    public:
        using value_type = hive_block<basic_iterator<C>>;  ///< A block view of checked iterators.
        /// @brief A forward iterator over the blocks.
        class iterator {
        public:
            using iterator_concept = std::forward_iterator_tag;  ///< Forward.
            using iterator_category = std::forward_iterator_tag;  ///< Forward.
            using value_type = hive_block<basic_iterator<C>>;  ///< A block view of checked iterators.
            using reference = value_type;  ///< Block views are returned by value.
            using difference_type = std::ptrdiff_t;  ///< `std::ptrdiff_t`.

            /// @brief A singular iterator.
            iterator() = default;
            /// @brief The current block.
            /// @return Its view.
            value_type operator*() const { return hive_->template make_block<C>(*block_); }
            /// @brief Steps to the next block.
            /// @return `*this`.
            iterator& operator++() { ++block_; return *this; }
            /// @brief Steps to the next block.
            /// @return The iterator before the step.
            iterator operator++(int) { iterator t = *this; ++block_; return t; }
            friend bool operator==(const iterator& a, const iterator& b) { return a.block_ == b.block_; }

        private:
            friend class block_range;
            iterator(const hive_checked* h, base_iterator b) : hive_(h), block_(b) {}
            const hive_checked* hive_ = nullptr;
            base_iterator block_{};
        };
        /// @brief The first active block.
        /// @return An iterator to it.
        iterator begin() const { return iterator(hive_, range_.begin()); }
        /// @brief Past the last active block.
        /// @return The end iterator.
        iterator end() const { return iterator(hive_, range_.end()); }
        /// @brief The number of active blocks. O(1).
        /// @return The block count.
        std::size_t size() const noexcept { return range_.size(); }
        /// @brief Whether the hive has no active blocks.
        /// @return `size() == 0`.
        bool empty() const noexcept { return range_.empty(); }

    private:
        friend class hive_checked;
        block_range(const hive_checked* h, base_range r) : hive_(h), range_(r) {}
        const hive_checked* hive_;
        base_range range_;
    };
#endif

private:
    struct busy_guard {
        explicit busy_guard(const hive_checked& h) noexcept : hive_(h) { ++hive_.busy_; }
        ~busy_guard() { --hive_.busy_; }
        busy_guard(const busy_guard&) = delete;
        busy_guard& operator=(const busy_guard&) = delete;
        const hive_checked& hive_;
    };

    hive_checked(hive_checked&& o, const allocator_type& a, bool same_allocator)
        : hive_(std::move(o.hive_), a) {
        if (same_allocator) {
            take_over(o);
        } else {
            renew();
            o.renew();
        }
    }

    static const void* address(const value_type& e) noexcept {
        return static_cast<const void*>(std::addressof(e));
    }
    const void* last_address() const noexcept {
        return hive_.empty() ? nullptr : address(*std::prev(hive_.cend()));
    }
    // H's iterator, wrapped: valid now, so it records its element's generation.
    template <bool C>
    basic_iterator<C> wrap(base_iter<C> it) const noexcept {
        basic_iterator<C> r;
        r.base_ = it;
        r.anchor_ = anchor_;
        locate(r);
        return r;
    }
    // Records the element (or end()) at r.base_ in r.
    template <bool C>
    void locate(basic_iterator<C>& r) const noexcept {
        if (base_iter<true>(r.base_) == hive_.cend()) {
            r.address_ = nullptr;
            r.generation_ = end_generation_;
            return;
        }
        r.address_ = address(*r.base_);
        auto f = live_.find(r.address_);
        if (f == live_.end()) detail::hive_checked_fail("hive_checked", "internal error: an element without a record");
        r.generation_ = f->second;
    }
#if MMJ_HIVE_EXTENSIONS
    template <bool C>
    hive_block<basic_iterator<C>> make_block(const hive_block<base_iter<C>>& b) const {
        return hive_block<basic_iterator<C>>(wrap<C>(b.begin()), wrap<C>(b.end()), b.size(), b.capacity());
    }
#endif

    // Aborts unless it is a valid iterator of this hive (and, unless allow_end, not end()).
    void check_mine(const const_iterator& it, const char* op, bool allow_end) const {
        if (!it.anchor_) detail::hive_checked_fail(op, "default-constructed (singular) iterator");
        const hive_checked* o = it.owner();
        if (o && o != this) detail::hive_checked_fail(op, "the iterator belongs to a different hive");
        it.valid(op);
        if (!allow_end && !it.address_) detail::hive_checked_fail(op, "end() is not an element");
    }
    void check_element(const_pointer p) const noexcept {
        if (!live_.contains(static_cast<const void*>(std::to_address(p))))
            detail::hive_checked_fail("get_iterator(p)", "p does not point to an element of this hive");
    }
    void check_not_busy(const char* op) const noexcept {
        if (busy_)
            detail::hive_checked_fail(op, "the hive was changed from inside for_each, erase_if, "
                                        "unique or sort on it");
    }

    // A new element: record it; the standard invalidates end() on every insert.
    iterator inserted(base_iter<false> it) {
        live_[address(*it)] = detail::hive_checked_next_generation();
        end_generation_ = detail::hive_checked_next_generation();
        return wrap<false>(it);
    }
    // After a range insert: record each element not yet recorded.
    void record_new() {
        bool any = false;
        for (const auto& e : std::as_const(hive_)) {
            auto [f, added] = live_.try_emplace(address(e), 0);
            if (added) {
                f->second = detail::hive_checked_next_generation();
                any = true;
            }
        }
        if (any) end_generation_ = detail::hive_checked_next_generation();
    }
    // After unique: drop the records of elements that are gone.
    void forget_erased() {
        std::unordered_map<const void*, std::uint64_t> kept;
        kept.reserve(hive_.size());
        for (const auto& e : std::as_const(hive_)) kept.emplace(address(e), live_.at(address(e)));
        live_.swap(kept);
    }
    // Every element gets a new generation, and end() a new one: all iterators are invalidated.
    void renew() {
        live_.clear();
        live_.reserve(hive_.size());
        for (const auto& e : std::as_const(hive_))
            live_.emplace(address(e), detail::hive_checked_next_generation());
        end_generation_ = detail::hive_checked_next_generation();
    }
    // For reshape and shrink_to_fit, which invalidate everything only if elements move.
    template <class Op>
    void renew_if_moved(Op op) {
        std::vector<const void*> before;
        before.reserve(hive_.size());
        for (const auto& e : std::as_const(hive_)) before.push_back(address(e));
        op();
        std::size_t i = 0;
        bool moved = hive_.size() != before.size();
        for (auto it = hive_.cbegin(); !moved && it != hive_.cend(); ++it) moved = address(*it) != before[i++];
        if (moved) renew();
    }
    // After hive_ took o's blocks: take o's anchor and records, so o's iterators become ours.
    void take_over(hive_checked& o) {
        anchor_ = std::exchange(o.anchor_, std::make_shared<anchor>(&o));
        anchor_->self = this;
        live_ = std::move(o.live_);
        o.live_.clear();
        end_generation_ = detail::hive_checked_next_generation();
        o.end_generation_ = detail::hive_checked_next_generation();
    }

    H hive_;
    std::shared_ptr<anchor> anchor_ = std::make_shared<anchor>(this);
    std::unordered_map<const void*, std::uint64_t> live_;  // element address -> generation
    std::uint64_t end_generation_ = detail::hive_checked_next_generation();
    mutable int busy_ = 0;  // inside for_each, erase_if, unique or sort
};

/// @brief hive_checked<H> when MMJ_HIVE_CHECKED is 1, otherwise H: the whole build opts in with one macro.
///
/// Define MMJ_HIVE_CHECKED the same way in every translation unit, as for MMJ_HIVE_EXTENSIONS.
/// @code
/// using particles = maybe_hive_checked<hive<particle>>;   // -DMMJ_HIVE_CHECKED=1 to check
/// @endcode
/// @tparam H The hive type.
template <class H>
using maybe_hive_checked = std::conditional_t<MMJ_HIVE_CHECKED != 0, hive_checked<H>, H>;

}  // namespace mmj::containers

#endif  // MMJ_HIVE_CHECKED_HPP
