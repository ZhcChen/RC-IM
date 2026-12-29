/* 平台系统集成的公共逻辑（022 T051）：事件位合并与分发、通知点击队列、通知授权分支与参数校验、角标文本、
 * 单实例锁文件与激活通道名、关窗驻留开关、位置自动保存去抖、网络签名比较。
 * 不依赖 CUI 与系统窗口，ui_tests 直接测试（tests/ui_platform_shell_tests.c）；系统绑定经 platform_shell_internal.h 的钩子登记。 */
#include "platform_shell_internal.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <sched.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>
#endif

/* ---------------- 原子操作与自旋锁（事件很少，自旋足够） ---------------- */

#if defined(_MSC_VER)
static int atomic_or(volatile long *p, int v) { return (int)InterlockedOr(p, v); }
static int atomic_take(volatile long *p) { return (int)InterlockedExchange(p, 0); }
static void spin_lock(volatile long *l) { while (InterlockedExchange(l, 1)) Sleep(0); }
static void spin_unlock(volatile long *l) { InterlockedExchange(l, 0); }
static const plat_shell_hooks *hooks_load(const plat_shell_hooks *const volatile *p) {
    return (const plat_shell_hooks *)InterlockedCompareExchangePointer((void *volatile *)p, NULL, NULL);
}
static void hooks_store(const plat_shell_hooks *volatile *p, const plat_shell_hooks *h) {
    InterlockedExchangePointer((void *volatile *)p, (void *)h);
}
#else
static int atomic_or(volatile long *p, int v) { return (int)__atomic_fetch_or(p, (long)v, __ATOMIC_SEQ_CST); }
static int atomic_take(volatile long *p) { return (int)__atomic_exchange_n(p, 0L, __ATOMIC_SEQ_CST); }
static void spin_lock(volatile long *l) {
    while (__atomic_exchange_n(l, 1L, __ATOMIC_ACQUIRE)) {
#if defined(_WIN32)
        Sleep(0);
#else
        sched_yield();
#endif
    }
}
static void spin_unlock(volatile long *l) { __atomic_store_n(l, 0L, __ATOMIC_RELEASE); }
static const plat_shell_hooks *hooks_load(const plat_shell_hooks *const volatile *p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
static void hooks_store(const plat_shell_hooks *volatile *p, const plat_shell_hooks *h) { __atomic_store_n(p, h, __ATOMIC_RELEASE); }
#endif

/* ---------------- 状态 ---------------- */

#define CLICK_CAP 16

typedef struct click_item { char *id, *thread; } click_item;

static struct {
    volatile long pending;                     /* 待分发事件位 */
    void (*ev_cb)(int ev, void *user);
    void *ev_user;
    /* 钩子：指向调用方的静态表，原子读写（plat_sys_post 在系统线程读，plat_shell_start 在界面线程写） */
    const plat_shell_hooks *volatile hooks;
    /* 通知 */
    plat_notify_backend backend;               /* 测试替身 */
    bool has_backend;
    plat_notify_backend system;                /* 系统后端 */
    bool has_system;
    double last_auth_refresh;                  /* 上次因 DENIED / NOT_DETERMINED 投递触发的授权刷新（毫秒），<0 = 从未 */
    void (*click_cb)(const char *id, const char *thread, void *user);
    void *click_user;
    volatile long click_lock;
    click_item clicks[CLICK_CAP];
    int click_head, click_n;
    /* 托盘菜单命令（T052） */
    void (*tray_cb)(int id, void *user);
    void *tray_user;
    volatile long tray_lock;
    int tray_ids[CLICK_CAP];
    int tray_head, tray_n;
    /* 角标与关窗 */
    int badge;
    bool keep_running;
} S = { .last_auth_refresh = -1 };

static double (*g_test_clock)(void);   /* 测试替换的时钟（plat_shell_test_set_clock） */

static const plat_shell_hooks *hooks(void) {
    static const plat_shell_hooks none = { 0 };
    const plat_shell_hooks *h = hooks_load(&S.hooks);
    return h ? h : &none;
}

void plat__shell_set_hooks(const plat_shell_hooks *h) {
    hooks_store(&S.hooks, h);
    /* 登记前（plat_shell_start 之前）设置的角标在这里补设 */
    if (h && h->set_badge && S.badge > 0) {
        char t[8];
        plat_badge_text(S.badge, t, sizeof t);
        h->set_badge(t);
    }
}

void plat__shell_set_system_backend(const plat_notify_backend *b) {
    if (b) { S.system = *b; S.has_system = true; }
    else { memset(&S.system, 0, sizeof S.system); S.has_system = false; }
}

/* ---------------- 事件 ---------------- */

void plat_on_system_event(void (*cb)(int ev, void *user), void *user) {
    S.ev_cb = cb;
    S.ev_user = user;
}

int plat_sys_event_ws_reason(int ev) {
    if (ev == PLAT_EV_RESUMED) return 1;          /* CC_WS_NOW_RESUMED */
    if (ev == PLAT_EV_NETWORK_CHANGED) return 2;  /* CC_WS_NOW_NETWORK */
    return 0;
}

void plat_sys_post(int ev_bits) {
    ev_bits &= PLAT_EV_ALL;
    if (!ev_bits) return;
    atomic_or(&S.pending, ev_bits);
    { const plat_shell_hooks *hk = hooks(); if (hk->wake) hk->wake(); }
}

static void free_click(click_item *c) {
    free(c->id);
    free(c->thread);
    c->id = c->thread = NULL;
}

static char *dup_or_empty(const char *s) {
    size_t n = s ? strlen(s) : 0;
    char *d = malloc(n + 1);
    if (d) { if (n) memcpy(d, s, n); d[n] = 0; }
    return d;
}

void plat_notify_post_click(const char *id, const char *thread) {
    click_item it = { dup_or_empty(id), dup_or_empty(thread) };
    if (!it.id || !it.thread) { free_click(&it); return; }
    spin_lock(&S.click_lock);
    if (S.click_n == CLICK_CAP) {   /* 满了丢最旧的 */
        free_click(&S.clicks[S.click_head]);
        S.click_head = (S.click_head + 1) % CLICK_CAP;
        S.click_n--;
    }
    S.clicks[(S.click_head + S.click_n) % CLICK_CAP] = it;
    S.click_n++;
    spin_unlock(&S.click_lock);
    { const plat_shell_hooks *hk = hooks(); if (hk->wake) hk->wake(); }
}

static bool take_click(click_item *out) {
    spin_lock(&S.click_lock);
    bool ok = S.click_n > 0;
    if (ok) {
        *out = S.clicks[S.click_head];
        S.clicks[S.click_head].id = S.clicks[S.click_head].thread = NULL;
        S.click_head = (S.click_head + 1) % CLICK_CAP;
        S.click_n--;
    }
    spin_unlock(&S.click_lock);
    return ok;
}

void plat_on_tray_command(void (*cb)(int id, void *user), void *user) {
    S.tray_cb = cb;
    S.tray_user = user;
}

void plat_tray_post_command(int id) {
    spin_lock(&S.tray_lock);
    if (S.tray_n == CLICK_CAP) {   /* 满了丢最旧的 */
        S.tray_head = (S.tray_head + 1) % CLICK_CAP;
        S.tray_n--;
    }
    S.tray_ids[(S.tray_head + S.tray_n) % CLICK_CAP] = id;
    S.tray_n++;
    spin_unlock(&S.tray_lock);
    { const plat_shell_hooks *hk = hooks(); if (hk->wake) hk->wake(); }
}

static bool take_tray(int *id) {
    spin_lock(&S.tray_lock);
    bool ok = S.tray_n > 0;
    if (ok) {
        *id = S.tray_ids[S.tray_head];
        S.tray_head = (S.tray_head + 1) % CLICK_CAP;
        S.tray_n--;
    }
    spin_unlock(&S.tray_lock);
    return ok;
}

int plat_shell_dispatch(void) {
    int ev = atomic_take(&S.pending);
    click_item c;
    bool restored = false;
    const plat_shell_hooks *hk = hooks();
    if ((ev & (PLAT_EV_ACTIVATE_REQUEST | PLAT_EV_REOPEN)) && hk->restore_window) {
        hk->restore_window();   /* 恢复窗口投递的 WINDOW_SHOWN 在下面的 late 里同一轮发出 */
        restored = true;
    }
    for (int bit = 1; bit <= PLAT_EV_ALL; bit <<= 1)
        if ((ev & bit) && S.ev_cb) S.ev_cb(bit, S.ev_user);
    while (take_click(&c)) {
        if (!restored && hk->restore_window) { hk->restore_window(); restored = true; }
        if (S.click_cb) S.click_cb(c.id, c.thread, S.click_user);
        free_click(&c);
    }
    int tid;
    while (take_tray(&tid))
        if (S.tray_cb) S.tray_cb(tid, S.tray_user);
    /* 恢复窗口（激活请求 / Dock 重开 / 点通知）时投递的 WINDOW_SHOWN 在本轮发出 */
    int late = atomic_take(&S.pending);
    for (int bit = 1; bit <= PLAT_EV_ALL; bit <<= 1)
        if ((late & bit) && S.ev_cb) S.ev_cb(bit, S.ev_user);
    return ev | late;
}

/* ---------------- 通知 ---------------- */

const char *plat_notify_auth_name(int auth) {
    switch (auth) {
    case PLAT_NOTIFY_AUTH_UNAVAILABLE: return "unavailable";
    case PLAT_NOTIFY_AUTH_UNKNOWN: return "unknown";
    case PLAT_NOTIFY_AUTH_NOT_DETERMINED: return "not-determined";
    case PLAT_NOTIFY_AUTH_DENIED: return "denied";
    case PLAT_NOTIFY_AUTH_AUTHORIZED: return "authorized";
    case PLAT_NOTIFY_AUTH_PROVISIONAL: return "provisional";
    default: return "invalid";
    }
}

int plat_notify_decide(int auth) {
    switch (auth) {
    case PLAT_NOTIFY_AUTH_AUTHORIZED:
    case PLAT_NOTIFY_AUTH_PROVISIONAL: return PLAT_NOTIFY_POSTED;
    case PLAT_NOTIFY_AUTH_DENIED: return PLAT_NOTIFY_DENIED;
    case PLAT_NOTIFY_AUTH_NOT_DETERMINED:
    case PLAT_NOTIFY_AUTH_UNKNOWN: return PLAT_NOTIFY_NEED_AUTH;
    default: return PLAT_NOTIFY_UNAVAILABLE;
    }
}

static const plat_notify_backend *backend(void) {
    if (S.has_backend) return &S.backend;
    return S.has_system ? &S.system : NULL;
}

void plat_notify_set_backend(const plat_notify_backend *b) {
    if (b) { S.backend = *b; S.has_backend = true; }
    else { memset(&S.backend, 0, sizeof S.backend); S.has_backend = false; }
}

int plat_notify_auth(void) {
    const plat_notify_backend *b = backend();
    return b && b->auth ? b->auth(b->user) : PLAT_NOTIFY_AUTH_UNAVAILABLE;
}

void plat_notify_refresh_auth(void) {
    const plat_notify_backend *b = backend();
    if (b && b->refresh_auth) b->refresh_auth(b->user);
}

void plat_notify_request_auth(void) {
    const plat_notify_backend *b = backend();
    if (!b) return;
    /* 只在“未决定”（或启动时异步查询还没回来）时申请：拒绝过的不再打扰（系统也不会再弹），已授权的不用。
     * 系统对已决定的申请不会弹框，只回调当前结果，所以 UNKNOWN 时申请也安全。 */
    int a = b->auth ? b->auth(b->user) : PLAT_NOTIFY_AUTH_UNAVAILABLE;
    if (a != PLAT_NOTIFY_AUTH_NOT_DETERMINED && a != PLAT_NOTIFY_AUTH_UNKNOWN) return;
    if (b->request_auth) b->request_auth(b->user);
}

/* 严格 UTF-8（同链接白名单：拒绝过长编码、代理区、截断）；只检查，不改写。 */
static bool utf8_ok(const char *s, size_t max) {
    const unsigned char *p = (const unsigned char *)s;
    size_t len = 0;
    while (p[len]) {
        if (++len > max) return false;
    }
    while (*p) {
        unsigned c = *p, cp;
        int n;
        if (c < 0x80) { p++; continue; }
        if (c >= 0xc2 && c <= 0xdf) { n = 1; cp = c & 0x1f; }
        else if (c >= 0xe0 && c <= 0xef) { n = 2; cp = c & 0x0f; }
        else if (c >= 0xf0 && c <= 0xf4) { n = 3; cp = c & 0x07; }
        else return false;
        for (int i = 1; i <= n; i++) {
            if ((p[i] & 0xc0) != 0x80) return false;
            cp = (cp << 6) | (p[i] & 0x3f);
        }
        if ((n == 2 && cp < 0x800) || (n == 3 && (cp < 0x10000 || cp > 0x10ffff)) || (cp >= 0xd800 && cp <= 0xdfff))
            return false;
        p += n + 1;
    }
    return true;
}

int plat_notify_post(const plat_notification *n) {
    if (!n || !n->id || !*n->id || !n->title || !*n->title) return PLAT_NOTIFY_INVALID;
    if (!utf8_ok(n->id, PLAT_NOTIFY_ID_MAX) || !utf8_ok(n->title, PLAT_NOTIFY_TITLE_MAX)) return PLAT_NOTIFY_INVALID;
    if (n->body && !utf8_ok(n->body, PLAT_NOTIFY_BODY_MAX)) return PLAT_NOTIFY_INVALID;
    if (n->thread && !utf8_ok(n->thread, PLAT_NOTIFY_ID_MAX)) return PLAT_NOTIFY_INVALID;
    const plat_notify_backend *b = backend();
    if (!b || !b->post) return PLAT_NOTIFY_UNAVAILABLE;
    int auth = b->auth ? b->auth(b->user) : PLAT_NOTIFY_AUTH_UNAVAILABLE;
    int r = plat_notify_decide(auth);
    if (r != PLAT_NOTIFY_POSTED) {
        /* 拒绝 / 未决定时节流刷新：用户可能已在系统设置里打开了通知，不刷新就永远停在 DENIED */
        if ((auth == PLAT_NOTIFY_AUTH_DENIED || auth == PLAT_NOTIFY_AUTH_NOT_DETERMINED) && b->refresh_auth) {
            double now = plat__now_ms();
            if (S.last_auth_refresh < 0 || now - S.last_auth_refresh >= PLAT_NOTIFY_REFRESH_MIN_MS) {
                S.last_auth_refresh = now;
                b->refresh_auth(b->user);
            }
        }
        return r;
    }
    return b->post(n, b->user) ? PLAT_NOTIFY_POSTED : PLAT_NOTIFY_FAILED;
}

void plat_notify_remove_all(void) {
    const plat_notify_backend *b = backend();
    if (b && b->remove_all) b->remove_all(b->user);
}

void plat_on_notification_click(void (*cb)(const char *id, const char *thread, void *user), void *user) {
    S.click_cb = cb;
    S.click_user = user;
}

/* ---------------- 角标 ---------------- */

int plat_badge_text(int count, char *out, size_t cap) {
    if (!out || cap == 0) return -1;
    int n;
    if (count <= 0) n = snprintf(out, cap, "%s", "");
    else if (count > 99) n = snprintf(out, cap, "%s", "99+");
    else n = snprintf(out, cap, "%d", count);
    if (n < 0 || (size_t)n >= cap) { out[0] = 0; return -1; }
    return n;
}

void plat_badge_set_count(int count) {
    if (count < 0) count = 0;
    S.badge = count;
    char t[8];
    plat_badge_text(count, t, sizeof t);
    const plat_shell_hooks *hk = hooks();
    if (hk->set_badge) hk->set_badge(t);
}

int plat_badge_count(void) { return S.badge; }

/* ---------------- 关窗驻留开关 ---------------- */

void plat_set_close_keeps_running(bool on) { S.keep_running = on; }
bool plat_close_keeps_running(void) { return S.keep_running; }

/* ---------------- 位置自动保存去抖 ---------------- */

static bool same6(const int a[6], const int b[6]) { return memcmp(a, b, 6 * sizeof a[0]) == 0; }

bool plat_autosave_step(plat_autosave *a, const int cur[6], double now_ms, double settle_ms) {
    if (!a || !cur || cur[2] <= 0 || cur[3] <= 0) return false;
    if (a->has_last && same6(a->last, cur)) { a->has_pending = false; return false; }
    if (!a->has_pending || !same6(a->pending, cur)) {
        memcpy(a->pending, cur, sizeof a->pending);
        a->has_pending = true;
        a->pending_since = now_ms;
        return false;
    }
    return now_ms - a->pending_since >= settle_ms;
}

void plat_autosave_mark_saved(plat_autosave *a, const int cur[6]) {
    if (!a || !cur) return;
    memcpy(a->last, cur, sizeof a->last);
    a->has_last = true;
    a->has_pending = false;
}

/* ---------------- 网络签名 ---------------- */

static bool same_sig(const plat_net_sig *a, const plat_net_sig *b) {
    return a->status == b->status && a->ifaces == b->ifaces && a->ipv4 == b->ipv4 && a->ipv6 == b->ipv6 &&
           a->expensive == b->expensive && a->constrained == b->constrained && a->detail == b->detail;
}

uint64_t plat_net_hash(uint64_t h, const void *data, size_t n) {
    const unsigned char *p = data;
    for (size_t i = 0; i < n; i++) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

void plat_debounce_touch(plat_debounce *d, double now_ms) {
    if (!d) return;
    if (!d->pending) d->first_ms = now_ms;
    d->pending = true;
    d->last_ms = now_ms;
}

double plat_debounce_wait(const plat_debounce *d, double now_ms, double quiet_ms, double max_ms) {
    if (!d || !d->pending) return -1;
    double a = d->last_ms + quiet_ms - now_ms, b = d->first_ms + max_ms - now_ms;
    double w = a < b ? a : b;
    return w > 0 ? w : 0;
}

bool plat_debounce_take(plat_debounce *d, double now_ms, double quiet_ms, double max_ms) {
    if (plat_debounce_wait(d, now_ms, quiet_ms, max_ms) != 0) return false;
    d->pending = false;
    return true;
}

bool plat_activity_foreground(const plat_activity *a) {
    return a && a->has_window && a->app_active && !a->app_hidden && a->window_visible && !a->window_minimized &&
           a->window_key;
}

bool plat_net_watch_update(plat_net_watch *w, const plat_net_sig *s) {
    if (!w || !s) return false;
    bool changed = w->has_last && !same_sig(&w->last, s);
    w->last = *s;
    w->has_last = true;
    return changed;
}

/* ---------------- 单实例 ---------------- */

bool plat_instance_channel(const char *lock_path, char *out, size_t cap) {
    if (!lock_path || !*lock_path || !out) return false;
    uint64_t h = 1469598103934665603ULL;   /* FNV-1a 64 */
    for (const unsigned char *p = (const unsigned char *)lock_path; *p; p++) {
        unsigned c = *p;
#if defined(_WIN32)
        if (c == '\\') c = '/';                       /* Windows 路径不区分分隔符与大小写 */
        if (c >= 'A' && c <= 'Z') c += 32;
#endif
        h ^= c;
        h *= 1099511628211ULL;
    }
    int n = snprintf(out, cap, "com.redcode.chatly.activate.%016llx", (unsigned long long)h);
    return n > 0 && (size_t)n < cap;
}

struct plat_instance_lock {
#if defined(_WIN32)
    HANDLE h;
#else
    int fd;
#endif
};

plat_instance_lock *plat_instance_lock_try(const char *path, int *result) {
    int dummy;
    if (!result) result = &dummy;
    *result = PLAT_INSTANCE_ERROR;
    if (!path || !*path) return NULL;
#if defined(_WIN32)
    int wn = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    if (wn <= 0) return NULL;
    wchar_t *w = malloc((size_t)wn * sizeof *w);
    if (!w) return NULL;
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, w, wn);
    /* 共享读写打开（让第二个实例能打开后再按锁判断），不继承给子进程 */
    HANDLE h = CreateFileW(w, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    /* 锁文件末尾之外的 1 字节（偏移 4 GiB）：独占锁会挡住别的句柄读被锁区间，锁在内容之外，PID 仍可读 */
    OVERLAPPED ov;
    memset(&ov, 0, sizeof ov);
    ov.OffsetHigh = 1;
    if (!LockFileEx(h, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &ov)) {
        DWORD e = GetLastError();
        CloseHandle(h);
        if (e == ERROR_LOCK_VIOLATION || e == ERROR_IO_PENDING) *result = PLAT_INSTANCE_SECONDARY;
        return NULL;
    }
    plat_instance_lock *l = malloc(sizeof *l);
    if (!l) { UnlockFileEx(h, 0, 1, 0, &ov); CloseHandle(h); return NULL; }
    l->h = h;
    /* 写入 PID 便于诊断 */
    char pid[32];
    int pn = snprintf(pid, sizeof pid, "%lu\n", (unsigned long)GetCurrentProcessId());
    DWORD wr;
    SetFilePointer(h, 0, NULL, FILE_BEGIN);
    WriteFile(h, pid, (DWORD)pn, &wr, NULL);
    SetEndOfFile(h);
#else
    int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) return NULL;
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        int e = errno;
        close(fd);
        if (e == EWOULDBLOCK || e == EAGAIN) *result = PLAT_INSTANCE_SECONDARY;
        return NULL;
    }
    plat_instance_lock *l = malloc(sizeof *l);
    if (!l) { close(fd); return NULL; }
    l->fd = fd;
    char pid[32];
    int pn = snprintf(pid, sizeof pid, "%ld\n", (long)getpid());
    if (ftruncate(fd, 0) == 0 && pn > 0) (void)!write(fd, pid, (size_t)pn);
#endif
    *result = PLAT_INSTANCE_PRIMARY;
    return l;
}

