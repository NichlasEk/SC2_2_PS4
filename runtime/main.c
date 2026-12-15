#include "recomp_cpu.h"
#include "recomp_hal.h"
#include "net/sc2_euthersphere.h"
#include "lobby.h"
#include "frontend.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef __PS4__
#include <fcntl.h>
#include <signal.h>
#include <orbis/libkernel.h>
#include "ps4_diagnostics.h"
void ps4_log_memory(const char *event)
{
    if (!ps4_debug_enabled) return;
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
__thread int ps4_game_fiber;
uint64_t ps4_last_fiber_import;
uint64_t ps4_fiber_cs_wait;
int ps4_actor_failure;
volatile int g_ps4_draw_stage = 0;
volatile uint64_t g_ps4_wd_frame = 0;
const char *volatile g_ps4_wd_phase = "boot";
const char *volatile g_ps4_wd_flip_stage = "idle";
volatile uint32_t g_ps4_wd_detail = 0;
volatile uint32_t g_ps4_wd_ret = 0;
static void ps4_wd_sigusr1(int sig) {
    (void)sig;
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
    ps4_fault(m);
}
static void *ps4_hang_watchdog_thread(void *arg) {
#ifdef __PS4__
    ps4_thread_role = "watchdog";
#endif
    (void)arg;
    extern pthread_t g_recomp_main_thread;
    uint64_t last_frame = 0;
    int stalled_sec = 0;
    for (;;) {
        sleep(2);
        if (ps4_audio_sampling()) {
            extern void hal_sc2_audio_stats_poll(void);
            hal_sc2_audio_stats_poll();
        }
        uint64_t cur = g_ps4_wd_frame;
        extern int sc2_ps4_audio_gameplay;
        int playing = __atomic_load_n(&sc2_ps4_audio_gameplay, __ATOMIC_RELAXED);
        if (playing) __atomic_store_n(&ps4_actor_failure, 0, __ATOMIC_RELAXED);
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
            if (stalled_sec >= 8 && !playing &&
                __atomic_exchange_n(&ps4_actor_failure, 0, __ATOMIC_ACQUIRE)) {
                ps4_fault("[load] Actor global config failed, returning to menu");
                if (frontend_recover_load() < 0)
                    ps4_fault("[load] Could not return to menu");
            }
            if (ps4_audio_sampling() && stalled_sec % 6 == 0) {
                char diagnostic[192];
                uint64_t last = __atomic_load_n(&ps4_last_fiber_import, __ATOMIC_RELAXED);
                const char *phase = g_ps4_wd_phase;
                snprintf(diagnostic, sizeof diagnostic,
                         "[load] frame=%llu stalled=%d phase=%.32s last_wait=%08x/%08x fiber=%08x/%08x",
                         (unsigned long long)cur, stalled_sec, phase ? phase : "?",
                         (unsigned)g_ps4_wd_detail, (unsigned)g_ps4_wd_ret,
                         (unsigned)(last >> 32), (unsigned)last);
                ps4_audio_log(diagnostic);
            }
            if (stalled_sec >= 20 && (stalled_sec % 12) == 0) {
                char m[256];
                const char *ph = g_ps4_wd_phase;
                const char *fl = g_ps4_wd_flip_stage;
                uint64_t last = __atomic_load_n(&ps4_last_fiber_import, __ATOMIC_RELAXED);
                uint64_t cs = __atomic_load_n(&ps4_fiber_cs_wait, __ATOMIC_RELAXED);
                extern const char *recomp_import_name(uint32_t idx);
                const char *name = last ? recomp_import_name((uint32_t)(last >> 32)) : NULL;
                snprintf(m, sizeof(m),
                         "[WATCHDOG] HANG frame=%llu stalled=%ds phase=%.32s flip=%.12s draw_stage=%d last_wait=%08x/%08x fiber=%.36s/%08x cs_wait=%08x tid=%u",
                         (unsigned long long)cur, stalled_sec, ph ? ph : "?", fl ? fl : "?",
                         g_ps4_draw_stage, (unsigned)g_ps4_wd_detail, (unsigned)g_ps4_wd_ret,
                         name ? name : "?", (uint32_t)last, (uint32_t)(cs >> 32), (uint32_t)cs);
                ps4_fault(m);
                if (stalled_sec == 24) {
                    pthread_kill(g_recomp_main_thread, SIGUSR1);
                }
            }
        }
    }
    return NULL;
}
extern uint32_t g_recomp_mem_size;
static int ps4_rematch_boot;
static uint32_t ps4_main_tid;
static void ps4_crash_sig(int sig) {
    extern uint32_t recomp_cur_tid(void);
    extern void recomp_dump_call_ring(void);
    extern volatile uint32_t g_mt_active_job;
    extern volatile int g_mt_worker_in;
    char m0[200];
    snprintf(m0, sizeof(m0), "[CRASH-RAW] sig=%d tid=%u frame=%llu draw_stage=%d job=0x%08x win=%d phase=%s",
             sig, recomp_cur_tid(), (unsigned long long)g_ps4_wd_frame,
             g_ps4_draw_stage, (unsigned)g_mt_active_job, g_mt_worker_in,
             g_ps4_wd_phase ? g_ps4_wd_phase : "?");
    ps4_fatal(m0);
    snprintf(m0, sizeof(m0), "[alpha4a] role=%s main_tid=%u rematch=%d arena_mb=%u detail=%08x ret=%08x",
             ps4_thread_role ? ps4_thread_role : "external", ps4_main_tid, ps4_rematch_boot,
             g_recomp_mem_size >> 20, (unsigned)g_ps4_wd_detail, (unsigned)g_ps4_wd_ret);
    ps4_fault(m0);
    recomp_dump_call_ring();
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
    ps4_fault(m);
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
    ps4_thread_role = "main";
    ps4_diagnostics_init();
    signal(SIGSEGV, ps4_crash_sig);
    signal(SIGBUS,  ps4_crash_sig);
    signal(SIGILL,  ps4_crash_sig);
    signal(SIGABRT, ps4_crash_sig);
    signal(SIGUSR1, ps4_wd_sigusr1);
    if (ps4_debug_enabled && freopen("/data/sc2/stderr.log", "w", stderr)) {
        setvbuf(stderr, NULL, _IONBF, 0);
    }
    if (ps4_debug_enabled && freopen("/data/sc2/stdout.log", "w", stdout)) {
        setvbuf(stdout, NULL, _IONBF, 0);
    }
    ps4_trace("[1] SC2 main() entered");
    ps4_pin_cores(0x01u); /* Pin SC2 Main Thread to Jaguar Core 0 */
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
        ps4_fault("[quality] Low720Explicit: cannot select profile");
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
                if (n > 0 && strcmp(line, "MAINMENU") != 0) {
                    setenv("SC2_ARGS", line, 1);
                    ps4_trace("[args] SC2_ARGS from /data/sc2/sc2_args.txt");
                    custom_args = 1;
                }
            }
            fclose(af);
        }
        if (!custom_args) {
            setenv("SC2_ARGS", "", 1);
            ps4_trace("[args] Normal start -> frontend");
        }
    }
