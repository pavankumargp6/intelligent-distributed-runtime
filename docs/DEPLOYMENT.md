# Deployment Guide

This guide takes a new operator from a source checkout to a running
coordinator and workers, using either systemd or Docker. It assumes
Linux and a POSIX shell.

Related documents:

- `docs/CONFIGURATION.md` - every setting, default, and CLI flag
- `docs/IDRCTL.md` - operator command reference
- `docs/runbooks/` - incident procedures
- `docs/SECURITY.md` - authentication and disclosure policy
- `docs/RELEASES.md` - versioning and compatibility

## 1. Build

Requirements: `gcc`, `make`, and (optionally) `libmbedtls-dev` for
TLS 1.3.

```bash
git clone <repository> idr
cd idr
make            # builds build/runtime_server, worker_agent, idrctl
make test       # full suite; takes several minutes
```

Check the version:

```bash
./build/runtime_server --version
./build/worker_agent --version
./build/idrctl --version
```

TLS build:

```bash
make clean && make IDR_TLS=1
```

Install binaries and documentation:

```bash
sudo make install PREFIX=/usr/local
```

This installs `runtime_server`, `worker_agent`, `idrctl`, the docs,
and the systemd units under `/usr/local/share/idr/`.

## 2. Create secrets

IDR refuses to start in secure mode without two secrets of at least
16 bytes each:

```bash
install -d -m 0750 /etc/idr
umask 077
cat > /etc/idr/idr.env <<EOF
IDR_WORKER_SECRET=$(openssl rand -hex 32)
IDR_CLIENT_SECRET=$(openssl rand -hex 32)
EOF
chown root:idr /etc/idr/idr.env
chmod 0640 /etc/idr/idr.env
```

`IDR_INSECURE=1` disables authentication and is accepted only when
the coordinator binds to loopback. Never use it for a shared
deployment.

Per-worker and per-client credentials can replace the shared secrets:

```bash
# worker_id:secret, one per line
1:$(openssl rand -hex 32)
2:$(openssl rand -hex 32)
```

Set `IDR_WORKER_CREDENTIALS_FILE` and `IDR_CLIENT_CREDENTIALS_FILE`
to those paths. See `src/auth_config.c` for the exact format.

## 3. Configure

The coordinator reads `/etc/idr/idr.conf` by default when it exists.
A minimal production file:

```ini
IDR_BIND_ADDR=0.0.0.0
IDR_PORT=5001
IDR_METRICS_BIND=127.0.0.1
IDR_METRICS_PORT=8080
IDR_WAL_PATH=/var/lib/idr/idr.wal
IDR_DRAIN_TIMEOUT_SECONDS=30
IDR_LOG_LEVEL=info
```

Precedence is command line > environment > config file > default.
Secrets usually live in the environment file so the config file can
stay world-readable.

Validate the configuration without starting the service:

```bash
runtime_server --config /etc/idr/idr.conf --check-config
```

It loads the file, applies environment and CLI overrides, validates
every setting, prints `configuration OK`, and exits without opening
the WAL or the listener.

## 4. Run with systemd

```bash
sudo useradd --system --home /var/lib/idr --shell /usr/sbin/nologin idr
sudo install -d -o idr -g idr /var/lib/idr /etc/idr

sudo install -m 0644 packaging/systemd/idr-coordinator.service \
    /etc/systemd/system/
sudo install -m 0644 packaging/systemd/idr-worker@.service \
    /etc/systemd/system/
sudo install -m 0640 -o root -g idr packaging/systemd/idr.env.example \
    /etc/idr/idr.env
sudo editor /etc/idr/idr.env      # replace the sample secrets

sudo systemctl daemon-reload
sudo systemctl enable --now idr-coordinator
sudo systemctl enable --now idr-worker@1 idr-worker@2
```

The worker unit is a template: `idr-worker@N` passes `N` as the
worker ID. Worker IDs must be unique and stable across restarts.

On `SIGTERM` the coordinator stops accepting connections, rejects new
submissions, waits up to `IDR_DRAIN_TIMEOUT_SECONDS` for queue and
in-flight work, flushes the WAL, writes a final snapshot, and exits 0.
systemd waits up to `TimeoutStopSec=60`.

## 5. Run with Docker

Build the image from the repository root:

```bash
docker build -f packaging/Dockerfile -t idr:0.6.0 .
```

Coordinator:

```bash
docker run -d --name idr-coordinator \
  -p 5001:5001 -p 8080:8080 \
  -e IDR_WORKER_SECRET="$(openssl rand -hex 32)" \
  -e IDR_CLIENT_SECRET="$(openssl rand -hex 32)" \
  -e IDR_BIND_ADDR=0.0.0.0 \
  -e IDR_METRICS_BIND=0.0.0.0 \
  -v idr-data:/var/lib/idr \
  idr:0.6.0 coordinator
```

Worker (same network, same secrets):

```bash
docker run -d --name idr-worker-1 --network container:idr-coordinator \
  -e IDR_WORKER_SECRET=... \
  -e IDR_CLIENT_SECRET=... \
  -e IDR_COORDINATOR_HOST=127.0.0.1 \
  idr:0.6.0 worker 1
```

