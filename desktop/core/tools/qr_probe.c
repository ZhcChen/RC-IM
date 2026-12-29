/* 扫码登录联调探针（022 T074，命令行，不开窗口）：对真实 API 走“桌面创建二维码 → 另一个已登录账号（扮演手机）调用
 * 确认接口 → 桌面经推送 / 轮询拿到登录码并兑换 → 桌面会话建立”，并验证：兑换时提交的设备名与平台进了设备列表、
 * 登录码只能用一次（之后查询报 expired）、取消后服务端状态为 cancelled、只轮询（不配 WS）也能走通。
 * 用法：core_qr_probe <API 基址> <WS 地址> [macos|windows]
 *   例：core_qr_probe http://127.0.0.1:8010 ws://127.0.0.1:8010/ws macos
 * 手机端账号：默认注册一次性账号（t074p + 随机数字），密码随机生成、不打印——只用于本项目自己的开发环境（本机 API）；
 * 设置 CHATLY_PROBE_ACCOUNT / CHATLY_PROBE_PASSWORD 时改用已有测试账号（经 scripts/ops/test-account.sh 读取）。
 * 本次创建的登录设备（手机端与桌面端）最后都会被撤销。全部通过时退出码 0。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../include/chatly_core.h"
#include "../src/api.h"
#include "../src/auth.h"
#include "../src/crypto.h"
#include "../src/net.h"
#include "../src/thread.h"

static int g_fail;
#define EXPECT(cond, what)                                  \
    do {                                                    \
        bool ok_ = (cond);                                  \
        printf("%s %s\n", ok_ ? "[ok]  " : "[FAIL]", what); \
        if (!ok_) g_fail++;                                 \
    } while (0)

static void on_end(void *ctx, int reason, const char *msg) {
    (void)ctx;
    printf("        手机端会话结束 reason=%d %s\n", reason, msg);
}

typedef struct {
    uint32_t kind;
    int32_t code;
    char payload[2048];
    uint64_t at;
} pev;

static pev g_ev[256];
static int g_nev;

static void pump(cc_core *c) {
    const cc_event *e;
    size_t n = cc_events_poll(c, &e);
    for (size_t i = 0; i < n && g_nev < 256; i++) {
        g_ev[g_nev].kind = e[i].kind;
        g_ev[g_nev].code = e[i].code;
        g_ev[g_nev].at = cc_now_ms();
        snprintf(g_ev[g_nev].payload, sizeof g_ev[0].payload, "%s", e[i].payload_json);
        if (e[i].kind == CC_EV_QR_LOGIN) {
            char head[200];
            snprintf(head, sizeof head, "%s", e[i].payload_json);
            printf("        事件 qr phase=%d %s\n", e[i].code, head);
        }
        g_nev++;
    }
}

static int find_qr(int phase, int from) {
    for (int i = from; i < g_nev; i++)
        if (g_ev[i].kind == CC_EV_QR_LOGIN && g_ev[i].code == phase) return i;
    return -1;
}

static int find_kind(uint32_t kind, int from) {
    for (int i = from; i < g_nev; i++)
        if (g_ev[i].kind == kind) return i;
    return -1;
}

static int wait_qr(cc_core *c, int phase, int from, int ms) {
    uint64_t end = cc_now_ms() + (uint64_t)ms;
    int i;
    while ((i = find_qr(phase, from)) < 0 && cc_now_ms() < end) {
        pump(c);
        cc_sleep_ms(10);
    }
    return i;
}

static bool qr_content(int i, char out[40]) {
    const char *p = i >= 0 ? strstr(g_ev[i].payload, "\"qr_content\":\"") : NULL;
    if (!p) return false;
    snprintf(out, 40, "%.36s", p + 14);
    return true;
}

/* 手机端确认 */
static bool phone_confirm(cc_auth *phone, const char *qr_id, cc_api_result *r) {
    char path[96];
    snprintf(path, sizeof path, "/auth/qr/sessions/%s/confirm", qr_id);
    cc_api_req q = { 0 };
    q.method = "POST";
    q.path = path;
    q.json = "{\"device_name\":\"iPhone\",\"platform\":\"ios\"}";
    return cc_auth_call(phone, &q, r, 0) == 0;
}

