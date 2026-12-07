#!/bin/bash
#
# Reproducible Phase 3 benchmark.
#
# Starts an insecure loopback coordinator with an isolated WAL in a
# temporary directory, runs the benchmark harness, and cleans up.
#
# Usage: tests/bench_phase3.sh [requests] [clients]
#
# The coordinator binds 127.0.0.1:IDR_BENCH_PORT (default 7791) and
# never touches the repository's WAL. Results are printed by the
# harness; the coordinator log stays in the temp directory on failure.

set -u

REQUESTS="${1:-20000}"
CLIENTS="${2:-8}"
PORT="${IDR_BENCH_PORT:-7791}"
WORKDIR="$(mktemp -d /tmp/idr_bench.XXXXXX)"

export IDR_INSECURE=1
export IDR_PORT="$PORT"
export IDR_COORDINATOR_PORT="$PORT"
export IDR_WAL_PATH="$WORKDIR/wal.log"
export IDR_TASK_QUEUE_CAPACITY=200000
export IDR_RESULT_RETENTION=200000
export IDR_SNAPSHOT_EVERY=1000000

cd "$(dirname "$0")/.."

SRV_PID=""

cleanup() {
    if [ -n "$SRV_PID" ]; then
        kill "$SRV_PID" 2>/dev/null
        wait "$SRV_PID" 2>/dev/null
    fi
    if [ "${IDR_BENCH_KEEP:-0}" = "1" ]; then
        echo "Benchmark artifacts kept in $WORKDIR"
    else
        rm -rf "$WORKDIR"
    fi
}
trap cleanup EXIT

if ss -ltn 2>/dev/null | grep -q ":$PORT "; then
    echo "FAIL: port $PORT already in use."
    exit 1
fi

./build/runtime_server > "$WORKDIR/coordinator.log" 2>&1 &
SRV_PID=$!

for i in $(seq 1 40); do
    ss -ltn 2>/dev/null | grep -q ":$PORT " && break
    kill -0 "$SRV_PID" 2>/dev/null || {
        echo "FAIL: coordinator exited during startup"
        cat "$WORKDIR/coordinator.log"
        exit 1
    }
    sleep 0.25
done

if ! ss -ltn 2>/dev/null | grep -q ":$PORT "; then
    echo "FAIL: coordinator is not listening on port $PORT"
    cat "$WORKDIR/coordinator.log"
    exit 1
fi

./build/benchmark_phase3 "$REQUESTS" "$CLIENTS"
RC=$?

if [ "$RC" -ne 0 ]; then
    echo
    echo "===== Coordinator log tail ====="
    tail -50 "$WORKDIR/coordinator.log"
fi

exit "$RC"
