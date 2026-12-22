// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// hive_simple.hpp — hive_simple: C++26 std::hive, the simple reference
// implementation and the baseline for tests and benchmarks
// (namespace mmj::containers). Companion to hive.hpp, which is tuned for speed.
//
// hive_simple is a short, readable implementation of C++26 std::hive: the same
// stable addresses and constant-time insert, erase and iteration as hive, with
// get_iterator() finding the block in an address-ordered index in O(log B) for B
// blocks, portably (hive_address_index.hpp). Use it to learn
// how a hive works, for many small hives, where it uses the least memory, or as
// the baseline that hive is tested and measured against.
//
// What a hive is
//
//   An unordered container for objects that must stay where they are, such as
//   entities in a game or nodes owned by a pool:
//
//   * Stable addresses: inserting or erasing never moves other elements, so
//     pointers, references and iterators to them stay valid.
//   * O(1) insert and erase; erased slots are reused by later inserts.
//   * Iteration visits only live elements, skipping erased ones in O(1) per
//     step.
//
// Which one to use
//
//   hive_simple.hpp   hive_simple<T>, the reference. Short and straightforward:
//                     each iterator is a block pointer and an index, block
//                     headers sit in their own allocations, and
//                     get_iterator(p) searches an index of the blocks ordered
//                     by address, in O(log B), with no assumption about how
//                     pointers convert to integers. Read this
//                     one to learn how a hive works, or use it when simplicity
//                     matters most.
//
//   hive.hpp          hive<T, Layout>, same interface: get_iterator(p) is
//                     constant time at any size, stronger than C++26, which
//                     allows linear time, assuming a flat address space. hive_layout::bitmap indexes slots
//                     with bitmaps; hive_layout::skipfield with a skipfield,
//                     for the fastest dense iteration. See that header for how
//                     they compare.
//
// All three implement the full C++26 std::hive interface and pass the same tests.
//
// Synopsis (namespace mmj::containers)
//
//   struct hive_limits { std::size_t min, max; };  // block capacity limits
//
//   template <class T, class Allocator = std::allocator<T>>
//   class hive_simple {
//   public:
//       // types: value_type, allocator_type, size_type, difference_type,
//       //        reference, const_reference, pointer, const_pointer,
//       //        iterator, const_iterator (bidirectional),
//       //        reverse_iterator, const_reverse_iterator
//
//       // construct, copy, move, destroy
//       hive_simple();  explicit hive_simple(const Allocator&);
//       explicit hive_simple(hive_limits, const Allocator& = Allocator());
//       explicit hive_simple(size_type n, [hive_limits,] const Allocator& = Allocator());
//       hive_simple(size_type n, const T& value, [hive_limits,] const Allocator& = Allocator());
//       hive_simple(InputIt first, InputIt last, [hive_limits,] const Allocator& = Allocator());
//       hive_simple(from_range_t, R&& range, [hive_limits,] const Allocator& = Allocator());
//       hive_simple(initializer_list<T>, [hive_limits,] const Allocator& = Allocator());
//       hive_simple(const hive_simple&);  hive_simple(hive_simple&&) noexcept;  (and allocator-extended forms)
//       ~hive_simple();
//       hive_simple& operator=(const hive_simple&);  hive_simple& operator=(hive_simple&&);
//       hive_simple& operator=(initializer_list<T>);
//       void assign(InputIt first, InputIt last);  void assign_range(R&& range);
//       void assign(size_type n, const T& value);  void assign(initializer_list<T>);
//       allocator_type get_allocator() const noexcept;
//
//       // iterators
//       begin, end, cbegin, cend, rbegin, rend, crbegin, crend
//       block_range blocks() noexcept;  block_range blocks() const noexcept;  // EXTENSION
//       element_range blockwise_elements();  element_range blockwise_elements() const;  // EXTENSION
//       template <class F> F for_each(F f);  template <class F> F for_each(F f) const;  // EXTENSION
//       hive_block<iterator> block(const_iterator);  // EXTENSION, O(1); also const
//
//       // size and capacity
//       bool empty() const noexcept;  size_type size() const noexcept;
//       size_type max_size() const noexcept;  size_type capacity() const noexcept;
//       void reserve(size_type n);
//       void shrink_to_fit();
//       void trim_capacity() noexcept;  void trim_capacity(size_type n) noexcept;
//       hive_limits block_capacity_limits() const noexcept;
//       static constexpr hive_limits block_capacity_default_limits() noexcept;
//       static constexpr bool is_within_hard_limits(hive_limits) noexcept;
//       static constexpr hive_limits block_capacity_hard_limits() noexcept;
//       void reshape(hive_limits);
//
//       // modifiers
//       iterator emplace(Args&&...);  iterator emplace_hint(const_iterator, Args&&...);
//       iterator insert(const T&);  iterator insert(T&&);  (and hinted forms)
//       void insert(initializer_list<T>);  void insert_range(R&& range);
//       void insert(InputIt first, InputIt last);  void insert(size_type n, const T&);
//       iterator erase(const_iterator);  iterator erase(const_iterator, const_iterator);
//       void swap(hive&);  void clear() noexcept;
//
//       // operations
//       void splice(hive&);  void splice(hive&&);
//       size_type unique(BinaryPredicate = equal_to<T>());
//       void sort(Compare = less<T>());
//       iterator get_iterator(const_pointer) noexcept;  // O(log B), portable
//       const_iterator get_iterator(const_pointer) const noexcept;
//   };
//
//   // free functions
//   void swap(hive&, hive&);
//   size_type erase(hive&, const U& value);  size_type erase_if(hive&, Pred);
//   void parallel_for_each(hive&, F&& f);  // EXTENSION, in "hive_parallel.hpp" (oneTBB)
//
//   // iterator functions, found by ADL when called unqualified;
//   // they skip whole blocks at once
//   void advance(iterator&, n);  next(iterator, n);  prev(iterator, n);
//   difference_type distance(iterator first, iterator last);
//
// How it works
//
//   A hive is a doubly linked list of *groups* (blocks). Each group owns
//     slots[capacity]    element storage
//     skip[capacity + 1] jump-counting skipfield (0 = live element)
//   Elements are appended at index `last` of the tail group, so a group's
//   used region is [0, last). Erased slots inside that region form runs;
//   the first and last skip entry of a run hold the run length, which lets
//   ++ and -- jump over the whole run in O(1).
//
//   Every run is also a node of its group's free list. The node (prev/next
//   run-start indices) lives inside the run's first slot, so it costs no
//   extra memory. Groups with a non-empty free list are linked into the
//   hive's `erased_` list, which is where insertion looks first.
//
//   Groups that become empty move to a `reserved_` list and are reused before
//   any new allocation (this is what reserve() fills, and trim_capacity() frees).
//
// Invariants
//   * every active group has size > 0 and skip[last] == 0
//   * every active group except the tail has last == capacity
//   * group numbers increase along the active list (iterator ordering)
//
/// @file
/// @brief hive_simple: C++26 std::hive, the simple reference implementation.
#ifndef MMJ_HIVE_SIMPLE_HPP
#define MMJ_HIVE_SIMPLE_HPP

#include <cassert>
#include <algorithm>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <memory>
#include <new>
#include <numeric>
#include <ranges>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>
#include <version>

#include "hive_address_index.hpp"
#include "hive_common.hpp"

namespace mmj::containers {

/// @brief C++26 std::hive, the short, readable reference implementation, and the baseline for tests and benchmarks.
///
/// The same stable addresses and constant-time insert, erase and iteration as hive, with
/// get_iterator() searching the blocks one by one, as the standard allows. Use it to learn how
/// a hive works, for many small hives, where it uses the least memory, or as the baseline that
/// hive is tested and measured against.
///
/// It has the std::hive interface, with the same guarantees: inserting or erasing never moves
/// another element, so pointers, references and iterators to the others stay valid; insert and
/// erase are O(1), and erased slots are reused by later inserts. Iteration visits the elements
/// block by block, which is not insertion order once slots are reused.
///
/// The extensions beyond std::hive (blocks(), block() and for_each(), and
/// `advance`, `next`, `prev` and `distance` found by ADL on its iterators, which skip whole
/// blocks at once) are compiled only when `MMJ_HIVE_EXTENSIONS` is 1, the default.
///
/// [Benchmark results for hive](results.html#hive)
/// @tparam T The element type. Any object type that can be destroyed.
/// @tparam Allocator A standard allocator for `T`, stateful and fancy-pointer allocators included.
/// @see hive
template <class T, class Allocator = std::allocator<T>>
class hive_simple {
    // ==========================================================================
    // Part 1: one block
    //
    // What a block looks like: its slots and their skip counters, its header
    // (struct group), and the helpers that work on one block alone. The
    // scalable hives keep the same material in their block.hpp.
    // ==========================================================================

