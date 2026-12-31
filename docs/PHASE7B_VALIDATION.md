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
