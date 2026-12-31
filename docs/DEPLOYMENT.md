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

## Kubernetes (Phase 7A development branch)

See [Kubernetes-native CPU deployment](KUBERNETES.md) for the experimental
Helm chart, isolated kind smoke test, and single-writer storage limits.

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
