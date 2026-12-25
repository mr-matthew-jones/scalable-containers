// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// index_map/detail/packed.hpp
//
// detail::index_map_packed<K, Value>, the implementation behind
// index_map<K, Value, index_map_layout::packed> (index_map.hpp): the same interface as the dense
// layout (index_map/detail/dense.hpp), with the values packed into a contiguous vector of exactly size() entries instead of one slot per possible key.
// Keys are an index_set (ordered, constant time, set algebra); a slot table maps each key to the
// position of its value; erase moves the last value into the hole ("swap and pop").
//
// The packed layout of index_map keeps exactly one value per entry, in a contiguous vector, plus a
// 4-byte slot per possible key that records where each value is. Use it when values are large or
// only a small share of the keys is used, or when you want to process every value in one contiguous
// pass. The price is that values move when others are inserted or erased, so hold keys or iterators
// across changes, not references.
//
// WHICH ONE TO USE   (s = sizeof(Value), C = capacity, E = entries)
//   dense    memory  C * s                     values in key order, references never move
//   packed   memory  C * 4  +  E * (s + 4)     values packed, size() O(1), fastest unordered walk
//   packed is smaller when E / C < (s - 4) / (s + 4): never for s <= 4, below about 1/3 of
//   the keys for a double, almost always for large structs. Both use C / 8 bytes for the keys.
//
// QUICK START
//   index_map<std::uint32_t, Attrs, index_map_layout::packed> attrs(tetCount);
//   attrs.try_emplace(t, a);                      // as the dense layout / std::map
//   for (auto [t, a] : attrs) ...                 // ascending keys
//   attrs.for_each_unordered([&](TetIndex t, Attrs& a) { ... });   // contiguous, fastest
//   attrs.packed_values();                        // span of the E values, in packed order
//
// DIFFERENCES FROM THE DENSE STORAGE
//   * size() is O(1).
//   * References and pointers to values are invalidated by any insertion (the value vector may
//     grow), by any erase (the last value moves into the hole), as for std::vector, and by
//     shrink_to_fit(). reserve() changes only the key capacity and leaves references valid. Iterators are
//     positions and survive everything, as in the dense layout: an iterator finds its value again on each
//     dereference, so hold iterators or keys, not references, across modifications.
//   * Ordered iteration (iterators, for_each) reaches each value through the slot table, so it is
//     slower than the dense layout's when values are scattered. Use for_each_unordered or packed_values()
//     when the order does not matter.
//   * erase gives the basic guarantee if Value's move assignment throws (the map stays consistent
//     and the key stays present); insertions are strong unless Value's move constructor throws and
//     Value is not copyable (the std::vector rule).
//
// COMPLEXITY   (as the dense layout, except:)
//   size                    O(1)
//   constructor(C), reserve(n) O(C/64), O(n/64 + E)   the slot table is allocated, never zeroed
//   insertion               O(1) amortised         the value vector may grow
//   erase                   O(1)                   one move assignment
//   for_each_unordered      O(E)                   contiguous
//   clear                   O(E)
//
// IMPLEMENTATION NOTES (not part of the interface)
//   Invariant (checked by validate()): keyOf_[i] is the key of values_[i]; slot_[keyOf_[i]] == i;
//   keys_ holds exactly the keys in keyOf_. slot_[k] is indeterminate for every non-key and is never
//   read for one.
/// @file
/// @brief The packed layout of index_map. Include mmj/containers/index_map.hpp.
#pragma once
#include "common.hpp"

#include <memory>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace mmj::containers::detail {

