# Phase 3A: native executable workload pilot

**CPU: executed and verified. CUDA: source implemented, not compiled or executed.** No NVIDIA GPU or nvcc is present in the evaluation workspace; the actual CPU results must not be called GPU benchmarks.

Host: Linux x86-64 execution environment reporting AMD EPYC 9V74 80-Core Processor; 9 reported logical CPUs and 9 affinity CPUs. One serial CPU thread. Compiler GCC 14.2.0, -O3; process-level pilot under uncontrolled shared-host conditions. No CPU frequency or cache-state control. This is not a native laptop or NVIDIA accelerator measurement.

270 verified measured repetitions, 27 processes, 9 workload/size cells; seeds 3001–3003; 2 warmups and 10 measured repetitions per process. Median of the three process medians and their min/max, all in microseconds. Warmups, input/reference generation, verification, host allocation and process startup are not timed. Absolute timing for sub-microsecond workloads is especially sensitive to clock/measurement overhead.

| Workload | Vector length / matrix dimension | Median total (µs) | Min–max process medians (µs) |
|---|---:|---:|---:|
| vadd | 1,024 | 0.116 | 0.100–0.130 |
| vadd | 65,536 | 9.649 | 9.524–10.621 |
| vadd | 1,048,576 | 408.396 | 402.171–432.487 |
| reduce | 1,024 | 0.120 | 0.120–0.120 |
| reduce | 65,536 | 5.959 | 5.949–5.959 |
| reduce | 1,048,576 | 104.332 | 95.098–142.930 |
| matmul | 32 | 5.929 | 5.923–5.939 |
| matmul | 128 | 432.763 | 413.238–495.447 |
| matmul | 256 | 3676.807 | 3531.223–3694.532 |

[Raw native samples](raw.jsonl) · [summary](summary.json) · [manifest](manifest.json).

Raw SHA-256: `20ecd98c91c9897fed5d496a09032f5ae6cb853da8f9ff8dfc4a0f11972eeb77`. A repeat pilot reproduced every workload/size/seed/repetition output digest; time measurements are not expected to be bit-identical.

## IDR worker execution

Separate loopback smoke test submitted all three named workloads before any worker was started. All three subsequently returned completed state, exit code 0 and a verified numerical digest matching the standalone CPU command. This tests existing durable-queue submission and process execution, not GPU-aware placement or a failure/recovery scenario. See [runtime smoke evidence](runtime-smoke.json).

## Validation and limits

- Strict -Werror CPU build and known-answer tests passed; malformed CLI, odd sizes, corruption detection, deterministic digests and explicit unavailable CUDA error passed.
- ASan/UBSan native CPU tests passed (leak detection disabled in this execution environment).
- Existing coordinator/worker build and workload integration smoke passed. The full preexisting runtime regression suite was not rerun for Phase 3A; production scheduler and protocol source are unchanged.
- CUDA launch, transfer, kernel and copy-back code is present, but neither CUDA compilation nor hardware correctness/performance is verified. No GPU data files or GPU speedups are produced.
- A single serial C CPU implementation is a reference engineering baseline, not a tuned multicore or vendor BLAS comparison.

See [protocol](../../workloads/protocol.md) and [workload instructions](../../workloads/README.md) for exact design and reproduction.
