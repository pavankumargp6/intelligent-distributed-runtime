#!/bin/bash
# Verify document constant consistency between config and code

set -euo pipefail

echo "=== Verifying document constants ==="

# Define expected constants from documentation
EXPECTED_QUEUE_DEPTH=512
EXPECTED_INFLIGHT=64
EXPECTED_COMPLETED=64
EXPECTED_RETENTION=100000
EXPECTED_POOL_CAPACITY=64

# Extract actual values from runtime_limits.c
QUEUE_DEPTH=$(grep 'IDR_TASK_QUEUE_CAPACITY' src/runtime_limits.c | head -1 | grep -o '[0-9]\+' | head -1)
INFLIGHT=$(grep 'IDR_INFLIGHT_CAPACITY' src/runtime_limits.c | head -1 | grep -o '[0-9]\+' | head -1)
COMPLETED=$(grep 'IDR_COMPLETED_CAPACITY' src/runtime_limits.c | head -1 | grep -o '[0-9]\+' | head -1)
RETENTION=$(grep 'IDR_RESULT_RETENTION' src/runtime_limits.c | head -1 | grep -o '[0-9]\+' | head -1)
POOL_CAPACITY=$(grep 'IDR_CONNECTION_POOL_CAPACITY' src/runtime_limits.c | head -1 | grep -o '[0-9]\+' | head -1)

echo "Queue depth: expected $EXPECTED_QUEUE_DEPTH, actual $QUEUE_DEPTH"
[[ "$QUEUE_DEPTH" -eq "$EXPECTED_QUEUE_DEPTH" ]] || { echo "ERROR: Queue depth mismatch!"; exit 1; }

echo "In-flight capacity: expected $EXPECTED_INFLIGHT, actual $INFLIGHT"
[[ "$INFLIGHT" -eq "$EXPECTED_INFLIGHT" ]] || { echo "ERROR: In-flight capacity mismatch!"; exit 1; }

echo "Completed capacity: expected $EXPECTED_COMPLETED, actual $COMPLETED"
[[ "$COMPLETED" -eq "$EXPECTED_COMPLETED" ]] || { echo "ERROR: Completed capacity mismatch!"; exit 1; }

echo "Retention: expected $EXPECTED_RETENTION, actual $RETENTION"
[[ "$RETENTION" -eq "$EXPECTED_RETENTION" ]] || { echo "ERROR: Retention capacity mismatch!"; exit 1; }

echo "Connection pool capacity: expected $EXPECTED_POOL_CAPACITY, actual $POOL_CAPACITY"
[[ "$POOL_CAPACITY" -eq "$EXPECTED_POOL_CAPACITY" ]] || { echo "ERROR: Pool capacity mismatch!"; exit 1; }

echo "=== All document constants verified ==="