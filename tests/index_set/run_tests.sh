#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 Matthew Jones
# Builds and runs every index_set and index_map test and example (the CTest label index_set).
#   ./run_tests.sh            ASan + UndefinedBehaviorSanitizer, then ThreadSanitizer, then a
#                             32-bit build (if g++ -m32 works), then clang -O2
#   ./run_tests.sh quick      ASan/UBSan only
# Run from anywhere. The tests are GoogleTest programs, so everything builds through the
# top-level CMake (which fetches GoogleTest), in build/<preset> at the workspace root. The
# parallel tests use the TBB stand-in (support/stub), and also real oneTBB when it is installed.
set -euo pipefail
cd "$(dirname "$0")/../.."
JOBS=${JOBS:-4}

run() { echo "== $*"; "$@"; }

# configure, build and test one configuration: <build dir> <ctest options> -- <cmake options>
config() {
    local dir=$1; shift
    local filter=()
    while [[ $1 != -- ]]; do filter+=("$1"); shift; done; shift
    run cmake -S . -B "$dir" -G Ninja "$@"
    run cmake --build "$dir"
    run ctest --test-dir "$dir" --output-on-failure -j "$JOBS" "${filter[@]}"
}

run cmake --preset asan
run cmake --build --preset asan
run ctest --preset asan -L index_set -j "$JOBS"

[[ "${1:-}" == quick ]] && { echo "quick run passed"; exit 0; }

# ThreadSanitizer: the tsan preset runs the index_set tests except the oneTBB ones.
run cmake --preset tsan
run cmake --build --preset tsan
run ctest --preset tsan -j "$JOBS"

# 32-bit build (needs g++-multilib): the capacity cap is SIZE_MAX there, checked by static_asserts.
if echo 'int main(){}' | g++ -m32 -x c++ - -o /tmp/mmj_m32_probe 2>/dev/null; then
    config build/m32 -L index_set -- -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS=-m32 \
        -DCMAKE_DISABLE_FIND_PACKAGE_TBB=ON
else
    echo "== skipping the 32-bit build: g++ -m32 is not available (install g++-multilib)"
fi
if command -v clang++ >/dev/null; then
    config build/clang -L index_set -- -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++
fi
echo "all runs passed"
