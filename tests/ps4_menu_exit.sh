#!/bin/sh
# Exercise the PS4 confirmation loop with controller edges and a stub system service.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/orbis"
echo 'int32_t sceSystemServiceLoadExec(const char *, const char **);' > "$tmp/orbis/SystemService.h"
cat > "$tmp/test.c" <<'C'
#include <assert.h>
#include <sys/wait.h>
#include "runtime/net/lobby.c"
static int button, rc, calls, faults;
int hal_lobby_frame(const uint32_t *pixels) {
    assert(pixels == screen);
    return button;
}
int32_t sceSystemServiceLoadExec(const char *path, const char **args) {
    assert(!strcmp(path, "exit") && !args);
    ++calls;
    return rc;
}
void ps4_fault(const char *msg) {
    assert(strstr(msg, "exit failed"));
    ++faults;
}
int main(void) {
    screen = calloc(LB_W * LB_H, sizeof(*screen));
    assert(screen);
    button = LB_BACK;
    assert(confirm_exit() == 0 && !calls && !quit);
    button = LB_OK;
    rc = -1;
    assert(confirm_exit() == -1 && calls == 1 && faults == 1 && !quit);
    pid_t pid = fork();
    assert(pid >= 0);
    if (!pid) {
        rc = 0;
        confirm_exit();
        _exit(1);
    }
    int status;
    assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    free(screen);
}
C
cc -D__PS4__ -I"$tmp" -I. -Ihal -Iruntime -ffunction-sections -fdata-sections \
    "$tmp/test.c" -Wl,--gc-sections -o "$tmp/test" -lm
"$tmp/test"
echo 'PS4 menu cancel, failed exit and confirmed exit passed on host'
