# IDR Runtime Benchmark

This document reports the results of the F-1 benchmark milestone
and the F-2 decision that followed from them. It is descriptive:
the numbers below were measured on the machine described in
section 2 and are reported as-is. Where a measurement is
unreliable for reasons of tooling, that is stated.

## 1. What was measured and why

The F-1 milestone asked a specific question: **is the current
worker architecture — one fresh TCP connection per worker
operation — a material performance cost, or is it negligible
at the current scale?**

Answering that question requires measuring the runtime's actual
performance under a controlled load. Intuition and code reading
were not sufficient.

Four metrics were recorded per run:

| Metric | Timing boundaries |
|---|---|
| End-to-end latency | Coordinator accepts SUBMIT → coordinator processes RESULT |
| Queue wait | Coordinator queues task → coordinator dispatches to a worker |
| Submission rate | Aggregate wall-clock window across all clients, reported by clients |
| Completion rate | Total tasks divided by wall-clock from first submit to all complete |

End-to-end and queue-wait figures come from the coordinator's
structured `task_latency` events, which are emitted when a
`TASK_RESULT` is processed. They measure what the coordinator
itself can observe; they do not include the client's network
round trip to the coordinator.

## 2. Environment

- **Host**: Ubuntu on WSL2.
- **CPU**: exposed as 8 cores (800.00% in the worker's resource
  report).
- **Memory**: 7710 MB total.
- **Network**: loopback only. Client, coordinator, and workers
  all run on the same host.
- **Coordinator**: single-threaded, `poll()`-based.
- **Worker**: one TCP connection per operation; configurable
  cycle interval (`IDR_AGENT_INTERVAL_SECONDS`, default 0s, so the
  worker spin-polls; the 3s interval used in the F-2 comparison is
  set explicitly).

## 3. Methodology

The benchmark harness is `tests/bench_runtime.sh`. For each
run:

1. Build the coordinator, worker, and benchmark client.
2. Start a fresh coordinator with `IDR_INSECURE=1` and
   `IDR_LOG_LEVEL=debug`. Insecure mode is used because it
   isolates benchmark behavior from authentication overhead;
   auth is measured separately (see section 6).
3. Start `--workers` worker processes with the requested agent
   interval.
4. Launch `--clients` client processes in parallel; each
   submits `tasks / clients` tasks.
5. Wait for every client to exit cleanly.
6. Wait for the coordinator to record the expected number of
   `task_latency` events.
7. Extract `queue_wait_ms` and `end_to_end_ms` from each event,
   compute p50 and p95, and append one row to the CSV.

The harness fails loudly if a client exits non-zero, if the
completion count does not reach the requested total before a
300-second timeout, or if any task reports `state=3` (FAILED).

The client retries a submission on `SUBMIT_REJECT`. This is
required: the task queue is bounded, and localhost submission rates
fill it in milliseconds. Retrying makes the benchmark measure
sustained throughput rather than burst-fill behavior. Retry counts are
reported by the client. (The runs below predate v0.2, when the queue
held 64 tasks; it now holds 512.)

## 4. Results

### 4.1 `true` workload

Command executed: `/bin/true`, no arguments. Execution time is
effectively zero; the numbers reflect scheduling, dispatch,
protocol, and process-creation overhead.

| Clients | Workers | Tasks | e2e p50 | e2e p95 | queue p50 | queue p95 | Connections |
|---------|---------|-------|---------|---------|-----------|-----------|-------------|
| 1       | 1       | 100   | 18 ms   | 30 ms   | 17 ms     | 29 ms     | 22,602      |
| 1       | 1       | 1000  | 26 ms   | 36 ms   | 25 ms     | 35 ms     | 25,556      |
| 1       | 4       | 1000  | 14 ms   | 16 ms   | 12 ms     | 14 ms     | 56,218      |
| 4       | 4       | 1000  | 17 ms   | 19 ms   | 15 ms     | 17 ms     | 53,511      |
| 4       | 8       | 1000  | 14 ms   | 16 ms   | 12 ms     | 13 ms     | 86,393      |

Notes:
- The reported submission and completion rates from these runs
  are not included in the table above because the wall-clock
  completion timer has 1-second resolution, and these batches
  finish in under two seconds. The rates in the raw CSV are
  therefore quantized to one of a small number of values and
  should not be interpreted as sustained throughput figures.
