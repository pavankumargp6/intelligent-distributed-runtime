# Runbook: Upgrade

This procedure upgrades a coordinator and its workers with no lost
accepted work. It assumes the on-disk format is compatible (see
`CHANGELOG.md`; a MAJOR or documented MINOR change gets its own
migration note).

## Before you start

- Read the target version's `CHANGELOG.md` entry.
- Confirm the release checklist in `docs/RELEASES.md` was satisfied.
- Know the rollback binary and where it is stored.
- Have backup space for the full WAL set.

## 1. Drain and snapshot

```bash
idrctl drain
watch -n 2 'idrctl status'      # wait for queue=0, inflight=0
idrctl snapshot
```

If the queue does not reach zero within the drain timeout, decide
whether to wait or proceed. Queued work is durable in the WAL, but an
upgrade is safer with an empty queue.

## 2. Stop the coordinator

```bash
systemctl stop idr-coordinator
```

The unit sends `SIGTERM`; the coordinator drains (again), flushes the
WAL, writes a final snapshot, and exits 0. Confirm:

```bash
journalctl -u idr-coordinator -n 20 | grep -E \
  'shutdown_requested|drain_complete|shutdown_complete'
```

systemd waits `TimeoutStopSec=60`. If it had to SIGKILL, treat the WAL
as possibly torn and run `idrctl verify` before continuing.

## 3. Back up

```bash
STAMP=$(date +%F-%H%M)
mkdir -p /backup/idr-$STAMP
cp -a /var/lib/idr/idr.wal* /backup/idr-$STAMP/
idrctl verify --wal /var/lib/idr/idr.wal
```

Do not skip this step, even for a patch release.

## 4. Install the new version

```bash
make clean && make
sudo make install
runtime_server --version
idrctl --version
```

If the release ships signed artifacts, verify them:

```bash
sha256sum -c SHA256SUMS
gpg --verify SHA256SUMS.asc SHA256SUMS
```

## 5. Start and verify the coordinator

```bash
runtime_server --config /etc/idr/idr.conf --check-config
systemctl start idr-coordinator
curl -fsS http://127.0.0.1:8080/health
curl -fsS http://127.0.0.1:8080/ready
idrctl status
```

Recovery replays any records written after the final snapshot. Watch
for `wal_recovery_failed` or `snapshot_*` errors.

## 6. Upgrade workers

Restart one worker at a time and wait for it to re-register:

```bash
systemctl restart idr-worker@1
idrctl workers
```

A worker that re-registers with a new incarnation causes its old
in-flight tasks to be reaped. Drain the queue before the worker
upgrade to avoid `TASK_UNKNOWN` for non-idempotent work.

## 7. Resume

```bash
idrctl resume
idrctl status
```

## Rollback

Stop the coordinator, restore the backup from step 3 only if the new
binary wrote data the old binary cannot read, then install the previous
binaries and start.

```bash
systemctl stop idr-coordinator
rm -f /var/lib/idr/idr.wal*
idrctl restore --backup /backup/idr-$STAMP --wal /var/lib/idr/idr.wal
idrctl verify --wal /var/lib/idr/idr.wal
# install previous binaries, start, verify
```

A rollback that keeps the new WAL set is only safe when the release
notes say the on-disk format is unchanged. Check before deleting
anything.

## Post-upgrade checks

- `idrctl workers`: every worker `active`.
- `idrctl status`: counters advancing, queue returning to normal.
- `/metrics`: `idr_process_resident_memory_bytes` near its pre-upgrade
  baseline.
- No new `warn` or `error` events in the log for 15 minutes.
- Snapshot cadence still firing: `idrctl snapshot` succeeds manually.

## Rollback triggers

- Coordinator cannot complete recovery.
- Workers cannot register or tasks stop progressing.
- Memory or file-descriptor usage grows without bound.
- A semantic change breaks clients in a way the changelog did not
  predict.
