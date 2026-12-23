# Phase 3B — physical CUDA pilot

Executed the Phase 3A source at public commit `3acccacf93fea5de30833b650354407845d62116`
on a Google Colab Tesla T4 (compute capability 7.5; driver 580.82.07;
CUDA 13.0, nvcc 13.0.88). Same-host serial C baseline: Intel Xeon 2 GHz,
2 reported logical CPUs, GCC 13.3.0, -O3. See both manifests for full
environment and source/binary checksums. The notebook was run once and its
archive recovered unchanged (SHA-256
`95aed2a5bc24b3bd8ed9e22aef76b91e5ccc214953a39a7705d3995b09dd8582`).
The raw data is committed here; the original archive was retained separately.

CPU and CUDA build and smoke tests passed, all 270 paired output digests
matched, and Compute Sanitizer memcheck found zero errors in three odd-size
cases. Each backend has 27 process launches and 270 verified repetitions.
The matrix is identical to the Phase 3A protocol. The GPU was not simulated.

The table reports median of process medians of host total per-repeat time
(including host/device copies) and the median of the three seed-paired
CPU/CUDA ratios, which need not equal the ratio of aggregate medians.

| Workload | Size | CPU us | CUDA us | Paired CPU/CUDA |
| --- | ---: | ---: | ---: | ---: |
| vadd | 1,024 | 0.226 | 37.294 | 0.005x |
| vadd | 65,536 | 19.235 | 269.803 | 0.075x |
| vadd | 1,048,576 | 737.365 | 2612.454 | 0.278x |
| reduce | 1,024 | 0.202 | 33.599 | 0.006x |
| reduce | 65,536 | 12.533 | 107.521 | 0.113x |
| reduce | 1,048,576 | 226.130 | 963.419 | 0.230x |
| matmul | 32 | 11.024 | 37.630 | 0.293x |
| matmul | 128 | 689.461 | 111.867 | 6.151x |
| matmul | 256 | 5021.496 | 297.203 | 16.896x |

All vector add and reduction cells favor CPU. Matrix multiply favors CUDA at
128 and 256, not 32. This is evidence that device preference depends on the
workload and size, not proof of a scheduling policy's performance.

Reproduce on a CUDA-equipped host using the pinned commit and instructions
in [workload protocol](../../workloads/protocol.md):
```sh
make test-workloads
make test-workloads-cuda CUDA_ARCH=-arch=native
python3 research/workloads/benchmark.py --backend cpu --output build/phase3b-cpu
python3 research/workloads/benchmark.py --backend cuda --binary build/idr-workload-cuda     --cpu-reference build/idr-workload --output build/phase3b-cuda
```
The notebook additionally runs memcheck on odd inputs and validates complete
matrices, digests, raw hashes and source/binary provenance. CPU and CUDA
measurements were sequential, not order-randomized. One shared host, one GPU,
three process medians per cell, serial CPU comparison, no confirmatory
intervals or hardware scaling claims. Allocation/context initialization,
input/reference generation, verification and process startup are excluded
from total time. This is not distributed IDR throughput or wall-clock task
completion. No optimized CPU library or GPU library comparison was attempted.
