/* 更新检查与下载（022 T018）：版本比较、渠道、扩展名、退避等纯规则；经核心的检查、自动下载、校验失败、续传与取消、调度。
 * 服务端用环回假服务端：版本接口与小安装包走 SRV_HTTP_FN，续传与取消走 SRV_BLOB。 */
#include <stdint.h>
#include <stdlib.h>

#include "../include/chatly_core.h"
#include "../src/crypto.h"
#include "../src/fileio.h"
#include "../src/thread.h"
#include "../src/update.h"
#include "test.h"

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

/* ---------------------------------------------------------------- 纯规则 */

void test_update_rules(void) {
    /* 版本比较：同 Flutter compareVersions（点分数字逐段比，缺段按 0，忽略第一个 + / - 之后，解析不了为 null） */
    static const struct {
        const char *a, *b;
        int ok, cmp;
    } cv[] = {
        { "1.2.3", "1.2.3", 1, 0 },     { "1.2.10", "1.2.9", 1, 1 },  { "1.2", "1.2.0", 1, 0 },
        { "2.0", "1.99.99", 1, 1 },     { "1.0.0+5", "1.0.0+9", 1, 0 }, { "1.0.0-beta", "1.0.0", 1, 0 },
        { " 1.0 ", "1.0", 1, 0 },       { "0.9", "1", 1, -1 },        { "1.0.0.1", "1.0", 1, 1 },
        { "01.002", "1.2", 1, 0 },      { "4.2.0-rc.1+7", "4.2.0", 1, 0 },
        { "", "1.0", 0, 0 },            { "abc", "1.0", 0, 0 },       { "1..2", "1.0", 0, 0 },
        { "1.2.", "1.0", 0, 0 },        { "1.-2", "1.0", 0, 0 },      { "v1.0", "1.0", 0, 0 },
        { "-1.0", "1.0", 0, 0 },        { "+1.0", "1.0", 0, 0 },      { "1.0", NULL, 0, 0 },
        { "1. 2", "1.2", 0, 0 },        { "99999999999999999999", "1", 0, 0 },
        { "9223372036854775807", "9223372036854775806", 1, 1 },
    };
    for (size_t i = 0; i < sizeof cv / sizeof *cv; i++) {
        int c = 99;
        bool ok = cc_upd_compare_versions(cv[i].a, cv[i].b, &c);
        if (ok != (cv[i].ok != 0) || (ok && c != cv[i].cmp)) fprintf(stderr, "    比较用例 %zu：ok=%d c=%d\n", i, ok, c);
        CHECK_INT(ok, cv[i].ok);
        if (cv[i].ok) CHECK_INT(c, cv[i].cmp);
        if (cv[i].ok && cv[i].b) { /* 反过来比结果取反 */
            int r = 99;
            CHECK(cc_upd_compare_versions(cv[i].b, cv[i].a, &r));
            CHECK_INT(r, -cv[i].cmp);
        }
    }
    /* 是否更新：先比版本，相同再比构建号；解析不了一律不更新 */
    CHECK(cc_upd_is_newer("4.2.0", 132, "4.2.0", 131));
    CHECK(!cc_upd_is_newer("4.2.0", 131, "4.2.0", 131));
    CHECK(!cc_upd_is_newer("4.2.0", 130, "4.2.0", 131));
    CHECK(cc_upd_is_newer("4.3.0", 1, "4.2.0", 131));    /* 版本大，构建号小也算新 */
    CHECK(!cc_upd_is_newer("4.1.9", 999, "4.2.0", 131)); /* 版本小，构建号大也不算（服务端按构建号会说有更新） */
    CHECK(cc_upd_is_newer("4.2", 132, "4.2.0", 131));
    CHECK(!cc_upd_is_newer("bad", 999, "4.2.0", 131));
    CHECK(!cc_upd_is_newer("5.0.0", 1, "", 131));
    CHECK(cc_upd_is_newer("4.2.0+999", 132, "4.2.0", 131)); /* 版本号里的 +n 不参与比较，构建号看字段 */

    /* 渠道：编译版本 × 平台/架构（同 Flutter updateChannelFor） */
    char ch[48];
    CHECK_INT(cc_upd_channel("normal", "windows", false, ch, sizeof ch), 0);
    CHECK_STR(ch, "stable");
    CHECK_INT(cc_upd_channel(NULL, "windows", true, ch, sizeof ch), 0);
    CHECK_STR(ch, "stable");
    CHECK_INT(cc_upd_channel("", "linux", false, ch, sizeof ch), 0);
    CHECK_STR(ch, "stable");
    CHECK_INT(cc_upd_channel("zh", "windows", false, ch, sizeof ch), 0);
    CHECK_STR(ch, "special");
    CHECK_INT(cc_upd_channel("es", "windows", false, ch, sizeof ch), 0);
    CHECK_STR(ch, "es");
    CHECK_INT(cc_upd_channel("normal", "macos", true, ch, sizeof ch), 0);
    CHECK_STR(ch, "stable-macos-arm64");
    CHECK_INT(cc_upd_channel("normal", "macos", false, ch, sizeof ch), 0);
    CHECK_STR(ch, "stable-macos-intel");
    CHECK_INT(cc_upd_channel("zh", "macos", true, ch, sizeof ch), 0);
    CHECK_STR(ch, "special-macos-arm64");
    CHECK_INT(cc_upd_channel("es", "macos", false, ch, sizeof ch), 0);
    CHECK_STR(ch, "es-macos-intel");
    CHECK_INT(cc_upd_channel("pro", "macos", false, ch, sizeof ch), CC_ERR_INVALID);
    CHECK_INT(cc_upd_channel("ES", "windows", false, ch, sizeof ch), CC_ERR_INVALID);
    char tiny[8];
    CHECK_INT(cc_upd_channel("normal", "macos", true, tiny, sizeof tiny), CC_ERR_TOO_BIG);
#if defined(__aarch64__) || defined(__arm64__) || defined(_M_ARM64)
    CHECK(cc_upd_build_is_arm64());
#else
    CHECK(!cc_upd_build_is_arm64());
#endif

    /* 安装包扩展名（同 Flutter packageExtension，另限 1–8 个字母数字） */
    static const char *ext[][2] = {
        { "https://cdn.example.com/a/Chatly-4.3.0.DMG?X-Amz-Signature=a.b#c", "dmg" },
        { "releases/windows/stable/Chatly-Setup.exe", "exe" },
        { "releases/x.tar.gz", "gz" },
        { "noext", "" },
        { "a.b/c", "" },
        { "file.", "" },
        { "x.verylongext", "" },
        { "x.d-g", "" },
        { "https://h/x?y=1.zip", "" },
        { ".dmg", "dmg" },
    };
    char out[16];
    for (size_t i = 0; i < sizeof ext / sizeof *ext; i++) {
        cc_upd_package_ext(ext[i][0], out);
        CHECK_STR(out, ext[i][1]);
    }
    cc_upd_package_ext(NULL, out);
    CHECK_STR(out, "");

    /* 退避：retry_min 起翻倍，不超过 retry_max 与 interval */
    CHECK_INT(cc_upd_backoff_ms(1, 1000, 8000, 60000), 1000);
    CHECK_INT(cc_upd_backoff_ms(2, 1000, 8000, 60000), 2000);
    CHECK_INT(cc_upd_backoff_ms(4, 1000, 8000, 60000), 8000);
    CHECK_INT(cc_upd_backoff_ms(40, 1000, 8000, 60000), 8000);
    CHECK_INT(cc_upd_backoff_ms(3, 1000, 8000, 1500), 1500);
    CHECK_INT(cc_upd_backoff_ms(1, 60000, 3600000, 6 * 3600000), 60000);
    CHECK_INT(cc_upd_backoff_ms(100, 60000, 3600000, 6 * 3600000), 3600000);

    CHECK_STR(cc_upd_fail_name(CC_UPDATE_FAIL_CHECKSUM_MISMATCH), "checksum_mismatch");
    CHECK_STR(cc_upd_fail_name(CC_UPDATE_FAIL_NO_RELEASE), "no_release");
    CHECK_STR(cc_upd_fail_name(99), "unknown");

    cc_update_opts o;
    cc_update_opts_defaults(&o);
    CHECK_INT(o.start_delay_ms, 8000);
    CHECK_INT(o.interval_ms, 6 * 3600 * 1000);
    CHECK(o.auto_download);
}

