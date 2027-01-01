# Phase 7A: Kubernetes-native CPU deployment

**Development preview**, not a production cluster scheduler or a GPU
evaluation. The new development line retains the C runtime and the frozen
v0.9 research release; no archived source or results are changed.
The initial Phase 7A native source change was a pre-authentication command-classifier
fix in `src/runtime_server.c`: signed argument-free admin commands (such
as WORKERS) are recognized at an exact keyword boundary; HMAC verification
and exact unsigned dispatch remain mandatory. This fixes secure
administration without changing scheduling, WAL or research algorithms.

The Phase 7B follow-up also changes `src/worker_connection.c`: the
[published Phase 7B Helm-kind job](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/52947086975/job/163927232851)
lost progress of one polling worker after coordinator replacement. A
blackholed TCP fixture reproduced the same failure class locally; the log
does not establish the exact blocked system call on that runner. Legacy
polling control-plane sockets now use four-second send/receive timeouts
and both modes set the timeout before connecting (Linux blocking connect).
The existing event-mode four-second I/O timeout is retained. On transport
failure the existing retry/re-registration path handles the fresh socket.
The correction changes failure timing, not HMAC, admission, scheduling,
lease/accept/result rules or stored evidence. These are per-stalled-syscall
timeouts, not an absolute request deadline or a change to separate
fork-child result-reporting sockets. The new regression gate is
`make test-worker-transport-recovery`; the original strict two-active-worker
Helm recovery gate remains required.

## Deployment design
- A single coordinator StatefulSet uses one persistent volume claim for
  the WAL, snapshots, and manifest. Never scale the coordinator above one:
  this chart does not configure HA, consensus, or a shared/multi-writer WAL.
- A regular IPv4 ClusterIP Service is the worker connection endpoint.
  StatefulSet governing headless Services provide stable Pod identities.
- Worker StatefulSet ordinal 0 maps to ID 1, ordinal 1 to ID 2, and so
  on up to 32. Each worker registers as a dedicated native CPU worker
  with one execution slot. The chart is CPU-only by default. Phase 7C adds an optional dedicated
  NVIDIA GPU pool (see [GPU deployment](GPU_KUBERNETES.md)); no GPU
  emulation, auto placement or model inference is enabled.
- The current runtime connects to numeric IPv4 endpoints. A packaging-only
  worker entrypoint resolves the coordinator Service once and passes its
  stable virtual IPv4 address to the existing worker. If the Service itself
  is deleted/recreated, restart the workers so they resolve it again.
  Observe registration through `idrctl --json workers`, not merely Pod Ready.
- Service-link environment variable injection is disabled in all Pod
  templates (`enableServiceLinks: false`). The initial Phase 7A kind
  [CI run](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/52937038350)
  failed: the Service named `idr-coordinator` injected
  `IDR_COORDINATOR_PORT=tcp://<ClusterIP>:5001` into the coordinator
  container, while IDR validates the endpoint as an integer. The existing
  validator's diagnostic mentions `IDR_PORT` even when a different
  integer setting is invalid. Both roles now specify the numeric
  coordinator port; local clients in the coordinator Pod use loopback.
  The native regression job passed in that run. The correction is
  packaging-only; the invalid endpoint remains rejected. The corrected
  [kind and native CI](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/52940746917)
  passed both acceptance jobs.
- Kubernetes probes use the coordinator's existing `/health` and
  `/ready` endpoints. Workers do not implement an independent health
  endpoint; Pod readiness is not a worker registration assertion.
- CPU workloads use a fixed exact executable-path allowlist and validate
  input/output using the existing native workload contract. Execution runs
  under a non-root UID with default seccomp, all capabilities dropped,
  no service-account token, and a read-only container root filesystem.
  The coordinator data volume and each Pod's temporary volume are writable.
  Both roles currently require both shared HMAC secrets by runtime contract.

Kubernetes enforces container CPU/memory limits; IDR's existing host
resource discovery is NOT cgroup-aware in this development phase. The
dedicated one-slot worker setting is a concurrency cap, not a CPU or
memory isolation claim. Kubernetes can run the C process but cannot make
its execution or recovery exactly-once.

## Prerequisites

Docker, kind (or another IPv4-capable Kubernetes 1.28+ cluster),
kubectl, Helm 3, OpenSSL and Python 3. An existing cluster needs a working
default dynamic StorageClass (or set `coordinator.storage.storageClass`).
No NVIDIA GPU or paid cloud service is required.

The development image has a CPU workload binary and CPU client tools.
It does not contain the CUDA toolkit or CUDA execution binary.

