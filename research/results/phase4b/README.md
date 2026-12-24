# Phase 4B — Physical calibrated CPU/CUDA placement pilot

**Passed** on Google Colab, 2026-12-24 UTC, Tesla T4 (compute capability 7.5, 15,360 MiB reported by nvidia-smi), NVIDIA driver 580.82.07, CUDA compiler/runtime 13.0, GCC 13.3.0, two reported host logical CPUs. No simulated GPU was used. The source changes were applied to the exact Phase 4A commit e597f25a60b4d603fc68b2e2101da0053686ca65. The manifest records every changed source file's SHA-256 and the tested source-only diff hash.

The focused suite (scheduler, capability routing, device scoring, authenticated CPU-only and native CUDA routing) exited successfully in Colab. Physical experiment runtime: 72.74 s; full Colab script: 89.86 s. The fixed protocol generated 18 cold native calibration launches (nine matched CPU/CUDA pairs), 27 held-out authenticated loopback jobs (nine matched policy triplets), and 306 verified worker repeat records. All paired digests agreed and all nine auto choices followed the eligible idle minimum-score policy.

| Workload | CPU estimated cold cost (ms) | CUDA estimated cold cost (ms) | Auto choice | Auto client median (ms) | Forced CPU median (ms) | Forced CUDA median (ms) |
|---|---:|---:|---|---:|---:|---:|
| vadd 1,024 × 1 | 1.071 | 279.521 | CPU | 1,057.153 | 1,057.130 | 2,106.885 |
| matmul 256 × 1 | 35.010 | 303.041 | CPU | 1,057.098 | 1,057.175 | 2,109.024 |
| matmul 512 × 32 | 1,620.597 | 760.843 | CUDA | 2,108.685 | 3,157.557 | 2,106.986 |

The large repeated matrix workload's isolated estimated CUDA cost was 2.13× lower than the CPU estimate (ratio of CPU/CUDA costs), while the observed median auto-to-forced-CPU client latency ratio across the three matched seeds was 0.668. In the small cells the observed median paired auto-to-forced-CUDA ratios were 0.502 and 0.501. These are descriptive ratios, not statistically significant speedup estimates. The 1.05 s identical-query interval produces quantized client latencies and can exaggerate differences near polling boundaries; the client times cannot be interpreted as pure scheduler, kernel or execution latency. Both small cells chose CPU; the larger cell chose CUDA. All 27 tasks executed correctly.

An earlier full attempt stopped at a worker output verification failure during the large matrix cell, and an isolated rerun of that cell passed. The precise first failure was not established. Before this complete rerun, the harness enforced the authenticated QUERY replay interval, wrote workload JSON as line-buffered output, and added incremental evidence and strict query-error checks; the original cells, seeds and policy order were retained. No incomplete run is included in these aggregates. The complete run is preserved separately from the diagnostic notebook cells.

## Audit

- `auto-native/calibration.jsonl`, `profile.txt`, `evaluation.jsonl`, `worker_records.jsonl`, `dispatch.log`, `gpu-probe.json`, `summary.json`, and `status.json`: raw experiment data, selected dispatch evidence and summary.
- `auto-native/verified-summary.json`: independent offline validation of exact grids, paired digests, every per-repeat output, reconstructed scores, policy choices and file checksums.
- `manifest.json`, `run-status.json`, tool versions and test logs: source provenance and hardware/test evidence. The GCC version log has an extra terminal blank line removed in the repository; the exported evidence archive retains the original bytes.

Reverify from the repository root:

```sh
python3 research/workloads/verify_auto_evidence.py research/results/phase4b/auto-native
```

Reproduce with the [protocol and build instructions](../../workloads/auto-placement.md). Results are specific to a single host, two dedicated single-slot workers, cold processes, exact workload keys, sequential jobs, and three paired seeds per cell. This is not a queueing, cluster scalability, heterogeneous fault recovery, continuous device health, or online adaptive scheduling experiment.
