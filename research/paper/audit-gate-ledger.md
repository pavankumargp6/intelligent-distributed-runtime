# Cross-phase audit gate ledger

This documentation-only ledger is derived from retained status records. A gate is one recorded top-level command/marker verdict, **not** an individual assertion, task, burst or workload record. Counts are not comparable pass-rate estimates because the suites, groups and candidate trees changed. A successful gate can contain an explicitly reported skip; the skipped assertion did not execute. Scope of the supplementary commands and corrected controls stays separate.

The initial 6A Colab run was observed as 29/31, but its raw archive was not recovered; its exact gate list/group breakdown is unavailable. See the [interrupted-run record](../results/phase6a/README.md#interrupted-first-audit). The replacement is not retroactively a pass of that first run. The initial 6B run remains 21/24; a separately corrected control executed once and passed all three cases, rather than rerunning the full audit.

## Reconciled counts

| Run | S | C | R | N | O | Z | X | Passed / executed |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 6A local main | 6 | 2 | 7 | 0 | 0 | 0 | 0 | 15/15 |
| 6A Colab replacement | 9 | 2 | 7 | 9 | 3 | 3 | 0 | 31/33 |
| 6B Colab initial | 5 | 3 | 2 | 10 | 1 | 3 | 0 | 21/24 |
| 6B local corrected | 3 | 3 | 2 | 0 | 0 | 0 | 0 | 8/8 |
| 6C local main | 3 | 4 | 6 | 0 | 0 | 2 | 0 | 15/15 |
| 6C local supplement | 0 | 0 | 0 | 0 | 0 | 0 | 5 | 5/5 |
| 6C Colab main | 5 | 4 | 6 | 11 | 4 | 5 | 0 | 35/35 |
| 6C Colab supplement | 0 | 0 | 0 | 0 | 0 | 0 | 5 | 5/5 |
| 6A local separate ASan/UBSan | 0 | 0 | 0 | 0 | 0 | 2 | 0 | 2/2 (separate) |
| 6A Colab first (observed only) | — | — | — | — | — | — | — | 29/31 |
| 6B corrected native control only | 0 | 0 | 0 | 1 | 0 | 0 | 0 | 1/1 (3/3 cases) |

Group key: **S** = Setup/toolchain/build; **C** = CPU/regression/analysis units; **R** = Archive/reanalysis; **N** = Focused native tests and controls; **O** = Natural-observation diagnostics and pilot; **Z** = Sanitizer executions; **X** = Standalone CPU integrations.

6C local = 15/15 main + 5/5 supplemental = 20/20 gate executions; 6C Colab = 35/35 main + 5/5 supplemental = 40/40 gate executions. The 6C Colab full-regression gate reports one EPERM sandbox skip; the local full-regression gate has none. No earlier failure was erased or retroactively made a pass.

The replacement 6A and initial 6B Colab full-regression gates also report a hosted EPERM sandbox skip. Separate local 6A sanitizer exits are stored in `local-sanitizers/status.txt`; both are zero. The 6B corrected native-control exit is stored in `idr-phase6b-corrected-control.zip:status.json` and is zero.

## Exact retained gate lists

### 6A local main

Source: `research/results/phase6a/idr-phase6a-local-audit.zip:local-run/status.json`.

| Group | Command gate | Result | Reported skips |
|---|---|---|---|
| S | `clone` | Pass | — |
| S | `checkout` | Pass | — |
| S | `compiler` | Pass | — |
| S | `clean` | Pass | — |
| S | `build` | Pass | — |
| S | `test-harness-syntax` | Pass | — |
| C | `regression` | Pass | — |
| C | `analysis-unit` | Pass | — |
| R | `checksums` | Pass | — |
| R | `raw-replay` | Pass | — |
| R | `paired-reanalysis` | Pass | — |
| R | `compare-analysis.json` | Pass | — |
| R | `compare-cells.csv` | Pass | — |
| R | `compare-pairs.csv` | Pass | — |
| R | `aggregate-replay` | Pass | — |

### 6A Colab replacement

Source: `research/results/phase6a/idr-phase6a-colab-audit.zip:status.json`.

| Group | Command gate | Result | Reported skips |
|---|---|---|---|
| S | `clone` | Pass | — |
| S | `checkout` | Pass | — |
| S | `compiler` | Pass | — |
| S | `gpu-info` | Pass | — |
| S | `nvcc` | Pass | — |
| S | `clean` | Pass | — |
| S | `build` | Pass | — |
| S | `gpu-probe` | Pass | — |
| S | `test-harness-syntax` | Pass | — |
| C | `regression` | Pass | SKIP: a sandbox operation was denied by the environment (EPERM). |
| C | `analysis-unit` | Pass | — |
| R | `checksums` | Pass | — |
| R | `raw-replay` | Pass | — |
| R | `paired-reanalysis` | Pass | — |
| R | `compare-analysis.json` | Pass | — |
| R | `compare-cells.csv` | Pass | — |
| R | `compare-pairs.csv` | Pass | — |
| R | `aggregate-replay` | Pass | — |
| N | `test-workloads-cuda` | Pass | — |
| N | `test-cuda-routing-native` | Pass | — |
| N | `test-auto-placement-native` | Pass | — |
| N | `test-auto-adaptive-native` | Fail | — |
| N | `test-gpu-memory-native` | Pass | — |
| N | `test-workloads-pipeline` | Pass | — |
| N | `test-persistent-native` | Pass | — |
| N | `test-event-dispatch-native` | Pass | — |
| N | `test-stream-native` | Pass | — |
| Z | `memcheck-vadd` | Pass | — |
| Z | `memcheck-reduce` | Pass | — |
| Z | `memcheck-matmul` | Pass | — |
| O | `fresh-pilot` | Pass | — |
| O | `pilot-replay` | Pass | — |
| O | `adaptive-overlap-diagnostic` | Fail | — |

### 6B Colab initial

Source: `research/results/phase6b/idr-phase6b-colab-audit.zip:status.json`.

| Group | Command gate | Result | Reported skips |
|---|---|---|---|
| S | `gpu-info` | Pass | — |
| S | `nvcc` | Pass | — |
| S | `compiler` | Pass | — |
| S | `clean` | Pass | — |
| S | `build` | Pass | — |
| N | `native-concurrency` | Fail | — |
| C | `regression` | Pass | SKIP: a sandbox operation was denied by the environment (EPERM). |
| C | `metrics-isolation` | Pass | — |
| C | `analysis-unit` | Pass | — |
| R | `raw-replay` | Pass | — |
| R | `aggregate-replay` | Pass | — |
| N | `test-workloads-cuda` | Pass | — |
| N | `test-cuda-routing-native` | Pass | — |
| N | `test-auto-placement-native` | Pass | — |
| N | `test-auto-adaptive-native` | Fail | — |
| O | `historical-diagnostic` | Fail | — |
| N | `test-gpu-memory-native` | Pass | — |
| N | `test-workloads-pipeline` | Pass | — |
| N | `test-persistent-native` | Pass | — |
| N | `test-event-dispatch-native` | Pass | — |
| N | `test-stream-native` | Pass | — |
| Z | `memcheck-vadd` | Pass | — |
| Z | `memcheck-reduce` | Pass | — |
| Z | `memcheck-matmul` | Pass | — |

### 6B local corrected

Source: `research/results/phase6b/idr-phase6b-local-audit.zip:status.json`.

| Group | Command gate | Result | Reported skips |
|---|---|---|---|
| S | `compiler` | Pass | — |
| S | `clean` | Pass | — |
| S | `build` | Pass | — |
| C | `regression` | Pass | — |
| C | `metrics-isolation` | Pass | — |
| C | `analysis-unit` | Pass | — |
| R | `raw-replay` | Pass | — |
| R | `aggregate-replay` | Pass | — |

### 6C local main

Source: `research/results/phase6c/idr-phase6c-local-audit.zip:status.json`.

| Group | Command gate | Result | Reported skips |
|---|---|---|---|
| S | `compiler` | Pass | — |
| S | `clean` | Pass | — |
| S | `build` | Pass | — |
| C | `controlled-auto-cpu` | Pass | — |
| C | `regression` | Pass | — |
| C | `metrics-isolation` | Pass | — |
| C | `analysis-unit` | Pass | — |
| R | `checksums-phase5c` | Pass | — |
| R | `checksums-phase6a` | Pass | — |
| R | `checksums-phase6b` | Pass | — |
| R | `raw-replay` | Pass | — |
| R | `phase6b-evidence` | Pass | — |
| R | `aggregate-replay` | Pass | — |
| Z | `asan` | Pass | — |
| Z | `ubsan` | Pass | — |

### 6C local supplement

Source: `research/results/phase6c/idr-phase6c-extra-local.zip:status.json`.

| Group | Command gate | Result | Reported skips |
|---|---|---|---|
| X | `test-workloads-runtime` | Pass | — |
| X | `test-cuda-routing-runtime` | Pass | — |
| X | `test-auto-placement-runtime` | Pass | — |
| X | `test-auto-adaptive-runtime` | Pass | — |
| X | `test-persistent-runtime` | Pass | — |

### 6C Colab main

Source: `research/results/phase6c/idr-phase6c-colab.zip:status.json`.

| Group | Command gate | Result | Reported skips |
|---|---|---|---|
| S | `gpu-info` | Pass | — |
| S | `nvcc` | Pass | — |
| S | `compiler` | Pass | — |
| S | `clean` | Pass | — |
| S | `build` | Pass | — |
| N | `native-concurrency` | Pass | — |
| C | `controlled-auto-cpu` | Pass | — |
| N | `controlled-auto-native` | Pass | — |
| O | `event-replay` | Pass | — |
| O | `event-strict` | Pass | — |
| O | `event-diagnostic` | Pass | — |
| C | `regression` | Pass | SKIP: a sandbox operation was denied by the environment (EPERM). |
| C | `metrics-isolation` | Pass | — |
| C | `analysis-unit` | Pass | — |
| R | `checksums-phase5c` | Pass | — |
| R | `checksums-phase6a` | Pass | — |
| R | `checksums-phase6b` | Pass | — |
| R | `raw-replay` | Pass | — |
| R | `phase6b-evidence` | Pass | — |
| R | `aggregate-replay` | Pass | — |
| N | `test-workloads-cuda` | Pass | — |
| N | `test-cuda-routing-native` | Pass | — |
| N | `test-auto-placement-native` | Pass | — |
| N | `test-auto-adaptive-native` | Pass | — |
| O | `historical-diagnostic` | Pass | — |
| N | `test-gpu-memory-native` | Pass | — |
| N | `test-workloads-pipeline` | Pass | — |
| N | `test-persistent-native` | Pass | — |
| N | `test-event-dispatch-native` | Pass | — |
| N | `test-stream-native` | Pass | — |
| Z | `memcheck-vadd` | Pass | — |
| Z | `memcheck-reduce` | Pass | — |
| Z | `memcheck-matmul` | Pass | — |
| Z | `asan` | Pass | — |
| Z | `ubsan` | Pass | — |

### 6C Colab supplement

Source: `research/results/phase6c/idr-phase6c-extra-colab.zip:status.json`.

| Group | Command gate | Result | Reported skips |
|---|---|---|---|
| X | `test-workloads-runtime` | Pass | — |
| X | `test-cuda-routing-runtime` | Pass | — |
| X | `test-auto-placement-runtime` | Pass | — |
| X | `test-auto-adaptive-runtime` | Pass | — |
| X | `test-persistent-runtime` | Pass | — |
