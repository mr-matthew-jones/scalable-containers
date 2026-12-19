// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// index_map_packed.hpp
//
// detail::index_map_packed<K, Value>, the implementation behind
// index_map<K, Value, index_map_layout::packed> (index_map.hpp): the same interface as the dense
// layout (index_map_dense.hpp), with the values packed into a contiguous vector of exactly size() entries instead of one slot per possible key.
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
#pragma once
#include "index_map_common.hpp"

#include <memory>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace mmj::containers::detail {

template <index_key K, class Value>
class index_map_packed {
    static_assert(std::is_object_v<Value> && !std::is_const_v<Value>, "index_map_packed: Value must be a non-const object type");
    static_assert(std::is_nothrow_destructible_v<Value>);
    template <bool Const> class Iter;
    using pos_type = std::uint32_t;    // a position in values_; values_ never exceeds max_size()

public:
    using key_type    = K;
    using mapped_type = Value;
    using size_type   = std::size_t;
    using iterator       = Iter<false>;
    using const_iterator = Iter<true>;
    using value_type     = std::pair<const key_type, Value&>;   // what *it returns (by value)

    // The largest capacity: every key must fit in key_type and in an index_set.
    static constexpr std::size_t max_size() { return index_key_max_size<K>(); }

    index_map_packed() : index_map_packed(0) {}
    // Complexity: O(C/64)   the slot table is allocated but not touched.
    explicit index_map_packed(std::size_t capacity)
        : keys_(check_index_capacity<K>(capacity, "index_map_packed")), slot_(std::make_unique_for_overwrite<pos_type[]>(capacity)) {}
    // Moves leave the source empty with capacity 0, and usable. Iterators are invalidated.
    index_map_packed(index_map_packed&& o) noexcept
        : keys_(std::move(o.keys_)), slot_(std::move(o.slot_)), values_(std::move(o.values_)), keyOf_(std::move(o.keyOf_)) {
        o.values_.clear();
        o.keyOf_.clear();
    }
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
    std::size_t capacity() const { return keys_.capacity(); }
    bool empty() const { return keys_.empty(); }                    // O(1)
    std::size_t size() const { return values_.size(); }             // O(1)
    // The keys, read-only (see index_map_dense::keys).
    const index_set& keys() const { return keys_; }

    // ---- Lookup -----------------------------------------------------------------------------
    bool contains(key_type k) const { return keys_.contains(k); }
    std::size_t count(key_type k) const { return keys_.count(k); }
    iterator       find(key_type k)       { return keys_.contains(k) ? iterator(this, keys_.lower_bound(k)) : end(); }
    const_iterator find(key_type k) const { return keys_.contains(k) ? const_iterator(this, keys_.lower_bound(k)) : end(); }
    Value& at(key_type k) {
        if (!keys_.contains(k)) throw std::out_of_range("index_map_packed::at: key not present");
        return values_[slot_[k]];
    }
    const Value& at(key_type k) const {
        if (!keys_.contains(k)) throw std::out_of_range("index_map_packed::at: key not present");
        return values_[slot_[k]];
    }

    // ---- Insertion (requires k < capacity()) --------------------------------------------------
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
    template <class... Args>
    std::pair<iterator, bool> emplace(key_type k, Args&&... args) { return try_emplace(k, std::forward<Args>(args)...); }
    template <class V>
        requires std::constructible_from<Value, V&&>
    std::pair<iterator, bool> insert(std::pair<key_type, V> p) { return try_emplace(p.first, std::move(p.second)); }
    template <class V>
    std::pair<iterator, bool> insert_or_assign(key_type k, V&& v) {
        assert(k < capacity());
        if (keys_.contains(k)) {
            values_[slot_[k]] = std::forward<V>(v);
            return {iterator(this, keys_.lower_bound(k)), false};
        }
        return try_emplace(k, std::forward<V>(v));
    }
    Value& operator[](key_type k) requires std::default_initializable<Value> {
        assert(k < capacity());
        if (!keys_.contains(k)) try_emplace(k);
        return values_[slot_[k]];
    }

    // ---- Removal ----------------------------------------------------------------------------
    std::size_t erase(key_type k) {
        if (!keys_.contains(k)) return 0;
        erase_value(k);                                                  // may throw: nothing changed
        keys_.erase(k);
        return 1;
    }
    iterator erase(const_iterator pos) {
        const key_type k = pos.key();
        erase(k);
        return iterator(this, keys_.lower_bound(std::size_t{k} + 1));
    }
    // Removes the entries for which pred(key, value) is true, visited in ascending key order;
    // returns how many. pred may modify the value but not the map.
    template <class P>
    std::size_t erase_if(P&& pred) {
        return keys_.erase_if([&](key_type k) {
            if (!pred(k, values_[slot_[k]])) return false;
            erase_value(k);                      // the key is erased right after this returns
            return true;
        });
    }
    void clear() {
        values_.clear();
        keyOf_.clear();
        keys_.clear();
    }
    // Removes every entry and returns them, moved out, in ascending key order.
    std::vector<std::pair<key_type, Value>> extract() requires std::move_constructible<Value> {
        std::vector<std::pair<key_type, Value>> out;
        out.reserve(values_.size());
        keys_.for_each([&](key_type k) { out.emplace_back(k, std::move(values_[slot_[k]])); });
        clear();
        return out;
    }

