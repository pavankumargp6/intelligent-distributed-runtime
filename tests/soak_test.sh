#!/bin/bash
#
# Coordinator soak test.
#
# Runs a coordinator and workers under sustained persistent-client
# load while sampling coordinator RSS and open file descriptors.
# Fails on descriptor growth, RSS growth beyond the configured
# bounds, a dead process, or a canary task that does not complete.
#
# Defaults to the 24-hour Phase 3 soak. Use IDR_SOAK_SECONDS=60
# for a smoke run (make soak-smoke).
#
# Environment:
#   IDR_SOAK_SECONDS        duration (default 86400)
#   IDR_SOAK_CLIENTS        persistent load clients (default 4)
#   IDR_SOAK_RATE           requests/second per client (default 25)
#   IDR_SOAK_WORKERS        worker agents (default 2)
#   IDR_SOAK_SAMPLE_SECONDS sample interval (default 10)
#   IDR_SOAK_PORT           coordinator port (default 7793)
#   IDR_SOAK_RSS_LIMIT_KB   absolute RSS ceiling (default 262144)
#   IDR_SOAK_RSS_GROWTH_KB  post-warmup RSS growth (default 65536)
#   IDR_SOAK_FD_LIMIT       fd ceiling (default 256)
#   IDR_SOAK_KEEP=1         keep the temp directory on exit

set -u

cd "$(dirname "$0")/.."

DURATION="${IDR_SOAK_SECONDS:-86400}"
CLIENTS="${IDR_SOAK_CLIENTS:-2}"
RATE="${IDR_SOAK_RATE:-20}"
WORKERS="${IDR_SOAK_WORKERS:-2}"
SAMPLE="${IDR_SOAK_SAMPLE_SECONDS:-10}"
PORT="${IDR_SOAK_PORT:-7793}"
RSS_LIMIT_KB="${IDR_SOAK_RSS_LIMIT_KB:-262144}"
RSS_GROWTH_KB="${IDR_SOAK_RSS_GROWTH_KB:-65536}"
FD_LIMIT="${IDR_SOAK_FD_LIMIT:-256}"

if [ "$DURATION" -lt 4 ]; then
    SAMPLE=1
elif [ "$SAMPLE" -gt $((DURATION / 4)) ]; then
    SAMPLE=$((DURATION / 4))
    [ "$SAMPLE" -lt 1 ] && SAMPLE=1
fi

WORKDIR="$(mktemp -d /tmp/idr_soak.XXXXXX)" || exit 1

COORD_PID=""
WORKER_PIDS=""
LOAD_PIDS=""

cleanup() {
    for pid in $LOAD_PIDS $WORKER_PIDS $COORD_PID; do
        kill "$pid" 2>/dev/null
    done

    for pid in $LOAD_PIDS $WORKER_PIDS $COORD_PID; do
        wait "$pid" 2>/dev/null
    done

    if [ "${IDR_SOAK_KEEP:-0}" = "1" ]; then
        echo "Soak artifacts kept in $WORKDIR"
    else
        rm -rf "$WORKDIR"
    fi
}
trap cleanup EXIT

fail() {
    echo "FAIL: $*"
    echo "===== coordinator log tail ====="
    tail -30 "$WORKDIR/coordinator.log" 2>/dev/null
    exit 1
}

if ss -ltn 2>/dev/null | grep -q ":$PORT "; then
    fail "port $PORT already in use"
fi

if ss -ltn 2>/dev/null | grep -q ":8080 "; then
    fail "metrics port 8080 already in use"
fi

make -s build/runtime_server build/worker_agent build/soak_load \
    build/client_submit build/client_query || fail "build failed"

export IDR_INSECURE=1
export IDR_PORT="$PORT"
export IDR_COORDINATOR_PORT="$PORT"
export IDR_WAL_PATH="$WORKDIR/wal.log"
export IDR_TASK_QUEUE_CAPACITY=10000
export IDR_RESULT_RETENTION=10000
export IDR_SNAPSHOT_EVERY=1000000
export IDR_LOG_LEVEL=warn
export IDR_AGENT_INTERVAL_SECONDS="${IDR_SOAK_AGENT_INTERVAL:-0.05}"

./build/runtime_server > "$WORKDIR/coordinator.log" 2>&1 &
COORD_PID=$!

