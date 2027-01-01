# Phase 7B validation ledger

Date: 2026-12-31. Development candidate built on
`b8ee8637739a3f7dede99450f876a3186130526f`; the local source base's
Git tree was checked against the remote tree
`a3a8df4274ac2dc79eb90e991d1507ae3846d2cf`.
No native C/CUDA implementation, research result, or research release
asset changes are included in Phase 7B. The previous
[Phase 7A CI](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/52940746917)
completed both jobs successfully, including the actual CPU workload and
coordinator Pod recovery in kind.

## Executed locally for this candidate

| Check | Result |
|---|---|
| `make -j2 all workloads` | Passed; zero compiler warnings |
| `make test` | Passed; all tests passed |
| `make test-workloads-runtime test-phase5c test-phase6c-auto-cpu` | Passed; 3 native digests, 6 analysis tests, 8 controlled CPU cases |
| `python3 tests/test_phase7a_worker_entrypoint.py` | 5/5 passed |
| `python3 tests/phase7a_local_smoke.py` | Passed; verified digest `4c7cad57211e5d3d`, authenticated admin, rejection, re-registration and restart recovery |
| `bash scripts/verify_research.sh` | Passed; archived evidence replay, not new CUDA measurements |
| `helm lint --strict packaging/helm/idr` | Passed |
| `bash scripts/check_phase7b_chart.sh` | Passed; exact manifest parity after YAML parsing |
| `go mod verify`, `go vet ./...` | Passed |
| `go test -race -count=1 ./...` | Passed |
| `go test -race -count=1 -v -tags=integration ./...` | Passed against Kubernetes 1.32.0 kube-apiserver and etcd |
| `CGO_ENABLED=0 go build -trimpath ./cmd/idr-operator` | Passed; statically linked Linux amd64 executable |

Go commands ran from `operator/` using Go 1.25.5. The envtest binary
archive was SHA-512 checked against the upstream controller-tools
envtest v1.32.0 release asset. The initial envtest attempt failed before
API testing: the API server could not discover a suitable default network
route in the isolated runner. Binding its advertised address to
127.0.0.1 resolved startup; no acceptance assertion was removed.
The final race-enabled integration test passed.

## Actual API integration checks

The isolated API server accepted the CRD and defaults, rejected invalid
replica counts and names and a mutated credential reference, and allocated
a real ClusterIP. The tests checked:

- Ownership and no-op idempotence (child and CR resourceVersions).
- Real server-side apply for scaling and drift repair.
- Generation/replica status gates using a synthetic StatefulSet status
  fixture, not live Pods.
- Service replacement rollout marker, retained-claim identity and refusal
  to adopt foreign children or stale claims.
- The deployed Role, RoleBinding, Deployment and ServiceAccount were
  accepted by the API server. An impersonated service account could not
  read Secrets or access another namespace's StatefulSets.
- The actual informer/queue created children, scaled workers' desired
  replicas and repaired a deleted Service under scoped RBAC.

## Pending publication gates

This runner has no Docker engine/kind cluster. Neither the operator
container image nor live Phase 7B workload, scaling, recovery and owner
garbage-collection gate was executed here. The updated cloud-native
workflow retains both Phase 7A jobs and adds the Go/API-server job and
independent live kind operator job. All four jobs on the published
candidate must pass before declaring Phase 7B complete.

The API-only test has no kubelet, controller-manager or scheduled Pods.
The CPU control and Phase 7A evidence are not new GPU, AI inference,
placement or production scalability evidence.


## Published Phase 7B CI and transport follow-up (2026-12-31)

Commit `69dbb144a90fc0fd28e6229be8f21a8697f745ba`,
[workflow run 52947086975](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/52947086975):
three of four jobs passed. In particular, the live operator kind job
completed its verified native digest, scale-up/drift repair, quiescent
scale-down, Service recreation/worker rollout, coordinator StatefulSet
recovery with retained WAL/PVC, and owner garbage collection. The Go/API
and native regressions also passed. The independent Phase 7A Helm smoke
failed at the post-coordinator-replacement gate: **Two distinct active
workers not observed**. The recovered coordinator repeatedly reported only
one worker. Worker 2 logged `task_request_failed` and no subsequent
progress. This demonstrates non-progress, not the precise stalled syscall.

The follow-up covers a concrete vulnerability in the polling control
transport: blocking connect/send/receive had no timeout. Two new Linux
loopback fixtures failed against the original published binary:

- A full TCP accept queue: `Timed out: bounded connect to full accept queue`.
- A transparent proxy held the old authenticated worker connection open
  and blackholed traffic while the real coordinator restarted: `worker did
  not abandon the blackholed connection`.

Both pass against the corrected native worker with four-second stalled
syscall timeouts; the proxy fixture uses real authentication, verifies the
first durable task after coordinator restart and completes a second task
with the same worker process and verified numerical digest. The new
`make test-worker-transport-recovery` target is part of `make test`.
The original kind acceptance threshold is unchanged; its timeout
diagnostic now includes the last observed worker registry. This is a
development native transport behavior change, not a new CUDA experiment
or a change to research artifacts. It does not guarantee absolute
frame/RPC latency under partial traffic; separate child-result TCP
connections are not changed.

The correction must pass all four exact-commit cloud-native CI jobs;
the initial operator kind success is retained historical evidence, not
proof that the replacement commit already passed.

Local follow-up checks on the corrected development tree (Linux, CPU only):
clean native build without compiler warnings; both transport fault fixtures
passed; full `make test` passed; `make test-workloads-runtime test-phase5c
test-phase6c-auto-cpu` passed (three verified workload digests, six analysis
tests, eight controlled CPU cases). All five worker-entrypoint tests and
the authenticated Phase 7A loopback recovery passed, including the
replacement worker identity, retained result, monotonic task ID and new
verified completion. `scripts/verify_research.sh` reproduced archived
checksums, the 240 paired contrasts and both retained Phase 6C summaries.
Helm lint, embedded-chart parity and shell syntax checks passed.
No new native CUDA or live Kubernetes run is claimed for the correction.

### Published correction result

The corrected commit `26d117e1bc84a1a6a2e14c2f8ad344b082758beb`
passed all four jobs in [CI run 52959083677](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/52959083677): native CPU, Helm kind, Go/API-server and operator kind. This confirms the unchanged strict recovery gate on that commit, not on subsequent candidates.
