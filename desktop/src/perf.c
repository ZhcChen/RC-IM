/* 渲染性能遥测，见 perf.h。 */
#include "perf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform/platform.h"
#include "ui/emoji_anim.h"
#include "ui/motion_logic.h"

#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  include <direct.h>
#else
#  include <sys/resource.h>
#  include <sys/stat.h>
#  include <sys/time.h>
#  include <time.h>
#  include <unistd.h>
#endif

#define MAX_SAMPLES 4096
#define MAX_TAGS 24

static bool g_on;
static FILE *g_log, *g_csv;
static cui_app *g_app;
static double g_t_built_start;          /* build 开始（上一次 cui_app_frame 返回时） */
static double g_build_ms;
static unsigned long long g_seen_frames;
static double g_last_done;              /* 上一帧渲染完成的单调时间 */
static int g_req_n;                     /* 本轮构建期间应用主动请求重绘的次数 */
static int g_last_w, g_last_h;

typedef struct { const char *tag; long total; } tag_count;
static tag_count g_tags[MAX_TAGS];
static int g_ntags;

/* 一个汇总窗口内的样本 */
static struct {
    double t0_mono, cpu0;
    long frames;
    int reasons[4];
    int anim_after, partial, anim_after_last;
    double build[MAX_SAMPLES], endf[MAX_SAMPLES], raster[MAX_SAMPLES], present[MAX_SAMPLES], work[MAX_SAMPLES], interval[MAX_SAMPLES];
    long tag_base[MAX_TAGS];
} W;

static double mono_now(void) {
#ifdef _WIN32
    static LARGE_INTEGER f;
    LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
#endif
}

static long long epoch_ms(void) {
#ifdef _WIN32
    FILETIME ft;
    GetSystemTimePreciseAsFileTime(&ft);
    unsigned long long t = ((unsigned long long)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    return (long long)(t / 10000ULL) - 11644473600000LL;
#else
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (long long)tv.tv_sec * 1000 + tv.tv_usec / 1000;
#endif
}

/* 进程已用 CPU 秒（用户 + 内核） */
static double cpu_seconds(void) {
#ifdef _WIN32
    FILETIME c, e, k, u;
    if (!GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u)) return 0;
    unsigned long long t = (((unsigned long long)k.dwHighDateTime << 32) | k.dwLowDateTime) + (((unsigned long long)u.dwHighDateTime << 32) | u.dwLowDateTime);
    return (double)t / 1e7;
#else
    struct rusage r;
    getrusage(RUSAGE_SELF, &r);
    return r.ru_utime.tv_sec + r.ru_utime.tv_usec / 1e6 + r.ru_stime.tv_sec + r.ru_stime.tv_usec / 1e6;
#endif
}

static int logical_cpus(void) {
#ifdef _WIN32
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    return (int)si.dwNumberOfProcessors;
#else
    return (int)sysconf(_SC_NPROCESSORS_ONLN);
#endif
}

static void make_dirs(const char *path) {
    char buf[2048];
    snprintf(buf, sizeof buf, "%s", path);
    for (char *p = buf + 1; *p; p++) {
        if (*p == '/' || *p == '\\') {
            char c = *p;
            *p = 0;
#ifdef _WIN32
            _mkdir(buf);
#else
            mkdir(buf, 0755);
#endif
            *p = c;
        }
    }
#ifdef _WIN32
    _mkdir(buf);
#else
    mkdir(buf, 0755);
#endif
}

