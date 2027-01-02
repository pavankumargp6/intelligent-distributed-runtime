# Phase 7F validation — checkpoint-pinned Kubernetes inference

Candidate for `development/cloud-native-ai-v1.0`, based on published
Phase 7E commit `bde0ead09d519ee4085ff245a4d7ec3e3a8123d3`.
The [Phase 7E CI run](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/53183705914)
passed all five jobs. This is baseline CI, not CI for the Phase 7F candidate.

## Executed validation

| Gate | Outcome |
| --- | --- |
| Local CPU inference 7D/7E/7F | 6 + 6 + 5 = 17/17 tests |
| Local CPU inference combined ASan/UBSan | 17/17; ASan leak detection disabled |
| Native build, `make test` | Passed |
| `test-workloads-runtime test-phase5c test-phase6c-auto-cpu test-phase7c-cpu` | Passed |
| Phase 7A local CPU integration | Passed |
| Archived `scripts/verify_research.sh` | Passed; no new GPU evidence for the research tag |
| Real Helm 3.17.3 chart checks | 6/6 |
| Real Kubernetes API v1.32.0 and etcd | CPU and CUDA Deployment/Service/NetworkPolicy and restricted Pod dry-run accepted; actual immutable ConfigMap mutation rejected |
| Colab focused CPU inference | 17/17 |
| Colab physical CUDA inference | 17/17 |
| Docker/kind rollout/recovery, CUDA image compilation | Pending the six-job cloud-native CI; no container runtime in local environment |
| Physical GPU Kubernetes allocation | Not run; physical GPU tests were native processes outside Kubernetes |

Focused Phase 7F cases establish exact immutable snapshot, rejection of
nonloopback serving without verified checkpoint, actual pinned HTTP
inference (eight independent reference rows), native child SIGTERM
cleanup, idle-native-child death returning HTTP 503, and bounded
shutdown for pending and new requests. The existing inference and
checkpoint tests were also rerun. No model quality or performance
superiority claim is made.

### Initial local fixture corrections

The first local focused run passed the inherited twelve inference tests;
two of five new serving tests errored because this environment lacks
`/proc/PID/task/PID/children`. Actual child discovery was corrected to
enumerate Linux `/proc/*/status` and verify PPid. The first chart run
passed five of six; the schema-negative test passed duplicate
`--set` flags alongside `--set-string` and did not override the
original pin. The fixture now uses matching flag types. The corrected
full focused CPU and chart suites passed, as did the same focused
serving suite on Colab. These corrections preserve the acceptance
requirements and do not modify runtime algorithms.

### Colab test identity and scope

Fresh clone of published base above, then exact SHA-256-checked patch
of Makefile, VERSION and the four changed/new Python inference files:
`6c9357b23d0515d12e425cb148268c4c73c716c0ae80d6e6a53ca41f1e591a55`.
Git index tree after applying that runtime subset:
`1ad43cb97d9b750587bf5870255739b454758716`.

Tesla T4, 15360 MiB, compute capability 7.5, driver 580.82.07,
CUDA compiler 13.0.88. Each target exited zero.

| Target | Tests | SHA-256 of full Colab log (reported by notebook) |
| --- | ---: | --- |
| test-phase7d-cpu | 6 | `73fbea8d2bade05a136da943278837b8d82c5a37fbe58db6b0f6900313edf7a5` |
| test-phase7e-cpu | 6 | `85bd68ed580d842555731d3221c3f710bb4286c324cae5374da920e14450e820` |
| test-phase7f-cpu | 5 | `b0ad2e487ce54d40ccd67f6ad477907d29a89c02c3f905ffe1bf6f8e3891d48d` |
| test-phase7d-native | 6 | `3aeaa7d13b9e9196412c36a0d6890e7aa1dd9ea95e7e0dbfbf4a2a734fdccd11` |
| test-phase7e-native | 6 | `3005539070b8380a6aaf083eaf2e5e4e5175652915cf2dda84fddee53ced9aaa` |
| test-phase7f-native | 5 | `ba8c8d12d9c31eadac6609794216aab240010e892302d1a337a3c509ca01ecbb` |

These are observed notebook results and reported digests, not a claim
that full Colab logs have been downloaded or independently rehashed
locally. The 13 inherited scheduler GPU gates were not rerun for this
separate inference-serving change; the earlier 7E audit is historical.
The frozen research paper, source and tag are unchanged. The local
tests used a reconstructed checkout with the applicable public baseline
blob identities checked; the Colab run used the actual public commit.

### Pending CI and deployment limitations

The additional disposable CPU kind gate is designed to validate
ClusterIP service requests, good/bad checkpoint rollouts, rollback,
native process failure, Pod replacement and a GPU-unschedulable
negative control. The test source was shell-syntax checked; actual
execution is required on GitHub Actions. Kubernetes dry-run does not
exercise scheduling, kubelet probes, CNI enforcement, or actual
container execution. A physical GPU-backed cluster remains future
validation. Phase 7F does not merge runtime code to main.
