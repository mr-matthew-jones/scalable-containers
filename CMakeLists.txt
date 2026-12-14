# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 Matthew Jones
# mmj::containers — one build for every container in this workspace.
#
#   cmake --preset asan     && cmake --build --preset asan     && ctest --preset asan
#   cmake --preset tsan     && cmake --build --preset tsan     && ctest --preset tsan
#     (tsan runs the index_set tests except the oneTBB ones: a system libtbb is not built with
#      ThreadSanitizer, so it reports false races. Use a TSan-built oneTBB to cover those.)
#   cmake --preset release  && cmake --build --preset release  && ctest --preset release
#
# Header-only libraries:
#   mmj::index_set        index_set (include/index_set/; #include "index_set/index_set.hpp")
#   mmj::index_set_tbb    adds parallel_for_each for sets (needs oneTBB)
#   mmj::index_map        index_map, both layouts (include/index_map/; #include "index_map/index_map.hpp")
#   mmj::index_map_tbb    adds parallel_for_each for maps (needs oneTBB)
#   mmj::hive             hive_simple, hive_bitmap, hive_skipfield (include/hive/; #include "hive/hive.hpp")
#   mmj::hive_tbb         adds parallel_for_each for hives (needs oneTBB)
#   mmj::containers       all of the above that are available
#
# Options:
#   MMJ_SANITIZE=address,undefined | thread    sanitizers for tests (the presets set this)
#   MMJ_PLF_DIR             folder holding plf_hive.h for the benchmark (default third_party/plf_hive/)
cmake_minimum_required(VERSION 3.21)
# Licence: Apache-2.0 WITH LLVM-exception (LICENSE.txt). CMake's project() has no licence field
# before 4.x, and the minimum here is 3.21, so it is recorded in DESCRIPTION.
project(mmj_containers
        DESCRIPTION "Scalable Containers: high-performance C++ containers (Apache-2.0 WITH LLVM-exception)"
        LANGUAGES CXX)

# The headers need C++20 (they use C++23 library features only when available). Tests build as
# C++20 unless CMAKE_CXX_STANDARD is given, e.g. -DCMAKE_CXX_STANDARD=23 for a C++23 run.
if(NOT DEFINED CMAKE_CXX_STANDARD)
    set(CMAKE_CXX_STANDARD 20)
endif()
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(MMJ_SANITIZE "" CACHE STRING "Sanitizers for tests, e.g. address,undefined or thread")
# plf::hive, third-party (zlib), only for comparison in the hive benchmark and the plf test run.
# Off by default: the library and its tests never need it. When on, plf_hive.h comes from
# MMJ_PLF_DIR if set, else from a local copy in third_party/plf_hive/ (gitignored; make fetch-plf
# in hive/ puts one there), else it is downloaded at configure time, pinned to one commit and
# checked against its SHA-256.
option(MMJ_PLF_COMPARISON "Use plf::hive (third-party) in the hive benchmark and plf test run" OFF)
set(MMJ_PLF_DIR "" CACHE PATH "Local folder holding plf_hive.h, used instead of downloading it")

# ---- Libraries ---------------------------------------------------------------

add_library(mmj_index_set INTERFACE)
add_library(mmj::index_set ALIAS mmj_index_set)
target_include_directories(mmj_index_set INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/include)
find_package(Threads REQUIRED)
target_link_libraries(mmj_index_set INTERFACE Threads::Threads)
target_compile_features(mmj_index_set INTERFACE cxx_std_20)

add_library(mmj_index_map INTERFACE)
add_library(mmj::index_map ALIAS mmj_index_map)
target_link_libraries(mmj_index_map INTERFACE mmj_index_set)

