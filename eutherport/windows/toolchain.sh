# shellcheck shell=bash
# Sourced in the private WSL build directory by setup.sh.
fetch() {
    local url=$1 file=$2 hash=$3
    if [[ ! -f "$file" ]] || ! echo "$hash  $file" | sha256sum --check --status; then
        echo "Downloading and verifying $file"
        curl --fail --location --retry 3 --progress-bar "$url" -o "$file.part"
        echo "$hash  $file.part" | sha256sum --check
        mv "$file.part" "$file"
    fi
}
echo '[3/5] Checking OpenOrbis 0.5.4'
export OO_PS4_TOOLCHAIN="$PWD/sdk-0.5.4/OpenOrbis/PS4Toolchain"
if [[ ! -f sdk-0.5.4/.ready || ! -x "$OO_PS4_TOOLCHAIN/bin/linux/create-fself" ||
      ! -x "$OO_PS4_TOOLCHAIN/bin/linux/PkgTool.Core" ]]; then
    fetch https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/releases/download/v0.5.4/toolchain-llvm-18.tar.gz \
        sdk.tar.gz 3c7cd5bb593ca74fa1c13fd59f3938dc0fc07985167f7275063019e63abe4526
    mkdir -p sdk-0.5.4
    tar -xzf sdk.tar.gz -C sdk-0.5.4
    touch sdk-0.5.4/.ready
fi
# The SDK's bundled .NET Core 3 runtime loads this ABI during package validation.
export EUTHERPORT_PKG_LIB="$PWD/ssl/usr/lib/x86_64-linux-gnu"
if [[ ! -f ssl/.ready || ! -s "$EUTHERPORT_PKG_LIB/libssl.so.1.1" ||
      ! -s "$EUTHERPORT_PKG_LIB/libcrypto.so.1.1" ]]; then
    fetch 'https://deb.debian.org/debian/pool/main/o/openssl/libssl1.1_1.1.1w-0+deb11u1_amd64.deb' \
        ssl.deb aadf8b4b197335645b230c2839b4517aa444fd2e8f434e5438c48a18857988f7
    dpkg-deb --extract ssl.deb ssl
    touch ssl/.ready
fi
echo '[4/5] Checking glslang 16.6.0'
prefix="$PWD/shader-16.6.0"
if [[ ! -f "$prefix/.ready" || ! -x "$prefix/bin/glslangValidator" ]]; then
    rev=e1b562a8bed273a02f30b59b66a5d499793cede5
    fetch "https://codeload.github.com/KhronosGroup/glslang/tar.gz/$rev" \
        glslang.tar.gz 907174a24713c6202c146f164bf81783f1fbc79c8cb821a30f18f159eb980312
    tar -xzf glslang.tar.gz
    cmake -S "glslang-$rev" -B shader-build -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX="$prefix" -DCMAKE_INSTALL_LIBDIR=lib \
        -DBUILD_SHARED_LIBS=ON -DENABLE_OPT=OFF -DGLSLANG_TESTS=OFF
    cmake --build shader-build -j "$SC2_JOBS"
    cmake --install shader-build
    touch "$prefix/.ready"
fi
export PATH="$prefix/bin:$PATH"
export CPLUS_INCLUDE_PATH="$prefix/include${CPLUS_INCLUDE_PATH:+:$CPLUS_INCLUDE_PATH}"
export LIBRARY_PATH="$prefix/lib${LIBRARY_PATH:+:$LIBRARY_PATH}"
export LD_LIBRARY_PATH="$prefix/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
glslangValidator --version
