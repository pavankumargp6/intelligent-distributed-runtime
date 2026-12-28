# IDR 0.9.0-research.1 — research preview

**Channel:** Experimental source-only pre-release (intended tag
`v0.9.0-research.1`). The tag and GitHub pre-release, not this document,
establish publication. The `main`/v0.8.0 line remains independent.

IDR is a durable C/POSIX task runtime with optional native CUDA
execution. This preview consolidates the heterogeneous runtime path,
frozen physical placement study, independent artifact audits and working
research report. It is for evaluation and learning, not deployment on
production workloads.

## Contents

- CPU/CUDA named workload contracts: vector addition, reduction and
  matrix multiplication, checked against deterministic CPU reference digests.
- Capability-aware dispatch, GPU memory admission, fixed and adaptive
  earliest-finish estimates, and a bounded candidate scan.
- Authenticated event-driven one-shot CPU/CUDA dispatch; separately tested
  persistent GPU service, bounded buffers and two-stream execution.
- A reproducible single-host 280-cell placement study and controlled
  native progress and regression audits.
- [Working research preprint](paper/IDR_Research_Preprint.pdf), [LaTeX
  source](paper/main.tex), [full evidence](results/phase5c/README.md),
  [audit gate ledger](paper/audit-gate-ledger.md) and
  [design sensitivity supplement](paper/phase5c-sensitivity.md).

## What the data establish

On one physical Tesla T4 in Colab (CUDA 13.0, driver 580.82.07), the
frozen Phase 5C study completed seven policies × two arrival regimes ×
20 trace seeds = 280/280 cells, with 16,800 verified jobs and 201,600
repeat checks. The independent artifact verifier replayed 1,681,469
candidate-ranking scans. The median scoped scan duration across cells
was 3.020–4.916 µs; this is not full scheduling or end-to-end latency.

The pre-specified static-EFT-minus-first-fit paired trace contrasts were
+149.2 ms (burst, nominal 95% interval −78.1 to +373.6 ms) and +156.0 ms
(paced, −111.3 to +437.5 ms). Both are inconclusive. Post-study
two-sided paired t-test sensitivity estimates at nominal alpha=.05 and
80% power are 351.0 and 427.5 ms for 20 pairs per regime. These are
planning estimates, not replacement inference. Forced-CUDA latency
includes substantial queue wait under the measured one-slot, one-shot
configuration, not isolated device performance.

Phase 6C separately retained 40/40 Colab and 20/20 local CPU gate
executions (a hosted EPERM sandbox skip was reported); 24/24 controlled
native automatic-placement cells passed. Two prior strict polling
replays missed one burst each. One fresh 12/12 replay per configuration
does not establish natural overlap repeatability; controlled lease
progress is not measured simultaneous kernel execution. The hardware
experiments tested the specific archived source trees, not the tagged
release tree; see the post-hardware change inventory below.

## Code map

| Topic | Source / evidence |
|---|---|
| Task state, durable acknowledgments and recovery | [coordinator handlers](../src/coordinator_handlers.c), [WAL](../src/wal.c), [recovery](../src/recovery.c) |
| Candidate placement and completion estimates | [scheduler](../src/scheduler.c), [device estimates](../src/device_cost.c), [feedback](../src/device_feedback.c) |
| Worker capability, lease and resource handling | [worker registry](../src/worker_registry.c), [worker resources](../src/worker_resources.c), [GPU memory](../src/gpu_memory.h) |
| Event-driven worker and persistent service | [runtime server](../src/runtime_server.c), [worker agent](../src/worker_agent.c), [persistent worker](../src/persistent_worker.c) |
| CUDA kernels and stream handling | [CUDA workload](workloads/workload_cuda.cu), [stream backend](workloads/workload_stream.cu), [CPU reference](workloads/workload_cpu.c) |
| Frozen paired study, replay, sensitivity | [runner](workloads/phase5b_experiment.py), [raw verifier](workloads/phase5b_verify.py), [paired analysis](workloads/phase5c_analysis.py), [sensitivity](paper/phase5c_sensitivity.py) |
| Controlled progress and audit | [Phase 6C control](workloads/phase6c_auto_control.py), [archive verifier](workloads/verify_phase6c_evidence.py), [gate ledger](paper/audit-gate-ledger.md) |

## Reproduce

Use a fresh Linux checkout of the research branch or, once published,
the annotated preview tag. Use GNU Make, GCC, Python 3.11+, a POSIX
shell, loopback access and sufficient temporary disk space. CUDA is
optional; the CPU path is the default. Do not reuse an active WAL or
run integration suites in parallel against shared ports.

```sh
make -j2 all workloads
./build/runtime_server --version
./build/worker_agent --version
./build/idrctl --version
./build/idr-devices
make test-phase5c test-phase6c-auto-cpu
bash scripts/verify_research.sh
```

This verifies the frozen checksums, compact paired results and both
Phase 6C archived summaries against fresh CPU reference digests.
It does not rerun a GPU workload. Full raw verification and analysis
require about 643 MiB extracted data plus scratch:

```sh
bash scripts/verify_research.sh --full
```

Full regression and the independent CPU integration targets in a fresh
build tree:

```sh
make test
python3 research/workloads/phase6c_extra_cpu.py --output "$(mktemp -d)/integrations"
bash scripts/run_sanitizers.sh asan
bash scripts/run_sanitizers.sh ubsan
```

For the optional design sensitivity reproduction, install SciPy 1.17.0
in a virtual environment and run
`python3 research/paper/phase5c_sensitivity.py`.

