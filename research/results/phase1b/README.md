# Phase 1B — exploratory results (simulated only)

Executed 10,800 complete runs (399,600,000 synthetic placements) across four abstract lane configurations, three task counts, five workloads, six policies and 30 matched seeds per cell. No physical GPU, kernel, distributed network, or WAL overhead is measured.

See the [fixed protocol](../../simulator/phase1b-protocol.md). The aggregate JSON contains every cell, all policy metrics, paired differences and marginal confidence intervals. The manifest records source hashes and the raw CSV hash; its output path is normalized to be repository-relative.

## Reproduce

From repository root:

```sh
make test-simulator
python3 research/simulator/sweep.py
python3 research/simulator/plot_sweep.py build/phase1b/summary.json --output build/phase1b/figures
sha256sum build/phase1b/raw.csv
```

The figure command requires Matplotlib. The runner and tests require only C and Python 3. The raw CSV is deliberately not committed; the deterministic source, run manifest, aggregate JSON and vector figures are committed. Recomputed raw SHA-256 should match on environments with identical numeric formatting: `1c7519f5724532840f8aeb69fd1f1117fb9e2dc74ba4237dbbc8cc27e8759e5b`.

## Main comparison

Mean seed-paired percentage change in P95 latency (adaptive minus static EFT divided by static EFT) is negative in 19 of 60 cells and positive in 41. Marginal 95% t intervals lie wholly below zero in 12, wholly above zero in 27, and cross or touch zero in 21. These intervals are descriptive/exploratory and not adjusted for multiple comparisons. Cells share trace prefixes and seeds, so counts are not independent statistical trials.

The largest improvement is -0.66% (4 CPU / 1 GPU lanes, 1,000 transfer-heavy jobs); largest regression is +4.36% (1 CPU / 4 GPU lanes, 100,000 CPU-favored jobs). Across 60 cells, the adaptive policy reduces mean absolute selected-lane wait prediction error in 54; 35 of those 54 nevertheless have increased mean paired P95. Improved prediction alone does not guarantee better placement. This is an association, not a causal attribution: chosen tasks differ between policies.

### 100,000-job cells

| CPU/GPU lanes | Workload | Static P95 (µs) | Adaptive P95 (µs) | Mean paired % change [95% interval] |
|---|---|---:|---:|---:|
| 1/1 | CPU-favored | 165.47 | 171.97 | +3.929% [+3.762, +4.096] |
| 1/1 | GPU-favored | 331.23 | 332.17 | +0.282% [+0.231, +0.332] |
| 1/1 | Transfer-heavy | 9276940.87 | 9277211.10 | +0.003% [-0.014, +0.020] |
| 1/1 | Mixed | 987.93 | 989.60 | +0.169% [+0.074, +0.264] |
| 1/1 | Bursty mixed | 2434.23 | 2438.13 | +0.160% [+0.111, +0.210] |
| 4/1 | CPU-favored | 94.07 | 95.00 | +0.993% [+0.892, +1.094] |
| 4/1 | GPU-favored | 330.97 | 332.17 | +0.363% [+0.308, +0.417] |
| 4/1 | Transfer-heavy | 385.00 | 384.00 | -0.259% [-0.335, -0.183] |
| 4/1 | Mixed | 368.00 | 367.40 | -0.163% [-0.306, -0.021] |
| 4/1 | Bursty mixed | 889.73 | 884.13 | -0.629% [-0.667, -0.592] |
| 1/4 | CPU-favored | 164.57 | 171.73 | +4.355% [+4.233, +4.478] |
| 1/4 | GPU-favored | 122.13 | 123.00 | +0.710% [+0.605, +0.816] |
| 1/4 | Transfer-heavy | 6070.37 | 6090.67 | +0.366% [-0.507, +1.238] |
| 1/4 | Mixed | 815.83 | 821.57 | +0.703% [+0.636, +0.770] |
| 1/4 | Bursty mixed | 1594.40 | 1593.73 | -0.042% [-0.078, -0.005] |
| 2/2 | CPU-favored | 95.00 | 95.77 | +0.807% [+0.638, +0.976] |
| 2/2 | GPU-favored | 129.07 | 129.73 | +0.518% [+0.379, +0.657] |
| 2/2 | Transfer-heavy | 1192.93 | 1205.07 | +1.017% [+0.947, +1.087] |
| 2/2 | Mixed | 377.07 | 377.00 | -0.018% [-0.043, +0.007] |
| 2/2 | Bursty mixed | 1289.50 | 1288.50 | -0.077% [-0.119, -0.036] |

## Figures

- [Adaptive change heatmap](../../paper/figures/phase1b-adaptive-heatmap.pdf) — 100,000 jobs.
- [Mixed-workload scaling](../../paper/figures/phase1b-mixed-scaling.pdf) — six policies across all sizes.

## Interpretation and next experiment

A higher-fidelity queue model does not eliminate estimation uncertainty. In overloaded configurations, absolute tail delay can be dominated by insufficient service capacity. Static and adaptive EFT may select different lanes despite lower average error, and the adaptive model has no exploration. Prioritize controlled ablations of queue model, adaptive compute estimates, alpha, exploration/calibration, and a decision-confidence margin; ensure the confirmatory scenario grid and acceptance criteria are fixed before collecting those results. Do not tune to these seed outcomes and call the result confirmatory.
