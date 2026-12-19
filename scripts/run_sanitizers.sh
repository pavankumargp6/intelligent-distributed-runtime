#!/bin/bash
#
# Build and run unit tests plus an end-to-end smoke test under
# AddressSanitizer / UndefinedBehaviorSanitizer.
#
# Usage: scripts/run_sanitizers.sh [asan|ubsan]
#
#   asan  -fsanitize=address,undefined (default)
#   ubsan -fsanitize=undefined
#
# The sanitizer binaries are produced by `make asan` / `make ubsan`;
# the unit tests below are compiled directly so they are also
# instrumented. Any sanitizer report fails the run.
#
set -euo pipefail

cd "$(dirname "$0")/.."

MODE="${1:-asan}"
case "$MODE" in
    asan)  SAN="-fsanitize=address,undefined" ;;
    ubsan) SAN="-fsanitize=undefined" ;;
    *)
        echo "usage: $0 [asan|ubsan]" >&2
        exit 2
        ;;
esac

CC="${CC:-gcc}"
OUT="build/sanitizers-$MODE"
mkdir -p "$OUT"

# Leak checking is enabled by default: LSan reports any leaked allocation.
DETECT_LEAKS="${DETECT_LEAKS:-1}"
export ASAN_OPTIONS="detect_leaks=${DETECT_LEAKS}:halt_on_error=1:strict_string_checks=1"
export UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1"
export LSAN_OPTIONS="suppressions=/dev/null"

SAN_CFLAGS="-g -O1 -fno-omit-frame-pointer $SAN -fno-sanitize-recover=all -Wall -Wextra -Isrc"

build_run() {
    local name="$1"
    shift
    echo "===== sanitizer unit test: $name ($MODE) ====="
    "$CC" $SAN_CFLAGS "$@" -o "$OUT/$name"
    "$OUT/$name"
}

build_only() {
    local name="$1"
    shift
    echo "===== sanitizer build only: $name ($MODE) ====="
    "$CC" $SAN_CFLAGS "$@" -o "$OUT/$name"
}

build_run wal_test tests/wal_test.c src/wal.c src/log.c

# log_test takes a case name; run every case under the sanitizer.
echo "===== sanitizer unit test: log_test ($MODE) ====="
"$CC" $SAN_CFLAGS tests/log_test.c src/log.c -o "$OUT/log_test"
for case in default debug escaping correlation quiet; do
    "$OUT/log_test" "$case" >/dev/null
done
build_run sha256_test tests/sha256_test.c src/sha256.c
build_run hmac_test tests/hmac_test.c src/hmac.c src/sha256.c
build_run auth_test tests/auth_test.c src/auth.c src/hmac.c src/sha256.c
build_run auth_replay_test tests/auth_replay_test.c src/auth.c src/hmac.c src/sha256.c
build_run ha_protocol_test tests/ha_protocol_test.c src/ha_protocol.c
build_run connection_pool_test tests/connection_pool_test.c \
    src/connection_pool.c src/network_protocol.c src/runtime_endpoint.c \
    src/log.c src/runtime_limits.c src/sha256.c src/hmac.c src/auth.c \
    src/auth_config.c -pthread

# ha_config_test takes arguments; the shell wrapper already drives it
# without sanitizers. Build it here to prove it links under sanitizers.
build_only ha_config_test tests/ha_config_test.c src/ha_config.c src/log.c

if [ "$MODE" = "asan" ]; then
    make -s asan CC="$CC"
    BIN="build/asan"
else
    make -s ubsan CC="$CC"
    BIN="build/ubsan"
fi

echo "===== sanitizer end-to-end smoke test ($MODE) ====="

TMP="$(mktemp -d /tmp/idr_sanitizers.XXXXXX)"
PORT="${IDR_SAN_PORT:-7811}"
COORD_PID=""
WORKER_PID=""

cleanup() {
    if [ -n "$WORKER_PID" ] && kill -0 "$WORKER_PID" 2>/dev/null; then
        kill "$WORKER_PID" 2>/dev/null || true
        wait "$WORKER_PID" 2>/dev/null || true
    fi
    if [ -n "$COORD_PID" ] && kill -0 "$COORD_PID" 2>/dev/null; then
        kill -TERM "$COORD_PID" 2>/dev/null || true
        wait "$COORD_PID" 2>/dev/null || true
    fi
    rm -rf "$TMP"
}
trap cleanup EXIT

export IDR_INSECURE=1
export IDR_PORT="$PORT"
export IDR_COORDINATOR_PORT="$PORT"
export IDR_COORDINATOR_HOST="127.0.0.1"
export IDR_METRICS_PORT=0
export IDR_WAL_PATH="$TMP/wal.log"
export IDR_LOG_LEVEL=info

"$BIN/runtime_server" >"$TMP/coordinator.log" 2>&1 &
COORD_PID=$!

ready=0
for _ in $(seq 1 80); do
    if ss -ltn 2>/dev/null | grep -q ":$PORT "; then
        ready=1
        break
    fi
    if ! kill -0 "$COORD_PID" 2>/dev/null; then
        echo "FAIL: coordinator exited during startup" >&2
        cat "$TMP/coordinator.log" >&2
        exit 1
    fi
    sleep 0.25
done

if [ "$ready" -ne 1 ]; then
    echo "FAIL: coordinator did not listen on port $PORT" >&2
    cat "$TMP/coordinator.log" >&2
    exit 1
fi

"$BIN/worker_agent" 1 >"$TMP/worker.log" 2>&1 &
WORKER_PID=$!
sleep 1

"$BIN/client_submit" /bin/true >"$TMP/submit.log" 2>&1 || {
    echo "FAIL: client_submit failed" >&2
    cat "$TMP/submit.log" >&2
    cat "$TMP/coordinator.log" >&2
    exit 1
}

completed=0
for _ in $(seq 1 60); do
    if "$BIN/client_query" 1 >"$TMP/query.log" 2>&1; then
        completed=1
        break
    fi
    sleep 0.5
done

if [ "$completed" -ne 1 ]; then
    echo "FAIL: task did not produce a QUERY_RESULT" >&2
    cat "$TMP/query.log" >&2
    cat "$TMP/worker.log" >&2
    cat "$TMP/coordinator.log" >&2
    exit 1
fi

grep -q "QUERY_RESULT|" "$TMP/query.log"

echo "task result: $(cat "$TMP/query.log")"

kill -TERM "$COORD_PID"
if ! wait "$COORD_PID"; then
    echo "FAIL: coordinator did not exit cleanly on SIGTERM" >&2
    cat "$TMP/coordinator.log" >&2
    exit 1
fi
COORD_PID=""

if grep -Eq "AddressSanitizer|runtime error:|LeakSanitizer" \
    "$TMP/coordinator.log" "$TMP/worker.log"; then
    echo "FAIL: sanitizer report in coordinator or worker log" >&2
    grep -E "AddressSanitizer|runtime error:|LeakSanitizer" -A5 \
        "$TMP/coordinator.log" "$TMP/worker.log" >&2
    exit 1
fi

echo "PASS: $MODE sanitizer smoke test"
