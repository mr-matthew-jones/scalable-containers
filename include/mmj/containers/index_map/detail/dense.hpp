// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// index_map/detail/dense.hpp
//
// detail::index_map_dense<K, Value>, the implementation behind
// index_map<K, Value, index_map_layout::dense> (index_map.hpp): a map from unsigned integer
// keys (indices in [0, capacity)) to values, with an interface close to std::map<K, Value>. The keys
// are an index_set; the values live in a fixed array with one slot per possible key, constructed when a key is inserted and
// destroyed when it is erased. Ordered, and constant time for insert, erase, lookup and iteration.
//
// WHEN TO USE IT
//   Wherever you would keep a std::map or std::unordered_map from vertex, tet or element indices
//   to per-index data, and a good fraction of the range has entries. Iterating visits the keys in
//   ascending order, and the keys support the index_set algebra: (m.keys() - done).for_each(...).
//
// QUICK START
//   index_map<std::uint32_t, double, index_map_layout::dense> weight(vertexCount);
//   weight[v] += 1.0;                             // inserts a default value if v is absent
//   weight.try_emplace(v, 2.0);                   // inserts only if absent
//   weight.insert_or_assign(v, 3.0);              // inserts or overwrites
//   if (auto it = weight.find(v); it != weight.end()) use(it->second);
//   for (auto [v, w] : weight) ...                // ascending keys; w is a reference
//   weight.for_each([&](VertexIndex v, double& w) { ... });   // faster, no modification
//   weight.erase(v);
//
// DIFFERENCES FROM std::map
//   * Keys must be below capacity() (set at construction, raised with reserve()). No comparator.
//     capacity() is at most max_size(): 2^32, or less when K is narrower (65,536 for uint16_t).
//     Where size_t is 32 bits, the cap is 2^32 - 1, so key 0xFFFFFFFF cannot be used there.
//   * Memory is capacity * sizeof(Value) plus the index_set (capacity / 8 bytes), whatever the
//     number of entries. Untouched slots are allocated but never written, so for a large capacity
//     the operating system typically does not commit the pages of empty regions.
//   * *it returns std::pair<const key_type, Value&> BY VALUE (there is no stored pair), so
//     `for (auto [k, v] : m)` binds v to the stored value, and it->second works. value_type is
//     that same pair of key and reference.
//   * size() is LINEAR (as for index_set): use empty() to test for "no entries".
//   * Move-only (copy with clone()). extract() empties the map into a vector of (key, value).
//   * No node handles, hints, emplace_hint, upper_bound or equal_range.
//
// GUARANTEES
//   * References and pointers to values stay valid across every insert and erase of other keys:
//     values never move. Only reserve() and shrink_to_fit() (which reallocate) invalidate them.
//   * Iterators are positions, as for index_set: no member function invalidates them, and ++ is
//     well defined after any modification. Dereferencing an iterator whose key has been erased is
//     NOT allowed: its value no longer exists. Move construction, move assignment and destruction
//     of the map invalidate all iterators.
//   * Exception safety: try_emplace, emplace, insert, insert_or_assign and operator[] construct the
//     value before inserting the key, so a throwing constructor leaves the map unchanged (strong).
//     reserve() and shrink_to_fit() are strong as well: a throwing move or copy rolls back.
//   * Thread safety as for the standard containers: const calls may overlap, a modifying call may
//     not overlap any other. Different threads may modify the values of DIFFERENT keys through
//     references at the same time; parallel_for_each (index_set/parallel.hpp) does exactly that.
//
// COMPLEXITY   (C = capacity, E = entries, W = blocks of the keys, as in index_set.hpp)
//   constructor(C)                       O(C/64)   the index_set is zeroed; value slots are not touched
//   try_emplace, emplace, insert,       O(1)      plus one Value construction (or assignment)
//     insert_or_assign, operator[]
//   find, contains, count, at           O(1)
//   erase(key), erase(iterator)         O(1)      plus one destructor
//   begin, ++, lower_bound              O(1)      as index_set iterators
//   for_each                            O(E)
//   size                                O(W)      NOT O(1)
//   clear, destructor                   O(E) destructors, or O(W) for trivially destructible Value
//   erase_if                            O(E)      one predicate call per entry
//   extract                             O(E)
//   clone                               O(C/64 + E)  E copies
//   reserve(n), shrink_to_fit           O(n/64 + E)  E moves (or copies, if the move may throw)
//
// IMPLEMENTATION NOTES (not part of the interface)
//   The value array is an array of single-member unions, so a slot has a Value's size and alignment
//   but holds no live object until construct_at is called on it. The key bit is the one source of
//   truth: a slot holds a live Value exactly when its key is in keys_.
/// @file
/// @brief The dense layout of index_map. Include mmj/containers/index_map.hpp.
#pragma once
#include "common.hpp"

