# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 Matthew Jones
# mmj::containers — one build for every container in this workspace.
#
#   cmake --preset asan     && cmake --build --preset asan     && ctest --preset asan
#   cmake --preset tsan     && cmake --build --preset tsan     && ctest --preset tsan
#     (tsan runs the index_set tests except the oneTBB ones: a system libtbb is not built with
#      ThreadSanitizer, so it reports false races. Use a TSan-built oneTBB to cover those.)
#   cmake --preset release  && cmake --build --preset release  && ctest --preset release
#   cmake --preset bench    && cmake --build --preset bench      (the benchmarks; see benchmarks/README.md)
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
#   MMJ_BUILD_BENCHMARKS    build the benchmarks (benchmarks/), on Google Benchmark, which it downloads
#   MMJ_BUILD_DOCS          add the `docs` target: the Doxygen API reference with the
#                           doxygen-awesome-css theme, which it downloads, and the results page
#   MMJ_HIVE_EXTENSIONS     ON (default): the hives' additions to std::hive, such as blocks() and
#                           for_each; OFF: the standard interface alone (hive_common.hpp)
#   MMJ_HIVE_NATIVE_VECTORISED  ON (default): for_each on a skipfield hive may use SSE2 or NEON
#                           where the target has them; OFF: portable code only
#   MMJ_HIVE_CACHE_PREFETCH ON (default): for_each prefetches ahead in blocks over half full;
#                           OFF: no software prefetches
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
# Benchmarks, on Google Benchmark: off by default, so that using the library never pulls it in.
option(MMJ_BUILD_BENCHMARKS "Build the benchmarks (downloads Google Benchmark if not installed)" OFF)
# API reference, on Doxygen: off by default.
option(MMJ_BUILD_DOCS "Add the docs target (Doxygen API reference; downloads doxygen-awesome-css)" OFF)
# The hives' extensions beyond C++26 std::hive (blocks(), for_each, ADL advance, marker spacing).
# OFF defines MMJ_HIVE_EXTENSIONS=0 for everything that links mmj::hive, so the whole program
# agrees; the hive tests and examples that use extensions are then left out.
option(MMJ_HIVE_EXTENSIONS "Compile the hives' extensions beyond C++26 std::hive" ON)
# Vector instructions (SSE2 on x86-64, NEON on ARM64) in for_each on a skipfield hive. OFF defines
# MMJ_HIVE_NATIVE_VECTORISED=0 for everything that links mmj::hive: portable code only.
option(MMJ_HIVE_NATIVE_VECTORISED "Let hive for_each use SSE2 or NEON where available" ON)
# Software prefetches in for_each, in blocks more than half full. OFF defines
# MMJ_HIVE_CACHE_PREFETCH=0 for everything that links mmj::hive.
option(MMJ_HIVE_CACHE_PREFETCH "Let hive for_each prefetch ahead in dense blocks" ON)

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
if(NOT MMJ_HIVE_EXTENSIONS)
    target_compile_definitions(mmj_hive INTERFACE MMJ_HIVE_EXTENSIONS=0)
endif()
if(NOT MMJ_HIVE_NATIVE_VECTORISED)
    target_compile_definitions(mmj_hive INTERFACE MMJ_HIVE_NATIVE_VECTORISED=0)
endif()
if(NOT MMJ_HIVE_CACHE_PREFETCH)
    target_compile_definitions(mmj_hive INTERFACE MMJ_HIVE_CACHE_PREFETCH=0)
endif()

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

# ---- Benchmarks (opt-in) -----------------------------------------------------

