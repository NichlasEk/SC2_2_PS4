#!/usr/bin/env bash
set -euo pipefail
script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
recomp_dir="$(cd -- "$script_dir/.." && pwd)"

export OO_PS4_TOOLCHAIN="${OO_PS4_TOOLCHAIN:-/opt/openorbis/OpenOrbis/PS4Toolchain}"
stack_dir="${PS4_STACK:?Set PS4_STACK to your OpenGNM stack directory}"
fself_tool="${CREATE_FSELF:-$OO_PS4_TOOLCHAIN/bin/linux/create-fself}"

cmake -S "$recomp_dir" -B "$recomp_dir/build-ps4" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$recomp_dir/cmake/openorbis.cmake" \
    -DPS4_STACK="$stack_dir"

cmake --build "$recomp_dir/build-ps4" -j"${SC2_JOBS:-$(nproc)}"

if [[ -x "$fself_tool" ]]; then
    mkdir -p "$recomp_dir/build-ps4/runtime"
    cp "$recomp_dir/build-ps4/sc2_recomp.elf" "$recomp_dir/build-ps4/sc2_recomp.stripped.elf"
    llvm-strip --strip-debug "$recomp_dir/build-ps4/sc2_recomp.stripped.elf" || true
    "$fself_tool" \
        -in="$recomp_dir/build-ps4/sc2_recomp.stripped.elf" \
        -out="$recomp_dir/build-ps4/runtime/sc2_recomp.oelf" \
        --eboot "$recomp_dir/build-ps4/runtime/eboot.bin" \
        --paid 0x3800000000000011
    ls -lh "$recomp_dir/build-ps4/sc2_recomp.elf" "$recomp_dir/build-ps4/runtime/eboot.bin"
    sha256sum "$recomp_dir/build-ps4/runtime/eboot.bin"
fi
