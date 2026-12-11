#!/bin/sh
set -eu
server=${1:-../EutherSphere/build/euthersphere-server}
tmp=$(mktemp -d)
cleanup() {
    if [ -n "${pid:-}" ]; then kill "$pid" 2>/dev/null || true; fi
    if [ -n "${host:-}" ]; then kill "$host" 2>/dev/null || true; fi
    rm -rf "$tmp"
}
trap cleanup EXIT
${CC:-cc} -std=c11 -O1 -ffunction-sections -fdata-sections -Wl,--gc-sections -Iruntime tests/sc2_relay.c -o "$tmp/client"
port=$((31000 + $$ % 10000))
"$server" --tcp-port "$port" --udp-port "$((port+1))" --discover-port "$((port+2))" --http-port "$((port+3))" >"$tmp/server.log" &
pid=$!
sleep 0.2
kill -0 "$pid"
export EUTHERSPHERE_HOST=127.0.0.1:$port
timeout 15 "$tmp/client" host >"$tmp/host.log" &
host=$!
while ! grep -q 'room created' "$tmp/host.log"; do
    kill -0 "$host"
    sleep 0.05
done
timeout 15 "$tmp/client" guest
wait "$host"
host=
cat "$tmp/host.log"
