/* 平台系统集成纯逻辑单测（022 T051）：事件合并与分发（含跨线程投递）、通知点击队列、通知授权分支与参数校验（测试替身后端，
 * 不碰系统通知中心）、角标文本、单实例锁文件（同进程两次打开 + POSIX 子进程）、激活通道名、关窗驻留开关、
 * 位置自动保存去抖、网络签名比较。不开窗口、不发真实通知；锁文件只用构建目录下的临时文件。 */
#include "platform/platform_shell_internal.h"
#include "paths.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "ui_check.h"

void test_shell_events(void);
void test_shell_events_threads(void);
void test_shell_notify(void);
void test_shell_badge_close(void);
void test_shell_instance(void);
void test_shell_autosave_net(void);
void test_shell_tray_logic(void);

/* ---------------- 事件 ---------------- */

static int g_seen[16], g_seen_n, g_wakes, g_restores;
static void on_ev(int ev, void *user) {
    (void)user;
    if (g_seen_n < 16) g_seen[g_seen_n++] = ev;
}
static void fake_wake(void) { g_wakes++; }
static void fake_restore(void) {
    g_restores++;
    plat_sys_post(PLAT_EV_WINDOW_SHOWN);   /* 同真实 plat_window_show：恢复隐藏窗口时投递 SHOWN */
}
static char g_badge[8];
static void fake_badge(const char *t) { snprintf(g_badge, sizeof g_badge, "%s", t); }

static void reset(void) {
    plat_shell_test_reset();
    static const plat_shell_hooks h = { fake_wake, fake_restore, fake_badge };
    plat__shell_set_hooks(&h);
    plat__shell_set_system_backend(NULL);
    g_seen_n = g_wakes = g_restores = 0;
    g_badge[0] = 0;
}

void test_shell_events(void) {
    reset();
    plat_on_system_event(on_ev, NULL);
    CHECK(plat_shell_dispatch() == 0 && g_seen_n == 0);

    /* 合并：两次网络变化 + 一次唤醒 → 各回调一次，按位从小到大 */
    plat_sys_post(PLAT_EV_NETWORK_CHANGED);
    plat_sys_post(PLAT_EV_NETWORK_CHANGED | PLAT_EV_RESUMED);
    CHECK(g_wakes == 2);
    CHECK(plat_shell_dispatch() == (PLAT_EV_RESUMED | PLAT_EV_NETWORK_CHANGED));
    CHECK(g_seen_n == 2 && g_seen[0] == PLAT_EV_RESUMED && g_seen[1] == PLAT_EV_NETWORK_CHANGED);
    CHECK(plat_shell_dispatch() == 0 && g_seen_n == 2);   /* 已取走 */

    /* 越界位被忽略，不唤醒 */
    plat_sys_post(1 << 20);
    plat_sys_post(0);
    CHECK(g_wakes == 2 && plat_shell_dispatch() == 0);

    /* 重连原因映射（与 chatly_core.h 的 CC_WS_NOW_RESUMED=1、CC_WS_NOW_NETWORK=2 对齐） */
    CHECK(plat_sys_event_ws_reason(PLAT_EV_RESUMED) == 1);
    CHECK(plat_sys_event_ws_reason(PLAT_EV_NETWORK_CHANGED) == 2);
    CHECK(plat_sys_event_ws_reason(PLAT_EV_REOPEN) == 0 && plat_sys_event_ws_reason(PLAT_EV_RESUMED | PLAT_EV_NETWORK_CHANGED) == 0);

    /* 激活请求 / Dock 重开：先恢复窗口（只一次），恢复时投递的 SHOWN 在同一轮发出 */
    g_seen_n = 0;
    plat_sys_post(PLAT_EV_ACTIVATE_REQUEST | PLAT_EV_REOPEN);
    int got = plat_shell_dispatch();
    CHECK(g_restores == 1);
    CHECK(got == (PLAT_EV_ACTIVATE_REQUEST | PLAT_EV_REOPEN | PLAT_EV_WINDOW_SHOWN));
    CHECK(g_seen_n == 3 && g_seen[0] == PLAT_EV_ACTIVATE_REQUEST && g_seen[1] == PLAT_EV_REOPEN && g_seen[2] == PLAT_EV_WINDOW_SHOWN);

    /* 没有回调也要清掉待分发位 */
    plat_on_system_event(NULL, NULL);
    plat_sys_post(PLAT_EV_RESUMED);
    CHECK(plat_shell_dispatch() == PLAT_EV_RESUMED);
    plat_on_system_event(on_ev, NULL);
    g_seen_n = 0;
    CHECK(plat_shell_dispatch() == 0 && g_seen_n == 0);
    reset();
}

/* 跨线程投递：4 个线程各投 2000 次不同位，最后合并结果正确、不丢位 */
#define POSTS 2000
#if defined(_WIN32)
static DWORD WINAPI poster(LPVOID p) {
    int bit = (int)(intptr_t)p;
    for (int i = 0; i < POSTS; i++) plat_sys_post(bit);
    return 0;
}
#else
static void *poster(void *p) {
    int bit = (int)(intptr_t)p;
    for (int i = 0; i < POSTS; i++) plat_sys_post(bit);
    return NULL;
}
#endif

static volatile long g_wake_atomic;
static void atomic_wake(void) {
#if defined(_WIN32)
    InterlockedIncrement(&g_wake_atomic);
#else
    __atomic_add_fetch(&g_wake_atomic, 1, __ATOMIC_SEQ_CST);
#endif
}

void test_shell_events_threads(void) {
    reset();
    static const plat_shell_hooks h = { atomic_wake, NULL, NULL };
    plat__shell_set_hooks(&h);
    g_wake_atomic = 0;
    int bits[4] = { PLAT_EV_RESUMED, PLAT_EV_NETWORK_CHANGED, PLAT_EV_ACTIVATE_REQUEST, PLAT_EV_NOTIFY_AUTH_CHANGED };
    int total = 0;
#if defined(_WIN32)
    HANDLE t[4];
    for (int i = 0; i < 4; i++) t[i] = CreateThread(NULL, 0, poster, (LPVOID)(intptr_t)bits[i], 0, NULL);
    for (int i = 0; i < 4; i++) {
        /* 主线程边收边分发，模拟界面循环 */
        total |= plat_shell_dispatch();
    }
    WaitForMultipleObjects(4, t, TRUE, INFINITE);
    for (int i = 0; i < 4; i++) CloseHandle(t[i]);
#else
    pthread_t t[4];
    for (int i = 0; i < 4; i++) pthread_create(&t[i], NULL, poster, (void *)(intptr_t)bits[i]);
    for (int i = 0; i < 4; i++) total |= plat_shell_dispatch();
    for (int i = 0; i < 4; i++) pthread_join(t[i], NULL);
#endif
    total |= plat_shell_dispatch();
    CHECK(total == (bits[0] | bits[1] | bits[2] | bits[3]));
    CHECK(g_wake_atomic == 4 * POSTS);
    CHECK(plat_shell_dispatch() == 0);
    reset();
}

