# Phase 7D validation ledger

## Provenance

- Development base commit: `87ce8d2e199e6d5edbbbb2a2b01c25e5aff2c762`;
  its exact tree was `86289ecc15d1968bb10223732bb2486f2d9a2154`.
- [Base cloud-native CI](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/53132337935):
  all five jobs completed successfully (native CPU regression, CPU Docker/Helm/kind,
  CUDA image compilation, operator lifecycle in kind, and Go race/real API-server).
- Validated Phase 7D source index tree:
  `0a517b1f203b1428970c19d8f9b6ee3360a79096`.
  Candidate patch SHA-256:
  `b241af742934b037a84d4dfdbf2323868c590eaf68d82391eba5dd47dadbd860`.
  The Colab run independently cloned the public base, verified its tree,
  applied this exact patch and verified the resulting tree before building.
  This ledger and later README evidence text are documentation-only additions
  to the tested source candidate.
- Google Colab physical backend: NVIDIA Tesla T4, 15,360 MiB reported,
  compute capability 7.5, driver 580.82.07, CUDA compiler 13.0.88.
  CUDA compilation targeted SM75. Native engine startup fails closed when
  device probing fails; the native test did not use a CPU fallback.
- The published v0.9 research tag and archived measurements are unmodified.

## New inference gates

| Gate | Result |
|---|---|
| Local native CPU suite | 6/6, pass |
| Local combined ASan/UBSan CPU suite | 6/6, pass with leak detection disabled |
| Colab CPU suite | 6/6, exit 0 |
| Colab physical CUDA suite | 6/6, exit 0 |

The first leak-enabled sanitizer invocation failed in the CPU-only
backend rejection fixture: LeakSanitizer itself reported a fatal error
and an unsupported tracing environment and returned 1 rather than the
expected 3. Running the identical binary and fixture with
`ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1` succeeded;
this does not establish leak-sanitizer coverage.

For each Colab backend the suite compared 129 rows (three seeds,
batch sizes 1, 2, 8, 32) with an independent FP64 reference and checked
deterministic repeats. The test also checked 64 direct batcher requests
and 16 loopback HTTP requests against the reference. On CUDA the batcher
recorded 80 requests, 11 batches, maximum batch eight, zero pending,
zero rejected for the valid-request fixture. The CPU run recorded
80 requests, 10 batches, maximum batch eight. The separate deterministic
fault fixture rejects a full queue and marks the serving process
unavailable on injected engine failure. A supplemental local CPU check killed the actual native engine child;
the accepted future failed with BrokenPipeError, and both /health and
/infer then returned HTTP 503. The physical CUDA admission
test rejected the budget one byte below 23,840 and accepted the exact
arena budget.

## Exploratory local engine RPC timings (Colab)

50 measured requests and five warm-ups per batch size, one run per backend,
resident generated-weight model. Times are in microseconds and include RPC
serialization, both host/device copies where applicable, and parsing.

| Backend | Rows/batch | Median RPC (µs) | P95 RPC (µs) | Rows/s |
|---|---:|---:|---:|---:|
| CPU | 1 | 85.358 | 128.927 | 10415.81 |
| CPU | 8 | 397.942 | 456.717 | 19775.01 |
| CPU | 32 | 1161.959 | 1961.348 | 23558.68 |
| Physical CUDA | 1 | 183.578 | 219.118 | 5341.59 |
| Physical CUDA | 8 | 433.091 | 483.633 | 18203.32 |
| Physical CUDA | 32 | 1292.769 | 1427.641 | 24601.25 |

These are bounded microbenchmarks, not serving benchmarks or evidence of
GPU speedup. CPU has lower median RPC latency at all three batch sizes in
this run; CUDA rows/s is modestly higher at batch 32. No randomized
paired design, high-load or tail-SLO study, trained-model accuracy,
multi-device placement, or live GPU Kubernetes allocation was conducted.

## Inherited local cloud-native gates

