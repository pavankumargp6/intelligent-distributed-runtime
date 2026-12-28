# Phase 6C — automatic placement progress and release audit

**Status (2026-12-28): completed main and supplemental native audits; all 40 Colab and 20 local gate executions pass, with one hosted sandbox skip.**

This follow-up to [Phase 6B](../phase6b/README.md) distinguishes a
deterministic correctness control from observed simultaneous worker
occupancy. It changes test orchestration and coverage, not production
scheduling or the frozen 280-cell Phase 5C experiment.

## Tested source and protocol

Published base: `e0edfb89d16192bc2d88781501eba0380825ade1`, source
tree `457305886015f49166c60cbb10f2ea22d412a49a`. The exact candidate
tree is `29af14d366df08426b6915d4934ce5c9bd7c7a10`. A separate
local clone has the same base tree but a different commit ID
(`2ec48907ed05892144f566abe1628e9ac922ffb7`). The source diff,
audit results and this independent verifier are separate from the
tested tree.

### Candidate change log (test coverage only)

- Add automatic-placement controls on both polling and event paths.
- Add a separate natural event-driven trace replay using the unchanged
  strict positive-overlap criterion, and expand the audit runner.
- Invoke the existing, previously uncalled `test_status()` from
  `tests/ha_protocol_test.c` in the regression suite. This deliberately
  expands the release gate's test coverage; it does not modify the HA
  wire format, implementation, or scheduling behavior.
- Retain the standalone CPU integration and evidence-verification
  harnesses outside the staged candidate, as documented above.

See the [cross-phase gate ledger](../../paper/audit-gate-ledger.md)
for exact recorded gate names, skips, failed exits and denominators.
The manuscript consolidation changes documentation only; no test
scope, acceptance criteria or archived results change after this run.

### Controlled automatic placement

Four policies (idle-static, static EFT, adaptive EFT and confidence
EFT), two dispatch paths (1.05-second polling and event-driven
one-shot), three fixed seeds (17001–17003): 24 native cells. The
CPU-only control uses seed 17001 across both paths and all four
policies (eight cells). Both jobs in a native cell are submitted with
automatic backend selection. A deliberately artificial profile
assigns a 200 µs service prior to CPU reduction (65,537 elements) and
CUDA matrix multiplication (dimension 33), and a 2 s service prior
to their opposite devices. This is an eligibility/progress control,
not a calibrated placement benchmark.

A test-owned CPU executable wrapper runs the real CPU workload and
holds its exit until the GPU task has completed and the CPU task is
queried as pending. The test then releases CPU exit and verifies
terminal success. The event path uses a 16 MiB CUDA budget; the
polling control uses the ordinary unbudgeted one-shot path. Each
cell requires native workload records, CPU-reference digests, exact
dispatch and terminal ordering, and reproducible forecast/observation
arithmetic (including the first adaptive EWMA/residual update or no
learning for static policies). A 1.1-second interval separates signed
queries for the same CPU task, as in the corrected Phase 6B fixture.

The artificially extended CPU lease guarantees the opportunity for
overlap and checks GPU progress despite that outstanding lease. It
does not force concurrent computation, measure hardware occupancy,
or establish natural overlap or latency improvements.

### Natural trace replays

The existing Phase 4C strict polling criterion remains unchanged:
all 12 bursts must have positive intersection of the CPU and CUDA
lease intervals. A separate fresh unbarriered event-driven replay
uses the same three historical traces and four policies with a new
calibration and budgeted one-shot event path. Its strict verifier
requires the same positive-overlap criterion and all existing
numerical, forecast, model and timing checks; its diagnostic retains
the individual zero-overlap bursts and exits nonzero when strict
overlap fails. The path log separately records event dispatch and
same-connection results. This is a configuration comparison, not
an isolated event mechanism experiment (memory admission also
differs). Neither replay is included in the held-out Phase 5C study.

### Reproduction

