#ifdef __PS4__
#include "ps4_guest_profile.h"
#include "ps4_diagnostics.h"
#endif
#include "recomp_import_handlers.h"
#include "recomp_cpu.h"

#include <ctype.h>
#include <dirent.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

extern int recomp_resolve_game_path(const char *win_path, char *out_path, size_t out_sz, int for_write);

/* --------------------------------------------------------------------------
 * Portable Win32 Fiber engine (pthread + condvar: works on Linux & PS4!)
 * -------------------------------------------------------------------------- */
#define MAX_WIN32_FIBERS 32
typedef struct Win32Fiber {
    int             in_use;
    int             is_main;
    int             started;
    int             active;
    uint32_t        handle;
    uint32_t        start_va;
    uint32_t        param_va;
    uint32_t        stack_top;
    uint32_t        fiber_data;
    RecompCpu       cpu;
    pthread_t       tid;
    pthread_mutex_t mtx;
    pthread_cond_t  cv;
} Win32Fiber;

static Win32Fiber g_fibers[MAX_WIN32_FIBERS];
static pthread_mutex_t g_fiber_alloc_mtx = PTHREAD_MUTEX_INITIALIZER;
static __thread Win32Fiber *g_cur_fiber = NULL;
extern __thread uint32_t g_recomp_tid_override;
static uint32_t g_main_fiber_tid = 0;

static void *fiber_thread_entry(void *arg) {
#ifdef __PS4__
    extern __thread int ps4_game_fiber;
    ps4_game_fiber = 1;
    ps4_thread_role = "fiber";
#endif
    Win32Fiber *f = (Win32Fiber *)arg;
    g_cur_fiber = f;
    if (g_main_fiber_tid) g_recomp_tid_override = g_main_fiber_tid;
    pthread_mutex_lock(&f->mtx);
    while (!f->active) pthread_cond_wait(&f->cv, &f->mtx);
    pthread_mutex_unlock(&f->mtx);

    fprintf(stderr, "[fiber 0x%08x] Entering start=0x%08x param=0x%08x stack=0x%08x\n",
            f->handle, f->start_va, f->param_va, f->cpu.esp);
    push32(&f->cpu, f->param_va);
    push32(&f->cpu, RECOMP_RETURN_SENTINEL);
    f->cpu.has_halt_jmp = 1;
    if (setjmp(f->cpu.halt_jmp) == 0) {
        recomp_call(&f->cpu, f->start_va);
    }
    f->cpu.has_halt_jmp = 0;
    fprintf(stderr, "[fiber 0x%08x] Exited (halted=%d eax=0x%08x)\n",
            f->handle, f->cpu.halted, f->cpu.eax);
    if (f->cpu.halted) {
        extern void recomp_dump_call_ring(void);
        recomp_dump_call_ring();
        _exit((int)f->cpu.exit_code);
    }
    return NULL;
}

static Win32Fiber *fiber_find(uint32_t h) {
    for (int i = 0; i < MAX_WIN32_FIBERS; ++i) {
        if (g_fibers[i].in_use && g_fibers[i].handle == h) return &g_fibers[i];
    }
    return NULL;
}

static uint32_t fiber_convert_thread(RecompCpu *cpu, uint32_t param) {
    pthread_mutex_lock(&g_fiber_alloc_mtx);
    for (int i = 0; i < MAX_WIN32_FIBERS; ++i) {
        if (!g_fibers[i].in_use) {
            Win32Fiber *f = &g_fibers[i];
            memset(f, 0, sizeof(*f));
            f->in_use = 1;
            f->is_main = 1;
            f->active = 1;
            f->handle = 0x44000001u + (uint32_t)i;
            f->fiber_data = param;
            pthread_mutex_init(&f->mtx, NULL);
            pthread_cond_init(&f->cv, NULL);
            g_cur_fiber = f;
            g_main_fiber_tid = (uint32_t)((uintptr_t)pthread_self() & 0x7FFFFFFFu) | 1u;
            mem_w32(cpu, cpu->fs_teb + 0x10u, f->handle);
            pthread_mutex_unlock(&g_fiber_alloc_mtx);
            return f->handle;
        }
    }
    pthread_mutex_unlock(&g_fiber_alloc_mtx);
    return 0;
}

static uint32_t fiber_create(RecompCpu *cpu, uint32_t stack_sz, uint32_t start_va, uint32_t param_va) {
    if (stack_sz < 0x100000u) stack_sz = 0x100000u;
    if (stack_sz > 0x00800000u) stack_sz = 0x00800000u;
    pthread_mutex_lock(&g_fiber_alloc_mtx);
    for (int i = 0; i < MAX_WIN32_FIBERS; ++i) {
        if (!g_fibers[i].in_use) {
            Win32Fiber *f = &g_fibers[i];
            memset(f, 0, sizeof(*f));
            f->in_use = 1;
            f->handle = 0x44000001u + (uint32_t)i;
            f->start_va = start_va;
            f->param_va = param_va;
            f->fiber_data = param_va;
            uint32_t stk_base = recomp_heap_alloc(cpu, stack_sz, 0);
            f->stack_top = (stk_base + stack_sz - 16u) & ~15u;
            f->cpu = *cpu;
            f->cpu.esp = f->stack_top;
            f->cpu.ebp = 0;
            f->cpu.fs0 = 0xFFFFFFFFu;
            pthread_mutex_init(&f->mtx, NULL);
            pthread_cond_init(&f->cv, NULL);
            pthread_attr_t attr;
            pthread_attr_init(&attr);
            pthread_attr_setstacksize(&attr, 8u * 1024u * 1024u);
            pthread_create(&f->tid, &attr, fiber_thread_entry, f);
            pthread_attr_destroy(&attr);
            f->started = 1;
            pthread_mutex_unlock(&g_fiber_alloc_mtx);
            fprintf(stderr, "[fiber] Created 0x%08x start=0x%08x param=0x%08x stack=0x%08x\n",
                    f->handle, start_va, param_va, f->stack_top);
            return f->handle;
        }
    }
    pthread_mutex_unlock(&g_fiber_alloc_mtx);
    return 0;
}

static void fiber_switch(RecompCpu *cpu, uint32_t target_h) {
    Win32Fiber *dst = fiber_find(target_h);
    Win32Fiber *src = g_cur_fiber;
    if (!dst || dst == src) return;
    if (src) {
        pthread_mutex_lock(&src->mtx);
        src->active = 0;
        pthread_mutex_unlock(&src->mtx);
    }
    mem_w32(cpu, cpu->fs_teb + 0x10u, dst->handle);
    pthread_mutex_lock(&dst->mtx);
    dst->active = 1;
    pthread_cond_signal(&dst->cv);
    pthread_mutex_unlock(&dst->mtx);
    if (src) {
        extern void hal_sc2_pump_and_present(void) __attribute__((weak));
        extern int  hal_sc2_is_live_window(void) __attribute__((weak));
        int is_main_live = (src->handle == 0x44000001u && hal_sc2_is_live_window &&
                            hal_sc2_pump_and_present && hal_sc2_is_live_window());
        pthread_mutex_lock(&src->mtx);
        while (!src->active) {
            if (is_main_live) {
                struct timespec ts;
                clock_gettime(CLOCK_REALTIME, &ts);
                ts.tv_nsec += 2000000L; /* 2 ms (~500 Hz pump for low-jitter frame pacing) */
                if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
                pthread_cond_timedwait(&src->cv, &src->mtx, &ts);
                pthread_mutex_unlock(&src->mtx);
                hal_sc2_pump_and_present();
                pthread_mutex_lock(&src->mtx);
            } else {
                pthread_cond_wait(&src->cv, &src->mtx);
            }
        }
        pthread_mutex_unlock(&src->mtx);
        mem_w32(cpu, cpu->fs_teb + 0x10u, src->handle);
    }
}

static void write_wstr(RecompCpu *cpu, uint32_t dst_va, uint32_t max_chars, const char *ascii) {
    if (!dst_va || !max_chars || dst_va + max_chars * 2u > cpu->mem_size) return;
    uint32_t i = 0;
    for (; ascii[i] && i + 1u < max_chars; ++i) {
        mem_w16(cpu, dst_va + i * 2u, (uint16_t)(uint8_t)ascii[i]);
    }
    mem_w16(cpu, dst_va + i * 2u, 0u);
}

static uint32_t read_wstr_ascii(const RecompCpu *cpu, uint32_t src_va, char *out, size_t out_sz) {
    if (!out || !out_sz) return 0;
    out[0] = '\0';
    if (!src_va || src_va >= cpu->mem_size) return 0;
    size_t i = 0;
    while (i + 1u < out_sz && src_va + (uint32_t)(i * 2u) + 2u <= cpu->mem_size) {
        uint16_t ch = mem_r16(cpu, src_va + (uint32_t)(i * 2u));
        if (!ch) break;
        out[i++] = (ch < 128u) ? (char)ch : '?';
    }
    out[i] = '\0';
    return (uint32_t)i;
}

static uint32_t arg32(const RecompCpu *cpu, int idx) {
    return mem_r32(cpu, cpu->esp + 4u + (uint32_t)idx * 4u);
}

static void stdcall_ret(RecompCpu *cpu, int nargs, uint32_t retval) {
    cpu->eax = retval;
    cpu->esp += 4u + (uint32_t)nargs * 4u;
}

static void cdecl_ret(RecompCpu *cpu, uint32_t retval) {
    cpu->eax = retval;
    cpu->esp += 4u;
}

static void crt_copy(RecompCpu *cpu) {
    uint32_t dst = arg32(cpu, 0), src = arg32(cpu, 1), size = arg32(cpu, 2);
    if (size && (uint64_t)dst + size <= cpu->mem_size && (uint64_t)src + size <= cpu->mem_size)
        memmove(cpu->mem + dst, cpu->mem + src, size);
    cdecl_ret(cpu, dst);
}

static void crt_fill(RecompCpu *cpu) {
    uint32_t dst = arg32(cpu, 0), value = arg32(cpu, 1), size = arg32(cpu, 2);
    if (size && (uint64_t)dst + size <= cpu->mem_size)
        memset(cpu->mem + dst, (uint8_t)value, size);
    cdecl_ret(cpu, dst);
}

static void crt_ci_sqrt(RecompCpu *cpu) {
    double *value = fpu_slot(cpu, 0);
    *value = sqrt(*value);
    cdecl_ret(cpu, cpu->eax);
}

static void kernel_version_ex_w(RecompCpu *cpu) {
    uint32_t p = arg32(cpu, 0);
    if (p && (uint64_t)p + 20u <= cpu->mem_size) {
        mem_w32(cpu, p + 4u, 6u);
        mem_w32(cpu, p + 8u, 1u);
        mem_w32(cpu, p + 12u, 7601u);
        mem_w32(cpu, p + 16u, 2u);
    }
    stdcall_ret(cpu, 1, 1u);
}

RecompFn recomp_resolve_import_handler(const char *dll, const char *name) {
    if (!strcasecmp(dll, "kernel32.dll")) {
        if (!strcmp(name, "GetVersionExW")) return kernel_version_ex_w;
        if (!strcmp(name, "EnterCriticalSection")) return recomp_enter_critical_section;
        if (!strcmp(name, "LeaveCriticalSection")) return recomp_leave_critical_section;
        return NULL;
    }
    if (strcasecmp(dll, "MSVCR80.dll") != 0) return NULL;
    if (!strcmp(name, "_CIsqrt")) return crt_ci_sqrt;
    if (!strcmp(name, "memcpy") || !strcmp(name, "memmove")) return crt_copy;
    if (!strcmp(name, "memset")) return crt_fill;
    return NULL;
}

static void thiscall_ret(RecompCpu *cpu, int nargs, uint32_t retval) {
    cpu->eax = retval;
    cpu->esp += 4u + (uint32_t)nargs * 4u;
}

static const char *guest_cstr(const RecompCpu *cpu, uint32_t va) {
    if (!va || va >= cpu->mem_size) return "";
    return (const char *)(cpu->mem + va);
}

/* Scratch guest globals for CRT pointers (__p__fmode, __p__commode, localeconv, etc.) */
static uint32_t g_crt_fmode_va   = 0;
static uint32_t g_crt_commode_va = 0;
static uint32_t g_crt_errno_va   = 0;
static uint32_t g_crt_locale_va  = 0;

static void ensure_crt_globals(RecompCpu *cpu) {
    if (g_crt_fmode_va) return;
    g_crt_fmode_va   = recomp_heap_alloc(cpu, 16u, 1);
    g_crt_commode_va = recomp_heap_alloc(cpu, 16u, 1);
    g_crt_errno_va   = recomp_heap_alloc(cpu, 16u, 1);
    g_crt_locale_va  = recomp_heap_alloc(cpu, 128u, 1);
    /* Minimal struct lconv: decimal_point = "." */
    uint32_t dot_va = recomp_heap_alloc(cpu, 4u, 1);
    uint32_t emp_va = recomp_heap_alloc(cpu, 4u, 1);
    cpu->mem[dot_va] = '.';
    mem_w32(cpu, g_crt_locale_va + 0u, dot_va);  /* decimal_point */
    for (uint32_t i = 4u; i < 40u; i += 4u) {
        mem_w32(cpu, g_crt_locale_va + i, emp_va);
    }
}

/* MSVC8 std::string layout (28 bytes):
 * +0x00: uint32_t _Alval / debug proxy (4 bytes in release? Wait: in MSVC8 Release, sizeof(std::string)==28:
 *        +0x00: proxy/alval? Actually in MSVC8 Release:
 *        +0x00: 4 bytes (unused / _Bx starts at +0x04! _BUF_SIZE=16 -> +0x04..+0x13, _Mysize=+0x14, _Myres=+0x18) */
static const char *msvc8_str_ptr(const RecompCpu *cpu, uint32_t this_va) {
    if (!this_va || this_va + 28u > cpu->mem_size) return "";
    uint32_t myres = mem_r32(cpu, this_va + 24u);
    if (myres >= 16u) {
        uint32_t p = mem_r32(cpu, this_va + 4u);
        return guest_cstr(cpu, p);
    }
    return (const char *)(cpu->mem + this_va + 4u);
}

static void msvc8_str_init(RecompCpu *cpu, uint32_t this_va, const char *s, size_t len) {
    if (!this_va || this_va + 28u > cpu->mem_size) return;
    memset(cpu->mem + this_va, 0, 28u);
    if (len < 16u) {
        if (len) memcpy(cpu->mem + this_va + 4u, s, len);
        cpu->mem[this_va + 4u + len] = '\0';
        mem_w32(cpu, this_va + 20u, (uint32_t)len);
        mem_w32(cpu, this_va + 24u, 15u);
    } else {
        uint32_t cap = (uint32_t)((len + 16u) & ~15u);
        uint32_t buf = recomp_heap_alloc(cpu, cap + 1u, 1);
        memcpy(cpu->mem + buf, s, len);
        cpu->mem[buf + len] = '\0';
        mem_w32(cpu, this_va + 4u, buf);
        mem_w32(cpu, this_va + 20u, (uint32_t)len);
        mem_w32(cpu, this_va + 24u, cap);
    }
}

/* Minimal guest printf formatter reading args from guest stack/va_list */
static int guest_vsnprintf(RecompCpu *cpu, char *out, size_t out_sz, const char *fmt, uint32_t va_args) {
    size_t pos = 0;
    uint32_t ap = va_args;
    #define EMIT_CH(c) do { char _ch = (c); if (out && pos + 1u < out_sz) out[pos] = _ch; pos++; } while (0)
    #define EMIT_STR(s) do { const char *_p = (s); while (*_p) { EMIT_CH(*_p++); } } while (0)
    while (*fmt) {
        if (*fmt != '%') { EMIT_CH(*fmt++); continue; }
        fmt++;
        if (*fmt == '%') { EMIT_CH('%'); fmt++; continue; }
        char spec[32];
        size_t sp = 0;
        spec[sp++] = '%';
        while (*fmt && strchr("-+ #0", *fmt) && sp < 24) spec[sp++] = *fmt++;
        if (*fmt == '*') {
            int w = (int)mem_r32(cpu, ap); ap += 4u;
            sp += (size_t)snprintf(spec + sp, sizeof(spec) - sp, "%d", w);
            fmt++;
        } else {
            while (*fmt >= '0' && *fmt <= '9' && sp < 24) spec[sp++] = *fmt++;
        }
        int prec = -1;
        if (*fmt == '.') {
            spec[sp++] = *fmt++;
            if (*fmt == '*') {
                prec = (int)mem_r32(cpu, ap); ap += 4u;
                sp += (size_t)snprintf(spec + sp, sizeof(spec) - sp, "%d", prec);
                fmt++;
            } else {
                prec = 0;
                while (*fmt >= '0' && *fmt <= '9' && sp < 24) {
                    prec = prec * 10 + (*fmt - '0');
                    spec[sp++] = *fmt++;
                }
            }
        }
        int is64 = 0;
        if (fmt[0] == 'I' && fmt[1] == '6' && fmt[2] == '4') { is64 = 1; fmt += 3; }
        else if (fmt[0] == 'l' && fmt[1] == 'l') { is64 = 1; fmt += 2; }
        else if (*fmt == 'l' || *fmt == 'h' || *fmt == 'z') { fmt++; }
        char conv = *fmt ? *fmt++ : '\0';
        char tmp[256];
        tmp[0] = '\0';
        if (conv == 's' || conv == 'S') {
            uint32_t sva = mem_r32(cpu, ap); ap += 4u;
            const char *s = (sva && sva < cpu->mem_size) ? (const char *)(cpu->mem + sva) : "(null)";
            if (prec >= 0) {
                for (int k = 0; k < prec && s[k]; ++k) { EMIT_CH(s[k]); }
            } else {
                EMIT_STR(s);
            }
        } else if (conv == 'c') {
            int ch = (int)mem_r32(cpu, ap); ap += 4u;
            EMIT_CH((char)ch);
        } else if (conv == 'd' || conv == 'i') {
            if (is64) {
                int64_t v = (int64_t)mem_r64(cpu, ap); ap += 8u;
                spec[sp++] = 'l'; spec[sp++] = 'l'; spec[sp++] = conv; spec[sp] = '\0';
                snprintf(tmp, sizeof(tmp), spec, (long long)v);
            } else {
                int32_t v = (int32_t)mem_r32(cpu, ap); ap += 4u;
                spec[sp++] = conv; spec[sp] = '\0';
                snprintf(tmp, sizeof(tmp), spec, v);
            }
            EMIT_STR(tmp);
        } else if (conv == 'u' || conv == 'x' || conv == 'X' || conv == 'o' || conv == 'p') {
            if (conv == 'p') conv = 'X';
            if (is64) {
                uint64_t v = mem_r64(cpu, ap); ap += 8u;
                spec[sp++] = 'l'; spec[sp++] = 'l'; spec[sp++] = conv; spec[sp] = '\0';
                snprintf(tmp, sizeof(tmp), spec, (unsigned long long)v);
            } else {
                uint32_t v = mem_r32(cpu, ap); ap += 4u;
                spec[sp++] = conv; spec[sp] = '\0';
                snprintf(tmp, sizeof(tmp), spec, v);
            }
            EMIT_STR(tmp);
        } else if (conv == 'f' || conv == 'F' || conv == 'e' || conv == 'E' || conv == 'g' || conv == 'G') {
            double v = mem_rf64(cpu, ap); ap += 8u;
            spec[sp++] = conv; spec[sp] = '\0';
            snprintf(tmp, sizeof(tmp), spec, v);
            EMIT_STR(tmp);
        }
    }
    if (out && out_sz > 0) out[pos < out_sz ? pos : out_sz - 1u] = '\0';
    #undef EMIT_CH
    #undef EMIT_STR
    return (int)pos;
}

typedef struct Sc2ThreadArgs {
    RecompCpu cpu;
    uint32_t  start_va;
    uint32_t  param_va;
    uint32_t  tid;
} Sc2ThreadArgs;

static uint32_t g_sc2_next_tid = 2001u;

#ifdef __PS4__
static void trace_worker(uint32_t tid, uint32_t entry, const char *event, int status) {
    char message[128];
    snprintf(message, sizeof(message), "[load-worker] tid=%u entry=0x%08x %s status=%d",
             tid, entry, event, status);
    extern void ps4_trace(const char *);
    ps4_trace(message);
}
#endif

static void *sc2_beginthreadex_entry(void *arg) {
#ifdef __PS4__
    ps4_thread_role = "beginthreadex";
#endif
    Sc2ThreadArgs *ta = (Sc2ThreadArgs *)arg;
    extern void recomp_init_thread_teb(RecompCpu *tcpu);
    extern __thread uint32_t g_recomp_tid_override;
    ps4_pin_cores(0x1Cu); /* PS4 Jaguar Cores 2-4 for SC2 guest workers */
    ta->cpu.fp_top = 0;
    ta->cpu.fp_sw = 0;
    ta->cpu.fp_cw = 0x037Fu;
    ta->cpu.mxcsr = 0x1F80u;
    g_recomp_tid_override = ta->tid;
#ifdef __PS4__
    trace_worker(ta->tid, ta->start_va, "start", 0);
#endif
    recomp_init_thread_teb(&ta->cpu);
    fprintf(stderr, "[sc2-thread %u] Starting @ 0x%08x (param=0x%08x, stack=0x%08x)\n",
            ta->tid, ta->start_va, ta->param_va, ta->cpu.esp);
    push32(&ta->cpu, ta->param_va);
    push32(&ta->cpu, RECOMP_RETURN_SENTINEL);
#ifdef __PS4__
    Sc2WorkerClock worker = {0};
    sc2_worker_enter(&worker, ta->tid, ta->start_va);
#endif
    ta->cpu.has_halt_jmp = 1;
    if (setjmp(ta->cpu.halt_jmp) == 0) {
        recomp_call(&ta->cpu, ta->start_va);
    }
    ta->cpu.has_halt_jmp = 0;
#ifdef __PS4__
    sc2_worker_leave(&worker);
#endif
    fprintf(stderr, "[sc2-thread %u] Exited (eax=0x%08x halted=%d)\n", ta->tid, ta->cpu.eax, ta->cpu.halted);
#ifdef __PS4__
    trace_worker(ta->tid, ta->start_va, "exit", ta->cpu.halted);
#endif
    free(ta);
    return NULL;
}

