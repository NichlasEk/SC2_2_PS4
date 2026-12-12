#pragma once
#include <stdint.h>

uint32_t recomp_cur_tid(void);
/* 0x45 is already used by _beginthreadex and file searches. */
#define GUEST_MUTEX_BASE 0x48000000u
static inline int guest_mutex_handle(uint32_t h) { return (h & 0xff000000u) == GUEST_MUTEX_BASE; }
uint32_t guest_mutex_create(int owned, const char *name, uint32_t *error);
uint32_t guest_mutex_wait(uint32_t h, uint32_t ms);
int guest_mutex_release(uint32_t h);
int guest_mutex_close(uint32_t h);