    // ---- Iteration --------------------------------------------------------------------------
    iterator       begin()       { return iterator(this, keys_.begin()); }
    const_iterator begin() const { return const_iterator(this, keys_.begin()); }
    iterator       end()         { return iterator(this, keys_.end()); }
    const_iterator end()   const { return const_iterator(this, keys_.end()); }
    const_iterator cbegin() const { return begin(); }
    const_iterator cend()   const { return end(); }
    iterator       lower_bound(key_type k)       { return iterator(this, keys_.lower_bound(k)); }
    const_iterator lower_bound(key_type k) const { return const_iterator(this, keys_.lower_bound(k)); }

    // f(key, value) for each entry, ascending keys. f may modify the values but not the map.
    template <class F> void for_each(F&& f)       { keys_.for_each([&](key_type k) { f(k, values_[slot_[k]]); }); }
    template <class F> void for_each(F&& f) const { keys_.for_each([&](key_type k) { f(k, std::as_const(values_[slot_[k]])); }); }
    // The same for one piece of keys().blocks(), for parallel loops (see index_map_dense::for_each).
    template <class F> void for_each(const index_set::block_range_t& r, F&& f)       { r.for_each([&](key_type k) { f(k, values_[slot_[k]]); }); }
    template <class F> void for_each(const index_set::block_range_t& r, F&& f) const { r.for_each([&](key_type k) { f(k, std::as_const(values_[slot_[k]])); }); }

    // f(key, value) for each entry in packed (unspecified) order: one contiguous pass, the fastest
    // traversal. f may modify the values but not the map.
    template <class F> void for_each_unordered(F&& f)       { for (std::size_t i = 0; i < values_.size(); ++i) f(keyOf_[i], values_[i]); }
    template <class F> void for_each_unordered(F&& f) const { for (std::size_t i = 0; i < values_.size(); ++i) f(keyOf_[i], std::as_const(values_[i])); }
    // The values and their keys in packed order: packed_keys()[i] is the key of packed_values()[i].
    // For bulk or index-based parallel work. Invalidated by any insertion or erase.
    std::span<Value>          packed_values()       { return values_; }
    std::span<const Value>    packed_values() const { return values_; }
    std::span<const key_type> packed_keys()   const { return keyOf_; }

    // ---- Copies and capacity ------------------------------------------------------------------
    index_map_packed clone() const requires std::copy_constructible<Value> {
        index_map_packed c(capacity());
        c.values_ = values_;                                            // may throw: c is discarded
        c.keyOf_  = keyOf_;
        c.keys_   = keys_.clone();
        for (std::size_t i = 0; i < keyOf_.size(); ++i) c.slot_[keyOf_[i]] = pos_type(i);
        return c;
    }
    // Raises the key capacity. Values do not move, so references stay valid. Strong guarantee.
    void reserve(std::size_t newCapacity) {
        check_index_capacity<K>(newCapacity, "index_map_packed");
        if (newCapacity > capacity()) resize_keys(newCapacity, [&] { keys_.reserve(newCapacity); });
    }
    // Reduces the key capacity to max key + 1, and releases spare value storage (so, unlike
    // reserve, it invalidates references to values).
    void shrink_to_fit() {
        const auto hi = keys_.max();
        const std::size_t fit = hi ? std::size_t{*hi} + 1 : 0;
        if (fit < capacity()) resize_keys(fit, [&] { keys_.shrink_to_fit(); });
        values_.shrink_to_fit();
        keyOf_.shrink_to_fit();
    }

    // Checks the internal invariant. For tests and debugging. O(C/64 + E).
    bool validate() const {
        if (keyOf_.size() != values_.size() || keys_.size() != values_.size() || !keys_.validate()) return false;
        for (std::size_t i = 0; i < keyOf_.size(); ++i)
            if (!keys_.contains(keyOf_[i]) || slot_[keyOf_[i]] != i) return false;
        return true;
    }

private:
    template <bool Const>
    class Iter {
        using Map = std::conditional_t<Const, const index_map_packed, index_map_packed>;
        using Ref = std::conditional_t<Const, const Value&, Value&>;
    public:
        using iterator_concept  = std::forward_iterator_tag;
        using iterator_category = std::input_iterator_tag;
        using value_type        = std::pair<const key_type, Ref>;
        using reference         = value_type;
        using difference_type   = std::ptrdiff_t;
        struct pointer {
            reference p;
            const reference* operator->() const { return &p; }
        };

        Iter() = default;
        template <bool C> requires (Const && !C)
        Iter(const Iter<C>& o) : map_(o.map_), key_iter_(o.key_iter_) {}

        // Looks the value up again on every dereference, so it survives moves of the values.
        reference operator*() const { const key_type k = key_type(*key_iter_); return {k, map_->values_[map_->slot_[k]]}; }
        pointer operator->() const { return {**this}; }
        Iter& operator++() { ++key_iter_; return *this; }
        Iter operator++(int) { auto t = *this; ++*this; return t; }
        friend bool operator==(const Iter& a, const Iter& b) { return a.key_iter_ == b.key_iter_; }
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
