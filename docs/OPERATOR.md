# Phase 7B — Namespace-scoped Kubernetes operator

**Experimental development; CPU-only by default.** This Go controller adds a Kubernetes
control plane around the existing C runtime; it does not replace IDR's
scheduler, change WAL/recovery semantics, alter the native CUDA algorithms, or
alter any archived research evidence. The previously published v0.9
research tag is frozen. The initial operator change retained native
version `1.0.0-dev.7a`; a subsequent transport recovery correction bumps
the development binary to `1.0.0-dev.7b.1`. See
[the validation ledger](PHASE7B_VALIDATION.md) for the CI failure and
reproduction; the control-plane implementation is unchanged.

## Architecture

```mermaid
flowchart TD
    CR[IDRCluster custom resource] -->|watch and rate-limited queue| OP[Go operator]
    OP -->|create or reconcile owned resources| S[4 Services]
    OP --> CS[1 coordinator StatefulSet]
    OP --> WS[1–32 CPU worker replicas in StatefulSet]
    OP --> GS[0–32 GPU worker replicas in StatefulSet]
    GS -->|authenticated IDR TCP protocol| S
    CS --> PVC[(Retained WAL PVC)]
    WS -->|authenticated IDR TCP protocol| S
    S --> CS
    OP -->|observed generation and conditions| CR
```

The v1alpha1 API is `runtime.pavankumargp6.github.io`. Its namespaced
`IDRCluster` object declares the CPU runtime image, image pull policy,
1–32 workers, and an existing Secret name. Default CPU worker count is two. Phase 7C adds optional
`gpuWorkerReplicas` (0–32, default zero), `gpuImage` and
`gpuImagePullPolicy`; see [GPU deployment](GPU_KUBERNETES.md).
The Secret reference is immutable. The default coordinator is always one
replica with a 1 GiB RWO claim and the cluster's default StorageClass.
Multiple cluster names are supported in the same watched namespace, but
this is a trusted-development model, not multi-tenant isolation.

The operator watches CR events using client-go's dynamic informer and a
single rate-limited queue. Live reconciliation retries errors and requeues
healthy resources every five seconds to check owned children. It creates
four Services and three StatefulSets from an embedded default Helm render.
The chart parity test detects drift between the generated asset and Helm.
The operator sets ownership, image/Secret references, replicas, explicit
claim retention, and the coordinator Service UID rollout marker; it uses
server-side apply on existing **owned** objects, with the live UID and
resourceVersion, and preserves API-assigned/defaulted fields. It does not
adopt existing Helm or foreign resources, delete children to force updates,
or reconcile an entire arbitrary Pod spec supplied by a CR author.

The coordinator PVC template carries the CR UID and explicitly specifies
Retain on StatefulSet deletion and scaling. A matching retained PVC can
be reused after deletion of the owned coordinator StatefulSet. A new CR
with the same name but a different UID refuses the old claim; review and
back up the retained state rather than relabeling or deleting it casually.
Deletion of the CR relies on normal Kubernetes owner-reference garbage
collection for Services and StatefulSets. A retained PVC is **not** a backup;
namespace or cluster deletion can still destroy it.

If the coordinator Service is deleted/recreated, its UID changes. The
operator updates the worker Pod template annotation to roll workers and
resolve the new IPv4 Service address at startup. Only operate on quiescent
workloads: the controller does not implement application-aware draining,
zero-downtime image upgrades, or safe in-flight scale-down. It deliberately
does not install NVIDIA drivers, device plugins, NFD, HA or leader
election. Phase 7C requests a device-plugin-advertised GPU resource for
each GPU worker, rather than managing the devices themselves.

### Status semantics

`status.observedGeneration`, `desiredWorkers`, `readyWorkers`,
`desiredGPUWorkers`, `readyGPUWorkers`, `coordinatorReady`, and `KubernetesReady` report the controller's observation
of StatefulSet generations and ready/current/updated replica counts. The
condition is **not** a native IDR worker-registration or numerical
correctness assertion. Check actual worker registration with
`idrctl --json workers` and run a verified native workload separately.
Errors are surfaced as `ReconcileError`; no-op reconciles do not churn status.
Status can be stale between reconciliations or during control-plane failures.

## Validation

Phase 7A's corrected [kind and native CI](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/52940746917)
passed both jobs, including the verified CPU digest, command rejection,
worker replacement and completed-result WAL recovery.

The Phase 7B test layers are deliberately distinct:

- Go unit tests cover validation, chart-derived desired resources and
  readiness. Race tests, go vet and static-binary build are separate checks.
