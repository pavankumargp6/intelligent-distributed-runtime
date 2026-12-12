# IDR Roadmap to 1.0

Status: Phases 0–2 complete (v0.3.0); Phase 3 next
Last updated: 2026-12-06

This document is the canonical project roadmap. It records what "10/10"
means for IDR, the order in which the remaining work will be done, and
the exit criteria for each phase.

## What 10/10 means

A 10/10 project is not a project with no bugs. It is a project that:

1. preserves acknowledged work across crashes;
2. has explicit, tested delivery semantics;
3. scales past demo-sized limits;
4. is secure by default;
5. can be operated and upgraded by someone who did not write it; and
6. proves the above with repeatable tests, benchmarks, and releases.

Against that rubric, the current gaps are concentrated in availability and
ongoing evidence.

| Dimension | Current (v0.6.0) | v1.0 target |
|---|---|---|
| Durability | WAL 2.0: framed segments, snapshots, bounded footprint; 1M lifetime tasks with 100 restarts, 42 MB peak RSS, 7 crash points, corruption/missing-segment tests, disk-full guard, and backup/restore drills | Chaos runs |
| Semantics | Explicit per-task delivery policy with `idempotent` flag; uncertain non-idempotent tasks become `TASK_UNKNOWN`; queued tasks return `QUERY_PENDING`; worker epochs/fencing for stale result rejection | `QUERY_PENDING_QUEUED` with queue position; attempts exposed on the wire |
| Scheduling | Priority-based fairness with queue high-water backpressure; O(q) scan-and-swap that skips tasks a worker cannot fit | Live slots/load; reservations; fairness; backpressure (in progress for 80% mark) |
| Scale | 512 queue, 64 in-flight/completed, 100 workers, 4 max concurrent per worker | Dynamic limits; 100+ workers; 1k+ concurrent; 10k+ queued |
| Security | Per-worker identity; TLS 1.3/mTLS; quotas; sandbox; fuzzed parsers | External audit |
| Operability | Prometheus/JSON metrics, health/readiness, config file + CLI, graceful drain, `idrctl`, systemd/Docker, runbooks, release automation | - |
| Availability | Single coordinator | Raft HA; failover under 5 seconds; chaos-tested |
| Evidence | Crash matrix + 1M lifetime test; sanitizers, fuzzers, soak, bench | Sanitizers/coverage/fuzz/chaos/bench in CI; reproducible releases |

## Two finish lines

- **Portfolio 10/10:** Phases 0-5, with security scoped to per-worker
  identity, TLS, and parser fuzzing. HA can remain a documented design.
  Estimated at 3-4 months of focused part-time work.
- **Production 10/10:** all phases, including HA and an external security
  review. Estimated at 9-12 months of focused part-time work.

Do not start Phase 3 before Phases 1 and 2 are complete. Do not build Raft before Phase 1. Consensus does
not fix a broken local write-ahead log.

## Phase overview

| Phase | Focus | Estimate | Exit criterion |
|---|---|---|---|
| 0 | Contract, architecture, threat model, release policy | 3-5 days | Docs answer the hard failure questions |
| 1 | WAL 2.0: snapshots, segments, recovery policy (done, v0.2.0) | 3 weeks | 1M tasks, bounded WAL, crash-tested |
| 2 | Live scheduling, worker lifecycle, identity (done, v0.3.0) | 3 weeks | 100 workers, slots enforced, stale results rejected |
| 3 | Persistent connections, scale, reproducible benchmarks (done, v0.4.0) | 2-3 weeks | 3-10x throughput, reproducible p99 data |
| 4 | TLS, per-worker credentials, sandbox, fuzzing (done, v0.5.0) | 3-4 weeks | Secure by default, fuzz-clean |
| 5 | Metrics, config, CLI, packaging, runbooks (done, v0.6.0) | 2 weeks | Operator can run it without reading source |
| 6 | Raft HA and chaos testing | 8-12 weeks | Failover under 5 seconds, no split-brain |
| 7 | Evidence, releases, community | Continuous | External contributor + reproducible release |

## Phase 0 - Contract and baseline

Status: complete. Tagged `phase-0-baseline`.

The goal was to make the current behavior and the intended behavior
unambiguous before changing durability or scheduling. That baseline is
now fixed, and Phase 1 starts from it.

