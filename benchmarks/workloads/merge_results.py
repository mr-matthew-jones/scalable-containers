# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 Matthew Jones
"""Merges the JSON lines of the workload runs into one file:
  {"metrics": {dotted name: value}, "units": {dotted name: unit}, "runs": [each run's object]}
A later run of the same metric replaces an earlier one. Names are rebuilt from each run's
fields, so lines written in an older name order still merge."""
import json, sys

runs, metrics, units = [], {}, {}
with open(sys.argv[1]) as f:
    for line in f:
        line = line.strip()
        if not line.startswith("{"):
            continue
        r = json.loads(line)
        runs.append(r)
        for k, v in r["metrics"].items():
            # Rebuild the name from the run's fields: workloads.<workload>.<metric>.<scale>.<container>
            short = k[len("workloads." + r["workload"] + "."):].split(".")
            short = next(p for p in short if p in r["units"])
            name = ".".join(["workloads", r["workload"], short, r["scale"], r["container"]])
            metrics[name] = v
            units[name] = r["units"][short]
with open(sys.argv[2], "w") as f:
    json.dump({"metrics": metrics, "units": units, "runs": runs}, f, indent=1)
print(f"{len(runs)} runs, {len(metrics)} metrics -> {sys.argv[2]}", file=sys.stderr)