/* ---------------------------------------------------------------- 假服务端 */

static struct {
    cc_mutex mu;
    int latest_status;
    char latest[4096];
    int latest_delay;
    int dl_status;
    char dl[1024];
    int pkg_status;
    char pkg[6000];
    int n_latest, n_download, n_pkg;
    char last_latest[512], last_dl[512];
    uint64_t latest_at[64]; /* 每次版本查询的时刻 */
} G;

static void g_reset(void) {
    static bool inited;
    if (!inited) {
        cc_mutex_init(&G.mu);
        inited = true;
    }
    cc_mutex_lock(&G.mu);
    G.latest_status = 200;
    snprintf(G.latest, sizeof G.latest, "{\"has_update\":false,\"current_version\":null,\"version\":null}");
    G.latest_delay = 0;
    G.dl_status = 200;
    G.dl[0] = 0;
    G.pkg_status = 200;
    G.pkg[0] = 0;
    G.n_latest = G.n_download = G.n_pkg = 0;
    G.last_latest[0] = G.last_dl[0] = 0;
    cc_mutex_unlock(&G.mu);
}

static void upd_handler(void *user, const char *method, const char *path, const char *head, const char *body,
                        testsrv_reply *out) {
    (void)user;
    (void)method;
    (void)head;
    (void)body;
    cc_mutex_lock(&G.mu);
    if (strncmp(path, "/versions/latest", 16) == 0) {
        if (G.n_latest < 64) G.latest_at[G.n_latest] = cc_now_ms();
        G.n_latest++;
        snprintf(G.last_latest, sizeof G.last_latest, "%s", path);
        out->status = G.latest_status;
        snprintf(out->body, sizeof out->body, "%s", G.latest);
        out->delay_ms = G.latest_delay;
    } else if (strncmp(path, "/versions/download", 18) == 0) {
        G.n_download++;
        snprintf(G.last_dl, sizeof G.last_dl, "%s", path);
        out->status = G.dl_status;
        snprintf(out->body, sizeof out->body, "%s", G.dl);
    } else if (strcmp(path, "/auth/login") == 0) { /* 服务端要求升级（min_supported_build） */
        out->status = 426;
        snprintf(out->body, sizeof out->body, "{\"code\":42601,\"message\":\"upgrade required\"}");
    } else if (strncmp(path, "/pkg", 4) == 0) {
        G.n_pkg++;
        if (strstr(path, "sig=old")) {
            out->status = 403;
        } else {
            out->status = G.pkg_status;
            snprintf(out->body, sizeof out->body, "%s", G.pkg);
        }
    }
    cc_mutex_unlock(&G.mu);
}

static void sha_hex(const void *data, size_t n, char out[65]) {
    uint8_t d[32];
    cc_sha256(data, n, d);
    cc_hex_lower(d, 32, out);
}

/* 版本接口的回应。sha / url / key 为 NULL 写 null；size < 0 写 null */
static void set_latest(const char *ver, int build, bool mandatory, const char *sha, long long size, const char *url,
                       const char *key) {
    char sz[32], s_sha[80], s_url[300], s_key[300];
    if (size < 0) snprintf(sz, sizeof sz, "null");
    else snprintf(sz, sizeof sz, "%lld", size);
    if (sha) snprintf(s_sha, sizeof s_sha, "\"%s\"", sha);
    else snprintf(s_sha, sizeof s_sha, "null");
    if (url) snprintf(s_url, sizeof s_url, "\"%s\"", url);
    else snprintf(s_url, sizeof s_url, "null");
    if (key) snprintf(s_key, sizeof s_key, "\"%s\"", key);
    else snprintf(s_key, sizeof s_key, "\"\"");
    cc_mutex_lock(&G.mu);
    snprintf(G.latest, sizeof G.latest,
             "{\"has_update\":true,\"current_version\":\"4.2.0\",\"version\":{\"id\":\"rel-%s-%d\",\"platform\":\"macos\","
             "\"version\":\"%s\",\"build_number\":%d,\"channel\":\"stable\",\"download_key\":%s,\"download_url\":%s,"
             "\"app_store_url\":null,\"file_size\":%s,\"checksum\":%s,\"signature\":null,\"release_notes\":\"更新说明\","
             "\"mandatory\":%s,\"is_active\":true,\"created_at\":\"2026-12-06T00:00:00Z\",\"updated_at\":\"2026-12-06T00:00:00Z\","
             "\"released_at\":null}}",
             ver, build, ver, build, s_key, s_url, sz, s_sha, mandatory ? "true" : "false");
    cc_mutex_unlock(&G.mu);
}

static void set_pkg(const char *tag, size_t n, char sha[65]) {
    cc_mutex_lock(&G.mu);
    size_t i = 0;
    while (i < n && i + 1 < sizeof G.pkg) {
        int k = snprintf(G.pkg + i, sizeof G.pkg - i, "%s-%zu;", tag, i);
        if (k <= 0) break;
        i += (size_t)k;
    }
    if (i > n) i = n;
    G.pkg[i] = 0;
    sha_hex(G.pkg, strlen(G.pkg), sha);
    cc_mutex_unlock(&G.mu);
}

static int g_latest_count(void) {
    cc_mutex_lock(&G.mu);
    int n = G.n_latest;
    cc_mutex_unlock(&G.mu);
    return n;
}

/* ---------------------------------------------------------------- 核心与事件 */

typedef struct {
    uint32_t kind;
    cc_req req;
    int32_t code;
    char message[256];
    char payload[4096];
} uev;

static uev g_ev[512];
static int g_nev;
static char g_dir[1024];

typedef struct {
    cc_mutex mu;
    cc_cond cv;
    int wakes;
} upd_waker;
static upd_waker g_w;

static void upd_wake(void *p) {
    upd_waker *w = (upd_waker *)p;
    cc_mutex_lock(&w->mu);
    w->wakes++;
    cc_cond_broadcast(&w->cv);
    cc_mutex_unlock(&w->mu);
}

static void pump_once(cc_core *c, int wait_ms) {
    const cc_event *ev = NULL;
    size_t n = cc_events_poll(c, &ev);
    for (size_t i = 0; i < n; i++) {
        if (g_nev >= (int)(sizeof g_ev / sizeof *g_ev)) break;
        uev *e = &g_ev[g_nev++];
        e->kind = ev[i].kind;
        e->req = ev[i].req;
        e->code = ev[i].code;
        snprintf(e->message, sizeof e->message, "%s", ev[i].message);
        snprintf(e->payload, sizeof e->payload, "%s", ev[i].payload_json);
    }
    if (n || wait_ms <= 0) return;
    cc_mutex_lock(&g_w.mu);
    int before = g_w.wakes;
    uint64_t deadline = cc_now_ms() + (uint64_t)wait_ms;
    while (g_w.wakes == before && cc_now_ms() < deadline) cc_cond_timedwait(&g_w.cv, &g_w.mu, 20);
    cc_mutex_unlock(&g_w.mu);
}

/* 收集事件整整 ms 毫秒（用于断言“这段时间里没有某事件”） */
static void pump(cc_core *c, int ms) {
    uint64_t deadline = cc_now_ms() + (uint64_t)ms;
    do {
        uint64_t now = cc_now_ms();
        pump_once(c, now < deadline ? (int)(deadline - now) : 0);
    } while (cc_now_ms() < deadline);
    pump_once(c, 0);
}