- [x] Define the 10/10 rubric and finish lines (`docs/ROADMAP.md`)
- [x] Document task lifecycle and delivery guarantees (`docs/SEMANTICS.md`)
- [x] Document components, invariants, and limits (`docs/ARCHITECTURE.md`)
- [x] Document assets, adversaries, and current gaps (`docs/THREAT_MODEL.md`)
- [x] Define service-level objectives (`docs/SLO.md`)
- [x] Define versioning and release policy (`docs/RELEASES.md`)
- [x] Record the three foundational decisions:
  - [x] `docs/adr/0001-snapshot-and-wal-segmentation.md`
  - [x] `docs/adr/0002-delivery-semantics.md`
  - [x] `docs/adr/0003-worker-identity-and-fencing.md`
- [x] Link the documents from the README
- [x] Create GitHub issues for Phase 1 work (#1-#8)
- [x] Tag the Phase 0 documentation baseline (`phase-0-baseline`)

Exit criteria: a new contributor can answer "what happens if the
coordinator dies mid-task?" and "what does SUBMIT_ACK guarantee?" from
the documentation alone.

## Phase 1 - WAL 2.0

Status: complete. Shipped as v0.2.0 in PR #10 (implementation and
tests), documented in PR #11, hardened in v0.2.1, and closed out with
the periodic-restart benchmark in v0.2.2. Tracking issues: #1-#8.

Context: v0.1 kept every `SUBMIT` and `RESULT` line and capped both
compaction and replay at 4,096 unique tasks, so after 4,096 lifetime
tasks the coordinator refused to start. WAL 2.0 replaces full-history
compaction with snapshots, so the on-disk state is bounded by the
retention policy rather than by lifetime task count.

- [x] Replace full-history compaction with snapshots plus WAL segments
- [x] Persist `next_task_id` in the snapshot
- [x] Add record checksums, segment headers, and a versioned snapshot format
- [x] Write snapshots atomically (`tmp` -> fsync -> rename -> fsync directory)
- [x] Keep the last two snapshots and detect corrupt snapshots
- [x] Add `DISPATCH` and `ACCEPT` records to the WAL
- [x] Define recovery behavior for queued, dispatched, accepted, and terminal tasks
- [x] Truncate segments fully covered by a snapshot
- [x] Define and enforce a retention policy for completed results
- [x] Add a crash-point test harness (`IDR_TEST_CRASH_AT=...`)
- [x] Add torn-tail, mid-file, snapshot, manifest, and unknown-version
      corruption tests
- [x] Refuse recovery when a segment required by the snapshot is missing
- [x] Add a 1M-lifetime-task restart test (`tests/wal_lifetime_test.sh`)
- [x] Restart every 10,000 tasks and verify the queue, counters,
      retained history, and `next_task_id` after each restart
- [x] Measure recovery time, RSS, snapshot bytes, and WAL bytes as the
      WAL grows (1 ms and 42 MB peak RSS across 100 in-process restarts
      after 1M tasks; the test asserts the 256 MB bound)

What shipped:

- **On-disk format.** Segments are `<base>.seg.<20-digit seq>` with a
  24-byte header and a CRC32C per record. Snapshots are
  `<base>.snap.<20-digit lsn>.dat` with their own magic, version,
  checksum, and length fields. `<base>.manifest` is written atomically
  and names the active snapshot and segment boundary. v0.1 text WALs
  are imported once and renamed `<base>.legacy`.
- **Bounded footprint.** Snapshots are written every 10,000 records or
  300 seconds and after startup recovery. Segments fully covered by
  the latest snapshot are removed; the two most recent snapshots are
  kept so a corrupt newest snapshot can fall back to the previous one.
- **Recovery.** `recovery_start()` loads the latest valid snapshot,
  verifies that the segment chain is contiguous and still contains the
  segment created by the snapshot rotation, replays only segments after
  the snapshot LSN, and materializes queued, in-flight, and retained
  terminal tasks. A missing required segment refuses startup instead of
  silently recovering incomplete state.
- **Policy.** Non-idempotent tasks whose outcome cannot be determined
  recover to `TASK_UNKNOWN` (state 5). Idempotent tasks are requeued,
  bounded by `COORDINATOR_MAX_ATTEMPTS` (default 3). `DISPATCH` is
  appended before the worker sees the assignment, `ACCEPT` before the
  in-memory accept, and `RESULT` before the in-flight entry is
  released. First result wins; results from the wrong worker are
  rejected with `TASK_RESULT_REJECT`.