/* qsort bridge for MSVCR80 (per-thread TLS for multi-threaded render/IO workers) */
static __thread RecompCpu *g_qsort_cpu = NULL;
static __thread uint32_t g_qsort_cmp_va = 0;
static int msvc_qsort_tramp(const void *a, const void *b) {
    uint32_t va = (uint32_t)((const uint8_t *)a - g_qsort_cpu->mem);
    uint32_t vb = (uint32_t)((const uint8_t *)b - g_qsort_cpu->mem);
    push32(g_qsort_cpu, vb);
    push32(g_qsort_cpu, va);
    push32(g_qsort_cpu, RECOMP_RETURN_SENTINEL);
    recomp_call(g_qsort_cpu, g_qsort_cmp_va);
    g_qsort_cpu->esp += 8u; /* cdecl caller cleanup */
    return (int)(int32_t)g_qsort_cpu->eax;
}

/* Simple wildcard matcher (case-insensitive, supports * and ?) */
static int sc2_fnmatch_ci(const char *pat, const char *str) {
    while (*pat) {
        if (*pat == '*') {
            while (*pat == '*') pat++;
            if (!*pat) return 1;
            while (*str) {
                if (sc2_fnmatch_ci(pat, str)) return 1;
                str++;
            }
            return 0;
        }
        if (!*str) return 0;
        if (*pat != '?' && tolower((unsigned char)*pat) != tolower((unsigned char)*str)) return 0;
        pat++;
        str++;
    }
    return *str == '\0';
}

#define MAX_SC2_FINDS 64
#define SC2_FIND_BASE 0x45000000u
typedef struct {
    int in_use;
    DIR *dir;
    char dir_path[512];
    char pattern[256];
} Sc2FindHandle;
static Sc2FindHandle g_sc2_finds[MAX_SC2_FINDS];
static pthread_mutex_t g_sc2_find_mtx = PTHREAD_MUTEX_INITIALIZER;

