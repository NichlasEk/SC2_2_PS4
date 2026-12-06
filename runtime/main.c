#include "recomp_cpu.h"
#include "recomp_hal.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef __PS4__
#include <fcntl.h>
#include <signal.h>
#include <orbis/libkernel.h>
static int g_ps4_debug_log = 0;
static int g_ps4_log_fd = -1;
void ps4_trace(const char *msg) {
    if (!g_ps4_debug_log || !msg) return;
    if (g_ps4_log_fd < 0) {
        g_ps4_log_fd = open("/data/sc2/recomp.log", O_WRONLY | O_CREAT | O_APPEND, 0666);
    }
    if (g_ps4_log_fd >= 0) {
        size_t n = strlen(msg);
        if (n) (void)write(g_ps4_log_fd, msg, n);
        (void)write(g_ps4_log_fd, "\n", 1);
    }
}
void ps4_log_memory(const char *event)
{
    size_t flexible = 0, largest = 0;
    off_t offset = 0;
    int fr = sceKernelAvailableFlexibleMemorySize((size_t)&flexible);
    int dr = sceKernelAvailableDirectMemorySize(0, (off_t)sceKernelGetDirectMemorySize(),
                                               16384, (off_t)&offset, (size_t)&largest);
    char line[160];
    snprintf(line, sizeof line, "[memory-pools] event=%s flex_rc=%d flexible_bytes=%zu direct_rc=%d largest_direct_bytes=%zu",
             event, fr, flexible, dr, largest);
    ps4_trace(line);
}
volatile int g_ps4_draw_stage = 0;
volatile uint64_t g_ps4_wd_frame = 0;
const char *volatile g_ps4_wd_phase = "boot";
const char *volatile g_ps4_wd_flip_stage = "idle";
volatile uint32_t g_ps4_wd_detail = 0;
volatile uint32_t g_ps4_wd_ret = 0;
/* Flag-gated 500-sample SA_SIGINFO CPU PC profiler (only active if /data/sc2/profile.flag exists) */
#define PS4_PROF_SAMPLES 500
static volatile int g_ps4_prof_active = 0;
static volatile int g_ps4_prof_count = 0;
static uintptr_t g_ps4_prof_pcs[PS4_PROF_SAMPLES];

