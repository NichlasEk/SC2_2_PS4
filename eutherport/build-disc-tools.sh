#!/usr/bin/env bash
# Build the local DVD reader from a pinned StormLib checkout.
set -euo pipefail
cd "$(dirname "$0")/.."
dest="$PWD/build-ps4/disc-tools"
rev=d60b7e6d3501474f4d92c7b9c752a37e78385f67
mkdir -p "$dest"
if [[ ! -d "$dest/StormLib/.git" ]]; then
    git init -q "$dest/StormLib"
fi
if ! git -C "$dest/StormLib" cat-file -e "$rev^{commit}" 2>/dev/null; then
    git -C "$dest/StormLib" fetch --depth 1 https://github.com/ladislav-zezula/StormLib.git "$rev"
fi
git -C "$dest/StormLib" checkout --detach "$rev"
cmake -S "$dest/StormLib" -B "$dest/lib" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DBUILD_SHARED_LIBS=ON -DSTORM_USE_BUNDLED_LIBRARIES=ON
cmake --build "$dest/lib" -j6
for file in eutherport/repack.cpp tools/patch-mpq-wav-alias.cpp; do
    c++ -std=c++17 -O2 -I"$dest/StormLib/src" "$file" -L"$dest/lib" -lstorm \
        -Wl,-rpath,'$ORIGIN/lib' -o "$dest/$(basename "$file" .cpp)"
done
