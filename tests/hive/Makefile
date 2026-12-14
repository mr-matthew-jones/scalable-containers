# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 Matthew Jones
# Quick runs of the hive tests, stress test and benchmarks with GCC, from tests/hive/.
# (The top-level CMake build runs all of these tests too.) Headers are in ../../include/hive:
#   hive_simple.hpp      hive_simple<T>, the reference: simple and easy to read
#   hive.hpp             hive<T, hive_layout>, O(1) get_iterator(); includes:
#     hive_bitmap.hpp      detail::hive_bitmap, live and free bitmaps per block
#     hive_skipfield.hpp   detail::hive_skipfield, jump-counting skipfield,
#                          fastest dense iteration
CXX ?= g++
STD = -std=c++20
SAN = -O1 -g -fsanitize=address,undefined
export ASAN_OPTIONS = max_malloc_fill_size=0
ROOT = ../..
INC = -I$(ROOT)/include
BENCH = $(ROOT)/benchmarks/hive

.PHONY: stress test fancy codegen bench fetch-plf bench-plf test-plf clean
test:
	$(CXX) $(STD) $(SAN) -Wall -Wextra $(INC) test_hive.cpp -o /tmp/hive_test_ref && /tmp/hive_test_ref
	for d in "" -DMMJ_HIVE_SKIPFIELD_FORCE=1 -DMMJ_HIVE_SKIPFIELD_FORCE=2; do \
	  $(CXX) $(STD) $(SAN) -Wall -Wextra -DHIVE_SKIPFIELD $$d $(INC) test_hive.cpp -o /tmp/hive_test_skipfield && /tmp/hive_test_skipfield || exit 1; \
	  $(CXX) $(STD) $(SAN) $$d -DMMJ_HIVE_SKIPFIELD_NUMBER_LIMIT=100 $(INC) order_check.cpp -o /tmp/hive_order && /tmp/hive_order || exit 1; \
	done
	$(CXX) $(STD) $(SAN) -Wall -Wextra -DHIVE_BITMAP $(INC) test_hive.cpp -o /tmp/hive_test_bitmap && /tmp/hive_test_bitmap
	$(CXX) $(STD) $(SAN) -Wall -Wextra $(INC) allocator_check.cpp -o /tmp/hive_allocator_check && /tmp/hive_allocator_check
	$(CXX) $(STD) $(SAN) -Wall -Wextra $(INC) cached_iterator_check.cpp -o /tmp/hive_cached_iterator_check && /tmp/hive_cached_iterator_check
	$(MAKE) fancy

# Fancy-pointer allocators: offset pointers, in place, relocated and saved to a
# file and loaded back (with sanitizers, and at -O2, where offset-pointer bugs
# show), and the compile-time rejection of elements too large for the
# relocation granularity.
fancy:
	$(CXX) $(STD) $(SAN) -Wall -Wextra $(INC) fancy_pointer_check.cpp -o /tmp/hive_fancy_check && /tmp/hive_fancy_check /tmp/hive_fancy_check.arena
	$(CXX) $(STD) -O2 -Wall -Wextra $(INC) fancy_pointer_check.cpp -o /tmp/hive_fancy_check_o2 && /tmp/hive_fancy_check_o2 /tmp/hive_fancy_check.arena
	for l in 0 1; do \
	  if $(CXX) $(STD) -fsyntax-only $(INC) -DFANCY_TOO_LARGE_LAYOUT=$$l fancy_pointer_too_large.cpp 2>/dev/null; then \
	    echo "fancy_pointer_too_large (layout $$l) compiled, but must not"; exit 1; \
	  else echo "fancy_pointer_too_large (layout $$l): rejected, as it should be"; fi; \
	done

# Machine code with std::allocator compared function by function against another tree
# (for example the main library before the fancy-pointer work): OLD=<path to that tree>.
codegen:
	../../tools/hive/codegen_tree_diff.sh $(OLD) $(ROOT)

# White-box stress test: built against a copy of the headers in which private
# members are public, so it can check internal invariants. Slow (a minute or two).
OPEN = /tmp/hive_open_headers
stress:
	rm -rf $(OPEN) && mkdir -p $(OPEN)
	mkdir -p $(OPEN)/hive
	cp -r $(ROOT)/include/hive/hive_common.hpp $(ROOT)/include/hive/hive_link.hpp $(ROOT)/include/hive/hive_bitmap $(ROOT)/include/hive/hive_bitmap.hpp $(OPEN)/hive/
	cp stress_bitmap.cpp $(OPEN)/
	sed -i -e 's/^\(\s*\)private:/\1public:/' \
	       -e 's/^class hive_bitmap : private/struct hive_bitmap : public/' \
	       -e 's/^class hive_iterator : private/class hive_iterator : public/' \
	       $(OPEN)/hive/hive_bitmap/*.hpp
	$(CXX) $(STD) $(SAN) -I$(OPEN) $(OPEN)/stress_bitmap.cpp -o /tmp/hive_stress_bitmap && /tmp/hive_stress_bitmap

bench:
	$(CXX) $(STD) -O2 $(INC) $(BENCH)/bench.cpp -o /tmp/hive_bench && /tmp/hive_bench > $(BENCH)/results.csv

# Comparison with plf::hive (third-party, zlib). PLF is the folder holding plf_hive.h; by default
# third_party/plf_hive at the top level, where fetch-plf downloads the pinned version (gitignored).
PLF ?= $(ROOT)/third_party/plf_hive
PLF_COMMIT := 24256d0b9a19cc46c11ef99b710eb40de3aebd0c
PLF_SHA256 := fc61cd74c934a5d924d54e67dec87f520afee78bf4d06aba234d0e1f91eb5c43
PLF_URL := https://raw.githubusercontent.com/mattreecebentley/plf_hive/$(PLF_COMMIT)

fetch-plf: $(PLF)/plf_hive.h
$(PLF)/plf_hive.h:
	mkdir -p $(PLF)
	curl -fsSL $(PLF_URL)/plf_hive.h -o $@.tmp
	echo "$(PLF_SHA256)  $@.tmp" | sha256sum -c -
	mv $@.tmp $@
	curl -fsSL $(PLF_URL)/LICENSE.md -o $(PLF)/LICENSE.md

bench-plf: $(PLF)/plf_hive.h
	$(CXX) $(STD) -O2 -DWITH_PLF -I$(PLF) $(INC) $(BENCH)/bench.cpp -o /tmp/hive_bench_plf && /tmp/hive_bench_plf > $(BENCH)/results.csv

# Run our test suite against plf::hive, reporting every failure rather than stopping.
PLF_TEST ?= $(PLF)
test-plf: $(PLF_TEST)/plf_hive.h
	$(CXX) $(STD) $(SAN) -DHIVE_PLF -I$(PLF_TEST) $(INC) test_hive.cpp -o /tmp/hive_test_plf && /tmp/hive_test_plf

clean:
	rm -f /tmp/hive_*
