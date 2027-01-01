# Phase 7D — bounded native model inference prototype

This development component sits alongside, not inside, IDR's durable
scheduler. It is a first step toward AI infrastructure, not a trained
model, LLM, TensorRT implementation, or production serving stack.

## Architecture

```
loopback HTTP POST /infer -> bounded admission queue -> batch collector
                         -> persistent local engine RPC -> CPU or CUDA
                                                      -> logits per request
```

- A generated two-layer FP32 MLP (32 features, 64 ReLU activations, eight
  logits) performs actual matrix-vector products and bias additions. A
  uint32 seed deterministically generates its weights; the seed is a
  fixture identity, not an external checkpoint or learned model.
- The native engine supports explicit LOAD/UNLOAD/RUN lifecycle commands;
  loads are refused while a model is resident. The HTTP process loads
  one model at startup. Model replacement through HTTP is not supported.
- CPU and CUDA have the same topology, weights, finite feature bounds and
  output order. The CUDA backend selects device zero and never falls back
  to CPU. It allocates one 23,840-byte device arena at model load: 10,528
  bytes of model data and 13,312 bytes of maximum batch workspace.
  Admission checks the arena budget, not driver/context overhead or other
  processes' allocations. Weights remain resident until unload.
- The batch collector uses one native engine and at most 32 rows per
  batch (eight by default). Pending queue capacity defaults to 64, plus
  at most one active batch; maximum collection interval defaults to 5 ms.
  This is a collection window, not an end-to-end latency guarantee.
- The local HTTP adapter accepts one 32-feature row per request; payload
  limit 4 KiB, at most 64 handling threads, queue saturation returns 429,
  excess connections may be closed, malformed input returns 400.
  Engine I/O is deadline-bounded and failures stop new admission; every
  accepted future receives the result or an error. Client timeouts are
  not cancellation and do not retry inference.
- HTTP binds only to loopback; it has no authentication, TLS, network
  multi-tenancy, WAL, durable retry, model registry or Kubernetes control
  plane integration. Do not expose it publicly.

## Local reproduction

```bash
make test-phase7d-cpu
make test-phase7d-native CUDA_ARCH="-gencode arch=compute_75,code=sm_75"
python3 inference/service.py --backend cpu --binary build/idr-inference
# In a second terminal:
python3 - <<'PY'
import json, urllib.request
url = "http://127.0.0.1:8081/infer"
req = urllib.request.Request(url, json.dumps({"features": [0.25]*32}).encode(),
                             {"Content-Type": "application/json"})
print(urllib.request.urlopen(req).read().decode())
PY
```

For physical CUDA, pass `--backend cuda --binary build/idr-inference-cuda`.
A CPU-only machine must not satisfy the native gate. The test uses an
independently implemented double-precision calculation, with absolute and
relative tolerance 2e-5, checks lifecycle, invalid input, exact budget
admission, deterministic repeats, native batching, loopback HTTP, and
deterministic queue saturation/fault behavior (test double). A benchmark
prints 50 warm engine-RPC measurements at batch sizes 1, 8 and 32; timing
includes serialization, copies and result parsing, not only kernels.

## Image targets

```bash
docker build -f packaging/Dockerfile.inference --target cpu -t idr-inference:cpu .
docker build -f packaging/Dockerfile.inference --target cuda -t idr-inference:cuda .
docker run --rm --gpus all idr-inference:cuda
```

The images run as UID/GID 10001. The server is intentionally bound to
container-local loopback; use a local probe or controlled port-forward
rather than a public Service. The CUDA image needs a compatible host
driver and NVIDIA container runtime. No GPU Kubernetes allocation is
inferred from image compilation or Colab tests.
