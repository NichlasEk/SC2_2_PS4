#!/bin/sh
set -eu
bin=$(mktemp)
trap 'rm -f "$bin"' EXIT
${CC:-cc} -std=c11 -O1 -ffunction-sections -fdata-sections -Wl,--gc-sections -Iruntime tests/sc2_lockstep.c -o "$bin"
"$bin"
