#include "ps4_diagnostics.h"
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef SC2_DIAG_ROOT
#define SC2_DIAG_ROOT "/data/sc2/"
#endif

__thread const char *ps4_thread_role;
int ps4_debug_enabled;
int ps4_fps_sampling;
static int audio_fd = -1;
static int debug_fd = -1, sample_fd = -1;
static volatile sig_atomic_t fatal;
const char *ps4_campaign_label;

static void line(int fd, const char *msg) {
    if (fd < 0 || !msg) return;
    (void)write(fd, msg, strlen(msg));
    (void)write(fd, "\n", 1);
}

static int flag_present(const char *path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    close(fd);
    return 1;
}

void ps4_diagnostics_init(void) {
    ps4_debug_enabled = flag_present(SC2_DIAG_ROOT "debug.flag") ||
                        access(SC2_DIAG_ROOT "profile.flag", F_OK) == 0 ||
                        access(SC2_DIAG_ROOT "scene-probes.flag", F_OK) == 0 ||
                        access(SC2_DIAG_ROOT "layer-probe.flag", F_OK) == 0 ||
                        getenv("SC2_PROFILE_GUEST") != NULL;
    if (ps4_debug_enabled)
        debug_fd = open(SC2_DIAG_ROOT "recomp.log", O_WRONLY | O_CREAT | O_TRUNC | O_APPEND, 0666);
    if (access(SC2_DIAG_ROOT "fps-sample.flag", F_OK) == 0)
        sample_fd = open(SC2_DIAG_ROOT "fps.log", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    ps4_fps_sampling = sample_fd >= 0;
    int flag = open(SC2_DIAG_ROOT "audio-sample.flag", O_RDONLY);
    if (flag >= 0 || ps4_debug_enabled) {
        if (flag >= 0) close(flag);
        audio_fd = open(SC2_DIAG_ROOT "audio-sample.log", O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (audio_fd < 0)
            audio_fd = open(SC2_DIAG_ROOT "Users/audio-sample.log", O_WRONLY | O_CREAT | O_TRUNC, 0666);
        line(audio_fd, "[audio] boot");
    }
}

int ps4_audio_sampling(void) { return audio_fd >= 0; }

void ps4_audio_log(const char *msg) {
    line(audio_fd, msg);
}

/* Fault reports survive the next boot. Opening only on failure avoids touching
 * the filesystem during normal play, even with repeated status messages. */
void ps4_fault(const char *msg) {
    int fd = open(SC2_DIAG_ROOT "crash.log", O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd >= 0) {
        if (ps4_campaign_label) {
            (void)write(fd, "[campaign] ", 11);
            line(fd, ps4_campaign_label);
        }
        line(fd, msg);
        close(fd);
    }
    line(debug_fd, msg);
}

void ps4_fatal(const char *msg) {
    fatal = 1; /* Include the guest call ring and remaining crash diagnostics. */
    ps4_fault(msg);
}

void ps4_trace(const char *msg) {
    if (fatal) ps4_fault(msg);
    else if (ps4_debug_enabled) line(debug_fd, msg);
}

void ps4_fps_sample(uint64_t frame, uint64_t now_us) {
    static uint64_t previous, last_frame;
    if (!ps4_fps_sampling) return;
    if (previous && now_us > previous && frame > last_frame) {
        char buf[128];
        double ms = (now_us - previous) / (1000.0 * (frame - last_frame));
        snprintf(buf, sizeof(buf), "[real-fps] #%llu avg_ms=%.1f fps=%.2f (frames=%llu)",
                 (unsigned long long)frame, ms, 1000.0 / ms, (unsigned long long)(frame - last_frame));
        line(sample_fd, buf);
    }
    previous = now_us;
    last_frame = frame;
}
