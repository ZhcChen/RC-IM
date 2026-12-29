/* 好友核心联调探针（022 T040；命令行，不开窗口）：两个一次性账号 A、B，各一个核心（都连 WS），A 另有一个旁路设备：
 *   1. 搜索：A 搜 B 的用户名，好友列表没加载时 is_friend 为 null，加载后为 false；
 *   2. 申请：A 发申请（带留言），B 经 WS 得知待处理数并加载收到的申请；重复申请 409 / 40901；B 接受后 A 经 WS 重拉好友；
 *   3. 备注：A 改 B 的备注（去空白），重建核心登录后先从本机缓存显示；私聊：A 打开与 B 的私聊；
 *   4. 我的二维码：B 取码，A 扫码查名片（is_friend）；B 重置后旧码 404；A 的旁路设备重置 A 的码，A 的核心经 WS 换上；
 *   5. 黑名单：A 拉黑 B（好友关系不变）、黑名单里有 B，解除后再解除 404 且缓存删掉；
 *   6. 举报：A 带一张截图举报 B（签名 → PUT → commit → 提交）；
 *   7. 删好友：B 删 A，A 经 WS friendship_deleted 从缓存删掉；退出后缓存清空。
 * 用法：core_friends_probe <API 基址> <数据目录（.claude/scratch/ 下的绝对路径）>
 * 注册两个一次性账号（frpa / frpb + 随机数字），密码随机生成、不打印。只用于本项目自己的开发环境（本机 API）。
 * 全部通过时退出码 0。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../include/chatly_core.h"
#include "../src/api.h"
#include "../src/auth.h"
#include "../src/crypto.h"
#include "../src/fileio.h"
#include "../src/imgcodec.h"
#include "../src/json.h"
#include "../src/net.h"
#include "../src/thread.h"

static int g_fail;
#define EXPECT(cond, what)                                  \
    do {                                                    \
        bool ok_ = (cond);                                  \
        printf("%s %s\n", ok_ ? "[ok]  " : "[FAIL]", what); \
        fflush(stdout);                                     \
        if (!ok_) g_fail++;                                 \
    } while (0)

static char g_ws[128];

typedef struct {
    uint32_t kind;
    cc_req req;
    int32_t code;
    char message[128];
    char payload[4096];
} evr;

typedef struct {
    cc_core *c;
    evr ev[4096];
    int n;
} side;

static side A, B;

static void ev_pump(side *s) {
    if (!s->c) return;
    const cc_event *v;
    size_t n = cc_events_poll(s->c, &v);
    for (size_t i = 0; i < n && s->n < 4096; i++) {
        evr *e = &s->ev[s->n++];
        e->kind = v[i].kind;
        e->req = v[i].req;
        e->code = v[i].code;
        snprintf(e->message, sizeof e->message, "%s", v[i].message ? v[i].message : "");
        snprintf(e->payload, sizeof e->payload, "%s", v[i].payload_json ? v[i].payload_json : "");
    }
}

#define UNTIL(expr, ms)                               \
    do {                                              \
        uint64_t end_ = cc_now_ms() + (uint64_t)(ms); \
        for (;;) {                                    \
            ev_pump(&A);                              \
            ev_pump(&B);                              \
            if ((expr) || cc_now_ms() >= end_) break; \
            cc_sleep_ms(10);                          \
        }                                             \
    } while (0)

static int find_req(side *s, cc_req r) {
    for (int i = 0; i < s->n; i++)
        if (s->ev[i].req == r && (s->ev[i].kind == CC_EV_DONE || s->ev[i].kind == CC_EV_FAILED)) return i;
    return -1;
}

static int wait_req(side *s, cc_req r, int ms) {
    if (!r) return -1;
    UNTIL(find_req(s, r) >= 0, ms);
    int i = find_req(s, r);
    if (i >= 0 && s->ev[i].kind == CC_EV_FAILED) printf("        FAILED %s %.300s\n", s->ev[i].message, s->ev[i].payload);
    return i;
}

static bool is_done(side *s, int i) { return i >= 0 && s->ev[i].kind == CC_EV_DONE; }

static int find_kind(side *s, uint32_t kind, const char *needle, int from) {
    for (int i = from; i < s->n; i++)
        if (s->ev[i].kind == kind && (!needle || strstr(s->ev[i].payload, needle))) return i;
    return -1;
}

static void on_end(void *ctx, int reason, const char *msg) {
    (void)ctx;
    printf("        旁路会话结束 reason=%d %s\n", reason, msg ? msg : "");
}

static cc_core *make_core(const char *base, const char *dir) {
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = base;
    cfg.ws_url = g_ws;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cfg.ui_language = "zh-Hans";
    cfg.data_dir = dir;
    return cc_core_create(&cfg);
}

static bool login(side *s, const char *acc, const char *pw) { return is_done(s, wait_req(s, cc_auth_login(s->c, acc, pw), 15000)); }

static bool make_shot(const char *path) {
    cc_imgc_px px;
    px.w = 320;
    px.h = 200;
    px.rgba = malloc((size_t)px.w * (size_t)px.h * 4);
    if (!px.rgba) return false;
    for (int y = 0; y < px.h; y++)
        for (int x = 0; x < px.w; x++) {
            uint8_t *p = px.rgba + ((size_t)y * (size_t)px.w + (size_t)x) * 4;
            p[0] = (uint8_t)x;
            p[1] = (uint8_t)y;
            p[2] = 128;
            p[3] = 255;
        }
    bool ok = cc_imgc_encode(&px, false, 90, path) == CC_IMGC_OK;
    free(px.rgba);
    return ok;
}

static bool json_str(const char *json, const char *key, char *out, size_t cap) {
    out[0] = 0;
    cj_doc *d = cj_read(json, strlen(json), NULL);
    const char *s = cj_get_str(cj_obj_get(cj_doc_get_root(d), key));
    if (s) snprintf(out, cap, "%s", s);
    cj_doc_free(d);
    return s != NULL;
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "用法：%s <API 基址> <数据目录（绝对路径）>\n", argv[0]);
        return 2;
    }
    const char *base = argv[1];
    if (strncmp(base, "http://127.0.0.1:", 17) != 0) {
        fprintf(stderr, "只支持本机 API：http://127.0.0.1:<端口>\n");
        return 2;
    }
    if (argv[2][0] != '/' || !strstr(argv[2], "/.claude/scratch/")) {
        fprintf(stderr, "数据目录须是 .claude/scratch/ 下的绝对路径\n");
        return 2;
    }
    char dir_a[1024], dir_b[1024], shot[1024];
    snprintf(g_ws, sizeof g_ws, "ws://%s/ws", base + 7);
    snprintf(dir_a, sizeof dir_a, "%s/a", argv[2]);
    snprintf(dir_b, sizeof dir_b, "%s/b", argv[2]);
    snprintf(shot, sizeof shot, "%s/shot.jpg", argv[2]);
    printf("%s\nAPI %s\n", cc_version(), base);
    cc_path_remove_tree(argv[2]);
    if (cc_path_mkdirs(dir_a) != 0 || cc_path_mkdirs(dir_b) != 0) {
        fprintf(stderr, "建目录失败：不继续\n");
        return 2;
    }
    A.c = make_core(base, dir_a);
    B.c = make_core(base, dir_b);
    cc_net_config nc = { CC_PROXY_DIRECT, NULL, 0, "Chatly-probe/0" };
    char err[256] = "";
    cc_net *n = cc_net_create(&nc, err, sizeof err);
    cc_api_config acfg = { base, "zh-Hans", "macos", "4.2.0", NULL };
    cc_api *api = n ? cc_api_create(n, &acfg) : NULL;
    cc_auth *adev = api ? cc_auth_create(api, "Mac", "macos", on_end, NULL) : NULL;
    if (!A.c || !B.c || !adev) {
        fprintf(stderr, "初始化失败：%s %s\n", cc_last_error(), err);
        return 2;
    }

    uint8_t rnd[32];
    cc_random_bytes(rnd, sizeof rnd);
    unsigned tag = (unsigned)((rnd[0] << 16 | rnd[1] << 8 | rnd[2]) % 1000000);
    char acc_a[64], acc_b[64], pw_a[40], pw_b[40];
    snprintf(acc_a, sizeof acc_a, "frpa%u", tag);
    snprintf(acc_b, sizeof acc_b, "frpb%u", tag);
    printf("账号 %s / %s\n", acc_a, acc_b);
    cc_hex_lower(rnd + 3, 8, pw_a);
    strcat(pw_a, "Aa1");
    cc_hex_lower(rnd + 11, 8, pw_b);
    strcat(pw_b, "Aa1");
    int i = wait_req(&A, cc_auth_register(A.c, acc_a, pw_a, acc_a), 15000);
    EXPECT(is_done(&A, i), "核心 A 注册并登录");
    i = wait_req(&B, cc_auth_register(B.c, acc_b, pw_b, acc_b), 15000);
    EXPECT(is_done(&B, i), "核心 B 注册并登录");
    memset(pw_b, 0, sizeof pw_b);
    cc_api_result r;
    EXPECT(cc_auth_do_login(adev, acc_a, pw_a, NULL, &r) == 0, "A 的旁路设备登录（重置二维码用）");
    cc_api_result_free(&r);
    cc_session_info sa, sb;
    cc_session_get(A.c, &sa);
    cc_session_get(B.c, &sb);
    EXPECT(cc_ws_start(A.c) == 0 && cc_ws_start(B.c) == 0, "A、B 连 WebSocket");
    UNTIL(find_kind(&A, CC_EV_WS_RESYNC, NULL, 0) >= 0 && find_kind(&B, CC_EV_WS_RESYNC, NULL, 0) >= 0, 10000);
    static char buf[65536];

    /* ---- 1. 搜索 ---- */
    i = wait_req(&A, cc_user_search(A.c, acc_b, 0), 15000);
    EXPECT(is_done(&A, i) && strstr(A.ev[i].payload, sb.user_id) && strstr(A.ev[i].payload, "\"is_friend\":null"),
           "A 搜到 B（好友列表没加载：is_friend null）");
    i = wait_req(&A, cc_friends_load(A.c), 15000);
    EXPECT(is_done(&A, i) && strstr(A.ev[i].payload, "\"count\":0"), "A 加载好友列表（空）");
    i = wait_req(&A, cc_user_search(A.c, acc_b, 5), 15000);
    EXPECT(is_done(&A, i) && strstr(A.ev[i].payload, "\"is_friend\":false"), "再搜：is_friend false");

    /* ---- 2. 申请 ---- */
    int fb = B.n;
    i = wait_req(&A, cc_friend_request_send(A.c, sb.user_id, "  hola desde el probe  "), 15000);
    EXPECT(is_done(&A, i) && strstr(A.ev[i].payload, "\"message\":\"hola desde el probe\"") &&
               strstr(A.ev[i].payload, "\"is_incoming\":false"),
           "A 发好友申请（留言去空白）");
    UNTIL(cc_friend_requests_pending(B.c) == 1, 10000);
    EXPECT(cc_friend_requests_pending(B.c) == 1 && find_kind(&B, CC_EV_FRIEND_REQUESTS, "\"pending_incoming\":1", fb) >= 0,
           "B 经 WS 得知 1 个待处理申请");
    i = wait_req(&B, cc_friend_requests_load(B.c), 15000);
    EXPECT(is_done(&B, i) && strstr(B.ev[i].payload, "\"incoming\":1"), "B 加载收到的申请");
    char req_id[64] = "";
    if (cc_friend_requests_get(B.c, buf, sizeof buf) > 0) {
        cj_doc *d = cj_read(buf, strlen(buf), NULL);
        const cj_val *in0 = cj_arr_get(cj_obj_get(cj_doc_get_root(d), "incoming"), 0);
        const char *id = cj_get_str(cj_obj_get(in0, "id"));
        const char *uid = cj_get_str(cj_obj_get(cj_obj_get(in0, "user"), "user_id"));
        if (id && uid && !strcmp(uid, sa.user_id)) snprintf(req_id, sizeof req_id, "%s", id);
        cj_doc_free(d);
    }
    EXPECT(req_id[0] != 0, "收到的申请来自 A");
    i = wait_req(&A, cc_friend_requests_load(A.c), 15000);
    EXPECT(is_done(&A, i) && strstr(A.ev[i].payload, "\"outgoing\":1"), "A 的发出申请 1 条");
    i = wait_req(&A, cc_friend_request_send(A.c, sb.user_id, NULL), 15000);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_FAILED && A.ev[i].code == 40901 && strstr(A.ev[i].payload, "\"server_message\":\""),
           "重复申请：FAILED 40901 带服务端原文");
    int fa = A.n;
    i = wait_req(&B, cc_friend_request_respond(B.c, req_id, true), 15000);
    EXPECT(is_done(&B, i) && strstr(B.ev[i].payload, "\"status\":\"accepted\""), "B 接受");
    EXPECT(cc_friend_requests_pending(B.c) == 0, "B 待处理数归零");
    UNTIL(cc_friend_is(A.c, sb.user_id) == 1, 10000);
    EXPECT(cc_friend_is(A.c, sb.user_id) == 1 && find_kind(&A, CC_EV_FRIENDS, "\"source\":\"server\"", fa) >= 0,
           "A 经 WS（friend_request_update）重拉好友：B 已是好友");
    UNTIL(cc_friend_requests_get(A.c, buf, sizeof buf) > 0 && strstr(buf, "\"outgoing\":[]"), 10000);
    EXPECT(strstr(buf, "\"outgoing\":[]") != NULL, "A 的发出申请随之重拉为空");
    i = wait_req(&B, cc_friends_load(B.c), 15000);
    EXPECT(is_done(&B, i) && cc_friend_is(B.c, sa.user_id) == 1, "B 的好友列表里有 A");

    /* ---- 3. 备注、缓存、私聊 ---- */
    i = wait_req(&A, cc_friend_remark_set(A.c, sb.user_id, "  Amigo B  "), 15000);
    EXPECT(is_done(&A, i) && strstr(A.ev[i].payload, "\"remark\":\"Amigo B\""), "A 改 B 的备注（去空白）");
    EXPECT(cc_friend_get(A.c, sb.user_id, buf, sizeof buf) > 0 && strstr(buf, "\"display_name\":\"Amigo B\""),
           "好友列表里显示名为备注");
    cc_core_destroy(A.c);
    memset(&A, 0, sizeof A);
    A.c = make_core(base, dir_a);
    EXPECT(A.c && login(&A, acc_a, pw_a), "A 重建核心后登录");
    UNTIL(find_kind(&A, CC_EV_FRIENDS, "\"source\":\"cache\"", 0) >= 0, 5000);
    EXPECT(find_kind(&A, CC_EV_FRIENDS, "\"count\":1,\"source\":\"cache\"", 0) >= 0 &&
               cc_friend_get(A.c, sb.user_id, buf, sizeof buf) > 0 && strstr(buf, "\"display_name\":\"Amigo B\""),
           "登录后先从本机缓存显示（含备注）");
    EXPECT(cc_ws_start(A.c) == 0, "A 重新连 WebSocket");
    UNTIL(find_kind(&A, CC_EV_WS_RESYNC, NULL, 0) >= 0, 10000);
    i = wait_req(&A, cc_friend_chat(A.c, sb.user_id), 15000);
    char room[64] = "";
    EXPECT(is_done(&A, i) && json_str(A.ev[i].payload, "room_id", room, sizeof room) && strstr(A.ev[i].payload, "\"private\""),
           "A 打开与 B 的私聊");
    printf("        私聊 %s\n", room);

    /* ---- 4. 二维码 ---- */
    i = wait_req(&B, cc_my_qr_load(B.c, false), 15000);
    char tok_b[160] = "";
    EXPECT(is_done(&B, i) && json_str(B.ev[i].payload, "token", tok_b, sizeof tok_b) && strstr(B.ev[i].payload, "\"qr_content\":\""),
           "B 取我的二维码");
    i = wait_req(&A, cc_qr_card_load(A.c, tok_b), 15000);
    EXPECT(is_done(&A, i) && strstr(A.ev[i].payload, sb.user_id) && strstr(A.ev[i].payload, "\"is_friend\":true") &&
               strstr(A.ev[i].payload, "\"is_self\":false"),
           "A 扫 B 的码：名片 is_friend true");
    i = wait_req(&B, cc_my_qr_load(B.c, true), 15000);
    char tok_b2[160] = "";
    EXPECT(is_done(&B, i) && json_str(B.ev[i].payload, "token", tok_b2, sizeof tok_b2) && strcmp(tok_b, tok_b2) != 0,
           "B 重置二维码：令牌变了");
    i = wait_req(&A, cc_qr_card_load(A.c, tok_b), 15000);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_FAILED && strstr(A.ev[i].payload, "\"status\":404"), "旧码查名片 404");
    i = wait_req(&A, cc_my_qr_load(A.c, false), 15000);
    char tok_a[160] = "";
    EXPECT(is_done(&A, i) && json_str(A.ev[i].payload, "token", tok_a, sizeof tok_a), "A 取我的二维码");
    fa = A.n;
    static char resp[8192];
    {
        cc_api_req rq;
        memset(&rq, 0, sizeof rq);
        rq.method = "POST";
        rq.path = "/users/me/qr-token/reset";
        cc_api_result rr;
        EXPECT(cc_auth_call(adev, &rq, &rr, 0) == 0, "A 的旁路设备重置 A 的二维码");
        cc_api_result_free(&rr);
    }
    UNTIL(find_kind(&A, CC_EV_MY_QR, NULL, fa) >= 0, 10000);
    EXPECT(find_kind(&A, CC_EV_MY_QR, NULL, fa) >= 0 && cc_my_qr_get(A.c, resp, sizeof resp) > 0 && !strstr(resp, tok_a),
           "A 的核心经 WS（user_qr_token_update）换上新码");

    /* ---- 5. 黑名单 ---- */
    i = wait_req(&A, cc_blocked_load(A.c), 15000);
    EXPECT(is_done(&A, i) && strstr(A.ev[i].payload, "\"count\":0"), "A 的黑名单为空");
    i = wait_req(&A, cc_user_block(A.c, sb.user_id, true), 15000);
    EXPECT(is_done(&A, i) && cc_user_is_blocked(A.c, sb.user_id) == 1 && cc_friend_is(A.c, sb.user_id) == 1,
           "A 拉黑 B：在黑名单里，好友关系不变");
    i = wait_req(&A, cc_blocked_load(A.c), 15000);
    EXPECT(is_done(&A, i) && strstr(A.ev[i].payload, "\"count\":1,\"total\":1") && cc_blocked_get(A.c, buf, sizeof buf) > 0 &&
               strstr(buf, acc_b),
           "重取黑名单：服务端有 B（带用户名）");
    i = wait_req(&A, cc_user_block(A.c, sb.user_id, false), 15000);
    EXPECT(is_done(&A, i) && cc_user_is_blocked(A.c, sb.user_id) == 0, "A 解除拉黑");
    i = wait_req(&A, cc_user_block(A.c, sb.user_id, false), 15000);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_FAILED && strstr(A.ev[i].payload, "\"status\":404"), "再解除：404");

    /* ---- 6. 举报 ---- */
    EXPECT(make_shot(shot), "准备截图");
    const char *shots[1] = { shot };
    cc_report_in in;
    memset(&in, 0, sizeof in);
    in.target_type = CC_REPORT_USER;
    in.target_id = sb.user_id;
    in.reason = "spam";
    in.content = "probe: reporte de prueba";
    in.screenshots = shots;
    in.screenshot_count = 1;
    i = wait_req(&A, cc_report_submit(A.c, &in), 30000);
    EXPECT(is_done(&A, i) && strstr(A.ev[i].payload, "\"report_id\":\"") && strstr(A.ev[i].payload, "\"screenshots\":1"),
           "A 带截图举报 B（签名 → PUT → commit → 提交）");

    /* ---- 7. 删好友 ---- */
    fa = A.n;
    i = wait_req(&B, cc_friend_delete(B.c, sa.user_id), 15000);
    EXPECT(is_done(&B, i) && cc_friend_is(B.c, sa.user_id) == 0, "B 删 A");
    UNTIL(cc_friend_is(A.c, sb.user_id) == 0, 10000);
    EXPECT(cc_friend_is(A.c, sb.user_id) == 0 && find_kind(&A, CC_EV_FRIENDS, "\"count\":0", fa) >= 0,
           "A 经 WS（friendship_deleted）从缓存删掉 B");
    i = wait_req(&A, cc_user_search(A.c, acc_b, 0), 15000);
    EXPECT(is_done(&A, i) && strstr(A.ev[i].payload, "\"is_friend\":false"), "再搜 B：is_friend false");
    i = wait_req(&A, cc_friend_delete(A.c, sb.user_id), 15000);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_FAILED && strstr(A.ev[i].payload, "\"status\":404"), "A 再删：404");

    memset(pw_a, 0, sizeof pw_a);
    i = wait_req(&A, cc_auth_logout(A.c), 15000);
    EXPECT(is_done(&A, i) && cc_friends_get(A.c, buf, sizeof buf) == 0 && cc_blocked_get(A.c, buf, sizeof buf) == 0 &&
               cc_my_qr_get(A.c, buf, sizeof buf) == 0,
           "A 退出：好友、黑名单、二维码缓存清空");
    char fdat[1200];
    snprintf(fdat, sizeof fdat, "%s/accounts/%s/friends.dat", dir_a, sa.user_id);
    EXPECT(!cc_path_exists(fdat), "手动退出删掉 friends.dat");
    i = wait_req(&B, cc_auth_logout(B.c), 15000);
    EXPECT(is_done(&B, i), "B 退出登录");
    cc_core_destroy(A.c);
    cc_core_destroy(B.c);
    cc_auth_destroy(adev);
    cc_api_destroy(api);
    cc_net_destroy(n);
    printf("%s：%d 项失败\n", g_fail ? "未通过" : "全部通过", g_fail);
    return g_fail ? 1 : 0;
}