#else
    const char *root_dir = "extracted/game";
    recomp_set_game_root(root_dir);
#endif
    const char *screenshot = NULL;
    int headless = 0;
    const char *args = getenv("SC2_ARGS");
    int lobby = args && !strcmp(args, "-lobby");
    int menu = args && !strcmp(args, "-menu");
    int max_frames = 0;

    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--lobby")) {
            lobby = 1;
        } else if (!strcmp(argv[i], "--menu")) {
            menu = 1;
        } else if (strcmp(argv[i], "--headless") == 0) {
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

#ifndef __PS4__
    /* Desktop shader packs live beside the extracted game directory. */
    const char *pack = getenv("SC2_SPIRV_PACK");
    const char *install = getenv("SC2_INSTALL");
    if ((!pack || !*pack) && (!install || !*install)) {
        const char *names[] = { "sc2-spirv-full.pak", "sc2-spirv.pak" };
        for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
            char path[1024];
            int n = snprintf(path, sizeof(path), "%s/../%s", root_dir, names[i]);
            if (n > 0 && (size_t)n < sizeof(path) && access(path, R_OK) == 0) {
                setenv("SC2_SPIRV_PACK", path, 1);
                break;
            }
        }
    }
#endif
    frontend_set_root(root_dir);
    sc2_es_selection_t resume = {0};
    if (frontend_resume(&resume)) {
#ifdef __PS4__
        ps4_rematch_boot = resume.rematch != 0;
#endif
        menu = 1;
        lobby = 0;
        setenv("SC2_ARGS", "", 1);
        args = "";
    }
    if (!lobby && !headless && !max_frames && !screenshot && (!args || !*args))
        menu = 1;
#ifdef __PS4__
    /* Older packages saved a Melee map for the next boot. Keep it as a lobby preset. */
    if (args && !strncmp(args, "-run Melee/", 11) && access("/data/sc2/legacy_lockstep.flag", F_OK))
        menu = 1;
#endif
    int boot = (menu || lobby) ? 0 : sc2_es_boot_match(root_dir);
    if (boot == 2) lobby = 1;
    if ((menu || lobby) && headless) return 1;
    if (boot < 0) {
#ifdef __PS4__
        /* Keep the saved launch selection for the next attempt. */
        setenv("SC2_ARGS", "", 1);
#else
        return 1;
#endif
    }
    if (hal_init(1280, 720, "StarCraft II (Static Recomp)", headless, screenshot, max_frames) != 0) {
        fprintf(stderr, "[recomp] HAL init failed\n");
        return 1;
    }

    if (menu || lobby) {
        int selected = sc2_frontend(root_dir, lobby, &resume);
        if (selected <= 0) {
            hal_shutdown();
            return selected < 0;
        }
    }

    RecompCpu cpu;
    memset(&cpu, 0, sizeof(cpu));
    cpu.mem_size = RECOMP_ARENA_SIZE;
#ifdef __PS4__
    ps4_trace("[2] allocating guest arena via DirectMemory (WB_ONION)");
    off_t dm_off = 0;
    void *dm_base = NULL;
    static const size_t k_arena_try[] = {
        0x68000000u,             /* 1664 MB (fits heavy HIGH missions like Outbreak, leaves ~2.0 GB DirectMemory!) */
        0x58000000u,             /* 1408 MB fallback */
        0x50000000u,             /* 1280 MB fallback */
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
        if (cpu.mem) ps4_trace("[2] arena OK: 512 MB calloc");
        else ps4_fault("[2-ERR] arena FAILED");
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
    extern uint32_t recomp_cur_tid(void);
    mem_w32(&cpu, cpu.fs_teb + 0x18u, cpu.fs_teb);
    mem_w32(&cpu, cpu.fs_teb + 0x20u, 1000u);
    mem_w32(&cpu, cpu.fs_teb + 0x24u, recomp_cur_tid());
#ifdef __PS4__
    ps4_main_tid = recomp_cur_tid();
    extern void recomp_register_main_ring(void);
    recomp_register_main_ring();
#endif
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
        ps4_fault("[3-ERR] recomp_load_pe_ex FAILED");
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
