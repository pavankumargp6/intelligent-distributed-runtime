# Runbook: WAL or Snapshot Corruption

## Symptoms

- The coordinator refuses to start and logs `wal_recovery_failed`.
- The log names a specific event: `wal_record_crc_invalid`,
  `wal_record_header_invalid`, `wal_midfile_torn`,
  `wal_segment_gap`, `wal_segment_missing`,
  `snapshot_magic_invalid`, `snapshot_header_crc_invalid`, or
  `snapshot_body_crc_invalid`.
- `idrctl verify` exits 1.

A torn **final** record is not corruption: recovery truncates it to the
last valid record and logs `wal_torn_tail_truncated`.

## Step 1: stop and preserve evidence

```bash
systemctl stop idr-coordinator
mkdir -p /backup/idr-corrupt-$(date +%F-%H%M)
cp -a /var/lib/idr/idr.wal* /backup/idr-corrupt-$(date +%F-%H%M)/
```

Do not run `verify` against the live directory before copying. It can
truncate a torn tail, which is a repair but destroys the exact bytes.

## Step 2: identify the extent

```bash
idrctl verify --wal /var/lib/idr/idr.wal
ls -l /var/lib/idr/idr.wal*
cat /var/lib/idr/idr.wal.manifest
```

The manifest records the snapshot boundary and active segment. The
snapshot file names carry the LSN they cover
(`<base>.snap.<lsn>.dat`).

## Step 3: choose a recovery path

### A. Newest snapshot is valid, corruption is in a later segment

1. Copy the affected segment aside.
2. Remove or rename only the corrupt segment and every later segment.
3. Start the coordinator. Recovery loads the newest valid snapshot and
   replays the remaining earlier segments.

Accepted tasks whose only record was in the removed segment are lost.
Record their IDs from the backup before deleting anything if you need
to notify submitters.

### B. Newest snapshot is corrupt, an older snapshot is valid

1. Move the newest `*.snap.*` aside.
2. Start the coordinator. Recovery falls back to the previous snapshot
   and replays segments after its LSN.
3. Tasks submitted after the older snapshot may be replayed; idempotent
   tasks are safe, non-idempotent tasks may produce `TASK_UNKNOWN`.

### C. Both WAL and snapshots are corrupt

Restore the newest verified backup:

```bash
idrctl restore --backup /backup/idr-YYYY-MM-DD --wal /var/lib/idr/idr.wal
idrctl verify --wal /var/lib/idr/idr.wal
systemctl start idr-coordinator
```

This loses every task accepted after the backup. Record the gap in the
incident notes.

### D. No backup exists

The durable history is gone. Move the whole WAL set aside, start with an
empty `IDR_WAL_PATH`, and treat all accepted-but-unreported tasks as
lost. Do not reuse task IDs for cleanup; old IDs may still be in client
retry loops.

## Step 4: verify

```bash
curl -fsS http://127.0.0.1:8080/ready
idrctl status
idrctl workers
idrctl tasks
```

Submit one known-safe task and query it:

```bash
idrctl tasks
```

## Step 5: prevent recurrence

- Check disk health (`smartctl -a`, kernel log for I/O errors).
- Confirm the filesystem is not full; see `disk-full.md`.
- Confirm `IDR_TEST_WAL_NO_SYNC` is not set in production.
- Keep at least two verified backups and test restores quarterly.

## Notes on guarantees

- `SUBMIT_ACK` means the submit record was fsynced. A task whose submit
  record is lost was never acknowledged as durable.
- `TASK_UNKNOWN` is the correct outcome when the coordinator cannot
  prove whether a non-idempotent command ran. Do not silently retry
  those tasks; investigate their side effects first.

## Escalation

Preserve the copied directory and the coordinator log. Include the
first error event, the manifest, and the `idrctl verify` output in the
incident report.
