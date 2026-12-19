// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// index_map_dense.hpp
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
//     references at the same time; parallel_for_each (index_set_parallel.hpp) does exactly that.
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
#pragma once
#include "index_map_common.hpp"

#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace mmj::containers::detail {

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
    using key_type    = K;
    using mapped_type = Value;
    using size_type   = std::size_t;
    using iterator       = Iter<false>;
    using const_iterator = Iter<true>;
    using value_type     = std::pair<const key_type, Value&>;   // what *it returns (by value)

    // The largest capacity: every key must fit in key_type and in an index_set.
    static constexpr std::size_t max_size() { return index_key_max_size<K>(); }

    index_map_dense() : index_map_dense(0) {}
    // Complexity: O(C/64)   the value slots are allocated but not touched.
    explicit index_map_dense(std::size_t capacity)
        : keys_(check_index_capacity<K>(capacity, "index_map_dense")), slots_(std::make_unique_for_overwrite<Slot[]>(capacity)) {}

    // Moves leave the source empty with capacity 0, and usable: keys_ is emptied by its own move
    // and slots_ becomes null, so the source destroys nothing. Iterators are invalidated.
    index_map_dense(index_map_dense&& o) noexcept : keys_(std::move(o.keys_)), slots_(std::move(o.slots_)) {}
    index_map_dense& operator=(index_map_dense&& o) noexcept {
        if (this != &o) {
            destroy_all();
            keys_  = std::move(o.keys_);
            slots_ = std::move(o.slots_);
        }
        return *this;
    }
    ~index_map_dense() { destroy_all(); }

    // ---- Capacity and size ------------------------------------------------------------------
    std::size_t capacity() const { return keys_.capacity(); }
    bool empty() const { return keys_.empty(); }                    // O(1)
    std::size_t size() const { return keys_.size(); }               // LINEAR, as index_set::size

    // The keys, read-only: membership, min(), max(), iteration, and index_set expressions such as
    // (m.keys() & selected).for_each(...). Values are reached through the map.
    const index_set& keys() const { return keys_; }

    // ---- Lookup -----------------------------------------------------------------------------
    bool contains(key_type k) const { return keys_.contains(k); }   // false for k >= capacity()
    std::size_t count(key_type k) const { return keys_.count(k); }
    iterator       find(key_type k)       { return keys_.contains(k) ? iterator(this, keys_.lower_bound(k)) : end(); }
    const_iterator find(key_type k) const { return keys_.contains(k) ? const_iterator(this, keys_.lower_bound(k)) : end(); }
    // Checked access: throws std::out_of_range if k is not a key.
    Value& at(key_type k) {
        if (!keys_.contains(k)) throw std::out_of_range("index_map_dense::at: key not present");
        return slots_[k].v;
    }
    const Value& at(key_type k) const {
        if (!keys_.contains(k)) throw std::out_of_range("index_map_dense::at: key not present");
        return slots_[k].v;
    }

    // ---- Insertion (requires k < capacity()) --------------------------------------------------
    // Inserts Value(args...) under k if k is absent; otherwise does nothing (args are not used).
    // Returns the entry and whether it was inserted. Strong exception guarantee.
    template <class... Args>
    std::pair<iterator, bool> try_emplace(key_type k, Args&&... args) {
        assert(k < capacity());
        if (keys_.contains(k)) return {iterator(this, keys_.lower_bound(k)), false};
        std::construct_at(&slots_[k].v, std::forward<Args>(args)...);   // may throw: nothing has changed
        keys_.insert(k);
        return {iterator(this, keys_.lower_bound(k)), true};
    }
    // Same as try_emplace (std::map::emplace takes the key and the value's arguments separately here).
    template <class... Args>
    std::pair<iterator, bool> emplace(key_type k, Args&&... args) { return try_emplace(k, std::forward<Args>(args)...); }
    // Inserts p.second under p.first if absent (std::map::insert(value_type)).
    template <class V>
        requires std::constructible_from<Value, V&&>
    std::pair<iterator, bool> insert(std::pair<key_type, V> p) { return try_emplace(p.first, std::move(p.second)); }
    // Inserts v under k, or assigns it to the existing value.
    template <class V>
    std::pair<iterator, bool> insert_or_assign(key_type k, V&& v) {
        assert(k < capacity());
        if (keys_.contains(k)) {
            slots_[k].v = std::forward<V>(v);
            return {iterator(this, keys_.lower_bound(k)), false};
        }
        return try_emplace(k, std::forward<V>(v));
    }
    // The value under k, default-constructed first if k is absent.
    Value& operator[](key_type k) requires std::default_initializable<Value> {
        assert(k < capacity());
        if (!keys_.contains(k)) {
            std::construct_at(&slots_[k].v);
            keys_.insert(k);
        }
        return slots_[k].v;
    }

    // ---- Removal ----------------------------------------------------------------------------
    // Removes k if present; returns the number removed (0 or 1).
    std::size_t erase(key_type k) {
        if (!keys_.contains(k)) return 0;
        std::destroy_at(&slots_[k].v);
        keys_.erase(k);
        return 1;
    }
    // Removes the entry at pos and returns an iterator to the next one.
    iterator erase(const_iterator pos) {
        const key_type k = pos.key();
        erase(k);
        return iterator(this, keys_.lower_bound(std::size_t{k} + 1));
    }
    // Removes the entries for which pred(key, value) is true; returns how many. Entries are visited
    // in ascending key order. pred may modify the value but not the map.
    template <class P>
    std::size_t erase_if(P&& pred) {
        return keys_.erase_if([&](key_type k) {
            if (!pred(k, slots_[k].v)) return false;
            std::destroy_at(&slots_[k].v);      // the key is erased right after this returns
            return true;
        });
    }
    // Removes every entry.
    void clear() {
        destroy_all();
        keys_.clear();
    }
    // Removes every entry and returns them, moved out, in ascending key order.
    std::vector<std::pair<key_type, Value>> extract() requires std::move_constructible<Value> {
        std::vector<std::pair<key_type, Value>> out;
        out.reserve(keys_.size());
        keys_.for_each([&](key_type k) { out.emplace_back(k, std::move(slots_[k].v)); });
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
    // First entry with key >= k, or end().
    iterator       lower_bound(key_type k)       { return iterator(this, keys_.lower_bound(k)); }
    const_iterator lower_bound(key_type k) const { return const_iterator(this, keys_.lower_bound(k)); }

    // f(key, value) for each entry, ascending keys. Faster than iterators; f may modify the values
    // but not the map.
    template <class F> void for_each(F&& f)       { keys_.for_each([&](key_type k) { f(k, slots_[k].v); }); }
    template <class F> void for_each(F&& f) const { keys_.for_each([&](key_type k) { f(k, std::as_const(slots_[k].v)); }); }

    // f(key, value) for each entry of one piece of keys().blocks(), for parallel loops. Pieces
    // own disjoint keys, so tasks may modify their values concurrently:
    //   tbb::parallel_for(m.keys().blocks(), [&](const index_set::block_range_t& r) {
    //       m.for_each(r, [&](VertexIndex v, double& w) { w *= 2; });
    //   });
    // or parallel_for_each(m, f) from index_set_parallel.hpp. r must come from this map's keys().
    template <class F> void for_each(const index_set::block_range_t& r, F&& f)       { r.for_each([&](key_type k) { f(k, slots_[k].v); }); }
    template <class F> void for_each(const index_set::block_range_t& r, F&& f) const { r.for_each([&](key_type k) { f(k, std::as_const(slots_[k].v)); }); }

    // ---- Copies and capacity ------------------------------------------------------------------
    // Deep copy. Strong exception guarantee (a throwing copy leaves this map untouched).
    index_map_dense clone() const requires std::copy_constructible<Value> {
        index_map_dense c(capacity());
        for_each([&](key_type k, const Value& v) { c.try_emplace(k, v); });
        return c;
    }
    // Raises the capacity to newCapacity (no-op if not larger). Moves the values to new storage, so
    // references to values are invalidated; iterators stay valid. Strong exception guarantee.
    void reserve(std::size_t newCapacity) {
        check_index_capacity<K>(newCapacity, "index_map_dense");
        if (newCapacity > capacity()) reallocate(newCapacity);
    }
    // Reduces the capacity to max key + 1 (0 when empty). As reserve: references are invalidated.
    void shrink_to_fit() {
        const auto hi = keys_.max();
        const std::size_t fit = hi ? std::size_t{*hi} + 1 : 0;
        if (fit < capacity()) reallocate(fit);
    }

private:
    // An index_set::const_iterator plus the map; *it pairs the key with a reference to its value.
    template <bool Const>
    class Iter {
        using Map = std::conditional_t<Const, const index_map_dense, index_map_dense>;
        using Ref = std::conditional_t<Const, const Value&, Value&>;
    public:
        using iterator_concept  = std::forward_iterator_tag;
        using iterator_category = std::input_iterator_tag;     // legacy tag: reference is a value
        using value_type        = std::pair<const key_type, Ref>;
        using reference         = value_type;
        using difference_type   = std::ptrdiff_t;
        struct pointer {                                        // for it->first and it->second
            reference p;
            const reference* operator->() const { return &p; }
        };

        Iter() = default;
        template <bool C> requires (Const && !C)
        Iter(const Iter<C>& o) : map_(o.map_), key_iter_(o.key_iter_) {}   // iterator -> const_iterator

        reference operator*() const { const key_type k = key_type(*key_iter_); return {k, map_->slots_[k].v}; }
        pointer operator->() const { return {**this}; }
        Iter& operator++() { ++key_iter_; return *this; }
        Iter operator++(int) { auto t = *this; ++*this; return t; }
        friend bool operator==(const Iter& a, const Iter& b) { return a.key_iter_ == b.key_iter_; }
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