static void ps4_wd_sigusr1(int sig, siginfo_t *si, void *uctx) {
    (void)sig; (void)si;
    uintptr_t ref = (uintptr_t)&ps4_wd_sigusr1;
    uintptr_t base = ref & ~(uintptr_t)0xFFFFFu;
    if (g_ps4_prof_active) {
        int idx = g_ps4_prof_count;
        if (idx < PS4_PROF_SAMPLES) {
            uintptr_t hit = 0;
            if (uctx) {
                const uintptr_t *words = (const uintptr_t *)uctx;
                /* Scan FreeBSD ucontext_t/mcontext_t for exact interrupted RIP in sc2_recomp.elf */
                for (int w = 4; w < 48; ++w) {
                    uintptr_t a = words[w];
                    if (a >= base + 0x1000u && a < base + 0x8000000u && (a < ref || a > ref + 0x400u)) {
                        hit = a - base;
                        break;
                    }
                }
            }
            g_ps4_prof_pcs[idx] = hit;
            g_ps4_prof_count = idx + 1;
        }
        return;
    }
    void **fp = (void **)__builtin_frame_address(0);
    uintptr_t bt[10] = { 0 };
    for (int i = 0; i < 10 && fp && ((uintptr_t)fp & 7u) == 0 && (uintptr_t)fp > 0x10000u; ++i) {
        bt[i] = (uintptr_t)fp[1];
        void **next = (void **)fp[0];
        if (next <= fp || (uintptr_t)next - (uintptr_t)fp > 0x100000u) break;
        fp = next;
    }
    char m[320];
    snprintf(m, sizeof(m), "[WATCHDOG-BT] ref=%p bt=%lx,%lx,%lx,%lx,%lx,%lx,%lx,%lx,%lx,%lx",
             (void *)&ps4_wd_sigusr1,
             (unsigned long)bt[0], (unsigned long)bt[1], (unsigned long)bt[2],
             (unsigned long)bt[3], (unsigned long)bt[4], (unsigned long)bt[5],
             (unsigned long)bt[6], (unsigned long)bt[7], (unsigned long)bt[8],
             (unsigned long)bt[9]);
    ps4_trace(m);
}
static void ps4_prof_dump(uint64_t f0, uint64_t f1) {
    int n = g_ps4_prof_count;
    char m[256];
    snprintf(m, sizeof(m), "[CPU-PROF] done samples=%d frames=%llu..%llu ref=%p",
             n, (unsigned long long)f0, (unsigned long long)f1, (void *)&ps4_wd_sigusr1);
    ps4_trace(m);
    static uintptr_t uniq[PS4_PROF_SAMPLES];
    static int cnt[PS4_PROF_SAMPLES];
    int nu = 0;
    for (int i = 0; i < n; ++i) {
        uintptr_t v = g_ps4_prof_pcs[i];
        int found = -1;
        for (int j = 0; j < nu; ++j) if (uniq[j] == v) { found = j; break; }
        if (found >= 0) cnt[found]++;
        else { uniq[nu] = v; cnt[nu] = 1; nu++; }
    }
    for (int rank = 0; rank < 25 && rank < nu; ++rank) {
        int best = rank;
        for (int j = rank + 1; j < nu; ++j) if (cnt[j] > cnt[best]) best = j;
        uintptr_t tu = uniq[rank]; uniq[rank] = uniq[best]; uniq[best] = tu;
        int tc = cnt[rank]; cnt[rank] = cnt[best]; cnt[best] = tc;
        snprintf(m, sizeof(m), "[CPU-PROF-RIP] #%02d off=0x%lx hits=%d (%.1f%%)",
                 rank + 1, (unsigned long)uniq[rank], cnt[rank], n ? (100.0 * cnt[rank] / n) : 0.0);
        ps4_trace(m);
    }
}
static void *ps4_hang_watchdog_thread(void *arg) {
    (void)arg;
    extern pthread_t g_recomp_main_thread;
    uint64_t last_frame = 0;
    int stalled_sec = 0;
    FILE *pf = fopen("/data/sc2/profile.flag", "r");
    int prof_done = (pf == NULL);
    if (pf) fclose(pf);
    for (;;) {
        if (!prof_done && g_ps4_wd_frame >= 1100) {
            prof_done = 1;
            uint64_t f0 = g_ps4_wd_frame;
            g_ps4_prof_count = 0;
            g_ps4_prof_active = 1;
            for (int s = 0; s < PS4_PROF_SAMPLES; ++s) {
                pthread_kill(g_recomp_main_thread, SIGUSR1);
                usleep(10000);
            }
            g_ps4_prof_active = 0;
            usleep(20000);
            ps4_prof_dump(f0, g_ps4_wd_frame);
            continue;
        }
        sleep(2);
        uint64_t cur = g_ps4_wd_frame;
        if (cur <= 10) {
            last_frame = cur;
            stalled_sec = 0;
            continue;
        }
        if (cur != last_frame) {
            last_frame = cur;
            stalled_sec = 0;
        } else {
            stalled_sec += 2;
            if (stalled_sec >= 20 && (stalled_sec % 12) == 0) {
                char m[256];
                const char *ph = g_ps4_wd_phase;
                const char *fl = g_ps4_wd_flip_stage;
                snprintf(m, sizeof(m),
                         "[WATCHDOG] HANG frame=%llu stalled=%ds phase=%s flip=%s draw_stage=%d detail=0x%08x ret=0x%08x",
                         (unsigned long long)cur, stalled_sec, ph ? ph : "?", fl ? fl : "?",
                         g_ps4_draw_stage, (unsigned)g_ps4_wd_detail, (unsigned)g_ps4_wd_ret);
                ps4_trace(m);
                if (stalled_sec == 24) {
                    pthread_kill(g_recomp_main_thread, SIGUSR1);
                }
            }
        }
    }
    return NULL;
}
static void ps4_crash_sig(int sig) {
    void **fp = (void **)__builtin_frame_address(0);
    uintptr_t bt[6] = { 0 };
    for (int i = 0; i < 6 && fp && ((uintptr_t)fp & 7u) == 0 && (uintptr_t)fp > 0x10000u; ++i) {
        bt[i] = (uintptr_t)fp[1];
        void **next = (void **)fp[0];
        if (next <= fp || (uintptr_t)next - (uintptr_t)fp > 0x100000u) break;
        fp = next;
    }
    char m[256];
    snprintf(m, sizeof(m), "[CRASH] signal=%d draw_stage=%d main=%p bt=%lx,%lx,%lx,%lx,%lx,%lx",
             sig, g_ps4_draw_stage, (void *)&ps4_crash_sig,
             (unsigned long)bt[0], (unsigned long)bt[1], (unsigned long)bt[2],
             (unsigned long)bt[3], (unsigned long)bt[4], (unsigned long)bt[5]);
    ps4_trace(m);
    extern void recomp_dump_call_ring(void);
    recomp_dump_call_ring();
    _exit(128 + sig);
}
#endif

uint8_t *g_recomp_mem = NULL;
uint32_t g_recomp_mem_size = 0;
pthread_t g_recomp_main_thread;

