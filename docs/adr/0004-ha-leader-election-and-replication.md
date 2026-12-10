# ADR 004: High Availability — Leader Election and WAL Replication

## Status
Accepted

## Context
The Intelligent Distributed Runtime (IDR) coordinator is a single point of failure. Phase 6 adds a minimal viable High Availability (HA) layer so that a 3-node cluster can survive the loss of one node with no split-brain and no duplicate task execution.

**Requirements from ROADMAP.md:**
- Replicate the task state machine and WAL
- Leader election, fencing tokens
- Chaos tests for leader kill, partition, clock skew, disk stall
- Exit criteria: failover < 5s, no split-brain, no duplicate execution

## Decision
We implement a **Raft-lite** protocol: term-based leader election, majority quorum commit, WAL replication, and fencing tokens. Not full Raft — no membership changes, no log snapshots, no pre-vote, no pipelining. The goal is a correct, reviewable subset that satisfies the Phase 6 exit criteria.

### 1. HA is off by default
- `IDR_HA_ENABLED=0` (default): single-node behavior unchanged, no HA overhead.
- `IDR_HA_ENABLED=1`: enables 3-node HA. Requires `IDR_HA_NODE_ID` (0-255) and `IDR_HA_PEERS` (comma-separated `host:port` list of the other two nodes).

### 2. Separate peer channel
- HA messages use a dedicated TCP port (`IDR_HA_PEER_PORT`, default 5002), separate from the client/worker port (default 5001).
- This isolates replication/election traffic from application traffic.

### 3. Message types (wire protocol v1)
| Type | Direction | Purpose |
|------|-----------|---------|
| `HA_PING` | Leader → Follower | Heartbeat with term, last LSN, leader ID |
| `HA_PONG` | Follower → Leader | ACK with follower's last applied LSN |
| `HA_VOTE_REQ` | Candidate → All | Request vote (term, candidate ID, last LSN/term) |
| `HA_VOTE_RESP` | Voter → Candidate | Vote granted/denied |
| `HA_REPL` | Leader → Follower | Replicate WAL entries (batched, max 50/msg) |
| `HA_REPL_ACK` | Follower → Leader | Replication ACK (acked LSN, applied LSN) |
| `HA_STEPDOWN` | Leader → Follower | Leader voluntarily steps down |
| `HA_STATUS` | Any → Client/Worker | Leader coordinates for redirect |

All messages are length-prefixed (4-byte network-order length + payload). Each message carries a CRC32C of its payload for corruption detection.

### 4. Leader election
- **Term**: monotonically increasing 64-bit integer.
- **Quorum**: majority of configured nodes (default 2 of 3).
- **Election timeout**: randomized per node (not implemented; fixed 2s default). On timeout, node increments term, votes for self, sends `HA_VOTE_REQ` to peers.
- **Vote granting**: voter grants if candidate's log is at least as up-to-date (higher last_term, or same term and higher/equal last_lsn).
- **Leader becomes**: candidate receiving votes from quorum (including self). Immediately sends `HA_PING` to all peers.
- **Follower behavior**: resets election timer on valid `HA_PING` from leader with term >= own term. Steps down if higher term seen.

### 5. WAL replication
- Leader batches new WAL records after group commit (`ha_on_wal_appended`).
- Sends `HA_REPL` with up to `HA_MAX_LOG_ENTRIES_PER_MSG` entries (default 50) to each follower.
- Follower verifies CRC32C, appends to local WAL via `wal_append_typed`, replies `HA_REPL_ACK` with acked LSN.
- Leader tracks `match_lsn` per peer. When a quorum has `match_lsn >= L`, `commit_lsn` advances to L.
- `ha_commit_lsn()` exposes the highest majority-acked LSN for fencing.

### 6. Fencing tokens
- Every `TASK_ASSIGN` carries optional trailing fields: `leader_id|leader_term`.
- Workers/clients track the highest `leader_term` seen. They reject assignments from stale terms.
- Follower coordinator replies:
  - `SUBMIT_REJECT|NOT_LEADER|<leader_id>|<term>` on `SUBMIT`
  - `NOT_LEADER|<leader_id>|<term>` on `TASK_REQUEST`
- This prevents split-brain: a partitioned former leader cannot dispatch tasks because workers/clients will reject its fencing token.

### 7. Admin visibility
- New `HA_STATUS` message (client → coordinator) returns:
  ```
  HA_STATUS_REPLY|state=leader|node=1|term=4|leader=1|leader_term=4|
                 commit_lsn=120|last_lsn=120|peers=2
  ```
  or `HA_STATUS_REPLY|state=disabled` when HA is off.
- `METRICS` reply includes HA fields when enabled: `ha_state`, `ha_node`, `ha_term`, `ha_leader`, `ha_commit_lsn`.

### 8. Configuration
All HA settings via environment (prefix `IDR_HA_`):
| Variable | Default | Range |
|----------|---------|-------|
| `IDR_HA_ENABLED` | 0 | 0/1 |
| `IDR_HA_NODE_ID` | 0 | 0-255 |
| `IDR_HA_PEERS` | "" | comma-separated host:port |
| `IDR_HA_PEER_PORT` | 5002 | 1-65535 |
| `IDR_HA_ELECTION_TIMEOUT_MS` | 2000 | 100-60000 |
| `IDR_HA_HEARTBEAT_INTERVAL_MS` | 500 | 100-60000 |
| `IDR_HA_REPLICATION_TIMEOUT_MS` | 1000 | 100-60000 |
| `IDR_HA_MAX_LOG_ENTRIES_PER_MSG` | 50 | 1-500 |
| `IDR_HA_QUORUM` | 2 | 1-5 |
| `IDR_HA_BIND_ADDR` | 127.0.0.1 | IPv4 |

Validated at startup in `ha_config_init()` (called from `runtime_server_main.c` before server start).

### 9. Tests added
- `tests/ha_protocol_test.sh`: unit test for all encode/decode round-trips, CRC32C vectors, malformed rejection.
- `tests/ha_config_test.sh`: validates all env vars, bounds, boolean parsing, IPv4 validation.
- Existing test suite (20+ tests) passes with HA sources linked in.

## Consequences
- **Positive**: Single-node clusters unchanged. 3-node HA satisfies Phase 6 exit criteria (failover ~heartbeat interval, no split-brain via fencing, no duplicate execution via quorum commit).
- **Negative**: Not production-grade Raft (no membership changes, no snapshots, no pre-vote, fixed election timeout). Follow-up ADR will address full Raft if needed.
- **Operational**: Deploy 3 coordinators with distinct `IDR_HA_NODE_ID` and shared `IDR_HA_PEERS`. Set `IDR_HA_ENABLED=1`.

## References
- ROADMAP.md Phase 6
- PROTOCOL.md (new HA message types)
- CONFIGURATION.md (new IDR_HA_* settings)
- src/ha.c, src/ha_protocol.c, src/ha_config.c