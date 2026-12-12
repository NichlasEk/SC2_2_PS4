/* Included by the mixer for the asynchronous audio experiment. The guest
 * never shares a CPU context with the worker. Audio imports admit one mix
 * job only when the submitting update is the sole active FMOD call. */
#ifdef __PS4__
#include "ps4_guest_profile.h"
#include "ps4_diagnostics.h"
#endif

static uint64_t audio_now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}

static struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    pthread_t thread;
    unsigned calls, frames, mixed_channels, query_waiters;
    int started, failed, stop, running, joining;
    uint64_t queued_at, idle_since, idle_total, cpu, jobs, sync, gate_wait, wake;
    uint64_t job_end_clock, clock_mismatches, status_mismatches;
    uint8_t known_playing[MAX_CANAUX]; /* 0 unknown, 1 stopped, 2 playing */
    uint32_t pending_rel[64];
    unsigned pending_rel_n;
    int clock_ok;
} audio = { .mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER };
static uint64_t update_wait;

/* All fields are protected by audio.mu. Attribute waits at completion, as
 * for gate_wait. Import names point into the static FMOD table. */
typedef struct {
    const char *method;
    uint32_t caller;
    unsigned waits, early_answers, open_state_answers, delay_answers, dsp_clock_answers, known_answers;
    uint64_t longest_us, queued_before_us;
    int on_presenter;
} GateSample;
static GateSample gate_sample;
static int sampling_gate;
static pthread_t gate_presenter;

/* Called with X.mu before handing this block to the worker. Use an
 * integer upper bound on the cursor so fractional rates round safely. */
static uint8_t known_block_status(const canal_t *ch, unsigned frames)
{
    if (!ch->vivant || !ch->joue) return 1;
    if (ch->pause) return 2;
    if (ch->dsp) return 0;
    const son_t *sound = &X.s[ch->son];
    if (!sound->vivant || !sound->frames) return 0;
    uint64_t end_clock = X.horloge + frames;
    if (end_clock < X.horloge) return 0;
    if (ch->debut > X.horloge && ch->debut >= end_clock) return 2;
    if (ch->fin && ch->fin < end_clock) return 0;

    double step = (ch->freq > 0 ? ch->freq : (float)sound->rate) / (double)X.freq;
    if (!(step >= 0 && step <= UINT32_MAX && ch->pos >= 0 && ch->pos < sound->frames))
        return 0;
    /* Infinite loop with no scheduled end stays playing across the whole block
     * (verified after each job via status_mismatches). */
    if ((ch->mode & (M_LOOP_NORMAL | M_LOOP_BIDI)) && ch->boucles < 0)
        return 2;
    uint64_t limit = sound->frames;
    if ((ch->mode & (M_LOOP_NORMAL | M_LOOP_BIDI)) && ch->boucles && ch->bfin)
        if ((uint64_t)ch->bfin + 1 < limit) limit = (uint64_t)ch->bfin + 1;
    /* Use tight upper bound on end position (+2 frames margin for rounding);
     * for streaming Vorbis sounds sound->frames is the full stream length and
     * any unexpected early EOF is caught by status_mismatches. */
    double end_pos = ch->pos + (double)frames * step + 2.0;
    return end_pos < (double)limit ? 2 : 0;
}

static void publish_mixed_channels(unsigned count)
{
    pthread_mutex_lock(&audio.mu);
    audio.mixed_channels = count;
    if (audio.query_waiters) pthread_cond_broadcast(&audio.cv);
    pthread_mutex_unlock(&audio.mu);
}

