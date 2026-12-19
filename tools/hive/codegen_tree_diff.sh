#!/bin/sh
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 Matthew Jones
# Compare the machine code of whole programs built against two trees, function
# by function: every hive test and the benchmark, in each hive mode. Use it to
# show that a change leaves std::allocator code exactly as it was.
#
#   tools/hive/codegen_tree_diff.sh OLD_TREE NEW_TREE
#
# Both trees must have the usual layout (include/, tests/hive/, benchmarks/hive/).
# The programs are built from NEW_TREE's sources against each tree's headers,
# with -O2 -DNDEBUG (so assert line numbers do not count). Prints one line per
# program and mode; any "differ" or "unmatched" count above 0 is a difference.
# The tests include <gtest/gtest.h>: GTEST_INCLUDE is its folder, by default the copy that a
# CMake build of NEW_TREE with the release preset downloaded.
set -e
old=$(realpath "$1"); new=$(realpath "$2")
here=$(dirname "$(realpath "$0")")
gtest=${GTEST_INCLUDE:-$new/build/release/_deps/googletest-src/googletest/include}
[ -f "$gtest/gtest/gtest.h" ] || { echo "no gtest/gtest.h in $gtest: set GTEST_INCLUDE" >&2; exit 1; }
dir=$(mktemp -d)
check() {  # name, source, flags
  g++ -std=c++20 -O2 -DNDEBUG $3 -I"$old/include" -isystem "$gtest" -c "$2" -o "$dir/old.o"
  g++ -std=c++20 -O2 -DNDEBUG $3 -I"$new/include" -isystem "$gtest" -c "$2" -o "$dir/new.o"
  printf '%-40s ' "$1 $3"
  python3 "$here/codegen_compare_objects.py" "$dir/old.o" "$dir/new.o" | head -1
}
# The main suite: one file per [hive] subclause (tests/hive/README.md), each in every mode.
suite="construction iterators capacity modifiers operations erasure exception_safety extensions integration"
for m in "" -DHIVE_SKIPFIELD -DHIVE_BITMAP "-DHIVE_SKIPFIELD -DMMJ_HIVE_SKIPFIELD_FORCE=1" "-DHIVE_SKIPFIELD -DMMJ_HIVE_SKIPFIELD_FORCE=2"; do
  for t in $suite; do
    check ${t}_test "$new/tests/hive/${t}_test.cpp" "$m"
  done
done
for t in allocator_check cached_iterator_check order_check; do
  [ -f "$new/tests/hive/$t.cpp" ] && check $t "$new/tests/hive/$t.cpp" ""
done
# contract_check keeps its assertions on, so __LINE__ constants are ignored there.
LINE_IMMEDIATES=1 check contract_check "$new/tests/hive/contract_check.cpp" ""
check bench "$new/benchmarks/hive/bench.cpp" ""
rm -rf "$dir"
