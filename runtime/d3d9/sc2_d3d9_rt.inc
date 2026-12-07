/* ============================================================================
 * Dedicated PS4 Render Thread for sc2_d3d9v.c
 *
 * Overlaps Vulkan command recording (d3dv_dessiner, ~18-35 ms) and GPU submit
 * (d3dv_present, ~4 ms) onto a spare PS4 Jaguar core while the guest CPU thread
 * advances game simulation for the next frame.
 *
 * Memory: 100% WB_ONION Direct Memory (40 MiB: 8 MiB ring + 2x16 MiB ping-pong
 * staging halves), 0 bytes from Flexible Memory.
 * ============================================================================ */
#ifdef __PS4__

#include <orbis/libkernel.h>

#define RT_RING_CAP      4096u
#define RT_RING_MASK     (RT_RING_CAP - 1u)
#define RT_STAGE_HALF    (16u * 1024u * 1024u)
#define RT_DYN_CACHE_CAP 256u
#define RT_DYN_CACHE_MSK (RT_DYN_CACHE_CAP - 1u)
#define RT_TEX_Q_CAP     64u

enum {
    RT_CMD_RT = 1,
    RT_CMD_DS,
    RT_CMD_VIEWPORT,
    RT_CMD_CLEAR,
    RT_CMD_SCENE,
    RT_CMD_DRAW_SIMPLE,
    RT_CMD_COPY,
    RT_CMD_OUBLIER,
    RT_CMD_TEX_UPLOAD,
    RT_CMD_DRAW,
    RT_CMD_PRESENT
};

typedef struct {
    uint32_t obj, gen, decalage, taille;
    const void *ptr;
} RtDynEntry;

typedef struct {
    uint32_t kind;
    union {
        struct { int id; } rt;
        struct { uint32_t x, y, w, h; float z0, z1; } vp;
        struct { uint32_t n, flags, col, stencil; float z; int32_t rects[16 * 4]; } clr;
        struct { int debut; } scene;
        struct { uint32_t prim, nprim; } simple;
        struct { int src, dst, lineaire, has_rs, has_rd; int32_t rs[4], rd[4]; } copy;
        struct { const uint32_t *objs; int n; } oub;
        struct { uint64_t cle; int genre; uint32_t w, h, d, fmt, niveaux, taille, gen; const void *donnees; } tex;
        d3dv_dessin draw;
    } u;
} RtCmd;

static struct {
    int active;
    int shadow_rt;
    pthread_t thr;
    pthread_mutex_t mu;
    pthread_cond_t cond_work;
    pthread_cond_t cond_done;

    void *pool_base;
    RtCmd *ring;
    uint8_t *stage[2];
    int cur_half;
    uint32_t stage_off;

    /* Per-half deduplication caches (main thread only) */
    struct { uint32_t gen, sz; const void *ptr; } cvs_cache[16], cps_cache[16];
    RtDynEntry dyn_cache[RT_DYN_CACHE_CAP];
    struct { uint64_t cle; uint32_t gen; } tex_q[RT_TEX_Q_CAP];
    uint32_t tex_q_n;

    volatile uint64_t head;
    volatile uint64_t tail;
    volatile uint64_t presents_queued;
    volatile uint64_t presents_done;
    volatile int worker_sleeping;
    volatile int main_waiting;

    /* Diagnostics */
    uint64_t stat_wait_us;
    uint64_t stat_syncs;
    uint64_t stat_dyn_hits;
    uint64_t stat_tex_async;
    uint64_t stat_stage_peak;
    volatile uint64_t stat_work_us;
    uint32_t stat_frames;
} g_rt;

static void rt_reset_half_caches(void)
{
    g_rt.stage_off = 0;
    for (int i = 0; i < 16; ++i) {
        g_rt.cvs_cache[i].gen = ~0u;
        g_rt.cvs_cache[i].ptr = NULL;
        g_rt.cps_cache[i].gen = ~0u;
        g_rt.cps_cache[i].ptr = NULL;
    }
    memset(g_rt.dyn_cache, 0, sizeof g_rt.dyn_cache);
    g_rt.tex_q_n = 0;
}

