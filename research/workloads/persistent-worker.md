# Phase 4F: bounded persistent CUDA worker

## Operator configuration

```sh
make -j2 all workloads workloads-cuda CUDA_ARCH=-arch=native
export IDR_CUDA_WORKLOAD_BINARY="$(pwd)/build/idr-workload-cuda"
export IDR_CUDA_MEMORY_BUDGET_BYTES=16777216
export IDR_CUDA_PERSISTENT=1
./build/worker_agent 2
```

Set the usual coordinator address, secrets and allowed command paths as in
[CUDA routing](routing.md). Persistent mode is explicitly opt-in; unset
or set the flag to `0` for the existing one-shot worker. A positive GPU
memory budget is mandatory. CPU-only builds continue to work. Persistent
mode refuses task sandbox, rlimit, seccomp and cgroup settings and the
legacy start-failure test hook rather than silently bypassing them.
The helper accepts only the named workload contract and is not a sandbox
for untrusted executables. The path remains an operator-trusted executable.

## Lifecycle and failure model

- On startup the dedicated worker forks/execs the trusted CUDA binary with
  `--serve-v1`; the agent itself never initializes CUDA. The service
  initializes its CUDA context and reports the effective memory cap before
  registration. The existing `CUDA_MEM_V1` capability and one-slot
  coordinator admission/epoch fencing are unchanged.
- The agent and service communicate through a private Linux Unix-domain
  `SOCK_SEQPACKET` socket. Datagrams are bounded to 255 bytes and strictly
  parsed; truncation, embedded NULs and malformed fields fail closed.
  `READY_V1|budget`, `RUN_V1|id|epoch|kind|size|seed|warmups|repeats` and
  `DONE_V1|id|epoch|code` carry only the supported workload contract.
  stdout is a separate diagnostics/results stream, not the control channel.
- After the durable task accept, the service creates fresh host inputs
  and reference for each request. A single cached shape owns device buffers
  and CUDA events; same-shape tasks reuse them, shape transitions free the
  old allocation before acquiring the new one, subject to the original
  free-memory guard. The cache does not retain user inputs as an API;
  every run overwrites its device inputs and verifies its output. Repeats
  and warmups follow the original workload semantics. It uses the serial
  CUDA path, not the Phase 4E dual-stream microbatch API.
- The agent polls the service independently of CUDA execution and retains
  the one occupied slot until the coordinator acknowledges the fenced
  terminal result. A fresh reporting child uses the existing authenticated
  result channel; no CUDA context is ever inherited by a fork.
- A wrong task ID/epoch, malformed response, service exit or expired
  monotonic task deadline fails the accepted task; timeout reports
  TIMED_OUT. The agent kills and reaps the old service before starting a
  new one. It does not silently replay or migrate the accepted task.
  On failed replacement startup, reduced advertised capacity, or
  uncertain result acknowledgement, the worker stops rather than
  continuing with stale state. The service receives Linux parent-death
  SIGKILL; normal worker termination does not guarantee a graceful CUDA
  teardown. Idle host inputs are freed, while one bounded device allocation
  stays resident between tasks.
- The coordinator still leases one logical slot and reserves only the
  currently assigned task's payload. Cached allocation stays resident
  outside that logical reservation, so one dedicated agent per isolated
  GPU is still the required operating model. No cross-process VRAM
  isolation, hard real-time cancellation, device reset, external memory
  contention tolerance, general arbitrary-code sandbox, distributed
  exactly-once execution or HA recovery guarantee is claimed. Network
  calls and kernel process teardown may delay timeout observation.

## Fixed experiment

```sh
make test-persistent-protocol test-persistent-runtime
make test-persistent-native CUDA_ARCH=-arch=native
```

The first two targets require no GPU. The control fixture is deliberately
mock-only, tests malformed epoch handling and recovery, and never reports
CUDA output/performance. The physical target creates fresh authenticated
coordinator/worker pairs on loopback. A fixed 16 MiB payload cap and
1.05 s agent poll interval are identical for both worker modes. The latter
avoids the existing same-second signed response replay issue; it also
dominates queue latency and limits achievable throughput. This is not a
saturation benchmark or a maximum GPU service rate.

Five paired seeds (9101--9105), alternating the mode order, each submit
nine jobs (three consecutive jobs of each shape: vector 262,144,
reduction 1,048,576, matrix 256). Every job uses a distinct deterministic
seed, one measured repeat, no warmup. Queue in submission order, no
additional priority or automatic placement. The benchmark starts after
registration, measuring span from first submission to observing all nine
terminal log events; a secondary measure adds startup to the span.
Coordinator monotonic task metrics supply dispatch-to-result time and
queue-inclusive latency (rounded to milliseconds, excluding final
result-batch fsync/ACK). A terminal client query checks every result.
Compute the median of the five paired baseline/persistent ratios for
span, median per-trial dispatch latency, nearest-rank P95 end-to-end and
startup-inclusive span. With nine jobs P95 is the maximum. Report the
range, retain regressions and do not interpret jobs within a trial as
independent replicas. CPU digest references run separately.

Dedicated fault trial: suspend the service before submission, kill it
after dispatch or allow the two-second execution deadline to expire.
Verify the failed/timed-out result, PID replacement and the following
verified job. An explicitly oversized workload remains queued. Separate
direct service tests cover an exact 3,084-byte budget, reuse at that cap,
an over-budget request, malformed packet, and full Compute Sanitizer
memcheck including shape transitions on odd-size inputs. Instrumented
runs are excluded from performance metrics. The offline verifier checks
actual native output digests, task/epoch identities, cache reuse, GPU
reservation lifecycle and the paired benchmark matrix before aggregating.
