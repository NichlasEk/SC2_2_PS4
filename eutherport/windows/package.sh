#!/usr/bin/env bash
# Package the audited Linux source tree and Windows entry points from one Git tree.
set -euo pipefail
cd "$(dirname "$0")/../.."
tree=$(git rev-parse --verify "${1:-HEAD}^{tree}")
out="$PWD/build-ps4/dist"
name=EutherPort-SC2-Windows-1.1-preview
mkdir -p "$out"
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
# Keep the WSL cache key stable when repacking the same source.
export TZ=UTC
git archive --mtime=2026-01-01T00:00:00Z --format=tar.gz --prefix=EutherPort-SC2-Linux-1.0/ "$tree" > "$tmp/source.tar.gz"
python3 tests/eutherport_archive.py "$tmp/source.tar.gz"
for file in Install.cmd Enable-WSL.cmd README.txt setup.sh toolchain.sh; do
    git show "$tree:eutherport/windows/$file" > "$tmp/$file"
done
cd "$tmp"
sed -i 's/\r*$/\r/' ./*.cmd README.txt
sha256sum source.tar.gz > source.sha256
touch -t 202601010000 ./*
zip -q -X "$name.zip" Install.cmd Enable-WSL.cmd README.txt setup.sh toolchain.sh source.tar.gz source.sha256
unzip -tq "$name.zip"
mv "$name.zip" "$out/"
cd "$out"
sha256sum "$name.zip" | tee "$name.zip.sha256"
