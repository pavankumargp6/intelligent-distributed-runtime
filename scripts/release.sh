#!/bin/bash
#
# Build release artifacts for the version in VERSION.
#
#   scripts/release.sh [--sign] [OUTPUT_DIR]
#
# Produces:
#   OUTPUT/idr-<version>.tar.gz                  source archive from HEAD
#   OUTPUT/idr-<version>-linux-<arch>.tar.gz     release binaries + docs
#   OUTPUT/SHA256SUMS                            checksums of both
#   OUTPUT/SHA256SUMS.asc                        detached GPG signature (--sign)
#
# The source archive comes from `git archive HEAD`, so the working
# tree may be dirty but the artifact never is. Run `make test` and
# commit before tagging.
#
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"

SIGN=0
if [ "${1:-}" = "--sign" ]; then
    SIGN=1
    shift
fi

OUT=${1:-dist}
VERSION=$(tr -d '[:space:]' < VERSION)

if ! printf '%s' "$VERSION" | grep -Eq '^[0-9]+\.[0-9]+\.[0-9]+([-+][0-9A-Za-z.-]+)?$'; then
    echo "release: VERSION '$VERSION' is not SemVer" >&2
    exit 1
fi

if ! grep -q "^## \[$VERSION\]" CHANGELOG.md; then
    echo "release: CHANGELOG.md has no '## [$VERSION]' section" >&2
    exit 1
fi

case "$(uname -m)" in
    x86_64|amd64) ARCH=x86_64 ;;
    aarch64|arm64) ARCH=aarch64 ;;
    *) ARCH=$(uname -m) ;;
esac

NAME="idr-$VERSION"
BIN_DIR="$OUT/$NAME-linux-$ARCH"

rm -rf "$OUT/$NAME" "$BIN_DIR" "$OUT/$NAME.tar.gz" \
       "$OUT/$NAME-linux-$ARCH.tar.gz" "$OUT/SHA256SUMS" \
       "$OUT/SHA256SUMS.asc"
mkdir -p "$OUT" "$BIN_DIR"

echo "release: building $NAME"
make clean >/dev/null
make >/dev/null

for binary in runtime_server worker_agent idrctl; do
    cp "build/$binary" "$BIN_DIR/"
done

cp VERSION CHANGELOG.md README.md "$BIN_DIR/" 2>/dev/null || true
cp -r docs "$BIN_DIR/"
cp -r packaging "$BIN_DIR/"

tar -C "$OUT" -czf "$OUT/$NAME-linux-$ARCH.tar.gz" "$NAME-linux-$ARCH"
rm -rf "$BIN_DIR"

# Source archive from the committed tree (prefixed with the release name).
git archive --format=tar.gz --prefix="$NAME/" \
    -o "$OUT/$NAME.tar.gz" HEAD

(
    cd "$OUT"
    sha256sum "$NAME.tar.gz" "$NAME-linux-$ARCH.tar.gz" > SHA256SUMS
)

if [ "$SIGN" -eq 1 ]; then
    if ! command -v gpg >/dev/null 2>&1; then
        echo "release: --sign requires gpg" >&2
        exit 1
    fi

    gpg --batch --yes --armor --detach-sign \
        --output "$OUT/SHA256SUMS.asc" "$OUT/SHA256SUMS"
    echo "release: signed $OUT/SHA256SUMS.asc"
fi

echo "release: artifacts in $OUT"
ls -l "$OUT"
