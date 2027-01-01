#!/usr/bin/env bash
# Separate disposable CPU-only cluster. Never use a caller's kubeconfig.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
for cmd in docker kind kubectl openssl python3; do
    command -v "$cmd" >/dev/null || { echo "Missing $cmd" >&2; exit 1; }
done
tmp="$(mktemp -d)"
export KUBECONFIG="$tmp/kubeconfig"
cluster="idr-phase7b-$$"
ns=idr-phase7b
runtime_image="idr:phase7b-$$"
operator_image="idr-operator:phase7b-$$"
created=0; runtime_built=0; operator_built=0
cleanup() {
    local rc=$?
    trap - EXIT
    if (( created )); then
        if (( rc != 0 )); then
            kubectl -n "$ns" get idrc,sts,pods,svc,pvc -o wide >&2 || true
            kubectl -n "$ns" get idrc idr -o yaml >&2 || true
            kubectl -n "$ns" logs deployment/idr-operator --tail=160 >&2 || true
            kubectl -n "$ns" get events --sort-by=.lastTimestamp >&2 || true
            for pod in idr-coordinator-0 idr-workers-0 idr-workers-1 idr-workers-2; do
                kubectl -n "$ns" logs "$pod" --tail=60 >&2 || true
            done
        fi
        kind delete cluster --name "$cluster" || true
    fi
    if (( runtime_built )); then docker image rm "$runtime_image" >/dev/null 2>&1 || true; fi
    if (( operator_built )); then docker image rm "$operator_image" >/dev/null 2>&1 || true; fi
    rm -rf "$tmp"
    exit "$rc"
}
trap cleanup EXIT
if kind get clusters | grep -Fxq "$cluster"; then echo 'Refusing existing cluster' >&2; exit 1; fi
for image in "$runtime_image" "$operator_image"; do
    if docker image inspect "$image" >/dev/null 2>&1; then echo 'Refusing existing image' >&2; exit 1; fi
done
docker build -f packaging/Dockerfile -t "$runtime_image" .
runtime_built=1
docker build -f packaging/Dockerfile.operator -t "$operator_image" .
operator_built=1
created=1
kind create cluster --name "$cluster" --kubeconfig "$KUBECONFIG" --wait 120s
kind load docker-image "$runtime_image" "$operator_image" --name "$cluster"
kubectl create namespace "$ns"
kubectl label namespace "$ns" pod-security.kubernetes.io/enforce=restricted
kubectl apply -f operator/config/crd.yaml
kubectl wait --for=condition=Established crd/idrclusters.runtime.pavankumargp6.github.io --timeout=90s
k() { kubectl -n "$ns" "$@"; }
k create secret generic idr-auth \
    --from-literal=worker-secret="$(openssl rand -hex 32)" \
    --from-literal=client-secret="$(openssl rand -hex 32)"
sed -e "s|image: idr-operator:phase7b|image: $operator_image|" \
    -e 's/imagePullPolicy: IfNotPresent/imagePullPolicy: Never/' \
    operator/config/controller.yaml > "$tmp/operator.yaml"
k apply --dry-run=server -f "$tmp/operator.yaml"
k apply -f "$tmp/operator.yaml"
k rollout status deployment/idr-operator --timeout=120s
if kubectl auth can-i get secrets --as="system:serviceaccount:$ns:idr-operator" -n "$ns"; then
    echo "operator must not read Secrets" >&2; exit 1
fi
if kubectl auth can-i create statefulsets --as="system:serviceaccount:$ns:idr-operator" -n default; then
    echo "operator must not create StatefulSets in another namespace" >&2; exit 1
fi
echo 'PASS: namespace-scoped operator RBAC; no Secret read'
sed "s|image: idr:phase7b|image: $runtime_image|" operator/config/example.yaml > "$tmp/cluster.yaml"
if sed 's/workerReplicas: 2/workerReplicas: 33/' "$tmp/cluster.yaml" | k apply --dry-run=server -f -; then
    echo 'CRD accepted excessive replicas' >&2; exit 1
fi
k apply -f "$tmp/cluster.yaml"

