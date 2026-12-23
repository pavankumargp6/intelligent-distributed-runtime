# Phase 4A — dedicated CUDA worker routing

This is a functional integration experiment, not a throughput benchmark.
The physical test ran on Google Colab with a Tesla T4, driver 580.82.07,
15360 MiB reported memory. It built the runtime and both workload binaries
from the Phase 3A commit `3acccacf93fea5de30833b650354407845d62116` plus
the Phase 4A code-only diff (SHA-256
`5c0da165380be837d9aed3d2a81f00d7bfbae28098216dca4926487b9c083007`).
The [native routing transcript](native-routing.log) contains compiler
commands, test results, and this diff hash. The code paths in this
commit are the same as in the tested diff; research documentation and
evidence were added separately.

An authenticated coordinator and CPU worker start before a dedicated CUDA
worker. The CPU worker completes a lower-priority reduction while two
higher-priority explicitly CUDA-bound jobs remain pending. After the
CUDA worker probes visible CUDA device 0 and registers its capability,
both jobs complete on worker 2. Their exact output digests match the
CPU reference:

| Workload | Size | Seed | Digest |
| --- | ---: | ---: | --- |
| Matrix multiply | 128 | 3001 | `7800220dd961e814` |
| Vector add | 257 | 3001 | `523f446ec3dd2243` |

The same unit tests check versioned registration, strict validation,
capacity, global and pull scheduling, priority/FIFO and re-registration.
The [CPU-only negative test](cpu-routing.log) independently verifies that
a binary having the reserved CUDA name but lacking a working CUDA probe
cannot register; the GPU jobs remain pending. Neither test interprets
a mock GPU as a physical device.

Reproduce with `make test-cuda-routing test-cuda-routing-runtime` on a
CPU-only host, or `make test-cuda-routing test-cuda-routing-native CUDA_ARCH=-arch=native`
on a host with a compatible toolkit and physical NVIDIA GPU.
See [routing contract](../../workloads/routing.md).

This demonstrates explicit named CUDA task placement on an authenticated
single-host coordinator/worker topology; it does not measure automatic
cost-aware scheduling, multi-host throughput, GPU memory isolation,
multi-agent GPU exclusivity, or GPU-specific crash/recovery behavior.
