# Phase 5B: physical placement protocol and auditable policy scans

Phase 5B preserves the one-shot, symmetric event-driven Phase 5A configuration.
The controls `forced-cpu` and `forced-cuda` restrict the eligible backend,
not the task contract, durable coordinator, event dispatch or verification
path. The nonselected worker remains registered and the controls never
fallback to the other backend. They do not learn from completions.

## Reproduction

```sh
make -j4 all workloads workloads-cuda
make test-auto-adaptive test-gpu-memory test-workloads-cuda
python3 research/workloads/phase5b_experiment.py --mode pilot --output build/phase5b-pilot
python3 research/workloads/phase5b_experiment.py --mode holdout --output build/phase5b-holdout
make bench-phase5b-decision
```

The CPU-only regression fixture requires no accelerator:

```sh
make all workloads
python3 research/workloads/phase5b_experiment.py --mode fixture --output build/phase5b-fixture
```

Outputs must be new directories. Never pool the fixture, calibration,
pilot and held-out samples. `--max-cells 14` stops at the first complete
held-out seed (two regimes, seven policies); the status must remain
`incomplete`, not `passed`. The remaining matrix is unattempted. A complete
new run freezes a new calibration/profile; do not append results from a
different host/profile to this prefix as if they were one experiment.

The native workload grid and 12-repeat contract are unchanged. Calibration
uses serialized forced-device jobs with warmup input seeds derived from
15000 and five measured seeds 15001–15005 (input = seed*100+case).
The prior components are rounded medians of measured compute, transfer
and coordinator service residual. Any negative residual fails the gate.
Pilot seed 14902 is independent of held-out seeds 15101–15120.
The held-out manifest freezes 20 jobs per workload, 60 total per cell,
fixed arrival offsets and randomized policy order before evaluation.
Paced spacing is half the mean of the minimum CPU/CUDA calibrated service
per workload. Sequential CLI submission is not exact simultaneous
admission; scheduled/start/ack times and actual coordinator admission
times support lag analysis. No preemption or batching is added.

## Decision trace

`IDR_AUTO_DECISION_TRACE=1` (default 0) emits candidate ranking records
and pull outcomes. Each scoped monotonic and process-CPU timer includes
the real per-task candidate scan, live/compatibility/resource and busy
forecast checks, ranking and bounded trace snapshots; logging is after the
timer. It excludes queue traversal outside the candidate scan, reservation,
WAL, network and execution. CPU timing includes clock-read overhead;
nanosecond units are not evidence of nanosecond accuracy. The pull record
captures calls into the worker scheduler and their outcome, including
no-assignment pulls. The event loop can skip calling the scheduler on an
empty queue, so zero empty-pull records is not proof of zero empty wakeups.
The trace records scanned count and eligible candidates, not an independent
reconstruction of excluded-worker feasibility. Overflow above 128
eligible workers is detected by the verifier. The trace is intended for
bounded research experiments, not enabled by default in production.

Python recomputes candidate scores, deterministic sampled hash draws,
winner IDs, and correlates successful pull selections with terminal
results; all tasks are priority zero. It does not independently replay
lease/epoch state, queue eligibility, WAL or memory accounting. Those are
separate unit/regression gates. The timer excludes output logging, but
logging can perturb end-to-end timings. Two fixed trace-disabled pilot
cells provide a limited perturbation check, not a correction factor.
Coordinator CPU totals are sampled from Linux process ticks, including
startup; quantization is explicit in the record. The completion-seen
timestamp includes harness polling; primary latency uses coordinator
admission and terminal timestamps, not client discovery.

The synthetic C benchmark times a complete one-task worker-pull call
on a **single CPU host**, with 2–128 eligible simulated registry entries,
2,000 samples after 100 warmups at each size, no tracing, network or
durability. It includes queue selection, reservation and removal, not
just ranking. An empty monotonic timing pair gives a local clock-cost
reference, not a subtraction from native trace measurements.

Archives can be validated offline:

```sh
python3 research/workloads/phase5b_verify.py path/to/native-evidence.zip
```

The offline verifier checks archive integrity, frozen profile/manifest
digests, cell identities, candidate ranking replay, forced-device
assignments, admission ordering, event correlation and every repeat digest
against the archived CPU reference. It does not reexecute the workloads.
There is no superiority claim from a pilot or a partial holdout.
