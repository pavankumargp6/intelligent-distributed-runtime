#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
helm lint --strict packaging/helm/idr
python3 - <<'PY'
import subprocess, yaml
def render(*args):
    return subprocess.run(["helm","template","idr","packaging/helm/idr",*args],capture_output=True,text=True)
def objects(result):
    assert result.returncode==0,result.stderr
    return {(d["kind"],d["metadata"]["name"]):d for d in yaml.safe_load_all(result.stdout)}
def container(obj):
    return obj["spec"]["template"]["spec"]["containers"][0]
def env(obj):
    return {r["name"]:r.get("value") for r in container(obj)["env"]}
default=objects(render())
gpu=default["StatefulSet","idr-gpu-workers"]
assert gpu["spec"]["replicas"]==0
mixed=objects(render("--set","worker.replicas=32","--set","gpuWorker.replicas=32","--set-string","gpuWorker.image=custom/cuda:dev"))
gpu=mixed["StatefulSet","idr-gpu-workers"]
cpu=mixed["StatefulSet","idr-workers"]
coord=mixed["StatefulSet","idr-coordinator"]
assert gpu["spec"]["replicas"]==cpu["spec"]["replicas"]==32
assert container(gpu)["image"]=="custom/cuda:dev"
for policy in ("requests","limits"):
    assert str(container(gpu)["resources"][policy]["nvidia.com/gpu"])=="1"
    for pod in (cpu,coord):
        assert "nvidia.com/gpu" not in container(pod)["resources"].get(policy,{})
assert env(gpu)["IDR_K8S_WORKER_POOL"]=="cuda"
assert env(cpu)["IDR_K8S_WORKER_POOL"]=="cpu"
assert "IDR_CPU_WORKLOAD_BINARY" not in env(gpu)
assert "IDR_CUDA_WORKLOAD_BINARY" not in env(cpu)
assert env(gpu)["IDR_CUDA_MEMORY_BUDGET_BYTES"]=="67108864"
assert env(coord)["IDR_WORKER_POOL_CAPACITY"]==env(coord)["IDR_WORKER_REGISTRY_CAPACITY"]=="64"
assert set(env(coord)["IDR_ALLOWED_COMMANDS"].split(","))=={"/usr/local/bin/idr-workload","/usr/local/bin/idr-workload-cuda"}
assert gpu["spec"]["selector"]["matchLabels"]!=cpu["spec"]["selector"]["matchLabels"]
for pod in (gpu,cpu,coord):
    spec=pod["spec"]["template"]["spec"]
    assert spec["enableServiceLinks"] is False and spec["automountServiceAccountToken"] is False
    assert spec["securityContext"]["runAsNonRoot"] is True
    assert container(pod)["securityContext"]["allowPrivilegeEscalation"] is False
for args in [("--set","gpuWorker.replicas=-1"),("--set","gpuWorker.replicas=33"),("--set","gpuWorker.replicas=0.5"),("--set-string","gpuWorker.image=bad image"),("--set","worker.resources.limits.nvidia\\.com/gpu=1"),("--set","gpuWorker.gpusPerPod=2")]:
    assert render(*args).returncode!=0,args
print("PASS: default-disabled CUDA, separate identities/resources, 64 slots, fixed allowlist, restricted security, invalid GPU configuration rejected")
PY
