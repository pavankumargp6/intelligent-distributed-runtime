# Runbook: Stuck Workers

## Symptoms

- `idrctl workers` shows a worker as `unavailable`, or shows
  `running` equal to `max` for a long time while the queue grows.
- `idrctl status` shows `inflight` that does not fall.
- The coordinator log has `workers_marked_unavailable`,
  `in_flight_task_reaped`, or `in_flight_task_reaped_incarnation`.
- Clients see long queue waits or `TASK_UNKNOWN`.

## How IDR decides a worker is stuck

- A worker is marked unavailable after `WORKER_HEARTBEAT_TIMEOUT`
  (10 seconds) without a heartbeat.
- A dispatched task that is not accepted within
  `DISPATCH_TIMEOUT_SECONDS` (15 seconds) is reconciled as abandoned.
- A task whose worker re-registers with a new incarnation is reaped
  with reason `worker_reincarnated`.
- Non-idempotent tasks become `TASK_UNKNOWN`; idempotent tasks may be
  requeued within their attempt limit. This is deliberate: the
  coordinator cannot prove whether the command ran.

## Step 1: observe

```bash
idrctl status
idrctl workers
idrctl tasks
journalctl -u idr-coordinator --since "15 min ago" | grep -E \
  'workers_marked_unavailable|in_flight|worker_registered|heartbeat'
```

Confirm whether the problem is one worker, all workers, or the
coordinator itself.

## Step 2: check the worker host

On the worker:

```bash
systemctl status idr-worker@1
journalctl -u idr-worker@1 --since "15 min ago"
ss -tnp | grep 5001
```

Common causes:

| Cause | Check | Fix |
|---|---|---|
| Worker process dead | `systemctl status` | restart the unit |
| Wrong secret | worker logs `REGISTER_REJECT` / auth failure | match `IDR_WORKER_SECRET` |
| Wrong coordinator address | `IDR_COORDINATOR_HOST`/`PORT` | correct and restart |
| Network partition or firewall | `ss`, `ping`, `nc -vz` | restore connectivity |
| Clock jump | `timedatectl` | enable NTP |
| Task executor wedged | worker log stops advancing | restart the worker; reaped tasks become UNKNOWN |
| Coordinator paused | `idrctl status` times out | inspect coordinator, see below |

## Step 3: recover

Restart the worker:

```bash
systemctl restart idr-worker@1
idrctl workers
```

The coordinator re-registers it and reaps tasks from the old
incarnation. Watch the queue drain:

```bash
watch -n 2 'idrctl status'
```

If tasks remain in-flight with no worker:

1. Identify affected IDs with `idrctl tasks`.
2. Do not resubmit non-idempotent tasks that may have run. Check their
   side effects first; the correct state is `TASK_UNKNOWN`.
3. For idempotent tasks, resubmit with the same idempotency flag if the
   client's retry budget allows.

If the coordinator itself is unresponsive:

```bash
systemctl status idr-coordinator
top -p $(pgrep runtime_server)
```

Check for a full disk (`disk-full.md`), a blocked WAL filesystem
(`dmesg`), or a long GC-like pause. A coordinator that must be killed
loses only work not yet fsynced; accepted tasks replay from the WAL.

## Step 4: verify

```bash
idrctl status
idrctl workers
idrctl tasks
curl -fsS http://127.0.0.1:8080/ready
```

Submit a trivial task:

```bash
echo "echo ok" | xargs ./build/client_submit
```

## Tuning

- `IDR_WORKER_MAX_TASKS` caps concurrent tasks per worker.
- `IDR_AGENT_INTERVAL_SECONDS` controls heartbeat cadence (default 1).
- `IDR_MAX_CONCURRENT_TASKS` caps client concurrency globally.
- Heartbeat and dispatch timeouts are compiled constants; changing them
  requires a rebuild.

## Escalation

Collect the coordinator log around the first missed heartbeat, the
worker log, `idrctl workers`, `idrctl tasks`, and the output of
`ss -tnp`. If a worker host rebooted, note the boot time; stale
in-flight entries are expected until the reaper runs.
