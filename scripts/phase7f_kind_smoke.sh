#!/usr/bin/env bash
# Disposable CPU-only kind cluster; GPU test checks scheduling, not execution.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
for cmd in docker kind kubectl helm python3; do
    command -v "$cmd" >/dev/null || { echo "Missing $cmd" >&2; exit 1; }
done
tmp="$(mktemp -d)"
export KUBECONFIG="$tmp/kubeconfig"
cluster="idr-phase7f-$$"
image="idr-inference:phase7f-$$"
ns=idr-phase7f
chart=packaging/helm/idr-inference
created=0
built=0
cleanup() {
    local rc=$?
    trap - EXIT
    if (( created )); then
        if (( rc )); then
            kubectl -n "$ns" get pods,deploy,svc -o wide >&2 || true
            kubectl -n "$ns" get events --sort-by=.lastTimestamp >&2 || true
            for pod in $(kubectl -n "$ns" get pods -o name 2>/dev/null); do
                kubectl -n "$ns" logs "$pod" --tail=50 >&2 || true
                kubectl -n "$ns" logs "$pod" --previous --tail=50 >&2 || true
            done
        fi
        kind delete cluster --name "$cluster" || true
    fi
    if (( built )); then docker image rm "$image" >/dev/null 2>&1 || true; fi
    rm -rf "$tmp"
    exit "$rc"
}
trap cleanup EXIT
if kind get clusters | grep -Fxq "$cluster"; then exit 1; fi
if docker image inspect "$image" >/dev/null 2>&1; then exit 1; fi
docker build -f packaging/Dockerfile.inference --target cpu -t "$image" .
built=1
created=1
kind create cluster --name "$cluster" --wait 180s
kind load docker-image --name "$cluster" "$image"
kubectl create namespace "$ns"
kubectl label namespace "$ns" pod-security.kubernetes.io/enforce=restricted
# Versioned, independently predictable fixtures: zero matrices, distinct output biases.
PYTHONPATH=inference python3 - "$tmp" <<'PY'
from checkpoint import encode_checkpoint
import hashlib, pathlib, sys
root = pathlib.Path(sys.argv[1])
for name, bias in (("a", 0.125), ("b", 0.25)):
    raw = encode_checkpoint([0.0] * 2624 + [bias] * 8)
    (root / (name + ".idr")).write_bytes(raw)
    (root / (name + ".sha")).write_text(hashlib.sha256(raw).hexdigest())
PY
a=$(cat "$tmp/a.sha")
b=$(cat "$tmp/b.sha")
bad=$(printf '%064d' 0)
for version in a b; do
    python3 inference/checkpoint_configmap.py --checkpoint "$tmp/$version.idr" \
        --sha256 "$(cat "$tmp/$version.sha")" --name "model-$version" |
        kubectl -n "$ns" apply -f -
done
if kubectl -n "$ns" patch configmap model-a --type=merge \
    -p '{"binaryData":{"model.idr":"AA=="}}' >"$tmp/immutable.log" 2>&1; then
    echo "Immutable ConfigMap mutation succeeded unexpectedly" >&2; exit 1
fi
grep -qi immutable "$tmp/immutable.log"
echo "PASS immutable ConfigMap rejects mutation"
common=(--namespace "$ns" --set-string "image.reference=$image" --set image.pullPolicy=Never)
pin_a=(--set-string checkpoint.configMap=model-a --set-string "checkpoint.sha256=$a")
pin_b=(--set-string checkpoint.configMap=model-b --set-string "checkpoint.sha256=$b")
for backend in cpu cuda; do
    helm template "dry-$backend" "$chart" "${common[@]}" "${pin_a[@]}" --set "backend=$backend" |
        kubectl -n "$ns" apply --dry-run=server -f -
done
helm upgrade --install idr-serve "$chart" "${common[@]}" "${pin_a[@]}" --wait --timeout 4m
# Independent same-namespace client, not selected by inference's deny-egress policy.
kubectl -n "$ns" apply -f - <<EOF
apiVersion: v1
kind: Pod
metadata:
  name: idr-test-client
