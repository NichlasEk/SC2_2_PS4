#!/usr/bin/env bash
set -euo pipefail

script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
recomp_dir="$(cd -- "$script_dir/.." && pwd)"

PS4_IP="${PS4_IP:?Set PS4_IP to your console address}"
PS4_FTP="ftp://${PS4_IP}:2121"
PKG="$recomp_dir/build-ps4/pkg/IV0000-SC2R00001_00-STARCRAFT2RECOMP.pkg"
PAK="$recomp_dir/extracted/sc2-spirv-ps4-full.pak"
[[ -f "$PAK" ]] || PAK="$recomp_dir/extracted/sc2-spirv-ps4.pak"
[[ -f "$PAK" ]] || PAK="$recomp_dir/extracted/sc2-spirv.pak"
GAME_DIR="$recomp_dir/extracted/game"

echo "[deploy] Testing GoldHEN FTP at $PS4_FTP ..."
curl -sf --connect-timeout 5 "$PS4_FTP/" >/dev/null || {
    echo "ERROR: Cannot reach PS4 GoldHEN FTP at $PS4_FTP" >&2
    exit 1
}

if [[ -f "$PKG" ]]; then
    echo "[deploy] Uploading fPKG -> /data/pkg/ ..."
    curl --ftp-create-dirs -T "$PKG" "$PS4_FTP/data/pkg/$(basename "$PKG")"
fi

if [[ -f "$PAK" ]]; then
    echo "[deploy] Uploading $(basename "$PAK") -> /data/sc2/sc2-spirv.pak ..."
    curl --ftp-create-dirs -T "$PAK" "$PS4_FTP/data/sc2/sc2-spirv.pak"
fi

GCN_PAK="$recomp_dir/extracted/sc2-gcn-ps4-full.pak"
if [[ -f "$GCN_PAK" ]]; then
    echo "[deploy] Uploading $(basename "$GCN_PAK") -> /data/sc2/sc2-gcn.pak ..."
    curl --ftp-create-dirs -T "$GCN_PAK" "$PS4_FTP/data/sc2/sc2-gcn.pak"
fi

if [[ "${1:-}" == "--sync-game" ]]; then
    echo "[deploy] Syncing extracted/game/ (7.2 GB) -> /data/sc2/ ..."
    (
        cd "$GAME_DIR"
        find . -type f | sort | while IFS= read -r rel; do
            rel="${rel#./}"
            enc="${rel// /%20}"
            echo "  -> /data/sc2/$rel"
            curl -sf --ftp-create-dirs -T "$rel" "$PS4_FTP/data/sc2/$enc"
        done
    )
else
    echo "[deploy] Tip: run './tools/deploy-ps4.sh --sync-game' to also upload extracted/game/ (7.2 GB) to /data/sc2/"
fi

echo "[deploy] Done! Install /data/pkg/$(basename "$PKG") via GoldHEN Package Installer and launch!"
