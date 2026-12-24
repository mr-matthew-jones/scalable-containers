# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 Matthew Jones
# Benchmarks, on Google Benchmark. Only added with -DMMJ_BUILD_BENCHMARKS=ON, so projects that use
# the library never download or build Google Benchmark. Every target is EXCLUDE_FROM_ALL except
# when the option is on in the top-level build, then they build with everything else.
#
#   cmake -S . -B build/bench -DCMAKE_BUILD_TYPE=Release -DMMJ_BUILD_BENCHMARKS=ON
#   cmake --build build/bench --target benchmarks     # build, run, and update the docs
#
# Google Benchmark comes from an installed package (find_package(benchmark)) when there is one,
# else it is downloaded at configure time, pinned to one release.
#
#   hive_bench          benchmarks/hive/bench.cpp           (with plf::hive if MMJ_PLF_COMPARISON)
#   hive_bench_blocks   benchmarks/hive/bench_blocks.cpp    (needs oneTBB)
#   hive_bench_fancy    benchmarks/hive/bench_fancy.cpp
#   hive_bench_occupancy  benchmarks/hive/bench_occupancy.cpp
#   hive_bench_large    benchmarks/hive/bench_large.cpp     (100M slots; with plf::hive if MMJ_PLF_COMPARISON)
#   hive_bench_large_noprefetch  the same, built with MMJ_HIVE_CACHE_PREFETCH=0
#   hive_bench_erase    benchmarks/hive/bench_erase.cpp     (with plf::hive if MMJ_PLF_COMPARISON)
#   hive_bench_visit    benchmarks/hive/bench_visit.cpp
#   hive_bench_visit_noprefetch  the same, built with MMJ_HIVE_CACHE_PREFETCH=0
#   hive_bench_bulk     benchmarks/hive/bench_bulk.cpp      (with plf::hive if MMJ_PLF_COMPARISON)
#   index_set_bench     benchmarks/index_set/bench_index_set.cpp
#   index_map_bench     benchmarks/index_map/bench_index_map.cpp
#   examples_bench      benchmarks/examples/bench_examples.cpp
#
# benchmarks/workloads are whole programs run once per container and scale by run.sh (they report
# peak memory, which needs a process each): they are not Google Benchmark benchmarks.

set(MMJ_GOOGLE_BENCHMARK_TAG v1.9.5)
set(MMJ_GOOGLE_BENCHMARK_COMMIT 192ef10025eb2c4cdd392bc502f0c852196baa48)  # = v1.9.5

find_package(benchmark 1.8 CONFIG QUIET)
if(benchmark_FOUND)
    message(STATUS "Google Benchmark ${benchmark_VERSION}: installed package")
