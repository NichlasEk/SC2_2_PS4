#!/bin/sh
# Switch between pthread-backed fibers while the guest owns both lock types.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cat > "$tmp/test.c" <<'C'
#include <assert.h>
#include "recomp_win32_sc.c"
static GuestThreadIdentity original;
static uint32_t mutex;
static const uint32_t section = 0x1234;
static void *other(void *unused) {
    assert(!sc_cs_trylock(sc_get_cs(section)));
    assert(guest_mutex_wait(mutex, 0) == 0x102);
    guest_thread_resume(original);
    assert(recomp_cur_tid() == original.tid);
    recomp_cs_enter(section);
    assert(sc_cs_trylock(sc_get_cs(section)));
    assert(guest_mutex_wait(mutex, UINT32_MAX) == 0);
    assert(guest_mutex_release(mutex));
    recomp_cs_leave(section);
    recomp_cs_leave(section);
    return NULL;
}
int main(void) {
    pthread_t t;
    uint32_t error;
    g_recomp_tid_override = 2001;
    mutex = guest_mutex_create(1, NULL, &error);
    assert(mutex && !error);
    recomp_cs_enter(section);
    original = guest_thread_identity();
    assert(original.tid == 2001);
    assert(!pthread_create(&t, NULL, other, NULL));
    assert(!pthread_join(t, NULL));
    assert(sc_get_cs(section)->depth == 1);
    recomp_cs_leave(section);
    assert(!sc_get_cs(section)->owner);
    assert(guest_mutex_release(mutex));
    assert(guest_mutex_close(mutex));
}
C
${CC:-cc} -std=gnu11 -O2 -ffunction-sections -fdata-sections -pthread -Iruntime -Ihal \
    "$tmp/test.c" runtime/guest_mutex.c -Wl,--gc-sections -lm -o "$tmp/test"
timeout 5 "$tmp/test"
echo 'Guest fiber recursive lock ownership and independent thread exclusion OK'
