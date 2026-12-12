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
if [ "${EUTHERSPHERE_MODE:-}" = 1v1 ]; then
    export SC2_TEST_ROOT="$tmp" SC2_ARGS="-run Melee/Test.SC2Map"
    mkdir -p "$tmp/Maps/Melee/Test.SC2Map"
    for file in MapInfo Objects MapScript.galaxy; do
        echo "$file" > "$tmp/Maps/Melee/Test.SC2Map/$file"
    done
    if [ "${SC2_TEST_INVITE:-}" ]; then
        timeout 15 "$tmp/client" host >"$tmp/host.log" &
        host=$!
        while ! grep -q '^code ' "$tmp/host.log"; do kill -0 "$host"; sleep 0.05; done
        export SC2_TEST_INVITE=$(awk '/^code /{print $2}' "$tmp/host.log")
        echo changed > "$tmp/Maps/Melee/Test.SC2Map/Objects"
        SC2_TEST_MISMATCH=1 timeout 5 "$tmp/client" guest
        echo Objects > "$tmp/Maps/Melee/Test.SC2Map/Objects"
        timeout 15 "$tmp/client" guest
        wait "$host"
        host=
        cat "$tmp/host.log"
        exit 0
    fi
    # The guest must wait without creating a competing room.
    timeout 15 "$tmp/client" guest >"$tmp/guest.log" &
    host=$!
    sleep 0.4
    timeout 15 "$tmp/client" host
    wait "$host"
    host=
    cat "$tmp/guest.log"
    exit 0
fi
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