extern void recomp_set_game_root(const char *root);

#define RECOMP_ARENA_SIZE (0x7F000000u) /* ~2 GB flat guest arena (stays < 0x80000000) */
#define RECOMP_STACK_TOP  0x04800000u
#define RECOMP_HEAP_BASE  0x05000000u

int main(int argc, char **argv) {
    g_recomp_main_thread = pthread_self();
#ifdef __PS4__
    g_ps4_debug_log = 1;
    unlink("/data/sc2/recomp.log");
    signal(SIGSEGV, ps4_crash_sig);
    signal(SIGBUS,  ps4_crash_sig);
    signal(SIGILL,  ps4_crash_sig);
    signal(SIGABRT, ps4_crash_sig);
    struct sigaction sa_usr1;
    memset(&sa_usr1, 0, sizeof(sa_usr1));
    sa_usr1.sa_handler = (void (*)(int))ps4_wd_sigusr1;
    sa_usr1.sa_flags = SA_SIGINFO | SA_RESTART;
    sigaction(SIGUSR1, &sa_usr1, NULL);
    if (freopen("/data/sc2/stderr.log", "w", stderr)) {
        setvbuf(stderr, NULL, _IONBF, 0);
    }
    if (freopen("/data/sc2/stdout.log", "w", stdout)) {
        setvbuf(stdout, NULL, _IONBF, 0);
    }
    ps4_trace("[1] SC2 main() entered");
    {
        pthread_t wd_tid;
        if (pthread_create(&wd_tid, NULL, ps4_hang_watchdog_thread, NULL) == 0) {
            pthread_detach(wd_tid);
        }
    }
    const char *root_dir = "/data/sc2";
    recomp_set_game_root(root_dir);
#ifdef SC2_PS4_LOW720
    if (setenv("SC2_GPU_PROFIL", "low720", 1) != 0) {
        ps4_trace("[quality] Low720Explicit: cannot select profile");
        return 1;
    }
    ps4_trace("[quality] Low720Explicit selected");
#else
    if (access("/data/sc2/low720.flag", F_OK) == 0 &&
        access("/data/sc2/Variables-Low720.txt", R_OK) == 0) {
        setenv("SC2_GPU_PROFIL", "low720", 1);
        ps4_trace("[quality] low720: Variables-Low720.txt");
    }
#endif
    setenv("SC2_SPIRV_PACK", "/data/sc2/sc2-spirv.pak", 0);
    setenv("SC2_VK_ANNEAU_MO", "32", 0);
    {
        int custom_args = 0;
        FILE *af = fopen("/data/sc2/sc2_args.txt", "r");
        if (af) {
            char line[512];
            if (fgets(line, sizeof(line), af)) {
                size_t n = strlen(line);
                while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' ' || line[n - 1] == '\t'))
                    line[--n] = '\0';
                if (n > 0) {
                    setenv("SC2_ARGS", line, 1);
                    ps4_trace("[args] SC2_ARGS from /data/sc2/sc2_args.txt");
                    custom_args = 1;
                }
            }
            fclose(af);
        }
        if (!custom_args) {
            setenv("SC2_ARGS", "-run Campaign/TRaynor01.SC2Map", 0);
        }
    }
#else
    const char *root_dir = "extracted/game";
    recomp_set_game_root(root_dir);
#endif
    const char *screenshot = NULL;
    int headless = 0;
    int max_frames = 0;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--headless") == 0) {
            headless = 1;
        } else if (strcmp(argv[i], "--screenshot") == 0 && i + 1 < argc) {
            screenshot = argv[++i];
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            max_frames = atoi(argv[++i]);
        } else {
            root_dir = argv[i];
            recomp_set_game_root(root_dir);
        }
    }

    if (hal_init(1280, 720, "StarCraft II (Static Recomp)", headless, screenshot, max_frames) != 0) {
        fprintf(stderr, "[recomp] HAL init failed\n");
        return 1;
    }

    RecompCpu cpu;
    memset(&cpu, 0, sizeof(cpu));
    cpu.mem_size = RECOMP_ARENA_SIZE;