static void rt_wake_worker(void)
{
    if (__atomic_load_n(&g_rt.worker_sleeping, __ATOMIC_ACQUIRE)) {
        pthread_mutex_lock(&g_rt.mu);
        pthread_cond_signal(&g_rt.cond_work);
        pthread_mutex_unlock(&g_rt.mu);
    }
}

/* Drain all queued commands until the Render Thread is completely idle. */
void d3dv_rt_sync(void)
{
    if (!g_rt.active) return;
    uint64_t target = __atomic_load_n(&g_rt.head, __ATOMIC_RELAXED);
    if (__atomic_load_n(&g_rt.tail, __ATOMIC_ACQUIRE) >= target) return;
    uint64_t t0 = sceKernelGetProcessTime();
    g_rt.stat_syncs++;
    pthread_mutex_lock(&g_rt.mu);
    g_rt.main_waiting = 1;
    pthread_cond_signal(&g_rt.cond_work);
    while (__atomic_load_n(&g_rt.tail, __ATOMIC_ACQUIRE) < target) {
        pthread_cond_wait(&g_rt.cond_done, &g_rt.mu);
    }
    g_rt.main_waiting = 0;
    pthread_mutex_unlock(&g_rt.mu);
    g_rt.stat_wait_us += sceKernelGetProcessTime() - t0;
}

static void rt_wait_prev_present(void)
{
    uint64_t want = g_rt.presents_queued;
    if (__atomic_load_n(&g_rt.presents_done, __ATOMIC_ACQUIRE) >= want) return;
    uint64_t t0 = sceKernelGetProcessTime();
    pthread_mutex_lock(&g_rt.mu);
    g_rt.main_waiting = 1;
    pthread_cond_signal(&g_rt.cond_work);
    while (__atomic_load_n(&g_rt.presents_done, __ATOMIC_ACQUIRE) < want) {
        pthread_cond_wait(&g_rt.cond_done, &g_rt.mu);
    }
    g_rt.main_waiting = 0;
    pthread_mutex_unlock(&g_rt.mu);
    g_rt.stat_wait_us += sceKernelGetProcessTime() - t0;
}

static void *rt_stage_alloc(uint32_t bytes)
{
    uint32_t aligned = (bytes + 15u) & ~15u;
    if (aligned > RT_STAGE_HALF) return NULL;
    if (g_rt.stage_off + aligned > RT_STAGE_HALF) {
        d3dv_rt_sync();
        rt_reset_half_caches();
    }
    void *p = g_rt.stage[g_rt.cur_half] + g_rt.stage_off;
    g_rt.stage_off += aligned;
    if (g_rt.stage_off > g_rt.stat_stage_peak) g_rt.stat_stage_peak = g_rt.stage_off;
    return p;
}

static const void *rt_stage_dyn_buf(uint32_t obj, uint32_t gen, uint32_t decalage,
                                    uint32_t taille, const void *src)
{
    if (obj != 0u) {
        uint32_t h = (obj * 2654435761u ^ gen * 40503u ^ decalage * 16777619u ^ taille) & RT_DYN_CACHE_MSK;
        RtDynEntry *e = &g_rt.dyn_cache[h];
        if (e->ptr && e->obj == obj && e->gen == gen && e->decalage == decalage && e->taille == taille) {
            g_rt.stat_dyn_hits++;
            return e->ptr;
        }
        void *p = rt_stage_alloc(taille);
        if (!p) return NULL;
        memcpy(p, src, taille);
        e->obj = obj; e->gen = gen; e->decalage = decalage; e->taille = taille; e->ptr = p;
        return p;
    }
    void *p = rt_stage_alloc(taille);
    if (!p) return NULL;
    memcpy(p, src, taille);
    return p;
}