#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace mmj::containers::detail {

/// @brief A map from unsigned integer keys in `[0, capacity)` to values, with one value slot per possible key: the `index_map_layout::dense` layout of index_map.
///
/// Pick it for small values or many entries. Memory is `capacity * sizeof(Value)` plus
/// `capacity / 8` bytes for the keys, whatever the number of entries (the operating system
/// typically does not commit the pages of untouched regions). References to values never move on
/// insert or erase; only reserve() and shrink_to_fit() invalidate them. size() is linear.
///
/// Use it as `index_map<K, V, index_map_layout::dense>` (index_map.hpp). The keys are an index_set,
/// so insert, erase, lookup and each iteration step take constant time, iteration is in
/// ascending key order, and the keys support set algebra through keys(). The interface is close
/// to `std::map<K, Value>`, with these differences:
///
/// - Keys must be below capacity(), set at construction and raised with reserve().
/// - `*it` returns `std::pair<const key_type, Value&>` by value, so `for (auto [k, v] : m)` binds
///   `v` to the stored value, and `it->second` works.
/// - Move-only: copy with clone(). No node handles, hints, upper_bound or equal_range.
/// - Iterators are positions, as for index_set: no member function invalidates them, but
///   dereferencing one whose key has been erased is not allowed.
/// - Thread safety as for the standard containers; different threads may modify the values of
///   different keys at the same time, which is what parallel_for_each() does.
///
/// [Benchmark results for index_map](results.html#index_map)
/// @tparam K The key type: an unsigned integer of at most 32 bits.
/// @tparam Value The value type: a non-const object type with a non-throwing destructor.
/// @see index_map, index_set
template <index_key K, class Value>
class index_map_dense {
    static_assert(std::is_object_v<Value> && !std::is_const_v<Value>, "index_map_dense: Value must be a non-const object type");
    static_assert(std::is_nothrow_destructible_v<Value>);

    union Slot {                       // storage for one Value; its lifetime is managed by hand
        Slot() {}
        ~Slot() {}
        Value v;
    };

    template <bool Const> class Iter;

public:
    using key_type    = K;  ///< The key type.
    using mapped_type = Value;  ///< The value type.
    using size_type   = std::size_t;  ///< `std::size_t`.
    using iterator       = Iter<false>;  ///< A forward iterator over the entries, ascending keys; `*it` is a value_type.
    using const_iterator = Iter<true>;  ///< A forward iterator over the entries with const values.
    using value_type     = std::pair<const key_type, Value&>;  ///< What `*it` returns, by value: the key and a reference to the value.

    /// @brief The largest capacity: every key must fit in `key_type` and in an index_set (2^32, or 65,536 for `std::uint16_t` keys).
    /// @return The maximum capacity.
    static constexpr std::size_t max_size() { return index_key_max_size<K>(); }

    /// @brief An empty map of capacity 0.
    index_map_dense() : index_map_dense(0) {}
    /// @brief An empty map for keys in `[0, capacity)`. O(capacity / 64): the value slots are allocated but not touched.
    ///
    /// Throws `std::length_error` if `capacity > max_size()`.
    /// @param capacity The capacity: every key must be below it.
    explicit index_map_dense(std::size_t capacity)
        : keys_(check_index_capacity<K>(capacity, "index_map_dense")), slots_(std::make_unique_for_overwrite<Slot[]>(capacity)) {}

