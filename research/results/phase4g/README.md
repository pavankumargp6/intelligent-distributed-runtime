# Phase 4G: physical event-driven CUDA dispatch pilot

**Passed on Google Colab (2026-12-26)**: Tesla T4, 15,360 MiB,
driver 580.82.07, CUDA toolkit 13.0.88, GCC 13.3.0. The focused CPU
and native CUDA tests took 8.89 s, the physical experiment and verifier
87.84 s, and independent repeat verification 0.09 s. These are
validation times, not benchmark metrics.

## Acceptance

- Five matched nine-task bursts in each mode (90 completed native
  tasks), with 30 cache hits and 15 misses each. One service PID per
  burst, matched task/epoch records, successful queries and balanced
  GPU memory reservations. All digests match CPU references.
- Two physically executed recovery tasks pass after service process
  death and task deadline expiry on replacement PIDs. An oversized
  task remains pending and has no GPU reservation. This is not a
  device reset or physical GPU fault.
- Independent verification covers 92 native output records and
  47 independently executed CPU reference jobs.
- Separate control fixtures pass 12 same-second heartbeats, identical
  replay rejection, idle timeout, duplicate wait rejection, registration
  generation invalidation, pipelining and disconnect cancellation,
  wrong accept epoch and submission-wake checks. A signed response with
  the wrong request identifier is rejected. The control fixture's wait
  expired after 1000.63 ms; a submission woke a parked waiter in 4.70 ms.
  These fixture observations are not native task performance.
- The complete local CPU-only `make -j4 test` completed successfully,
  including the mock service wrong-epoch fault. The source build
  produced no compiler warnings; the existing HA protocol test emits
  an unused-function warning (unrelated to Phase 4G).

## Performance

Five paired nine-job bursts with the same persistent service in both
modes, 1.05 s legacy cycle versus bounded event wait with immediate
same-connection result reporting:

| Metric (median across bursts) | Legacy poll | Event mode | Median paired poll/event ratio | Range |
| --- | ---: | ---: | ---: | ---: |
| Burst span | 9.558 s | 0.210 s | 45.593 | 34.032–46.261 |
| Startup-inclusive span | 10.867 s | 1.549 s | 7.013 | 6.858–7.154 |
| Per-burst median queue wait | 5238 ms | 44 ms | 119.727 | 102.765–130.950 |
| Per-burst P95 end-to-end | 9499 ms | 117 ms | 81.188 | 51.435–89.500 |
| Per-burst median dispatch-to-result | 12 ms | 13 ms | 0.917 | 0.706–1.000 |

Ratios are computed within each pair before taking the median, not
from the displayed medians. The dispatch-to-result latency shows
a modest regression rather than improvement, and both modes have
zero median setup time because most jobs hit the cache. The large
span ratio removes an intentionally retained polling delay on a small
nine-job burst; it is not a CUDA kernel speedup, peak throughput,
scheduler scaling, or a comparison with a tuned production scheduler.
Including startup reduces the span ratio to 7.013. The two control-plane
changes are not separately ablated. P95 is the maximum of nine
observations; no population-tail inference, other GPU generalization,
HA support or multi-slot/device scalability is claimed.

## Provenance

Colab checked public base `cd1ec93a676f57fd0033d8d12a55aec764496d43`
and base tree `dd1a4335903923c48faf3be9857c19ce1c9ca855` before
applying the measured source diff. All 14 source hashes match
the delivery. Original evidence ZIP SHA-256:
`4ab123dacdc1841e333cc73ff58898a75c1426649da723447784c3b7f78624e9`
(30,492 bytes). Repository raw JSON files are byte-identical to
the archive; textual build logs normalize trailing whitespace.
The independently replayed verified summary exactly matches Colab's.

```sh
python3 research/workloads/verify_event_evidence.py research/results/phase4g/phase4g-native
make test-event-dispatch
# On a supported native NVIDIA GPU:
make test-event-dispatch-native CUDA_ARCH=-arch=native
```

See [the protocol](../../workloads/event-dispatch.md).
