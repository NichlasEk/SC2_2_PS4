#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cat > "$tmp/test.c" <<'C'
#include "guest_mutex.h"
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>

static _Thread_local uint32_t tid = 1;
uint32_t recomp_cur_tid(void) { return tid; }
static uint32_t h;
static atomic_int ready;

static void *contender(void *unused) {
    (void)unused;
    tid = 2;
    assert(!guest_mutex_release(h));
    assert(guest_mutex_wait(h, 0) == 0x102);
    assert(guest_mutex_wait(h, 10) == 0x102);
    atomic_store(&ready, 1);
    assert(guest_mutex_wait(h, UINT32_MAX) == 0);
    assert(guest_mutex_release(h));
    return NULL;
}
static void *fiber(void *unused) {
    (void)unused;
    assert(guest_mutex_wait(h, 0) == 0);
    assert(guest_mutex_release(h));
    return NULL;
}
int main(void) {
    pthread_t t;
    uint32_t err;
    assert(!guest_mutex_handle(0x45000001u)); /* file search */
    assert(!guest_mutex_handle(0x450007d1u)); /* _beginthreadex */
    h = guest_mutex_create(1, NULL, &err);
    assert(guest_mutex_handle(h) && !err);
    uint32_t other = guest_mutex_create(0, NULL, &err);
    assert(other && other != h && !err);
    assert(!pthread_create(&t, NULL, fiber, NULL));
    assert(!pthread_join(t, NULL));
    assert(!guest_mutex_wait(h, 0));
    assert(guest_mutex_release(h));
    assert(!pthread_create(&t, NULL, contender, NULL));
    while (!atomic_load(&ready)) {}
    assert(guest_mutex_release(h));
    assert(!pthread_join(t, NULL));
    assert(!guest_mutex_release(h));
    assert(guest_mutex_close(h));
    uint32_t n = guest_mutex_create(0, "test", &err);
    assert(n != h && !err);
    assert(guest_mutex_wait(h, 0) == UINT32_MAX);
    assert(guest_mutex_create(1, "test", &err) == n && err == 183);
    assert(guest_mutex_close(n));
    assert(!guest_mutex_wait(n, 0) && guest_mutex_release(n));
    assert(guest_mutex_close(n) && !guest_mutex_close(n));
    assert(guest_mutex_close(other));
}
C
${CC:-cc} -std=c11 -O2 -Wall -Wextra -Werror -pthread -Iruntime runtime/guest_mutex.c "$tmp/test.c" -o "$tmp/check"
timeout 5 "$tmp/check"
echo "Guest mutex ownership, recursion, timeout, wakeup, close and reuse OK"
