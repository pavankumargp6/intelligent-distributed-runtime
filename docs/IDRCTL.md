# idrctl Reference

`idrctl` is the operator CLI. Online commands use the authenticated
client protocol and need the same client credentials as any other
client. Offline commands read or write the durable files directly and
must be run while the coordinator is stopped.

```text
idrctl [OPTIONS] COMMAND [ARGS]
```

## Connection settings

| Option | Environment | Default |
|---|---|---|
| `--host ADDR` | `IDR_COORDINATOR_HOST` | `127.0.0.1` |
| `--port N` | `IDR_COORDINATOR_PORT` | `5001` |

Authentication is resolved exactly as for other clients:

- secure mode (default): set `IDR_CLIENT_SECRET` and
  `IDR_WORKER_SECRET` (both are validated at startup), or point
  `IDR_CLIENT_CREDENTIALS_FILE` / `IDR_WORKER_CREDENTIALS_FILE` at
  credential files;
- insecure mode: `IDR_INSECURE=1`, loopback only.

## Online commands

### status

```bash
idrctl status
idrctl --json status
```

Prints worker counts, queue depth, in-flight count, and the delivered,
completed, failed, timed-out, and unknown counters. `--json` emits one
object.

### workers

```bash
idrctl workers
idrctl --json workers
```

One record per registered worker: ID, `active`/`unavailable`, running
tasks, the admission cap, and the current epoch. `--json` emits an
array.

### tasks

```bash
idrctl tasks          # queued and in-flight tasks
idrctl tasks 42       # one task by ID
```

`tasks` without an ID lists queued and in-flight task IDs with their
worker and accepted flag. With an ID it forwards `QUERY|42` and prints
`QUERY_PENDING`, `QUERY_RESULT`, `QUERY_EXPIRED`, or `QUERY_UNKNOWN`.

### metrics

```bash
idrctl metrics
idrctl --json metrics
```

Prints the protocol `METRICS_REPLY` counters. For dashboards use the
HTTP endpoint instead:

```bash
curl -s http://127.0.0.1:8080/metrics
curl -s http://127.0.0.1:8080/api/metrics
```

### drain

```bash
idrctl drain
```

Sets draining mode. New `SUBMIT` messages are rejected with
`SUBMIT_REJECT`; `/ready` returns 503; `STATUS`, `QUERY`, `TASKS`,
`WORKERS`, and `METRICS` keep working so the queue and in-flight table
can be watched. Draining does not stop workers or the coordinator.

### resume

```bash
idrctl resume
```

Clears draining mode and makes `/ready` return 200 again.

### snapshot

```bash
idrctl snapshot
```

Forces a WAL segment rotation, writes a snapshot covering every record
up to the boundary, updates the manifest, and truncates segments fully
covered by the previous snapshot. Reply: `SNAPSHOT_ACK|lsn=N`.

Run it before upgrades and before copying data for a backup.

## Offline commands

Both commands print a warning and expect the coordinator to be stopped.
Running them against a live WAL can observe a partially written record.

### verify

```bash
idrctl verify --wal /var/lib/idr/idr.wal
```

Scans every WAL segment in order with the same CRC32C validation used
by recovery. Prints record counts by type and the last LSN:

```text
Verifying WAL at /var/lib/idr/idr.wal (coordinator must be stopped)
OK: 1204 records (submit=301 dispatch=301 accept=299 result=303), last_lsn=1204
```

Exit code 0 means every record parsed and no sequence gaps were found.
Exit code 1 means corruption or an unreadable file; see
`docs/runbooks/corruption.md`.

`wal_foreach_record` truncates a torn **final** record to the last valid
one, exactly as startup recovery does. `verify` is therefore
diagnostic and can repair a torn tail; it never rewrites a record in
the middle of the log.

### restore

```bash
idrctl restore --backup /backup/idr-2026-12-08 --wal /var/lib/idr/idr.wal
idrctl restore ... --force    # replace existing files
```

Copies every file in `--backup` whose name is the WAL base name or
starts with `<base>.` into the directory containing `--wal`. That is
the manifest, `*.snap.*`, and `*.seg.*` files. Files are fsynced before
the command reports success.

Without `--force`, an existing destination file aborts the restore
before it is overwritten. With `--force`, files are replaced one at a
time; a failure leaves a partial restore, so re-run the command.

Verification after restore:

```bash
idrctl verify --wal /var/lib/idr/idr.wal
runtime_server --check-config
systemctl start idr-coordinator
idrctl status
```

### version

```bash
idrctl version
idrctl --version
```

## Exit codes

| Code | Meaning |
|---|---|
| 0 | command succeeded |
| 1 | connection, authentication, usage, validation, or corruption failure |

## Examples

Drain before maintenance, snapshot, then stop:

```bash
idrctl drain
idrctl status                 # wait for queue=0, inflight=0
idrctl snapshot
systemctl stop idr-coordinator
```

Nightly backup:

```bash
idrctl snapshot
systemctl stop idr-coordinator
mkdir -p /backup/idr-$(date +%F)
cp /var/lib/idr/idr.wal* /backup/idr-$(date +%F)/
idrctl verify --wal /var/lib/idr/idr.wal
systemctl start idr-coordinator
```

See `docs/runbooks/backup-restore.md` for the full drill.