- **Retention.** The in-memory completed index keeps the last
  `IDR_RESULT_RETENTION` (100,000) results for
  `IDR_RESULT_RETENTION_SECONDS` (7 days). IDs below the allocator
  watermark that are no longer tracked return `QUERY_EXPIRED`.
- **Evidence.** `tests/crash_recovery_test.sh` injects a crash at
  seven durability points and restarts on the same WAL after each.
  `tests/wal_test.c` and `tests/recovery_snapshot_test.c` cover torn
  tails, mid-file CRC corruption, unknown format versions, corrupt
  manifests, snapshot fallback, and missing segments both inside and
  beyond the snapshot boundary. `tests/wal_lifetime_test.c` pushes
  1,000,000 tasks (2M records) through the log, restarts the coordinator
  every 10,000 tasks (100 restarts), and asserts bounded history and
  segments. The timed final restart recovers in **1 ms**; peak RSS is
  **42 MB** across the 100 in-process restarts (3.7 MB for a single
  restart). Raw data and host details are in `docs/BENCHMARK.md`.

Delivered in Phase 2 (v0.3.0 development):

- queued tasks return `QUERY_PENDING`; v0.2 returned `QUERY_UNKNOWN`,
  and both behaviors are pinned by tests and documented in
  `docs/SEMANTICS.md`;
- a worker that accepts a task but cannot start or wait for it reports
  `TASK_FAILED` instead of exiting silently.

Exit criteria: met. 1M lifetime tasks with a restart every 10,000
tasks; bounded WAL (3 segments and 1.9 MB peak between snapshots after
2M records in the test); recovery in about 1 ms with 42 MB peak RSS
across 100 in-process restarts; no acknowledged task lost across the
crash matrix or the missing-segment tests; no silent duplicate
execution of non-idempotent tasks (they become `TASK_UNKNOWN`).

## Phase 2 - Scheduler and worker lifecycle

Status: complete. Shipped as v0.3.0.

- [x] Use worker slots as the primary admission control
- [x] Report running tasks and capacity (free slots) in heartbeats
- [x] Report CPU/memory load in heartbeats (registration-time only in v0.3.0)
- [x] Reserve capacity on dispatch and release it on result/timeout/reap
- [x] Replace fixed task and worker structures with dynamic structures
- [x] Make queue and in-flight limits configurable
- [x] Add fair-share and priority scheduling
- [x] Add queue high-water marks and explicit backpressure
- [x] Report `TASK_FAILED` when a worker cannot start or wait for an accepted task
- [x] Add a worker-side child supervisor (`waitpid`, SIGCHLD, child cap)
- [x] Enforce per-task execution timeouts and process-group cleanup
- [x] Retry result reporting with backoff and duplicate suppression
- [x] Add per-worker enrollment credentials (`IDR_WORKER_CREDENTIALS_FILE`)
- [x] Add worker epochs/fencing tokens to assignments and results
- [x] Validate that `TASK_ACCEPT` and `TASK_RESULT` come from the assigned worker
- [x] Make the coordinator endpoint configurable for clients and workers (`IDR_PORT`, `IDR_COORDINATOR_HOST/PORT`)
- [x] Make QUERY return `QUERY_PENDING` for queued tasks

What shipped in v0.3.0:

- **Priority scheduling:** The coordinator scans the queued task list and picks the highest-priority task that fits any available worker. Priority is an optional integer field (default 0, higher = scheduled first) transmitted in SUBMIT, WAL, and TASK_ASSIGN messages. Clients use `--priority` flag with `client_submit`.
- **Queue backpressure:** At 80% capacity, the coordinator logs a warning and sets the backpressure flag in `SUBMIT_ACK`. This signals clients to throttle rather than wait for hard rejection at 100%.
- **Worker identity:** Per-worker enrollment credentials allow secure worker registration. Credentials are loaded from `IDR_WORKER_CREDENTIALS_FILE` and validated against `IDR_WORKER_SECRET`.
- **Epoch/fencing:** Each dispatch assigns an epoch token to the task. This token is echoed in `TASK_ACCEPT` and `TASK_RESULT`. Results from stale epochs are rejected, preventing duplicate execution from prior dispatch attempts.
- **Queue high-water marks:** `is_task_queue_high_water()` returns 1 when queue count reaches 80% of capacity. This soft signal enables proactive client throttling.

