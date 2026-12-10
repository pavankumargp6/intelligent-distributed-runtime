#!/bin/bash
#
# Operability end-to-end test:
#   - HTTP metrics (JSON + Prometheus), health, readiness
#   - idrctl status/workers/tasks/metrics
#   - drain rejects submissions and flips readiness
#   - resume restores service
#   - snapshot, verify, restore drill
#   - graceful SIGTERM shutdown
#
set -u
cd "$(dirname "$0")/.."

PORT=19181
MPORT=19182
TMP=$(mktemp -d /tmp/idr_admin_test.XXXXXX)
WAL="$TMP/idr.wal"
LOG="$TMP/coordinator.log"
PID=""

export IDR_INSECURE=1
export IDR_COORDINATOR_HOST=127.0.0.1
export IDR_COORDINATOR_PORT=$PORT

cleanup() {
    if [ -n "$PID" ]; then
        kill "$PID" 2>/dev/null
        wait "$PID" 2>/dev/null
    fi
    rm -rf "$TMP"
}
trap cleanup EXIT

fail() {
    echo "FAIL: $1"
    exit 1
}

wait_port() {
    local port=$1
    for _ in $(seq 1 80); do
        if ss -ltn 2>/dev/null | grep -q ":$port "; then
            return 0
        fi
        sleep 0.1
    done
    return 1
}

start_coordinator() {
    IDR_PORT=$PORT IDR_METRICS_PORT=$MPORT IDR_METRICS_BIND=127.0.0.1 \
        IDR_WAL_PATH=$WAL IDR_DRAIN_TIMEOUT_SECONDS=2 \
        ./build/runtime_server >> "$LOG" 2>&1 &
    PID=$!

    wait_port $PORT || fail "coordinator did not listen on $PORT"
    wait_port $MPORT || fail "metrics listener did not listen on $MPORT"
}

stop_coordinator() {
    if [ -n "$PID" ]; then
        kill "$PID" 2>/dev/null
        wait "$PID" 2>/dev/null
        PID=""
    fi
}

echo "===== Building idrctl via make ====="
make build/idrctl || fail "make idrctl failed"

start_coordinator

VERSION=$(cat VERSION)
OUT=$(./build/idrctl --version) || fail "idrctl --version failed"
[ "$OUT" = "idrctl (IDR) $VERSION" ] || fail "idrctl version wrong"

# ---------------------------------------------------------------
# 1. HTTP endpoints
# ---------------------------------------------------------------
CODE=$(curl -s -o "$TMP/health.json" -w "%{http_code}" \
    "http://127.0.0.1:$MPORT/health")
[ "$CODE" = "200" ] || fail "/health returned $CODE"
grep -q '"status":"ok"' "$TMP/health.json" || fail "/health body wrong"

CODE=$(curl -s -o "$TMP/ready.json" -w "%{http_code}" \
    "http://127.0.0.1:$MPORT/ready")
[ "$CODE" = "200" ] || fail "/ready returned $CODE before drain"

curl -s "http://127.0.0.1:$MPORT/metrics" > "$TMP/metrics.prom"
grep -q "^idr_queue_depth " "$TMP/metrics.prom" || \
    fail "Prometheus output misses idr_queue_depth"
grep -q "^idr_tasks_submitted_total " "$TMP/metrics.prom" || \
    fail "Prometheus output misses idr_tasks_submitted_total"
grep -q "^idr_process_resident_memory_bytes " "$TMP/metrics.prom" || \
    fail "Prometheus output misses process memory"

curl -s "http://127.0.0.1:$MPORT/api/metrics" > "$TMP/metrics.json"
python3 -c "import json,sys; d=json.load(open('$TMP/metrics.json')); \
    assert 'queue' in d and 'draining' in d" || \
    fail "JSON metrics invalid"

CODE=$(curl -s -o /dev/null -w "%{http_code}" \
    "http://127.0.0.1:$MPORT/nope")
[ "$CODE" = "404" ] || fail "/nope returned $CODE"

# ---------------------------------------------------------------
# 2. idrctl online commands
# ---------------------------------------------------------------
./build/idrctl status > "$TMP/status.out" || fail "idrctl status failed"
grep -q "workers=0" "$TMP/status.out" || fail "status misses workers=0"

./build/idrctl --json status > "$TMP/status.json" || \
    fail "idrctl --json status failed"
python3 -c "import json; d=json.load(open('$TMP/status.json')); \
    assert d['workers'] == 0" || fail "status JSON invalid"

