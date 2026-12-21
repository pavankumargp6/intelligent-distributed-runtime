# Automated benchmark, soak, and fuzz evidence

The nightly workflow (`.github/workflows/nightly.yml`) turns the
performance and robustness claims in this repository into repeatable
artifacts. It runs on a schedule and can be started manually from the
Actions tab with `workflow_dispatch`.

| Job | Command | Default duration | Artifact |
|---|---|---|---|
| Benchmark | `make bench-runs` | 3 runs × 20,000 tasks | `benchmark-runs` (`bench-runs.log`) |
| Soak | `make soak` | 30 minutes | `soak-log` (`soak.log`) |
| Fuzz | `bash scripts/fuzz_smoke.sh 120` | 2 minutes per target | `fuzz-crashes` (crash inputs) |

The workflow is intentionally split into separate jobs so one long
soak does not delay benchmark or fuzz feedback.

## Reproducing a run locally

```bash
make clean && make
make bench-runs
make soak-smoke                 # 60-second smoke; use make soak for 24h
bash scripts/fuzz_smoke.sh 60   # requires clang + libFuzzer
```

`make bench-runs` repeats the 8-client benchmark three times and
reports run-to-run variance. Raw output is appended to the shell log;
copy the run into [`docs/BENCHMARK.md`](BENCHMARK.md) when publishing a
result, together with the host and compiler description.

For a new reproducibility record, capture the exact checked-out commit,
working-tree state, environment, and raw command output. From a clean
checkout, run (Bash):

```bash
set -o pipefail
mkdir -p /tmp/idr-benchmark-evidence
{ git rev-parse HEAD; git status --short; uname -a; lscpu; free -m; gcc --version; } \
  | tee /tmp/idr-benchmark-evidence/environment.txt
make clean && make && make bench-runs 2>&1 \
  | tee /tmp/idr-benchmark-evidence/bench-runs.log
```

Retain both files with the measured results. The historical Phase 1
[WAL lifetime report](https://github.com/pavankumargp6/intelligent-distributed-runtime/pull/13)
contains original test output and host details; the merged documentation
snapshot is [here](https://github.com/pavankumargp6/intelligent-distributed-runtime/blob/ff1e35d372e3a3beb05b39a278594cb70187e387/docs/BENCHMARK.md#9-wal-lifetime-test-phase-1-evidence).
The exact executed checkout SHA was not recorded in that historical report;
do not infer it from the later merge commit. The harness uses
`IDR_TEST_WAL_NO_SYNC` and is separate from the request-throughput test.

The soak test samples coordinator RSS and file descriptors. It fails
on descriptor growth, RSS growth beyond the configured bounds, a dead
process, or a canary task that does not complete. Shortening the run
with `IDR_SOAK_SECONDS` is useful for CI smoke checks but is not
evidence for the 24-hour claim.

## Published run: 2026-12-12

The `make bench-runs` path was re-run after fixing the benchmark link
failure (`src/log.c` was missing from `BENCH_SRCS` and `SOAK_SRCS`).

- **Host**: WSL2, Ubuntu, kernel `6.6.87.2-microsoft-standard-WSL2`
- **CPU / memory**: 8 logical CPUs, 7,710 MB
- **Compiler**: gcc 15.2.0
- **Workload**: 20,000 requests, 8 persistent clients, 3 independent
  runs; each run starts a fresh coordinator

| Connection mode | Throughput (req/s, 3 runs) | Mean | p50 | p95 | p99 |
|---|---:|---:|---:|---:|---:|
| Concurrent persistent connections | 17,999 / 18,237 / 18,564 | 18,267 | 0.268 ms | 0.494 ms | 0.635 ms |
| Per-request connection | 2,302 / 2,282 / 2,286 | 2,290 | 0.384 ms | 0.598 ms | 0.763 ms |

Run-to-run throughput spread was 3.1% for persistent connections and
0.9% for per-request connections. The persistent path sustained about
8× the throughput on this host, which is the evidence behind the
Phase 3 connection design. These numbers are host-specific; compare
them only with runs on the same environment.

## Reading a failure

- **Benchmark**: the first thing to check is that the build succeeded.
  A link failure such as a missing `src/log.c` looks like a benchmark
  failure in the log because `make bench-runs` stops before the
  harness starts.
- **Soak**: the log names the exceeded bound (RSS, descriptors, or
  liveness) and holds the last sampled values.
- **Fuzz**: libFuzzer writes a `crash-*`, `leak-*`, `timeout-*`, or
  `oom-*` file and exits non-zero. Attach the artifact to the issue.

## Reproducibility limits

The nightly runner is a shared GitHub-hosted VM. Absolute throughput
and latency vary between runs and are not comparable across hosts.
Compare distributions from the same host and compiler, and use
[`docs/BENCHMARK.md`](BENCHMARK.md) for the canonical documented
results and their stated limitations.