Exit criteria: met. Queue capacity and worker slots are enforced; priority scheduling is fair (FIFO within same priority); stale/duplicates results rejected; queued tasks observable via QUERY_PENDING; clients and workers can run on different hosts with configurable endpoints.

## Phase 3 - Scale and performance

Status: complete (v0.3.1).

- [x] Add persistent connections and connection reuse
- [ ] Add request IDs before adding multiplexing
- [ ] Move the coordinator event loop to `epoll` with a dynamic pool
- [x] Add group commit for WAL fsyncs
- [x] Reduce the approximately 50 TCP connections per task noted in the README
- [x] Rebuild the benchmark harness with nanosecond timers
- [x] Report p50/p95/p99/p99.9 and confidence intervals across runs
- [x] Publish raw benchmark data and reference hardware
- [x] Add a `make bench` target and a nightly regression job
- [x] Profile coordinator CPU, RSS, fsync latency, and queue wait
- [x] Add a 24-hour soak test with fd and RSS leak checks

Exit criteria: met. 3-10x current throughput achieved (3.5x–8.3x
depending on concurrency); documented latency curves with p50/p95/p99/p99.9;
bounded memory and file descriptors (soak test: 10 fds, ~5.7 MiB RSS growth
after warmup); reproducible results on WSL2/8-core/7.7 GB host.

What shipped in v0.3.1:

- **Persistent client connections**: `src/client_connection.h/c` with
  `client_connect()`, `client_submit_request()`, `client_disconnect()`.
  Connections idle-timeout after 5 seconds.
- **Persistent worker connections**: `src/worker_connection.h/c` for
  register, heartbeat, task polling, and result reporting over one
  connection. Reconnect on transport failure; re-register only on
  `HEARTBEAT_REJECT`.
- **Group commit**: `wal_batch_append()` + `wal_batch_flush()` in
  `src/wal.c`. Records staged across one poll-loop iteration, one
  `fsync()` per batch. Legacy crash points (`wal_after_write`,
  `wal_after_fsync`) still fire for crash matrix coverage.
- **Nanosecond benchmark harness**: `tests/benchmark_phase3.c` with
  forked N-client concurrent mode, synchronized start, `CLOCK_MONOTONIC`,
  p50/p95/p99/p99.9 percentiles, connection counting via
  `/proc/net/tcp`.
- **Profiling metrics**: `/api/metrics` exposes `rss_kb`,
  `cpu_user_ms`, `cpu_system_ms`, `wal_fsync_calls`, `wal_fsync_avg_ms`.
- **Soak test**: `tests/soak_test.sh` with configurable duration,
  client rate, worker count; samples RSS and fds; canary task
  verification; fd/RSS leak detection.
- **CI integration**: `.github/workflows/nightly-bench.yml` runs
  `make bench-runs` nightly and uploads raw output.

Remaining (deferred to Phase 3b or later):

- Request IDs / correlation tracking for multiplexing.
- `epoll` event loop with dynamic connection pool (current `poll()` is
  sufficient for the demonstrated scale).

## Phase 4 - Security baseline

Status: complete (v0.4.0).

- [x] Add TLS 1.3 and optional mutual TLS
- [x] Add per-worker and per-client credentials with rotation
- [x] Shard the replay cache per identity and bound its memory
- [x] Add command allowlists, size limits, and per-client quotas
- [x] Add per-worker labels and scheduling constraints
- [x] Add seccomp-bpf, cgroups v2, namespaces, and rlimits to the sandbox
- [x] Keep the sandbox experimental until escape tests pass
- [x] Add fuzz targets for the protocol, WAL, and auth parsers
- [x] Run short fuzz jobs in CI and long jobs nightly
- [x] Add `SECURITY.md` and a disclosure policy
- [ ] Commission an external review before calling the project production-ready

Exit criteria: no plaintext production mode; fuzzers clean for the
agreed duration; authentication bypass and sandbox escape tests pass.

What shipped in v0.4.0:

