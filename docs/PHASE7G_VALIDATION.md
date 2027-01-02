# Phase 7G validation — deadline-aware batching

Candidate runtime patch was applied to the exact development branch base
`82cd5a4d04857f300e50847a2bd5eec7af51de8b` in Google Colab. Its staged
runtime-only tree was `00bc91cc0ead4ff29bf0065bc6217b61c814878c`.
The patch SHA-256 is
`86e87b0c4ecfeb7ac062047f303a19957284a7605e4da41f97c1f6e34de5b84b`.
SHA-256 of the modified runtime, Makefile, version, benchmark and test files
was checked against the local candidate before compiling. Documentation,
Helm and offline-evidence verification were assembled separately after
this run; the native engine remained unchanged. The local source copy
was reconstructed from the preceding verified handoff plus the current
README, with the relevant base files checked against remote Git blob IDs.

## Executed gates

| Scope | Result |
|---|---|
| Full inherited local CPU regression and archived v0.9 research replay | PASS |
| Local inference suites 7D–7G | 25/25 |
| Same local native engine under combined ASan/UBSan (leak detection disabled) | 25/25 |
| Helm chart checks, including new deadline limits | 7/7 |
| Kubernetes 1.32 API server, restricted CPU and CUDA Pod specs, immutable checkpoint rejection | PASS |
| Go operator module verification, vet, race tests, chart parity and real API-server integration | PASS |
| Colab hardware/toolchain/build/inference/benchmark gates | 14/14 |
| Colab CPU inference suites 7D–7G | 25/25 |
| Physical CUDA inference suites 7D–7G | 25/25 |

The Colab GPU was an NVIDIA Tesla T4, driver 580.82.07, CUDA compiler
13.0.88, compute capability 7.5, 15360 MiB reported memory. Tests exercised
native checkpoint outputs and service lifecycle on CPU and CUDA; seven
new scheduler/fault tests use deterministic blocking-engine fixtures rather
than physical device delays, and the new pinned-batching test checks 64
actual native rows per backend. No fresh all-scheduler CUDA replay or
physical GPU Kubernetes allocation was performed. Docker/kind and
container image builds are delegated to the six existing GitHub Actions
jobs on the integration commit; they are not claimed to have passed at
candidate time.

## Fixed-load benchmark

Each of three environments (local CPU, Colab CPU, Colab T4) completed
24 cells and independently verified 3,072 rows, for 72 cells and 9,216
verified results total. Each regime includes six matched traces, not
independent per-request draws. The next table reports medians of cell
P95 latency and throughput, not population-percentile estimates.

| Environment / regime | P95 single (ms) | P95 dynamic (ms) | single rows/s | dynamic rows/s |
|---|---:|---:|---:|---:|
| Local CPU, paced | 0.380 | 2.389 | 1004 | 993 |
| Local CPU, burst | 1.242 | 0.916 | 3498 | 3538 |
| Colab CPU, paced | 0.338 | 2.387 | 1003 | 996 |
| Colab CPU, burst | 2.620 | 1.423 | 3325 | 3457 |
| Colab T4, paced | 0.380 | 2.473 | 1002 | 996 |
| Colab T4, burst | 3.976 | 1.756 | 3209 | 3423 |

On the T4 burst traces the median paired P95(single)/P95(dynamic)
ratio was 2.008 (range 1.139–2.612), while the paced ratio was 0.155
(range 0.130–0.174): batching hurt paced P95 in every pair. Burst
median engine call counts were 128 versus 16. Different collection
settings therefore show a load-dependent trade-off, not a universal
speedup. The offered load limits throughput, which should not be
interpreted as peak GPU serving capacity. Six pairs do not establish
general performance superiority. The benchmark uses a small fixed FP32
fixture, not a trained production model; no kernel-concurrency, GPU
utilization, or HTTP-throughput claim is made.

## Retained evidence

- [Colab archive](evidence/phase7g/colab-evidence.zip): exact runtime
  patch, hardware and compiler reports, every gate log with digest,
  both complete benchmark matrices and gate summary. Retrieved from
  the notebook and independently matched its reported SHA-256
  `79c0c716d5fbe1cb797d7886ae752255a5d370fabd1fa1e73d05c036fb9b3542`.
- [Local benchmark matrix](evidence/phase7g/benchmark-local.json).
- [Local test archive](evidence/phase7g/local-audit.zip): CPU
  regression, sanitizer, Helm, API server and operator logs, and
  machine-readable benchmark output.
- [Manifest](evidence/phase7g/SHA256SUMS).

Run `python3 scripts/verify_phase7g.py` to check archive checksums,
gate exits and per-gate digests, complete paired-cell coverage,
batch accounting, row counts and matrix/log agreement. This checks
the frozen record, not a new hardware run. The original v0.9 release
and unpublished working manuscript remain unchanged.
