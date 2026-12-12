#pragma once
#include <stdint.h>

extern int ps4_debug_enabled;
extern int ps4_fps_sampling;
/* Static labels only. No per-frame I/O, even during a rematch. */
extern __thread const char *ps4_thread_role;
void ps4_diagnostics_init(void);
void ps4_trace(const char *msg);
void ps4_fault(const char *msg);
void ps4_fatal(const char *msg);
void ps4_fps_sample(uint64_t frame, uint64_t now_us);
int ps4_audio_sampling(void);
void ps4_audio_log(const char *msg);
