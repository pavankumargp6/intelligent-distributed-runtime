# Supplement: Phase 5C design sensitivity and descriptive dispersion

This is a post-study, exploratory planning calculation from the unchanged
Phase 5C compact archives. The primary pre-specified statistic and 20,000-draw
paired bootstrap intervals remain exactly as published. No new experiments,
retuning, or secondary hypothesis tests were performed.

## Sensitivity

Use the 20 static-EFT-minus-first-fit per-trace mean coordinator
latency differences per regime (`../results/phase5c/pairs.csv`;
independently cross-checked against `cells.csv`). Convert microseconds to
milliseconds and compute the sample SD with denominator n−1. For
planning only, assume iid normal paired differences with SD equal to
that sample estimate. For a two-sided paired t test with level alpha,
n−1 degrees of freedom, critical value t_(1−alpha/2,n−1) and
noncentrality |effect| sqrt(n)/SD, power is the sum of the two tail
probabilities of the noncentral t distribution. Solve for power 0.80 at
n=20, or find the smallest integer n attaining power 0.80 for a 150 ms
target. This is an illustrative target, not an originally registered
minimum practical effect.

| Regime | Pairs | Mean difference (ms) | Paired sample SD (ms) | 80% MDE, alpha=.05 (ms) | Pairs for 150 ms, alpha=.05 | Pairs for 150 ms, alpha=.025 |
|---|---:|---:|---:|---:|---:|---:|
| Burst | 20 | +149.156 | 531.414 | 350.968 | 101 | 122 |
| Paced | 20 | +156.009 | 647.362 | 427.545 | 149 | 180 |

The MDE refers to the model for a two-sided paired t test, not the
original percentile-bootstrap procedure. These conditional estimates
do not assume a zero effect, establish equivalence, or determine the
actual power of the completed analysis. The illustrative Bonferroni
column assigns alpha=.025 to each of two regimes (familywise alpha=.05)
and targets 80% marginal power, not 80% joint power. The study is
single-host and the same trace seeds are reused across regimes; do not
pool them or treat tasks as independent replicates. SD estimates from
20 traces are uncertain. A new protocol must specify its estimand,
meaningful effect, inference, multiplicity, fresh paired trace grid and
independent sessions/hosts in advance, accounting for dependence and
additional variance. A larger sample does not guarantee that an
interval excludes zero: if equivalence is the objective, a separate
pre-specified equivalence design with justified bounds is needed.

## Secondary descriptive context

The secondary policy-mean table has been removed from the manuscript
body. Its original means, CUDA counts and scan summaries remain in
[the frozen results description](../results/phase5c/README.md).
For reference, the following gives the mean and sample SD of the 20
per-trace mean coordinator latencies (ms). SD is dispersion, not a
confidence interval or paired contrast. No secondary inference or
rank ordering is asserted.

| Policy | Burst mean (SD), ms | Paced mean (SD), ms |
|---|---:|---:|
| First-fit | 1763.6 (409.3) | 1348.9 (312.0) |
| Sampled least-occupied | 1876.2 (375.5) | 1584.5 (445.7) |
| Compute-only | 4885.1 (288.7) | 4730.0 (504.1) |
| Static EFT | 1912.8 (406.7) | 1504.9 (525.3) |
| Adaptive EFT | 1983.9 (416.4) | 1448.3 (427.6) |
| Forced CPU | 1736.4 (263.6) | 1078.5 (262.4) |
| Forced CUDA | 10319.8 (374.1) | 9701.3 (434.6) |

For forced CUDA the burst mean (10319.767 ms) decomposes into
9977.991 ms pre-start wait and 341.776 ms start-to-terminal service.
For paced, the respective numbers are 9701.349, 9366.735 and 334.614 ms.
The queue/service metrics use coordinator timestamps, not device
measurements. Each trace sends all 60 jobs to one CUDA slot under the
one-shot execution configuration, so queue accumulation is consistent
with the observed latency. The comparison does not disentangle
process startup, kernel time, transfer, host overhead or dispatch.

## Reproduce

From the repository root, in a Python environment with SciPy (tested
with 1.17.0):

```sh
(cd research/results/phase5c && sha256sum -c SHA256SUMS)
python3 research/paper/phase5c_sensitivity.py
```

The script checks the complete cell grid, primary pairs against cell
means, and latency decomposition. It only reads the archived CSVs.
It is not a new acceptance gate or a modification to the original
analysis or test suite.
