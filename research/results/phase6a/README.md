# Phase 6A — reproducibility and regression audit

This audit freezes the physical placement results from Phase 5C. Its purpose
is to make the artifact independently replayable and to detect regression
or environment-dependent validation failures, not to tune the scheduler or
collect favorable replacement trials.

## Pinned source and evidence

- Published source: `69e54280d1aeda18a9946d23636b3b5be25c15ae`.
- Published tree: `9644cd22317ca5adedc010ef9c56211b3fc58640`.
- Original 280-cell archive: unchanged Phase 5C SHA-256
  `d83decb6999ceb12833c55e74553593c2a1ebbb2377e4032097e2f5d1578f353`.
- All three Phase 5C analysis files were independently reproduced byte-for-byte
  from that archive in a fresh Colab clone and a Linux CPU checkout.
- An earlier local CPU build, full regression suite, six analysis tests, ASan and
  UBSan smoke/unit suites passed. A separate repeated run failed the metrics
  count fixture (two submitted/completed tasks rather than one). The sanitizer
  harness defaults to disabled leak detection; this is not exhaustive memory-safety
  or concurrency testing.

## Recovered fresh local audit

The replacement CPU-only audit with the test-only HTTP port set to 18080
passed all 15 gates, including a zero-warning build, full regression
suite, six analysis tests, archive checks, raw verification and exact
comparison of all three analysis files. Every retained gate log was
independently checked against its recorded SHA-256. CPU-only execution
does not establish native GPU execution. Fresh ASan and UBSan unit and
smoke runs both exited zero (leak checks disabled by the harness default).
The [local logs and verifier outputs](idr-phase6a-local-audit.zip) retain
this evidence. The earlier metrics-count
mismatch is retained as an observation, not treated as a resolved
production defect.

## Interrupted first audit

An initial independent T4/CUDA 13.0 audit was observed through its completed
31-gate summary. Twenty-nine gates passed, including native workloads,
device routing, static placement, admission, persistent and event dispatch,
two-stream tests, all three Compute Sanitizer memchecks, and the separate
14-cell pilot. Two gates did not pass: the regression suite hit the
Colab-reserved HTTP port 8080 (afterwards independently confirmed by a
listening-socket listing), and the historic strict adaptive-concurrency
verifier rejected a burst without observed simultaneous CPU/GPU worker
occupancy. The adaptive harness had completed all twelve bursts; the strict
verifier stopped early. The first runtime was disconnected before the retry,
diagnostic replay, or archive transfer completed; those original raw logs
are not available in this checkout. The originally observed archive was
139,759 bytes with SHA-256
`a9242fdcf7af903f1208d5b9ee63dda712e315c30bbcdbb494d0ee3fcb029998`;
this identifier is provenance only, not a claim of successful recovery. These are observed results, not
independently replayable from the recovered repository. They are disclosed
rather than silently replaced by the fresh audit. No original holdout
measurement is lost or changed.

## Replacement native audit (recovered and independently verified)

A fresh native Tesla T4 (compute capability 7.5, CUDA 13.0) Colab run
completed every scheduled audit gate. The archive is retained and
independently replayed locally, including all log hashes, the pilot,
and the failed adaptive run's diagnostic. The audit status is **failed**,
not a release certification.

| Gate or evidence | Result |
|---|---|
| CPU/CUDA clean build | Pass, zero warnings |
| Full regression suite, test port 18080 | Exit 0; one sandbox operation skipped (EPERM) |
| Archive and statistical analysis replay | Pass, all 280 cells, three byte-identical files |
| Focused native CUDA/runtime gates | 8/9 pass |
| CUDA Compute Sanitizer memcheck | 3/3 pass, zero reported errors |
| Fresh separate feasibility pilot | 14/14 cells; 84 jobs, 1,008 repeat checks |
| Trace-off controls (separate pilot) | 12 jobs, 144 repeat checks |
| Independent adaptive diagnostic | 12 bursts, 144 tasks, 4,704 workload records; 11/12 with observed occupancy overlap |
| Overall audit | 31/33 gates pass; one strict failure plus its non-passing diagnostic |

The historic Phase 4C strict verifier again rejected the confidence-EFT
burst with trace seed 6101. Eight CPU and four CUDA tasks completed in
that burst but the recorded worker-occupancy intervals did not intersect.
The diagnostic replays all remaining invariants and reports every burst;
it exits 1 (the make target exits 2) because the strict gate is not met.
This does not establish kernel nonconcurrency or a workload correctness
failure, nor does it identify the cause of the missing overlap.

