# Phase 2: confidence-aware placement under workload drift

Exploratory synthetic protocol fixed before the evaluation. Phase 1B's source and results remain unchanged. No GPU hardware execution or claim of novelty.

## Research questions

Does regularizing completion-driven compute predictions toward the initial estimate help during cold start or sparse sampling? Does penalizing uncertainty in predicted service and queued work improve tail latency? Can either help when actual compute times change without notice?

## Design

- 4 lane configurations and 5 workloads as in Phase 1B; 10,000 jobs per trace; 30 new seeds (2001–2030). Per-class transfer/setup costs, interarrival process and jitter are unchanged. Serial identical lanes, all tasks eligible, no overlapping transfers.
- Three predeclared compute regimes: stationary; GPU compute triples at job index 5,000; alternating 1,000-job blocks (even blocks CPU compute doubles, odd blocks GPU compute triples). Multipliers act only on actual compute, not transfer. This is job-index-driven synthetic drift, not thermal or hardware behavior. The chooser cannot see the regime, index-triggered change, actual service duration, or future completion.
- Five policies: static earliest finish, Phase 1B adaptive EWMA, regularized mean only, adaptive mean plus residual margin, and both regularization and residual margin. Only quantities inferred from completed jobs affect estimates. Same deterministic queue estimator and tie-breaking in all policies. For each type/class maintain rounded EWMA mean m and rounded EWMA absolute residual d (weight 0.25), initial m = Phase 1B estimate, initial d = ceil(m/5), residual measured against the previous unregularized mean. Count n saturates at 256. Regularized mean = round((8*initial + n*m)/(8+n)); this is a heuristic prior, not a calibrated confidence interval. Risk margin = ceil(sqrt(sum of frozen squared residuals for outstanding jobs + current job's squared residual)); use the whole residual for a running job until it completes. The margin affects selection only; do not insert it into queue mean. The square-root aggregation is a heuristic (not a distributional independence or quantile guarantee). Ties resolve by lowest lane ID. No exploration or tuning on these seeds.
- Matrix: 4 configs × 5 workloads × 3 regimes × 30 seeds × 5 policies = 9,000 runs; 90 million task placements. Each trace is shared across policies and configs; scenario cells reuse seeds and are dependent. All jobs drain. At n=10,000, stationary static/adaptive must reproduce Phase 1B implementation for any common seed, checked on small deterministic traces.

## Outcomes

Primary contrast: combined confidence policy minus static and adaptive EFT for per-run P95 latency, absolute and percent of paired baseline. Secondary: second-half P95 (jobs indexed from n/2 onward, including their queue wait), per-run mean/p50/p99, throughput, span, queue error, CPU/GPU utilization/assignment, and candidate residual margin. Report all 60 cells, marginal paired 95% Student-t intervals over 30 seed differences (29 df, no multiplicity adjustment). Compare the two component ablations against adaptive EFT; no post hoc choice of preferred policy. Do not pool per-job observations; do not claim statistical significance or hardware speedup.

## Validation

Unit tests for prior shrinkage, residual update, rounding, saturating count, risk aggregation/overflow, completed-only update and FIFO metrics. Validate baseline parity, paired trace fingerprints, full unique matrix, deterministic repeat, metric bounds/counts, invalid inputs, and truncated evidence rejection. Strict C build; sanitizers; existing focused regression tests. Preserve complete CSV and provenance in generated artifacts. No production dispatch changes.
