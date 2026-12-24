# Phase 4F: physical persistent CUDA worker pilot

**Passed on Google Colab (2026-12-24).** NVIDIA Tesla T4, driver
580.82.07, 15,360 MiB, CUDA toolkit 13.0.88, GCC 13.3.0.
The focused tests took 24.68 seconds; the physical experiment including
compilation, fault injection, sanitizer, reference runs and offline
verification took 130.64 seconds. Total validation was 156.21 seconds,
not workload performance.

## Acceptance

- Five paired nine-task bursts per mode, 90 completed distributed runtime
  tasks, all on the named CUDA worker. All outputs match independent native
  CPU digests. One-shot and persistent worker modes share the same kernels.
- Each persistent trial reports one service PID, six cache hits and three
  cache misses, for 30 hits and 15 misses. Each task's id and epoch match
  the service dispatch. The coordinator's per-task memory reservations and
  releases balance.
- Two separate physical fault injections: suspended service killed after
  task dispatch (FAILED) and suspended service allowed to expire its
  execution deadline (TIMED_OUT). Both subsequent jobs complete with
  matching CPU digests on replacement service PIDs. An over-budget task
  stays queued.
- Direct service exact-fit 3,084-byte request and subsequent same-shape
  reuse pass, an over-budget request is rejected, and a malformed packet
  is refused. Six odd-size direct jobs across three shape groups pass
  full Compute Sanitizer memcheck with zero errors and zero bytes leaked.
  The separate mock experiment rejects a wrong-epoch reply; this is
  control-path evidence, not a physical GPU fault.
- The independent verifier checks 100 measured native outputs against
  55 separately launched CPU reference jobs (90 benchmark, 2 recovery,
  2 exact-fit, 6 instrumented). Three unsafe configurations are rejected.

## Performance

Medians across five paired nine-task bursts, one-shot vs persistent:

| Metric | One-shot | Persistent | Median paired ratio | Range |
| --- | ---: | ---: | ---: | ---: |
| Per-burst median dispatch-to-result | 310 ms | 11 ms | 27.364 | 23.846–28.273 |
| Per-burst P95 end-to-end | 9,772 ms | 9,489 ms | 1.030 | 1.027–1.031 |
| Burst span | 9.840 s | 9.578 s | 1.027 | 1.024–1.032 |
| Startup-inclusive span | 11.241 s | 10.895 s | 1.033 | 1.021–1.038 |

Ratios are calculated per pair before taking the median; they need not
equal the ratio of the displayed medians. The baseline median of
per-burst median CUDA setup is 187.465 ms; the persistent median is zero
because six of nine requests per burst are cache hits. This excludes the
service startup and the three shape-specific misses per burst. The
1.05-second polling cadence dominates queueing, so the 27.36x service
latency ratio must not be interpreted as whole-runtime throughput or
kernel speedup. The P95 is the maximum of nine observations; no claim
of population-tail latency or generalization to other hardware is made.
The experiment does not test multi-stream worker execution, multi-GPU,
physical device faults or memory contention.

## Provenance and reproduction

The Colab clone validated public base
`2cbd22e51a7f715f1c0620007441473d780609d2` and tree
`33fc4f1d7231d65c59c0db0d472ba5d96f6d8dc2` before applying the
test-source diff. All eleven source file hashes in the manifest
match this delivery. Original evidence ZIP SHA-256:
`f56a083fb41a2891557baef98bb844e090ae5b7d96be77324cf3fa5cbdb7b8a7`
(28,830 bytes). Repository logs strip terminal blank lines; the
measured JSON files are byte-identical to the archive.

After the Colab run, legacy shell test build lists were updated to link
the new persistent worker compilation unit (the first local full suite
identified this link omission). This is test-only and does not alter
the eleven measured source files or GPU binary. The full local
`make -j4 test` rerun completed with all tests passed. See the fixed
[protocol](../../workloads/persistent-worker.md). To independently reproduce
the statistics:

```sh
python3 research/workloads/verify_persistent_evidence.py research/results/phase4f/phase4f-native
```
