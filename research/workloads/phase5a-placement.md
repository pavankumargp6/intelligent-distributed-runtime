# Phase 5A: symmetric event-driven CPU/CUDA placement

This milestone is a correctness and feasibility gate for the proposed
[physical study](../evaluation-next.md), not the held-out evaluation.
The shared host is not a heterogeneous cluster.

## Execution contract

* Dedicated CPU and budgeted CUDA one-slot agents can opt in to authenticated
  event dispatch using `IDR_AGENT_EVENT_DISPATCH=1`. Both use the same bounded
  TASK_WAIT and nonce-correlated ACCEPT/RESULT path. Only Linux with working
  pidfd_open is supported for the new one-shot path. Process completion is
  detected by poll on a pidfd; the active agent heartbeats every second,
  enforces the monotonic task deadline, and stops on uncertain result or
  heartbeat state. The existing process-group termination and reaping path
  is used on failure. Explicit HA remains unsupported by the event protocol.
* Use one-shot CPU and CUDA (no persistent service or streams) for feasibility;
  CUDA has a 16-MiB guarded payload budget. Neither the worker launch cadence
  nor the earlier 1.05-second polling interval paces accepted tasks.
  Coordinator waiters are also revisited at live forecast expiry. The
  existing durable assignment, epoch, result and memory admission logic
  remains in place; a full new-path fault/replay audit is still needed.
* The existing legacy, persistent and stream paths are retained. This is
  not a multi-slot or multi-GPU claim.

## Baselines

All automatic variants use the same exact profile keys, resource checks,
compatible devices, queue and durable lease semantics; uncalibrated and
ineligible workers are not candidates. Stable ties use worker IDs except
where noted. No non-adaptive baseline updates the completion model.

- First-fit: smallest ID among eligible idle workers.
- Sampled least-occupied: two deterministic pseudorandom draws with
  replacement from eligible workers. Each draw independently ranks worker
  IDs by a domain-separated 64-bit hash of seed, task ID and worker ID;
  the minimum rank is sampled. Prefer fewer occupied slots; ties favor
  the first draw. Draws are stable across pulls while the candidate set
  is unchanged; a busy winner defers until completion or its frozen
  forecast expires. Eligibility changes recompute draws. This is a
  power-of-two-inspired tiny baseline, not evidence for the homogeneous
  many-server theorem. `IDR_AUTO_SAMPLE_SEED` accepts a positive uint64
  (default 1).
- Compute-only: rank only the calibrated compute component; a zero
  compute term is valid. Queue delay and transfer/residual are excluded
  from ranking but full static service still governs busy eligibility.
- Static EFT and adaptive EFT: unchanged ranking/learning rules.

## Reproduction

```sh
make -j4 all workloads
make test-auto-adaptive test-gpu-memory
python3 research/workloads/phase5a_feasibility.py --cpu-only-test --output /tmp/idr5a-cpu
# On an NVIDIA GPU host, with nvcc available:
make workloads-cuda
python3 research/workloads/phase5a_feasibility.py --output /tmp/idr5a-native
```

Output directories must not already exist. The CPU-only fixture uses a
synthetic cost profile with no registered GPU and must never be counted
as physical GPU evidence. The native gate probes and requires a CUDA
device, builds a separate cold-process profile with five calibration
seeds 15001–15005, then runs the five policies in a fixed shuffled order
using one feasibility seed (14901), twelve balanced jobs per policy,
and twelve repeats per job. The independent CPU references use one
repeat on each held-out input (outside the future holdout seed range).
Every job must be first-attempt successful, have a terminal correlated
query, matching backend and repeat digests, and a matching per-worker
event dispatch and one-shot result count. Both backends must execute
some jobs over the full native gate. The profile measures direct
process launch time, not full coordinator service, and is not yet a
suitable final calibration for the holdout protocol.

The harness archives calibration, manifest, reference, coordinator
forecast/observation, path, native repeat and status records; no signed
messages or secrets are archived. Failures are retained in the output
directory. The single seed does not support ranking or confidence
intervals. Forced controls, paced arrivals, independent candidate replay,
decision overhead instrumentation, explicit fault tests for the new
path, and the 280-trial matrix remain separate tasks.