From the repository root with Python 3.11+, a C compiler, and (for
native tests) CUDA toolkit and Compute Sanitizer:
```sh
make all workloads
make test-phase6c-auto-cpu
make test-phase6c-auto-native CUDA_ARCH=-arch=native
python3 research/workloads/phase6c_audit.py --native --jobs 2 --output /tmp/idr6c-native-audit
# CPU-only audit, on a separate host or after the native run:
python3 research/workloads/phase6c_audit.py --jobs 2 --output /tmp/idr6c-cpu-audit
```

Use an unused output directory. The comprehensive runner records
actual gate exits, markers, build warnings, skip lines, log hashes
and explicit separate acceptance and strict-observation verdicts.
The five standalone CPU integration targets run sequentially in the
separate `phase6c_extra_cpu.py` harness after the main audit. Use a
fresh build/output tree; the integration scripts write to build/.
A failed strict observation is still a failed combined release
gate; it is not reclassified as a success. The original 280-cell
archive is replayed, not rerun or overwritten.

The independent evidence verifier uses the native CPU workload
binary to recompute reference digests and reconstruct controls,
checks the coverage and hash of all audit logs, and replays complete
natural trace archives. It validates the evidence rather than
requiring it to describe a successful experiment. The `--partial`
option is only for interrupted audits and explicitly lists missing gates.

## Fresh CPU-only audit (local)

All 15/15 main gates passed on the candidate source tree: zero compiler
warnings in the clean build; 312.84 s full regression with no
reported skips; eight CPU auto-placement controls; concurrent
metrics isolation; Phase 5C analysis unit, checksum, raw and
aggregate replays; Phase 6B evidence replay; ASan and UBSan
unit/smoke tests. The sanitizer script leaves leak detection
disabled by default. The expected permissive-config-file warning
in the regression remains; the formerly unused HA status helper
is now exercised. Local reference digests and event sequences
were verified again after the run. Modified log, digest, event
and missing-gate copies of the local artifact were all rejected.
Five standalone CPU integration targets not called by `make test`
(workload runtime, CUDA routing runtime, automatic placement runtime,
adaptive runtime, and persistent runtime) also passed, 5/5, in a
separate supplementary run. These CPU-only integration fixtures
include explicit mocks where required; they are not CUDA evidence.
Together the main and supplemental local audits record 20/20
passing gate executions (not 20 individual test assertions).

For exact tested-source reconstruction, run in a separate worktree
at the published base above:
```sh
git worktree add --detach /tmp/idr6c-reproduce e0edfb89d16192bc2d88781501eba0380825ade1
# Assume the enclosing current directory is the final research branch.
unzip -p research/results/phase6c/tested-source.zip candidate.diff > /tmp/idr6c-candidate.diff
cd /tmp/idr6c-reproduce
git apply --index /tmp/idr6c-candidate.diff
git write-tree
# Expect 29af14d366df08426b6915d4934ce5c9bd7c7a10
```

Local evidence verification (on the final research branch):
```sh
make all workloads
python3 research/workloads/verify_phase6c_evidence.py \
  research/results/phase6c/idr-phase6c-local-audit.zip \
  --extra research/results/phase6c/idr-phase6c-extra-local.zip
```

## Native T4 findings

The fresh Colab session verified the published commit, base tree
and exact staged candidate tree before executing. The hardware is
Tesla T4 (15,360 MiB reported by nvidia-smi, driver 580.82.07,
compute capability 7.5, CUDA 13.0 runtime and toolkit 13.0.88).

| Controlled test | Cases | Verified native records |
|---|---:|---:|
| Forced placement, inherited Phase 6B control | 3/3 | 6 |
| Automatic placement, polling and event paths | 24/24 | 48 |
| CPU-only automatic control in Colab | 8/8 | 8 CPU records |

Each automatic native case demonstrates a CUDA result while the
CPU lease remains pending, followed by a successful CPU result.
Both real workload digests are checked independently against CPU
references. Artificial estimates and a held CPU exit make this
a correctness/progress test rather than an uncontrolled
performance or overlap comparison.