#define ANY_REQ ((cc_req)-1)

/* 从 *from 起找 kind（与 req）匹配的事件，没有就等；找到返回它并把 *from 移到它之后 */
static const uev *wait_ev(cc_core *c, uint32_t kind, cc_req req, int *from, int ms) {
    uint64_t deadline = cc_now_ms() + (uint64_t)ms;
    for (;;) {
        for (int i = *from; i < g_nev; i++) {
            if (g_ev[i].kind == kind && (req == ANY_REQ || g_ev[i].req == req)) {
                *from = i + 1;
                return &g_ev[i];
            }
        }
        if (cc_now_ms() >= deadline) return NULL;
        pump_once(c, 50);
    }
}

static int count_ev(uint32_t kind, int from) {
    int n = 0;
    for (int i = from; i < g_nev; i++) n += g_ev[i].kind == kind;
    return n;
}

static void base_for(char *out, size_t cap, int port) { snprintf(out, cap, "http://127.0.0.1:%d", port); }

static cc_core *upd_core(const char *base, const char *edition) {
    cc_mutex_init(&g_w.mu);
    cc_cond_init(&g_w.cv);
    g_w.wakes = 0;
    g_nev = 0;
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = base;
    cfg.data_dir = g_dir;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cfg.build_number = 131;
    cfg.edition = edition;
    cfg.ui_language = "es";
    cfg.wake = upd_wake;
    cfg.wake_user = &g_w;
    return cc_core_create(&cfg);
}

static void upd_core_destroy(cc_core *c) {
    cc_core_destroy(c);
    cc_cond_destroy(&g_w.cv);
    cc_mutex_destroy(&g_w.mu);
}

static void upd_dir(void) {
    snprintf(g_dir, sizeof g_dir, "%s" SEP ".." SEP "update-test", t_fixtures_dir);
    cc_path_remove_tree(g_dir);
    CHECK_INT(cc_path_mkdirs(g_dir), 0);
}

static void pkg_path(char *out, size_t cap, const char *sub, const char *name) {
    snprintf(out, cap, "%s" SEP "updates" SEP "%s" SEP "%s", g_dir, sub, name);
}

static bool file_is(const char *path, const char *want) {
    char *data = NULL;
    size_t n = 0;
    if (cc_file_read_all(path, 1 << 20, &data, &n) != 0) return false;
    bool eq = n == strlen(want) && memcmp(data, want, n) == 0;
    free(data);
    return eq;
}

static const char *chan(void) { return cc_upd_build_is_arm64() ? "stable-macos-arm64" : "stable-macos-intel"; }

/* ---------------------------------------------------------------- 检查与自动下载 */

