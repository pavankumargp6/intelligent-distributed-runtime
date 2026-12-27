# Research evaluation protocol

Version 0 — initial design for physical and confirmatory experiments. For the executed exploratory synthetic sweeps, see [Phase 1B protocol](simulator/phase1b-protocol.md) and [results](results/phase1b/README.md). The follow-up [Phase 2 drift protocol](simulator/phase2-protocol.md) and [results](results/phase2/README.md) cover confidence-aware ablations. These simulation studies are not confirmatory or physical measurements. The [Phase 3A native CPU pilot](results/phase3a/README.md) has actual single-thread CPU timings and a separate worker execution smoke. A separate [Phase 3B physical Tesla T4 pilot](results/phase3b/README.md) records paired native CPU/CUDA measurements.

## Research questions

- RQ1: Does queue+compute+transfer placement reduce task completion time on heterogeneous workers versus FIFO first-fit, round-robin, GPU-preferred and compute-only policies?
- RQ2: How sensitive is performance to input size, transfer overhead, burstiness, available devices and prediction error?
- RQ3: What are the scheduling overhead, tail latency and reliability trade-offs when integrating device-aware placement with IDR's durable dispatch?

## Setup and comparisons

- Start with independent tasks at equal priority. Use priority as a separately controlled secondary experiment; do not confound priority policy with device choice.
- Define identical compatible implementations; tasks that can only execute on one backend use the same feasibility constraint for all policies.
- CPU-only (reference) and GPU-only (where compatible), round-robin over eligible devices, first-fit over eligible devices, static GPU-preferred, compute-only, queue+compute, queue+compute+transfer. Online earliest-finish with static supplied estimates is a baseline, not a complete HEFT implementation. A future adaptive policy updates estimates from past completions only.
- Use memory/vector (addition, reduction), compute-heavy (matrix multiplication) and mixed workloads. Validate results (integer exactness or predeclared floating-point tolerance). Predeclare sizes, input distribution and kernel/library versions after pilot runs; hold out other sizes/arrival seeds for test.
- Pilot using simulated devices. Label simulation results as simulated. Use CPU-only physical runs for correctness and timing. Separately collect physical Intel and NVIDIA results only if hardware, driver and backend are verified. Never combine real and simulated timing as one empirical result.
- Run low/medium/high offered load, bursty and steady arrivals, balanced and asymmetric capacities, mixed input sizes, with and without reusable data. Include multiple matched seeds and at least 10 independent paired runs per selected scenario if feasible; report actual sample counts and any stopping rule. Choose load levels from pilot capacity, before confirmatory runs.
- Use monotonic clocks on each process; if measuring end-to-end across hosts use client-observed time or synchronized clocks with quantified uncertainty. Distinguish measured from predicted queue/compute/transfer costs. Keep overlapping transfers separate to avoid double counting in the additive model.
- Keep code commit, compiler flags, CPU/GPU model, driver/runtime version, OS, memory, affinity/cgroups, process/device concurrency, WAL durability mode, dataset seeds and network topology consistent across policies. Warm-up and calibration are separate from measured runs; interleave policy order. Avoid comparing historical no-fsync data against fsync-enabled results.
- Primary metrics: mean and p50/p95/p99 client-observed completion latency (include queueing), makespan, completion throughput, failure/unknown/retry rates. Secondary: decision latency, prediction error, utilization, transfer bytes/duration, per-task actual and estimated times. Track admission rejections and timeouts; disclose how incomplete jobs enter metrics. Utilization is not energy efficiency.
- Summarize matched per-run differences, with 95% confidence intervals from resampling independent runs (or disclose small samples). No treating individual correlated tasks as independent experimental replications. Report both absolute and relative results, including regressions.

## Raw evidence convention (proposed)

Each experiment directory contains `manifest.json` with commit, hardware and environment, configuration, backend mode (native or simulated), seeds, warmup, and run ID; `tasks.jsonl` contains task ID, workload, size, request/submission timestamp, status, assigned device, queue/compute/transfer estimates and measured values with explicit units and clock domains; `summary.json` and analysis scripts are derived from raw data. Store raw experiment artifacts separately if large. Synthetic datasets for Phase 1B and Phase 2 can be regenerated from their scripts; the Phase 3A native CPU raw dataset is recorded separately. The Phase 3B CPU/CUDA raw datasets and their manifests are stored separately. Neither includes distributed scheduler timing.