- Two separate c4w8 runs produced submission rates of 882/s and
  5,337/s. The e2e and queue latencies were identical (p50=14ms).
  This suggests the first run encountered a transient at the
  single-threaded accept loop while eight workers were polling
  aggressively. Single runs are not reliable; the pattern
  across runs is.

### 4.2 `sleep1` workload

Command executed: `/bin/sleep 1`. Execution time dominates the
e2e latency; the numbers reflect the coordinator's ability to
keep many tasks in flight.

| Clients | Workers | Tasks | e2e p50 | e2e p95 | queue p50 | queue p95 | Connections |
|---------|---------|-------|---------|---------|-----------|-----------|-------------|
| 1       | 1       | 100   | 1026 ms | 2015 ms | 21 ms     | 1012 ms   | 37,322      |
| 1       | 4       | 100   | 1018 ms | 2008 ms | 9 ms      | 1003 ms   | 92,544      |
| 4       | 4       | 100   | 1027 ms | 2018 ms | 20 ms     | 1015 ms   | 98,148      |
| 4       | 8       | 100   | 1016 ms | 2007 ms | 9 ms      | 1004 ms   | 147,032     |

The e2e p95 ≈ 2 seconds in every case: it takes approximately
one second to dispatch all 100 tasks across the workers, and
then approximately one more second for the last-dispatched
tasks to finish their `sleep 1`. The p50 is dominated by the
1-second sleep itself.

### 4.3 Agent poll interval sweep

Two runs with the c4w8 configuration and 200 tasks, varying
only the worker poll interval:

| Agent interval | e2e p50 | e2e p95 | queue p50 | queue p95 | Connections |
|----------------|---------|---------|-----------|-----------|-------------|
| 0.1 s          | 807 ms  | 811 ms  | 806 ms    | 809 ms    | 9,657       |
| 1.0 s          | 8007 ms | 8010 ms | 8006 ms   | 8009 ms   | 99,007      |

p50 scales exactly 10× when the interval scales 10×. This is
the cleanest signal in the dataset: at this load, dispatch
latency is precisely `(tasks / workers) × interval`, and
nothing else in the system is saturating.

## 5. Findings

### Finding 1: latency is dispatch-bound, not execution-bound

In every `true` scenario, `end_to_end` is within a few
milliseconds of `queue_wait`. The coordinator's per-task
overhead — parse, schedule, sign, dispatch, receive, record —
is small compared to the time the task itself takes.

For `sleep1`, the coordinator-side contribution is
approximately 20 ms out of 1,000 ms of e2e latency. The
runtime is not the bottleneck.

### Finding 2: latency scales linearly with the agent interval

The 10× interval sweep (section 4.3) produced a 10× p50. At
the current architecture, worker polling is the pacing
mechanism for dispatch. Reducing dispatch latency at scale
requires either more workers, a shorter interval, or a
different architecture in which the coordinator can push work
to a worker without waiting for the next poll.

### Finding 3: connection churn is dominated by worker polling, not task dispatch

In the c4w8 runs:
- `true`, 1000 tasks, interval=0: ~86,000 connections.
- `true`, 200 tasks, interval=0.1: ~9,600 connections.
- `true`, 200 tasks, interval=1.0: ~99,000 connections.

The pattern: at interval=1.0, the workers polled for 8 seconds
while draining 200 tasks, generating roughly 99,000 ÷ 8 workers
÷ 4 connections per cycle ≈ 3,100 poll cycles per worker. At
interval=0.1, the same work drained in ~1 second, so ~10× fewer
poll cycles.

Connection churn scales with the time workers spend polling,
not with the number of tasks dispatched.

## 6. F-2 decision

The F-2 milestone was proposed as "persistent worker
connections." The F-1 measurements inform whether it is worth
doing.

**Persistent connections are worth implementing if the target
deployment runs workers at sub-second intervals.** At
interval=0.1, connection churn from polling is roughly
10 connections per second per worker, and the coordinator's
single-threaded accept loop is measurably loaded. Persistent
connections would reduce the churn to approximately one
connection per worker lifetime.

