# Deadline-aware dynamic inference batching (Phase 7G)

The inference appliance introduced in 7D–7F already had basic request
collection. Phase 7G changes the service-layer control policy, not the
native CPU/CUDA numerical kernels, checkpoint format, distributed IDR task
scheduler or frozen v0.9 research artifact.

## Admission and dispatch

Each valid request contains exactly 32 finite FP32-compatible features.
`POST /infer` accepts the existing `{"features": [...]}` shape or
`{"features": [...], "deadline_ms": 250}`. Deadlines are integers relative
to admission on the server's monotonic clock. They are not wall-clock
timestamps, and exclude network transfer and HTTP body parsing.

| Option | Default | Bounds |
|---|---:|---:|
| `--capacity` / `limits.capacity` | 64 | 1–256 pending requests |
| `--max-batch` / `limits.maxBatch` | 8 | 1–32 rows |
| `--wait-ms` / `limits.waitMs` | 5 | 0–50 ms |
| `--deadline-ms` / `limits.deadlineMs` | 15000 | 1–15000 ms |

The configured deadline is both the default and the largest client deadline
allowed. The ready queue is bounded independently of the single in-flight
batch, so at most capacity + max_batch requests are pending or dispatched.
The HTTP layer retains its separate 64-handler semaphore. Connections
that cannot obtain a handler slot are closed; only an admitted HTTP handler
whose inference queue is full returns 429.

The condition-variable worker discards expired/cancelled pending requests.
It batches FIFO head rows, waiting at most until the oldest row's
admission plus the collection window. A full head batch, an elapsed
window, or a deadline within that window triggers dispatch. Requests
behind the current head batch do not jump the queue. If the engine has
already been busy longer than the collection window, the next batch does
not deliberately wait a second window. This is not EDF, a real-time
guarantee, or an adaptive wait-time controller.

A request that expires while pending is not intentionally dispatched.
A native call is indivisible at this layer: a request expiring during
execution receives no successful result; the engine still runs to completion
or its existing 10-second exchange timeout. An HTTP handler waiting for a
result returns 504 at its admission-relative deadline (subject to thread
and network scheduling). Pending slots are reclaimed on dispatch or
admission, not by a separate timer while an engine call is active. Engine
failure makes the instance unavailable and fails queued requests (503).
Shutdown stops admission and discards pending work, allowing only the
already-dispatched batch to finish. No retries, cross-replica batching,
GPU hard preemption, or production latency SLA is implied.

## Accounting

`GET /health` preserves the readiness, model identity and legacy counters.
It adds admission, dispatch, queue expiry, execution expiry, failures,
cancellation, shutdown-discard, pending and in-flight counts; batch-size
histogram (index 0 means size 1); queue and engine timing totals in
microseconds. Engine time includes local native protocol and execution.
These are process-lifetime service outcomes, not client-delivery
acknowledgments or Prometheus metrics. They reset on restart. At an atomic
snapshot the accepted requests are partitioned by terminal categories
(including successful `requests`) plus pending and in-flight. Rejected
admissions are not accepted requests.

## Reproduction

```bash
make test-phase7d-cpu test-phase7e-cpu test-phase7f-cpu test-phase7g-cpu
make test-phase7d-native test-phase7e-native test-phase7f-native test-phase7g-native
python3 inference/benchmark_batching.py --binary build/idr-inference --backend cpu --output /tmp/batch-cpu.json
python3 inference/benchmark_batching.py --binary build/idr-inference-cuda --backend cuda --output /tmp/batch-cuda.json
python3 scripts/verify_phase7g.py
```

The native target requires CUDA and a physical GPU; do not treat CPU-only
image compilation as GPU evidence. The benchmark compares singleton
(max_batch=1, wait=0) and dynamic (max_batch=8, wait=2 ms) on six paired
128-row traces per regime. Paced arrivals are 1 ms apart; burst arrivals
are groups of 16 every 5 ms. Order is deterministically shuffled within
pairs. Every result is checked against an independent numerical reference
with checkpoint digest verification. Timing is admission to Future
callback (including native serialization, transfers, host scheduling and
queue wait), excluding HTTP and model startup. Actual arrival jitter is
retained. The offered arrival rate limits observed throughput; these
are not saturation-capacity, kernel profiling, nor general model results.

See [the validation ledger](PHASE7G_VALIDATION.md) for raw evidence and
trade-offs.
