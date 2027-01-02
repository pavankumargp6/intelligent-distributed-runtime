#!/usr/bin/env bash
set -euo pipefail
# Use locally verified Kubernetes 1.32 envtest binaries (see phase7b_envtest.sh).
# No scheduler or kubelet is started. This is an admission/API test, not rollout.
cd "$(dirname "${BASH_SOURCE[0]}")/.."
: "${KUBEBUILDER_ASSETS:?Set path to verified envtest binary directory}"
assets="$(realpath "$KUBEBUILDER_ASSETS")"
helm="$(command -v helm)"
for executable in etcd kube-apiserver kubectl; do test -x "$assets/$executable"; done
tmp="$(mktemp -d)"
epid="" apid=""
cleanup() {
    local rc=$?
    trap - EXIT
    if (( rc )); then tail -20 "$tmp/api.log" >&2 || true; tail -10 "$tmp/etcd.log" >&2 || true; fi
    [[ -z "$apid" ]] || { kill "$apid" 2>/dev/null || true; wait "$apid" 2>/dev/null || true; }
    [[ -z "$epid" ]] || { kill "$epid" 2>/dev/null || true; wait "$epid" 2>/dev/null || true; }
    rm -rf "$tmp"
    exit "$rc"
}
trap cleanup EXIT
read -r etcdport peerport apiport < <(python3 -c 'import socket; s=[socket.socket() for _ in range(3)]; [x.bind(("127.0.0.1",0)) for x in s]; print(*(x.getsockname()[1] for x in s))')
openssl req -x509 -newkey rsa:2048 -nodes -days 1 -subj /CN=localhost -addext 'subjectAltName=IP:127.0.0.1,DNS:localhost' -keyout "$tmp/tls.key" -out "$tmp/tls.crt" >/dev/null 2>&1
openssl genrsa -out "$tmp/sa.key" 2048 2>/dev/null
openssl rsa -in "$tmp/sa.key" -pubout -out "$tmp/sa.pub" 2>/dev/null
token="$(openssl rand -hex 32)"
printf '%s,local-audit,1,system:masters\n' "$token" > "$tmp/token.csv"
"$assets/etcd" --data-dir "$tmp/etcd" --listen-client-urls "http://127.0.0.1:$etcdport" --advertise-client-urls "http://127.0.0.1:$etcdport" --listen-peer-urls "http://127.0.0.1:$peerport" --initial-advertise-peer-urls "http://127.0.0.1:$peerport" --initial-cluster "default=http://127.0.0.1:$peerport" >"$tmp/etcd.log" 2>&1 &
epid=$!
"$assets/kube-apiserver" --etcd-servers="http://127.0.0.1:$etcdport" --bind-address=127.0.0.1 --advertise-address=127.0.0.1 --secure-port="$apiport" --tls-cert-file="$tmp/tls.crt" --tls-private-key-file="$tmp/tls.key" --service-account-issuer=https://127.0.0.1 --service-account-key-file="$tmp/sa.pub" --service-account-signing-key-file="$tmp/sa.key" --authorization-mode=RBAC --anonymous-auth=false --token-auth-file="$tmp/token.csv" --service-cluster-ip-range=10.96.0.0/12 --disable-admission-plugins=ServiceAccount >"$tmp/api.log" 2>&1 &
apid=$!
export KUBECONFIG="$tmp/kubeconfig"
"$assets/kubectl" config set-cluster audit --server="https://127.0.0.1:$apiport" --certificate-authority="$tmp/tls.crt" --embed-certs=true >/dev/null
"$assets/kubectl" config set-credentials audit --token="$token" >/dev/null
"$assets/kubectl" config set-context audit --cluster=audit --user=audit >/dev/null
"$assets/kubectl" config use-context audit >/dev/null
k() { "$assets/kubectl" --request-timeout=5s "$@"; }
ready=0
for _ in $(seq 1 40); do
    if k get --raw=/readyz >/dev/null 2>&1; then ready=1; break; fi
    sleep 1
done
test "$ready" = 1
k version
k create namespace idr-phase7f
k label namespace idr-phase7f pod-security.kubernetes.io/enforce=restricted
digest=$(PYTHONPATH=inference python3 - "$tmp/model.idr" <<'PY'
import sys, hashlib
from checkpoint import encode_checkpoint
raw=encode_checkpoint([0.0]*2624+[0.125]*8)
open(sys.argv[1],"wb").write(raw)
print(hashlib.sha256(raw).hexdigest())
PY
)
python3 inference/checkpoint_configmap.py --checkpoint "$tmp/model.idr" --sha256 "$digest" --name model-a | k -n idr-phase7f apply -f -
if k -n idr-phase7f patch configmap model-a --type=merge -p '{"binaryData":{"model.idr":"AA=="}}' >"$tmp/rejection" 2>&1; then exit 1; fi
grep -i immutable "$tmp/rejection"
for backend in cpu cuda; do
    "$helm" template "audit-$backend" packaging/helm/idr-inference --namespace idr-phase7f --set "backend=$backend" --set-string checkpoint.configMap=model-a --set-string "checkpoint.sha256=$digest" >"$tmp/$backend.yaml"
    k -n idr-phase7f apply --dry-run=server -f "$tmp/$backend.yaml"
    # Also submit the exact Pod template so restricted Pod Security admission is exercised.
    python3 - "$tmp/$backend.yaml" <<'PY' | k -n idr-phase7f apply --dry-run=server -f -
import yaml, json, sys
d=next(x for x in yaml.safe_load_all(open(sys.argv[1])) if x and x["kind"]=="Deployment")
print(json.dumps({"apiVersion":"v1","kind":"Pod","metadata":{"name":d["metadata"]["name"],**d["spec"]["template"]["metadata"]},"spec":d["spec"]["template"]["spec"]}))
PY
done
echo "PASS API-server accepted both chart variants and their restricted Pod specs; rejected immutable mutation"
for metric in cpu queue; do
    "$helm" template "audit-hpa-$metric" packaging/helm/idr-inference --namespace idr-phase7f --set "autoscaling.enabled=true,autoscaling.metric=$metric,metrics.scrapeAnnotations=true" --set-string checkpoint.configMap=model-a --set-string "checkpoint.sha256=$digest" >"$tmp/hpa-$metric.yaml"
    k -n idr-phase7f apply --dry-run=server -f "$tmp/hpa-$metric.yaml"
done
echo "PASS actual API server accepted both autoscaling/v2 HPA variants (no metrics controller)"
