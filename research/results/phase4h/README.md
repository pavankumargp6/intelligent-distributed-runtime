# Phase 4H: concurrent native CUDA task service

**Passed on Google Colab (2026-12-26)**: NVIDIA Tesla T4, 15,360 MiB
reported by nvidia-smi, driver 580.82.07, CUDA toolkit 13.0.88.
The final focused tests took 14.95 s, physical experiment and verifier
29.13 s, independent verification 0.11 s, and CUDA workload regression
7.76 s. These are validation durations, not benchmark timings.

## Acceptance and limitations

- All 60 benchmark tasks complete, with 720 matched native repeat
  outputs and two verified physical recovery outputs. Independent CPU
  reference jobs: 32. All ten bursts attain their required slot count at
  both coordinator and service. All reservations balance and respect the
  cap. The physical fault fixture reaches exactly 16 MiB, blocks a
  non-fitting peer, terminates two active leases on service death and
  on deadline (one timed out, one failed), and executes subsequent
  work on a replacement service. An oversized request remains pending.
- Two-stream common-origin CUDA event intervals overlap in all five
  dual-stream bursts (sum of pairwise interval intersections, 0.827–0.978 ms
  per burst); single-stream overlap is zero. This is not evidence of SM
  occupancy, concurrent kernel execution, or hardware fault isolation.
- Mock fault tests also reject a wrong completion epoch and fail the
  peer conservatively. The native compile and existing CUDA workload
  regression pass; mocks are not used for performance measurements.
- The initial native matrix completed all ten trials and the physical
  fault cases, but its offline verifier attempted to parse the textual
  reset reason (`protocol_or_exit`) as an integer and exited. Only the
  verifier's reset-event counting expression was corrected. The entire
  unchanged matrix, focused tests, verification and CUDA regression
  were then rerun from the pinned base. Only this final run is reported;
  the initial failed acceptance is not silently counted as a pass.


- The complete local CPU-only regression suite (`make -j4 test`)
  passed, including the mock and admission fixtures. The pre-existing
  HA test source emitted an unused-function compiler warning; this is
  not a Phase 4H source-build warning.

## Performance

Five paired six-task bursts, 12 measured repeats per task, same event
control path and 16-MiB arena. Ratios use one-stream/two-stream within
each pair, then aggregate. 1.0 means parity; less than 1.0 is regression.

| Metric (median across bursts) | One stream | Two streams | Median paired ratio | Range |
| --- | ---: | ---: | ---: | ---: |
| Burst span | 236.893 ms | 191.090 ms | 1.240 | 1.208–1.293 |
| Startup-inclusive span | 1554.453 ms | 1500.095 ms | 1.032 | 1.023–1.061 |
| Per-burst P95 end-to-end | 187 ms | 123 ms | 1.520 | 1.467–1.558 |
| Per-burst median dispatch-to-result | 37.5 ms | 48.5 ms | 0.773 | 0.661–0.815 |

The two-stream configuration helps burst span, but individual
dispatch-to-result latency regresses and startup substantially reduces
benefit. P95 is the maximum of six tasks, not a robust population-tail
estimate. Both modes use the newly implemented arena; this is not
a comparison with an optimized external runtime or Phase 4G's shape cache.
The pilot is limited to one single-host T4, explicit GPU routing, a
shared service context and no HA. No cluster scalability or general
performance claim follows.

## Provenance

Public base `4fa5aa7df68ce39fec39402133c8cfe758294060`, tree
`f8ef6949baef71fc0d8788f8263f50288410545f`. Colab applied the exact
source diff and verified all 24 changed code/test files against
`manifest.json`. Local independent replay exactly reproduced
`verified-summary.json`. Original final evidence archive SHA-256:
`572c33500e65d6c756939390c4018cee361a14c9c253ca677ca73972122cde71`
(67,708 bytes). Raw JSON records match the ZIP byte-for-byte;
text build logs normalize whitespace.

```sh
python3 research/workloads/verify_stream_evidence.py research/results/phase4h/phase4h-native
make test-stream-admission test-stream-runtime
# NVIDIA CUDA required:
make test-stream-native CUDA_ARCH=-arch=native
```

See [the protocol](../../workloads/stream-execution.md).