Go 1.25.5 module verification, vet, unit/race tests, and static operator
build passed. The initial combined script then stopped because Helm was
not on PATH (exit 127); the chart checks were rerun using the retained
Helm 3.17.3 binary. Strict lint, embedded manifest parity, default-disabled
GPU, separate worker identities and GPU-resource configuration checks
all passed. The subsequent real Kubernetes API-server/etcd integration
test passed, including namespace RBAC, generation-aware readiness
fixtures, ownership, drift repair, scaling and retained-WAL claim checks.
No new kind cluster or Docker images could be run here; the base CI
validated the existing Helm and operator deployments. The new inference
image build steps must still run in branch CI.

An initial local CPU regression attempt ran while VERSION was being
updated and failed at the version gate because the binaries still
reported 1.0.0-dev.7c. The exact same candidate was rebuilt cleanly
before rerunning the complete CPU gate set. The clean build, full
`make test`, `test-workloads-runtime`, `test-phase5c`,
`test-phase6c-auto-cpu`, `test-phase7c-cpu`, `test-phase7d-cpu`,
`scripts/verify_research.sh` and `tests/phase7a_local_smoke.py` completed
with exit zero. The archived research verifier reproduced its paired
contrasts, retained summaries and artifact checksums; it does not
constitute a new physical placement study. The existing core ASan and
UBSan scripts both completed with exit zero, with their default leak
detection disabled.

## Inherited full regression

The inherited Colab physical audit independently attempted all 13
native gates, as well as the GPU probe, compiler version and native
build. Twelve of thirteen native gates passed. The audit returned 1
overall; the historical polling-concurrency failure was reproduced and
is not converted into success by the separate event-driven pass.

| Native gate | Exit | Seconds | Result |
|---|---:|---:|---|
| `test-phase7c-native` | 0 | 14.50 | PASS |
| `test-workloads-cuda` | 0 | 7.55 | PASS |
| `test-cuda-routing-native` | 0 | 8.09 | PASS |
| `test-gpu-memory-native` | 0 | 45.04 | PASS |
| `test-auto-placement-native` | 0 | 76.97 | PASS |
| `test-auto-adaptive-native` | 2 | 145.63 | FAIL (retained) |
| `test-workloads-pipeline` | 0 | 45.74 | PASS |
| `test-persistent-native` | 0 | 131.70 | PASS |
| `test-event-dispatch-native` | 0 | 82.64 | PASS |
| `test-stream-native` | 0 | 28.68 | PASS |
| `test-phase6b-concurrency-native` | 0 | 12.47 | PASS |
| `test-phase6c-auto-native` | 0 | 97.08 | PASS |
| `test-phase7c-event-adaptive-native` | 0 | 122.87 | PASS |

The legacy `test-auto-adaptive-native` collected 12 bursts, 144 tasks and
4,704 records, but the unchanged verifier rejected at least one zero
occupied-slot-overlap burst:

```
ValueError: no observed simultaneous worker occupancy
make: *** [Makefile:404: test-auto-adaptive-native] Error 1
```

The distinct `test-phase7c-event-adaptive-native` passed the same strict
verifier: 12/12 bursts with positive occupied-slot overlap, 144 tasks,
4,704 records and 72 completion-driven updates. This is another observed
event-driven pass, not a guarantee of kernel concurrency or timing
repeatability, and not a repair of the legacy polling gate. No scheduler
algorithm or acceptance criterion was altered for Phase 7D.

The original Colab evidence archive (35,873 bytes) was recovered and
SHA-256 checked locally:
`b887f1bde83ca8078eafa9095fb0ed15a3dba5c03b4c66c001376efba60f5fe8`.
All 16 recorded native audit log hashes (three setup gates and 13 test
gates) were independently matched to the archived summary; the embedded
candidate patch was byte-for-byte identical to the tested local patch.
The archive retains console logs and the gate manifest, not complete
per-task replay datasets.

**Status:** the Phase 7D inference CPU and physical CUDA gates passed,
and all local requested regression checks passed after the documented
environment/build corrections. A fully green legacy GPU audit is not
claimed. The new branch CI (in particular the two new image builds)
must still run following publication.
