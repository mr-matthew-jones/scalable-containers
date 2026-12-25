// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Contract checks: h.for_each(f) and erase_if(h, pred) must abort, in every build type, when f
// or pred inserts into or erases from h. Death tests, for each layout and both functions.
#undef NDEBUG  // the checks are assertions: keep them on in every build type
#include <mmj/containers/hive.hpp>
#include <mmj/containers/hive/simple.hpp>
#include <gtest/gtest.h>
#ifdef _WIN32
#include <crtdbg.h>
#include <stdlib.h>
#endif

using namespace mmj::containers;

namespace {

// The Windows CRT would otherwise show a dialog box for the failed assert and the abort, which
// hangs an unattended run. Report to stderr instead. (Called in the child process that dies.)
void quiet_abort() {
#ifdef _WIN32
    _set_error_mode(_OUT_TO_STDERR);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
#endif
}

template <class H>
void insert_in_for_each() {
    quiet_abort();
    H h;
    for (int i = 0; i < 100; ++i) h.insert(i);
    h.for_each([&](int& x) { if (x == 50) h.insert(1); });
}

template <class H>
void erase_in_erase_if() {
    quiet_abort();
    H h;
    for (int i = 0; i < 100; ++i) h.insert(i);
    erase_if(h, [&](int x) { if (x == 50) h.erase(h.begin()); return false; });
}

// The child process re-runs the test from the start: safe with threads and sanitizers.
#define CONTRACT_DEATH_TESTS(Name, H)                                                    \
    TEST(ContractDeathTest, Name##InsertDuringForEachAborts) {                         \
        GTEST_FLAG_SET(death_test_style, "threadsafe");                                 \
        EXPECT_DEATH(insert_in_for_each<H>(), "");                                      \
    }                                                                                   \
    TEST(ContractDeathTest, Name##EraseDuringEraseIfAborts) {                          \
        GTEST_FLAG_SET(death_test_style, "threadsafe");                                 \
        EXPECT_DEATH(erase_in_erase_if<H>(), "");                                       \
    }

}  // namespace

using bitmap_hive = hive<int>;
using skipfield_hive = hive<int, std::allocator<int>, hive_layout::skipfield>;
CONTRACT_DEATH_TESTS(Bitmap, bitmap_hive)
CONTRACT_DEATH_TESTS(Skipfield, skipfield_hive)
CONTRACT_DEATH_TESTS(Simple, hive_simple<int>)