#ifdef __PS4__
    ps4_trace("[2] allocating guest arena via DirectMemory (WB_ONION)");
    off_t dm_off = 0;
    void *dm_base = NULL;
    static const size_t k_arena_try[] = {
        0x50000000u,             /* 1280 MB (leaves ~3 GB DirectMemory for PS4 GPU textures + libpsbc!) */
        0x40000000u              /* 1024 MB fallback */
    };
    for (size_t ti = 0; ti < sizeof(k_arena_try) / sizeof(k_arena_try[0]); ++ti) {
        size_t want = k_arena_try[ti];
        if (sceKernelAllocateDirectMemory(0, (off_t)sceKernelGetDirectMemorySize(), want, 0x200000u, ORBIS_KERNEL_WB_ONION, &dm_off) == 0 &&
            sceKernelMapDirectMemory(&dm_base, want, 0x3, 0, dm_off, 0x200000u) == 0 && dm_base) {
            memset(dm_base, 0, want);
            cpu.mem = (uint8_t *)dm_base;
            cpu.mem_size = (uint32_t)want;
            char amsg[96];
            snprintf(amsg, sizeof(amsg), "[2] arena OK: %u MB WB_ONION", (unsigned)(want >> 20));
            ps4_trace(amsg);
            break;
        }
    }
    if (!cpu.mem) {
        cpu.mem_size = 512u * 1024u * 1024u;
        cpu.mem = (uint8_t *)calloc(1, cpu.mem_size);
        ps4_trace(cpu.mem ? "[2] arena OK: 512 MB calloc" : "[2-ERR] arena FAILED");
    }
#else
    cpu.mem = (uint8_t *)calloc(1, cpu.mem_size);
#endif
    if (!cpu.mem) {
        fprintf(stderr, "[recomp] Failed to allocate %u-byte arena\n", cpu.mem_size);
        hal_shutdown();
        return 1;
    }

    g_recomp_mem = cpu.mem;
    g_recomp_mem_size = cpu.mem_size;

    cpu.esp = RECOMP_STACK_TOP;
    cpu.heap_cursor = RECOMP_HEAP_BASE;
    cpu.fp_cw = 0x037Fu;
    cpu.mxcsr = 0x1F80u;
    cpu.fs0 = 0xFFFFFFFFu;
    cpu.fs_teb = 0x00100000u;

    /* Set up minimal TEB & TLS array at 0x00100000 for fs:[0x18] (self) & fs:[0x2C] (TLS) */
    uint32_t tls_array_va = 0x00101000u;
    uint32_t tls_slot0_va = 0x00102000u;
    mem_w32(&cpu, cpu.fs_teb + 0x00u, 0xFFFFFFFFu);
    mem_w32(&cpu, cpu.fs_teb + 0x04u, RECOMP_STACK_TOP);
    mem_w32(&cpu, cpu.fs_teb + 0x08u, RECOMP_STACK_TOP - 0x01000000u);
    mem_w32(&cpu, cpu.fs_teb + 0x18u, cpu.fs_teb);
    mem_w32(&cpu, cpu.fs_teb + 0x2Cu, tls_array_va);
    mem_w32(&cpu, tls_array_va + 0x00u, tls_slot0_va);

    char exe_path[512];
    snprintf(exe_path, sizeof(exe_path), "%s/Versions/Base15405/SC2.exe", root_dir);

#ifdef __PS4__
    ps4_trace("[3] loading SC2.exe");
#endif
    uint32_t entry = 0;
    if (recomp_load_pe_ex(&cpu, exe_path, 0, &entry) != 0) {
#ifdef __PS4__
        ps4_trace("[3-ERR] recomp_load_pe_ex FAILED");
#endif
        fprintf(stderr, "[recomp] Failed to load %s\n", exe_path);
        hal_shutdown();
        return 1;
    }

#ifdef __PS4__
    ps4_trace("[4] PE loaded OK, copying .tls and entering SC2.exe");
#endif
    /* Copy .tls template data (VA 0x034c8000, size 0x217a) into tls_slot0_va if present */
    memcpy(cpu.mem + tls_slot0_va, cpu.mem + 0x00800000u + 0x02cc8000u, 0x217au);

    push32(&cpu, RECOMP_RETURN_SENTINEL);
    fprintf(stderr, "[recomp] Entering SC2.exe @ 0x%08x (esp=0x%08x)...\n", entry, cpu.esp);
    cpu.has_halt_jmp = 1;
    if (setjmp(cpu.halt_jmp) == 0) {
        recomp_call(&cpu, entry);
    }
    cpu.has_halt_jmp = 0;
#ifdef __PS4__
    ps4_trace("[5] recomp_call returned");
#endif

    fprintf(stderr, "[recomp] Stopped: halted=%d exit_code=%u calls=%llu eax=0x%08x esp=0x%08x\n",
            cpu.halted, cpu.exit_code, (unsigned long long)cpu.call_count, cpu.eax, cpu.esp);
    { extern void recomp_dump_call_ring(void); recomp_dump_call_ring(); }

    hal_shutdown();
#ifdef __PS4__
    for (;;) sceKernelUsleep(100000u);
#endif
    _exit((int)cpu.exit_code);
}
