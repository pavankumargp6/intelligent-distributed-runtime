# Configuration Reference

Configuration is resolved once at startup with precedence, highest
first:

1. command-line flags (`--port`, `--set KEY=VALUE`, ...)
2. environment variables (`IDR_*`)
3. the configuration file
4. built-in defaults

The configuration file and command-line flags apply to the coordinator
(`runtime_server`). Workers and clients read the same `IDR_*` names
from the environment only.

`src/config.c` resolves the layers once at startup, validates every
recognized setting, writes the merged values back into the environment,
and lets the rest of the code keep using `getenv()`.

Validation failures are fatal and name the offending setting. Empty
environment variables are treated as unset, preserving the historical
behavior of `IDR_*` handling.

## Configuration file

The file is a sequence of `KEY=VALUE` lines. Blank lines and lines whose
first non-space character is `#` are ignored. Keys are the same
`IDR_*` names used by the environment. Values are not quoted; trailing
whitespace is trimmed.

```ini
# /etc/idr/idr.conf
IDR_BIND_ADDR=0.0.0.0
IDR_PORT=5001
IDR_METRICS_BIND=127.0.0.1
IDR_METRICS_PORT=8080
IDR_WAL_PATH=/var/lib/idr/idr.wal
IDR_LOG_LEVEL=info
IDR_DRAIN_TIMEOUT_SECONDS=30
```

Path selection:

1. `--config PATH`
2. `IDR_CONFIG_FILE`
3. `/etc/idr/idr.conf` when it exists

A file named explicitly (`--config` or `IDR_CONFIG_FILE`) must exist. A
missing default path is ignored. Unknown `IDR_*` keys produce a warning
and are ignored, so one file can be shared by the coordinator and
workers. Malformed lines are hard errors.

The loader warns when the file is readable by group or other users,
because secrets should normally live in an environment file with mode
`0640` or stricter.

## Command-line flags

| Flag | Setting | Notes |
|---|---|---|
| `--config PATH` | `IDR_CONFIG_FILE` | configuration file path |
| `--port N` | `IDR_PORT` | 1-65535 |
| `--bind ADDR` | `IDR_BIND_ADDR` | IPv4 address |
| `--wal PATH` | `IDR_WAL_PATH` | WAL base path |
| `--metrics-port N` | `IDR_METRICS_PORT` | 0 disables the listener |
| `--metrics-bind ADDR` | `IDR_METRICS_BIND` | IPv4 address |
| `--log-level LEVEL` | `IDR_LOG_LEVEL` | `debug`, `info`, `warn`, `error` |
| `--drain-timeout N` | `IDR_DRAIN_TIMEOUT_SECONDS` | seconds, 0-3600 |
| `--insecure` | `IDR_INSECURE` | sets it to `1`; loopback only |
| `--set KEY=VALUE` | any recognized key | repeatable |
| `--check-config` | - | validate, print OK, exit 0 |
| `--help`, `-h` | - | usage |
| `--version`, `-V` | - | version from `VERSION` |

Example:

```bash
runtime_server --config /etc/idr/idr.conf \
  --log-level debug --set IDR_TASK_QUEUE_CAPACITY=4096
```

## Coordinator settings

### Listener and HTTP

| Setting | Default | Validation |
|---|---|---|
| `IDR_BIND_ADDR` | `127.0.0.1` | IPv4 address |
| `IDR_PORT` | `5001` | 1-65535 |
| `IDR_METRICS_BIND` | `127.0.0.1` | IPv4 address |
| `IDR_METRICS_PORT` | `8080` | 0-65535; 0 disables; must differ from `IDR_PORT` |
| `IDR_CONNECTION_POOL_CAPACITY` | `64` | 1-10000 |
| `IDR_WORKER_POOL_CAPACITY` | `16` | 1-100000 |

### Admission and scheduling

| Setting | Default | Validation |
|---|---|---|
| `IDR_WORKER_REGISTRY_CAPACITY` | `32` | 1-100000 |
| `IDR_TASK_QUEUE_CAPACITY` | `512` | 1-1000000 |
| `IDR_INFLIGHT_CAPACITY` | `64` | 1-100000 |
| `IDR_COMPLETED_CAPACITY` | `64` | 1-100000 |
| `IDR_RESULT_RETENTION` | `100000` | 0-10000000 retained results |
| `IDR_MAX_CONCURRENT_TASKS` | `100` | 0-1000000 (0 disables the cap) |

### Policy

| Setting | Default | Validation |
|---|---|---|
| `IDR_ALLOWED_COMMANDS` | unset | comma-separated command basenames; unset allows all |
| `IDR_MAX_COMMAND_ARGS` | `32` | 1-256 |
| `IDR_MAX_ARG_LENGTH` | `4096` | 1-65536 bytes |
| `IDR_MAX_COMMAND_LENGTH` | `8192` | 1-65536 bytes |
| `IDR_CLIENT_QUOTA_FILE` | unset | path to per-client quotas |

### Durability

| Setting | Default | Validation |
|---|---|---|
| `IDR_WAL_PATH` | `./idr-wal.log` | non-empty path |
| `IDR_SEGMENT_BYTES` | `4194304` | 4096-1 TiB |
| `IDR_MIN_FREE_BYTES` | `16777216` | 0-1 TiB |
| `IDR_SNAPSHOT_EVERY` | `10000` | 1-1,000,000,000 records |
| `IDR_SNAPSHOT_SECONDS` | `300` | 1-31,536,000 seconds |
| `IDR_DRAIN_TIMEOUT_SECONDS` | `30` | 0-3600 seconds |

