#!/bin/bash
#
# HA configuration test.
#
# Tests that ha_config_init correctly parses and validates
# all HA-related environment variables.

set -u
cd "$(dirname "$0")/.."

BIN=/tmp/idr_ha_config_test

echo "===== Building ha_config_test ====="
gcc -Wall -Wextra -Isrc \
    tests/ha_config_test.c \
    src/ha_config.c src/log.c \
    -o "$BIN" || exit 1

echo "===== Test 1: HA disabled by default ====="
unset IDR_HA_ENABLED
unset IDR_HA_NODE_ID
unset IDR_HA_PEERS
"$BIN" 0 "" "" "disabled" || exit 1

echo "===== Test 2: HA enabled with valid config ====="
export IDR_HA_ENABLED=1
export IDR_HA_NODE_ID=1
export IDR_HA_PEERS="127.0.0.1:5002,127.0.0.1:5003"
export IDR_HA_PEER_PORT=5002
export IDR_HA_ELECTION_TIMEOUT_MS=2000
export IDR_HA_HEARTBEAT_INTERVAL_MS=500
export IDR_HA_REPLICATION_TIMEOUT_MS=1000
export IDR_HA_MAX_LOG_ENTRIES_PER_MSG=50
export IDR_HA_QUORUM=2
export IDR_HA_BIND_ADDR=127.0.0.1
"$BIN" 1 1 "127.0.0.1:5002,127.0.0.1:5003" "enabled" || exit 1

echo "===== Test 3: HA enabled but missing IDR_HA_PEERS ====="
export IDR_HA_ENABLED=1
export IDR_HA_NODE_ID=1
unset IDR_HA_PEERS
"$BIN" 0 0 "" "missing_peers" && echo "PASS: correctly rejects missing peers" || exit 1

echo "===== Test 4: HA enabled but invalid node_id ====="
export IDR_HA_ENABLED=1
export IDR_HA_NODE_ID=300
export IDR_HA_PEERS="127.0.0.1:5002,127.0.0.1:5003"
"$BIN" 0 0 "" "invalid_node_id" && echo "PASS: correctly rejects invalid node_id" || exit 1

echo "===== Test 5: HA enabled but invalid election timeout ====="
export IDR_HA_ENABLED=1
export IDR_HA_NODE_ID=1
export IDR_HA_PEERS="127.0.0.1:5002,127.0.0.1:5003"
export IDR_HA_ELECTION_TIMEOUT_MS=50
"$BIN" 0 0 "" "invalid_election_timeout" && echo "PASS: correctly rejects invalid election timeout" || exit 1

echo "===== Test 6: HA enabled but invalid heartbeat interval ====="
export IDR_HA_ENABLED=1
export IDR_HA_NODE_ID=1
export IDR_HA_PEERS="127.0.0.1:5002,127.0.0.1:5003"
export IDR_HA_ELECTION_TIMEOUT_MS=2000
export IDR_HA_HEARTBEAT_INTERVAL_MS=50
"$BIN" 0 0 "" "invalid_heartbeat" && echo "PASS: correctly rejects invalid heartbeat" || exit 1

echo "===== Test 7: HA enabled but invalid replication timeout ====="
export IDR_HA_ENABLED=1
export IDR_HA_NODE_ID=1
export IDR_HA_PEERS="127.0.0.1:5002,127.0.0.1:5003"
export IDR_HA_ELECTION_TIMEOUT_MS=2000
export IDR_HA_HEARTBEAT_INTERVAL_MS=500
export IDR_HA_REPLICATION_TIMEOUT_MS=50
"$BIN" 0 0 "" "invalid_replication_timeout" && echo "PASS: correctly rejects invalid replication timeout" || exit 1

echo "===== Test 8: HA enabled but invalid max entries ====="
export IDR_HA_ENABLED=1
export IDR_HA_NODE_ID=1
export IDR_HA_PEERS="127.0.0.1:5002,127.0.0.1:5003"
export IDR_HA_ELECTION_TIMEOUT_MS=2000
export IDR_HA_HEARTBEAT_INTERVAL_MS=500
export IDR_HA_REPLICATION_TIMEOUT_MS=1000
export IDR_HA_MAX_LOG_ENTRIES_PER_MSG=0
"$BIN" 0 0 "" "invalid_max_entries" && echo "PASS: correctly rejects invalid max entries" || exit 1

echo "===== Test 9: HA enabled but invalid quorum ====="
export IDR_HA_ENABLED=1
export IDR_HA_NODE_ID=1
export IDR_HA_PEERS="127.0.0.1:5002,127.0.0.1:5003"
export IDR_HA_ELECTION_TIMEOUT_MS=2000
export IDR_HA_HEARTBEAT_INTERVAL_MS=500
export IDR_HA_REPLICATION_TIMEOUT_MS=1000
export IDR_HA_MAX_LOG_ENTRIES_PER_MSG=50
export IDR_HA_QUORUM=6
"$BIN" 0 0 "" "invalid_quorum" && echo "PASS: correctly rejects invalid quorum" || exit 1

echo "===== Test 10: HA enabled with invalid bind address ====="
export IDR_HA_ENABLED=1
export IDR_HA_NODE_ID=1
export IDR_HA_PEERS="127.0.0.1:5002,127.0.0.1:5003"
export IDR_HA_ELECTION_TIMEOUT_MS=2000
export IDR_HA_HEARTBEAT_INTERVAL_MS=500
export IDR_HA_REPLICATION_TIMEOUT_MS=1000
export IDR_HA_MAX_LOG_ENTRIES_PER_MSG=50
export IDR_HA_QUORUM=2
export IDR_HA_BIND_ADDR=not-an-ip
"$BIN" 0 0 "" "invalid_bind" && echo "PASS: correctly rejects invalid bind" || exit 1

echo "===== Test 11: Boolean parsing (true/false/yes/no/1/0) ====="
export IDR_HA_ENABLED=true
export IDR_HA_NODE_ID=1
export IDR_HA_PEERS="127.0.0.1:5002"
export IDR_HA_BIND_ADDR=127.0.0.1
"$BIN" 1 1 "127.0.0.1:5002" "enabled_true" || exit 1

export IDR_HA_ENABLED=false
"$BIN" 0 0 "" "enabled_false" || exit 1

export IDR_HA_ENABLED=yes
"$BIN" 1 1 "127.0.0.1:5002" "enabled_yes" || exit 1

export IDR_HA_ENABLED=no
"$BIN" 0 0 "" "enabled_no" || exit 1

unset IDR_HA_ENABLED
export IDR_HA_NODE_ID=1
export IDR_HA_PEERS="127.0.0.1:5002"
export IDR_HA_BIND_ADDR=127.0.0.1
# Test that invalid boolean defaults to disabled (so HA is disabled, config succeeds)
IDR_HA_ENABLED=maybe "$BIN" 0 0 "" "enabled_maybe" || exit 1

echo "===== All HA config tests passed ====="
exit 0