static RtCmd *rt_reserve_slot(void)
{
    uint64_t h = __atomic_load_n(&g_rt.head, __ATOMIC_RELAXED);
    if (h - __atomic_load_n(&g_rt.tail, __ATOMIC_ACQUIRE) >= RT_RING_CAP) {
        uint64_t t0 = sceKernelGetProcessTime();
        pthread_mutex_lock(&g_rt.mu);
        g_rt.main_waiting = 1;
        pthread_cond_signal(&g_rt.cond_work);
        while (h - __atomic_load_n(&g_rt.tail, __ATOMIC_ACQUIRE) >= RT_RING_CAP) {
            pthread_cond_wait(&g_rt.cond_done, &g_rt.mu);
        }
        g_rt.main_waiting = 0;
        pthread_mutex_unlock(&g_rt.mu);
        g_rt.stat_wait_us += sceKernelGetProcessTime() - t0;
    }
    return &g_rt.ring[h & RT_RING_MASK];
}

#include <emmintrin.h>

static inline void rt_memcpy_nt(void *dst, const void *src, uint32_t sz)
{
    if (__builtin_expect((((uintptr_t)dst & 15u) == 0u) && sz >= 256u, 1)) {
        uint8_t *d = (uint8_t *)dst;
        const uint8_t *s = (const uint8_t *)src;
        uint32_t n = sz & ~63u;
        for (uint32_t i = 0; i < n; i += 64u) {
            __m128i v0 = _mm_loadu_si128((const __m128i *)(s + i));
            __m128i v1 = _mm_loadu_si128((const __m128i *)(s + i + 16u));
            __m128i v2 = _mm_loadu_si128((const __m128i *)(s + i + 32u));
            __m128i v3 = _mm_loadu_si128((const __m128i *)(s + i + 48u));
            _mm_stream_si128((__m128i *)(d + i), v0);
            _mm_stream_si128((__m128i *)(d + i + 16u), v1);
            _mm_stream_si128((__m128i *)(d + i + 32u), v2);
            _mm_stream_si128((__m128i *)(d + i + 48u), v3);
        }
        if (sz > n) memcpy(d + n, s + n, sz - n);
        return;
    }
    memcpy(dst, src, sz);
}

static void rt_commit_slot(int wake_now)
{
    _mm_sfence();
    uint64_t h = __atomic_load_n(&g_rt.head, __ATOMIC_RELAXED);
    __atomic_store_n(&g_rt.head, h + 1u, __ATOMIC_RELEASE);
    if (wake_now || ((h & 15u) == 0u)) rt_wake_worker();
}

/* Async dirty texture re-upload for an already-existing 2D texture ID.
 * Returns 1 if enqueued asynchronously, 0 if caller should fall back to sync. */
static int rt_try_enqueue_tex_reupload(uint64_t cle, int genre, uint32_t w, uint32_t h,
                                       uint32_t d, uint32_t fmt, uint32_t niveaux,
                                       const void *donnees, uint32_t taille, uint32_t gen)
{
    if (!g_rt.active || !donnees || !taille || taille > (4u * 1024u * 1024u)) return 0;
    for (uint32_t i = 0; i < g_rt.tex_q_n; ++i) {
        if (g_rt.tex_q[i].cle == cle && g_rt.tex_q[i].gen == gen) return 1;
    }
    if (g_rt.stage_off + taille + (256u * 1024u) > RT_STAGE_HALF) return 0;
    void *copy = rt_stage_alloc(taille);
    if (!copy) return 0;
    memcpy(copy, donnees, taille);
    RtCmd *c = rt_reserve_slot();
    c->kind = RT_CMD_TEX_UPLOAD;
    c->u.tex.cle = cle;
    c->u.tex.genre = genre;
    c->u.tex.w = w; c->u.tex.h = h; c->u.tex.d = d;
    c->u.tex.fmt = fmt; c->u.tex.niveaux = niveaux;
    c->u.tex.taille = taille; c->u.tex.gen = gen;
    c->u.tex.donnees = copy;
    rt_commit_slot(0);
    if (g_rt.tex_q_n < RT_TEX_Q_CAP) {
        g_rt.tex_q[g_rt.tex_q_n].cle = cle;
        g_rt.tex_q[g_rt.tex_q_n].gen = gen;
        g_rt.tex_q_n++;
    }
    g_rt.stat_tex_async++;
    return 1;
}