    // ------------------------------------------------------------------ storage
    using skip_t = std::uint16_t;
    static constexpr skip_t none = std::numeric_limits<skip_t>::max();

    struct free_node {
        skip_t prev, next;  // neighbouring run starts in this group's free list
    };

    struct alignas(std::max(alignof(T), alignof(free_node))) slot {
        std::byte bytes[std::max(sizeof(T), sizeof(free_node))];
    };

    // Links stored in memory: raw pointers for ordinary allocators, the
    // allocator's own pointer type for fancy ones (hive_link.hpp).
    using storage = detail::storage_for<Allocator>;
    struct group;
    template <class U>
    using stored = typename storage::template link<U>;
    template <class U>
    using block_link = typename storage::template block_link<U>;
    using group_link = stored<group>;

    struct group {
        stored<slot> slots = nullptr;
        block_link<skip_t> skip = nullptr;
        group_link prev = nullptr;  // active list (reserved list uses next only)
        group_link next = nullptr;
        group_link prev_erased = nullptr;  // list of groups with reusable slots
        group_link next_erased = nullptr;
        group_link index_left = nullptr;  // address index (hive_address_index.hpp)
        group_link index_right = nullptr;
        std::size_t number = 0;  // increasing along the active list
        skip_t capacity = 0;
        skip_t last = 0;  // one past the highest slot ever used
        skip_t size = 0;
        skip_t free_head = none;

        bool dense() const noexcept { return size == last; }
    };

    // Slots needed for cap elements plus the skipfield (cap + 1 counters).
    static std::size_t slot_count(std::size_t cap) noexcept {
        return cap + ((cap + 1) * sizeof(skip_t) + sizeof(slot) - 1) / sizeof(slot);
    }

    // The element in slot i (which must be live).
    static T* element(group* g, std::size_t i) noexcept {
        return std::launder(reinterpret_cast<T*>(g->slots + i));
    }

    // ------------------------------------------ the block's free list of runs
    // Each block's erased runs form a doubly linked list, keyed by each run's
    // first slot, with the links (free_node) stored in that slot.
    static free_node& node(group* g, std::size_t i) noexcept {
        return *std::launder(reinterpret_cast<free_node*>(g->slots + i));
    }
    static void put_node(group* g, std::size_t i, free_node n) noexcept {
        ::new (static_cast<void*>(g->slots + i)) free_node(n);
    }
    // Rewire n's neighbours: its predecessor's `next` := a, its successor's `prev` := b.
    static void relink(group* g, free_node n, skip_t a, skip_t b) noexcept {
        // The link that points at this node is the list head (if the node is
        // first) or its predecessor's `next`.
        skip_t& into = n.prev == none ? g->free_head : node(g, n.prev).next;
        into = a;
        if (n.next != none) {
            node(g, n.next).prev = b;
        }
    }
    // Run n now starts at index `start` instead.
    static void move_run(group* g, free_node n, std::size_t start) noexcept {
        put_node(g, start, n);
        relink(g, n, skip_t(start), skip_t(start));
    }

    // The allocator, rebound for block headers and block storage. (Declared
    // here because the iterator takes its difference_type from it.)
    using alloc_traits = std::allocator_traits<Allocator>;
    using group_alloc = typename alloc_traits::template rebind_alloc<group>;
    using slot_alloc = typename alloc_traits::template rebind_alloc<slot>;
    using group_traits = std::allocator_traits<group_alloc>;
    using slot_traits = std::allocator_traits<slot_alloc>;

    // Every allocated block, active or reserved, ordered by the address of its first slot, so
    // that get_iterator() finds the block holding a pointer in O(log B), portably.
    struct slots_key {
        const std::byte* operator()(const group* g) const noexcept {
            return reinterpret_cast<const std::byte*>(std::to_address(g->slots));
        }
    };
    using block_index = detail::address_index<group, group_link, slots_key>;

    // ==========================================================================
    // Part 2: the iterator
    //
    // A block pointer and an index. ++ and -- hop over erased runs using the
    // skip counters; the scalable hives' iterator.hpp holds the counterpart.
    // ==========================================================================

    // ----------------------------------------------------------------- iterator
    template <bool Const>
    class basic_iterator {
        friend hive_simple;
        friend class basic_iterator<!Const>;

        group* group_ = nullptr;
        std::size_t index_ = 0;

        basic_iterator(group* g, std::size_t i) noexcept : group_(g), index_(i) {}

        void enter(group* g) noexcept {
            group_ = g;
            index_ = g->skip[0];
        }

        // Number of elements in [from, to) within one group.
        static std::size_t count(const group* g, std::size_t from, std::size_t to) noexcept {
            if (g->dense()) {
                return to - from;
            }
            std::size_t n = 0;
            for (; from != to; ++n) {
                from += 1 + g->skip[from + 1];
            }
            return n;
        }

        // Linear in the number of groups crossed, plus at most one group's capacity.
        void step_forward(std::size_t n) noexcept {
            while (n != 0) {
                if (group_->dense()) {
                    std::size_t room = group_->last - index_;
                    if (n < room || !group_->next) {
                        index_ += n;
                        return;
                    }
                    n -= room;
                    enter(group_->next);
                } else if (index_ == group_->skip[0] && group_->next && n >= group_->size) {
                    n -= group_->size;
                    enter(group_->next);
                } else {
                    ++*this;
                    --n;
                }
            }
        }

        void step_back(std::size_t n) noexcept {
            while (n != 0) {
                if (group_->dense() && index_ != 0) {
                    std::size_t k = std::min(n, index_);
                    index_ -= k;
                    n -= k;
                } else if (index_ == group_->skip[0] && group_->prev && n >= group_->prev->size) {
                    n -= group_->prev->size;
                    enter(group_->prev);
                } else {
                    --*this;
                    --n;
                }
            }
        }

    public:
        using iterator_category = std::bidirectional_iterator_tag;
        using iterator_concept = std::bidirectional_iterator_tag;
        using value_type = T;
        using difference_type = typename alloc_traits::difference_type;
        using pointer = std::conditional_t<Const, const T*, T*>;
        using reference = std::conditional_t<Const, const T&, T&>;

        basic_iterator() noexcept = default;

        template <bool C>
            requires(Const && !C)
        basic_iterator(const basic_iterator<C>& o) noexcept : group_(o.group_), index_(o.index_) {}

        reference operator*() const noexcept { return *operator->(); }
        pointer operator->() const noexcept {
            return std::launder(reinterpret_cast<T*>(group_->slots + index_));
        }

        basic_iterator& operator++() noexcept {
            index_ += 1 + group_->skip[index_ + 1];
            if (index_ == group_->last && group_->next) {
                enter(group_->next);
            }
            return *this;
        }

        basic_iterator& operator--() noexcept {
            if (index_ != 0) {
                std::size_t run = group_->skip[index_ - 1];  // erased run ending just before us
                if (index_ > run) {
                    index_ -= run + 1;
                    return *this;
                }
            }
            group_ = group_->prev;
            index_ = group_->last - 1;
            index_ -= group_->skip[index_];
            return *this;
        }

        basic_iterator operator++(int) noexcept {
            auto t = *this;
            ++*this;
            return t;
        }
        basic_iterator operator--(int) noexcept {
            auto t = *this;
            --*this;
            return t;
        }

