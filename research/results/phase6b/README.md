# Phase 6B — isolation and controlled native lease progress

**Status: completed native audit and corrected control; combined release gate failed.**
This is a test-only hardening increment over published Phase 6A
(`971e83905bfb6b8202fea2fc441cff9316263ced`). No production
runtime/scheduler source or Phase 5C/6A archived measurements changed.

## Changes and results

- Protocol and HTTP tests use a fresh temporary working directory and complete
  private WAL family, dynamically selected loopback endpoints, readiness
  checks and explicitly configured environment. The protocol client uses the
  configured runtime endpoint rather than hard-coded port 5001. Tests retain
  exact initial/final counters, HTTP GET/POST and process-liveness checks.
  Four concurrent isolated fixtures run with deliberately invalid inherited
  IDR variables; four invalid HTTP-port overrides are rejected. Dynamic port
  selection minimizes but cannot eliminate the bind-time race with unrelated
  processes. The existing Phase 6A replay retrieves its pinned HTTP fixture
  from the earlier Git commit so replay cannot accidentally use the new test.
- Local supplementary WAL diagnostic: removing only the old WAL basename
  leaves its manifest, segment and snapshot family. Re-opening the basename
  restores submitted=1/completed=1 before a new submission. This supports a
  plausible stale-state mechanism for the Phase 6A discrepancy, not a
  confirmed diagnosis of that past run and not a WAL recovery defect.
- New controlled event-path test: actual CPU reduce (65,537 elements) computes
  then holds **exit** at a test-owned barrier; native CUDA matmul (dimension
  33) completes on the dedicated CUDA worker while the CPU lease is still
  pending. The CPU is released and completes. Seeds 16001–16003, with a
  16 MiB CUDA budget; all six workload records must be native, verified,
  and match independent CPU reference digests. Dispatch and result order
  must match. The CPU-only mode tests release/progress without claiming GPU
  execution. This is a controlled outstanding-lease property, not measured
  natural overlap, kernel concurrency, or policy superiority.

## Colab audit (2026-12-27 UTC)

Native Tesla T4, 15,360 MiB, driver 580.82.07; CUDA toolkit 13.0.88,
native compute capability 7.5. Two archives came from saved Colab output,
with chunk lengths and SHA-256 checked before writing. The first candidate
tree was `f6ac237f760e4c5c64f94823536ce5a3b9c5fa25`.

| Initial gate group | Result |
|---|---|
| GPU/toolchain, clean build | 5/5; zero build warnings |
| Full regression | PASS; 343.105 s, one EPERM sandbox skip |
| Metrics isolation, analysis units, raw and aggregate replay | 4/4 |
| Inherited native gates | 8/9 |
| CUDA Compute Sanitizer memchecks | 3/3; zero reported errors |
| New native control | FAIL (terminal CPU query) |
| Historical diagnostic | FAIL (strict overlap not satisfied) |
| **Total original gates** | **21/24** |

The initial native control reached a terminal CPU result but the query
returned no terminal reply. The failure is consistent with the signed
query's second-granularity timestamp; the logs do not prove that was the
cause. The correction waits 1.1 seconds between the pending and terminal
query for the same task; authentication is unchanged. Only this test
was rerun on the corrected tree
`0ed27f7ab22aa5fc484add936a49f527ec9a13ee`. It passed **3/3 seeds**,
six native workload records, exact digests and expected coordinator
event order. The initial failure and test-only diff remain archived.
The initial full audit was not rerun on the corrected tree in Colab.

### Historical failure retained

The unchanged strict adaptive occupancy verifier still exits nonzero.
The diagnostic separately replays all 144 tasks, 4,704 workload records,
and 72 adaptive updates. Exactly 11/12 bursts have observed overlap.
The zero-overlap burst is **adaptive-eft, seed 6101**, eight CPU and four
CUDA tasks. Phase 6A's failed burst was confidence-eft/6101. Neither is
a numerical correctness failure, and neither determines why overlap was
absent. These polling-based lease intervals do not establish kernel
concurrency. The new controlled event-path test addresses a different
property and does not supersede the historical measurement criterion.
No failures or skips are reclassified as passes.

## Corrected local CPU audit (2026-12-28 UTC)

All 8/8 gates passed on the corrected source tree, with zero build
warnings, full regression (312.011 s) and no reported skips. The regression log retains two warning lines:
a deliberately permissive configuration-file permissions test and
a pre-existing unused `test_status` helper in `ha_protocol_test.c`. The
namespace-isolation test ran successfully and the sandbox-failure
test failed closed as expected. Metrics isolation, three CPU-only
release controls, analysis-unit tests, raw Phase 5C replay and
aggregate replay passed. The local audit is separate from the initial
Colab audit; it does not retest physical CUDA. The local status and
eight log hashes were independently checked before archiving.

## Independent verification and reproduction

From the repository root (Python 3.11+; CPU workload binary needed):
```sh
make all workloads
(cd research/results/phase6b && sha256sum -c SHA256SUMS)
python3 research/workloads/verify_phase6b_evidence.py research/results/phase6b
make test-metrics-isolation test-phase6b-concurrency-cpu
python3 tests/metrics_wal_residue_test.py
```

The verifier checks original gate coverage and log hashes, independently
replays the nested historical archive in diagnostic and strict modes,
recomputes all six native-control digests with the CPU reference binary,
and checks the coordinator dispatch/terminal sequence. Successful evidence
verification is **not** a successful combined release gate. An altered
regression log was rejected.

To reconstruct exactly the corrected candidate source tree from Phase 6A,
in a separate worktree at the pinned base extract `tested-source.diff` from
`tested-source.zip` and apply it with `git apply --index`, and check
`git write-tree` against the corrected tree above. To reconstruct the
initial source tree, extract `candidate.diff` from the corrected-control
ZIP and reverse-apply it with `git apply --reverse --index`, then check
`git write-tree` against the initial tree. Audit documentation, evidence
and this independent verifier were added after those source trees.

On a physical CUDA host (no mocks):
```sh
python3 research/workloads/phase6b_audit.py --native --jobs 2 --output /tmp/idr6b-native-audit
```
The audit may legitimately return nonzero; preserve the outputs. Use a new
output directory each run. The focused native control can be run with
`make test-phase6b-concurrency-native CUDA_ARCH=-arch=native`.
The CPU-only audit omits all CUDA gates:
```sh
python3 research/workloads/phase6b_audit.py --jobs 4 --output /tmp/idr6b-cpu-audit
```

## Retained files

- `idr-phase6b-colab-audit.zip`: original complete 24-gate log archive
  including nested historical diagnostic raw archive and first control failure.
- `idr-phase6b-corrected-control.zip`: corrected test, source correction,
  probe, three native control results and coordinator logs.
- `verified-colab-summary.json`: independent replay result.
- `tested-source.zip`: exact staged source diff before documentation/evidence.
- `idr-phase6b-local-audit.zip`: corrected CPU audit, all eight logs and status.
- `local-wal-residue.log`: supplementary local reproducer.
- `SHA256SUMS`: checksums for retained files.

The next release decision must distinguish functional event-path acceptance
from historical performance/occupancy observations, and retain the distinction between the hosted EPERM skip and the
successful local namespace-isolation and fail-closed sandbox tests. No performance
or novelty claim is added by Phase 6B.
