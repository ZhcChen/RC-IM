/* 本机缩略图后台解码，见 lthumb.h。 */
#include "lthumb.h"

#include <stdlib.h>
#include <string.h>

#include "platform/media.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
typedef CRITICAL_SECTION lt_mutex;
typedef CONDITION_VARIABLE lt_cond;
#define LT_LOCK(m) EnterCriticalSection(m)
#define LT_UNLOCK(m) LeaveCriticalSection(m)
#define LT_WAIT(c, m) SleepConditionVariableCS(c, m, INFINITE)
#define LT_SIGNAL(c) WakeConditionVariable(c)
#else
#include <pthread.h>
typedef pthread_mutex_t lt_mutex;
typedef pthread_cond_t lt_cond;
#define LT_LOCK(m) pthread_mutex_lock(m)
#define LT_UNLOCK(m) pthread_mutex_unlock(m)
#define LT_WAIT(c, m) pthread_cond_wait(c, m)
#define LT_SIGNAL(c) pthread_cond_signal(c)
#endif

struct lthumb_job {
    char *path;
    int max_px;
    plat_image img;
    bool ok, done, orphan, queued;
    lthumb_job *next;
};

static lt_mutex g_mu;
static lt_cond g_cv;
static lthumb_job *g_head, *g_tail;
static bool g_started, g_start_failed, g_sync;

static void job_free(lthumb_job *j) {
    if (!j) return;
    plat_image_free(&j->img);
    free(j->path);
    free(j);
}

static void decode(lthumb_job *j) {
    plat_image img;
    memset(&img, 0, sizeof img);
    bool ok = (plat_image_decode_file(j->path, j->max_px, &img) == PLAT_IMG_OK ||
               plat_media_frame(j->path, 0, j->max_px, &img) == PLAT_MEDIA_OK) && img.rgba;
    if (!ok) plat_image_free(&img);
    j->img = ok ? img : (plat_image){ 0 };
    j->ok = ok;
}

static void worker_loop(void) {
    for (;;) {
        LT_LOCK(&g_mu);
        while (!g_head) LT_WAIT(&g_cv, &g_mu);
        lthumb_job *j = g_head;
        g_head = j->next;
        if (!g_head) g_tail = NULL;
        j->next = NULL;
        j->queued = false;
        bool skip = j->orphan;
        LT_UNLOCK(&g_mu);
        if (skip) {   /* 还没开始就被取消：不解码 */
            job_free(j);
            continue;
        }
        decode(j);
        LT_LOCK(&g_mu);
        if (j->orphan) {
            LT_UNLOCK(&g_mu);
            job_free(j);
            continue;
        }
        j->done = true;
        LT_UNLOCK(&g_mu);
    }
}

#ifdef _WIN32
static DWORD WINAPI worker_main(LPVOID p) { (void)p; worker_loop(); return 0; }
static bool start_thread(void) { HANDLE h = CreateThread(NULL, 0, worker_main, NULL, 0, NULL); if (!h) return false; CloseHandle(h); return true; }
#else
static void *worker_main(void *p) { (void)p; worker_loop(); return NULL; }
static bool start_thread(void) {
    pthread_t t;
    if (pthread_create(&t, NULL, worker_main, NULL) != 0) return false;
    pthread_detach(t);
    return true;
}
#endif

static bool ensure_started(void) {
    if (g_started) return true;
    if (g_start_failed) return false;
#ifdef _WIN32
    InitializeCriticalSection(&g_mu);
    InitializeConditionVariable(&g_cv);
#else
    pthread_mutex_init(&g_mu, NULL);
    pthread_cond_init(&g_cv, NULL);
#endif
    if (!start_thread()) { g_start_failed = true; return false; }
    g_started = true;
    return true;
}

void lthumb_set_sync(bool on) { g_sync = on; }

lthumb_job *lthumb_submit(const char *path, int max_px) {
    if (!path || !path[0]) return NULL;
    lthumb_job *j = calloc(1, sizeof *j);
    if (!j) return NULL;
    j->path = strdup(path);
    j->max_px = max_px;
    if (!j->path) { free(j); return NULL; }
    if (g_sync || !ensure_started()) {   /* 同步模式，或线程起不来：就地解（退化为旧行为，不丢功能） */
        decode(j);
        j->done = true;
        return j;
    }
    LT_LOCK(&g_mu);
    j->queued = true;
    if (g_tail) g_tail->next = j; else g_head = j;
    g_tail = j;
    LT_SIGNAL(&g_cv);
    LT_UNLOCK(&g_mu);
    return j;
}

bool lthumb_poll(lthumb_job *j, bool *ok, plat_image *out) {
    if (!j) return false;
    bool fin;
    if (!g_started) fin = j->done;   /* 同步任务不进队列 */
    else { LT_LOCK(&g_mu); fin = j->done; LT_UNLOCK(&g_mu); }
    if (!fin) return false;
    if (ok) *ok = j->ok;
    if (out) { *out = j->img; memset(&j->img, 0, sizeof j->img); }
    job_free(j);
    return true;
}

void lthumb_cancel(lthumb_job *j) {
    if (!j) return;
    if (g_started) {
        LT_LOCK(&g_mu);
        bool pending = !j->done;
        if (pending) j->orphan = true;   /* worker 持有或排着：由它释放 */
        LT_UNLOCK(&g_mu);
        if (pending) return;
    }
    job_free(j);
}
