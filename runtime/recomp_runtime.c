#ifdef __PS4__
#include "ps4_guest_profile.h"
#include <orbis/libkernel.h>
#include "ps4_diagnostics.h"
#endif
#include "recomp_import_handlers.h"
#include "recomp_cpu.h"
#include "sc2_callback.h"

#include <ctype.h>
#include <pthread.h>

/* --------------------------------------------------------------------------
 * Minimal PE32 loader into our flat 32-bit arena
 * -------------------------------------------------------------------------- */
typedef struct RecompImportEntry {
    RecompFn handler;
    uint32_t iat_va;
    char     dll[64];
    char     name[256];
} RecompImportEntry;

#define MAX_RECOMP_IMPORTS 4096
static RecompImportEntry g_imports[MAX_RECOMP_IMPORTS];
static uint32_t g_import_count = 0;

typedef struct RecompLoadedModule {
    char     name[64];
    uint32_t base;
    uint32_t size;
    uint32_t entry;
    uint32_t exp_rva;
    uint32_t exp_size;
    uint32_t ord_base;
    uint32_t num_funcs;
    uint32_t num_names;
    uint32_t funcs_rva;
    uint32_t names_rva;
    uint32_t ords_rva;
} RecompLoadedModule;

#define MAX_LOADED_MODULES 16
static RecompLoadedModule g_modules[MAX_LOADED_MODULES];
static uint32_t g_module_count = 0;
extern uint8_t *g_recomp_mem;