        friend bool operator==(const basic_iterator& a, const basic_iterator& b) noexcept {
            return a.group_ == b.group_ && a.index_ == b.index_;
        }
        friend std::strong_ordering operator<=>(const basic_iterator& a,
                                                const basic_iterator& b) noexcept {
            if (a.group_ == b.group_) {
                return a.index_ <=> b.index_;
            }
            return a.group_->number <=> b.group_->number;
        }

#if MMJ_HIVE_EXTENSIONS  // ADL advance/next/prev/distance are extensions
        // Fast advance/next/prev/distance, found by ADL (`using std::next; next(it, n);`).
        template <std::integral D>
        friend void advance(basic_iterator& it, D n) noexcept {
            if (n > 0) {
                it.step_forward(static_cast<std::size_t>(n));
            } else if (n < 0) {
                it.step_back(static_cast<std::size_t>(-static_cast<difference_type>(n)));
            }
        }
        friend basic_iterator next(basic_iterator it, difference_type n = 1) noexcept {
            advance(it, n);
            return it;
        }
        friend basic_iterator prev(basic_iterator it, difference_type n = 1) noexcept {
            advance(it, -n);
            return it;
        }
        friend difference_type distance(const basic_iterator& first,
                                        const basic_iterator& last) noexcept {
            if (first == last) {
                return 0;
            }
            if (last < first) {
                return -distance(last, first);
            }
            if (first.group_ == last.group_) {
                return difference_type(count(first.group_, first.index_, last.index_));
            }
            std::size_t n = count(first.group_, first.index_, first.group_->last);
            for (decltype(first.group_) g = first.group_->next; g != last.group_; g = g->next) {
                n += g->size;
            }
            return difference_type(n + count(last.group_, last.group_->skip[0], last.index_));
        }
#endif
    };

    // ==========================================================================
    // Part 3: the container
    //
    // The public interface, then the private machinery that involves the whole
    // hive: the lists of blocks, insert and erase, and allocation. The scalable
    // hives keep this in their container.hpp.
    // ==========================================================================

public:
    using value_type = T;  ///< The element type, `T`.
    using allocator_type = Allocator;  ///< The allocator type.
    using pointer = typename alloc_traits::pointer;  ///< The allocator's pointer type (a fancy pointer for some allocators).
    using const_pointer = typename alloc_traits::const_pointer;  ///< The allocator's const pointer type.
    using reference = T&;  ///< `T&`.
    using const_reference = const T&;  ///< `const T&`.
    using size_type = typename alloc_traits::size_type;  ///< The allocator's size type.
    using difference_type = typename alloc_traits::difference_type;  ///< The allocator's difference type.
    using iterator = basic_iterator<false>;  ///< A bidirectional iterator over the elements, in block order.
    using const_iterator = basic_iterator<true>;  ///< A bidirectional iterator over const elements.
    using reverse_iterator = std::reverse_iterator<iterator>;  ///< `std::reverse_iterator<iterator>`.
    using const_reverse_iterator = std::reverse_iterator<const_iterator>;  ///< `std::reverse_iterator<const_iterator>`.

    /// @brief The widest block capacity limits this layout allows.
    /// @return `{1, max}`, where max is the most slots one block can hold for `T`.
    static constexpr hive_limits block_capacity_hard_limits() noexcept {
        return {1, std::numeric_limits<skip_t>::max()};
    }
    /// @brief Whether `lim` is valid for this hive: within block_capacity_hard_limits(), with `min <= max`, as in std::hive.
    /// @param lim The limits to test.
    /// @return true if a hive can be constructed or reshaped with `lim`.
    static constexpr bool is_within_hard_limits(hive_limits lim) noexcept {
        constexpr hive_limits hl = block_capacity_hard_limits();
        return hl.min <= lim.min && lim.min <= lim.max && lim.max <= hl.max;
    }

    /// @brief The limits used when none are given.
    ///
    /// Blocks grow from 8 slots (fewer for very large `T`) to about 1 MiB, capped at the hard limit.
    /// @return The default block capacity limits.
    static constexpr hive_limits block_capacity_default_limits() noexcept {
        constexpr std::size_t fit = (std::size_t(1) << 20) / sizeof(slot);  // ~1 MiB blocks
        return {8, std::clamp<std::size_t>(fit, 8, 8192)};
    }

private:
    group_link head_ = nullptr;
    group_link tail_ = nullptr;
    group_link erased_ = nullptr;    // groups with a non-empty free list
    group_link reserved_ = nullptr;  // empty groups kept for reuse
    size_type size_ = 0;
    size_type blocks_ = 0;  // active blocks, for blocks().size()
    size_type capacity_ = 0;
    block_index index_;  // every allocated block, by address
    hive_limits limits_ = block_capacity_default_limits();
    MMJ_NO_UNIQUE_ADDRESS Allocator alloc_;

public:
    // ------------------------------------------------------ construct / destroy
    /// @brief An empty hive with a default-constructed allocator and the default limits. Allocates nothing.
    constexpr hive_simple() noexcept(noexcept(Allocator())) : hive_simple(Allocator()) {}
    /// @brief An empty hive using allocator `a`. Allocates nothing.
    /// @param a The allocator.
    constexpr explicit hive_simple(const Allocator& a) noexcept : alloc_(a) {}
    /// @brief An empty hive with block capacity limits `l`. Allocates nothing.
    /// @param l Block capacity limits for this hive. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    constexpr explicit hive_simple(hive_limits l) : hive_simple(l, Allocator()) {}
    /// @brief An empty hive with block capacity limits `l` and allocator `a`.
    /// @param l Block capacity limits for this hive. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    /// @param a The allocator.
    constexpr hive_simple(hive_limits l, const Allocator& a) : limits_(checked(l)), alloc_(a) {}

    /// @brief A hive of `n` value-initialised elements. Linear in `n`.
    /// @param n The number of elements.
    /// @param a The allocator.
    explicit hive_simple(size_type n, const Allocator& a = Allocator()) : hive_simple(n, block_capacity_default_limits(), a) {}
    /// @brief A hive of `n` value-initialised elements, with block capacity limits `l`. Linear in `n`.
    /// @param n The number of elements.
    /// @param l Block capacity limits for this hive. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    /// @param a The allocator.
    hive_simple(size_type n, hive_limits l, const Allocator& a = Allocator()) : hive_simple(l, a) {
        reserve(n);
        while (n--) {
            emplace();
        }
    }
    /// @brief A hive of `n` copies of `v`. Linear in `n`.
    /// @param n The number of elements.
    /// @param v The value to copy.
    /// @param a The allocator.
    hive_simple(size_type n, const T& v, const Allocator& a = Allocator())
        : hive_simple(n, v, block_capacity_default_limits(), a) {}
    /// @brief A hive of `n` copies of `v`, with block capacity limits `l`. Linear in `n`.
    /// @param n The number of elements.
    /// @param v The value to copy.
    /// @param l Block capacity limits for this hive. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    /// @param a The allocator.
    hive_simple(size_type n, const T& v, hive_limits l, const Allocator& a = Allocator()) : hive_simple(l, a) {
        insert(n, v);
    }

    /// @brief A hive holding a copy of each element of `[first, last)`. Linear in their number.
    /// @tparam It An input iterator whose value converts to `T`.
    /// @param first The first element to copy.
    /// @param last The end of the elements to copy.
    /// @param a The allocator.
    template <std::input_iterator It>
    hive_simple(It first, It last, const Allocator& a = Allocator())
        : hive_simple(first, last, block_capacity_default_limits(), a) {}
    /// @brief A hive holding a copy of each element of `[first, last)`, with block capacity limits `l`.
    /// @tparam It An input iterator whose value converts to `T`.
    /// @param first The first element to copy.
    /// @param last The end of the elements to copy.
    /// @param l Block capacity limits for this hive. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    /// @param a The allocator.
    template <std::input_iterator It>
    hive_simple(It first, It last, hive_limits l, const Allocator& a = Allocator()) : hive_simple(l, a) {
        insert(first, last);
    }

    /// @brief A hive holding each element of range `rg`, as `std::hive(std::from_range, rg)`. Linear in its size.
    /// @tparam R An input range whose reference type converts to `T`.
    /// @param rg The elements to insert.
    /// @param a The allocator.
    template <detail::compatible_range<T> R>
    hive_simple(from_range_t, R&& rg, const Allocator& a = Allocator())
        : hive_simple(from_range, std::forward<R>(rg), block_capacity_default_limits(), a) {}
    /// @brief A hive holding each element of range `rg`, with block capacity limits `l`.
    /// @tparam R An input range whose reference type converts to `T`.
    /// @param rg The elements to insert.
    /// @param l Block capacity limits for this hive. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    /// @param a The allocator.
    template <detail::compatible_range<T> R>
    hive_simple(from_range_t, R&& rg, hive_limits l, const Allocator& a = Allocator()) : hive_simple(l, a) {
        insert_range(std::forward<R>(rg));
    }

