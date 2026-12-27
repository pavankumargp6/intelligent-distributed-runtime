# Next experiment: physical online placement on a symmetric event path

Status: the protocol below is retained as the frozen design. Phase 5A
implemented the symmetric event path; Phase 5B archived a separate
[14-cell prefix](results/phase5b/README.md). Phase 5C completed a fresh
280-cell study, passed the raw-archive verification and analysis gate
in Colab, and transferred the [complete aggregate analysis](results/phase5c/README.md).
Do not pool archives, pilot cells, or task-level observations. The primary
contrast is inconclusive; the next experiment should investigate process
startup, trace perturbation, alternative devices and external baselines,
not retrospectively tune this held-out matrix.

## Question and prerequisite

Does a cost-aware policy reduce end-to-end completion latency compared
with low-information alternatives under identical, event-driven,
durable CPU/CUDA execution? The earlier physical policy pilots used
1.05-second polling; the later event-driven and streaming pilots used
explicit CUDA routing. Before Phase 5A, authenticated event waits
required budgeted CUDA registration; stream-mode workers remain
excluded from auto placement. Phase 5A adds the symmetric authenticated
event-wait and immediate-result path for dedicated CPU and budgeted CUDA
single-slot one-shot workers. Do not quietly pace CPU workers by polling
or compare persistent versus one-shot behavior across policies.

Verify registration, leases, retry/epoch fencing, memory bounds,
response correlation, disconnects, task result and WAL compatibility
on the new path; validate replay and work-conserving wakeups. Preserve
static and adaptive candidate scoring semantics. Use one logical CPU
slot and one CUDA slot on a Colab T4 host; do not use the Phase 4H
two-stream mode for this comparison. Choose an identical service
configuration across policies (one-shot or persistent as appropriate
to each backend) and calibrate that actual path. Record device,
driver/toolkit, CPUs, affinity, frequency if exposed, compiler,
filesystem, durability settings, and clock resolution. A single host
does not establish generality or cluster scalability.

## Proposed policy contrasts

| Policy | Uses |
|---|---|
| First-fit | Earliest compatible feasible idle worker; stable worker-ID ties. |
| Sampled least-occupied (power-of-2-inspired) | Sample two compatible candidates with replacement using separate seeded pseudorandom hash ranks; prefer lower occupied-slot count, ties resolved by draw order. If sampled best is busy, leave queued under the same forecast-expiry/fallback rule fixed before testing; explicitly count deferrals. With two workers this is a tiny comparison, not a scalability demonstration. |
| Compute-only | Static calibrated compute estimate, excluding non-compute components; same busy eligibility and forecast expiry as static EFT. |
| Static EFT | Frozen dispatch-time remaining-service forecast plus static calibrated service (overhead, compute, transfer). |
| Adaptive EFT | Same queue forecast, completion-driven update of total service only; initialize from static profile. |
| Forced CPU / forced CUDA | Separate control runs over the same workloads and correctness contracts; not policy candidates. |

The comparison must document feasibility separately from policy
ranking. Policy affects only rank/deferral; task selection priority,
compatible endpoints, admissible memory, retries, tie rules, deadlines,
authentication, and result semantics remain fixed. In the two-choice
baseline, implement and test progress even if the sample consists of two
copies of a busy worker; specify fallback on subsequent wakeups, with
no infinite defer. Do not substitute an easier workload for one policy.

## Proposed fixed design

- Calibration: separate seed range 15001–15005, repeated launches for
  each shape and backend after a documented warmup. Measure host
  service time and device compute/transfer accounting; freeze the
  profile and use fresh inputs for evaluation. Record any failed
  calibration cell; do not silently drop it. Calibrate off the same
  execution configuration. For compute-only, keep measured compute
  distinct from process/transport residuals.
- Held-out seeds 15101–15120 (20 paired trace replicates per regime),
  randomized policy order within each seed/regime. Each trace has 60
  arrivals with 20 independent jobs per workload kind: vector add
  262,145 elements, reduction 524,289 elements and matrix multiply
  dimension 256. Use one explicit repeat count per kind, fixed before
  evaluation (start with 12 native repeats, no warmup; change only via
  documented pre-holdout feasibility protocol). Shuffle a balanced
  workload order using the trace seed and fix input seeds separately.
