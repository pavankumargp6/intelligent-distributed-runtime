# IDR heterogeneous-runtime research preview

[Research release notes](RELEASE_NOTES.md) · [Working preprint PDF](paper/IDR_Research_Preprint.pdf)

**Working title:** Cost-Aware Placement in a Durable CPU–GPU Runtime: A Paired Single-Host Evaluation

**Research question:** For a stream of independent, dual-implementation tasks, can an online policy that estimates queue delay, compute time, and transfer time reduce end-to-end completion time relative to simpler placement policies without weakening the existing durable task semantics?

This is a working research report on a validated experimental runtime path and a completed single-host placement study, not a published paper or a validated production GPU scheduler. The held-out T4 experiment does not establish superiority of static EFT. HEFT, StarPU, Ray, and Gavel establish that heterogeneous and cost-aware scheduling are existing research areas; novelty requires a more comprehensive literature review and external comparisons. See [related work](related-work.md) and [evaluation protocol](evaluation.md).

## Current status — Phase 6C automatic placement and native audit

The [Phase 6C audit](results/phase6c/README.md) passes all 40
Colab gate executions (35 main + 5 standalone CPU integrations)
and all 20 local CPU gate executions. The native and independent
local replay summaries are byte-for-byte identical. It adds a controlled
automatic-placement grid across four policies, polling/event
dispatch and three fixed seeds. All 24 native cells pass on the
Tesla T4, plus the three inherited forced-placement controls.
The unmodified historical polling strict gate and the separate
budgeted event-driven replay both pass with positive lease overlap
in 12/12 bursts and complete numerical/model evidence.
The two earlier strict failures are retained, and a passing rerun
does not establish repeatability. Native regression
passes with one environment-denied sandbox skip; the local run
has no reported skips. All nine inherited native targets, three CUDA
memchecks and ASan/UBSan pass. The production scheduler and frozen
280-cell physical placement artifact are unchanged.

For the manuscript consolidation, see the [cross-phase audit gate
ledger](paper/audit-gate-ledger.md) and the
[review response](paper/review-phase6c-response.md). The primary
held-out contrast remains inconclusive; audit gate counts describe
different command sets rather than comparable pass rates.

### Phase 6B test isolation and controlled native progress

The [Phase 6B audit](results/phase6b/README.md) isolates metrics tests
from inherited settings and WAL residue. On the physical T4, the
initial audit passed 21/24 gates; the full regression suite passed
with one environment-denied sandbox operation skipped, and CUDA
memchecks passed 3/3. A corrected test-only query sequence passed all
three controlled native CPU–CUDA lease-progress cases. The corrected
local CPU audit passes 8/8 gates (no reported skips). The historical
strict occupancy gate and its diagnostic still fail; 11/12 bursts
overlap although all 144 tasks and 4,704 workload records replay.
The failed burst is adaptive-EFT/6101 (6A: confidence-EFT/6101).
No scheduling code was changed or acceptance threshold weakened.
The archived Phase 5C study is frozen; the new controlled cases
establish event-path progress, not simultaneous kernel execution.
See [independent replay](results/phase6b/verified-colab-summary.json).

### Phase 6A reproducibility audit

The [audit protocol and evidence](results/phase6a/README.md) check the published
Phase 5C source and archived measurements without retuning the scheduler.
The original paired results remain frozen. A fresh CPU-only audit passed
15/15 gates with zero build warnings, and ASan/UBSan smoke and unit runs
passed. An interrupted first native audit had an HTTP-port conflict and
a strict worker-occupancy gate failure; the audit records these outcomes
without asserting production readiness. The recovered replacement T4
audit passed 31/33 gates (one EPERM regression skip). The two nonzero
exits correspond to the strict adaptive occupancy test and its explicit
diagnostic. All 144 diagnostic tasks and 4,704 workload records replayed,
but only 11/12 bursts showed simultaneous worker occupancy. Three CUDA
memchecks and a fresh 14-cell pilot passed. The audit remains failed;
see the [independently verified evidence](results/phase6a/verified-colab-summary.json).

### Phase 5C complete physical study and paired analysis

- Fresh native T4 run: all 280 cells passed (20 held-out seeds, two
  arrival regimes, seven policies), with 16,800 tasks, 201,600 repeat
  checks, and 1,681,469 candidate-ranking scans replayed.
