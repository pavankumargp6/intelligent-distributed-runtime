# Phase 4D: GPU payload memory admission

## Contract

Opt in on a dedicated native CUDA worker by setting
`IDR_CUDA_MEMORY_BUDGET_BYTES` to a positive decimal byte count (and
`IDR_CUDA_WORKLOAD_BINARY` to the trusted absolute workload executable).
The native executable probes memory on visible device zero after initializing
the CUDA context. The worker negotiates `CUDA_MEM_V1`, advertising one slot
and the lesser of the operator limit and the probe's free bytes minus a
64 MiB guard. A failed probe or malformed/zero budget fails closed.
Existing `CPU_V1` and `CUDA_V1` registrations remain supported. The latter
does not advertise a coordinator-visible memory budget.

The coordinator computes device payload bytes from the validated named task
shape (never from a client-provided estimate):

| Workload | Required device payload bytes |
| --- | ---: |
| Vector addition, n elements | 12n |
| Matrix multiplication, n by n | 12n² |
| Reduction, n elements | 4n + 8 + 8 min(1024, ceil(n/256)) |

Warmups and repetitions reuse the same allocations. The exact formula
includes reduction scratch and output buffers, not CUDA context/allocator
metadata or host memory. The compatibility filter excludes oversized
requests before ranking for both scheduling paths and all four auto
policies. An automatic request may use an eligible CPU worker; an explicit
CUDA request remains queued if no compatible worker can fit it. Single-slot
reservation records the requested bytes and releases them with the existing
worker/task lifecycle. Capability, reservation and release events permit
offline reconciliation. The original command and args remain in the WAL;
there is no new persistent-memory format.

Immediately before allocation, the CUDA executable checks current free
memory and the same guard and configured limit. It rejects insufficient
budget with an error rather than silently executing on CPU. This is a
best-effort check, not an atomic allocation guarantee: competing processes
can allocate after the query. No GPU-wide accounting, persistent sharing,
multi-slot worker, multi-GPU, MIG, dynamic refresh, or allocator overhead
bound is provided. Operators must assign a single dedicated worker per GPU;
the worker-supplied registration snapshot is not hardware attestation.
The 64 MiB guard is a heuristic, not a proven sufficient reserve.

## Fixed physical acceptance pilot

Run on a host with a real NVIDIA GPU, CUDA toolkit, and native backend:

```sh
make -j2 test-gpu-memory test-workloads test-workloads-cuda CUDA_ARCH=-arch=native
make -j2 test-gpu-memory-native CUDA_ARCH=-arch=native
python3 research/workloads/verify_gpu_memory_evidence.py build/phase4d-native
```

The harness tests each of the three kernel families at one byte below and
exactly at the required payload threshold; rejection must return exit 3 and
no successful workload records, and an exact fit must match the CPU digest.
Use three fresh loopback coordinator trials, seeds 7101--7103, each with a
CPU worker and CUDA worker configured at 12,288 bytes. Queue a high-priority
explicit 4,096-element vector add (49,152 bytes). Submit an auto
2,048-element add (24,576 bytes) and require CPU fallback, then auto
1,024-element add (12,288 bytes) and explicit small reduction, matrix
multiplication, and vector addition on CUDA. Re-register the CUDA worker
at 65,536 bytes and require completion of the formerly queued job.
Every job has two checked repeats; compare every digest with an independently
launched CPU reference. Require 3 queue transitions, 3 CPU fallbacks,
15 CUDA jobs, and 15 exact reserve/release pairs. The profile deliberately
favors GPU using synthetic costs so the test isolates feasibility, not
predictive accuracy. Actual task outputs are native.

The independent verifier reconstructs reservations, capability changes,
payload bytes and matched output records. Record all executed command
outcomes and physical device metadata. No artificial memory exhaustion is
induced; low budgets are deliberate logical limits. This is a functional
pilot, not a speedup, memory-pressure, failure-recovery, or saturation study.