/* 匿名查询扫码会话状态 */
static void anon_status(cc_api *api, const char *qr_id, char *out, size_t cap) {
    char path[96];
    snprintf(path, sizeof path, "/auth/qr/sessions/%s", qr_id);
    cc_api_req q = { 0 };
    q.path = path;
    cc_api_result r;
    out[0] = 0;
    if (cc_api_call(api, &q, &r) == 0) {
        cj_val *s = cj_obj_get(r.payload, "status");
        snprintf(out, cap, "%s", cj_is_str(s) ? cj_get_str(s) : "?");
        if (cj_obj_get(r.payload, "loginCode")) snprintf(out + strlen(out), cap - strlen(out), "+code");
    } else {
        snprintf(out, cap, "fail:%s/%ld", cc_api_fail_name(r.fail), r.status);
    }
    cc_api_result_free_secret(&r);
}

/* 手机端账号的设备列表里找名为 name、未撤销、platform 相符的设备个数 */
static int count_devices(cc_auth *phone, const char *name, const char *platform) {
    cc_api_req q = { 0 };
    q.path = "/auth/devices";
    cc_api_result r;
    int n = 0;
    if (cc_auth_call(phone, &q, &r, 0) == 0 && cj_is_arr(r.payload)) {
        for (size_t i = 0; i < cj_arr_size(r.payload); i++) {
            cj_val *d = cj_arr_get(r.payload, i);
            cj_val *rev = cj_obj_get(d, "revokedAt"), *dn = cj_obj_get(d, "deviceName"), *pf = cj_obj_get(d, "platform");
            if (rev && !cj_is_null(rev)) continue;
            if (cj_is_str(dn) && strcmp(cj_get_str(dn), name) == 0 &&
                (!platform || (cj_is_str(pf) && strcmp(cj_get_str(pf), platform) == 0)))
                n++;
        }
    }
    cc_api_result_free(&r);
    return n;
}

static cc_core *open_core(const char *base, const char *ws, const char *plat) {
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = base;
    cfg.ws_url = ws;
    cfg.platform = plat;
    cfg.app_version = "4.2.0";
    cfg.build_number = 1;
    cfg.ui_language = "es";
    return cc_core_create(&cfg);
}

