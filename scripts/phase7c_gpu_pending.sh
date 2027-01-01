#!/usr/bin/env bash
# Source from an isolated CPU-only kind test. Never invent node capacity.
# Caller must provide k() bound to the disposable namespace and cluster.
assert_gpu_pending() {
    local raw i
    for i in $(seq 1 60); do
        raw="$(k get pod idr-gpu-workers-0 -o json 2>/dev/null)" || raw=''
        if printf '%s\n' "$raw" | python3 -c '
import json,sys
try:
    p=json.load(sys.stdin)
    assert not p["spec"].get("nodeName")
    assert any(c["type"]=="PodScheduled" and c["status"]=="False"
               and c.get("reason")=="Unschedulable" and "nvidia.com/gpu" in c.get("message","")
               for c in p.get("status",{}).get("conditions",[]))
except (ValueError,KeyError,AssertionError,TypeError):
    sys.exit(1)
'; then
            echo 'PASS: actual Kubernetes scheduler withheld GPU Pod; insufficient NVIDIA resource'
            return 0
        fi
        sleep 2
    done
    echo "GPU Pod did not show explicit NVIDIA-resource scheduling failure: $raw" >&2
    return 1
}
wait_gpu_deleted() {
    local i out
    for i in $(seq 1 60); do
        if out="$(k get pod idr-gpu-workers-0 --ignore-not-found -o name)" && [[ -z "$out" ]]; then
            echo 'PASS: GPU pool scaled back to zero'
            return 0
        fi
        sleep 2
    done
    echo 'GPU Pod remained after scale-down' >&2
    return 1
}