/* ---------------- 通知（测试替身后端） ---------------- */

typedef struct fake_nc {
    int auth, posts, requests, refreshes, removes;
    bool post_ok;
    char last_id[64], last_title[64], last_body[64], last_thread[64];
    bool last_silent;
} fake_nc;

static int fk_auth(void *u) { return ((fake_nc *)u)->auth; }
static void fk_refresh(void *u) { ((fake_nc *)u)->refreshes++; plat_sys_post(PLAT_EV_NOTIFY_AUTH_CHANGED); }
static void fk_request(void *u) {
    fake_nc *f = u;
    f->requests++;
    f->auth = PLAT_NOTIFY_AUTH_AUTHORIZED;   /* 模拟用户点了允许 */
    plat_sys_post(PLAT_EV_NOTIFY_AUTH_CHANGED);
}
static bool fk_post(const plat_notification *n, void *u) {
    fake_nc *f = u;
    f->posts++;
    snprintf(f->last_id, sizeof f->last_id, "%s", n->id);
    snprintf(f->last_title, sizeof f->last_title, "%s", n->title);
    snprintf(f->last_body, sizeof f->last_body, "%s", n->body ? n->body : "");
    snprintf(f->last_thread, sizeof f->last_thread, "%s", n->thread ? n->thread : "");
    f->last_silent = n->silent;
    return f->post_ok;
}
static void fk_remove(void *u) { ((fake_nc *)u)->removes++; }

static char g_click_id[64], g_click_thread[64], g_first_click[64];
static int g_clicks;
static void on_click(const char *id, const char *thread, void *user) {
    (void)user;
    if (++g_clicks == 1) snprintf(g_first_click, sizeof g_first_click, "%s", id);
    snprintf(g_click_id, sizeof g_click_id, "%s", id);
    snprintf(g_click_thread, sizeof g_click_thread, "%s", thread);
}

/* 授权被拒后用户在系统设置里打开：投递遇到 DENIED / NOT_DETERMINED 时节流刷新，刷新后下一条照常发出 */
static double g_fake_now;
static double fake_clock(void) { return g_fake_now; }

static void notify_auth_throttle(void) {
    reset();
    plat_shell_test_set_clock(fake_clock);
    g_fake_now = 1000;
    fake_nc f = { .auth = PLAT_NOTIFY_AUTH_DENIED, .post_ok = true };
    plat_notify_backend b = { fk_auth, fk_refresh, fk_request, fk_post, fk_remove, &f };
    plat_notify_set_backend(&b);
    plat_on_system_event(on_ev, NULL);
    plat_notification n = { .id = "m1", .title = "t" };
    CHECK(plat_notify_post(&n) == PLAT_NOTIFY_DENIED && f.refreshes == 1 && f.posts == 0);   /* 第一次就刷新 */
    CHECK(plat_shell_dispatch() == PLAT_EV_NOTIFY_AUTH_CHANGED);
    g_fake_now += PLAT_NOTIFY_REFRESH_MIN_MS - 1;
    CHECK(plat_notify_post(&n) == PLAT_NOTIFY_DENIED && f.refreshes == 1);   /* 节流期内不再刷新 */
    g_fake_now += 1;
    CHECK(plat_notify_post(&n) == PLAT_NOTIFY_DENIED && f.refreshes == 2);   /* 满间隔再刷新 */
    /* 用户在系统设置里打开了：刷新拿到新状态后下一条发出 */
    f.auth = PLAT_NOTIFY_AUTH_AUTHORIZED;
    CHECK(plat_notify_post(&n) == PLAT_NOTIFY_POSTED && f.posts == 1 && f.refreshes == 2);   /* 已授权不刷新 */
    /* 未决定也节流刷新；UNKNOWN（查询中）不刷新 */
    f.auth = PLAT_NOTIFY_AUTH_NOT_DETERMINED;
    g_fake_now += PLAT_NOTIFY_REFRESH_MIN_MS;
    CHECK(plat_notify_post(&n) == PLAT_NOTIFY_NEED_AUTH && f.refreshes == 3);
    f.auth = PLAT_NOTIFY_AUTH_UNKNOWN;
    g_fake_now += PLAT_NOTIFY_REFRESH_MIN_MS;
    CHECK(plat_notify_post(&n) == PLAT_NOTIFY_NEED_AUTH && f.refreshes == 3);
    /* 参数不合法时不触发刷新 */
    f.auth = PLAT_NOTIFY_AUTH_DENIED;
    CHECK(plat_notify_post(&(plat_notification){ .id = "x" }) == PLAT_NOTIFY_INVALID && f.refreshes == 3);
    /* 后端没有刷新函数也不崩 */
    plat_notify_backend nb = { fk_auth, NULL, NULL, fk_post, NULL, &f };
    plat_notify_set_backend(&nb);
    CHECK(plat_notify_post(&n) == PLAT_NOTIFY_DENIED);
    /* test_reset 清掉节流：立即可再刷新 */
    plat_shell_test_reset();
    plat_notify_set_backend(&b);
    CHECK(plat_notify_post(&n) == PLAT_NOTIFY_DENIED && f.refreshes == 4);
    plat_shell_test_set_clock(NULL);
    reset();
}

