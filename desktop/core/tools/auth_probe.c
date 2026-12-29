/* 认证联调探针（022 T073，命令行，不开窗口）：对真实 API 走一遍注册、登录、/auth/me、令牌失效后刷新（含并发）、
 * 续签后设备名保留、退出撤销本机设备、撤销后旧刷新令牌被拒，以及经核心加载用户协议。
 * 用法：core_auth_probe <API 基址> [platform]
 *   例：core_auth_probe http://127.0.0.1:8010 macos
 * 默认注册一个一次性账号（t073p + 随机数字），密码随机生成、不打印——只用于本项目自己的开发环境（本机 API）。
 * 设置环境变量 CHATLY_PROBE_ACCOUNT / CHATLY_PROBE_PASSWORD 时改用已有测试账号（例如生产环境2 的长期测试账号，
 * 密码经 scripts/ops/test-account.sh 读取），跳过注册与错密码两步；本次创建的登录设备最后都会被撤销。全部通过时退出码 0。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../include/chatly_core.h"
#include "../src/api.h"
#include "../src/auth.h"
#include "../src/crypto.h"
#include "../src/net.h"
#include "../src/thread.h"

static cc_mutex g_fail_mu;
static int g_fail;
static void fail_inc(void) {
    cc_mutex_lock(&g_fail_mu);
    g_fail++;
    cc_mutex_unlock(&g_fail_mu);
}
#define EXPECT(cond, what)                                                   \
    do {                                                                     \
        bool ok_ = (cond);                                                   \
        printf("%s %s\n", ok_ ? "[ok]  " : "[FAIL]", what);                  \
        if (!ok_) fail_inc();                                                \
    } while (0)

static int g_end_calls, g_end_reason;
static void on_end(void *ctx, int reason, const char *msg) {
    (void)ctx;
    printf("        会话结束回调 reason=%d message=%s\n", reason, msg);
    g_end_calls++;
    g_end_reason = reason;
}

/* GET /auth/devices，找当前设备：写出 deviceId 与 deviceName；另数已撤销的设备 */
static bool current_device(cc_auth *a, char *id, size_t idcap, char *name, size_t namecap, int *revoked) {
    cc_api_req q = { 0 };
    q.path = "/auth/devices";
    cc_api_result r;
    bool found = false;
    if (revoked) *revoked = 0;
    if (cc_auth_call(a, &q, &r, 0) == 0 && cj_is_arr(r.payload)) {
        for (size_t i = 0; i < cj_arr_size(r.payload); i++) {
            cj_val *d = cj_arr_get(r.payload, i);
            cj_val *rev = cj_obj_get(d, "revokedAt");
            if (revoked && rev && !cj_is_null(rev)) (*revoked)++;
            if (cj_get_bool(cj_obj_get(d, "isCurrent")) && (!rev || cj_is_null(rev))) {
                snprintf(id, idcap, "%s", cj_get_str(cj_obj_get(d, "deviceId")) ? cj_get_str(cj_obj_get(d, "deviceId")) : "");
                snprintf(name, namecap, "%s",
                         cj_get_str(cj_obj_get(d, "deviceName")) ? cj_get_str(cj_obj_get(d, "deviceName")) : "");
                found = true;
            }
        }
    } else {
        printf("        列设备失败：kind=%s status=%ld %s\n", cc_api_fail_name(r.fail), r.status, r.message);
    }
    cc_api_result_free(&r);
    return found;
}

static void me_thread(void *p) {
    cc_auth *a = (cc_auth *)p;
    cc_api_req q = { 0 };
    q.path = "/auth/me";
    cc_api_result r;
    if (cc_auth_call(a, &q, &r, 0) != 0) fail_inc(), printf("[FAIL] 并发 /auth/me 失败 kind=%s\n", cc_api_fail_name(r.fail));
    cc_api_result_free(&r);
}

static cc_mutex wmu;
static cc_cond wcv;
static int wakes;
static void on_wake(void *p) {
    (void)p;
    cc_mutex_lock(&wmu);
    wakes++;
    cc_cond_broadcast(&wcv);
    cc_mutex_unlock(&wmu);
}