static void *rt_worker_main(void *arg)
{
    (void)arg;
    LOG("[RT] PS4 Render Thread started (ring=%u slots, staging=2x%u MiB WB_ONION)",
        RT_RING_CAP, RT_STAGE_HALF >> 20);
    for (;;) {
        uint64_t t = __atomic_load_n(&g_rt.tail, __ATOMIC_RELAXED);
        uint64_t h = __atomic_load_n(&g_rt.head, __ATOMIC_ACQUIRE);
        if (t >= h) {
            pthread_mutex_lock(&g_rt.mu);
            __atomic_store_n(&g_rt.worker_sleeping, 1, __ATOMIC_RELEASE);
            if (g_rt.main_waiting) pthread_cond_broadcast(&g_rt.cond_done);
            h = __atomic_load_n(&g_rt.head, __ATOMIC_ACQUIRE);
            while (t >= h) {
                pthread_cond_wait(&g_rt.cond_work, &g_rt.mu);
                h = __atomic_load_n(&g_rt.head, __ATOMIC_ACQUIRE);
            }
            __atomic_store_n(&g_rt.worker_sleeping, 0, __ATOMIC_RELAXED);
            pthread_mutex_unlock(&g_rt.mu);
        }
        uint64_t work_t0 = sceKernelGetProcessTime();
        while (t < h) {
            const RtCmd *c = &g_rt.ring[t & RT_RING_MASK];
            switch (c->kind) {
            case RT_CMD_RT:
                d3dv_rt_impl(c->u.rt.id);
                break;
            case RT_CMD_DS:
                d3dv_ds_impl(c->u.rt.id);
                break;
            case RT_CMD_VIEWPORT:
                d3dv_viewport_impl(c->u.vp.x, c->u.vp.y, c->u.vp.w, c->u.vp.h, c->u.vp.z0, c->u.vp.z1);
                break;
            case RT_CMD_CLEAR:
                d3dv_clear_impl(c->u.clr.n, c->u.clr.n ? c->u.clr.rects : NULL,
                                c->u.clr.flags, c->u.clr.col, c->u.clr.z, c->u.clr.stencil);
                break;
            case RT_CMD_SCENE:
                d3dv_scene_impl(c->u.scene.debut);
                break;
            case RT_CMD_DRAW_SIMPLE:
                d3dv_draw_impl(c->u.simple.prim, c->u.simple.nprim);
                break;
            case RT_CMD_COPY:
                d3dv_copier_impl(c->u.copy.src, c->u.copy.has_rs ? c->u.copy.rs : NULL,
                                 c->u.copy.dst, c->u.copy.has_rd ? c->u.copy.rd : NULL,
                                 c->u.copy.lineaire);
                break;
            case RT_CMD_OUBLIER:
                d3dv_oublier_impl(c->u.oub.objs, c->u.oub.n);
                break;
            case RT_CMD_TEX_UPLOAD:
                d3dv_texture_niveaux_impl(c->u.tex.cle, c->u.tex.genre, c->u.tex.w, c->u.tex.h,
                                          c->u.tex.d, c->u.tex.fmt, c->u.tex.niveaux,
                                          c->u.tex.donnees, c->u.tex.taille, c->u.tex.gen);
                break;
            case RT_CMD_DRAW:
                d3dv_dessiner_impl(&c->u.draw);
                break;
            case RT_CMD_PRESENT:
                d3dv_present_impl(c->u.rt.id, NULL, NULL);
                __atomic_store_n(&g_rt.presents_done,
                                 __atomic_load_n(&g_rt.presents_done, __ATOMIC_RELAXED) + 1u,
                                 __ATOMIC_RELEASE);
                break;
            }
            t++;
            __atomic_store_n(&g_rt.tail, t, __ATOMIC_RELEASE);
            if (g_rt.main_waiting) {
                pthread_mutex_lock(&g_rt.mu);
                pthread_cond_broadcast(&g_rt.cond_done);
                pthread_mutex_unlock(&g_rt.mu);
            }
            h = __atomic_load_n(&g_rt.head, __ATOMIC_ACQUIRE);
        }
        uint64_t dt = sceKernelGetProcessTime() - work_t0;
        __atomic_fetch_add(&g_rt.stat_work_us, dt, __ATOMIC_RELAXED);
    }
    return NULL;
}