- Native build and focused CUDA/placement/memory tests passed; raw archive
  verification and complete paired analysis ran in Colab. The raw archive was recovered with matching SHA-256 and
  independently replayed locally; the compact bundle reproduces all
  240 paired contrasts and the primary bootstrap intervals.
- Static EFT minus first-fit: burst +149.2 ms (nominal 95% interval
  −78.1 to +373.6 ms); paced +156.0 ms (−111.3 to +437.5 ms).
  Both include zero; the pre-specified contrast is inconclusive, not
  evidence of equivalence or superiority. The results are conditional on
  this host and configuration.
- Exploratory paired t-test design sensitivity (80% power, nominal
  two-sided alpha=.05): minimum detectable effects of 351 ms (burst)
  and 428 ms (paced) with 20 pairs. An illustrative 150 ms effect would
  require about 101 and 149 independent pairs at the observed SDs.
  This is a planning approximation, not power for the original
  bootstrap or a guarantee of significance. See [sensitivity calculation
  and secondary dispersion](paper/phase5c-sensitivity.md).
- [Full Phase 5C results and provenance](results/phase5c/README.md);
  [analysis contract](workloads/phase5c-analysis.md).
- [Phase 5B historical prefix](results/phase5b/README.md) is a separate
  experiment; its one-seed results are not pooled with the full matrix.
- Next research questions: explain performance variation, reproduce on
  independent hardware/hosts, quantify tracing and process startup
  effects, and compare matched external scheduling baselines.

Historical milestones below describe the implementation at each stage;
they do not imply that earlier limitations still apply today.

## Milestone 0: correctness and experimental API

Baseline: `5b0345a210f619731455bfa80de52f2d4cf810fe` (IDR v0.8.0).

- Fix nonblocking receive handling (signed return values), buffered frame preservation, and inactive-slot accounting; test pipeline framing.
- Preserve FIFO among equally prioritized work when a later higher-priority task is removed; test both scheduler paths with a wrapped queue and minimum integer priority.
- `src/device_inventory.*`: report the host's online logical CPU count and reported physical RAM, not current allocatable resources. A separate explicitly synthetic fixture describes a mock CPU and GPU. No CUDA/Level Zero device detection yet.
- `src/device_cost.*`: pure earliest-estimated-finish selector with queue, execution, and transfer estimates supplied by the caller. It is **not connected to the production scheduler**, and the mock GPU never executes a kernel. Eligibility is a caller precondition; resource reservation is not implemented in this module.
- `paper/main.tex`: working manuscript with hypothesis, prior work, design, methodology, and empty results; no fabricated numbers.

```sh
make -j2 all
make test-connection-pool test-scheduler-order test-device
./build/idr-devices
./build/idr-devices --mock
```

The inventory CLI reports JSON. Online CPUs and physical memory can be outside a process's cpuset/cgroup allocation; never use these reported totals for admission without further checks. `--mock` is a synthetic test fixture independent of local hardware.

```sh
cd research/paper
latexmk -pdf -outdir=build main.tex
```

## Milestone 1: reproducible simulation

- Phase 1A: original synthetic pilot (900 runs, 9 million placements).
- Phase 1B: four lane configurations, three trace lengths, five workloads,
  six placement policies and 30 matched seeds (10,800 runs; 399.6 million
  synthetic placements). See the [experimental protocol](simulator/phase1b-protocol.md)
  and [complete aggregate results](results/phase1b/README.md). The actual
  adaptive-versus-static comparison includes both improvements and regressions;
  this is exploratory simulation, not a GPU performance claim.
- Run `make test-simulator` for fast correctness tests, or
  `python3 research/simulator/sweep.py` for the full experiment.

## Milestone 2: confidence-aware placement study (simulation)

- Completion-only C feedback module with regularization and residual margin; both components are evaluated separately and together. The production scheduler remains unchanged.
- Phase 2: 9,000 runs / 90 million placements across stationary, sudden GPU slowdown and alternating compute drift. The combined policy lowers mean paired P95 relative to adaptive EFT in 36 of 60 cells and raises it in 24. Both negative and positive outcomes are reported in [Phase 2 results](results/phase2/README.md).
- See the [fixed exploratory protocol](simulator/phase2-protocol.md). Run `make test-confidence` for correctness or `python3 research/simulator/confidence.py` to reproduce the full sweep.
- Next: named physical CPU/GPU workloads and calibrated estimates; no synthetic result is a CUDA benchmark.

