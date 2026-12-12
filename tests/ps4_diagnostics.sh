#!/bin/sh
# Exercise the exact PS4 log routing code on a host, one process per launch.
set -eu
cd "$(dirname "$0")/.."
src=$PWD
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
unset SC2_PROFILE_GUEST
cat > "$tmp/main.c" <<'C'
#include "ps4_diagnostics.h"
#include <assert.h>
#include <stdlib.h>
#include <pthread.h>
#include <string.h>
static void *worker(void *arg) {
    assert(!ps4_thread_role);
    ps4_thread_role = "mixer";
    return arg;
}
int main(int argc, char **argv) {
    pthread_t thread;
    ps4_thread_role = "main";
    assert(!pthread_create(&thread, NULL, worker, NULL));
    assert(!pthread_join(thread, NULL));
    assert(!strcmp(ps4_thread_role, "main"));
    ps4_diagnostics_init();
    assert(ps4_debug_enabled == atoi(argv[1]));
    assert(ps4_fps_sampling == atoi(argv[2]));
    ps4_trace("routine");
    if (ps4_audio_sampling()) ps4_audio_log("sample");
    ps4_fps_sample(250, 1000000);
    ps4_fps_sample(500, 6000000);
    if (argc > 4) {
        extern const char *ps4_campaign_label;
        ps4_campaign_label = "11B HAVENS FALL";
        ps4_fault("callback rejected");
        return 0;
    }
    if (argc > 3) {
        ps4_fault("watchdog");
        ps4_trace("routine after watchdog");
        ps4_fatal("simulated crash");
        ps4_trace("call ring");
    }
}
C
${CC:-cc} -std=c11 -Wall -Wextra -Werror -Iruntime "-DSC2_DIAG_ROOT=\"$tmp/\"" \
    runtime/ps4_diagnostics.c -pthread "$tmp/main.c" -o "$tmp/diagnostics"
cd "$tmp"
./diagnostics 0 0
test ! -e recomp.log && test ! -e fps.log && test ! -e crash.log || exit 1
test ! -e audio-sample.log
touch audio-sample.flag
./diagnostics 0 0
printf '[audio] boot\nsample\n' > expected
cmp expected audio-sample.log
test ! -e recomp.log
rm audio-sample.flag audio-sample.log
echo previous >recomp.log
./diagnostics 0 0 fatal
test "$(cat recomp.log)" = previous
printf 'watchdog\nsimulated crash\ncall ring\n' > expected
cmp expected crash.log
touch fps-sample.flag
./diagnostics 0 1
test "$(cat fps.log)" = '[real-fps] #500 avg_ms=20.0 fps=50.00 (frames=250)'
test "$(cat recomp.log)" = previous
rm fps-sample.flag
for flag in debug profile layer-probe scene-probes; do
    touch "$flag.flag"
    ./diagnostics 1 0
    test "$(cat recomp.log)" = routine
    rm "$flag.flag"
done
cmp expected crash.log
./diagnostics 0 0 campaign label
printf '[campaign] 11B HAVENS FALL\ncallback rejected\n' >>expected
cmp expected crash.log
echo "Quiet, crash, watchdog, FPS sampling and debug modes OK"
${CC:-cc} -std=gnu11 -O1 -ffunction-sections -Wl,--gc-sections "$src/tests/ps4_overlay.c" -o overlay
./overlay
