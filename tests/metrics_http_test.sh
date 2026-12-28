#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
python3 tests/metrics_fixture.py http
