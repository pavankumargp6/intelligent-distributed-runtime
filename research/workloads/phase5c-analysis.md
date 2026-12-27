# Phase 5C — audited paired trace analysis

**Status:** completed the independently replayed 280-cell native T4
matrix and produced the complete pre-specified paired analysis on Colab.
See [Phase 5C results and transfer provenance](../results/phase5c/README.md).
The earlier prefix remains a separate historical run.

## Reproduction

Use a single, unmodified archive with the `holdout/` directory at its root,
as produced by the Phase 5B experiment. A full run must use one frozen
profile and source tree:

```sh
make -j2 all workloads workloads-cuda
make test-auto-adaptive test-gpu-memory test-workloads-cuda
python3 -u research/workloads/phase5b_experiment.py --mode holdout \
  --output build/phase5b-full/holdout
(cd build/phase5b-full && zip -qr ../phase5b-full.zip holdout)
python3 research/workloads/phase5b_verify.py build/phase5b-full.zip
python3 research/workloads/phase5c_analysis.py build/phase5b-full.zip \
  --output build/phase5c-full
```

The exact command must be run from a fresh output directory; capture the
source commit/tree, build/test logs and GPU information alongside the
archive. Do not merge a new run with the previous archived prefix. The
analysis requires the native Tesla T4 configuration and the known
Phase 5B harness hashes. An alternative platform or protocol requires
a separately versioned analysis contract.

Test the analysis without CUDA:

```sh
make test-phase5c
python3 research/workloads/phase5c_analysis.py \
  research/results/phase5b/idr-phase5b-holdout-prefix.zip \
  --allow-incomplete --output build/phase5c-prefix-audit
```

In default mode the prefix is rejected before output creation. Explicit
descriptive mode emits all 280 planned cell rows, retaining unsuccessful
attempts and unattempted cells. No confidence intervals are produced
unless the complete 280-cell study is marked passed and verifies. A
failed or interrupted run may need to be archived after the runner
stops; missing manifest or calibration data makes even descriptive audit
impossible. Never construct an archive from live, changing files.

## Statistical contract

- Reconstruct the exact 20 seeds, two regimes, seven-policy randomized
  order, balanced 60-job input trace and calibration-based frozen arrival
  offsets. Check profile and manifest hashes, runner hashes, binary
  fingerprints, native GPU probe, calibration results, all archived CPU
  reference digests and per-cell ranking replay.
- Cross-check archived latency summaries against the raw task rows and
  scheduled arrival offsets against the admissions. Absolute timestamps
  and independent duration components are truncated to microseconds:
  allow at most a one-microsecond decomposition discrepancy.
- Record every cell in `cells.csv`. Failed or unattempted cells have blank
  measurement fields, never zeros. `pairs.csv` records each available
  policy-minus-first-fit contrast paired by seed and regime. All other
  policy contrasts and secondary metrics are exploratory.
- The designated primary contrast is static EFT minus first-fit in mean
  coordinator arrival-to-terminal latency, with negative differences
  favoring static EFT on this metric. Report per-regime trace differences,
  mean, median, range and counts below/equal/above zero. With 20 complete
  trace pairs per regime, resample the 20 differences with replacement
  20,000 times, compute their mean for each sample, and use linearly
  interpolated 2.5th and 97.5th percentiles on the sorted draws. Use
  deterministic bootstrap seeds 5001 (burst) and 5002 (paced).
- Intervals are nominal and conditional on this single host and
  configuration, not simultaneous/multiplicity-adjusted tests.
  Do not pool regimes, individual tasks, calibration or pilot results.
  Never select a subset of successful trials merely because it favors
  a policy. Tail, span, throughput, service, queue, device counts,
  startup-inclusive observation and decision-cost metrics are
  exploratory; throughput is task count divided by coordinator span.
- `analysis.json` identifies the input archive and profile and records
  the complete audit totals and primary comparison. Replay reconstructs
  rank winners from logged eligible sets, not independently excluded
  worker eligibility, lease state or causality. No per-task client
  result latency is available. Startup-inclusive observation time
  includes detection lag; process CPU ticks have coarse resolution.
  Binary fingerprints are recorded provenance, not independent
  verification of binaries absent from the archive.

## Initial regression result

The archive of the previously published 14-cell prefix passes the
descriptive audit (840 tasks, 10,080 repeat digests and 87,467 scans).
It yields exactly 12 secondary/primary policy-versus-first-fit paired
rows across two regimes, one primary pair per regime, and **no**
confidence interval. Six local tests cover the frozen design, bootstrap,
pairing, incomplete gate, real archived prefix, mutated manifest and
unsafe archive paths. The synthetic test vectors do not constitute
new native measurements.


## Check the published aggregate bundle

```sh
python3 research/workloads/verify_phase5c_summary.py research/results/phase5c
```

This check reconstructs the exact ordered cell grid, all 240 paired
contrasts, audit totals and deterministic bootstrap output using the
transferred cell metrics. It does not replace raw archive replay, which
was completed in Colab and independently repeated locally. The original
raw archive and reproduction commands are in the results directory.
