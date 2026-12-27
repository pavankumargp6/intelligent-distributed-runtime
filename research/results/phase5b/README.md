# Phase 5B — native placement pilot and held-out prefix

**Historical status: native feasibility and replay passed; this held-out study is an incomplete prefix.**
The subsequent fresh full 280-cell run is documented in [Phase 5C](../phase5c/README.md); the two runs are not pooled.
The physical Google Colab Tesla T4 execution was performed on 2026-12-26,
with NVIDIA driver 580.82.07 and CUDA 13.0. Base commit
`22eaf7e065575edd6f275f6240371876b9f2b02b`, base tree
`7281dcd2d920041f1748afe5efa9af137e630969`; the runtime and experiment
changes applied to this base were tested as a binary diff with SHA-256
`83e7af07212630ed68d70f9ba4839bfc9d05fb51057ed2d1dc7c7b79d19f2cf7`.
Documentation, offline verification and the synthetic benchmark were
added after starting the native run; no runtime/harness code changed
after that native run was launched.

## Evidence

`idr-phase5b-holdout-prefix.zip` is the original Colab archive, containing
the pilot, held-out prefix, both calibrations, frozen manifests,
per-cell native measurements, worker repeat digests, client admission
times, scoped decision traces, status files, GPU metadata and build/test
logs. SHA-256:
`cfbee6bdcc7365bd8d8be9446e462b444615cdacbb9f8f69c30cdf9abf4f4bbe`.
Its predecessor pilot-only archive had SHA-256
`9713b971f53fb7868a482f0c49e0617cd658be42c8192d8741c1b2f3216a611a`.
Both transferred archives were independently checksummed and replayed.
`verified-summary.json` is the offline audit of the full prefix archive;
`pilot-verified.json` is the audit of the earlier pilot-only archive.

- Colab: native build, cost/adaptation and memory admission units, CUDA
  CLI smoke, 14/14 instrumented pilot cells (84 tasks, 1,008 repeat
  verifications, 916 candidate scans), two disabled-trace pilot cells
  (12 tasks and 144 repeat verifications).
- Colab held-out: 14/280 cells attempted and all 14 passed for seed
  15101, covering both regimes and all seven policies. 840 tasks:
  581 CPU and 259 CUDA; 10,080 repeat verifications; 87,467 candidate
  scans. Exactly 266 unattempted cells remain in the frozen manifest.
  Each study used 36 calibration/warmup tasks separately (432 repeat
  verifications per study).
- Local (no CUDA): `make test` passed, build had no compiler warnings,
  and the CPU-only fixture passed 12/12 cells (72 tasks). The separate
  synthetic C benchmark's 2,000 samples per worker count are summarized
  in `synthetic-worker-pull.csv` (host-local, not a T4-host result).
- No experiment was stopped based on a favorable result. The Colab
  invocation fixed the prefix at 14 cells before held-out evaluation.
  Full 280-cell execution is outstanding; neither a paired interval nor
  evidence of general policy superiority can be inferred from one seed.

## Descriptive prefix values

See `heldout-prefix.csv` for each cell. At seed 15101, mean coordinator
arrival-to-terminal latency was 2,579.5 ms for burst first-fit versus
1,727.5 ms for static EFT, and 1,963.4 versus 1,336.3 ms for paced.
These are single-trace observations, not speedup estimates over a
population. The forced-CPU controls were 1,766.0 and 1,152.6 ms,
respectively, and the paced control was faster than static EFT.
The one-shot CUDA process setup/residual is substantial in this
configuration; this comparison does not measure persistent GPU service
or concurrent streams. The pre-holdout pilot and disabled-trace checks
are not pooled with held-out results.

Median instrumented per-task scan times across the 14 cells ranged from
3,274 ns to 4,757.5 ns; this includes trace snapshot overhead and excludes
queue traversal outside each scan, logging, reservation, WAL and network.
The sampled process CPU ticks have coarse resolution. The C benchmark
reports the different, broader single-task worker-pull scope, with an
empty monotonic clock pair on the local host; it is not a native
instrumentation correction. Validation checks reported eligible sets and
ranking, not independent eligibility or lease/epoch reconstruction.