# plf::hive, for comparison only (see MMJ_PLF_COMPARISON above).
if(MMJ_PLF_COMPARISON)
    if(MMJ_PLF_DIR)
        set(plf_dir "${MMJ_PLF_DIR}")
    elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/plf_hive/plf_hive.h")
        set(plf_dir "${CMAKE_CURRENT_SOURCE_DIR}/third_party/plf_hive")
    else()
        include(FetchContent)
        FetchContent_Declare(plf_hive
            URL https://raw.githubusercontent.com/mattreecebentley/plf_hive/1378d52731c57b22c842cab03beef080c23d6278/plf_hive.h
            URL_HASH SHA256=89d187ca526341fa99f91a3e8642e64af7e59993519a8efe690ba30f77e61ee0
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
endif()

if(MMJ_BUILD_BENCHMARKS)
    if(NOT MMJ_HIVE_EXTENSIONS)
        message(FATAL_ERROR "The benchmarks use the hive extensions: MMJ_BUILD_BENCHMARKS needs MMJ_HIVE_EXTENSIONS=ON")
    endif()
    add_subdirectory(benchmarks)
endif()

# ---- API reference (opt-in) --------------------------------------------------
# cmake --build <dir> --target docs writes <dir>/docs/html/index.html, with the interactive
# benchmark results page (docs/results.html) beside it. Doxygen warnings are errors, so an
# undocumented public declaration fails the build.

if(MMJ_BUILD_DOCS)
    find_package(Doxygen 1.9 REQUIRED)
    include(FetchContent)
    FetchContent_Declare(doxygen_awesome
        GIT_REPOSITORY https://github.com/jothepro/doxygen-awesome-css.git
        GIT_TAG 46483f1e5a70ffb9ecd3b82d0a1cd1b24edf13da)   # v2.5.0
    FetchContent_MakeAvailable(doxygen_awesome)
    set(MMJ_DOXYGEN_AWESOME ${doxygen_awesome_SOURCE_DIR})
    set(MMJ_DOCS_OUT ${CMAKE_CURRENT_BINARY_DIR}/docs)
    configure_file(docs/Doxyfile.in ${MMJ_DOCS_OUT}/Doxyfile @ONLY)
    add_custom_target(docs
        COMMAND Doxygen::doxygen ${MMJ_DOCS_OUT}/Doxyfile
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        COMMENT "Building the API reference in ${MMJ_DOCS_OUT}/html"
        VERBATIM)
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

# GoogleTest, pinned to a release and checked against its SHA-256. For offline builds, point
# FETCHCONTENT_SOURCE_DIR_GOOGLETEST at a local copy of the same release.
include(FetchContent)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)  # extracted files get the extraction time
endif()
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)  # MSVC: the same runtime library as the tests
set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
FetchContent_Declare(googletest
    URL https://github.com/google/googletest/releases/download/v1.17.0/googletest-1.17.0.tar.gz
    URL_HASH SHA256=65fab701d9829d38cb77c14acdc431d2108bfdbf8979e40eb8ae567edf10b27c)
FetchContent_MakeAvailable(googletest)
include(GoogleTest)
if(MMJ_SAN_FLAGS)
    # Same sanitizers in GoogleTest as in the tests (ThreadSanitizer needs every part instrumented).
    foreach(t gtest gtest_main)
        target_compile_options(${t} PRIVATE ${MMJ_SAN_FLAGS})
    endforeach()
endif()

# mmj_test(<name> <source> [LIBS ...] [DEFS ...] [LABELS ...] [NO_SAN])
#   A plain program (the examples): one CTest test that passes when it exits with 0.
# mmj_gtest(<name> <source> [LIBS ...] [DEFS ...] [LABELS ...] [NO_SAN])
#   A GoogleTest program: each of its tests becomes a CTest test named <name>.<Suite>.<Test>.
# <source> may be a list of sources, passed quoted: mmj_gtest(name "${SOURCES}" ...).
function(mmj_target name source)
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
endfunction()
function(mmj_test name source)
    cmake_parse_arguments(T "NO_SAN" "" "LIBS;DEFS;LABELS" ${ARGN})
    mmj_target(${name} "${source}" ${ARGN})
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES LABELS "${T_LABELS}"
        ENVIRONMENT "ASAN_OPTIONS=max_malloc_fill_size=0")
endfunction()
function(mmj_gtest name source)
    cmake_parse_arguments(T "NO_SAN" "" "LIBS;DEFS;LABELS" ${ARGN})
    mmj_target(${name} "${source}" ${ARGN})
    target_link_libraries(${name} PRIVATE GTest::gtest_main)
    # PRE_TEST: the tests are listed when CTest runs, so a build never runs a test program.
    gtest_discover_tests(${name}
        TEST_PREFIX "${name}."
        TEST_LIST ${name}_TESTS
        DISCOVERY_MODE PRE_TEST
        DISCOVERY_TIMEOUT 60)
    # Labels and environment for every discovered test. (Not through PROPERTIES above, which
    # splits a list of labels apart in some CMake versions.) CTest reads this file after the
    # one that lists the tests.
    set(props ${CMAKE_CURRENT_BINARY_DIR}/${name}_properties.cmake)
    file(WRITE ${props} "foreach(t IN LISTS ${name}_TESTS)\n"
        "  set_tests_properties(\"\${t}\" PROPERTIES LABELS \"${T_LABELS}\"\n"
        "    ENVIRONMENT \"ASAN_OPTIONS=max_malloc_fill_size=0\")\n"
        "endforeach()\n")
    set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES ${props})