    /// @brief Takes `o`'s entries in O(1); `o` is left empty with capacity 0, and usable.
    /// @param o The map to move from.
    index_map_dense(index_map_dense&& o) noexcept : keys_(std::move(o.keys_)), slots_(std::move(o.slots_)) {}
    /// @brief Replaces the entries with `o`'s in O(1); `o` is left empty with capacity 0, and usable.
    /// @param o The map to move from.
    /// @return `*this`.
    index_map_dense& operator=(index_map_dense&& o) noexcept {
        if (this != &o) {
            destroy_all();
            keys_  = std::move(o.keys_);
            slots_ = std::move(o.slots_);
        }
        return *this;
    }
    /// @brief Destroys every value. O(entries), or O(blocks) for trivially destructible values.
    ~index_map_dense() { destroy_all(); }

    // ---- Capacity and size ------------------------------------------------------------------
    /// @brief The capacity: every key is below it.
    /// @return The capacity.
    std::size_t capacity() const { return keys_.capacity(); }
    /// @brief Whether the map has no entries. O(1).
    /// @return true if empty.
    bool empty() const { return keys_.empty(); }                    // O(1)
    /// @brief The number of entries. Linear cost, as index_set::size(): use empty() to test for no entries.
    /// @return The number of entries.
    std::size_t size() const { return keys_.size(); }               // LINEAR, as index_set::size

    /// @brief The keys, read-only, as an index_set: membership, min(), max(), iteration and set expressions such as `(m.keys() & selected).for_each(f)`.
    /// @return The keys.
    const index_set& keys() const { return keys_; }

    // ---- Lookup -----------------------------------------------------------------------------
    /// @brief Whether `k` is a key; false for any `k >= capacity()`. O(1).
    /// @param k The key.
    /// @return true if `k` is a key.
    bool contains(key_type k) const { return keys_.contains(k); }   // false for k >= capacity()
    /// @brief The number of entries with key `k`, 1 or 0. O(1).
    /// @param k The key.
    /// @return 1 or 0.
    std::size_t count(key_type k) const { return keys_.count(k); }
    /// @brief The entry with key `k`, or end(). O(1).
    /// @param k The key.
    /// @return An iterator to the entry.
    iterator       find(key_type k)       { return keys_.contains(k) ? iterator(this, keys_.lower_bound(k)) : end(); }
    /// @brief The entry with key `k`, or end(). O(1).
    /// @param k The key.
    /// @return A const iterator to the entry.
    const_iterator find(key_type k) const { return keys_.contains(k) ? const_iterator(this, keys_.lower_bound(k)) : end(); }
    /// @brief The value under `k`, checked: throws `std::out_of_range` if `k` is not a key. O(1).
    /// @param k The key.
    /// @return A reference to the value.
    Value& at(key_type k) {
        if (!keys_.contains(k)) throw std::out_of_range("index_map_dense::at: key not present");
        return slots_[k].v;
    }
    /// @brief The value under `k`, checked: throws `std::out_of_range` if `k` is not a key. O(1).
    /// @param k The key.
    /// @return A const reference to the value.
    const Value& at(key_type k) const {
        if (!keys_.contains(k)) throw std::out_of_range("index_map_dense::at: key not present");
        return slots_[k].v;
    }

