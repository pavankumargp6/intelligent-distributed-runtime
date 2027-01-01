# Phase 7C validation ledger

Base development commit: `26d117e1bc84a1a6a2e14c2f8ad344b082758beb`
([all four Phase 7B correction CI jobs succeeded](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/52959083677)).
Base source tree: `27da8fca5c4a87f1de8161304ad1d080fc3217a2`.
Phase 7C candidate code/config/test index tree:
`24814fa2a576e2eb3412cf8a6d4eb0e3e70b1608`.
Documentation was updated after these tests.

No `src/` or `research/` file, frozen source archive, acceptance threshold,
published release asset, or research tag was changed. New code is in
the Kubernetes packaging, operator and validation fixtures. The expanded
worker capacity, additional exact CUDA command allowlist entry, optional
GPU resource and image, and stricter chart CPU resource schema are
intentional deployment configuration changes.

## Local Linux checks (no GPU or Docker engine)

| Gate | Observed result |
|---|---|
| Clean native build + CPU workloads | PASS; no compiler warnings |
| Full `make test` | PASS; All tests passed |
| `make test-workloads-runtime` | PASS; 3 exact durable workload digests |
| `make test-phase5c` | PASS; 6 analysis regression tests |
| `make test-phase6c-auto-cpu` | PASS; 8 controlled CPU cases |
| `make test-phase7c-cpu` | PASS; 7 identity adapter tests and unavailable-GPU rejection, pending CUDA work, successful CPU progress |
| Phase 7A loopback integration | PASS; authenticated admin, allowlist rejection, replacement worker, retained result and new completion |
| Frozen `scripts/verify_research.sh` | PASS; checksums, 240 paired contrasts and both Phase 6C summaries |
| Go module verification, vet, race and static build | PASS |
| Helm strict lint, embedded parity and GPU schema/render | PASS; default off, mixed pool, resources, invalid inputs, restricted Pod security |
| Real Kubernetes 1.32 API-server/etcd integration with Go race detector | PASS; admission/defaults, server-side apply, ownership and idempotence, GPU scale-up/down and resource drift, synthetic generation/replica readiness, Service recreation markers, retained PVC, scoped informer/RBAC |
| Shell and Python syntax | PASS |
| ASan/UBSan combined smoke | PASS; leak detection off |
| UBSan smoke | PASS |

No build/test failure or explicit skip was reported in the full local
native suite. An expected config-permission test warning was emitted;
it was not a compiler diagnostic. The real API integration has no
scheduler or kubelet: status observations are deliberately constructed,
not physical Pod execution. The probe rejection fixture uses the
CPU-only workload binary under the CUDA filename; it is a negative
fixture, not a simulated GPU success.

## Physical CUDA loopback (Google Colab)

The Colab validation notebook (IDR_Phase7C_GPU_Validation.ipynb)
recorded the first audit on the pinned candidate index tree above.
GPU discovery, toolkit discovery and the build passed. The twelve native
targets ran independently; ten passed and two failed. The original
summary survived the runtime disconnect in the notebook; the first
run's transient log ZIP was not recovered. Its recorded exit codes and
log hashes are retained here rather than claiming all gates passed.

| Native Make target | Exit | Seconds | Recorded log SHA-256 |
|---|---:|---:|---|
| `test-phase7c-native` | 2 | 16.21 | `9b28242c012080ac37145c764711f5681582a4ff98eda25d6fa4e12b1aae744d` |
| `test-workloads-cuda` | 0 | 7.62 | `0e5a93f508bf1b567f7a2c7202d99fe770ef4a62b4520ca27a37b5363e391e75` |
| `test-cuda-routing-native` | 0 | 8.21 | `e7308ebc014a00d8c7f2a5e95f50a51383429852992ce16b06e83a194cd61acb` |
| `test-gpu-memory-native` | 0 | 44.31 | `119b4906cd234b587a9161895f06f30d0a91fe8b991f77bc3552ebf26e748687` |
| `test-auto-placement-native` | 0 | 77.46 | `ed8b60ca59a234a437542bea4d6da16d7567ba47d7903ea550abce8a1663ca40` |
| `test-auto-adaptive-native` | 2 | 151.06 | `7cb45a9e1423a9b3ba2982a9138c8c7e3140ca384cef95288c5a5ae97a683858` |
| `test-workloads-pipeline` | 0 | 44.02 | `0e0e5a92dbe95e7d142c26a15d3a0f37415ad1f143b20d80f52bafb7ac66fa77` |
| `test-persistent-native` | 0 | 132.57 | `5504299a3e50147db445307f85d295006035f2dc156f3d3d9e3a302e7f3eab7a` |
| `test-event-dispatch-native` | 0 | 82.91 | `fa30d41558e1efb8ee46648f30d53e740ccbe144b1a6afe4532ceaa1a2b24176` |
| `test-stream-native` | 0 | 28.45 | `bf96d1123add97331cb8ee4ce2863453c82c467ebf1fc9d9dde529bf3781bb2a` |
| `test-phase6b-concurrency-native` | 0 | 11.86 | `7cfef5d66ad96dbe9a05f5988844ee36ad240eb0904de3799940b4920c71d3ff` |
| `test-phase6c-auto-native` | 0 | 99.81 | `4e35b4d4b3ed5bfc405d8d31cdb9487b34a33d5aaefa6e0d7c82846f7da1d0d6` |

