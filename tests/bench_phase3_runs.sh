#!/bin/bash
#
# Repeat the Phase 3 benchmark and summarize run-to-run variance.
#
# Usage: tests/bench_phase3_runs.sh [runs] [requests] [clients]
#
# Each run starts a fresh coordinator via tests/bench_phase3.sh, so
# the samples are independent. The summary reports each run and the
# min/median/max throughput across runs. A small spread is the
# evidence that the numbers in docs/BENCHMARK.md are reproducible.

set -u

RUNS="${1:-3}"
REQUESTS="${2:-20000}"
CLIENTS="${3:-8}"

if [ "$RUNS" -lt 2 ]; then
    echo "runs must be at least 2" >&2
    exit 2
fi

cd "$(dirname "$0")/.."

WORKDIR="$(mktemp -d /tmp/idr_bench_runs.XXXXXX)" || exit 1
trap 'rm -rf "$WORKDIR"' EXIT

for i in $(seq 1 "$RUNS"); do
    echo "===== run $i/$RUNS ====="
    if ! bash tests/bench_phase3.sh "$REQUESTS" "$CLIENTS" \
        > "$WORKDIR/run.$i.log" 2>&1; then
        echo "run $i failed:" >&2
        cat "$WORKDIR/run.$i.log" >&2
        exit 1
    fi
    grep -E 'BENCHMARK RESULTS|Throughput|p50:|p95:|p99:|p99\.9:' \
        "$WORKDIR/run.$i.log"
done

python3 - "$WORKDIR" "$RUNS" <<'PY'
import math
import statistics
import sys
from pathlib import Path

workdir = Path(sys.argv[1])
runs = int(sys.argv[2])


def parse_run(path):
    blocks = {}
    current = None
    for line in path.read_text().splitlines():
        marker = "========== BENCHMARK RESULTS: "
        if line.startswith(marker) and line.endswith(" =========="):
            current = line[len(marker):-len(" ==========")]
            blocks[current] = {}
            continue
        if current is None:
            continue
        for label in ("Throughput", "p50", "p95", "p99", "p99.9"):
            prefix = label + ":"
            if line.strip().startswith(prefix):
                value = line.split(":", 1)[1].strip().split()[0]
                blocks[current][label] = float(value)
    return blocks


samples = [parse_run(workdir / f"run.{i}.log") for i in range(1, runs + 1)]
names = list(samples[0].keys())

print()
print("========== ACROSS-RUN SUMMARY ==========")
print(f"Runs: {runs}")
print()

for name in names:
    values = [run[name]["Throughput"] for run in samples]
    median = statistics.median(values)
    print(f"{name}:")
    print("  throughput req/s per run: " +
          ", ".join(f"{v:.0f}" for v in values))
    print(f"  min/median/max: {min(values):.0f} / {median:.0f} / {max(values):.0f} req/s")
    if len(values) >= 2:
        mean = statistics.mean(values)
        stdev = statistics.stdev(values)
        half = 1.96 * stdev / math.sqrt(len(values))
        print(f"  mean: {mean:.0f} req/s, stdev: {stdev:.0f}, 95% CI +/- {half:.0f}")
    for label in ("p50", "p95", "p99", "p99.9"):
        vals = [run[name][label] for run in samples]
        print(f"  {label}: median {statistics.median(vals):.0f} ns "
              f"(min {min(vals):.0f}, max {max(vals):.0f})")
    print()
PY