endfunction()

# Sources of the tests and examples, per library.
set(TS ${CMAKE_CURRENT_SOURCE_DIR}/tests)
set(EX ${CMAKE_CURRENT_SOURCE_DIR}/examples)
set(STUB ${TS}/index_set/support/stub)

# index_set: one GoogleTest program per category (see tests/index_set/README.md)
foreach(t construction_test capacity_test lookup_test modifiers_test iteration_test blocks_test
          set_algebra_test concurrency_test integration_test)
    mmj_gtest(index_set.${t} ${TS}/index_set/${t}.cpp LIBS mmj::index_set LABELS index_set)
endforeach()
foreach(e ex_set ex_expr ex_conc sieve)
    mmj_test(index_set.${e} ${EX}/index_set/${e}.cpp LIBS mmj::index_set LABELS "index_set;example")
endforeach()

# index_map: one GoogleTest program per category (see tests/index_map/README.md)
foreach(t construction_test capacity_test lookup_test modifiers_test iteration_test exception_safety_test
          integration_test)
    mmj_gtest(index_map.${t} ${TS}/index_map/${t}.cpp LIBS mmj::index_map LABELS "index_set;index_map")
endforeach()
foreach(e ex_map ex_packed)
    mmj_test(index_map.${e} ${EX}/index_map/${e}.cpp LIBS mmj::index_map LABELS "index_set;index_map;example")
endforeach()
# parallel_for_each against the sequential TBB stand-in (checks the API and results)
mmj_gtest(index_set.parallel_stub_test.stub ${TS}/index_set/parallel_stub_test.cpp
          LIBS mmj::index_map LABELS "index_set;parallel")
target_include_directories(index_set.parallel_stub_test.stub PRIVATE ${STUB})
foreach(n ex_par independent_set)
    mmj_test(index_set.${n}.stub ${EX}/index_set/${n}.cpp LIBS mmj::index_map LABELS "index_set;parallel")
    target_include_directories(index_set.${n}.stub PRIVATE ${STUB})
endforeach()
if(TBB_FOUND)
    mmj_gtest(index_set.parallel_stub_test.tbb ${TS}/index_set/parallel_stub_test.cpp
             LIBS mmj::index_map_tbb LABELS "index_set;parallel;tbb")
    mmj_gtest(index_set.parallel_tbb_test ${TS}/index_set/parallel_tbb_test.cpp
             LIBS mmj::index_map_tbb LABELS "index_set;parallel;tbb")
    mmj_test(index_set.ex_par.tbb ${EX}/index_set/ex_par.cpp
             LIBS mmj::index_map_tbb LABELS "index_set;parallel;tbb;example")
    mmj_test(index_set.independent_set.tbb ${EX}/index_set/independent_set.cpp
             LIBS mmj::index_set_tbb LABELS "index_set;parallel;tbb;example")
endif()

# hive: the main suite against each implementation. One program per implementation, built from
# one file per C++26 [hive] subclause plus exception safety, extensions and integration tests
# (tests/hive/README.md); its tests are named <program>.<Category>.<Contract>.
set(HIVE_SUITE)
foreach(f construction iterators capacity modifiers operations erasure exception_safety
          extensions integration)
    list(APPEND HIVE_SUITE ${TS}/hive/${f}_test.cpp)
endforeach()
mmj_gtest(hive.test_reference "${HIVE_SUITE}" LIBS mmj::hive LABELS hive)
mmj_gtest(hive.test_bitmap "${HIVE_SUITE}" LIBS mmj::hive DEFS HIVE_BITMAP LABELS hive)
foreach(force 0 1 2)
    if(force EQUAL 0)
        set(defs "")
        set(sfx "")
    else()
        set(defs MMJ_HIVE_SKIPFIELD_FORCE=${force})
        set(sfx _force${force})
    endif()
    mmj_gtest(hive.test_skipfield${sfx} "${HIVE_SUITE}" LIBS mmj::hive
             DEFS HIVE_SKIPFIELD ${defs} LABELS hive)
    mmj_gtest(hive.order_check${sfx} ${TS}/hive/order_check.cpp LIBS mmj::hive
             DEFS MMJ_HIVE_SKIPFIELD_NUMBER_LIMIT=100 ${defs} LABELS hive)
