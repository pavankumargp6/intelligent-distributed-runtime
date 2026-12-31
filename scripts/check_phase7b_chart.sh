#!/usr/bin/env bash
# The controller embeds the exact default Phase 7A manifest. Check that chart
# changes and the generated asset are synchronized, rather than silently drift.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
tmp="$(mktemp)"
trap 'rm -f "$tmp"' EXIT
helm template idr-template packaging/helm/idr --namespace default > "$tmp"
# Compare YAML with comments removed and documents parsed, so a Helm
# version's cosmetic formatting does not create a false drift failure.
python3 - "$tmp" operator/internal/controller/children.yaml <<'PY'
import sys
import yaml
def read(path):
    with open(path) as f:
        return list(yaml.safe_load_all(f))
assert read(sys.argv[1]) == read(sys.argv[2]), "embedded chart differs from Helm render"
print("PASS: embedded manifests equal the Helm default render")
PY