void test_shell_notify(void) {
    reset();
    /* 授权分支（纯逻辑） */
    CHECK(plat_notify_decide(PLAT_NOTIFY_AUTH_AUTHORIZED) == PLAT_NOTIFY_POSTED);
    CHECK(plat_notify_decide(PLAT_NOTIFY_AUTH_PROVISIONAL) == PLAT_NOTIFY_POSTED);
    CHECK(plat_notify_decide(PLAT_NOTIFY_AUTH_DENIED) == PLAT_NOTIFY_DENIED);
    CHECK(plat_notify_decide(PLAT_NOTIFY_AUTH_NOT_DETERMINED) == PLAT_NOTIFY_NEED_AUTH);
    CHECK(plat_notify_decide(PLAT_NOTIFY_AUTH_UNKNOWN) == PLAT_NOTIFY_NEED_AUTH);
    CHECK(plat_notify_decide(PLAT_NOTIFY_AUTH_UNAVAILABLE) == PLAT_NOTIFY_UNAVAILABLE);
    CHECK(plat_notify_decide(99) == PLAT_NOTIFY_UNAVAILABLE);
    CHECK_STR(plat_notify_auth_name(PLAT_NOTIFY_AUTH_NOT_DETERMINED), "not-determined");
    CHECK_STR(plat_notify_auth_name(PLAT_NOTIFY_AUTH_PROVISIONAL), "provisional");
    CHECK_STR(plat_notify_auth_name(-1), "invalid");

    plat_notification ok = { .id = "m1", .title = "群聊", .body = "你好", .thread = "room-1" };
    /* 没有任何后端：不可用 */
    CHECK(plat_notify_auth() == PLAT_NOTIFY_AUTH_UNAVAILABLE);
    CHECK(plat_notify_post(&ok) == PLAT_NOTIFY_UNAVAILABLE);
    plat_notify_request_auth();   /* 不崩 */
    plat_notify_remove_all();

    fake_nc f = { .auth = PLAT_NOTIFY_AUTH_NOT_DETERMINED, .post_ok = true };
    plat_notify_backend b = { fk_auth, fk_refresh, fk_request, fk_post, fk_remove, &f };
    plat_notify_set_backend(&b);
    /* 未决定：不发，申请授权一次 */
    CHECK(plat_notify_post(&ok) == PLAT_NOTIFY_NEED_AUTH && f.posts == 0);
    plat_on_system_event(on_ev, NULL);
    plat_notify_request_auth();
    CHECK(f.requests == 1 && plat_notify_auth() == PLAT_NOTIFY_AUTH_AUTHORIZED);
    CHECK(plat_shell_dispatch() == PLAT_EV_NOTIFY_AUTH_CHANGED);
    /* 已授权后不再申请 */
    plat_notify_request_auth();
    CHECK(f.requests == 1);
    /* 已授权：交给后端，字段原样 */
    CHECK(plat_notify_post(&ok) == PLAT_NOTIFY_POSTED && f.posts == 1);
    CHECK_STR(f.last_id, "m1");
    CHECK_STR(f.last_title, "群聊");
    CHECK_STR(f.last_body, "你好");
    CHECK_STR(f.last_thread, "room-1");
    CHECK(!f.last_silent);
    /* body、thread 可空 */
    plat_notification minimal = { .id = "m2", .title = "t", .silent = true };
    CHECK(plat_notify_post(&minimal) == PLAT_NOTIFY_POSTED && f.last_silent && f.last_body[0] == 0);
    /* 系统拒收 */
    f.post_ok = false;
    CHECK(plat_notify_post(&ok) == PLAT_NOTIFY_FAILED);
    f.post_ok = true;
    /* 拒绝：不发，也不再申请 */
    f.auth = PLAT_NOTIFY_AUTH_DENIED;
    int before = f.posts;
    CHECK(plat_notify_post(&ok) == PLAT_NOTIFY_DENIED && f.posts == before);
    plat_notify_request_auth();
    CHECK(f.requests == 1);
    f.auth = PLAT_NOTIFY_AUTH_AUTHORIZED;
    /* 启动时异步查询还没回来（UNKNOWN）也申请：登录后立刻调用不会被跳过 */
    f.auth = PLAT_NOTIFY_AUTH_UNKNOWN;
    CHECK(plat_notify_post(&ok) == PLAT_NOTIFY_NEED_AUTH);
    plat_notify_request_auth();
    CHECK(f.requests == 2 && plat_notify_auth() == PLAT_NOTIFY_AUTH_AUTHORIZED);
    CHECK(plat_shell_dispatch() == PLAT_EV_NOTIFY_AUTH_CHANGED);
    /* 不可用时不申请 */
    f.auth = PLAT_NOTIFY_AUTH_UNAVAILABLE;
    plat_notify_request_auth();
    CHECK(f.requests == 2);
    f.auth = PLAT_NOTIFY_AUTH_AUTHORIZED;

    /* 参数校验 */
    CHECK(plat_notify_post(NULL) == PLAT_NOTIFY_INVALID);
    CHECK(plat_notify_post(&(plat_notification){ .title = "x" }) == PLAT_NOTIFY_INVALID);
    CHECK(plat_notify_post(&(plat_notification){ .id = "", .title = "x" }) == PLAT_NOTIFY_INVALID);
    CHECK(plat_notify_post(&(plat_notification){ .id = "a" }) == PLAT_NOTIFY_INVALID);
    CHECK(plat_notify_post(&(plat_notification){ .id = "a", .title = "" }) == PLAT_NOTIFY_INVALID);
    CHECK(plat_notify_post(&(plat_notification){ .id = "a", .title = "\xff" }) == PLAT_NOTIFY_INVALID);
    CHECK(plat_notify_post(&(plat_notification){ .id = "a", .title = "x", .body = "\xe4\xbd" }) == PLAT_NOTIFY_INVALID);
    CHECK(plat_notify_post(&(plat_notification){ .id = "a", .title = "x", .thread = "\xed\xa0\x80" }) == PLAT_NOTIFY_INVALID);
    char *big = malloc(PLAT_NOTIFY_BODY_MAX + 2);
    memset(big, 'a', PLAT_NOTIFY_BODY_MAX);
    big[PLAT_NOTIFY_BODY_MAX] = 0;
    CHECK(plat_notify_post(&(plat_notification){ .id = "a", .title = "x", .body = big }) == PLAT_NOTIFY_POSTED);
    big[PLAT_NOTIFY_BODY_MAX] = 'a';
    big[PLAT_NOTIFY_BODY_MAX + 1] = 0;
    CHECK(plat_notify_post(&(plat_notification){ .id = "a", .title = "x", .body = big }) == PLAT_NOTIFY_INVALID);
    free(big);
    CHECK(plat_notify_post(&(plat_notification){ .id = "a", .title = "\xf0\x9f\x98\x80 表情" }) == PLAT_NOTIFY_POSTED);

    /* 刷新与清除走后端 */
    int refreshes0 = f.refreshes;
    plat_notify_refresh_auth();
    plat_notify_remove_all();
    CHECK(f.refreshes == refreshes0 + 1 && f.removes == 1);
    CHECK(plat_shell_dispatch() == PLAT_EV_NOTIFY_AUTH_CHANGED);   /* 刷新完成的事件 */

    /* 系统后端与替身：替身优先，取消替身后回到系统后端 */
    fake_nc sys = { .auth = PLAT_NOTIFY_AUTH_UNAVAILABLE, .post_ok = true };
    plat_notify_backend sb = { fk_auth, NULL, NULL, fk_post, NULL, &sys };
    plat__shell_set_system_backend(&sb);
    CHECK(plat_notify_auth() == PLAT_NOTIFY_AUTH_AUTHORIZED);
    plat_notify_set_backend(NULL);
    CHECK(plat_notify_auth() == PLAT_NOTIFY_AUTH_UNAVAILABLE);
    CHECK(plat_notify_post(&ok) == PLAT_NOTIFY_UNAVAILABLE && sys.posts == 0);
    plat_notify_refresh_auth();   /* 后端没有这个函数也不崩 */
    plat_notify_request_auth();
    plat__shell_set_system_backend(NULL);

    /* 点击队列：先恢复窗口，再按顺序回调；字符串复制保存 */
    plat_on_notification_click(on_click, NULL);
    g_clicks = 0;
    g_restores = 0;
    char id[8] = "m9";
    plat_notify_post_click(id, "room-9");
    id[0] = 'X';   /* 调用方的缓冲区改了不影响队列 */
    plat_notify_post_click("m10", NULL);
    CHECK(plat_shell_dispatch() == PLAT_EV_WINDOW_SHOWN);   /* 点通知恢复窗口投递的 SHOWN 同一轮发出 */
    CHECK(g_clicks == 2 && g_restores == 1);
    CHECK_STR(g_first_click, "m9");
    CHECK_STR(g_click_id, "m10");
    CHECK_STR(g_click_thread, "");
    /* 满 16 条丢最旧的 */
    g_clicks = 0;
    for (int i = 0; i < 20; i++) {
        char b2[16];
        snprintf(b2, sizeof b2, "c%d", i);
        plat_notify_post_click(b2, "r");
    }
    plat_shell_dispatch();
    CHECK(g_clicks == 16);
    CHECK_STR(g_first_click, "c4");
    CHECK_STR(g_click_id, "c19");
    plat_on_notification_click(NULL, NULL);
    plat_notify_post_click("lost", "r");
    plat_shell_dispatch();   /* 没回调也要出队释放 */
    plat_on_notification_click(on_click, NULL);
    g_clicks = 0;
    plat_shell_dispatch();
    CHECK(g_clicks == 0);
    reset();
    notify_auth_throttle();
}