## Reproduce the automated test (recommended)

From the repository root:

```bash
bash scripts/phase7a_kind_smoke.sh
```

This uses an isolated temporary kubeconfig and creates a new disposable
kind cluster. It runs Helm lint, server-side dry-run, restricted Pod
Security admission, real native CPU workload execution, authenticated
task submission/query, a negative allowlist test, worker replacement,
and graceful coordinator Pod replacement with PVC recovery. It verifies
both the exit state and numerical result digest for the first task.
It cleans up only its own test cluster and image. The check is not an
abrupt kill, a multi-node failure, a GPU test, or a high-availability test.
A successful initial Pod start alone does not count as passing the smoke.

The GitHub Actions workflow `.github/workflows/cloud-native.yml` runs the
same check and a separate full native regression job (`make test`), including the local
process-level worker adapter/restart smoke (`python3 tests/phase7a_local_smoke.py`).
Report the result only
after the respective job succeeds.

## Manual installation on a dedicated kind cluster

The following commands assume a new test-only cluster. Do not apply to a
shared or production cluster. For Windows/WSL, run from the Linux shell.

```bash
kind create cluster --name idr-dev --wait 120s
docker build -f packaging/Dockerfile -t idr:phase7a .
kind load docker-image idr:phase7a --name idr-dev
kubectl --context kind-idr-dev create namespace idr
kubectl --context kind-idr-dev label namespace idr \
  pod-security.kubernetes.io/enforce=restricted

kubectl --context kind-idr-dev -n idr create secret generic idr-auth \
  --from-literal=worker-secret="$(openssl rand -hex 32)" \
  --from-literal=client-secret="$(openssl rand -hex 32)"

helm --kube-context kind-idr-dev lint packaging/helm/idr --strict
helm --kube-context kind-idr-dev upgrade --install idr packaging/helm/idr \
  --namespace idr --set image.pullPolicy=Never --wait --timeout 4m

kubectl --context kind-idr-dev -n idr get pods,pvc,services
kubectl --context kind-idr-dev -n idr exec idr-coordinator-0 -- idrctl --json workers
kubectl --context kind-idr-dev -n idr exec idr-coordinator-0 -- \
  client_submit --timeout 20 /usr/local/bin/idr-workload cpu vadd 128 7 0 1
# Replace TASK_ID with the integer in SUBMIT_ACK.
kubectl --context kind-idr-dev -n idr exec idr-coordinator-0 -- client_query TASK_ID
```

Wait for both workers to report `active` before submitting. The client
query returns a terminal result as `QUERY_RESULT|id|worker|exit|state`;
successful completion requires exit 0 and state 2, not just exit 0 from
the query tool. The worker's JSON log contains the numerical digest.
The default image uses the existing polling protocol; event-driven CUDA
and AI inference integrations are future development work on Kubernetes.
Phase 7C adds an explicit opt-in polling CUDA worker pool.

Inspect metrics via an explicitly local port-forward:

```bash
kubectl --context kind-idr-dev -n idr port-forward svc/idr-coordinator 8080:8080
# in a second terminal
curl -fsS http://127.0.0.1:8080/ready
curl -fsS http://127.0.0.1:8080/metrics
```

Change `worker.replicas` (1–32) with Helm in a quiescent dev cluster.
Do not scale down running work or manually scale the coordinator; worker
lease/re-registration and safe draining during scale operations are
separate follow-ups. Helm uninstall retains the StatefulSet-generated
PVC; deleting the namespace or cluster destroys local test data. Back up
durable state first if it matters.

```bash
kind delete cluster --name idr-dev
```

## Security and scope limitations

The Service is internal (no NodePort, LoadBalancer, or Ingress). That is
**not a network security boundary**. HMAC authenticates the runtime wire
messages but does not encrypt them. The metrics endpoint is unauthenticated.
Use a trusted, isolated development cluster/namespace. The shared worker
and client secrets are readable inside the respective containers; do not
submit untrusted code. Restricted Pod Security and an executable-path
allowlist reduce exposure but are not a multi-tenant sandbox. Production
would require a threat model, per-role credential isolation, TLS,
enforced NetworkPolicies, secret rotation, stronger isolation, backups
and storage/HA validation.

This phase does not benchmark Kubernetes, GPUs, inference, or cluster
scale. No new hardware claims are added to the research manuscript.
See the original [release notes](../research/RELEASE_NOTES.md) for
archived research evidence. Phase 7B builds on the completed packaging/recovery gates; see the
[Go operator guide](OPERATOR.md).
