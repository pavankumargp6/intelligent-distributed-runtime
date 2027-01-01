#!/bin/sh
# Translate StatefulSet identity and a stable Service DNS name into the
# positive worker ID and IPv4 address required by the existing C runtime.
set -eu

: "${IDR_WORKER_POD_NAME:?StatefulSet pod name is required}"
: "${IDR_COORDINATOR_SERVICE:?coordinator Service DNS name is required}"

ordinal=${IDR_WORKER_POD_NAME##*-}
case "$ordinal" in
    ''|*[!0-9]*|0[0-9]*)
        echo "invalid worker pod ordinal: $ordinal" >&2
        exit 2
        ;;
esac
# The chart caps replicas at 32; validate standalone invocation too.
if [ "${#ordinal}" -gt 2 ] || [ "$ordinal" -ge 32 ]; then
    echo "worker ordinal must be in 0..31" >&2
    exit 2
fi
# Stable disjoint identity ranges, even when either pool scales.
# Unset preserves the Phase 7A/B CPU behavior.
case "${IDR_K8S_WORKER_POOL:-cpu}" in
    cpu) worker_id=$((ordinal + 1)) ;;
    cuda) worker_id=$((ordinal + 33)) ;;
    *) echo "invalid worker pool (expected cpu or cuda)" >&2; exit 2 ;;
esac

# ClusterIP stays stable across coordinator Pod replacement. Resolve at
# startup only; service deletion/recreation requires worker replacement.
attempt=0
while [ "$attempt" -lt 60 ]; do
    address=$(getent ahostsv4 "$IDR_COORDINATOR_SERVICE" | awk 'NR == 1 {print $1}')
    if [ -n "$address" ]; then
        export IDR_COORDINATOR_HOST="$address"
        exec worker_agent "$worker_id"
    fi
    attempt=$((attempt + 1))
    sleep 1
done
echo "coordinator service did not resolve to IPv4 within 60 attempts" >&2
exit 1