/* ---------------- 角标与关窗开关 ---------------- */

void test_shell_badge_close(void) {
    reset();
    char t[8];
    CHECK(plat_badge_text(0, t, sizeof t) == 0 && t[0] == 0);
    CHECK(plat_badge_text(-5, t, sizeof t) == 0 && t[0] == 0);
    CHECK(plat_badge_text(1, t, sizeof t) == 1 && strcmp(t, "1") == 0);
    CHECK(plat_badge_text(99, t, sizeof t) == 2 && strcmp(t, "99") == 0);
    CHECK(plat_badge_text(100, t, sizeof t) == 3 && strcmp(t, "99+") == 0);
    CHECK(plat_badge_text(2147483647, t, sizeof t) == 3 && strcmp(t, "99+") == 0);
    CHECK(plat_badge_text(5, t, 1) == -1 && t[0] == 0);   /* 放不下 */
    CHECK(plat_badge_text(100, t, 3) == -1);
    CHECK(plat_badge_text(5, NULL, 4) == -1);

    plat_badge_set_count(7);
    CHECK(plat_badge_count() == 7);
    CHECK_STR(g_badge, "7");
    plat_badge_set_count(250);
    CHECK_STR(g_badge, "99+");
    plat_badge_set_count(-3);
    CHECK(plat_badge_count() == 0);
    CHECK_STR(g_badge, "");

    CHECK(!plat_close_keeps_running());
    plat_set_close_keeps_running(true);
    CHECK(plat_close_keeps_running());
    reset();
    CHECK(!plat_close_keeps_running() && plat_badge_count() == 0);

    /* plat_shell_start（登记钩子）之前设置的角标：登记时补设 */
    plat__shell_set_hooks(NULL);
    g_badge[0] = 0;
    plat_badge_set_count(12);
    CHECK(plat_badge_count() == 12 && g_badge[0] == 0);   /* 还没有钩子 */
    static const plat_shell_hooks h = { fake_wake, fake_restore, fake_badge };
    plat__shell_set_hooks(&h);
    CHECK_STR(g_badge, "12");
    reset();
    plat__shell_set_hooks(NULL);
    plat__shell_set_hooks(&h);   /* 角标为 0 时登记不动角标 */
    CHECK_STR(g_badge, "");

    /* 前台判断：每一项不满足都算“不在看” */
    plat_activity fg = { true, true, false, true, false, true };
    CHECK(plat_activity_foreground(&fg));
    plat_activity a = fg;
    a.has_window = false;
    CHECK(!plat_activity_foreground(&a));
    a = fg;
    a.app_active = false;
    CHECK(!plat_activity_foreground(&a));
    a = fg;
    a.app_hidden = true;                    /* Cmd-H */
    CHECK(!plat_activity_foreground(&a));
    a = fg;
    a.window_visible = false;               /* 关窗驻留后 NSApp 仍 isActive */
    CHECK(!plat_activity_foreground(&a));
    a = fg;
    a.window_minimized = true;
    CHECK(!plat_activity_foreground(&a));
    a = fg;
    a.window_key = false;                   /* 本程序其他窗口在前 */
    CHECK(!plat_activity_foreground(&a));
    CHECK(!plat_activity_foreground(NULL));
    reset();
}

/* ---------------- 单实例 ---------------- */

/* 临时文件放在可执行文件旁（构建目录），同 ui_platform_tests 的位置文件 */
static void scratch_path(char *out, size_t cap, const char *name) {
    char exe[1024];
    if (!chatly_exe_dir(exe, sizeof exe)) snprintf(exe, sizeof exe, ".");
#if defined(_WIN32)
    snprintf(out, cap, "%s/shell-test-%lu-%s", exe, (unsigned long)GetCurrentProcessId(), name);
#else
    snprintf(out, cap, "%s/shell-test-%ld-%s", exe, (long)getpid(), name);
#endif
}

/* 副实例发激活请求失败时的重试：等一会儿再取锁 */
typedef struct acq_fake {
    int signals, sleeps, slept_ms;
    bool signal_ok;
    plat_instance_lock *release_on_sleep;   /* 模拟主实例在等待期间退出 */
    char channel[96];
} acq_fake;
static bool acq_signal(const char *channel, void *u) {
    acq_fake *f = u;
    f->signals++;
    snprintf(f->channel, sizeof f->channel, "%s", channel);
    return f->signal_ok;
}
static void acq_sleep(int ms, void *u) {
    acq_fake *f = u;
    f->sleeps++;
    f->slept_ms += ms;
    if (f->release_on_sleep) { plat_instance_lock_release(f->release_on_sleep); f->release_on_sleep = NULL; }
}

