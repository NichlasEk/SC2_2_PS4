#!/usr/bin/env bash
# One-disc Linux entry point. Build dependencies stay inside this checkout.
set -euo pipefail
umask 077
cd "$(dirname "$0")"
if [[ $# -gt 1 || ${1:-} == --help ]]; then
    echo 'Usage: ./install.sh ["/path/to/US-DVD.iso"]'
    echo 'No argument opens the PC installer in Firefox. A path builds local media only.'
    exit 0
fi
export OO_PS4_TOOLCHAIN="${OO_PS4_TOOLCHAIN:-/opt/openorbis/OpenOrbis/PS4Toolchain}"
for tool in git python3 patch cmake ninja clang clang++ llvm-ar llvm-strip ld.lld glslangValidator c++ make; do
    command -v "$tool" >/dev/null || { echo "Install $tool first. See eutherport/README.md." >&2; exit 1; }
done
python3 -c 'import sys; assert sys.version_info >= (3,11); import mako, yaml'
for tool in PkgTool.Core create-fself; do
    [[ -x "$OO_PS4_TOOLCHAIN/bin/linux/$tool" ]] || { echo "Missing OpenOrbis tool $tool" >&2; exit 1; }
done
if [[ $# == 1 ]]; then
    python3 - "$1" <<'PY'
from pathlib import Path
import sys
iso = Path(sys.argv[1])
if not iso.is_file() or iso.stat().st_size != 7506198528:
    sys.exit("Select the US Wings of Liberty 1.0 DVD ISO (7,506,198,528 bytes).")
PY
fi
export PS4_STACK="${PS4_STACK:-$PWD/build-ps4/eutherport-deps}"
export EUTHERPORT_ROOT="${EUTHERPORT_ROOT:-$PS4_STACK/OrbisRecompProvisioner}"
export TMPDIR="$PWD/build-ps4/install-tmp"
mkdir -p "$TMPDIR"
if [[ "$PS4_STACK" == "$PWD/build-ps4/eutherport-deps" ]]; then
    # Invalidate the local stamp when a dependency recipe changes.
    stamp="$PS4_STACK/.sc2-ready"
    if [[ ! -e "$stamp" || eutherport/setup-deps.sh -nt "$stamp" ||
          ! -s "$PS4_STACK/vulkan-ps4/libvulkan_ps4.a" ]] ||
       [[ -n "$(find eutherport/deps -name '*.patch' -newer "$stamp" -print -quit)" ]]; then
        ./eutherport/setup-deps.sh
        touch "$stamp"
    fi
fi
if [[ $# == 1 ]]; then
    exec python3 -u eutherport/iso.py "$1"
fi
exec ./eutherport/web.sh
