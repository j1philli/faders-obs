#!/usr/bin/env bash
# Shared bootstrap for both repos. Only read data blobs, never run scripts from the remote.
# No argument means latest main. --ensure is for subsequent local steps in the same build.
set -euo pipefail
cd "$(dirname "$0")/../.."
remote=https://github.com/j1philli/faders-protocol.git
ref=${1:-refs/heads/main}
files=(PROTOCOL.md PROTOCOL-SPLIT.md messages.schema.json fixtures/{chunk-v1.bin,name-pairs.tsv,status-split.json,stems-off.json,stems-on.json,stems-on-first.json})
if [[ "$ref" == --ensure ]]; then
  if [[ -s .protocol/REVISION ]]; then
    for file in "${files[@]}"; do test -s ".protocol/$file"; done
    exit 0
  fi
  ref=refs/heads/main
elif [[ "$ref" != refs/heads/main && ! "$ref" =~ ^[0-9a-f]{40}$ ]]; then
  echo 'Pass a full faders-protocol commit SHA, or omit it to use main.' >&2
  exit 2
fi
tmp=$(mktemp -d .protocol-fetch.XXXXXXXX)
trap 'rm -rf "$tmp"' EXIT
git init -q --bare "$tmp/source"
GIT_TERMINAL_PROMPT=0 git -C "$tmp/source" fetch -q --no-tags --depth 1 "$remote" "$ref"
sha=$(git -C "$tmp/source" rev-parse --verify 'FETCH_HEAD^{commit}')
[[ "$ref" == refs/heads/main || "$sha" == "$ref" ]]
mkdir -p "$tmp/data/fixtures"
for file in "${files[@]}"; do
  git -C "$tmp/source" cat-file blob "$sha:$file" > "$tmp/data/$file"
  test -s "$tmp/data/$file"
done
# Validate all inputs before replacing a previously usable snapshot.
mkdir -p .protocol/fixtures
rm -f .protocol/REVISION
for file in "${files[@]}"; do mv -f "$tmp/data/$file" ".protocol/$file"; done
echo "$sha" > .protocol/REVISION
echo "faders-protocol $sha"