static void instance_acquire_retry(const char *path) {
    int r = -1;
    /* 没人持锁：直接主实例，不发信号 */
    acq_fake f0 = { .signal_ok = true };
    plat_instance_ops ops0 = { acq_signal, acq_sleep, &f0 };
    plat_instance_lock *mine = plat_instance_acquire(path, "chan", &ops0, &r);
    CHECK(mine && r == PLAT_INSTANCE_PRIMARY && f0.signals == 0 && f0.sleeps == 0);
    /* 有人持锁、发送成功：副实例，不等待 */
    acq_fake f1 = { .signal_ok = true };
    plat_instance_ops ops1 = { acq_signal, acq_sleep, &f1 };
    CHECK(!plat_instance_acquire(path, "chan", &ops1, &r) && r == PLAT_INSTANCE_SECONDARY);
    CHECK(f1.signals == 1 && f1.sleeps == 0);
    CHECK_STR(f1.channel, "chan");
    /* 发送失败、主实例一直在：等 200 毫秒，再发一次，仍是副实例 */
    acq_fake f2 = { .signal_ok = false };
    plat_instance_ops ops2 = { acq_signal, acq_sleep, &f2 };
    CHECK(!plat_instance_acquire(path, "chan", &ops2, &r) && r == PLAT_INSTANCE_SECONDARY);
    CHECK(f2.signals == 2 && f2.sleeps == 1 && f2.slept_ms == PLAT_INSTANCE_RETRY_MS);
    /* 发送失败、主实例在等待期间退出（放锁）：本进程成为主实例，不再发信号 */
    acq_fake f3 = { .signal_ok = false, .release_on_sleep = mine };
    plat_instance_ops ops3 = { acq_signal, acq_sleep, &f3 };
    plat_instance_lock *l = plat_instance_acquire(path, "chan", &ops3, &r);
    CHECK(l && r == PLAT_INSTANCE_PRIMARY && f3.signals == 1 && f3.sleeps == 1);
    /* 没有 ops：同 plat_instance_lock_try */
    CHECK(!plat_instance_acquire(path, "chan", NULL, &r) && r == PLAT_INSTANCE_SECONDARY);
    plat_instance_lock_release(l);
    remove(path);
}

void test_shell_instance(void) {
    char a[64], b[64];
    CHECK(plat_instance_channel("/Users/x/Library/Application Support/Chatly/instance.lock", a, sizeof a));
    CHECK(plat_instance_channel("/Users/x/Library/Application Support/Chatly/instance.lock", b, sizeof b));
    CHECK_STR(a, b);
    CHECK(strncmp(a, "com.redcode.chatly.activate.", 28) == 0 && strlen(a) == 28 + 16);
    CHECK(plat_instance_channel("/Users/x/Library/Application Support/Chatly.dev/instance.lock", b, sizeof b));
    CHECK(strcmp(a, b) != 0);   /* Debug（dev 目录）与正式版互不影响 */
#if defined(_WIN32)
    CHECK(plat_instance_channel("C:\\Users\\X\\AppData\\Chatly\\instance.lock", a, sizeof a));
    CHECK(plat_instance_channel("c:/users/x/appdata/chatly/INSTANCE.LOCK", b, sizeof b));
    CHECK_STR(a, b);
#endif
    CHECK(!plat_instance_channel(NULL, a, sizeof a) && !plat_instance_channel("", a, sizeof a));
    CHECK(!plat_instance_channel("/x", a, 20));   /* 放不下 */

    char path[512];
    scratch_path(path, sizeof path, "instance.lock");
    int r1 = -1, r2 = -1, r3 = -1;
    plat_instance_lock *l1 = plat_instance_lock_try(path, &r1);
    CHECK(l1 && r1 == PLAT_INSTANCE_PRIMARY);
    /* 同进程再打开一次：flock / LockFileEx 按打开对象互斥，第二次是副实例 */
    plat_instance_lock *l2 = plat_instance_lock_try(path, &r2);
    CHECK(!l2 && r2 == PLAT_INSTANCE_SECONDARY);
#if !defined(_WIN32)
    /* 另一个进程同样拿不到 */
    pid_t pid = fork();
    if (pid == 0) {
        int r;
        plat_instance_lock *l = plat_instance_lock_try(path, &r);
        _exit(!l && r == PLAT_INSTANCE_SECONDARY ? 0 : 1);
    }
    int st = 0;
    CHECK(pid > 0 && waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0);
#endif
    /* 释放后可再取 */
    plat_instance_lock_release(l1);
    plat_instance_lock *l3 = plat_instance_lock_try(path, &r3);
    CHECK(l3 && r3 == PLAT_INSTANCE_PRIMARY);
    /* 锁文件里是本进程 PID */
    FILE *f = fopen(path, "rb");
    char buf[32] = { 0 };
    if (f) { (void)!fread(buf, 1, sizeof buf - 1, f); fclose(f); }
#if defined(_WIN32)
    CHECK(strtoul(buf, NULL, 10) == GetCurrentProcessId());
#else
    CHECK(strtol(buf, NULL, 10) == (long)getpid());
#endif
    plat_instance_lock_release(l3);
    plat_instance_lock_release(NULL);
    remove(path);

    instance_acquire_retry(path);

    /* 打不开（目录不存在）→ ERROR，不是 SECONDARY */
    int r4 = -1;
    CHECK(!plat_instance_lock_try("no-such-dir-t051/x/instance.lock", &r4) && r4 == PLAT_INSTANCE_ERROR);
    CHECK(!plat_instance_lock_try(NULL, &r4) && r4 == PLAT_INSTANCE_ERROR);
    CHECK(!plat_instance_lock_try("", NULL));
}

/* ---------------- 位置自动保存与网络签名 ---------------- */