A fresh Colab session on January 1, 2027 identified a Tesla T4 (15,360 MiB
reported by nvidia-smi, driver 580.82.07, CUDA toolkit 13.0 V13.0.88).
The rerun of the original Phase 7C gate still exited 2 (23.86 s, log
SHA-256 `5139e2f0e9c93913a7d5848931110d0206d46a2ccafc1c756e9090bbd9dd131f`).
It confirmed the disabled-device rejection and CPU progress, and all
three native CUDA tasks returned exit 0, state 2 on worker 33, with
native verified digests matching CPU references. The final assertion
required the unbudgeted `worker_cuda_capability` event, although the
configured memory-admission worker correctly logs
`gpu_memory_capability` (worker 33, 67,108,864 bytes).
The new fixture now checks the structured event, worker ID and exact
budget. Task result, device, reference digest and negative checks are
unchanged. The corrected non-documentation index tree is
`3ee325e23a899cb86440faba4aea0d4565f18e0b`; the local CPU gate passed
again with this change. No existing research verifier was modified.

Corrected smoke test (exit 0, log SHA-256
`8f283d6ace2e93e1b755b30bd91ef8808132a70c6c7ca5764d4c60413c00020e`):
physical capability 7.5, logical device 0, no registration when the device
was hidden, pending CUDA task and successful CPU progress. The three
native results on worker 33 exactly matched the CPU reference digests:

| Workload | Size | Seed | Digest |
|---|---:|---:|---|
| vadd | 257 | 7001 | `19557e96d8fb920e` |
| reduce | 65537 | 7001 | `f61646a4c48a3275` |
| matmul | 33 | 7001 | `0c67da3e4905dfb7` |

The original candidate's second `test-auto-adaptive-native` run again
exited 2 (153.59 s, log SHA-256
`5b0fe440e47fa87da72e8eddf89ad188bd43aa9907b780f75839f78710cd927f`).
All 144 tasks and 4,704 records were collected across 12 bursts. The
unchanged independent verifier failed with
`ValueError: no observed simultaneous worker occupancy`.
Its existing `--diagnose-overlap` mode returned exit 1 with 11/12 bursts
overlapping, 72 adaptive updates, and nine confidence-margin
dispatches. The only zero-overlap burst in this replay was
confidence-EFT / seed 6103 (8 CPU + 4 CUDA tasks). All other replay
checks completed. Diagnostic JSON SHA-256:
`003837f34af81d60201e3d0b91cc26a3a58afd39aadd39d7714ad5f477244c8d`.

### Follow-up diagnosis and unchanged strict repeat

The second run's retained coordinator-event trace explains the
confidence-EFT / 6103 failure directly. Times below are microseconds
relative to its first dispatch, not kernel-only measurements.

| Task | Worker | Dispatch | Completion |
|---|---|---:|---:|
| 2 | CPU | 0 | 16,475 |
| 1 | CUDA | 143,040 | 1,028,930 |
| 3 | CPU | 1,056,558 | 1,093,292 |
| 4 | CUDA | 1,199,555 | 2,086,002 |
| 5 | CPU | 2,113,306 | 2,129,389 |
| 10 | CUDA | 2,256,043 | 3,132,676 |
| 6 | CPU | 3,169,390 | 3,206,108 |
| 11 | CUDA | 3,312,479 | 4,128,434 |
| 7 | CPU | 4,225,913 | 4,242,743 |

The remaining three tasks ran on CPU only. These measured occupied-slot
intervals have no intersection: the 1.05-second independent polling
cycles put the short CPU tasks between GPU tasks. This is not a
failed workload or digest mismatch and does not by itself prove a
scheduler correctness defect. Controlled progress and natural overlap
are different properties. The existing strict verifier was not relaxed.

The third unchanged `test-auto-adaptive-native` run on the corrected
candidate tree exited 2 in 144.93 s (log SHA-256
`d9d82d0362ed0571dc907b79ec881b9e7a31c9ac6ed2faa8bf0e6a3c682e5b21`).
All 144 tasks, 4,704 workload records, 72 adaptive updates and nine
confidence-margin dispatches again passed independent replay. The strict
overlap gate, however, found 10/12 bursts overlapping. The zero-overlap
cells had changed to confidence-EFT / seed 6102 and static-EFT / seed
6103. Diagnostic exit 1, SHA-256
`e73d4982be90a747b24e44cb52696087d2097f2c80257139fbdc825d3c2cf954`.
This demonstrates run-dependent overlap rather than a seed-specific
failure. No change to the original polling gate or archived evidence
was made.