/// @brief A map from unsigned integer keys in `[0, capacity)` to values packed into one contiguous vector: the `index_map_layout::packed` layout of index_map.
///
/// Pick it for large values or few entries. Memory is `capacity * 4 + entries * (sizeof(Value) + 4)`
/// plus `capacity / 8` bytes for the keys. size() is O(1), and for_each_unordered() is one
/// contiguous pass. Erase moves the last value into the hole, so references to values can move.
///
/// Use it as `index_map<K, V, index_map_layout::packed>` (index_map.hpp). The keys are an index_set,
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
class index_map_packed {
    static_assert(std::is_object_v<Value> && !std::is_const_v<Value>, "index_map_packed: Value must be a non-const object type");
    static_assert(std::is_nothrow_destructible_v<Value>);
    template <bool Const> class Iter;
    using pos_type = std::uint32_t;    // a position in values_; values_ never exceeds max_size()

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
    index_map_packed() : index_map_packed(0) {}
    /// @brief An empty map for keys in `[0, capacity)`. O(capacity / 64): the slot table is allocated but not touched.
    ///
    /// Throws `std::length_error` if `capacity > max_size()`.
    /// @param capacity The capacity: every key must be below it.
    explicit index_map_packed(std::size_t capacity)
        : keys_(check_index_capacity<K>(capacity, "index_map_packed")), slot_(std::make_unique_for_overwrite<pos_type[]>(capacity)) {}
    /// @brief Takes `o`'s entries in O(1); `o` is left empty with capacity 0, and usable.
    /// @param o The map to move from.
    index_map_packed(index_map_packed&& o) noexcept
        : keys_(std::move(o.keys_)), slot_(std::move(o.slot_)), values_(std::move(o.values_)), keyOf_(std::move(o.keyOf_)) {
        o.values_.clear();
        o.keyOf_.clear();
    }
    /// @brief Replaces the entries with `o`'s in O(1); `o` is left empty with capacity 0, and usable.
    /// @param o The map to move from.
    /// @return `*this`.
    index_map_packed& operator=(index_map_packed&& o) noexcept {
        if (this != &o) {
            keys_   = std::move(o.keys_);
            slot_   = std::move(o.slot_);
            values_ = std::move(o.values_);
            keyOf_  = std::move(o.keyOf_);
            o.values_.clear();                     // the source must match its emptied keys
            o.keyOf_.clear();
        }
        return *this;
    }

    // ---- Capacity and size ------------------------------------------------------------------
    /// @brief The capacity: every key is below it.
    /// @return The capacity.
    std::size_t capacity() const { return keys_.capacity(); }
    /// @brief Whether the map has no entries. O(1).
    /// @return true if empty.
    bool empty() const { return keys_.empty(); }                    // O(1)
    /// @brief The number of entries. O(1).
    /// @return The number of entries.
    std::size_t size() const { return values_.size(); }             // O(1)
    /// @brief The keys, read-only, as an index_set: membership, min(), max(), iteration and set expressions such as `(m.keys() & selected).for_each(f)`.
    /// @return The keys.
    const index_set& keys() const { return keys_; }