On a CUDA-compatible Linux host with the toolkit and a supported
device, fresh native tests are opt-in (the archived T4 environment is
specified above). Choose a toolkit-supported architecture flag for
the device; the defaults use nvcc's default target.

```sh
make all workloads workloads-cuda
make test-workloads-cuda test-gpu-memory-native test-phase6c-auto-native
```

Do not pool new native outcomes with the frozen study. Follow the
[native audit protocol](results/phase6c/README.md) for complete
regression and Compute Sanitizer evidence.

## Compatibility and limitations

| Surface | Preview qualification |
|---|---|
| CPU-only operation | Default build; verified local CPU regression/audit history |
| CUDA | Optional toolkit/device; native evidence specifically on Tesla T4 / CUDA 13.0 |
| Wire/configuration | New research capabilities are experimental; match coordinator and worker builds |
| WAL and existing deployments | No certified cross-version migration or rollback; use a separate fresh WAL, keep backups |
| Persistent CUDA/two-stream | Bounded functionality tested separately; no placement-quality or kernel-concurrency claim |
| HA | Inherited opt-in Raft-lite MVP; no production consensus or security certification |
| Performance scope | Single host, fixed workloads and one-shot policy comparison; no scalability, universal speedup or novelty claim |

## Source packaging and publication gates

This preview does not weaken the [release policy](../docs/RELEASES.md).
The underlying native evidence is preserved with source identities and
checksums. The Tesla T4 / CUDA 13.0 experiments used archived source
trees; native CUDA worker tests were not rerun on the tagged tree
`29d8285087a0e00121053b8371f4c4b07a1fede6`.

Relative to the Phase 6C archival commit `0a1e210`, the subsequent
changes through the tag were:

- Runtime source: `src/worker_agent.c` adds a conditional gcov macro and
  seven checkpoints at registration, task-result reporting/exit, service
  response, event one-shot completion and polling-parent boundaries. The
  persistent-result child stores the existing send result in a local
  variable before exiting with the same 0/1 mapping. The macro is a no-op
  unless `IDR_GCOV_CHECKPOINTS` is defined. In coverage builds, counter
  dumps/resets introduce I/O and can change timing; these effects are not
  covered by the CUDA/T4 evidence. No new message, retry, lease or placement
  logic is introduced by this diff.
- Build/validation/packaging: `Makefile` makes `VERSION` a normal binary
  dependency; `VERSION`, `.gitignore`, `.github/workflows/ci.yml`,
  `scripts/coverage.sh`, `scripts/package_research_release.sh`, and
  `scripts/verify_research.sh` update versioning, CI, instrumentation,
  CPU integration coverage, source packaging and evidence verification.
- Documentation and analysis: `CHANGELOG.md`, `README.md`,
  `docs/RELEASES.md`, `research/README.md`, `research/RELEASE_NOTES.md`,
  `research/results/phase6c/README.md`, and `research/paper/main.tex`,
  `research/paper/IDR_Research_Preprint.pdf`, `research/paper/SHA256SUMS`,
  `research/paper/audit-gate-ledger.md`, `research/paper/phase5c-sensitivity.md`,
  `research/paper/phase5c_sensitivity.py`, and
  `research/paper/review-phase6c-response.md` document the evidence,
  audit and post-study sensitivity.

In particular, `29d8285` changes only `src/worker_agent.c`,
`scripts/coverage.sh`, `CHANGELOG.md`, `README.md`, and
`research/RELEASE_NOTES.md`. The original tagged source, paper PDF and
release attachments remain frozen; this description clarifies their scope.

**AI assistance:** Git history records Codex as the author and pavankumargp6 as the committer of `29d8285` ("Retain worker coverage counters and exercise CPU integration paths"). This statement is limited to the assistance evidenced by that commit; it does not establish the scope of AI assistance elsewhere.

The existing compiler matrix, sanitizers, coverage,
report-only analyzers and research fuzz and evidence jobs run on the
research branch and on the published tag. Review results for the exact
candidate commit; passing archived gates are not substitute tag CI.
The first preview-candidate CI run passed 11 of 12 jobs but failed the
70% diff-coverage gate (753 of 1,293 changed executable lines covered,
reported as 58%). Coverage-only worker checkpoints and the additional
CPU research integrations address missing counters from signal-terminated
agents and `_exit` result children and the previously separate CPU checks.
The gate remains 70% against `origin/main`; CUDA kernel coverage is not
measured by this CPU-only job.
Local validation of the correction ran the full instrumented suite and
all six additional CPU integration targets: 1,096 of 1,301 changed
executable lines covered (84% reported; threshold 70%) and 6,240 of
9,542 total executable lines covered (65.4%). These are local GCC 14
results; the exact tagged commit subsequently passed [12/12 CI jobs](https://github.com/pavankumargp6/intelligent-distributed-runtime/actions/runs/52339863651).
Before a GitHub pre-release, record any static-analysis findings,
skipped cases, and compatibility restrictions. No stable-release or
migration promise is implied.

After the candidate is committed, from a clean checkout:

```sh
bash scripts/package_research_release.sh
cd dist/research-0.9.0-research.1
sha256sum -c SHA256SUMS
```

The bundle contains a Git source archive (including frozen evidence),
the preprint, these notes, provenance (commit and tree), and SHA-256
checksums. No prebuilt CUDA binaries or signing key are included.
Publish only as a **pre-release**, after reviewing branch CI, creating
the annotated tag with `make tag`, and verifying tag CI. Repackage from
the tag's exact tree; confirm a clean source checkout builds and passes
the regression suite. Do not merge research into `main` merely to
publish the preview.