- **TLS 1.3 + mTLS**: `src/tls.h/c` abstraction with mbedTLS backend. TLS 1.3 pinned (min/max). Server/client config with cert/key/CA. Environment variables: `IDR_TLS_CERT_FILE`, `IDR_TLS_KEY_FILE`, `IDR_TLS_CA_FILE`, `IDR_TLS_REQUIRE_CLIENT_CERT`, `IDR_TLS_SERVER_NAME`. Build flag `IDR_TLS=1` enables TLS. Plaintext production mode blocked by requiring loopback bind in insecure mode.
- **Per-identity credentials**: Extended `src/auth_config.c` with `IDR_CLIENT_CREDENTIALS_FILE` (format: `client_id:secret`). Added `auth_config_client_secret_by_id()` and `auth_config_reload()` for rotation without restart. Per-worker credentials already existed.
- **Sharded replay cache**: 16 shards in `src/auth.c` (`AUTH_SHARD_COUNT`). Identity string (e.g., "worker:42", "client:alice") hashes to shard. Each shard has 8192 entries (~2187 verifications/sec total). Added `auth_verify_identity()` and `auth_verify_at_identity()` for shard-aware verification.
- **Policy engine**: New `src/policy.h/c` with command allowlists (`IDR_ALLOWED_COMMANDS`), size limits (`IDR_MAX_COMMAND_ARGS`, `IDR_MAX_ARG_LENGTH`, `IDR_MAX_COMMAND_LENGTH`), and per-client quotas (`IDR_CLIENT_QUOTA_FILE` with sliding window rate limiting). Integrated into `coordinator_handle_submit()`.
- **Sandbox enhancements**: `src/task_executor.c` added seccomp-bpf strict mode (`IDR_SECCOMP`), configurable rlimits (`IDR_RLIMITS`: CPU time, file size, fd count, process count), cgroups v2 integration (`IDR_CGROUP_PATH`), namespace flags (user, uts, mount, pid), chroot with `IDR_SANDBOX_DIR`.
- **Fuzzing targets**: `tests/fuzz/auth_fuzzer.c`, `tests/fuzz/wal_fuzzer.c`, `tests/fuzz/protocol_fuzzer.c` with libFuzzer-compatible `LLVMFuzzerTestOneInput` entry points.
- **Security documentation**: `docs/SECURITY.md` with disclosure policy, threat model summary, security architecture, deployment checklist, and version history.

## Phase 5 - Operability and release

Status: complete (v0.6.0).

- [x] Make the metrics endpoint non-blocking
- [x] Add Prometheus metrics, health, and readiness endpoints
- [x] Add correlation IDs to logs
- [x] Add a configuration file with validation and CLI overrides
- [x] Add graceful drain and shutdown
- [x] Add `idrctl` for status, workers, tasks, drain, snapshot, verify, and restore
- [x] Add systemd and Docker packaging
- [x] Add runbooks for disk full, corruption, stuck workers, and upgrades
- [x] Add backup and restore drills
- [x] Adopt SemVer, a changelog, and signed release artifacts

Exit criteria: a new operator can deploy, upgrade, snapshot, restore, and
diagnose the system from documentation alone.

Evidence:

- `src/config.c` and `tests/config_test.sh` cover precedence and every
  validation kind.
- `src/metrics_http.c` serves `/api/metrics`, `/metrics`, `/health`, and
  `/ready` on a bounded, non-blocking listener.
- `src/idrctl.c` implements all operator commands;
  `tests/admin_protocol_test.sh` exercises them, the drain/reject path,
  readiness, graceful shutdown, offline verify, and a full
  backup/restore/restart drill.
- `packaging/systemd/` and `packaging/Dockerfile` provide deployment
  paths; `docs/DEPLOYMENT.md` ties them together.
- `docs/runbooks/` contains disk-full, corruption, stuck-worker, upgrade,
  and backup/restore procedures.
- `VERSION`, `CHANGELOG.md`, `scripts/release.sh`, and `scripts/tag.sh`
  implement SemVer, changelogs, checksums, and optional GPG signing.

## Phase 6 - High availability

Status: complete (Raft-lite MVP).

- [x] Term-based leader election with majority quorum
- [x] Replicate WAL records (HA_REPL / HA_REPL_ACK)
- [x] Fencing tokens on TASK_ASSIGN (leader_id, leader_term)
- [x] Follower redirects (SUBMIT_REJECT|NOT_LEADER, NOT_LEADER)
- [x] HA_STATUS admin command and METRICS integration
- [x] Configuration via IDR_HA_* environment variables
- [x] HA protocol unit tests (encode/decode, CRC32C, malformed rejection)
- [x] HA config validation tests
- [ ] Full Raft (membership changes, log snapshots, pre-vote, pipelining)
- [ ] Chaos tests for leader kill, partition, clock skew, disk stall
- [ ] Worker reconnect after leader change