int sc2_audio_enter(const char *method, CPU *c, const uint32_t *args, uint32_t *result)
{
#ifdef __PS4__
    extern const char *volatile g_ps4_wd_phase;
    g_ps4_wd_phase = "audio_mutex";
    Sc2QueryTiming *timing = sc2_query_timing;
    uint64_t before_lock = timing ? sceKernelGetProcessTime() : 0;
#endif
    pthread_mutex_lock(&audio.mu);
#ifdef __PS4__
    g_ps4_wd_phase = "guest";
    if (timing) {
        ++timing->entries;
        timing->before_gate += before_lock - timing->import_start;
        timing->lock_us += sceKernelGetProcessTime() - before_lock;
    }
#endif
    /* The worker reads sound lifetime but never changes it. Other FMOD
     * imports that create or release sounds still wait for the full job. */
    if (audio.frames && !strcmp(method, "Sound::getOpenState")) {
        *result = s_getOpenState(c, args);
        if (sampling_gate) ++gate_sample.open_state_answers;
        pthread_mutex_unlock(&audio.mu);
        return 1;
    }
    if (audio.frames && !strcmp(method, "Sound::release")) {
        static uint32_t pending_rel_guard_unused; (void)pending_rel_guard_unused;
        if (audio.pending_rel_n < 64u) {
            audio.pending_rel[audio.pending_rel_n++] = args[0];
            *result = 0;
            pthread_mutex_unlock(&audio.mu);
            return 1;
        }
    }
#ifdef __PS4__
    if (audio.frames && !strcmp(method, "System::createSound")) {
        pthread_mutex_unlock(&audio.mu);
        *result = m_createSound(c, args);
        return 1;
    }
#endif
    if (audio.frames && !audio.clock_mismatches && !strcmp(method, "System::getDSPClock")) {
        write_dsp_clock(args, audio.job_end_clock);
        *result = 0;
        if (sampling_gate) ++gate_sample.dsp_clock_answers;
        pthread_mutex_unlock(&audio.mu);
        return 1;
    }
    if (audio.frames) {
        uint64_t start = audio_now();
        uint64_t queued = audio.queued_at;
        unsigned slot = MAX_CANAUX;
        sc2_audio_fn query = NULL;
        if (!strcmp(method, "Channel::isPlaying")) query = c_isPlaying;
        else if (!strcmp(method, "Channel::getDelay")) query = c_getDelay;
        if (query)
            slot = (unsigned)sc2_fmod_index(args[0], G_CHANNEL) & 0xffffu;
        if (query == c_getDelay && slot < MAX_CANAUX) {
            /* c_getDelay only reads ch->debut/ch->fin, which the mixer never mutates;
             * handle lifetime and generation are stable for the duration of this job. */
            *result = c_getDelay(c, args);
            if (sampling_gate) ++gate_sample.delay_answers;
            pthread_mutex_unlock(&audio.mu);
            return 1;
        }
        /* Scalar property getters/setters that never allocate, free, or invalidate handles. */
        {
            sc2_audio_fn fast = NULL;
            if (!strcmp(method, "Channel::set3DAttributes")) fast = c_set3DAttributes;
            else if (!strcmp(method, "Channel::getPosition")) fast = c_getPosition;
            else if (!strcmp(method, "Channel::setVolume")) fast = c_setVolume;
            else if (!strcmp(method, "Channel::getVolume")) fast = c_getVolume;
            else if (!strcmp(method, "Channel::setMute")) fast = c_setMute;
            else if (!strcmp(method, "Channel::getMute")) fast = c_getMute;
            else if (!strcmp(method, "Channel::setPaused")) fast = c_setPaused;
            else if (!strcmp(method, "Channel::getPaused")) fast = c_getPaused;
            else if (!strcmp(method, "Channel::setPan")) fast = c_setPan;
            else if (!strcmp(method, "Channel::setFrequency")) fast = c_setFrequency;
            else if (!strcmp(method, "Channel::getFrequency")) fast = c_getFrequency;
            else if (!strcmp(method, "Channel::set3DPanLevel")) fast = c_set3DPanLevel;
            else if (!strcmp(method, "Channel::get3DPanLevel")) fast = c_get3DPanLevel;
            else if (!strcmp(method, "Channel::set3DOcclusion")) fast = c_set3DOcclusion;
            else if (!strcmp(method, "Channel::get3DOcclusion")) fast = c_get3DOcclusion;
            else if (!strcmp(method, "Channel::getAudibility")) fast = c_getAudibility;
            else if (!strcmp(method, "Channel::getMode")) fast = c_getMode;
            else if (!strcmp(method, "Channel::setLoopCount")) fast = c_setLoopCount;
            else if (!strcmp(method, "Channel::setLoopPoints")) fast = c_setLoopPoints;
            else if (!strcmp(method, "Channel::getLoopCount")) fast = c_getLoopCount;
            else if (!strcmp(method, "Channel::getLoopPoints")) fast = c_getLoopPoints;
            else if (!strcmp(method, "Channel::getUserData")) fast = c_getUserData;
            else if (!strcmp(method, "Channel::getSystemObject")) fast = c_getSystemObject;
            else if (!strcmp(method, "System::set3DListenerAttributes")) fast = m_set3DListenerAttributes;
            else if (!strcmp(method, "ChannelGroup::setVolume")) fast = g_setVolume;
            else if (!strcmp(method, "ChannelGroup::getVolume")) fast = g_getVolume;
            else if (!strcmp(method, "ChannelGroup::setMute")) fast = g_setMute;
            else if (!strcmp(method, "Sound::getLength")) fast = s_getLength;
            else if (!strcmp(method, "Sound::getDefaults")) fast = s_getDefaults;
            else if (!strcmp(method, "Sound::getFormat")) fast = s_getFormat;
            else if (!strcmp(method, "Sound::getMode")) fast = s_getMode;
            else if (!strcmp(method, "Sound::getLoopPoints")) fast = s_getLoopPoints;
            else if (!strcmp(method, "Sound::setLoopCount")) fast = s_setLoopCount;
            else if (!strcmp(method, "Sound::setLoopPoints")) fast = s_setLoopPoints;
            else if (!strcmp(method, "Sound::getLoopCount")) fast = s_getLoopCount;
            if (fast) {
                *result = fast(c, args);
                pthread_mutex_unlock(&audio.mu);
                return 1;
            }
        }
        if (query == c_isPlaying && slot < MAX_CANAUX && slot >= audio.mixed_channels &&
            !audio.status_mismatches && audio.known_playing[slot]) {
            canal_t *ch = canal_de(args[0]); /* lifetime and generation are stable in this job */
            if (ch && args[1]) wr8(args[1], audio.known_playing[slot] == 2);
            *result = ch ? 0 : ERR_INVALID_HANDLE;
            if (sampling_gate) ++gate_sample.known_answers;
            pthread_mutex_unlock(&audio.mu);
            return 1;
        }
        int blocked = audio.mixed_channels <= slot;
        if (blocked) {
            if (slot < MAX_CANAUX) ++audio.query_waiters;
#ifdef __PS4__
            extern const char *volatile g_ps4_wd_phase;
            g_ps4_wd_phase = method;
            uint64_t before_wait = timing ? sceKernelGetProcessTime() : 0;
#endif
            while (audio.frames && audio.mixed_channels <= slot)
                pthread_cond_wait(&audio.cv, &audio.mu);
#ifdef __PS4__
            g_ps4_wd_phase = "guest";
            if (timing) timing->condition_us += sceKernelGetProcessTime() - before_wait;
#endif
            if (slot < MAX_CANAUX) --audio.query_waiters;
        }
        uint64_t waited = audio_now() - start;
        if (blocked) audio.gate_wait += waited;
        if (blocked && sampling_gate) {
            ++gate_sample.waits;
            if (!gate_sample.method || waited > gate_sample.longest_us) {
                gate_sample.method = method;
                gate_sample.caller = rd32(c->esp);
                gate_sample.longest_us = waited;
                gate_sample.queued_before_us = start - queued;
                gate_sample.on_presenter = pthread_equal(pthread_self(), gate_presenter) != 0;
            }
        }
        if (audio.frames && slot < audio.mixed_channels) {
            /* The worker has finished this slot. Guest mutations remain gated
             * until the job ends. Revalidate the handle generation as usual. */
            *result = query(c, args);
            if (sampling_gate) {
                if (query == c_getDelay) ++gate_sample.delay_answers;
                else ++gate_sample.early_answers;
            }
            pthread_mutex_unlock(&audio.mu);
            return 1;
        }
    }
    ++audio.calls;
    pthread_mutex_unlock(&audio.mu);
    return 0;
}