    // ---- Insertion (requires k < capacity()) --------------------------------------------------
    /// @brief Inserts `Value(args...)` under `k` if `k` is absent; otherwise does nothing, and `args` are not used. O(1).
    ///
    /// Strong exception guarantee: the value is constructed before the key is inserted.
    /// @tparam Args The value's constructor argument types.
    /// @param k The key.
    /// @param args The arguments for the value's constructor.
    /// @pre `k < capacity()`.
    /// @return The entry, and true if it was inserted.
    template <class... Args>
    std::pair<iterator, bool> try_emplace(key_type k, Args&&... args) {
        assert(k < capacity());
        if (keys_.contains(k)) return {iterator(this, keys_.lower_bound(k)), false};
        std::construct_at(&slots_[k].v, std::forward<Args>(args)...);   // may throw: nothing has changed
        keys_.insert(k);
        return {iterator(this, keys_.lower_bound(k)), true};
    }
    /// @brief As try_emplace(): std::map::emplace takes the key and the value's arguments separately here.
    /// @tparam Args The value's constructor argument types.
    /// @param k The key.
    /// @param args The arguments for the value's constructor.
    /// @pre `k < capacity()`.
    /// @return The entry, and true if it was inserted.
    template <class... Args>
    std::pair<iterator, bool> emplace(key_type k, Args&&... args) { return try_emplace(k, std::forward<Args>(args)...); }
    /// @brief Inserts `p.second` under `p.first` if absent, as std::map::insert(value_type).
    /// @tparam V The value type of the pair, from which a Value can be constructed.
    /// @param p The key and value.
    /// @pre `p.first < capacity()`.
    /// @return The entry, and true if it was inserted.
    template <class V>
        requires std::constructible_from<Value, V&&>
    std::pair<iterator, bool> insert(std::pair<key_type, V> p) { return try_emplace(p.first, std::move(p.second)); }
    /// @brief Inserts `v` under `k`, or assigns it to the existing value.
    /// @tparam V A type assignable and convertible to Value.
    /// @param k The key.
    /// @param v The value.
    /// @pre `k < capacity()`.
    /// @return The entry, and true if it was inserted, false if assigned.
    template <class V>
    std::pair<iterator, bool> insert_or_assign(key_type k, V&& v) {
        assert(k < capacity());
        if (keys_.contains(k)) {
            slots_[k].v = std::forward<V>(v);
            return {iterator(this, keys_.lower_bound(k)), false};
        }
        return try_emplace(k, std::forward<V>(v));
    }
    /// @brief The value under `k`, default-constructed first if `k` is absent. O(1).
    /// @param k The key.
    /// @pre `k < capacity()`.
    /// @return A reference to the value.
    Value& operator[](key_type k) requires std::default_initializable<Value> {
        assert(k < capacity());
        if (!keys_.contains(k)) {
            std::construct_at(&slots_[k].v);
            keys_.insert(k);
        }
        return slots_[k].v;
    }

    // ---- Removal ----------------------------------------------------------------------------
    /// @brief Removes `k` if present. O(1) plus one destructor.
    /// @param k The key.
    /// @return The number removed, 0 or 1.
    std::size_t erase(key_type k) {
        if (!keys_.contains(k)) return 0;
        std::destroy_at(&slots_[k].v);
        keys_.erase(k);
        return 1;
    }
    /// @brief Removes the entry at `pos`.
    /// @param pos An iterator to an entry.
    /// @return An iterator to the next entry, or end().
    iterator erase(const_iterator pos) {
        const key_type k = pos.key();
        erase(k);
        return iterator(this, keys_.lower_bound(std::size_t{k} + 1));
    }
    /// @brief Removes the entries for which `pred(key, value)` returns true, visited in ascending key order.
    /// @tparam P A predicate taking a key and a `Value&`.
    /// @param pred The predicate; it may modify the value but not the map.
    /// @return The number removed.
    template <class P>
    std::size_t erase_if(P&& pred) {
        return keys_.erase_if([&](key_type k) {
            if (!pred(k, slots_[k].v)) return false;
            std::destroy_at(&slots_[k].v);      // the key is erased right after this returns
            return true;
        });
    }
    /// @brief Removes every entry.
    void clear() {
        destroy_all();
        keys_.clear();
    }
    /// @brief Removes every entry and returns them, moved out, in ascending key order. O(entries).
    /// @return The former entries.
    std::vector<std::pair<key_type, Value>> extract() requires std::move_constructible<Value> {
        std::vector<std::pair<key_type, Value>> out;
        out.reserve(keys_.size());
        keys_.for_each([&](key_type k) { out.emplace_back(k, std::move(slots_[k].v)); });
        clear();
        return out;
    }