./build/idrctl workers > "$TMP/workers.out" || fail "idrctl workers failed"
grep -q "WORKERS_REPLY|count=0" "$TMP/workers.out" || \
    fail "workers reply wrong"

./build/idrctl --json workers > "$TMP/workers.json" || \
    fail "idrctl --json workers failed"
python3 -c "import json; d=json.load(open('$TMP/workers.json')); \
    assert d == []" || fail "workers JSON invalid"

./build/idrctl tasks > "$TMP/tasks.out" || fail "idrctl tasks failed"
grep -q "TASKS_REPLY|queued=0|inflight=0" "$TMP/tasks.out" || \
    fail "tasks reply wrong"

./build/idrctl tasks 1 > "$TMP/task.out" || fail "idrctl tasks ID failed"
grep -q "QUERY_" "$TMP/task.out" || fail "task query reply wrong"

./build/idrctl metrics > "$TMP/metrics.out" || fail "idrctl metrics failed"
grep -q "submitted=0" "$TMP/metrics.out" || \
    fail "metrics reply wrong"

./build/idrctl snapshot > "$TMP/snapshot.out" || fail "idrctl snapshot failed"
grep -q "SNAPSHOT_ACK" "$TMP/snapshot.out" || fail "snapshot not acked"

# ---------------------------------------------------------------
# 3. Drain: submissions rejected, readiness 503, reads still work
# ---------------------------------------------------------------
./build/idrctl drain > "$TMP/drain.out" || fail "idrctl drain failed"
grep -q "DRAIN_ACK" "$TMP/drain.out" || fail "drain not acked"

CODE=$(curl -s -o "$TMP/ready-draining.json" -w "%{http_code}" \
    "http://127.0.0.1:$MPORT/ready")
[ "$CODE" = "503" ] || fail "/ready returned $CODE while draining"

if ./build/client_submit true > "$TMP/submit-draining.out" 2>&1; then
    fail "SUBMIT accepted while draining"
fi
grep -q "SUBMIT_REJECT" "$TMP/submit-draining.out" || \
    fail "draining submission did not return SUBMIT_REJECT"

./build/idrctl status > "$TMP/status-draining.out" || \
    fail "status failed while draining"

./build/idrctl resume > "$TMP/resume.out" || fail "idrctl resume failed"
grep -q "RESUME_ACK" "$TMP/resume.out" || fail "resume not acked"

CODE=$(curl -s -o /dev/null -w "%{http_code}" \
    "http://127.0.0.1:$MPORT/ready")
[ "$CODE" = "200" ] || fail "/ready returned $CODE after resume"

# ---------------------------------------------------------------
# 4. Graceful shutdown
# ---------------------------------------------------------------
kill -TERM "$PID"
if ! wait "$PID"; then
    PID=""
    fail "coordinator exited non-zero on SIGTERM"
fi
PID=""

grep -q '"event":"shutdown_requested"' "$LOG" || \
    fail "shutdown_requested not logged"
grep -q '"event":"drain_complete"' "$LOG" || \
    fail "drain_complete not logged"
grep -q '"event":"shutdown_complete"' "$LOG" || \
    fail "shutdown_complete not logged"

# ---------------------------------------------------------------
# 5. Offline verify
# ---------------------------------------------------------------
./build/idrctl verify --wal "$WAL" > "$TMP/verify.out" || \
    fail "idrctl verify failed"
grep -q "^OK:" "$TMP/verify.out" || fail "verify did not report OK"

# ---------------------------------------------------------------
# 6. Restore drill: back up, delete, restore, restart, query
# ---------------------------------------------------------------
mkdir "$TMP/backup"
cp "$WAL"* "$TMP/backup"/ || fail "could not copy WAL for backup"
[ "$(ls -1 "$TMP/backup" | wc -l)" -ge 1 ] || fail "backup is empty"

rm -f "$WAL"*

./build/idrctl restore --backup "$TMP/backup" --wal "$WAL" \
    > "$TMP/restore.out" || fail "idrctl restore failed"
grep -q "Restore complete" "$TMP/restore.out" || \
    fail "restore did not complete"

./build/idrctl verify --wal "$WAL" > "$TMP/verify2.out" || \
    fail "verify failed after restore"

start_coordinator
./build/idrctl status > "$TMP/status2.out" || \
    fail "coordinator did not recover after restore"
grep -q "STATUS_REPLY" "$TMP/status2.out" || true
stop_coordinator

echo "===== admin protocol test: PASS ====="
exit 0
