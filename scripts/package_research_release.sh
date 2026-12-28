#!/usr/bin/env bash
# Source-first candidate bundle; does not create a tag or publish anything.
set -euo pipefail
cd "$(dirname "$0")/.."
if [ "$#" -gt 1 ]; then
    echo "usage: $0 [output-directory]" >&2
    exit 2
fi
version=$(tr -d '[:space:]' < VERSION)
if ! [[ "$version" =~ ^0\.9\.0-research\.[0-9]+$ ]]; then
    echo "not a v0.9 research preview: $version" >&2
    exit 1
fi
if [ -n "$(git status --porcelain)" ]; then
    echo "refusing to package an uncommitted tree" >&2
    exit 1
fi
grep -Fq "## [$version]" CHANGELOG.md
out=${1:-dist/research-$version}
mkdir -p "$(dirname "$out")"
if [ -e "$out" ]; then
    echo "output already exists; choose a fresh directory: $out" >&2
    exit 1
fi
mkdir "$out"
name="idr-$version"
git archive --format=tar.gz --prefix="$name/" -o "$out/$name.tar.gz" HEAD
git show HEAD:research/paper/IDR_Research_Preprint.pdf > "$out/IDR_Research_Preprint.pdf"
git show HEAD:research/RELEASE_NOTES.md > "$out/RELEASE_NOTES.md"
{
    printf 'version=%s\n' "$version"
    printf 'commit=%s\n' "$(git rev-parse HEAD)"
    printf 'tree=%s\n' "$(git rev-parse 'HEAD^{tree}')"
    printf 'source_only=true\n'
} > "$out/RELEASE_PROVENANCE.txt"
(
    cd "$out"
    sha256sum "$name.tar.gz" IDR_Research_Preprint.pdf RELEASE_NOTES.md RELEASE_PROVENANCE.txt > SHA256SUMS
    sha256sum -c SHA256SUMS
)
echo "Prepared source-only bundle in $out; publication gates remain separate."
