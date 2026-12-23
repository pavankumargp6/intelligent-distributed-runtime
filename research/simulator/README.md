Run `python3 research/simulator/run.py` from the repository root with Python 3 and cc. See build/sim.csv. No hardware kernels run.

One CPU and one GPU FIFO lane, all jobs eligible. Workloads 0/1/2 are CPU-favored, GPU-favored and transfer-heavy; 3 mixes them uniformly and 4 mixes them in batches of 20 every 3000 us. Other interarrival gaps are 0–300 us. Per-class service fixtures in sim.c have integer ±20% jitter. GPU transfers serialize with compute. Traces reset per policy; random placement has its own stream. Least count includes running jobs and favors CPU on ties. GPU-first is GPU-only here. Static and adaptive use the same device_cost selector and initial estimates. Predicted tails accumulate estimates at dispatch, reset when empty and can underestimate backlog after overruns. Adaptive updates compute estimates only on completion with weight 0.25; no exploration.

Span includes drain; throughput is jobs per simulated second. Nearest-rank latencies include waiting. Utilization includes transfers. Maximum wait is not proof of starvation freedom. Pilot intervals are per workload, unadjusted for multiple comparisons; seeds are the replication unit. No measured scheduling overhead, failures, memory constraints or physical calibration. Do not generalize to CUDA.

## Phase 1B: multi-configuration sweep

The original pilot above remains unchanged. The separate sweep uses a completion-aware queue estimator and matched synthetic traces over 4 configurations, 3 task counts, 5 workloads and 30 fresh seeds; all 6 policies run on each trace.

```sh
make test-simulator
python3 research/simulator/sweep.py
# Optional, requires Matplotlib:
python3 research/simulator/plot_sweep.py build/phase1b/summary.json --output build/phase1b/figures
```

See [protocol](phase1b-protocol.md) and [results](../results/phase1b/README.md). Raw metrics, manifest and summary are generated under build/phase1b/. The sweep is simulated; the GPU lanes are not CUDA hardware.

## Phase 2: confidence-aware study

Preserves the Phase 1B reference implementation and adds a separate simulator
with a completion-only feedback module. Five policies are evaluated under
three service-time regimes with 30 new paired seeds. Stationary baseline
parity is checked against Phase 1B. No physical GPU execution.

```sh
make test-confidence
python3 research/simulator/confidence.py
# Optional, Matplotlib:
python3 research/simulator/plot_confidence.py build/phase2/summary.json --output build/phase2/figures
```

See [protocol](phase2-protocol.md) and [results](../results/phase2/README.md).
The full raw CSV, summary and manifest are written to build/phase2/.
