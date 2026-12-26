# Phase 5A — native feasibility gate (console evidence)

A physical Tesla T4 Colab run on 2026-12-26 completed the pre-holdout
gate with 60 successful first-attempt tasks, 12 per policy. The harness
required terminal queries, matching CPU-reference digests across all
12 repeats per native task (720 checks), and matching event dispatch
and one-shot result counts. It also required successful execution on
both devices. The recorded console output is transcribed below; the
raw archive was lost when the temporary Colab runtime was replaced,
so these results have not been independently replayed and must not
be used for performance comparison or statistical inference.

| Policy | CPU assignments | CUDA assignments | Verified tasks |
|---|---:|---:|---:|
| Compute-only | 6 | 6 | 12 |
| Adaptive EFT | 9 | 3 | 12 |
| Static EFT | 9 | 3 | 12 |
| Sampled least-occupied | 9 | 3 | 12 |
| First-fit | 9 | 3 | 12 |
| Total | 42 | 18 | 60 |

Separate local CPU-only fixture: 30 tasks passed (six per policy),
with a synthetic cost profile and a real CPU worker only.
Focused scheduler and GPU memory unit tests passed locally and on
Colab; CPU and CUDA binaries compiled successfully on Colab.

## Provenance

- Public base: `4f90d6a5433643134cf111df647e31ad67080040`
- Tested staged code diff SHA-256: `f5f0bf41aa7c8aac966751f74f0983d78a8571d82ae17c6fefe98f3acb19666f`
- GPU: Tesla T4, 15360 MiB, driver 580.82.07, CUDA 13.0
- Compiler: nvcc V13.0.88
- Protocol: phase5a-feasibility-v1; trace seed 14901
- CPU binary SHA-256: `c76905638986cb5bc12cba99531ee4c290e47b9dbd983406c234d71d0048e563`
- CUDA binary SHA-256: `5fb45a0c33ce39f26abc5ad87275ef7790b6c5f131cbc78ef1934aa4c3b44531`
- Calibration profile SHA-256: `408776a43459047198c5b5e0c244c0b470ec804b1868f4e207b61b5457f0c466`
- Original archive SHA-256 as printed by the notebook:
  `51c64f726310affe2a9b18089a523c6fff2c8932e00c13bdbeb6822cfeff1f9c`
  (archive unavailable, digest not independently compared).
- Colab notebook cell 26: `PHASE5A_PASS`.

## Reproduce

Follow the [Phase 5A protocol](../../workloads/phase5a-placement.md).
Run the independent native feasibility gate on a new GPU host and
retain the complete archive before disconnecting. Do not pool pilot
runs with the future held-out evaluation. No latency or superiority
claim is made.