wait_ready() {
    local target="$1" i
    for i in $(seq 1 90); do
        if k get idrc idr -o json 2>/dev/null | python3 -c '
import json, sys
try:
    r=json.load(sys.stdin); s=r.get("status",{}); n=int(sys.argv[1])
    assert s["observedGeneration"]==r["metadata"]["generation"]
    assert s["desiredWorkers"]==s["readyWorkers"]==n and s["coordinatorReady"]
    assert any(c["type"]=="KubernetesReady" and c["status"]=="True" and c["observedGeneration"]==r["metadata"]["generation"] for c in s["conditions"])
except (AssertionError,KeyError,ValueError,TypeError):
    sys.exit(1)
' "$target"; then echo "PASS: IDRCluster observed desired $target ready worker Pods"; return 0; fi
        sleep 2
    done
    echo "Timed out awaiting cluster status ($target)" >&2; return 1
}
exec_coord() { k exec idr-coordinator-0 -- "$@"; }
wait_active() {
    local n="$1" raw i
    for i in $(seq 1 90); do
        raw="$(exec_coord idrctl --json workers 2>/dev/null)" || raw=''
        if printf '%s\n' "$raw" | python3 -c '
import json,sys
try:
    rows=json.load(sys.stdin)
    assert sorted(r["id"] for r in rows if r["status"]=="active")==list(range(1,int(sys.argv[1])+1))
except (ValueError,KeyError,AssertionError,TypeError):
    sys.exit(1)
' "$n"; then echo "PASS: native active worker IDs 1..$n"; return 0; fi
        sleep 2
    done
    echo "Active worker IDs did not converge" >&2; return 1
}
submit() {
    local out id
    out="$(exec_coord client_submit --timeout 20 /usr/local/bin/idr-workload cpu vadd 128 7 0 1)"
    id="$(printf '%s\n' "$out" | sed -nE 's/^Response: SUBMIT_ACK\|([1-9][0-9]*)\|[01]$/\1/p')"
    [[ "$id" =~ ^[1-9][0-9]*$ ]] || { echo "$out" >&2; return 1; }
    echo "$id"
}
wait_result() {
    local id="$1" out i
    for i in $(seq 1 60); do
        out="$(exec_coord client_query "$id" 2>/dev/null)" || true
        if grep -Eq "^Response: QUERY_RESULT\|${id}\|[123]\|0\|2$" <<< "$out"; then echo "$out"; return 0; fi
        if grep -q '^Response: QUERY_RESULT|' <<< "$out"; then echo "Unexpected terminal result: $out" >&2; return 1; fi
        sleep 2
    done
    echo "Task not completed: $id" >&2; return 1
}
wait_replaced() {
    local kind="$1" name="$2" old="$3" uid i
    for i in $(seq 1 90); do
        uid="$(k get "$kind" "$name" -o jsonpath='{.metadata.uid}' 2>/dev/null)" || uid=''
        if [[ -n "$uid" && "$uid" != "$old" ]]; then return 0; fi
        sleep 2
    done
    echo "Not replaced: $kind/$name" >&2; return 1
}

wait_ready 2
wait_active 2
ref="$(exec_coord idr-workload cpu vadd 128 7 0 1)"
first="$(submit)"
result="$(wait_result "$first")"
echo "$result"
worker_id="$(sed -nE 's/^Response: QUERY_RESULT\|[0-9]+\|([123])\|0\|2$/\1/p' <<< "$result")"
k logs "idr-workers-$((worker_id-1))" > "$tmp/worker.log"
printf '%s\n' "$ref" > "$tmp/ref"
python3 - "$tmp/ref" "$tmp/worker.log" <<'PY'
import json,sys
ref=json.load(open(sys.argv[1])); assert ref["verified"] is True
for line in open(sys.argv[2]):
    try: row=json.loads(line)
    except ValueError: continue
    if isinstance(row,dict) and row.get("verified") is True and row.get("workload")=="vadd" and row.get("size")==128 and row.get("seed")==7 and row.get("digest")==ref["digest"]:
        print("PASS: verified native task digest",ref["digest"]);break
else: raise AssertionError("verified task digest not found")
PY

# Scaling is performed only with idle workers and completed work.
k patch idrc idr --type=merge -p '{"spec":{"workerReplicas":3}}'
wait_ready 3
wait_active 3
# Repair an externally scaled workload to the declarative spec.
k scale sts idr-workers --replicas=2
for i in $(seq 1 60); do
    [[ "$(k get sts idr-workers -o jsonpath='{.spec.replicas}')" == 3 ]] && break
    sleep 2
done
[[ "$(k get sts idr-workers -o jsonpath='{.spec.replicas}')" == 3 ]]
k rollout status sts/idr-workers --timeout=120s
wait_ready 3
wait_active 3
echo 'PASS: declarative scale-up and drift repair'
k patch idrc idr --type=merge -p '{"spec":{"workerReplicas":2}}'
wait_ready 2
wait_active 2
echo 'PASS: quiescent scale-down'

