#pragma once
#include <stddef.h>
#include <stdint.h>

#define SC2_PCM_RING_FRAMES 16384u
typedef struct {
    int16_t samples[SC2_PCM_RING_FRAMES * 2u];
    uint32_t read, write, dropped;
    uint32_t rate, phase;
    uint32_t underruns, missing, held, ramp;
    int playing;
    int16_t prev[2];
} Sc2Pcm;

/* Size a mixer job from the AudioOut queue, in source-rate frames. Eight
 * 512-frame periods cover a 50 ms guest frame plus scheduling jitter.
 * Ignore sub-period rounding residue until another period is consumed. */
#define SC2_PCM_TARGET 4096u
static inline uint32_t sc2_pcm_needed(uint32_t queued, uint32_t rate)
{
    if (queued > SC2_PCM_TARGET - 256u) return 0;
    return ((SC2_PCM_TARGET - queued) * rate + 47999u) / 48000u;
}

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

/* Build a small reserve at startup and after starvation. Limit the wait to
 * four output periods so even a short isolated sound is eventually played. */
static inline int sc2_pcm_mix(Sc2Pcm *q, float *mix)
{
    uint32_t n = q->write - q->read;
    if (!q->playing) {
        if (!n) return 0;
        if (n < 2048 && q->held < 4) {
            ++q->held;
            return 0;
        }
        q->held = 0;
        q->ramp = 0;
        q->playing = 1;
    }
    int signal = 0;
    for (uint32_t i = 0; i < 512 && i < n; ++i) {
        uint32_t idx = (q->read++ & (SC2_PCM_RING_FRAMES - 1u)) * 2u;
        if (q->ramp < 64) ++q->ramp;
        uint32_t gain = q->ramp;
        if (n < 512 && n - i - 1 < gain) gain = n - i - 1;
        float scale = (float)gain / (64.0f * 32768.0f);
        mix[2*i] += q->samples[idx] * scale;
        mix[2*i+1] += q->samples[idx+1] * scale;
        signal |= q->samples[idx] || q->samples[idx+1];
    }
    if (n < 512) {
        ++q->underruns;
        q->missing += 512 - n;
        q->playing = 0;
    }
    return signal;
}