static void rt_init_ps4(void)
{
    if (g_rt.active) return;
    if (getenv("SC2_PS4_NO_RT")) return;
    off_t phys = 0;
    size_t align = 2u * 1024u * 1024u;
    size_t ring_bytes = (sizeof(RtCmd) * RT_RING_CAP + align - 1u) & ~(align - 1u);
    size_t total_bytes = ring_bytes + 2u * RT_STAGE_HALF;
    if (sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(),
                                      total_bytes, align, 0 /* WB_ONION */, &phys) != 0) {
        LOG("[RT] DirectMemory alloc (%zu MiB) failed, staying single-threaded", total_bytes >> 20);
        return;
    }
    void *base = NULL;
    if (sceKernelMapDirectMemory(&base, total_bytes,
                                 0x3 /* CPU_READ | CPU_WRITE */,
                                 0, phys, align) != 0 || !base) {
        LOG("[RT] DirectMemory map failed, staying single-threaded");
        return;
    }
    memset(&g_rt, 0, sizeof g_rt);
    g_rt.shadow_rt = -1;
    g_rt.pool_base = base;
    g_rt.ring = (RtCmd *)base;
    g_rt.stage[0] = (uint8_t *)base + ring_bytes;
    g_rt.stage[1] = g_rt.stage[0] + RT_STAGE_HALF;
    rt_reset_half_caches();
    pthread_mutex_init(&g_rt.mu, NULL);
    pthread_cond_init(&g_rt.cond_work, NULL);
    pthread_cond_init(&g_rt.cond_done, NULL);
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 2u * 1024u * 1024u);
    int rc = pthread_create(&g_rt.thr, &attr, rt_worker_main, NULL);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        LOG("[RT] pthread_create failed, staying single-threaded");
        return;
    }
    g_rt.active = 1;
}

/* ---- Public wrappers (PS4 Render Thread) ---------------------------------- */

int d3dv_rt_courante(void)
{
    if (g_rt.active) return V.actif ? g_rt.shadow_rt : -1;
    return d3dv_rt_courante_impl();
}

void d3dv_rt(int id)
{
    if (!g_rt.active) { d3dv_rt_impl(id); return; }
    if (!V.actif) return;
    g_rt.shadow_rt = (id >= 0 && id < V.nc && !V.c[id].prof) ? id : -1;
    RtCmd *c = rt_reserve_slot();
    c->kind = RT_CMD_RT;
    c->u.rt.id = id;
    rt_commit_slot(0);
}

void d3dv_ds(int id)
{
    if (!g_rt.active) { d3dv_ds_impl(id); return; }
    if (!V.actif) return;
    RtCmd *c = rt_reserve_slot();
    c->kind = RT_CMD_DS;
    c->u.rt.id = id;
    rt_commit_slot(0);
}