# Restart the controller process, then remove the coordinator Service.
op_pod="$(k get pod -l app.kubernetes.io/name=idr-operator -o jsonpath='{.items[0].metadata.name}')"
k delete pod "$op_pod" --wait --timeout=90s
k rollout status deployment/idr-operator --timeout=120s
old_svc="$(k get svc idr-coordinator -o jsonpath='{.metadata.uid}')"
old_worker0="$(k get pod idr-workers-0 -o jsonpath='{.metadata.uid}')"
old_worker1="$(k get pod idr-workers-1 -o jsonpath='{.metadata.uid}')"
k delete svc idr-coordinator --wait --timeout=90s
wait_replaced svc idr-coordinator "$old_svc"
wait_replaced pod idr-workers-0 "$old_worker0"
wait_replaced pod idr-workers-1 "$old_worker1"
for pod in idr-workers-0 idr-workers-1; do
    registered=0
    for i in $(seq 1 60); do
        worker_log="$(k logs "$pod" 2>/dev/null)" || worker_log=''
        if grep -Fq '"event":"worker_registered"' <<< "$worker_log"; then registered=1; break; fi
        sleep 2
    done
    [[ "$registered" == 1 ]] || { echo "Replacement $pod did not register" >&2; exit 1; }
done
wait_ready 2
wait_active 2
second="$(submit)"; [[ "$second" -gt "$first" ]]; wait_result "$second"
echo 'PASS: operator restart, Service self-healing and worker endpoint rollout'

# Recreate the coordinator StatefulSet (not just a Pod) without losing WAL.
claim=data-idr-coordinator-0
claim_uid="$(k get pvc "$claim" -o jsonpath='{.metadata.uid}')"
coord_uid="$(k get sts idr-coordinator -o jsonpath='{.metadata.uid}')"
coord_pod_uid="$(k get pod idr-coordinator-0 -o jsonpath='{.metadata.uid}')"
k delete sts idr-coordinator --cascade=foreground --wait --timeout=120s
wait_replaced sts idr-coordinator "$coord_uid"
wait_replaced pod idr-coordinator-0 "$coord_pod_uid"
wait_ready 2
[[ "$(k get pvc "$claim" -o jsonpath='{.metadata.uid}')" == "$claim_uid" ]]
wait_result "$first"
wait_result "$second"
wait_active 2
third="$(submit)"; [[ "$third" -gt "$second" ]]; wait_result "$third"
echo 'PASS: coordinator StatefulSet self-healing, retained WAL results and monotonic IDs'
# Validate the actual scheduler on a CPU-only cluster: GPU demand must
# remain Pending and must not block native CPU work.
source scripts/phase7c_gpu_pending.sh
k patch idrc idr --type=merge -p '{"spec":{"gpuWorkerReplicas":1}}'
assert_gpu_pending
gpu_status_observed=0
for i in $(seq 1 60); do
    if k get idrc idr -o json | python3 -c '
import json,sys
o=json.load(sys.stdin)
s=o["status"]
assert s["observedGeneration"]==o["metadata"]["generation"]
assert s["desiredGPUWorkers"]==1 and s["readyGPUWorkers"]==0
assert any(c["type"]=="KubernetesReady" and c["status"]=="False" for c in s["conditions"])
'; then gpu_status_observed=1; break; fi
    sleep 2
done
[[ "$gpu_status_observed" -eq 1 ]]
wait_active 2
fourth="$(submit)"; [[ "$fourth" -gt "$third" ]]; wait_result "$fourth"
k patch idrc idr --type=merge -p '{"spec":{"gpuWorkerReplicas":0}}'
wait_gpu_deleted
wait_ready 2
echo 'PASS: GPU-unschedulable operator configuration preserved CPU progress'
# Object deletion is delegated to the Kubernetes garbage collector; claim is retained.
k delete idrc idr --wait --timeout=90s
resources=(sts/idr-coordinator sts/idr-workers svc/idr-coordinator svc/idr-coordinator-peer svc/idr-workers sts/idr-gpu-workers svc/idr-gpu-workers)
remaining=1
for i in $(seq 1 60); do
    remaining=0
    for resource in "${resources[@]}"; do
        [[ -z "$(k get "$resource" --ignore-not-found -o name)" ]] || remaining=1
    done
    if (( remaining == 0 )); then break; fi
    sleep 2
done
(( remaining == 0 ))
[[ "$(k get pvc "$claim" -o jsonpath='{.metadata.uid}')" == "$claim_uid" ]]
echo 'PASS: owner garbage collection, retained claim'
echo 'PASS: Phase 7B CPU-only Kubernetes operator smoke'
