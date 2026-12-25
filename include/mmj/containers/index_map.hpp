// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// index_map.hpp — index_map<K, V, Layout>: a map from unsigned integer keys (indices in
// [0, capacity)) to values, with an interface close to std::map<K, V> (namespace mmj::containers).
// Part of Scalable Containers.
//
// index_map is a container that maps unsigned integer keys, such as vertex or element numbers in
// [0, capacity), to values: a std::map<K, V> with a bounded key range. The range is not the full
// 64-bit range, but it reaches 2^32, about 4.3 billion keys, and the map is built to hold hundreds
// of millions of entries. Its keys are an index_set, so insert, erase, lookup and each iteration
// step take constant time, iteration is in ascending key order, and the keys support set algebra.
// Use it to attach data to indices when a good share of the range has entries. Pick the dense
// layout for small values or many entries: one value slot per possible key, and references to
// values never move. Pick the packed layout for large values or few entries: the values sit in one
// contiguous vector, and size() is O(1).
//
// The layout has no default, so the choice is always written down. The keys support the
// index_set algebra, as in (m.keys() - done).for_each(...).
//
//   index_map<K, V, index_map_layout::dense>    one value slot per possible key, in key order.
//       Memory C * sizeof(V). References to values never move on insert or erase.
//       Implemented by detail::index_map_dense (index_map/detail/dense.hpp).
//
//   index_map<K, V, index_map_layout::packed>   the values packed into a vector of exactly size()
//       entries, plus a 4-byte slot per possible key. Memory C * 4 + E * (sizeof(V) + 4). size() is
//       O(1), and for_each_unordered() is one contiguous pass. Erase moves the last value into the
//       hole, so references to values can move. Implemented by detail::index_map_packed
//       (index_map/detail/packed.hpp).
//
//   packed is smaller when E / C < (s - 4) / (s + 4), with s = sizeof(V), C = capacity and
//   E = entries: never for s <= 4, below about 1/3 of the keys for a double, and almost always for
//   large structs. Both use C / 8 bytes for the keys.
//
// QUICK START
//   using mmj::containers::index_map, mmj::containers::index_map_layout;
//   index_map<std::uint32_t, double, index_map_layout::dense> weight(vertexCount);
//   weight[v] += 1.0;                             // inserts a default value if v is absent
//   weight.try_emplace(v, 2.0);                   // inserts only if absent
//   if (auto it = weight.find(v); it != weight.end()) use(it->second);
//   for (auto [v, w] : weight) ...                // ascending keys; w is a reference
//   weight.for_each([&](std::uint32_t v, double& w) { ... });   // faster, no modification
//
// Each class's header documents the interface, guarantees and complexity in full. The members
// both share are checked below by the index_map_interface concept, so the two cannot drift
// apart unnoticed.
/// @file
/// @brief index_map: a map from 32-bit indices to values, in a dense or a packed layout. The header to include for maps.
#pragma once
#include "index_map/detail/common.hpp"
#include "index_map/detail/dense.hpp"
#include "index_map/detail/packed.hpp"

#include <concepts>
#include <cstdint>
#include <iterator>
#include <type_traits>
#include <utility>
#include <vector>