add_library(mmj_hive INTERFACE)
add_library(mmj::hive ALIAS mmj_hive)
target_include_directories(mmj_hive INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(mmj_hive INTERFACE cxx_std_20)

add_library(mmj_containers INTERFACE)
add_library(mmj::containers ALIAS mmj_containers)
target_link_libraries(mmj_containers INTERFACE mmj_index_set mmj_index_map mmj_hive)

find_package(TBB CONFIG QUIET)
if(TBB_FOUND)
    add_library(mmj_index_set_tbb INTERFACE)
    add_library(mmj::index_set_tbb ALIAS mmj_index_set_tbb)
    target_link_libraries(mmj_index_set_tbb INTERFACE mmj_index_set TBB::tbb)
    target_link_libraries(mmj_containers INTERFACE mmj_index_set_tbb)
    add_library(mmj_index_map_tbb INTERFACE)
    add_library(mmj::index_map_tbb ALIAS mmj_index_map_tbb)
    target_link_libraries(mmj_index_map_tbb INTERFACE mmj_index_map mmj_index_set_tbb)
    target_link_libraries(mmj_containers INTERFACE mmj_index_map_tbb)
    add_library(mmj_hive_tbb INTERFACE)
    add_library(mmj::hive_tbb ALIAS mmj_hive_tbb)
    target_link_libraries(mmj_hive_tbb INTERFACE mmj_hive TBB::tbb)
    target_link_libraries(mmj_containers INTERFACE mmj_hive_tbb)
    message(STATUS "oneTBB found: building parallel_for_each tests against it")
else()
    message(STATUS "oneTBB not found: parallel_for_each tested against the sequential stand-in only")
endif()

# ---- Tests -------------------------------------------------------------------

include(CTest)
if(NOT BUILD_TESTING)
    return()
endif()

set(MMJ_SAN_FLAGS "")
if(MSVC)
    # /permissive- and /Zc:__cplusplus: standard conformance and a truthful __cplusplus.
    # C4324: padding added for alignas, which the containers do on purpose.
    set(MMJ_WARNINGS /W4 /permissive- /Zc:__cplusplus /utf-8 /wd4324)
    if(MMJ_SANITIZE)
        # MSVC has AddressSanitizer only (no UBSan, no TSan).
        set(MMJ_SAN_FLAGS /fsanitize=address)
    endif()
else()
    set(MMJ_WARNINGS -Wall -Wextra)
    if(MMJ_SANITIZE)
        set(MMJ_SAN_FLAGS -fsanitize=${MMJ_SANITIZE} -fno-omit-frame-pointer)
    endif()
endif()

# mmj_test(<name> <source> [LIBS ...] [DEFS ...] [LABELS ...] [NO_SAN])
function(mmj_test name source)
    cmake_parse_arguments(T "NO_SAN" "" "LIBS;DEFS;LABELS" ${ARGN})
    add_executable(${name} ${source})
    target_link_libraries(${name} PRIVATE ${T_LIBS})
    target_compile_definitions(${name} PRIVATE ${T_DEFS})
    target_compile_options(${name} PRIVATE ${MMJ_WARNINGS})
    if(MMJ_SAN_FLAGS AND NOT T_NO_SAN)
        target_compile_options(${name} PRIVATE ${MMJ_SAN_FLAGS})
        if(NOT MSVC)
            target_link_options(${name} PRIVATE ${MMJ_SAN_FLAGS})
        endif()
    endif()
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES LABELS "${T_LABELS}"
        ENVIRONMENT "ASAN_OPTIONS=max_malloc_fill_size=0")
endfunction()

# Sources of the tests, examples and benchmarks, per library.
set(TS ${CMAKE_CURRENT_SOURCE_DIR}/tests)
set(EX ${CMAKE_CURRENT_SOURCE_DIR}/examples)
set(BM ${CMAKE_CURRENT_SOURCE_DIR}/benchmarks)
set(STUB ${TS}/index_set/support/stub)

# index_set
# (moved_from_test, limits_test and the parallel tests cover index_map too, so they link it.)
foreach(t blocks_test expr_test moved_from_test limits_test)
    mmj_test(index_set.${t} ${TS}/index_set/${t}.cpp LIBS mmj::index_map LABELS index_set)
endforeach()
foreach(e ex_set ex_expr ex_conc sieve)
    mmj_test(index_set.${e} ${EX}/index_set/${e}.cpp LIBS mmj::index_set LABELS "index_set;example")
endforeach()

# index_map
mmj_test(index_map.map_test ${TS}/index_map/map_test.cpp LIBS mmj::index_map LABELS "index_set;index_map")
foreach(e ex_map ex_packed)
    mmj_test(index_map.${e} ${EX}/index_map/${e}.cpp LIBS mmj::index_map LABELS "index_set;index_map;example")
endforeach()
# parallel_for_each against the sequential TBB stand-in (checks the API and results)
foreach(t ${TS}/index_set/parallel_stub_test ${EX}/index_set/ex_par ${EX}/index_set/independent_set)
    get_filename_component(n ${t} NAME)
    mmj_test(index_set.${n}.stub ${t}.cpp LIBS mmj::index_map LABELS "index_set;parallel")
    target_include_directories(index_set.${n}.stub PRIVATE ${STUB})
