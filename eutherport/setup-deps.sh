#!/usr/bin/env bash
# Build the pinned development stack in this checkout, keeping existing SDKs intact.
set -euo pipefail
cd "$(dirname "$0")/.."
dest="$PWD/build-ps4/eutherport-deps"
export OO_PS4_TOOLCHAIN="${OO_PS4_TOOLCHAIN:-/opt/openorbis/OpenOrbis/PS4Toolchain}"
jobs="${SC2_JOBS:-6}"
mkdir -p "$dest"
checkout() {
    local name="${1##*/}" rev="$2" patch="$PWD/eutherport/deps/${1##*/}.patch"
    local dir="$dest/$name"
    if [[ ! -e "$dir" ]]; then
        local tmp
        tmp="$(mktemp -d "$dest/.fetch-XXXXXXXX")"
        git init -q "$tmp"
        git -C "$tmp" fetch --no-tags --depth=1 "https://github.com/$1.git" "$rev"
        git -C "$tmp" checkout -q --detach "$rev"
        if [[ -f "$patch" ]]; then
            git -C "$tmp" apply --index "$patch"
        fi
        mv -T "$tmp" "$dir"
    fi
    if [[ "$(git -C "$dir" rev-parse HEAD)" != "$rev" ]] ||
       { [[ -f "$patch" ]] && ! git -C "$dir" apply --reverse --check "$patch"; }; then
        echo "Move $dir aside to install the pinned revision and patch." >&2
        exit 1
    fi
}
checkout NichlasEk/OrbisRecompProvisioner a2c5d8c0501daa4d11b753bf98f757a8a0f2ef07
checkout PS4-OpenGNM/opengnm c51243f333a1a964894903da080a508f7af4d91f
checkout PS4-OpenGNM/opengnm-psbc a92a1228ea3a64e4be9f0e61c2a65a5aa7ffed92
checkout PS4-OpenGNM/vulkan-ps4 f4d940b723771b3fe637e8ac0704bb5d6ab19622
checkout KhronosGroup/Vulkan-Headers 3c65a01745e4a1134d32b9c2c456472212dba16d
checkout KhronosGroup/SPIRV-Headers cb42dec3830d3ac67fa449ecdc0c0f73d5e74498
cd "$dest"
if [[ ! -e opengnm/config.mak ]]; then cp opengnm/config.orbis.mak opengnm/config.mak; fi
make -C opengnm -j"$jobs" CC=clang lib
# The pinned Mesa subset leaves several generated headers out of the Makefile.
(
    cd opengnm-psbc
    fmt=src/util/format
    python3 "$fmt/u_format_table.py" "$fmt/u_format.yaml" --enums > "$fmt/u_format_gen.h"
    python3 "$fmt/u_format_table.py" "$fmt/u_format.yaml" --header > "$fmt/u_format_pack.h"
    python3 "$fmt/u_format_table.py" "$fmt/u_format.yaml" > "$fmt/u_format_table.c"
    python3 src/util/format_srgb.py > src/util/format_srgb.c
    python3 src/util/process_shader_stats.py src/util/shader_stats.{rnc,xml} > src/util/shader_stats.h
    python3 src/compiler/builtin_types_h.py src/compiler/builtin_types.h
    python3 src/compiler/builtin_types_c.py src/compiler/builtin_types.c
    python3 src/vulkan/util/vk_struct_type_cast_gen.py --xml src/vulkan/registry/vk.xml \
        --out src/vulkan/util/vk_struct_type_cast.h --beta false
    python3 src/amd/common/gfx10_format_table.py "$fmt/u_format.yaml" \
        src/amd/registers/gfx{10,11}-rsrc.json > src/amd/common/gfx10_format_table.c
    for gen in gfx11 gfx12; do
        python3 src/amd/packets/parse_cp_pm4_table_data_json.py \
            src/amd/packets/{cp_pm4_table_data_gfx11.json,pm4_it_opcodes_gfx11.h,cp_pm4_table_data_gfx12.json,pm4_it_opcodes_gfx12.h} \
            "$gen" packets_h > "src/amd/common/amd_cp_packets_$gen.h"
    done
)
# The upstream Makefile expands source wildcards when it reads the rules.
# Generate NIR, SPIR-V and ACO sources before it enumerates library objects.
# The two spirv_info targets share a generator that writes both files.
make -C opengnm-psbc -j1 CONFIG=config.orbis.mak generated
make -C opengnm-psbc -j"$jobs" CONFIG=config.orbis.mak ARCHFLAGS="-fPIC -D_GNU_SOURCE -DBLAKE3_NO_SSE2 -DBLAKE3_NO_SSE41 -DBLAKE3_NO_AVX2 -DBLAKE3_NO_AVX512" libpsbc
# Check the host link before spending time processing the player's DVD.
c++ -Iopengnm-psbc/libpsbc -x c++ - -x none opengnm-psbc/libpsbc.a -pthread -lm -o /dev/null <<'CPP'
#include "psbc_compile.h"
auto compile_shader = &psbc_compile_shader;
int main() { return compile_shader == nullptr; }
CPP
make -C opengnm-psbc -f Makefile.orbis -j"$jobs" libpsbc
make -C vulkan-ps4 -f Makefile.orbis -j"$jobs" libvulkan_ps4.a
echo "Ready in $dest"
