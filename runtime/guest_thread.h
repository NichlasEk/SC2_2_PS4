#pragma once
#include <stdint.h>

/* Win32 SwitchToFiber transfers execution within one logical thread.
 * Carry both ownership keys across the host pthread handoff. */
typedef struct {
    uint32_t tid;
    uint32_t cs_owner;
} GuestThreadIdentity;

GuestThreadIdentity guest_thread_identity(void);
void guest_thread_resume(GuestThreadIdentity id);
