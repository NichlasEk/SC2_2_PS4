#include "guest_mutex.h"
#include <pthread.h>
#include <string.h>
#include <time.h>

/* Win32 fibers share a guest thread ID even when backed by separate pthreads.
 * A native recursive mutex would therefore deadlock on a fiber switch. */
typedef struct {
    uint32_t handle, refs, owner, depth;
    char name[260];
} GuestMutex;

static GuestMutex pool[1024];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;

uint32_t guest_mutex_create(int owned, const char *name, uint32_t *error) {
    if (name && strlen(name) >= sizeof(pool[0].name)) {
        *error = 206;
        return 0;
    }
    pthread_mutex_lock(&lock);
    GuestMutex *m = NULL;
    for (unsigned i = 0; i < 1024; ++i) {
        GuestMutex *p = &pool[i];
        if (!p->refs) {
            if (!m) m = p;
        } else if (name && *name && !strcmp(p->name, name)) {
            ++p->refs;
            *error = 183; /* ERROR_ALREADY_EXISTS */
            uint32_t h = p->handle;
            pthread_mutex_unlock(&lock);
            return h;
        }
    }
    uint32_t h = 0;
    *error = 8;
    if (m) {
        h = GUEST_MUTEX_BASE | ((m->handle + 1024u) & 0x00fffc00u) | (uint32_t)(m - pool);
        m->handle = h;
        m->refs = 1;
        m->depth = owned ? 1 : 0;
        m->owner = owned ? recomp_cur_tid() : 0;
        strcpy(m->name, name ? name : "");
        *error = 0;
    }
    pthread_mutex_unlock(&lock);
    return h;
}

uint32_t guest_mutex_wait(uint32_t h, uint32_t ms) {
    GuestMutex *m = &pool[h & 1023u];
    uint32_t tid = recomp_cur_tid();
    struct timespec deadline = {0};
    if (ms && ms != UINT32_MAX) {
        clock_gettime(CLOCK_REALTIME, &deadline);
        deadline.tv_sec += ms / 1000;
        deadline.tv_nsec += (ms % 1000) * 1000000L;
        deadline.tv_sec += deadline.tv_nsec / 1000000000L;
        deadline.tv_nsec %= 1000000000L;
    }
    pthread_mutex_lock(&lock);
    int rc = 0;
    while (m->refs && m->handle == h && m->depth && m->owner != tid && ms && !rc)
        rc = ms == UINT32_MAX ? pthread_cond_wait(&changed, &lock)
                              : pthread_cond_timedwait(&changed, &lock, &deadline);
    uint32_t result = UINT32_MAX;
    if (m->refs && m->handle == h) {
        if (m->depth && m->owner != tid) result = 0x102;
        else {
            m->owner = tid;
            ++m->depth;
            result = 0;
        }
    }
    pthread_mutex_unlock(&lock);
    return result;
}

int guest_mutex_release(uint32_t h) {
    GuestMutex *m = &pool[h & 1023u];
    pthread_mutex_lock(&lock);
    int ok = m->refs && m->handle == h && m->depth && m->owner == recomp_cur_tid();
    if (ok && !--m->depth) {
        m->owner = 0;
        pthread_cond_broadcast(&changed);
    }
    pthread_mutex_unlock(&lock);
    return ok;
}

int guest_mutex_close(uint32_t h) {
    GuestMutex *m = &pool[h & 1023u];
    pthread_mutex_lock(&lock);
    int ok = m->refs && m->handle == h;
    if (ok && !--m->refs) pthread_cond_broadcast(&changed);
    pthread_mutex_unlock(&lock);
    return ok;
}