The native full suite's sandbox skip is not a pass for that omitted
operation. The new pilot is a six-task-per-cell feasibility exercise,
with 57 CPU and 27 CUDA evaluation jobs (835 scans), plus 36 calibration
jobs and two trace-off cells. It is not a replication of the 280-cell
performance matrix, and neither pilot nor diagnostic is pooled with
the Phase 5C analysis.

Evidence: [native audit archive](idr-phase6a-colab-audit.zip),
[independently verified summary](verified-colab-summary.json), and
[SHA-256 checksums](SHA256SUMS). Run from the repository root:

```sh
(cd research/results/phase6a && sha256sum -c SHA256SUMS)
# A strict release gate correctly fails.
python3 research/workloads/verify_phase6a_evidence.py \
  research/results/phase6a/idr-phase6a-colab-audit.zip
# Explicit failure-audit mode verifies evidence, not an all-green status.
python3 research/workloads/verify_phase6a_evidence.py \
  research/results/phase6a/idr-phase6a-colab-audit.zip --allow-failed
```

The strict command exited 1; explicit failure-audit mode verified the
retained archive and exited 0 with status `failed`. A copy with an
altered memory-check log was rejected by its log checksum.

## How to reproduce

Requirements: Linux, Git, GCC or compatible C compiler, GNU Make, Python
3.11+, the existing test utilities (`ss`, `curl`, etc.), and sufficient
scratch space (at least several GiB). Native gates additionally require a
working NVIDIA GPU, CUDA toolkit (`nvcc` and Compute Sanitizer), and
permission to execute the runtime tests. Run on an isolated test host: the
legacy regression suite still uses coordinator port 5001 and other fixed
ports. Do not terminate unrelated listeners.

From the Phase 6A checkout:

```sh
# Fresh disposable clone; CPU-only does not claim new GPU execution.
python3 research/workloads/phase6a_audit.py --source "$PWD" \
  --output /tmp/idr6a-cpu --jobs 2
# On a native CUDA host, choose an unused alternate HTTP metrics test port
# when 8080 is reserved (for example, in Colab).
python3 research/workloads/phase6a_audit.py --source "$PWD" \
  --output /tmp/idr6a-native --native --metrics-port 18080 --jobs 2
```

The runner pins the Phase 5C commit/tree, builds in a disposable clone,
uses the exact test-only metrics-port fixture revision, runs the full
archive replay and independently compares the analysis files. `--native`
additionally executes the named CUDA gates, three odd-size Compute Sanitizer
memchecks and a separately calibrated fixed pilot. Its status remains failed
if a strict native gate fails. It records the fixture checksum, commands,
return codes, warning/skip lines and log hashes. The strict verifier must
exit nonzero on a failed gate; `--allow-failed` checks evidence integrity
without treating a failed audit as a successful regression run. A failed overlap gate is
diagnosed separately without changing its pass criterion. The output
directory must be new; no attempt is appended to the original holdout.

The only runtime test adjustment was in `tests/metrics_http_test.sh`. It uses
`IDR_METRICS_TEST_PORT` (default 8080) rather than assuming 8080 is free;
no production or original physical-study execution code was modified. The
local test passed on default and alternate ports, rejected 5001 and 65536,
and passed on 18080 even when a dummy listener occupied 8080.

The new `--diagnose-overlap` option of the historical Phase 4C verifier
continues checking correctness and model replay after a zero-overlap burst
however it still returns nonzero if the strict occupancy gate fails. Its
normal strict mode and original archived results are unchanged. The
previously successful 12-burst archived study produces identical reports
with and without diagnostic mode.

## Regenerate the manuscript figure

Use Matplotlib (the archived figure was rendered with version 3.10.8):

```sh
python3 research/workloads/plot_phase5c.py research/results/phase5c \
  research/paper/figures/phase5c-primary-pairs.pdf
cd research/paper
tectonic main.tex  # or latexmk -pdf main.tex
```

The figure plots all 40 stored primary paired observations and their
pre-specified regime-specific means/intervals. It uses no new measurements
or inferential procedure. The raw holdout, manifest, paired contrasts,
bootstrap, primary outcome and pre-specified analysis are unchanged.
