#!/bin/bash
#
# Create the annotated release tag for the version in VERSION.
# Refuses to tag a dirty tree or a version missing from CHANGELOG.md.
#
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"

VERSION=$(tr -d '[:space:]' < VERSION)
TAG="v$VERSION"

if [ -n "$(git status --porcelain)" ]; then
    echo "tag: working tree is dirty; commit or stash first" >&2
    exit 1
fi

if ! grep -q "^## \[$VERSION\]" CHANGELOG.md; then
    echo "tag: CHANGELOG.md has no '## [$VERSION]' section" >&2
    exit 1
fi

if git rev-parse -q --verify "refs/tags/$TAG" >/dev/null; then
    echo "tag: $TAG already exists" >&2
    exit 1
fi

git tag -a "$TAG" -m "IDR $TAG"

echo "tag: created $TAG"
echo "tag: push it with: git push origin $TAG"
