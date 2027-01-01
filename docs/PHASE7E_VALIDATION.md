# Phase 7E validation ledger

## Source identity and scope

The public base is `1ccf38a873f5936f5ee5ba2131e2b6d27ed16885` on
`development/cloud-native-ai-v1.0`. Its [cloud-native CI run](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/53172276425)
passed all five jobs. The subsequent candidate-status README commit
`0dd841c6052e8fff2e2ef3ce73c396ac376fc535` changes only README.md;
the candidate code is unchanged from the physical test. The README-only
[main CI](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/53181446694)
passed 10/10 jobs and the [development CI](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/53181531483)
passed 5/5 jobs; neither ran unpublished Phase 7E source.

The tested code patch SHA-256 is
`cd00da2949b797d930bd916b631f66c99fec3342051b86fcfb408eb867c4e7c3`.
The Colab notebook verified this checksum, cloned the public development
branch, checked out the exact base commit, checked and applied the patch
with `git apply --index`, and produced tested source tree
`ebfbe525de0e8379027f0e82d3b279860b7c36a3`. The guide, ledger and
README status text are documentation-only additions. The separate frozen
v0.9 research release, experimental evidence and scheduler algorithms
are unmodified. This phase does not add trained-model results.

Hardware: Google Colab Tesla T4, driver 580.82.07, 15,360 MiB reported,
compute capability 7.5, nvcc 13.0.88; compile flags SM75 plus compute_75.
The CUDA fixtures start the actual CUDA engine, do not silently fall
back to CPU, and test arena admission. A file chooser transport stall
interrupted the first transfer attempt before tests ran; the successful
run used a checksum-verified compressed patch in a new notebook cell.

## Local gates

| Gate | Result |
|---|---|
| Clean native CPU build and full make test | Pass (exit 0; no compiler warning found in build log) |
| Native CPU workload and runtime integration | Pass |
| Phase 5C analysis and Phase 6C controlled CPU | 6 unit tests and 8 placement cases pass |
| Phase 7A adapter and loopback recovery | 7 tests and loopback integration pass |
| Phase 7C unavailable-GPU worker control | Pass |
| Frozen research artifact verification | Pass, not a fresh CUDA rerun |
| Phase 7D and 7E focused inference | 6 + 6 pass |
| Combined ASan/UBSan inference suite | 6 + 6 pass, leak detection disabled |
| Core ASan/UBSan and UBSan scripts | Both exit 0; leak detection disabled |
| Go module verify, vet, race, static build | Pass |
| Real Kubernetes API-server and etcd integration | Pass, no kubelet or scheduler |
| Helm parity, lint, GPU chart validation | Pass |
| Separate checkpoint CLI startup + HTTP health/infer identity | Pass |

The complete local CPU regression preceded the final CLI-only edge-case
correction (empty checkpoint arguments must fail closed). The final
focused CPU and sanitizer tests and Colab tests include that correction.
The operator and Helm files are not changed. Docker builds and kind
deployment/lifecycle tests could not be freshly run locally because a
container engine was unavailable. Those jobs remain required in candidate
CI; the previous public base CI is not a substitute. Live physical GPU
Kubernetes device-plugin scheduling is outside these checks.

## Colab new and regression inference suites

| Target | Tests | Exit | Full Colab stdout/stderr SHA-256 |
|---|---:|---:|---|
| test-phase7d-cpu | 6 | 0 | `17d813e1c169b9661154d12d5f3800315e7a2a4e7adc371a73db8f4eaec80d07` |
| test-phase7e-cpu | 6 | 0 | `86f816921067e9880ccb31ab75522d410dfce0223c277d66b5a48f54ee9f9409` |
| test-phase7d-native | 6 | 0 | `cd2498aeaf2448e2a818ccef50378eeba59fdf81fec76d327f18875bee94fdee` |
| test-phase7e-native | 6 | 0 | `66d4eac0c0b01c59064de57f49cbbf4c273166fe4c2d5d33f410793999b3b96e` |

Each Phase 7E backend checked two distinct fixture checkpoints, 86
independent-reference native inference rows plus deterministic repeats,
and 32 concurrent-client HTTP requests (logits and model digest identity).
The test rejected malformed native payloads, invalid/nonfinite weights,
tampered files, missing digest/empty options, and incompatible CLI
options. The CUDA fixture rejected 23,839 bytes and admitted 23,840.
The test fixtures are not trained models. The SHA-256 verification is
byte-integrity pinning, not a signature or an assurance of model origin.
No inference-throughput superiority claim is made.