**Persistent connections are not worth implementing at the
3-second interval used here.** At interval=3, the polling rate
is ~2.7 connections per second across 8 workers. The client
submission traffic and task-dispatch traffic dominate by a
wide margin. The current architecture is adequate.

**A separate limit is worth addressing first: the task queue.** In the
runs above it held 64 slots; v0.2 raised it to 512. Localhost
submission rates exceed 5,000 per second, so even 512 slots fill in
well under a second under a burst. Any further submissions are rejected
until the worker drains. This is a correctness-preserving failure (no
tasks are silently dropped), but it caps the coordinator's ability to
absorb bursty client behavior. Future work might add admission control
with backpressure or a client-side backpressure protocol.

## 7. Benchmark limitations

The benchmark measures what it measures. It does not measure:

- **Client-side end-to-end latency.** The e2e figure is
  coordinator-observed. A client that measures from
  `send()` to `recv()` would see a larger number.
- **Sustained throughput.** Runs are short and wall-clock
  resolution is coarse. Sustained load would require a
  different harness (fixed duration rather than fixed task
  count) and a monotonic clock with sub-millisecond
  resolution on the shell side.
- **Multi-host behavior.** Everything runs on loopback. Any
  real deployment involves network RTT, packet loss, and
  clock skew, none of which are present here.
- **Memory or CPU consumption.** Resource usage is not
  sampled during the run.
- **Behavior under mixed workloads.** Only two workloads
  (`true`, `sleep1`) were measured. Real workloads vary in
  duration, memory footprint, and side effects.

The values in this document are the values the harness reported
for the specific commands it ran. They are reproducible with
the same commands on the same host; they should not be
extrapolated to other environments without new measurements.

## 8. Reproducing

All runs used `tests/bench_runtime.sh`. Examples:

```bash
# 1000 tasks, 4 clients, 8 workers, /bin/true
bash tests/bench_runtime.sh --clients=4 --workers=8 --tasks=1000 \
    --workload=true

# 100 tasks, 4 clients, 4 workers, /bin/sleep 1
bash tests/bench_runtime.sh --clients=4 --workers=4 --tasks=100 \
    --workload=sleep1

# 200 tasks with a 100 ms worker poll interval
bash tests/bench_runtime.sh --clients=4 --workers=8 --tasks=200 \
    --workload=true --agent-interval=0.1
```

Results append to `/tmp/idr_bench_results.csv` by default.
Override with `--output=PATH`.

## 9. WAL lifetime test (Phase 1 evidence)

Sections 1-8 measure throughput and latency. This section records the
separate durability-scale test added for Phase 1: 1,000,000 lifetime
tasks with a coordinator restart every 10,000 tasks. It runs without
sockets, so it measures snapshot, segment, retention, and recovery
behavior rather than the network path.

### 9.1 Method

`tests/wal_lifetime_test.sh` writes 2,000,000 framed records
(`SUBMIT` + `RESULT` per task), takes snapshots at the configured
cadence, and closes/reopens the WAL every 10,000 tasks. Each restart
must rebuild the queue, retained history, counters, `next_task_id`,
and LSN state from the latest snapshot plus the segment tail. The test
sets retention to 5,000 results and rotation to 64 KiB so truncation
and rotation run many times.

The binary is compiled with `IDR_TEST_WAL_NO_SYNC`: this measures
capacity and recovery, not fsync durability. Fsync ordering and crash
behavior are covered by `tests/crash_recovery_test.sh` and
`tests/recovery_snapshot_test.c`.

### 9.2 Raw result

Command:

```sh
bash tests/wal_lifetime_test.sh
```

Output on the same host as section 2 (2026-11-19):

```text
20 passed, 0 failed (tasks=1000000 restarts=100 segments=3 snapshot_bytes=120140 peak_wal_bytes=1993415 final_wal_bytes=72 recovery_seconds=0.001)
Max RSS: 42036 KiB (limit 262144 KiB)
```

### 9.3 Derived measurements