## Milestone 3A: named native workload execution

- Three deterministic integer workloads (vector addition, reduction, square
  matrix multiplication) with native C CPU and optional CUDA implementations.
  Full exact numerical checks and stable result digests.
- [Native CPU pilot](results/phase3a/README.md): 270 verified measured
  repetitions (27 independent process launches, 9 scenario cells) on the
  available Linux host. Three named workload commands also completed through
  the authenticated IDR coordinator/worker process path with matching results.
- [Build and benchmark instructions](workloads/README.md).
  `make test-workloads` requires no accelerator; `make test-workloads-cuda`
  requires the CUDA toolkit and actual NVIDIA hardware. The later Phase 3B
  experiment validates the published implementation on a Tesla T4.
- Next: validate CUDA on a physical device, measure transfer and kernel timing,
  then negotiate worker capabilities and resource reservations.

## Milestone 3B: physical NVIDIA GPU pilot

- [Raw and aggregate results](results/phase3b/README.md): 270 CPU and 270
  CUDA measurements on a single Colab host (Tesla T4, CUDA 13.0).
- All 270 matched CPU/CUDA output digests agreed; three Compute Sanitizer
  memcheck cases found zero errors.
- Median paired total-time speedup of 16.90x for 256x256 matrix multiply;
  CPU faster for every tested vector-add and reduction size. Exploratory,
  single-host serial CPU baseline, not distributed throughput.

## Milestone 4A: explicit CUDA worker capability

- Versioned opt-in dedicated CUDA workers probe a real device before
  registering; ordinary CPU workers never claim the reserved CUDA workload
  family. Matching uses explicit workload paths and one dedicated slot.
- [Physical integration evidence](results/phase4a/README.md): authenticated
  loopback on Tesla T4 completed one CPU and two CUDA jobs on compatible
  workers; both CUDA result digests matched the CPU reference.
- [Routing contract and reproduction](workloads/routing.md). CPU-only
  negative tests reject an unavailable CUDA backend. This is not yet
  an automatic placement policy or a GPU-isolated multi-host benchmark.
- Next: per-workload/device calibration, measured end-to-end latency,
  estimated versus observed costs, and CUDA-specific fault/retry tests.

## Milestone 4B: calibrated automatic placement

- An opt-in virtual named workload uses a paired, machine-specific cold-process
  profile to select the least estimated cost among live, idle, compatible
  dedicated CPU and CUDA workers. The WAL persists the original auto intent.
- [Contract, reproduction and fixed physical pilot protocol](workloads/auto-placement.md).
  This is a static calibrated policy, not the simulator's adaptive method.
- Unit and authenticated CPU-only tests cover strict profile/capability
  validation, transfer-sensitive choice, busy and stale fallback, exact
  executable paths, and rejection of uncalibrated requests.

- [Physical T4 evidence](results/phase4b/README.md): 18 paired calibration launches, 27 verified held-out jobs and 306 checked repeat records. Automatic selection chose CPU for both small cells and CUDA for repeated matrix multiplication. Client query polling is coarse, so these are descriptive results rather than scheduler speedup claims.

## Milestone 4C: queue-aware online placement

- Four explicit policies preserve the Phase 4B default while evaluating
  static and completion-driven earliest-finish ranking and a heuristic
  confidence margin. A frozen, positive remaining-service forecast can
  defer work for a busy worker without reserving extra slots.
- [Policy contract and fixed physical burst protocol](workloads/adaptive-placement.md).
  Per-key/backend models are volatile, bounded, and updated only from
  matched successful first-attempt auto completions. No wire/WAL format changes.
- Focused tests verify deterministic EWMA, residual arithmetic, busy
  deferral, overrun fallback, and exclusion of failed/retried results.