## Inherited native audit

The unmodified physical audit independently attempted all thirteen inherited
native gates: **13/13 passed**. The GPU probe, compiler report and
CUDA build also passed. This is a single replay on the tested source, not
a guarantee of timing repeatability. Historical failures are retained.

| Gate | Exit | Seconds | Log SHA-256 |
|---|---:|---:|---|
| `nvidia-smi` | 0 | 0.25 | `2172de16dc3e4eb635a1ae735a900df67f4cfd89396fd65c2b82fa98ce7238b6` |
| `nvcc-version` | 0 | 0.0 | `fc7ce0c80d28ed925fd490dc4e3915ce620fcf115f965189688c6f049243aad5` |
| `build` | 0 | 9.08 | `19fc0958ec99070e2cd634472fb96f7d48a39323a120874c9d5de07ea5096ae1` |
| `test-phase7c-native` | 0 | 14.57 | `8f283d6ace2e93e1b755b30bd91ef8808132a70c6c7ca5764d4c60413c00020e` |
| `test-workloads-cuda` | 0 | 8.14 | `0e5a93f508bf1b567f7a2c7202d99fe770ef4a62b4520ca27a37b5363e391e75` |
| `test-cuda-routing-native` | 0 | 8.02 | `e7308ebc014a00d8c7f2a5e95f50a51383429852992ce16b06e83a194cd61acb` |
| `test-gpu-memory-native` | 0 | 43.96 | `df7494617ec19fb94769e8e1cf3f988391846cfb17a11f14ed53d25c2d1c6ef5` |
| `test-auto-placement-native` | 0 | 76.84 | `db13144731970fa4e96b895a8ea37b2721d7e46847c9b355eafab9d00b1a0e74` |
| `test-auto-adaptive-native` | 0 | 146.62 | `f5a54178153fde78b9798cedcb7b63691ea0fc5fe0660d128f28ba58ac7ed5f4` |
| `test-workloads-pipeline` | 0 | 44.79 | `ae7fab1528d5beec6c07866cebc24eb699a01cd983060761e0ccb75216ad8755` |
| `test-persistent-native` | 0 | 133.17 | `8ddd03723636c9c71a7d0bb8a177f986aa08c01963d2c3241453739eda237bd5` |
| `test-event-dispatch-native` | 0 | 84.14 | `c8c58d031263217d716895272b5d28c61f0bd5267e9f8ade29aba968431322f4` |
| `test-stream-native` | 0 | 29.29 | `f58e4058dc7092dd76493355e425614637235127730c7d56f1cb43a2a02d996c` |
| `test-phase6b-concurrency-native` | 0 | 12.19 | `2c60fd7dde1a31926aa6904b1e6371201b68fe8a8847a670c347695e93d7fe7f` |
| `test-phase6c-auto-native` | 0 | 97.4 | `4e35b4d4b3ed5bfc405d8d31cdb9487b34a33d5aaefa6e0d7c82846f7da1d0d6` |
| `test-phase7c-event-adaptive-native` | 0 | 118.87 | `476e21ad39d6a9e3504f302b49154644f11ad835f5e1555c956e82fc0dd2b738` |

Both strict adaptive replays passed on this run. Earlier zero-overlap
failures are not retroactively reclassified. No claim of simultaneous
kernel execution, universal overlap or scheduling superiority is made.

## Physical CUDA CLI and evidence

An additional Colab CUDA service startup using the documented checkpoint
converter and 23,840-byte arena succeeded. The real loopback health and
infer responses contained the same pinned digest
`1ec7f8279385090d1c74212e21af48bf46d0aa905c706f100fefd6c7f73fdf8b`.
All eight output logits matched the local CPU smoke result within 1e-5.

The notebook constructed an archive of the full Colab console logs,
gate summary and tested patch, 28,902 bytes, SHA-256
`3dda3f6344cc49187eebf66de8f992e5c7f0052ee32c31ad252216faa900b906`.
The download handshake timed out; the actual ZIP could not be recovered
to the local workspace. The local handoff therefore contains a transcription
of the notebook's observed gate status and SHA-256 manifest, not an
independently rehashed copy of the original Colab raw-log archive. The full
archive was generated in the Colab runtime; the notebook records the test
commands and results. The raw GPU replay datasets are not included.