plat_instance_lock *plat_instance_acquire(const char *path, const char *channel, const plat_instance_ops *ops, int *result) {
    int dummy;
    if (!result) result = &dummy;
    plat_instance_lock *l = plat_instance_lock_try(path, result);
    if (*result != PLAT_INSTANCE_SECONDARY || !ops || !ops->signal) return l;
    if (ops->signal(channel, ops->user)) return NULL;
    /* 发不出去：主实例可能正在退出（已停止监听、还没放锁）或刚取锁还没开始监听。等一会儿再取锁：
     * 取到了就自己当主实例，否则再发一次（仍失败也按副实例退出，让用户再点一次）。 */
    if (ops->sleep_ms) ops->sleep_ms(PLAT_INSTANCE_RETRY_MS, ops->user);
    l = plat_instance_lock_try(path, result);
    if (*result == PLAT_INSTANCE_SECONDARY) (void)ops->signal(channel, ops->user);
    return l;
}

void plat_instance_lock_release(plat_instance_lock *l) {
    if (!l) return;
#if defined(_WIN32)
    OVERLAPPED ov;
    memset(&ov, 0, sizeof ov);
    ov.OffsetHigh = 1;
    UnlockFileEx(l->h, 0, 1, 0, &ov);
    CloseHandle(l->h);
#else
    flock(l->fd, LOCK_UN);
    close(l->fd);
#endif
    free(l);
}