spec:
  automountServiceAccountToken: false
  restartPolicy: Never
  securityContext:
    runAsNonRoot: true
    runAsUser: 10001
    runAsGroup: 10001
    seccompProfile:
      type: RuntimeDefault
  containers:
    - name: client
      image: $image
      imagePullPolicy: Never
      command: ["python3", "-c", "import time; time.sleep(1200)"]
      securityContext:
        allowPrivilegeEscalation: false
        readOnlyRootFilesystem: true
        capabilities:
          drop: ["ALL"]
EOF
kubectl -n "$ns" wait --for=condition=Ready pod/idr-test-client --timeout=120s
ready_pod() {
    kubectl -n "$ns" get pods -l app.kubernetes.io/instance=idr-serve -o json |
        python3 -c 'import json,sys
for p in json.load(sys.stdin)["items"]:
    if not p["metadata"].get("deletionTimestamp") and any(c["type"]=="Ready" and c["status"]=="True" for c in p.get("status",{}).get("conditions",[])):
        print(p["metadata"]["name"]); break
else: sys.exit(1)'
}
verify() {
    kubectl -n "$ns" exec -i idr-test-client -- python3 - "$1" "$2" <<'PY'
import json, sys, urllib.request
digest, bias = sys.argv[1], float(sys.argv[2])
base = "http://idr-serve:8081"
with urllib.request.urlopen(base + "/health", timeout=5) as r:
    health = json.load(r)
assert health["ready"] and health["model_sha256"] == digest, health
req = urllib.request.Request(base + "/infer", json.dumps({"features": [0.125]*32}).encode(), {"Content-Type":"application/json"})
with urllib.request.urlopen(req, timeout=5) as r:
    result = json.load(r)
assert result["model_sha256"] == digest and result["logits"] == [bias]*8, result
print("PASS Service request, digest and exact logits", digest, bias)
PY
}
# Kube-proxy may not have observed the new endpoints yet; every trial must
# ultimately see the expected model; the good-rollout test is not atomic.
wait_verify() {
    for _ in $(seq 1 30); do
        if verify "$@"; then return 0; fi
        sleep 2
    done
    return 1
}
wait_verify "$a" 0.125
helm upgrade idr-serve "$chart" "${common[@]}" --set-string checkpoint.configMap=model-a \
    --set-string "checkpoint.sha256=$bad"