void test_shell_autosave_net(void) {
    plat_autosave a;
    memset(&a, 0, sizeof a);
    int s1[6] = { 100, 80, 1280, 770, 0, 1 };
    int s2[6] = { 120, 80, 1280, 770, 0, 1 };
    /* 第一次出现：开始计时，不保存 */
    CHECK(!plat_autosave_step(&a, s1, 0, 1500));
    CHECK(!plat_autosave_step(&a, s1, 1499, 1500));
    CHECK(plat_autosave_step(&a, s1, 1500, 1500));
    plat_autosave_mark_saved(&a, s1);
    /* 已保存的不重复保存 */
    CHECK(!plat_autosave_step(&a, s1, 5000, 1500));
    CHECK(!plat_autosave_step(&a, s1, 99999, 1500));
    /* 拖动中不断变化：计时重来 */
    CHECK(!plat_autosave_step(&a, s2, 6000, 1500));
    int s3[6] = { 140, 80, 1280, 770, 0, 1 };
    CHECK(!plat_autosave_step(&a, s3, 7000, 1500));
    CHECK(!plat_autosave_step(&a, s3, 8000, 1500));
    CHECK(plat_autosave_step(&a, s3, 8500, 1500));
    plat_autosave_mark_saved(&a, s3);
    /* 变回已保存值：取消待保存 */
    CHECK(!plat_autosave_step(&a, s2, 9000, 1500));
    CHECK(!plat_autosave_step(&a, s3, 9100, 1500));
    CHECK(!plat_autosave_step(&a, s3, 20000, 1500));
    /* 最大化切换也算变化 */
    int s4[6] = { 140, 80, 1280, 770, 1, 1 };
    CHECK(!plat_autosave_step(&a, s4, 21000, 1500));
    CHECK(plat_autosave_step(&a, s4, 23000, 1500));
    /* 无效尺寸不保存 */
    int bad[6] = { 0, 0, 0, 770, 0, 1 };
    CHECK(!plat_autosave_step(&a, bad, 30000, 1500) && !plat_autosave_step(&a, bad, 40000, 1500));
    CHECK(!plat_autosave_step(NULL, s1, 0, 0) && !plat_autosave_step(&a, NULL, 0, 0));

    plat_net_watch w;
    memset(&w, 0, sizeof w);
    plat_net_sig wifi = { 1, 1, true, true, false, false };
    CHECK(!plat_net_watch_update(&w, &wifi));     /* 第一次只记录 */
    CHECK(!plat_net_watch_update(&w, &wifi));     /* 相同签名的重复回调不报告 */
    plat_net_sig off = { 0, 0, false, false, false, false };
    CHECK(plat_net_watch_update(&w, &off));       /* 断网 */
    CHECK(plat_net_watch_update(&w, &wifi));      /* 恢复 */
    plat_net_sig wired = { 1, 2, true, true, false, false };
    CHECK(plat_net_watch_update(&w, &wired));     /* 切换接口 */
    plat_net_sig v6only = { 1, 2, false, true, false, false };
    CHECK(plat_net_watch_update(&w, &v6only));    /* 地址族变化 */
    plat_net_sig hotspot = { 1, 2, false, true, true, false };
    CHECK(plat_net_watch_update(&w, &hotspot));   /* 变成按流量计费（个人热点） */
    plat_net_sig lowdata = { 1, 2, false, true, true, true };
    CHECK(plat_net_watch_update(&w, &lowdata));
    CHECK(!plat_net_watch_update(NULL, &wifi) && !plat_net_watch_update(&w, NULL));

    /* 细节散列：类型位都不变（VPN 下换 Wi-Fi、DHCP 换 IP、有线互切同类型）也算变化 */
    uint64_t h1 = plat_net_hash(PLAT_NET_HASH_INIT, "en0", 4), h2 = plat_net_hash(PLAT_NET_HASH_INIT, "en1", 4);
    CHECK(h1 != h2 && h1 == plat_net_hash(PLAT_NET_HASH_INIT, "en0", 4));
    CHECK(plat_net_hash(PLAT_NET_HASH_INIT, "", 0) == PLAT_NET_HASH_INIT);
    plat_net_sig vpn_a = { 1, 9, true, true, false, false, h1 };
    plat_net_sig vpn_b = { 1, 9, true, true, false, false, h2 };
    memset(&w, 0, sizeof w);
    CHECK(!plat_net_watch_update(&w, &vpn_a));
    CHECK(!plat_net_watch_update(&w, &vpn_a));
    CHECK(plat_net_watch_update(&w, &vpn_b));
    CHECK(!plat_net_watch_update(&w, &vpn_b));

    /* 去抖：安静 1500 毫秒到期；持续抖动最多推迟 5000 毫秒 */
    plat_debounce d;
    memset(&d, 0, sizeof d);
    CHECK(plat_debounce_wait(&d, 0, 1500, 5000) < 0 && !plat_debounce_take(&d, 0, 1500, 5000));
    plat_debounce_touch(&d, 100);
    CHECK(plat_debounce_wait(&d, 100, 1500, 5000) == 1500);
    plat_debounce_touch(&d, 1000);   /* 又来一次：从最后一次起算 */
    CHECK(plat_debounce_wait(&d, 1000, 1500, 5000) == 1500);
    CHECK(!plat_debounce_take(&d, 2499, 1500, 5000));
    CHECK(plat_debounce_take(&d, 2500, 1500, 5000));
    CHECK(!plat_debounce_take(&d, 2500, 1500, 5000) && plat_debounce_wait(&d, 9000, 1500, 5000) < 0);   /* 只到期一次 */
    /* 每 1 秒来一次（永不安静）：从第一次起 5 秒到期 */
    double t = 10000;
    plat_debounce_touch(&d, t);
    bool fired = false;
    for (int i = 1; i <= 10 && !fired; i++) {
        t = 10000 + i * 1000.0;
        plat_debounce_touch(&d, t);
        fired = plat_debounce_take(&d, t, 1500, 5000);
        if (fired) CHECK(t == 15000);
    }
    CHECK(fired);
    CHECK(plat_debounce_wait(NULL, 0, 1, 1) < 0);
    plat_debounce_touch(NULL, 0);   /* 不崩 */
}

/* ---------------- 托盘、自绘菜单与 Toast 纯逻辑（T052） ---------------- */

static int g_tray_ids[32], g_tray_n;
static void on_tray(int id, void *user) {
    (void)user;
    if (g_tray_n < 32) g_tray_ids[g_tray_n++] = id;
}

