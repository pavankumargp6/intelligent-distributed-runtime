# Named native workloads (contract v1)

These commands run actual integer numerical work rather than simulated
durations. Standard C CPU backend is available without CUDA. Optional native
CUDA code is experimental and **not yet compiled or hardware-tested** in our
evaluation environment. See the [fixed pilot protocol](protocol.md) and
[native CPU results](../results/phase3a/README.md).

| Workload | Input | Output | CPU implementation | CUDA source |
|---|---|---|---|---|
| `vadd` | 2 uint32 vectors | elementwise uint32 sum | serial loop | grid-stride kernel |
| `reduce` | uint32 vector | uint64 sum | serial loop | two-pass shared-memory reduction |
| `matmul` | 2 square uint32 matrices | square uint32 matrix | cache-friendly serial loop | 16x16 tiled matrix kernel |

Inputs are bounded to 0–255; matrix dimensions 1–512 and vector lengths 1–4,194,304.
All samples (including warmups) compare exact output with a reference.
Every row reports a deterministic digest that can be checked across backends.

## CPU (no accelerator dependencies)

```sh
make test-workloads
./build/idr-workload --probe cpu
./build/idr-workload cpu matmul 128 3001 2 10
python3 research/workloads/benchmark.py --output build/phase3a-cpu
make test-workloads-runtime
```

The last command runs a real authenticated loopback coordinator/worker with
a private temp WAL, a single allowed executable and three queued workloads.
It checks task completion status and numerical digests; it does not measure
runtime latency or prove failure durability.

CLI syntax: `idr-workload cpu|cuda vadd|reduce|matmul size seed warmups repeats [cuda_device]`.
CPU-only executable rejects CUDA with exit code 3, producing no measurement.
No automatic GPU routing or resource reservations exist.

## Real NVIDIA host (opt-in)

Use a machine with a compatible NVIDIA driver, CUDA Toolkit (`nvcc`) and an
accessible GPU; install using NVIDIA's official instructions for the host OS.
No paid cloud resource is necessary if you have access to a lab/shared GPU.

```sh
nvidia-smi
nvcc --version
make test-workloads-cuda
./build/idr-workload-cuda --probe cuda 0
python3 research/workloads/benchmark.py --backend cuda \
  --binary build/idr-workload-cuda --cpu-reference build/idr-workload \
  --cuda-device 0 --output build/phase3a-cuda
```

Set `CUDA_ARCH` to an appropriate nvcc architecture flag when needed for the
specific installed toolkit and accelerator. The test target verifies odd
sizes, cross-backend digests and kernel output on the selected device (default
0). If the compiler, driver, probe, allocation, kernel, synchronization or
verification fails, stop and retain the error; do not produce simulated GPU
timings. The CUDA executable uses immediate launch checks plus synchronized
completion, two-phase blocking copies, and event timing for the kernel
interval. See NVIDIA's [CUDA programming guide](https://docs.nvidia.com/cuda/cuda-programming-guide/02-basics/intro-to-cuda-cpp.html)
and [event API reference](https://docs.nvidia.com/cuda/archive/13.4.2/cuda-runtime-api/cuda_runtime_api/group__CUDART__EVENT.html).
The source is not proof that these calls work on any particular hardware.

GPU result rows are written only for successful, verified executions; the
runner rejects incomplete/repeated output datasets and requires a CPU
reference executable to cross-check digests. Run CPU and CUDA on the same
host to compare comparable wall times. CUDA event compute is not directly
comparable to CPU total elapsed time, and per-call total excludes allocation
and process startup. Keep every dataset, including negative results.

For the opt-in persistent CUDA event wait and authenticated response
correlation, see [Phase 4G event dispatch](event-dispatch.md).