endforeach()
if(TBB_FOUND)
    mmj_test(index_set.parallel_stub_test.tbb ${TS}/index_set/parallel_stub_test.cpp
             LIBS mmj::index_map_tbb LABELS "index_set;parallel;tbb")
    mmj_test(index_set.parallel_tbb_test ${TS}/index_set/parallel_tbb_test.cpp
             LIBS mmj::index_map_tbb LABELS "index_set;parallel;tbb")
    mmj_test(index_set.ex_par.tbb ${EX}/index_set/ex_par.cpp
             LIBS mmj::index_map_tbb LABELS "index_set;parallel;tbb;example")
    mmj_test(index_set.independent_set.tbb ${EX}/index_set/independent_set.cpp
             LIBS mmj::index_set_tbb LABELS "index_set;parallel;tbb;example")
endif()

# hive: the main suite against each implementation
mmj_test(hive.test_reference ${TS}/hive/test_hive.cpp LIBS mmj::hive LABELS hive)
mmj_test(hive.test_bitmap ${TS}/hive/test_hive.cpp LIBS mmj::hive DEFS HIVE_BITMAP LABELS hive)
foreach(force 0 1 2)
    if(force EQUAL 0)
        set(defs "")
        set(sfx "")
    else()
        set(defs MMJ_HIVE_SKIPFIELD_FORCE=${force})
        set(sfx _force${force})
    endif()
    mmj_test(hive.test_skipfield${sfx} ${TS}/hive/test_hive.cpp LIBS mmj::hive
             DEFS HIVE_SKIPFIELD ${defs} LABELS hive)
    mmj_test(hive.order_check${sfx} ${TS}/hive/order_check.cpp LIBS mmj::hive
             DEFS MMJ_HIVE_SKIPFIELD_NUMBER_LIMIT=100 ${defs} LABELS hive)
endforeach()
foreach(e ex_hive ex_get_iterator ex_choose ex_limits ex_ops ex_blocks delaunay entities)
    mmj_test(hive.${e} ${EX}/hive/${e}.cpp LIBS mmj::hive LABELS "hive;example")
endforeach()
mmj_test(hive.allocator_check ${TS}/hive/allocator_check.cpp LIBS mmj::hive LABELS hive)
mmj_test(hive.cached_iterator_check ${TS}/hive/cached_iterator_check.cpp LIBS mmj::hive LABELS hive)
# Fancy-pointer allocators (offset pointers): in place, relocated, saved and loaded.
# Its test allocator maps memory with mmap or VirtualAlloc.
mmj_test(hive.fancy_pointer_check ${TS}/hive/fancy_pointer_check.cpp LIBS mmj::hive LABELS hive)
# An element too large for the relocation granularity must not compile.
foreach(layout 0 1)
    add_executable(hive.fancy_pointer_too_large${layout} EXCLUDE_FROM_ALL
                   ${TS}/hive/fancy_pointer_too_large.cpp)
    target_link_libraries(hive.fancy_pointer_too_large${layout} PRIVATE mmj::hive)
    target_compile_definitions(hive.fancy_pointer_too_large${layout} PRIVATE
                               FANCY_TOO_LARGE_LAYOUT=${layout})
    add_test(NAME hive.fancy_pointer_too_large${layout}
             COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR}
                     --target hive.fancy_pointer_too_large${layout} --config $<CONFIG>)
    set_tests_properties(hive.fancy_pointer_too_large${layout} PROPERTIES WILL_FAIL TRUE LABELS hive)
endforeach()
# for_each and erase_if must abort, in every build type, when f or pred inserts or erases.
add_executable(hive.contract_check ${TS}/hive/contract_check.cpp)
target_link_libraries(hive.contract_check PRIVATE mmj::hive)
target_compile_options(hive.contract_check PRIVATE ${MMJ_WARNINGS})
foreach(layout b s r)
    foreach(which 0 1)
        add_test(NAME hive.contract_check.${layout}${which} COMMAND hive.contract_check ${layout} ${which})
        set_tests_properties(hive.contract_check.${layout}${which} PROPERTIES WILL_FAIL TRUE LABELS hive)
    endforeach()
