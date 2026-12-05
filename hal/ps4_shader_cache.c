#include "psbc_compile.h"
#include <pthread.h>
#include <orbis/libkernel.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef SC2_PS130_PROBE
#include "ps130_binary.h"
#endif

extern PsbcResult __real_psbc_compile_shader(const uint32_t *, size_t,
                                             const PsbcCompileOptions *, PsbcShaderOutput *);
extern void ps4_trace(const char *);

typedef struct CachedStage {
    struct CachedStage *next;
    PsbcCompileOptions options;
    size_t spirv_size;
    size_t binary_size;
    /* SPIR-V, compiled binary, then the entry point string. */
    unsigned char bytes[];
} CachedStage;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static CachedStage *stages;
static size_t used;
static const size_t budget = 32u * 1024u * 1024u;
static unsigned hits, compiles;
/* Attribute synchronous compiler time to the presenting thread's frame. */
static __thread uint64_t frame_compile_us;

uint64_t sc2_take_frame_compile_us(void)
{
    uint64_t elapsed = frame_compile_us;
    frame_compile_us = 0;
    return elapsed;
}

#ifdef SC2_OFFLINE_STAGES
typedef struct {
    uint32_t size, stage, uniforms, textures, offset, binary_size;
} OfflineStage;
#include "sc2_offline_stages.h"
static unsigned offline_hits;
static const OfflineStage *find_offline(const void *spirv, size_t size,
                                        const PsbcCompileOptions *o, const char *entry) {
    if (o->target != PSBC_TARGET_PS4_BASE || !o->optimise ||
        !o->validate_resource_layout || strcmp(entry, "main")) return NULL;
    size_t count = sizeof(offline_stages) / sizeof(*offline_stages);
    size_t lo = 0, hi = count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (offline_stages[mid].size < size) lo = mid + 1;
        else hi = mid;
    }
    for (; lo < count && offline_stages[lo].size == size; ++lo) {
        const OfflineStage *s = &offline_stages[lo];
        if (s->stage == (unsigned)o->stage && s->uniforms == o->uniform_binding_mask &&
            s->textures == o->texture_binding_mask && !memcmp(sc2_offline_blob + s->offset, spirv, size))
            return s;
    }
    return NULL;
}
#endif

static bool matches(const CachedStage *stage, const PsbcCompileOptions *o,
                    const void *spirv, size_t size, const char *entrypoint) {
    const PsbcCompileOptions *k = &stage->options;
    return stage->spirv_size == size && k->stage == o->stage && k->target == o->target &&
           k->optimise == o->optimise && k->validate_resource_layout == o->validate_resource_layout &&
           k->uniform_binding_mask == o->uniform_binding_mask && k->texture_binding_mask == o->texture_binding_mask &&
           strcmp(k->entrypoint, entrypoint) == 0 && memcmp(stage->bytes, spirv, size) == 0;
}

static void record(const char *event, PsbcStage stage) {
    char msg[144];
    snprintf(msg, sizeof(msg), "[stage-cache] %s stage=%u hits=%u compiles=%u bytes=%zu",
             event, (unsigned)stage, hits, compiles, used);
    ps4_trace(msg);
}

PsbcResult __wrap_psbc_compile_shader(const uint32_t *spirv, size_t size,
                                      const PsbcCompileOptions *options, PsbcShaderOutput *out) {
    if (!spirv || !options || !out)
        return __real_psbc_compile_shader(spirv, size, options, out);

    const char *entry = options->entrypoint ? options->entrypoint : "main";
    pthread_mutex_lock(&lock);
#ifdef SC2_OFFLINE_STAGES
    const OfflineStage *offline = find_offline(spirv, size, options, entry);
    if (offline) {
        out->data = malloc(offline->binary_size);
        out->size = out->data ? offline->binary_size : 0;
        if (out->data) {
            memcpy(out->data, sc2_offline_blob + offline->offset + size, out->size);
            ++offline_hits;
            if (offline_hits <= 4 || offline_hits % 32 == 0) {
                char msg[100];
                snprintf(msg, sizeof(msg), "[offline-gcn] hits=%u runtime_compiles=%u", offline_hits, compiles);
                ps4_trace(msg);
            }
        }
        pthread_mutex_unlock(&lock);
        return out->data ? PSBC_RESULT_OK : PSBC_RESULT_OUT_OF_MEMORY;
    }
#endif
#ifdef SC2_PS130_PROBE
    /* The compiled binary and its complete input are embedded together in
     * the versioned executable. Never select by module ID or length alone. */
    if (size == sizeof(ps130_spirv) && options->stage == PSBC_STAGE_FRAGMENT &&
        options->target == PSBC_TARGET_PS4_BASE && options->optimise &&
        options->validate_resource_layout && options->uniform_binding_mask == 0x8002 &&
        options->texture_binding_mask == 0x7ffc && strcmp(entry, "main") == 0 &&
        memcmp(spirv, ps130_spirv, size) == 0) {
        out->data = malloc(sizeof(ps130_gcn));
        if (out->data) {
            out->size = sizeof(ps130_gcn);
            memcpy(out->data, ps130_gcn, out->size);
            ++hits;
            ps4_trace("[PS130] prebuilt GCN hit sha256=" PS130_GCN_SHA256);
            pthread_mutex_unlock(&lock);
            return PSBC_RESULT_OK;
        }
        out->size = 0;
        pthread_mutex_unlock(&lock);
        return PSBC_RESULT_OUT_OF_MEMORY;
    }
#endif
    for (CachedStage *s = stages; s; s = s->next) {
        if (!matches(s, options, spirv, size, entry)) continue;
        /* The Vulkan driver parses metadata relative to the binary and frees
         * each result with psbc_free_output. Give each caller its own copy. */
        out->data = malloc(s->binary_size);
        out->size = out->data ? s->binary_size : 0;
        if (out->data) {
            memcpy(out->data, s->bytes + size, s->binary_size);
            ++hits;
            record("hit", options->stage);
        }
        pthread_mutex_unlock(&lock);
        return out->data ? PSBC_RESULT_OK : PSBC_RESULT_OUT_OF_MEMORY;
    }

    ++compiles;
    record("compile", options->stage);
    uint64_t start = sceKernelGetProcessTime();
    PsbcResult result = __real_psbc_compile_shader(spirv, size, options, out);
    frame_compile_us += sceKernelGetProcessTime() - start;
    if (result == PSBC_RESULT_OK && out->size && out->data) {
        size_t entry_size = strlen(entry) + 1;
        size_t available = budget - used;
        if (available >= sizeof(CachedStage) && size <= available - sizeof(CachedStage) &&
            out->size <= available - sizeof(CachedStage) - size &&
            entry_size <= available - sizeof(CachedStage) - size - out->size) {
            size_t total = sizeof(CachedStage) + size + out->size + entry_size;
            CachedStage *s = malloc(total);
            if (s) {
                s->spirv_size = size;
                s->binary_size = out->size;
                s->options = *options;
                memcpy(s->bytes, spirv, size);
                memcpy(s->bytes + size, out->data, out->size);
                char *name = (char *)s->bytes + size + out->size;
                memcpy(name, entry, entry_size);
                s->options.entrypoint = name;
                s->next = stages;
                stages = s;
                used += total;
            }
        }
    }
    pthread_mutex_unlock(&lock);
    return result;
}
