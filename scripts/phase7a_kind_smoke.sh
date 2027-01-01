#!/usr/bin/env bash
# An isolated disposable kind cluster. Does not use the caller's kubeconfig
# or delete an existing cluster. No GPU or cloud credentials required.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
for cmd in docker kind kubectl helm openssl python3; do
    command -v "$cmd" >/dev/null || { echo "Missing $cmd" >&2; exit 1; }
done

tmp="$(mktemp -d)"
export KUBECONFIG="$tmp/kubeconfig"
cluster="idr-phase7a-$$"
namespace=idr-phase7a
image="idr:phase7a-$$"
chart=packaging/helm/idr
created=0
built=0
cleanup() {
    local rc=$?
    trap - EXIT
    if (( created )); then
        if (( rc != 0 )); then
            kubectl -n "$namespace" get pods,pvc,svc -o wide >&2 || true
            kubectl -n "$namespace" get events --sort-by=.lastTimestamp >&2 || true
            for pod in idr-coordinator-0 idr-workers-0 idr-workers-1; do
                kubectl -n "$namespace" logs "$pod" --tail=100 >&2 || true
                kubectl -n "$namespace" logs "$pod" --previous --tail=100 >&2 || true
            done
        fi
        kind delete cluster --name "$cluster" || true
    fi
    if (( built )); then
        docker image rm "$image" >/dev/null 2>&1 || true
    fi
    rm -rf "$tmp"
    exit "$rc"
}
trap cleanup EXIT
if kind get clusters | grep -Fxq "$cluster"; then
    echo "Refusing to reuse existing kind cluster $cluster" >&2
    exit 1
fi
if docker image inspect "$image" >/dev/null 2>&1; then
    echo "Refusing to replace existing image $image" >&2
    exit 1
fi

helm lint --strict "$chart"
helm template idr "$chart" --namespace "$namespace" > "$tmp/rendered.yaml"
python3 tests/test_phase7a_worker_entrypoint.py
docker build -f packaging/Dockerfile -t "$image" .
built=1
kind create cluster --name "$cluster" --kubeconfig "$KUBECONFIG" --wait 120s
created=1
kind load docker-image "$image" --name "$cluster"
kubectl create namespace "$namespace"
kubectl label namespace "$namespace" pod-security.kubernetes.io/enforce=restricted
# The secrets are generated only in the disposable cluster, never logged.
kubectl -n "$namespace" create secret generic idr-auth \
    --from-literal=worker-secret="$(openssl rand -hex 32)" \
    --from-literal=client-secret="$(openssl rand -hex 32)"
helm template idr "$chart" --namespace "$namespace" \
    --set-string "image.tag=${image#*:}" --set image.pullPolicy=Never |
    kubectl -n "$namespace" apply --dry-run=server -f -
# Check both server-admitted pod templates before waiting for readiness.
# Service links can otherwise inject a legacy *_PORT=tcp://... value that
# collides with IDR's integer endpoint configuration.
for role in coordinator workers; do
    helm template idr "$chart" --namespace "$namespace" \
        --set-string "image.tag=${image#*:}" --set image.pullPolicy=Never \
        --show-only "templates/$role.yaml" |
        kubectl -n "$namespace" apply --dry-run=server -o json -f - |
        python3 -c '
import json, sys
pod = json.load(sys.stdin)["spec"]["template"]["spec"]
assert pod["enableServiceLinks"] is False
env = {e["name"]: e.get("value") for e in pod["containers"][0]["env"]}
assert env["IDR_COORDINATOR_PORT"] == "5001"
if sys.argv[1] == "coordinator":
    assert env["IDR_PORT"] == "5001"
    assert env["IDR_COORDINATOR_HOST"] == "127.0.0.1"
print("PASS: server-admitted explicit endpoint and disabled Service links", sys.argv[1])
' "$role"
done
helm upgrade --install idr "$chart" -n "$namespace" \
    --set-string "image.tag=${image#*:}" --set image.pullPolicy=Never \
    --wait --timeout 4m

