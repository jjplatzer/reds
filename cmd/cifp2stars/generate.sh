#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
dir=resources/cfp
tmp=$(mktemp -d "$dir/.navigation.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
dune build --root cmd/cifp2stars compile.exe
# Compress a regular file so the frame advertises its decoded size to Qt.
zstd -dc "$dir/cifp.zst" | cmd/cifp2stars/_build/default/compile.exe > "$tmp/navigation"
zstd -q -T1 -12 "$tmp/navigation" -o "$tmp/navigation.zst"
zstd -dc "$dir/cifp.zst" | cmd/cifp2stars/_build/default/compile.exe procedures > "$tmp/procedures"
zstd -q -T1 -12 "$tmp/procedures" -o "$tmp/procedures.zst"
mv "$tmp/navigation.zst" "$dir/navigation.zst"
mv "$tmp/procedures.zst" "$dir/procedures.zst"
