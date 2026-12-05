/* Included by the mixer for the asynchronous audio experiment. The guest
 * never shares a CPU context with the worker. Audio imports admit one mix
 * job only when the submitting update is the sole active FMOD call. */
#ifdef __PS4__
#include <orbis/libkernel.h>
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
    unsigned calls, frames;
    int started, failed, stop, running, joining;
    uint64_t queued_at, idle_since, idle_total, cpu, jobs, sync, gate_wait, wake;
    int clock_ok;
} audio = { .mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER };
static uint64_t update_wait;

void sc2_audio_enter(void)
{
    pthread_mutex_lock(&audio.mu);
    if (audio.frames) {
        uint64_t start = audio_now();
        while (audio.frames) pthread_cond_wait(&audio.cv, &audio.mu);
        audio.gate_wait += audio_now() - start;
    }
    ++audio.calls;
    pthread_mutex_unlock(&audio.mu);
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
    (void)unused;
    clockid_t id = CLOCK_THREAD_CPUTIME_ID;
    int valid = 1;
#ifdef __PS4__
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
        pthread_mutex_unlock(&X.mu);
        uint64_t last = audio_cpu(id, &valid);
        pthread_mutex_lock(&audio.mu);
        audio.clock_ok = valid && last >= first;
        if (audio.clock_ok) audio.cpu += last - first;
        ++audio.jobs;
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
    if (audio.calls != 1 || audio.stop || audio.failed || sc2_audio_has_effect() ||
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
    audio.frames = n;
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
    pthread_mutex_unlock(&audio.mu);
    if (begin) { first = s; return; }
    /* A job straddling a sample boundary has no exact interval CPU delta. */
    sc2_log("[audio-worker] #%u jobs=%llu sync=%llu mix_cpu_us=%lld audio_wait_us=%llu fmod_gate_us=%llu worker_idle_us=%llu wake_us=%llu",
            frame, (unsigned long long)(s.jobs-first.jobs), (unsigned long long)(s.sync-first.sync),
            first.valid && s.valid ? (long long)(s.cpu-first.cpu) : -1LL,
            (unsigned long long)(s.wait-first.wait), (unsigned long long)(s.gate-first.gate),
            (unsigned long long)(s.idle-first.idle), (unsigned long long)(s.wake-first.wake));
}
