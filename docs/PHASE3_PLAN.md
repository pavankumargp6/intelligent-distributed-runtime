# Phase 3 Implementation Plan: Persistent Connections, Scale, and Benchmarks

## Target
Reduce TCP connections per task from ~50 to 1-4, achieving 3-10x throughput improvement.

## Key Changes

### 1. Persistent Client Connections (Days 1-4)

**Problem:** Current `client_submit` opens a new TCP connection for each request.

**Solution:** Create reusable client connections with connection pooling.

**Files to add:**
- `src/client_connection.h/c` - Connection management with `client_connect()`, `client_submit_request()`, `client_disconnect()`
- `tests/benchmark_connection.c` - Benchmark showing connection-per-request vs persistent

**Key APIs:**
```c
struct ClientConnection {
    int fd;
    int connected;
    const char *host;
    int port;
};

int client_connect(struct ClientConnection *conn, const char *host, int port);
int client_submit_request(struct ClientConnection *conn, const char *message, char *response);
void client_disconnect(struct ClientConnection *conn);
```

### 2. Connection Reuse in Coordinator (Days 4-7)

**Problem:** Coordinator processes one request/response pair per connection before closing.

**Solution:** Keep connections open for multiple request/response cycles.

**Changes needed in:**
- `src/runtime_server.c` - Accept loop needs to handle multiple requests per connection
- Add request ID tracking to match responses
- Add connection keep-alive with optional timeout

### 3. Worker Connection Pooling (Days 7-10)

**Problem:** Workers create new connections for heartbeat and TASK_REQUEST/TASK_RESULT.

**Solution:** Workers maintain a single persistent connection to the coordinator.

**Changes needed in:**
- `src/worker_agent.c` - Reuse connection across heartbeat cycles
- Add connection health checking with reconnect

### 4. Benchmark Harness (Days 10-14)

**Problem:** Current benchmark uses 1-second timer resolution and counts connections.

**Solution:** New benchmark with nanosecond timing, multiple runs, percentile reporting.

**Files:**
- `tests/benchmark_phase3.c` - Nanosecond-precision benchmark
- Add `make bench` target
- Add connection counting via `/proc/net/tcp` or `ss`

## Expected Improvement

| Metric | Current | Phase 3 Target |
|---|---|---|
| TCP connections per 1000 tasks | ~50,000 | ~4,000 (4x reduction via persistence) |
| End-to-end latency | ~17 ms | ~5-10 ms |
| Throughput | Baseline 1x | 3-10x |

## Implementation Order

1. Implement `client_connection.h/c`
2. Create benchmark client to measure improvement
3. Update coordinator to support keep-alive
4. Update worker to use persistent connections
5. Add benchmark harness with p50/p95/p99 reporting
6. Verify 3-10x throughput improvement