endforeach()
# The skipfield suite with its for_each kept to portable code (no SSE2 or NEON live-slot masks).
mmj_gtest(hive.test_skipfield_portable "${HIVE_SUITE}" LIBS mmj::hive
         DEFS HIVE_SKIPFIELD MMJ_HIVE_NATIVE_VECTORISED=0 LABELS hive)
# Both layouts with for_each's software prefetches turned off.
mmj_gtest(hive.test_bitmap_noprefetch "${HIVE_SUITE}" LIBS mmj::hive
         DEFS HIVE_BITMAP MMJ_HIVE_CACHE_PREFETCH=0 LABELS hive)
mmj_gtest(hive.test_skipfield_noprefetch "${HIVE_SUITE}" LIBS mmj::hive
         DEFS HIVE_SKIPFIELD MMJ_HIVE_CACHE_PREFETCH=0 LABELS hive)
# The standard interface alone (MMJ_HIVE_EXTENSIONS=0): the main suite without its tests of
# extensions, and a check that every extension is gone. (With the option OFF, everything is built
# that way already.)
if(MMJ_HIVE_EXTENSIONS)
    set(hive_std_defs MMJ_HIVE_EXTENSIONS=0)
    mmj_gtest(hive.std.test_reference "${HIVE_SUITE}" LIBS mmj::hive
             DEFS ${hive_std_defs} LABELS hive)
    mmj_gtest(hive.std.test_bitmap "${HIVE_SUITE}" LIBS mmj::hive
             DEFS HIVE_BITMAP ${hive_std_defs} LABELS hive)
    mmj_gtest(hive.std.test_skipfield "${HIVE_SUITE}" LIBS mmj::hive
             DEFS HIVE_SKIPFIELD ${hive_std_defs} LABELS hive)
else()
    set(hive_std_defs "")
endif()
mmj_gtest(hive.std.no_extensions_check ${TS}/hive/no_extensions_check.cpp LIBS mmj::hive
         DEFS ${hive_std_defs} LABELS hive)
foreach(e ex_hive ex_get_iterator ex_limits delaunay)
    mmj_test(hive.${e} ${EX}/hive/${e}.cpp LIBS mmj::hive LABELS "hive;example")
endforeach()
# 32-bit near pointers (BASE + 16 * index) as the allocator's pointer type: a mesh with
# 4-byte vertex handles (standard interface only). 100M vertices by default; the test runs it on 1M.
mmj_target(hive.near_pointers ${EX}/hive/near_pointers.cpp LIBS mmj::hive)
add_test(NAME hive.near_pointers COMMAND hive.near_pointers 1000000)
set_tests_properties(hive.near_pointers PROPERTIES LABELS "hive;example"
    ENVIRONMENT "ASAN_OPTIONS=max_malloc_fill_size=0")
mmj_gtest(hive.allocator_check ${TS}/hive/allocator_check.cpp LIBS mmj::hive LABELS hive)
mmj_gtest(hive.address_index_test ${TS}/hive/address_index_test.cpp LIBS mmj::hive LABELS hive)
mmj_gtest(hive.cached_iterator_check ${TS}/hive/cached_iterator_check.cpp LIBS mmj::hive LABELS hive)

# hive_checked<H> (hive_checked.hpp), the opt-in checked wrapper: correct use raises no alarms, and
# each misuse aborts with its message (death tests). Also with the standard interface alone.
mmj_gtest(hive_checked.test ${TS}/hive_checked/hive_checked_test.cpp LIBS mmj::hive LABELS "hive;hive_checked")
mmj_gtest(hive_checked.death_test ${TS}/hive_checked/hive_checked_death_test.cpp LIBS mmj::hive
         LABELS "hive;hive_checked")
mmj_gtest(hive_checked.std.test ${TS}/hive_checked/hive_checked_test.cpp LIBS mmj::hive
         DEFS ${hive_std_defs} LABELS "hive;hive_checked")

# Everything below uses the hive extensions.
if(MMJ_HIVE_EXTENSIONS)
foreach(e ex_choose ex_ops ex_blocks entities)
    mmj_test(hive.${e} ${EX}/hive/${e}.cpp LIBS mmj::hive LABELS "hive;example")
endforeach()
# 100M elements by default; the test runs it on 1M, still on 10 threads.
mmj_target(hive.load_balance ${EX}/hive/load_balance.cpp LIBS mmj::hive Threads::Threads)
add_test(NAME hive.load_balance COMMAND hive.load_balance 1000000 10)
set_tests_properties(hive.load_balance PROPERTIES LABELS "hive;example"
    ENVIRONMENT "ASAN_OPTIONS=max_malloc_fill_size=0")