# Require an actual fail-closed startup diagnostic, not just a slow rollout.
seen=0
for _ in $(seq 1 60); do
    bad_pod=$(kubectl -n "$ns" get pods -l app.kubernetes.io/instance=idr-serve -o json |
        python3 -c 'import json,sys
for p in json.load(sys.stdin)["items"]:
    if p["metadata"].get("annotations",{}).get("idr.example/model-sha256")==sys.argv[1]:
        print(p["metadata"]["name"]); break' "$bad")
    if [[ -n "$bad_pod" ]] && { kubectl -n "$ns" logs "$bad_pod" 2>/dev/null || true; kubectl -n "$ns" logs "$bad_pod" --previous 2>/dev/null || true; } | grep -q 'checkpoint SHA-256 mismatch'; then
        seen=1; break
    fi
    sleep 2
done
test "$seen" -eq 1
if kubectl -n "$ns" rollout status deployment/idr-serve --timeout=10s; then
    echo "Incorrect digest rollout succeeded" >&2; exit 1
fi
verify "$a" 0.125
helm rollback idr-serve 1 --namespace "$ns" --wait --timeout 4m
wait_verify "$a" 0.125
helm upgrade idr-serve "$chart" "${common[@]}" "${pin_b[@]}" --wait --timeout 4m
wait_verify "$b" 0.25
helm rollback idr-serve 1 --namespace "$ns" --wait --timeout 4m
wait_verify "$a" 0.125
echo "PASS bad digest rejected, prior CPU serving preserved; good update and rollback"
pod=$(ready_pod)
initial=$(kubectl -n "$ns" get pod "$pod" -o jsonpath='{.status.containerStatuses[0].restartCount}')
kubectl -n "$ns" exec -i "$pod" -- python3 - <<'PY'
import os, pathlib, signal
pids=[]
for status in pathlib.Path("/proc").glob("[0-9]*/status"):
    try:
        text=status.read_text()
        cmd=(status.parent/"cmdline").read_bytes()
    except (OSError, ProcessLookupError):
        continue
    if any(line.split()==["PPid:","1"] for line in text.splitlines()) and cmd.startswith(b"/usr/local/bin/idr-inference\x00"):
        pids.append(int(status.parent.name))
assert len(pids)==1,pids
os.kill(pids[0],signal.SIGKILL)
print("Killed real native engine",pids[0])
PY
restarted=0
for _ in $(seq 1 60); do
    count=$(kubectl -n "$ns" get pod "$pod" -o jsonpath='{.status.containerStatuses[0].restartCount}')
    if [[ "$count" =~ ^[0-9]+$ ]] && (( count > initial )) && [[ "$(ready_pod || true)" == "$pod" ]]; then
        restarted=1; break
    fi
    sleep 2
done
test "$restarted" -eq 1
wait_verify "$a" 0.125
kubectl -n "$ns" delete pod "$pod" --wait=true
for _ in $(seq 1 60); do
    new_pod=$(ready_pod || true)
    if [[ -n "$new_pod" && "$new_pod" != "$pod" ]]; then break; fi
    sleep 2
done
test -n "$new_pod"
test "$new_pod" != "$pod"
wait_verify "$a" 0.125
echo "PASS liveness recovers dead engine and Deployment replaces deleted Pod"
# CPU-only kind: identical image is never started because no GPU is allocatable.
helm upgrade --install idr-serve-gpu "$chart" "${common[@]}" "${pin_a[@]}" --set backend=cuda
seen=0
for _ in $(seq 1 40); do
    if kubectl -n "$ns" get pods -l app.kubernetes.io/instance=idr-serve-gpu -o json |
        python3 -c 'import json,sys
pods=json.load(sys.stdin)["items"]
assert pods and all(not p["spec"].get("nodeName") and any(c["type"]=="PodScheduled" and c["status"]=="False" and c["reason"]=="Unschedulable" and "Insufficient nvidia.com/gpu" in c.get("message","") for c in p.get("status",{}).get("conditions",[])) for p in pods)'; then
        seen=1; break
    fi
    sleep 2
done
test "$seen" -eq 1
echo "PASS no GPU resource: GPU pod unschedulable, no fake execution"
echo "PASS Phase 7F CPU kind rollout/recovery and GPU scheduling negative control"
# Separate opt-in HPA release; no metrics-server or custom adapter is installed.
# Validate object lifecycle and actual per-Pod scrape, not metric-driven scaling.
helm upgrade --install idr-serve-hpa "$chart" "${common[@]}" "${pin_a[@]}" \
    --set autoscaling.enabled=true,autoscaling.metric=cpu,metrics.scrapeAnnotations=true --wait --timeout 4m
kubectl -n "$ns" get hpa idr-serve-hpa -o json | python3 -c 'import json,sys
s=json.load(sys.stdin)["spec"]
assert s["scaleTargetRef"]["name"]=="idr-serve-hpa" and s["minReplicas"]==1 and s["maxReplicas"]==4
assert s["metrics"][0]["resource"]["name"]=="cpu"'
kubectl -n "$ns" exec deployment/idr-serve-hpa -- python3 -c 'import urllib.request
with urllib.request.urlopen("http://127.0.0.1:8081/metrics",timeout=5) as r:
    body=r.read().decode()
assert "idr_inference_ready 1\n" in body and "idr_inference_pending_requests 0\n" in body'
helm uninstall idr-serve-hpa --namespace "$ns"
if kubectl -n "$ns" get hpa idr-serve-hpa >/dev/null 2>&1; then exit 1; fi
echo "PASS CPU HPA lifecycle and per-Pod metrics; no live scaling claim"
