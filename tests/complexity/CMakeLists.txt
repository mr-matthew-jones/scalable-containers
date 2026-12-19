# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 Matthew Jones
# Complexity tests: each operation's work is counted from outside (element operations,
# comparisons, allocations, block links followed) at n, 2n and 4n, and checked against the
# Complexity clauses of [hive].
# Nothing is timed, so they run in CI in every build type. Included from the top-level
# CMakeLists.txt, which defines mmj_gtest.

mmj_gtest(complexity.hive ${CMAKE_CURRENT_SOURCE_DIR}/hive_complexity.cpp
          LIBS mmj::hive LABELS "hive;complexity")

# The one guarantee counting cannot reach, ++ skipping erased slots in constant time, by timing
# ratios. Not a CTest test (timings depend on the machine): build the target and run it by hand.
mmj_target(complexity.hive_timing ${CMAKE_CURRENT_SOURCE_DIR}/hive_timing.cpp
           LIBS mmj::hive GTest::gtest_main NO_SAN)
set_target_properties(complexity.hive_timing PROPERTIES EXCLUDE_FROM_ALL TRUE)