- Two load regimes: a burst at time zero and a paced trace, with
  spacing determined solely by the frozen calibration profile (for
  example, one arrival per half of the mean serial fastest-feasible
  service time). Freeze the exact arrival offsets and input manifest
  for every paired seed before any evaluation run. Log scheduled vs
  actual admission times, client submission overhead and any lag.
- Five policy variants plus two forced-device controls imply
  20 x 2 x 7 = 280 full bursts and 16,800 jobs if all cells are
  supported. This is a proposed bounded matrix, not an estimate of
  statistical power. Run a distinct correctness/feasibility pilot;
  record it separately and do not pool with holdout or tune based on
  holdout results. If native Colab quota forces an incomplete matrix,
  report which cells were attempted and completed rather than
  manufacture missing pairs. Do not select successful pairs based on
  which policy wins.
- Before collecting holdout data, pin all source hashes, profile,
  seed/arrival/policy-order manifest, metric definitions, hardware
  conditions and the independent verifier. Correcting a test harness
  must be documented; any changed acceptance boundary requires a new
  version and a fresh complete matrix.

## Timing and independent replay

Primary outcome: paired per-burst mean coordinator-arrival-to-terminal
latency (static EFT versus first-fit). Also report paired span,
throughput, maximum, nearest-rank P95 (with 60 tasks, the 57th order
statistic), dispatch-to-result and queue wait, startup-inclusive
wall time, device assignments, missed deadlines and unsuccessful
decisions. Record client-observed latency using correlated event
results if provided (otherwise use coordinator times and disclose
what client visibility excludes). Tail metrics at 60 jobs are still
descriptive and task observations within a burst are dependent.

Time policy evaluation in coordinator monotonic nanoseconds around
the complete candidate scan, feasibility checks and score/rank
selection; record both successful and unsuccessful (including
deferred and empty) decisions, candidate count and reason, not only
accepted assignments. Time score computation itself separately if
useful. Exclude logging, network, WAL sync, and worker runtime from
the scoped timer. Report clock read overhead from an empty timing
pair, instrumented versus uninstrumented repeat checks, coordinator
process CPU time, and total decision CPU/wall cost per burst. Do not
assert microsecond precision simply because the clock uses ns units.
Add a separate CPU-only microbenchmark with 2, 4, 8, 16, 32, 64,
128 eligible synthetic workers to study scan cost; label it
synthetic, not multi-device hardware scaling. Measure real dispatch
including durability separately.

Report all trace-level pairs (means, medians, paired differences,
ranges), with reproducible 95% paired bootstrap intervals over
independent traces for the primary contrast. The other contrasts,
load regimes and tail outcomes are exploratory (label as such;
avoid multiplicity-blind significance claims). No claim of superiority
if the primary result is uncertain, incomplete or conditional.
Compare real per-task assignments against deterministic policy replay;
record candidate sets, clock observations, costs and decisions.
Verify independent CPU output digests, lease/epoch and terminal-state
invariants, and no budget exceeded. Retain failures and missing cells
explicitly; a positive timing effect is not an acceptance criterion.

## Separate homogeneous sampled-dispatch study (proposed, not part of Phase 5A)

The classical power-of-two result concerns a many-server homogeneous
queueing model, not one CPU and one accelerator. Use a separate
long-run experiment with identical single-server FIFO queues, uniform
job eligibility, Poisson arrivals and exponential service at stable
offered loads below capacity. Compare one random draw, two independent
draws with replacement and a full shortest-queue scan at varying
worker counts and loads. Prespecify warmup, observation duration,
independent seeds and a convergence/steady-state check. Report
queue-length tail probabilities, waiting-time distributions, throughput
and policy overhead; test finite-size behavior before any asymptotic
claim. A controlled simulator can match the idealized assumptions;
a separate runtime experiment must disclose measured departures
from them, including WAL, eligibility, dispatch deferrals and actual
service distributions. This is not a claim that IDR reproduces the
theoretical result or a change to the proposed 280-run physical matrix.

## Later external comparison

StarPU eager and model-driven scheduling are meaningful external
comparators, but task/data contracts and runtime semantics differ.
Design a matched independent-codelet benchmark with common kernels,
input sizes, arrival order and transfer assumptions. Separate
the application-only wall metric and full lifecycle/durability costs;
do not claim that a faster configuration implies a better distributed
scheduler. Native profiling with Nsight Systems should use separate
instrumented trials to see H2D, kernel, D2H, host verification and idle
gaps, not report profiler timings as uninstrumented speedup evidence.
