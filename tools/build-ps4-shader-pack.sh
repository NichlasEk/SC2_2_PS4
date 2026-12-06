#!/usr/bin/env bash
# Build the complete PS4 SPIR-V shader pack (~75 800 shaders) directly from
# the original StarCraft II installation's Versions/Shaders14513/baselineCache.bin.
#
# Usage:
#   ./tools/build-ps4-shader-pack.sh [path/to/baselineCache.bin]
set -euo pipefail

script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
recomp_dir="$(cd -- "$script_dir/.." && pwd)"

CACHE="${1:-$recomp_dir/extracted/game/Versions/Shaders14513/baselineCache.bin}"
if [[ ! -f "$CACHE" ]]; then
    echo "ERROR: baselineCache.bin not found at: $CACHE" >&2
    echo "Pass the path to Versions/Shaders14513/baselineCache.bin from your SC2 install/ISO." >&2
    exit 1
fi

SHADERS_DIR="$recomp_dir/extracted/shaders"
RAW_PAK="$recomp_dir/extracted/sc2-spirv-full.pak"
PS4_PAK="$recomp_dir/extracted/sc2-spirv-ps4-full.pak"
GCN_PAK="$recomp_dir/extracted/sc2-gcn-ps4-full.pak"
PS4_STACK="${PS4_STACK:-/run/media/nichlas/Kingston1TB/ScummVM-PS4/.tools/opengnm-stack}"

echo "[1/4] Extracting all D3D9 shaders from $CACHE ..."
python3 "$recomp_dir/tools/d3d9-shaders/extraire-shaders.py" "$CACHE" "$SHADERS_DIR"

echo "[2/4] Translating D3D9 bytecode -> SPIR-V across $(nproc) cores ..."
TMPDIR="${TMPDIR:-/dev/shm}" python3 "$recomp_dir/tools/d3d9-shaders/build_spv_pack.py" \
    "$SHADERS_DIR/cache" "$RAW_PAK" -j "$(nproc)" --skip-val

echo "[3/4] Patching SPIR-V pack for PS4 (PushConstant->UBO15, Cube/3D->2D) ..."
python3 "$recomp_dir/tools/patch-spirv-ps4.py" "$RAW_PAK" "$PS4_PAK"

echo "[4/4] Precompiling all PS4 GCN binaries offline across $(nproc) cores ..."
python3 "$recomp_dir/tools/build-ps4-gcn-pack.py" "$PS4_STACK" "$PS4_PAK" "$GCN_PAK" --raw-pak "$RAW_PAK" -j "$(nproc)"

ls -lh "$PS4_PAK" "$GCN_PAK"
sha256sum "$PS4_PAK" "$GCN_PAK"
echo "Done! Upload $PS4_PAK -> /data/sc2/sc2-spirv.pak and $GCN_PAK -> /data/sc2/sc2-gcn.pak on PS4."
