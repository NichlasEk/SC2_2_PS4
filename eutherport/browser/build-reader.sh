#!/usr/bin/env bash
# Run after sourcing emsdk_env.sh. This produces static assets for the PS4 server.
set -euo pipefail
cd "$(dirname "$0")/../.."
if [[ ! -d build-ps4/disc-tools/StormLib ]]; then
    eutherport/build-disc-tools.sh
fi
cd build-ps4/disc-tools
emcmake cmake -S StormLib -B wasm -G Ninja -DSTORM_USE_BUNDLED_LIBRARIES=ON -DCMAKE_BUILD_TYPE=Release
cmake --build wasm -j6
mkdir -p browser
em++ -IStormLib/src -IStormLib/src/libtomcrypt/src/headers ../../eutherport/repack.cpp \
    ../../eutherport/browser/hash.cpp ../../tools/patch-mpq-wav-alias.cpp wasm/libstorm.a -O2 -sALLOW_MEMORY_GROWTH \
    -sFORCE_FILESYSTEM -sMODULARIZE -sEXPORT_NAME=Disc -sENVIRONMENT=worker \
    -sEXPORTED_RUNTIME_METHODS=FS,WORKERFS,callMain,UTF8ToString -lworkerfs.js -o browser/disc.js
cp ../../eutherport/browser/{read-disc,install-disc,shader-index}.js browser/