static uint16_t rd_u16(const uint8_t *p) {
    uint16_t v;
    memcpy(&v, p, 2);
    return v;
}
static uint32_t rd_u32(const uint8_t *p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

uint32_t recomp_find_export_by_base(uint32_t base, const char *name_or_ord) {
    if (!base || !name_or_ord || !g_recomp_mem) return 0;
    for (uint32_t i = 0; i < g_module_count; ++i) {
        if (g_modules[i].base == base) {
            return recomp_find_module_export(g_modules[i].name, name_or_ord);
        }
    }
    return 0;
}

uint32_t recomp_find_module_base(const char *dll) {
    if (!dll) return 0;
    const char *base_name = strrchr(dll, '\\');
    if (base_name) dll = base_name + 1;
    base_name = strrchr(dll, '/');
    if (base_name) dll = base_name + 1;
    for (uint32_t i = 0; i < g_module_count; ++i) {
        if (strcasecmp(g_modules[i].name, dll) == 0) return g_modules[i].base;
    }
    return 0;
}

uint32_t recomp_find_module_export(const char *dll, const char *name_or_ord) {
    if (!dll || !name_or_ord || !g_recomp_mem) return 0;
    const char *base_name = strrchr(dll, '\\');
    if (base_name) dll = base_name + 1;
    base_name = strrchr(dll, '/');
    if (base_name) dll = base_name + 1;
    for (uint32_t i = 0; i < g_module_count; ++i) {
        RecompLoadedModule *m = &g_modules[i];
        if (strcasecmp(m->name, dll) != 0) continue;
        if (!m->exp_rva || !m->num_funcs) return 0;
        if (strncmp(name_or_ord, "ord#", 4) == 0) {
            uint32_t ord = (uint32_t)atoi(name_or_ord + 4);
            if (ord < m->ord_base) return 0;
            uint32_t idx = ord - m->ord_base;
            if (idx >= m->num_funcs) return 0;
            uint32_t frva = rd_u32(g_recomp_mem + m->base + m->funcs_rva + idx * 4u);
            return frva ? (m->base + frva) : 0;
        }
        for (uint32_t j = 0; j < m->num_names; ++j) {
            uint32_t nrva = rd_u32(g_recomp_mem + m->base + m->names_rva + j * 4u);
            const char *enm = (const char *)(g_recomp_mem + m->base + nrva);
            if (strcmp(enm, name_or_ord) == 0) {
                uint16_t idx = rd_u16(g_recomp_mem + m->base + m->ords_rva + j * 2u);
                if (idx < m->num_funcs) {
                    uint32_t frva = rd_u32(g_recomp_mem + m->base + m->funcs_rva + idx * 4u);
                    return frva ? (m->base + frva) : 0;
                }
            }
        }
    }
    return 0;
}

const char *recomp_import_dll(uint32_t idx) {
    return (idx < g_import_count) ? g_imports[idx].dll : "UNKNOWN";
}
const char *recomp_import_name(uint32_t idx) {
    return (idx < g_import_count) ? g_imports[idx].name : "UNKNOWN";
}
uint32_t recomp_import_count(void) {
    return g_import_count;
}

RecompFn recomp_import_handler(uint32_t idx) {
    return idx < g_import_count ? g_imports[idx].handler : NULL;
}

int recomp_find_import(const char *dll, const char *name) {
    for (uint32_t i = 0; i < g_import_count; ++i) {
        if (strcasecmp(g_imports[i].dll, dll) == 0 && strcmp(g_imports[i].name, name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

int recomp_register_dynamic_import(const char *dll, const char *name) {
    int existing = recomp_find_import(dll, name);
    if (existing >= 0) return existing;
    if (g_import_count >= MAX_RECOMP_IMPORTS) return -1;
    uint32_t idx = g_import_count++;
    g_imports[idx].handler = recomp_resolve_import_handler(dll, name);
    g_imports[idx].iat_va = 0;
    snprintf(g_imports[idx].dll, sizeof(g_imports[idx].dll), "%s", dll);
    snprintf(g_imports[idx].name, sizeof(g_imports[idx].name), "%s", name);
    return (int)idx;
}

int recomp_load_pe(RecompCpu *cpu, const char *exe_path, uint32_t *out_entry) {
    return recomp_load_pe_ex(cpu, exe_path, 0, out_entry);
}

int recomp_load_pe_ex(RecompCpu *cpu, const char *exe_path, uint32_t override_base, uint32_t *out_entry) {
    FILE *f = fopen(exe_path, "rb");
    if (!f) {
        fprintf(stderr, "[recomp] Failed to open %s\n", exe_path);
        return -1;
    }
    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (fsize <= 0 || fsize > 64 * 1024 * 1024) {
        fclose(f);
        fprintf(stderr, "[recomp] Invalid file size: %ld\n", fsize);
        return -1;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)fsize);
    if (!buf || fread(buf, 1, (size_t)fsize, f) != (size_t)fsize) {
        free(buf);
        fclose(f);
        return -1;
    }
    fclose(f);

    if (buf[0] != 'M' || buf[1] != 'Z') {
        free(buf);
        fprintf(stderr, "[recomp] Not a PE file\n");
        return -1;
    }
    uint32_t pe_off = rd_u32(buf + 0x3C);
    if (pe_off + 24 > (uint32_t)fsize || memcmp(buf + pe_off, "PE\0\0", 4) != 0) {
        free(buf);
        fprintf(stderr, "[recomp] Invalid PE header\n");
        return -1;
    }
    uint16_t num_sections = rd_u16(buf + pe_off + 6);
    uint16_t opt_hdr_size = rd_u16(buf + pe_off + 20);
    uint32_t opt_off = pe_off + 24;

    uint32_t entry_rva = rd_u32(buf + opt_off + 16);
    uint32_t orig_base = rd_u32(buf + opt_off + 28);
    uint32_t image_base = override_base ? override_base : orig_base;
    uint32_t size_of_image = rd_u32(buf + opt_off + 56);
    uint32_t size_of_headers = rd_u32(buf + opt_off + 60);
    uint32_t export_rva = rd_u32(buf + opt_off + 96 + 0);
    uint32_t export_size = rd_u32(buf + opt_off + 96 + 4);
    uint32_t import_rva = rd_u32(buf + opt_off + 96 + 8);
    uint32_t reloc_rva  = rd_u32(buf + opt_off + 96 + 40);
    uint32_t reloc_size = rd_u32(buf + opt_off + 96 + 44);

    if (image_base + size_of_image >= cpu->mem_size) {
        free(buf);
        fprintf(stderr, "[recomp] Image exceeds arena size (base=0x%08x size=0x%x)\n", image_base, size_of_image);
        return -1;
    }

    /* Copy PE headers */
    memcpy(cpu->mem + image_base, buf, size_of_headers);

    /* Copy sections */
    uint32_t sec_off = opt_off + opt_hdr_size;
    for (uint16_t i = 0; i < num_sections; ++i) {
        const uint8_t *s = buf + sec_off + i * 40;
        uint32_t vsize = rd_u32(s + 8);
        uint32_t vaddr = rd_u32(s + 12);
        uint32_t rsize = rd_u32(s + 16);
        uint32_t rptr = rd_u32(s + 20);
        if (rsize > 0 && rptr + rsize <= (uint32_t)fsize) {
            memcpy(cpu->mem + image_base + vaddr, buf + rptr, rsize);
        }
        if (vsize > rsize) {
            memset(cpu->mem + image_base + vaddr + rsize, 0, vsize - rsize);
        }
    }

    /* Apply base relocations if relocated */
    if (image_base != orig_base && reloc_rva && reloc_size) {
        uint32_t delta = image_base - orig_base;
        uint32_t pos = reloc_rva;
        uint32_t end = reloc_rva + reloc_size;
        uint32_t fixups = 0;
        while (pos + 8 <= end && pos + 8 <= size_of_image) {
            uint32_t page_rva = mem_r32(cpu, image_base + pos);
            uint32_t blk_sz   = mem_r32(cpu, image_base + pos + 4u);
            if (blk_sz < 8u) break;
            uint32_t n_ent = (blk_sz - 8u) / 2u;
            for (uint32_t j = 0; j < n_ent; ++j) {
                uint16_t ent = mem_r16(cpu, image_base + pos + 8u + j * 2u);
                uint16_t rtype = ent >> 12;
                uint16_t roff  = ent & 0x0FFFu;
                if (rtype == 3u) {
                    uint32_t va = image_base + page_rva + roff;
                    mem_w32(cpu, va, mem_r32(cpu, va) + delta);
                    fixups++;
                }
            }
            pos += blk_sz;
        }
        fprintf(stderr, "[recomp] Relocated %s: 0x%08x -> 0x%08x (%u fixups)\n",
                exe_path, orig_base, image_base, fixups);
    }

    /* Register module + export table */
    if (g_module_count < MAX_LOADED_MODULES) {
        RecompLoadedModule *m = &g_modules[g_module_count++];
        memset(m, 0, sizeof(*m));
        const char *bn = strrchr(exe_path, '/');
        bn = bn ? bn + 1 : exe_path;
        snprintf(m->name, sizeof(m->name), "%s", bn);
        m->base = image_base;
        m->size = size_of_image;
        m->entry = image_base + entry_rva;
        if (export_rva && export_rva + 40u <= size_of_image) {
            m->exp_rva   = export_rva;
            m->exp_size  = export_size;
            m->ord_base  = mem_r32(cpu, image_base + export_rva + 16u);
            m->num_funcs = mem_r32(cpu, image_base + export_rva + 20u);
            m->num_names = mem_r32(cpu, image_base + export_rva + 24u);
            m->funcs_rva = mem_r32(cpu, image_base + export_rva + 28u);
            m->names_rva = mem_r32(cpu, image_base + export_rva + 32u);
            m->ords_rva  = mem_r32(cpu, image_base + export_rva + 36u);
        }
    }

    /* Populate IAT: resolve loaded lifted DLLs directly, otherwise Win32 trampoline */
    uint32_t direct_bound = 0, tramp_bound = 0;
    if (import_rva != 0) {
        uint32_t desc_va = image_base + import_rva;
        for (;;) {
            uint32_t ilt_rva = mem_r32(cpu, desc_va + 0);
            uint32_t name_rva = mem_r32(cpu, desc_va + 12);
            uint32_t iat_rva = mem_r32(cpu, desc_va + 16);
            if (name_rva == 0 && iat_rva == 0) break;

            const char *dll_name = (const char *)(cpu->mem + image_base + name_rva);
            uint32_t thunk_va = image_base + (ilt_rva ? ilt_rva : iat_rva);
            uint32_t iat_slot_va = image_base + iat_rva;

            for (;;) {
                uint32_t thunk = mem_r32(cpu, thunk_va);
                if (thunk == 0) break;
                char sym_name[256];
                if (thunk & 0x80000000u) {
                    snprintf(sym_name, sizeof(sym_name), "ord#%u", thunk & 0xFFFFu);
                } else {
                    const char *fn_name = (const char *)(cpu->mem + image_base + thunk + 2);
                    snprintf(sym_name, sizeof(sym_name), "%s", fn_name);
                }
                if (strcasecmp(dll_name, "MSVCR80.dll") == 0 && strcmp(sym_name, "_wcmdln") == 0) {
                    const char *extra = getenv("SC2_ARGS");
                    char cmdline[1024];
                    if (extra && *extra) snprintf(cmdline, sizeof(cmdline), "\"SC2.exe\" %s", extra);
                    else snprintf(cmdline, sizeof(cmdline), "\"SC2.exe\"");
                    uint32_t str_va = recomp_heap_alloc(cpu, (uint32_t)(strlen(cmdline) * 2 + 16), 1);
                    for (size_t k = 0; cmdline[k]; ++k) mem_w16(cpu, str_va + (uint32_t)k * 2u, (uint16_t)(uint8_t)cmdline[k]);
                    uint32_t ptr_va = recomp_heap_alloc(cpu, 16u, 1);
                    mem_w32(cpu, ptr_va, str_va);
                    mem_w32(cpu, iat_slot_va, ptr_va);
                    direct_bound++;
                } else if (strcasecmp(dll_name, "MSVCR80.dll") == 0 && strcmp(sym_name, "_adjust_fdiv") == 0) {
                    uint32_t var_va = recomp_heap_alloc(cpu, 16u, 1);
                    mem_w32(cpu, iat_slot_va, var_va);
                    direct_bound++;
                } else if (strcasecmp(dll_name, "MSVCR80.dll") == 0 && strcmp(sym_name, "_HUGE") == 0) {
                    uint32_t var_va = recomp_heap_alloc(cpu, 16u, 1);
                    uint64_t pos_inf = 0x7FF0000000000000ULL;
                    mem_w64(cpu, var_va, pos_inf);
                    mem_w32(cpu, iat_slot_va, var_va);
                    direct_bound++;
                } else {
                uint32_t lifted_va = recomp_find_module_export(dll_name, sym_name);
                if (lifted_va != 0) {
                    mem_w32(cpu, iat_slot_va, lifted_va);
                    direct_bound++;
                } else {
                    if (g_import_count >= MAX_RECOMP_IMPORTS) {
                        fprintf(stderr, "[recomp] Too many imports!\n");
                        free(buf);
                        return -1;
                    }
                    uint32_t idx = g_import_count++;
                    g_imports[idx].handler = recomp_resolve_import_handler(dll_name, sym_name);
                    g_imports[idx].iat_va = iat_slot_va;
                    snprintf(g_imports[idx].dll, sizeof(g_imports[idx].dll), "%s", dll_name);
                    snprintf(g_imports[idx].name, sizeof(g_imports[idx].name), "%s", sym_name);
                    mem_w32(cpu, iat_slot_va, RECOMP_IAT_TRAMPOLINE_BASE + idx * 4u);
                    tramp_bound++;
                }
                }
                thunk_va += 4u;
                iat_slot_va += 4u;
            }
            desc_va += 20u;
        }
    }

    free(buf);
    if (out_entry) *out_entry = image_base + entry_rva;
    fprintf(stderr, "[recomp] Loaded %s: base=0x%08x entry=0x%08x direct=%u tramp=%u\n",
            exe_path, image_base, image_base + entry_rva, direct_bound, tramp_bound);
    return 0;
}

/* Segregated free-list allocator inside the 32-bit arena (16-byte header per block) */
#define HEAP_MAGIC_USED 0x48454150u
#define HEAP_MAGIC_FREE 0x46524545u
#define HEAP_NUM_BUCKETS 24
static uint32_t g_free_buckets[HEAP_NUM_BUCKETS];

static int heap_bucket_for(uint32_t sz) {
    int b = 0;
    uint32_t s = 32u;
    while (b < HEAP_NUM_BUCKETS - 1 && s < sz) { s <<= 1; b++; }
    return b;
}

static pthread_mutex_t g_heap_mtx = PTHREAD_MUTEX_INITIALIZER;
static uint32_t g_heap_cursor = 0x04000000u;

uint32_t recomp_heap_alloc(RecompCpu *cpu, uint32_t size, int zero_init) {
    if (size == 0) size = 16;
    size = (size + 15u) & ~15u;
    int b = heap_bucket_for(size);

    pthread_mutex_lock(&g_heap_mtx);
    if (cpu->heap_cursor > g_heap_cursor) g_heap_cursor = cpu->heap_cursor;

    /* First-fit within target bucket, then higher buckets (splitting remainder if large) */
    for (int b2 = b; b2 < HEAP_NUM_BUCKETS; ++b2) {
        uint32_t prev = 0;
        uint32_t cur = g_free_buckets[b2];
        int steps = 0;
        while (cur != 0 && steps < 64) {
            uint32_t bsz = mem_r32(cpu, cur - 16u);
            uint32_t nxt = mem_r32(cpu, cur - 8u);
            if (bsz >= size) {
                if (prev == 0) g_free_buckets[b2] = nxt;
                else mem_w32(cpu, prev - 8u, nxt);
                /* Split off remainder if >= 64 bytes so large blocks don't get wasted */
                if (bsz >= size + 64u) {
                    uint32_t rem_hdr = cur + size;
                    uint32_t rem_sz  = bsz - size - 16u;
                    int rb = heap_bucket_for(rem_sz);
                    mem_w32(cpu, rem_hdr + 0u, rem_sz);
                    mem_w32(cpu, rem_hdr + 4u, HEAP_MAGIC_FREE);
                    mem_w32(cpu, rem_hdr + 8u, g_free_buckets[rb]);
                    mem_w32(cpu, rem_hdr + 12u, 0u);
                    g_free_buckets[rb] = rem_hdr + 16u;
                    mem_w32(cpu, cur - 16u, size);
                }
                mem_w32(cpu, cur - 12u, HEAP_MAGIC_USED);
                mem_w32(cpu, cur - 8u, 0u);
                cpu->heap_cursor = g_heap_cursor;
                pthread_mutex_unlock(&g_heap_mtx);
                if (zero_init) memset(cpu->mem + cur, 0, size);
                return cur;
            }
            prev = cur;
            cur = nxt;
            steps++;
        }
    }

    /* Bump allocate with 16-byte header */
    uint32_t total = 16u + size;
    if (g_heap_cursor + total >= cpu->mem_size - 4096u) {
        pthread_mutex_unlock(&g_heap_mtx);
        fprintf(stderr, "[recomp] Out of arena heap memory! requested=%u (0x%x) cursor=0x%08x ret=0x%08x\n",
                size, size, g_heap_cursor, (cpu->esp < cpu->mem_size - 4u) ? mem_r32(cpu, cpu->esp) : 0u);
#ifdef __PS4__
        {
            extern void ps4_trace(const char *msg);
            char oom[128];
            snprintf(oom, sizeof(oom), "[OOM] requested=%u cursor=0x%08x mem_size=0x%08x", size, g_heap_cursor, cpu->mem_size);
            ps4_fault(oom);
        }
#endif
        return 0;
    }
    uint32_t hdr = g_heap_cursor;
    g_heap_cursor += total;
    cpu->heap_cursor = g_heap_cursor;
    uint32_t addr = hdr + 16u;
    mem_w32(cpu, hdr + 0u, size);
    mem_w32(cpu, hdr + 4u, HEAP_MAGIC_USED);
    mem_w32(cpu, hdr + 8u, 0u);
    mem_w32(cpu, hdr + 12u, 0u);
    pthread_mutex_unlock(&g_heap_mtx);
    if (zero_init) {
        memset(cpu->mem + addr, 0, size);
    }
    return addr;
}

void recomp_heap_free(RecompCpu *cpu, uint32_t addr) {
    pthread_mutex_lock(&g_heap_mtx);
    if (addr < 0x04000010u || addr >= g_heap_cursor) { pthread_mutex_unlock(&g_heap_mtx); return; }
    uint32_t magic = mem_r32(cpu, addr - 12u);
    if (magic != HEAP_MAGIC_USED) { pthread_mutex_unlock(&g_heap_mtx); return; }
    uint32_t sz = mem_r32(cpu, addr - 16u);
    if (addr + sz == g_heap_cursor) {
        mem_w32(cpu, addr - 12u, HEAP_MAGIC_FREE);
        g_heap_cursor = addr - 16u;
        cpu->heap_cursor = g_heap_cursor;
        pthread_mutex_unlock(&g_heap_mtx);
        return;
    }
    int b = heap_bucket_for(sz);
    mem_w32(cpu, addr - 12u, HEAP_MAGIC_FREE);
    mem_w32(cpu, addr - 8u, g_free_buckets[b]);
    g_free_buckets[b] = addr;
    pthread_mutex_unlock(&g_heap_mtx);
}

uint32_t recomp_heap_size(const RecompCpu *cpu, uint32_t addr) {
    pthread_mutex_lock(&g_heap_mtx);
    uint32_t ret = 0;
    if (addr >= 0x04000010u && addr < g_heap_cursor && mem_r32(cpu, addr - 12u) == HEAP_MAGIC_USED) {
        ret = mem_r32(cpu, addr - 16u);
    }
    pthread_mutex_unlock(&g_heap_mtx);
    return ret;
}

void recomp_unimplemented(RecompCpu *cpu, uint32_t pc, const char *detail) {
    fprintf(stderr, "[recomp] UNIMPLEMENTED at 0x%08x: %s (eax=0x%08x esp=0x%08x)\n",
            pc, detail, cpu->eax, cpu->esp);
    cpu->halted = 1;
    cpu->exit_code = 1;
}

/* Track SCodeCompile loop types -> handle for 100% accurate native SCodeExecute */
typedef struct SCodeEntry {
    uint32_t handle;
    int      kind; /* 0=default/remap, 1=copy4, 2=fill4, 3=interp_h2, 4=interp_v2, 5=double_h2 */
} SCodeEntry;
#define MAX_SCODE_ENTRIES 64
static SCodeEntry g_scode_entries[MAX_SCODE_ENTRIES];
static uint32_t   g_scode_count = 0;

static int scode_classify(const char *loop) {
    if (!loop) return 0;
    if (strcmp(loop, "4 D=S") == 0) return 1;
    if (strcmp(loop, "4 D=A") == 0) return 2;
    if (strstr(loop, "W1=W2") && strstr(loop, "2 D=W")) return 3;
    if (strstr(loop, "W2=SC") && strstr(loop, "D=TW")) return 4;
    if (strstr(loop, "W2=W1") && strstr(loop, "2 D=W")) return 5;
    if (strstr(loop, "A=S B=D") && strstr(loop, "C4=TW")) return 6;
    if (strstr(loop, "A=D B=S") && strstr(loop, "C4=TW")) return 7;
    return 0;
}

static int scode_find_kind(uint32_t handle) {
    for (uint32_t i = 0; i < g_scode_count; ++i) {
        if (g_scode_entries[i].handle == handle) return g_scode_entries[i].kind;
    }
    return 0;
}

static int g_trace_calls = -1;
static __thread uint32_t g_call_ring[16];
static __thread uint32_t g_call_ring_pos = 0;

#ifdef __PS4__
/* Main TLS stays alive for the lifetime of the guest. A native worker
 * can fault before its own first guest dispatch, leaving its ring empty. */
static uint32_t *main_ring, *main_pos;
void recomp_register_main_ring(void) {
    main_pos = &g_call_ring_pos;
    __atomic_store_n(&main_ring, g_call_ring, __ATOMIC_RELEASE);
}
static RecompCpu *profile_cpu;
enum GapPhase { GP_UNKNOWN, GP_DISPATCH, GP_GUEST, GP_IMPORT, GP_COUNT };
static unsigned gap_phase;

static inline void mark_gap_phase(RecompCpu *cpu, enum GapPhase phase)
{
    if (__builtin_expect(__atomic_load_n(&profile_cpu, __ATOMIC_RELAXED) == cpu, 0))
        __atomic_store_n(&gap_phase, phase, __ATOMIC_RELAXED);
}

/* Capture guest values on the calling thread, before the scene list is modified. */
static __thread volatile struct {
    uint32_t fn, caller, list, base, size, capacity, index, result, returned, header_valid;
} scene_list_trace;
#endif

#if defined(__PS4__) || defined(SC2_TRACE_INFLATE)
static __thread volatile struct {
    uint32_t count, phase, esp, stream, state, bounds, result;
} inflate_trace;

static void call_lifted(RecompCpu *cpu, uint32_t addr, RecompLiftedFn fn) {
#ifdef __PS4__
    mark_gap_phase(cpu, GP_GUEST);
    if (addr == 0x00c80a80u || addr == 0x00cccd50u) {
        uint32_t list = cpu->ecx;
        scene_list_trace.fn = addr;
        scene_list_trace.list = list;
        scene_list_trace.caller = (uint64_t)cpu->esp + 4 <= cpu->mem_size ? mem_r32(cpu, cpu->esp) : 0;
        scene_list_trace.header_valid = list && (uint64_t)list + 12 <= cpu->mem_size;
        scene_list_trace.base = scene_list_trace.header_valid ? mem_r32(cpu, list) : 0;
        scene_list_trace.size = scene_list_trace.header_valid ? mem_r32(cpu, list + 4) : 0;
        scene_list_trace.capacity = scene_list_trace.header_valid ? mem_r32(cpu, list + 8) : 0;
        scene_list_trace.index = addr == 0x00c80a80u ? scene_list_trace.size : cpu->edx;
        scene_list_trace.result = scene_list_trace.returned = 0;
        fn(cpu, cpu->mem);
        scene_list_trace.result = cpu->eax;
        scene_list_trace.returned = 1;
        return;
    }
#endif
    if (addr != 0x009e0c10u) {
        fn(cpu, cpu->mem);
        return;
    }
    inflate_trace.phase = 1;
    inflate_trace.count++;
    inflate_trace.esp = cpu->esp;
    inflate_trace.stream = inflate_trace.state = inflate_trace.bounds = 0;
    inflate_trace.result = 0;
    if (cpu->esp >= 4 && (uint64_t)cpu->esp + 8 <= cpu->mem_size) {
        inflate_trace.bounds = 1;
        uint32_t stream = mem_r32(cpu, cpu->esp + 4);
        inflate_trace.stream = stream;
        if (stream && (uint64_t)stream + 0x34 <= cpu->mem_size) {
            inflate_trace.bounds |= 2;
            uint32_t state = mem_r32(cpu, stream + 0x1c);
            inflate_trace.state = state;
            if (state && (uint64_t)state + 0x70 <= cpu->mem_size)
                inflate_trace.bounds |= 4;
        }
    }
    inflate_trace.phase = 2;
    fn(cpu, cpu->mem);
    inflate_trace.result = cpu->eax;
    inflate_trace.phase = 3;
}
#else
#define call_lifted(cpu, addr, fn) (fn)((cpu), (cpu)->mem)
#endif

void recomp_dump_call_ring(void) {
    fprintf(stderr, "[recomp] recent calls:");
#ifdef __PS4__
    extern void ps4_trace(const char *msg);
    char buf[512];
    int pos = snprintf(buf, sizeof(buf), "[ring]");
#endif
    for (int i = 0; i < 16; ++i) {
        uint32_t a = g_call_ring[(g_call_ring_pos + i) & 15u];
        if (a >= RECOMP_IAT_TRAMPOLINE_BASE && a < RECOMP_IAT_TRAMPOLINE_BASE + g_import_count * 4u) {
            uint32_t idx = (a - RECOMP_IAT_TRAMPOLINE_BASE) / 4u;
            fprintf(stderr, " %s", g_imports[idx].name);
#ifdef __PS4__
            if (pos < (int)sizeof(buf) - 1) pos += snprintf(buf + pos, sizeof(buf) - (size_t)pos, " %s", g_imports[idx].name);
#endif
        } else {
            fprintf(stderr, " 0x%08x", a);
#ifdef __PS4__
            if (pos < (int)sizeof(buf) - 1) pos += snprintf(buf + pos, sizeof(buf) - (size_t)pos, " 0x%08x", a);
#endif
        }
    }
    fprintf(stderr, "\n");
#ifdef __PS4__
    ps4_trace(buf);
    uint32_t *ring = __atomic_load_n(&main_ring, __ATOMIC_ACQUIRE);
    if (ring && ring != g_call_ring) {
        uint32_t pos_main = __atomic_load_n(main_pos, __ATOMIC_RELAXED);
        pos = snprintf(buf, sizeof(buf), "[main-ring]");
        for (unsigned i = 0; i < 16; ++i)
            pos += snprintf(buf + pos, sizeof(buf) - pos, " %08x",
                            __atomic_load_n(&ring[(pos_main + i) & 15u], __ATOMIC_RELAXED));
        ps4_trace(buf);
    }
    if (scene_list_trace.fn) {
        snprintf(buf, sizeof(buf),
                 "[scene-list] fn=%08x caller=%08x list=%08x header_valid=%u base=%08x size=%u capacity=%u index=%u returned=%u result=%08x",
                 scene_list_trace.fn, scene_list_trace.caller, scene_list_trace.list, scene_list_trace.header_valid,
                 scene_list_trace.base, scene_list_trace.size, scene_list_trace.capacity, scene_list_trace.index,
                 scene_list_trace.returned, scene_list_trace.result);
        ps4_trace(buf);
    }
#endif
#if defined(__PS4__) || defined(SC2_TRACE_INFLATE)
    char reset[192];
    snprintf(reset, sizeof(reset),
             "[inflate-reset] calls=%u phase=%u esp=%08x stream=%08x state=%08x bounds=%x eax=%08x",
             inflate_trace.count, inflate_trace.phase, inflate_trace.esp, inflate_trace.stream,
             inflate_trace.state, inflate_trace.bounds, inflate_trace.result);
#ifdef __PS4__
    ps4_trace(reset);
#else
    fprintf(stderr, "%s\n", reset);
#endif
#endif
}

#ifndef __PS4__
#include <signal.h>
static void recomp_sigusr1(int sig) {
    (void)sig;
    recomp_dump_call_ring();
}
static void __attribute__((constructor)) recomp_install_sigusr1(void) {
    signal(SIGUSR1, recomp_sigusr1);
}
#endif

/* Lock-free 64-bit packed direct-mapped cache: low 32 bits = guest addr,
 * high 32 bits = signed offset from g_dispatch_fn_base. Single atomic load on x86-64,
 * zero second pointer chase into g_recomp_dispatch_table! */
static uint64_t dispatch_cache[16384];
static inline uint32_t dispatch_hash(uint32_t addr) {
    return ((addr >> 4) ^ (addr >> 14)) & 0x3FFFu;
}
static uintptr_t g_dispatch_fn_base = 0;

static inline void dispatch_cache_store(uint64_t *slot, uint32_t addr, RecompLiftedFn fn)
{
    uintptr_t base = __atomic_load_n(&g_dispatch_fn_base, __ATOMIC_ACQUIRE);
    if (__builtin_expect(!base, 0)) {
        uintptr_t expected = 0;
        if (__atomic_compare_exchange_n(&g_dispatch_fn_base, &expected, (uintptr_t)fn,
                                        0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            base = (uintptr_t)fn;
        else
            base = expected;
    }
    intptr_t rel = (intptr_t)((uintptr_t)fn - base);
    if (__builtin_expect(rel >= INT32_MIN && rel <= INT32_MAX, 1)) {
        uint64_t packed = (uint64_t)addr | ((uint64_t)(uint32_t)(int32_t)rel << 32);
        __atomic_store_n(slot, packed, __ATOMIC_RELEASE);
    }
}

/* Serialize SC2's internal dlmalloc (whose xchg spinlock was lifted non-atomically)
 * with a real recursive pthread mutex so worker threads can never corrupt the heap.
 * Wrapped as normal RecompLiftedFn entries so they hit dispatch_cache directly! */
static pthread_mutex_t g_dlm_mtx;
static pthread_mutex_t g_d3d9_com_mtx;
static int g_dlm_inited = 0;
volatile uint32_t g_mt_active_job = 0;
volatile int g_mt_worker_in = 0;
static RecompLiftedFn g_dlm_fn[5];
static const uint32_t g_dlm_addr[5] = {
    0x009b9f20u, 0x009ba140u, 0x009ba3d0u, 0x009ba8e0u, 0x009bab20u
};

static void dlm_init(void)
{
    if (__builtin_expect(g_dlm_inited, 1)) return;
    pthread_mutex_lock(&g_heap_mtx);
    if (!g_dlm_inited) {
        pthread_mutexattr_t a;
        pthread_mutexattr_init(&a);
        pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
        pthread_mutex_init(&g_dlm_mtx, &a);
        pthread_mutex_init(&g_d3d9_com_mtx, &a);
        pthread_mutexattr_destroy(&a);
        for (int k = 0; k < 5; ++k) {
            size_t lo = 0, hi = g_recomp_dispatch_count;
            while (lo < hi) {
                size_t mid = lo + ((hi - lo) >> 1);
                uint32_t ma = g_recomp_dispatch_table[mid].addr;
                if (ma == g_dlm_addr[k]) { g_dlm_fn[k] = g_recomp_dispatch_table[mid].fn; break; }
                if (ma < g_dlm_addr[k]) lo = mid + 1; else hi = mid;
            }
        }
        g_dlm_inited = 1;
    }
    pthread_mutex_unlock(&g_heap_mtx);
}

/* Native O(1) thread-safe segregated free-list allocator replacing SC2's lifted
 * 32-bit dlmalloc (0x009ba140/009ba3d0/009ba8e0/009bab20) in the WB_ONION guest arena.
 * Eliminates dlmalloc boot/teardown races AND speeds up every guest new/delete.
 * Header at [ptr-8..ptr-1]:
 *   ptr-8: 0xD1A00000 | bin_idx (in-use), 0xD1AF0000 (freed)
 *   ptr-4: chunk_size | 3u  (exact dlmalloc format for fn_009b9ef0 usable_size!) */
#define NATIVE_DLM_BINS 28
#define NATIVE_DLM_HUGE 0xFFu
#define NATIVE_DLM_MAGIC_LIVE 0xD1A00000u
#define NATIVE_DLM_MAGIC_FREE 0xD1AF0000u
static const uint32_t g_ndlm_chunk[NATIVE_DLM_BINS] = {
    16, 24, 32, 48, 64, 96, 128, 192,
    256, 384, 512, 768, 1024, 1536, 2048, 3072,
    4096, 6144, 8192, 12288, 16384, 24576, 32768, 49152,
    65536, 131072, 262144, 524288
};
static uint32_t g_ndlm_free[NATIVE_DLM_BINS];
static uint32_t g_ndlm_slab_cur = 0;
static uint32_t g_ndlm_slab_end = 0;

static inline int ndlm_bin_for(uint32_t req) {
    uint32_t need = req + 4u;
    for (int i = 0; i < NATIVE_DLM_BINS; ++i) {
        if (need <= g_ndlm_chunk[i]) return i;
    }
    return -1;
}

static uint32_t native_dlm_alloc(RecompCpu *cpu, uint32_t req) {
    if (req > 0x20000000u) return 0u;
    uint8_t *mem = cpu->mem;
    int bin = ndlm_bin_for(req);
    pthread_mutex_lock(&g_dlm_mtx);
    if (bin >= 0) {
        uint32_t ptr = g_ndlm_free[bin];
        if (ptr >= 0x04000010u && ptr < cpu->mem_size - 16u) {
            uint32_t next;
            memcpy(&next, mem + ptr - 12u, 4);
            g_ndlm_free[bin] = (next >= 0x04000010u && next < cpu->mem_size - 16u) ? next : 0u;
            uint32_t tag = NATIVE_DLM_MAGIC_LIVE | (uint32_t)bin;
            memcpy(mem + ptr - 16u, &tag, 4);
            pthread_mutex_unlock(&g_dlm_mtx);
            return ptr;
        }
        g_ndlm_free[bin] = 0u;
        uint32_t csz = g_ndlm_chunk[bin];
        uint32_t stride = (csz + 16u + 15u) & ~15u; /* 16-byte aligned */
        if (g_ndlm_slab_cur + stride > g_ndlm_slab_end) {
            uint32_t slab_sz = 2u * 1024u * 1024u;
            uint32_t slab = recomp_heap_alloc(cpu, slab_sz, 0);
            if (!slab) { pthread_mutex_unlock(&g_dlm_mtx); return 0u; }
            slab = (slab + 15u) & ~15u;
            g_ndlm_slab_cur = slab;
            g_ndlm_slab_end = slab + slab_sz - 16u;
        }
        uint32_t base = g_ndlm_slab_cur;
        g_ndlm_slab_cur += stride;
        ptr = base + 16u;
        uint32_t hdr4[4] = { NATIVE_DLM_MAGIC_LIVE | (uint32_t)bin, 0u, 0u, csz | 3u };
        memcpy(mem + base, hdr4, 16);
        pthread_mutex_unlock(&g_dlm_mtx);
        return ptr;
    }
    /* Round huge blocks (>512 KB) to power-of-2 (up to 64 MB) so growing buffers
     * hit realloc_in_place in O(1) and freed huge blocks are immediately reusable
     * in g_free_buckets instead of causing O(N^2) arena exhaustion on heavy maps! */
    uint32_t csz = (req + 15u) & ~7u;
    if (csz <= (64u * 1024u * 1024u)) {
        uint32_t p2 = 1u << (32 - __builtin_clz(csz - 1u));
        csz = p2;
    }
    uint32_t base = recomp_heap_alloc(cpu, csz + 16u, 0);
    if (!base) { pthread_mutex_unlock(&g_dlm_mtx); return 0u; }
    uint32_t ptr = base + 16u;
    uint32_t hdr4[4] = { NATIVE_DLM_MAGIC_LIVE | NATIVE_DLM_HUGE, 0u, 0u, csz | 3u };
    memcpy(mem + base, hdr4, 16);
    pthread_mutex_unlock(&g_dlm_mtx);
    return ptr;
}

static void native_dlm_free(RecompCpu *cpu, uint32_t ptr) {
    if (ptr < 0x04000010u || ptr >= cpu->mem_size) return;
    uint8_t *mem = cpu->mem;
    pthread_mutex_lock(&g_dlm_mtx);
    uint32_t tag;
    memcpy(&tag, mem + ptr - 16u, 4);
    if ((tag & 0xFFFFFF00u) != NATIVE_DLM_MAGIC_LIVE) {
        pthread_mutex_unlock(&g_dlm_mtx);
        return;
    }
    uint32_t ftag = NATIVE_DLM_MAGIC_FREE;
    memcpy(mem + ptr - 16u, &ftag, 4);
    uint32_t bin = tag & 0xFFu;
    if (bin < NATIVE_DLM_BINS) {
        uint32_t head = g_ndlm_free[bin];
        memcpy(mem + ptr - 12u, &head, 4);
        g_ndlm_free[bin] = ptr;
        pthread_mutex_unlock(&g_dlm_mtx);
        return;
    }
    pthread_mutex_unlock(&g_dlm_mtx);
    recomp_heap_free(cpu, ptr - 16u);
}

static uint32_t native_dlm_realloc(RecompCpu *cpu, uint32_t ptr, uint32_t new_sz, uint32_t allow_move) {
    if (!ptr) return allow_move ? native_dlm_alloc(cpu, new_sz) : 0u;
    if (ptr < 0x04000010u || ptr >= cpu->mem_size) return allow_move ? native_dlm_alloc(cpu, new_sz) : 0u;
    uint8_t *mem = cpu->mem;
    uint32_t tag, hdr;
    memcpy(&tag, mem + ptr - 16u, 4);
    memcpy(&hdr, mem + ptr - 4u, 4);
    uint32_t old_usable = ((tag & 0xFFFFFF00u) == NATIVE_DLM_MAGIC_LIVE) ? ((hdr & ~7u) - 4u) : 0u;
    if (old_usable && new_sz <= old_usable) return ptr;
    if (!allow_move) return 0u; /* realloc_in_place: cannot grow in place, keep ptr live! */
    /* Geometric over-allocation for growing large buffers (avoids O(N^2) arena blowup on +1KB realloc loops!) */
    uint32_t alloc_sz = new_sz;
    if (old_usable >= 4096u && new_sz < old_usable * 2u && old_usable <= 256u * 1024u * 1024u) {
        alloc_sz = old_usable * 2u;
    }
    uint32_t nptr = native_dlm_alloc(cpu, alloc_sz);
    if (nptr && old_usable) {
        uint32_t cp = old_usable < new_sz ? old_usable : new_sz;
        memcpy(mem + nptr, mem + ptr, cp);
    }
    if (nptr) native_dlm_free(cpu, ptr);
    return nptr;
}

static void dlm_wrap_0(RecompCpu *restrict cpu, uint8_t *restrict _mem) {
    pthread_mutex_lock(&g_dlm_mtx);
    g_dlm_fn[0](cpu, _mem);
    pthread_mutex_unlock(&g_dlm_mtx);
}
static void dlm_wrap_1(RecompCpu *restrict cpu, uint8_t *restrict _mem) {
    (void)_mem;
    cpu->eax = native_dlm_alloc(cpu, cpu->edx);
    cpu->esp += 4u;
}
static void dlm_wrap_2(RecompCpu *restrict cpu, uint8_t *restrict _mem) {
    (void)_mem;
    native_dlm_free(cpu, cpu->edx);
    cpu->esp += 4u;
}
static void dlm_wrap_3(RecompCpu *restrict cpu, uint8_t *restrict _mem) {
    (void)_mem;
    uint32_t ptr = mem_r32(cpu, cpu->esp + 8u);
    uint32_t nsz = mem_r32(cpu, cpu->esp + 12u);
    uint32_t flg = mem_r32(cpu, cpu->esp + 16u);
    cpu->eax = native_dlm_realloc(cpu, ptr, nsz, flg);
    cpu->esp += 20u;
}
static void dlm_wrap_4(RecompCpu *restrict cpu, uint8_t *restrict _mem) {
    (void)_mem;
    uint32_t ptr = cpu->edx;
    uint32_t nsz = mem_r32(cpu, cpu->esp + 4u);
    uint32_t flg = mem_r32(cpu, cpu->esp + 8u);
    cpu->eax = native_dlm_realloc(cpu, ptr, nsz, flg);
    cpu->esp += 12u;
}
static const RecompLiftedFn g_dlm_wraps[5] = {
    dlm_wrap_0, dlm_wrap_1, dlm_wrap_2, dlm_wrap_3, dlm_wrap_4
};

static __attribute__((noinline)) void dispatch_uncached(RecompCpu *cpu, uint32_t addr,
                                                       uint64_t *slot)
{
    /* SC2.exe MSVC8 pre_c_init (CLR managed-PE check -> returns 0 for native PE) */
    if (addr == 0x010412d1u) {
        cpu->eax = 0u;
        cpu->esp += 4u;
        return;
    }

    /* Win32 IAT trampoline */
    if (addr >= RECOMP_IAT_TRAMPOLINE_BASE && addr < RECOMP_COM_TRAMPOLINE_BASE) {
        uint32_t idx = (addr - RECOMP_IAT_TRAMPOLINE_BASE) >> 2;
#ifdef __PS4__
        mark_gap_phase(cpu, GP_IMPORT);
#endif
        recomp_win32_dispatch(cpu, idx);
        return;
    }

    /* Dummy Battle.net COM object vtable (0xF20F0000..0xF20F0100) for offline mode */
    if (addr >= 0xF20F0000u && addr < 0xF20F0100u) {
        uint32_t slot = (addr - 0xF20F0000u) >> 2;
        if (slot == 0u || slot == 2u) {
            cpu->eax = 0u;
            cpu->esp += 16u; /* ret + 3 stack args */
            return;
        }
        if (slot == 3u) {
            /* GetProperty(out_var, name, nargs, def_var) -> return out_var (type=0) */
            uint32_t out_var = mem_r32(cpu, cpu->esp + 4u);
            if (out_var && out_var + 16u <= cpu->mem_size) memset(cpu->mem + out_var, 0, 16u);
            cpu->eax = out_var;
            cpu->esp += 20u; /* ret + 4 stack args (thiscall) */
            return;
        }
        if (slot == 5u) {
            cpu->eax = 0u;
            cpu->esp += 16u; /* ret + 3 stack args (fn_00bc2000 tail-call from fn_00bc5800) */
            return;
        }
        {
            static uint32_t s_unhandled_log = 0;
            if (s_unhandled_log++ < 32u) {
                char _bmsg[128];
                snprintf(_bmsg, sizeof(_bmsg), "[bnet-dummy] unhandled slot=%u (off=0x%x) ret=0x%08x",
                         slot, slot * 4u, mem_r32(cpu, cpu->esp));
#ifdef __PS4__
                extern void ps4_trace(const char *msg);
                ps4_trace(_bmsg);
#else
                fprintf(stderr, "%s\n", _bmsg);
#endif
            }
        }
        cpu->eax = 0u;
        cpu->esp += 4u;
        return;
    }

    /* EutherSphere INetSession lockstep vtable trampoline (0xF20F0200..0xF20F0280) */
    if (addr >= 0xF20F0200u && addr < 0xF20F0280u) {
        extern void sc2_es_netsession_dispatch(RecompCpu *cpu, uint32_t slot);
        sc2_es_netsession_dispatch(cpu, (addr - 0xF20F0200u) >> 2);
        return;
    }

    /* COM vtable trampoline (SC2 D3D9 COM objects live in 0xF2000000..0xF2100000) */
    if (addr >= 0xF2000000u && addr < 0xF2100000u) {
        extern void sc2_set_active_cpu(RecompCpu *cpu);
        extern int  sc2_com_call(RecompCpu *cpu, uint32_t va);
        extern __thread uint32_t g_recomp_tid_override;
        if (__builtin_expect(g_recomp_tid_override == 0u, 1)) {
            /* Main Thread fast path: proven 0 off-main D3D9 calls across 5,000+ MT frames. */
            sc2_set_active_cpu(cpu);
            if (sc2_com_call(cpu, addr)) return;
        } else {
            dlm_init();
            pthread_mutex_lock(&g_d3d9_com_mtx);
            sc2_set_active_cpu(cpu);
            int handled = sc2_com_call(cpu, addr);
            pthread_mutex_unlock(&g_d3d9_com_mtx);
            if (handled) return;
        }
    }
    if (addr >= RECOMP_COM_TRAMPOLINE_BASE && addr < RECOMP_RETURN_SENTINEL) {
        uint32_t idx = (addr - RECOMP_COM_TRAMPOLINE_BASE) >> 2;
        recomp_com_dispatch(cpu, idx);
        return;
    }

    /* Offline mode: Battle.net.dll is absent from the 2010 retail DVD, so skip the
     * Battle.net client/patch-check subsystem init (0x00803040) so SC2 boots straight into rendering. */
    if (addr == 0x00803040u) {
        fprintf(stderr, "[sc2] Offline bypass: Battle.net subsystem init 0x00803040 -> real EventDispatcher + dummy client\n");
        uint32_t vtbl = recomp_heap_alloc(cpu, 256u, 1);
        for (uint32_t s = 0; s < 64u; ++s) mem_w32(cpu, vtbl + s * 4u, 0xF20F0000u + s * 4u);
        uint32_t client_obj = recomp_heap_alloc(cpu, 256u, 1);
        mem_w32(cpu, client_obj, vtbl);
        mem_w32(cpu, 0x01b9d4a0u, client_obj);
        /* Construct the real SC2 Battle.net EventDispatcher (0x100 bytes via 0x00bc3ba0) */
        uint32_t disp_obj = recomp_heap_alloc(cpu, 0x100u, 1);
        uint32_t saved_ecx = cpu->ecx;
        cpu->ecx = disp_obj;
        push32(cpu, RECOMP_RETURN_SENTINEL);
        recomp_call(cpu, 0x00bc3ba0u);
        cpu->ecx = saved_ecx;
        mem_w32(cpu, disp_obj + 0xf4u, client_obj);
        mem_w32(cpu, disp_obj + 0xf8u, client_obj);
        mem_w32(cpu, 0x01b9d49cu, disp_obj);
        cpu->eax = 0u;
        cpu->esp += 4u;
        return;
    }
    if (addr == 0x00bc3130u) {
        /* Pump EutherSphere cross-play relay & hook INetSession when online (0ms when offline). */
        {
            extern void sc2_es_pump(void);
            extern void sc2_es_maybe_hook_netsession(RecompCpu *cpu);
            sc2_es_pump();
            sc2_es_maybe_hook_netsession(cpu);
        }
        /* Per-frame Battle.net EventDispatcher::Pump hook.
         * Without Battle.net.dll, normal start (no -run) plays ScreenMovie and then lands
         * on ScreenBackground (0x01) with no foreground UI. Detect that state and open
         * SC2's built-in ScreenSingle (index 1: Campaign / Skirmish / Challenges / Load). */
        uint32_t glue = mem_r32(cpu, 0x019322a0u);
        if (glue >= 0x10000u && glue + 0x2d0u <= cpu->mem_size) {
            uint32_t gflags = mem_r32(cpu, glue + 472u);
            uint32_t active_mask = mem_r32(cpu, glue + 476u);
            uint32_t cur_screen = mem_r32(cpu, glue + 704u);
            static uint32_t s_last_glue_sig = 0xFFFFFFFFu;
            static uint32_t s_glue_logs = 0u;
            uint32_t sig = ((gflags & 0xFu) << 16) | ((active_mask & 0xFFu) << 8) | (cur_screen & 0xFFu);
            if (sig != s_last_glue_sig) {
                s_last_glue_sig = sig;
                if (s_glue_logs++ < 32u) {
                    char _gmsg[128];
                    snprintf(_gmsg, sizeof(_gmsg),
                             "[bnet-offline] GlueUI state flags=0x%x active_mask=0x%x cur_screen=%u",
                             gflags, active_mask, cur_screen);
#ifdef __PS4__
                    extern void ps4_trace(const char *msg);
                    ps4_trace(_gmsg);
#else
                    fprintf(stderr, "%s\n", _gmsg);
#endif
                }
            }
            if ((gflags & 0x1u) != 0u && active_mask == 0x01u && cur_screen != 1u) {
#ifdef __PS4__
                extern void ps4_trace(const char *msg);
                ps4_trace("[bnet-offline] Opening native ScreenSingle (Campaign / Skirmish / Challenges)");
#else
                fprintf(stderr, "[bnet-offline] Opening native ScreenSingle (Campaign / Skirmish / Challenges)\n");
#endif
                uint32_t saved_ecx = cpu->ecx;
                cpu->ecx = glue;
                push32(cpu, 1u);
                push32(cpu, RECOMP_RETURN_SENTINEL);
                recomp_call(cpu, 0x00b0a040u);
                cpu->ecx = saved_ecx;
            }
        }
        cpu->eax = 0u;
        cpu->esp += 4u;
        return;
    }
    if (addr == 0x00c7fa20u) {
        slot = NULL; /* Validate arguments on every call, even after a successful lookup. */
        uint32_t arg_edi = (cpu->esp + 4u <= cpu->mem_size - 4u) ? mem_r32(cpu, cpu->esp + 4u) : 0u;
        int bad = (cpu->ecx < 0x10000u || cpu->ecx >= cpu->mem_size - 0x400u);
        if (!bad && arg_edi) {
            if (arg_edi < 0x10000u || arg_edi >= cpu->mem_size - 0x40u) {
                bad = 1;
            } else {
                uint32_t tbl1 = mem_r32(cpu, cpu->ecx + 0x334u);
                uint32_t tbl2 = mem_r32(cpu, cpu->ecx + 0x344u);
                uint32_t idx1 = mem_r32(cpu, arg_edi);
                uint32_t idx2 = mem_r32(cpu, arg_edi + 4u);
                uint32_t arr  = mem_r32(cpu, arg_edi + 0x0cu);
                int32_t  cnt  = (int32_t)mem_r32(cpu, arg_edi + 0x10u);
                if (idx1 != 0xFFFFFFFFu && (tbl1 < 0x10000u || (uint64_t)tbl1 + (uint64_t)idx1 * 4u + 4u > cpu->mem_size)) bad = 1;
                if (idx2 != 0xFFFFFFFFu && (tbl2 < 0x10000u || (uint64_t)tbl2 + (uint64_t)idx2 * 4u + 4u > cpu->mem_size)) bad = 1;
                if (cnt > 0 && (arr < 0x10000u || (uint64_t)arr + (uint64_t)cnt * 4u > cpu->mem_size)) bad = 1;
            }
        }
        if (bad) {
            cpu->esp += 8u; /* stdcall(1) */
            return;
        }
    }

    if (addr == 0x00a162c0u) {
        /* CGameSession::IsLocalSinglePlayer() — return 0 during active EutherSphere lockstep
         * so CGameSession routes every Move/Attack/Build order through INetSession::vtable[22]! */
        slot = NULL;
        extern int sc2_es_is_lockstep_active(void) __attribute__((weak));
        if (sc2_es_is_lockstep_active && sc2_es_is_lockstep_active()) {
            cpu->eax = 0u;
            cpu->esp += 4u;
            return;
        }
    }
    if (addr == 0x00b17df0u) {
        /* Launch-from-args lobby setup: inject EutherSphere 1v1 Skirmish Races, P2 slot & Speed */
        extern void sc2_es_prepare_skirmish_launch(struct RecompCpu *cpu) __attribute__((weak));
        if (sc2_es_prepare_skirmish_launch) sc2_es_prepare_skirmish_launch(cpu);
    }
    /* Right before StartGame(lobby) at 0x00b18329 inside fn_00b17df0: finalize 2x HUMAN + Teams! */
    if (cpu->esp >= 0x10000u && cpu->esp + 8u <= cpu->mem_size &&
        mem_r32(cpu, cpu->esp) == 0x00b18329u) {
        extern void sc2_es_finalize_skirmish_lobby(struct RecompCpu *cpu, uint32_t lobby_va) __attribute__((weak));
        if (sc2_es_finalize_skirmish_lobby) {
            uint32_t lobby_va = mem_r32(cpu, cpu->esp + 4u);
            sc2_es_finalize_skirmish_lobby(cpu, lobby_va);
        }
    }
    if (addr == 0x00b171c0u) {
        /* Offline license check (BattlenetAPI_LoadOfflineLicenses): return 1 (licensed) */
        cpu->eax = 1u;
        cpu->esp += 4u;
        return;
    }

/* Serialize SC2's internal dlmalloc (whose xchg spinlock was lifted non-atomically)
     * with a real recursive pthread mutex so worker threads can never corrupt the heap. */
    if (addr == 0x009b9f20u || addr == 0x009ba140u || addr == 0x009ba3d0u ||
        addr == 0x009ba8e0u || addr == 0x009bab20u) {
        dlm_init();
        int idx = (addr == 0x009b9f20u) ? 0 :
                  (addr == 0x009ba140u) ? 1 :
                  (addr == 0x009ba3d0u) ? 2 :
                  (addr == 0x009ba8e0u) ? 3 : 4;
        if (g_dlm_fn[idx]) {
            if (slot) dispatch_cache_store(slot, addr, g_dlm_wraps[idx]);
#ifdef __PS4__
            mark_gap_phase(cpu, GP_GUEST);
#endif
            g_dlm_wraps[idx](cpu, cpu->mem);
            return;
        }
    }

    /* Binary search in generated dispatch table */
    size_t lo = 0, hi = g_recomp_dispatch_count;
    while (lo < hi) {
        size_t mid = lo + ((hi - lo) >> 1);
        uint32_t mid_addr = g_recomp_dispatch_table[mid].addr;
        if (mid_addr == addr) {
            const RecompDispatchEntry *entry = &g_recomp_dispatch_table[mid];
            if (slot) dispatch_cache_store(slot, addr, entry->fn);
            call_lifted(cpu, addr, entry->fn);
            return;
        }
        if (mid_addr < addr) lo = mid + 1;
        else hi = mid;
    }

    if (sc2_reject_invalid_callback(cpu, addr)) {
#ifdef __PS4__
        static unsigned reported;
        unsigned bit = 1u << cpu->ecx;
        if (!(__atomic_fetch_or(&reported, bit, __ATOMIC_RELAXED) & bit)) {
            char msg[160];
            snprintf(msg, sizeof(msg), "[alpha5d] callback rejected ret=00ee1a0c receiver=%u target=1 owner=%08x role=%s",
                     cpu->ecx, cpu->esi, ps4_thread_role ? ps4_thread_role : "external");
            ps4_fault(msg);
        }
#endif
        return;
    }

    fprintf(stderr, "[recomp] UNKNOWN CALL TARGET 0x%08x (esp=0x%08x, ret=0x%08x, eax=%08x ecx=%08x edx=%08x ebx=%08x esi=%08x edi=%08x ebp=%08x) recent:",
            addr, cpu->esp, mem_r32(cpu, cpu->esp),
            cpu->eax, cpu->ecx, cpu->edx, cpu->ebx, cpu->esi, cpu->edi, cpu->ebp);
    for (uint32_t k = 8; k > 0; --k) {
        fprintf(stderr, " 0x%08x", g_call_ring[(g_call_ring_pos - k) & 15u]);
    }
    fprintf(stderr, "\n");
#ifdef __PS4__
    {
        extern uint32_t recomp_cur_tid(void);
        char um[256];
        snprintf(um, sizeof(um), "[UNKNOWN-TARGET] tid=%u target=0x%08x esp=0x%08x ret=0x%08x eax=%08x ecx=%08x esi=%08x ebp=%08x role=%s",
                 recomp_cur_tid(), addr, cpu->esp,
                 (cpu->esp <= cpu->mem_size - 4u) ? mem_r32(cpu, cpu->esp) : 0u,
                 cpu->eax, cpu->ecx, cpu->esi, cpu->ebp,
                 ps4_thread_role ? ps4_thread_role : "external");
        ps4_fatal(um);
        recomp_dump_call_ring();
    }
#endif
    cpu->exit_code = 2;
    recomp_halt(cpu);
}

#ifdef __PS4__
static void dispatch_call(RecompCpu *cpu, uint32_t addr)
#else
__attribute__((noinline)) void recomp_call(RecompCpu *cpu, uint32_t addr)
#endif
{
    if (cpu->halted) return;
    if (cpu->esp < 0x01000000u) {
        fprintf(stderr, "[recomp] BAD ESP 0x%08x (ebp=0x%08x ret=0x%08x) entering 0x%08x (call #%llu)\n",
                cpu->esp, cpu->ebp, mem_r32(cpu, cpu->esp), addr, (unsigned long long)cpu->call_count);
#ifdef __PS4__
        {
            extern uint32_t recomp_cur_tid(void);
            char bm[200];
            snprintf(bm, sizeof(bm), "[BAD-ESP] tid=%u esp=0x%08x ebp=0x%08x target=0x%08x",
                     recomp_cur_tid(), cpu->esp, cpu->ebp, addr);
            ps4_fatal(bm);
        }
#endif
        recomp_dump_call_ring();
        recomp_halt(cpu);
        return;
    }
    if (g_trace_calls < 0) g_trace_calls = getenv("RECOMP_TRACE") != NULL;
    cpu->call_count++;
#ifdef __PS4__
    if ((cpu->call_count & 1023u) == 0u ||
        (addr >= RECOMP_IAT_TRAMPOLINE_BASE && addr < RECOMP_COM_TRAMPOLINE_BASE)) {
        sc2_worker_checkpoint();
    }
#endif
#ifdef __PS4__
    uint32_t ring_pos = __atomic_load_n(&g_call_ring_pos, __ATOMIC_RELAXED);
    __atomic_store_n(&g_call_ring[ring_pos & 15u], addr, __ATOMIC_RELAXED);
    __atomic_store_n(&g_call_ring_pos, ring_pos + 1, __ATOMIC_RELAXED);
#else
    g_call_ring[g_call_ring_pos++ & 15u] = addr;
#endif
    if ((cpu->call_count & 0x3FFFFFu) == 0u && getenv("SC2_HEARTBEAT")) {
        fprintf(stderr, "[HB %llu] ", (unsigned long long)cpu->call_count);
        recomp_dump_call_ring();
    }
    if (g_trace_calls) {
        fprintf(stderr, "[call #%llu] 0x%08x (esp=0x%08x, ret=0x%08x)\n",
                (unsigned long long)cpu->call_count, addr, cpu->esp,
                cpu->esp < cpu->mem_size - 4u ? mem_r32(cpu, cpu->esp) : 0u);
    }

    uint64_t *slot = NULL;
    if (addr < RECOMP_IAT_TRAMPOLINE_BASE) {
        slot = &dispatch_cache[dispatch_hash(addr)];
        uint64_t packed = __atomic_load_n(slot, __ATOMIC_RELAXED);
        if ((uint32_t)packed == addr && packed) {
            RecompLiftedFn fn = (RecompLiftedFn)(g_dispatch_fn_base + (intptr_t)(int32_t)(packed >> 32));
            call_lifted(cpu, addr, fn);
            return;
        }
    } else if (addr < RECOMP_COM_TRAMPOLINE_BASE) {
        uint32_t idx = (addr - RECOMP_IAT_TRAMPOLINE_BASE) >> 2;
#ifdef __PS4__
        mark_gap_phase(cpu, GP_IMPORT);
#endif
        recomp_win32_dispatch(cpu, idx);
        return;
    } else if (__builtin_expect(addr >= 0xF2000000u && addr < 0xF20F0000u, 1)) {
        extern __thread uint32_t g_recomp_tid_override;
        if (__builtin_expect(g_recomp_tid_override == 0u, 1)) {
            extern int sc2_com_call(RecompCpu *cpu, uint32_t va);
            if (sc2_com_call(cpu, addr)) return;
        }
    }
    dispatch_uncached(cpu, addr, slot);
}

#ifdef __PS4__
#include <orbis/libkernel.h>


extern void ps4_trace(const char *msg);

/* Publish caller and callee as a single sample on the 64-bit PS4 host. */
static uint64_t profile_pair;
extern uint32_t sc2_frames_presentees(void);

typedef struct {
    uint32_t addr, hits;
} GuestSamples;

/* Only the presenting guest writes these ranges. Publish completed pairs so
 * samples from a start followed by a different COM caller cannot leak in. */
enum { GAP_RANGE_CAP = 4096 };
__thread Sc2QueryTiming *sc2_query_timing;
typedef struct {
    uint64_t wall, cpu, requested_ms;
    unsigned calls, clocked;
    Sc2QueryTiming query;
} GapCost;
enum { GAP_FMOD, GAP_SLEEP, GAP_IS_PLAYING, GAP_COST_COUNT };
static struct { uint64_t start, end; int64_t cpu_us; GapCost cost[GAP_COST_COUNT]; } gap_ranges[GAP_RANGE_CAP];
static GapCost pending_cost[GAP_COST_COUNT];
static unsigned gap_count, gap_depth;
static uint64_t gap_start, gap_start_calls;
static int64_t gap_start_cpu;
static int64_t gap_cpu_us(void);

int sc2_gap_com_enter(RecompCpu *cpu, uint32_t ret)
{
    if (__atomic_load_n(&profile_cpu, __ATOMIC_RELAXED) != cpu) return 0;
    if (gap_depth++ == 0 && gap_start) {
        if (ret == SC2_GAP_END_RET && cpu->call_count - gap_start_calls >= SC2_BUSY_GAP_CALLS) {
            unsigned n = __atomic_load_n(&gap_count, __ATOMIC_RELAXED);
            if (n < GAP_RANGE_CAP) {
                gap_ranges[n].start = gap_start;
                gap_ranges[n].end = sceKernelGetProcessTime();
                int64_t cpu_end = gap_cpu_us();
                gap_ranges[n].cpu_us = gap_start_cpu >= 0 && cpu_end >= gap_start_cpu ? cpu_end - gap_start_cpu : -1;
                memcpy(gap_ranges[n].cost, pending_cost, sizeof pending_cost);
                __atomic_store_n(&gap_count, n + 1, __ATOMIC_RELEASE);
            }
        }
        gap_start = 0;
    }
    return 1;
}

void sc2_gap_com_leave(RecompCpu *cpu, uint32_t ret)
{
    if (--gap_depth == 0 && ret == SC2_GAP_START_RET) {
        gap_start_calls = cpu->call_count;
        memset(pending_cost, 0, sizeof pending_cost);
        gap_start_cpu = gap_cpu_us();
        gap_start = sceKernelGetProcessTime();
    }
}

/* Read the presenting thread's own CPU clock, including guest callbacks. */
static int64_t gap_cpu_us(void)
{
    static clockid_t clock;
    static int ready;
    struct timespec ts;
    if (!ready) ready = scePthreadGetcpuclockid(scePthreadSelf(), &clock) ? -1 : 1;
    if (ready < 0 || clock_gettime(clock, &ts)) return -1;
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static void profile_import(RecompCpu *cpu, uint32_t addr)
{
    const char *name = recomp_import_name((addr - RECOMP_IAT_TRAMPOLINE_BASE) >> 2);
    unsigned kind;
    if (!strcmp(name, "Sleep")) kind = GAP_SLEEP;
    else if (!strcmp(name, "?update@System@FMOD@@QAG?AW4FMOD_RESULT@@H@Z")) kind = GAP_FMOD;
    else if (!strcmp(name, "?isPlaying@Channel@FMOD@@QAG?AW4FMOD_RESULT@@PA_N@Z")) kind = GAP_IS_PLAYING;
    else { dispatch_call(cpu, addr); return; }

    uint64_t window = gap_start;
    uint32_t requested = kind == GAP_SLEEP ? mem_r32(cpu, cpu->esp + 4) : 0;
    int64_t cpu_start = gap_cpu_us();
    uint64_t start = sceKernelGetProcessTime();
    Sc2QueryTiming query = { .import_start = start };
    Sc2QueryTiming *previous = sc2_query_timing;
    sc2_query_timing = kind == GAP_IS_PLAYING ? &query : NULL;
    dispatch_call(cpu, addr);
    sc2_query_timing = previous;
    uint64_t wall = sceKernelGetProcessTime() - start;
    int64_t cpu_end = gap_cpu_us();
    if (gap_start == window) {
        GapCost *cost = &pending_cost[kind];
        ++cost->calls;
        cost->requested_ms += requested;
        cost->query.entries += query.entries;
        cost->query.before_gate += query.before_gate;
        cost->query.lock_us += query.lock_us;
        cost->query.condition_us += query.condition_us;
        cost->wall += wall;
        if (cpu_start >= 0 && cpu_end >= cpu_start) {
            cost->cpu += cpu_end - cpu_start;
            ++cost->clocked;
        }
    }
}

static __attribute__((noinline)) void recomp_call_slow(RecompCpu *cpu, uint32_t addr)
{
    if (__builtin_expect(__atomic_load_n(&profile_cpu, __ATOMIC_RELAXED) == cpu, 0)) {
        unsigned parent_phase = __atomic_load_n(&gap_phase, __ATOMIC_RELAXED);
        __atomic_store_n(&gap_phase, GP_DISPATCH, __ATOMIC_RELAXED);
        uint64_t parent = __atomic_load_n(&profile_pair, __ATOMIC_RELAXED);
        __atomic_store_n(&profile_pair, (parent << 32) | addr, __ATOMIC_RELAXED);
        if (gap_start && addr >= RECOMP_IAT_TRAMPOLINE_BASE && addr < RECOMP_COM_TRAMPOLINE_BASE)
            profile_import(cpu, addr);
        else
            dispatch_call(cpu, addr);
        __atomic_store_n(&profile_pair, parent, __ATOMIC_RELAXED);
        __atomic_store_n(&gap_phase, parent_phase, __ATOMIC_RELAXED);
        return;
    }
    if (addr >= RECOMP_IAT_TRAMPOLINE_BASE) {
        if (__builtin_expect(addr >= 0xF2000000u && addr < 0xF20F0000u, 1)) {
            extern int sc2_com_call(RecompCpu *cpu, uint32_t va);
            if (sc2_com_call(cpu, addr)) return;
        }
        if (addr < RECOMP_COM_TRAMPOLINE_BASE) {
            sc2_worker_checkpoint();
            recomp_win32_dispatch(cpu, (addr - RECOMP_IAT_TRAMPOLINE_BASE) >> 2);
            return;
        }
    }
    dispatch_call(cpu, addr);
}

__attribute__((noinline)) void recomp_call(RecompCpu *cpu, uint32_t addr)
{
    /* Zero-frame tail-call fast path for cached indirect guest calls, COM, and Win32/CRT IAT. */
    if (__builtin_expect(__atomic_load_n(&profile_cpu, __ATOMIC_RELAXED) != cpu, 1)) {
        if (__builtin_expect(addr < RECOMP_IAT_TRAMPOLINE_BASE && addr != 0u, 1)) {
            uint64_t packed = __atomic_load_n(
                &dispatch_cache[dispatch_hash(addr)], __ATOMIC_RELAXED);
            if (__builtin_expect((uint32_t)packed == addr, 1)) {
                RecompLiftedFn fn = (RecompLiftedFn)(g_dispatch_fn_base + (intptr_t)(int32_t)(packed >> 32));
                fn(cpu, cpu->mem);
                return;
            }
        } else if (addr >= RECOMP_COM_TRAMPOLINE_BASE && addr < 0xF20F0000u) {
            extern int sc2_com_call(RecompCpu *cpu, uint32_t va);
            if (__builtin_expect(sc2_com_call(cpu, addr), 1)) return;
        } else if (addr >= RECOMP_IAT_TRAMPOLINE_BASE && addr < RECOMP_COM_TRAMPOLINE_BASE) {
            recomp_win32_dispatch(cpu, (addr - RECOMP_IAT_TRAMPOLINE_BASE) >> 2);
            return;
        }
    }
    recomp_call_slow(cpu, addr);
}

static int sample_address_order(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}

static int sample_hit_order(const void *a, const void *b)
{
    const GuestSamples *x = a, *y = b;
    return (int)y->hits - (int)x->hits;
}

static void report_gap_samples(uint32_t *addresses, const uint64_t *times,
                               const uint8_t *phases, unsigned samples, GuestSamples *groups)
{
    unsigned ranges = __atomic_load_n(&gap_count, __ATOMIC_ACQUIRE);
    unsigned phase_hits[GP_COUNT] = {0};
    unsigned range = 0, matched = 0, used = 0;
    for (unsigned i = 0; i < samples && range < ranges; ++i) {
        while (range < ranges && times[i] >= gap_ranges[range].end) ++range;
        if (range < ranges && times[i] >= gap_ranges[range].start) {
            ++phase_hits[phases[i]];
            addresses[matched++] = addresses[i];
        }
    }
    qsort(addresses, matched, sizeof *addresses, sample_address_order);
    for (unsigned i = 0; i < matched; ) {
        unsigned first = i++;
        while (i < matched && addresses[i] == addresses[first]) ++i;
        groups[used++] = (GuestSamples){addresses[first], i - first};
    }
    qsort(groups, used, sizeof *groups, sample_hit_order);
    char line[160];
    snprintf(line, sizeof line, "[gap-profile] windows=%u capacity=%u samples=%u total=%u",
             ranges, GAP_RANGE_CAP, matched, samples);
    ps4_trace(line);
    uint64_t wall = 0, cpu_time = 0;
    unsigned clocked = 0;
    for (unsigned i = 0; i < ranges; ++i) {
        if (gap_ranges[i].cpu_us < 0) continue;
        wall += gap_ranges[i].end - gap_ranges[i].start;
        cpu_time += (uint64_t)gap_ranges[i].cpu_us;
        ++clocked;
    }
    snprintf(line, sizeof line, "[gap-thread] windows=%u clocked=%u wall_us=%llu cpu_us=%llu",
             ranges, clocked, (unsigned long long)wall, (unsigned long long)cpu_time);
    ps4_trace(line);
    snprintf(line, sizeof line, "[gap-phase] wall_samples=%u dispatch=%u guest=%u import=%u unknown=%u",
             matched, phase_hits[GP_DISPATCH], phase_hits[GP_GUEST], phase_hits[GP_IMPORT], phase_hits[GP_UNKNOWN]);
    ps4_trace(line);
    static const char *const cost_names[GAP_COST_COUNT] = { [GAP_SLEEP] = "Sleep", [GAP_FMOD] = "FMOD.update",
                                                          [GAP_IS_PLAYING] = "Channel.isPlaying" };
    for (unsigned k = 0; k < GAP_COST_COUNT; ++k) {
        GapCost total = {0};
        for (unsigned i = 0; i < ranges; ++i) {
            const GapCost *cost = &gap_ranges[i].cost[k];
            total.calls += cost->calls;
            total.clocked += cost->clocked;
            total.wall += cost->wall;
            total.cpu += cost->cpu;
            total.requested_ms += cost->requested_ms;
            total.query.entries += cost->query.entries;
            total.query.before_gate += cost->query.before_gate;
            total.query.lock_us += cost->query.lock_us;
            total.query.condition_us += cost->query.condition_us;
        }
        snprintf(line, sizeof line, "[gap-cost] name=%s windows=%u calls=%u wall_us=%llu cpu_us=%llu clocked=%u requested_ms=%llu",
                 cost_names[k], ranges, total.calls,
                 (unsigned long long)total.wall, (unsigned long long)total.cpu,
                 total.clocked, (unsigned long long)total.requested_ms);
        ps4_trace(line);
        if (k == GAP_IS_PLAYING) {
            snprintf(line, sizeof line, "[gap-query] calls=%u gate_entries=%u before_gate_us=%llu lock_us=%llu condition_us=%llu",
                     total.calls, total.query.entries, (unsigned long long)total.query.before_gate,
                     (unsigned long long)total.query.lock_us, (unsigned long long)total.query.condition_us);
            ps4_trace(line);
        }
    }
    for (unsigned i = 0; i < used && i < 16; ++i) {
        uint32_t addr = groups[i].addr;
        const char *name = addr >= RECOMP_IAT_TRAMPOLINE_BASE && addr < RECOMP_COM_TRAMPOLINE_BASE
            ? recomp_import_name((addr - RECOMP_IAT_TRAMPOLINE_BASE) >> 2) : "";
        snprintf(line, sizeof line, "[gap-hot] addr=%08x hits=%u %.80s", addr, groups[i].hits, name);
        ps4_trace(line);
    }
}

static void *sample_guest_thread(void *arg)
{
    enum { COUNT = 6144 };
    /* Single run per launch. Keep sample storage off the pthread stack. */
    static uint32_t addresses[COUNT], callers[COUNT], gap_addresses[COUNT];
    static uint64_t times[COUNT];
    static uint8_t phases[COUNT];
    static GuestSamples groups[COUNT];
    uint32_t first_frame = sc2_frames_presentees();
    uint32_t seed = 1;
    uint64_t start = sceKernelGetProcessTime();
    __atomic_store_n(&profile_cpu, (RecompCpu *)arg, __ATOMIC_RELAXED);
    for (unsigned i = 0; i < COUNT; ++i) {
        seed = 1664525u * seed + 1013904223u;
        sceKernelUsleep(2000 + (seed >> 22));
        times[i] = sceKernelGetProcessTime();
        phases[i] = __atomic_load_n(&gap_phase, __ATOMIC_RELAXED);
        uint64_t pair = __atomic_load_n(&profile_pair, __ATOMIC_RELAXED);
        gap_addresses[i] = addresses[i] = (uint32_t)pair;
        callers[i] = addresses[i] && addresses[i] < RECOMP_COM_TRAMPOLINE_BASE ?
            (uint32_t)(pair >> 32) : 0;
    }
    __atomic_store_n(&profile_cpu, NULL, __ATOMIC_RELAXED);
    uint64_t elapsed = sceKernelGetProcessTime() - start;

    uint32_t last_frame = sc2_frames_presentees();
    qsort(addresses, COUNT, sizeof addresses[0], sample_address_order);
    unsigned used = 0, guest = 0, imports = 0, com = 0, unknown = 0;
    for (unsigned i = 0; i < COUNT; ) {
        uint32_t addr = addresses[i];
        unsigned first = i++;
        while (i < COUNT && addresses[i] == addr) ++i;
        unsigned hits = i - first;
        if (!addr) unknown += hits;
        else if (addr >= RECOMP_COM_TRAMPOLINE_BASE) com += hits;
        else if (addr >= RECOMP_IAT_TRAMPOLINE_BASE) imports += hits;
        else guest += hits;
        if (addr && addr < RECOMP_COM_TRAMPOLINE_BASE)
            groups[used++] = (GuestSamples){addr, hits};
    }
    char line[256];
    snprintf(line, sizeof line, "[guest-sample] total=%u elapsed_us=%llu guest=%u imports=%u com=%u unknown=%u first_frame=%u last_frame=%u",
             COUNT, (unsigned long long)elapsed, guest, imports, com, unknown, first_frame, last_frame);
    ps4_trace(line);
    qsort(groups, used, sizeof groups[0], sample_hit_order);
    for (unsigned i = 0; i < used && i < 12; ++i) {
        uint32_t addr = groups[i].addr;
        const char *name = addr < RECOMP_IAT_TRAMPOLINE_BASE ? "guest" :
            recomp_import_name((addr - RECOMP_IAT_TRAMPOLINE_BASE) >> 2);
        snprintf(line, sizeof line, "[guest-hot] addr=%08x hits=%u name=%.100s", addr, groups[i].hits, name);
        ps4_trace(line);
    }
    /* Rank the immediate guest dispatcher while its non-COM child is active. */
    qsort(callers, COUNT, sizeof callers[0], sample_address_order);
    used = 0;
    for (unsigned i = 0; i < COUNT; ) {
        uint32_t addr = callers[i];
        unsigned first = i++;
        while (i < COUNT && callers[i] == addr) ++i;
        if (addr && addr < RECOMP_IAT_TRAMPOLINE_BASE)
            groups[used++] = (GuestSamples){addr, i - first};
    }
    qsort(groups, used, sizeof groups[0], sample_hit_order);
    for (unsigned i = 0; i < used && i < 12; ++i) {
        snprintf(line, sizeof line, "[guest-caller] addr=%08x hits=%u",
                 groups[i].addr, groups[i].hits);
        ps4_trace(line);
    }
    report_gap_samples(gap_addresses, times, phases, COUNT, groups);
    return NULL;
}

void sc2_ps4_profile_guest(RecompCpu *cpu)
{
    if (!ps4_debug_enabled) return;
    static int started;
    if (__atomic_exchange_n(&started, 1, __ATOMIC_RELAXED)) return;
    OrbisPthread thread;
    if (!scePthreadCreate(&thread, NULL, sample_guest_thread, cpu, "sc2_sampler")) {
        scePthreadDetach(thread);
    } else {
        ps4_trace("[guest-sample] thread creation failed");
    }
}
#endif

void ps4_pin_cores(uint64_t mask) {
#ifdef __PS4__
    scePthreadSetaffinity(scePthreadSelf(), mask);
#else
    (void)mask;
#endif
}

/* Deterministic 4-core AuthenticAMD CPUID with SSE/SSE2:
 * Unlocks SC2's 4-thread render/culling/animation worker pool on PS4 Jaguar
 * (Core 0=Main, Core 1=Vulkan RT, Cores 2-4=3 SC2 Workers, Core 5=Audio). */
void recomp_cpuid(RecompCpu *cpu) {
    uint32_t leaf = cpu->eax;
    switch (leaf) {
    case 0x00000000u:
        cpu->eax = 0x00000004u;
        cpu->ebx = 0x68747541u; /* "Auth" */
        cpu->edx = 0x69746e65u; /* "enti" */
        cpu->ecx = 0x444d4163u; /* "cAMD" */
        break;
    case 0x00000001u:
        cpu->eax = 0x00700f01u; /* Family 16h (Jaguar) */
        cpu->ebx = (4u << 16);  /* 4 logical processors */
        cpu->ecx = 0x00000001u; /* SSE3 */
        cpu->edx = (1u << 4) | (1u << 15) | (1u << 23) | (1u << 25) | (1u << 26) | (1u << 28); /* TSC|CMOV|MMX|SSE|SSE2|HTT */
        break;
    case 0x00000004u:
        cpu->eax = (3u << 26) | 1u; /* 4 cores */
        cpu->ebx = 0u;
        cpu->ecx = 0u;
        cpu->edx = 0u;
        break;
    case 0x80000000u:
        cpu->eax = 0x80000008u;
        cpu->ebx = 0u;
        cpu->ecx = 0u;
        cpu->edx = 0u;
        break;
    case 0x80000001u:
        cpu->eax = 0u;
        cpu->ebx = 0u;
        cpu->ecx = 0u;
        cpu->edx = (1u << 29); /* LM */
        break;
    case 0x80000008u:
        cpu->eax = 0x00003028u;
        cpu->ebx = 0u;
        cpu->ecx = 3u; /* NC = 3 -> 4 cores */
        cpu->edx = 0u;
        break;
    default:
        cpu->eax = 0u;
        cpu->ebx = 0u;
        cpu->ecx = 0u;
        cpu->edx = 0u;
        break;
    }
}

#ifdef __PS4__
/* Base15405 list finalization calls two virtual methods per node. A known
 * invalid receiver with a null vtable can trap at 00f19925, then would trap again on
 * cleanup. Fail the whole boolean operation before entering either pass. */
extern void __real_fn_00f19900(RecompCpu *, uint8_t *);
void __wrap_fn_00f19900(RecompCpu *cpu, uint8_t *mem) {
    if (sc2_bad_loading_receiver(cpu->ecx) && cpu->mem_size >= 36u &&
        mem_r32(cpu, cpu->ecx) == 0 && mem_r32(cpu, 32u) == 0 &&
        (uint64_t)cpu->esp + 4u <= cpu->mem_size) {
        static unsigned reported;
        unsigned bit = 1u << cpu->ecx;
        if (!(__atomic_fetch_or(&reported, bit, __ATOMIC_RELAXED) & bit)) {
            char msg[96];
            snprintf(msg, sizeof(msg), "[alpha5d] rejected invalid list head=%u fn=00f19900", cpu->ecx);
            ps4_fault(msg);
        }
        cpu->eax = 0;
        cpu->esp += 4u;
        return;
    }
    __real_fn_00f19900(cpu, mem);
}
#endif
