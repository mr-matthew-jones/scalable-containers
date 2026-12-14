#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 Matthew Jones
# Builds and runs every index_set and index_map test and example.
#   ./run_tests.sh            gcc with AddressSanitizer + UndefinedBehaviorSanitizer, then
#                             ThreadSanitizer for the threaded tests, then clang -O2
#   ./run_tests.sh quick      gcc with ASan/UBSan only
# Run from anywhere; it works in tests/index_set/. The parallel tests use a minimal TBB stand-in
# (support/stub); with real oneTBB installed, drop -Isupport/stub to test against it.
set -euo pipefail
cd "$(dirname "$0")"
OUT=build; mkdir -p "$OUT"
ROOT=../..
EX=$ROOT/examples/index_set
EXM=$ROOT/examples/index_map
INC="-I$ROOT/include"
STD="-std=c++20 -Wall -Wextra -pthread"
# Paths without .cpp; the index_map ones live in ../index_map and examples/index_map.
TESTS="blocks_test expr_test ../index_map/map_test moved_from_test limits_test"
EXAMPLES="$EX/ex_set $EX/ex_expr $EX/ex_conc $EXM/ex_map $EXM/ex_packed $EX/sieve"

run() { echo "== $*"; "$@"; }

for t in $TESTS; do
    n=$(basename $t)
    g++ $STD -O1 -g -fsanitize=address,undefined $INC $t.cpp -o $OUT/$n.asan
    run $OUT/$n.asan
done
for e in $EXAMPLES; do
    n=$(basename $e)
    g++ $STD -O1 -fsanitize=address,undefined $INC $e.cpp -o $OUT/$n
    run $OUT/$n
done
# parallel_for_each against the TBB stand-in (sequential splitting, checks the API compiles and is correct)
g++ $STD $INC -Isupport/stub parallel_stub_test.cpp -o $OUT/parallel_stub_test && run $OUT/parallel_stub_test
g++ $STD $INC -Isupport/stub $EX/ex_par.cpp -o $OUT/ex_par && run $OUT/ex_par
g++ $STD $INC -Isupport/stub $EX/independent_set.cpp -o $OUT/independent_set && run $OUT/independent_set

[[ "${1:-}" == quick ]] && { echo "quick run passed"; exit 0; }

for t in blocks_test expr_test ../index_map/map_test; do
    n=$(basename $t)
    g++ $STD -O1 -g -fsanitize=thread $INC $t.cpp -o $OUT/$n.tsan
    run $OUT/$n.tsan
done
# 32-bit build (needs g++-multilib): the capacity cap is SIZE_MAX there, checked by static_asserts.
if echo 'int main(){}' | g++ -m32 -x c++ - -o $OUT/m32_probe 2>/dev/null; then
    for t in $TESTS; do
        n=$(basename $t)
        g++ $STD -m32 -O2 $INC -Isupport/stub $t.cpp -o $OUT/$n.m32
        run $OUT/$n.m32
    done
else
    echo "== skipping the 32-bit build: g++ -m32 is not available (install g++-multilib)"
fi
if command -v clang++ >/dev/null; then
    for t in $TESTS; do
        n=$(basename $t)
        clang++ $STD -O2 $INC $t.cpp -o $OUT/$n.clang
        run $OUT/$n.clang
    done
fi
echo "all runs passed"
