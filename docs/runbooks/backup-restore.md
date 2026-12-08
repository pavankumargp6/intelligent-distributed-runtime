# Runbook: Backup and Restore Drill

This is the procedure the project exercises in
`tests/admin_protocol_test.sh`. Run it against production at least
quarterly, and always before an upgrade.

## What must be backed up

Everything matching the WAL base path:

```text
<base>              legacy single-file WAL (may not exist)
<base>.manifest     snapshot boundary and active segment
<base>.snap.*.dat   snapshots
<base>.seg.*        segments
```

The coordinator, workers, and configuration should also be captured
(binaries are reproducible from source; configuration and secrets are
not).

## Backup procedure

### 1. Drain (optional but recommended)

```bash
idrctl drain
idrctl status        # wait for queue=0 and inflight=0
```

### 2. Snapshot

```bash
idrctl snapshot
```

This rotates to a new segment, writes a snapshot, and truncates
segments fully covered by the previous snapshot. It bounds the size of
the copy that follows.

### 3. Stop the coordinator

```bash
systemctl stop idr-coordinator
```

A consistent file copy is easiest while the process is stopped. The
coordinator also flushes the final WAL batch and writes a snapshot on
shutdown.

### 4. Copy

```bash
STAMP=$(date +%F-%H%M)
DEST=/backup/idr-$STAMP
mkdir -p "$DEST"
cp -a /var/lib/idr/idr.wal* "$DEST"/
ls -l "$DEST"
```

Copy to a different host or object store as soon as possible. A backup
on the same disk does not survive disk failure.

### 5. Verify the backup

```bash
idrctl verify --wal "$DEST/idr.wal"
```

`verify` expects a WAL base path. If the backup directory is read-only,
copy it to a scratch directory first: `verify` truncates a torn final
record.

### 6. Restart

```bash
systemctl start idr-coordinator
curl -fsS http://127.0.0.1:8080/ready
idrctl resume
```

Record the backup path, record counts, last LSN, and duration in the
operations log.

## Restore procedure

### 1. Stop the coordinator

```bash
systemctl stop idr-coordinator
```

### 2. Preserve the current state

```bash
mkdir -p /backup/idr-before-restore-$(date +%F-%H%M)
cp -a /var/lib/idr/idr.wal* /backup/idr-before-restore-$(date +%F-%H%M)/
```

Even corrupt data can help an investigation. Never delete it first.

### 3. Remove the live set

```bash
rm -f /var/lib/idr/idr.wal*
```

### 4. Restore

```bash
idrctl restore --backup /backup/idr-YYYY-MM-DD-HHMM \
    --wal /var/lib/idr/idr.wal
```

`restore` copies only files belonging to that WAL base and fsyncs each
one. Add `--force` when replacing a partial restore.

### 5. Verify

```bash
idrctl verify --wal /var/lib/idr/idr.wal
runtime_server --config /etc/idr/idr.conf --check-config
```

### 6. Start and confirm

```bash
systemctl start idr-coordinator
curl -fsS http://127.0.0.1:8080/health
curl -fsS http://127.0.0.1:8080/ready
idrctl status
idrctl workers
idrctl tasks
```

Submit and query one test task through the real client path.

## Expected drill results

A passing drill:

- `idrctl verify` exits 0 and reports a last LSN at or after the
  snapshot boundary;
- the coordinator starts without `wal_recovery_failed`;
- `/ready` returns 200;
- `idrctl status` shows the expected counters (submitted may be lower
  than before if the backup predates recent work);
- a new task completes end to end.

## Measuring RPO and RTO

- **RPO** is the time between the backup copy and the failure. With a
  stopped-process copy, RPO is the time since the copy started. Running
  backups without stopping the process are not supported by this
  procedure.
- **RTO** is the wall-clock time from "restore approved" to "`/ready`
  returns 200 and a test task completes". Record it every drill.

## Drill checklist

- [ ] Backup directory contains manifest, at least one snapshot, and
      segments.
- [ ] `idrctl verify` passes on the backup.
- [ ] Restore into a scratch WAL path succeeds.
- [ ] `idrctl verify` passes after restore.
- [ ] Coordinator starts against the restored copy.
- [ ] `/health`, `/ready`, and `idrctl status` succeed.
- [ ] A test task completes end to end.
- [ ] RPO and RTO recorded.
- [ ] The old live data was preserved, not deleted, until the drill
      passed.

## Automation example

```bash
#!/bin/bash
set -euo pipefail

STAMP=$(date +%F-%H%M)
DEST=/backup/idr-$STAMP
WAL=/var/lib/idr/idr.wal

idrctl snapshot
systemctl stop idr-coordinator
mkdir -p "$DEST"
cp -a "$WAL"* "$DEST"/
idrctl verify --wal "$DEST/idr.wal"
systemctl start idr-coordinator

# Restore drill into a scratch prefix.
SCRATCH=$(mktemp -d)
idrctl restore --backup "$DEST" --wal "$SCRATCH/idr.wal"
idrctl verify --wal "$SCRATCH/idr.wal"
rm -rf "$SCRATCH"
```

Run the restore drill on a schedule separate from the production
backup, so a failing restore does not delay the next backup.