/* ---------------- 时钟与测试复位 ---------------- */

double plat__now_ms(void) {
    if (g_test_clock) return g_test_clock();
#if defined(_WIN32)
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
#endif
}

void plat_shell_test_reset(void) {
    click_item c;
    while (take_click(&c)) free_click(&c);
    atomic_take(&S.pending);
    S.ev_cb = NULL;
    S.ev_user = NULL;
    S.click_cb = NULL;
    S.click_user = NULL;
    int tid;
    while (take_tray(&tid)) {}
    S.tray_cb = NULL;
    S.tray_user = NULL;
    plat_notify_set_backend(NULL);
    S.badge = 0;
    S.keep_running = false;
    S.last_auth_refresh = -1;
}

void plat_shell_test_set_clock(double (*now_ms)(void)) { g_test_clock = now_ms; }

/* ---------------- 应用身份（022 T060：三种编译版本的显示名与通知归属） ---------------- */

static char g_app_name[64] = "Chatly";
static char g_app_id_suffix[16] = "";

static bool id_suffix_ok(const char *s) {
    if (!s) return true;
    size_t n = strlen(s);
    if (n >= sizeof g_app_id_suffix) return false;
    for (size_t i = 0; i < n; i++)
        if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9'))) return false;
    return true;
}

bool plat_set_app_identity(const char *display_name, const char *id_suffix) {
    if (!display_name || !*display_name || strlen(display_name) >= sizeof g_app_name || !utf8_ok(display_name, sizeof g_app_name) ||
        !id_suffix_ok(id_suffix))
        return false;
    snprintf(g_app_name, sizeof g_app_name, "%s", display_name);
    snprintf(g_app_id_suffix, sizeof g_app_id_suffix, "%s", id_suffix ? id_suffix : "");
    return true;
}

const char *plat_app_display_name(void) { return g_app_name; }
const char *plat_app_id_suffix(void) { return g_app_id_suffix; }