void test_update_check_download(void) {
    upd_dir();
    g_reset();
    testsrv_handler = upd_handler;
    int port = 0;
    testsrv *s = testsrv_start(SRV_HTTP_FN, &port);
    CHECK(s != NULL);
    if (!s) return;
    char base[96], url[200], sha[65], want[6000], p[1400];
    base_for(base, sizeof base, port);
    cc_core *c = upd_core(base, "normal");
    CHECK(c != NULL);
    if (!c) {
        testsrv_stop(s, NULL);
        return;
    }
    cc_update_status st;
    cc_update_status_get(c, &st);
    CHECK_INT(st.phase, CC_UPDATE_IDLE);
    CHECK_INT(st.last_result, -1);
    CHECK_INT(st.next_check_ms, -1);
    CHECK(!st.scheduled);
    CHECK_STR(st.channel, chan());

    /* 可选更新：手动检查 → 有新版本 → 默认自动下载 → 校验通过 */
    set_pkg("v430", 3000, sha);
    snprintf(url, sizeof url, "%s/pkg/Chatly-4.3.0.dmg?sig=new", base);
    cc_mutex_lock(&G.mu);
    long long plen = (long long)strlen(G.pkg);
    snprintf(want, sizeof want, "%s", G.pkg);
    cc_mutex_unlock(&G.mu);
    set_latest("4.3.0", 140, false, sha, plen, url, "releases/macos/x.dmg");
    int from = 0;
    cc_req r = cc_update_check(c);
    CHECK(r != 0);
    const uev *e = wait_ev(c, CC_EV_UPDATE_CHECKED, r, &from, 5000);
    CHECK(e != NULL);
    if (e) {
        CHECK_INT(e->code, CC_UPDATE_RESULT_OPTIONAL);
        CHECK(strstr(e->payload, "\"result\":\"optional\",\"manual\":true") != NULL);
        CHECK(strstr(e->payload, "\"server_has_update\":true") != NULL);
        CHECK(strstr(e->payload, "\"version\":\"4.3.0\",\"build_number\":140,\"mandatory\":false") != NULL);
        CHECK(strstr(e->payload, "\"release_notes\":\"更新说明\",\"package_ext\":\"dmg\"") != NULL);
        CHECK(strstr(e->payload, "\"current_version\":\"4.2.0\",\"current_build\":131") != NULL);
        CHECK(strstr(e->payload, "\"fail\":null") != NULL);
        CHECK(strstr(e->payload, "sig=") == NULL); /* 不外泄下载地址 */
    }
    char q[600];
    cc_mutex_lock(&G.mu);
    snprintf(q, sizeof q, "%s", G.last_latest);
    cc_mutex_unlock(&G.mu);
    char wantq[300];
    snprintf(wantq, sizeof wantq, "/versions/latest?platform=macos&channel=%s&current_version=4.2.0&current_build=131",
             chan());
    CHECK_STR(q, wantq);
    e = wait_ev(c, CC_EV_UPDATE_DOWNLOADED, 0, &from, 10000);
    CHECK(e != NULL);
    pkg_path(p, sizeof p, "4.3.0+140", "package.dmg");
    if (e) {
        CHECK_INT(e->code, 0);
        CHECK(strstr(e->payload, "\"ok\":true,\"fail\":null") != NULL);
        CHECK(strstr(e->payload, "\"reused\":false") != NULL);
        CHECK(strstr(e->payload, sha) != NULL);
        if (e->code) fprintf(stderr, "    下载：%s %s\n", e->message, e->payload);
    }
    CHECK(count_ev(CC_EV_UPDATE_PROGRESS, 0) >= 1);
    CHECK(file_is(p, want));
    char part[1500];
    snprintf(part, sizeof part, "%s.part", p);
    CHECK(!cc_path_exists(part));
    cc_update_status_get(c, &st);
    CHECK_INT(st.phase, CC_UPDATE_READY);
    CHECK_STR(st.path, p);
    CHECK_STR(st.version, "4.3.0");
    CHECK_INT(st.build_number, 140);
    CHECK_STR(st.sha256, sha);
    CHECK_INT(st.done, plen);
    CHECK_INT(st.fail, CC_UPDATE_FAIL_NONE);
    CHECK_INT(st.last_result, CC_UPDATE_RESULT_OPTIONAL);

    /* 同一版本再检查：已就绪，不重下 */
    int pkgs;
    cc_mutex_lock(&G.mu);
    pkgs = G.n_pkg;
    cc_mutex_unlock(&G.mu);
    r = cc_update_check(c);
    e = wait_ev(c, CC_EV_UPDATE_CHECKED, r, &from, 5000);
    CHECK(e != NULL && e->code == CC_UPDATE_RESULT_OPTIONAL);
    pump(c, 300);
    CHECK_INT(count_ev(CC_EV_UPDATE_DOWNLOADED, from), 0);
    cc_mutex_lock(&G.mu);
    CHECK_INT(G.n_pkg, pkgs);
    cc_mutex_unlock(&G.mu);
    cc_update_status_get(c, &st);
    CHECK_INT(st.phase, CC_UPDATE_READY);

    /* 手动下载已就绪的：重新校验后直接复用 */
    r = cc_update_download(c);
    e = wait_ev(c, CC_EV_UPDATE_DOWNLOADED, r, &from, 5000);
    CHECK(e != NULL && e->code == 0 && strstr(e->payload, "\"reused\":true") != NULL);
    /* 已下好的文件被改坏（同样长度）：校验不过，删掉重下 */
    CHECK_INT(cc_file_write_atomic(p, want, strlen(want) - 1), 0);
    {
        cc_file *f = NULL;
        CHECK_INT(cc_file_open(p, &f), 0);
        if (f) {
            CHECK_INT(cc_file_write_at(f, strlen(want) - 1, "#", 1), 0);
            cc_file_close(f);
        }
    }
    r = cc_update_download(c);
    e = wait_ev(c, CC_EV_UPDATE_DOWNLOADED, r, &from, 5000);
    CHECK(e != NULL && e->code == 0 && strstr(e->payload, "\"reused\":false") != NULL);
    CHECK(file_is(p, want));

    /* 新一版（只有对象键）：用发布记录 ID 换下载地址；下完删掉旧版本目录 */
    char sha2[65], want2[6000], url2[200];
    set_pkg("v431", 2500, sha2);
    cc_mutex_lock(&G.mu);
    snprintf(want2, sizeof want2, "%s", G.pkg);
    long long plen2 = (long long)strlen(G.pkg);
    snprintf(url2, sizeof url2, "%s/pkg/obj.dmg?sig=fresh", base);
    snprintf(G.dl, sizeof G.dl, "{\"success\":true,\"message\":\"ok\",\"download_url\":\"%s\"}", url2);
    cc_mutex_unlock(&G.mu);
    set_latest("4.3.1", 141, false, sha2, plen2, NULL, "releases/macos/stable/Chatly-4.3.1.ZIP");
    r = cc_update_check(c);
    e = wait_ev(c, CC_EV_UPDATE_CHECKED, r, &from, 5000);
    CHECK(e != NULL && e->code == CC_UPDATE_RESULT_OPTIONAL);
    e = wait_ev(c, CC_EV_UPDATE_DOWNLOADED, 0, &from, 10000);
    CHECK(e != NULL && e->code == 0);
    cc_mutex_lock(&G.mu);
    CHECK_STR(G.last_dl, "/versions/download?id=rel-4.3.1-141");
    cc_mutex_unlock(&G.mu);
    pkg_path(p, sizeof p, "4.3.1+141", "package.zip");
    CHECK(file_is(p, want2));
    char olddir[1300];
    snprintf(olddir, sizeof olddir, "%s" SEP "updates" SEP "4.3.0+140", g_dir);
    CHECK(!cc_path_exists(olddir));

    /* 服务端说没有版本：已是最新，清掉已知版本 */
    g_reset();
    r = cc_update_check(c);
    e = wait_ev(c, CC_EV_UPDATE_CHECKED, r, &from, 5000);
    CHECK(e != NULL);
    if (e) {
        CHECK_INT(e->code, CC_UPDATE_RESULT_NONE);
        CHECK(strstr(e->payload, "\"server_has_update\":false") != NULL);
        CHECK(strstr(e->payload, "\"release\":null") != NULL);
    }
    cc_update_status_get(c, &st);
    CHECK_INT(st.phase, CC_UPDATE_UP_TO_DATE);
    CHECK(!st.has_release);

    /* 版本号更小（服务端按构建号会说有更新）：本机按 Flutter 规则判为不更新 */
    set_latest("4.1.9", 999, true, sha, plen, url, NULL);
    r = cc_update_check(c);
    e = wait_ev(c, CC_EV_UPDATE_CHECKED, r, &from, 5000);
    CHECK(e != NULL && e->code == CC_UPDATE_RESULT_NONE);
    if (e) CHECK(strstr(e->payload, "\"server_has_update\":true") != NULL);
    /* 发布记录缺 id：按没有版本（同 Flutter tryParse 返回 null） */
    cc_mutex_lock(&G.mu);
    snprintf(G.latest, sizeof G.latest, "{\"has_update\":true,\"version\":{\"version\":\"9.0.0\",\"build_number\":1}}");
    cc_mutex_unlock(&G.mu);
    r = cc_update_check(c);
    e = wait_ev(c, CC_EV_UPDATE_CHECKED, r, &from, 5000);
    CHECK(e != NULL && e->code == CC_UPDATE_RESULT_NONE);
    /* 正文不是对象：检查失败（decoding） */
    cc_mutex_lock(&G.mu);
    snprintf(G.latest, sizeof G.latest, "[1]");
    cc_mutex_unlock(&G.mu);
    r = cc_update_check(c);
    e = wait_ev(c, CC_EV_UPDATE_CHECKED, r, &from, 5000);
    CHECK(e != NULL && e->code == CC_UPDATE_RESULT_FAILED);
    if (e) CHECK(strstr(e->payload, "\"fail\":\"decoding\"") != NULL);
    /* 服务端 500：检查失败（server），已知状态不变 */
    cc_mutex_lock(&G.mu);
    G.latest_status = 500;
    snprintf(G.latest, sizeof G.latest, "{\"message\":\"boom\"}");
    cc_mutex_unlock(&G.mu);
    r = cc_update_check(c);
    e = wait_ev(c, CC_EV_UPDATE_CHECKED, r, &from, 5000);
    CHECK(e != NULL && e->code == CC_UPDATE_RESULT_FAILED);
    if (e) {
        CHECK(strstr(e->payload, "\"fail\":\"server\",\"status\":500") != NULL);
        CHECK_STR(e->message, "boom");
    }
    cc_update_status_get(c, &st);
    CHECK_INT(st.phase, CC_UPDATE_UP_TO_DATE);
    CHECK_INT(st.check_failures, 2); /* decoding 与 server 连续两次 */
    CHECK_INT(st.last_result, CC_UPDATE_RESULT_FAILED);

    /* 关闭自动下载：可选更新只提示；强制更新照样自动下载 */
    cc_update_opts o;
    cc_update_opts_defaults(&o);
    o.start_delay_ms = -1;
    o.auto_download = false;
    CHECK_INT(cc_update_start(c, &o), 0);
    cc_mutex_lock(&G.mu);
    G.latest_status = 200;
    cc_mutex_unlock(&G.mu);
    char sha3[65], want3[6000];
    set_pkg("v500", 1000, sha3);
    cc_mutex_lock(&G.mu);
    snprintf(want3, sizeof want3, "%s", G.pkg);
    long long plen3 = (long long)strlen(G.pkg);
    cc_mutex_unlock(&G.mu);
    snprintf(url, sizeof url, "%s/pkg/five.exe", base);
    set_latest("5.0.0", 150, false, sha3, plen3, url, NULL);
    r = cc_update_check(c);
    e = wait_ev(c, CC_EV_UPDATE_CHECKED, r, &from, 5000);
    CHECK(e != NULL && e->code == CC_UPDATE_RESULT_OPTIONAL);
    pump(c, 300);
    CHECK_INT(count_ev(CC_EV_UPDATE_DOWNLOADED, from), 0);
    cc_update_status_get(c, &st);
    CHECK_INT(st.phase, CC_UPDATE_AVAILABLE);
    CHECK(!st.scheduled);
    CHECK(!st.mandatory);
    /* 打开自动下载：已知的新版本立即开始下载 */
    cc_update_set_auto_download(c, true);
    e = wait_ev(c, CC_EV_UPDATE_DOWNLOADED, 0, &from, 10000);
    CHECK(e != NULL && e->code == 0);
    pkg_path(p, sizeof p, "5.0.0+150", "package.exe");
    CHECK(file_is(p, want3));
    cc_update_set_auto_download(c, false);
    /* 强制更新 */
    set_pkg("v501", 1200, sha3);
    cc_mutex_lock(&G.mu);
    snprintf(want3, sizeof want3, "%s", G.pkg);
    plen3 = (long long)strlen(G.pkg);
    cc_mutex_unlock(&G.mu);
    set_latest("5.0.1", 151, true, sha3, plen3, url, NULL);
    r = cc_update_check(c);
    e = wait_ev(c, CC_EV_UPDATE_CHECKED, r, &from, 5000);
    CHECK(e != NULL && e->code == CC_UPDATE_RESULT_MANDATORY);
    if (e) CHECK(strstr(e->payload, "\"result\":\"mandatory\"") != NULL);
    e = wait_ev(c, CC_EV_UPDATE_DOWNLOADED, 0, &from, 10000);
    CHECK(e != NULL && e->code == 0);
    if (e) CHECK(strstr(e->payload, "\"mandatory\":true") != NULL);
    cc_update_status_get(c, &st);
    CHECK_INT(st.phase, CC_UPDATE_READY);
    CHECK(st.mandatory);

    upd_core_destroy(c);
    testsrv_stop(s, NULL);
    testsrv_handler = NULL;
}

