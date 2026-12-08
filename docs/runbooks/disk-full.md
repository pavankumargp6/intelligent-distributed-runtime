# Runbook: Disk Full

## Symptoms

- `SUBMIT` replies become `SUBMIT_REJECT` and the coordinator log shows
  `wal_append_write_failed`, `wal_batch_write_failed`, or
  `wal_append_fsync_failed`.
- The coordinator refuses to start after a restart with
  `wal_disk_low` ("IDR_MIN_FREE_BYTES").
- `df -h` on the WAL filesystem shows little or no free space.
- `/metrics` shows `idr_tasks_submitted_total` flattening while clients
  retry.

## Immediate actions

1. Stop new load. Clients should back off; draining rejects new work
   but does not create space.

   ```bash
   idrctl drain
   ```

2. Find the filesystem and the space consumer:

   ```bash
   df -h /var/lib/idr
   du -sh /var/lib/idr/* | sort -h
   journalctl -u idr-coordinator --since "1 hour ago" | tail -50
   ```

3. If logs are the consumer, rotate them (`logrotate` or
   `journalctl --vacuum-size=`). If core dumps or old backups are on the
   same filesystem, move them to another disk.

4. Never delete `*.seg.*`, `*.snap.*`, `<base>`, or `<base>.manifest`
   by hand while the coordinator is running. They are the only copy of
   accepted work until a snapshot and backup complete.

## Recover space safely

When the coordinator is stopped:

```bash
idrctl verify --wal /var/lib/idr/idr.wal
```

If the WAL is valid, take a backup first, then let the coordinator
compact:

```bash
mkdir -p /backup/idr-emergency
cp /var/lib/idr/idr.wal* /backup/idr-emergency/
systemctl start idr-coordinator
curl -fsS http://127.0.0.1:8080/ready
idrctl snapshot
```

`snapshot` rotates the segment, writes a snapshot, and truncates
segments fully covered by the previous snapshot. Confirm the size
dropped:

```bash
du -sh /var/lib/idr/idr.wal*
```

## If the coordinator cannot start

1. Free space outside the WAL directory (logs, packages, containers).
2. Retry startup. The WAL needs room for at least one segment plus the
   next snapshot.
3. If space cannot be freed, restore the newest verified backup to a
   larger filesystem and point `IDR_WAL_PATH` at it. See
   `docs/runbooks/backup-restore.md`.

## Preventive settings

- `IDR_SEGMENT_BYTES` controls segment size (default 4 MiB).
- `IDR_SNAPSHOT_EVERY` and `IDR_SNAPSHOT_SECONDS` bound WAL growth
  (defaults 10,000 records or 300 seconds).
- `IDR_MIN_FREE_BYTES` (default 16 MiB) makes startup fail early rather
  than mid-write.
- Alert on `predict_linear(node_filesystem_avail_bytes[1h], 86400) < 0`
  or an equivalent free-space forecast.

## Verification

```bash
idrctl status
idrctl tasks
curl -fsS http://127.0.0.1:8080/ready
```

Draining is process state, not persisted. If you restarted the
coordinator, it comes back accepting submissions; use `idrctl drain` or
`idrctl resume` explicitly.

## Escalation

If the WAL is corrupt after a disk-full event, treat it as data loss
until proven otherwise and follow `docs/runbooks/corruption.md`.