else()
    message(STATUS "Google Benchmark ${MMJ_GOOGLE_BENCHMARK_TAG}: downloading")
    include(FetchContent)
    set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
    set(BENCHMARK_ENABLE_GTEST_TESTS OFF CACHE BOOL "" FORCE)
    set(BENCHMARK_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
    set(BENCHMARK_INSTALL_DOCS OFF CACHE BOOL "" FORCE)
    set(BENCHMARK_ENABLE_WERROR OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(mmj_google_benchmark
        GIT_REPOSITORY https://github.com/google/benchmark.git
        GIT_TAG ${MMJ_GOOGLE_BENCHMARK_COMMIT}
        GIT_SHALLOW FALSE)
    FetchContent_MakeAvailable(mmj_google_benchmark)
endif()

if(PROJECT_IS_TOP_LEVEL)
    set(exclude "")
else()
    set(exclude EXCLUDE_FROM_ALL)
endif()

if(MSVC)
    set(MMJ_BENCH_WARNINGS /W4 /permissive- /Zc:__cplusplus /utf-8 /wd4324)
else()
    set(MMJ_BENCH_WARNINGS -Wall -Wextra)
endif()

# mmj_bench(<target> <source> LIBS ...)
function(mmj_bench name source)
    cmake_parse_arguments(B "" "" "LIBS" ${ARGN})
    add_executable(${name} ${exclude} ${source})
    target_link_libraries(${name} PRIVATE ${B_LIBS} benchmark::benchmark)
    target_compile_options(${name} PRIVATE ${MMJ_BENCH_WARNINGS})
endfunction()

set(BM ${CMAKE_CURRENT_SOURCE_DIR})
set(STUB ${PROJECT_SOURCE_DIR}/tests/index_set/support/stub)

mmj_bench(hive_bench ${BM}/hive/bench.cpp LIBS mmj::hive)
if(MMJ_PLF_COMPARISON)
    target_compile_definitions(hive_bench PRIVATE WITH_PLF)
    target_link_libraries(hive_bench PRIVATE mmj_plf_hive)
endif()
mmj_bench(hive_bench_fancy ${BM}/hive/bench_fancy.cpp LIBS mmj::hive)
mmj_bench(hive_bench_occupancy ${BM}/hive/bench_occupancy.cpp LIBS mmj::hive)
# Iteration at 100M slots (opt-in: run_benchmarks.py --only hive_large --only hive_large_noprefetch).
mmj_bench(hive_bench_large ${BM}/hive/bench_large.cpp LIBS mmj::hive)
if(MMJ_PLF_COMPARISON)
    target_compile_definitions(hive_bench_large PRIVATE WITH_PLF)
    target_link_libraries(hive_bench_large PRIVATE mmj_plf_hive)
endif()
mmj_bench(hive_bench_large_noprefetch ${BM}/hive/bench_large.cpp LIBS mmj::hive)
target_compile_definitions(hive_bench_large_noprefetch PRIVATE MMJ_HIVE_CACHE_PREFETCH=0)
# Erasing through stored pointers, up to 100M elements (for the proposals: see README.md).
mmj_bench(hive_bench_erase ${BM}/hive/bench_erase.cpp LIBS mmj::hive)
if(MMJ_PLF_COMPARISON)
    target_compile_definitions(hive_bench_erase PRIVATE WITH_PLF)
    target_link_libraries(hive_bench_erase PRIVATE mmj_plf_hive)
endif()
# A loop against for_each, for several element types and visitors (for the proposals: see README.md).
mmj_bench(hive_bench_visit ${BM}/hive/bench_visit.cpp LIBS mmj::hive)
mmj_bench(hive_bench_visit_noprefetch ${BM}/hive/bench_visit.cpp LIBS mmj::hive)
target_compile_definitions(hive_bench_visit_noprefetch PRIVATE MMJ_HIVE_CACHE_PREFETCH=0)
# Bulk construction and insertion, 1M to 100M elements (run on its own: see README.md).
mmj_bench(hive_bench_bulk ${BM}/hive/bench_bulk.cpp LIBS mmj::hive)
if(MMJ_PLF_COMPARISON)
    target_compile_definitions(hive_bench_bulk PRIVATE WITH_PLF)
    target_link_libraries(hive_bench_bulk PRIVATE mmj_plf_hive)
endif()
mmj_bench(index_set_bench ${BM}/index_set/bench_index_set.cpp LIBS mmj::index_set)
mmj_bench(index_map_bench ${BM}/index_map/bench_index_map.cpp LIBS mmj::index_map)
# The index_set tutorial examples, timed at a larger size (opt-in: run_benchmarks.py --only examples).
# Without oneTBB, the parallel example runs on the sequential stand-in.
if(TARGET mmj::index_set_tbb)
    mmj_bench(examples_bench ${BM}/examples/bench_examples.cpp LIBS mmj::index_set_tbb)
else()
    mmj_bench(examples_bench ${BM}/examples/bench_examples.cpp LIBS mmj::index_set)
    target_include_directories(examples_bench PRIVATE ${STUB})
endif()
if(TARGET mmj::hive_tbb)
    mmj_bench(hive_bench_blocks ${BM}/hive/bench_blocks.cpp LIBS mmj::hive_tbb)
endif()

# Run the default set and copy the results into the docs (see benchmarks/README.md).
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
    set(bench_targets hive_bench hive_bench_occupancy index_set_bench index_map_bench)
    if(TARGET hive_bench_blocks)
        list(APPEND bench_targets hive_bench_blocks)
    endif()
    add_custom_target(benchmarks
        COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/bench/run_benchmarks.py
                --binaries $<TARGET_FILE_DIR:hive_bench>
        DEPENDS ${bench_targets}
        WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
        USES_TERMINAL
        COMMENT "Running the benchmarks and updating the docs")
endif()
