# Phase 4C: completion-driven physical placement

Phase 4C adds an opt-in online service estimator and busy-worker forecast to
the existing versioned named-workload coordinator. No new wire format,
CUDA requirement for CPU-only operation, or WAL record type is required.

## Policy selection

Use the [Phase 4B configuration](auto-placement.md) with a paired,
machine-specific `IDR_AUTO_PROFILE` and set `IDR_AUTO_POLICY` on the
coordinator. The default remains `idle-static` (Phase 4B behavior).
An explicit invalid policy or explicit policy without a profile refuses
startup.

| Policy | Service estimate | Busy-worker forecast |
|---|---|---|
| idle-static | calibrated prior | excluded |
| static-eft | calibrated prior | frozen remaining service |
| adaptive-eft | completion-only EWMA | frozen remaining service |
| confidence-eft | EWMA + residual margin | frozen remaining service including any margin |

For exact workload key (kind, size, warmup count, repeat count) and backend,
the prior is the sum of calibrated startup/residual, compute and transfer
costs. Dispatch-to-result duration is measured by the coordinator's monotonic
clock, not by a worker-provided latency. It includes control-plane,
execution, and result reporting overhead, not queue wait. Let m be the
previous mean (initially the prior), e the absolute residual EWMA (initially
zero), and x the observed service duration in microseconds. On a successful
first-attempt auto result, update:

- m <- round((3m+x)/4)
- e <- round((3e+abs(x-m_old))/4)

Integer rounding is half-up; alpha is 0.25. After three observations for
that key/backend, confidence-eft adds e to its next service prediction.
This is a heuristic uncertainty margin, not a calibrated probability
interval. Unseen pairs retain their prior; there is no exploration and
outcomes can be selection-biased. State is bounded by the 128 profile rows.
Zero/out-of-bounds durations, failed or retried tasks, missing forecasts,
and results rejected by existing worker/epoch/duplicate checks do not train
the model. Updates occur after successful result-record staging and
in-flight removal in the coordinator event loop; the model is volatile and
reinitializes from the profile on coordinator restart. WAL/HA persistence
of model state is not implemented.

For an eligible busy dedicated single-slot worker, a predicted remaining
service is the positive difference between its frozen dispatch-time
estimate and elapsed monotonic time. Add it to the candidate task's
predicted service. If the forecast is absent or has expired, the busy
worker is excluded. An idle worker only claims a task when it is the best
eligible candidate; if a busy worker is predicted to finish it sooner, the
task stays in the shared central queue until re-evaluation. No slots are
reserved speculatively. Existing priority/FIFO rules apply within claimable
tasks, tie-breaking by worker ID; other compatible work can use an idle
worker. This forecasts current in-flight work only, not all other queued
jobs. It is possible to defer work and underutilize an idle device. There is
no starvation bound or global optimum guarantee. The queue scan can inspect
in-flight entries and the exact-key profile: scheduler overhead at large
queue/worker counts still requires benchmarking.

## Reproduce and verify

```sh
make test-auto-adaptive
make test-auto-adaptive-runtime
# Requires actual CUDA toolkit, NVIDIA GPU and driver:
make test-auto-adaptive-native CUDA_ARCH=-arch=native
python3 research/workloads/verify_concurrent_evidence.py build/phase4c-native
```

The CPU-only test has an explicitly synthetic prior and a real CPU worker;
it verifies online updates/forecasting, not accelerator performance.

## Physical pilot protocol

1. Use one Colab host, one CPU and one dedicated CUDA worker, one slot each,
   authenticated TCP and WAL. Recalibrate three fixed cells (vadd 1024 x1,
   matmul 256 x1, matmul 512 x96) using the Phase 4B cold-process protocol:
   three independent paired seeds 4001--4003, 18 processes.
2. Generate three fixed trace seeds 6101--6103. Each trace contains four
   jobs from each cell, shuffled by its seed; task input seeds are unique
   (trace seed x100 + position). Generate independent native CPU reference
   digests before timed bursts.
3. For each trace, use the same twelve inputs for all four policies. Shuffle
   policy order with trace seed +10000. Each policy starts a fresh
   coordinator, fresh WAL, and fresh workers; wait for both registrations.
   Submit the jobs sequentially as rapidly as the authenticated client
   permits, without waiting for any completion. Each worker uses a 1.05 s
   agent interval to avoid identical signed response replay within a second.
   This is a burst, not a
   constant-rate arrival experiment. No artificial service drift is injected.
4. Save every coordinator dispatch and successful completion observation,
   exact service and queue times, learning count/mean/residual, input
   reference, terminal QUERY validation and per-repeat worker JSON. Check
   the actual CPU/CUDA output against the independent CPU reference; no
   result from a failed run is included in the aggregate.
5. Derive per-burst latency from coordinator submission to result observation,
   not client polling. This is before result-batch fsync/ACK, so it is not
   client-observed durable completion latency. Throughput is twelve jobs
   divided by the monotonic interval from first submission to last observed
   result. P50 uses median, P95/P99 use nearest rank; for twelve jobs both
   P95 and P99 are the maximum. Report medians across the three matched
   bursts rather than treating jobs within a burst as independent replicates.
6. Independently replay every dispatch prediction and EWMA update in log
   order, verify all output records, reconstruct calibration, and check
   that CPU and CUDA worker dispatch-to-result intervals overlap in each
   burst. Overlap measures concurrent occupied slots, not concurrent GPU
   kernel execution or hardware utilization.

The fixed sample is 12 bursts, 144 jobs, 4,704 worker repeat records, and
18 additional calibration launches. There are three paired replicates
per policy, no multiplicity-adjusted significance claim, and no assertion
of scalability. The physical test does not perform induced service drift,
hardware failure, GPU memory admission, GPU topology optimization,
or distributed multi-node benchmarking. The confidence policy is not
identical to the previous synthetic drift policy because the measurement
and queue models differ.

### Initial protocol and revision

The initial short-interval pilot used matmul 512 x32 and requested 25 ms
worker polling. It completed all 144 jobs and verified all 1,632 repeat
records, but observed zero CPU/CUDA occupied-slot overlap in all twelve
bursts. The independent concurrency acceptance check therefore failed.
The coordinator telemetry showed approximately one-second CPU dispatch
gaps, consistent with the existing authentication replay handling; the
raw authentication messages were not retained, so causality is unproven.
The revised protocol changes only the polling interval and heavy-cell
repeat count; it retains the four policies, trace seeds, input-seed
scheme, calibration protocol and verification requirements. This is an
exploratory follow-up, not an independent confirmatory experiment.
Reproduce the first protocol by adding `--first-pilot` to the run script
and verifier; the verifier then reports the actual concurrency gate
rather than aborting on zero overlap. The two protocols must not be
pooled for timing comparisons.
