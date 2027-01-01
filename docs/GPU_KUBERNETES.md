# Phase 7C — dedicated NVIDIA GPU worker pool

This development phase adds Kubernetes deployment and reconciliation for
the existing native CUDA workload contract. The v0.9 research tag and
archived evidence remain frozen. It does not introduce a new scheduler,
inference engine, GPU sharing algorithm, or performance experiment.

## Allocation and registration

The Kubernetes scheduler places a GPU worker Pod only on a node with an
available `nvidia.com/gpu` extended resource. Each Pod requests and limits
one GPU; IDR does not masquerade CPU cores as GPUs. The NVIDIA device
plugin and container runtime configure the device visible to the container.
The worker uses logical device 0 and the existing native CUDA capability
probe before registration. If CUDA is unavailable, the worker exits rather
than advertising a GPU or executing a CPU substitute. A CUDA job can
remain pending when no eligible GPU worker is registered.

| Component | Count | Runtime identity | Device allocation |
|---|---:|---|---|
| Coordinator | 1 | N/A | none |
| CPU StatefulSet | 1–32 | ordinal + 1 | none |
| GPU StatefulSet | 0–32 | ordinal + 33 | 1 NVIDIA GPU per Pod |

The GPU StatefulSet and governing Service exist even at zero replicas;
scaling to zero does not remove unrelated resources. Existing CPU names
and IDs do not change. CPU and coordinator containers explicitly disable
NVIDIA runtime visibility; their configurable resources accept only CPU,
memory and ephemeral-storage keys. The GPU Pod has a fixed dedicated
device request, one native worker slot and a 64 MiB IDR CUDA workload
budget. The budget is **not** a driver-level VRAM partition or a limit on
all memory allocated by a CUDA process. Whether the resource represents
an exclusive physical device depends on the device plugin configuration
(e.g. no time-sharing/MIG assumption). No privileged IDR Pods, host
device mounts, or cluster-wide device-plugin management are added.

The CUDA worker-only image uses NVIDIA CUDA 13.0 Ubuntu 24.04 development
and runtime images and compiles SM75 SASS plus forward PTX. A compatible
host driver and GPU architecture are required. CPU coordinator and workers
continue using the CPU image. The coordinator accepts the exact executable
paths `/usr/local/bin/idr-workload` and
`/usr/local/bin/idr-workload-cuda`; this is not arbitrary shell execution.
The GPU path uses existing native one-shot work, not a persistent service
or automatic cost profile by default.

## Deploy on an existing dedicated GPU test cluster

You need a functioning Kubernetes cluster with IPv4 Services, dynamic
storage, NVIDIA driver compatible with CUDA 13.0, NVIDIA Container Toolkit
or equivalent configured container runtime, and NVIDIA device plugin with
allocatable `nvidia.com/gpu`. Provisioning those cluster components and
GPU nodes is outside this chart. Verify prerequisites using
[Kubernetes GPU scheduling](https://kubernetes.io/docs/tasks/manage-gpus/scheduling-gpus/),
[NVIDIA device plugin](https://github.com/NVIDIA/k8s-device-plugin) and
[CUDA compatibility](https://docs.nvidia.com/deploy/cuda-compatibility/).
Avoid changing a shared or production cluster.

Build both images and make them available to the **test cluster** with
a trusted registry or local image loading appropriate to its runtime:

```sh
docker build -f packaging/Dockerfile -t idr:phase7c .
docker build -f packaging/Dockerfile.cuda -t idr-cuda:phase7c .
kubectl --context YOUR_GPU_TEST_CONTEXT get nodes -o 'custom-columns=NAME:.metadata.name,GPU:.status.allocatable.nvidia\.com/gpu'
```

Use the Secret and namespace setup in [the CPU deployment guide](KUBERNETES.md).
Choose accessible image references (the local tags below only work if
the images are already present on the target nodes):

```sh
helm --kube-context YOUR_GPU_TEST_CONTEXT upgrade --install idr packaging/helm/idr \
  --namespace idr --set image.tag=phase7c --set image.pullPolicy=Never \
  --set gpuWorker.replicas=1 --set gpuWorker.image=idr-cuda:phase7c \
  --set gpuWorker.imagePullPolicy=Never --wait --timeout 5m
```

Alternatively install the updated CRD and operator as described in
[the operator guide](OPERATOR.md), using the newly built CPU and operator
images, not older binaries with the same tags. For an operator-owned
quiescent deployment (do not install Helm over the same children):

```sh
kubectl --context YOUR_GPU_TEST_CONTEXT -n idr patch idrc idr --type=merge \
  -p '{"spec":{"gpuWorkerReplicas":1,"gpuImage":"idr-cuda:phase7c","gpuImagePullPolicy":"Never"}}'
kubectl --context YOUR_GPU_TEST_CONTEXT -n idr get idrc idr -o yaml
```

Check the GPU Pod is scheduled and successfully started, then confirm
worker 33 is active in the authenticated runtime registry. Kubernetes
readiness by itself is not task or actual CUDA verification.

```sh
kubectl --context YOUR_GPU_TEST_CONTEXT -n idr get pods
kubectl --context YOUR_GPU_TEST_CONTEXT -n idr exec idr-coordinator-0 -- idrctl --json workers
kubectl --context YOUR_GPU_TEST_CONTEXT -n idr exec idr-coordinator-0 -- \
  client_submit --timeout 90 /usr/local/bin/idr-workload-cuda cuda vadd 257 7001 0 1 0
# Replace TASK_ID with the ID in SUBMIT_ACK; wait for exit=0 and state=2.
kubectl --context YOUR_GPU_TEST_CONTEXT -n idr exec idr-coordinator-0 -- client_query TASK_ID
kubectl --context YOUR_GPU_TEST_CONTEXT -n idr logs idr-gpu-workers-0
```

The task must terminate on worker 33 with exit 0/state 2 and the native
CUDA JSON record must have `verified:true` and a digest matching the
same CPU workload/seed. Scale down only with all tasks finished. The
operator `KubernetesReady` condition includes desired and current GPU
replicas but does not prove runtime capability or readiness to accept jobs.
No live scale-down/draining guarantee is made.

## Reproduction and evidence boundaries

```sh
make -j2 all workloads
make test-phase7c-cpu
bash scripts/check_phase7c_chart.sh
bash scripts/phase7b_envtest.sh
# Separate disposable CPU-only clusters; no GPU capacity fabricated.
bash scripts/phase7a_kind_smoke.sh
bash scripts/phase7b_kind_smoke.sh
# Physical NVIDIA CUDA host, not necessarily a Kubernetes node:
make test-phase7c-native CUDA_ARCH=-arch=native
# Separate natural-overlap experiments, both retaining the strict criterion.
make test-auto-adaptive-native CUDA_ARCH=-arch=native
make test-phase7c-event-adaptive-native CUDA_ARCH=-arch=native
python3 scripts/phase7c_colab_audit.py --output /tmp/idr-7c-native-audit
```

The native gate exercises the exact Kubernetes worker entrypoint using
loopback, the authenticated coordinator, CPU/GPU workers and real device
probes. It does not validate container startup, driver injection, Kubernetes
device allocation, scheduling on multiple physical GPU nodes or AI-model
serving. See [validation ledger](PHASE7C_VALIDATION.md) for actual observed
results, rather than treating these commands as proof of execution.
