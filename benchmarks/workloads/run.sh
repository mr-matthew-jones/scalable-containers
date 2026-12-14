#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 Matthew Jones
# Builds the workload benchmarks (see README.md) and runs them, one process per container, at the given scales.
#
#   ./run.sh [--scales="1M 10M 100M"] [--only="mesh_refine particles"] [--out=results] [--quick]
#
# Each run prints one JSON line; they are collected in <out>/runs.jsonl and merged into
# <out>/results.json as one flat map of dotted metric names, e.g.
#   workloads.mesh_refine.refine_s.100M.hive_bitmap
# With MMJ_METRICS_FILE set, every metric is also appended there as an {"id","value","unit"}
# line, for tools/bench/run_benchmarks.py.
# Needs g++ (or CXX), and optionally oneTBB (parallel passes) and plf_hive.h (PLF_DIR; fetched
# into third_party/plf_hive/ by the main build) for the plf::hive comparison.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
# The repository root: two levels up in benchmarks/workloads, or a sibling checkout.
if [ -d "$here/../../include/hive" ]; then root_default="$here/../.."; else root_default="$here/../mmj-containers"; fi
root="${MMJ_ROOT:-$root_default}"
ops="${OPS:-4M}"   # operations per mix in the mixed sweeps
scales="1M 10M 100M"; only="mesh_refine particles graph_bfs worklist selection mixed_hive mixed_index_set"
build="${BUILD_DIR:-/tmp/mmj-workloads-build}"; out="$build/results"
for a in "$@"; do
  case "$a" in
    --scales=*) scales="${a#*=}" ;;
    --only=*) only="${a#*=}" ;;
    --out=*) out="${a#*=}" ;;
    --quick) scales="1M" ;;
    *) echo "unknown option $a" >&2; exit 1 ;;
  esac
done
mkdir -p "$out" "$build"
CXX="${CXX:-g++}"
flags=(-std=c++20 -O2 -DNDEBUG -march=native -I"$here" -I"$root/include")
libs=()
if echo '#include <oneapi/tbb/parallel_for.h>' | "$CXX" -std=c++20 -x c++ -fsyntax-only - 2>/dev/null; then
  flags+=(-DWL_HAVE_TBB); libs+=(-ltbb)
fi
plf_dir="${PLF_DIR:-$root/third_party/plf_hive}"
if [ -f "$plf_dir/plf_hive.h" ]; then flags+=(-DWL_HAVE_PLF -I"$plf_dir"); fi
for w in $only; do
  "$CXX" "${flags[@]}" "$here/$w.cpp" -o "$build/$w" "${libs[@]}" -lpthread
done

have_plf=$([[ " ${flags[*]} " == *WL_HAVE_PLF* ]] && echo 1 || echo 0)
plf() { [ "$have_plf" = 1 ] && echo "$1"; true; }
log="$out/runs.jsonl"
run() {   # run <binary> <args...>
  echo "== $*" >&2
  if ! "$build/$@" >> "$log"; then echo "   (failed or skipped)" >&2; fi
}
bytes() { python3 -c "import sys;s=sys.argv[1];m={'k':1e3,'M':1e6,'G':1e9};print(int(float(s[:-1])*m[s[-1]]) if s[-1] in m else int(s))" "$1"; }

for s in $scales; do
  n=$(bytes "$s")
  for w in $only; do
    case "$w" in
      mesh_refine)
        for c in hive_bitmap hive_skipfield deque_freelist; do run mesh_refine --container=$c --n=$s; done
        if [ "$n" -le 4000000 ]; then   # these search for an element's block when erasing by pointer
          for c in hive_simple $(plf plf_hive); do run mesh_refine --container=$c --n=$s; done
        fi ;;
      particles)
        for c in hive_bitmap hive_skipfield hive_simple $(plf plf_hive) deque_freelist vector; do
          run particles --container=$c --n=$s; done ;;
      graph_bfs)
        for i in index_set vector_bool bytes unordered_set index_set_par atomic_bitmap_par; do
          run graph_bfs --impl=$i --n=$s; done ;;
      worklist)
        for i in index_set_par atomic_flags_vectors atomic_flags_scan dijkstra_seq; do
          run worklist --impl=$i --n=$s; run worklist --impl=$i --n=$s --spacing=1M; done ;;
      selection)
        for f in 0.001 0.01 0.1; do
          for i in index_set_par atomic_bitmap byte_flags sorted_vector; do run selection --impl=$i --n=$s --frac=$f; done
        done ;;
      mixed_hive)
        for c in hive_bitmap hive_skipfield hive_bitmap_iter hive_skipfield_iter $(plf plf_hive) list vector; do
          run mixed_hive --container=$c --n=$s --ops=$ops; done ;;
      mixed_index_set)
        for i in index_set vector_bool std_set unordered_set; do run mixed_index_set --impl=$i --n=$s --ops=$ops; done
        for i in index_set vector_bool std_set; do run mixed_index_set --impl=$i --n=$s --density=0.01 --ops=$ops; done ;;
    esac
  done
done
python3 "$here/merge_results.py" "$log" "$out/results.json"
echo "results: $out/results.json" >&2