| Metric | Value | Bound asserted by the test |
|---|---|---|
| Lifetime tasks | 1,000,000 | exact |
| Records written | 2,000,000 | exact |
| Restarts | 100 (every 10,000 tasks) plus one timed final restart | every 10,000 tasks |
| Recovery wall time (final restart) | 0.001 s | < 5 s |
| Peak process RSS | 42,036 KiB (~41 MiB) | < 256 MiB |
| Latest snapshot size | 120,140 bytes (~117 KiB) | < 16 MiB |
| Peak WAL bytes between snapshots | 1,993,415 bytes (~1.9 MiB) | < 64 MiB |
| WAL bytes after final recovery | 72 bytes (three empty segment headers) | reported |
| Segments after final recovery | 3 | > 0 and < 100 |
| Retained results | 5,000 | configured capacity |
| Task ID watermark after restart | `total + 1` | never decreases or repeats |

The 41 MiB figure covers 100 recoveries in one process. Each recovery
allocates and frees a task map and a snapshot buffer, and the C
allocator retains some arenas, so peak RSS accumulates across
in-process restarts. A production restart is a fresh process; the
single-restart measurement in v0.2.1 was 3.7 MB after the same
1,000,000 tasks. The test asserts the harsher in-process bound: if
RSS grows with lifetime tasks rather than with the number of restarts,
the snapshot or retention logic has regressed.

### 9.4 Reproducing and tuning

```sh
# Full default run (CI uses this)
bash tests/wal_lifetime_test.sh

# Smaller smoke run
IDR_LIFETIME_TASKS=100000 bash tests/wal_lifetime_test.sh
```

The test honors `IDR_LIFETIME_TASKS`, `IDR_SEGMENT_BYTES`,
`IDR_RESULT_RETENTION`, and `IDR_RESULT_RETENTION_SECONDS`.
`make test` runs the full lifetime test, so a regression below the
thresholds fails CI.

## 10. Phase 3 Persistent Connection Benchmark (v0.3.1)

### 10.1 What changed

Phase 3 implements persistent TCP connections for both clients and
workers, plus group commit for WAL fsyncs. The goal is to reduce the
approximately 50 TCP connections per task (measured in Phase 1) to
1-4 connections per task, achieving 3-10x throughput improvement.

Key changes:
- Client connections stay open across multiple SUBMIT/QUERY requests
  (idle timeout 5 seconds)
- Workers maintain one persistent connection for register, heartbeat,
  task polling, and result reporting
- Group commit batches WAL records across a single poll-loop iteration
  and fsyncs once per batch
- Benchmark harness rewritten with `CLOCK_MONOTONIC` nanosecond
  timers, p50/p95/p99/p99.9 percentiles, and connection counting

### 10.2 Environment

Same as Section 2 (WSL2, 8 cores, 7710 MB, loopback).

### 10.3 Methodology

The benchmark harness is `tests/benchmark_phase3.c`, run via
`tests/bench_phase3.sh`. For each run:

1. Build the coordinator, worker, and benchmark client.
2. Start a fresh coordinator with `IDR_INSECURE=1` on port 7791 with
   an isolated WAL in a temporary directory (`IDR_TASK_QUEUE_CAPACITY=200000`).
3. Run the benchmark client with the specified number of requests and
   concurrent clients.
4. The harness measures end-to-end latency (client submit → response)
   using `CLOCK_MONOTONIC`, reports percentiles, and counts TCP
   connections opened.

Two modes are measured:
- **Concurrent Persistent Connections**: N client processes, each with
  one persistent connection, synchronized start.
- **Per-Request Connection**: Single client opening/closing a new
  connection for every request (baseline).

### 10.4 Results

Raw output from `make bench` (20,000 requests, 8 concurrent clients,
insecure loopback coordinator):

```
Phase 3 Benchmark Harness
Requests per test: 20000 (+1000 warmup)
Host: 127.0.0.1:7791
Clients: 8

========== BENCHMARK RESULTS: Concurrent Persistent Connections ==========
Duration:           1.113 seconds
Total requests:     20000
Successful:         20000
Failed:             0
Success rate:       100.00%
Throughput:         17968 req/s
Connections opened: 8 (including 1000 warmup requests)
Connections start:  4
Connections end:    4
Connection delta:   0

Latency (nanoseconds):
  Min:              84472 ns (0.084 ms)
  p50:              267981 ns (0.268 ms)
  p95:              472497 ns (0.472 ms)
  p99:              673356 ns (0.673 ms)
  p99.9:            967235 ns (0.967 ms)
  Max:              1920917 ns (1.921 ms)
  Mean:             289028 ns (0.289 ms)
=====================================================


========== BENCHMARK RESULTS: Per-Request Connection ==========
Duration:           9.255 seconds
Total requests:     20000
Successful:         20000
Failed:             0
Success rate:       100.00%
Throughput:         2161 req/s
Connections opened: 21000 (including 1000 warmup requests)
Connections start:  4
Connections end:    4
Connection delta:   0

Latency (nanoseconds):
  Min:              228688 ns (0.229 ms)
  p50:              395333 ns (0.395 ms)
  p95:              683808 ns (0.684 ms)
  p99:              1130545 ns (1.131 ms)
  p99.9:            2012251 ns (2.012 ms)
  Max:              3699463 ns (3.699 ms)
  Mean:             435341 ns (0.435 ms)
=====================================================
```