    /// @brief A hive holding a copy of each element of `il`.
    /// @param il The elements to copy.
    /// @param a The allocator.
    hive_simple(std::initializer_list<T> il, const Allocator& a = Allocator())
        : hive_simple(il, block_capacity_default_limits(), a) {}
    /// @brief A hive holding a copy of each element of `il`, with block capacity limits `l`.
    /// @param il The elements to copy.
    /// @param l Block capacity limits for this hive. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    /// @param a The allocator.
    hive_simple(std::initializer_list<T> il, hive_limits l, const Allocator& a = Allocator())
        : hive_simple(l, a) {
        insert_range(il);
    }

    /// @brief A copy of `o`, with `o`'s limits and an allocator from `select_on_container_copy_construction`. Linear in `o.size()`.
    ///
    /// The copy is compact: its blocks are new, so the order of elements is kept but erased slots are not.
    /// @param o The hive to copy.
    hive_simple(const hive_simple& o) : hive_simple(o, alloc_traits::select_on_container_copy_construction(o.alloc_)) {}
    /// @brief A copy of `o` using allocator `a`. Linear in `o.size()`.
    /// @param o The hive to copy.
    /// @param a The allocator.
    hive_simple(const hive_simple& o, const std::type_identity_t<Allocator>& a) : hive_simple(o.limits_, a) {
        insert_range(o);
    }
    /// @brief Takes `o`'s blocks, elements and limits in O(1); `o` is left empty.
    ///
    /// Pointers, references and iterators to `o`'s elements stay valid and now refer into this hive.
    /// @param o The hive to move from.
    hive_simple(hive_simple&& o) noexcept : limits_(o.limits_), alloc_(std::move(o.alloc_)) { steal(o); }
    /// @brief Moves `o` into a hive using allocator `a`.
    ///
    /// O(1) if `a == o.get_allocator()`, taking `o`'s blocks; otherwise each element is moved into new
    /// blocks, linear in `o.size()`. Either way `o` is empty afterwards.
    /// @param o The hive to move from.
    /// @param a The allocator.
    hive_simple(hive_simple&& o, const std::type_identity_t<Allocator>& a) : hive_simple(o.limits_, a) {
        if (alloc_ == o.alloc_) {
            steal(o);
        } else {
            insert(std::make_move_iterator(o.begin()), std::make_move_iterator(o.end()));
            o.clear();   // [hive.cons]: x.empty() is true afterwards
        }
    }

    /// @brief Destroys every element and frees every block. Linear in size() and the number of blocks.
    ~hive_simple() { release(); }

    /// @brief Replaces the contents with a copy of `o`'s elements. Linear in size() and `o.size()`.
    ///
    /// This hive keeps its own block capacity limits, as in std::hive. The allocator is copied if it
    /// propagates on copy assignment.
    /// @param o The hive to copy.
    /// @return `*this`.
    hive_simple& operator=(const hive_simple& o) {
        if (this == &o) {
            return *this;
        }
        if constexpr (alloc_traits::propagate_on_container_copy_assignment::value) {
            if (alloc_ != o.alloc_) {
                release();
            }
            alloc_ = o.alloc_;
        }
        clear();   // the limits stay this hive's own, as in std::hive
        insert_range(o);
        return *this;
    }

    /// @brief Replaces the contents with `o`'s.
    ///
    /// O(1), taking `o`'s blocks, if the allocator propagates on move assignment or the two allocators
    /// are equal; otherwise each element is moved, keeping this hive's limits. `o` is empty afterwards.
    /// @param o The hive to move from.
    /// @return `*this`.
    hive_simple& operator=(hive_simple&& o) noexcept(
        alloc_traits::propagate_on_container_move_assignment::value ||
        alloc_traits::is_always_equal::value) {
        if (this == &o) {
            return *this;
        }
        constexpr bool pocma = alloc_traits::propagate_on_container_move_assignment::value;
        if (pocma || alloc_ == o.alloc_) {
            release();
            if constexpr (pocma) {
                alloc_ = std::move(o.alloc_);
            }
            steal(o);
        } else {
            clear();   // the limits stay this hive's own, as in std::hive
            insert(std::make_move_iterator(o.begin()), std::make_move_iterator(o.end()));
            o.clear();   // std::hive: the source is empty afterwards
        }
        return *this;
    }

    /// @brief Replaces the contents with a copy of each element of `il`.
    /// @param il The new elements.
    /// @return `*this`.
    hive_simple& operator=(std::initializer_list<T> il) {
        assign(il);
        return *this;
    }

    /// @brief Replaces the contents with a copy of each element of `[first, last)`.
    /// @tparam It An input iterator whose value converts to `T`.
    /// @param first The first new element.
    /// @param last The end of the new elements.
    template <std::input_iterator It>
    void assign(It first, It last) {
        clear();
        insert(first, last);
    }
    /// @brief Replaces the contents with the elements of range `rg`.
    /// @tparam R An input range whose reference type converts to `T`.
    /// @param rg The new elements.
    template <detail::compatible_range<T> R>
    void assign_range(R&& rg) {
        clear();
        insert_range(std::forward<R>(rg));
    }
    /// @brief Replaces the contents with `n` copies of `v`.
    /// @param n The number of elements.
    /// @param v The value to copy.
    void assign(size_type n, const T& v) {
        clear();
        insert(n, v);
    }
    /// @brief Replaces the contents with a copy of each element of `il`.
    /// @param il The new elements.
    void assign(std::initializer_list<T> il) {
        clear();
        insert_range(il);
    }

    /// @brief A copy of the allocator.
    /// @return The allocator.
    allocator_type get_allocator() const noexcept { return alloc_; }

