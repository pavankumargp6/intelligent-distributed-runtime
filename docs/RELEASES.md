# IDR Release and Compatibility Policy

Status: Policy for v0.2.0 onward
Last updated: 2026-12-28 (research preview candidate)

This document defines how IDR is versioned, what compatibility promises
come with a release, how features are deprecated, and what must be true
before a release is published.

It describes **policy**, not the current state of the project. The
current state is stated explicitly in section 2.

## 1. Versioning scheme

IDR uses [Semantic Versioning 2.0.0](https://semver.org/spec/v2.0.0.html):

```
MAJOR.MINOR.PATCH[-PRERELEASE][+BUILD]
```

- **MAJOR** increments for incompatible changes to the wire protocol,
  the on-disk WAL or snapshot format, the configuration surface, or
  documented delivery guarantees.
- **MINOR** increments for backward-compatible features, including new
  optional protocol fields and new metrics.
- **PATCH** increments for backward-compatible bug and security fixes.

While the MAJOR version is `0`, the project is pre-1.0. In that range a
MINOR bump may contain breaking changes, as SemVer permits. Breaking
changes in `0.x` still require a changelog entry and a migration note.

Pre-release identifiers (`-rc.1`, `-beta.2`) mark builds that are not
yet recommended for deployment.

### 1.1 What "the interface" means

A release version applies to the whole project, but compatibility is
judged separately for each surface:

| Surface | Examples | Breaking change |
|---|---|---|
| Wire protocol | Message names, field order, framing, `IDR-AUTH-V1` | A peer built for the previous MINOR cannot interoperate |
| On-disk format | WAL lines, snapshot files, manifest | An older binary cannot read the data without migration |
| Configuration | `IDR_*` environment variables, future config file keys, CLI flags | A documented setting is removed or changes meaning |
| Delivery semantics | `SUBMIT_ACK`, `TASK_RESULT_ACK`, `TASK_UNKNOWN`, retention | A documented guarantee becomes weaker |
| Observation | Metrics names, JSON fields, log event names, exit codes | A dashboard, alert, or runbook breaks |

Adding a new optional field, a new metric, or a new log event is a MINOR
change, not a breaking one, provided old peers and old consumers keep
working.

Changing a documented guarantee is always **MAJOR**, even if the code
change is small. Weakening `SUBMIT_ACK` from "durable" to "accepted" is
a breaking change regardless of the version number chosen.

## 2. Current state

As of preparing the research preview (2026-12-28):

- The stable line remains `v0.8.0` and `VERSION` on main is 0.8.0.
  The separate research line prepares `0.9.0-research.1`; publication
  requires the annotated tag, validation and GitHub pre-release. See
  [research notes](../research/RELEASE_NOTES.md) for its qualifications.
  `v0.2.0` marked Phase 1 (WAL 2.0) complete; phases 2–5 were implemented
  through v0.6.0. v0.7.0 added the opt-in HA MVP, and v0.8.0 added Phase 7
  evidence tooling. The `0.x` compatibility rules in section 3 apply;
  the tag is not a claim of production readiness or a GitHub Release asset.
- the coordinator, worker, and clients are built from source with `make`;
- `VERSION` holds the release version and is compiled into every
  binary. `runtime_server --version`, `worker_agent --version`, and
  `idrctl --version` print it;
- configuration is resolved once at startup with precedence
  `--flag > environment > config file > default` (`src/config.c`);
- WAL 2.0 segments carry the `WLR2` record magic, a format version, and
  a per-record CRC32C; snapshots carry `IDRSNP2` and a checksum. A v0.1
  text WAL is imported once and renamed `<base>.legacy`;
- CI runs builds and tests; consult [the workflow](../.github/workflows/ci.yml) for the current matrix.

Commits after a line's published tag are unreleased development builds
until that line is tagged and published. Phase 6 HA is implemented as an opt-in MVP; the default mode
remains single-coordinator. Remaining phase exit criteria are listed in
[`ROADMAP.md`](ROADMAP.md).

### 2.1 v0.2.0 release notes (Phase 1)

Highlights:

- framed, CRC-protected WAL segments with snapshots and a crash-safe
  manifest; the 4,096-lifetime-task recovery cliff is gone;
- `TASK_UNKNOWN` (state 5) for uncertain non-idempotent outcomes, with
  bounded requeue for idempotent tasks;
- durable `DISPATCH` and `ACCEPT` ordering, first-result-wins, and
  worker-mismatch rejection;
- `QUERY_EXPIRED` for aged-out results; retention defaults to 100,000
  results or 7 days;
- 1,000,000-task lifetime test with a 2 ms restart; seven injected
  crash points covered by `tests/crash_recovery_test.sh`.

Operator action: none required for a clean start. A v0.1 text WAL is
imported automatically on first start and archived as `<base>.legacy`.
Upgrade the coordinator before the workers; the wire protocol is
unchanged in this release.

### 2.2 v0.2.1 release notes (recovery hardening)

Highlights:

- recovery now validates the segment chain before loading a snapshot.
  A contiguous chain is required, and the segment created by the
  snapshot rotation (`boundary_seq + 1`) must still exist. A missing
  required segment fails closed with `wal_segment_gap` instead of
  recovering incomplete state;
- segments at or below the snapshot boundary may be absent, because the
  snapshot covers them; a test deletes one and asserts recovery still
  succeeds;
- a corrupt manifest now falls back to the newest orphaned snapshot and
  replays the remaining segments, covered by a test;
- the lifetime test asserts peak RSS below 256 MiB and reports the
  measured value (3.7 MB after 1,000,000 tasks).
- new tests: unknown segment format version, corrupt manifest, missing
  covered segment, missing uncovered segment. The recovery snapshot
  suite is 49 checks; the WAL suite is 47.

Operator action: none. On-disk formats and the wire protocol are
unchanged from v0.2.0.

### 2.3 v0.2.2 release notes (Phase 1 scale evidence)

Highlights:

- the lifetime test now restarts the coordinator every 10,000 tasks
  (100 restarts at the default 1,000,000 tasks) and verifies the queue,
  completed counter, retained history, and `next_task_id` after every
  restart;
- the test measures and bounds snapshot size (< 16 MiB; 117 KiB
  measured), peak WAL bytes between snapshots (< 64 MiB; 1.9 MiB
  measured), segment count, recovery wall time (< 5 s; 0.001 s
  measured), and peak RSS (< 256 MiB; 42 MB measured across the 100
  in-process restarts);
- `docs/BENCHMARK.md` section 9 publishes the raw output, derived
  measurements, and reference-host details;
- no production code changed. This release is test and documentation
  evidence only.

Operator action: none. On-disk formats and the wire protocol are
unchanged from v0.2.0.

## 3. Compatibility promises

### 3.1 Within a MAJOR version

For a released `1.x.y`:

- a `1.x` client can talk to a `1.y` coordinator and worker for any
  `x` and `y`, using the protocol version negotiated or documented for
  that MAJOR;
- data written by `1.x` is readable by `1.y` without manual conversion;
- configuration accepted by `1.x` is still accepted by `1.y`, unless it
  was deprecated according to section 4;
- documented delivery semantics are never weakened in a MINOR or PATCH
  release.

Downgrades are not guaranteed. A newer binary may write data that an
older binary cannot read. Operators who need rollback must take a
snapshot before upgrading and follow the runbook for that release.

### 3.2 Across MAJOR versions

A MAJOR release may break the wire protocol, the on-disk format, or the
configuration surface. It must ship with:

- a migration path for on-disk data, or an explicit statement that a
  clean start is required;
- a compatibility matrix showing which coordinator, worker, and client
  versions can interoperate;
- release notes that name each breaking change and the action required.

### 3.3 Mixed-version operation

Mixed-version operation is supported only where the release notes say so.

v0.2 has no protocol version negotiation beyond the
`IDR-AUTH-V1` marker inside the MAC input. A coordinator and worker
built from different commits may fail in confusing ways. Until explicit
negotiation exists, upgrade the coordinator, workers, and clients
together.

ADR-003 changes worker messages (worker ID, epoch, attempt) in an
incompatible way. That release must be a coordinated upgrade, and its
notes must say so.

### 3.4 Protocol marker

`IDR-AUTH-V1` identifies the authentication scheme. It is inside the MAC
input, so an attacker cannot downgrade a signed message to an older
scheme. Any change to the scheme, the timestamp encoding, or the MAC
input requires a new marker and a documented transition. See
`docs/PROTOCOL.md` section 9.

An `IDR-AUTH-V2` deployment must accept both markers during migration and
retire V1 only when no V1 peers remain.

## 4. Deprecation

A feature is deprecated before it is removed.

1. The release that deprecates a feature still supports it and logs a
   warning when it is used.
2. The deprecation is recorded in `CHANGELOG.md`, the relevant document,
   and the release notes, with the release that will remove it.
3. Removal happens no earlier than the next MAJOR release, or at least
   one MINOR release later for `0.x`.
4. Security fixes may shorten this window. If so, the release notes must
   explain why.

Deprecated surfaces include environment variables, protocol fields,
message names, WAL record types, metrics names, and documented
behaviors.

For `0.x`, a deprecation window of one MINOR release is the minimum. For
`1.x`, removal requires a MAJOR release even if the window was longer.

## 5. Release artifacts

A release consists of:

- an annotated git tag named `v<version>` on a commit that passed CI;
- a GitHub release with the changelog for that version;
- a source archive generated by GitHub from the tag;
- a `SHA256SUMS` file covering every published artifact;
- the exact compiler and platform used for any binary artifact;
- a link to the benchmark report for that release, once Phase 3 exists.

Current status: `make release` builds a source archive, `SHA256SUMS`,
and a detached GPG signature (`make release-sign`), and `make tag`
anoints the reviewed commit. Phase 7 adds reproducible builds.

Binary artifacts are a convenience, not the primary distribution. The
supported way to build IDR is from source with `make` on Linux.

## 6. Release checklist

A release is published only when every item is true.

### 6.1 Before tagging

- [ ] `make` succeeds from a clean checkout with no warnings treated as
      errors that were suppressed for the release.
- [ ] `make test` passes on the supported compiler matrix.
- [ ] Sanitizer binaries are built **and the test suite is run under
      them**. Building `make asan` alone is not evidence.
- [ ] `clang-tidy`, `cppcheck`, and `scan-build` are clean, or every
      remaining finding is documented.
- [ ] Fuzz smoke tests are clean for the agreed duration (Phase 4
      onward).
- [ ] Crash-point and recovery tests pass for the changed durability
      code.
- [ ] Benchmarks were re-run if the release touches the hot path, and
      the results are recorded with hardware and workload.
- [ ] `CHANGELOG.md` has an entry for this version.
- [ ] Documentation matches the code, including every
      "current behavior" statement.
- [ ] Breaking changes and migrations are called out in the release
      notes.
- [ ] The working tree is clean and the tag points at the reviewed
      commit.

### 6.2 Tagging

```bash
git tag -a v0.2.0 -m "IDR v0.2.0"
git push origin v0.2.0
```

- [ ] The tag is annotated, not lightweight.
- [ ] CI is green on the tagged commit.
- [ ] The tag matches the version recorded in the changelog.

### 6.3 After tagging

- [ ] GitHub release published with notes and `SHA256SUMS`.
- [ ] Artifacts downloaded and verified from the published release.
- [ ] A fresh clone of the tag builds and passes `make test`.
- [ ] A known-good snapshot and WAL from the previous release are
      restored successfully, or the release notes state that migration
      is required.
- [ ] The release is announced with the compatibility matrix.

## 7. Version and documentation mapping

| Version | Content | Status |
|---|---|---|
| untagged v0.1 | Pre-Phase 0 / v0.1 WAL | Historical baseline, no tag |
| v0.2.0 | Phase 0 docs, Phase 1 WAL 2.0, delivery semantics | Released |
| v0.2.1 | Recovery hardening: segment-chain validation, corruption tests, RSS bound | Released |
| v0.2.2 | Phase 1 scale evidence: periodic restarts, snapshot/WAL byte bounds, benchmark doc | Released |
| v0.3.0 | Phase 2 scheduler, worker identity, fencing | Implemented (untagged) |
| v0.4.0 | Phase 3 connections, scale, benchmark harness | Implemented (untagged) |
| v0.5.0 | Phase 4 TLS, per-worker credentials, fuzzing | Implemented (untagged) |
| v0.6.0 | Phase 5 metrics, config, idrctl, packaging | Implemented (untagged) |
| v0.7.0 | Phase 6 opt-in HA MVP | Tagged |
| v0.8.0 | Phase 7 evidence and community tooling | Stable line |
| v0.9.0-research.1 | Experimental CPU–CUDA research preview and audited placement study | Research candidate; publication gated |
| v1.0.0 | Production baseline, HA optional per track | Target |

The version numbers are provisional. The ordering is not: a release does
not include work from a later phase unless the earlier phase's exit
criteria in `docs/ROADMAP.md` are met.

### 7.1 Documentation versions

Documents that describe behavior carry one of these status lines:

- **Current** - describes the code on `main` as of the last update;
- **Current v0.x (or a named version), with v1.0 targets called out** -
  describes the code and marks intended changes;
- **Draft for v1.0** or **Proposed for v1.0** - describes intent, not
  implemented behavior;
- **Policy for v0.2.0 onward** - this document.

A document must not describe unimplemented behavior as if it exists.
When a phase lands, its documents move from "Proposed" to "Current" in
the same change.

## 8. Security releases

- Security fixes may be released as a PATCH without waiting for a MINOR.
- A security release must include the affected versions, the impact, the
  fixed version, and any required operator action.
- Do not publish exploit details before a fixed release is available.
- Before Phase 4 there was no `SECURITY.md`; `docs/SECURITY.md` now
  defines the disclosure process.

## 9. What this policy does not promise

- It does not promise that `0.x` releases are compatible with each other.
- It does not promise binary compatibility across compilers, libc
  versions, or distributions.
- It does not promise support for old releases indefinitely. Support
  covers the latest MINOR of the current MAJOR; older lines receive
  security fixes only if stated in the release notes.
- It does not promise reproducible builds until Phase 7.
- It does not promise signed artifacts until Phase 7.

## 10. Open questions

These are unresolved and must be decided before `v1.0.0`:

- the exact support window for the previous MAJOR release;
- whether the wire protocol gets an explicit version field in addition
  to `IDR-AUTH-V1`;
- ~~whether WAL and snapshot formats are versioned independently of the
  project version~~ (resolved in v0.2: the segment and snapshot headers
  carry their own format versions);
- whether binary artifacts are published for multiple distributions or
  source-only;
- the signing mechanism and key custody model.

## References

- `docs/ROADMAP.md` - phases and exit criteria that gate each release
- `docs/PROTOCOL.md` - wire protocol and `IDR-AUTH-V1` versioning
- `docs/SEMANTICS.md` - delivery guarantees that a MAJOR release may change
- `docs/ARCHITECTURE.md` - components and on-disk formats
- `docs/adr/0001-snapshot-and-wal-segmentation.md` - WAL and snapshot formats
- `docs/adr/0003-worker-identity-and-fencing.md` - incompatible worker protocol change