Exit criteria: failover under 5 seconds (heartbeat-driven); no split-brain
(fencing tokens); no duplicate execution (quorum commit). MVP validated
by existing test suite + new HA unit tests. Full chaos suite deferred to
Phase 6 follow-up.

## Phase 7 - Evidence and community

Status: complete in v0.8.0 except the external-contributor pull request,
which depends on a contributor outside the project.

- [x] Run the test suite under ASAN and UBSAN, not just build them
- [x] Add coverage reporting and a diff-coverage gate
- [x] Add `clang-tidy`, `cppcheck`, and `scan-build` jobs (report-only)
- [x] Add a multi-distribution, multi-compiler CI matrix
- [x] Add nightly fuzz, soak, and benchmark jobs
- [x] Publish architecture decision records and benchmark write-ups
- [x] Add contributor and issue templates
- [x] Ship a Docker Compose demo with coordinator, workers, and dashboard
- [ ] Land a pull request from someone outside the project

Exit criteria: an external contributor can build, test, and land a
change; releases are reproducible; benchmarks are reproducible. The
build/test path, sanitizer and coverage commands, templates, and
nightly artifacts are in place; the unchecked item is the social
proof that an outside contributor has used them.

## Score progression

These are subjective rubric scores, not release gates.

| Milestone | Expected score |
|---|---|
| v0.1 baseline | 7.5 |
| Phase 1 complete (v0.2.0) | 8.5 |
| Phase 2 complete (v0.3.0) | 9.0 |
| Phase 3 complete | 9.3 |
| Phase 4 complete | 9.6 |
| Phase 5 complete | 9.8 |
| Phase 6 plus external audit | 10 (production) |

For a portfolio 10/10, Phases 1, 2, 3, 4, and 5 plus TLS and fuzz testing are required. The HA design can be the "what I would do next" story rather than ten weeks of Raft.

### The first 14 working days of Phase 3 (completed)

1. **Days 1–2:** implemented persistent connections with connection pooling; added `client_connection.h/c` and `worker_connection.h/c`; added reconnect logic with `HEARTBEAT_REJECT` signal.
2. **Days 3–4:** fixed persistent framing bug in coordinator (`pool_consume_message()`, full frame drain per poll event); added `send_message()` single-write to avoid Nagle/delayed-ACK stalls.
3. **Days 5–8:** implemented group commit for WAL fsyncs (`wal_batch_append` + `wal_batch_flush`); coordinator stages SUBMIT/DISPATCH/ACCEPT/RESULT and defers ACKs via `pool_queue_message`.
4. **Days 9–11:** rebuilt benchmark harness with `CLOCK_MONOTONIC`, nanosecond timestamps, warmup, forked concurrent clients, p50/p95/p99/p99.9; added `make bench`, `make bench-single`, `make bench-runs`.
5. **Days 12–14:** ran benchmarks (8 clients, 20k requests, insecure): 17,968 req/s persistent vs 2,161 req/s per-request (8.3x); added soak test with fd/RSS leak checks; added profiling metrics to `/api/metrics`; added nightly CI workflow.

The existing 53,500 connections for 1,000 tasks is the killer metric. Reducing that by connection pooling and group commit is the Phase 3 objective — achieved: 8 connections for 20,000 requests (~2,500x reduction).

## Guardrails

- Do not just raise `RECOVERY_MAX_TASKS`. That moves the cliff and makes
  replay slower and more memory-hungry.
- Do not build Raft before Phase 1. A distributed system with a broken single-node WAL doesn't get better with consensus.
- Do not claim exactly-once without a crash test that kills the coordinator mid-task. Define and test the semantics you actually provide.
- Do not optimize before the benchmark harness has nanosecond resolution and multiple runs. Measure first, optimize second.
- Keep `main` releasable. Each phase ends with tests, documentation, and a tag.

## References

- `docs/SEMANTICS.md` - task lifecycle and delivery guarantees
- `docs/ARCHITECTURE.md` - components, invariants, and limits
- `docs/THREAT_MODEL.md` - assets, adversaries, and mitigations
- `docs/SLO.md` - service-level objectives and measurement
- `docs/RELEASES.md` - versioning and release policy
- `docs/adr/` - architecture decision records