/* ---------------------------------------------------------------- 校验失败与下载地址 */

static const uev *download_once(cc_core *c, int *from) {
    cc_req r = cc_update_check(c);
    const uev *e = wait_ev(c, CC_EV_UPDATE_CHECKED, r, from, 5000);
    CHECK(e != NULL);
    if (!e || e->code == CC_UPDATE_RESULT_FAILED || e->code == CC_UPDATE_RESULT_NONE) return NULL;
    return wait_ev(c, CC_EV_UPDATE_DOWNLOADED, 0, from, 10000);
}

void test_update_verify_failures(void) {
    upd_dir();
    g_reset();
    testsrv_handler = upd_handler;
    int port = 0;
    testsrv *s = testsrv_start(SRV_HTTP_FN, &port);
    CHECK(s != NULL);
    if (!s) return;
    char base[96], url[200], sha[65], p[1400], part[1500];
    base_for(base, sizeof base, port);
    cc_core *c = upd_core(base, "es");
    CHECK(c != NULL);
    if (!c) {
        testsrv_stop(s, NULL);
        return;
    }
    cc_update_status st;
    cc_update_status_get(c, &st);
    CHECK_STR(st.channel, cc_upd_build_is_arm64() ? "es-macos-arm64" : "es-macos-intel");
    int from = 0;
    set_pkg("bad", 2000, sha);
    cc_mutex_lock(&G.mu);
    long long plen = (long long)strlen(G.pkg);
    cc_mutex_unlock(&G.mu);
    snprintf(url, sizeof url, "%s/pkg/a.dmg", base);
    pkg_path(p, sizeof p, "6.0.0+1", "package.dmg");
    snprintf(part, sizeof part, "%s.part", p);

    /* SHA-256 不符：删除，不留 .part */
    char wrong[65];
    memset(wrong, 'a', 64);
    wrong[64] = 0;
    set_latest("6.0.0", 1, false, wrong, plen, url, NULL);
    const uev *e = download_once(c, &from);
    CHECK(e != NULL);
    if (e) {
        CHECK_INT(e->code, CC_ERR_CORRUPT);
        CHECK(strstr(e->payload, "\"ok\":false,\"fail\":\"checksum_mismatch\",\"path\":null") != NULL);
    }
    CHECK(!cc_path_exists(p));
    CHECK(!cc_path_exists(part));
    cc_update_status_get(c, &st);
    CHECK_INT(st.phase, CC_UPDATE_FAILED);
    CHECK_INT(st.fail, CC_UPDATE_FAIL_CHECKSUM_MISMATCH);
    CHECK(st.has_release);

    /* 大小不符（发布记录写小了：超过上限即停；写大了：下完比对不上） */
    set_latest("6.0.0", 1, false, sha, plen - 10, url, NULL);
    e = download_once(c, &from);
    CHECK(e != NULL && strstr(e->payload, "\"fail\":\"size_mismatch\"") != NULL);
    CHECK(!cc_path_exists(p) && !cc_path_exists(part));
    set_latest("6.0.0", 1, false, sha, plen + 10, url, NULL);
    e = download_once(c, &from);
    CHECK(e != NULL);
    if (e) {
        CHECK_INT(e->code, CC_ERR_CORRUPT);
        CHECK(strstr(e->payload, "\"fail\":\"size_mismatch\"") != NULL); /* 守着 transfer.c “大小不符”说明的约定 */
    }
    CHECK(!cc_path_exists(p) && !cc_path_exists(part));

    /* 没有 SHA-256：拒绝下载，根本不请求安装包 */
    cc_mutex_lock(&G.mu);
    int before = G.n_pkg;
    cc_mutex_unlock(&G.mu);
    set_latest("6.0.0", 1, false, NULL, plen, url, NULL);
    e = download_once(c, &from);
    CHECK(e != NULL && strstr(e->payload, "\"fail\":\"missing_checksum\"") != NULL);
    set_latest("6.0.0", 1, false, "XYZ", plen, url, NULL); /* 不是 64 位十六进制 */
    e = download_once(c, &from);
    CHECK(e != NULL && strstr(e->payload, "\"fail\":\"missing_checksum\"") != NULL);
    char nothex[65];
    memset(nothex, 'g', 64);
    nothex[64] = 0;
    set_latest("6.0.0", 1, false, nothex, plen, url, NULL); /* 64 位但不是十六进制 */
    e = download_once(c, &from);
    CHECK(e != NULL && strstr(e->payload, "\"fail\":\"missing_checksum\"") != NULL);
    cc_mutex_lock(&G.mu);
    CHECK_INT(G.n_pkg, before);
    cc_mutex_unlock(&G.mu);

    /* 大写的 SHA-256 也认 */
    char upper[65];
    for (int i = 0; i < 65; i++) upper[i] = (char)(sha[i] >= 'a' && sha[i] <= 'f' ? sha[i] - 'a' + 'A' : sha[i]);
    set_latest("6.0.0", 1, false, upper, plen, url, NULL);
    e = download_once(c, &from);
    CHECK(e != NULL && e->code == 0);
    CHECK(cc_path_exists(p));

    /* 没有下载地址也没有对象键：no_package */
    set_latest("6.0.1", 2, false, sha, plen, NULL, NULL);
    e = download_once(c, &from);
    CHECK(e != NULL && strstr(e->payload, "\"fail\":\"no_package\"") != NULL);
    /* 换地址接口 404：no_package；给的不是 http(s)：no_package */
    cc_mutex_lock(&G.mu);
    G.dl_status = 404;
    snprintf(G.dl, sizeof G.dl, "{\"code\":40400,\"message\":\"版本不存在\"}");
    cc_mutex_unlock(&G.mu);
    set_latest("6.0.1", 2, false, sha, plen, NULL, "releases/x.dmg");
    e = download_once(c, &from);
    CHECK(e != NULL && strstr(e->payload, "\"fail\":\"no_package\"") != NULL);
    cc_mutex_lock(&G.mu);
    G.dl_status = 200;
    snprintf(G.dl, sizeof G.dl, "{\"success\":true,\"download_url\":\"ftp://x/y\"}");
    cc_mutex_unlock(&G.mu);
    e = download_once(c, &from);
    CHECK(e != NULL && strstr(e->payload, "\"fail\":\"no_package\"") != NULL);

    /* 直链过期（403）且有对象键：换一次新地址再下 */
    char fresh[200], olds[200];
    snprintf(olds, sizeof olds, "%s/pkg/b.dmg?sig=old", base);
    snprintf(fresh, sizeof fresh, "%s/pkg/b.dmg?sig=new", base);
    cc_mutex_lock(&G.mu);
    snprintf(G.dl, sizeof G.dl, "{\"success\":true,\"download_url\":\"%s\"}", fresh);
    G.n_download = 0;
    cc_mutex_unlock(&G.mu);
    set_latest("6.0.2", 3, false, sha, plen, olds, "releases/b.dmg");
    e = download_once(c, &from);
    CHECK(e != NULL && e->code == 0);
    cc_mutex_lock(&G.mu);
    CHECK_INT(G.n_download, 1);
    cc_mutex_unlock(&G.mu);
    /* 换来的地址仍过期：rejected，只换一次 */
    cc_mutex_lock(&G.mu);
    snprintf(G.dl, sizeof G.dl, "{\"success\":true,\"download_url\":\"%s\"}", olds);
    G.n_download = 0;
    cc_mutex_unlock(&G.mu);
    set_latest("6.0.3", 4, false, sha, plen, olds, "releases/b.dmg");
    e = download_once(c, &from);
    CHECK(e != NULL && strstr(e->payload, "\"fail\":\"rejected\"") != NULL);
    if (e) CHECK_INT(e->code, CC_ERR_EXPIRED);
    cc_mutex_lock(&G.mu);
    CHECK_INT(G.n_download, 1);
    cc_mutex_unlock(&G.mu);
    /* 过期但没有对象键：直接 rejected */
    set_latest("6.0.4", 5, false, sha, plen, olds, NULL);
    e = download_once(c, &from);
    CHECK(e != NULL && strstr(e->payload, "\"fail\":\"rejected\"") != NULL);

    /* 已是最新时手动下载：no_release */
    g_reset();
    cc_req r = cc_update_check(c);
    CHECK(wait_ev(c, CC_EV_UPDATE_CHECKED, r, &from, 5000) != NULL);
    r = cc_update_download(c);
    e = wait_ev(c, CC_EV_UPDATE_DOWNLOADED, r, &from, 5000);
    CHECK(e != NULL);
    if (e) {
        CHECK_INT(e->code, CC_ERR_INVALID);
        CHECK_STR(e->payload, "{\"ok\":false,\"fail\":\"no_release\"}");
    }
    upd_core_destroy(c);
    testsrv_stop(s, NULL);
    testsrv_handler = NULL;
}