| Natural configuration | Strict overlap bursts | Tasks | Workload records | Adaptive updates |
|---|---:|---:|---:|---:|
| Unchanged polling harness | 12/12 | 144 | 4,704 | 72 |
| Separate event-driven configuration | 12/12 | 144 | 4,704 | 72 |

Both strict verifiers and diagnostics pass in this fresh run.
The earlier 6A and 6B 11/12 observations are retained. This is one
new run per configuration; natural occupancy repeatability
remains unestablished. These results are not evidence of
kernel concurrency or isolated event-dispatch speedup.

The full regression passes on T4 (340.922 seconds); one
environment-denied sandbox operation (EPERM) is explicitly
skipped, while the full local regression has no reported skips.
The clean native build has zero compiler warnings. All nine
inherited native targets pass, including routing, adaptive placement,
memory admission, pipeline, persistent service, event dispatch and
streams. All three independent CUDA Compute Sanitizer memchecks
(vadd, reduce and matmul) report zero errors.

## Complete final audit and independent verification

| Colab gate group | Passed |
|---|---:|
| GPU/toolchain, clean build | 5/5 |
| Inherited forced-control and both new automatic controls | 3/3 |
| Natural event replay, its strict verifier and diagnostic | 3/3 |
| Regression, metrics isolation, analysis unit, three checksum checks, raw/aggregate and Phase 6B replay | 9/9 |
| Nine inherited native targets, including strict historical polling | 9/9 |
| Historical diagnostic | 1/1 |
| CUDA Compute Sanitizer independent memchecks | 3/3 |
| ASan and UBSan unit/smoke | 2/2 |
| **Main audit** | **35/35** |
| Supplemental CPU integration targets | **5/5** |
| **Total gate executions on Colab** | **40/40** |

The combined main audit exits zero with both acceptance and
strict-observation flags true. All supplemental standalone targets
exit zero. The two sanitized builds each emit the same five
ignored-`write` return-value warnings in the pre-existing
`tests/connection_pool_test.c` fixture under Colab's compiler;
no sanitizer errors or failed smoke tests are reported. These are
not clean-build warnings; the clean build is warning-free.
The single hosted EPERM skip remains and is not counted as an
executed assertion. The local suite has no regression skips.

The original Colab archive and supplemental archive were recovered
from the notebook output with checked byte lengths and SHA-256.
The independent verifier passed both in Colab and on a distinct
CPU host: their resulting JSON files are **byte-for-byte identical**.
In addition to checking the gate and log identities, it reconstructs
all 24 automatic, three forced, and eight CPU-only controls and
recomputes 45 distinct CPU reference digests for each natural
replay. Both natural traces fully replay 144 tasks, 4,704 records
and 72 adaptive updates apiece. The earlier strict failures remain
recorded; a clean audit is not proof of repeatability, GPU kernel
concurrency, or production readiness.

From the final branch:
```sh
make all workloads
(cd research/results/phase6c && sha256sum -c SHA256SUMS)
python3 research/workloads/verify_phase6c_evidence.py \
  research/results/phase6c/idr-phase6c-colab.zip \
  --extra research/results/phase6c/idr-phase6c-extra-colab.zip \
  --output /tmp/idr6c-replayed.json
cmp /tmp/idr6c-replayed.json research/results/phase6c/verified-colab-summary.json
```

Retained artifacts:
- `idr-phase6c-colab.zip`: all 35 gate logs, status, source diff,
  controlled and event trace records and nested polling archive.
- `idr-phase6c-extra-colab.zip`: five supplemental CPU integration
  logs, status and exact post-audit harness.
- `verified-colab-summary.json`: summary produced in Colab and
  reproduced byte-for-byte locally.
- `idr-phase6c-local-audit.zip`, `idr-phase6c-extra-local.zip`,
  `verified-local-summary.json`: separate local CPU main and
  supplemental audits (20/20).
- `tested-source.zip`: exact staged source delta, before the
  documentation, evidence and post-audit verifier/harness additions.
- `SHA256SUMS`: retained artifact checksums.
