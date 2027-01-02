# Kubernetes-native checkpoint-pinned inference (Phases 7F–7G)

The independently deployed inference appliance is separate from the IDR
coordinator, task workers, WAL and `IDRCluster` operator. It still serves the
fixed FP32 32 → 64 → 8 MLP described in [the inference guide](INFERENCE.md).
It is not a general model runtime, an authenticated service, or a production
SLA.

## Architecture and lifecycle

```text
Trusted weights → IDR checkpoint + SHA-256 → immutable ConfigMap
                                                 │ read-only mount
Same-namespace client → ClusterIP → HTTP batcher → native CPU/CUDA engine
                                   /health        fixed model + bounded arena
                                   /infer         digest + verified logits
```

A separately supplied expected digest is mandatory for network binding.
The HTTP process verifies the exact bounded file snapshot before native
initialization and only starts listening after successful load. No generated
weight fallback is allowed. Each successful response identifies the resident
checkpoint. The seed-based development CLI remains loopback-only.

The chart restricts Pod access (non-root, dropped capabilities, no writable
root filesystem, no ServiceAccount token). The NetworkPolicy allows
same-namespace ingress on TCP 8081 and denies Pod egress; enforcement depends
on the cluster CNI. This is **not an authentication or encryption boundary**;
do not expose this service to untrusted clients or the public internet.
A trusted checkpoint digest establishes byte identity, not authorship or
model accuracy. Pin container images by digest in real deployment.

Startup, readiness and liveness probes use `/health`. Dead native children
are detected even when idle; the HTTP contract returns 503 instead of stale
readiness. SIGTERM stops admission, rejects queued requests and lets the
currently executing batch finish within the bounded engine deadline. The
30-second Pod grace period is best effort, not a guarantee that client
connections survive. A liveness restart revalidates the checkpoint.

## Deploy a CPU fixture

Requirements: Docker, Kubernetes, Helm 3, Python 3; a CPU image accessible
to the cluster. For a disposable local cluster, use the isolated script below.
For an existing namespace, review the security, resource and network policy
settings before deployment. Use unique immutable ConfigMap names per model.

```bash
make inference
docker build -f packaging/Dockerfile.inference --target cpu -t idr-inference:phase7g-cpu .
# Push to a trusted registry or load into the intended local cluster.
# For kind, for example: kind load docker-image idr-inference:phase7g-cpu --name YOUR_CLUSTER

# Independently predictable fixture: all matrices zero, output bias 0.125
python3 -c 'import json; print(json.dumps([0.0]*2624+[0.125]*8))' > model-a.json
digest=$(python3 inference/checkpoint.py --weights-json model-a.json --output model-a.idr)
kubectl create namespace idr-serving
kubectl label namespace idr-serving pod-security.kubernetes.io/enforce=restricted
python3 inference/checkpoint_configmap.py --checkpoint model-a.idr --sha256 "$digest" --name model-a \
  | kubectl -n idr-serving apply -f -
kubectl -n idr-serving get configmap model-a -o jsonpath='{.immutable}'
helm upgrade --install idr-serve packaging/helm/idr-inference -n idr-serving \
  --set-string image.reference=idr-inference:phase7g-cpu \
  --set-string checkpoint.configMap=model-a \
  --set-string checkpoint.sha256="$digest" --wait --timeout 4m
kubectl -n idr-serving port-forward svc/idr-serve 8081:8081
```

From another terminal:

```bash
curl --fail http://127.0.0.1:8081/health
python3 -c 'import json; print(json.dumps({"features":[0.125]*32}))' |
  curl --fail -H 'Content-Type: application/json' --data-binary @- http://127.0.0.1:8081/infer
```

Verify model digest and eight logits equal to 0.125. The helper emits an
immutable ConfigMap from the verified snapshot; the chart references it but
does not itself enforce immutability on externally created maps. Keep all
referenced immutable maps and revision history for rollback.

## Dynamic batching (Phase 7G)

Configure `limits.capacity` (pending rows), `limits.maxBatch`,
`limits.waitMs` and `limits.deadlineMs` (default and ceiling). A client may
provide an integer `deadline_ms` with its features. The collection window
starts with the oldest admission; short deadlines trigger immediate dispatch
within the FIFO head batch. Queue saturation returns HTTP 429; expired
requests return HTTP 504, without preempting an already executing native
call. See [batching behavior and evaluation](INFERENCE_BATCHING.md).

## Model updates and rollback

Generate a new checkpoint with a new filename and immutable ConfigMap name;
update **both** `checkpoint.configMap` and `checkpoint.sha256` with
`helm upgrade ... --wait`. A changed reference or digest changes the
Deployment Pod template. CPU uses RollingUpdate, maxUnavailable=0,
maxSurge=1. With sufficient resources, old ready replicas remain while a new
invalid checkpoint fails startup. A valid rollout can temporarily serve both
identities, so clients must check the returned digest. No atomic model cutover
or universal zero-downtime guarantee is claimed.

Use `helm history idr-serve -n idr-serving` and
`helm rollback idr-serve REVISION -n idr-serving --wait --timeout 4m` to
restore a retained revision. A deleted old artifact cannot be restored by Helm.

## CUDA mode

Build `docker build -f packaging/Dockerfile.inference --target cuda -t idr-inference:phase7g-cuda .`,
then provide the accessible image reference and `--set backend=cuda`.
Each replica requests and limits one `nvidia.com/gpu`; the node must provide
a compatible CUDA driver and NVIDIA device plugin. The logical CUDA budget
(23,840 bytes by default) covers the fixed engine arena, not the complete
driver/context allocation or a Kubernetes device-memory quota. GPU uses
Recreate, deliberately accepting downtime instead of requiring a spare GPU
during updates. Do not use rolling CPU behavior as a GPU availability claim.
A CPU-only cluster must leave the CUDA Pod unscheduled. Physical hardware
serving is tested outside Kubernetes; GPU device-plugin execution is untested.

## Tests

```bash
make test-phase7d-cpu test-phase7e-cpu test-phase7f-cpu test-phase7g-cpu
make test-phase7d-native test-phase7e-native test-phase7f-native \
  CUDA_ARCH="-gencode arch=compute_75,code=sm_75 -gencode arch=compute_75,code=compute_75"
python3 -m pip install PyYAML==6.0.2
python3 tests/test_phase7f_chart.py
# Optional: actual Kubernetes API server and etcd; see phase7b_envtest.sh
KUBEBUILDER_ASSETS=/path/to/verified/envtest/bin bash scripts/phase7f_api_smoke.sh
# Requires Docker + kind; destroys only its disposable cluster/image:
bash scripts/phase7f_kind_smoke.sh
```

The kind gate covers Service requests, exact model identity/logits,
immutable mutation rejection, invalid digest rollout retention, good
model replacement, rollback, native-child liveness recovery, Pod
replacement and GPU-unschedulable negative control. It does not require
or demonstrate actual GPU scheduling. See [the validation ledger](PHASE7F_VALIDATION.md)
for executed versus pending gates.

## Phase 7H observability extension

The inference listener also exposes `/metrics`. The chart has optional
per-Pod scrape annotations and CPU-only HPA. See
[INFERENCE_OBSERVABILITY.md](INFERENCE_OBSERVABILITY.md) for exact semantics,
dependency requirements and limitations.