    // ---- Lookup -----------------------------------------------------------------------------
    /// @brief Whether `k` is a key; false for any `k >= capacity()`. O(1).
    /// @param k The key.
    /// @return true if `k` is a key.
    bool contains(key_type k) const { return keys_.contains(k); }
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
        if (!keys_.contains(k)) throw std::out_of_range("index_map_packed::at: key not present");
        return values_[slot_[k]];
    }
    /// @brief The value under `k`, checked: throws `std::out_of_range` if `k` is not a key. O(1).
    /// @param k The key.
    /// @return A const reference to the value.
    const Value& at(key_type k) const {
        if (!keys_.contains(k)) throw std::out_of_range("index_map_packed::at: key not present");
        return values_[slot_[k]];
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
        keyOf_.push_back(k);                                            // may throw: nothing changed
        try {
            values_.emplace_back(std::forward<Args>(args)...);
        } catch (...) {
            keyOf_.pop_back();
            throw;
        }
        slot_[k] = pos_type(values_.size() - 1);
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
            values_[slot_[k]] = std::forward<V>(v);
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
        if (!keys_.contains(k)) try_emplace(k);
        return values_[slot_[k]];
    }

    // ---- Removal ----------------------------------------------------------------------------
    /// @brief Removes `k` if present. O(1) plus one destructor. The last value moves into the hole.
    /// @param k The key.
    /// @return The number removed, 0 or 1.
    std::size_t erase(key_type k) {
        if (!keys_.contains(k)) return 0;
        erase_value(k);                                                  // may throw: nothing changed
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
            if (!pred(k, values_[slot_[k]])) return false;
            erase_value(k);                      // the key is erased right after this returns
            return true;
        });
    }
    /// @brief Removes every entry.
    void clear() {
        values_.clear();
        keyOf_.clear();
        keys_.clear();
    }
    /// @brief Removes every entry and returns them, moved out, in ascending key order. O(entries).
    /// @return The former entries.
    std::vector<std::pair<key_type, Value>> extract() requires std::move_constructible<Value> {
        std::vector<std::pair<key_type, Value>> out;
        out.reserve(values_.size());
        keys_.for_each([&](key_type k) { out.emplace_back(k, std::move(values_[slot_[k]])); });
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
    template <class F> void for_each(F&& f)       { keys_.for_each([&](key_type k) { f(k, values_[slot_[k]]); }); }
    /// @brief Calls `f(key, value)` for each entry, ascending keys.
    /// @tparam F A callable taking a key and a `const Value&`.
    /// @param f The function to call.
    template <class F> void for_each(F&& f) const { keys_.for_each([&](key_type k) { f(k, std::as_const(values_[slot_[k]])); }); }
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
    template <class F> void for_each(const index_set::block_range_t& r, F&& f)       { r.for_each([&](key_type k) { f(k, values_[slot_[k]]); }); }
    /// @brief Calls `f(key, value)` for each entry of one piece of `keys().blocks()`, with const values.
    /// @tparam F A callable taking a key and a `const Value&`.
    /// @param r A piece of this map's `keys().blocks()`.
    /// @param f The function to call.
    template <class F> void for_each(const index_set::block_range_t& r, F&& f) const { r.for_each([&](key_type k) { f(k, std::as_const(values_[slot_[k]])); }); }

    /// @brief Calls `f(key, value)` for each entry in packed (unspecified) order: one contiguous pass, the fastest traversal.
    /// @tparam F A callable taking a key and a `Value&`.
    /// @param f The function to call; it may modify the values but not the map.
    template <class F> void for_each_unordered(F&& f)       { for (std::size_t i = 0; i < values_.size(); ++i) f(keyOf_[i], values_[i]); }
    /// @brief Calls `f(key, value)` for each entry in packed order, with const values.
    /// @tparam F A callable taking a key and a `const Value&`.
    /// @param f The function to call.
    template <class F> void for_each_unordered(F&& f) const { for (std::size_t i = 0; i < values_.size(); ++i) f(keyOf_[i], std::as_const(values_[i])); }
    /// @brief The values in packed order: `packed_keys()[i]` is the key of `packed_values()[i]`. Invalidated by any insertion or erase.
    /// @return A span of the values.
    std::span<Value>          packed_values()       { return values_; }
    /// @brief The values in packed order, const.
    /// @return A span of the values.
    std::span<const Value>    packed_values() const { return values_; }
    /// @brief The keys in packed order: `packed_keys()[i]` is the key of `packed_values()[i]`. Invalidated by any insertion or erase.
    /// @return A span of the keys.
    std::span<const key_type> packed_keys()   const { return keyOf_; }

    // ---- Copies and capacity ------------------------------------------------------------------
    /// @brief A deep copy (the class is move-only). Strong exception guarantee.
    /// @return The copy.
    index_map_packed clone() const requires std::copy_constructible<Value> {
        index_map_packed c(capacity());
        c.values_ = values_;                                            // may throw: c is discarded
        c.keyOf_  = keyOf_;
        c.keys_   = keys_.clone();
        for (std::size_t i = 0; i < keyOf_.size(); ++i) c.slot_[keyOf_[i]] = pos_type(i);
        return c;
    }
    /// @brief Raises the key capacity to `newCapacity`; does nothing if it is not larger.
    ///
    /// Values do not move, so references stay valid. Strong exception guarantee. Throws
    /// `std::length_error` above max_size().
    /// @param newCapacity The capacity wanted.
    void reserve(std::size_t newCapacity) {
        check_index_capacity<K>(newCapacity, "index_map_packed");
        if (newCapacity > capacity()) resize_keys(newCapacity, [&] { keys_.reserve(newCapacity); });
    }
    /// @brief Reduces the key capacity to the largest key plus 1 (0 when empty), and releases spare value storage, which invalidates references to values.
    void shrink_to_fit() {
        const auto hi = keys_.max();
        const std::size_t fit = hi ? std::size_t{*hi} + 1 : 0;
        if (fit < capacity()) resize_keys(fit, [&] { keys_.shrink_to_fit(); });
        values_.shrink_to_fit();
        keyOf_.shrink_to_fit();
    }

    /// @brief Checks the internal invariant, for tests and debugging. O(capacity / 64 + entries).
    /// @return true if consistent.
    bool validate() const {
        if (keyOf_.size() != values_.size() || keys_.size() != values_.size() || !keys_.validate()) return false;
        for (std::size_t i = 0; i < keyOf_.size(); ++i)
            if (!keys_.contains(keyOf_[i]) || slot_[keyOf_[i]] != i) return false;
        return true;
    }

private:
    /// @brief The iterator and const_iterator: a position in keys() plus the map.
    /// @tparam Const true for const_iterator.
    template <bool Const>
    class Iter {
        using Map = std::conditional_t<Const, const index_map_packed, index_map_packed>;
        using Ref = std::conditional_t<Const, const Value&, Value&>;
    public:
        using iterator_concept  = std::forward_iterator_tag;  ///< A forward iterator.
        using iterator_category = std::input_iterator_tag;  ///< Legacy tag: the reference is a value.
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
        Iter(const Iter<C>& o) : map_(o.map_), key_iter_(o.key_iter_) {}

        // Looks the value up again on every dereference, so it survives moves of the values.
        /// @brief The entry: its key and a reference to its value.
        /// @pre The key has not been erased.
        /// @return The entry, by value.
        reference operator*() const { const key_type k = key_type(*key_iter_); return {k, map_->values_[map_->slot_[k]]}; }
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
        friend class index_map_packed;
        template <bool> friend class Iter;
        Iter(Map* m, index_set::const_iterator it) : map_(m), key_iter_(it) {}
        Map*                     map_ = nullptr;
        index_set::const_iterator key_iter_;
    };

    // Removes k's value by moving the last value into its place ("swap and pop"). Leaves keys_ alone:
    // the caller erases k from it. Only the move assignment can throw, and it comes first.
    void erase_value(key_type k) {
        const pos_type pos = slot_[k];
        const std::size_t last = values_.size() - 1;
        if (pos != last) {
            values_[pos] = std::move(values_[last]);                    // may throw: nothing changed yet
            const key_type moved = keyOf_[last];
            keyOf_[pos]  = moved;
            slot_[moved] = pos;
        }
        values_.pop_back();
        keyOf_.pop_back();
    }

    // Replaces the slot table with one of capacity n, then changes keys_ with resizeSet (which has
    // the strong guarantee). Only the allocation can throw, and it comes first.
    template <class F>
    void resize_keys(std::size_t n, F resizeSet) {
        auto newSlot = std::make_unique_for_overwrite<pos_type[]>(n);  // may throw: nothing changed
        resizeSet();                                                    // strong: may throw, then unchanged
        for (std::size_t i = 0; i < keyOf_.size(); ++i) newSlot[keyOf_[i]] = pos_type(i);
        slot_ = std::move(newSlot);
    }

    index_set keys_;                                // the keys in keyOf_, for order and set algebra
    std::unique_ptr<pos_type[]> slot_;             // slot_[k]: position of k's value (keys only)
    std::vector<Value>    values_;                 // packed values
    std::vector<key_type> keyOf_;                  // keyOf_[i]: the key of values_[i]
};


}  // namespace mmj::containers::detail