int main(int argc, char **argv) {
    cc_mutex_init(&g_fail_mu);
    if (argc < 2) {
        fprintf(stderr, "用法：%s <API 基址> [macos|windows]\n", argv[0]);
        return 2;
    }
    const char *base = argv[1];
    const char *plat = argc > 2 ? argv[2] : "macos";
    const char *devname = strcmp(plat, "windows") == 0 ? "Windows" : "Mac";
    printf("%s\nAPI %s，平台 %s\n", cc_version(), base, plat);

    cc_net_config nc = { CC_PROXY_DIRECT, NULL, 0, "Chatly-probe/0" };
    char err[256] = "";
    cc_net *n = cc_net_create(&nc, err, sizeof err);
    cc_api_config acfg = { base, "zh-Hans", plat, "4.2.0", NULL };
    cc_api *api = n ? cc_api_create(n, &acfg) : NULL;
    cc_auth *a = api ? cc_auth_create(api, devname, plat, on_end, NULL) : NULL;
    if (!a) {
        fprintf(stderr, "初始化失败：%s\n", err);
        return 2;
    }

    /* 一次性账号与随机密码 */
    uint8_t rnd[12];
    cc_random_bytes(rnd, sizeof rnd);
    char acc[64], pw[256];
    const char *ea = getenv("CHATLY_PROBE_ACCOUNT"), *ep = getenv("CHATLY_PROBE_PASSWORD");
    bool existing = ea && *ea && ep && *ep;
    cc_api_result r;
    if (existing) {
        snprintf(acc, sizeof acc, "%s", ea);
        snprintf(pw, sizeof pw, "%s", ep);
        cc_auth_normalize_account(ea, acc, sizeof acc);
        printf("账号 %s（已有测试账号，跳过注册）\n", acc);
    } else {
        snprintf(acc, sizeof acc, "t073p%u", (unsigned)((rnd[0] << 16 | rnd[1] << 8 | rnd[2]) % 1000000));
        cc_hex_lower(rnd + 3, 8, pw);
        strcat(pw, "Aa1");
        printf("账号 %s\n", acc);
        EXPECT(cc_auth_do_register(a, acc, pw, NULL, NULL, &r) == 0, "注册");
        if (r.fail) printf("        kind=%s status=%ld code=%lld %s\n", cc_api_fail_name(r.fail), r.status, (long long)r.code, r.message);
        cc_api_result_free(&r);
        EXPECT(cc_auth_do_register(a, acc, pw, NULL, NULL, &r) != 0 && r.has_code && r.code == 40901, "重复注册返回 40901");
        cc_api_result_free(&r);
        EXPECT(cc_auth_do_login(a, acc, "wrong-password", NULL, &r) != 0 && r.status == 401 && r.has_code && r.code == 40004,
               "密码错返回 401/40004");
        cc_api_result_free(&r);
    }

    char upper[80];
    snprintf(upper, sizeof upper, "  %s ", acc);
    for (char *p = upper; *p; p++)
        if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 'a' + 'A');
    EXPECT(cc_auth_do_login(a, upper, pw, NULL, &r) == 0, "大写加空白的账号登录（规范化）");
    cc_api_result_free(&r);
    cc_session_info si;
    cc_auth_get(a, &si);
    printf("        user_id=%s username=%s device_id=%s\n", si.user_id, si.username, si.device_id);
    EXPECT(si.logged_in && strcmp(si.username, acc) == 0 && si.device_id[0], "会话里有用户与设备 ID");

    cc_api_req q = { 0 };
    q.path = "/auth/me";
    EXPECT(cc_auth_call(a, &q, &r, 0) == 0, "/auth/me");
    cc_api_result_free(&r);

    char id1[80], name1[80], id2[80], name2[80];
    int revoked = 0;
    EXPECT(current_device(a, id1, sizeof id1, name1, sizeof name1, NULL), "设备列表里有当前设备");
    printf("        当前设备 %s 名称 %s\n", id1, name1);
    EXPECT(strcmp(name1, devname) == 0, "设备名为本机平台名");

    /* 访问令牌失效 → 刷新 → 重放 */
    cc_auth_debug_break_token(a);
    EXPECT(cc_auth_call(a, &q, &r, 0) == 0, "令牌失效后 /auth/me 自动刷新并重放成功");
    cc_api_result_free(&r);
    EXPECT(cc_auth_refresh_count(a) == 1, "刷新了 1 次");
    EXPECT(current_device(a, id2, sizeof id2, name2, sizeof name2, NULL) && strcmp(id1, id2) == 0 && strcmp(name2, devname) == 0,
           "续签后设备 ID 与设备名不变");

    /* 并发：4 个请求同时遇到失效令牌，只刷新 1 次 */
    cc_auth_debug_break_token(a);
    cc_thread th[4];
    int before_fail = g_fail;
    bool started[4];
    for (int i = 0; i < 4; i++)
        if (!(started[i] = cc_thread_start(&th[i], me_thread, a) == 0)) fail_inc();
    for (int i = 0; i < 4; i++)
        if (started[i]) cc_thread_join(&th[i]);
    EXPECT(g_fail == before_fail && cc_auth_refresh_count(a) == 2, "并发 4 个请求只刷新 1 次且都成功");

    /* 记下刷新令牌，退出后验证它已失效 */
    char rt[512] = "";
    cc_auth_debug_refresh_token(a, rt, sizeof rt);

    /* 退出：撤销本机设备 */
    EXPECT(cc_auth_do_logout(a, 5000, NULL), "退出时撤销了本机设备");
    cc_auth_get(a, &si);
    EXPECT(!si.logged_in, "退出后会话已清空");

    /* 撤销后旧的刷新令牌被拒 */
    char body[640];
    snprintf(body, sizeof body, "{\"refresh_token\":\"%s\"}", rt);
    cc_api_req rq = { 0 };
    rq.method = "POST";
    rq.path = "/auth/refresh";
    rq.json = body;
    cc_api_call(api, &rq, &r);
    printf("        旧刷新令牌：status=%ld code=%lld\n", r.status, (long long)r.code);
    EXPECT(r.status == 401 && r.has_code && r.code == 40002, "撤销后旧刷新令牌返回 401/40002");
    cc_api_result_free(&r);
    memset(rt, 0, sizeof rt);
    memset(body, 0, sizeof body);

    /* 重新登录：设备列表里能看到被撤销的旧设备 */
    EXPECT(cc_auth_do_login(a, acc, pw, NULL, &r) == 0, "重新登录");
    cc_api_result_free(&r);
    char id3[80], name3[80];
    EXPECT(current_device(a, id3, sizeof id3, name3, sizeof name3, &revoked) && strcmp(id3, id1) != 0 && revoked >= 1,
           "新设备 ID 不同，旧设备已撤销");

    /* 刷新被拒 → 会话结束回调：撤销当前设备（不经退出流程），再让令牌失效 */
    char path[160];
    snprintf(path, sizeof path, "/auth/devices/%s/revoke", id3);
    cc_api_req vq = { 0 };
    vq.method = "POST";
    vq.path = path;
    EXPECT(cc_auth_call(a, &vq, &r, 0) == 0, "在别处撤销当前设备");
    cc_api_result_free(&r);
    cc_auth_debug_break_token(a);
    g_end_calls = 0;
    EXPECT(cc_auth_call(a, &q, &r, 0) != 0 && r.status == 401, "设备已撤销：请求失败");
    cc_api_result_free(&r);
    EXPECT(g_end_calls == 1 && g_end_reason == CC_AUTH_END_REVOKED, "会话结束回调一次，原因为已撤销");
    cc_auth_get(a, &si);
    EXPECT(!si.logged_in, "会话已清空");

    cc_auth_destroy(a);
    cc_api_destroy(api);
    cc_net_destroy(n);
    memset(pw, 0, sizeof pw);

    /* 经核心加载用户协议 */
    cc_mutex_init(&wmu);
    cc_cond_init(&wcv);
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = base;
    cfg.platform = plat;
    cfg.app_version = "4.2.0";
    cfg.ui_language = "es";
    cfg.wake = on_wake;
    cc_core *c = cc_core_create(&cfg);
    cc_req req = c ? cc_agreement_load(c) : 0;
    uint64_t deadline = cc_now_ms() + 15000;
    bool got = false;
    while (req && !got && cc_now_ms() < deadline) {
        const cc_event *ev;
        size_t k = cc_events_poll(c, &ev);
        for (size_t i = 0; i < k; i++)
            if (ev[i].req == req) {
                got = true;
                char head[200];
                snprintf(head, sizeof head, "%s", ev[i].payload_json);
                printf("        协议：kind=%u %s…\n", ev[i].kind, head);
                EXPECT(ev[i].kind == CC_EV_DONE && strstr(ev[i].payload_json, "\"title\""), "经核心加载用户协议");
            }
        cc_mutex_lock(&wmu);
        int w0 = wakes;
        while (wakes == w0 && cc_now_ms() < deadline) cc_cond_timedwait(&wcv, &wmu, 100);
        cc_mutex_unlock(&wmu);
    }
    if (!got) EXPECT(false, "经核心加载用户协议（超时）");
    cc_core_destroy(c);

    printf("%s：%d 项失败\n", g_fail ? "未通过" : "全部通过", g_fail);
    return g_fail ? 1 : 0;
}
