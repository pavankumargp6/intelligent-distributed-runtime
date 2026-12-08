#!/bin/bash
#
# Configuration precedence and validation tests.
#
# Covers:
#   - config file loading (KEY=VALUE, comments, unknown keys)
#   - precedence: command line > environment > config file > default
#   - validation of integers, booleans, IPv4 addresses, log levels
#   - --help and --version
#
set -u
cd "$(dirname "$0")/.."

TMP=$(mktemp -d /tmp/idr_config_test.XXXXXX)
CONF="$TMP/idr.conf"
LOG="$TMP/coordinator.log"
PID=""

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
    for _ in $(seq 1 60); do
        if ss -ltn 2>/dev/null | grep -q ":$port "; then
            return 0
        fi
        sleep 0.1
    done
    return 1
}

stop_coordinator() {
    if [ -n "$PID" ]; then
        kill "$PID" 2>/dev/null
        wait "$PID" 2>/dev/null
        PID=""
    fi
}

# ---------------------------------------------------------------
# 1. --version and --help
# ---------------------------------------------------------------
VERSION=$(cat VERSION)
OUT=$(./build/runtime_server --version) || fail "--version exited non-zero"
[ "$OUT" = "runtime_server (IDR) $VERSION" ] || \
    fail "--version printed '$OUT'"

OUT=$(./build/runtime_server --help) || fail "--help exited non-zero"
echo "$OUT" | grep -q -- "--config PATH" || fail "--help misses --config"
echo "$OUT" | grep -q "Precedence" || fail "--help misses precedence"

# ---------------------------------------------------------------
# 2. Command line overrides the config file
# ---------------------------------------------------------------
CONF_PORT=19071
CLI_PORT=19072

cat > "$CONF" <<EOF
# IDR configuration file
IDR_PORT=$CONF_PORT
IDR_METRICS_PORT=0
IDR_INSECURE=1
IDR_WAL_PATH=$TMP/idr.wal
IDR_LOG_LEVEL=debug
IDR_NOT_A_SETTING=1
EOF

./build/runtime_server --config "$CONF" --port "$CLI_PORT" \
    --log-level info > "$LOG" 2>&1 &
PID=$!

wait_port "$CLI_PORT" || fail "coordinator did not listen on CLI port $CLI_PORT"
if ss -ltn 2>/dev/null | grep -q ":$CONF_PORT "; then
    fail "config-file port $CONF_PORT was used despite --port"
fi

grep -q '"event":"config_loaded"' "$LOG" || fail "config_loaded not logged"
grep -q '"level":"debug"' "$LOG" && fail "--log-level info did not win"

grep -q "unknown setting 'IDR_NOT_A_SETTING' ignored" "$LOG" || \
    fail "unknown setting warning missing"

stop_coordinator

# ---------------------------------------------------------------
# 3. Environment overrides the config file
# ---------------------------------------------------------------
rm -f "$LOG"

IDR_LOG_LEVEL=error ./build/runtime_server --config "$CONF" \
    --port "$CLI_PORT" > "$LOG" 2>&1 &
PID=$!

wait_port "$CLI_PORT" || fail "coordinator did not start with env log level"
grep -q '"level":"info"' "$LOG" && fail "IDR_LOG_LEVEL=error did not win"
grep -q '"level":"debug"' "$LOG" && fail "IDR_LOG_LEVEL=error did not win"

stop_coordinator

# ---------------------------------------------------------------
# 4. Invalid values are rejected
# ---------------------------------------------------------------
cat > "$CONF" <<EOF
IDR_PORT=99999
IDR_INSECURE=1
IDR_WAL_PATH=$TMP/idr.wal
EOF

if ./build/runtime_server --config "$CONF" --check-config \
    > "$TMP/out1" 2>&1; then
    fail "config with IDR_PORT=99999 reported OK"
fi
grep -q "IDR_PORT must be between" "$TMP/out1" || \
    fail "invalid port error message missing"

cat > "$CONF" <<EOF
IDR_PORT=19074
IDR_INSECURE=1
IDR_WAL_PATH=$TMP/idr.wal
EOF

OUT=$(./build/runtime_server --config "$CONF" --check-config) || \
    fail "valid config did not pass --check-config"
echo "$OUT" | grep -q "configuration OK" || \
    fail "--check-config did not report OK"

if ./build/runtime_server --port 0 > "$TMP/out2" 2>&1; then
    fail "CLI --port 0 started"
fi
grep -q "IDR_PORT must be between" "$TMP/out2" || \
    fail "invalid CLI port error message missing"

if ./build/runtime_server --set IDR_SECCOMP=maybe > "$TMP/out3" 2>&1; then
    fail "IDR_SECCOMP=maybe accepted"
fi
grep -q "IDR_SECCOMP must be 0 or 1" "$TMP/out3" || \
    fail "invalid boolean error message missing"

if ./build/runtime_server --bind not-an-ip > "$TMP/out4" 2>&1; then
    fail "invalid --bind accepted"
fi
grep -q "IDR_BIND_ADDR must be an IPv4 address" "$TMP/out4" || \
    fail "invalid IPv4 error message missing"

if ./build/runtime_server --set IDR_WHATEVER=1 > "$TMP/out5" 2>&1; then
    fail "unknown --set key accepted"
fi
grep -q "unknown setting 'IDR_WHATEVER'" "$TMP/out5" || \
    fail "unknown --set error message missing"

# A malformed line is a hard error.
cat > "$CONF" <<EOF
this is not a setting
EOF

if ./build/runtime_server --config "$CONF" > "$TMP/out6" 2>&1; then
    fail "malformed config file accepted"
fi
grep -q "expected KEY=VALUE" "$TMP/out6" || \
    fail "malformed line error message missing"

# A missing explicitly-requested file is a hard error.
if ./build/runtime_server --config "$TMP/does-not-exist.conf" \
    > "$TMP/out7" 2>&1; then
    fail "missing --config file accepted"
fi
grep -q "cannot open configuration file" "$TMP/out7" || \
    fail "missing config file error message missing"

# ---------------------------------------------------------------
# 5. The metrics listener must not collide with the task listener
# ---------------------------------------------------------------
if IDR_INSECURE=1 IDR_PORT=19073 IDR_METRICS_PORT=19073 \
    ./build/runtime_server > "$TMP/out8" 2>&1; then
    fail "same task and metrics port accepted"
fi
grep -q "IDR_METRICS_PORT must differ from IDR_PORT" "$TMP/out8" || \
    fail "port collision error message missing"

echo "===== config test: PASS ====="
exit 0