k() { kubectl -n "$namespace" "$@"; }
exec_coord() { k exec idr-coordinator-0 -- "$@"; }
wait_workers() {
    local n raw=""
    for n in $(seq 1 60); do
        raw="$(exec_coord idrctl --json workers 2>/dev/null)" || raw=''
        if printf '%s\n' "$raw" | python3 -c '
import json, sys
try:
    rows = json.load(sys.stdin)
    assert sorted(r["id"] for r in rows if r["status"] == "active") == [1, 2]
except (ValueError, KeyError, AssertionError, TypeError):
    sys.exit(1)
'; then
            printf '%s\n' "$raw"
            return 0
        fi
        sleep 2
    done
    echo "Two distinct active workers not observed; last registry response:" >&2
    printf '%s\n' "$raw" >&2
    return 1
}
wait_replacement() {
    local pod="$1" previous_uid="$2" current_uid i
    for i in $(seq 1 60); do
        current_uid="$(k get pod "$pod" -o jsonpath='{.metadata.uid}' 2>/dev/null)" || current_uid=''
        if [[ -n "$current_uid" && "$current_uid" != "$previous_uid" ]]; then
            k wait --for=condition=Ready "pod/$pod" --timeout=120s
            return 0
        fi
        sleep 2
    done
    echo "Replacement pod not observed: $pod" >&2
    return 1
}
submit_task() {
    local out id
    # Do not resubmit on uncertain acknowledgment.
    out="$(exec_coord client_submit --timeout 20 /usr/local/bin/idr-workload cpu vadd 128 7 0 1)"
    id="$(printf '%s\n' "$out" | sed -nE 's/^Response: SUBMIT_ACK\|([1-9][0-9]*)\|[01]$/\1/p')"
    [[ "$id" =~ ^[1-9][0-9]*$ ]] || { echo "$out" >&2; return 1; }
    printf '%s\n' "$id"
}
wait_result() {
    local id="$1" out i
    for i in $(seq 1 60); do
        out="$(exec_coord client_query "$id" 2>/dev/null)" || true
        if grep -Eq "^Response: QUERY_RESULT\|${id}\|[12]\|0\|2$" <<< "$out"; then
            printf '%s\n' "$out"
            return 0
        fi
        if grep -q '^Response: QUERY_RESULT|' <<< "$out"; then
            echo "Unexpected terminal result: $out" >&2
            return 1
        fi
        sleep 2
    done
    echo "No successful result for task $id: $out" >&2
    return 1
}
wait_workers
# Check the image's native numerical verifier independently of task transport.
version="$(exec_coord runtime_server --version)"
[[ "$version" == "runtime_server (IDR) $(cat VERSION)" ]]
reference="$(exec_coord idr-workload cpu vadd 128 7 0 1)"
first="$(submit_task)"
result="$(wait_result "$first")"
echo "$result"
worker_id="$(sed -nE 's/^Response: QUERY_RESULT\|[0-9]+\|([12])\|0\|2$/\1/p' <<< "$result")"
k logs "idr-workers-$((worker_id - 1))" > "$tmp/worker.log"
# Confirm the dispatched task wrote a verified digest, equal to the
# reference result for the same deterministic native workload.
printf '%s\n' "$reference" > "$tmp/reference.jsonl"
python3 - "$tmp/reference.jsonl" "$tmp/worker.log" <<'PY'
import json, sys
def data(path):
    with open(path) as f:
        for line in f:
            try:
                r = json.loads(line)
            except ValueError:
                continue
            if isinstance(r, dict) and r.get("workload") == "vadd" and r.get("size") == 128 and r.get("seed") == 7:
                yield r
ref = list(data(sys.argv[1]))
assert len(ref) == 1 and ref[0]["verified"] is True
assert any(r.get("verified") is True and r.get("digest") == ref[0]["digest"] for r in data(sys.argv[2]))
print("PASS: physical CPU task verified digest", ref[0]["digest"])
PY

# The allowlist must reject executable commands outside the workload path.
if exec_coord client_submit /bin/true > "$tmp/rejected.log" 2>&1; then
    echo "Unexpected acceptance of non-allowlisted command" >&2
    exit 1
fi
grep -q '^Response: SUBMIT_REJECT' "$tmp/rejected.log"
echo "PASS: non-allowlisted command rejected"

# Replace a quiescent worker and verify the ordinal-based identity is reusable.
old_worker_uid="$(k get pod idr-workers-0 -o jsonpath='{.metadata.uid}')"
k delete pod idr-workers-0 --wait --timeout=90s
wait_replacement idr-workers-0 "$old_worker_uid"
# The replacement container must itself have completed registration, not
# merely inherit a still-active registry record from the old incarnation.
registered=0
for i in $(seq 1 60); do
    worker_log="$(k logs idr-workers-0 2>/dev/null)" || worker_log=''
    if grep -Fq '"event":"worker_registered"' <<< "$worker_log"; then
        registered=1
        break
    fi
    sleep 2
done
[[ "$registered" -eq 1 ]] || { echo "Replacement worker did not register" >&2; exit 1; }
wait_workers
echo "PASS: replacement worker pod and active IDs"

# Preserve completed state across coordinator Pod replacement, without
# replacing its Service or its persistent volume.
claim=data-idr-coordinator-0
old_claim_uid="$(k get pvc "$claim" -o jsonpath='{.metadata.uid}')"
old_service_ip="$(k get svc idr-coordinator -o jsonpath='{.spec.clusterIP}')"
old_coord_uid="$(k get pod idr-coordinator-0 -o jsonpath='{.metadata.uid}')"
k delete pod idr-coordinator-0 --wait --timeout=90s
wait_replacement idr-coordinator-0 "$old_coord_uid"
[[ "$(k get pvc "$claim" -o jsonpath='{.metadata.uid}')" == "$old_claim_uid" ]]
[[ "$(k get svc idr-coordinator -o jsonpath='{.spec.clusterIP}')" == "$old_service_ip" ]]
wait_result "$first"
wait_workers
second="$(submit_task)"
[[ "$second" -gt "$first" ]]
wait_result "$second"
echo "PASS: retained result, stable PVC and Service, monotonic task ID, new task after restart"
source scripts/phase7c_gpu_pending.sh
helm upgrade idr "$chart" -n "$namespace" \
    --set-string "image.tag=${image#*:}" --set image.pullPolicy=Never --set gpuWorker.replicas=1
assert_gpu_pending
wait_workers
third="$(submit_task)"; [[ "$third" -gt "$second" ]]; wait_result "$third"
helm upgrade idr "$chart" -n "$namespace" \
    --set-string "image.tag=${image#*:}" --set image.pullPolicy=Never --set gpuWorker.replicas=0
wait_gpu_deleted
echo "PASS: Helm unschedulable GPU pool did not block CPU progress"
echo "PASS: Phase 7A CPU-only Kubernetes smoke"