# Fancy-pointer allocators (offset pointers): in place, relocated, saved and loaded.
# Its test allocator maps memory with mmap or VirtualAlloc.
mmj_gtest(hive.fancy_pointer_check ${TS}/hive/fancy_pointer_check.cpp LIBS mmj::hive LABELS hive)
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
# for_each and erase_if must abort, in every build type, when f or pred inserts or erases
# (death tests).
mmj_gtest(hive.contract_check ${TS}/hive/contract_check.cpp LIBS mmj::hive LABELS hive)
# White-box stress test of hive_bitmap (not a CTest test: a minute or two with sanitizers).
# It reads private state, so it is built against a copy of the bitmap headers, made at configure
# time, in which private members are public:
#   cmake --build <dir> --target hive.stress_bitmap, then run it.
set(open_headers ${CMAKE_CURRENT_BINARY_DIR}/hive_open_headers)
set(bitmap_headers hive_common.hpp hive_elements.hpp hive_link.hpp hive_bitmap.hpp
    hive_bitmap/block.hpp hive_bitmap/container.hpp hive_bitmap/iterator.hpp)
file(MAKE_DIRECTORY ${open_headers}/hive/hive_bitmap)
foreach(h ${bitmap_headers})
    set(src ${CMAKE_CURRENT_SOURCE_DIR}/include/hive/${h})
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${src})
    file(READ ${src} text)
    if(h MATCHES "^hive_bitmap/")
        string(REGEX REPLACE "\n([ \t]*)private:" "\n\\1public:" text "${text}")
        string(REPLACE "\nclass hive_bitmap : private" "\nstruct hive_bitmap : public" text "${text}")
        string(REPLACE "\nclass hive_iterator : private" "\nclass hive_iterator : public" text "${text}")
    endif()
    file(WRITE ${open_headers}/tmp "${text}")
    file(COPY_FILE ${open_headers}/tmp ${open_headers}/hive/${h} ONLY_IF_DIFFERENT)
endforeach()
mmj_target(hive.stress_bitmap ${TS}/hive/stress_bitmap.cpp LIBS GTest::gtest_main)
set_target_properties(hive.stress_bitmap PROPERTIES EXCLUDE_FROM_ALL TRUE)
target_include_directories(hive.stress_bitmap PRIVATE ${open_headers})
if(TBB_FOUND)
    mmj_gtest(hive.parallel_tbb_test ${TS}/hive/parallel_tbb_test.cpp
             LIBS mmj::hive_tbb LABELS "hive;parallel;tbb")
endif()
# blockwise_elements() under std::for_each(std::execution::par, ...) and others: libstdc++ runs
# them on oneTBB; MSVC has its own thread pool.
if(TBB_FOUND)
    mmj_gtest(hive.std_parallel_test ${TS}/hive/std_parallel_test.cpp
             LIBS mmj::hive TBB::tbb LABELS "hive;parallel;tbb")
elseif(MSVC)
    mmj_gtest(hive.std_parallel_test ${TS}/hive/std_parallel_test.cpp
             LIBS mmj::hive LABELS "hive;parallel")
endif()

# Every header together in one translation unit: catches name clashes in mmj::containers.
mmj_gtest(all_headers ${TS}/all_headers.cpp
         LIBS mmj::containers LABELS workspace)
target_include_directories(all_headers PRIVATE
    $<$<NOT:$<BOOL:${TBB_FOUND}>>:${STUB}>)
endif()  # MMJ_HIVE_EXTENSIONS

if(MMJ_PLF_COMPARISON)
    # Our hive test suite run against plf::hive (not a CTest test: plf fails a few checks).
    mmj_target(hive_test_plf "${HIVE_SUITE}"
               LIBS mmj_plf_hive GTest::gtest_main DEFS HIVE_PLF)
    set_target_properties(hive_test_plf PROPERTIES EXCLUDE_FROM_ALL TRUE)
    target_include_directories(hive_test_plf PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
endif()

# Complexity tests (tests/complexity/): work counted from outside at n, 2n and 4n.
add_subdirectory(tests/complexity)

# ---- benchmark results in the docs -------------------------------------------------------
# Every benchmark number in the docs matches benchmarks/results/metrics.json. (The benchmarks
# themselves are in benchmarks/, built with -DMMJ_BUILD_BENCHMARKS=ON.)
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
    add_test(NAME docs.benchmark_numbers
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/bench/fill_docs.py --check)
    set_tests_properties(docs.benchmark_numbers PROPERTIES LABELS workspace)
endif()
