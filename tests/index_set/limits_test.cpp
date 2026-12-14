// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// The capacity limit. On 64-bit targets the full 32-bit range works: capacity 2^32, and the last
// index, 0xFFFFFFFF, can be inserted, found, iterated and erased. Where size_t is 32 bits, 2^32
// does not fit, so max_size() is SIZE_MAX (2^32 - 1) and that one index is unusable; the
// static_asserts below check this when built with -m32.
#include "index_map/index_map.hpp"
#include "index_set/index_set.hpp"
#include <cstdint>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <vector>

using namespace mmj::containers;
static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

using dense_map = index_map<std::uint32_t, int, index_map_layout::dense>;
using packed_map = index_map<std::uint32_t, int, index_map_layout::packed>;
using map16 = index_map<std::uint16_t, int, index_map_layout::dense>;

[[maybe_unused]] constexpr std::size_t SZ_MAX = std::numeric_limits<std::size_t>::max();
static_assert(map16::max_size() == 65536);
#if SIZE_MAX > UINT32_MAX
static_assert(index_set::max_size() == std::size_t{1} << 32);
static_assert(dense_map::max_size() == std::size_t{1} << 32);
static_assert(packed_map::max_size() == std::size_t{1} << 32);
#else
static_assert(index_set::max_size() == SZ_MAX && SZ_MAX == 0xFFFFFFFFu);  // 2^32 - 1, not 0
static_assert(dense_map::max_size() == SZ_MAX);
static_assert(packed_map::max_size() == SZ_MAX);
#endif
static_assert(index_set::levels(index_set::max_size()) == 6);

template <class F>
bool throws_length_error(F f) {
    try { f(); } catch (const std::length_error&) { return true; }
    return false;
}

int main() {
    // Out-of-range requests keep their error. (Only expressible where size_t can hold 2^32 + 1.)
#if SIZE_MAX > UINT32_MAX
    CHECK(throws_length_error([] { index_set s(index_set::max_size() + 1); }));
    CHECK(throws_length_error([] { packed_map m(packed_map::max_size() + 1); }));
    CHECK(throws_length_error([] { dense_map m(dense_map::max_size() + 1); }));
    { index_set s(10); CHECK(throws_length_error([&] { s.reserve(index_set::max_size() + 1); })); }

    // The full range: capacity 2^32 (512 MiB of bits), with the last index as a member.
    constexpr std::uint32_t last = 0xFFFFFFFFu;
    {
        index_set s(index_set::max_size());
        CHECK(s.capacity() == std::size_t{1} << 32);
        CHECK(s.empty() && !s.contains(last));
        for (std::uint32_t i : {0u, 1u, 0x80000000u, last - 1, last}) s.insert(i);
        CHECK(s.contains(last) && s.size() == 5);
        std::vector<std::uint32_t> got(s.begin(), s.end());
        CHECK((got == std::vector<std::uint32_t>{0u, 1u, 0x80000000u, last - 1, last}));
        std::size_t blocks = 0;
        for (auto b : s.blocks()) { (void)b; ++blocks; }
        CHECK(blocks == 3);  // {0, 1}, {2^31}, {last - 1, last}
        s.erase(last);
        CHECK(!s.contains(last) && s.size() == 4);
        got.assign(s.begin(), s.end());
        CHECK(got.back() == last - 1);
        s.insert(last);
        s.erase(last - 1);
        got.assign(s.begin(), s.end());
        CHECK(got.back() == last && s.size() == 4);
    }
    // The maps share index_set's limit (checked above); a full-range map is not built here,
    // since both layouts keep a slot per possible key (16 GiB for 2^32 keys).
#endif
    if (failures) { std::printf("%d failures\n", failures); return 1; }
    std::printf("limits: all tests passed\n");
}
