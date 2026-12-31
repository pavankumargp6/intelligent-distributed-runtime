#!/usr/bin/env bash
# Runs tests against a genuine isolated kube-apiserver and etcd, without a
# container engine, scheduler, kubelet, or an existing cluster.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../operator"
tmp=""
cleanup() { if [[ -n "$tmp" ]]; then rm -rf "$tmp"; fi; }
trap cleanup EXIT
if [[ -z "${KUBEBUILDER_ASSETS:-}" ]]; then
    [[ "$(uname -s)-$(uname -m)" == Linux-x86_64 ]] || {
        echo 'Set KUBEBUILDER_ASSETS to a verified Kubernetes 1.32 envtest binary directory.' >&2; exit 1;
    }
    tmp="$(mktemp -d)"
    url=https://github.com/kubernetes-sigs/controller-tools/releases/download/envtest-v1.32.0/envtest-v1.32.0-linux-amd64.tar.gz
    curl -fLsS --retry 2 --max-time 300 "$url" -o "$tmp/envtest.tar.gz"
    # Version-specific checksum from the upstream release's .sha512 asset.
    printf '%s  %s\n' '3a9584af30d041c42893d8f7a860aa434976d4aee479cf2e9a50a9e5677dcc83d3012a2146a6feb5b2e95a7b3c6f657ae9c591745981262da8b06e4b61dcdf17' "$tmp/envtest.tar.gz" | sha512sum -c -
    tar -xzf "$tmp/envtest.tar.gz" -C "$tmp"
    export KUBEBUILDER_ASSETS="$tmp/controller-tools/envtest"
fi
go test -race -count=1 -tags=integration -v ./...
