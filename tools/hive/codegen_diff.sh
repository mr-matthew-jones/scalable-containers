#!/bin/sh
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 Matthew Jones
# Compare the machine code GCC generates for a hive's main operations under two
# versions of a header. Use it after a refactor that should change nothing.
#
#   tools/hive/codegen_diff.sh OLD_HEADER NEW_HEADER CLASS
#   e.g. git worktree add /tmp/hive_old HEAD~1
#        tools/hive/codegen_diff.sh /tmp/hive_old/include/mmj/containers/hive/detail/bitmap/container.hpp \
#              include/mmj/containers/hive/detail/bitmap/container.hpp mmj::containers::detail::hive_bitmap
#
# OLD_HEADER must still find its own includes (a git worktree keeps them beside it).
# Prints one line per operation: identical, or how the instruction count moved.
# A difference is not necessarily a regression: time it before worrying.
set -e
old=$(realpath "$1"); new=$(realpath "$2"); cls=$3
dir=$(mktemp -d)
cat > "$dir/probe.cpp" <<CPP
#include <array>
#include HDR
using H = CLS<long>;
using H64 = CLS<std::array<char, 64>>;
extern "C" {
long f_sum(const H& h) { long s = 0; for (long x : h) s += x; return s; }
long f_rsum(const H& h) { long s = 0; for (auto it = h.end(); it != h.begin();) s += *--it; return s; }
void f_insert(H& h, long n) { for (long i = 0; i < n; ++i) h.insert(i); }
H::iterator f_erase(H& h, H::const_iterator it) { return h.erase(it); }
H::iterator f_getit(H& h, const long* p) { return h.get_iterator(p); }
H::iterator f_next(H::iterator it, long n) { return next(it, n); }
long f_dist(H::iterator a, H::iterator b) { return distance(a, b); }
bool f_less(H::iterator a, H::iterator b) { return a < b; }
void f_splice(H& a, H& b) { a.splice(b); }
void f_reserve(H& h, std::size_t n) { h.reserve(n); }
void f_sort(H& h) { h.sort(); }
void f_insert64(H64& h) { h.insert({}); }
}
CPP
for v in old new; do
  eval hdr=\$$v
  g++ -std=c++20 -O2 -DHDR="\"$hdr\"" -DCLS="$cls" -c "$dir/probe.cpp" -o "$dir/$v.o"
done
for f in f_sum f_rsum f_insert f_erase f_getit f_next f_dist f_less f_splice f_reserve f_sort f_insert64; do
  for v in old new; do
    objdump -d --no-show-raw-insn "$dir/$v.o" | awk -v f="<$f>:" '$0 ~ f {p=1; next} p && /^$/ {exit} p' |
      sed -E 's/^ *[0-9a-f]+:\s*//; s/[0-9a-f]+ <[^>]*>/ADDR/g; s/#.*//' > "$dir/$v.$f.s"
  done
  if cmp -s "$dir/old.$f.s" "$dir/new.$f.s"; then
    printf '%-11s identical (%s instructions)\n' $f $(wc -l < "$dir/new.$f.s")
  else
    printf '%-11s differs: %s -> %s instructions\n' $f $(wc -l < "$dir/old.$f.s") $(wc -l < "$dir/new.$f.s")
  fi
done
rm -rf "$dir"
