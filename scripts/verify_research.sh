#!/usr/bin/env bash
# CPU-side validation of retained evidence, not a new native experiment.
set -euo pipefail
cd "$(dirname "$0")/.."
case "${1:-}" in
    "") full=0 ;;
    --full) full=1 ;;
    *) echo "usage: $0 [--full]" >&2; exit 2 ;;
esac
if [ "$#" -gt 1 ]; then
    echo "usage: $0 [--full]" >&2
    exit 2
fi
if [ ! -x build/idr-workload ]; then
    echo "Build CPU references first: make workloads" >&2
    exit 2
fi
export PYTHONDONTWRITEBYTECODE=1
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT
for phase in phase5c phase6a phase6b phase6c; do
    (cd "research/results/$phase" && sha256sum -c SHA256SUMS)
done
(cd research/paper && sha256sum -c SHA256SUMS)
python3 research/workloads/verify_phase5c_summary.py research/results/phase5c
for mode in local colab; do
    if [ "$mode" = local ]; then
        archive=idr-phase6c-local-audit.zip
    else
        archive=idr-phase6c-colab.zip
    fi
    python3 research/workloads/verify_phase6c_evidence.py \
        "research/results/phase6c/$archive" \
        --extra "research/results/phase6c/idr-phase6c-extra-$mode.zip" \
        --output "$scratch/$mode.json" > "$scratch/$mode.log"
    cmp "$scratch/$mode.json" "research/results/phase6c/verified-$mode-summary.json"
    echo "PASS: retained Phase 6C $mode summary reproduced byte-for-byte"
done
if [ "$full" = 1 ]; then
    archive=research/results/phase5c/idr-phase5b-full-evidence.zip
    python3 research/workloads/phase5b_verify.py "$archive"
    python3 research/workloads/phase5c_analysis.py "$archive" --output "$scratch/phase5c"
    for f in analysis.json cells.csv pairs.csv; do
        cmp "$scratch/phase5c/$f" "research/results/phase5c/$f"
    done
    echo "PASS: full raw Phase 5C verification and byte-identical reanalysis"
fi
echo "PASS: research artifact validation (not a fresh CUDA run)"