void d3dv_viewport(uint32_t x, uint32_t y, uint32_t w, uint32_t h, float zmin, float zmax)
{
    if (!g_rt.active) { d3dv_viewport_impl(x, y, w, h, zmin, zmax); return; }
    if (!V.actif) return;
    RtCmd *c = rt_reserve_slot();
    c->kind = RT_CMD_VIEWPORT;
    c->u.vp.x = x; c->u.vp.y = y; c->u.vp.w = w; c->u.vp.h = h;
    c->u.vp.z0 = zmin; c->u.vp.z1 = zmax;
    rt_commit_slot(0);
}

void d3dv_clear(uint32_t n, const int32_t *rects, uint32_t flags, uint32_t couleur, float z, uint32_t stencil)
{
    if (!g_rt.active) { d3dv_clear_impl(n, rects, flags, couleur, z, stencil); return; }
    if (!V.actif) return;
    if (n > 16u) { d3dv_rt_sync(); d3dv_clear_impl(n, rects, flags, couleur, z, stencil); return; }
    RtCmd *c = rt_reserve_slot();
    c->kind = RT_CMD_CLEAR;
    c->u.clr.n = n;
    c->u.clr.flags = flags;
    c->u.clr.col = couleur;
    c->u.clr.z = z;
    c->u.clr.stencil = stencil;
    if (n && rects) memcpy(c->u.clr.rects, rects, n * 4u * sizeof(int32_t));
    rt_commit_slot(0);
}

void d3dv_scene(int debut)
{
    if (!g_rt.active) { d3dv_scene_impl(debut); return; }
    if (!V.actif) return;
    RtCmd *c = rt_reserve_slot();
    c->kind = RT_CMD_SCENE;
    c->u.scene.debut = debut;
    rt_commit_slot(0);
}

void d3dv_draw(uint32_t prim, uint32_t nprim)
{
    if (!g_rt.active) { d3dv_draw_impl(prim, nprim); return; }
    if (!V.actif) return;
    RtCmd *c = rt_reserve_slot();
    c->kind = RT_CMD_DRAW_SIMPLE;
    c->u.simple.prim = prim;
    c->u.simple.nprim = nprim;
    rt_commit_slot(0);
}

int d3dv_copier(int src, const int32_t *rs, int dst, const int32_t *rd, int lineaire)
{
    if (!g_rt.active) return d3dv_copier_impl(src, rs, dst, rd, lineaire);
    if (!V.actif) return -1;
    RtCmd *c = rt_reserve_slot();
    c->kind = RT_CMD_COPY;
    c->u.copy.src = src;
    c->u.copy.dst = dst;
    c->u.copy.lineaire = lineaire;
    c->u.copy.has_rs = rs != NULL;
    c->u.copy.has_rd = rd != NULL;
    if (rs) memcpy(c->u.copy.rs, rs, 4u * sizeof(int32_t));
    if (rd) memcpy(c->u.copy.rd, rd, 4u * sizeof(int32_t));
    rt_commit_slot(0);
    return 0;
}

void d3dv_oublier(const uint32_t *objs, int n)
{
    if (!g_rt.active) { d3dv_oublier_impl(objs, n); return; }
    if (!V.actif || n <= 0) return;
    void *copy = rt_stage_alloc((uint32_t)n * (uint32_t)sizeof(uint32_t));
    if (!copy) { d3dv_rt_sync(); d3dv_oublier_impl(objs, n); return; }
    memcpy(copy, objs, (size_t)n * sizeof(uint32_t));
    RtCmd *c = rt_reserve_slot();
    c->kind = RT_CMD_OUBLIER;
    c->u.oub.objs = (const uint32_t *)copy;
    c->u.oub.n = n;
    rt_commit_slot(0);
}

