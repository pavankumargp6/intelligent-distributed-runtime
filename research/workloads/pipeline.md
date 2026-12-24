# Phase 4E: process-local CUDA microbatch execution

This experiment compares four modes on the same named fixed-shape workloads
using the exact shared kernels from the existing native CUDA backend.
The new executable is opt-in; it is **not** a new coordinator capability,
a long-lived cross-request daemon, or a change to the Phase 4D single-slot
worker contract. The existing CPU-only build remains unchanged.

## Execution modes

| Mode | Device buffers | Host buffers | Scheduling |
| --- | --- | --- | --- |
| fresh | allocate/free per job | pageable | synchronous, one job |
| serial | reuse one slot | pageable | synchronous, one job |
| pinned1 | reuse one slot | pinned staging | one nonblocking stream |
| pinned2 | reuse two slots | pinned staging | round-robin two nonblocking streams |

All four modes initialize the CUDA runtime once before measurement, and use
the same independent input generator and CPU output oracle. Fresh models
per-job allocation/free and repeated device admission in a warm process,
**not** cold process startup. Each pinned slot owns distinct device input,
output and scratch, page-locked staging buffers, a stream and four timing
events. It is not reused until stream completion and output collection.
The host stages inputs from pageable arrays and copies results back into
the original job's output; all these copies count toward batch wall time.
Asynchronous H2D, kernel launches and D2H are ordered within a stream;
different slots can be in flight concurrently. All CUDA errors abort;
there is no fallback or successful partial batch output. On teardown the
stream is synchronized before buffers are freed.

## Memory accounting

Compute the Phase 4D device payload requirement for the shape; multiply
by one or two slots **before** allocating. The same free-memory snapshot
and 64 MiB guard cap the operator budget, subject to the existing race
with external allocations. Pinned bytes cover inputs and output (not
device reduction scratch). The host batch's pageable input, output and
reference allocations are bounded by 512 MiB before generation.
Pinned allocation can fail, even when device admission succeeds.
Explicitly report device payload and pinned bytes; this is not a
GPU-wide reservation or host-pinned-memory quota mechanism.

## Fixed pilot design

- GPU device zero, native CUDA, default context, same physical Colab host.
- Four cells: vadd 262,144 and 1,048,576 elements; reduce 1,048,576 elements;
  matmul dimension 256. Seeds 8101--8105; base seed = seed * 100.
- For every cell and seed, each mode launches a fresh process with two
  warmups and eight measured **distinct** jobs. Job input seed increases
  by one. The deterministic mode order is shuffled per cell and seed.
- 80 benchmark batches, 640 measured jobs, 20 independent paired cell/seed
  groups (five per cell). Additionally 12 odd-size smoke batches, 36
  verified jobs; a two-slot exact-fit run (three jobs at 6,168 payload
  bytes) and rejection one byte below; six malformed CLI cases.
- Every measured output must match the independently launched native CPU
  reference digest; all warmups and measured outputs additionally undergo
  full element/scalar verification inside the executable.
- The primary metric is eight-job batch wall time measured on the host
  monotonic clock. Includes CUDA API submission, synchronization, staging,
  and per-job allocation/cleanup for fresh. Excludes initial runtime probe,
  input/reference creation, warmups, one-time reusable setup/teardown and
  result verification. Also report paired ratio on wall + reusable
  setup + close (excluding warmups, initial context and process startup).
  This secondary measure does not include all lifecycle costs; no claim of
  whole-worker end-to-end improvement.
- Compare median of per-seed ratios serial wall / mode wall, report min/max,
  not independent per-job confidence intervals. Keep regressions.
- Pinned modes record four CUDA events per job relative to a common
  synchronized device event. Reconstruct the union of intersections of
  one stream's kernel interval and another stream's transfer intervals.
  These are event-delimited intervals that can contain queue/service delay;
  positive overlap is **not** exact hardware utilization or profiler proof
  of simultaneous execution. Never sum overlapping durations as wall time.
- No external load, arbitrary task shapes, multi-GPU work, remote traffic,
  WAL/retry tests specific to the pipeline, cuBLAS baseline, or long-lived
  worker integration in this pilot. Pinned staging may regress due to
  additional CPU copies; concurrent work may contend for bandwidth.

## Reproduction

```sh
make -j2 test-workloads-cuda test-workloads-pipeline CUDA_ARCH=-arch=native
python3 research/workloads/verify_pipeline_evidence.py build/phase4e-native
```

The runner refuses a nonempty evidence directory; preserve prior results
and choose a new directory for independent repeats. It records the exact
binary hashes, physical device data, raw batches, reference digests and
boundary/negative outcomes. The verifier validates the prespecified order,
all job identities, exact memory formulas, stream event order, paired
CPU digest matches, and timing aggregates. A failed gate is not a
successful performance pilot.