    // ---- Iteration --------------------------------------------------------------------------
    /// @brief An iterator to the entry with the smallest key, or end().
    /// @return The first entry's iterator.
    iterator       begin()       { return iterator(this, keys_.begin()); }
    /// @brief A const iterator to the entry with the smallest key, or end().
    /// @return The first entry's iterator.
    const_iterator begin() const { return const_iterator(this, keys_.begin()); }
    /// @brief The iterator past the last entry.
    /// @return The end iterator.
    iterator       end()         { return iterator(this, keys_.end()); }
    /// @brief The const iterator past the last entry.
    /// @return The end iterator.
    const_iterator end()   const { return const_iterator(this, keys_.end()); }
    /// @brief A const iterator to the first entry.
    /// @return `begin()`.
    const_iterator cbegin() const { return begin(); }
    /// @brief The const iterator past the last entry.
    /// @return `end()`.
    const_iterator cend()   const { return end(); }
    /// @brief The first entry with key `>= k`, or end(). O(1).
    /// @param k The key.
    /// @return An iterator to the entry.
    iterator       lower_bound(key_type k)       { return iterator(this, keys_.lower_bound(k)); }
    /// @brief The first entry with key `>= k`, or end(). O(1).
    /// @param k The key.
    /// @return A const iterator to the entry.
    const_iterator lower_bound(key_type k) const { return const_iterator(this, keys_.lower_bound(k)); }

    /// @brief Calls `f(key, value)` for each entry, ascending keys: faster than iterators. `f` may modify the values but not the map.
    /// @tparam F A callable taking a key and a `Value&`.
    /// @param f The function to call.
    template <class F> void for_each(F&& f)       { keys_.for_each([&](key_type k) { f(k, slots_[k].v); }); }
    /// @brief Calls `f(key, value)` for each entry, ascending keys.
    /// @tparam F A callable taking a key and a `const Value&`.
    /// @param f The function to call.
    template <class F> void for_each(F&& f) const { keys_.for_each([&](key_type k) { f(k, std::as_const(slots_[k].v)); }); }

    /// @brief Calls `f(key, value)` for each entry of one piece of `keys().blocks()`, for parallel loops.
    ///
    /// Pieces own disjoint keys, so tasks may modify their values concurrently:
    /// @code
    /// tbb::parallel_for(m.keys().blocks(), [&](const index_set::block_range_t& r) {
    ///     m.for_each(r, [&](std::uint32_t v, double& w) { w *= 2; });
    /// });
    /// @endcode
    /// or simply parallel_for_each(m, f) from index_map/parallel.hpp.
    /// @tparam F A callable taking a key and a `Value&`.
    /// @param r A piece of this map's `keys().blocks()`.
    /// @param f The function to call.
    template <class F> void for_each(const index_set::block_range_t& r, F&& f)       { r.for_each([&](key_type k) { f(k, slots_[k].v); }); }
    /// @brief Calls `f(key, value)` for each entry of one piece of `keys().blocks()`, with const values.
    /// @tparam F A callable taking a key and a `const Value&`.
    /// @param r A piece of this map's `keys().blocks()`.
    /// @param f The function to call.
    template <class F> void for_each(const index_set::block_range_t& r, F&& f) const { r.for_each([&](key_type k) { f(k, std::as_const(slots_[k].v)); }); }

