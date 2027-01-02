# Phase 7H validation ledger

Candidate based on published Phase 7G commit
`1e4aad0477efc077ca28611fcbf6f4f224089592`.
[Phase 7G GitHub Actions](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/53283362098):
6/6 jobs passed on that commit. This does not certify Phase 7H integration.

Phase 7H adds bounded metrics instrumentation, Helm configuration, dashboard
and tests. No inference numerics, admission policy, deadline criteria or
frozen v0.9 evidence were changed. All work is experimental; the manuscript
remains unpublished.

## Local audit

16/16 command gates passed on the locally reconstructed candidate. Logs and
commands are retained in `evidence/phase7h/local-audit.zip`.

| Gate | Result |
|---|---|
| make -j2 all workloads | pass |
| make test | pass (full inherited suite) |
| workload runtime, Phase 5C and Phase 6C CPU controls | pass |
| frozen v0.9 evidence verifier | pass (replay, not fresh physical study) |
| Phase 7G artifact verifier | pass |
| Phase 7C worker identity and CPU control | pass |
| Phase 7A local recovery smoke | pass (not Kubernetes execution) |
| Phase 7D–H CPU inference | 30/30 |
| Phase 7F Helm contracts | 7/7 |
| Phase 7H Helm contracts | 5/5 |
| Real Kubernetes API server (1.32) inference admission | pass (CPU and CUDA Pod specs; both HPA variants) |
| Go module, vet, race, build | pass |
| Embedded operator/chart parity | pass |
| Real operator/API-server/etcd integration | pass |
| Inference ASan/UBSan build | pass |
| Inference ASan/UBSan tests | 30/30 (leak detection disabled) |

No optional Prometheus Python parser was installed locally; custom structural
checks still ran. The Colab parser check ran without that skip. Docker/kind
were not available in the local executor; the updated lifecycle script is
wired into the six-job cloud-native workflow for integration.

## Supplemental local controls

Six separate command gates passed: CPU-only routing, auto placement,
adaptive replay CPU control, persistent-worker mock fault fixtures, the
runtime's existing combined ASan/UBSan suite, and the standalone UBSan
suite. The two sanitizer suites are their existing bounded unit/smoke
tests (leak detection disabled); they are not entire sanitizer-instrumented
regression runs. Commands and raw logs are retained in
`evidence/phase7h/supplemental-local.zip`.

## Google Colab focused native validation

The existing Google Colab notebook ran a fresh clone detached at Phase 7G,
checked and applied the exact runtime patch, and recorded the tested index
tree `6c8444ea1628a1028d84ddee7c77ea2ff975ef0d`.
Patch SHA-256:
`bee805f34e22df79160017ff5a1584ea1b428c0475cba277d4d0f0303f839d8d`.
README, documentation, archived evidence, and the offline verifier gate
were appended after the tested runtime patch. Local tests used the
reconstructed checkout of the same runtime changes.

GPU: physical NVIDIA Tesla T4, 15,360 MiB, compute capability 7.5, driver
580.82.07; CUDA compiler 13.0.88. CUDA backend tests were not CPU fallback.

| Gate set | CPU | CUDA |
|---|---:|---:|
| Phase 7D inference | 6/6 | 6/6 |
| Phase 7E checkpoint | 6/6 | 6/6 |
| Phase 7F serving | 5/5 | 5/5 |
| Phase 7G batching | 8/8 | 8/8 |
| Phase 7H metrics | 5/5 | 5/5 |
| Total | 30/30 | 30/30 |

14/14 command gates include hardware probe, compiler version, two builds and
ten focused suites. Phase 7H checked 64 checkpoint-pinned HTTP rows per
backend against the independent numerical reference and concurrent scrapes.
Mock failure cases, queue saturation, expiry, cancellation, shutdown,
histogram boundaries, bounded cardinality and accounting invariants were
also checked. Metrics are local per-process, not distributed totals, and
latency excludes HTTP transport. No performance or overhead gain claimed.

The byte-exact Colab evidence ZIP was exported from the notebook and its
SHA-256 matched the original. The offline checker validates evidence, log
hashes and counts, and can additionally check runtime file digests. From
repository root:

```bash
python3 scripts/verify_phase7h.py --check-runtime
make test-phase7h-cpu
# Device allocated and CUDA toolkit available:
make test-phase7h-native CUDA_ARCH="-gencode arch=compute_75,code=sm_75 -gencode arch=compute_75,code=compute_75"
python3 tests/test_phase7h_chart.py
```

## Extended inherited native validation (Google Colab)

The unchanged inherited audit runner completed on the same tested tree and
physical Tesla T4: 16/16 command gates passed (hardware probe, compiler,
build and 13 native test targets). Aggregate command time was 847.54 seconds.
The prior polling and event-driven strict concurrency criteria were not
relaxed; the event-driven verifier reports overlap in all 12 of 12 bursts
(144 verified tasks). A single successful replay does not establish
repeatability, GPU kernel concurrency, or placement superiority.

| Gate | Result | Seconds |
|---|---|---:|
| `nvidia-smi` | pass | 0.21 |
| `nvcc-version` | pass | 0.00 |
| `build` | pass | 9.79 |
| `test-phase7c-native` | pass | 15.81 |
| `test-workloads-cuda` | pass | 8.51 |
| `test-cuda-routing-native` | pass | 8.20 |
| `test-gpu-memory-native` | pass | 44.46 |
| `test-auto-placement-native` | pass | 79.70 |
| `test-auto-adaptive-native` | pass | 151.69 |
| `test-workloads-pipeline` | pass | 47.01 |
| `test-persistent-native` | pass | 132.67 |
| `test-event-dispatch-native` | pass | 83.47 |
| `test-stream-native` | pass | 29.03 |
| `test-phase6b-concurrency-native` | pass | 12.77 |
| `test-phase6c-auto-native` | pass | 98.86 |
| `test-phase7c-event-adaptive-native` | pass | 125.36 |

The original archive is retained as `evidence/phase7h/inherited-gpu-audit.zip`.
The exported archive matched the notebook SHA-256:
`02b50ccfcd9c1c63b2342abbebaa67e779da940c46b088dd2f4856b957a2e440`.
All 12 runtime-file SHA-256 values independently computed in the Colab checkout
matched the local manifest. The final patch adds the evidence ledger and
CI evidence replay after testing the runtime tree; these are not a new
physical experiment.

## Limitations

No live HPA scale events were exercised. Adapter example and Grafana
dashboard are configuration artifacts, not deployed systems. HPA target
metric availability and controller responses remain deployment prerequisites.
No physical device-plugin allocation or GPU execution inside Kubernetes
was tested. Colab GPU work ran natively outside Kubernetes. The pending
Phase 7H GitHub Actions jobs are distinct from the passed Phase 7G run.
