# Phase 4E: physical Tesla T4 CUDA microbatch pilot

**Passed on Google Colab, 2026-12-24.** Tesla T4, NVIDIA driver 580.82.07,
15,360 MiB reported by nvidia-smi, CUDA toolkit 13.0.88, GCC 13.3.0.
Focused prior CUDA/routing tests and the new pilot completed in 62.50 s
(41.24 s for compiling and executing the new physical experiment).
Validation elapsed time is not workload performance.

## Acceptance results

- 80 matched benchmark batches, 640 measured jobs.
- 12 odd-size smoke batches, 36 measured jobs.
- 3 measured exact-fit jobs at the two-slot 6,168-byte cap.
- 679 native CUDA measured job records matched 172 independently launched
  native CPU reference digests. Every warmup was also verified internally.
- One-byte-below-cap rejection; six malformed CLI rejections.
- Independent replay reproduced the aggregate JSON byte for byte.

## Results (five paired batch replicas per cell)

Median eight-job wall times (ms):

| Cell | Fresh | Serial | Pinned1 | Pinned2 |
| --- | ---: | ---: | ---: | ---: |
| vadd 262,144 | 10.717 | 7.576 | 5.134 | 3.249 |
| vadd 1,048,576 | 28.449 | 23.637 | 22.242 | 16.752 |
| reduce 1,048,576 | 10.718 | 7.706 | 6.357 | 3.988 |
| matmul 256 | 3.991 | 2.463 | 1.747 | 1.049 |

Median paired serial/mode ratios (above 1 favors mode; last column includes
one-time reusable setup and cleanup, not initial context or warmups):

| Cell | Fresh | Pinned1 | Pinned2 | Pinned2 incl. setup/close |
| --- | ---: | ---: | ---: | ---: |
| vadd 262,144 | 0.707 | 1.456 | 2.244 | 0.999 |
| vadd 1,048,576 | 0.835 | 1.069 | 1.431 | 0.764 |
| reduce 1,048,576 | 0.732 | 1.221 | 1.931 | 0.776 |
| matmul 256 | 0.619 | 1.431 | 2.370 | 1.013 |

The two-stream matrix multiply event traces had positive cross-stream
transfer/kernel interval overlap in five of five batches (median 123.584
microseconds); none of the other three cells did. These event intervals
can include waiting and cannot establish simultaneous hardware engine
occupancy or attribute speedup causally. Other sources of improvement
include pinned transfer characteristics and host-side pipelining. Short
batch inclusive ratios show most gains disappear when setup/close are
included, motivating longer-batch amortization as a follow-up hypothesis.

## Reproduction and provenance

See [fixed protocol](../../workloads/pipeline.md). The code manifest
identifies published Phase 4D commit
`445586672ab0d9ee41c51a199cd61ae30250af34` and all six modified code/test
file hashes; they matched the delivered source. The original Colab
archive has SHA-256
`41da35e6c68afd913c3b09e181f4e12e00c0b5686078ed1207376c114ed75aba`
(27,947 bytes). The repository removes the trailing blank line in the
compiler version log; measured records and summary remain byte-identical.
The evidence verifier can be run offline:

```sh
python3 research/workloads/verify_pipeline_evidence.py research/results/phase4e/phase4e-native
```

All results are isolated, same-host CUDA microbatch measurements, not
worker end-to-end or distributed throughput, multi-GPU scaling, robust
memory pressure or production integration evidence.

Additional post-benchmark Compute Sanitizer memcheck (full leak check)
ran dual-stream odd-size vadd 257, reduce 65,537 and matmul 33, each with
one warmup and three measured jobs. All three exited zero with
`ERROR SUMMARY: 0 errors`. See `memcheck.json` for the raw output from
the separate Colab cell, excluded from performance aggregates.
