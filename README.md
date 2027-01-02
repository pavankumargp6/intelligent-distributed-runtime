# Intelligent Distributed Runtime (IDR)

[![Research CI](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/workflows/ci.yml/badge.svg?branch=research%2Fheterogeneous-runtime-v0.9)](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/workflows/ci.yml?query=branch%3Aresearch%2Fheterogeneous-runtime-v0.9)
[![Cloud-native CI](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/workflows/cloud-native.yml/badge.svg?branch=development%2Fcloud-native-ai-v1.0)](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/workflows/cloud-native.yml?query=branch%3Adevelopment%2Fcloud-native-ai-v1.0)
[![XERJ Corpus Hub contributor](https://hub.xerj.org/contributors/pavankumargp6/badge.svg)](https://hub.xerj.org/contributors/pavankumargp6)

**Durable heterogeneous CPU–GPU runtime in C and CUDA for Linux.**
IDR combines authenticated task submission, write-ahead-log (WAL)
recovery, worker leases, cost-aware scheduling, optional native CUDA
execution, and reproducible performance evaluation.

> **Research software pre-release: [v0.9.0-research.1](https://github.com/pavankumargp6/intelligent-distributed-runtime/releases/tag/v0.9.0-research.1).**
> Experimental source-only pre-release, tagged at commit
> `29d8285087a0e00121053b8371f4c4b07a1fede6`.
> Not a production scheduler or a stable v0.9.0 release.
> The original v0.8.0 code line on `main` remains separate.

[Download the research software pre-release](https://github.com/pavankumargp6/intelligent-distributed-runtime/releases/tag/v0.9.0-research.1)
· [Working manuscript draft (PDF)](https://github.com/pavankumargp6/intelligent-distributed-runtime/releases/download/v0.9.0-research.1/IDR_Research_Preprint.pdf)
· [Final quality audit](https://github.com/pavankumargp6/intelligent-distributed-runtime/releases/download/v0.9.0-research.1/RELEASE_AUDIT.md)
· [Tag validation](https://github.com/pavankumargp6/intelligent-distributed-runtime/releases/download/v0.9.0-research.1/TAG_VALIDATION.md)
· [Reproduce the evidence](research/RELEASE_NOTES.md#reproduce)
· [Research history](research/README.md)
· [Implementation and tests](research/RELEASE_NOTES.md#code-map)

### Release verification

- [Tag CI](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/52339863651): all 12 jobs successful, including the four
  compiler/OS regression configurations, sanitizer checks, archived research
  replay, bounded fuzz smoke, and changed-line coverage gate.
- Supplemental full CPU regression under combined ASan/UBSan passed
  from the extracted release source archive; leak detection was disabled.
- All seven checksummed release assets were verified after download.
  The [SHA-256 manifest](https://github.com/pavankumargp6/intelligent-distributed-runtime/releases/download/v0.9.0-research.1/SHA256SUMS) is included.
- The final audit retains report-only analyzer findings and explains
  the limitations; no fresh GPU run was performed for the release commit.

The tagged software pre-release is the reproducible snapshot. The research
manuscript is a working draft, not a formal publication. The draft PDF is
included with the software pre-release; no journal, conference, or external
preprint publication is claimed.

**AI assistance:** Git history records Codex as the author and pavankumargp6 as the committer of `29d8285` ("Retain worker coverage counters and exercise CPU integration paths"). This statement is limited to the assistance evidenced by that commit; it does not establish the scope of AI assistance elsewhere.

## Cloud-native development — Phases 7A–7H

This experimental **v1.0 development branch** adds Kubernetes
packaging on top of the existing researched runtime. The v0.9 research
tag and archived results remain unchanged. The default branch retains its
v0.8.0 runtime; its README links to this development track.

- Helm chart with one durable coordinator, a retained WAL PVC, and
  ordinal-identified native CPU workers.
- Restricted non-root containers, existing Secret references, internal
  IPv4 Service discovery and coordinator HTTP probes.
- Exact keyword classification fix for authenticated argument-free
  admin commands; existing HMAC and dispatch checks are retained.
- DNS-based Service discovery with kubelet Service links disabled;
  explicit numeric coordinator endpoints avoid the environment-variable
  collision observed in the [initial kind CI run](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/52937038350).
  That run passed native CPU regressions but failed coordinator startup.
- Disposable kind test for authenticated workload completion, digest
  verification, command rejection, worker replacement and completed-state
  recovery after a coordinator Pod replacement.
- [Kubernetes deployment and test guide](docs/KUBERNETES.md) ·
  [cloud-native CI](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/workflows/cloud-native.yml).

The CPU-only suite makes no new GPU, AI inference, scaling, or performance
claims. The corrected [Phase 7A CI run](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/52940746917)
passed both the native regression and live kind deployment/recovery jobs.
The existing research evidence remains scoped to its archived source trees.

### Phase 7B: declarative Kubernetes operator (Go)

- Namespaced `IDRCluster` v1alpha1 CRD, 1–32 native CPU workers, and
  one durable coordinator. Client-go informer, rate-limited reconciliation,
  periodic self-healing, and generation-aware Kubernetes readiness status.
- Reuses the Phase 7A Helm-generated deployment; refuses foreign children
  and stale claims. Retains the coordinator's WAL claim; worker Pod rollout
  follows coordinator Service recreation.
- Restricted namespace RBAC, non-root operator image, Go unit and race
  tests, real Kubernetes API-server/etcd integration, and a separate
  end-to-end kind operator workload/lifecycle gate.
- [Operator architecture, demo and reproduction](docs/OPERATOR.md). Local native and real-API validation results are
  recorded in [the Phase 7B validation ledger](docs/PHASE7B_VALIDATION.md).

`KubernetesReady` is not runtime worker-registration or task verification.
The [first Phase 7B CI run](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/52947086975)
passed the full operator kind lifecycle, Go/API-server and native jobs.
The separate Helm kind job failed when one worker did not become active
after coordinator replacement. Development version `1.0.0-dev.7b.1`
bounds stalled persistent worker control-plane connect/send/receive calls
in both dispatch modes (4 seconds per stalled syscall); focused fault
fixtures reproduce the original non-progress and exercise recovery.
The [corrected Phase 7B CI run](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/52959083677) passed all four jobs. Scaling and image changes
remain quiescent development operations.

### Phase 7C: NVIDIA GPU-aware Kubernetes worker pool

- Separate optional GPU StatefulSet and headless Service; CPU worker IDs
  1–32, GPU worker IDs 33–64. Default GPU replicas: zero.
- One `nvidia.com/gpu` request and limit per GPU Pod, native CUDA 13.0
  worker image, and fail-closed device probing before IDR registration.
- Helm and the Go operator support 0–32 GPU replicas independently of
  the CPU pool; CR status exposes desired and ready GPU worker counts.
- Explicit CPU/CUDA executable allowlist and bounded 64 MiB per-worker
  CUDA admission budget. No new scheduling or WAL algorithms.
- Tests cover schema rejection, reconciliation, resource configuration,
  scale-to-zero, missing-device rejection and native verified workloads.
  CPU-only kind CI checks that a GPU Pod stays unscheduled when the
  cluster lacks an NVIDIA device; physical Kubernetes allocation needs a
  GPU-enabled cluster.

Local CPU and Kubernetes API checks passed. On a physical Tesla T4
(CUDA 13.0), the corrected Phase 7C loopback fixture passed all three
native workload digest comparisons, and ten other native GPU gates
passed on the original candidate. The legacy strict polling overlap
gate failed three times; diagnostic replays observed overlap in 11/12
and 10/12 bursts due to worker polling phases. A separate event-driven
development gate ran the same matrix with the unchanged strict verifier
and passed 12/12 overlapping bursts, 144 tasks and 4,704 records.
This is one observed pass, not a guarantee of future overlap or a
retroactive pass of the polling gate. A fully green GPU audit and live
device-plugin cluster validation are not claimed. The [published Phase 7C
cloud-native CI run](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/53132337935) passed all five jobs.

[GPU deployment guide](docs/GPU_KUBERNETES.md) ·
[Phase 7C validation ledger](docs/PHASE7C_VALIDATION.md). This is a GPU
execution foundation for AI infrastructure, not a model-serving system,
GPU autoscaler, isolation guarantee, or performance claim.

### Phase 7D: native AI inference foundation

- Separate persistent FP32 MLP engine (32 → 64 → 8), deterministic
  fixture weights, CPU and native CUDA backends, explicit load/unload.
- Bounded CUDA arena admission (23,840 bytes), resident model weights,
  dynamic request batching, loopback-only HTTP, and overload/error handling.
- Independent numerical reference, invalid input, model lifecycle,
  exact memory-budget, batching and fault tests; CPU and CUDA image targets.
- [Inference architecture and reproduction](docs/INFERENCE.md) ·
  [Phase 7D validation ledger](docs/PHASE7D_VALIDATION.md).

The focused inference suite passed six tests locally with the CPU backend
and six tests each on a Colab CPU and a physical NVIDIA Tesla T4
(CUDA 13.0). Both backends matched an independent numerical reference
over 129 rows and verified bounded batching and HTTP results.
The physical CUDA test refused an undersized arena and accepted exact
fit. These are bounded feasibility tests; CPU median RPC latency was
lower at all measured batch sizes in the single exploratory Colab run.
The clean local regression, research replay, operator API-server and
sanitizer checks also passed. A fresh physical audit passed 12 of 13
inherited CUDA gates, including the unchanged strict event-driven
adaptive replay (12/12 overlapping bursts, 144 tasks, 4,704 records).
The historical polling-overlap gate still failed; it is retained in
the validation ledger. The [published Phase 7D CI run](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/53139896811)
passed all five jobs on commit `0defd00`, including both new CPU/CUDA
inference image compilation checks, native CPU regressions, Helm/kind
recovery, operator lifecycle, and Go race/API-server checks. CI did not
execute CUDA on physical hardware; live GPU Kubernetes allocation has
not been exercised.

This is a small generated-weight model serving prototype, not a trained
model, a production inference server, or a durable scheduler integration.
It does not change existing research algorithms or evidence.

### Phase 7E: versioned model checkpoint integrity

- SHA-256-pinned portable FP32 checkpoints (fixed 32 → 64 → 8 MLP),
  bounded JSON conversion, strict byte-format and weight validation before
  engine initialization, with no implicit fallback to fixture weights.
- Existing native CPU/CUDA execution and bounded batcher; HTTP health and
  inference responses report the verified model digest in checkpoint mode.
- [Checkpoint format and reproduction](docs/MODEL_CHECKPOINT.md) ·
  [Phase 7E validation ledger](docs/PHASE7E_VALIDATION.md).

Both six-test Phase 7D and six-test Phase 7E suites passed on Colab CPU
and physical NVIDIA Tesla T4 (CUDA 13.0); each checkpoint backend verified
86 independent-reference rows and 32 loopback HTTP responses. Local
CPU regressions, frozen research replay, sanitizer inference and native
checks (leak detection disabled), real Kubernetes API tests, and chart
validation passed.
The unchanged inherited physical audit passed 13/13 native gates.
Both strict adaptive polling and event-driven replays passed in this
run; prior polling failures remain documented and repeatability is not
established.
The [published Phase 7E cloud-native CI run](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/53183705914)
passed all five jobs, including image builds and kind lifecycle tests.
Live GPU Kubernetes allocation has not been tested. The prototype is not a trained-model or
production serving benchmark and does not alter the frozen v0.9 study.

### Phase 7F: Kubernetes-native checkpoint-pinned inference

- Separate inference Helm chart: internal ClusterIP, restricted non-root
  Pods, immutable versioned checkpoint ConfigMaps, explicit SHA-256
  verification, health/readiness/liveness probes, CPU and CUDA resources.
- CPU rolling updates retain prior ready replicas on invalid checkpoint
  startup when resources permit; CUDA uses Recreate and accepts downtime
  rather than requiring an extra GPU. Clients verify the returned digest.
- Fail-closed nonloopback binding, idle native engine death detection,
  and SIGTERM admission shutdown with queued-request rejection.
- [Deployment and rollback guide](docs/INFERENCE_KUBERNETES.md) ·
  [Phase 7F validation ledger](docs/PHASE7F_VALIDATION.md).

The focused inference suites passed 17/17 locally (also 17/17 under
combined ASan/UBSan, leak detection disabled), 17/17 on Colab CPU and
17/17 on physical Tesla T4 (CUDA 13.0). All six Helm tests passed;
a real Kubernetes 1.32 API server accepted both chart variants and
restricted Pod specifications, and rejected mutation of an immutable
checkpoint. Full inherited CPU regressions and frozen research replay
passed. The [Phase 7F cloud-native CI run](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/53249719460)
passed all six jobs on commit [`008ab7e`](https://github.com/pavankumargp6/intelligent-distributed-runtime/commit/008ab7e8f368cf0906094b56925b5163faed31be),
including actual CPU kind inference deployment, checkpoint rollout/rollback,
engine and Pod recovery, the GPU-unschedulable negative control, and
CPU/CUDA image compilation.
No fresh all-scheduler CUDA audit, physical GPU Kubernetes execution,
production model quality, or performance improvement is claimed.
The service is unauthenticated and internal-only; network policy
depends on CNI enforcement. The frozen v0.9 release remains unchanged.

### Phase 7G: Deadline-aware dynamic inference batching

- Admission-relative deadlines and a bounded FIFO collection window;
  HTTP 429 on queue saturation and 504 on expiry. Active native work
  is not preempted; pending expiry, cancellation and shutdown are accounted.
- Configurable batch/queue/deadline limits in the inference Helm chart,
  per-batch distribution and service timing counters on `/health`.
- [Batching guide](docs/INFERENCE_BATCHING.md) ·
  [Phase 7G validation ledger](docs/PHASE7G_VALIDATION.md).

Full inherited CPU regression, 25/25 focused inference tests locally and
under combined ASan/UBSan, seven Helm checks, real Kubernetes API
admission and operator integration passed. All 14 focused Colab gates
passed, including 25/25 CPU and 25/25 physical Tesla T4 inference tests.
Across local CPU, Colab CPU and Colab T4, 72 paired benchmark cells
verified 9,216 rows. On the T4 burst fixture, median cell P95 was
3.976 ms (singleton) versus 1.756 ms (dynamic); the paced fixture
regressed from 0.380 to 2.473 ms. This is a fixed-load, non-HTTP,
small-model comparison, not peak throughput or universal speedup.
The [Phase 7G GitHub Actions run](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/53283362098) passed all six jobs on `1e4aad0`, including CPU Docker/kind lifecycle, operator integration and CUDA image compilation. GPU execution inside Kubernetes remains unverified.

### Phase 7H: Inference observability and CPU autoscaling

- Read-only Prometheus text metrics for admitted, dispatched and terminal
  requests, queue/in-flight gauges, exact batch sizes and fixed-bucket
  latency histograms. Scrapes do not enqueue work or expose features or model digests.
- Per-Pod scrape hints, a Prometheus discovery example, a Grafana
  dashboard configuration and optional CPU-only HPA with bounded replica
  range and scale-down stabilization. CPU resource or per-Pod pending
  queue metrics require an installed metrics-server or custom metrics adapter.
- [Observability guide](docs/INFERENCE_OBSERVABILITY.md) ·
  [Phase 7H validation ledger](docs/PHASE7H_VALIDATION.md).

All 14 focused Google Colab gates passed: 30/30 inference tests each
for CPU and physical Tesla T4 (CUDA 13.0), including five new metrics
checks and 64 independently checked HTTP rows per backend. The metrics
and HPA contract tests include deterministic queue/failure controls,
real Helm rendering and Kubernetes API admission. All 22 local command
gates passed, including full regression, bounded sanitizer suites, and
operator integration. A separate native T4 audit passed all 16 gates
(13 native test targets plus hardware/toolchain/build), including both
strict adaptive concurrency replays with their unchanged acceptance rules.
Fresh Phase 7H GitHub Actions and actual Docker/kind lifecycle remain pending. No
live metric-driven scaling, Grafana deployment, physical Kubernetes GPU
allocation or performance improvement is claimed. The frozen v0.9
research software pre-release and unpublished manuscript remain unchanged.

## What IDR demonstrates

- **Cloud-native AI infrastructure:** Helm deployment, durable coordinator
  recovery, Go Kubernetes operator, optional NVIDIA GPU workers, and a
  separate bounded CPU/CUDA inference service with digest-pinned checkpoints,
  deadline-aware dynamic batching, bounded inference telemetry and optional CPU-only autoscaling.
- **Linux systems:** sockets, framed TCP, `poll`, `fork/execvp`, durable
  acknowledgments, WAL 2.0, crash recovery, and explicit uncertain outcomes.
- **Heterogeneous dispatch:** native CPU/CUDA workloads, capability and
  memory admission, cost-aware placement, completion-driven profiles,
  authenticated event dispatch and bounded persistent/two-stream services.
- **Evaluation:** a physical NVIDIA Tesla T4 (CUDA 13.0) paired placement
  experiment, independent trace replay, numerical verification, historical
  failure retention, and a separate exploratory design sensitivity analysis.

## Research evidence at a glance

| Evidence | Verified result |
|---|---:|
| Full held-out T4 study | 280/280 cells completed |
| Verified evaluation tasks | 16,800 (11,828 CPU, 4,972 CUDA) |
| Repeat digest checks | 201,600 |
| Candidate-ranking scans replayed | 1,681,469 |
| Scoped median scan duration across cells | 3.020–4.916 µs |
| Phase 6C controlled native cells | 24/24 |
| Phase 6C recorded audits | 40/40 Colab; 20/20 local CPU (one hosted skip) |

The pre-specified static-EFT-minus-first-fit mean latency contrasts are
**inconclusive**: burst +149.2 ms (nominal 95% paired bootstrap interval
−78.1 to +373.6 ms), paced +156.0 ms (−111.3 to +437.5 ms). Twenty
matched traces per regime do not establish superiority or equivalence.
The exploratory 80%-power paired t-test sensitivity estimates minimum
detectable effects of 351 and 428 ms. The study uses one-shot execution
on one host; it does not benchmark the persistent/two-stream path.
One passing natural-overlap rerun per configuration does not establish
repeatability or simultaneous kernel execution.

- [Phase 5C full results, raw archive and protocol](research/results/phase5c/README.md)
- [Phase 6C native/CPU audits and limitations](research/results/phase6c/README.md)
- [All audit gate definitions and earlier failures](research/paper/audit-gate-ledger.md)
- [Design sensitivity and secondary dispersion](research/paper/phase5c-sensitivity.md)

## Quick verification on Linux (CPU only)

In a fresh checkout of this research branch with GCC, GNU Make, and
Python 3.11+ (no CUDA toolkit or GPU needed):

```sh
make -j2 all workloads
./build/runtime_server --version
./build/idr-devices
make test-phase5c test-phase6c-auto-cpu
bash scripts/verify_research.sh
```

For full local regressions, run `make test` sequentially in a fresh build
tree. The evidence verifier checks archived data and regenerates reference
digests; it does not acquire new GPU measurements. For complete raw
reanalysis, optional native CUDA tests, release packaging, and limitations,
see the [research release guide](research/RELEASE_NOTES.md).

The historical core remains pre-1.0: the opt-in HA Raft-lite MVP is not
a production consensus guarantee; TLS is optional; existing historical
scale benchmarks are not SLAs. The core architecture, deployment and
operations documentation below applies to the underlying v0.8.0 design
unless explicitly identified as research-specific.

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
enforces the 70% changed-line coverage gate. On the research branch,
the coverage run also includes the standalone CPU integrations and
controlled automatic-placement cases. Coverage-only checkpoints retain
worker counters before signal-based fixture cleanup or child `_exit()`;
ordinary builds contain no gcov hooks. This is CPU-hosted line coverage,
not coverage of native CUDA kernels. The CI matrix runs the suite on Ubuntu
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