- `scripts/phase7b_envtest.sh` runs against a **real kube-apiserver and etcd**
  (Kubernetes 1.32 envtest), exercising CRD admission/defaults, real
  server-side apply, API-allocated Service IP, idempotence, ownership,
  retention, scoped RBAC, informer-driven scale and periodic repair.
  StatefulSet status is a synthetic fixture in this test: envtest has no
  kubelet, controller manager, scheduler, real Pods or physical task run.
- `scripts/phase7b_kind_smoke.sh` is the full CPU Kubernetes acceptance
  gate: real containers and registered workers, verified numerical digest,
  quiescent scaling, drift repair, operator restart, Service recreation,
  worker rollout, coordinator StatefulSet recreation with retained result
  and PVC, and owner garbage collection. Phase 7C adds a CPU-only GPU
  unschedulability and scale-to-zero check; the exact Phase 7C CI run
  is required before reporting a live-cluster pass. It uses an independent disposable
  kind cluster, isolated KUBECONFIG and temporary images. Native Phase 7A
  smoke and full regression jobs remain required in cloud-native CI.
  Do not claim this gate passed until the exact workflow run succeeds.

Run the checks on Linux with Go 1.25.5, Helm 3, Python 3 plus PyYAML and
the usual build tools:
```sh
(cd operator && go mod verify && go vet ./... && go test -race ./...)
bash scripts/check_phase7b_chart.sh
bash scripts/phase7b_envtest.sh
# Requires a functioning Docker engine, kind and kubectl:
bash scripts/phase7b_kind_smoke.sh
```

The envtest script downloads version-specific upstream binaries and checks
their pinned SHA-512, or accepts a preverified `KUBEBUILDER_ASSETS`
directory. No paid cloud, GPU, or production kubeconfig is needed.

## Manual demo on a new, disposable cluster

Use a dedicated test cluster and namespace. Do not install the Helm chart
and the operator-managed cluster with the same name in the same namespace.
The cluster must have a working default StorageClass.

```sh
kind create cluster --name idr-operator-demo --wait 120s
docker build -f packaging/Dockerfile -t idr:phase7b .
docker build -f packaging/Dockerfile.operator -t idr-operator:phase7b .
kind load docker-image idr:phase7b idr-operator:phase7b --name idr-operator-demo

kubectl --context kind-idr-operator-demo create namespace idr-demo
kubectl --context kind-idr-operator-demo label namespace idr-demo pod-security.kubernetes.io/enforce=restricted
kubectl --context kind-idr-operator-demo -n idr-demo create secret generic idr-auth \
  --from-literal=worker-secret="$(openssl rand -hex 32)" \
  --from-literal=client-secret="$(openssl rand -hex 32)"
kubectl --context kind-idr-operator-demo apply -f operator/config/crd.yaml
kubectl --context kind-idr-operator-demo wait --for=condition=Established crd/idrclusters.runtime.pavankumargp6.github.io --timeout=90s
kubectl --context kind-idr-operator-demo -n idr-demo apply -f operator/config/controller.yaml
kubectl --context kind-idr-operator-demo -n idr-demo apply -f operator/config/example.yaml
kubectl --context kind-idr-operator-demo -n idr-demo get idrc,pods,pvc
kubectl --context kind-idr-operator-demo -n idr-demo wait --for=condition=KubernetesReady idrc/idr --timeout=180s
kubectl --context kind-idr-operator-demo -n idr-demo exec idr-coordinator-0 -- idrctl --json workers
```

When the runtime reports worker IDs 1 and 2 active, submit a deterministic
CPU task using `client_submit` as in [the Phase 7A guide](KUBERNETES.md).
When all work has completed, change the desired count, then check the current
generation, condition, and runtime registry:
```sh
kubectl --context kind-idr-operator-demo -n idr-demo patch idrc idr --type=merge -p '{"spec":{"workerReplicas":3}}'
kubectl --context kind-idr-operator-demo -n idr-demo get idrc idr -o yaml
kubectl --context kind-idr-operator-demo -n idr-demo exec idr-coordinator-0 -- idrctl --json workers
```

Deletion of the disposable cluster is destructive, including local WAL
storage. Only run the following command if test data is no longer needed:
```sh
kind delete cluster --name idr-operator-demo
```

## Security and scope

The controller uses a namespace Role and one service account, with no
Secret read/list, Pod exec, or PVC create/delete permissions. However, its
ability to create StatefulSets that reference images and Secrets means CR
writers need to be trusted with equivalent workload-creation privileges.
Do not give untrusted users access to this CRD. The operator has one replica
and a Recreate deployment strategy, not leader election. The original
Phase 7A plaintext HMAC, resource discovery and execution isolation
limitations still apply. Neither the API server fixture nor the kind
smoke demonstrates production security, scale, GPU performance, or
placement superiority.