## Reliability / acceptance criteria

Validate results; reject unsupported backend/capacity combinations; prevent reservation leaks under dispatch rejection, worker loss, and retries. Preserve WAL acknowledgement and fencing behavior; CPU-only workloads must not require accelerators. Check whether model errors cause starvation, device overcommit, or unnecessary transfers. Report faults distinctly from ordinary latency. HA remains experimental and must not be treated as proven consensus.

## Phase 4A functional validation

The [dedicated CUDA routing experiment](results/phase4a/README.md) validates
capability negotiation and exact-output execution on an authenticated
single-host Tesla T4 topology. It is separate from the performance pilot.
The next physical placement evaluation must measure client-observed latency
(including process startup, durable submission and queueing), compare
compatible CPU/GPU implementations, and stress worker loss, backpressure and
resource reservations. Explicit routing alone is not a cost-aware scheduler.

## Phase 4B calibrated placement pilot

The [fixed physical protocol](workloads/auto-placement.md) separates
calibration seeds from evaluation inputs. Cold-process costs include a
residual overhead component in addition to compute and explicit transfers.
The implementation selects from eligible idle devices only. Client-observed
latencies are reported separately from isolated native process costs.
This tests functional automatic selection with explicit baselines, not
the adaptive confidence policy, saturation behavior or cluster scalability.

The complete T4 pilot and offline verification are archived in [Phase 4B results](results/phase4b/README.md). All 27 jobs and all 306 per-repeat worker records passed. The 1.05-second authenticated query spacing limits client latency resolution. A prior incomplete attempt is disclosed in the results; no data from it enter the aggregates.


## Phase 4C concurrent physical pilot

The [fixed burst protocol](workloads/adaptive-placement.md) compares four
policies on the same shuffled workload traces and fresh coordinators on
a single CPU/T4 host; the model learns only from prior completions of
successful first-attempt auto jobs. Monotonic coordinator queue/service
timestamps remove identical-query polling quantization from performance
metrics, though they do not include the final result-batch fsync/ACK.
The independent verifier reconstructs each model update and validates
paired input/output evidence and cross-worker occupancy overlap.

The [physical evidence and results](results/phase4c/README.md) record
both the initially serialized pilot (failed overlap gate) and a revised,
verified 12-burst pilot with positive occupied-slot overlap in each burst.
Three paired replicates per policy and the paced worker dispatch
do not resolve a reliable ranking or establish equivalence.
The results include a long idle-static burst and broad observed
occupied-slot overlap ranges; report those ranges with the medians.
Neither a general speedup nor a novelty claim follows.

## Phase 4D memory admission pilot

The [fixed functional protocol](workloads/gpu-memory.md) isolates memory
feasibility from cost ranking using deliberately GPU-favoring synthetic
priors while executing actual named workloads on CPU and CUDA. Three
trials require exact byte accounting, CPU fallback for oversized auto
requests, explicit CUDA queueing until re-registration with a higher cap,
and a balanced reservation lifecycle. Independent direct tests require
one-byte-below-limit rejection and exact-fit execution for each workload
family. No physical memory exhaustion, bandwidth/performance comparison,
or multi-worker GPU isolation is claimed.

[Verified physical results](results/phase4d/README.md) passed every gate on Tesla T4; the raw records and replayable verifier accompany the source.

## Phase 4E isolated CUDA microbatch pilot

The [fixed protocol](workloads/pipeline.md) separates repeated buffer
allocation from pinned/streamed execution. The primary metric is matched
host-observed batch wall time including host staging and synchronization;
a secondary ratio includes reusable setup and teardown, excluding warmup
and initial CUDA context creation. Five paired process replicas per cell,
not individual tasks, are the unit of analysis. Record all regressions,
memory limits and event-delimited cross-stream overlap without treating
the latter as hardware occupancy. No coordinator integration or GPU-wide
admission is implied.

[Verified physical results](results/phase4e/README.md) include every paired ratio and negative result; no end-to-end distributed speedup is claimed.

## Phase 4F persistent worker pilot

The [fixed loopback protocol](workloads/persistent-worker.md) contrasts
one-shot execution with a process-local single-shape cache across
accepted coordinator tasks. Both modes use the same 1.05-second poll
interval, budget, workloads and seeds. The experimental unit is a paired
nine-job burst, not a single repeat. Report dispatch/result latency,
queue-inclusive tail latency, span and startup-inclusive span with
negative outcomes retained. Fault injection distinguishes service
process death/timeout from real hardware faults; no device reset or
cluster scalability is inferred.