static int sc2_find_next_entry(RecompCpu *cpu, Sc2FindHandle *fh, uint32_t data_va) {
    struct dirent *de;
    while ((de = readdir(fh->dir)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        if (!sc2_fnmatch_ci(fh->pattern, de->d_name)) continue;
        char full[768];
        snprintf(full, sizeof(full), "%s/%s", fh->dir_path, de->d_name);
        struct stat st;
        uint32_t attrs = 0x80u;
        uint64_t fsz = 0;
        if (stat(full, &st) == 0) {
            if (S_ISDIR(st.st_mode)) attrs = 0x10u;
            else fsz = (uint64_t)st.st_size;
        }
        if (data_va && data_va + 592u <= cpu->mem_size) {
            memset(cpu->mem + data_va, 0, 592u);
            mem_w32(cpu, data_va + 0x00u, attrs);
            mem_w32(cpu, data_va + 0x1Cu, (uint32_t)(fsz >> 32));
            mem_w32(cpu, data_va + 0x20u, (uint32_t)(fsz & 0xFFFFFFFFu));
            write_wstr(cpu, data_va + 0x2Cu, 260u, de->d_name);
        }
        return 1;
    }
    return 0;
}

static uint32_t sc2_find_first_w(RecompCpu *cpu, uint32_t pat_va, uint32_t data_va) {
    char wpat[512];
    read_wstr_ascii(cpu, pat_va, wpat, sizeof(wpat));
    char dir_win[512], pat[256];
    const char *sep = strrchr(wpat, '\\');
    const char *sep2 = strrchr(wpat, '/');
    if (sep2 && (!sep || sep2 > sep)) sep = sep2;
    if (sep) {
        size_t dlen = (size_t)(sep - wpat);
        if (dlen >= sizeof(dir_win)) dlen = sizeof(dir_win) - 1;
        memcpy(dir_win, wpat, dlen);
        dir_win[dlen] = '\0';
        while (dlen > 0 && (dir_win[dlen - 1] == '\\' || dir_win[dlen - 1] == '/'))
            dir_win[--dlen] = '\0';
        snprintf(pat, sizeof(pat), "%s", sep + 1);
    } else {
        strcpy(dir_win, ".");
        snprintf(pat, sizeof(pat), "%s", wpat);
    }
    char host_dir[512];
    if (recomp_resolve_game_path(dir_win, host_dir, sizeof(host_dir), 0) != 0) {
        fprintf(stderr, "[fs] FindFirstFileW(\"%s\") -> INVALID (no dir)\n", wpat);
        return 0xFFFFFFFFu;
    }
    DIR *d = opendir(host_dir);
    if (!d) {
        fprintf(stderr, "[fs] FindFirstFileW(\"%s\") -> INVALID (opendir %s failed)\n", wpat, host_dir);
        return 0xFFFFFFFFu;
    }
    pthread_mutex_lock(&g_sc2_find_mtx);
    int slot = -1;
    for (int i = 0; i < MAX_SC2_FINDS; i++) {
        if (!g_sc2_finds[i].in_use) { slot = i; break; }
    }
    if (slot < 0) {
        pthread_mutex_unlock(&g_sc2_find_mtx);
        closedir(d);
        return 0xFFFFFFFFu;
    }
    g_sc2_finds[slot].in_use = 1;
    g_sc2_finds[slot].dir = d;
    snprintf(g_sc2_finds[slot].dir_path, sizeof(g_sc2_finds[slot].dir_path), "%s", host_dir);
    snprintf(g_sc2_finds[slot].pattern, sizeof(g_sc2_finds[slot].pattern), "%s", pat);
    int ok = sc2_find_next_entry(cpu, &g_sc2_finds[slot], data_va);
    if (!ok) {
        closedir(d);
        g_sc2_finds[slot].in_use = 0;
        g_sc2_finds[slot].dir = NULL;
        pthread_mutex_unlock(&g_sc2_find_mtx);
        fprintf(stderr, "[fs] FindFirstFileW(\"%s\") -> INVALID (0 matches in %s)\n", wpat, host_dir);
        return 0xFFFFFFFFu;
    }
    pthread_mutex_unlock(&g_sc2_find_mtx);
    uint32_t h = SC2_FIND_BASE + (uint32_t)slot;
    fprintf(stderr, "[fs] FindFirstFileW(\"%s\") -> 0x%08x (%s)\n", wpat, h, host_dir);
    return h;
}

static uint32_t sc2_find_next_w(RecompCpu *cpu, uint32_t h, uint32_t data_va) {
    if (h < SC2_FIND_BASE || h >= SC2_FIND_BASE + MAX_SC2_FINDS) return 0u;
    int slot = (int)(h - SC2_FIND_BASE);
    pthread_mutex_lock(&g_sc2_find_mtx);
    int ok = 0;
    if (g_sc2_finds[slot].in_use && g_sc2_finds[slot].dir) {
        ok = sc2_find_next_entry(cpu, &g_sc2_finds[slot], data_va);
    }
    pthread_mutex_unlock(&g_sc2_find_mtx);
    return ok ? 1u : 0u;
}

static uint32_t sc2_find_close(uint32_t h) {
    if (h < SC2_FIND_BASE || h >= SC2_FIND_BASE + MAX_SC2_FINDS) return 1u;
    int slot = (int)(h - SC2_FIND_BASE);
    pthread_mutex_lock(&g_sc2_find_mtx);
    if (g_sc2_finds[slot].in_use) {
        if (g_sc2_finds[slot].dir) closedir(g_sc2_finds[slot].dir);
        g_sc2_finds[slot].dir = NULL;
        g_sc2_finds[slot].in_use = 0;
    }
    pthread_mutex_unlock(&g_sc2_find_mtx);
    return 1u;
}

int recomp_sc2_dispatch(RecompCpu *cpu, uint32_t imp_idx, const char *dll, const char *name) {
    static void *g_sc2_lbl[4096];
    if (__builtin_expect(imp_idx < 4096u, 1)) {
        void *lbl = __atomic_load_n(&g_sc2_lbl[imp_idx], __ATOMIC_RELAXED);
        if (__builtin_expect(lbl != NULL, 1)) goto *lbl;
    }

    ensure_crt_globals(cpu);

    /* ---- KERNEL32.dll (SC2 Win32 additions + DYNAMIC GetProcAddress) ---- */
    if (strcasecmp(dll, "KERNEL32.dll") == 0 || strcasecmp(dll, "DYNAMIC") == 0) {
        if (strcmp(name, "SetProcessDEPPolicy") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_1, __ATOMIC_RELAXED); L_sc2_1:; stdcall_ret(cpu, 1, 1u); return 1; }
        if (strcmp(name, "SetCurrentProcessExplicitAppUserModelID") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_2, __ATOMIC_RELAXED); L_sc2_2:; stdcall_ret(cpu, 1, 0u); return 1; }
        if (strcmp(name, "SetProcessDPIAware") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_3, __ATOMIC_RELAXED); L_sc2_3:; stdcall_ret(cpu, 0, 1u); return 1; }
        if (strcmp(name, "SetDllDirectoryW") == 0)   { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_4, __ATOMIC_RELAXED); L_sc2_4:; stdcall_ret(cpu, 1, 1u); return 1; }
        if (strcmp(name, "GetUserDefaultUILanguage") == 0 || strcmp(name, "GetSystemDefaultUILanguage") == 0 ||
            strcmp(name, "GetThreadLocale") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_5, __ATOMIC_RELAXED); L_sc2_5:; stdcall_ret(cpu, 0, 0x0409u); return 1; }
        if (strcmp(name, "FormatMessageW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_6, __ATOMIC_RELAXED); L_sc2_6:; stdcall_ret(cpu, 7, 0u); return 1; }
        if (strcmp(name, "LocalFree") == 0 || strcmp(name, "GlobalFree") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_7, __ATOMIC_RELAXED); L_sc2_7:; stdcall_ret(cpu, 1, 0u); return 1; }
        if (strcmp(name, "LocalAlloc") == 0 || strcmp(name, "GlobalAlloc") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_8, __ATOMIC_RELAXED); L_sc2_8:;
            stdcall_ret(cpu, 2, recomp_heap_alloc(cpu, arg32(cpu, 1) ? arg32(cpu, 1) : 16u, 1));
            return 1;
        }
        if (strcmp(name, "GlobalLock") == 0 || strcmp(name, "LocalLock") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_9, __ATOMIC_RELAXED); L_sc2_9:; stdcall_ret(cpu, 1, arg32(cpu, 0)); return 1; }
        if (strcmp(name, "GlobalUnlock") == 0 || strcmp(name, "LocalUnlock") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_10, __ATOMIC_RELAXED); L_sc2_10:; stdcall_ret(cpu, 1, 1u); return 1; }
        if (strcmp(name, "GlobalSize") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_11, __ATOMIC_RELAXED); L_sc2_11:; stdcall_ret(cpu, 1, recomp_heap_size(cpu, arg32(cpu, 0))); return 1; }
        if (strcmp(name, "CreateFileMappingW") == 0 || strcmp(name, "CreateFileMappingA") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_12, __ATOMIC_RELAXED); L_sc2_12:;
            /* Return NULL for anonymous/named pagefile IPC mappings (hFile == INVALID_HANDLE_VALUE)
             * so SC2's launcher IPC check (0x00809b90) cleanly bypasses the patch dialog. */
            if (arg32(cpu, 0) == 0xFFFFFFFFu) {
                stdcall_ret(cpu, 6, 0u);
                return 1;
            }
            uint32_t sz = arg32(cpu, 4);
            if (sz == 0) sz = 65536u;
            uint32_t buf = recomp_heap_alloc(cpu, sz, 1);
            stdcall_ret(cpu, 6, buf);
            return 1;
        }
        if (strcmp(name, "OpenFileMappingW") == 0 || strcmp(name, "OpenFileMappingA") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_13, __ATOMIC_RELAXED); L_sc2_13:;
            stdcall_ret(cpu, 3, 0u);
            return 1;
        }
        if (strcmp(name, "MapViewOfFile") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_14, __ATOMIC_RELAXED); L_sc2_14:;
            stdcall_ret(cpu, 5, arg32(cpu, 0));
            return 1;
        }
        if (strcmp(name, "UnmapViewOfFile") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_15, __ATOMIC_RELAXED); L_sc2_15:;
            stdcall_ret(cpu, 1, 1u);
            return 1;
        }
        if (strcmp(name, "GetEnvironmentVariableW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_16, __ATOMIC_RELAXED); L_sc2_16:; stdcall_ret(cpu, 3, 0u); return 1; }
        if (strcmp(name, "SetEnvironmentVariableW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_17, __ATOMIC_RELAXED); L_sc2_17:; stdcall_ret(cpu, 2, 1u); return 1; }
        if (strcmp(name, "ConvertThreadToFiber") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_18, __ATOMIC_RELAXED); L_sc2_18:;
            stdcall_ret(cpu, 1, fiber_convert_thread(cpu, arg32(cpu, 0)));
            return 1;
        }
        if (strcmp(name, "ConvertFiberToThread") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_19, __ATOMIC_RELAXED); L_sc2_19:; stdcall_ret(cpu, 0, 1u); return 1; }
        if (strcmp(name, "CreateFiber") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_20, __ATOMIC_RELAXED); L_sc2_20:;
            stdcall_ret(cpu, 3, fiber_create(cpu, arg32(cpu, 0), arg32(cpu, 1), arg32(cpu, 2)));
            return 1;
        }
        if (strcmp(name, "CreateFiberEx") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_21, __ATOMIC_RELAXED); L_sc2_21:;
            stdcall_ret(cpu, 5, fiber_create(cpu, arg32(cpu, 1), arg32(cpu, 3), arg32(cpu, 4)));
            return 1;
        }
        if (strcmp(name, "DeleteFiber") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_22, __ATOMIC_RELAXED); L_sc2_22:; stdcall_ret(cpu, 1, 0u); return 1; }
        if (strcmp(name, "SwitchToFiber") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_23, __ATOMIC_RELAXED); L_sc2_23:;
            uint32_t target = arg32(cpu, 0);
            stdcall_ret(cpu, 1, 0u);
            fiber_switch(cpu, target);
            return 1;
        }
        if (strcmp(name, "GetSystemTime") == 0 || strcmp(name, "GetLocalTime") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_24, __ATOMIC_RELAXED); L_sc2_24:;
            uint32_t p = arg32(cpu, 0);
            if (p && p + 16u <= cpu->mem_size) {
                time_t now = time(NULL);
                struct tm *tmv = (strcmp(name, "GetSystemTime") == 0) ? gmtime(&now) : localtime(&now);
                mem_w16(cpu, p + 0u, (uint16_t)(tmv->tm_year + 1900));
                mem_w16(cpu, p + 2u, (uint16_t)(tmv->tm_mon + 1));
                mem_w16(cpu, p + 4u, (uint16_t)tmv->tm_wday);
                mem_w16(cpu, p + 6u, (uint16_t)tmv->tm_mday);
                mem_w16(cpu, p + 8u, (uint16_t)tmv->tm_hour);
                mem_w16(cpu, p + 10u, (uint16_t)tmv->tm_min);
                mem_w16(cpu, p + 12u, (uint16_t)tmv->tm_sec);
                mem_w16(cpu, p + 14u, 0u);
            }
            stdcall_ret(cpu, 1, 0);
            return 1;
        }
        if (strcmp(name, "GetProcessTimes") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_25, __ATOMIC_RELAXED); L_sc2_25:;
            for (int k = 1; k <= 4; ++k) {
                uint32_t p = arg32(cpu, k);
                if (p && p + 8u <= cpu->mem_size) mem_w64(cpu, p, 0ull);
            }
            stdcall_ret(cpu, 5, 1u);
            return 1;
        }
        if (strcmp(name, "GetTimeZoneInformation") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_26, __ATOMIC_RELAXED); L_sc2_26:;
            uint32_t p = arg32(cpu, 0);
            if (p && p + 172u <= cpu->mem_size) memset(cpu->mem + p, 0, 172u);
            stdcall_ret(cpu, 1, 0u);
            return 1;
        }
        if (strcmp(name, "GetSystemTimeAsFileTime") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_27, __ATOMIC_RELAXED); L_sc2_27:;
            uint32_t pft = arg32(cpu, 0);
            struct timeval tv;
            gettimeofday(&tv, NULL);
            uint64_t ft = ((uint64_t)tv.tv_sec + 11644473600ull) * 10000000ull + (uint64_t)tv.tv_usec * 10ull;
            if (pft && pft + 8u <= cpu->mem_size) {
                mem_w32(cpu, pft, (uint32_t)ft);
                mem_w32(cpu, pft + 4u, (uint32_t)(ft >> 32));
            }
            stdcall_ret(cpu, 1, 0);
            return 1;
        }
        if (strcmp(name, "InterlockedCompareExchange") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_28, __ATOMIC_RELAXED); L_sc2_28:;
            uint32_t dst = arg32(cpu, 0), exch = arg32(cpu, 1), comp = arg32(cpu, 2);
            uint32_t old = comp;
            if (dst && dst + 4u <= cpu->mem_size) {
                __atomic_compare_exchange_n((volatile uint32_t *)(cpu->mem + dst), &old, exch, 0,
                                            __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
            } else {
                old = 0u;
            }
            stdcall_ret(cpu, 3, old);
            return 1;
        }
        if (strcmp(name, "InterlockedExchange") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_29, __ATOMIC_RELAXED); L_sc2_29:;
            uint32_t dst = arg32(cpu, 0), val = arg32(cpu, 1);
            uint32_t old = (dst && dst + 4u <= cpu->mem_size)
                ? __atomic_exchange_n((volatile uint32_t *)(cpu->mem + dst), val, __ATOMIC_SEQ_CST)
                : 0u;
            stdcall_ret(cpu, 2, old);
            return 1;
        }
        if (strcmp(name, "InterlockedIncrement") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_30, __ATOMIC_RELAXED); L_sc2_30:;
            uint32_t dst = arg32(cpu, 0);
            uint32_t nv = (dst && dst + 4u <= cpu->mem_size)
                ? __atomic_add_fetch((volatile uint32_t *)(cpu->mem + dst), 1u, __ATOMIC_SEQ_CST)
                : 0u;
            stdcall_ret(cpu, 1, nv);
            return 1;
        }
        if (strcmp(name, "InterlockedDecrement") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_31, __ATOMIC_RELAXED); L_sc2_31:;
            uint32_t dst = arg32(cpu, 0);
            uint32_t nv = (dst && dst + 4u <= cpu->mem_size)
                ? __atomic_sub_fetch((volatile uint32_t *)(cpu->mem + dst), 1u, __ATOMIC_SEQ_CST)
                : 0u;
            stdcall_ret(cpu, 1, nv);
            return 1;
        }
        if (strcmp(name, "InterlockedExchangeAdd") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_32, __ATOMIC_RELAXED); L_sc2_32:;
            uint32_t dst = arg32(cpu, 0), val = arg32(cpu, 1);
            uint32_t old = (dst && dst + 4u <= cpu->mem_size)
                ? __atomic_fetch_add((volatile uint32_t *)(cpu->mem + dst), val, __ATOMIC_SEQ_CST)
                : 0u;
            stdcall_ret(cpu, 2, old);
            return 1;
        }
        if (strcmp(name, "IsDebuggerPresent") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_33, __ATOMIC_RELAXED); L_sc2_33:; stdcall_ret(cpu, 0, 0); return 1; }
        if (strcmp(name, "EncodePointer") == 0 || strcmp(name, "DecodePointer") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_34, __ATOMIC_RELAXED); L_sc2_34:;
            stdcall_ret(cpu, 1, arg32(cpu, 0));
            return 1;
        }
        if (strcmp(name, "GetCommandLineW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_35, __ATOMIC_RELAXED); L_sc2_35:;
            static uint32_t s_cmdw_va = 0;
            if (!s_cmdw_va) {
                const char *extra = getenv("SC2_ARGS");
                char cmdline[1024];
                if (extra && *extra) snprintf(cmdline, sizeof(cmdline), "\"SC2.exe\" %s", extra);
                else snprintf(cmdline, sizeof(cmdline), "\"SC2.exe\"");
                s_cmdw_va = recomp_heap_alloc(cpu, (uint32_t)(strlen(cmdline) * 2 + 16), 1);
                write_wstr(cpu, s_cmdw_va, (uint32_t)(strlen(cmdline) + 2), cmdline);
            }
            stdcall_ret(cpu, 0, s_cmdw_va);
            return 1;
        }
        if (strcmp(name, "GetStartupInfoW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_36, __ATOMIC_RELAXED); L_sc2_36:;
            uint32_t p = arg32(cpu, 0);
            if (p && p + 68u <= cpu->mem_size) {
                memset(cpu->mem + p, 0, 68u);
                mem_w32(cpu, p, 68u);
            }
            stdcall_ret(cpu, 1, 0);
            return 1;
        }
        if (strcmp(name, "GetModuleHandleW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_37, __ATOMIC_RELAXED); L_sc2_37:;
            uint32_t p = arg32(cpu, 0);
            if (!p) { stdcall_ret(cpu, 1, 0x00800000u); return 1; }
            char mod[256];
            read_wstr_ascii(cpu, p, mod, sizeof(mod));
            uint32_t b = recomp_find_module_base(mod);
            if (!b && strcasecmp(mod, "kernel32.dll") == 0) b = 0x7C800000u;
            if (!b && strcasecmp(mod, "ntdll.dll") == 0) b = 0x7C900000u;
            if (!b && strcasecmp(mod, "SC2.exe") == 0) b = 0x00800000u;
            stdcall_ret(cpu, 1, b);
            return 1;
        }
        if (strcmp(name, "GetModuleFileNameW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_38, __ATOMIC_RELAXED); L_sc2_38:;
            uint32_t buf = arg32(cpu, 1), nsz = arg32(cpu, 2);
            const char *path = "C:\\StarCraft II\\Versions\\Base15405\\SC2.exe";
            write_wstr(cpu, buf, nsz, path);
            stdcall_ret(cpu, 3, (uint32_t)strlen(path));
            return 1;
        }
        if (strcmp(name, "GetVersionExW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_39, __ATOMIC_RELAXED); L_sc2_39:;
            kernel_version_ex_w(cpu);
            return 1;
        }
        if (strcmp(name, "GlobalMemoryStatusEx") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_40, __ATOMIC_RELAXED); L_sc2_40:;
            uint32_t p = arg32(cpu, 0);
            if (p && p + 64u <= cpu->mem_size) {
                mem_w32(cpu, p + 4u, 25u);                      /* dwMemoryLoad */
                mem_w64(cpu, p + 8u,  4ull * 1024 * 1024 * 1024); /* ullTotalPhys */
                mem_w64(cpu, p + 16u, 3ull * 1024 * 1024 * 1024); /* ullAvailPhys */
                mem_w64(cpu, p + 24u, 4ull * 1024 * 1024 * 1024); /* ullTotalPageFile */
                mem_w64(cpu, p + 32u, 3ull * 1024 * 1024 * 1024); /* ullAvailPageFile */
                mem_w64(cpu, p + 40u, 2ull * 1024 * 1024 * 1024); /* ullTotalVirtual */
                mem_w64(cpu, p + 48u, 1536ull * 1024 * 1024);     /* ullAvailVirtual */
                mem_w64(cpu, p + 56u, 0ull);
            }
            stdcall_ret(cpu, 1, 1u);
            return 1;
        }
        if (strcmp(name, "GetSystemInfo") == 0 || strcmp(name, "GetNativeSystemInfo") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_41, __ATOMIC_RELAXED); L_sc2_41:;
            uint32_t p = arg32(cpu, 0);
            recomp_write_system_info(cpu, p, SC2_PROCESSOR_MASK);
            stdcall_ret(cpu, 1, 0);
            return 1;
        }
        if (strcmp(name, "GetProcessAffinityMask") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_42, __ATOMIC_RELAXED); L_sc2_42:;
            uint32_t p1 = arg32(cpu, 1), p2 = arg32(cpu, 2);
            if (p1 && (uint64_t)p1 + 4u <= cpu->mem_size) mem_w32(cpu, p1, SC2_PROCESSOR_MASK);
            if (p2 && (uint64_t)p2 + 4u <= cpu->mem_size) mem_w32(cpu, p2, SC2_PROCESSOR_MASK);
            stdcall_ret(cpu, 3, 1u);
            return 1;
        }
        if (strcmp(name, "SetThreadAffinityMask") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_43, __ATOMIC_RELAXED); L_sc2_43:; stdcall_ret(cpu, 2, 1u); return 1; }
        if (strcmp(name, "SwitchToThread") == 0)        { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_44, __ATOMIC_RELAXED); L_sc2_44:; stdcall_ret(cpu, 0, 1u); return 1; }
        if (strcmp(name, "OutputDebugStringW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_45, __ATOMIC_RELAXED); L_sc2_45:;
            char msg[512];
            read_wstr_ascii(cpu, arg32(cpu, 0), msg, sizeof(msg));
            fprintf(stderr, "[sc2-dbg] %s", msg);
            stdcall_ret(cpu, 1, 0);
            return 1;
        }
        if (strcmp(name, "CreateMutexW") == 0 || strcmp(name, "OpenMutexW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_46, __ATOMIC_RELAXED); L_sc2_46:;
            stdcall_ret(cpu, 3, 0x42000001u);
            return 1;
        }
        if (strcmp(name, "OpenEventW") == 0 || strcmp(name, "OpenEventA") == 0 ||
            strcmp(name, "OpenSemaphoreW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_47, __ATOMIC_RELAXED); L_sc2_47:;
            stdcall_ret(cpu, 3, 0u);
            return 1;
        }
        if (strcmp(name, "SleepEx") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_48, __ATOMIC_RELAXED); L_sc2_48:;
            uint32_t ms = arg32(cpu, 0);
            if (ms > 0u) usleep((ms > 100u ? 100u : ms) * 1000u);
            else sched_yield();
            stdcall_ret(cpu, 2, 0u);
            return 1;
        }
        if (strcmp(name, "GetCurrentDirectoryW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_49, __ATOMIC_RELAXED); L_sc2_49:;
            uint32_t nsz = arg32(cpu, 0), buf = arg32(cpu, 1);
            const char *dir = "C:\\StarCraft II";
            write_wstr(cpu, buf, nsz, dir);
            stdcall_ret(cpu, 2, (uint32_t)strlen(dir));
            return 1;
        }
        if (strcmp(name, "SetCurrentDirectoryW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_50, __ATOMIC_RELAXED); L_sc2_50:; stdcall_ret(cpu, 1, 1u); return 1; }
        if (strcmp(name, "GetSystemDirectoryW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_51, __ATOMIC_RELAXED); L_sc2_51:;
            uint32_t buf = arg32(cpu, 0), nsz = arg32(cpu, 1);
            const char *dir = "C:\\Windows\\System32";
            write_wstr(cpu, buf, nsz, dir);
            stdcall_ret(cpu, 2, (uint32_t)strlen(dir));
            return 1;
        }
        if (strcmp(name, "GetTempPathW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_52, __ATOMIC_RELAXED); L_sc2_52:;
            uint32_t nsz = arg32(cpu, 0), buf = arg32(cpu, 1);
            const char *dir = "C:\\Temp\\";
            write_wstr(cpu, buf, nsz, dir);
            stdcall_ret(cpu, 2, (uint32_t)strlen(dir));
            return 1;
        }
        if (strcmp(name, "GetShortPathNameW") == 0 || strcmp(name, "GetLongPathNameW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_53, __ATOMIC_RELAXED); L_sc2_53:;
            char tmp[512];
            read_wstr_ascii(cpu, arg32(cpu, 0), tmp, sizeof(tmp));
            write_wstr(cpu, arg32(cpu, 1), arg32(cpu, 2), tmp);
            stdcall_ret(cpu, 3, (uint32_t)strlen(tmp));
            return 1;
        }
        if (strcmp(name, "GetDiskFreeSpaceW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_54, __ATOMIC_RELAXED); L_sc2_54:;
            uint32_t p1 = arg32(cpu, 1), p2 = arg32(cpu, 2), p3 = arg32(cpu, 3), p4 = arg32(cpu, 4);
            if (p1 && p1 + 4u <= cpu->mem_size) mem_w32(cpu, p1, 8u);        /* sectors/cluster */
            if (p2 && p2 + 4u <= cpu->mem_size) mem_w32(cpu, p2, 512u);      /* bytes/sector */
            if (p3 && p3 + 4u <= cpu->mem_size) mem_w32(cpu, p3, 10000000u); /* free clusters */
            if (p4 && p4 + 4u <= cpu->mem_size) mem_w32(cpu, p4, 20000000u); /* total clusters */
            stdcall_ret(cpu, 5, 1u);
            return 1;
        }
        if (strcmp(name, "GetDiskFreeSpaceExW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_55, __ATOMIC_RELAXED); L_sc2_55:;
            uint32_t p1 = arg32(cpu, 1), p2 = arg32(cpu, 2), p3 = arg32(cpu, 3);
            uint64_t avail = 100ull * 1024 * 1024 * 1024;
            if (p1 && p1 + 8u <= cpu->mem_size) mem_w64(cpu, p1, avail);
            if (p2 && p2 + 8u <= cpu->mem_size) mem_w64(cpu, p2, avail * 2ull);
            if (p3 && p3 + 8u <= cpu->mem_size) mem_w64(cpu, p3, avail);
            stdcall_ret(cpu, 4, 1u);
            return 1;
        }
        if (strcmp(name, "GetUserDefaultLCID") == 0 || strcmp(name, "GetSystemDefaultLCID") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_56, __ATOMIC_RELAXED); L_sc2_56:;
            stdcall_ret(cpu, 0, 0x0409u); /* en-US */
            return 1;
        }
        if (strcmp(name, "GetLocaleInfoW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_57, __ATOMIC_RELAXED); L_sc2_57:;
            uint32_t buf = arg32(cpu, 2), nsz = arg32(cpu, 3);
            const char *val = "en-US";
            if (buf && nsz) write_wstr(cpu, buf, nsz, val);
            stdcall_ret(cpu, 4, (uint32_t)strlen(val) + 1u);
            return 1;
        }
        if (strcmp(name, "LoadLibraryW") == 0 || strcmp(name, "LoadLibraryExW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_58, __ATOMIC_RELAXED); L_sc2_58:;
            int nargs = (strcmp(name, "LoadLibraryExW") == 0) ? 3 : 1;
            char mod[256];
            read_wstr_ascii(cpu, arg32(cpu, 0), mod, sizeof(mod));
            /* Return dummy handle 0x7D00B7E7 for Battle.net.dll (GetProcAddress returns NULL)
             * so SC2 skips the patch prompt and boots directly into the engine! */
            int is_bnet = (strstr(mod, "Battle.net") != NULL || strstr(mod, "battle.net") != NULL);
            int is_null = (strstr(mod, "DbgHelp") != NULL || strstr(mod, "dbghelp") != NULL ||
                           strstr(mod, "RzAPM") != NULL || strstr(mod, "rzapm") != NULL);
            uint32_t hmod = is_null ? 0u : (is_bnet ? 0x7D00B7E7u : 0x7D000000u);
            fprintf(stderr, "[sc2] %s(\"%s\") -> 0x%08x\n", name, mod, hmod);
            stdcall_ret(cpu, nargs, hmod);
            return 1;
        }
        if (strcmp(name, "CreateProcessW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_59, __ATOMIC_RELAXED); L_sc2_59:;
            uint32_t lpi = arg32(cpu, 9);
            if (lpi && lpi + 16u <= cpu->mem_size) {
                mem_w32(cpu, lpi + 0u, 0xF00D0001u);
                mem_w32(cpu, lpi + 4u, 0xF00D0002u);
                mem_w32(cpu, lpi + 8u, 0x1234u);
                mem_w32(cpu, lpi + 12u, 0x1235u);
            }
            fprintf(stderr, "[sc2] CreateProcessW -> TRUE (fake pid 0x1234)\n");
            stdcall_ret(cpu, 10, 1u);
            return 1;
        }
        if (strcmp(name, "CreateDirectoryW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_60, __ATOMIC_RELAXED); L_sc2_60:;
            char wpath[512], host[1024];
            read_wstr_ascii(cpu, arg32(cpu, 0), wpath, sizeof(wpath));
            recomp_resolve_game_path(wpath, host, sizeof(host), 1);
            for (char *p = host + 1; *p; ++p) {
                if (*p == '/') { *p = '\0'; mkdir(host, 0755); *p = '/'; }
            }
            mkdir(host, 0755);
            stdcall_ret(cpu, 2, 1u);
            return 1;
        }
        if (strcmp(name, "GetFileTime") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_61, __ATOMIC_RELAXED); L_sc2_61:;
            for (int k = 1; k <= 3; ++k) {
                uint32_t p = arg32(cpu, k);
                if (p && p + 8u <= cpu->mem_size) memset(cpu->mem + p, 0, 8u);
            }
            stdcall_ret(cpu, 4, 1u);
            return 1;
        }
        if (strcmp(name, "DeleteFileW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_62, __ATOMIC_RELAXED); L_sc2_62:;
            char wpath[512], host[1024];
            read_wstr_ascii(cpu, arg32(cpu, 0), wpath, sizeof(wpath));
            recomp_resolve_game_path(wpath, host, sizeof(host), 1);
            int rc = (unlink(host) == 0) ? 1 : 0;
            stdcall_ret(cpu, 1, (uint32_t)rc);
            return 1;
        }
        if (strcmp(name, "RemoveDirectoryW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_63, __ATOMIC_RELAXED); L_sc2_63:; stdcall_ret(cpu, 1, 1u); return 1; }
        if (strcmp(name, "SetFileAttributesW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_64, __ATOMIC_RELAXED); L_sc2_64:; stdcall_ret(cpu, 2, 1u); return 1; }
        if (strcmp(name, "MoveFileW") == 0)        { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_65, __ATOMIC_RELAXED); L_sc2_65:; stdcall_ret(cpu, 2, 1u); return 1; }
        if (strcmp(name, "MoveFileExW") == 0)      { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_66, __ATOMIC_RELAXED); L_sc2_66:; stdcall_ret(cpu, 3, 1u); return 1; }
        if (strcmp(name, "CopyFileW") == 0)        { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_67, __ATOMIC_RELAXED); L_sc2_67:; stdcall_ret(cpu, 3, 1u); return 1; }
        if (strcmp(name, "GetDriveTypeW") == 0)    { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_68, __ATOMIC_RELAXED); L_sc2_68:; stdcall_ret(cpu, 1, 3u); return 1; } /* DRIVE_FIXED */
        if (strcmp(name, "GetComputerNameW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_69, __ATOMIC_RELAXED); L_sc2_69:;
            uint32_t buf = arg32(cpu, 0), plen = arg32(cpu, 1);
            write_wstr(cpu, buf, 32u, "PS4-SC2");
            if (plen && plen + 4u <= cpu->mem_size) mem_w32(cpu, plen, 7u);
            stdcall_ret(cpu, 2, 1u);
            return 1;
        }
        if (strcmp(name, "GetLogicalDrives") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_70, __ATOMIC_RELAXED); L_sc2_70:; stdcall_ret(cpu, 0, 4u); return 1; } /* C: */
        if (strcmp(name, "CreateToolhelp32Snapshot") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_71, __ATOMIC_RELAXED); L_sc2_71:; stdcall_ret(cpu, 2, 0xFFFFFFFFu); return 1; }
        if (strcmp(name, "GetProcessWorkingSetSize") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_72, __ATOMIC_RELAXED); L_sc2_72:;
            uint32_t pmin = arg32(cpu, 1), pmax = arg32(cpu, 2);
            if (pmin && pmin + 4u <= cpu->mem_size) mem_w32(cpu, pmin, 64u * 1024u * 1024u);
            if (pmax && pmax + 4u <= cpu->mem_size) mem_w32(cpu, pmax, 512u * 1024u * 1024u);
            stdcall_ret(cpu, 3, 1u);
            return 1;
        }
        if (strcmp(name, "SetProcessWorkingSetSize") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_73, __ATOMIC_RELAXED); L_sc2_73:; stdcall_ret(cpu, 3, 1u); return 1; }
        if (strcmp(name, "NtQuerySystemInformation") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_74, __ATOMIC_RELAXED); L_sc2_74:;
            uint32_t buf = arg32(cpu, 1), len = arg32(cpu, 2), pret = arg32(cpu, 3);
            if (buf && len && buf + len <= cpu->mem_size) memset(cpu->mem + buf, 0, len);
            if (pret && pret + 4u <= cpu->mem_size) mem_w32(cpu, pret, len);
            stdcall_ret(cpu, 4, 0u);
            return 1;
        }
        if (strcmp(name, "Thread32First") == 0 || strcmp(name, "Thread32Next") == 0 ||
            strcmp(name, "Module32FirstW") == 0 || strcmp(name, "Module32NextW") == 0 ||
            strcmp(name, "Process32FirstW") == 0 || strcmp(name, "Process32NextW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_75, __ATOMIC_RELAXED); L_sc2_75:;
            stdcall_ret(cpu, 2, 0u);
            return 1;
        }
        if (strcmp(name, "GetCurrentThread") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_76, __ATOMIC_RELAXED); L_sc2_76:; stdcall_ret(cpu, 0, 0xFFFFFFFEu); return 1; }
        if (strcmp(name, "GetCurrentProcess") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_77, __ATOMIC_RELAXED); L_sc2_77:; stdcall_ret(cpu, 0, 0xFFFFFFFFu); return 1; }
        if (strcmp(name, "DuplicateHandle") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_78, __ATOMIC_RELAXED); L_sc2_78:;
            uint32_t ptgt = arg32(cpu, 3);
            if (ptgt && ptgt + 4u <= cpu->mem_size) mem_w32(cpu, ptgt, arg32(cpu, 1));
            stdcall_ret(cpu, 7, 1u);
            return 1;
        }
        if (strcmp(name, "SetThreadPriority") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_79, __ATOMIC_RELAXED); L_sc2_79:; stdcall_ret(cpu, 2, 1u); return 1; }
        if (strcmp(name, "GetThreadPriority") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_80, __ATOMIC_RELAXED); L_sc2_80:; stdcall_ret(cpu, 1, 0u); return 1; }
        if (strcmp(name, "SetPriorityClass") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_81, __ATOMIC_RELAXED); L_sc2_81:; stdcall_ret(cpu, 2, 1u); return 1; }
        if (strcmp(name, "GetPriorityClass") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_82, __ATOMIC_RELAXED); L_sc2_82:; stdcall_ret(cpu, 1, 0x20u); return 1; }
        if (strcmp(name, "SetErrorMode") == 0)      { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_83, __ATOMIC_RELAXED); L_sc2_83:; stdcall_ret(cpu, 1, 0u); return 1; }
        if (strcmp(name, "SetProcessAffinityMask") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_84, __ATOMIC_RELAXED); L_sc2_84:; stdcall_ret(cpu, 2, 1u); return 1; }
        if (strcmp(name, "GetFullPathNameW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_85, __ATOMIC_RELAXED); L_sc2_85:;
            char tmp[512];
            read_wstr_ascii(cpu, arg32(cpu, 0), tmp, sizeof(tmp));
            uint32_t nsz = arg32(cpu, 1), buf = arg32(cpu, 2), ppart = arg32(cpu, 3);
            write_wstr(cpu, buf, nsz, tmp);
            if (ppart && ppart + 4u <= cpu->mem_size) {
                const char *sl = strrchr(tmp, '\\');
                if (!sl) sl = strrchr(tmp, '/');
                mem_w32(cpu, ppart, sl ? (buf + (uint32_t)((sl + 1 - tmp) * 2)) : buf);
            }
            stdcall_ret(cpu, 4, (uint32_t)strlen(tmp));
            return 1;
        }
        if (strcmp(name, "GetFileAttributesW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_86, __ATOMIC_RELAXED); L_sc2_86:;
            char tmp[512];
            read_wstr_ascii(cpu, arg32(cpu, 0), tmp, sizeof(tmp));
            fprintf(stderr, "[fs] GetFileAttributesW(\"%s\") -> INVALID\n", tmp);
            stdcall_ret(cpu, 1, 0xFFFFFFFFu);
            return 1;
        }
        if (strcmp(name, "GetFileAttributesExW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_87, __ATOMIC_RELAXED); L_sc2_87:;
            char tmp[512];
            read_wstr_ascii(cpu, arg32(cpu, 0), tmp, sizeof(tmp));
            fprintf(stderr, "[fs] GetFileAttributesExW(\"%s\") -> 0\n", tmp);
            stdcall_ret(cpu, 3, 0u);
            return 1;
        }
        if (strcmp(name, "CreateFileW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_88, __ATOMIC_RELAXED); L_sc2_88:;
            char tmp[512];
            read_wstr_ascii(cpu, arg32(cpu, 0), tmp, sizeof(tmp));
            fprintf(stderr, "[fs] CreateFileW(\"%s\") -> INVALID\n", tmp);
            stdcall_ret(cpu, 7, 0xFFFFFFFFu);
            return 1;
        }
        if (strcmp(name, "FindFirstFileW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_89, __ATOMIC_RELAXED); L_sc2_89:;
            stdcall_ret(cpu, 2, sc2_find_first_w(cpu, arg32(cpu, 0), arg32(cpu, 1)));
            return 1;
        }
        if (strcmp(name, "FindNextFileW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_90, __ATOMIC_RELAXED); L_sc2_90:;
            stdcall_ret(cpu, 2, sc2_find_next_w(cpu, arg32(cpu, 0), arg32(cpu, 1)));
            return 1;
        }
        if (strcmp(name, "FindClose") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_91, __ATOMIC_RELAXED); L_sc2_91:;
            stdcall_ret(cpu, 1, sc2_find_close(arg32(cpu, 0)));
            return 1;
        }
    }

    /* ---- WSOCK32.dll / WS2_32.dll ---- */
    if (strcasecmp(dll, "WSOCK32.dll") == 0 || strcasecmp(dll, "WS2_32.dll") == 0) {
        if (strcmp(name, "ord#115") == 0 || strcmp(name, "WSAStartup") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_92, __ATOMIC_RELAXED); L_sc2_92:;
            uint32_t p = arg32(cpu, 1);
            if (p && p + 400u <= cpu->mem_size) {
                memset(cpu->mem + p, 0, 400u);
                mem_w16(cpu, p + 0u, (uint16_t)arg32(cpu, 0));
                mem_w16(cpu, p + 2u, 0x0202u);
            }
            stdcall_ret(cpu, 2, 0u);
            return 1;
        }
        if (strcmp(name, "ord#116") == 0 || strcmp(name, "WSACleanup") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_93, __ATOMIC_RELAXED); L_sc2_93:; stdcall_ret(cpu, 0, 0u); return 1; }
        if (strcmp(name, "ord#111") == 0 || strcmp(name, "WSAGetLastError") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_94, __ATOMIC_RELAXED); L_sc2_94:; stdcall_ret(cpu, 0, 0u); return 1; }
        if (strcmp(name, "ord#112") == 0 || strcmp(name, "WSASetLastError") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_95, __ATOMIC_RELAXED); L_sc2_95:; stdcall_ret(cpu, 1, 0u); return 1; }
        if (strcmp(name, "ord#57") == 0  || strcmp(name, "gethostname") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_96, __ATOMIC_RELAXED); L_sc2_96:;
            uint32_t buf = arg32(cpu, 0), len = arg32(cpu, 1);
            if (buf && len > 4u && buf + len <= cpu->mem_size) strcpy((char *)(cpu->mem + buf), "ps4");
            stdcall_ret(cpu, 2, 0u);
            return 1;
        }
        if (strcmp(name, "ord#10") == 0 || strcmp(name, "inet_addr") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_97, __ATOMIC_RELAXED); L_sc2_97:;
            const char *s = guest_cstr(cpu, arg32(cpu, 0));
            unsigned a=0, b=0, c=0, d=0;
            uint32_t res = 0xFFFFFFFFu;
            if (sscanf(s, "%u.%u.%u.%u", &a, &b, &c, &d) == 4)
                res = (a & 0xFFu) | ((b & 0xFFu) << 8) | ((c & 0xFFu) << 16) | ((d & 0xFFu) << 24);
            stdcall_ret(cpu, 1, res);
            return 1;
        }
        if (strcmp(name, "ord#8") == 0 || strcmp(name, "ord#14") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_98, __ATOMIC_RELAXED); L_sc2_98:; /* htonl / ntohl */
            uint32_t v = arg32(cpu, 0);
            stdcall_ret(cpu, 1, __builtin_bswap32(v));
            return 1;
        }
        if (strcmp(name, "ord#9") == 0 || strcmp(name, "ord#15") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_99, __ATOMIC_RELAXED); L_sc2_99:; /* htons / ntohs */
            uint16_t v = (uint16_t)arg32(cpu, 0);
            stdcall_ret(cpu, 1, (uint32_t)((v >> 8) | (v << 8)));
            return 1;
        }
        if (strcmp(name, "ord#23") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_100, __ATOMIC_RELAXED); L_sc2_100:; stdcall_ret(cpu, 3, 0xFFFFFFFFu); return 1; } /* socket */
        if (strcmp(name, "ord#3") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_101, __ATOMIC_RELAXED); L_sc2_101:; stdcall_ret(cpu, 1, 0u); return 1; } /* closesocket */
        if (strcmp(name, "ord#52") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_102, __ATOMIC_RELAXED); L_sc2_102:; stdcall_ret(cpu, 1, 0u); return 1; } /* gethostbyname */
        if (strcmp(name, "ord#18") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_103, __ATOMIC_RELAXED); L_sc2_103:; stdcall_ret(cpu, 5, 0u); return 1; } /* select */
    }

    /* ---- icuuc44.dll / icuin44.dll ---- */
    if (strcasecmp(dll, "icuuc44.dll") == 0 || strcasecmp(dll, "icuin44.dll") == 0) {
        if (strcmp(name, "u_setMemoryFunctions_44") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_104, __ATOMIC_RELAXED); L_sc2_104:;
            uint32_t perr = arg32(cpu, 4);
            if (perr && perr + 4u <= cpu->mem_size) mem_w32(cpu, perr, 0u);
            cdecl_ret(cpu, 0);
            return 1;
        }
        if (strcmp(name, "u_init_44") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_105, __ATOMIC_RELAXED); L_sc2_105:;
            uint32_t perr = arg32(cpu, 0);
            if (perr && perr + 4u <= cpu->mem_size) mem_w32(cpu, perr, 0u);
            cdecl_ret(cpu, 0);
            return 1;
        }
        if (strcmp(name, "u_setDataDirectory_44") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_106, __ATOMIC_RELAXED); L_sc2_106:; cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "u_cleanup_44") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_107, __ATOMIC_RELAXED); L_sc2_107:; cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "??2UMemory@icu_44@@SAPAXI@Z") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_108, __ATOMIC_RELAXED); L_sc2_108:;
            uint32_t sz = arg32(cpu, 0);
            cdecl_ret(cpu, recomp_heap_alloc(cpu, sz ? sz : 16u, 1));
            return 1;
        }
        if (strcmp(name, "??3UMemory@icu_44@@SAXPAX@Z") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_109, __ATOMIC_RELAXED); L_sc2_109:;
            uint32_t p = arg32(cpu, 0);
            if (p) recomp_heap_free(cpu, p);
            cdecl_ret(cpu, 0);
            return 1;
        }
        /* Locale (thiscall) */
        if (strcmp(name, "??0Locale@icu_44@@QAE@XZ") == 0 ||
            strcmp(name, "??0Locale@icu_44@@QAE@PBD000@Z") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_110, __ATOMIC_RELAXED); L_sc2_110:;
            int nargs = (strstr(name, "@XZ") != NULL) ? 0 : 4;
            uint32_t o = cpu->ecx;
            const char *lang = (nargs == 4 && arg32(cpu, 0)) ? guest_cstr(cpu, arg32(cpu, 0)) : "en";
            const char *cnty = (nargs == 4 && arg32(cpu, 1)) ? guest_cstr(cpu, arg32(cpu, 1)) : "US";
            if (o && o + 240u <= cpu->mem_size) {
                memset(cpu->mem + o, 0, 240u);
                snprintf((char *)(cpu->mem + o + 4u), 12, "%s", lang);
                snprintf((char *)(cpu->mem + o + 22u), 4, "%s", cnty);
                char full[32];
                snprintf(full, sizeof(full), "%s%s%s", lang, *cnty ? "_" : "", cnty);
                mem_w32(cpu, o + 28u, (uint32_t)strlen(full));
                strcpy((char *)(cpu->mem + o + 36u), full);
                mem_w32(cpu, o + 32u, o + 36u);
                strcpy((char *)(cpu->mem + o + 200u), full);
                mem_w32(cpu, o + 196u, o + 200u);
            }
            stdcall_ret(cpu, nargs, o);
            return 1;
        }
        if (strcmp(name, "??1Locale@icu_44@@UAE@XZ") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_111, __ATOMIC_RELAXED); L_sc2_111:; stdcall_ret(cpu, 0, 0u); return 1; }
        if (strcmp(name, "??4Locale@icu_44@@QAEAAV01@ABV01@@Z") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_112, __ATOMIC_RELAXED); L_sc2_112:;
            uint32_t dst = cpu->ecx, src = arg32(cpu, 0);
            if (dst && src && dst + 240u <= cpu->mem_size && src + 240u <= cpu->mem_size) {
                memcpy(cpu->mem + dst, cpu->mem + src, 240u);
                mem_w32(cpu, dst + 32u, dst + 36u);
                mem_w32(cpu, dst + 196u, dst + 200u);
            }
            stdcall_ret(cpu, 1, dst);
            return 1;
        }
        if (strcmp(name, "?getDefault@Locale@icu_44@@SAABV12@XZ") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_113, __ATOMIC_RELAXED); L_sc2_113:;
            static uint32_t s_def_loc = 0;
            if (!s_def_loc) {
                s_def_loc = recomp_heap_alloc(cpu, 360u, 1);
                strcpy((char *)(cpu->mem + s_def_loc + 4u), "en");
                strcpy((char *)(cpu->mem + s_def_loc + 22u), "US");
                mem_w32(cpu, s_def_loc + 28u, 5u);
                strcpy((char *)(cpu->mem + s_def_loc + 36u), "en_US");
                mem_w32(cpu, s_def_loc + 32u, s_def_loc + 36u);
                strcpy((char *)(cpu->mem + s_def_loc + 200u), "en_US");
                mem_w32(cpu, s_def_loc + 196u, s_def_loc + 200u);
            }
            cdecl_ret(cpu, s_def_loc);
            return 1;
        }
        if (strcmp(name, "?setDefault@Locale@icu_44@@SAXABV12@AAW4UErrorCode@@@Z") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_114, __ATOMIC_RELAXED); L_sc2_114:;
            uint32_t perr = arg32(cpu, 1);
            if (perr && perr + 4u <= cpu->mem_size) mem_w32(cpu, perr, 0u);
            cdecl_ret(cpu, 0u);
            return 1;
        }
        /* UnicodeString (thiscall): +4 len, +8 cap, +12 buf(UTF-16), +16 flags */
        if (strcmp(name, "??0UnicodeString@icu_44@@QAE@XZ") == 0 ||
            strcmp(name, "??0UnicodeString@icu_44@@QAE@PB_W@Z") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_115, __ATOMIC_RELAXED); L_sc2_115:;
            int has_w = (strstr(name, "PB_W") != NULL);
            uint32_t o = cpu->ecx;
            uint32_t src = has_w ? arg32(cpu, 0) : 0u;
            uint32_t n = 0u;
            if (src) while (src + n * 2u + 2u <= cpu->mem_size && mem_r16(cpu, src + n * 2u)) n++;
            uint32_t b = recomp_heap_alloc(cpu, n * 2u + 2u, 1);
            if (src && n) memcpy(cpu->mem + b, cpu->mem + src, n * 2u);
            mem_w16(cpu, b + n * 2u, 0u);
            if (o && o + 24u <= cpu->mem_size) {
                mem_w32(cpu, o + 4u, n);
                mem_w32(cpu, o + 8u, n + 1u);
                mem_w32(cpu, o + 12u, b);
                mem_w16(cpu, o + 16u, 0u);
                mem_w32(cpu, o + 20u, n + 1u);
            }
            stdcall_ret(cpu, has_w ? 1 : 0, o);
            return 1;
        }
        if (strcmp(name, "??1UnicodeString@icu_44@@UAE@XZ") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_116, __ATOMIC_RELAXED); L_sc2_116:;
            uint32_t o = cpu->ecx;
            if (o && o + 16u <= cpu->mem_size) {
                uint32_t b = mem_r32(cpu, o + 12u);
                if (b) recomp_heap_free(cpu, b);
            }
            stdcall_ret(cpu, 0, 0u);
            return 1;
        }
        if (strcmp(name, "??4UnicodeString@icu_44@@QAEAAV01@ABV01@@Z") == 0 ||
            strcmp(name, "?setTo@UnicodeString@icu_44@@QAEAAV12@ABV12@@Z") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_117, __ATOMIC_RELAXED); L_sc2_117:;
            uint32_t o = cpu->ecx, s = arg32(cpu, 0);
            if (o != s && o && s && o + 24u <= cpu->mem_size && s + 16u <= cpu->mem_size) {
                uint32_t n = mem_r32(cpu, s + 4u), sb = mem_r32(cpu, s + 12u);
                uint32_t oldb = mem_r32(cpu, o + 12u);
                uint32_t b = recomp_heap_alloc(cpu, n * 2u + 2u, 1);
                if (sb && n) memcpy(cpu->mem + b, cpu->mem + sb, n * 2u);
                mem_w16(cpu, b + n * 2u, 0u);
                mem_w32(cpu, o + 4u, n); mem_w32(cpu, o + 8u, n + 1u);
                mem_w32(cpu, o + 12u, b); mem_w32(cpu, o + 20u, n + 1u);
                if (oldb) recomp_heap_free(cpu, oldb);
            }
            stdcall_ret(cpu, 1, o);
            return 1;
        }
        if (strcmp(name, "?getTerminatedBuffer@UnicodeString@icu_44@@QAEPB_WXZ") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_118, __ATOMIC_RELAXED); L_sc2_118:;
            uint32_t o = cpu->ecx;
            uint32_t b = (o && o + 16u <= cpu->mem_size) ? mem_r32(cpu, o + 12u) : 0u;
            stdcall_ret(cpu, 0, b);
            return 1;
        }
        if (strcmp(name, "?toLower@UnicodeString@icu_44@@QAEAAV12@ABVLocale@2@@Z") == 0 ||
            strcmp(name, "?toUpper@UnicodeString@icu_44@@QAEAAV12@ABVLocale@2@@Z") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_119, __ATOMIC_RELAXED); L_sc2_119:;
            int up = (name[3] == 'U');
            uint32_t o = cpu->ecx;
            if (o && o + 16u <= cpu->mem_size) {
                uint32_t n = mem_r32(cpu, o + 4u), b = mem_r32(cpu, o + 12u);
                for (uint32_t i = 0; i < n && b + i * 2u + 2u <= cpu->mem_size; i++) {
                    uint16_t ch = mem_r16(cpu, b + i * 2u);
                    if (up && ch >= 'a' && ch <= 'z') mem_w16(cpu, b + i * 2u, (uint16_t)(ch - 32));
                    if (!up && ch >= 'A' && ch <= 'Z') mem_w16(cpu, b + i * 2u, (uint16_t)(ch + 32));
                }
            }
            stdcall_ret(cpu, 1, o);
            return 1;
        }
        if (strcmp(name, "?getLength@UnicodeString@icu_44@@MBEHXZ") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_120, __ATOMIC_RELAXED); L_sc2_120:;
            uint32_t o = cpu->ecx;
            stdcall_ret(cpu, 0, (o && o + 8u <= cpu->mem_size) ? mem_r32(cpu, o + 4u) : 0u);
            return 1;
        }
        /* BreakIterator */
        if (strstr(name, "BreakIterator@icu_44@@") != NULL) {
            extern void sc2_set_active_cpu(RecompCpu *cpu);
            extern uint32_t sc2_icu_breakiterator(uint32_t genre);
            sc2_set_active_cpu(cpu);
            uint32_t perr = arg32(cpu, 1);
            if (perr && perr + 4u <= cpu->mem_size) mem_w32(cpu, perr, 0u);
            uint32_t genre = strstr(name, "Word") ? 1u : strstr(name, "Line") ? 2u : strstr(name, "Sentence") ? 3u : 0u;
            cdecl_ret(cpu, sc2_icu_breakiterator(genre));
            return 1;
        }
        /* NumberFormat / DateFormat -> U_UNSUPPORTED_ERROR / NULL */
        if (strstr(name, "NumberFormat@icu_44@@") != NULL) {
            if (strstr(name, "create")) {
                uint32_t perr = arg32(cpu, 1);
                if (perr && perr + 4u <= cpu->mem_size) mem_w32(cpu, perr, 16u);
                cdecl_ret(cpu, 0u);
                return 1;
            }
            stdcall_ret(cpu, strstr(name, "NAAV") ? 3 : 2, arg32(cpu, strstr(name, "NAAV") ? 2 : 1));
            return 1;
        }
        if (strstr(name, "DateFormat@icu_44@@") != NULL) { cdecl_ret(cpu, 0u); return 1; }
    }

    /* ---- ADVAPI32.dll ---- */
    if (strcasecmp(dll, "ADVAPI32.dll") == 0) {
        if (strcmp(name, "RegOpenKeyExW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_121, __ATOMIC_RELAXED); L_sc2_121:;
            char key[256];
            read_wstr_ascii(cpu, arg32(cpu, 1), key, sizeof(key));
            fprintf(stderr, "[reg] RegOpenKeyExW(\"%s\") -> FILE_NOT_FOUND\n", key);
            stdcall_ret(cpu, 5, 2u); /* ERROR_FILE_NOT_FOUND */
            return 1;
        }
        if (strcmp(name, "RegCreateKeyExW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_122, __ATOMIC_RELAXED); L_sc2_122:;
            uint32_t phk = arg32(cpu, 7);
            if (phk && phk + 4u <= cpu->mem_size) mem_w32(cpu, phk, 0x55000001u);
            stdcall_ret(cpu, 9, 0u);
            return 1;
        }
        if (strcmp(name, "RegQueryValueExW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_123, __ATOMIC_RELAXED); L_sc2_123:; stdcall_ret(cpu, 6, 2u); return 1; }
        if (strcmp(name, "RegSetValueExW") == 0)   { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_124, __ATOMIC_RELAXED); L_sc2_124:; stdcall_ret(cpu, 6, 0u); return 1; }
        if (strcmp(name, "RegCloseKey") == 0)      { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_125, __ATOMIC_RELAXED); L_sc2_125:; stdcall_ret(cpu, 1, 0u); return 1; }
        if (strcmp(name, "RegDeleteValueW") == 0 || strcmp(name, "RegDeleteKeyW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_126, __ATOMIC_RELAXED); L_sc2_126:; stdcall_ret(cpu, 2, 0u); return 1; }
        if (strcmp(name, "GetUserNameW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_127, __ATOMIC_RELAXED); L_sc2_127:;
            uint32_t buf = arg32(cpu, 0), plen = arg32(cpu, 1);
            write_wstr(cpu, buf, 32u, "Player");
            if (plen && plen + 4u <= cpu->mem_size) mem_w32(cpu, plen, 7u);
            stdcall_ret(cpu, 2, 1u);
            return 1;
        }
        if (strcmp(name, "InitializeSecurityDescriptor") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_128, __ATOMIC_RELAXED); L_sc2_128:; stdcall_ret(cpu, 2, 1u); return 1; }
        if (strcmp(name, "SetSecurityDescriptorDacl") == 0)    { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_129, __ATOMIC_RELAXED); L_sc2_129:; stdcall_ret(cpu, 4, 1u); return 1; }
        if (strcmp(name, "SetNamedSecurityInfoW") == 0)        { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_130, __ATOMIC_RELAXED); L_sc2_130:; stdcall_ret(cpu, 7, 0u); return 1; }
        if (strcmp(name, "GetNamedSecurityInfoW") == 0)        { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_131, __ATOMIC_RELAXED); L_sc2_131:; stdcall_ret(cpu, 8, 5u); return 1; }
        if (strcmp(name, "SetEntriesInAclW") == 0)             { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_132, __ATOMIC_RELAXED); L_sc2_132:; stdcall_ret(cpu, 4, 0u); return 1; }
        if (strcmp(name, "BuildExplicitAccessWithNameW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_133, __ATOMIC_RELAXED); L_sc2_133:; stdcall_ret(cpu, 5, 0u); return 1; }
        if (strcmp(name, "AllocateAndInitializeSid") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_134, __ATOMIC_RELAXED); L_sc2_134:;
            uint32_t psid = arg32(cpu, 10);
            if (psid && psid + 4u <= cpu->mem_size) mem_w32(cpu, psid, recomp_heap_alloc(cpu, 32u, 1));
            stdcall_ret(cpu, 11, 1u);
            return 1;
        }
        if (strcmp(name, "FreeSid") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_135, __ATOMIC_RELAXED); L_sc2_135:; stdcall_ret(cpu, 1, 0u); return 1; }
    }

    /* ---- SHELL32.dll ---- */
    if (strcasecmp(dll, "SHELL32.dll") == 0) {
        if (strcmp(name, "SHGetFolderPathW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_136, __ATOMIC_RELAXED); L_sc2_136:;
            uint32_t buf = arg32(cpu, 4);
            write_wstr(cpu, buf, 260u, "C:\\Users\\Player\\Documents");
            stdcall_ret(cpu, 5, 0u); /* S_OK */
            return 1;
        }
    }

    /* ---- PSAPI.DLL ---- */
    if (strcasecmp(dll, "PSAPI.DLL") == 0) {
        if (strcmp(name, "GetProcessMemoryInfo") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_137, __ATOMIC_RELAXED); L_sc2_137:;
            uint32_t p = arg32(cpu, 1), sz = arg32(cpu, 2);
            if (p && p + sz <= cpu->mem_size) memset(cpu->mem + p, 0, sz);
            stdcall_ret(cpu, 3, 1u);
            return 1;
        }
        if (strcmp(name, "EnumProcessModules") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_138, __ATOMIC_RELAXED); L_sc2_138:;
            uint32_t p = arg32(cpu, 1), pneed = arg32(cpu, 3);
            if (p && p + 4u <= cpu->mem_size) mem_w32(cpu, p, 0x00800000u);
            if (pneed && pneed + 4u <= cpu->mem_size) mem_w32(cpu, pneed, 4u);
            stdcall_ret(cpu, 4, 1u);
            return 1;
        }
        if (strcmp(name, "GetModuleInformation") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_139, __ATOMIC_RELAXED); L_sc2_139:;
            uint32_t p = arg32(cpu, 2);
            if (p && p + 12u <= cpu->mem_size) {
                mem_w32(cpu, p + 0u, 0x00800000u);
                mem_w32(cpu, p + 4u, 0x02de4000u);
                mem_w32(cpu, p + 8u, 0x00baf6e0u);
            }
            stdcall_ret(cpu, 4, 1u);
            return 1;
        }
        if (strcmp(name, "GetModuleBaseNameW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_140, __ATOMIC_RELAXED); L_sc2_140:;
            write_wstr(cpu, arg32(cpu, 2), arg32(cpu, 3), "SC2.exe");
            stdcall_ret(cpu, 4, 7u);
            return 1;
        }
    }

    /* ---- COMCTL32.dll ---- */
    if (strcasecmp(dll, "COMCTL32.dll") == 0) {
        if (strcmp(name, "InitCommonControlsEx") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_141, __ATOMIC_RELAXED); L_sc2_141:; stdcall_ret(cpu, 1, 1u); return 1; }
    }

    /* ---- USER32.dll (SC2 W-APIs + display/input) ---- */
    if (strcasecmp(dll, "USER32.dll") == 0 || strcasecmp(dll, "DYNAMIC") == 0) {
        static uint32_t s_sc2_wndproc = 0;
        if (strcmp(name, "GetAsyncKeyState") == 0 || strcmp(name, "GetKeyState") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_142, __ATOMIC_RELAXED); L_sc2_142:;
            extern uint16_t hal_sc2_get_key_state(int vk) __attribute__((weak));
            uint32_t st = hal_sc2_get_key_state ? (uint32_t)hal_sc2_get_key_state((int)arg32(cpu, 0)) : 0u;
            stdcall_ret(cpu, 1, st);
            return 1;
        }
        if (strcmp(name, "RegisterClassExW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_143, __ATOMIC_RELAXED); L_sc2_143:;
            uint32_t wc = arg32(cpu, 0);
            if (wc && wc + 12u <= cpu->mem_size) {
                uint32_t wp = mem_r32(cpu, wc + 8u);
                if (wp && !s_sc2_wndproc) {
                    s_sc2_wndproc = wp;
                    fprintf(stderr, "[user32] RegisterClassExW captured WndProc=0x%08x\n", wp);
                }
            }
            stdcall_ret(cpu, 1, 0xC001u);
            return 1;
        }
        if (strcmp(name, "UnregisterClassW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_144, __ATOMIC_RELAXED); L_sc2_144:; stdcall_ret(cpu, 2, 1u); return 1; }
        if (strcmp(name, "CreateWindowExW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_145, __ATOMIC_RELAXED); L_sc2_145:;
            char title[256];
            read_wstr_ascii(cpu, arg32(cpu, 2), title, sizeof(title));
            fprintf(stderr, "[user32] CreateWindowExW(title=\"%s\", w=%u, h=%u) -> hwnd=0x00010001\n",
                    title, arg32(cpu, 6), arg32(cpu, 7));
            stdcall_ret(cpu, 12, 0x00010001u);
            return 1;
        }
        if (strcmp(name, "DefWindowProcW") == 0)   { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_146, __ATOMIC_RELAXED); L_sc2_146:; stdcall_ret(cpu, 4, 0u); return 1; }
        if (strcmp(name, "LoadCursorW") == 0)      { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_147, __ATOMIC_RELAXED); L_sc2_147:; stdcall_ret(cpu, 2, 0x00010010u); return 1; }
        if (strcmp(name, "LoadIconW") == 0)        { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_148, __ATOMIC_RELAXED); L_sc2_148:; stdcall_ret(cpu, 2, 0x00010011u); return 1; }
        if (strcmp(name, "LoadImageW") == 0)       { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_149, __ATOMIC_RELAXED); L_sc2_149:; stdcall_ret(cpu, 6, 0x00010012u); return 1; }
        if (strcmp(name, "SetWindowTextW") == 0)   { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_150, __ATOMIC_RELAXED); L_sc2_150:; stdcall_ret(cpu, 2, 1u); return 1; }
        if (strcmp(name, "GetWindowTextW") == 0)   { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_151, __ATOMIC_RELAXED); L_sc2_151:; stdcall_ret(cpu, 3, 0u); return 1; }
        if (strcmp(name, "PeekMessageW") == 0 || strcmp(name, "GetMessageW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_152, __ATOMIC_RELAXED); L_sc2_152:;
            extern int  hal_sc2_pop_win32_msg(uint32_t *msg, uint32_t *wp, uint32_t *lp) __attribute__((weak));
            extern void hal_sc2_get_cursor(int *x, int *y) __attribute__((weak));
            static int s_peek_valid = 0;
            static uint32_t s_peek_m = 0, s_peek_wp = 0, s_peek_lp = 0;
            int is_get = (name[0] == 'G');
            uint32_t pmsg = arg32(cpu, 0);
            uint32_t remove_flag = is_get ? 1u : (arg32(cpu, 4) & 1u);
            int nargs = is_get ? 4 : 5;
            static int s_no_live_input = -1;
            if (s_no_live_input < 0) s_no_live_input = (getenv("SC2_NO_LIVE_INPUT") != NULL);
            if (!s_no_live_input && !s_peek_valid && hal_sc2_pop_win32_msg && hal_sc2_pop_win32_msg(&s_peek_m, &s_peek_wp, &s_peek_lp)) {
                s_peek_valid = 1;
            }
            if (s_peek_valid) {
                uint32_t m = s_peek_m, wp = s_peek_wp, lp = s_peek_lp;
#ifdef __PS4__
                static unsigned logged_presses;
                if (remove_flag && pmsg && (m == 0x0100u || m == 0x0201u || m == 0x0203u) && logged_presses < 12) {
                    char message[100];
                    snprintf(message, sizeof(message), "[input] game received msg=0x%x wp=0x%x lp=0x%x", m, wp, lp);
                    extern void ps4_trace(const char *);
                    ps4_trace(message);
                    logged_presses++;
                }
#endif
                if (remove_flag) s_peek_valid = 0;
                if (pmsg && pmsg + 28u <= cpu->mem_size) {
                    int mx = 640, my = 360;
                    if (hal_sc2_get_cursor) hal_sc2_get_cursor(&mx, &my);
                    mem_w32(cpu, pmsg + 0u,  0x00010001u);
                    mem_w32(cpu, pmsg + 4u,  m);
                    mem_w32(cpu, pmsg + 8u,  wp);
                    mem_w32(cpu, pmsg + 12u, lp);
                    mem_w32(cpu, pmsg + 16u, (uint32_t)clock());
                    mem_w32(cpu, pmsg + 20u, (uint32_t)mx);
                    mem_w32(cpu, pmsg + 24u, (uint32_t)my);
                }
                stdcall_ret(cpu, nargs, (is_get && m == 0x0012u) ? 0u : 1u);
                return 1;
            }
            if (is_get && pmsg && pmsg + 28u <= cpu->mem_size) {
                memset(cpu->mem + pmsg, 0, 28u);
                mem_w32(cpu, pmsg + 0u, 0x00010001u);
            }
            stdcall_ret(cpu, nargs, is_get ? 1u : 0u);
            return 1;
        }
        if (strcmp(name, "TranslateMessage") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_153, __ATOMIC_RELAXED); L_sc2_153:;
            stdcall_ret(cpu, 1, 1u);
            return 1;
        }
        if (strcmp(name, "GetMessageTime") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_154, __ATOMIC_RELAXED); L_sc2_154:;
            extern uint32_t hal_get_time_ms(void);
            stdcall_ret(cpu, 0, hal_get_time_ms());
            return 1;
        }
        if (strcmp(name, "GetMessagePos") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_155, __ATOMIC_RELAXED); L_sc2_155:;
            extern void hal_sc2_get_cursor(int *x, int *y) __attribute__((weak));
            int mx = 640, my = 360;
            if (hal_sc2_get_cursor) hal_sc2_get_cursor(&mx, &my);
            stdcall_ret(cpu, 0, ((uint32_t)(uint16_t)my << 16) | (uint16_t)mx);
            return 1;
        }
        if (strcmp(name, "GetMessageExtraInfo") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_156, __ATOMIC_RELAXED); L_sc2_156:; stdcall_ret(cpu, 0, 0u); return 1; }
        if (strcmp(name, "TrackMouseEvent") == 0)     { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_157, __ATOMIC_RELAXED); L_sc2_157:; stdcall_ret(cpu, 1, 1u); return 1; }
        if (strcmp(name, "PostMessageW") == 0)        { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_158, __ATOMIC_RELAXED); L_sc2_158:; stdcall_ret(cpu, 4, 1u); return 1; }
        if (strcmp(name, "SendMessageW") == 0)        { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_159, __ATOMIC_RELAXED); L_sc2_159:; stdcall_ret(cpu, 4, 0u); return 1; }
        if (strcmp(name, "VkKeyScanW") == 0)          { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_160, __ATOMIC_RELAXED); L_sc2_160:; stdcall_ret(cpu, 1, arg32(cpu, 0) & 0xFFu); return 1; }
        if (strcmp(name, "DispatchMessageW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_161, __ATOMIC_RELAXED); L_sc2_161:;
            uint32_t pmsg = arg32(cpu, 0);
            uint32_t res = 0u;
            if (s_sc2_wndproc && pmsg && pmsg + 16u <= cpu->mem_size) {
                uint32_t hwnd = mem_r32(cpu, pmsg + 0u);
                uint32_t m    = mem_r32(cpu, pmsg + 4u);
                uint32_t wp   = mem_r32(cpu, pmsg + 8u);
                uint32_t lp   = mem_r32(cpu, pmsg + 12u);
#ifdef __PS4__
                static unsigned dispatch_logs;
                if (dispatch_logs < 32 && (m == 0x0006 || m == 0x0007 || m == 0x001c ||
                    m == 0x0100 || (m >= 0x0201 && m <= 0x0206))) {
                    char text[144];
                    snprintf(text, sizeof(text), "[input] dispatch proc=%08x msg=%x wp=%x lp=%x", s_sc2_wndproc, m, wp, lp);
                    extern void ps4_trace(const char *);
                    ps4_trace(text);
                    ++dispatch_logs;
                }
#endif
                stdcall_ret(cpu, 1, 0u);
                push32(cpu, lp);
                push32(cpu, wp);
                push32(cpu, m);
                push32(cpu, hwnd);
                push32(cpu, RECOMP_RETURN_SENTINEL);
                recomp_call(cpu, s_sc2_wndproc);
                return 1;
            }
            stdcall_ret(cpu, 1, res);
            return 1;
        }
        if (strcmp(name, "MsgWaitForMultipleObjects") == 0 || strcmp(name, "MsgWaitForMultipleObjectsEx") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_162, __ATOMIC_RELAXED); L_sc2_162:;
            uint32_t ms = arg32(cpu, 3);
            if (ms > 10u) usleep(10000u);
            else if (ms > 0u) usleep(ms * 1000u);
            stdcall_ret(cpu, 5, 0x102u); /* WAIT_TIMEOUT */
            return 1;
        }
        if (strcmp(name, "GetWindowPlacement") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_163, __ATOMIC_RELAXED); L_sc2_163:;
            uint32_t p = arg32(cpu, 1);
            if (p && p + 44u <= cpu->mem_size) {
                memset(cpu->mem + p, 0, 44u);
                mem_w32(cpu, p + 0u, 44u);
                mem_w32(cpu, p + 8u, 1u); /* SW_SHOWNORMAL */
                mem_w32(cpu, p + 36u, 1280u);
                mem_w32(cpu, p + 40u, 720u);
            }
            stdcall_ret(cpu, 2, 1u);
            return 1;
        }
        if (strcmp(name, "SetWindowPlacement") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_164, __ATOMIC_RELAXED); L_sc2_164:; stdcall_ret(cpu, 2, 1u); return 1; }
        if (strcmp(name, "IsIconic") == 0 || strcmp(name, "IsZoomed") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_165, __ATOMIC_RELAXED); L_sc2_165:; stdcall_ret(cpu, 1, 0u); return 1; }
        if (strcmp(name, "MessageBoxW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_166, __ATOMIC_RELAXED); L_sc2_166:;
            char txt[512], cap[256];
            uint32_t utype = arg32(cpu, 3);
            uint32_t ret_va = mem_r32(cpu, cpu->esp);
            read_wstr_ascii(cpu, arg32(cpu, 1), txt, sizeof(txt));
            read_wstr_ascii(cpu, arg32(cpu, 2), cap, sizeof(cap));
            fprintf(stderr, "[user32] MessageBoxW(\"%s\": \"%s\", type=0x%x, ret=0x%08x) -> 1 (IDOK)\n", cap, txt, utype, ret_va);
            stdcall_ret(cpu, 4, 1u);
            return 1;
        }
        if (strcmp(name, "GetKeyboardLayout") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_167, __ATOMIC_RELAXED); L_sc2_167:; stdcall_ret(cpu, 1, 0x04090409u); return 1; }
        if (strcmp(name, "GetKeyboardLayoutList") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_168, __ATOMIC_RELAXED); L_sc2_168:;
            uint32_t n = arg32(cpu, 0), p = arg32(cpu, 1);
            if (n > 0 && p && p + 4u <= cpu->mem_size) mem_w32(cpu, p, 0x04090409u);
            stdcall_ret(cpu, 2, 1u);
            return 1;
        }
        if (strcmp(name, "ActivateKeyboardLayout") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_169, __ATOMIC_RELAXED); L_sc2_169:; stdcall_ret(cpu, 2, 0x04090409u); return 1; }
        if (strcmp(name, "ToUnicodeEx") == 0)   { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_170, __ATOMIC_RELAXED); L_sc2_170:; stdcall_ret(cpu, 7, 0u); return 1; }
        if (strcmp(name, "VkKeyScanExW") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_171, __ATOMIC_RELAXED); L_sc2_171:; stdcall_ret(cpu, 2, arg32(cpu, 0)); return 1; }
        if (strcmp(name, "GetKeyNameTextW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_172, __ATOMIC_RELAXED); L_sc2_172:; stdcall_ret(cpu, 3, 0u); return 1; }
        if (strcmp(name, "CreateIconIndirect") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_173, __ATOMIC_RELAXED); L_sc2_173:; stdcall_ret(cpu, 1, 0x00010020u); return 1; }
        if (strcmp(name, "DestroyIcon") == 0 || strcmp(name, "DestroyCursor") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_174, __ATOMIC_RELAXED); L_sc2_174:; stdcall_ret(cpu, 1, 1u); return 1; }
        if (strcmp(name, "GetIconInfo") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_175, __ATOMIC_RELAXED); L_sc2_175:; stdcall_ret(cpu, 2, 0u); return 1; }
        if (strcmp(name, "GetKeyboardLayoutNameW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_176, __ATOMIC_RELAXED); L_sc2_176:;
            write_wstr(cpu, arg32(cpu, 0), 16u, "00000409");
            stdcall_ret(cpu, 1, 1u);
            return 1;
        }
        if (strcmp(name, "MapVirtualKeyW") == 0)   { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_177, __ATOMIC_RELAXED); L_sc2_177:; stdcall_ret(cpu, 2, arg32(cpu, 0)); return 1; }
        if (strcmp(name, "SystemParametersInfoW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_178, __ATOMIC_RELAXED); L_sc2_178:; stdcall_ret(cpu, 4, 1u); return 1; }
        if (strcmp(name, "GetDoubleClickTime") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_179, __ATOMIC_RELAXED); L_sc2_179:; stdcall_ret(cpu, 0, 500u); return 1; }
        if (strcmp(name, "GetCaretBlinkTime") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_180, __ATOMIC_RELAXED); L_sc2_180:; stdcall_ret(cpu, 0, 500u); return 1; }
        if (strcmp(name, "MonitorFromWindow") == 0 || strcmp(name, "MonitorFromPoint") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_181, __ATOMIC_RELAXED); L_sc2_181:;
            stdcall_ret(cpu, (strcmp(name, "MonitorFromPoint") == 0) ? 3 : 2, 0x00020001u);
            return 1;
        }
        if (strcmp(name, "GetMonitorInfoW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_182, __ATOMIC_RELAXED); L_sc2_182:;
            uint32_t p = arg32(cpu, 1);
            if (p && p + 40u <= cpu->mem_size) {
                mem_w32(cpu, p + 4u, 0u);    mem_w32(cpu, p + 8u, 0u);
                mem_w32(cpu, p + 12u, 1280u); mem_w32(cpu, p + 16u, 720u);
                mem_w32(cpu, p + 20u, 0u);   mem_w32(cpu, p + 24u, 0u);
                mem_w32(cpu, p + 28u, 1280u); mem_w32(cpu, p + 32u, 720u);
                mem_w32(cpu, p + 36u, 1u);   /* MONITORINFOF_PRIMARY */
            }
            stdcall_ret(cpu, 2, 1u);
            return 1;
        }
        if (strcmp(name, "EnumDisplayMonitors") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_183, __ATOMIC_RELAXED); L_sc2_183:;
            uint32_t cb = arg32(cpu, 2), data = arg32(cpu, 3);
            stdcall_ret(cpu, 4, 1u);
            if (cb) {
                uint32_t rc = recomp_heap_alloc(cpu, 16u, 1);
                mem_w32(cpu, rc + 0u, 0u);
                mem_w32(cpu, rc + 4u, 0u);
                mem_w32(cpu, rc + 8u, 1280u);
                mem_w32(cpu, rc + 12u, 720u);
                push32(cpu, data);
                push32(cpu, rc);
                push32(cpu, 0u);
                push32(cpu, 0x00020001u);
                push32(cpu, RECOMP_RETURN_SENTINEL);
                recomp_call(cpu, cb);
                recomp_heap_free(cpu, rc);
            }
            cpu->eax = 1u;
            return 1;
        }
        if (strcmp(name, "EnumDisplayDevicesW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_184, __ATOMIC_RELAXED); L_sc2_184:;
            uint32_t dev_num = arg32(cpu, 1), pdev = arg32(cpu, 2);
            if (dev_num == 0u && pdev && pdev + 840u <= cpu->mem_size) {
                write_wstr(cpu, pdev + 4u, 32u, "\\\\.\\DISPLAY1");
                write_wstr(cpu, pdev + 68u, 128u, "SC2 Recomp GPU (OpenGL/Vulkan)");
                mem_w32(cpu, pdev + 324u, 0x00000005u); /* ACTIVE | PRIMARY_DEVICE */
                stdcall_ret(cpu, 4, 1u);
            } else {
                stdcall_ret(cpu, 4, 0u);
            }
            return 1;
        }
        if (strcmp(name, "EnumDisplaySettingsW") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_185, __ATOMIC_RELAXED); L_sc2_185:;
            uint32_t mode = arg32(cpu, 1), p = arg32(cpu, 2);
            if (mode == 0xFFFFFFFFu || mode == 0u) {
                if (p && p + 220u <= cpu->mem_size) {
                    mem_w32(cpu, p + 168u, 32u);   /* dmBitsPerPel */
                    mem_w32(cpu, p + 172u, 1280u); /* dmPelsWidth */
                    mem_w32(cpu, p + 176u, 720u);  /* dmPelsHeight */
                    mem_w32(cpu, p + 184u, 60u);   /* dmDisplayFrequency */
                }
                stdcall_ret(cpu, 3, 1u);
            } else {
                stdcall_ret(cpu, 3, 0u);
            }
            return 1;
        }
    }

    /* ---- MSVCR80.dll ---- */
    if (strcasecmp(dll, "MSVCR80.dll") == 0) {
        if (strcmp(name, "__set_app_type") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_186, __ATOMIC_RELAXED); L_sc2_186:; cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "__setusermatherr") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_187, __ATOMIC_RELAXED); L_sc2_187:; cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "_controlfp_s") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_188, __ATOMIC_RELAXED); L_sc2_188:;
            uint32_t pcur = arg32(cpu, 0);
            if (pcur && pcur + 4u <= cpu->mem_size) mem_w32(cpu, pcur, 0x0009001Fu);
            cdecl_ret(cpu, 0);
            return 1;
        }
        if (strcmp(name, "_configthreadlocale") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_189, __ATOMIC_RELAXED); L_sc2_189:; cdecl_ret(cpu, 2u); return 1; }
        if (strcmp(name, "__p__fmode") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_190, __ATOMIC_RELAXED); L_sc2_190:; cdecl_ret(cpu, g_crt_fmode_va); return 1; }
        if (strcmp(name, "__p__commode") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_191, __ATOMIC_RELAXED); L_sc2_191:; cdecl_ret(cpu, g_crt_commode_va); return 1; }
        if (strcmp(name, "_errno") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_192, __ATOMIC_RELAXED); L_sc2_192:; cdecl_ret(cpu, g_crt_errno_va); return 1; }
        if (strcmp(name, "localeconv") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_193, __ATOMIC_RELAXED); L_sc2_193:; cdecl_ret(cpu, g_crt_locale_va); return 1; }
        if (strcmp(name, "_encode_pointer") == 0 || strcmp(name, "_decode_pointer") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_194, __ATOMIC_RELAXED); L_sc2_194:;
            cdecl_ret(cpu, arg32(cpu, 0));
            return 1;
        }
        if (strcmp(name, "_lock") == 0 || strcmp(name, "_unlock") == 0 ||
            strcmp(name, "_crt_debugger_hook") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_195, __ATOMIC_RELAXED); L_sc2_195:;
            cdecl_ret(cpu, 0);
            return 1;
        }
        if (strcmp(name, "_onexit") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_196, __ATOMIC_RELAXED); L_sc2_196:; cdecl_ret(cpu, arg32(cpu, 0)); return 1; }
        if (strcmp(name, "__dllonexit") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_197, __ATOMIC_RELAXED); L_sc2_197:; cdecl_ret(cpu, arg32(cpu, 0)); return 1; }
        if (strcmp(name, "_amsg_exit") == 0 || strcmp(name, "_invoke_watson") == 0 ||
            strcmp(name, "_invalid_parameter_noinfo") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_198, __ATOMIC_RELAXED); L_sc2_198:;
            fprintf(stderr, "[msvcr80] %s(0x%08x)\n", name, arg32(cpu, 0));
            cdecl_ret(cpu, 0);
            return 1;
        }
        if (strcmp(name, "_initterm") == 0 || strcmp(name, "_initterm_e") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_199, __ATOMIC_RELAXED); L_sc2_199:;
            uint32_t start = arg32(cpu, 0);
            uint32_t end   = arg32(cpu, 1);
            int is_e = (strcmp(name, "_initterm_e") == 0);
            fprintf(stderr, "[msvcr80] %s(0x%08x .. 0x%08x)\n", name, start, end);
            uint32_t rc = 0;
            for (uint32_t p = start; p < end && p + 4u <= cpu->mem_size; p += 4u) {
                uint32_t fn = mem_r32(cpu, p);
                if (fn) {
                    uint32_t esp_before = cpu->esp;
                    push32(cpu, RECOMP_RETURN_SENTINEL);
                    recomp_call(cpu, fn);
                    if (cpu->halted) return 1;
                    if (cpu->esp != esp_before) {
                        fprintf(stderr, "[msvcr80] _initterm fn=0x%08x DRIFTED esp: 0x%08x -> 0x%08x (delta=%d)\n",
                                fn, esp_before, cpu->esp, (int32_t)(cpu->esp - esp_before));
                        cpu->halted = 1;
                        return 1;
                    }
                    if (is_e && cpu->eax != 0u) { rc = cpu->eax; break; }
                }
            }
            cdecl_ret(cpu, rc);
            return 1;
        }
        if (strcmp(name, "__wgetmainargs") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_200, __ATOMIC_RELAXED); L_sc2_200:;
            uint32_t pargc = arg32(cpu, 0);
            uint32_t pargv = arg32(cpu, 1);
            uint32_t penv  = arg32(cpu, 2);
            const char *extra = getenv("SC2_ARGS");
            char args_buf[1024];
            uint32_t argv_ptrs[32];
            uint32_t argc = 0;
            uint32_t s0 = recomp_heap_alloc(cpu, 64u, 1);
            write_wstr(cpu, s0, 32u, "SC2.exe");
            argv_ptrs[argc++] = s0;
            if (extra && *extra) {
                snprintf(args_buf, sizeof(args_buf), "%s", extra);
                char *p = args_buf;
                while (*p && argc < 31u) {
                    while (*p == ' ' || *p == '\t') p++;
                    if (!*p) break;
                    char *start = p;
                    while (*p && *p != ' ' && *p != '\t') p++;
                    if (*p) *p++ = '\0';
                    size_t len = strlen(start);
                    uint32_t sa = recomp_heap_alloc(cpu, (uint32_t)(len * 2u + 8u), 1);
                    write_wstr(cpu, sa, (uint32_t)(len + 2u), start);
                    argv_ptrs[argc++] = sa;
                }
            }
            uint32_t argv_va = recomp_heap_alloc(cpu, (argc + 2u) * 4u, 1);
            for (uint32_t k = 0; k < argc; k++) mem_w32(cpu, argv_va + k * 4u, argv_ptrs[k]);
            uint32_t env_va = recomp_heap_alloc(cpu, 16u, 1);
            if (pargc) mem_w32(cpu, pargc, argc);
            if (pargv) mem_w32(cpu, pargv, argv_va);
            if (penv)  mem_w32(cpu, penv, env_va);
            cdecl_ret(cpu, 0);
            return 1;
        }
        if (strcmp(name, "__getmainargs") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_201, __ATOMIC_RELAXED); L_sc2_201:;
            uint32_t pargc = arg32(cpu, 0);
            uint32_t pargv = arg32(cpu, 1);
            uint32_t penv  = arg32(cpu, 2);
            uint32_t s0 = recomp_heap_alloc(cpu, 16u, 1);
            strcpy((char *)(cpu->mem + s0), "SC2.exe");
            uint32_t argv_va = recomp_heap_alloc(cpu, 16u, 1);
            mem_w32(cpu, argv_va, s0);
            uint32_t env_va = recomp_heap_alloc(cpu, 16u, 1);
            if (pargc) mem_w32(cpu, pargc, 1u);
            if (pargv) mem_w32(cpu, pargv, argv_va);
            if (penv)  mem_w32(cpu, penv, env_va);
            cdecl_ret(cpu, 0);
            return 1;
        }
        if (strcmp(name, "malloc") == 0 || strcmp(name, "??2@YAPAXI@Z") == 0 || strcmp(name, "??_U@YAPAXI@Z") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_202, __ATOMIC_RELAXED); L_sc2_202:;
            uint32_t sz = arg32(cpu, 0);
            cdecl_ret(cpu, recomp_heap_alloc(cpu, sz ? sz : 1u, 0));
            return 1;
        }
        if (strcmp(name, "calloc") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_203, __ATOMIC_RELAXED); L_sc2_203:;
            uint32_t n = arg32(cpu, 0), sz = arg32(cpu, 1);
            cdecl_ret(cpu, recomp_heap_alloc(cpu, (n * sz) ? (n * sz) : 1u, 1));
            return 1;
        }
        if (strcmp(name, "realloc") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_204, __ATOMIC_RELAXED); L_sc2_204:;
            uint32_t old = arg32(cpu, 0), sz = arg32(cpu, 1);
            if (!old) { cdecl_ret(cpu, recomp_heap_alloc(cpu, sz ? sz : 1u, 0)); return 1; }
            if (!sz) { recomp_heap_free(cpu, old); cdecl_ret(cpu, 0); return 1; }
            uint32_t n = recomp_heap_alloc(cpu, sz, 0);
            uint32_t old_sz = recomp_heap_size(cpu, old);
            uint32_t cp = old_sz < sz ? old_sz : sz;
            if (cp && old + cp <= cpu->mem_size && n + cp <= cpu->mem_size)
                memcpy(cpu->mem + n, cpu->mem + old, cp);
            recomp_heap_free(cpu, old);
            cdecl_ret(cpu, n);
            return 1;
        }
        if (strcmp(name, "free") == 0 || strcmp(name, "??3@YAXPAX@Z") == 0 || strcmp(name, "??_V@YAXPAX@Z") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_205, __ATOMIC_RELAXED); L_sc2_205:;
            uint32_t p = arg32(cpu, 0);
            if (p) recomp_heap_free(cpu, p);
            cdecl_ret(cpu, 0);
            return 1;
        }
        if (strcmp(name, "_msize") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_206, __ATOMIC_RELAXED); L_sc2_206:;
            cdecl_ret(cpu, recomp_heap_size(cpu, arg32(cpu, 0)));
            return 1;
        }
        if (strcmp(name, "memcmp") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_207, __ATOMIC_RELAXED); L_sc2_207:;
            uint32_t a = arg32(cpu, 0), b = arg32(cpu, 1), n = arg32(cpu, 2);
            int r = (n && a + n <= cpu->mem_size && b + n <= cpu->mem_size) ? memcmp(cpu->mem + a, cpu->mem + b, n) : 0;
            cdecl_ret(cpu, (uint32_t)r);
            return 1;
        }
        if (strcmp(name, "memchr") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_208, __ATOMIC_RELAXED); L_sc2_208:;
            uint32_t a = arg32(cpu, 0), c = arg32(cpu, 1), n = arg32(cpu, 2);
            void *p = (n && a + n <= cpu->mem_size) ? memchr(cpu->mem + a, (int)(c & 0xFFu), n) : NULL;
            cdecl_ret(cpu, p ? (uint32_t)((uint8_t *)p - cpu->mem) : 0u);
            return 1;
        }
        if (strcmp(name, "strlen") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_209, __ATOMIC_RELAXED); L_sc2_209:; cdecl_ret(cpu, (uint32_t)strlen(guest_cstr(cpu, arg32(cpu, 0)))); return 1; }
        if (strcmp(name, "strcmp") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_210, __ATOMIC_RELAXED); L_sc2_210:; cdecl_ret(cpu, (uint32_t)strcmp(guest_cstr(cpu, arg32(cpu, 0)), guest_cstr(cpu, arg32(cpu, 1)))); return 1; }
        if (strcmp(name, "strncmp") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_211, __ATOMIC_RELAXED); L_sc2_211:; cdecl_ret(cpu, (uint32_t)strncmp(guest_cstr(cpu, arg32(cpu, 0)), guest_cstr(cpu, arg32(cpu, 1)), arg32(cpu, 2))); return 1; }
        if (strcmp(name, "_stricmp") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_212, __ATOMIC_RELAXED); L_sc2_212:; cdecl_ret(cpu, (uint32_t)strcasecmp(guest_cstr(cpu, arg32(cpu, 0)), guest_cstr(cpu, arg32(cpu, 1)))); return 1; }
        if (strcmp(name, "_strnicmp") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_213, __ATOMIC_RELAXED); L_sc2_213:; cdecl_ret(cpu, (uint32_t)strncasecmp(guest_cstr(cpu, arg32(cpu, 0)), guest_cstr(cpu, arg32(cpu, 1)), arg32(cpu, 2))); return 1; }
        if (strcmp(name, "strcpy") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_214, __ATOMIC_RELAXED); L_sc2_214:;
            uint32_t d = arg32(cpu, 0);
            strcpy((char *)(cpu->mem + d), guest_cstr(cpu, arg32(cpu, 1)));
            cdecl_ret(cpu, d);
            return 1;
        }
        if (strcmp(name, "strncpy_s") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_215, __ATOMIC_RELAXED); L_sc2_215:;
            uint32_t d = arg32(cpu, 0), dsz = arg32(cpu, 1), s = arg32(cpu, 2), cnt = arg32(cpu, 3);
            if (d && dsz && d + dsz <= cpu->mem_size) {
                const char *src = guest_cstr(cpu, s);
                size_t slen = strlen(src);
                size_t n = (cnt == 0xFFFFFFFFu) ? slen : (cnt < slen ? cnt : slen);
                if (n >= dsz) n = dsz - 1u;
                if (n) memcpy(cpu->mem + d, src, n);
                cpu->mem[d + n] = '\0';
            }
            cdecl_ret(cpu, 0);
            return 1;
        }
        if (strcmp(name, "strcpy_s") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_216, __ATOMIC_RELAXED); L_sc2_216:;
            uint32_t d = arg32(cpu, 0), dsz = arg32(cpu, 1), s = arg32(cpu, 2);
            if (d && dsz && d + dsz <= cpu->mem_size) {
                const char *src = guest_cstr(cpu, s);
                size_t n = strlen(src);
                if (n >= dsz) n = dsz - 1u;
                if (n) memcpy(cpu->mem + d, src, n);
                cpu->mem[d + n] = '\0';
            }
            cdecl_ret(cpu, 0);
            return 1;
        }
        if (strcmp(name, "strcat_s") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_217, __ATOMIC_RELAXED); L_sc2_217:;
            uint32_t d = arg32(cpu, 0), dsz = arg32(cpu, 1), s = arg32(cpu, 2);
            if (d && dsz && d + dsz <= cpu->mem_size) {
                char *dst = (char *)(cpu->mem + d);
                size_t cur = strnlen(dst, dsz);
                const char *src = guest_cstr(cpu, s);
                size_t n = strlen(src);
                if (cur + n >= dsz) n = (dsz > cur + 1u) ? (dsz - cur - 1u) : 0u;
                if (n) memcpy(dst + cur, src, n);
                if (cur + n < dsz) dst[cur + n] = '\0';
            }
            cdecl_ret(cpu, 0);
            return 1;
        }
        if (strcmp(name, "memcpy_s") == 0 || strcmp(name, "memmove_s") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_218, __ATOMIC_RELAXED); L_sc2_218:;
            uint32_t d = arg32(cpu, 0), dsz = arg32(cpu, 1), s = arg32(cpu, 2), n = arg32(cpu, 3);
            if (n && n <= dsz && d + n <= cpu->mem_size && s + n <= cpu->mem_size)
                memmove(cpu->mem + d, cpu->mem + s, n);
            cdecl_ret(cpu, 0);
            return 1;
        }
        if (strcmp(name, "strncpy") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_219, __ATOMIC_RELAXED); L_sc2_219:;
            uint32_t d = arg32(cpu, 0), n = arg32(cpu, 2);
            strncpy((char *)(cpu->mem + d), guest_cstr(cpu, arg32(cpu, 1)), n);
            cdecl_ret(cpu, d);
            return 1;
        }
        if (strcmp(name, "strchr") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_220, __ATOMIC_RELAXED); L_sc2_220:;
            uint32_t s = arg32(cpu, 0);
            const char *p = strchr(guest_cstr(cpu, s), (int)(arg32(cpu, 1) & 0xFFu));
            cdecl_ret(cpu, p ? (uint32_t)((const uint8_t *)p - cpu->mem) : 0u);
            return 1;
        }
        if (strcmp(name, "strrchr") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_221, __ATOMIC_RELAXED); L_sc2_221:;
            uint32_t s = arg32(cpu, 0);
            const char *p = strrchr(guest_cstr(cpu, s), (int)(arg32(cpu, 1) & 0xFFu));
            cdecl_ret(cpu, p ? (uint32_t)((const uint8_t *)p - cpu->mem) : 0u);
            return 1;
        }
        if (strcmp(name, "strstr") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_222, __ATOMIC_RELAXED); L_sc2_222:;
            uint32_t s = arg32(cpu, 0);
            const char *p = strstr(guest_cstr(cpu, s), guest_cstr(cpu, arg32(cpu, 1)));
            cdecl_ret(cpu, p ? (uint32_t)((const uint8_t *)p - cpu->mem) : 0u);
            return 1;
        }
        if (strcmp(name, "isspace") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_223, __ATOMIC_RELAXED); L_sc2_223:; cdecl_ret(cpu, (uint32_t)isspace((int)arg32(cpu, 0) & 0xFF)); return 1; }
        if (strcmp(name, "isdigit") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_224, __ATOMIC_RELAXED); L_sc2_224:; cdecl_ret(cpu, (uint32_t)isdigit((int)arg32(cpu, 0) & 0xFF)); return 1; }
        if (strcmp(name, "isxdigit") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_225, __ATOMIC_RELAXED); L_sc2_225:; cdecl_ret(cpu, (uint32_t)isxdigit((int)arg32(cpu, 0) & 0xFF)); return 1; }
        if (strcmp(name, "isalpha") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_226, __ATOMIC_RELAXED); L_sc2_226:; cdecl_ret(cpu, (uint32_t)isalpha((int)arg32(cpu, 0) & 0xFF)); return 1; }
        if (strcmp(name, "isalnum") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_227, __ATOMIC_RELAXED); L_sc2_227:; cdecl_ret(cpu, (uint32_t)isalnum((int)arg32(cpu, 0) & 0xFF)); return 1; }
        if (strcmp(name, "isprint") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_228, __ATOMIC_RELAXED); L_sc2_228:; cdecl_ret(cpu, (uint32_t)isprint((int)arg32(cpu, 0) & 0xFF)); return 1; }
        if (strcmp(name, "ispunct") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_229, __ATOMIC_RELAXED); L_sc2_229:; cdecl_ret(cpu, (uint32_t)ispunct((int)arg32(cpu, 0) & 0xFF)); return 1; }
        if (strcmp(name, "iscntrl") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_230, __ATOMIC_RELAXED); L_sc2_230:; cdecl_ret(cpu, (uint32_t)iscntrl((int)arg32(cpu, 0) & 0xFF)); return 1; }
        if (strcmp(name, "isgraph") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_231, __ATOMIC_RELAXED); L_sc2_231:; cdecl_ret(cpu, (uint32_t)isgraph((int)arg32(cpu, 0) & 0xFF)); return 1; }
        if (strcmp(name, "islower") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_232, __ATOMIC_RELAXED); L_sc2_232:; cdecl_ret(cpu, (uint32_t)islower((int)arg32(cpu, 0) & 0xFF)); return 1; }
        if (strcmp(name, "isupper") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_233, __ATOMIC_RELAXED); L_sc2_233:; cdecl_ret(cpu, (uint32_t)isupper((int)arg32(cpu, 0) & 0xFF)); return 1; }
        if (strcmp(name, "tolower") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_234, __ATOMIC_RELAXED); L_sc2_234:; cdecl_ret(cpu, (uint32_t)tolower((int)arg32(cpu, 0) & 0xFF)); return 1; }
        if (strcmp(name, "toupper") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_235, __ATOMIC_RELAXED); L_sc2_235:; cdecl_ret(cpu, (uint32_t)toupper((int)arg32(cpu, 0) & 0xFF)); return 1; }
        if (strcmp(name, "atoi") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_236, __ATOMIC_RELAXED); L_sc2_236:; cdecl_ret(cpu, (uint32_t)atoi(guest_cstr(cpu, arg32(cpu, 0)))); return 1; }
        if (strcmp(name, "atof") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_237, __ATOMIC_RELAXED); L_sc2_237:; fpu_push(cpu, atof(guest_cstr(cpu, arg32(cpu, 0)))); cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "strtol") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_238, __ATOMIC_RELAXED); L_sc2_238:;
            uint32_t s = arg32(cpu, 0), ep = arg32(cpu, 1);
            char *endp = NULL;
            long v = strtol(guest_cstr(cpu, s), &endp, (int)arg32(cpu, 2));
            if (ep && endp) mem_w32(cpu, ep, (uint32_t)((const uint8_t *)endp - cpu->mem));
            cdecl_ret(cpu, (uint32_t)v);
            return 1;
        }
        if (strcmp(name, "strtoul") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_239, __ATOMIC_RELAXED); L_sc2_239:;
            uint32_t s = arg32(cpu, 0), ep = arg32(cpu, 1);
            char *endp = NULL;
            unsigned long v = strtoul(guest_cstr(cpu, s), &endp, (int)arg32(cpu, 2));
            if (ep && endp) mem_w32(cpu, ep, (uint32_t)((const uint8_t *)endp - cpu->mem));
            cdecl_ret(cpu, (uint32_t)v);
            return 1;
        }
        if (strcmp(name, "qsort") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_240, __ATOMIC_RELAXED); L_sc2_240:;
            uint32_t base = arg32(cpu, 0), num = arg32(cpu, 1), sz = arg32(cpu, 2), cmp = arg32(cpu, 3);
            if (num > 1u && sz && base + num * sz <= cpu->mem_size) {
                RecompCpu *prev_cpu = g_qsort_cpu;
                uint32_t prev_cmp = g_qsort_cmp_va;
                g_qsort_cpu = cpu;
                g_qsort_cmp_va = cmp;
                qsort(cpu->mem + base, num, sz, msvc_qsort_tramp);
                g_qsort_cpu = prev_cpu;
                g_qsort_cmp_va = prev_cmp;
            }
            cdecl_ret(cpu, 0);
            return 1;
        }
        if (strcmp(name, "_time64") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_241, __ATOMIC_RELAXED); L_sc2_241:;
            time_t t = time(NULL);
            uint32_t pt = arg32(cpu, 0);
            if (pt && pt + 8u <= cpu->mem_size) mem_w64(cpu, pt, (uint64_t)t);
            cpu->edx = (uint32_t)((uint64_t)t >> 32);
            cdecl_ret(cpu, (uint32_t)t);
            return 1;
        }
        if (strcmp(name, "_CIpow") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_242, __ATOMIC_RELAXED); L_sc2_242:;
            double y = fpu_pop(cpu);
            *fpu_slot(cpu, 0) = pow(*fpu_slot(cpu, 0), y);
            cdecl_ret(cpu, cpu->eax);
            return 1;
        }
        if (strcmp(name, "_CIatan2") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_243, __ATOMIC_RELAXED); L_sc2_243:;
            double x = fpu_pop(cpu);
            *fpu_slot(cpu, 0) = atan2(*fpu_slot(cpu, 0), x);
            cdecl_ret(cpu, cpu->eax);
            return 1;
        }
        if (strcmp(name, "_CIfmod") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_244, __ATOMIC_RELAXED); L_sc2_244:;
            double y = fpu_pop(cpu);
            *fpu_slot(cpu, 0) = fmod(*fpu_slot(cpu, 0), y);
            cdecl_ret(cpu, cpu->eax);
            return 1;
        }
        if (strcmp(name, "_CIsin") == 0)   { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_245, __ATOMIC_RELAXED); L_sc2_245:; *fpu_slot(cpu, 0) = sin(*fpu_slot(cpu, 0));   cdecl_ret(cpu, cpu->eax); return 1; }
        if (strcmp(name, "_CIcos") == 0)   { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_246, __ATOMIC_RELAXED); L_sc2_246:; *fpu_slot(cpu, 0) = cos(*fpu_slot(cpu, 0));   cdecl_ret(cpu, cpu->eax); return 1; }
        if (strcmp(name, "_CItan") == 0)   { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_247, __ATOMIC_RELAXED); L_sc2_247:; *fpu_slot(cpu, 0) = tan(*fpu_slot(cpu, 0));   cdecl_ret(cpu, cpu->eax); return 1; }
        if (strcmp(name, "_CIsqrt") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_248, __ATOMIC_RELAXED); L_sc2_248:; crt_ci_sqrt(cpu); return 1; }
        if (strcmp(name, "_CIexp") == 0)   { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_249, __ATOMIC_RELAXED); L_sc2_249:; *fpu_slot(cpu, 0) = exp(*fpu_slot(cpu, 0));   cdecl_ret(cpu, cpu->eax); return 1; }
        if (strcmp(name, "_CIlog") == 0)   { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_250, __ATOMIC_RELAXED); L_sc2_250:; *fpu_slot(cpu, 0) = log(*fpu_slot(cpu, 0));   cdecl_ret(cpu, cpu->eax); return 1; }
        if (strcmp(name, "_CIlog10") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_251, __ATOMIC_RELAXED); L_sc2_251:; *fpu_slot(cpu, 0) = log10(*fpu_slot(cpu, 0)); cdecl_ret(cpu, cpu->eax); return 1; }
        if (strcmp(name, "_CIasin") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_252, __ATOMIC_RELAXED); L_sc2_252:; *fpu_slot(cpu, 0) = asin(*fpu_slot(cpu, 0));  cdecl_ret(cpu, cpu->eax); return 1; }
        if (strcmp(name, "_CIacos") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_253, __ATOMIC_RELAXED); L_sc2_253:; *fpu_slot(cpu, 0) = acos(*fpu_slot(cpu, 0));  cdecl_ret(cpu, cpu->eax); return 1; }
        if (strcmp(name, "_CIatan") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_254, __ATOMIC_RELAXED); L_sc2_254:; *fpu_slot(cpu, 0) = atan(*fpu_slot(cpu, 0));  cdecl_ret(cpu, cpu->eax); return 1; }
        if (strcmp(name, "_ftol2") == 0 || strcmp(name, "_ftol2_sse") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_255, __ATOMIC_RELAXED); L_sc2_255:;
            int64_t v = (int64_t)fpu_pop(cpu);
            cpu->edx = (uint32_t)((uint64_t)v >> 32);
            cdecl_ret(cpu, (uint32_t)v);
            return 1;
        }
        if (strcmp(name, "floor") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_256, __ATOMIC_RELAXED); L_sc2_256:; double x = mem_rf64(cpu, cpu->esp + 4u); fpu_push(cpu, floor(x)); cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "ceil") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_257, __ATOMIC_RELAXED); L_sc2_257:; double x = mem_rf64(cpu, cpu->esp + 4u); fpu_push(cpu, ceil(x));  cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "sqrt") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_258, __ATOMIC_RELAXED); L_sc2_258:; double x = mem_rf64(cpu, cpu->esp + 4u); fpu_push(cpu, sqrt(x));  cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "sin") == 0)   { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_259, __ATOMIC_RELAXED); L_sc2_259:; double x = mem_rf64(cpu, cpu->esp + 4u); fpu_push(cpu, sin(x));   cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "cos") == 0)   { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_260, __ATOMIC_RELAXED); L_sc2_260:; double x = mem_rf64(cpu, cpu->esp + 4u); fpu_push(cpu, cos(x));   cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "tan") == 0)   { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_261, __ATOMIC_RELAXED); L_sc2_261:; double x = mem_rf64(cpu, cpu->esp + 4u); fpu_push(cpu, tan(x));   cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "asin") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_262, __ATOMIC_RELAXED); L_sc2_262:; double x = mem_rf64(cpu, cpu->esp + 4u); fpu_push(cpu, asin(x));  cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "acos") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_263, __ATOMIC_RELAXED); L_sc2_263:; double x = mem_rf64(cpu, cpu->esp + 4u); fpu_push(cpu, acos(x));  cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "atan") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_264, __ATOMIC_RELAXED); L_sc2_264:; double x = mem_rf64(cpu, cpu->esp + 4u); fpu_push(cpu, atan(x));  cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "exp") == 0)   { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_265, __ATOMIC_RELAXED); L_sc2_265:; double x = mem_rf64(cpu, cpu->esp + 4u); fpu_push(cpu, exp(x));   cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "log") == 0)   { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_266, __ATOMIC_RELAXED); L_sc2_266:; double x = mem_rf64(cpu, cpu->esp + 4u); fpu_push(cpu, log(x));   cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "log10") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_267, __ATOMIC_RELAXED); L_sc2_267:; double x = mem_rf64(cpu, cpu->esp + 4u); fpu_push(cpu, log10(x)); cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "pow") == 0)   { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_268, __ATOMIC_RELAXED); L_sc2_268:; double x = mem_rf64(cpu, cpu->esp + 4u), y = mem_rf64(cpu, cpu->esp + 12u); fpu_push(cpu, pow(x, y)); cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "fmod") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_269, __ATOMIC_RELAXED); L_sc2_269:; double x = mem_rf64(cpu, cpu->esp + 4u), y = mem_rf64(cpu, cpu->esp + 12u); fpu_push(cpu, fmod(x, y)); cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "_finite") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_270, __ATOMIC_RELAXED); L_sc2_270:; double x = mem_rf64(cpu, cpu->esp + 4u); cdecl_ret(cpu, isfinite(x) ? 1u : 0u); return 1; }
        if (strcmp(name, "_isnan") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_271, __ATOMIC_RELAXED); L_sc2_271:; double x = mem_rf64(cpu, cpu->esp + 4u); cdecl_ret(cpu, isnan(x) ? 1u : 0u); return 1; }
        if (strcmp(name, "_copysign") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_272, __ATOMIC_RELAXED); L_sc2_272:; double x = mem_rf64(cpu, cpu->esp + 4u), y = mem_rf64(cpu, cpu->esp + 12u); fpu_push(cpu, copysign(x, y)); cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "_chgsign") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_273, __ATOMIC_RELAXED); L_sc2_273:; double x = mem_rf64(cpu, cpu->esp + 4u); fpu_push(cpu, -x); cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "_hypot") == 0 || strcmp(name, "hypot") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_274, __ATOMIC_RELAXED); L_sc2_274:; double x = mem_rf64(cpu, cpu->esp + 4u), y = mem_rf64(cpu, cpu->esp + 12u); fpu_push(cpu, hypot(x, y)); cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "modf") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_275, __ATOMIC_RELAXED); L_sc2_275:;
            double x = mem_rf64(cpu, cpu->esp + 4u);
            uint32_t piptr = mem_r32(cpu, cpu->esp + 12u);
            double ip = 0.0;
            double frac = modf(x, &ip);
            if (piptr && piptr + 8u <= cpu->mem_size) mem_wf64(cpu, piptr, ip);
            fpu_push(cpu, frac);
            cdecl_ret(cpu, 0);
            return 1;
        }
        if (strcmp(name, "ldexp") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_276, __ATOMIC_RELAXED); L_sc2_276:; double x = mem_rf64(cpu, cpu->esp + 4u); int e = (int)mem_r32(cpu, cpu->esp + 12u); fpu_push(cpu, ldexp(x, e)); cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "frexp") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_277, __ATOMIC_RELAXED); L_sc2_277:;
            double x = mem_rf64(cpu, cpu->esp + 4u);
            uint32_t pexp = mem_r32(cpu, cpu->esp + 12u);
            int e = 0;
            double m = frexp(x, &e);
            if (pexp && pexp + 4u <= cpu->mem_size) mem_w32(cpu, pexp, (uint32_t)e);
            fpu_push(cpu, m);
            cdecl_ret(cpu, 0);
            return 1;
        }
        if (strcmp(name, "sinh") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_278, __ATOMIC_RELAXED); L_sc2_278:; fpu_push(cpu, sinh(mem_rf64(cpu, cpu->esp + 4u))); cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "cosh") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_279, __ATOMIC_RELAXED); L_sc2_279:; fpu_push(cpu, cosh(mem_rf64(cpu, cpu->esp + 4u))); cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "tanh") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_280, __ATOMIC_RELAXED); L_sc2_280:; fpu_push(cpu, tanh(mem_rf64(cpu, cpu->esp + 4u))); cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "atan2") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_281, __ATOMIC_RELAXED); L_sc2_281:; double y = mem_rf64(cpu, cpu->esp + 4u), x = mem_rf64(cpu, cpu->esp + 12u); fpu_push(cpu, atan2(y, x)); cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "ldexp") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_282, __ATOMIC_RELAXED); L_sc2_282:; double x = mem_rf64(cpu, cpu->esp + 4u); int e = (int)mem_r32(cpu, cpu->esp + 12u); fpu_push(cpu, ldexp(x, e)); cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "sprintf") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_283, __ATOMIC_RELAXED); L_sc2_283:;
            uint32_t dst = arg32(cpu, 0);
            int n = guest_vsnprintf(cpu, (char *)(cpu->mem + dst), 4096u, guest_cstr(cpu, arg32(cpu, 1)), cpu->esp + 12u);
            cdecl_ret(cpu, (uint32_t)n);
            return 1;
        }
        if (strcmp(name, "sprintf_s") == 0 || strcmp(name, "_snprintf") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_284, __ATOMIC_RELAXED); L_sc2_284:;
            uint32_t dst = arg32(cpu, 0), sz = arg32(cpu, 1);
            int n = guest_vsnprintf(cpu, (char *)(cpu->mem + dst), sz, guest_cstr(cpu, arg32(cpu, 2)), cpu->esp + 16u);
            cdecl_ret(cpu, (uint32_t)n);
            return 1;
        }
        if (strcmp(name, "swprintf_s") == 0 || strcmp(name, "_snwprintf") == 0 ||
            strcmp(name, "vswprintf_s") == 0 || strcmp(name, "_vsnwprintf") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_285, __ATOMIC_RELAXED); L_sc2_285:;
            uint32_t dst = arg32(cpu, 0), sz = arg32(cpu, 1), fmt_va = arg32(cpu, 2);
            char fmt_a[512], tmp[2048];
            read_wstr_ascii(cpu, fmt_va, fmt_a, sizeof(fmt_a));
            uint32_t va = (name[0] == 'v' || (name[0] == '_' && name[1] == 'v')) ? arg32(cpu, 3) : (cpu->esp + 16u);
            int n = guest_vsnprintf(cpu, tmp, sizeof(tmp), fmt_a, va);
            if (dst && sz) write_wstr(cpu, dst, sz, tmp);
            cdecl_ret(cpu, (uint32_t)n);
            return 1;
        }
        if (strcmp(name, "_snprintf_s") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_286, __ATOMIC_RELAXED); L_sc2_286:;
            uint32_t dst = arg32(cpu, 0), sz = arg32(cpu, 1);
            int n = guest_vsnprintf(cpu, (char *)(cpu->mem + dst), sz, guest_cstr(cpu, arg32(cpu, 3)), cpu->esp + 20u);
            cdecl_ret(cpu, (uint32_t)n);
            return 1;
        }
        if (strcmp(name, "vsprintf") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_287, __ATOMIC_RELAXED); L_sc2_287:;
            uint32_t dst = arg32(cpu, 0);
            int n = guest_vsnprintf(cpu, (char *)(cpu->mem + dst), 4096u, guest_cstr(cpu, arg32(cpu, 1)), arg32(cpu, 2));
            cdecl_ret(cpu, (uint32_t)n);
            return 1;
        }
        if (strcmp(name, "vsprintf_s") == 0 || strcmp(name, "_vsnprintf") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_288, __ATOMIC_RELAXED); L_sc2_288:;
            uint32_t dst = arg32(cpu, 0), sz = arg32(cpu, 1);
            int n = guest_vsnprintf(cpu, (char *)(cpu->mem + dst), sz, guest_cstr(cpu, arg32(cpu, 2)), arg32(cpu, 3));
            cdecl_ret(cpu, (uint32_t)n);
            return 1;
        }
        if (strcmp(name, "_vsnprintf_s") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_289, __ATOMIC_RELAXED); L_sc2_289:;
            uint32_t dst = arg32(cpu, 0), sz = arg32(cpu, 1);
            int n = guest_vsnprintf(cpu, (char *)(cpu->mem + dst), sz, guest_cstr(cpu, arg32(cpu, 3)), arg32(cpu, 4));
            cdecl_ret(cpu, (uint32_t)n);
            return 1;
        }
        if (strcmp(name, "sscanf") == 0 || strcmp(name, "sscanf_s") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_290, __ATOMIC_RELAXED); L_sc2_290:;
            const char *src = guest_cstr(cpu, arg32(cpu, 0));
            const char *fmt = guest_cstr(cpu, arg32(cpu, 1));
            int is_s = (strcmp(name, "sscanf_s") == 0);
            uint32_t ap = cpu->esp + 12u;
            int matched = 0;
            while (*fmt && *src) {
                if (isspace((unsigned char)*fmt)) {
                    while (isspace((unsigned char)*fmt)) fmt++;
                    while (isspace((unsigned char)*src)) src++;
                    continue;
                }
                if (*fmt != '%') {
                    if (*src != *fmt) break;
                    src++; fmt++;
                    continue;
                }
                fmt++;
                if (*fmt == '%') { if (*src != '%') break; src++; fmt++; continue; }
                int suppress = 0;
                if (*fmt == '*') { suppress = 1; fmt++; }
                int width = 0;
                while (*fmt >= '0' && *fmt <= '9') { width = width * 10 + (*fmt - '0'); fmt++; }
                int is_long = 0;
                if (*fmt == 'l') { is_long = 1; fmt++; if (*fmt == 'l') { is_long = 2; fmt++; } }
                else if (*fmt == 'h') { fmt++; }
                char conv = *fmt ? *fmt++ : '\0';
                if (conv == 'd' || conv == 'i' || conv == 'u' || conv == 'x' || conv == 'X') {
                    while (isspace((unsigned char)*src)) src++;
                    char *ep = NULL;
                    int base = (conv == 'x' || conv == 'X') ? 16 : (conv == 'i' ? 0 : 10);
                    unsigned long long v = (conv == 'd' || conv == 'i') ? (unsigned long long)strtoll(src, &ep, base) : strtoull(src, &ep, base);
                    if (ep == src) break;
                    src = ep;
                    if (!suppress) {
                        uint32_t dst = mem_r32(cpu, ap); ap += 4u;
                        if (dst && dst + (is_long == 2 ? 8u : 4u) <= cpu->mem_size) {
                            if (is_long == 2) mem_w64(cpu, dst, (uint64_t)v);
                            else mem_w32(cpu, dst, (uint32_t)v);
                        }
                        matched++;
                    }
                } else if (conv == 'f' || conv == 'g' || conv == 'e') {
                    while (isspace((unsigned char)*src)) src++;
                    char *ep = NULL;
                    double v = strtod(src, &ep);
                    if (ep == src) break;
                    src = ep;
                    if (!suppress) {
                        uint32_t dst = mem_r32(cpu, ap); ap += 4u;
                        if (dst && dst + (is_long ? 8u : 4u) <= cpu->mem_size) {
                            if (is_long) mem_wf64(cpu, dst, v);
                            else mem_wf32(cpu, dst, (float)v);
                        }
                        matched++;
                    }
                } else if (conv == 's') {
                    while (isspace((unsigned char)*src)) src++;
                    if (!*src) break;
                    uint32_t dst = 0, dsz = 4096u;
                    if (!suppress) {
                        dst = mem_r32(cpu, ap); ap += 4u;
                        if (is_s) { dsz = mem_r32(cpu, ap); ap += 4u; }
                    }
                    size_t n = 0;
                    while (*src && !isspace((unsigned char)*src) && (!width || (int)n < width)) {
                        if (!suppress && dst && n + 1u < dsz && dst + n + 1u < cpu->mem_size)
                            cpu->mem[dst + n] = (uint8_t)*src;
                        src++; n++;
                    }
                    if (!suppress && dst && dst + n < cpu->mem_size) cpu->mem[dst + n] = '\0';
                    if (!suppress) matched++;
                } else if (conv == '[') {
                    int neg = 0;
                    if (*fmt == '^') { neg = 1; fmt++; }
                    uint8_t set[256];
                    memset(set, 0, sizeof(set));
                    if (*fmt == ']') { set[(uint8_t)']'] = 1; fmt++; }
                    while (*fmt && *fmt != ']') {
                        if (fmt[1] == '-' && fmt[2] && fmt[2] != ']') {
                            for (int ch = (uint8_t)fmt[0]; ch <= (uint8_t)fmt[2]; ++ch) set[ch] = 1;
                            fmt += 3;
                        } else {
                            set[(uint8_t)*fmt++] = 1;
                        }
                    }
                    if (*fmt == ']') fmt++;
                    uint32_t dst = 0, dsz = 4096u;
                    if (!suppress) {
                        dst = mem_r32(cpu, ap); ap += 4u;
                        if (is_s) { dsz = mem_r32(cpu, ap); ap += 4u; }
                    }
                    size_t n = 0;
                    while (*src && (set[(uint8_t)*src] ^ neg) && (!width || (int)n < width)) {
                        if (!suppress && dst && n + 1u < dsz && dst + n + 1u < cpu->mem_size)
                            cpu->mem[dst + n] = (uint8_t)*src;
                        src++; n++;
                    }
                    if (n == 0) break;
                    if (!suppress && dst && dst + n < cpu->mem_size) cpu->mem[dst + n] = '\0';
                    if (!suppress) matched++;
                } else if (conv == 'c') {
                    uint32_t dst = 0;
                    if (!suppress) {
                        dst = mem_r32(cpu, ap); ap += 4u;
                        if (is_s) ap += 4u;
                        if (dst && dst < cpu->mem_size) cpu->mem[dst] = (uint8_t)*src;
                        matched++;
                    }
                    src++;
                } else {
                    break;
                }
            }
            cdecl_ret(cpu, (uint32_t)matched);
            return 1;
        }
        if (strcmp(name, "_vscprintf") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_291, __ATOMIC_RELAXED); L_sc2_291:;
            int n = guest_vsnprintf(cpu, NULL, 0, guest_cstr(cpu, arg32(cpu, 0)), arg32(cpu, 1));
            cdecl_ret(cpu, (uint32_t)n);
            return 1;
        }
        if (strcmp(name, "_setjmp3") == 0 || strcmp(name, "_setjmp") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_292, __ATOMIC_RELAXED); L_sc2_292:; cdecl_ret(cpu, 0u); return 1; }
        if (strcmp(name, "__iob_func") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_293, __ATOMIC_RELAXED); L_sc2_293:;
            static uint32_t s_iob_va = 0;
            if (!s_iob_va) s_iob_va = recomp_heap_alloc(cpu, 256u, 1);
            cdecl_ret(cpu, s_iob_va);
            return 1;
        }
        if (strcmp(name, "fputs") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_294, __ATOMIC_RELAXED); L_sc2_294:;
            fprintf(stderr, "[sc2-fputs] %s", guest_cstr(cpu, arg32(cpu, 0)));
            cdecl_ret(cpu, 0u);
            return 1;
        }
        if (strcmp(name, "fputc") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_295, __ATOMIC_RELAXED); L_sc2_295:; cdecl_ret(cpu, arg32(cpu, 0)); return 1; }
        if (strcmp(name, "puts") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_296, __ATOMIC_RELAXED); L_sc2_296:; fprintf(stderr, "[sc2-puts] %s\n", guest_cstr(cpu, arg32(cpu, 0))); cdecl_ret(cpu, 0u); return 1; }
        if (strcmp(name, "fflush") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_297, __ATOMIC_RELAXED); L_sc2_297:; cdecl_ret(cpu, 0u); return 1; }
        if (strcmp(name, "getenv") == 0 || strcmp(name, "_wgetenv") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_298, __ATOMIC_RELAXED); L_sc2_298:; cdecl_ret(cpu, 0u); return 1; }
        if (strcmp(name, "srand") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_299, __ATOMIC_RELAXED); L_sc2_299:; srand(arg32(cpu, 0)); cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "rand") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_300, __ATOMIC_RELAXED); L_sc2_300:; cdecl_ret(cpu, (uint32_t)(rand() & 0x7FFF)); return 1; }
        if (strcmp(name, "strtod") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_301, __ATOMIC_RELAXED); L_sc2_301:;
            uint32_t s = arg32(cpu, 0), ep = arg32(cpu, 1);
            char *endp = NULL;
            double v = strtod(guest_cstr(cpu, s), &endp);
            if (ep && endp) mem_w32(cpu, ep, (uint32_t)((const uint8_t *)endp - cpu->mem));
            fpu_push(cpu, v);
            cdecl_ret(cpu, 0);
            return 1;
        }
        if (strcmp(name, "strcspn") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_302, __ATOMIC_RELAXED); L_sc2_302:; cdecl_ret(cpu, (uint32_t)strcspn(guest_cstr(cpu, arg32(cpu, 0)), guest_cstr(cpu, arg32(cpu, 1)))); return 1; }
        if (strcmp(name, "strspn") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_303, __ATOMIC_RELAXED); L_sc2_303:; cdecl_ret(cpu, (uint32_t)strspn(guest_cstr(cpu, arg32(cpu, 0)), guest_cstr(cpu, arg32(cpu, 1)))); return 1; }
        if (strcmp(name, "strpbrk") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_304, __ATOMIC_RELAXED); L_sc2_304:;
            const char *p = strpbrk(guest_cstr(cpu, arg32(cpu, 0)), guest_cstr(cpu, arg32(cpu, 1)));
            cdecl_ret(cpu, p ? (uint32_t)((const uint8_t *)p - cpu->mem) : 0u);
            return 1;
        }
        if (strcmp(name, "_wfullpath") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_305, __ATOMIC_RELAXED); L_sc2_305:;
            uint32_t dst = arg32(cpu, 0), rel = arg32(cpu, 1), max_ch = arg32(cpu, 2);
            char tmp[512];
            read_wstr_ascii(cpu, rel, tmp, sizeof(tmp));
            if (!dst) { max_ch = 512u; dst = recomp_heap_alloc(cpu, max_ch * 2u, 1); }
            write_wstr(cpu, dst, max_ch, tmp);
            cdecl_ret(cpu, dst);
            return 1;
        }
        if (strcmp(name, "_fullpath") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_306, __ATOMIC_RELAXED); L_sc2_306:;
            uint32_t dst = arg32(cpu, 0), rel = arg32(cpu, 1), max_ch = arg32(cpu, 2);
            const char *s = guest_cstr(cpu, rel);
            if (!dst) { max_ch = 512u; dst = recomp_heap_alloc(cpu, max_ch, 1); }
            if (dst + max_ch <= cpu->mem_size) snprintf((char *)(cpu->mem + dst), max_ch, "%s", s);
            cdecl_ret(cpu, dst);
            return 1;
        }
        if (strcmp(name, "wcslen") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_307, __ATOMIC_RELAXED); L_sc2_307:;
            uint32_t s = arg32(cpu, 0), len = 0;
            while (s && s + len * 2u + 2u <= cpu->mem_size && mem_r16(cpu, s + len * 2u) != 0) len++;
            cdecl_ret(cpu, len);
            return 1;
        }
        if (strcmp(name, "_create_locale") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_308, __ATOMIC_RELAXED); L_sc2_308:; cdecl_ret(cpu, g_crt_locale_va); return 1; }
        if (strcmp(name, "_free_locale") == 0)   { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_309, __ATOMIC_RELAXED); L_sc2_309:; cdecl_ret(cpu, 0); return 1; }
        if (strcmp(name, "setlocale") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_310, __ATOMIC_RELAXED); L_sc2_310:;
            static uint32_t s_loc_va = 0;
            if (!s_loc_va) { s_loc_va = recomp_heap_alloc(cpu, 16u, 1); strcpy((char *)(cpu->mem + s_loc_va), "C"); }
            cdecl_ret(cpu, s_loc_va);
            return 1;
        }
        if (strcmp(name, "_strtod_l") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_311, __ATOMIC_RELAXED); L_sc2_311:;
            uint32_t s = arg32(cpu, 0), ep = arg32(cpu, 1);
            char *endp = NULL;
            double v = strtod(guest_cstr(cpu, s), &endp);
            if (ep && endp) mem_w32(cpu, ep, (uint32_t)((const uint8_t *)endp - cpu->mem));
            fpu_push(cpu, v);
            cdecl_ret(cpu, 0);
            return 1;
        }
        if (strcmp(name, "_strtol_l") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_312, __ATOMIC_RELAXED); L_sc2_312:;
            uint32_t s = arg32(cpu, 0), ep = arg32(cpu, 1);
            char *endp = NULL;
            long v = strtol(guest_cstr(cpu, s), &endp, (int)arg32(cpu, 2));
            if (ep && endp) mem_w32(cpu, ep, (uint32_t)((const uint8_t *)endp - cpu->mem));
            cdecl_ret(cpu, (uint32_t)v);
            return 1;
        }
        if (strcmp(name, "_strtoul_l") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_313, __ATOMIC_RELAXED); L_sc2_313:;
            uint32_t s = arg32(cpu, 0), ep = arg32(cpu, 1);
            char *endp = NULL;
            unsigned long v = strtoul(guest_cstr(cpu, s), &endp, (int)arg32(cpu, 2));
            if (ep && endp) mem_w32(cpu, ep, (uint32_t)((const uint8_t *)endp - cpu->mem));
            cdecl_ret(cpu, (uint32_t)v);
            return 1;
        }
        if (strcmp(name, "_stricmp_l") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_314, __ATOMIC_RELAXED); L_sc2_314:; cdecl_ret(cpu, (uint32_t)strcasecmp(guest_cstr(cpu, arg32(cpu, 0)), guest_cstr(cpu, arg32(cpu, 1)))); return 1; }
        if (strcmp(name, "_strnicmp_l") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_315, __ATOMIC_RELAXED); L_sc2_315:; cdecl_ret(cpu, (uint32_t)strncasecmp(guest_cstr(cpu, arg32(cpu, 0)), guest_cstr(cpu, arg32(cpu, 1)), arg32(cpu, 2))); return 1; }
        if (strcmp(name, "_beginthreadex") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_316, __ATOMIC_RELAXED); L_sc2_316:;
            uint32_t stk_sz = arg32(cpu, 1), start_va = arg32(cpu, 2), param_va = arg32(cpu, 3), ptid = arg32(cpu, 5);
            if (stk_sz < 0x100000u) stk_sz = 0x100000u;
            Sc2ThreadArgs *ta = (Sc2ThreadArgs *)calloc(1, sizeof(*ta));
            if (!ta) { cdecl_ret(cpu, 0); return 1; }
            ta->cpu = *cpu;
            uint32_t stk = recomp_heap_alloc(cpu, stk_sz, 0);
            if (!stk) { free(ta); cdecl_ret(cpu, 0); return 1; }
            ta->cpu.esp = (stk + stk_sz - 16u) & ~15u;
            ta->cpu.ebp = 0;
            ta->cpu.fs0 = 0xFFFFFFFFu;
            ta->start_va = start_va;
            ta->param_va = param_va;
            uint32_t tid = __atomic_fetch_add(&g_sc2_next_tid, 1u, __ATOMIC_RELAXED);
            ta->tid = tid;
            pthread_t pt;
            pthread_attr_t attr;
            pthread_attr_init(&attr);
            pthread_attr_setstacksize(&attr, 8u * 1024u * 1024u);
            int rc = pthread_create(&pt, &attr, sc2_beginthreadex_entry, ta);
            pthread_attr_destroy(&attr);
            if (rc) {
#ifdef __PS4__
                trace_worker(tid, start_va, "create-failed", rc);
#endif
                recomp_heap_free(cpu, stk);
                free(ta);
                cdecl_ret(cpu, 0);
                return 1;
            }
            pthread_detach(pt);
            if (ptid && ptid <= cpu->mem_size - 4u) mem_w32(cpu, ptid, tid);
            cdecl_ret(cpu, 0x45000000u + tid);
            return 1;
        }
        if (strcmp(name, "_endthreadex") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_317, __ATOMIC_RELAXED); L_sc2_317:;
            cpu->exit_code = arg32(cpu, 0);
            recomp_halt(cpu);
            cdecl_ret(cpu, 0);
            return 1;
        }
        if (strcmp(name, "clock") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_318, __ATOMIC_RELAXED); L_sc2_318:; cdecl_ret(cpu, (uint32_t)clock()); return 1; }
        if (strcmp(name, "exit") == 0 || strcmp(name, "_exit") == 0 || strcmp(name, "abort") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_319, __ATOMIC_RELAXED); L_sc2_319:;
            fprintf(stderr, "[msvcr80] %s(%u)\n", name, arg32(cpu, 0));
            cpu->exit_code = arg32(cpu, 0);
            recomp_halt(cpu);
            cdecl_ret(cpu, 0);
            return 1;
        }
        if (strcmp(name, "_purecall") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_320, __ATOMIC_RELAXED); L_sc2_320:;
            fprintf(stderr, "[msvcr80] _purecall!\n");
            recomp_halt(cpu);
            cdecl_ret(cpu, 0);
            return 1;
        }
    }

    /* ---- MSVCP80.dll (7 std::string methods) ---- */
    if (strcasecmp(dll, "MSVCP80.dll") == 0) {
        if (strcmp(name, "??0?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QAE@PBD@Z") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_321, __ATOMIC_RELAXED); L_sc2_321:;
            const char *s = guest_cstr(cpu, arg32(cpu, 0));
            msvc8_str_init(cpu, cpu->ecx, s, strlen(s));
            thiscall_ret(cpu, 1, cpu->ecx);
            return 1;
        }
        if (strcmp(name, "??0?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QAE@ABV01@@Z") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_322, __ATOMIC_RELAXED); L_sc2_322:;
            uint32_t other = arg32(cpu, 0);
            const char *s = msvc8_str_ptr(cpu, other);
            uint32_t len = (other && other + 28u <= cpu->mem_size) ? mem_r32(cpu, other + 20u) : 0u;
            msvc8_str_init(cpu, cpu->ecx, s, len);
            thiscall_ret(cpu, 1, cpu->ecx);
            return 1;
        }
        if (strcmp(name, "??1?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QAE@XZ") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_323, __ATOMIC_RELAXED); L_sc2_323:;
            uint32_t this_va = cpu->ecx;
            if (this_va && this_va + 28u <= cpu->mem_size) {
                uint32_t myres = mem_r32(cpu, this_va + 24u);
                if (myres >= 16u) {
                    uint32_t p = mem_r32(cpu, this_va + 4u);
                    if (p) recomp_heap_free(cpu, p);
                }
                mem_w32(cpu, this_va + 20u, 0u);
                mem_w32(cpu, this_va + 24u, 15u);
            }
            thiscall_ret(cpu, 0, 0);
            return 1;
        }
        if (strcmp(name, "?c_str@?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QBEPBDXZ") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_324, __ATOMIC_RELAXED); L_sc2_324:;
            uint32_t this_va = cpu->ecx;
            uint32_t res = 0;
            if (this_va && this_va + 28u <= cpu->mem_size) {
                res = (mem_r32(cpu, this_va + 24u) >= 16u) ? mem_r32(cpu, this_va + 4u) : (this_va + 4u);
            }
            thiscall_ret(cpu, 0, res);
            return 1;
        }
        if (strcmp(name, "?compare@?$char_traits@D@std@@SAHPBD0I@Z") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_325, __ATOMIC_RELAXED); L_sc2_325:;
            uint32_t a = arg32(cpu, 0), b = arg32(cpu, 1), n = arg32(cpu, 2);
            int r = (n && a + n <= cpu->mem_size && b + n <= cpu->mem_size) ? memcmp(cpu->mem + a, cpu->mem + b, n) : 0;
            cdecl_ret(cpu, (uint32_t)r);
            return 1;
        }
        if (strcmp(name, "?_Xran@_String_base@std@@SAXXZ") == 0 ||
            strcmp(name, "?_Xlen@_String_base@std@@SAXXZ") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_326, __ATOMIC_RELAXED); L_sc2_326:;
            fprintf(stderr, "[msvcp80] %s!\n", name);
            cdecl_ret(cpu, 0);
            return 1;
        }
    }

    /* ---- nvapi.dll (optional NVIDIA driver query) ---- */
    if (strcasecmp(dll, "nvapi.dll") == 0) {
        cdecl_ret(cpu, 0u);
        return 1;
    }

    /* ---- IMM32.dll ---- */
    if (strcasecmp(dll, "IMM32.dll") == 0) {
        if (strcmp(name, "ImmAssociateContext") == 0)    { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_327, __ATOMIC_RELAXED); L_sc2_327:; stdcall_ret(cpu, 2, 0u); return 1; }
        if (strcmp(name, "ImmAssociateContextEx") == 0)  { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_328, __ATOMIC_RELAXED); L_sc2_328:; stdcall_ret(cpu, 3, 1u); return 1; }
        if (strcmp(name, "ImmGetContext") == 0)          { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_329, __ATOMIC_RELAXED); L_sc2_329:; stdcall_ret(cpu, 1, 0u); return 1; }
        if (strcmp(name, "ImmReleaseContext") == 0)      { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_330, __ATOMIC_RELAXED); L_sc2_330:; stdcall_ret(cpu, 2, 1u); return 1; }
        if (strcmp(name, "ImmCreateContext") == 0)       { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_331, __ATOMIC_RELAXED); L_sc2_331:; stdcall_ret(cpu, 0, 0x47000001u); return 1; }
        if (strcmp(name, "ImmDestroyContext") == 0)      { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_332, __ATOMIC_RELAXED); L_sc2_332:; stdcall_ret(cpu, 1, 1u); return 1; }
        if (strcmp(name, "ImmSetOpenStatus") == 0)       { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_333, __ATOMIC_RELAXED); L_sc2_333:; stdcall_ret(cpu, 2, 1u); return 1; }
        if (strcmp(name, "ImmGetOpenStatus") == 0)       { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_334, __ATOMIC_RELAXED); L_sc2_334:; stdcall_ret(cpu, 1, 0u); return 1; }
        if (strcmp(name, "ImmSetCompositionWindow") == 0){ if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_335, __ATOMIC_RELAXED); L_sc2_335:; stdcall_ret(cpu, 2, 1u); return 1; }
        if (strcmp(name, "ImmGetProperty") == 0)         { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_336, __ATOMIC_RELAXED); L_sc2_336:; stdcall_ret(cpu, 2, 0u); return 1; }
        if (strcmp(name, "ImmGetVirtualKey") == 0)       { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_337, __ATOMIC_RELAXED); L_sc2_337:; stdcall_ret(cpu, 1, 0u); return 1; }
        if (strcmp(name, "ImmSetCompositionStringW") == 0){ if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_338, __ATOMIC_RELAXED); L_sc2_338:; stdcall_ret(cpu, 6, 1u); return 1; }
        if (strcmp(name, "ImmGetCompositionStringW") == 0){ if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_339, __ATOMIC_RELAXED); L_sc2_339:; stdcall_ret(cpu, 4, 0u); return 1; }
        if (strcmp(name, "ImmGetCandidateListW") == 0)   { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_340, __ATOMIC_RELAXED); L_sc2_340:; stdcall_ret(cpu, 4, 0u); return 1; }
        if (strcmp(name, "ImmNotifyIME") == 0)           { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_341, __ATOMIC_RELAXED); L_sc2_341:; stdcall_ret(cpu, 4, 1u); return 1; }
        if (strcmp(name, "ImmGetConversionStatus") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_342, __ATOMIC_RELAXED); L_sc2_342:; stdcall_ret(cpu, 3, 1u); return 1; }
        if (strcmp(name, "ImmSetConversionStatus") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_343, __ATOMIC_RELAXED); L_sc2_343:; stdcall_ret(cpu, 3, 1u); return 1; }
        if (strcmp(name, "ImmGetDefaultIMEWnd") == 0)    { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_344, __ATOMIC_RELAXED); L_sc2_344:; stdcall_ret(cpu, 1, 0u); return 1; }
        if (strcmp(name, "ImmIsUIMessageW") == 0 || strcmp(name, "ImmIsUIMessageA") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_345, __ATOMIC_RELAXED); L_sc2_345:; stdcall_ret(cpu, 4, 0u); return 1; }
    }

    /* ---- fmodex_4_28_08.dll (REAL FMOD Ex 4.28.08 engine + Ogg Vorbis/WAV mixer!) ---- */
    if (strcasecmp(dll, "fmodex_4_28_08.dll") == 0) {
        if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_fmod, __ATOMIC_RELAXED);
    L_sc2_fmod:;
        extern void sc2_set_active_cpu(RecompCpu *cpu);
        typedef uint32_t (*sc2_imp_fn)(RecompCpu *c, const uint32_t *a);
        typedef struct { const char *nom; int argc; int conv; sc2_imp_fn fn; } sc2_imp_def;
        extern const sc2_imp_def *sc2_audio_find(const char *nom);
        static const sc2_imp_def *g_fmod_def[4096];
