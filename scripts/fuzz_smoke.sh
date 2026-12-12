#!/bin/bash
#
# Build and run the libFuzzer targets for a bounded time.
#
# Usage: scripts/fuzz_smoke.sh [seconds-per-target]
#
# Requires clang (libFuzzer). Any crash, sanitizer report, or timeout
# fails the run. Used by the nightly workflow and runnable locally.
#
set -euo pipefail

cd "$(dirname "$0")/.."

SECONDS_PER_TARGET="${1:-60}"
CC="${CC:-clang}"
OUT="build/fuzz"
mkdir -p "$OUT"

# Invalid inputs are expected; keep the parser from logging every rejection.
export IDR_LOG_LEVEL=none

if ! command -v "$CC" >/dev/null 2>&1; then
    echo "error: $CC not found; libFuzzer requires clang" >&2
    exit 2
fi

FUZZ_FLAGS="-g -O1 -fno-omit-frame-pointer -fsanitize=fuzzer,address,undefined -Isrc"

echo "===== building fuzz targets ====="
"$CC" $FUZZ_FLAGS tests/fuzz/wal_fuzzer.c \
    src/wal.c src/log.c -o "$OUT/wal_fuzzer"
"$CC" $FUZZ_FLAGS tests/fuzz/protocol_fuzzer.c \
    src/network_protocol.c src/log.c -o "$OUT/protocol_fuzzer"
"$CC" $FUZZ_FLAGS tests/fuzz/auth_fuzzer.c \
    src/auth.c src/hmac.c src/sha256.c -o "$OUT/auth_fuzzer"

for target in wal protocol auth; do
    echo
    echo "===== fuzzing $target for ${SECONDS_PER_TARGET}s ====="
    "$OUT/${target}_fuzzer" \
        -max_total_time="$SECONDS_PER_TARGET" \
        -max_len=8192 \
        -rss_limit_mb=2048 \
        -print_final_stats=1
done

echo
echo "PASS: fuzz smoke test completed without crashes"