    // --------------------------------------------------------------- iterators
    /// @brief An iterator to the first element, or end() if the hive is empty. O(1).
    /// @return The first element's iterator.
    iterator begin() noexcept { return first<false>(); }
    /// @brief A const iterator to the first element, or end() if the hive is empty. O(1).
    /// @return The first element's iterator.
    const_iterator begin() const noexcept { return first<true>(); }
    /// @brief The iterator past the last element. O(1).
    /// @return The end iterator.
    iterator end() noexcept { return past_end<false>(); }
    /// @brief The const iterator past the last element. O(1).
    /// @return The end iterator.
    const_iterator end() const noexcept { return past_end<true>(); }

#if MMJ_HIVE_EXTENSIONS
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
    detail::hive_block_range<hive_simple, false> blocks() noexcept {  // EXTENSION
        return detail::hive_block_range<hive_simple, false>(this);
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
    detail::hive_block_range<hive_simple, true> blocks() const noexcept {  // EXTENSION
        return detail::hive_block_range<hive_simple, true>(this);
    }
    /// @brief The view of the block holding `*pos`, the same view blocks() gives for that block (extension). O(1).
    /// @param pos An iterator to an element of this hive.
    /// @pre `pos` is dereferenceable (not end()).
    /// @return The block's view.
    hive_block<iterator> block(const_iterator pos) noexcept {  // EXTENSION
        return detail::hive_block_range<hive_simple, false>::make(this, pos.group_);
    }
    /// @brief The view of the block holding `*pos`, the same view blocks() gives for that block (extension). O(1).
    /// @param pos An iterator to an element of this hive.
    /// @pre `pos` is dereferenceable (not end()).
    /// @return The block's view.
    hive_block<const_iterator> block(const_iterator pos) const noexcept {  // EXTENSION
        return detail::hive_block_range<hive_simple, true>::make(this, pos.group_);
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
    detail::hive_element_range<hive_simple, false> blockwise_elements() {  // EXTENSION
        return detail::hive_element_range<hive_simple, false>(this);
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
    detail::hive_element_range<hive_simple, true> blockwise_elements() const {  // EXTENSION
        return detail::hive_element_range<hive_simple, true>(this);
    }
    /// @brief Calls `f(x)` for every element, in iteration order, and returns `f`, like std::for_each (extension).
    ///
    /// The same as `for (auto& x : *this) f(x)`, but each block is visited directly: here simply a loop over each block.
    /// It is a member, as in index_set, because std::ranges::for_each never finds a free overload.
    /// For several threads use parallel_for_each() in hive_parallel.hpp.
    /// @tparam F A callable taking `T&`.
    /// @param f The function to call.
    /// @pre `f` may modify the element it is given, but must not insert into or erase from the hive.
    /// @return `f`, after the last call.
    template <class F>
    F for_each(F f) {  // EXTENSION
        return detail::hive_for_each(*this, std::move(f));
    }
    /// @brief Calls `f(x)` for every element, in iteration order, and returns `f`, like std::for_each (extension).
    ///
    /// The same as `for (auto& x : *this) f(x)`, but each block is visited directly: here simply a loop over each block.
    /// It is a member, as in index_set, because std::ranges::for_each never finds a free overload.
    /// For several threads use parallel_for_each() in hive_parallel.hpp.
    /// @tparam F A callable taking `const T&`.
    /// @param f The function to call.
    /// @pre `f` may modify the element it is given, but must not insert into or erase from the hive.
    /// @return `f`, after the last call.
    template <class F>
    F for_each(F f) const {  // EXTENSION
        return detail::hive_for_each(*this, std::move(f));
    }
#endif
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

    // ---------------------------------------------------------------- capacity
    /// @brief Whether the hive has no elements. O(1).
    /// @return `size() == 0`.
    bool empty() const noexcept { return size_ == 0; }
    /// @brief The number of elements. O(1).
    /// @return The element count.
    size_type size() const noexcept { return size_; }
    /// @brief The largest number of elements the hive could hold, as far as the allocator and the difference type allow.
    /// @return The maximum size.
    size_type max_size() const noexcept {
        return std::min<size_type>(slot_traits::max_size(slot_alloc(alloc_)),
                                   std::numeric_limits<difference_type>::max());
    }
    /// @brief The number of slots in all blocks, active and reserved. O(1).
    ///
    /// Slots the scalable layouts give up to markers are not counted, so `size() <= capacity()` and
    /// inserting `capacity() - size()` elements allocates nothing.
    /// @return The total capacity.
    size_type capacity() const noexcept { return capacity_; }

    /// @brief Allocates reserved (empty) blocks until capacity() is at least `n`.
    ///
    /// No element moves and no iterator is invalidated. Throws `std::length_error` if `n > max_size()`.
    /// @param n The capacity wanted.
    void reserve(size_type n) {
        if (n <= capacity_) {
            return;
        }
        const size_type most = max_size();
        while (capacity_ < n) {
            const detail::reserve_step step = detail::next_reserve_step(capacity_, n, limits_);
            if (n > most || step.total > most) {
                throw std::length_error("hive_simple::reserve: capacity would exceed max_size()");
            }
            push_reserved(allocate_group(step.block));
        }
    }

    /// @brief Frees the reserved blocks, then moves the elements into fresh compact blocks if that lowers capacity().
    ///
    /// The elements move only if compacting saves space, and then every pointer, reference and
    /// iterator is invalidated. Linear in size() when they move.
    void shrink_to_fit() {
        trim_capacity();
        // Capacity a compacted copy would have: full blocks plus one remainder block.
        size_type rem = size_ % limits_.max;
        size_type target = size_ - rem + (rem ? std::max<size_type>(rem, limits_.min) : 0);
        if (target < capacity_) {
            rebuild(limits_);
        }
    }

    /// @brief Frees every reserved (empty) block. No element moves.
    void trim_capacity() noexcept {
        drop_reserved_if([](const group*) { return true; });
    }
    /// @brief Frees reserved (empty) blocks while capacity() stays at least `n`. No element moves.
    /// @param n The capacity to keep.
    void trim_capacity(size_type n) noexcept {
        drop_reserved_if([&](const group* g) { return capacity_ - g->capacity >= n; });
    }

    /// @brief The block capacity limits in use. O(1).
    /// @return The limits.
    constexpr hive_limits block_capacity_limits() const noexcept { return limits_; }

    /// @brief Adopts block capacity limits `l`.
    ///
    /// Only the elements of active blocks whose capacity lies outside `l` move, into new blocks within
    /// `l`; blocks within `l` keep their elements in place, and reserved blocks within `l` are kept.
    /// Pointers, references and iterators to moved elements are invalidated. If an allocation throws,
    /// nothing changes.
    /// @param l The new limits. Throws `std::length_error` if they are outside block_capacity_hard_limits().
    void reshape(hive_limits l) {
        checked(l);
        size_type moving = 0;  // elements in active blocks outside l
        for (group* g = head_; g; g = g->next) {
            if (!within(g->capacity, l)) {
                moving += g->size;
            }
        }
        if (moving == 0) {  // every active block fits (none is empty): nothing moves
            adopt_limits(l);
        } else {
            relocate_outside(l, moving);
        }
    }

    // --------------------------------------------------------------- modifiers
    /// @brief Constructs an element from `args` in a free slot, reusing an erased slot first, and returns its iterator. O(1) amortised.
    ///
    /// No other element moves, and no pointer, reference or iterator is invalidated. If `T`'s
    /// constructor throws, the hive is unchanged.
    /// @tparam Args The constructor argument types.
    /// @param args The arguments for `T`'s constructor.
    /// @return An iterator to the new element.
    template <class... Args>
    iterator emplace(Args&&... args) {
        if (erased_) {
            return emplace_into_run(erased_, std::forward<Args>(args)...);
        }

        group* g = tail_;
        const bool new_group = !g || g->last == g->capacity;
        const bool fresh = new_group && !reserved_;
        if (new_group) {
            g = fresh ? allocate_group(next_capacity()) : static_cast<group*>(reserved_);
        }
        try {
            construct(g, g->last, std::forward<Args>(args)...);
        } catch (...) {
            if (fresh) {
                deallocate_group(g);
            }
            throw;
        }
        if (new_group) {
            if (!fresh) {
                reserved_ = g->next;
            }
            link_back(g);
        }
        std::size_t i = g->last++;
        g->skip[g->last] = 0;
        ++g->size;
        ++size_;
        return {g, i};
    }

    /// @brief As emplace(); the hint is ignored, as std::hive allows.
    /// @tparam Args The constructor argument types.
    /// @param args The arguments for `T`'s constructor.
    /// @return An iterator to the new element.
    template <class... Args>
    iterator emplace_hint(const_iterator, Args&&... args) {
        return emplace(std::forward<Args>(args)...);
    }

    /// @brief Inserts a copy of `v`, as emplace(). O(1) amortised.
    /// @param v The value to copy.
    /// @return An iterator to the new element.
    iterator insert(const T& v) { return emplace(v); }
    /// @brief Inserts `v` by moving it, as emplace(). O(1) amortised.
    /// @param v The value to move.
    /// @return An iterator to the new element.
    iterator insert(T&& v) { return emplace(std::move(v)); }
    /// @brief Inserts a copy of `v`; the hint is ignored.
    /// @param v The value to copy.
    /// @return An iterator to the new element.
    iterator insert(const_iterator, const T& v) { return emplace(v); }
    /// @brief Inserts `v` by moving it; the hint is ignored.
    /// @param v The value to move.
    /// @return An iterator to the new element.
    iterator insert(const_iterator, T&& v) { return emplace(std::move(v)); }
    /// @brief Inserts a copy of each element of `il`.
    /// @param il The elements to insert.
    void insert(std::initializer_list<T> il) { insert_range(il); }

    /// @brief Inserts each element of range `rg`. Linear in its size.
    /// @tparam R An input range whose reference type converts to `T`.
    /// @param rg The elements to insert.
    template <detail::compatible_range<T> R>
    void insert_range(R&& rg) {
        if constexpr (std::ranges::forward_range<R> || std::ranges::sized_range<R>) {
            reserve(size_ + static_cast<size_type>(std::ranges::distance(rg)));
        }
        for (auto&& x : rg) {
            emplace(std::forward<decltype(x)>(x));
        }
    }

    /// @brief Inserts a copy of each element of `[first, last)`. Linear in their number.
    /// @tparam It An input iterator whose value converts to `T`.
    /// @param first The first element to insert.
    /// @param last The end of the elements to insert.
    template <std::input_iterator It>
    void insert(It first, It last) {
        insert_range(std::ranges::subrange(std::move(first), std::move(last)));
    }

    /// @brief Inserts `n` copies of `v`. Linear in `n`.
    /// @param n The number of copies.
    /// @param v The value to copy.
    void insert(size_type n, const T& v) {
        reserve(size_ + n);
        while (n--) {
            emplace(v);
        }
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
        group* g = pos.group_;
        const std::size_t i = pos.index_;
        alloc_traits::destroy(alloc_, element(g, i));
        --size_;
        if (--g->size == 0) {  // retire the now-empty group
            group* next = g->next;
            if (g->free_head != none) {
                unlist_erased(g);
            }
            unlink(g);
            push_reserved(g);
            return next ? iterator(next, next->skip[0]) : end();
        }
        iterator next(g, i);
        ++next;  // skip[i] is still 0 here, so this is the ordinary successor
        skip_slot(g, i);
        return next;
    }

    /// @brief Destroys the elements of `[first, last)`. Linear in their number.
    /// @param first The first element to erase.
    /// @param last The end of the elements to erase.
    /// @pre `[first, last)` is a valid range of this hive.
    /// @return `last`, as an iterator.
    iterator erase(const_iterator first, const_iterator last) {
        // `last` stays valid unless it is end(), which may move when the tail group retires.
        const bool to_end = last == cend();
        iterator it = mutable_iter(first);
        while (to_end ? it != end() : it != last) {
            it = erase(it);
        }
        return to_end ? end() : mutable_iter(last);
    }

    /// @brief Exchanges the contents, limits and (if it propagates) the allocator with `o`, in O(1).
    ///
    /// No element moves; pointers, references and iterators stay valid and now refer into the other hive.
    /// @param o The hive to swap with.
    void swap(hive_simple& o) noexcept(alloc_traits::propagate_on_container_swap::value ||
                                alloc_traits::is_always_equal::value) {
        using std::swap;
        if constexpr (alloc_traits::propagate_on_container_swap::value) {
            swap(alloc_, o.alloc_);
        }
        swap(head_, o.head_);
        swap(blocks_, o.blocks_);
        swap(tail_, o.tail_);
        swap(erased_, o.erased_);
        swap(reserved_, o.reserved_);
        swap(size_, o.size_);
        swap(capacity_, o.capacity_);
        index_.swap(o.index_);
        swap(limits_, o.limits_);
    }

    /// @brief Destroys every element. Linear in size().
    ///
    /// The blocks become reserved blocks, so capacity() is unchanged; trim_capacity() frees them.
    void clear() noexcept {
        for (group* g = head_; g;) {
            group* next = g->next;
            if constexpr (!std::is_trivially_destructible_v<T>) {
                for (std::size_t i = g->skip[0]; i < g->last; i += 1 + g->skip[i + 1]) {
                    alloc_traits::destroy(alloc_, element(g, i));
                }
            }
            push_reserved(g);
            g = next;
        }
        head_ = nullptr;
        tail_ = nullptr;
        erased_ = nullptr;
        size_ = 0;
        blocks_ = 0;
    }

    // -------------------------------------------------------------- operations
    /// @brief Moves all of `x`'s elements to the end of this hive by transferring its blocks. Linear in the number of blocks of `x`.
    ///
    /// No element moves in memory, so pointers and references to them stay valid and now refer into
    /// this hive. `x` is left empty, keeping its reserved blocks. Throws `std::length_error`, changing
    /// neither hive, if a block of `x` has a capacity outside this hive's limits.
    /// @param x The hive to take elements from.
    /// @pre The two allocators are equal.
    void splice(hive_simple& x) {
        if (this == &x || !x.head_) {
            return;
        }
        for (group* g = x.head_; g; g = g->next) {
            if (!within(g->capacity, limits_)) {
                throw std::length_error("hive_simple::splice: source block capacity outside limits");
            }
        }

        if (tail_ && tail_->last < tail_->capacity) {
            seal_tail();
        }

        std::size_t number = tail_ ? tail_->number + 1 : 0;
        size_type moved = 0;
        for (group* g = x.head_; g; g = g->next) {
            g->number = number++;
            moved += g->capacity;
        }
        for (group* g = x.erased_; g;) {
            group* next = g->next_erased;
            list_erased(g);
            g = next;
        }
        // x's active blocks (never empty) join our index; its reserved blocks (empty) stay.
        index_.take_from(x.index_, [](const group* g) { return g->size != 0; });

        group_link& link = tail_ ? tail_->next : head_;

        link = x.head_;
        x.head_->prev = tail_;
        tail_ = x.tail_;
        size_ += x.size_;
        blocks_ += x.blocks_;
        capacity_ += moved;
        x.capacity_ -= moved;
        x.head_ = nullptr;
        x.tail_ = nullptr;
        x.erased_ = nullptr;
        x.size_ = 0;
        x.blocks_ = 0;
    }
    /// @brief As splice(HIVE&), for an rvalue.
    /// @param x The hive to take elements from.
    void splice(hive_simple&& x) { splice(x); }

    /// @brief Erases every element equal to the element before it, keeping the first of each run. Linear in size().
    /// @tparam BinaryPredicate The equality test; `std::equal_to<T>` by default.
    /// @param pred Returns true if its two arguments count as equal.
    /// @return The number of elements erased.
    template <class BinaryPredicate = std::equal_to<T>>
    size_type unique(BinaryPredicate pred = BinaryPredicate()) {
        const size_type before = size_;
        if (size_ < 2) {
            return 0;
        }
        for (iterator kept = begin(), it = std::next(kept); it != end();) {
            if (pred(*kept, *it)) {
                it = erase(it);
            } else {
                kept = it++;
            }
        }
        return before - size_;
    }

    /// @brief Sorts the elements in place, in O(n log n) comparisons and O(n) moves.
    ///
    /// The elements stay in their slots, which receive new values: no block is allocated or freed.
    /// Indices are sorted rather than the elements, so a throwing comparison leaves the hive unchanged.
    /// The sort is not stable.
    /// @tparam Compare The ordering; `std::less<T>` by default.
    /// @param comp A strict weak ordering on `T`.
    template <class Compare = std::less<T>>
    void sort(Compare comp = Compare()) {
        if (size_ < 2) {
            return;
        }
        using ptr_alloc = typename alloc_traits::template rebind_alloc<T*>;
        using idx_alloc = typename alloc_traits::template rebind_alloc<size_type>;

        // Sort indices rather than elements: a throwing comparison leaves the hive untouched.
        std::vector<T*, ptr_alloc> at{ptr_alloc(alloc_)};
        at.reserve(size_);
        for (T& x : *this) {
            at.push_back(std::addressof(x));
        }
        std::vector<size_type, idx_alloc> from(size_, idx_alloc(alloc_));
        std::iota(from.begin(), from.end(), size_type(0));
        std::sort(from.begin(), from.end(),
                  [&](size_type a, size_type b) { return comp(*at[a], *at[b]); });

        // Apply the permutation in place, cycle by cycle: slot j receives the value at from[j].
        for (size_type i = 0; i < size_; ++i) {
            if (from[i] == i) {
                continue;
            }
            T tmp(std::move(*at[i]));
            size_type j = i;
            for (size_type k; (k = from[j]) != i; j = k) {
                *at[j] = std::move(*at[k]);
                from[j] = j;
            }
            *at[j] = std::move(tmp);
            from[j] = j;
        }
    }

    /// @brief The iterator for the element at address `p`. Linear in the number of active blocks, which are searched one by one, as C++26 allows.
    /// @param p A pointer to an element of this hive.
    /// @pre `p` points to an element of this hive, as in std::hive.
    /// @return An iterator to that element.
    iterator get_iterator(const_pointer p) noexcept { return find<false>(p); }
    /// @brief The const iterator for the element at address `p`. Linear in the number of active blocks, which are searched one by one, as C++26 allows.
    /// @param p A pointer to an element of this hive.
    /// @pre `p` points to an element of this hive, as in std::hive.
    /// @return An iterator to that element.
    const_iterator get_iterator(const_pointer p) const noexcept { return find<true>(p); }

private:
    // ------------------------------------------------------------- iterators
    template <bool C>
    basic_iterator<C> first() const noexcept {
        return head_ ? basic_iterator<C>(head_, head_->skip[0]) : basic_iterator<C>();
    }
#if MMJ_HIVE_EXTENSIONS
    template <class, bool> friend class detail::hive_block_range;
    template <class, bool> friend class detail::hive_element_range;
    // For blockwise_elements(): see "What a hive provides" in hive_elements.hpp.
    static detail::live_window window_from(const group* g, std::size_t i) noexcept {
        const std::size_t last = g->last;
        if (g->dense() && i < last) {
            const std::size_t len = std::min<std::size_t>(last - i, 64);
            return {~std::uint64_t(0) >> (64 - len), i, i + len};
        }
        return detail::window_by_hops(i, last, [g](std::size_t k) { return g->skip[k]; });
    }
    static std::size_t live_after(const group* g, std::size_t i) noexcept {
        return i + 1 + g->skip[i + 1];
    }
    static std::size_t live_before_slot(const group* g, std::size_t i) noexcept {
        return i - 1 - g->skip[i - 1];
    }
    static std::size_t slots_end(const group* g) noexcept { return g->last; }
#endif
    // The first live element of active block g (an active block is never empty).
    template <bool C>
    basic_iterator<C> block_begin(group* g) const noexcept {
        return basic_iterator<C>(g, g->skip[0]);
    }
    template <bool C>
    basic_iterator<C> past_end() const noexcept {
        return tail_ ? basic_iterator<C>(tail_, tail_->last) : basic_iterator<C>();
    }
    static iterator mutable_iter(const_iterator it) noexcept { return {it.group_, it.index_}; }

    // The block holding p is the one with the greatest first-slot address not after p, found
    // in the address index in O(log B). std::less orders pointers into different blocks.
    template <bool C>
    basic_iterator<C> find(const_pointer p) const noexcept {
        const auto* s = reinterpret_cast<const slot*>(std::to_address(p));
        group* g = index_.floor(reinterpret_cast<const std::byte*>(s));
        if (g && std::less<const slot*>{}(s, g->slots + g->last)) {
            const std::size_t i = static_cast<std::size_t>(s - g->slots);
            return g->skip[i] == 0 ? basic_iterator<C>(g, i) : past_end<C>();
        }
        return past_end<C>();
    }

    // ------------------------------------------------------- limits / sizing
    static bool within(std::size_t cap, hive_limits l) noexcept {
        return l.min <= cap && cap <= l.max;
    }
    static constexpr hive_limits checked(hive_limits l) {
        constexpr hive_limits hard = block_capacity_hard_limits();
        if (l.min > l.max || l.min < hard.min || l.max > hard.max) {
            throw std::length_error("hive_simple: block capacity limits outside hard limits");
        }
        return l;
    }
    // Precondition: no active group lies outside `l`.
    void adopt_limits(hive_limits l) noexcept {
        limits_ = l;
        drop_reserved_if([&](const group* g) { return !within(g->capacity, l); });
    }
    // reshape() when some active blocks lie outside l: move just their elements (`moving` in
    // all) into blocks within l, which are then spliced on at the back, and free the emptied
    // blocks. Blocks already within l keep their elements where they are. Reserved blocks
    // within l are lent to the new blocks' hive, so they are used before anything is
    // allocated, and whatever is left of them comes back as reserved capacity.
    // Every allocation happens before any element moves, so if one throws nothing has
    // changed. T's constructor can only throw when move_if_noexcept copies; then the copies
    // are destroyed, and the elements, their addresses and the limits stay as they were
    // (reserved capacity may differ).
    void relocate_outside(hive_limits l, size_type moving) {
        const auto fits_new = [l](const group* g) { return within(g->capacity, l); };
        hive_simple tmp(l, alloc_);
        size_type lent = 0;
        for (group* g = reserved_; g; g = g->next) {
            if (fits_new(g)) {
                lent += g->capacity;
            }
        }
        if (moving > lent) {
            tmp.reserve(moving - lent);
        }
        give_reserved(tmp, fits_new);
        try {
            for (group* g = head_; g; g = g->next) {
                if (!fits_new(g)) {
                    for (std::size_t i = g->skip[0]; i < g->last; i += 1 + g->skip[i + 1]) {
                        tmp.emplace(std::move_if_noexcept(*element(g, i)));
                    }
                }
            }
        } catch (...) {
            tmp.clear();
            const hive_limits old = limits_;
            tmp.give_reserved(*this, [old](const group* g) { return within(g->capacity, old); });
            throw;
        }
        for (group* g = head_; g;) {
            group* next = g->next;
            if (!fits_new(g)) {
                free_active(g);
            }
            g = next;
        }
        adopt_limits(l);
        splice(tmp);  // cannot throw: all of tmp's blocks are within l
        tmp.give_reserved(*this, [](const group*) { return true; });
    }
    // Move the reserved blocks that satisfy pred to to's reserved list.
    template <class Pred>
    void give_reserved(hive_simple& to, Pred pred) noexcept {
        for (group_link* p = &reserved_; *p;) {
            group* g = *p;
            if (pred(g)) {
                *p = g->next;
                capacity_ -= g->capacity;
                to.capacity_ += g->capacity;
                index_.erase(g);
                to.index_.insert(g);
                g->next = to.reserved_;
                to.reserved_ = g;
            } else {
                p = &g->next;
            }
        }
    }
    // Destroy an active block's elements, unlink it and free it.
    void free_active(group* g) noexcept {
        if constexpr (!std::is_trivially_destructible_v<T>) {
            for (std::size_t i = g->skip[0]; i < g->last; i += 1 + g->skip[i + 1]) {
                alloc_traits::destroy(alloc_, element(g, i));
            }
        }
        if (g->free_head != none) {
            unlist_erased(g);
        }
        unlink(g);
        size_ -= g->size;
        deallocate_group(g);
    }
    size_type next_capacity() const noexcept {
        return std::clamp<size_type>(size_, limits_.min, limits_.max);
    }

    // Move every element into fresh, compact storage with limits `l`.
    void rebuild(hive_limits l) {
        hive_simple tmp(l, alloc_);
        tmp.reserve(size_);
        for (T& x : *this) {
            tmp.emplace(std::move_if_noexcept(x));
        }
        swap(tmp);  // same allocator, so only the contents move
    }

    // ------------------------------------------------------------ elements
    template <class... Args>
    void construct(group* g, std::size_t i, Args&&... args) {
        alloc_traits::construct(alloc_, reinterpret_cast<T*>(g->slots + i),
                                std::forward<Args>(args)...);
    }

    // --------------------------------------------- per-group free list of runs
    // (The node helpers that touch only one block are in part 1, with the block.)
    void push_run(group* g, std::size_t start) noexcept {
        put_node(g, start, {none, g->free_head});
        if (g->free_head == none) {
            list_erased(g);
        } else {
            node(g, g->free_head).prev = skip_t(start);
        }
        g->free_head = skip_t(start);
    }
    void drop_run(group* g, free_node n) noexcept {
        relink(g, n, n.next, n.prev);
        if (g->free_head == none) {
            unlist_erased(g);
        }
    }

    // Mark live slot i as erased, merging with neighbouring runs.
    void skip_slot(group* g, std::size_t i) noexcept {
        skip_t* s = g->skip;
        const std::size_t left = i ? s[i - 1] : 0;  // run ending at i-1
        const std::size_t right = s[i + 1];         // run starting at i+1
        const skip_t len = skip_t(left + 1 + right);
        s[i - left] = s[i + right] = len;
        if (right) {
            free_node rn = node(g, i + 1);
            if (left) {
                drop_run(g, rn);  // right run absorbed into the left one
            } else {
                move_run(g, rn, i);  // right run now starts at i
            }
        } else if (!left) {
            push_run(g, i);
        }
    }

    // Construct into the first slot of g's first free run.
    template <class... Args>
    iterator emplace_into_run(group* g, Args&&... args) {
        const std::size_t k = g->free_head;
        const free_node n = node(g, k);
        const std::size_t len = g->skip[k];
        try {
            construct(g, k, std::forward<Args>(args)...);
        } catch (...) {
            put_node(g, k, n);  // a failed constructor may have scribbled over the node
            throw;
        }
        if (len == 1) {
            drop_run(g, n);
        } else {
            move_run(g, n, k + 1);
            g->skip[k + 1] = g->skip[k + len - 1] = skip_t(len - 1);
        }
        g->skip[k] = 0;
        ++g->size;
        ++size_;
        return {g, k};
    }

    // Turn the tail's unused space into an erased run so it stays reusable after
    // another group is linked behind it.
    void seal_tail() noexcept {
        group* g = tail_;
        const std::size_t from = g->last;     // first unused slot
        const std::size_t end = g->capacity;  // one past the last slot
        const std::size_t left = g->skip[from - 1];
        g->skip[from - left] = g->skip[end - 1] = skip_t(left + end - from);
        if (!left) {
            push_run(g, from);
        }
        g->last = g->capacity;
        g->skip[end] = 0;
    }

    // ------------------------------------------------------------- group lists
    void link_back(group* g) noexcept {
        g->prev = tail_;
        g->next = nullptr;
        g->number = tail_ ? tail_->number + 1 : 0;
        group_link& link = tail_ ? tail_->next : head_;
        link = g;
        tail_ = g;
        ++blocks_;
    }
    void unlink(group* g) noexcept {
        // At either end of the list, the hive's own head_ or tail_ is the link.
        group_link& from_before = g->prev ? g->prev->next : head_;
        group_link& from_after = g->next ? g->next->prev : tail_;
        from_before = g->next;
        from_after = g->prev;
        --blocks_;
    }
    void list_erased(group* g) noexcept {
        g->prev_erased = nullptr;
        g->next_erased = erased_;
        if (erased_) {
            erased_->prev_erased = g;
        }
        erased_ = g;
    }
    void unlist_erased(group* g) noexcept {
        group_link& link = g->prev_erased ? g->prev_erased->next_erased : erased_;
        link = g->next_erased;
        if (g->next_erased) {
            g->next_erased->prev_erased = g->prev_erased;
        }
    }
    void push_reserved(group* g) noexcept {
        g->last = 0;
        g->size = 0;
        g->skip[0] = 0;
        g->free_head = none;
        g->prev = nullptr;
        g->prev_erased = nullptr;
        g->next_erased = nullptr;
        g->next = reserved_;
        reserved_ = g;
    }
    template <class Pred>
    void drop_reserved_if(Pred pred) noexcept {
        for (group_link* p = &reserved_; *p;) {
            group* g = *p;
            if (pred(g)) {
                *p = g->next;
                deallocate_group(g);
            } else {
                p = &g->next;
            }
        }
    }

    // ------------------------------------------------------------ allocation
    // The allocator's own pointers are kept: the slot storage's in g->slots
    // (a fancy link with a fancy-pointer allocator), handed back unchanged.
    group* allocate_group(size_type cap) {
        group_alloc ga(alloc_);
        slot_alloc sa(alloc_);
        const auto gp = group_traits::allocate(ga, 1);
        typename slot_traits::pointer sp;
        try {
            sp = slot_traits::allocate(sa, slot_count(cap));
        } catch (...) {
            group_traits::deallocate(ga, gp, 1);
            throw;
        }
        group* g = ::new (static_cast<void*>(std::to_address(gp))) group{};
        slot* s = std::to_address(sp);
        g->slots = sp;
        g->skip = reinterpret_cast<skip_t*>(s + cap);
        g->skip[0] = 0;  // entries past `last` are never read; appends write the next sentinel
        g->capacity = skip_t(cap);
        capacity_ += cap;
        index_.insert(g);
        return g;
    }
    void deallocate_group(group* g) noexcept {
        group_alloc ga(alloc_);
        slot_alloc sa(alloc_);
        capacity_ -= g->capacity;
        index_.erase(g);
        slot_traits::deallocate(sa,
                                detail::allocator_pointer<typename slot_traits::pointer>(g->slots),
                                slot_count(g->capacity));
        group_traits::deallocate(
            ga, std::pointer_traits<typename group_traits::pointer>::pointer_to(*g), 1);
    }

    void steal(hive_simple& o) noexcept {
        head_ = std::exchange(o.head_, nullptr);
        tail_ = std::exchange(o.tail_, nullptr);
        blocks_ = std::exchange(o.blocks_, 0);
        erased_ = std::exchange(o.erased_, nullptr);
        reserved_ = std::exchange(o.reserved_, nullptr);
        size_ = std::exchange(o.size_, 0);
        capacity_ = std::exchange(o.capacity_, 0);
        index_.steal(o.index_);
        limits_ = o.limits_;
    }

    void release() noexcept {
        clear();
        trim_capacity();
    }
};

// ---------------------------------------------------------------- free functions
///
/// @brief Exchanges the contents of two hives, as `a.swap(b)`.
/// @tparam T The element type.
/// @tparam A The allocator type.
/// @param a The first hive.
/// @param b The second hive.
template <class T, class A>
void swap(hive_simple<T, A>& a, hive_simple<T, A>& b) noexcept(noexcept(a.swap(b))) {
    a.swap(b);
}

///
/// @brief Erases every element for which `pred` returns true, as std::erase_if. Linear in size().
/// @tparam T The element type.
/// @tparam A The allocator type.
/// @tparam Pred A predicate on `const T&`.
/// @param c The hive.
/// @param pred Returns true for the elements to erase.
/// @return The number of elements erased.
template <class T, class A, class Pred>
typename hive_simple<T, A>::size_type erase_if(hive_simple<T, A>& c, Pred pred) {
    const auto before = c.size();
    [[maybe_unused]] decltype(c.size()) erased = 0;
    for (auto it = c.begin(); it != c.end();) {
        const bool erase_it = pred(*it);
        assert(c.size() == before - erased &&
               "erase_if(h, pred): pred must not insert into or erase from h");
        if (erase_it) {
            it = c.erase(it);
            ++erased;
        } else {
            ++it;
        }
    }
    return before - c.size();
}

///
/// @brief Erases every element equal to `value`, as std::erase. Linear in size().
/// @tparam T The element type.
/// @tparam A The allocator type.
/// @tparam U The type of the value compared with.
/// @param c The hive.
/// @param value The value to erase.
/// @return The number of elements erased.
template <class T, class A, class U = T>
typename hive_simple<T, A>::size_type erase(hive_simple<T, A>& c, const U& value) {
    return erase_if(c, [&](const T& e) -> bool { return e == value; });
}

// ----------------------------------------------------------- deduction guides
/// @brief Deduces the element type from an iterator pair: `hive_simple(first, last)` holds `std::iter_value_t<It>`.
/// @tparam It The input iterator type.
/// @tparam A The allocator type.
template <std::input_iterator It, class A = std::allocator<std::iter_value_t<It>>>
hive_simple(It, It, A = A()) -> hive_simple<std::iter_value_t<It>, A>;

/// @brief Deduces the element type from an iterator pair: `hive_simple(first, last)` holds `std::iter_value_t<It>`.
/// @tparam It The input iterator type.
/// @tparam A The allocator type.
template <std::input_iterator It, class A = std::allocator<std::iter_value_t<It>>>
hive_simple(It, It, hive_limits, A = A()) -> hive_simple<std::iter_value_t<It>, A>;

/// @brief Deduces the element type from a range: `hive_simple(from_range, rg)` holds `std::ranges::range_value_t<R>`.
/// @tparam R The input range type.
/// @tparam A The allocator type.
template <std::ranges::input_range R, class A = std::allocator<std::ranges::range_value_t<R>>>
hive_simple(from_range_t, R&&, A = A()) -> hive_simple<std::ranges::range_value_t<R>, A>;

/// @brief Deduces the element type from a range: `hive_simple(from_range, rg)` holds `std::ranges::range_value_t<R>`.
/// @tparam R The input range type.
/// @tparam A The allocator type.
template <std::ranges::input_range R, class A = std::allocator<std::ranges::range_value_t<R>>>
hive_simple(from_range_t, R&&, hive_limits, A = A()) -> hive_simple<std::ranges::range_value_t<R>, A>;

}  // namespace mmj::containers

#endif  // MMJ_HIVE_SIMPLE_HPP
