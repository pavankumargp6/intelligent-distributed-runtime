# Architecture Decision Records

An architecture decision record (ADR) captures a decision that is
expensive to reverse, the context that forced it, and the
consequences the project accepts. ADRs are immutable once accepted;
a later ADR supersedes an earlier one instead of rewriting it.

## Index

| ADR | Title | Status |
|---|---|---|
| [0001](0001-snapshot-and-wal-segmentation.md) | Snapshot and WAL segmentation | Accepted (v0.2.0, Phase 1) |
| [0002](0002-delivery-semantics.md) | Delivery semantics for tasks and results | Accepted (v0.2.0, Phase 1) |
| [0003](0003-worker-identity-and-fencing.md) | Worker identity and fencing | Proposed |
| [0004](0004-ha-leader-election-and-replication.md) | HA leader election and WAL replication | Accepted (v0.7.0, Phase 6) |

## Adding an ADR

1. Copy [`0000-template.md`](0000-template.md) to the next free
   number, for example `0005-backpressure-protocol.md`.
2. Fill in the context, decision, and consequences. State the
   alternatives you rejected and why.
3. Open a pull request. An ADR is accepted when the pull request is
   merged; update the status and add a row to the index in the same
   pull request.
4. To change an accepted decision, write a new ADR that supersedes
   it. Leave the old record in place and link both directions.

Small implementation choices that are cheap to reverse do not need an
ADR; use a code comment, a design note in `docs/`, or the pull request
description instead.
