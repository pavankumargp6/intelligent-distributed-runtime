# Changelog

All notable changes to IDR are documented here.

The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/)
and the project uses [Semantic Versioning](https://semver.org/spec/v2.0.0.html).
See `docs/RELEASES.md` for the compatibility policy.

## [Unreleased]

## [0.9.0-research.1] - Research preview candidate

This is a source-first, experimental research pre-release on
`research/heterogeneous-runtime-v0.9`, not a production release or a
change to the stable `main` line. See [research release notes](research/RELEASE_NOTES.md)
for the evidence, compatibility caveats, and publication gates.

### Added

- Optional native CPU/CUDA workload implementations, CPU inventory and
  mock devices, dedicated CUDA worker capability probing and routing; CPU-only builds remain supported.
- Cost/profile-based placement, static and completion-driven estimates,
  feasibility-aware baselines, event-driven CPU/CUDA dispatch, GPU memory
  admission, persistent CUDA worker service and bounded two-stream paths.
- Frozen synthetic studies and a physical Tesla T4 study: 280 cells,
  16,800 verified tasks, 201,600 repeat checks and 240 paired contrasts.
- Independent archive replay, audit gate ledger, working preprint PDF,
  sensitivity calculation, CPU research CI and source packaging.
- Controlled progress fixtures, isolated metrics regressions and explicit
  HA status-message test invocation.

### Changed

- Versioned core executables rebuild when VERSION changes.
- Research CI runs on the research branch and research tags; existing
  core matrix, coverage and analyzer gates are retained.
- Coverage builds retain counters from long-running workers and forked
  result children at execution boundaries, and include the standalone CPU
  research integrations. The 70% diff-coverage threshold and comparison
  against `main` remain unchanged. No production profiling hooks are enabled.

### Limitations

- The primary held-out static-EFT versus first-fit latency contrast is
  inconclusive in both arrival regimes. No novelty, speedup, repeatable
  natural concurrency, cluster scalability or production-readiness claim.
- The Phase 6C native audit retains a hosted EPERM sandbox skip, and
  earlier strict overlap failures remain in the archive.
- No mixed-version interoperability or in-place migration is certified
  for this experimental branch. Use matching builds and a fresh
  scratch WAL; retain any previous data and configuration separately.
- Publication requires validation on the candidate commit and documented
  review of remaining gates; archived native audits are not fresh tag CI.

## [0.8.0] - 2026-12-12

Phase 7: Evidence and community.

### Added

- **Sanitizer execution**: `scripts/run_sanitizers.sh` builds the unit
  tests and the coordinator/worker binaries under ASAN+UBSan or UBSan,
  then runs a submit/execute/query smoke test and fails on any report.
  `make sanitizers` wraps the ASAN run.
- **Coverage**: `scripts/coverage.sh` instruments the suite through a
  `gcc` wrapper, writes `build/coverage/coverage.xml`, and supports a
  `diff-cover` changed-line gate (`--diff`, default 70%). `make
  coverage` wraps the report.
- **Static analysis jobs**: CI now runs `cppcheck`, `clang-tidy`, and
  `scan-build` as report-only jobs with uploaded logs.
- **CI matrix**: the suite runs on Ubuntu 22.04 and 24.04 with both gcc
  and clang. A `gcc -> clang` shim covers test scripts that invoke gcc
  directly.
- **Nightly workflow**: scheduled libFuzzer, 30-minute soak, and
  repeated benchmark jobs with uploaded artifacts. Replaces the
  benchmark-only nightly workflow.
- **Fuzz harnesses**: the WAL and network-framing harnesses were
  rewritten against the current APIs and now have standalone drivers;
  `auth_fuzzer` is build-verified. `IDR_LOG_LEVEL=none` suppresses
  expected parser rejections during fuzzing.
- **Community templates**: `CONTRIBUTING.md`, `CODE_OF_CONDUCT.md`, a
  pull request template, issue forms, and an ADR index/template.
- **Compose demo**: adds an nginx-served dashboard service that proxies
  `/api/metrics` to the coordinator, and the dashboard now uses a
  relative API URL when served over HTTP.

### Fixed

- **UBSan finding**: `buffer_put` in `src/recovery.c` no longer calls
  `memcpy` with a NULL source for zero-length snapshot bodies.
- **Nightly benchmark link failure**: `src/log.c` was missing from
  `BENCH_SRCS` and `SOAK_SRCS`, leaving `log_warn` undefined in the
  benchmark and soak binaries.

### Changed

- `make test` remains the canonical suite; sanitizer, coverage, and
  fuzz commands are documented in `CONTRIBUTING.md` and
  `docs/BENCHMARK_AUTOMATION.md`.
- The docker-compose demo now publishes the dashboard on port 8081 in
  addition to the coordinator on 5001 and metrics on 8080.

## [0.7.0] - 2026-12-10

Phase 6: High Availability (Raft-lite MVP).

### Added

- **Leader election**: term-based election with majority quorum
  (`HA_VOTE_REQ`/`HA_VOTE_RESP`). Quorum defaults to 2 of 3 nodes.
- **WAL replication**: leader replicates new records to followers
  (`HA_REPL`/`HA_REPL_ACK`). Commit LSN advances when majority ACKs.
- **Fencing tokens**: every `TASK_ASSIGN` carries optional trailing
  `leader_id|leader_term`. Workers and clients reject assignments from
  stale terms. Follower coordinators reply `SUBMIT_REJECT|NOT_LEADER`
  and `NOT_LEADER` with current leader coordinates.
- **HA peer protocol**: dedicated TCP port (`IDR_HA_PEER_PORT`, default
  5002) with messages `HA_PING`, `HA_PONG`, `HA_VOTE_REQ`,
  `HA_VOTE_RESP`, `HA_REPL`, `HA_REPL_ACK`, `HA_STEPDOWN`, `HA_STATUS`.
  All messages carry CRC32C for corruption detection.
- **Configuration**: `IDR_HA_ENABLED` (default 0), `IDR_HA_NODE_ID`,
  `IDR_HA_PEERS`, `IDR_HA_PEER_PORT`, `IDR_HA_ELECTION_TIMEOUT_MS`,
  `IDR_HA_HEARTBEAT_INTERVAL_MS`, `IDR_HA_REPLICATION_TIMEOUT_MS`,
  `IDR_HA_MAX_LOG_ENTRIES_PER_MSG`, `IDR_HA_QUORUM`, `IDR_HA_BIND_ADDR`.
  All validated at startup.
- **Admin visibility**: new `HA_STATUS` command returns cluster state,
  leader, term, commit LSN. `METRICS` reply includes HA fields when
  enabled.
- **Tests**: `ha_protocol_test.sh` (encode/decode, CRC32C, malformed
  rejection) and `ha_config_test.sh` (all env vars, bounds, boolean
  parsing, IPv4 validation). Full existing test suite passes.

### Changed

- Single-node behavior unchanged: HA is opt-in via `IDR_HA_ENABLED=1`.
- `TASK_ASSIGN` wire format gains optional fencing fields for backward
  compatibility.

### Documentation

- ADR-004: High Availability — Leader Election and WAL Replication
  (`docs/adr/0004-ha-leader-election-and-replication.md`)
- Updated `docs/ROADMAP.md`, `docs/PROTOCOL.md`, `docs/CONFIGURATION.md`

## [0.6.0] - 2026-12-08

Phase 5: Operability and release.

### Added

- Operator CLI `idrctl` with `status`, `workers`, `tasks`, `metrics`,
  `drain`, `resume`, `snapshot`, `verify`, and `restore` commands
  (`src/idrctl.c`). Online commands use the authenticated client
  protocol; `verify` and `restore` run offline.
- `TASKS`, `WORKERS`, `DRAIN`, `RESUME`, and `SNAPSHOT` protocol
  messages. `SUBMIT` returns `SUBMIT_REJECT` while draining.
- Non-blocking HTTP listener (`src/metrics_http.c`) with bounded
  connections and idle expiry. Endpoints: `/api/metrics` (JSON),
  `/metrics` (Prometheus text format), `/health` (liveness), `/ready`
  (readiness; 503 while draining or before recovery completes).
- `src/config.c`: configuration file (`KEY=VALUE`, `#` comments),
  validation of every `IDR_*` setting, `--help`, `--version`, and
  command-line overrides. Precedence is
  `command line > environment > config file > default`.
- Correlation IDs in JSON logs (`"corr"`), derived from the connection
  identity; disable with `IDR_LOG_CORRELATION=0`.
- Graceful drain and shutdown on `SIGTERM`/`SIGINT`: stop accepting
  connections, reject new submissions, wait up to
  `IDR_DRAIN_TIMEOUT_SECONDS` for queued and in-flight work, flush the
  WAL, take a final snapshot, and exit 0.
- `VERSION`, this changelog, `make release` (source archive, binaries,
  `SHA256SUMS`), `make release-sign` (detached GPG signature), and
  `make tag`.
- systemd unit and environment file, Dockerfile and Compose demo.
- Operator documentation: deployment guide, configuration reference,
  `idrctl` reference, and runbooks for disk full, corruption, stuck
  workers, and upgrades. A backup/restore drill is exercised by
  `tests/admin_protocol_test.sh`.

### Changed

- The metrics listener defaults to `127.0.0.1:8080` and can be
  disabled with `IDR_METRICS_PORT=0` or moved with `IDR_METRICS_BIND`.
- The coordinator performs WAL snapshotting during graceful shutdown.
- `connection_pool` poll-array builder now writes from index 0, so the
  task listener, pooled connections, and metrics listener can share one
  `poll()` call.

### Fixed

- TLS handshake polling no longer reads an uninitialized `revents`
  variable or returns from the event loop on a handshake failure.
- `NETWORK` failure responses no longer fall through to an undefined
  message.

## [0.5.0] - 2026-11-30

Phase 4: Transport security, identity, and fuzzing.

### Added

- TLS 1.3 abstraction (`src/tls.c`, `src/tls.h`) backed by mbedTLS,
  enabled with `make IDR_TLS=1`.
- Per-worker and per-client credentials
  (`IDR_WORKER_CREDENTIALS_FILE`, `IDR_CLIENT_CREDENTIALS_FILE`) and
  sharded replay protection in `src/auth.c`.
- Policy engine (`src/policy.c`) for command allowlists, argument
  limits, per-client quotas, and concurrent-task caps.
- Sandbox hardening in `src/task_executor.c` (seccomp, rlimits,
  cgroups) controlled by `IDR_SECCOMP`, `IDR_RLIMITS`, and
  `IDR_CGROUP_PATH`.
- Fuzz targets under `tests/fuzz/` and `docs/SECURITY.md`.

## [0.4.0] - 2026-11-22

Phase 3: Connections and scale.

### Added

- Persistent client and worker connections with pooling and reconnect.
- Group commit for WAL fsyncs; durable ACKs are deferred until the
  batch is fsynced.
- Benchmark harness (`make bench`, `make bench-single`,
  `make bench-runs`) and a 24-hour soak test (`make soak`).
- Profiling metrics in `/api/metrics`.

## [0.3.0] - 2026-11-15

Phase 2: Scheduling and worker identity.

### Added

- Fair-share scheduler with CPU and memory fit checks.
- Worker registry with heartbeat liveness, capacity admission control,
  and epochs/fencing tokens.
- Bounded in-flight table, completion ring, and retained task history
  with a configurable retention window.
- `QUERY_PENDING` for queued tasks and `QUERY_EXPIRED` for IDs whose
  results have aged out.

## [0.2.2] - 2026-11-08

Phase 1 scale evidence.

### Added

- Periodic restart and snapshot/WAL byte-bound tests.
- `docs/BENCHMARK.md`.

## [0.2.1] - 2026-11-01

Recovery hardening.

### Added

- Segment-chain validation and corruption recovery tests.
- Bounded RSS during recovery.

## [0.2.0] - 2026-10-25

Phase 1: WAL 2.0 and delivery semantics.

### Added

- Framed CRC32C-protected WAL segments, snapshots, and a crash-safe
  manifest. Legacy single-file WAL import.
- `TASK_UNKNOWN` for uncertain non-idempotent outcomes, with bounded
  requeue for idempotent tasks.
- Durable `DISPATCH`/`ACCEPT` ordering and first-result-wins.

[Unreleased]: https://example.invalid/idr/compare/v0.6.0...HEAD
[0.6.0]: https://example.invalid/idr/releases/tag/v0.6.0
[0.5.0]: https://example.invalid/idr/releases/tag/v0.5.0
[0.4.0]: https://example.invalid/idr/releases/tag/v0.4.0
[0.3.0]: https://example.invalid/idr/releases/tag/v0.3.0
[0.2.2]: https://example.invalid/idr/releases/tag/v0.2.2
[0.2.1]: https://example.invalid/idr/releases/tag/v0.2.1
[0.2.0]: https://example.invalid/idr/releases/tag/v0.2.0