void test_shell_tray_logic(void) {
    reset();
    /* 参数检查 */
    plat_tray_item ok_items[] = { { 1, "Mostrar", false, false }, { 0, NULL, true, false }, { 2, "Salir", false, false } };
    plat_tray_desc d = { "Chatly", false, false, { 0 }, ok_items, 3 };
    CHECK(plat_tray_validate(&d) == PLAT_TRAY_OK);
    CHECK(plat_tray_validate(NULL) == PLAT_TRAY_INVALID);
    plat_tray_desc d0 = { NULL, true, false, { 0 }, NULL, 0 };
    CHECK(plat_tray_validate(&d0) == PLAT_TRAY_OK);   /* 没有菜单也可以（只有图标） */
    plat_tray_item dup[] = { { 1, "a", false, false }, { 1, "b", false, false } };
    plat_tray_desc dd = { NULL, false, false, { 0 }, dup, 2 };
    CHECK(plat_tray_validate(&dd) == PLAT_TRAY_INVALID);
    plat_tray_item zero[] = { { 0, "a", false, false } };
    plat_tray_desc dz = { NULL, false, false, { 0 }, zero, 1 };
    CHECK(plat_tray_validate(&dz) == PLAT_TRAY_INVALID);
    plat_tray_item empty[] = { { 3, "", false, false } };
    plat_tray_desc de = { NULL, false, false, { 0 }, empty, 1 };
    CHECK(plat_tray_validate(&de) == PLAT_TRAY_INVALID);
    plat_tray_item bad8[] = { { 3, "\xc3\x28", false, false } };
    plat_tray_desc db = { NULL, false, false, { 0 }, bad8, 1 };
    CHECK(plat_tray_validate(&db) == PLAT_TRAY_INVALID);
    plat_tray_desc dt = { "\xff", false, false, { 0 }, ok_items, 3 };
    CHECK(plat_tray_validate(&dt) == PLAT_TRAY_INVALID);
    plat_tray_desc dn = { NULL, false, false, { 0 }, ok_items, PLAT_TRAY_ITEMS_MAX + 1 };
    CHECK(plat_tray_validate(&dn) == PLAT_TRAY_INVALID);
    plat_tray_desc dneg = { NULL, false, false, { 0 }, ok_items, -1 };
    CHECK(plat_tray_validate(&dneg) == PLAT_TRAY_INVALID);
    char longl[PLAT_TRAY_LABEL_MAX + 2];
    memset(longl, 'x', sizeof longl - 1);
    longl[sizeof longl - 1] = 0;
    plat_tray_item lg[] = { { 4, longl, false, false } };
    plat_tray_desc dl = { NULL, false, false, { 0 }, lg, 1 };
    CHECK(plat_tray_validate(&dl) == PLAT_TRAY_INVALID);
    longl[PLAT_TRAY_LABEL_MAX] = 0;
    CHECK(plat_tray_validate(&dl) == PLAT_TRAY_OK);

    /* 菜单尺寸：与应用内菜单一致（1x：6 + 34 + 11 + 34 + 6，宽 220–360） */
    int tw[3] = { 60, 0, 40 };
    plat_menu_geom g;
    plat_menu_measure(ok_items, 3, tw, 1.0f, &g);
    CHECK(g.n == 3 && g.w == 220 && g.h == 91 && g.radius == 12 && g.pad_x == 14);
    CHECK(g.top[0] == 6 && g.height[0] == 34 && g.top[1] == 40 && g.height[1] == 11 && g.top[2] == 51);
    int wide[3] = { 300, 0, 10 };
    plat_menu_measure(ok_items, 3, wide, 1.0f, &g);
    CHECK(g.w == 328);
    int huge[3] = { 900, 0, 10 };
    plat_menu_measure(ok_items, 3, huge, 1.0f, &g);
    CHECK(g.w == 360);
    plat_menu_measure(ok_items, 3, tw, 1.5f, &g);   /* 150%：按物理像素取整 */
    CHECK(g.w == 330 && g.top[0] == 9 && g.height[0] == 51 && g.height[1] == 17 && g.h == 9 + 51 + 17 + 51 + 9 && g.radius == 18);

    /* 命中：分隔线、禁用项、边界外都是 -1 */
    plat_menu_measure(ok_items, 3, tw, 1.0f, &g);
    CHECK(plat_menu_hit(&g, ok_items, 10, 6) == 0);
    CHECK(plat_menu_hit(&g, ok_items, 10, 39) == 0);
    CHECK(plat_menu_hit(&g, ok_items, 10, 40) == -1);
    CHECK(plat_menu_hit(&g, ok_items, 10, 51) == 2);
    CHECK(plat_menu_hit(&g, ok_items, 10, 3) == -1);
    CHECK(plat_menu_hit(&g, ok_items, -1, 10) == -1 && plat_menu_hit(&g, ok_items, 220, 10) == -1);
    plat_tray_item dis[] = { { 1, "a", false, true }, { 2, "b", false, false }, { 0, NULL, true, false }, { 3, "c", false, false } };
    plat_menu_measure(dis, 4, NULL, 1.0f, &g);
    CHECK(plat_menu_hit(&g, dis, 10, 10) == -1 && plat_menu_hit(&g, dis, 10, 45) == 1);

    /* 键盘：跳过禁用与分隔线，循环 */
    CHECK(plat_menu_step(dis, 4, -1, 1) == 1);
    CHECK(plat_menu_step(dis, 4, 1, 1) == 3);
    CHECK(plat_menu_step(dis, 4, 3, 1) == 1);
    CHECK(plat_menu_step(dis, 4, -1, -1) == 3);
    CHECK(plat_menu_step(dis, 4, 1, -1) == 3);
    plat_tray_item none[] = { { 1, "a", false, true }, { 0, NULL, true, false } };
    CHECK(plat_menu_step(none, 2, -1, 1) == -1 && plat_menu_step(none, 0, -1, 1) == -1);

    /* 定位：底部任务栏 → 锚点上方；靠右边 → 左侧；顶部任务栏 → 下方；再夹到工作区 */
    int work[4] = { 0, 0, 1920, 1040 };
    int x, y;
    plat_menu_place(1500, 1060, 220, 91, work, &x, &y);
    CHECK(x == 1500 && y == 1040 - 91);   /* 锚点在任务栏里（工作区外）：贴工作区底边 */
    plat_menu_place(1500, 900, 220, 91, work, &x, &y);
    CHECK(x == 1500 && y == 809);
    plat_menu_place(1800, 900, 220, 91, work, &x, &y);
    CHECK(x == 1580 && y == 809);
    int topbar[4] = { 0, 40, 1920, 1080 };
    plat_menu_place(1500, 20, 220, 91, topbar, &x, &y);
    CHECK(x == 1500 && y == 40);
    plat_menu_place(500, 50, 220, 91, work, &x, &y);   /* 锚点在工作区内但上方放不下 → 放到锚点下方，不盖住锚点 */
    CHECK(x == 500 && y == 50);
    int tiny[4] = { 100, 100, 200, 150 };
    plat_menu_place(150, 120, 220, 91, tiny, &x, &y);
    CHECK(x == 100 && y == 100);

    /* 覆盖率：内部满、角外 0、边缘介于两者 */
    CHECK(plat_rrect_cover(50, 20, 100, 40, 12) == 255);
    CHECK(plat_rrect_cover(0, 0, 100, 40, 12) == 0);
    int edge = plat_rrect_cover(3, 3, 100, 40, 12);
    CHECK(edge > 0 && edge < 255);
    CHECK(plat_rrect_cover(99, 20, 100, 40, 12) == 255 && plat_rrect_cover(100, 20, 100, 40, 12) == 0);
    CHECK(plat_rrect_cover(0, 0, 10, 10, 100) == 0);   /* 半径超出时按短边一半 */
    CHECK(plat_rrect_cover(5, 5, 0, 10, 2) == 0);
    CHECK(plat_disc_cover(8, 8, 8.0f, 8.0f, 8.0f) == 255 && plat_disc_cover(0, 0, 8.0f, 8.0f, 8.0f) == 0);
    int de2 = plat_disc_cover(15, 8, 8.0f, 8.0f, 7.5f);
    CHECK(de2 > 0 && de2 < 255);
    CHECK(plat_disc_cover(1, 1, 1.0f, 1.0f, 0) == 0);

    /* UTF-16 截断：不拆代理对与多字节字符 */
    CHECK(plat_utf16_prefix("abc", 127) == 3);
    CHECK(plat_utf16_prefix("abc", 2) == 2);
    CHECK(plat_utf16_prefix("\xe4\xbd\xa0\xe5\xa5\xbd", 1) == 3);             /* 你好 → 你 */
    CHECK(plat_utf16_prefix("a\xf0\x9f\x98\x80", 2) == 1);                     /* 😀 占 2 个单位，放不下 */
    CHECK(plat_utf16_prefix("a\xf0\x9f\x98\x80", 3) == 5);
    CHECK(plat_utf16_prefix("ab\xff", 1) == -1 && plat_utf16_prefix("ab\xff", 10) == -1);
    CHECK(plat_utf16_prefix(NULL, 3) == -1 && plat_utf16_prefix("", 0) == 0);

    /* Toast XML：转义、控制字符、silent、正文为空时不出现第二个 text */
    char xml[1024];
    plat_notification n = { "m1", "A & <B>", "x\"y'z\x01\tq", "r1", false };
    int len = plat_toast_xml(&n, xml, sizeof xml);
    CHECK(len > 0 && (size_t)len == strlen(xml));
    CHECK_STR(xml, "<toast><visual><binding template=\"ToastGeneric\"><text hint-maxLines=\"1\">A &amp; &lt;B&gt;</text>"
                   "<text>x&quot;y&apos;z \tq</text></binding></visual></toast>");
    plat_notification n2 = { "m2", "Hola", NULL, NULL, true };
    CHECK(plat_toast_xml(&n2, xml, sizeof xml) > 0);
    CHECK_STR(xml, "<toast><visual><binding template=\"ToastGeneric\"><text hint-maxLines=\"1\">Hola</text></binding></visual>"
                   "<audio silent=\"true\"/></toast>");
    char small[40];
    CHECK(plat_toast_xml(&n2, small, sizeof small) == -1 && small[0] == 0);
    CHECK(plat_toast_xml(NULL, xml, sizeof xml) == -1);
    /* 复核 T052：U+FFFE / U+FFFF 不是 XML 1.0 字符，换成空格；相邻的 U+FFFD、U+EFBF 等合法字符原样保留 */
    plat_notification n3 = { "m3", "a\xEF\xBF\xBE" "b\xEF\xBF\xBF" "c", "\xEF\xBF\xBD\xEE\xBE\xBF", NULL, false };
    CHECK(plat_toast_xml(&n3, xml, sizeof xml) > 0);
    CHECK_STR(xml, "<toast><visual><binding template=\"ToastGeneric\"><text hint-maxLines=\"1\">a b c</text>"
                   "<text>\xEF\xBF\xBD\xEE\xBE\xBF</text></binding></visual></toast>");

    /* Tag：16 位十六进制、同输入同输出、不同输入不同 */
    char t1[17], t2[17], t3[17];
    plat_toast_tag("msg-1", t1);
    plat_toast_tag("msg-1", t2);
    plat_toast_tag("msg-2", t3);
    CHECK(strlen(t1) == 16 && strcmp(t1, t2) == 0 && strcmp(t1, t3) != 0);
    plat_toast_tag(NULL, t2);
    plat_toast_tag("", t3);
    CHECK(strcmp(t2, t3) == 0);

    /* 通知设置 → 授权 */
    CHECK(plat_toast_auth_from_setting(0, false) == PLAT_NOTIFY_AUTH_AUTHORIZED);
    CHECK(plat_toast_auth_from_setting(1, true) == PLAT_NOTIFY_AUTH_DENIED);
    CHECK(plat_toast_auth_from_setting(2, true) == PLAT_NOTIFY_AUTH_DENIED);
    CHECK(plat_toast_auth_from_setting(3, false) == PLAT_NOTIFY_AUTH_DENIED);
    CHECK(plat_toast_auth_from_setting(4, false) == PLAT_NOTIFY_AUTH_NOT_DETERMINED);
    CHECK(plat_toast_auth_from_setting(4, true) == PLAT_NOTIFY_AUTH_UNAVAILABLE);
    CHECK(plat_toast_auth_from_setting(-1, true) == PLAT_NOTIFY_AUTH_UNAVAILABLE);
    CHECK(plat_toast_auth_from_setting(-1, false) == PLAT_NOTIFY_AUTH_NOT_DETERMINED);
    CHECK(plat_toast_auth_from_setting(5, true) == PLAT_NOTIFY_AUTH_UNAVAILABLE);

    /* 菜单命令队列：唤醒、按序分发、满 16 条丢最旧、重置清空 */
    g_tray_n = 0;
    plat_on_tray_command(on_tray, NULL);
    int w0 = g_wakes;
    plat_tray_post_command(7);
    plat_tray_post_command(9);
    CHECK(g_wakes == w0 + 2);
    plat_shell_dispatch();
    CHECK(g_tray_n == 2 && g_tray_ids[0] == 7 && g_tray_ids[1] == 9);
    g_tray_n = 0;
    for (int i = 1; i <= 20; i++) plat_tray_post_command(i);
    plat_shell_dispatch();
    CHECK(g_tray_n == 16 && g_tray_ids[0] == 5 && g_tray_ids[15] == 20);
    plat_tray_post_command(1);
    reset();
    plat_on_tray_command(on_tray, NULL);
    g_tray_n = 0;
    plat_shell_dispatch();
    CHECK(g_tray_n == 0);
    plat_on_tray_command(NULL, NULL);
    plat_tray_post_command(3);
    plat_shell_dispatch();   /* 没有回调也取走 */
    plat_on_tray_command(on_tray, NULL);
    plat_shell_dispatch();
    CHECK(g_tray_n == 0);
    reset();
}
