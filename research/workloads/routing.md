# CUDA worker capability routing (Phase 4A)

CPU-only deployments retain the original default worker behavior. A CUDA
worker is opt-in; no CUDA toolkit or GPU is needed for normal runtime builds.

## Build and test

```sh
make -j2 all workloads
make test-cuda-routing test-cuda-routing-runtime
# With toolkit and physical NVIDIA GPU:
make test-cuda-routing-native CUDA_ARCH=-arch=native
```

For manual deployment, configure the existing authenticated worker and
coordinator environment and command allowlist as usual, then set
`IDR_CUDA_WORKLOAD_BINARY=/absolute/path/idr-workload-cuda` **only** for
the dedicated CUDA worker. Build that binary with the CUDA workload target.
Use a unique worker ID and configure the process's visible devices before
starting it. Its executable must exist at the same absolute path used by
the submitting client, and be trusted by the operator. The worker runs
`--probe cuda 0` at startup and refuses registration if the probe fails.
One logical slot is advertised, independent of the usual CPU slot count.

After authentication, the extended registration protocol is
`REGISTER|id|cpu_pct|mem_bytes|0|1|CUDA_V1|/absolute/path/idr-workload-cuda`.
The new worker requires `REGISTER_ACK|CUDA_V1`; it will not accept an
ordinary legacy ACK as capability negotiation. Legacy CPU registrations
continue to use their old formats. The new coordinator rejects malformed
extension fields rather than silently discarding them.

The reserved executable basename `idr-workload-cuda` requires an absolute
path and the version-1 positional argument shape:
`cuda <vadd|reduce|matmul> <size> <seed> <warmups> <repeats> 0`.
Only an eligible worker advertising that exact path may claim the job.
Normal CPU workers cannot claim reserved CUDA tasks, and dedicated CUDA
workers cannot claim ordinary tasks. Device 0 refers to the worker's
visible CUDA device, not a globally unique physical identifier.
The task command and args remain persisted through the existing WAL;
the compatibility classification is derived from these fields after
recovery. There is no implicit fallback or CPU substitution.

The queue selects the highest-priority compatible task with FIFO among
ties. Incompatible tasks stay queued, so an unavailable GPU does not
block valid CPU jobs. If no compatible worker registers, a CUDA job
can remain pending. Coordinators, GPU workers and clients must be
upgraded consistently before accepting reserved CUDA jobs.

## Scope and limitations

This is a trusted-operator capability declaration and explicit path
contract, not device attestation or a sandbox for arbitrary commands.
Configure one dedicated agent per physical GPU (or isolated visible
GPU allocation); IDR does not enforce cross-process GPU exclusivity,
per-task GPU memory budgets, device UUID discovery, or automatic
CPU/GPU placement. A successful startup probe is not a permanent
health guarantee. GPU-specific failure/recovery and performance under
real concurrency remain to be evaluated. See the
[physical integration evidence](../results/phase4a/README.md).