/* 桌面端：扫码一次直到 DONE，返回确认到 DONE 的毫秒数（失败 -1） */
static long scan_once(cc_core *c, cc_auth *phone, const char *label, char qr_out[40]) {
    int at = g_nev;
    EXPECT(cc_qr_login_start(c) == 0, "开始扫码登录");
    int iw = wait_qr(c, CC_QRL_WAITING, at, 15000);
    char id[40] = "";
    EXPECT(iw >= 0 && qr_content(iw, id), "收到 WAITING 与二维码内容");
    snprintf(qr_out, 40, "%s", id);
    if (!id[0]) return -1;
    printf("        二维码内容 %s（%s）\n", id, label);
    cc_qr_login_status st;
    for (int k = 0; k < 300; k++) { /* 等推送连接就绪（最多 3 s；没有 WS 时不等） */
        cc_qr_login_status_get(c, &st);
        if (st.push_ready) break;
        if (strstr(label, "仅轮询")) break;
        cc_sleep_ms(10);
    }
    printf("        推送连接就绪=%d\n", st.push_ready);
    uint64_t t0 = cc_now_ms();
    cc_api_result r;
    bool ok = phone_confirm(phone, id, &r);
    if (!ok) printf("        确认失败 kind=%s status=%ld code=%lld %s\n", cc_api_fail_name(r.fail), r.status, (long long)r.code, r.message);
    cc_api_result_free(&r);
    EXPECT(ok, "手机端（另一个已登录账号）调用确认接口");
    int is = wait_qr(c, CC_QRL_SIGNING_IN, at, 15000);
    int id_done = wait_qr(c, CC_QRL_DONE, at, 15000);
    long ms_sign = is >= 0 ? (long)(g_ev[is].at - t0) : -1;
    long ms_done = id_done >= 0 ? (long)(g_ev[id_done].at - t0) : -1;
    printf("        确认 → SIGNING_IN %ld ms，→ DONE %ld ms\n", ms_sign, ms_done);
    EXPECT(id_done >= 0, "桌面端兑换成功（DONE）");
    if (id_done >= 0) EXPECT(!strstr(g_ev[id_done].payload, "\"token\""), "DONE 事件不含令牌");
    return ms_done;
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "用法：%s <API 基址> <WS 地址> [macos|windows]\n", argv[0]);
        return 2;
    }
    const char *base = argv[1], *ws = argv[2];
    const char *plat = argc > 3 ? argv[3] : "macos";
    const char *devname = strcmp(plat, "windows") == 0 ? "Windows" : "Mac";
    printf("%s\nAPI %s，WS %s，平台 %s\n", cc_version(), base, ws, plat);

    /* 手机端（另一个已登录账号） */
    cc_net_config nc = { CC_PROXY_DIRECT, NULL, 0, "Chatly-probe/0" };
    char err[256] = "";
    cc_net *n = cc_net_create(&nc, err, sizeof err);
    cc_api_config acfg = { base, "zh-Hans", "ios", "4.2.0", NULL };
    cc_api *api = n ? cc_api_create(n, &acfg) : NULL;
    cc_auth *phone = api ? cc_auth_create(api, "iPhone", "ios", on_end, NULL) : NULL;
    if (!phone) {
        fprintf(stderr, "初始化失败：%s\n", err);
        return 2;
    }
    uint8_t rnd[12];
    cc_random_bytes(rnd, sizeof rnd);
    char acc[64], pw[256];
    const char *ea = getenv("CHATLY_PROBE_ACCOUNT"), *ep = getenv("CHATLY_PROBE_PASSWORD");
    cc_api_result r;
    if (ea && *ea && ep && *ep) {
        cc_auth_normalize_account(ea, acc, sizeof acc);
        snprintf(pw, sizeof pw, "%s", ep);
        printf("手机端账号 %s（已有测试账号）\n", acc);
    } else {
        snprintf(acc, sizeof acc, "t074p%u", (unsigned)((rnd[0] << 16 | rnd[1] << 8 | rnd[2]) % 1000000));
        cc_hex_lower(rnd + 3, 8, pw);
        strcat(pw, "Aa1");
        printf("手机端账号 %s（一次性）\n", acc);
        EXPECT(cc_auth_do_register(phone, acc, pw, NULL, NULL, &r) == 0, "注册手机端一次性账号");
        cc_api_result_free(&r);
    }
    EXPECT(cc_auth_do_login(phone, acc, pw, NULL, &r) == 0, "手机端登录");
    cc_api_result_free_secret(&r);
    memset(pw, 0, sizeof pw);
    cc_session_info ps;
    cc_auth_get(phone, &ps);
    int mac_before = count_devices(phone, devname, plat);

    /* 1. 带推送：创建 → 确认 → 兑换 */
    cc_core *c = open_core(base, ws, plat);
    char qr1[40] = "";
    long ms = c ? scan_once(c, phone, "推送 + 轮询", qr1) : -1;
    cc_session_info si;
    cc_session_get(c, &si);
    printf("        桌面会话 user=%s device=%s\n", si.user_id, si.device_id);
    EXPECT(si.logged_in && strcmp(si.user_id, ps.user_id) == 0, "桌面会话是确认端的账号");
    EXPECT(ms >= 0 && ms < 1500, "推送加速：确认后 1.5 s 内完成（轮询间隔 2 s）");
    EXPECT(count_devices(phone, devname, plat) == mac_before + 1, "设备列表多了一台本机设备（设备名与平台为兑换时提交的值）");
    char st[64];
    cc_sleep_ms(500); /* 码来自推送时，核心兑换后会匿名查询一次把服务端留着的码取走（异步） */
    anon_status(api, qr1, st, sizeof st);
    printf("        兑换后查询该二维码：%s\n", st);
    EXPECT(strcmp(st, "expired") == 0, "兑换后服务端已不再留着登录码：查询报 expired");
    cc_api_result cr;
    EXPECT(!phone_confirm(phone, qr1, &cr) && cr.has_code, "已处理的二维码不能再确认");
    printf("        再次确认：status=%ld code=%lld\n", cr.status, (long long)cr.code);
    cc_api_result_free(&cr);
    EXPECT(cc_qr_login_start(c) == CC_ERR_BUSY, "已登录时不能开始扫码");
    /* 退出：撤销桌面设备 */
    int at = g_nev;
    cc_auth_logout(c);
    uint64_t end = cc_now_ms() + 10000;
    while (find_kind(CC_EV_DONE, at) < 0 && cc_now_ms() < end) {
        pump(c);
        cc_sleep_ms(10);
    }
    int il = find_kind(CC_EV_DONE, at);
    EXPECT(il >= 0 && strstr(g_ev[il].payload, "\"revoked\":true"), "桌面退出并撤销扫码登录的设备");

    /* 2. 取消：服务端状态变 cancelled */
    at = g_nev;
    EXPECT(cc_qr_login_start(c) == 0, "再次开始");
    int iw = wait_qr(c, CC_QRL_WAITING, at, 15000);
    char qr2[40] = "";
    EXPECT(qr_content(iw, qr2), "收到新二维码");
    cc_qr_login_cancel(c);
    end = cc_now_ms() + 5000;
    st[0] = 0;
    while (cc_now_ms() < end) {
        anon_status(api, qr2, st, sizeof st);
        if (strcmp(st, "cancelled") == 0) break;
        cc_sleep_ms(100);
    }
    printf("        取消后查询：%s\n", st);
    EXPECT(strcmp(st, "cancelled") == 0, "取消后服务端状态为 cancelled");
    EXPECT(!phone_confirm(phone, qr2, &cr), "已取消的二维码不能确认");
    cc_api_result_free(&cr);
    cc_core_destroy(c);

    /* 3. 只轮询（不配 WS） */
    g_nev = 0;
    cc_core *c2 = open_core(base, NULL, plat);
    char qr3[40];
    ms = c2 ? scan_once(c2, phone, "仅轮询", qr3) : -1;
    EXPECT(ms >= 0 && ms < 4500, "仅轮询：确认后一个轮询间隔左右完成");
    cc_session_get(c2, &si);
    EXPECT(si.logged_in && strcmp(si.user_id, ps.user_id) == 0, "仅轮询：桌面会话是确认端的账号");
    at = g_nev;
    cc_auth_logout(c2);
    end = cc_now_ms() + 10000;
    while (find_kind(CC_EV_DONE, at) < 0 && cc_now_ms() < end) {
        pump(c2);
        cc_sleep_ms(10);
    }
    il = find_kind(CC_EV_DONE, at);
    EXPECT(il >= 0 && strstr(g_ev[il].payload, "\"revoked\":true"), "仅轮询：桌面退出并撤销设备");
    cc_core_destroy(c2);

    EXPECT(count_devices(phone, devname, plat) == mac_before, "本次扫码登录的桌面设备都已撤销");
    EXPECT(cc_auth_do_logout(phone, 5000, NULL), "手机端退出并撤销设备");
    cc_auth_destroy(phone);
    cc_api_destroy(api);
    cc_net_destroy(n);
    printf("%s：%d 项失败\n", g_fail ? "未通过" : "全部通过", g_fail);
    return g_fail ? 1 : 0;
}
