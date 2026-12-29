/* 跨线程唤醒探针（022 T006；T093 起走平台层 plat_wake，T009 起默认无干扰模式：不激活、不抢焦点、屏幕外，
 * CHATLY_NO_DISTURB=0 可关闭）：后台线程每 200 ms 记录时间并调用 plat_wake()，界面线程在空闲等待中被唤醒后
 * 计算“投递 → 新一帧开始”的延迟；另统计 3 秒纯空闲（不投递）期间的帧数，期望接近 0（不轮询）。
 * 窗口约 6 秒后自动关闭。输出 JSON 一行，退出码 0 = 中位延迟 ≤ 16 ms 且空闲帧 ≤ 5。 */
#include <cui/cui.h>
#include <cui/cui_app.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "platform/platform.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static double now_ms(void) { LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c); return (double)c.QuadPart * 1000.0 / (double)f.QuadPart; }
static void sleep_ms(int ms) { Sleep((DWORD)ms); }
typedef HANDLE thread_t;
static DWORD WINAPI thread_main(LPVOID p);
static void start_thread(thread_t *t) { *t = CreateThread(NULL, 0, thread_main, NULL, 0, NULL); }
#else
#include <pthread.h>
#include <time.h>
static double now_ms(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6; }
static void sleep_ms(int ms) { struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L }; nanosleep(&ts, NULL); }
typedef pthread_t thread_t;
static void *thread_main(void *p);
static void start_thread(thread_t *t) { pthread_create(t, NULL, thread_main, NULL); }
#endif

#define POSTS 20
static volatile double posted_at[POSTS];
static volatile int posted;
static volatile int stop;

#if defined(_WIN32)
static DWORD WINAPI thread_main(LPVOID p)
#else
static void *thread_main(void *p)
#endif
{
    (void)p;
    sleep_ms(3500);   /* 前 3 秒留给空闲统计 */
    for (int i = 0; i < POSTS && !stop; i++) {
        posted_at[i] = now_ms();
        posted = i + 1;
        plat_wake();
        sleep_ms(200);
    }
    return 0;
}

static int cmp(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }

int main(void) {
    cui_app *app = plat_window_create(&(plat_window_desc){ .title = "wake-probe", .width = 320, .height = 200,
                                                           .min_width = 200, .min_height = 120, .no_disturb_default = 1 });
    if (!app) { fprintf(stderr, "无法创建窗口\n"); return 2; }
    thread_t t; start_thread(&t);
    double start = now_ms();
    int idle_frames = 0, seen = 0;
    double lat[POSTS];
    while (cui_app_frame(app)) {
        double t_now = now_ms();
        plat_poll();
        cui_ctx *ui = cui_app_ui(app);
        cui_text(ui, "wake probe");
        double el = t_now - start;
        if (el > 500 && el < 3500) idle_frames++;   /* 跳过启动的前 0.5 秒 */
        if (getenv("WAKE_PROBE_TRACE") && el < 3500) fprintf(stderr, "%.0f next_wakeup=%.3f\n", el, cui_next_wakeup(ui));
        int p = posted;
        while (seen < p) { lat[seen] = t_now - posted_at[seen]; seen++; }
        if (seen >= POSTS || el > 9000) break;
    }
    stop = 1;
    plat_window_destroy(app);
    qsort(lat, (size_t)seen, sizeof lat[0], cmp);
    double med = seen ? lat[seen / 2] : -1, mx = seen ? lat[seen - 1] : -1;
    printf("{\"posts\":%d,\"woken\":%d,\"latency_median_ms\":%.2f,\"latency_max_ms\":%.2f,\"idle_frames_3s\":%d,\"no_disturb\":%s}\n", POSTS, seen, med, mx, idle_frames,
           plat_no_disturb() ? "true" : "false");
    return (seen == POSTS && med <= 16.0 && idle_frames <= 5) ? 0 : 1;
}