The packaged Compose file starts one coordinator and two workers:

```bash
export IDR_WORKER_SECRET=$(openssl rand -hex 32)
export IDR_CLIENT_SECRET=$(openssl rand -hex 32)
docker compose -f packaging/docker-compose.yml up --build
```

Container state lives in the `idr-data` volume. Back it up with the
procedure in `docs/runbooks/backup-restore.md`.

## 6. Verify the deployment

```bash
idrctl status
idrctl workers
idrctl tasks
curl -fsS http://127.0.0.1:8080/health
curl -fsS http://127.0.0.1:8080/ready
curl -fsS http://127.0.0.1:8080/metrics | head
```

`workers` should show one `active` record per worker. If it is empty,
check the worker logs for `worker_registered` and confirm both sides
use the same secret.

## 7. Ports and firewall

| Port | Purpose | Exposure |
|---|---|---|
| 5001 | task/worker protocol | workers only; never the public internet |
| 8080 | metrics, health, readiness | monitoring network or loopback |

Both listeners are plain TCP. Use TLS (`IDR_TLS=1` plus certificate
settings) when traffic crosses an untrusted network. The metrics
listener has no authentication; bind it to loopback or a private
interface, or front it with a reverse proxy.

## 8. Upgrade

Read `docs/runbooks/upgrades.md`. The short version:

1. `idrctl snapshot`
2. stop the coordinator and let the drain complete
3. copy `<wal>`, `<wal>.manifest`, `<wal>.snap.*`, and `<wal>.seg.*`
   to backup storage
4. install the new binaries
5. start the coordinator and verify `/ready` and `idrctl status`
6. restart workers one at a time

## 9. Troubleshooting first steps

- Coordinator exits at startup: check the first JSON log line. Invalid
  configuration is reported on stderr with the setting name.
- Workers do not register: compare `IDR_WORKER_SECRET`, coordinator
  host/port, and firewall rules.
- Submissions rejected: check `idrctl status` for queue depth and
  `runtime->draining`, then `docs/runbooks/stuck-workers.md`.
- Readiness stays 503: the coordinator is draining, or recovery did
  not complete. `/health` distinguishes "process alive" from "ready
  for work".

More procedures: `docs/runbooks/`.

## 10. High Availability (v0.9.0+, opt-in)

HA mode is **not enabled by default**. To run a 3-node HA cluster:

### Prerequisites

- Three machines (or VMs/containers) with stable IPs
- `IDR_SECRET_KEY`: 64 hex chars (32 bytes) shared across all nodes
  ```bash
  export IDR_SECRET_KEY=$(openssl rand -hex 32)
  ```
- `IDR_HA_ENABLED=1` on all nodes
- Unique `IDR_HA_NODE_ID` (0-255) per node
- `IDR_HA_PEERS` listing the other two nodes: `host1:port,host2:port`
- `IDR_HA_PEER_PORT` (default 5002) open between nodes
- `IDR_TLS=1` with mTLS certificates (required for production HA)

### Per-node environment

```bash
# Node 1 (ID=1)
IDR_HA_ENABLED=1
IDR_HA_NODE_ID=1
IDR_HA_PEERS="10.0.0.2:5002,10.0.0.3:5002"
IDR_HA_PEER_PORT=5002
IDR_HA_QUORUM=2
IDR_HA_ELECTION_TIMEOUT_MS=2000
IDR_HA_HEARTBEAT_INTERVAL_MS=500
IDR_HA_REPLICATION_TIMEOUT_MS=1000

# TLS/mTLS (mandatory for production HA)
IDR_TLS=1
IDR_TLS_CERT_FILE=/etc/idr/tls/node1.pem
IDR_TLS_KEY_FILE=/etc/idr/tls/node1.key
IDR_TLS_CA_FILE=/etc/idr/tls/ca.pem
IDR_TLS_REQUIRE_CLIENT_CERT=1
```

### Timeout constraints (enforced at startup)

- `heartbeat + 2*max_rtt <= quorum`
- `quorum + 2*max_rtt <= election`
- `election >= 2*quorum`

Example with RTT=50ms: heartbeat=500, quorum=1000, election=2000.

### Behavior differences from single-node

| Aspect | Single-node | HA mode (leader) |
|--------|-------------|------------------|
| SUBMIT ACK | After local WAL fsync | After quorum replication |
| SUBMIT timeout | N/A | `SUBMIT_ERR_NO_QUORUM` after replication_timeout+10s |
| Leader failure | N/A | Auto-failover (~500ms) |
| Fencing | N/A | leader_id\|leader_term on TASK_ASSIGN |
| Epoch | In-memory only | Persisted in snapshot + WAL |

### Verification

```bash
# Check HA status on any node
idrctl ha_status

# Coordinator logs should show:
# "ha_state_change" state=leader term=X
# "ha_repl_committed" commit_lsn=Y acked_count=2 quorum=2
```

### Migration from v0.8.0

v0.8.0 HA clusters cannot be upgraded in-place (wire protocol change:
peer messages now carry HMAC, REPL includes commit_lsn). Deploy new
v0.9.0 cluster alongside, then migrate traffic.

For v0.8.0 single-node users: no changes required unless enabling HA.
