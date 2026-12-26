# Phase 4C: physical CPU/CUDA burst pilot

Ran in Google Colab on 24 December 2026, Tesla T4 (compute capability 7.5,
15360 MiB, driver 580.82.07, CUDA 13.0.88), Ubuntu GCC 13.3.0.
The source base is public commit `73698314b3e07fd29686b54b1daf34a7de79abcb`;
the manifest in each directory records the exact applied diff and modified
source file hashes. Both protocols use native CPU and native CUDA, with
authenticated loopback workers, not synthetic GPU timing.

- [Initial protocol](initial/run-status.json): all 144 task outputs and
  1,632 repeat records passed correctness, but the independent occupancy
  check failed for all 12 bursts. The original failed run is retained,
  along with the subsequently replayed audit (concurrency gate false).
- [Revised protocol](repeat/run-status.json): all 12 bursts passed
  independent replay and occupied-slot overlap checks. 144 successful
  authenticated jobs, 4,704 verified repeat records, 18 cold calibration
  launches, 72 online updates and 9 residual-margin dispatches.
  The physical make target also exited successfully.

## Revised results

| Policy | CPU/CUDA jobs | Median span (s) | Median P50 (s) | Median P95/P99 (s) | Median jobs/s | Median overlap (ms) | Updates | Margin dispatches |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| idle-static | 21/15 | 8.383 | 4.540 | 8.340 | 1.431 | 55.376 | 0 | 0 |
| static-eft | 24/12 | 8.267 | 4.058 | 8.217 | 1.452 | 85.998 | 0 | 0 |
| adaptive-eft | 24/12 | 8.308 | 4.044 | 8.262 | 1.444 | 22.427 | 36 | 0 |
| confidence-eft | 24/12 | 8.337 | 4.163 | 8.286 | 1.439 | 102.388 | 36 | 9 |

Medians across three paired 12-job bursts; P95 and P99 are both the
maximum per burst. Occupied-slot overlap was positive in every burst,
ranging from 12.977 ms to 3459.580 ms. This is coordinator-observed
dispatch-to-result overlap, **not** GPU kernel concurrency or GPU
utilization. Observed overlap ranges in milliseconds (min--max) are
41.864--3459.580 (idle-static), 14.230--117.649 (static EFT),
12.977--141.249 (adaptive EFT), and 47.692--195.479 (confidence EFT).
The three paired bursts and paced dispatch do not establish a reliable
performance ranking or equivalence. The idle-static burst at seed 6101
had span 11.451 s, illustrating substantial within-policy variation.
Paired P95 changes relative to static EFT (positive is worse):

| Policy | Seed 6101 | Seed 6102 | Seed 6103 | Median paired change |
|---|---:|---:|---:|---:|
| idle-static | +38.80% | -0.40% | +1.65% | +1.65% |
| adaptive-eft | +0.35% | -0.66% | +0.85% | +0.35% |
| confidence-eft | +0.68% | +0.26% | +0.99% | +0.68% |

The revised protocol is an exploratory follow-up after the initial
failure (longer heavy tasks and 1.05 s polling); the two timing sets
are not pooled. There is no induced drift, statistical significance
claim, or multi-node scalability claim. See [methodology](../../workloads/adaptive-placement.md).
Coordinator-observed results exclude final WAL result-batch fsync/ACK;
the legacy client query interval is not included.

## Independently verify

From the repository root:

```sh
python3 research/workloads/verify_concurrent_evidence.py research/results/phase4c/initial/phase4c-native --first-pilot
python3 research/workloads/verify_concurrent_evidence.py research/results/phase4c/repeat/phase4c-native
```

Original Colab archives SHA-256:
- initial: `83a1bb0d822aabbf62cf7882d8ef6633a04310c25a4fc35f370e15f68a6df89f`
- revised: `3b3d6588228f3ec5fc3bafcd34aa94146675a9baf22502bc1418503d2f0c334a`

Raw native datasets are byte-identical to Colab output. The two compiler
version logs have a trailing blank line removed for Git whitespace checks.
The initial verified summary is a post-run independent audit, not a
claim that the originally failed concurrency gate passed.

## Regression checks

The full CPU-side `make -j4 test` suite passed locally on the same
runtime source, including HA configuration, WAL/crash recovery, scheduler
order, simulation, routing, and workload correctness.
The existing unused `test_status` function warning in
`tests/ha_protocol_test.c` remains; a configuration permission warning
is emitted by the existing configuration test. The revised local
authenticated CPU-only adaptive smoke and the Colab focused tests also
passed. The focused checks are recorded in each Colab log.