- [Physical Phase 4C evidence](results/phase4c/README.md): revised pilot
  passed 12 matched bursts, 144 authenticated jobs, 4,704 output repeat
  checks, 72 model updates, and positive occupied-slot overlap in every
  burst. Initial failed concurrency check is retained. The three paired
  bursts per policy and paced dispatch do not resolve a reliable
  performance ranking; no equivalence or speedup is established.

## Roadmap / exit criteria

1. **M0 — foundation:** focused tests pass; maintain compatibility with existing CPU runtime; document assumptions.
2. **M1 — simulation (Phase 1A/1B implemented):** deterministic event simulator using the same C policy or validated equivalent; compare fixed policies and verify metrics against hand-computable traces.
3. **M2 — executable workloads (paired native CPU/CUDA pilot implemented):** named, versioned CPU and accelerator implementations of vector addition, reduction, and matrix multiplication; compare numerical output with reference, record timing components; add resource-safe device registration and capability negotiation. Intel Arc via an optional backend only if supported; CUDA via optional native backend on actual NVIDIA hardware. Never silently substitute a CPU implementation for GPU evidence.
4. **M3 — online prediction:** per-workload, input-size bucket and device estimates; calibration/warmup, feedback updates and cold-start policy. Integrate into IDR's worker-pull model with explicit reservations, compatibility, protocol versions, WAL/retry invariants and observability. Run ablations and recovery tests.
5. **M4 — evaluation:** preregister configuration, gather raw traces and reproducible figures; compare baselines with identical inputs and hardware; record negative results; validate CUDA on a real NVIDIA GPU before claiming NVIDIA support.
6. **M5 — manuscript:** complete literature review, review methods with a faculty mentor, write only evidence-supported results, release reproducible artifact, choose target venue after evaluation.

Not part of M0: a release tag, CUDA integration, novel scheduling claims, benchmark performance claims, HA correctness proof, or production readiness.

## Milestone 4D: GPU payload memory admission

- An optional `CUDA_MEM_V1` capability negotiates a guarded per-worker
  device-payload budget. Oversized jobs cannot reserve the CUDA slot;
  automatic jobs may fall back to CPU, while explicit CUDA intent remains
  pending until a compatible device becomes available.
- The native executable independently checks current free device memory
  before allocation. Existing CPU and legacy CUDA registrations remain
  supported. No global GPU memory isolation or dynamic budget refresh is
  implied.
- [Contract and fixed physical pilot](workloads/gpu-memory.md).
- [Physical evidence](results/phase4d/README.md): 18 native tasks, 36 checked repeat records, 15 balanced GPU reservations, three CPU fallbacks, three deferred-to-fit transitions, and six direct boundary checks on Tesla T4.

## Milestone 4E: bounded CUDA microbatch pipeline

- Experimental process-local execution compares per-job allocation, serial
  buffer reuse, pinned single-stream and pinned dual-stream execution on
  the same kernel implementations.
- Separate per-slot pinned staging and device buffers, stream-fenced reuse
  and aggregate Phase 4D payload admission preserve fixed-shape safety.
- [Contract, fixed comparison and independent replay](workloads/pipeline.md).
  This is isolated microbatch execution, not a change to the coordinator's
  single-slot worker or a distributed performance claim.
- [Physical evidence](results/phase4e/README.md): 80 benchmark batches, 679 verified output records including smoke/boundary cases; dual-stream steady batch ratios 1.43--2.37, inclusive 0.76--1.01. Only the matrix multiply event traces showed cross-stream transfer/kernel overlap.

## Milestone 4F: persistent CUDA worker

- An opt-in, budgeted one-slot CUDA service process reuses a single
  shape-specific allocation across named runtime tasks. The worker
  preserves existing coordinator leases and epoch fencing, and replaces
  the service on timeout, protocol error or child loss.
- [Configuration, limitations and paired evaluation protocol](workloads/persistent-worker.md).
- [Verified Tesla T4 results](results/phase4f/README.md): 90 benchmark
  tasks, 100 verified native records including recovery/direct cases,
  six sanitizer jobs, and a 27.36x paired dispatch latency ratio but
  just a 1.027x burst-span ratio at the fixed polling cadence.

## Milestone 4G: bounded event-driven CUDA dispatch

- Opt-in authenticated bounded long waits, registration generation
  cancellation and request-correlated V1 responses replace the legacy
  polling cadence for a single budgeted persistent CUDA worker.
