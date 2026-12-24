# Phase 4D physical GPU memory-admission pilot

**Result: passed on Google Colab, 2026-12-24.** Tesla T4, driver
580.82.07, 15,360 MiB reported by nvidia-smi, CUDA toolkit 13.0.88,
GCC 13.3.0. Fixed pilot and focused integration tests completed in
64.36 seconds; this elapsed time is for validation, not throughput.

| Acceptance gate | Observed |
| --- | ---: |
| Independently verified loopback trials | 3/3 |
| Authenticated native tasks | 18/18 |
| Native CUDA tasks | 15/15 |
| CPU fallback when GPU payload budget insufficient | 3/3 |
| Explicit CUDA pending-to-fit transition | 3/3 |
| Exact repeat/digest records | 36/36 |
| Reservations/release events | 15/15 pairs |
| One-byte-under-limit rejection | 3/3 |
| Exact-fit native direct runs | 3/3 |

Registration reported a 12,288-byte budget and subsequently a 65,536-byte
budget. The actual observed free device memory was 15,527,116,800 bytes
at each probe; we intentionally used low operator limits, not GPU exhaustion.
No speedup or throughput inference follows from this test; the priors were
synthetic. All tasks, including six direct boundary invocations (three
rejections), used the real CUDA executable or native CPU reference as
appropriate. The tests include prior native CUDA workload correctness,
routing and CPU-only online-policy regressions.

Reproduce and independently replay:

```sh
make -j2 test-gpu-memory test-workloads test-workloads-cuda CUDA_ARCH=-arch=native
make -j2 test-gpu-memory-native CUDA_ARCH=-arch=native
python3 research/workloads/verify_gpu_memory_evidence.py research/results/phase4d/phase4d-native
```

The manifest records the published Phase 4C base commit and hashes of the
20 changed code/test files as executed; all matched the delivered source.
The raw JSONL data and command logs are from Colab. The only normalization
in the repository copy is removal of a trailing blank line in the compiler
version log. The original downloadable ZIP has SHA-256
`0f5632d520640729e17246a20d830631a877657240533a8a13265eba50f9242e`.
Replaying the bundled verifier regenerated the summary byte for byte.

Limitations: one host, one GPU, one dedicated slot, sequential functional
jobs, small logical byte budgets and three trials. No stress of allocator
pressure, GPU-wide isolation, simultaneous GPU jobs, migration, dynamic
free-memory refresh, service-drift performance, or security attestation.
See [protocol](../../workloads/gpu-memory.md).
