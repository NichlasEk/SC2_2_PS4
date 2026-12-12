#!/usr/bin/env bash
# Start the PC-side DVD installer. All disc and game data stay local.
set -euo pipefail
cd "$(dirname "$0")/.."
dest=build-ps4/disc-tools
if [[ ! -x "$dest/repack" || ! -x "$dest/patch-mpq-wav-alias" ||
      ! -f "$dest/lib/libstorm.so" || eutherport/repack.cpp -nt "$dest/repack" ||
      eutherport/build-disc-tools.sh -nt "$dest/repack" ||
      tools/patch-mpq-wav-alias.cpp -nt "$dest/patch-mpq-wav-alias" ]]; then
    echo 'Building the DVD reader with StormLib from GitHub…'
    eutherport/build-disc-tools.sh
fi
# Use the same development defaults as the existing PS4 build scripts.
export PS4_STACK="${PS4_STACK:-/run/media/nichlas/Kingston1TB/ScummVM-PS4/.tools/opengnm-stack}"
export EUTHERPORT_ROOT="${EUTHERPORT_ROOT:-/run/media/nichlas/Kingston1TB/EutherPort/PS4/OrbisRecompProvisioner}"
exec tools/eutherport-installer/launch.sh