    // ---- Copies and capacity ------------------------------------------------------------------
    /// @brief A deep copy (the class is move-only). Strong exception guarantee.
    /// @return The copy.
    index_map_dense clone() const requires std::copy_constructible<Value> {
        index_map_dense c(capacity());
        for_each([&](key_type k, const Value& v) { c.try_emplace(k, v); });
        return c;
    }
    /// @brief Raises the capacity to `newCapacity`; does nothing if it is not larger.
    ///
    /// The values move to new storage, so references to them are invalidated; iterators stay valid.
    /// Strong exception guarantee. Throws `std::length_error` above max_size().
    /// @param newCapacity The capacity wanted.
    void reserve(std::size_t newCapacity) {
        check_index_capacity<K>(newCapacity, "index_map_dense");
        if (newCapacity > capacity()) reallocate(newCapacity);
    }
    /// @brief Reduces the capacity to the largest key plus 1 (0 when empty). As reserve(), references to values are invalidated.
    void shrink_to_fit() {
        const auto hi = keys_.max();
        const std::size_t fit = hi ? std::size_t{*hi} + 1 : 0;
        if (fit < capacity()) reallocate(fit);
    }

private:
    // An index_set::const_iterator plus the map; *it pairs the key with a reference to its value.
    /// @brief The iterator and const_iterator: a position in keys() plus the map.
    /// @tparam Const true for const_iterator.
    template <bool Const>
    class Iter {
        using Map = std::conditional_t<Const, const index_map_dense, index_map_dense>;
        using Ref = std::conditional_t<Const, const Value&, Value&>;
    public:
        using iterator_concept  = std::forward_iterator_tag;  ///< A forward iterator.
        using iterator_category = std::input_iterator_tag;     ///< Legacy tag: the reference is a value.
        using value_type        = std::pair<const key_type, Ref>;  ///< The key and a reference to the value.
        using reference         = value_type;  ///< Entries are returned by value.
        using difference_type   = std::ptrdiff_t;  ///< `std::ptrdiff_t`.
        /// @brief What `it->` returns: holds the pair, so that `it->first` and `it->second` work.
        struct pointer {
            reference p;  ///< The key and a reference to the value.
            /// @brief The held pair.
            /// @return A pointer to it.
            const reference* operator->() const { return &p; }
        };

        /// @brief A singular iterator.
        Iter() = default;
        /// @brief Converts an iterator to a const_iterator.
        /// @tparam C false: the source is an iterator.
        /// @param o The iterator to convert.
        template <bool C> requires (Const && !C)
        Iter(const Iter<C>& o) : map_(o.map_), key_iter_(o.key_iter_) {}   // iterator -> const_iterator

        /// @brief The entry: its key and a reference to its value.
        /// @pre The key has not been erased.
        /// @return The entry, by value.
        reference operator*() const { const key_type k = key_type(*key_iter_); return {k, map_->slots_[k].v}; }
        /// @brief Access to `first` and `second`.
        /// @return A holder of the entry.
        pointer operator->() const { return {**this}; }
        /// @brief Steps to the next entry, ascending keys.
        /// @return `*this`.
        Iter& operator++() { ++key_iter_; return *this; }
        /// @brief Steps to the next entry.
        /// @return The iterator before the step.
        Iter operator++(int) { auto t = *this; ++*this; return t; }
        friend bool operator==(const Iter& a, const Iter& b) { return a.key_iter_ == b.key_iter_; }
        /// @brief The key at this position, without touching the value.
        /// @return The key.
        key_type key() const { return key_type(*key_iter_); }

    private:
        friend class index_map_dense;
        template <bool> friend class Iter;
        Iter(Map* m, index_set::const_iterator it) : map_(m), key_iter_(it) {}
        Map*                     map_ = nullptr;
        index_set::const_iterator key_iter_;      // refers to map_->keys_, which is never replaced, only assigned
    };

    void destroy_all() noexcept {
        if constexpr (!std::is_trivially_destructible_v<Value>)
            if (slots_) keys_.for_each([&](key_type k) { std::destroy_at(&slots_[k].v); });
    }

    // Moves every entry into new storage of capacity n (n > max key). Everything that can throw
    // happens before anything changes; a throwing move or copy destroys what was built and rethrows.
    void reallocate(std::size_t n) {
        index_set newKeys = keys_.clone(n);                              // may throw
        auto newSlots = std::make_unique_for_overwrite<Slot[]>(n);      // may throw
        std::size_t built = 0;
        try {
            keys_.for_each([&](key_type k) {
                std::construct_at(&newSlots[k].v, std::move_if_noexcept(slots_[k].v));
                ++built;
            });
        } catch (...) {
            keys_.for_each([&](key_type k) { if (built) { std::destroy_at(&newSlots[k].v); --built; } });
            throw;
        }
        destroy_all();                          // the old (moved-from or copied) values
        keys_  = std::move(newKeys);           // keys_ keeps its address, so iterators keep working
        slots_ = std::move(newSlots);
    }

    index_set keys_;                            // the source of truth: slot k is live iff k is a key
    std::unique_ptr<Slot[]> slots_;
};


}  // namespace mmj::containers::detail