The coordinator refuses to start when the WAL filesystem has less than
`IDR_MIN_FREE_BYTES` free. See `docs/runbooks/disk-full.md`.

### High Availability (Phase 6)

| Setting | Default | Validation |
|---|---|---|
| `IDR_HA_ENABLED` | `0` | boolean |
| `IDR_HA_NODE_ID` | `0` | integer 0-255 |
| `IDR_HA_PEERS` | `""` | non-empty comma-separated `host:port` list |
| `IDR_HA_PEER_PORT` | `5002` | integer 1-65535 |
| `IDR_HA_ELECTION_TIMEOUT_MS` | `2000` | integer 100-60000 |
| `IDR_HA_HEARTBEAT_INTERVAL_MS` | `500` | integer 100-60000 |
| `IDR_HA_REPLICATION_TIMEOUT_MS` | `1000` | integer 100-60000 |
| `IDR_HA_MAX_LOG_ENTRIES_PER_MSG` | `50` | integer 1-500 |
| `IDR_HA_QUORUM` | `2` | integer 1-5 |
| `IDR_HA_BIND_ADDR` | `127.0.0.1` | valid IPv4 address |

When `IDR_HA_ENABLED=0` (default), the coordinator runs in single-node
mode with no HA overhead. All other `IDR_HA_*` settings are ignored.

When `IDR_HA_ENABLED=1`, the coordinator starts a dedicated peer
listener on `IDR_HA_PEER_PORT` (separate from the client/worker port),
connects to the peers listed in `IDR_HA_PEERS`, and participates in
leader election and WAL replication. `IDR_HA_NODE_ID` must be unique
across the cluster. `IDR_HA_QUORUM` is the majority count (2 for a
3-node cluster).

See `docs/adr/0004-ha-leader-election-and-replication.md` for the full
design.

### Authentication and TLS

| Setting | Default | Notes |
|---|---|---|
| `IDR_WORKER_SECRET` | unset | shared worker secret, >= 16 bytes |
| `IDR_CLIENT_SECRET` | unset | shared client secret, >= 16 bytes |
| `IDR_WORKER_CREDENTIALS_FILE` | unset | `id:secret` per line |
| `IDR_CLIENT_CREDENTIALS_FILE` | unset | `id:secret` per line |
| `IDR_INSECURE` | `0` | `1` disables auth; loopback bind only |
| `IDR_TLS_CERT_FILE` | unset | server certificate (TLS build) |
| `IDR_TLS_KEY_FILE` | unset | server key (TLS build) |
| `IDR_TLS_CA_FILE` | unset | client CA (TLS build) |
| `IDR_TLS_REQUIRE_CLIENT_CERT` | `0` | `0` or `1` |
| `IDR_TLS_SERVER_NAME` | unset | expected peer name |

### Sandbox

| Setting | Default | Notes |
|---|---|---|
| `IDR_SANDBOX_DIR` | unset (system temp) | working directory for tasks |
| `IDR_SANDBOX_MODE` | unset | sandbox policy selector |
| `IDR_SECCOMP` | `0` | `0` or `1`; requires kernel support |
| `IDR_RLIMITS` | `0` | `0` or `1`; per-task rlimits |
| `IDR_CGROUP_PATH` | unset | cgroup v2 path for task processes |

### Logging

| Setting | Default | Validation |
|---|---|---|
| `IDR_LOG_LEVEL` | `info` | `debug`, `info`, `warn`, `error` |
| `IDR_LOG_CORRELATION` | `1` | `0` removes the `corr` field |

Logs are one JSON object per line on stdout. Every event has `ts`,
`level`, `event`, and `msg`. When correlation is enabled, events emitted
while handling a connection also carry `corr` (for example
`"corr":"c-00002a"`).

## Worker settings

| Setting | Default | Notes |
|---|---|---|
| `IDR_COORDINATOR_HOST` | `127.0.0.1` | coordinator address |
| `IDR_COORDINATOR_PORT` | `5001` | coordinator port |
| `IDR_AGENT_INTERVAL_SECONDS` | `1` | poll/heartbeat interval, 1-3600 |
| `IDR_WORKER_MAX_TASKS` | `4` | concurrent tasks per worker, 1-100000 |
| `IDR_WORKER_SECRET` | unset | must match the coordinator |
| `IDR_CLIENT_SECRET` | unset | needed by workers that poll results |
| `IDR_TLS_*` | unset | same TLS settings as the coordinator |
| `IDR_SECCOMP`, `IDR_RLIMITS`, `IDR_CGROUP_PATH` | unset | sandbox controls |

Worker IDs are positional arguments, not environment settings:
`worker_agent 1`.

## Client settings

| Setting | Default | Notes |
|---|---|---|
| `IDR_COORDINATOR_HOST` | `127.0.0.1` | coordinator address |
| `IDR_COORDINATOR_PORT` | `5001` | coordinator port |
| `IDR_CLIENT_SECRET` | unset | must match the coordinator |
| `IDR_INSECURE` | `0` | must match the coordinator's mode |
| `IDR_TLS_*` | unset | same TLS settings |

## Test-only settings

These exist for fault injection and are not part of the supported
configuration surface:

- `IDR_TEST_CRASH_AT`
- `IDR_TEST_FAIL_START`
- `IDR_TEST_WAL_NO_SYNC`

Do not set them in production.

## Validation reference

| Kind | Accepted values |
|---|---|
| integer | decimal, within the documented range |
| boolean | `0` or `1` |
| IPv4 | dotted quad such as `127.0.0.1`, `0.0.0.0` |
| log level | `debug`, `info`, `warn`, `error` |
| path | non-empty |

Every failure prints the setting name and the accepted range on stderr
and exits 1 before the WAL is opened.
