#pragma once
#include <stddef.h>
#include <stdint.h>

#define SC2_PCM_RING_FRAMES 16384u
typedef struct {
    int16_t samples[SC2_PCM_RING_FRAMES * 2u];
    uint32_t read, write, dropped;
    uint32_t rate, phase;
    int16_t prev[2];
} Sc2Pcm;

/* Caller holds the audio mutex. Keep the fractional source position across
 * callbacks, including the interval from the last sample to the next block.
 * One source frame spans 48000 phase units. */
static inline void sc2_pcm_push(Sc2Pcm *q, const int16_t *src, size_t frames, uint32_t rate)
{
    if (!frames || !rate) return;
    if (q->rate != rate) {
        q->rate = rate;
        q->phase = 0;
        q->prev[0] = src[0];
        q->prev[1] = src[1];
        src += 2;
        --frames;
    }
    for (size_t i = 0; i < frames; ++i, src += 2) {
        while (q->phase < 48000u) {
            if (q->write - q->read < SC2_PCM_RING_FRAMES) {
                uint32_t idx = (q->write++ & (SC2_PCM_RING_FRAMES - 1u)) * 2u;
                float t = (float)q->phase / 48000.0f;
                for (int c = 0; c < 2; ++c)
                    q->samples[idx+c] = (int16_t)(q->prev[c] + t * (src[c] - q->prev[c]));
            } else {
                ++q->dropped;
            }
            q->phase += rate;
        }
        q->phase -= 48000u;
        q->prev[0] = src[0];
        q->prev[1] = src[1];
    }
}