int d3dv_dessiner(const d3dv_dessin *d)
{
    if (!g_rt.active) return d3dv_dessiner_impl(d);
    if (!V.actif) return -1;
    if (g_rt.shadow_rt < 0 || d->vs < 0 || d->ps < 0) return -1;

    if (g_rt.stage_off + (2u * 1024u * 1024u) > RT_STAGE_HALF) {
        d3dv_rt_sync();
        rt_reset_half_caches();
    }

    RtCmd *c = rt_reserve_slot();
    c->kind = RT_CMD_DRAW;
    d3dv_dessin *dst = &c->u.draw;
    /* Copy only active attr[], flux[], and tex[] slots instead of full ~2.1 KB struct */
    dst->vs = d->vs;
    dst->ps = d->ps;
    dst->pixel_shader_hash = d->pixel_shader_hash;
    dst->topo = d->topo;
    dst->nattr = d->nattr;
    if (d->nattr) memcpy(dst->attr, d->attr, (size_t)(d->nattr < 16u ? d->nattr : 16u) * sizeof(d->attr[0]));
    dst->nflux = d->nflux;
    if (d->nflux) memcpy(dst->flux, d->flux, (size_t)(d->nflux < 16u ? d->nflux : 16u) * sizeof(d->flux[0]));
    memcpy(&dst->index, &d->index, offsetof(d3dv_dessin, tex) - offsetof(d3dv_dessin, index));
#ifdef __PS4__
    {
        uint32_t sm = d->sampler_mask;
        dst->sampler_mask = (uint16_t)sm;
        for (uint32_t _m = sm; _m; _m &= _m - 1u) {
            int k = __builtin_ctz(_m);
            dst->tex[k] = d->tex[k];
        }
        uint32_t um = (~sm) & 0xFFFFu;
        for (uint32_t _m = um; _m; _m &= _m - 1u) {
            int k = __builtin_ctz(_m);
            dst->tex[k].genre_shader = 0;
        }
    }
#else
    for (int k = 0; k < 16; ++k) {
        if (d->tex[k].genre_shader) {
            dst->tex[k] = d->tex[k];
        } else {
            dst->tex[k].genre_shader = 0;
            dst->tex[k].source = 0;
            dst->tex[k].id = 0;
        }
    }
#endif
    memcpy(&dst->blend, &d->blend, sizeof(d3dv_dessin) - offsetof(d3dv_dessin, blend));

    /* Snapshot VS constants (16-entry per-half cache keyed by gen_vs) */
    if (dst->cvs) {
        uint32_t sz = dst->nconst_vs ? (uint32_t)dst->nconst_vs * 16u : (uint32_t)D3DV_CONST_TAILLE;
        if (sz > D3DV_CONST_TAILLE) sz = D3DV_CONST_TAILLE;
        uint32_t slot = dst->gen_vs & 15u;
        if (dst->gen_vs != ~0u && g_rt.cvs_cache[slot].gen == dst->gen_vs &&
            sz <= g_rt.cvs_cache[slot].sz && g_rt.cvs_cache[slot].ptr) {
            dst->cvs = g_rt.cvs_cache[slot].ptr;
        } else {
            void *p = rt_stage_alloc(sz);
            if (!p) { d3dv_rt_sync(); return d3dv_dessiner_impl(d); }
            rt_memcpy_nt(p, dst->cvs, sz);
            dst->cvs = p;
            g_rt.cvs_cache[slot].gen = dst->gen_vs;
            g_rt.cvs_cache[slot].sz = sz;
            g_rt.cvs_cache[slot].ptr = p;
        }
    }

    /* Snapshot PS constants (16-entry per-half cache keyed by gen_ps) */
    if (dst->cps) {
        uint32_t sz = dst->nconst_ps ? (uint32_t)dst->nconst_ps * 16u : (uint32_t)D3DV_CONST_TAILLE;
        if (sz > D3DV_CONST_TAILLE) sz = D3DV_CONST_TAILLE;
        uint32_t slot = dst->gen_ps & 15u;
        if (dst->gen_ps != ~0u && g_rt.cps_cache[slot].gen == dst->gen_ps &&
            sz <= g_rt.cps_cache[slot].sz && g_rt.cps_cache[slot].ptr) {
            dst->cps = g_rt.cps_cache[slot].ptr;
        } else {
            void *p = rt_stage_alloc(sz);
            if (!p) { d3dv_rt_sync(); return d3dv_dessiner_impl(d); }
            rt_memcpy_nt(p, dst->cps, sz);
            dst->cps = p;
            g_rt.cps_cache[slot].gen = dst->gen_ps;
            g_rt.cps_cache[slot].sz = sz;
            g_rt.cps_cache[slot].ptr = p;
        }
    }

    /* Snapshot ONLY user-pointer (obj == 0) vertex streams; static AND dynamic VBs
     * (obj != 0) are zero-copy (dynamic VBs rotate across 4 backing buffers in b_Lock). */
    for (uint32_t i = 0; i < dst->nflux && i < 16u; ++i) {
        if (!dst->flux[i].donnees || !dst->flux[i].taille) continue;
        if (dst->flux[i].obj == 0u) {
            const void *p = rt_stage_dyn_buf(0u, 0u, 0u, dst->flux[i].taille, dst->flux[i].donnees);
            if (!p) { d3dv_rt_sync(); return d3dv_dessiner_impl(d); }
            dst->flux[i].donnees = p;
        }
    }

    /* Snapshot ONLY user-pointer (index_obj == 0) index buffers; static & dynamic IBs zero-copy */
    if (dst->index && dst->index_taille && dst->index_obj == 0u) {
        const void *p = rt_stage_dyn_buf(0u, 0u, 0u, dst->index_taille, dst->index);
        if (!p) { d3dv_rt_sync(); return d3dv_dessiner_impl(d); }
        dst->index = p;
    }

    rt_commit_slot(0);
    return 0;
}