/* ---------------------------------------------------------------- 续传与取消 */

static uint8_t *make_blob(size_t n, uint32_t seed) {
    uint8_t *b = malloc(n);
    if (!b) return NULL;
    uint32_t x = seed ? seed : 1;
    for (size_t i = 0; i < n; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        b[i] = (uint8_t)x;
    }
    return b;
}

static uint64_t file_len(const char *path) {
    cc_file *f = NULL;
    uint64_t n = 0;
    if (cc_file_open_read(path, &f) == 0) {
        cc_file_size(f, &n);
        cc_file_close(f);
    }
    return n;
}

void test_update_resume_cancel(void) {
    upd_dir();
    g_reset();
    testsrv_blob_reset();
    size_t blen = 600 * 1024;
    uint8_t *blob = make_blob(blen, 77);
    CHECK(blob != NULL);
    if (!blob) return;
    char sha[65];
    sha_hex(blob, blen, sha);
    testsrv_blob = blob;
    testsrv_blob_len = blen;
    testsrv_blob_stall_ms = 4000; /* 发完一半停 4 秒：此时取消 */
    testsrv_handler = upd_handler;
    int port = 0, bport = 0;
    testsrv *s = testsrv_start(SRV_HTTP_FN, &port);
    testsrv *b = testsrv_start(SRV_BLOB, &bport);
    CHECK(s != NULL && b != NULL);
    char base[96], url[200], p[1400], part[1500];
    base_for(base, sizeof base, port);
    snprintf(url, sizeof url, "http://127.0.0.1:%d/blob/pkg.dmg", bport);
    set_latest("7.0.0", 170, false, sha, (long long)blen, url, NULL);
    cc_core *c = upd_core(base, "zh");
    CHECK(c != NULL);
    if (!c || !s || !b) {
        if (c) upd_core_destroy(c);
        if (s) testsrv_stop(s, NULL);
        if (b) testsrv_stop(b, NULL);
        free(blob);
        return;
    }
    cc_update_status st;
    cc_update_status_get(c, &st);
    CHECK_STR(st.channel, cc_upd_build_is_arm64() ? "special-macos-arm64" : "special-macos-intel");
    pkg_path(p, sizeof p, "7.0.0+170", "package.dmg");
    snprintf(part, sizeof part, "%s.part", p);
    int from = 0;
    cc_req r = cc_update_check(c);
    const uev *e = wait_ev(c, CC_EV_UPDATE_CHECKED, r, &from, 5000);
    CHECK(e != NULL && e->code == CC_UPDATE_RESULT_OPTIONAL);
    /* 等收到一部分再取消 */
    e = wait_ev(c, CC_EV_UPDATE_PROGRESS, 0, &from, 5000);
    CHECK(e != NULL);
    for (int i = 0; i < 200 && file_len(part) < blen / 2; i++) cc_sleep_ms(10);
    cc_update_status_get(c, &st);
    CHECK_INT(st.phase, CC_UPDATE_DOWNLOADING);
    CHECK_INT(st.total, blen);
    uint64_t t0 = cc_now_ms();
    CHECK(cc_update_cancel(c));
    e = wait_ev(c, CC_EV_UPDATE_DOWNLOADED, 0, &from, 3000);
    CHECK(e != NULL);
    CHECK(cc_now_ms() - t0 < 2500);
    if (e) {
        CHECK_INT(e->code, CC_ERR_ABORTED);
        CHECK(strstr(e->payload, "\"fail\":\"cancelled\"") != NULL);
    }
    uint64_t kept = file_len(part);
    CHECK(kept > 0 && kept < blen); /* 已下的部分保留 */
    CHECK(!cc_path_exists(p));
    cc_update_status_get(c, &st);
    CHECK_INT(st.phase, CC_UPDATE_FAILED);
    CHECK_INT(st.fail, CC_UPDATE_FAIL_CANCELLED);
    CHECK(!cc_update_cancel(c)); /* 没有进行中的 */
    /* 换一个不停顿的安装包服务端（同一个包，只是地址变了：保留下载状态） */
    testsrv_stats bst;
    testsrv_stop(b, NULL);
    testsrv_blob_stall_ms = 0;
    b = testsrv_start(SRV_BLOB, &bport);
    CHECK(b != NULL);
    snprintf(url, sizeof url, "http://127.0.0.1:%d/blob/pkg.dmg", bport);
    set_latest("7.0.0", 170, false, sha, (long long)blen, url, NULL);

    /* 用户取消过的可选版本：再检查不自动下载 */
    r = cc_update_check(c);
    e = wait_ev(c, CC_EV_UPDATE_CHECKED, r, &from, 5000);
    CHECK(e != NULL && e->code == CC_UPDATE_RESULT_OPTIONAL);
    pump(c, 300);
    CHECK_INT(count_ev(CC_EV_UPDATE_DOWNLOADED, from), 0);

    cc_update_status_get(c, &st);
    CHECK_INT(st.phase, CC_UPDATE_FAILED);

    /* 手动下载一次（地址被拒绝而失败）：清除“用户取消过”，之后的检查恢复自动下载 */
    char denied[200];
    snprintf(denied, sizeof denied, "%s/pkg/x.dmg?sig=old", base);
    set_latest("7.0.0", 170, false, sha, (long long)blen, denied, NULL);
    r = cc_update_check(c); /* 拿到新地址（仍是取消过的版本：不自动下载） */
    CHECK(wait_ev(c, CC_EV_UPDATE_CHECKED, r, &from, 5000) != NULL);
    pump(c, 200);
    CHECK_INT(count_ev(CC_EV_UPDATE_DOWNLOADED, from), 0);
    r = cc_update_download(c);
    e = wait_ev(c, CC_EV_UPDATE_DOWNLOADED, r, &from, 5000);
    CHECK(e != NULL && strstr(e->payload, "\"fail\":\"rejected\"") != NULL);
    CHECK(file_len(part) == kept); /* 被拒绝不动已下的部分 */
    set_latest("7.0.0", 170, false, sha, (long long)blen, url, NULL);

    /* 自动下载：带 Range 续传，校验通过 */
    r = cc_update_check(c);
    CHECK(wait_ev(c, CC_EV_UPDATE_CHECKED, r, &from, 5000) != NULL);
    r = 0;
    e = wait_ev(c, CC_EV_UPDATE_DOWNLOADED, r, &from, 10000);
    CHECK(e != NULL && e->code == 0);
    if (e && e->code) fprintf(stderr, "    续传：%s %s\n", e->message, e->payload);
    CHECK(count_ev(CC_EV_UPDATE_PROGRESS, 0) >= 2);
    char *data = NULL;
    size_t n = 0;
    CHECK_INT(cc_file_read_all(p, blen + 16, &data, &n), 0);
    CHECK(data && n == blen && memcmp(data, blob, blen) == 0);
    free(data);
    testsrv_stop(b, &bst);
    char rh[64];
    snprintf(rh, sizeof rh, "Range: bytes=%llu-", (unsigned long long)kept);
    CHECK(strstr(bst.last_head, rh) != NULL);

    /* 下载中销毁核心：很快返回 */
    upd_core_destroy(c);
    cc_path_remove(p);
    testsrv_blob_reset();
    testsrv_blob = blob;
    testsrv_blob_len = blen;
    testsrv_blob_stall_ms = 5000;
    b = testsrv_start(SRV_BLOB, &bport);
    snprintf(url, sizeof url, "http://127.0.0.1:%d/blob/pkg.dmg", bport);
    set_latest("7.0.1", 171, true, sha, (long long)blen, url, NULL);
    c = upd_core(base, "zh");
    from = 0;
    r = cc_update_check(c);
    e = wait_ev(c, CC_EV_UPDATE_PROGRESS, 0, &from, 5000);
    CHECK(e != NULL);
    t0 = cc_now_ms();
    upd_core_destroy(c);
    CHECK(cc_now_ms() - t0 < 2000);

    /* 排队的下载被取消：各自推送取消；进行中的检查也能取消 */
    cc_mutex_lock(&G.mu);
    G.latest_delay = 3000;
    cc_mutex_unlock(&G.mu);
    c = upd_core(base, "zh");
    from = 0;
    int seen = g_latest_count();
    cc_req rc1 = cc_update_check(c);
    cc_req rd1 = cc_update_download(c);
    for (int i = 0; i < 300 && g_latest_count() <= seen; i++) cc_sleep_ms(10); /* 检查请求确实已经发出 */
    CHECK(g_latest_count() > seen);
    t0 = cc_now_ms();
    CHECK(cc_update_cancel(c));
    e = wait_ev(c, CC_EV_UPDATE_DOWNLOADED, rd1, &from, 2000);
    CHECK(e != NULL && e->code == CC_ERR_ABORTED);
    int from2 = 0;
    e = wait_ev(c, CC_EV_UPDATE_CHECKED, rc1, &from2, 2500);
    CHECK(e != NULL && e->code == CC_UPDATE_RESULT_FAILED);
    if (e) CHECK(strstr(e->payload, "\"fail\":\"cancelled\"") != NULL);
    CHECK(cc_now_ms() - t0 < 2500);
    cc_update_status_get(c, &st);
    CHECK_INT(st.check_failures, 0); /* 取消不计失败 */
    upd_core_destroy(c);

    testsrv_stop(b, NULL);
    testsrv_stop(s, NULL);
    testsrv_blob_reset();
    testsrv_handler = NULL;
    free(blob);
}

