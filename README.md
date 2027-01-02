# Intelligent Distributed Runtime (IDR)

[![CI](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/workflows/ci.yml)
[![XERJ Corpus Hub contributor](https://hub.xerj.org/contributors/pavankumargp6/badge.svg)](https://hub.xerj.org/contributors/pavankumargp6)[![Cloud-native CI](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/workflows/cloud-native.yml/badge.svg?branch=development%2Fcloud-native-ai-v1.0)](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/workflows/cloud-native.yml?query=branch%3Adevelopment%2Fcloud-native-ai-v1.0)

**Durable distributed execution, heterogeneous CPU–GPU scheduling, and experimental cloud-native AI infrastructure.**

| Track | Status | Starting point |
|---|---|---|
| Default runtime | v0.8.0 — C/POSIX systems demonstration | Source and usage below |
| Heterogeneous research | v0.9.0-research.1 — experimental software pre-release; manuscript draft | [Release](https://github.com/pavankumargp6/intelligent-distributed-runtime/releases/tag/v0.9.0-research.1) |
| Cloud-native AI | v1.0 development — Phase 7G CI verified (6/6); Phase 7H candidate tested | [Development branch](https://github.com/pavankumargp6/intelligent-distributed-runtime/tree/development/cloud-native-ai-v1.0) |

## Cloud-native AI infrastructure — v1.0 development

The separate development branch extends IDR with Kubernetes orchestration
and native CPU/CUDA inference. It is experimental and is **not** merged
into the default runtime or the frozen research release.

| Phase | Implemented capability | Documentation |
|---|---|---|
| 7A | Helm deployment, retained WAL PVC, CPU workers and recovery | [Kubernetes guide](https://github.com/pavankumargp6/intelligent-distributed-runtime/blob/development/cloud-native-ai-v1.0/docs/KUBERNETES.md) |
| 7B | Go operator, declarative IDRCluster CRD, reconciliation and lifecycle tests | [Operator guide](https://github.com/pavankumargp6/intelligent-distributed-runtime/blob/development/cloud-native-ai-v1.0/docs/OPERATOR.md) |
| 7C | Optional NVIDIA GPU worker pool, device probing and bounded CUDA admission | [GPU deployment guide](https://github.com/pavankumargp6/intelligent-distributed-runtime/blob/development/cloud-native-ai-v1.0/docs/GPU_KUBERNETES.md) |
| 7D | Persistent FP32 CPU/CUDA inference, resident model weights, bounded batching, HTTP endpoints and backpressure | [Inference guide](https://github.com/pavankumargp6/intelligent-distributed-runtime/blob/development/cloud-native-ai-v1.0/docs/INFERENCE.md) |
| 7E | SHA-256-pinned FP32 model checkpoints, bounded artifact validation, CPU/CUDA loading and model identity in HTTP responses | [Checkpoint guide](https://github.com/pavankumargp6/intelligent-distributed-runtime/blob/development/cloud-native-ai-v1.0/docs/MODEL_CHECKPOINT.md) |
| 7F | Kubernetes-native inference, immutable checkpoint ConfigMaps, health probes, model rollout/rollback and engine recovery | [Inference deployment guide](https://github.com/pavankumargp6/intelligent-distributed-runtime/blob/development/cloud-native-ai-v1.0/docs/INFERENCE_KUBERNETES.md) |
| 7G | Deadline-aware dynamic FIFO batching, queue backpressure, request expiry and batch accounting | [Batching guide](https://github.com/pavankumargp6/intelligent-distributed-runtime/blob/development/cloud-native-ai-v1.0/docs/INFERENCE_BATCHING.md) |
| 7H (candidate) | Prometheus inference metrics, Grafana dashboard configuration and optional CPU-only HPA | Development branch integration and CI pending |

**Phase 7H candidate validation:** All 14 focused Google Colab gates passed on the exact patched Phase 7G commit, including 30/30 inference tests on CPU and 30/30 on physical Tesla T4 (CUDA 13.0). The new metrics tests independently checked 64 native HTTP inference rows per backend, queue/terminal accounting and concurrent scrapes; five new Helm tests passed. CPU- and queue-based HPA configuration is opt-in; live metrics-driven scaling, actual GPU allocation in Kubernetes and a deployed Grafana instance are not established. Phase 7H integration CI is pending.

**Phase 7G validation:** Full inherited CPU regressions, 25/25 focused inference tests locally (also under combined ASan/UBSan, leak detection disabled), seven Helm checks, real Kubernetes API admission and operator integration passed. Google Colab passed 14/14 focused gates including 25/25 CPU and 25/25 physical Tesla T4 inference tests. Across local CPU, Colab CPU and Colab T4, 72 benchmark cells verified 9,216 rows. On the T4 burst fixture the median cell P95 was 3.976 ms for singleton versus 1.756 ms for dynamic batching, but paced P95 worsened from 0.380 to 2.473 ms. These fixed-load, non-HTTP measurements on a small FP32 fixture do not establish general performance superiority. [All six GitHub Actions jobs passed](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/53283362098) on commit `1e4aad0`, including CPU Docker/kind lifecycle and CUDA image compilation. Physical Kubernetes GPU allocation remains unverified. The research manuscript remains an unpublished working draft.

**Phase 7F validation:** [All six GitHub Actions jobs passed](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/53249719460) on commit [`008ab7e`](https://github.com/pavankumargp6/intelligent-distributed-runtime/commit/008ab7e8f368cf0906094b56925b5163faed31be), including real CPU kind inference deployment, checkpoint rollout/rollback, engine and Pod recovery, GPU-unschedulable negative control, and CPU/CUDA image compilation. Focused inference suites passed 17/17 locally (also 17/17 with ASan/UBSan, leak detection disabled), 17/17 on Colab CPU and 17/17 on physical Tesla T4 (CUDA 13.0). Live GPU allocation inside Kubernetes has not been validated; the CUDA execution tests ran outside Kubernetes. See the [Phase 7F validation ledger](https://github.com/pavankumargp6/intelligent-distributed-runtime/blob/development/cloud-native-ai-v1.0/docs/PHASE7F_VALIDATION.md).

**Phase 7E validation:** Recorded at commit [`bde0ead`](https://github.com/pavankumargp6/intelligent-distributed-runtime/commit/bde0ead09d519ee4085ff245a4d7ec3e3a8123d3). Phase 7D and 7E inference suites passed 24/24 focused tests across Colab CPU and physical Tesla T4 (CUDA 13.0); each checkpoint backend verified 86 independent-reference rows and 32 loopback HTTP requests. The complete inherited physical GPU audit passed 13/13 gates on the tested candidate, including both strict adaptive replays, without relaxing the criteria. Local full CPU regression, sanitizer checks (leak detection disabled), Go/Kubernetes API-server tests and frozen research replay passed. Commit-specific CI: [Cloud-native Phase 7A–7E](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/53183705914). See the [Phase 7E validation ledger](https://github.com/pavankumargp6/intelligent-distributed-runtime/blob/development/cloud-native-ai-v1.0/docs/PHASE7E_VALIDATION.md) for evidence and limitations. This is a fixed-shape model-serving prototype, not a general pretrained-model platform or production benchmark. Live GPU Kubernetes allocation is not yet validated.

**Phase 7D validation:** [GitHub Actions — all five jobs passed](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/53139896811)
on commit [`0defd00`](https://github.com/pavankumargp6/intelligent-distributed-runtime/commit/0defd005ee8548ca83b1a3e16a654df11ac074f6),
including CPU/CUDA inference image compilation, native CPU regressions,
Helm/kind recovery, operator lifecycle, and Go race/API-server tests.

Physical Google Colab Tesla T4 (CUDA 13.0) testing passed all six native
inference checks, 129 independent-reference rows and 80 batcher/HTTP
requests. The inherited physical audit passed 12 of 13 gates; the strict
event-driven replay passed 12/12 bursts (144 tasks, 4,704 records), while
the historical polling-overlap failure remains documented. CPU median
RPC latency was lower than CUDA at each tested batch size in the small
exploratory inference fixture; no general GPU speedup is claimed.

The inference engine uses generated weights, not a pretrained model, and
is a separate serving prototype rather than a durable scheduler
integration. Live GPU Kubernetes device-plugin allocation and production
model serving remain unvalidated. See the [Phase 7D validation ledger](https://github.com/pavankumargp6/intelligent-distributed-runtime/blob/development/cloud-native-ai-v1.0/docs/PHASE7D_VALIDATION.md)
for results, limitations and provenance.

To try the inference CPU tests, use the development branch:

```bash
git clone --branch development/cloud-native-ai-v1.0 https://github.com/pavankumargp6/intelligent-distributed-runtime.git
cd intelligent-distributed-runtime
make test-phase7d-cpu test-phase7e-cpu test-phase7f-cpu
```



## Research software pre-release — v0.9.0-research.1

IDR's heterogeneous CPU–GPU research track is available as an
**experimental, source-only pre-release**. It extends the C/POSIX
runtime with native CUDA workloads, capability and GPU-memory admission,
cost-aware placement, completion-driven dispatch, and bounded persistent
CUDA services.

[Research release](https://github.com/pavankumargp6/intelligent-distributed-runtime/releases/tag/v0.9.0-research.1) ·
[Research branch](https://github.com/pavankumargp6/intelligent-distributed-runtime/tree/research/heterogeneous-runtime-v0.9) ·
[Working manuscript draft (PDF)](https://github.com/pavankumargp6/intelligent-distributed-runtime/releases/download/v0.9.0-research.1/IDR_Research_Preprint.pdf) ·
[Final quality audit](https://github.com/pavankumargp6/intelligent-distributed-runtime/releases/download/v0.9.0-research.1/RELEASE_AUDIT.md) ·
[Release CI (12/12 passed)](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/52339863651)

The archived single-host NVIDIA Tesla T4 study completed **280/280
experimental cells** and **16,800 verified evaluation tasks**. The
pre-specified placement comparisons were inconclusive; the evidence does
not establish scheduling superiority or simultaneous kernel execution.
The release also passed a full supplemental CPU regression under
AddressSanitizer and UndefinedBehaviorSanitizer (leak detection disabled).
Report-only analyzer findings and experimental limitations are retained in
the audit.

The research manuscript is a working draft, not a formal publication.
The software pre-release and its draft manuscript attachment do not constitute
publication in a journal, conference, or external preprint archive.
The versioned tag preserves the audited snapshot; **the v0.8.0 runtime
described below remains the separate default-branch line**.

> **Default branch: v0.8.0 (pre-1.0).**
> 
>
> This code is a working systems demonstration of durable task
> submission, process-level execution, scheduling, crash recovery, and
> operations. WAL 2.0 makes durability bounded and crash-tested
> (1,000,000 seeded lifetime tasks, restart every 10,000 tasks, about 1 ms
> final recovery in a historical no-fsync harness, not a production SLA),
> and uncertain non-idempotent outcomes return `TASK_UNKNOWN` instead of
> being silently retried. v0.7.0 completed Phase 6: High Availability
> (Raft-lite MVP) with leader election, WAL replication, fencing tokens,
> and follower redirects — HA is opt-in via `IDR_HA_ENABLED=1` so
> single-node behavior is unchanged. v0.8.0 adds Phase 7 evidence:
> sanitizer-executed tests, coverage and diff-coverage reporting,
> report-only static analysis, a multi-distro/multi-compiler CI matrix,
> nightly fuzz/soak/benchmark jobs, contributor templates, an ADR index,
> and a Docker Compose demo with the dashboard. v0.6.0 added Prometheus
> and JSON metrics, health/readiness probes, a validated configuration
> file with CLI overrides, graceful drain, the `idrctl` operator CLI,
> systemd/Docker packaging, runbooks, and release automation. TLS 1.3 is
> available when built with `IDR_TLS=1`. It is **not** production-ready:
> capacities are still demo-scale. See
> [Status and limitations](#status-and-limitations) and
> [`docs/ROADMAP.md`](docs/ROADMAP.md) for the path to 1.0.

IDR is a distributed task execution engine written in C for Linux. It
uses sockets, `fork / execvp`, `poll`, signals, and a length-prefixed TCP
protocol. A single coordinator durably records accepted tasks in a
write-ahead log (WAL) and dispatches them to worker agents that pull
work. HMAC-SHA256 authenticates clients and workers, and a small JSON
endpoint feeds an optional dashboard.

## Architecture

The system follows a Coordinator-Worker architecture. The Coordinator manages state, handles scheduling, and writes to a Write-Ahead Log (WAL) for crash recovery. Workers pull tasks, report heartbeats, and manage process lifecycles.

```mermaid
graph TD
    Client["Client"] -->|"SUBMIT / QUERY / METRICS"| Coordinator["Coordinator"]
    Coordinator -->|"WAL Append / fsync"| Disk[("Write-Ahead Log")]
    Worker["Worker"] -->|"REGISTER / HEARTBEAT"| Coordinator
    Coordinator -->|"TASK_ASSIGN"| Worker
    Worker -->|"TASK_ACCEPT / TASK_RESULT"| Coordinator
```
### Execution flow

1. **Submit:** A client sends a task request to the coordinator.
2. **Validate and queue:** The coordinator validates the message,
   applies authentication in secure mode, and records accepted
   tasks using its write-ahead log (WAL).
3. **Schedule:** The scheduler assigns available work to registered
   workers.
4. **Execute:** A worker launches the command and reports the
   result to the coordinator.
5. **Observe:** Clients can query task results and runtime status;
   the metrics endpoint supplies data to the dashboard.

## Core Features

*   **Bounded, crash-tested durability:** WAL 2.0 uses framed,
    CRC-protected segments, atomic snapshots, and a manifest. Recovery
    replays the snapshot plus the segment tail in about 1 ms after
    1,000,000 lifetime tasks, with a restart every 10,000 tasks in the historical no-fsync
    scale harness (not a durability or end-to-end performance measurement), and
    bounded peak RSS (42 MB across 100 in-process restarts; 3.7 MB for
    a single restart). Seven injected crash points, torn tails, mid-file
    corruption, corrupt manifests, unknown format versions, and missing
    segments are covered by tests. See [Durability](#durability) and
    [`docs/BENCHMARK.md`](docs/BENCHMARK.md).
*   **Authenticated networking:** TCP sockets with HMAC-SHA256
    authentication, role-specific secrets, timestamp checks, and replay
    protection. TLS 1.3 (including mutual TLS) is available when built
    with `make IDR_TLS=1`.
*   **Capacity-aware scheduling:** O(q) scan-and-swap scheduling that
    skips tasks a worker cannot fit, avoiding Head-of-Line (HOL)
    blocking. The scheduler checks advertised resource capacity and
    reserves worker slots at dispatch; this is not continuous host-load telemetry.
*   **Process isolation:** Tasks run in their own process group
    (`setpgid`). Timeouts and failures use `kill(-pid)` to terminate
    descendant processes. Optional seccomp filters, rlimits, and cgroup
    v2 placement harden execution. The namespace/`chroot` sandbox alone
    is not a security boundary.
*   **Operability:** Prometheus and JSON metrics, `/health` and
    `/ready` probes, JSON logs with correlation IDs, a validated
    configuration file with CLI overrides, graceful drain on
    `SIGTERM`/`SIGINT`, and the `idrctl` operator CLI. systemd units,
    Docker packaging, runbooks, and release automation are included.

## Documentation


| Document | What it covers |
|---|---|
| [`docs/DEPLOYMENT.md`](docs/DEPLOYMENT.md) | Build, secrets, systemd, Docker, ports, verification |
| [`docs/CONFIGURATION.md`](docs/CONFIGURATION.md) | Every setting, default, validation rule, and CLI flag |
| [`docs/IDRCTL.md`](docs/IDRCTL.md) | Operator CLI reference |
| [`docs/runbooks/`](docs/runbooks/) | Disk full, corruption, stuck workers, upgrades, backup/restore |
| [`docs/SECURITY.md`](docs/SECURITY.md) | Threat model summary, disclosure policy, hardening |
| [`docs/PROTOCOL.md`](docs/PROTOCOL.md) | Wire framing, field encoding, authentication, message catalog, state machine |
| [`docs/SEMANTICS.md`](docs/SEMANTICS.md) | Task lifecycle, acknowledgement contract, timeout and crash behavior, delivery guarantees |
| [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) | Components, task flow, durability, scheduling, failure table, limits |
| [`docs/THREAT_MODEL.md`](docs/THREAT_MODEL.md) | Assets, trust boundaries, adversaries, current gaps, mitigations |
| [`docs/SLO.md`](docs/SLO.md) | Proposed v1.0 SLIs, SLOs, error budget, measurement plan |
| [`docs/BENCHMARK.md`](docs/BENCHMARK.md) | Benchmark methodology, raw runs, and caveats |
| [`docs/BENCHMARK_AUTOMATION.md`](docs/BENCHMARK_AUTOMATION.md) | Nightly benchmark, soak, and fuzz jobs, artifacts, and local reproduction |
| [`docs/ROADMAP.md`](docs/ROADMAP.md) | Phases 0-7, exit criteria, and the two 10/10 finish lines |
| [`docs/RELEASES.md`](docs/RELEASES.md) | Versioning, compatibility, deprecation, release checklist |
| [`docs/adr/`](docs/adr/) | Architecture decision records, index, and template |
| [`CONTRIBUTING.md`](CONTRIBUTING.md) | Build, test, sanitizer, coverage, static analysis, and pull request guide |


The documents separate **current v0.8 behavior** from **v1.0 target
behavior**. If code and documentation disagree, that is a bug.


## Performance & Benchmarks

The Phase 3 harness compares concurrent persistent connections with
per-request connections. On the local 8-core WSL2 host (gcc 15.2.0),
3 independent runs of 20,000 requests with 8 clients sustained:

| Connection mode | Mean throughput | p50 | p95 |
| :--- | ---: | ---: | ---: |
| Persistent connections | 18,267 req/s | 0.268 ms | 0.494 ms |
| Per-request connection | 2,290 req/s | 0.384 ms | 0.598 ms |

On this host the persistent path sustained about 8× the throughput. Raw values and reproduction commands are in
[`docs/BENCHMARK_AUTOMATION.md`](docs/BENCHMARK_AUTOMATION.md); the
nightly workflow reruns this benchmark and uploads the raw log.

The table below is the earlier F-1 result, kept for history: 4 client
processes, 4 local workers, 1,000 `/bin/true` tasks, default worker
poll interval.


**Hardware:** WSL2, Ubuntu (Windows 11 host)  
**Workload:** 1,000 no-op tasks / 4 clients / 4 workers


| Metric | p50 (Median) | p95 (Tail) |
| :--- | :--- | :--- |
| **End-to-end latency** | 17 ms | 19 ms |
| **Queue wait time** | 15 ms | 17 ms |

That historical run used about 53,500 connections. Submission and
completion rates are **not** reported as throughput figures: the
wall-clock timer has one-second resolution and the batch finishes in
under two seconds, so the raw rates are quantized. See
[`docs/BENCHMARK.md`](docs/BENCHMARK.md) for the full runs, the
`sleep 1` workload, the poll-interval sweep, and the methodology
caveats.


## Live Observability Dashboard

The runtime includes a built-in, real-time observability dashboard.
1. Start the coordinator: `IDR_INSECURE=1 ./build/runtime_server`
2. Serve the dashboard: `cd dashboard && python3 -m http.server 8000`
3. Open `http://localhost:8000` in your browser.

The coordinator exposes a read-only JSON endpoint at `http://127.0.0.1:8080/api/metrics`. The dashboard polls this endpoint every second to display live queue depth, active workers, and task completion metrics. It prefers a relative `/api/metrics` proxy path and falls back to loopback when you serve the page with a plain static file server.

## Protocol

Framing: `[4-byte network-order uint32 payload length][payload]`.
This section is a summary. The canonical reference is in
`docs/PROTOCOL.md`. Payloads are ASCII text; a length-prefixed field may
contain any byte, including `|` and newlines. Variable-length string
fields are encoded as `<len>:<bytes>`, where `<len>` is the byte count.

*   **Submit a task:** `SUBMIT|<len>:<cmd>|<argc>|<len>:<arg1>|...|<idempotent>|<timeout_seconds>|<priority>`
*   **Task assignment:** `TASK_ASSIGN|<task_id>|<len>:<cmd>|<argc>|<len>:<arg1>|...|<timeout_seconds>|<epoch>|<priority>`
*   **Task acceptance:** `TASK_ACCEPT|<task_id>`
*   **Result:** `TASK_RESULT|<task_id>|<worker_id>|<exit_status>|<state>`
*   **Submit acknowledgement:** `SUBMIT_ACK|<task_id>|<backpressure_flag>` (0 = normal, 1 = queue at high-water mark)
*   **Query:** `QUERY|<task_id>`, answered with `QUERY_RESULT`, `QUERY_PENDING` (queued or in flight), `QUERY_EXPIRED`, or `QUERY_UNKNOWN`
*   **State codes:** `0=CREATED, 1=RUNNING, 2=COMPLETED, 3=FAILED, 4=TIMED_OUT, 5=UNKNOWN`

`<len>` is the byte count of the field that follows, for example `4:echo`.
The `idempotent`, `timeout_seconds`, `priority` (default 0, higher = scheduled first), and `epoch` trailer fields are optional and
default to `0`.

**Example:** `SUBMIT|4:echo|2|5:hello|5:world|0|0|10`

## Authentication

Every message on the wire is signed with HMAC-SHA256 by default. The signed form is:
`<original_message>|<timestamp>|<hex_hmac>`

*   **Secure mode (default):** Requires `IDR_WORKER_SECRET` and `IDR_CLIENT_SECRET` (min 32 bytes). Every incoming message is verified, and outgoing responses are signed. Timestamps are checked with a 60-second replay window.
*   **Insecure development mode:** Enabled by `IDR_INSECURE=1`. Authentication is disabled, and the coordinator requires a loopback bind address.

*Note: HMAC authenticates but does not encrypt. The default build uses plaintext; build with `make IDR_TLS=1` and configure TLS settings for encrypted transport. See [Security](#security).*


## Building and Running

### Requirements

- Linux (Ubuntu 22.04/24.04 or a compatible distribution)
- GCC, Make, Git and iproute2 (`ss`)
- Python 3 for the optional dashboard

Install the dependencies on Ubuntu:

```bash
sudo apt update
sudo apt install -y build-essential git iproute2 python3
```

### Clone and build

```bash
git clone https://github.com/pavankumargp6/intelligent-distributed-runtime.git
cd intelligent-distributed-runtime
make
```

Run the complete test suite:

```bash
make test
```

The build creates the coordinator, worker agent and client
executables under `build/`.

### Quick demo: local development mode

This demo disables message authentication for local development.
Use it only on the loopback interface; do not use insecure mode
for network-accessible deployments.

Open three terminals in the cloned repository.

**Terminal 1 — start the coordinator**

```bash
rm -f /tmp/idr-demo-wal.log
IDR_INSECURE=1 IDR_WAL_PATH=/tmp/idr-demo-wal.log ./build/runtime_server
```

**Terminal 2 — start a worker**

```bash
IDR_INSECURE=1 ./build/worker_agent 1
```

**Terminal 3 — submit and query a task**

```bash
# Submit a task with optional priority (default 0, higher = scheduled first)
out=$(IDR_INSECURE=1 ./build/client_submit --priority 10 echo hello world)
printf '%s\n' "$out"

# Parse task_id from SUBMIT_ACK|<task_id>|<backpressure_flag>
task_id=$(printf '%s\n' "$out" |
  sed -n 's/.*SUBMIT_ACK|\([0-9][0-9]*\).*/\1/p' |
  tail -n 1)

if [ -z "$task_id" ]; then
  echo "Could not obtain task ID"
  exit 1
fi

sleep 6
IDR_INSECURE=1 ./build/client_query "$task_id"
IDR_INSECURE=1 ./build/client_status
```

The query should report a completed task with exit code `0`.
The task ID is extracted from the submission response rather
than assumed to be `1`.

### Optional dashboard

In another terminal:

```bash
cd dashboard
python3 -m http.server 8000
```

Open http://localhost:8000 in your browser. The dashboard first
requests the relative path `/api/metrics` (for a reverse proxy such as
the Compose demo at http://localhost:8081) and falls back to
`http://127.0.0.1:8080/api/metrics` for this local static-server mode.

To run the full demo (coordinator, two workers, and dashboard):

```bash
export IDR_WORKER_SECRET=$(openssl rand -hex 32)
export IDR_CLIENT_SECRET=$(openssl rand -hex 32)
docker compose -f packaging/docker-compose.yml up --build
```

See [`docs/DEPLOYMENT.md`](docs/DEPLOYMENT.md) for the secure-mode
configuration and production notes.


### Development checks

```bash
make test                       # unit + end-to-end suite
make sanitizers                 # run the suite under ASAN/UBSan
make coverage                   # gcov report in build/coverage/
make fuzz                       # 60s per libFuzzer target (requires clang)
make analyzer                   # GCC -fanalyzer build
```

`make sanitizers` compiles the unit tests and the coordinator/worker
binaries with the sanitizer, then runs a submit/execute/query smoke
test and fails on any report. `make coverage` requires `gcovr`;
`scripts/coverage.sh --diff main` also requires `diff-cover` and
enforces changed-line coverage. The CI matrix runs the suite on Ubuntu
22.04 and 24.04 with gcc and clang; nightly jobs run longer fuzz, soak,
and benchmark passes. See [`CONTRIBUTING.md`](CONTRIBUTING.md) and
[`docs/BENCHMARK_AUTOMATION.md`](docs/BENCHMARK_AUTOMATION.md).


## Status and limitations

### Durability

*   **No lifetime task ceiling.** WAL 2.0 keeps framed segments behind
    atomic snapshots and removes segments fully covered by the latest
    snapshot. The log is bounded by the snapshot cadence and retention,
    not by lifetime task count. The 1M-task lifetime test restarts every
    10,000 tasks, leaves 3 segments, recovers in about 1 ms, and stays
    under 42 MB RSS across 100 in-process restarts (3.7 MB for a single
    restart). Raw numbers: [`docs/BENCHMARK.md`](docs/BENCHMARK.md).
*   **Missing segments fail closed.** Recovery checks that the segment
    sequence is contiguous and that the segment created by the snapshot
    rotation still exists. A required segment that is missing refuses
    startup instead of silently recovering incomplete state. A corrupt
    manifest falls back to the newest orphaned snapshot and replays the
    remaining segments.
*   **Explicit uncertainty.** A non-idempotent task whose outcome cannot
    be proven after a crash or worker loss returns `TASK_UNKNOWN`
    (state 5). It is never reported as `FAILED` and never silently
    retried. Idempotent tasks are requeued, bounded by
    `COORDINATOR_MAX_ATTEMPTS` (default 3).
*   **Bounded retention.** The in-memory index retains the last
    `IDR_RESULT_RETENTION` results (default 100,000) for at most
    `IDR_RESULT_RETENTION_SECONDS` (default 7 days). Aged-out ids return
    `QUERY_EXPIRED`. Queued tasks return `QUERY_PENDING` as of v0.3.0
    (v0.2 returned `QUERY_UNKNOWN`).
*   **Acknowledgement is not exactly-once.** `SUBMIT_ACK` means the
    `SUBMIT` record was fsynced and the task was queued. It does not
    mean the task will run exactly once. A client that loses the ACK
    and retries can create a second task.

Remaining durability work is in
[`docs/ROADMAP.md`](docs/ROADMAP.md): result-report retry with backoff,
worker epochs/fencing, and disk-full and backup/restore drills.

### Delivery semantics

*   The `idempotent` flag is honored consistently: dispatch timeouts and
    crash recovery both requeue idempotent tasks within the attempt
    bound, while non-idempotent tasks with an uncertain outcome become
    `TASK_UNKNOWN`.
*   `DISPATCH` and `ACCEPT` records are durable, so recovery
    distinguishes "assigned but never started" from "started, result
    lost." Both uncertain cases map to `TASK_UNKNOWN` for
    non-idempotent tasks.
*   The first terminal result wins; a result from a worker other than
    the assigned worker is rejected with `TASK_RESULT_REJECT`.

The policy is documented in
[`docs/SEMANTICS.md`](docs/SEMANTICS.md) and
[`docs/adr/0002-delivery-semantics.md`](docs/adr/0002-delivery-semantics.md).

### Scale

Queue depth, in-flight tasks, retained results, and worker/connection
pools have bounded, configurable capacities resolved at startup. Defaults
include 512 queued tasks, 64 in-flight tasks, 100,000 retained results,
16 worker-pool entries, 32 registered workers, and 64 connections; see
[`src/runtime_limits.h`](src/runtime_limits.h) and the configuration docs.
The scheduler filters by advertised capacity and reserves available slots;
it is not continuous host-load balancing.

### Security

*   The default build is plaintext. HMAC authenticates messages but does
    not encrypt them. Build with `make IDR_TLS=1` and set the
    `IDR_TLS_*` settings for TLS 1.3; mutual TLS is enabled with
    `IDR_TLS_REQUIRE_CLIENT_CERT=1`.
*   Shared `IDR_CLIENT_SECRET` / `IDR_WORKER_SECRET` remain supported.
    Per-worker and per-client credentials can be configured with
    `IDR_WORKER_CREDENTIALS_FILE` / `IDR_CLIENT_CREDENTIALS_FILE`, and
    worker epochs fence stale results.
*   The replay cache is sharded but still fails closed when a shard is
    full, so one identity can deny service to valid peers at high
    message rates.
*   Seccomp, rlimits, and cgroup v2 placement are available
    (`IDR_SECCOMP`, `IDR_RLIMITS`, `IDR_CGROUP_PATH`). The
    namespace/`chroot` sandbox is **not** a security boundary for
    hostile code. Environments that block the required system calls may
    skip the isolation test; a skipped test is not evidence of
    isolation.
*   The metrics listener is unauthenticated. Keep it on loopback or a
    private network, or front it with a reverse proxy.
*   `docs/SECURITY.md` describes the disclosure process and hardening
    guidance. See also
    [`docs/THREAT_MODEL.md`](docs/THREAT_MODEL.md).

### Availability and operations

*   **High Availability (Phase 6, opt-in):** A 3-node cluster can run in
    HA mode with `IDR_HA_ENABLED=1`. Term-based leader election,
    majority-quorum WAL replication, fencing tokens on `TASK_ASSIGN`,
    and follower redirects are designed to reduce stale-leader and duplicate
    dispatch risks. This is an experimental HA MVP, not a guarantee of
    exactly-once execution or production-grade consensus under all failures.
    Failover is heartbeat-driven (~500 ms default). Single-node mode
    (`IDR_HA_ENABLED=0`, default) is unchanged.
*   The coordinator listens on `IDR_BIND_ADDR`:`IDR_PORT`; clients and
    workers dial `IDR_COORDINATOR_HOST` (default `127.0.0.1`) and
    `IDR_COORDINATOR_PORT` (default `5001`). The metrics listener
    defaults to `127.0.0.1:8080` and is controlled by
    `IDR_METRICS_BIND` / `IDR_METRICS_PORT` (`0` disables it).
*   The metrics listener is non-blocking, bounded to eight
    connections, and expires idle connections after five seconds, so a
    local client cannot stall the coordinator event loop.
*   Configuration is validated once at startup with precedence
    `command line > environment > config file > default`; invalid
    values are fatal. See `docs/CONFIGURATION.md`.
*   `SIGTERM`/`SIGINT` triggers a graceful drain: the coordinator stops
    accepting, rejects new `SUBMIT`s with `SUBMIT_REJECT`, waits up to
    `IDR_DRAIN_TIMEOUT_SECONDS` (default 30) for queued and in-flight
    work, flushes the WAL, writes a final snapshot, and exits 0.
*   The worker agent installs a SIGCHLD handler that reaps exited task
    children and tracks the live child count in `g_child_count`.
    Concurrency is bounded by the coordinator's per-worker slot
    reservation and by `IDR_WORKER_MAX_TASKS`. A task with
    `timeout_seconds=0` can still run indefinitely -- the cap is a
    capacity bound, not a timeout.
*   If a worker fails to start or wait for a task after sending
    `TASK_ACCEPT`, it reports `TASK_FAILED` instead of exiting silently.
    If that result report itself fails, the task stays in flight until
    the worker stops heartbeating or the coordinator restarts.
*   **Scheduling:** Fair-share priority scheduler scans the queue and
    picks the highest-priority task that fits any available worker,
    avoiding head-of-line blocking. Priority defaults to 0; clients can
    set it with `--priority`.
*   **Backpressure:** Queue high-water mark at 80% capacity.
    `SUBMIT_ACK` returns a backpressure flag (`|0` = normal, `|1` =
    high-water) so clients can throttle.
*   **Worker identity:** Per-worker enrollment credentials via
    `IDR_WORKER_CREDENTIALS_FILE`. Worker epochs/fencing tokens in
    `TASK_ASSIGN` / `TASK_ACCEPT` / `TASK_RESULT` reject stale results
    from prior dispatch attempts.

### Benchmark caveats

The historical F-1 table is a short loopback batch, not a sustained-load
experiment. The Phase 3 comparison reports request throughput on one
reference host, not completed task throughput across a production cluster.
The earlier WAL lifetime test seeds records with `IDR_TEST_WAL_NO_SYNC`;
its approximately 1 ms final recovery is not a measurement of fsync
durability, network throughput, or a latency guarantee. See the [original
measurement report](https://github.com/pavankumargp6/intelligent-distributed-runtime/pull/13),
[`docs/BENCHMARK.md`](docs/BENCHMARK.md), and
[`docs/BENCHMARK_AUTOMATION.md`](docs/BENCHMARK_AUTOMATION.md) for scope,
raw results, and reproduction.

## Roadmap


Phases 0 through 7 are implemented. v0.2.0 shipped WAL 2.0, v0.2.1
hardened recovery, v0.2.2 completed the Phase 1 scale evidence, v0.3.0
completed Phase 2 (fair-share scheduling, backpressure, worker
identity/epochs), v0.4.0 completed Phase 3 (persistent connections,
scale, benchmarks), v0.5.0 completed Phase 4 (TLS, credentials,
sandbox, fuzzing), v0.6.0 completed Phase 5 (metrics, config, `idrctl`,
packaging, runbooks, release automation), and v0.7.0 completed Phase 6
(HA Raft-lite MVP). v0.8.0 adds the Phase 7 evidence and community
work. The external-contributor pull request and the long-running
chaos suite remain follow-ups; see
[`docs/ROADMAP.md`](docs/ROADMAP.md).

| Phase | Focus |
|---|---|

| 0 | Contract, architecture, threat model, release policy (done) |

| 1 | WAL 2.0: snapshots, segments, checksums, recovery policy (done, v0.2.0) |

| 2 | Live scheduling, worker lifecycle, per-worker identity and epochs (done, v0.3.0) |

| 3 | Persistent connections, scale, reproducible benchmarks (done, v0.4.0) |

| 4 | TLS, quotas, sandbox, parser fuzzing (done, v0.5.0) |

| 5 | Prometheus, config, CLI, packaging, runbooks (done, v0.6.0) |

| 6 | Raft high availability and chaos testing (done, v0.7.0; chaos follow-up) |

| 7 | Evidence, releases, community (done, v0.8.0; external PR follow-up) |


## License

This project is licensed under the MIT License. See the
[`LICENSE`](LICENSE) file for details.