static int cmp_d(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

typedef struct { double p50, p95, max; } pct;
static pct percentiles(const double *v, long n) {
    pct r = { 0, 0, 0 };
    if (n <= 0) return r;
    static double tmp[MAX_SAMPLES];
    memcpy(tmp, v, sizeof(double) * (size_t)n);
    qsort(tmp, (size_t)n, sizeof(double), cmp_d);
    r.p50 = tmp[(n - 1) * 50 / 100];
    r.p95 = tmp[(n - 1) * 95 / 100];
    r.max = tmp[n - 1];
    return r;
}

static void flush_window(double now) {
    if (W.frames <= 0) { W.t0_mono = now; W.cpu0 = cpu_seconds(); return; }
    double span = now - W.t0_mono;
    double cpu = cpu_seconds() - W.cpu0;
    long n = W.frames > MAX_SAMPLES ? MAX_SAMPLES : W.frames;
    pct b = percentiles(W.build, n), e = percentiles(W.endf, n), r = percentiles(W.raster, n), p = percentiles(W.present, n),
        w = percentiles(W.work, n), iv = percentiles(W.interval, n);
    fprintf(g_log,
            "t=%lld span=%.2fs frames=%ld fps=%.1f cpu=%.1f%% | build %.2f/%.2f/%.2f | endframe %.2f/%.2f/%.2f | raster %.2f/%.2f/%.2f | "
            "present %.2f/%.2f/%.2f | work %.2f/%.2f/%.2f | interval %.1f/%.1f/%.1f | reason forced=%d anim=%d wake=%d event=%d anim_after=%d partial=%d | req",
            epoch_ms(), span, W.frames, span > 0 ? (double)W.frames / span : 0, span > 0 ? cpu / span * 100.0 : 0, b.p50, b.p95, b.max, e.p50, e.p95, e.max,
            r.p50, r.p95, r.max, p.p50, p.p95, p.max, w.p50, w.p95, w.max, iv.p50, iv.p95, iv.max, W.reasons[0], W.reasons[1], W.reasons[2], W.reasons[3],
            W.anim_after, W.partial);
    for (int i = 0; i < g_ntags; i++) {
        long d = g_tags[i].total - W.tag_base[i];
        if (d > 0) fprintf(g_log, " %s=%ld", g_tags[i].tag, d);
        W.tag_base[i] = g_tags[i].total;
    }
    fprintf(g_log, "\n");
    fflush(g_log);
    fflush(g_csv);
    W.frames = 0;
    memset(W.reasons, 0, sizeof W.reasons);
    W.anim_after = W.partial = 0;
    W.t0_mono = now;
    W.cpu0 = cpu_seconds();
}

bool chatly_perf_enabled(void) { return g_on; }

void chatly_perf_apply_env(void) {
    const char *r = getenv("CHATLY_RENDERER");
    const char *v = NULL;
    if (r && !strcmp(r, "software")) v = "software";
    else if (r && !strcmp(r, "gl")) v = "opengl";
    if (v) {
#ifdef _WIN32
        _putenv_s("CUI_RENDERER", v);
#else
        setenv("CUI_RENDERER", v, 1);
#endif
    }
    const char *t = getenv("CHATLY_SW_THREADS");
    if (t && atoi(t) > 0) {
#ifdef _WIN32
        _putenv_s("CUI_SW_THREADS", t);
#else
        setenv("CUI_SW_THREADS", t, 1);
#endif
    }
}

void chatly_perf_start(cui_app *app, bool demo) {
    /* 动画强度：GL 保持现状；软件渲染默认缩短到 SW_MOTION_SCALE 倍（motion_logic.h），CHATLY_MOTION 覆盖 */
    const char *m = getenv("CHATLY_MOTION");
    bool software = cui_app_is_software(app);
    float scale = motion_scale(m, software);
    bool reduced = scale <= 0.0f;
    if (reduced) cui_set_reduced_motion(cui_app_ui(app), true);
    else if (scale != 1.0f) {
        cui_theme *th = cui_theme_get(cui_app_ui(app));
        th->motion = scale;   /* 补间 / 弹簧时长的倍数；换主题时 CUI 保留这个字段 */
    }
    emoji_anim_set_fps_cap(emoji_fps_cap(getenv("CHATLY_EMOJI_FPS"), software));
    const char *p = getenv("CHATLY_PERF");
    if (!p || !*p || !strcmp(p, "0")) return;
    char dir[2048];
    const char *pd = getenv("CHATLY_PERF_DIR");
    if (pd && *pd) snprintf(dir, sizeof dir, "%s", pd);
    else {
        char dd[1900];
        if (!plat_data_dir(dd, sizeof dd)) return;
        snprintf(dir, sizeof dir, "%s/logs", dd);
    }
    make_dirs(dir);
    char path[2200];
    unsigned long pid;
#ifdef _WIN32
    pid = (unsigned long)GetCurrentProcessId();
#else
    pid = (unsigned long)getpid();
#endif
    snprintf(path, sizeof path, "%s/perf-%lu.log", dir, pid);
    g_log = fopen(path, "wb");
    snprintf(path, sizeof path, "%s/perf-%lu.csv", dir, pid);
    g_csv = fopen(path, "wb");
    if (!g_log || !g_csv) { if (g_log) fclose(g_log); if (g_csv) fclose(g_csv); g_log = g_csv = NULL; return; }
    g_app = app;
    cui_app_perf_enable(app, true);
    cui_app_perf pf;
    cui_app_perf_get(app, &pf);
    cui_vec2 sz = cui_app_size(app);
    const char *env_r = getenv("CHATLY_RENDERER"), *env_m = getenv("CHATLY_MOTION"), *env_cui = getenv("CUI_RENDERER");
    fprintf(g_log, "start t=%lld pid=%lu demo=%d backend=%s software=%d gl_fell_back=%d gl_renderer=\"%s\" logical_cpus=%d window_pt=%.0fx%.0f "
                   "CHATLY_RENDERER=%s CUI_RENDERER=%s CHATLY_MOTION=%s reduced_motion=%d motion=%.2f CUI_SW_THREADS=%s\n",
            epoch_ms(), pid, demo ? 1 : 0, cui_app_backend(app), pf.software, pf.gl_fell_back, pf.gl_renderer, logical_cpus(), sz.x, sz.y,
            env_r ? env_r : "-", env_cui ? env_cui : "-", env_m ? env_m : "-", reduced ? 1 : 0, scale, getenv("CUI_SW_THREADS") ? getenv("CUI_SW_THREADS") : "-");
    fprintf(g_csv, "t_ms,reason,build,endframe,raster,present,work,interval,wait,dmg_w,dmg_h,partial,anim_after,req_n,w_px,h_px\n");
    fflush(g_log);
    g_on = true;
    g_last_done = mono_now();
    g_t_built_start = g_last_done;
    W.t0_mono = g_last_done;
    W.cpu0 = cpu_seconds();
}

void chatly_perf_frame_begin(cui_app *app) {
    if (!g_on) return;
    double now = mono_now();
    cui_app_perf pf;
    cui_app_perf_get(app, &pf);
    if (pf.frames != g_seen_frames) {   /* 本次 cui_app_frame 渲染并上屏了上一轮构建的那一帧 */
        g_seen_frames = pf.frames;
        double work = g_build_ms + pf.end_frame_ms + pf.raster_ms + pf.present_ms;
        double interval = (now - g_last_done) * 1000.0;
        g_last_done = now;
        if (now - W.t0_mono >= 1.0) flush_window(now);
        long i = W.frames < MAX_SAMPLES ? W.frames : MAX_SAMPLES - 1;
        W.build[i] = g_build_ms; W.endf[i] = pf.end_frame_ms; W.raster[i] = pf.raster_ms; W.present[i] = pf.present_ms;
        W.work[i] = work; W.interval[i] = interval;
        W.frames++;
        if (pf.reason >= 0 && pf.reason < 4) W.reasons[pf.reason]++;
        W.partial += pf.partial_present;
        fprintf(g_csv, "%lld,%d,%.3f,%.3f,%.3f,%.3f,%.3f,%.2f,%.2f,%d,%d,%d,%d,%d,%d,%d\n", epoch_ms(), pf.reason, g_build_ms, pf.end_frame_ms,
                pf.raster_ms, pf.present_ms, work, interval, pf.wait_ms, pf.damage_w, pf.damage_h, pf.partial_present, W.anim_after_last,
                g_req_n, pf.width_px, pf.height_px);
        if (pf.width_px != g_last_w || pf.height_px != g_last_h) {
            cui_vec2 sz = cui_app_size(app);
            fprintf(g_log, "size t=%lld px=%dx%d pt=%.0fx%.0f scale=%.2f\n", epoch_ms(), pf.width_px, pf.height_px, sz.x, sz.y, sz.x > 0 ? pf.width_px / sz.x : 0);
            g_last_w = pf.width_px; g_last_h = pf.height_px;
        }
        g_req_n = 0;
    }
    g_t_built_start = mono_now();
}

void chatly_perf_frame_built(cui_ctx *ui) {
    if (!g_on) return;
    g_build_ms = (mono_now() - g_t_built_start) * 1000.0;
    W.anim_after_last = cui_needs_redraw(ui) ? 1 : 0;
    W.anim_after += W.anim_after_last;
}

void chatly_perf_note_redraw(const char *tag) {
    if (!g_on) return;
    g_req_n++;
    for (int i = 0; i < g_ntags; i++)
        if (g_tags[i].tag == tag) { g_tags[i].total++; return; }
    if (g_ntags < MAX_TAGS) { g_tags[g_ntags].tag = tag; g_tags[g_ntags].total = 1; g_ntags++; }
}

void chatly_perf_stop(void) {
    if (!g_on) return;
    flush_window(mono_now());
    fprintf(g_log, "stop t=%lld frames_total=%llu\n", epoch_ms(), g_seen_frames);
    fclose(g_log);
    fclose(g_csv);
    g_log = g_csv = NULL;
    g_on = false;
}
