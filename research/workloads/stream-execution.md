# Phase 4H: bounded concurrent CUDA task service

The opt-in stream service admits up to two independent, explicitly
CUDA-routed tasks per dedicated worker, while preserving coordinator
task and epoch identities. It replaces the Phase 4F shape cache with
one fixed GPU allocation and up to two pinned host slabs. Both the
one-stream and two-stream experimental configurations use the Phase 4G
authenticated event-dispatch path and the same allocation strategy.

## Running

On a supported NVIDIA CUDA host:

```sh
make all workloads workloads-cuda CUDA_ARCH=-arch=native
make test-stream-admission test-stream-runtime
make test-stream-native CUDA_ARCH=-arch=native
python3 research/workloads/verify_stream_evidence.py build/phase4h-native
```

The native experiment launches its own isolated loopback coordinator and
dedicated GPU worker. The mock target never measures GPU performance.
For manual configuration, follow the [event dispatch guide](event-dispatch.md)
with dedicated CUDA registration and the same worker authentication secret,
then set `IDR_CUDA_STREAM_SLOTS=1` or `2` on the worker,
`IDR_CUDA_PERSISTENT=1`, `IDR_AGENT_EVENT_DISPATCH=1`, and
`IDR_CUDA_MEMORY_BUDGET_BYTES=16777216`. The stream mode requires a shared
secret, non-HA coordinator and explicit CUDA routing. The documented
single-slot legacy mode remains the default; automatic placement does
not consider stream-mode workers. The experiment uses GPU device 0.
Specify a single dedicated worker for the device; the budget is a
per-worker arena, not a global device quota.

## Contract

- Coordinator registration advertises CUDA_STREAM_V1, a bounded slot
  count and an aligned memory budget. The scheduler compares the
  requested aligned payload with free bytes and free slots; a large
  currently non-fitting task need not block a smaller one. Each reservation
  is keyed by task ID and released individually on rollback/terminal
  outcome/reaping. CPU and legacy GPU admission remain unchanged.
- The service allocates a GPU arena once (up to 64 MiB) and pinned host
  storage of up to the arena size per slot (up to 128 MiB at two slots).
  Slot 0 and slot 1 use opposite ends of the aligned arena, avoiding
  overlap whenever the sum of live payloads fits. Context, stream, event
  and host verification allocations are outside the payload cap.
- Nonblocking CUDA streams enqueue H2D, kernel and D2H operations with
  per-stream events; the service queries completion and verifies each
  repeat against the CPU reference. Common-origin event intervals describe
  time overlap, not SM utilization or concurrent kernel occupancy.
- A private correlated service protocol identifies slot, task ID and
  execution epoch; duplicate or mismatched completion, loss of service,
  or a deadline invalidates the shared context. The agent drains active
  leases before restarting. The expired task is timed out; collateral
  active jobs fail conservatively. No CPU fallback occurs. A shared
  context is not per-task hardware failure isolation.
- Physical execution and coordinator accounting are independent checks.
  A stopped service is used only for deterministic process-fault
  injection, not as a GPU fault or simulated performance observation.

## Fixed paired physical experiment

Five seeds (9401–9405), with one- and two-slot order alternating per seed.
Each burst submits two vector additions (262,145 elements), two reductions
(524,289 elements) and two square matrix multiplies (256) in that order.
Each task runs 12 measured repeats with no warm-up. Fixed payload arena:
16 MiB. Sixty tasks, 720 measured repeat records and 32 independent CPU
reference jobs including recovery inputs. The experiment includes the
control plane, host verification and asynchronous device execution.
No tuning to favor a positive result, and no polling-versus-event
comparison in this phase.

The acceptance gate requires all benchmark tasks and repeat identities,
matching CPU digests, coordinator and service peak slot occupancy,
per-task and aggregate payload bounds, balanced leases, matching
slot/epoch/PID records, and no unexpected reset. Separate physical fault
tests exercise exact fit (12 MiB plus a 4 MiB aligned payload), blocked
peer recovery, deadline collateral failure, replacement service, and
oversized pending tasks. The mock fixture additionally injects a wrong
epoch. Report each pair, median paired one/two ratios and ranges for
burst span, startup-inclusive span, six-job empirical P95 and per-burst
median dispatch latency. The burst, not the repeat, is the independent
unit. P95 here is the maximum; five pairs do not support population-tail
or scalability inference. Overlap is reported, not required or assumed.

The explicit GPU routing and per-worker cap do not constitute a
multi-GPU scheduler, HA support, production isolation, cross-device
memory pooling, automatic routing or a guarantee of speedup.
