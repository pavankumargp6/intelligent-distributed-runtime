#!/bin/bash
#
# Run the test suite under gcov and produce a Cobertura XML report.
#
# Usage:
#   scripts/coverage.sh             # run tests, write build/coverage/coverage.xml
#   scripts/coverage.sh --diff [BASE]
#
# --diff additionally runs diff-cover against BASE (default: origin/main)
# and fails when changed-line coverage is below DIFF_COVER_FAIL_UNDER
# (default: 70).
#
# Requires: gcc, gcovr, and (for --diff) diff-cover on PATH.
#
set -euo pipefail

cd "$(dirname "$0")/.."

MODE="report"
BASE="${DIFF_COVER_BASE:-}"
if [ -z "$BASE" ]; then
    if git rev-parse --verify --quiet origin/main >/dev/null 2>&1; then
        BASE="origin/main"
    else
        BASE="main"
    fi
fi
if [ "${1:-}" = "--diff" ]; then
    MODE="diff"
    shift
    if [ $# -gt 0 ]; then
        BASE="$1"
    fi
fi

OUT="build/coverage"
GCOVR="${GCOVR:-gcovr}"
DIFF_COVER="${DIFF_COVER:-diff-cover}"
DIFF_COVER_FAIL_UNDER="${DIFF_COVER_FAIL_UNDER:-70}"

if ! command -v "$GCOVR" >/dev/null 2>&1; then
    echo "error: $GCOVR not found (pip install gcovr)" >&2
    exit 2
fi
if [ "$MODE" = "diff" ] && ! command -v "$DIFF_COVER" >/dev/null 2>&1; then
    echo "error: $DIFF_COVER not found (pip install diff-cover)" >&2
    exit 2
fi

# Start from a clean build so every object is instrumented.
make clean >/dev/null
mkdir -p "$OUT/bin"

# Wrap gcc/cc so the test scripts (which invoke gcc directly) are
# instrumented without modifying 40+ shell scripts.
GCC_REAL="${GCC_REAL:-$(command -v gcc)}"
cat > "$OUT/bin/gcc" <<EOF
#!/bin/bash
exec "$GCC_REAL" "\$@" --coverage -DIDR_GCOV_CHECKPOINTS
EOF
cp "$OUT/bin/gcc" "$OUT/bin/cc"
chmod +x "$OUT/bin/gcc" "$OUT/bin/cc"
export PATH="$OUT/bin:$PATH"

# Remove stale counter files from previous local runs.
find /tmp -maxdepth 1 \( -name 'idr_*' -o -name 'idr_*.gcda' \) \
    -delete 2>/dev/null || true

echo "===== building instrumented binaries ====="
make -s all

echo "===== running the test suite with coverage ====="
make test

# The research release also gates these CPU integration paths. Run them
# with the same instrumented executables, so their exercised lines count
# toward the unchanged diff-coverage gate rather than a separate report.
echo "===== running research CPU integrations with coverage ====="
make test-phase6c-auto-cpu test-workloads-runtime test-cuda-routing-runtime \
    test-auto-placement-runtime test-auto-adaptive-runtime test-persistent-runtime

echo
echo "===== collecting coverage ====="
"$GCOVR" --root . --filter 'src/' --exclude 'src/.*_test\.c' \
    --xml -o "$OUT/coverage.xml" /tmp build
"$GCOVR" --root . --filter 'src/' --exclude 'src/.*_test\.c' /tmp build

if [ "$MODE" = "diff" ]; then
    echo
    echo "===== diff coverage against $BASE ====="
    "$DIFF_COVER" "$OUT/coverage.xml" \
        --compare-branch "$BASE" \
        --fail-under "$DIFF_COVER_FAIL_UNDER"
fi

echo
echo "coverage report: $OUT/coverage.xml"
