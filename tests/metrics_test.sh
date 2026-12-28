#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
# Build the helper before launching the isolated fixture.
make build/client_metrics
python3 tests/metrics_fixture.py protocol