- The coordinator reuses normal durable dispatch and memory admission;
  completion is reported on the same authenticated control connection.
  No HA or multi-slot guarantee.
- [Configuration and fixed paired evaluation protocol](workloads/event-dispatch.md).
- `make test-event-dispatch` covers control-path protocol and fault
  fixtures without GPU hardware. Native validation separately requires
  NVIDIA CUDA.
- [Verified physical T4 evidence](results/phase4g/README.md): 90
  benchmark tasks plus two recovery outputs match 47 CPU references.
  Paired median span ratio of 45.593 (7.013 startup-inclusive) versus
  the legacy poll cycle; dispatch-to-result latency slightly regressed.
  These are small paired bursts, not CUDA kernel speedup or scalable
  throughput measurements.

## Milestone 4H: bounded concurrent CUDA task execution

- Opt-in one- or two-slot stream service with an aligned, fixed GPU
  arena; separate pinned host slabs, asynchronous per-stream events,
  task-keyed reservations and correlated completion.
- Context-level failures conservatively terminate every affected lease
  before service restart. Explicit dedicated CUDA routing only; no HA
  or multi-GPU claim.
- [Configuration, contract and fixed paired protocol](workloads/stream-execution.md).
- `make test-stream-admission test-stream-runtime` validates CPU-only
  admission and mock fault control; `make test-stream-native` separately
  requires a physical CUDA device.
- [Verified physical T4 results](results/phase4h/README.md): 60 benchmark
  tasks, 722 independently verified native repeat/recovery outputs and
  32 CPU reference jobs. Median paired burst span ratio 1.240 (1.032
  including startup); dispatch-to-result ratio 0.773 (regression).
  Event interval overlap appears in all five dual-stream bursts.

## Post-4H manuscript consolidation

The [working manuscript](paper/main.tex) now emphasizes conditional
results, reports the per-task latency regression and shared-service
deadline collateral failure, and distinguishes a configuration
comparison from mechanism attribution. [Related work](related-work.md)
compares StarPU's cost modeling and sampled dispatch. The central
physical placement-policy question and decision-overhead measurement
remain open; see the [proposed next experiment](evaluation-next.md).
This is a documentation-only revision: no new GPU measurements or
runtime behavior are claimed.

## Milestone 5A: symmetric event-driven placement feasibility

- Authenticated one-slot CPU and budgeted one-shot CUDA agents now use
  the same event-wait and correlated result contract, with pidfd process
  completion and forecast-expiry wakeups. The existing persistent and
  streaming GPU paths are retained.
- First-fit, seeded sampled least-occupied and compute-only baselines
  complement static and adaptive EFT; none of the three new baselines
  learns from completions.
- [Implementation and feasibility protocol](workloads/phase5a-placement.md).
  The separate pre-holdout gate does not establish placement superiority.
  The full physical study and decision-overhead measurement remain open.
- [Phase 5A native feasibility console summary](results/phase5a/README.md):
  60 passed tasks (42 CPU, 18 CUDA) on Tesla T4 across all five policies.
  The temporary Colab raw archive was not recovered; no independent
  replay or performance conclusions are claimed.

## Milestone 5B: audited physical placement experiment

- Added forced CPU/CUDA controls without changing the event/result path.
- Added opt-in per-task candidate-scan timing, deterministic score/winner
  replay, unsuccessful pull accounting and host process CPU sampling.
- Added frozen balanced arrival manifests, separated serialized runtime
  calibration, pilot and held-out runs, plus trace-disabled pilot checks.
- [Protocol and reproduction](workloads/phase5b-placement.md);
  [recorded evidence](results/phase5b/README.md).
  A partial held-out matrix is not evidence of policy superiority.


## Milestone 5C: completed paired single-host evaluation

- Completed the frozen 280-cell native run without appending the Phase 5B
  prefix, and passed the independent archive verifier and completeness gate.
- Published the transfer-verified cell-level metrics and all paired
  contrasts, exact primary bootstrap output and scoped decision timing.
- See [full results, limitations and reconstruction instructions](results/phase5c/README.md).
  The negative/uncertain primary result is retained without selection or
  changes to the pre-specified analysis.
