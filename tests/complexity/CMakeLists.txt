# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 Matthew Jones
# Complexity tests: each operation's work is counted from outside (element operations,
# comparisons, allocations, block links followed) at n, 2n and 4n, and checked against the
# Complexity clauses of [hive] and the complexity tables in the index_set and index_map headers.
# Nothing is timed, so they run in CI in every build type. Included from the top-level
# CMakeLists.txt, which defines mmj_gtest.

mmj_gtest(complexity.hive ${CMAKE_CURRENT_SOURCE_DIR}/hive_complexity.cpp
          LIBS mmj::hive LABELS "hive;complexity")

# The one guarantee counting cannot reach, ++ skipping erased slots in constant time, by timing
# ratios. Not a CTest test (timings depend on the machine): build the target and run it by hand.
mmj_target(complexity.hive_timing ${CMAKE_CURRENT_SOURCE_DIR}/hive_timing.cpp
           LIBS mmj::hive GTest::gtest_main NO_SAN)
set_target_properties(complexity.hive_timing PROPERTIES EXCLUDE_FROM_ALL TRUE)

# index_set and index_map, against the complexity tables in their headers. Counts word accesses
# through the MMJ_INDEX_SET_WORD_STORAGE test hook, and replaces global operator new to count
# allocations, so it is a program of its own.
mmj_gtest(complexity.index_set ${CMAKE_CURRENT_SOURCE_DIR}/index_set_complexity.cpp
          LIBS mmj::index_map LABELS "index_set;index_map;complexity")