endforeach()
if(TBB_FOUND)
    mmj_test(hive.parallel_tbb_test ${TS}/hive/parallel_tbb_test.cpp
             LIBS mmj::hive_tbb LABELS "hive;parallel;tbb")
    # Plain iteration against blocks() and parallel_for_each (not a test):
    # cmake --build <dir> --target hive_bench_blocks, then run it.
    add_executable(hive_bench_blocks EXCLUDE_FROM_ALL ${BM}/hive/bench_blocks.cpp)
    target_link_libraries(hive_bench_blocks PRIVATE mmj::hive_tbb)
endif()

# Every header together in one translation unit: catches name clashes in mmj::containers.
mmj_test(all_headers ${TS}/all_headers.cpp
         LIBS mmj::containers LABELS workspace)
target_include_directories(all_headers PRIVATE
    $<$<NOT:$<BOOL:${TBB_FOUND}>>:${STUB}>)

# Benchmarks (not tests). Build and run them all, and copy the results into the docs, with
#   cmake --build <dir> --target benchmarks
# which runs tools/bench/run_benchmarks.py (see benchmarks/README.md).
add_executable(hive_bench EXCLUDE_FROM_ALL ${BM}/hive/bench.cpp)
target_link_libraries(hive_bench PRIVATE mmj::hive)
add_executable(index_set_bench EXCLUDE_FROM_ALL ${BM}/index_set/bench_index_set.cpp)
target_link_libraries(index_set_bench PRIVATE mmj::index_set)
# The index_set tutorial examples, timed at a larger size (opt-in: run_benchmarks.py --only examples).
add_executable(examples_bench EXCLUDE_FROM_ALL ${BM}/examples/bench_examples.cpp)
if(TBB_FOUND)
    target_link_libraries(examples_bench PRIVATE mmj::index_set_tbb)
else()
    target_link_libraries(examples_bench PRIVATE mmj::index_set)
    target_include_directories(examples_bench PRIVATE ${STUB})
endif()

if(MMJ_PLF_COMPARISON)
    if(MMJ_PLF_DIR)
        set(plf_dir "${MMJ_PLF_DIR}")
    elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/plf_hive/plf_hive.h")
        set(plf_dir "${CMAKE_CURRENT_SOURCE_DIR}/third_party/plf_hive")
    else()
        include(FetchContent)
        FetchContent_Declare(plf_hive
            URL https://raw.githubusercontent.com/mattreecebentley/plf_hive/24256d0b9a19cc46c11ef99b710eb40de3aebd0c/plf_hive.h
            URL_HASH SHA256=fc61cd74c934a5d924d54e67dec87f520afee78bf4d06aba234d0e1f91eb5c43
            DOWNLOAD_NO_EXTRACT TRUE)
        FetchContent_MakeAvailable(plf_hive)
        set(plf_dir "${plf_hive_SOURCE_DIR}")
    endif()
    if(NOT EXISTS "${plf_dir}/plf_hive.h")
        message(FATAL_ERROR "MMJ_PLF_COMPARISON: no plf_hive.h in ${plf_dir}")
    endif()
    message(STATUS "plf::hive (third-party) for comparison: ${plf_dir}")
    add_library(mmj_plf_hive INTERFACE)
    target_include_directories(mmj_plf_hive SYSTEM INTERFACE "${plf_dir}")
    target_compile_definitions(hive_bench PRIVATE WITH_PLF)
    target_link_libraries(hive_bench PRIVATE mmj_plf_hive)
    # Our hive test suite run against plf::hive (not a CTest test: plf fails a few checks).
    add_executable(hive_test_plf EXCLUDE_FROM_ALL ${TS}/hive/test_hive.cpp)
    target_include_directories(hive_test_plf PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_compile_definitions(hive_test_plf PRIVATE HIVE_PLF)
    target_link_libraries(hive_test_plf PRIVATE mmj_plf_hive)
endif()

# ---- benchmark results in the docs -------------------------------------------------------
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
    set(bench_targets hive_bench index_set_bench)
    if(TARGET hive_bench_blocks)
        list(APPEND bench_targets hive_bench_blocks)
    endif()
    add_custom_target(benchmarks
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/bench/run_benchmarks.py
                --binaries $<TARGET_FILE_DIR:hive_bench>
        DEPENDS ${bench_targets}
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        USES_TERMINAL
        COMMENT "Running the benchmarks and updating the docs")
    # Every benchmark number in the docs matches benchmarks/results/metrics.json.
    add_test(NAME docs.benchmark_numbers
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/bench/fill_docs.py --check)
    set_tests_properties(docs.benchmark_numbers PROPERTIES LABELS workspace)
endif()