int d3dv_present(int id, const char *chemin, double moy[3])
{
    if (!g_rt.active) return d3dv_present_impl(id, chemin, moy);
    if (!V.actif) return -1;
    if (chemin != NULL) {
        d3dv_rt_sync();
        return d3dv_present_impl(id, chemin, moy);
    }
    /* Ensure at most 1 frame is queued ahead of the Render Thread so our
     * ping-pong staging half is guaranteed free before we flip to it. */
    rt_wait_prev_present();

    g_rt.stat_frames++;
    if ((g_rt.stat_frames % 25u) == 0u) {
        uint64_t work_us = __atomic_exchange_n(&g_rt.stat_work_us, 0u, __ATOMIC_RELAXED);
        LOG("[RT-STATS] #%u rt_work=%.1fms/f main_wait=%.2fms/f syncs=%llu dyn_hits=%llu tex_async=%llu stage_peak=%lluKB",
            g_rt.stat_frames,
            (double)work_us / 25000.0,
            (double)g_rt.stat_wait_us / 25000.0,
            (unsigned long long)g_rt.stat_syncs,
            (unsigned long long)g_rt.stat_dyn_hits,
            (unsigned long long)g_rt.stat_tex_async,
            (unsigned long long)(g_rt.stat_stage_peak >> 10));
        g_rt.stat_wait_us = 0;
        g_rt.stat_syncs = 0;
        g_rt.stat_dyn_hits = 0;
        g_rt.stat_tex_async = 0;
        g_rt.stat_stage_peak = 0;
    }

    RtCmd *c = rt_reserve_slot();
    c->kind = RT_CMD_PRESENT;
    c->u.rt.id = id;
    g_rt.presents_queued++;
    rt_commit_slot(1);

    /* Flip to the now-free staging half for the next frame */
    g_rt.cur_half ^= 1;
    rt_reset_half_caches();
    return 0;
}

#else
void d3dv_rt_sync(void) {}
#endif