#ifndef __PS4__
        extern void sc2_audio_sortie_definir(void (*cb)(const int16_t *, size_t, void *), void *ctx);
        extern void hal_sc2_audio_cb(const int16_t *pcm, size_t n_frames, void *ctx) __attribute__((weak));
        extern int  hal_sc2_is_live_window(void) __attribute__((weak));
        static int s_audio_cb_wired = 0;
        if (!s_audio_cb_wired) {
            s_audio_cb_wired = 1;
            if (hal_sc2_is_live_window && hal_sc2_audio_cb && hal_sc2_is_live_window()) {
                sc2_audio_sortie_definir(hal_sc2_audio_cb, NULL);
            }
        }
#endif
        sc2_set_active_cpu(cpu);
        const sc2_imp_def *def = (imp_idx < 4096u) ? __atomic_load_n(&g_fmod_def[imp_idx], __ATOMIC_RELAXED) : NULL;
        if (!def) {
            def = sc2_audio_find(name);
            if (def && imp_idx < 4096u) __atomic_store_n(&g_fmod_def[imp_idx], def, __ATOMIC_RELAXED);
        }
        if (def && def->fn) {
            uint32_t a[16];
            int n = def->argc > 16 ? 16 : def->argc;
            for (int k = 0; k < n; ++k) a[k] = arg32(cpu, k);
            uint32_t r = def->fn(cpu, a);
            if (def->conv == 0 /* STD */) stdcall_ret(cpu, def->argc, r);
            else cdecl_ret(cpu, r);
            return 1;
        }
    }

    /* ---- d3d9.dll ---- */
    if (strcasecmp(dll, "d3d9.dll") == 0) {
        if (strcmp(name, "D3DPERF_BeginEvent") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_346, __ATOMIC_RELAXED); L_sc2_346:; stdcall_ret(cpu, 2, 0); return 1; }
        if (strcmp(name, "D3DPERF_EndEvent") == 0)   { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_347, __ATOMIC_RELAXED); L_sc2_347:; stdcall_ret(cpu, 0, 0); return 1; }
        if (strcmp(name, "Direct3DCreate9") == 0) { if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_348, __ATOMIC_RELAXED); L_sc2_348:;
            extern void sc2_set_active_cpu(RecompCpu *cpu);
            extern uint32_t sc2_d3d9_create(uint32_t sdk);
            sc2_set_active_cpu(cpu);
            uint32_t sdk = arg32(cpu, 0);
            uint32_t obj = sc2_d3d9_create(sdk);
            fprintf(stderr, "🔥 [d3d9] Direct3DCreate9(SDKVersion=0x%x) -> 0x%08x 🔥\n", sdk, obj);
            stdcall_ret(cpu, 1, obj);
            return 1;
        }
    }

    /* ---- d3dx9_41.dll ---- */
    if (strcasecmp(dll, "d3dx9_41.dll") == 0) {
        if (imp_idx < 4096u) __atomic_store_n(&g_sc2_lbl[imp_idx], &&L_sc2_d3dx, __ATOMIC_RELAXED);
    L_sc2_d3dx:;
        extern void sc2_set_active_cpu(RecompCpu *cpu);
        extern uint32_t sc2_d3dx_image_info(RecompCpu *c, const uint32_t *a);
        extern uint32_t sc2_d3dx_create_texture(RecompCpu *c, const uint32_t *a, int genre);
        extern uint32_t sc2_d3dx_check_tex(RecompCpu *c, const uint32_t *a);
        extern uint32_t sc2_d3dx_compile(RecompCpu *c, const uint32_t *a);
        extern uint32_t sc2_d3dx_constant_table(RecompCpu *c, const uint32_t *a);
        extern uint32_t sc2_d3dx_load_surface_memory(RecompCpu *c, const uint32_t *a);
        sc2_set_active_cpu(cpu);
        uint32_t a[16];
        for (int k = 0; k < 16; ++k) a[k] = arg32(cpu, k);
        if (strcmp(name, "D3DXGetImageInfoFromFileInMemory") == 0) { stdcall_ret(cpu, 3, sc2_d3dx_image_info(cpu, a)); return 1; }
        if (strcmp(name, "D3DXCreateTextureFromFileInMemoryEx") == 0) { stdcall_ret(cpu, 15, sc2_d3dx_create_texture(cpu, a, 3)); return 1; }
        if (strcmp(name, "D3DXCreateCubeTextureFromFileInMemoryEx") == 0) { stdcall_ret(cpu, 14, sc2_d3dx_create_texture(cpu, a, 5)); return 1; }
        if (strcmp(name, "D3DXCreateVolumeTextureFromFileInMemoryEx") == 0) { stdcall_ret(cpu, 16, sc2_d3dx_create_texture(cpu, a, 4)); return 1; }
        if (strcmp(name, "D3DXCheckTextureRequirements") == 0) { stdcall_ret(cpu, 7, sc2_d3dx_check_tex(cpu, a)); return 1; }
        if (strcmp(name, "D3DXCompileShader") == 0) { stdcall_ret(cpu, 10, sc2_d3dx_compile(cpu, a)); return 1; }
        if (strcmp(name, "D3DXGetShaderConstantTableEx") == 0) { stdcall_ret(cpu, 3, sc2_d3dx_constant_table(cpu, a)); return 1; }
        if (strcmp(name, "D3DXLoadSurfaceFromMemory") == 0) { stdcall_ret(cpu, 10, sc2_d3dx_load_surface_memory(cpu, a)); return 1; }
        if (strcmp(name, "D3DXLoadSurfaceFromFileInMemory") == 0) { stdcall_ret(cpu, 9, 0u); return 1; }
        if (strcmp(name, "D3DXSaveSurfaceToFileInMemory") == 0) { stdcall_ret(cpu, 5, 0x80004005u); return 1; }
        if (strcmp(name, "D3DXSaveTextureToFileW") == 0) { stdcall_ret(cpu, 4, 0u); return 1; }
        if (strcmp(name, "D3DXSaveTextureToFileInMemory") == 0) { stdcall_ret(cpu, 4, 0x80004005u); return 1; }
        if (strcmp(name, "D3DXMatrixInverse") == 0) {
            uint32_t pout = a[0], pdet = a[1], pm = a[2];
            if (pdet && pdet + 4u <= cpu->mem_size) mem_wf32(cpu, pdet, 1.0f);
            if (pout && pm && pout + 64u <= cpu->mem_size && pm + 64u <= cpu->mem_size)
                memcpy(cpu->mem + pout, cpu->mem + pm, 64u);
            stdcall_ret(cpu, 3, pout);
            return 1;
        }
        if (strcmp(name, "D3DXGetPixelShaderProfile") == 0) {
            static uint32_t s_ps = 0;
            if (!s_ps) { s_ps = recomp_heap_alloc(cpu, 16u, 1); strcpy((char *)(cpu->mem + s_ps), "ps_3_0"); }
            stdcall_ret(cpu, 1, s_ps);
            return 1;
        }
        if (strcmp(name, "D3DXGetVertexShaderProfile") == 0) {
            static uint32_t s_vs = 0;
            if (!s_vs) { s_vs = recomp_heap_alloc(cpu, 16u, 1); strcpy((char *)(cpu->mem + s_vs), "vs_3_0"); }
            stdcall_ret(cpu, 1, s_vs);
            return 1;
        }
    }

    return 0;
}
