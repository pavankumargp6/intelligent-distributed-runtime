# Phase 1B: exploratory multi-configuration simulation

This protocol fixes the sweep before running it. Phase 1A (sim.c and run.py) is kept intact.
This is not a confirmatory or hardware experiment.

## Matrix

- Configuration ids 0–3: 1 CPU + 1 GPU lane, 4 CPU + 1 GPU lane, 1 CPU + 4 GPU lanes, 2 CPU + 2 GPU lanes. Each lane is serial; identical lanes of one type use the same service model. These are abstract lanes, not CPU cores or GPU SMs.
- Trace lengths: 1,000, 10,000, 100,000 jobs.
- Workloads 0–4: CPU-favored, GPU-favored, transfer-heavy, mixed, bursty mixed. Service times (microseconds) are CPU 80/1000/320 and GPU 220/70/500 for classes 0/1/2; initial estimates CPU 100/900/300, GPU 200/100/400. GPU transfer overhead 40/40/600; CPU transfer overhead zero. Integer service jitter 80–120% (uniform). Workloads 0–3 have uniform integer interarrivals 0–300 us; workload 4 has fixed bursts of 20 every 3000 us. These are inherited arbitrary Phase 1A fixtures, not physical measurements.
- Seeds 1001–1030, distinct from pilot seeds. A deterministic xorshift32 trace stream is shared across policies and configurations. Task prefixes across sizes reuse each seed; cells are not independent of one another. Random placement uses a separate deterministic stream.
- Six policies: round robin over lanes; uniform random; least outstanding count (including running); GPU-first/minimum GPU count; static earliest estimated finish; adaptive earliest estimated finish (EWMA with 0.25 weight, estimated compute only). Ties resolve by lane id. All tasks eligible everywhere. For EFT variants, use one common queue estimator: the sum of frozen predicted durations of outstanding work minus elapsed time on the running head, clamped at its predicted duration. Start times are observed when a lane becomes idle or a previous job completes. No true future completion times used in decisions. Completion events ordered by time then lane ID; adaptive shares learned estimates by device type. Queued estimates do not retroactively change. No exploration or preemption.
- Total 4 x 3 x 5 x 30 x 6 = 10,800 runs, 399,600,000 placements. All work drains after arrival horizon.

## Outcomes

Per-run mean and nearest-rank p50/p95/p99 completion latency, makespan from first arrival through final completion, delivered throughput, maximum wait, mean absolute wait prediction error for selected lane, number of underestimated waits, utilization normalized by lane count, and assignments by type. Busy time includes transfer/setup, modeled serially. No kernel execution, actual scheduling overhead, network/WAL latency, memory constraints, or faults. Maximum wait is not proof of starvation freedom.

Primary descriptive contrast: adaptive minus static EFT p95, in microseconds and percent of paired static p95. For each cell, report the arithmetic mean of the 30 seed-level differences and marginal 95% Student-t interval (29 df); no pooling of task observations or cells and no confirmatory significance claims across 60 comparisons. Also provide per-policy means of run metrics. Report all cells, including worse performance. Exploratory diagnostic: wait prediction errors and type assignment distribution. Figure selection fixed to all 20 workload/configuration combinations at 100,000 jobs (heatmap), mixed workload at all three sizes across configs (all policies). Plot error/latency separately; do not infer causality from association.

## Validation

Check one-task and two-task FIFO traces with known exact metrics, head-overrun queue estimate, completion-only update order, input bounds, deterministic output, matching trace fingerprints per paired cell, unique keys, expected row count, metric bounds, assignment totals, and missing-data errors. Standard C and Python only for run/analysis; optional Matplotlib for figures. Keep full raw CSV in generated output directory, with manifest (source SHA-256, compiler and invocation, seed range, raw hash) and generated summary. Preserve the pilot; the new queue estimator is shared by both EFT policies, so this sweep is not an exact replication of pilot numerical outputs.
