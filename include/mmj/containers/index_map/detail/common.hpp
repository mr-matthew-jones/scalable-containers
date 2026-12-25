// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// index_map/detail/common.hpp — what index_map_dense and index_map_packed share: the key
// concept and the capacity check (namespace mmj::containers). Include index_map.hpp, not this file.
/// @file
/// @brief What both index_map layouts share: the key concept and the capacity check. Include mmj/containers/index_map.hpp.
#pragma once
#include "../../index_set.hpp"

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>

namespace mmj::containers {

/// @brief A key type for index_map: an unsigned integer of at most 32 bits, such as `std::uint32_t` or `std::uint16_t`, since the keys live in an index_set.
/// @tparam K The type to test.
template <class K>
concept index_key = std::unsigned_integral<K> && !std::same_as<K, bool> && sizeof(K) <= sizeof(std::uint32_t);

/// @brief The largest capacity for keys of type `K`: every key in `[0, capacity)` must fit in `K` and in an index_set.
/// @tparam K The key type.
/// @return The maximum capacity.
template <index_key K>
constexpr std::size_t index_key_max_size() {
    // In 64 bits, so that 2^32 for 32-bit keys does not wrap where size_t is 32 bits.
    const std::uint64_t byKey = std::uint64_t{std::numeric_limits<K>::max()} + 1;
    return byKey < index_set::max_size() ? std::size_t(byKey) : index_set::max_size();
}

/// @brief Returns `capacity`, or throws `std::length_error` if keys of type `K` cannot reach it.
/// @tparam K The key type.
/// @param capacity The capacity to check.
/// @param who The class name for the error message.
/// @return `capacity`.
template <index_key K>
std::size_t check_index_capacity(std::size_t capacity, const char* who) {
    if (capacity > index_key_max_size<K>())
        throw std::length_error(std::string(who) + ": capacity exceeds max_size() for this key type");
    return capacity;
}

}  // namespace mmj::containers
