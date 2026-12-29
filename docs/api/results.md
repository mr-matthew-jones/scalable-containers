# Benchmark results {#benchmark_results}

The [results page](results.html) is interactive: filter the measurements by name, hover a bar for
its exact value and its ratio to the best, and jump between containers. Each container has its
own section, linked from its class documentation: [hive](results.html#hive),
[index_set](results.html#index_set), [index_map](results.html#index_map) and
[workloads](results.html#workloads).

The page is built by `tools/docs/build_results.py` from `benchmarks/results/metrics.json`, which
`tools/bench/run_benchmarks.py` writes from the Google Benchmark JSON output. CI checks that the
committed page matches the committed JSON (`build_results.py --check`).

---

Copyright © 2026–2027 Matthew Jones
