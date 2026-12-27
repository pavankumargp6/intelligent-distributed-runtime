# Phase 5C — complete native paired placement evaluation

**2026-12-27 · Tesla T4 · CUDA 13.0 · NVIDIA driver 580.82.07.**
All 280 planned cells completed in a fresh Google Colab run, without
appending the Phase 5B prefix. Native build and focused cost/adaptation,
GPU-memory and CUDA workload tests passed. In Colab, the independent
raw-archive verifier accepted the entire holdout and the pinned analysis
program completed its default (complete-only) gate. The raw archive was recovered byte-for-byte from Colab, independently
replayed locally, and the transferred compact bundle rechecked. The
primary statistics and all 240 policy-minus-first-fit pairs are
reproducible from the archived data; no original native measurements
were generated locally.

## Audit totals

| | Calibration/warmup (separate) | Held-out evaluation |
|---|---:|---:|
| Tasks | 36 | 16,800 |
| CPU tasks | 18 | 11,828 |
| CUDA tasks | 18 | 4,972 |
| Repeat digest checks | 432 | 201,600 |
| Candidate-ranking scans replayed | 54 | 1,681,469 |

280 attempted, 280 passed, 0 failed, 0 unattempted; 20 seeds
15101–15120, two regimes, seven policies, 60 tasks per cell. No pilot
or earlier prefix is included. The raw verifier reconstructs rankings
from logged eligible sets, not excluded-worker eligibility or lease state.

## Primary result

Static EFT minus first-fit, per-trace mean coordinator arrival-to-terminal
latency. Positive favors first-fit. Twenty paired traces in each regime;
20,000 trace-level bootstrap draws, seeds 5001/5002, nominal 95% intervals.

| Regime | Mean (ms) | Median (ms) | Range (ms) | Nominal 95% interval (ms) | Negative / zero / positive |
|---|---:|---:|---:|---:|---:|
| Burst | +149.156 | +145.803 | −970.773 to +1207.728 | −78.129 to +373.623 | 6 / 0 / 14 |
| Paced | +156.009 | +31.368 | −1000.061 to +1437.224 | −111.331 to +437.504 | 7 / 0 / 13 |

Neither interval excludes zero. Do not infer equivalence, universal
first-fit superiority, or a GPU advantage. The earlier single-seed
prefix had a different calibration/host session and suggested a
benefit; retaining the fresh full matrix prevents selecting only
favorable trials. This comparison is for one host and one-shot CUDA
processes, not the persistent/two-stream paths.

## Exploratory context

Mean of per-cell mean latencies (ms), not pooled inferential results;
CUDA task counts are out of 1,200 per policy/regime. The scanner timing
below is the median of 20 per-cell medians, in microseconds.

| Policy | Burst latency | Paced latency | Burst CUDA count | Paced CUDA count | Burst scan | Paced scan |
|---|---:|---:|---:|---:|---:|---:|
| first-fit | 1763.639 | 1348.852 | 213 | 209 | 3.344 | 3.311 |
| sampled-least-occupied | 1876.160 | 1584.509 | 223 | 223 | 4.507 | 4.574 |
| compute-only | 4885.058 | 4729.982 | 518 | 540 | 4.236 | 4.323 |
| static-eft | 1912.796 | 1504.861 | 198 | 191 | 4.561 | 4.557 |
| adaptive-eft | 1983.918 | 1448.340 | 140 | 117 | 4.627 | 4.571 |
| forced-cpu | 1736.437 | 1078.487 | 0 | 0 | 3.348 | 3.250 |
| forced-cuda | 10319.767 | 9701.349 | 1200 | 1200 | 3.273 | 3.353 |

Across all cells the per-cell median scoped scan time ranges from
3.020 to 4.916 µs. It includes candidate feasibility, ranking and
trace snapshots, not the entire scheduler, logging, queue traversal
outside the scan, reservation, WAL or network. Tracing may perturb the
end-to-end measurements. The control results motivate studying process
startup and workload mix, not attributing differences to a single cause.
No per-task client terminal-discovery latency was measured.

## Evidence and reproducibility

- Native collection checkout: `da43584`, tree
  `92aa2caf0544e62ad0044b0f7c981d809bed8f01`.
- Analysis checkout: `aab9619`, tree
  `84a04903d7d3e35a2dc9dae2852801c696c99ecb`.
- `analysis.json`: original Colab analysis output including raw archive,
  profile, manifest, binary and runner SHA-256 fingerprints and exact
  audit/primary statistics.
- `cells.csv`: all 280 rows in frozen execution order. `pairs.csv`:
  240 paired rows, all six nonbaseline policies against first-fit,
  separately by seed and regime. Both are unchanged extracts from the
  compact archive (53,116 bytes, SHA-256
  `b0ae013609867018ea6228a07e131c29b599d032c88e52c0389fdb7339d93f7c`).
- The complete raw archive `idr-phase5b-full-evidence.zip` (41,719,908
  bytes, SHA-256
  `d83decb6999ceb12833c55e74553593c2a1ebbb2377e4032097e2f5d1578f353`)
  was generated, checksummed and independently replayed on Colab.
  The ordinary browser download timed out; the unchanged original was
  subsequently recovered in individually checksummed chunks, with the
  complete SHA-256 matching exactly. The local independent raw verifier
  reproduced all audit totals (`verified-summary.json`), and local
  full analysis regenerated `analysis.json`, `cells.csv` and
  `pairs.csv` byte-for-byte.
  No synthetic fallback, second run, or archive merging was used.
- Reproduce the raw-file replay and full analysis from the repository root:

  ```sh
  python3 research/workloads/phase5b_verify.py research/results/phase5c/idr-phase5b-full-evidence.zip
  python3 research/workloads/phase5c_analysis.py research/results/phase5c/idr-phase5b-full-evidence.zip --output build/phase5c-replay
  cmp build/phase5c-replay/cells.csv research/results/phase5c/cells.csv
  cmp build/phase5c-replay/pairs.csv research/results/phase5c/pairs.csv
  cmp build/phase5c-replay/analysis.json research/results/phase5c/analysis.json
  (cd research/results/phase5c && sha256sum -c SHA256SUMS)
  ```

  The archive is about 40 MiB compressed and about 643 MiB extracted;
  allow sufficient scratch space. Use a fresh output directory.

- Recheck the compact bundle from the project root:
  `python3 research/workloads/verify_phase5c_summary.py research/results/phase5c`.
  Run `make test-phase5c` for analysis regressions. To reexecute the
  complete study or replay the raw archive, use the
  [frozen protocol](../../workloads/phase5c-analysis.md).