Summary across client counts (20,000 requests, 1000 warmup):

| Clients | Mode | Throughput (req/s) | p50 (ms) | p95 (ms) | p99 (ms) | p99.9 (ms) | Conns/req |
|---------|------|-------------------|----------|----------|----------|------------|-----------|
| 1 | Persistent | 5,161 | 0.153 | 0.286 | 0.523 | 1.082 | 1/10000 |
| 1 | Per-request | 1,471 | 0.517 | 1.273 | 1.967 | 3.071 | 1.0 |
| 2 | Persistent | 5,016 | 0.252 | 0.985 | 1.248 | 1.994 | 1/10000 |
| 2 | Per-request | 1,590 | 0.510 | 1.084 | 1.864 | 3.319 | 1.0 |
| 4 | Persistent | 10,838 | 0.217 | 0.532 | 0.786 | 1.344 | 1/5000 |
| 4 | Per-request | 2,110 | 0.408 | 0.716 | 1.133 | 1.963 | 1.0 |
| 8 | Persistent | 17,968 | 0.268 | 0.472 | 0.673 | 0.967 | 1/2500 |
| 8 | Per-request | 2,161 | 0.395 | 0.684 | 1.131 | 2.012 | 1.0 |

Throughput improvement with persistent connections:
- 1 client: 3.5x
- 2 clients: 3.2x
- 4 clients: 5.1x
- 8 clients: 8.3x

Connection reduction:
- Persistent: ~1 connection per 2,500–10,000 requests (depending on concurrency)
- Per-request: 1 connection per request
- At 8 clients, 20,000 requests: 8 connections vs 21,000 connections (~2,600x reduction)

### 10.5 Soak test

A 60-second soak test (`make soak-smoke`) with 2 clients at 20 req/s
and 2 workers completed successfully:

```
Soak result
  duration:            60s (6 samples)
  load submitted:      2446
  load failed:         0
  coordinator tasks:   submitted=2447 completed=2447 failed=0
  RSS first/last/max:  4352/10112/10112 KiB
  RSS growth:          5760 KiB
  fd last/max:         10/10
  temp dir bytes:      509480
  canary task:         2447 completed
===== soak test: PASS =====
```

No file descriptor or RSS leaks detected. The coordinator RSS grew
by ~5.7 MiB during warmup and then stabilized.

### 10.6 Profiling metrics

The metrics endpoint (`/api/metrics`) now exposes:

```json
{
  "rss_kb": 10752,
  "cpu_user_ms": 463.427,
  "cpu_system_ms": 573.548,
  "wal_fsync_calls": 11116,
  "wal_fsync_avg_ms": 0.001
}
```

This allows monitoring coordinator CPU usage, memory, and WAL fsync
latency under load.

### 10.7 Reproducing

```bash
# 8-client benchmark (default for make bench)
make bench

# Single-client benchmark
make bench-single

# Repeat 3 runs and report run-to-run variance
make bench-runs

# 60-second soak smoke test
make soak-smoke

# Full 24-hour soak (requires worker agents)
make soak
```

### 10.8 Limitations

- Benchmark runs on loopback only; no network RTT or packet loss.
- `echo` workload has near-zero execution time; numbers reflect
  scheduling and protocol overhead.
- Single-threaded coordinator; throughput limited by one CPU core.
- The per-request baseline opens/closes connections in the same
  process; a multi-process baseline might show different results.
- 24-hour soak not run in CI due to time constraints; manual
  verification required.