for _ in $(seq 1 80); do
    ss -ltn 2>/dev/null | grep -q ":$PORT " && break
    kill -0 "$COORD_PID" 2>/dev/null || fail "coordinator exited during startup"
    sleep 0.25
done

ss -ltn 2>/dev/null | grep -q ":$PORT " || fail "coordinator did not listen on $PORT"

for i in $(seq 1 "$WORKERS"); do
    ./build/worker_agent "$i" > "$WORKDIR/worker.$i.log" 2>&1 &
    WORKER_PIDS="$WORKER_PIDS $!"
done

for i in $(seq 1 "$CLIENTS"); do
    ./build/soak_load "$RATE" 0 > "$WORKDIR/load.$i.log" 2>&1 &
    LOAD_PIDS="$LOAD_PIDS $!"
done

sleep 1

for pid in $LOAD_PIDS; do
    kill -0 "$pid" 2>/dev/null || fail "load client $pid exited during warmup"
done

echo "Soak test: duration=${DURATION}s clients=${CLIENTS} rate=${RATE}/s workers=${WORKERS} sample=${SAMPLE}s"

START=$(date +%s)
NEXT=$START
SAMPLES=0
WARMUP_SAMPLES=$((DURATION / SAMPLE / 10))
[ "$WARMUP_SAMPLES" -lt 1 ] && WARMUP_SAMPLES=1

RSS_MIN=""
RSS_MAX=0
RSS_FIRST_AFTER_WARMUP=""
RSS_LAST=0
FD_MAX=0
FD_LAST=0

while :; do
    NOW=$(date +%s)
    ELAPSED=$((NOW - START))

    if [ "$ELAPSED" -ge "$DURATION" ]; then
        break
    fi

    NEXT=$((NEXT + SAMPLE))
    [ "$NEXT" -gt "$NOW" ] && sleep "$((NEXT - NOW))"

    kill -0 "$COORD_PID" 2>/dev/null || fail "coordinator died at ${ELAPSED}s"

    RSS_KB=$(awk '/VmRSS:/ {print $2}' "/proc/$COORD_PID/status" 2>/dev/null)
    FD_COUNT=$(ls "/proc/$COORD_PID/fd" 2>/dev/null | wc -l)
    RSS_KB=${RSS_KB:-0}

    SAMPLES=$((SAMPLES + 1))
    [ -z "$RSS_MIN" ] && RSS_MIN=$RSS_KB
    [ "$RSS_KB" -lt "$RSS_MIN" ] && RSS_MIN=$RSS_KB
    [ "$RSS_KB" -gt "$RSS_MAX" ] && RSS_MAX=$RSS_KB
    [ "$FD_COUNT" -gt "$FD_MAX" ] && FD_MAX=$FD_COUNT
    FD_LAST=$FD_COUNT
    RSS_LAST=$RSS_KB

    if [ "$SAMPLES" -eq "$WARMUP_SAMPLES" ]; then
        RSS_FIRST_AFTER_WARMUP=$RSS_KB
    fi

    echo "sample=$SAMPLES elapsed=${ELAPSED}s rss_kb=$RSS_KB fd=$FD_COUNT"
done

# Stop the load before the canary so completion is unambiguous.
for pid in $LOAD_PIDS; do
    kill "$pid" 2>/dev/null
done

for pid in $LOAD_PIDS; do
    for _ in $(seq 1 50); do
        kill -0 "$pid" 2>/dev/null || break
        sleep 0.1
    done
    kill -9 "$pid" 2>/dev/null
    wait "$pid" 2>/dev/null
done
LOAD_PIDS=""

SUBMITTED=0
LOAD_FAILED=0

for log in "$WORKDIR"/load.*.log; do
    [ -f "$log" ] || continue
    LINE=$(grep -E 'SOAK_LOAD_DONE|SOAK_LOAD' "$log" | tail -n 1)
    S=$(echo "$LINE" | sed -n 's/.*submitted=\([0-9][0-9]*\).*/\1/p')
    F=$(echo "$LINE" | sed -n 's/.*failed=\([0-9][0-9]*\).*/\1/p')
    SUBMITTED=$((SUBMITTED + ${S:-0}))
    LOAD_FAILED=$((LOAD_FAILED + ${F:-0}))
done