void sc2_audio_leave(void)
{
    pthread_mutex_lock(&audio.mu);
    if (--audio.calls == 0 && audio.frames) pthread_cond_broadcast(&audio.cv);
    pthread_mutex_unlock(&audio.mu);
}

static uint64_t audio_cpu(clockid_t id, int *valid)
{
    struct timespec t;
    if (!*valid || clock_gettime(id, &t)) { *valid = 0; return 0; }
    return (uint64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}

static void *audio_loop(void *unused)
{
#ifdef __PS4__
    ps4_thread_role = "mixer";
#endif
    (void)unused;
    clockid_t id = CLOCK_THREAD_CPUTIME_ID;
    int valid = 1;
#ifdef __PS4__
    extern void ps4_pin_cores(uint64_t mask);
    ps4_pin_cores(0x20u); /* Pin FMOD audio mixer to dedicated Jaguar Core 5 */
    valid = scePthreadGetcpuclockid(scePthreadSelf(), &id) == 0;
#endif
    pthread_mutex_lock(&audio.mu);
    audio.clock_ok = valid;
    for (;;) {
        audio.idle_since = audio_now();
        while ((!audio.frames || audio.calls) && !(audio.stop && !audio.frames))
            pthread_cond_wait(&audio.cv, &audio.mu);
        uint64_t start = audio_now();
        audio.idle_total += start - audio.idle_since;
        audio.idle_since = 0;
        if (!audio.frames) break;
        audio.wake += start - audio.queued_at;
        uint32_t n = audio.frames;
        audio.running = 1;
        pthread_mutex_unlock(&audio.mu);
        uint64_t first = audio_cpu(id, &valid);
        pthread_mutex_lock(&X.mu);
        mixer(NULL, n);
        uint64_t end_clock = X.horloge;
        pthread_mutex_unlock(&X.mu);
        uint64_t last = audio_cpu(id, &valid);
        pthread_mutex_lock(&audio.mu);
        audio.clock_ok = valid && last >= first;
        if (audio.clock_ok) audio.cpu += last - first;
        for (unsigned i = 0; i < MAX_CANAUX; ++i) {
            uint8_t known = audio.known_playing[i];
            if (known && known != (X.c[i].vivant && X.c[i].joue ? 2 : 1))
                ++audio.status_mismatches;
        }
        if (end_clock != audio.job_end_clock) ++audio.clock_mismatches;
        ++audio.jobs;
        while (audio.pending_rel_n) {
            uint32_t rel_batch[64];
            unsigned rn = audio.pending_rel_n;
            memcpy(rel_batch, audio.pending_rel, rn * sizeof(uint32_t));
            audio.pending_rel_n = 0;
            pthread_mutex_unlock(&audio.mu);
            for (unsigned ri = 0; ri < rn; ++ri) {
                uint32_t a1[1] = { rel_batch[ri] };
                s_release(NULL, a1);
            }
            pthread_mutex_lock(&audio.mu);
        }
        audio.frames = 0;
        audio.running = 0;
        pthread_cond_broadcast(&audio.cv);
    }
    pthread_mutex_unlock(&audio.mu);
    return NULL;
}

static int queue_mix(uint32_t n)
{
    int queued = 0;
    pthread_mutex_lock(&audio.mu);
    if (X.fini || audio.calls != 1 || audio.stop || audio.failed || sc2_audio_has_effect() ||
        (X.rolloff && X.rolloff != 0x009e4f10u)) goto done;
    for (unsigned i = 0; i < MAX_CANAUX; ++i)
        if (X.c[i].joue && !X.c[i].pause && X.c[i].dsp) goto done;
    if (!audio.started) {
        int rc = pthread_create(&audio.thread, NULL, audio_loop, NULL);
        if (rc) {
            audio.failed = 1;
            sc2_log("[audio-worker] create failed rc=%d", rc);
            goto done;
        }
        audio.started = 1;
        sc2_log("[audio-worker] started");
    }
    audio.queued_at = audio_now();
    audio.mixed_channels = 0;
    audio.frames = n > MAX_MIX_FRAMES ? MAX_MIX_FRAMES : n;
    audio.job_end_clock = X.horloge + audio.frames;
    for (unsigned i = 0; i < MAX_CANAUX; ++i)
        audio.known_playing[i] = known_block_status(&X.c[i], audio.frames);
    queued = 1;
done:
    if (!queued) ++audio.sync;
    pthread_mutex_unlock(&audio.mu);
    return queued;
}

void sc2_audio_worker_stop(void)
{
    pthread_mutex_lock(&audio.mu);
    audio.stop = 1;
    while (audio.joining) pthread_cond_wait(&audio.cv, &audio.mu);
    if (audio.started) {
        audio.joining = 1;
        pthread_cond_broadcast(&audio.cv);
        pthread_mutex_unlock(&audio.mu);
        pthread_join(audio.thread, NULL);
        pthread_mutex_lock(&audio.mu);
        audio.started = audio.joining = 0;
        pthread_cond_broadcast(&audio.cv);
    }
    pthread_mutex_unlock(&audio.mu);
}

void sc2_audio_sample(uint32_t frame, int begin)
{
    typedef struct {
        uint64_t cpu, idle, wait, gate, wake, jobs, sync;
        int valid;
    } Sample;
    static Sample first;
    pthread_mutex_lock(&audio.mu);
    uint64_t idle = audio.idle_total;
    if (audio.idle_since) idle += audio_now() - audio.idle_since;
    Sample s = { audio.cpu, idle, __atomic_load_n(&update_wait, __ATOMIC_RELAXED),
                 audio.gate_wait, audio.wake, audio.jobs, audio.sync,
                 audio.clock_ok && !audio.running };
    GateSample gate = gate_sample;
    uint64_t clock_mismatches = audio.clock_mismatches, status_mismatches = audio.status_mismatches;
    sampling_gate = begin;
    if (begin) {
        gate_sample = (GateSample){0};
        gate_presenter = pthread_self();
    }
    pthread_mutex_unlock(&audio.mu);
    if (begin) { first = s; return; }
    /* A job straddling a sample boundary has no exact interval CPU delta. */
    sc2_log("[audio-worker] #%u jobs=%llu sync=%llu mix_cpu_us=%lld audio_wait_us=%llu fmod_gate_us=%llu worker_idle_us=%llu wake_us=%llu early_isplaying=%u early_openstate=%u early_getdelay=%u early_dspclock=%u clock_mismatches=%llu known_playing=%u status_mismatches=%llu",
            frame, (unsigned long long)(s.jobs-first.jobs), (unsigned long long)(s.sync-first.sync),
            first.valid && s.valid ? (long long)(s.cpu-first.cpu) : -1LL,
            (unsigned long long)(s.wait-first.wait), (unsigned long long)(s.gate-first.gate),
            (unsigned long long)(s.idle-first.idle), (unsigned long long)(s.wake-first.wake), gate.early_answers, gate.open_state_answers, gate.delay_answers,
            gate.dsp_clock_answers, (unsigned long long)clock_mismatches, gate.known_answers,
            (unsigned long long)status_mismatches);
    if (gate.waits)
        sc2_log("[audio-gate] #%u waits=%u longest_us=%llu method=%s guest_ret=%08x presenter=%d queued_before_us=%llu",
                frame, gate.waits, (unsigned long long)gate.longest_us, gate.method, gate.caller,
                gate.on_presenter, (unsigned long long)gate.queued_before_us);
}