namespace mmj::containers {

/// @brief Selects the implementation behind `index_map<K, V, Layout>`. There is no default, so the choice is always written down.
///
/// packed is smaller when `E / C < (s - 4) / (s + 4)`, with `s = sizeof(V)`, `C` the capacity and
/// `E` the number of entries: never for `s <= 4`, below about a third of the keys for a double,
/// and almost always for large structs.
enum class index_map_layout {
    dense,   ///< One value slot per possible key (index_map_dense): references to values never move.
    packed   ///< The values in one contiguous vector (index_map_packed): smaller for large values or few entries, size() is O(1).
};

/// @brief A map from unsigned integer keys in `[0, capacity)`, such as vertex or element numbers, to values, with an interface close to `std::map<K, V>`.
///
/// Its keys are an index_set, so insert, erase, lookup and each iteration step take constant
/// time, iteration is in ascending key order, and the keys support set algebra, as in
/// `(m.keys() - done).for_each(f)`. Use it to attach data to indices when a good share of the
/// range has entries.
/// @code
/// #include <mmj/containers/index_map.hpp>
/// using mmj::containers::index_map, mmj::containers::index_map_layout;
///
/// index_map<std::uint32_t, double, index_map_layout::dense> weight(vertexCount);
/// weight[v] += 1.0;                     // inserts a default value if v is absent
/// weight.try_emplace(v, 2.0);           // inserts only if absent
/// if (auto it = weight.find(v); it != weight.end()) use(it->second);
/// for (auto [v, w] : weight) ...        // ascending keys; w is a reference
/// weight.for_each([&](std::uint32_t v, double& w) { ... });   // faster, no modification
/// @endcode
/// Both layouts share one interface, checked by the index_map_interface concept, and each is
/// documented on its class.
///
/// [Benchmark results for index_map](results.html#index_map)
/// @tparam K The key type: an unsigned integer of at most 32 bits.
/// @tparam V The value type.
/// @tparam Layout index_map_layout::dense or index_map_layout::packed.
/// @see index_map_dense, index_map_packed, index_set
template <index_key K, class V, index_map_layout Layout>
using index_map = std::conditional_t<Layout == index_map_layout::dense,
                                     detail::index_map_dense<K, V>,
                                     detail::index_map_packed<K, V>>;

/// @brief The interface both index_map layouts provide; a member added to one and not the other fails the static_asserts in index_map.hpp.
/// @tparam M The map type to test.
template <class M>
concept index_map_interface =
    std::movable<M> && std::default_initializable<M> && std::constructible_from<M, std::size_t> &&
    std::forward_iterator<typename M::iterator> && std::forward_iterator<typename M::const_iterator> &&
    std::convertible_to<typename M::iterator, typename M::const_iterator> &&
    !std::convertible_to<typename M::const_iterator, typename M::iterator> &&
    std::same_as<typename M::value_type, std::pair<const typename M::key_type, typename M::mapped_type&>> &&
    requires(M m, const M cm, typename M::key_type k, typename M::mapped_type v, typename M::const_iterator ci,
             const index_set::block_range_t& r) {
        { M::max_size() } -> std::same_as<std::size_t>;
        { cm.capacity() } -> std::same_as<std::size_t>;
        { cm.empty() } -> std::same_as<bool>;
        { cm.size() } -> std::same_as<std::size_t>;
        { cm.keys() } -> std::same_as<const index_set&>;
        { cm.contains(k) } -> std::same_as<bool>;
        { cm.count(k) } -> std::same_as<std::size_t>;
        { m.find(k) } -> std::same_as<typename M::iterator>;
        { cm.find(k) } -> std::same_as<typename M::const_iterator>;
        { m.at(k) } -> std::same_as<typename M::mapped_type&>;
        { cm.at(k) } -> std::same_as<const typename M::mapped_type&>;
        { m.try_emplace(k, v) } -> std::same_as<std::pair<typename M::iterator, bool>>;
        { m.emplace(k, v) } -> std::same_as<std::pair<typename M::iterator, bool>>;
        { m.insert(std::pair{k, v}) } -> std::same_as<std::pair<typename M::iterator, bool>>;
        { m.insert_or_assign(k, v) } -> std::same_as<std::pair<typename M::iterator, bool>>;
        { m.erase(k) } -> std::same_as<std::size_t>;
        { m.erase(ci) } -> std::same_as<typename M::iterator>;
        { m.erase_if([](typename M::key_type, typename M::mapped_type&) { return true; }) } -> std::same_as<std::size_t>;
        m.clear();
        { m.begin() } -> std::same_as<typename M::iterator>;
        { m.end() } -> std::same_as<typename M::iterator>;
        { cm.begin() } -> std::same_as<typename M::const_iterator>;
        { cm.cbegin() } -> std::same_as<typename M::const_iterator>;
        { cm.cend() } -> std::same_as<typename M::const_iterator>;
        { m.lower_bound(k) } -> std::same_as<typename M::iterator>;
        { cm.lower_bound(k) } -> std::same_as<typename M::const_iterator>;
        { ci.key() } -> std::same_as<typename M::key_type>;
        m.for_each([](typename M::key_type, typename M::mapped_type&) {});
        cm.for_each([](typename M::key_type, const typename M::mapped_type&) {});
        m.for_each(r, [](typename M::key_type, typename M::mapped_type&) {});
        cm.for_each(r, [](typename M::key_type, const typename M::mapped_type&) {});
        m.reserve(std::size_t{});
        m.shrink_to_fit();
    };

/// @brief The index_map members that need copyable or movable values: clone(), extract() and operator[].
/// @tparam M The map type to test.
template <class M>
concept index_map_value_interface = index_map_interface<M> && requires(M m, const M cm, typename M::key_type k) {
    { cm.clone() } -> std::same_as<M>;
    { m.extract() } -> std::same_as<std::vector<std::pair<typename M::key_type, typename M::mapped_type>>>;
    { m[k] } -> std::same_as<typename M::mapped_type&>;
};

static_assert(index_map_value_interface<index_map<std::uint32_t, int, index_map_layout::dense>>);
static_assert(index_map_value_interface<index_map<std::uint32_t, int, index_map_layout::packed>>);
static_assert(index_map_value_interface<index_map<std::uint16_t, double, index_map_layout::dense>>);
static_assert(index_map_value_interface<index_map<std::uint16_t, double, index_map_layout::packed>>);


}  // namespace mmj::containers