/* ---------------------------------------------------------------- 调度 */

void test_update_schedule(void) {
    upd_dir();
    g_reset();
    testsrv_handler = upd_handler;
    int port = 0;
    testsrv *s = testsrv_start(SRV_HTTP_FN, &port);
    CHECK(s != NULL);
    if (!s) return;
    char base[96];
    base_for(base, sizeof base, port);

    /* 不可用：没有 API 地址、版本不认识 */
    cc_core *c = upd_core(NULL, "normal");
    CHECK(c != NULL);
    CHECK(cc_update_check(c) == 0);
    CHECK(cc_update_download(c) == 0);
    CHECK_INT(cc_update_start(c, NULL), CC_ERR_INVALID);
    CHECK(!cc_update_cancel(c));
    cc_update_status st;
    cc_update_status_get(c, &st);
    CHECK_INT(st.phase, CC_UPDATE_IDLE);
    CHECK_STR(st.channel, "");
    upd_core_destroy(c);
    c = upd_core(base, "enterprise");
    CHECK(cc_update_check(c) == 0);
    upd_core_destroy(c);
    /* edition 为 NULL：按编译版本（RC_EDITION）定渠道，不当成正常版（合入 T017 后补） */
    c = upd_core(base, NULL);
    CHECK(c != NULL);
    if (c) {
        char want_ch[48];
        CHECK_INT(cc_upd_channel(cc_build_edition(), "macos", cc_upd_build_is_arm64(), want_ch, sizeof want_ch), 0);
        cc_update_status_get(c, &st);
        CHECK_STR(st.channel, want_ch);
        upd_core_destroy(c);
    }
    cc_update_status_get(NULL, &st);
    CHECK_INT(st.last_result, -1);

    /* 失败退避：50 → 100 → 200 → 200 …（retry_max 200）；成功后按 interval */
    c = upd_core(base, "normal");
    cc_mutex_lock(&G.mu);
    G.latest_status = 503;
    cc_mutex_unlock(&G.mu);
    cc_update_opts o;
    cc_update_opts_defaults(&o);
    o.start_delay_ms = 100;
    o.interval_ms = 1500;
    o.retry_min_ms = 50;
    o.retry_max_ms = 200;
    uint64_t t0 = cc_now_ms();
    CHECK_INT(cc_update_start(c, &o), 0);
    cc_update_status_get(c, &st);
    CHECK(st.scheduled);
    { /* 按实际流逝的时间判断，不假设 start 与读状态之间不卡顿（复核：原断言 > 50 在慢机器上会误报） */
        int64_t el = (int64_t)(cc_now_ms() - t0);
        CHECK(st.next_check_ms <= 100 && st.next_check_ms + el + 5 >= 100);
    }
    int from = 0;
    const uev *e = wait_ev(c, CC_EV_UPDATE_CHECKED, 0, &from, 3000);
    CHECK(e != NULL);
    CHECK(cc_now_ms() - t0 >= 90); /* 启动延迟 */
    if (e) {
        CHECK_INT(e->code, CC_UPDATE_RESULT_FAILED);
        CHECK(strstr(e->payload, "\"manual\":false") != NULL);
        CHECK(strstr(e->payload, "\"next_check_ms\":") != NULL);
    }
    for (int i = 0; i < 4; i++) CHECK(wait_ev(c, CC_EV_UPDATE_CHECKED, 0, &from, 3000) != NULL);
    cc_mutex_lock(&G.mu);
    int n = G.n_latest < 64 ? G.n_latest : 64;
    uint64_t at[64];
    memcpy(at, G.latest_at, sizeof at);
    cc_mutex_unlock(&G.mu);
    CHECK(n >= 5);
    if (n >= 5) {
        uint64_t g1 = at[1] - at[0], g2 = at[2] - at[1], g3 = at[3] - at[2], g4 = at[4] - at[3];
        if (!(g1 >= 45 && g2 >= 95 && g3 >= 190 && g4 >= 190 && g4 < 1000))
            fprintf(stderr, "    退避间隔：%llu %llu %llu %llu\n", (unsigned long long)g1, (unsigned long long)g2,
                    (unsigned long long)g3, (unsigned long long)g4);
        CHECK(g1 >= 45);  /* 50 */
        CHECK(g2 >= 95);  /* 100 */
        CHECK(g3 >= 190); /* 200 */
        CHECK(g4 >= 190 && g4 < 1000); /* 封顶 200，远小于 interval */
    }
    cc_update_status_get(c, &st);
    CHECK(st.check_failures >= 5);
    CHECK(st.next_check_ms >= 0 && st.next_check_ms <= 200);
    /* 恢复：下一次成功后失败计数清零，下次检查在 interval 之后 */
    cc_mutex_lock(&G.mu);
    G.latest_status = 200;
    cc_mutex_unlock(&G.mu);
    for (int i = 0; i < 20; i++) {
        e = wait_ev(c, CC_EV_UPDATE_CHECKED, 0, &from, 3000);
        if (!e || e->code != CC_UPDATE_RESULT_FAILED) break;
    }
    CHECK(e != NULL && e->code == CC_UPDATE_RESULT_NONE);
    cc_update_status_get(c, &st);
    CHECK_INT(st.check_failures, 0);
    CHECK(st.next_check_ms > 1000 && st.next_check_ms <= 1500);
    int before = g_latest_count();
    pump(c, 0);
    cc_sleep_ms(600);
    CHECK_INT(g_latest_count(), before); /* interval 内不再查 */
    /* 手动检查也改写下一次的时间 */
    cc_req r = cc_update_check(c);
    e = wait_ev(c, CC_EV_UPDATE_CHECKED, r, &from, 3000);
    CHECK(e != NULL && strstr(e->payload, "\"manual\":true") != NULL);
    cc_update_status_get(c, &st);
    CHECK(st.next_check_ms > 1200);
    /* 一个周期后自动再查 */
    e = wait_ev(c, CC_EV_UPDATE_CHECKED, 0, &from, 4000);
    CHECK(e != NULL && strstr(e->payload, "\"manual\":false") != NULL);
    /* 停止：不再自动检查，手动仍可用 */
    cc_update_stop(c);
    cc_update_status_get(c, &st);
    CHECK(!st.scheduled);
    CHECK_INT(st.next_check_ms, -1);
    before = g_latest_count();
    cc_sleep_ms(1800);
    CHECK_INT(g_latest_count(), before);
    r = cc_update_check(c);
    CHECK(wait_ev(c, CC_EV_UPDATE_CHECKED, r, &from, 3000) != NULL);
    /* start_delay 为负：开启参数但不自动检查 */
    o.start_delay_ms = -1;
    CHECK_INT(cc_update_start(c, &o), 0);
    cc_update_status_get(c, &st);
    CHECK(!st.scheduled);
    before = g_latest_count();
    cc_sleep_ms(300);
    CHECK_INT(g_latest_count(), before);
    upd_core_destroy(c);

    testsrv_stop(s, NULL);
    testsrv_handler = NULL;
}

