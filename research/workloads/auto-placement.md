# Phase 4B: calibrated automatic CPU/CUDA placement

This opt-in TCP coordinator policy supports the version-1 named numerical
workloads, not arbitrary commands. It chooses among **idle**, live, compatible
dedicated workers using a measured cold-process cost profile; it does not
implement adaptive EWMA or confidence penalties yet.

## Reproduce

```sh
make test-auto-placement test-auto-placement-runtime
# Real CUDA toolkit and GPU required:
make test-auto-placement-native CUDA_ARCH=-arch=native
```

The CPU-only test uses an explicitly synthetic two-row profile and has no CUDA
measurements. The native test creates a paired physical profile and runs an
authenticated loopback experiment with the same binaries and host.

### Deployment contract

- Configure one dedicated CPU worker using
  `IDR_CPU_WORKLOAD_BINARY=/absolute/path/idr-workload` and a distinct
  dedicated GPU worker with `IDR_CUDA_WORKLOAD_BINARY=/absolute/path/idr-workload-cuda`.
  Both probe their trusted configured binary before registration. They advertise
  exactly one coordinator-owned slot. CPU registration uses the versioned form
  `REGISTER|id|cpu_pct|mem_mb|0|1|CPU_V1|/absolute/path/idr-workload` and
  requires `REGISTER_ACK|CPU_V1`. CUDA_V1 remains unchanged. Legacy CPU
  workers do not receive auto jobs. Dedicated CPU workers only handle their
  explicit named CPU workload, not general commands.
- Enable on the coordinator with `IDR_AUTO_PROFILE=/absolute/path/profile.txt`.
  A missing profile disables new auto submissions; malformed or unpaired
  profile rows cause startup rejection. Rows are whitespace-separated:
  `kind size warmups repeats backend overhead_us compute_us transfer_us`,
  starting with a single `IDR_AUTO_PROFILE_V1` line. A complete profile has
  both backends for each exact key, no duplicates and at most 128 rows.
  All values are nonnegative whole microseconds bounded by the parser.
  There is no uncalibrated-size interpolation.
- Submit a virtual absolute sibling path, e.g.
  `./build/client_submit --timeout 90 /absolute/path/idr-workload-auto auto matmul 512 5001 0 32`.
  No executable with this name needs to exist. Existing auth, argument and
  command allowlist policies apply; authorize the virtual name **and both**
  concrete sibling executable paths. The coordinator also checks the selected
  concrete command and arguments at dispatch. It rejects malformed and
  uncalibrated new requests before allocating a task ID or writing the WAL.
- The original auto command and arguments stay in the queue, in-flight table
  and WAL. Only the outgoing TASK_ASSIGN copy is resolved to the selected
  backend and (for CUDA) visible-device zero. Retries retain auto intent;
  no WAL schema change was required. A worker rejects any unresolved virtual
  command. Operators must upgrade the coordinator before submitting auto
  jobs; older coordinators do not implement the virtual command contract.
- Keep the calibration profile and allowlist stable across recovery. If a
  recovered auto job no longer has a profile or eligible worker, it remains
  pending rather than silently executing another backend.

### Policy

The scheduler applies the original additive checked cost score:
`overhead_us + compute_us + transfer_us`. Overhead includes process launch,
context setup, reference computation, validation, destruction and other
unattributed host wall time. Queue delay is zero **only for admitted idle
candidates**; busy workers are ineligible. The preferred idle worker is
chosen by cost, then worker ID. A worker requesting work receives an auto
task only when it is that task's best idle candidate. The existing priority
and FIFO rules apply within the set of tasks which that worker can claim.
A slower idle worker may receive the job if the faster worker is busy,
unavailable or incompatible. A preferred live worker that has not polled
may hold up dispatch until it polls or is marked stale. This is not a
forecast of the earliest finish across busy devices.

## Physical pilot protocol

Before testing, fix three workload-size-repeat cells: vector addition at
1,024 elements (1 repeat); matrix multiply dimension 256 (1 repeat);
matrix multiply dimension 512 (32 repeats). All use zero warmups; cold
context and process startup are intentionally included. Three calibration
seeds (4001--4003), each paired across CPU and CUDA, produce 18 cold native
process launches. Order is randomized with a fixed seed. Check every
computed result exactly and compare paired digests.

For each backend and cell, record monotonic wall time around the entire
native process, sum the measured compute and explicit transfer times,
and assign the nonnegative remainder to overhead. The three medians of
these components, rounded to microseconds, define the profile. The sum
of medians may differ from the median of wall times. CUDA events and
host wall time occupy different clock domains; this residual is an
operational accounting approximation, not an independent overhead timer.

Evaluate on held-out seeds 5001--5003, submitting one task at a time
under three policies: auto, explicit CPU, explicit CUDA (27 measured
tasks). Randomize policy order within each seed/cell. Start both dedicated
workers with one slot each and the same authenticated coordinator and WAL
settings; confirm idle selection against the profile and verify every
output digest against a separate CPU reference. Measure client-observed
time from before SUBMIT to receipt of the first terminal QUERY result,
including CLI process creation, authentication, polling (minimum 1.05 s between identical queries to respect the
existing second-granularity authenticated replay protection), durable dispatch, worker execution and completion detection.
Record full per-task and worker per-repeat records incrementally, and per-cell medians. No causal speedup or
statistical significance is claimed from three pairs per cell.

The profile is machine-specific, and elapsed time from isolated runs
need not predict the distributed runtime's control-plane delay. This
pilot does not test queueing under concurrent offered load, multi-worker
calibration, online adaptation, GPU memory admission, device failure
during auto execution, or cross-host placement. A startup probe is not
device attestation or continuous health checking.
