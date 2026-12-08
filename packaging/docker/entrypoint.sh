#!/bin/sh
#
# Container entrypoint.
#
#   entrypoint.sh coordinator [runtime_server flags...]
#   entrypoint.sh worker <worker-id> [worker_agent flags...]
#
set -eu

role=${1:-coordinator}

case "$role" in
    coordinator)
        shift || true
        exec runtime_server "$@"
        ;;
    worker)
        shift || true
        if [ "$#" -lt 1 ]; then
            echo "entrypoint: worker requires a numeric worker ID" >&2
            exit 1
        fi
        exec worker_agent "$@"
        ;;
    idrctl)
        shift || true
        exec idrctl "$@"
        ;;
    *)
        exec "$@"
        ;;
esac
