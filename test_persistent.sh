#!/bin/bash
set -e

cd /mnt/c/Users/pavan/AppData/Local/Temp/opencode/idr-review/phase3-phase

# Start server
IDR_INSECURE=1 IDR_PORT=7777 ./build/runtime_server > /tmp/server.log 2>&1 &
SERVER_PID=$!
echo "Server started with PID $SERVER_PID"
sleep 2

# Test persistent client
echo "=== Test 1: First submission ==="
IDR_INSECURE=1 IDR_COORDINATOR_PORT=7777 ./build/client_persistent_submit --persistent echo hello

sleep 1

echo "=== Test 2: Second submission (same connection) ==="
IDR_INSECURE=1 IDR_COORDINATOR_PORT=7777 ./build/client_persistent_submit --persistent echo world

sleep 1

# Kill server
kill $SERVER_PID
echo "Server stopped"

# Check server log for connection info
echo "=== Server log ==="
cat /tmp/server.log