/* cc -std=c11 tests/ps4_pcm.c -lm -o /tmp/ps4_pcm && /tmp/ps4_pcm */
#include "../hal/ps4_pcm.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static int16_t tone[2 * 12001];
static Sc2Pcm whole, split;

int main(void)
{
    for (unsigned i = 0; i <= 12000; ++i) {
        tone[2*i] = (int16_t)(28000 * sin(i * 0.35));
        tone[2*i+1] = -tone[2*i];
    }
    const unsigned rates[] = {8000, 22050, 44100, 48000, 96000};
    for (unsigned r = 0; r < sizeof rates / sizeof rates[0]; ++r) {
        unsigned rate = rates[r], count = rate / 8 + 1;
        memset(&whole, 0, sizeof whole);
        memset(&split, 0, sizeof split);
        sc2_pcm_push(&whole, tone, count, rate);
        for (unsigned i = 0; i < count;) {
            unsigned n = (i * 13 % 509) + 1;
            if (n > count - i) n = count - i;
            sc2_pcm_push(&split, tone + 2*i, n, rate);
            i += n;
        }
        assert(whole.write == 6000 && split.write == 6000 && !split.dropped);
        assert(!memcmp(whole.samples, split.samples, 12000 * sizeof(int16_t)));
        for (unsigned i = 0; i < split.write; ++i) {
            double pos = i * (double)rate / 48000;
            unsigned j = (unsigned)pos;
            double v = tone[2*j] + (pos-j) * (tone[2*j+2]-tone[2*j]);
            assert(fabs(split.samples[2*i] - v) < 1.01);
            assert(split.samples[2*i] == -split.samples[2*i+1]);
        }
    }
    split.read = split.write = UINT32_MAX - 1;
    sc2_pcm_push(&split, tone, 12001, 48000);
    assert(split.write - split.read == 12000 && !split.dropped);
    sc2_pcm_push(&split, tone, 12000, 48000);
    assert(split.write - split.read == SC2_PCM_RING_FRAMES);
    assert(split.dropped == 24000 - SC2_PCM_RING_FRAMES);

    /* Alternate 16 and 48 ms producer intervals against 512-frame output.
     * Without a reserve the first long interval would run dry. */
    memset(&split, 0, sizeof split);
    float mix[1024];
    unsigned next = 0, interval = 0, old_fill = 0, old_gaps = 0;
    for (unsigned tick = 0; tick < 600; ++tick) {
        if (tick * 512 >= next) {
            unsigned frames = interval++ % 2 ? 2304 : 768;
            sc2_pcm_push(&split, tone, frames, 48000);
            old_fill += frames;
            next += frames == 768 ? 2304 : 768;
        }
        if (old_fill < 512) ++old_gaps;
        old_fill = old_fill < 512 ? 0 : old_fill - 512;
        memset(mix, 0, sizeof mix);
        sc2_pcm_mix(&split, mix);
    }
    assert(old_gaps && split.playing && !split.underruns && !split.dropped);

    /* A stall drains the queue once. A short isolated sound still resumes. */
    for (int i = 0; i < 16; ++i) sc2_pcm_mix(&split, mix);
    assert(!split.playing && split.underruns == 1 && split.read == split.write);
    sc2_pcm_push(&split, tone, 200, 48000);
    memset(mix, 0, sizeof mix);
    for (int i = 0; i < 4; ++i) assert(!sc2_pcm_mix(&split, mix));
    assert(sc2_pcm_mix(&split, mix));
    assert(split.underruns == 2 && mix[398] == 0 && mix[399] == 0);

    /* Vary update cadence from repeated calls within one output period to
     * seven periods between updates. Only consumed frames should be replaced. */
    for (unsigned r = 0; r < sizeof rates / sizeof rates[0]; ++r) {
        memset(&split, 0, sizeof split);
        unsigned consumed = 0, source = 0;
        for (unsigned step = 0; step < 800; ++step) {
            unsigned n = sc2_pcm_refill(&split, rates[r]);
            assert(n <= 11025);
            sc2_pcm_push(&split, tone, n, rates[r]);
            source += n;
            unsigned queued = split.write - split.read;
            assert(queued >= split.target - 6 && queued <= split.target + 6);
            assert(sc2_pcm_refill(&split, rates[r]) == 0);
            for (unsigned block = 0; block < step % 8; ++block) {
                memset(mix, 0, sizeof mix);
                sc2_pcm_mix(&split, mix);
                consumed += 512;
            }
            assert(split.read == consumed && !split.dropped && !split.underruns);
            assert(fabs((source - 1) * 48000.0 / rates[r] - split.write) < 1.0);
        }
    }
    split.write = split.read + SC2_PCM_RING_FRAMES;
    assert(sc2_pcm_refill(&split, 44100) == 0);

    /* Synthetic 14 s stretch at ~10 FPS, then recovery. The fixed baseline
     * implements the 5k request rule. Identical output cadence for both. */
    memset(&whole, 0, sizeof whole);
    memset(&split, 0, sizeof split);
    split.underruns = 25; /* old loading gaps must not raise the initial target */
    split.read = split.write = UINT32_MAX - 10000;
    unsigned peak = 0;
    for (unsigned step = 0; step < 500; ++step) {
        unsigned queued = whole.write - whole.read;
        unsigned fixed = queued > 4096 - 256 ? 0 : ((4096 - queued) * 44100 + 47999) / 48000;
        unsigned adaptive = sc2_pcm_refill(&split, 44100);
        if (!step) assert(adaptive == fixed);
        if (split.target > peak) peak = split.target;
        assert(split.target >= SC2_PCM_TARGET && split.target <= SC2_PCM_MAX_TARGET);
        sc2_pcm_push(&whole, tone, fixed, 44100);
        sc2_pcm_push(&split, tone, adaptive, 44100);
        unsigned periods = step < 140 ? 7 + step % 6 : 3;
        for (unsigned i = 0; i < periods; ++i) {
            memset(mix, 0, sizeof mix);
            sc2_pcm_mix(&whole, mix);
            memset(mix, 0, sizeof mix);
            sc2_pcm_mix(&split, mix);
        }
    }
    printf("underruns: fixed=%u adaptive=%u peak=%u final=%u dropped=%u\n",
           whole.underruns, split.underruns - 25, peak, split.target, split.dropped);
    assert(whole.underruns > 80 && split.underruns - 25 < 5);
    assert(!split.dropped && peak > SC2_PCM_TARGET && split.target == SC2_PCM_TARGET);

    /* Repeated long gaps must never overrun the mixer scratch buffer. */
    for (unsigned i = 0; i < 10; ++i) {
        split.read = split.write;
        ++split.underruns;
        assert(sc2_pcm_refill(&split, 96000) <= 11025);
        assert(split.target <= SC2_PCM_MAX_TARGET);
    }
    assert(split.target == SC2_PCM_MAX_TARGET);
}