[Physical evidence](results/phase4f/README.md) passed the fixed gates.
Median paired dispatch-to-result improvement was 27.364x, versus
1.027x for full burst span (1.033x including startup). The queue
cadence limits this pilot; no peak throughput or device-level
fault recovery claim is made.

## Phase 4G event-driven dispatch pilot

The [fixed protocol](workloads/event-dispatch.md) isolates a control-plane
change while retaining the same persistent CUDA service, memory cap and
workload matrix. Five paired seeds alternate mode order; use per-pair
wall span, startup-inclusive span, coordinator queue, dispatch and
end-to-end timings. The combined change includes both a bounded
event-driven wait and immediate same-connection completion reporting,
so it is not an ablation of either mechanism. Physical service-process
faults, separate synthetic protocol controls and independent CPU
digests are required gates. No mock speedup, real hardware fault
recovery, multi-slot execution or HA claim is implied.

[Physical T4 results](results/phase4g/README.md) passed all gates:
45.593 median paired burst-span ratio, 7.013 including startup,
119.727 median queue-wait ratio and 81.188 nine-job P95 ratio;
dispatch-to-result ratio was 0.917 (regression). The baseline's
deliberate legacy polling delay dominates these results.

## Phase 4H concurrent stream pilot

The [fixed protocol](workloads/stream-execution.md) compares one and two
slots of the same authenticated event-driven service and bounded memory
arena. Five paired seeds alternate mode order; each six-job burst contains
two jobs per workload shape and 12 measured repeats per job. Both modes
use the same pinned allocation strategy. Report measured burst span,
startup-inclusive span, empirical per-burst P95 and dispatch latency;
report overlap of common-origin CUDA event intervals separately.
The control and physical fault tests check task-specific reservations,
aggregate exact fit, blocked-task progress, collateral failure and
replacement service. Neither mock results nor event interval overlap
alone establish physical speedup or SM concurrency.

[Final physical T4 results](results/phase4h/README.md): all ten bursts
and physical fault gates pass, with 722 matched native records.
Median paired one-/two-slot span ratio 1.240 (1.032 including startup);
P95 ratio 1.520 and dispatch-to-result ratio 0.773 (regression).
Overlap occurred in all five dual-slot bursts. Only the final rerun
after correcting a verifier parsing error is reported.

## Post-4H consolidation (no new experiment)

Five pairs are exploratory. Phase 4H's six-task nearest-rank P95 is
exactly the maximum; dispatch-to-result regressed in every pair and
startup-inclusive span was near parity. The event intervals cannot
establish the cause of the configuration difference. The verified
physical fault case failed a peer task when one task timed out; the
deadline collateral result is material to reliability.

At that consolidation milestone, the placement-policy question required a symmetric
authenticated event-driven CPU and CUDA path (subsequently implemented in Phase 5A).
See [proposed physical evaluation and instrumentation](evaluation-next.md)
for baseline, calibration, paired trace, scoped decision-time and
correctness requirements. No new placement decision-time result was available at that milestone.


## Phase 5C: complete native placement evaluation

The frozen holdout completed 280/280 cells on Colab Tesla T4, with
16,800 verified tasks, 201,600 repeat checks and 1,681,469 candidate
scans independently replayed. The primary paired static-EFT-minus-first-fit
mean coordinator latency differences were +149.2 ms (burst) and +156.0 ms
(paced); both nominal 95% bootstrap intervals include zero.
The [full aggregate results and evidence status](results/phase5c/README.md)
record the exact metrics and limitations. No superiority claim is made.


## Phase 6A: artifact audit

See [Phase 6A audit and reproduction commands](results/phase6a/README.md).
The original 280-cell holdout and statistical contract are frozen.
Fresh native diagnostic/pilot runs are not part of that contrast.
The fresh local CPU audit passed 15/15 gates and both sanitizer modes.
The native Colab audit passed 31/33 gates with one regression sandbox
skip (EPERM). The failed strict occupancy test and non-passing
diagnostic are retained, with 11/12 overlapping bursts and all 144
tasks/4,704 workload records independently replayed. No change was
made to the original placement protocol or its conclusions.
