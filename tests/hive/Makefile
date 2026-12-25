# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 Matthew Jones
# Quick runs of the hive tests, stress test and benchmarks, from tests/hive/. The tests are
# GoogleTest programs and the benchmarks Google Benchmark programs, so both build through the
# top-level CMake (which fetches them); the tests with the asan preset (GCC or Clang, ASan +
# UBSan) in build/asan. Headers are in ../../include/mmj/containers:
#   hive/simple.hpp          hive_simple<T>, the reference: simple and easy to read
#   hive.hpp                 hive<T, hive_layout>, O(1) get_iterator(); includes:
#     hive/detail/bitmap/      detail::hive_bitmap, live and free bitmaps per block
#     hive/detail/skipfield/   detail::hive_skipfield, jump-counting skipfield,
#                              fastest dense iteration
CXX ?= g++
STD = -std=c++20
ROOT = ../..
INC = -I$(ROOT)/include
# CMake from the workspace root, with a preset; ctest runs the tests labelled hive.
CMAKE = cd $(abspath $(ROOT)) && CXX=$(CXX) cmake
CTEST = cd $(abspath $(ROOT)) && ctest

.PHONY: stress test fancy codegen bench fetch-plf bench-plf test-plf clean
# hive_simple, skipfield in 3 layout modes (each with order_check), bitmap, allocator_check,
# cached_iterator_check, contract_check and the fancy-pointer tests.
test:
	$(CMAKE) --preset asan && $(CMAKE) --build --preset asan
	$(CTEST) --preset asan -L hive -j 4

# Fancy-pointer allocators: offset pointers, in place, relocated and saved to a
# file and loaded back (with sanitizers, and at -O2, where offset-pointer bugs
# show), and the compile-time rejection of elements too large for the
# relocation granularity.
fancy:
	$(CMAKE) --preset asan && $(CMAKE) --build --preset asan --target hive.fancy_pointer_check
	$(CTEST) --preset asan -R fancy_pointer -j 4
	$(CMAKE) --preset release && $(CMAKE) --build --preset release --target hive.fancy_pointer_check
	$(CTEST) --preset release -R fancy_pointer -j 4

# Machine code with std::allocator compared function by function against another tree
# (for example the main library before the fancy-pointer work): OLD=<path to that tree>.
codegen:
	../../tools/hive/codegen_tree_diff.sh $(OLD) $(ROOT)

# White-box stress test: built against a copy of the headers in which private
# members are public (CMake makes it, in build/asan/hive_open_headers), so it can check
# internal invariants. Not a CTest test: about half a minute.
stress:
	$(CMAKE) --preset asan && $(CMAKE) --build --preset asan --target hive.stress_bitmap
	cd $(ROOT) && ASAN_OPTIONS=max_malloc_fill_size=0 build/asan/hive.stress_bitmap

# The benchmarks use Google Benchmark, so they build with CMake: these run the hive benchmark
# through tools/bench/run_benchmarks.py, which writes results.csv and metrics.json and updates
# the docs (see benchmarks/README.md).
bench:
	python3 $(ROOT)/tools/bench/run_benchmarks.py --only hive

# Comparison with plf::hive (third-party, zlib). PLF is the folder holding plf_hive.h; by default
# third_party/plf_hive at the top level, where fetch-plf downloads the pinned version (gitignored).
PLF ?= $(ROOT)/third_party/plf_hive
PLF_COMMIT := 1378d52731c57b22c842cab03beef080c23d6278
PLF_SHA256 := 89d187ca526341fa99f91a3e8642e64af7e59993519a8efe690ba30f77e61ee0
PLF_URL := https://raw.githubusercontent.com/mattreecebentley/plf_hive/$(PLF_COMMIT)

fetch-plf: $(PLF)/plf_hive.h
$(PLF)/plf_hive.h:
	mkdir -p $(PLF)
	curl -fsSL $(PLF_URL)/plf_hive.h -o $@.tmp
	echo "$(PLF_SHA256)  $@.tmp" | sha256sum -c -
	mv $@.tmp $@
	curl -fsSL $(PLF_URL)/LICENSE.md -o $(PLF)/LICENSE.md

bench-plf: $(PLF)/plf_hive.h
	python3 $(ROOT)/tools/bench/run_benchmarks.py --only hive --plf

# Run our main suite (tests/hive/README.md) against plf::hive, reporting every failure rather
# than stopping.
PLF_TEST ?= $(PLF)
test-plf: $(PLF_TEST)/plf_hive.h
	$(CMAKE) -S . -B build/plf -G Ninja -DCMAKE_BUILD_TYPE=Debug -DMMJ_SANITIZE=address,undefined \
	  -DMMJ_PLF_COMPARISON=ON -DMMJ_PLF_DIR=$(realpath $(PLF_TEST))
	$(CMAKE) --build build/plf --target hive_test_plf
	cd $(ROOT) && ASAN_OPTIONS=max_malloc_fill_size=0 build/plf/hive_test_plf

clean:
	rm -f /tmp/hive_*
	rm -rf $(ROOT)/build/plf