/* 复核 #1：服务端 426 → 有新版本一律按强制（发布记录没标强制、自动下载关着也下载）；
 * 复核 #2：同版本同构建号重新发包（SHA 变了）时，旧包留下的 .part 不拿来续传 */
void test_update_required_and_repack(void) {
    upd_dir();
    g_reset();
    testsrv_blob_reset();
    size_t blen = 200 * 1024;
    uint8_t *blob = make_blob(blen, 91);
    CHECK(blob != NULL);
    if (!blob) return;
    char sha[65];
    sha_hex(blob, blen, sha);
    testsrv_blob = blob;
    testsrv_blob_len = blen;
    testsrv_blob_stall_ms = 0;
    testsrv_handler = upd_handler;
    int port = 0, bport = 0;
    testsrv *s = testsrv_start(SRV_HTTP_FN, &port);
    testsrv *b = testsrv_start(SRV_BLOB, &bport);
    CHECK(s != NULL && b != NULL);
    char base[96], url[200], p[1400], part[1500], mk[1500];
    base_for(base, sizeof base, port);
    snprintf(url, sizeof url, "http://127.0.0.1:%d/blob/pkg.dmg", bport);
    set_latest("8.0.0", 180, false, sha, (long long)blen, url, NULL); /* 没标强制 */
    cc_core *c = s && b ? upd_core(base, "normal") : NULL;
    CHECK(c != NULL);
    if (!c) {
        if (s) testsrv_stop(s, NULL);
        if (b) testsrv_stop(b, NULL);
        free(blob);
        return;
    }
    cc_update_set_auto_download(c, false);
    /* 旧包（同版本同构建号、别的 SHA）留下的 .part：前 64 KB 是别的内容 */
    pkg_path(p, sizeof p, "8.0.0+180", "package.dmg");
    snprintf(part, sizeof part, "%s.part", p);
    snprintf(mk, sizeof mk, "%s" SEP "updates" SEP "8.0.0+180", g_dir);
    CHECK_INT(cc_path_mkdirs(mk), 0);
    {
        cc_file *f = NULL;
        CHECK_INT(cc_file_open(part, &f), 0);
        uint8_t *junk = make_blob(64 * 1024, 5);
        if (f && junk) CHECK_INT(cc_file_write_at(f, 0, junk, 64 * 1024), 0);
        cc_file_close(f);
        free(junk);
    }
    int from = 0;
    /* 任一请求收到 426：核心自动标记并检查一次（req 0），结果按强制，自动下载 */
    cc_auth_login(c, "alice", "pw");
    const uev *e = wait_ev(c, CC_EV_UPDATE_CHECKED, 0, &from, 5000);
    CHECK(e != NULL && e->code == CC_UPDATE_RESULT_MANDATORY);
    e = wait_ev(c, CC_EV_UPDATE_DOWNLOADED, 0, &from, 8000);
    CHECK(e != NULL);
    if (e) {
        CHECK_INT(e->code, 0); /* 旧 .part 被清掉从头下：一次成功，不先报 checksum_mismatch */
        CHECK(strstr(e->payload, "\"ok\":true") != NULL);
    }
    CHECK(cc_path_exists(p));
    cc_update_status st;
    cc_update_status_get(c, &st);
    CHECK_INT(st.phase, CC_UPDATE_READY);
    /* 再收到 426 不重复检查 */
    int n0 = g_latest_count();
    cc_auth_login(c, "alice", "pw");
    pump(c, 300);
    CHECK_INT(g_latest_count(), n0);
    upd_core_destroy(c);
    testsrv_stop(s, NULL);
    testsrv_stop(b, NULL);
    testsrv_blob = NULL;
    testsrv_blob_len = 0;
    free(blob);
}

/* 窄复核补测：定时检查进行中时 next_check_ms 报 0（不是 -1“没安排”）；进行中取消返回 true，结束后返回 false */
void test_update_inflight_status(void) {
    upd_dir();
    g_reset();
    testsrv_handler = upd_handler;
    int port = 0;
    testsrv *s = testsrv_start(SRV_HTTP_FN, &port);
    CHECK(s != NULL);
    if (!s) return;
    char base[96];
    base_for(base, sizeof base, port);
    cc_core *c = upd_core(base, "normal");
    CHECK(c != NULL);
    if (!c) {
        testsrv_stop(s, NULL);
        return;
    }
    cc_mutex_lock(&G.mu);
    G.latest_delay = 800;
    cc_mutex_unlock(&G.mu);
    cc_update_opts o;
    cc_update_opts_defaults(&o);
    o.start_delay_ms = 10;
    o.interval_ms = 60000;
    CHECK_INT(cc_update_start(c, &o), 0);
    for (int i = 0; i < 200 && g_latest_count() == 0; i++) cc_sleep_ms(5);
    CHECK(g_latest_count() > 0);
    cc_sleep_ms(50);
    cc_update_status st;
    cc_update_status_get(c, &st);
    CHECK(st.scheduled);
    CHECK_INT(st.next_check_ms, 0);
    CHECK(cc_update_cancel(c)); /* 检查在途：确实取消了 */
    int from = 0;
    const uev *e = wait_ev(c, CC_EV_UPDATE_CHECKED, 0, &from, 3000);
    CHECK(e != NULL && e->code == CC_UPDATE_RESULT_FAILED);
    pump(c, 100);
    CHECK(!cc_update_cancel(c)); /* 已经结束：没有可取消的 */
    upd_core_destroy(c);
    testsrv_stop(s, NULL);
}