### Separate event-driven strict development gate

`make test-phase7c-event-adaptive-native` uses the same three seeds,
four policies, calibrated workload matrix, workload digests and frozen
strict verifier. It calls the existing event-dispatch path, verifies
event dispatch/result counts, and records transport metadata in a fresh
evidence directory. The new gate retains the positive-overlap
requirement for **every** burst, with nonzero exit on any failure.
The runtime's event path parks workers and delivers work over their
waiting connections rather than depending on their periodic polling
phase. Its standard 16 MiB GPU admission budget is part of that path.
This is a distinct experimental transport, not a retest of the original
polling protocol or a Kubernetes device-plugin cluster result.

The separate event-driven test passed on the physical Tesla T4 on
January 1, 2027. The new script's tested SHA-256 is
`e255917e11eaf0917f7cc70aa3ac61093cab0ebfb46001da7b3a85fdd249b6cd`.
The corrected Phase 7C runtime tree was unchanged. The script ran directly
with the existing physical binaries (116.96 s, exit 0). It collected
144 verified tasks, 4,704 records, 72 adaptive updates, and seven
confidence-margin dispatches. The original verifier, invoked again
independently at the command line without diagnostic mode, also exited 0.

| Seed | Policy | Overlap (microseconds) |
|---|---|---:|
| 6101 | confidence-EFT | 259,542 |
| 6101 | static-EFT | 262,309 |
| 6101 | adaptive-EFT | 232,572 |
| 6101 | idle-static | 5,573,821 |
| 6102 | confidence-EFT | 3,527,094 |
| 6102 | static-EFT | 4,452,824 |
| 6102 | adaptive-EFT | 3,715,993 |
| 6102 | idle-static | 5,570,774 |
| 6103 | adaptive-EFT | 1,381,446 |
| 6103 | static-EFT | 352,194 |
| 6103 | confidence-EFT | 256,454 |
| 6103 | idle-static | 5,164,575 |

All 12 bursts had positive occupied-slot overlap. Log SHA-256
`5de4da9858141a375f0dd279a34e0d26912b0f27afb477246ba0ff1fcb5c870e`;
verified summary SHA-256
`d1bbe63a4548a9f9390fd53823e95c1f107c5968dcb869ae0ce12ffbb129a57c`.
The local negative fixture also rejected a CPU-only executable presented
as CUDA (probe exit 3, zero native tasks, failed collection status).
The live Colab session created a 370,621-byte follow-up archive containing
the second and third polling runs and new event-run evidence; SHA-256
`e63cb41a33fbcd1af351a2d6efe6d5b7a2cfc21dcbd718816b6a44d02dfbf482`.
The notebook retains the observed results; the follow-up ZIP remains in
Colab session storage, not a durable repository attachment.

The event-driven result is a single full-matrix pass, not a guarantee of
overlap on every future trace. It does not convert the three failed
legacy polling tests into passes.

Across the staged testing, twelve of the thirteen distinct physical gates
have a passing result; the original strict polling natural-overlap gate
remains failed (three runs). The new event-driven gate passed the same
strict verification criterion.
The ten original passing gates were not rerun after the smoke-test-only
correction. This is a development candidate, not a claim of universal
concurrency or a fully green GPU audit. The original raw archive was
lost on session reset; the new 126,847-byte retest archive was generated
in Colab (SHA-256
`be76018e2aaaf0da5ea1372c8990b106dd3535036c9631abb6dfc2c13ea6fc45`),
but its browser download did not complete. The notebook's saved
output retains the exact gate summary, failure text, corrected result
and diagnostic output.

No Kubernetes GPU allocation or container runtime injection is inferred
from this host-level test.

## CI and remaining proof

The Phase 7C workflow has five expected jobs: native CPU regressions,
Helm kind, Go API and race, operator kind, CUDA image build/negative
probe. New live CPU-only kind tests require a real scheduler to leave the
GPU Pod unscheduled specifically due to the NVIDIA extended resource,
continue CPU execution, and converge on scale-to-zero. The native
CUDA image compile gate verifies a CPU probe and an exit-3 CUDA-unavailable
diagnostic with no allocation, not just a Docker failure.

These new Docker and kind jobs are **not run locally**; they require
exact-commit GitHub Actions success after publication. Full physical
Kubernetes GPU deployment additionally requires a real device-plugin
cluster and is not part of the Colab test. No throughput improvement,
multi-node GPU scale, AI serving, global VRAM isolation, or HA claim
follows from any of these bounded fixtures.
