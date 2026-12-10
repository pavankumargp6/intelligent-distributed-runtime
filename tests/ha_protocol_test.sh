#!/bin/bash
#
# Wrapper that builds and runs the HA peer protocol unit test.

set -u
cd "$(dirname "$0")/.."

BIN=/tmp/idr_ha_protocol_test

echo "===== Building ha_protocol_test ====="
gcc -Wall -Wextra -Isrc \
    tests/ha_protocol_test.c \
    src/ha_protocol.c \
    -o "$BIN" || exit 1

"$BIN"