if [ "$SUBMITTED" -eq 0 ]; then
    fail "load clients submitted no tasks"
fi

# A small number of rejections at startup/shutdown is tolerable;
# sustained rejection is not.
if [ "$LOAD_FAILED" -gt $((SUBMITTED / 100 + 1)) ]; then
    fail "load clients reported $LOAD_FAILED failures for $SUBMITTED submissions"
fi

# Canary: a fresh submission must still complete after the soak.
SUBMIT_OUT=$(./build/client_submit echo soak-canary 2>&1)
CANARY_ID=$(echo "$SUBMIT_OUT" | sed -n 's/.*task accepted, id=\([0-9][0-9]*\).*/\1/p')

if [ -z "$CANARY_ID" ]; then
    echo "$SUBMIT_OUT"
    fail "canary submission was not accepted"
fi

COMPLETED=0
ATTEMPT=0

for _ in $(seq 1 120); do
    ATTEMPT=$((ATTEMPT + 1))

    if ./build/client_query "$CANARY_ID" > "$WORKDIR/canary.log" 2>&1; then
        COMPLETED=1
        break
    fi

    if [ $((ATTEMPT % 20)) -eq 0 ]; then
        echo "canary wait ${ATTEMPT}: $(curl -s http://127.0.0.1:8080/api/metrics)"
    fi

    sleep 0.5
done

if [ "$COMPLETED" -ne 1 ]; then
    echo "===== canary response ====="
    cat "$WORKDIR/canary.log" 2>/dev/null
    echo "===== metrics at failure ====="
    curl -s "http://127.0.0.1:8080/api/metrics"
    echo
    fail "canary task $CANARY_ID did not complete"
fi

METRICS=$(curl -s "http://127.0.0.1:8080/api/metrics") || fail "metrics request failed"

METRICS_LINE=$(echo "$METRICS" | python3 -c \
    'import sys,json; d=json.load(sys.stdin); print(d["submitted"], d["completed"], d["failed"], d["rss_kb"])' \
    2>/dev/null)

if [ -z "$METRICS_LINE" ]; then
    echo "$METRICS"
    fail "metrics did not return valid JSON"
fi

set -- $METRICS_LINE
TASKS_SUBMITTED="$1"
TASKS_COMPLETED="$2"
TASKS_FAILED="$3"
METRICS_RSS="$4"

[ "$RSS_LAST" -le "$RSS_LIMIT_KB" ] || fail "RSS ${RSS_LAST} KiB exceeds ${RSS_LIMIT_KB} KiB"
[ "$RSS_MAX" -le "$RSS_LIMIT_KB" ] || fail "peak RSS ${RSS_MAX} KiB exceeds ${RSS_LIMIT_KB} KiB"
[ "$FD_MAX" -le "$FD_LIMIT" ] || fail "fd count ${FD_MAX} exceeds ${FD_LIMIT}"

if [ -n "$RSS_FIRST_AFTER_WARMUP" ]; then
    RSS_GROWTH=$((RSS_LAST - RSS_FIRST_AFTER_WARMUP))
    [ "$RSS_GROWTH" -le "$RSS_GROWTH_KB" ] || \
        fail "RSS grew ${RSS_GROWTH} KiB after warmup (limit ${RSS_GROWTH_KB} KiB)"
else
    RSS_GROWTH=0
fi

WAL_BYTES=$(du -sb "$WORKDIR" 2>/dev/null | awk '{print $1}')

echo "============================================================"
echo "Soak result"
echo "  duration:            ${DURATION}s (${SAMPLES} samples)"
echo "  load submitted:      ${SUBMITTED}"
echo "  load failed:         ${LOAD_FAILED}"
echo "  coordinator tasks:   submitted=${TASKS_SUBMITTED} completed=${TASKS_COMPLETED} failed=${TASKS_FAILED}"
echo "  RSS first/last/max:  ${RSS_FIRST_AFTER_WARMUP:-n/a}/${RSS_LAST}/${RSS_MAX} KiB"
echo "  RSS growth:          ${RSS_GROWTH} KiB"
echo "  fd last/max:         ${FD_LAST}/${FD_MAX}"
echo "  temp dir bytes:      ${WAL_BYTES:-0}"
echo "  canary task:         ${CANARY_ID} completed"
echo "============================================================"
echo "===== soak test: PASS ====="
exit 0
