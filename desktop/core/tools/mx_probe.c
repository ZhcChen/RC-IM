/* 表情回应、置顶、收藏、@所有人、已读详情与会话列表行已读勾联调探针（022 T031 核心接口，命令行，不开窗口）：对本机 API
 * 走一遍：A 建群拉 B；A 发消息；回应切换（A 加 / 取消、B 经 WS 自动取回并收增量、B 加后 A 收增量）、置顶（成员 403、
 * 群主置顶、B 经 pin_update 看到、置顶列表、取消后已缓存的列表重取）、收藏（收藏、列表、取消、再取消按已取消）、
 * @所有人（成员判定为不能且服务端 403、群主可以）、已读（B 读到后 A 的会话行变双勾、已读详情有 B）、退出清空。
 * 用法：core_mx_probe <API 基址> <数据目录>
 *   例：core_mx_probe http://127.0.0.1:8010 .claude/scratch/mx-probe
 * 注册两个一次性账号（t031a / t031b + 随机数字），密码随机生成、不打印。只用于本项目自己的开发环境（本机 API）。
 * 全部通过时退出码 0。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../include/chatly_core.h"
#include "../src/api.h"
#include "../src/auth.h"
#include "../src/crypto.h"
#include "../src/fileio.h"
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

static char g_room[64];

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

static int wait_req(side *s, cc_req r) {
    if (!r) return -1;
    UNTIL(find_req(s, r) >= 0, 15000);
    return find_req(s, r);
}

static bool done_ok(side *s, cc_req r) {
    int i = wait_req(s, r);
    return i >= 0 && s->ev[i].kind == CC_EV_DONE;
}

static const char *payload_of(side *s, int i) { return i >= 0 ? s->ev[i].payload : ""; }

static int count_resync(side *s) {
    int n = 0;
    for (int i = 0; i < s->n; i++)
        if (s->ev[i].kind == CC_EV_WS_RESYNC && s->ev[i].req == CC_WS_SESSION) n++;
    return n;
}

static bool call(cc_auth *a, const char *method, const char *path, const char *json, const char *key, char *out, size_t cap) {
    cc_api_req rq;
    memset(&rq, 0, sizeof rq);
    rq.method = method;
    rq.path = path;
    rq.json = json;
    cc_api_result r;
    bool ok = cc_auth_call(a, &rq, &r, 0) == 0;
    if (ok && key) {
        const cj_val *obj = cj_obj_get(r.payload, "room") ? cj_obj_get(r.payload, "room") : r.payload;
        const char *id = cj_get_str(cj_obj_get(obj, key));
        ok = id != NULL;
        if (id) snprintf(out, cap, "%s", id);
    }
    if (!ok) printf("        请求失败 %s %s：HTTP %ld %s\n", method, path, r.status, r.message);
    cc_api_result_free(&r);
    return ok;
}

static void on_end(void *ctx, int reason, const char *msg) {
    (void)ctx;
    printf("        旁路会话结束 reason=%d %s\n", reason, msg ? msg : "");
}

static cc_core *make_core(const char *base, const char *ws, const char *dir) {
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = base;
    cfg.ws_url = ws;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cfg.ui_language = "zh-Hans";
    cfg.data_dir = dir;
    return cc_core_create(&cfg);
}

/* 核心发一条文字，返回服务端 ID；*ev 为结果事件下标 */
static bool core_send(side *s, const char *text, char *id, size_t cap, int *ev) {
    cc_send_in in;
    memset(&in, 0, sizeof in);
    in.text = text;
    cc_req r = cc_send_message(s->c, g_room, &in, NULL, 0);
    int i = wait_req(s, r);
    if (ev) *ev = i;
    if (i < 0 || s->ev[i].kind != CC_EV_DONE) return false;
    const char *p = strstr(s->ev[i].payload, "\"message_id\":\"");
    if (!p || !id) return p != NULL;
    p += strlen("\"message_id\":\"");
    size_t k = 0;
    while (p[k] && p[k] != '"' && k + 1 < cap) {
        id[k] = p[k];
        k++;
    }
    id[k] = 0;
    return k > 0;
}

/* 时间线快照里某条消息：回应（"key:count:self,…"）、置顶；没找到返回 false */
static bool msg_of(cc_core *c, const char *id, char *out, size_t cap, bool *pinned) {
    out[0] = 0;
    bool found = false;
    if (pinned) *pinned = false;
    const cc_timeline_view *v = cc_timeline_acquire(c, g_room);
    for (size_t i = 0; v && i < v->count; i++) {
        const cc_message *m = &v->items[i].msg;
        if (!m->id || strcmp(m->id, id) != 0) continue;
        found = true;
        if (pinned) *pinned = m->is_pinned;
        size_t k = 0;
        for (size_t j = 0; j < m->reaction_count && k + 40 < cap; j++)
            k += (size_t)snprintf(out + k, cap - k, "%s%s:%d:%d", j ? "," : "", m->reactions[j].reaction_key,
                                  (int)m->reactions[j].count, m->reactions[j].has_self ? 1 : 0);
    }
    cc_timeline_release(v);
    return found;
}

static bool rx_eq(cc_core *c, const char *id, const char *want) {
    char b[200];
    return msg_of(c, id, b, sizeof b, NULL) && strcmp(b, want) == 0;
}

static bool pinned_of(cc_core *c, const char *id) {
    char b[200];
    bool p = false;
    msg_of(c, id, b, sizeof b, &p);
    return p;
}

static void show_rx(const char *who, cc_core *c, const char *id) {
    char b[200];
    msg_of(c, id, b, sizeof b, NULL);
    printf("        %s 快照回应：\"%s\"\n", who, b);
}

static int receipt_of(cc_core *c) {
    int r = -1;
    const cc_chat_list_view *v = cc_chat_list_acquire(c);
    for (size_t i = 0; v && i < v->count; i++)
        if (v->rows[i].chat.room_id && !strcmp(v->rows[i].chat.room_id, g_room)) r = v->rows[i].last_receipt;
    cc_chat_list_release(v);
    return r;
}

#define THUMB "\xF0\x9F\x91\x8D"
#define HEART "\xE2\x9D\xA4\xEF\xB8\x8F"

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "用法：%s <API 基址> <数据目录>\n", argv[0]);
        return 2;
    }
    const char *base = argv[1];
    if (strncmp(base, "http://127.0.0.1:", 17) != 0) {
        fprintf(stderr, "只支持本机 API：http://127.0.0.1:<端口>\n");
        return 2;
    }
    char ws[128], dir_a[1024], dir_b[1024];
    snprintf(ws, sizeof ws, "ws://%s/ws", base + 7);
    snprintf(dir_a, sizeof dir_a, "%s/a", argv[2]);
    snprintf(dir_b, sizeof dir_b, "%s/b", argv[2]);
    printf("%s\nAPI %s，WS %s\n", cc_version(), base, ws);
    cc_path_remove_tree(argv[2]);
    if (cc_path_mkdirs(dir_a) != 0 || cc_path_mkdirs(dir_b) != 0) return 2;
    A.c = make_core(base, ws, dir_a);
    B.c = make_core(base, ws, dir_b);
    cc_net_config nc = { CC_PROXY_DIRECT, NULL, 0, "Chatly-probe/0" };
    char err[256] = "";
    cc_net *n = cc_net_create(&nc, err, sizeof err);
    cc_api_config acfg = { base, "zh-Hans", "macos", "4.2.0", NULL };
    cc_api *api = n ? cc_api_create(n, &acfg) : NULL;
    cc_auth *adev = api ? cc_auth_create(api, "Mac", "macos", on_end, NULL) : NULL; /* A 的另一设备 */
    if (!A.c || !B.c || !adev) {
        fprintf(stderr, "初始化失败：%s %s\n", cc_last_error(), err);
        return 2;
    }
    uint8_t rnd[32];
    cc_random_bytes(rnd, sizeof rnd);
    unsigned tag = (unsigned)((rnd[0] << 16 | rnd[1] << 8 | rnd[2]) % 1000000);
    char acc_a[64], acc_b[64], pw_a[40], pw_b[40];
    snprintf(acc_a, sizeof acc_a, "t031a%u", tag);
    snprintf(acc_b, sizeof acc_b, "t031b%u", tag);
    printf("账号 %s / %s\n", acc_a, acc_b);
    cc_hex_lower(rnd + 3, 8, pw_a);
    strcat(pw_a, "Aa1");
    cc_hex_lower(rnd + 11, 8, pw_b);
    strcat(pw_b, "Aa1");
    EXPECT(done_ok(&A, cc_auth_register(A.c, acc_a, pw_a, acc_a)), "核心 A 注册并登录");
    EXPECT(done_ok(&B, cc_auth_register(B.c, acc_b, pw_b, acc_b)), "核心 B 注册并登录");
    cc_api_result r;
    EXPECT(cc_auth_do_login(adev, acc_a, pw_a, NULL, &r) == 0, "A 的另一设备登录");
    cc_api_result_free(&r);
    memset(pw_a, 0, sizeof pw_a);
    memset(pw_b, 0, sizeof pw_b);
    cc_session_info sa, sb;
    cc_session_get(A.c, &sa);
    cc_session_get(B.c, &sb);
    static char buf[65536];
    int i;
    cc_req q;

    /* 1. 建群、WS、会话列表、打开会话、A 发消息 */
    char body[512];
    snprintf(body, sizeof body, "{\"name\":\"t031 probe\",\"room_type\":\"group\",\"member_ids\":[\"%s\"]}", sb.user_id);
    EXPECT(call(adev, "POST", "/rooms", body, "id", g_room, sizeof g_room), "A 建群拉 B");
    printf("        房间 %s\n", g_room);
    EXPECT(cc_ws_start(A.c) == 0 && cc_ws_start(B.c) == 0, "A、B 启动 WS");
    UNTIL(count_resync(&A) > 0 && count_resync(&B) > 0, 10000);
    EXPECT(count_resync(&A) > 0 && count_resync(&B) > 0, "WS 就绪");
    EXPECT(done_ok(&A, cc_chat_list_sync(A.c)) && done_ok(&B, cc_chat_list_sync(B.c)), "同步会话列表");
    EXPECT(done_ok(&A, cc_timeline_open(A.c, g_room)) && done_ok(&B, cc_timeline_open(B.c, g_room)), "A、B 打开会话");
    char m1[64] = "";
    EXPECT(core_send(&A, "t031 hola", m1, sizeof m1, NULL), "A 发一条消息");
    printf("        消息 %s\n", m1);
    UNTIL(msg_of(B.c, m1, buf, 64, NULL), 8000);
    EXPECT(msg_of(B.c, m1, buf, 64, NULL), "B 的时间线收到这条消息");

    /* 2. 表情回应 */
    q = cc_reaction_toggle(A.c, g_room, m1, THUMB);
    i = wait_req(&A, q);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_DONE && strstr(payload_of(&A, i), "\"added\":true"), "A 加 👍（POST）");
    printf("        %.300s\n", payload_of(&A, i));
    EXPECT(rx_eq(A.c, m1, THUMB ":1:1"), "A 快照：👍 1 人、本人有");
    UNTIL(rx_eq(B.c, m1, THUMB ":1:0"), 8000);
    show_rx("B", B.c, m1);
    EXPECT(rx_eq(B.c, m1, THUMB ":1:0"), "B 经 reaction_update 自动取回：👍 1 人、本人没有");
    q = cc_reaction_toggle(B.c, g_room, m1, THUMB);
    EXPECT(done_ok(&B, q) && rx_eq(B.c, m1, THUMB ":2:1"), "B 加 👍：2 人、本人有");
    UNTIL(rx_eq(A.c, m1, THUMB ":2:1"), 8000);
    show_rx("A", A.c, m1);
    EXPECT(rx_eq(A.c, m1, THUMB ":2:1"), "A 经 WS 增量：👍 2 人");
    q = cc_reaction_toggle(A.c, g_room, m1, HEART);
    EXPECT(done_ok(&A, q), "A 再加 ❤️（一人可持多个 key）");
    UNTIL(rx_eq(B.c, m1, THUMB ":2:1," HEART ":1:0"), 8000);
    show_rx("B", B.c, m1);
    EXPECT(rx_eq(B.c, m1, THUMB ":2:1," HEART ":1:0"), "B 经 WS 增量：👍 2、❤️ 1");
    q = cc_reaction_toggle(A.c, g_room, m1, THUMB);
    i = wait_req(&A, q);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_DONE && strstr(payload_of(&A, i), "\"added\":false"), "A 再点 👍：取消（DELETE）");
    UNTIL(rx_eq(B.c, m1, HEART ":1:0," THUMB ":1:1"), 8000);
    show_rx("B", B.c, m1);
    EXPECT(rx_eq(B.c, m1, HEART ":1:0," THUMB ":1:1"), "B 经 WS 增量：👍 1（本人）、❤️ 1");
    q = cc_reactions_load(B.c, g_room, m1);
    EXPECT(done_ok(&B, q) && rx_eq(B.c, m1, HEART ":1:0," THUMB ":1:1"), "B 重取：与增量结果一致");
    EXPECT(cc_reactions_get(A.c, g_room, m1, buf, sizeof buf) > 0 && strstr(buf, sa.user_id), "A：回应名单带 user_ids");

    /* 3. 置顶 */
    q = cc_message_pin(B.c, g_room, m1, true);
    i = wait_req(&B, q);
    EXPECT(i >= 0 && B.ev[i].kind == CC_EV_FAILED && strstr(payload_of(&B, i), "\"server_message\""),
           "B（普通成员）置顶：失败并带 server_message");
    if (i >= 0) printf("        code=%d %.300s\n", B.ev[i].code, payload_of(&B, i));
    EXPECT(done_ok(&B, cc_pinned_load(B.c, g_room)) && cc_pinned_get(B.c, g_room, buf, sizeof buf) > 0 &&
               strstr(buf, "\"messages\":[]"),
           "B 取置顶列表：空");
    q = cc_message_pin(A.c, g_room, m1, true);
    i = wait_req(&A, q);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_DONE && strstr(payload_of(&A, i), "\"is_pinned\":true") && pinned_of(A.c, m1),
           "A（群主）置顶：成功，窗口里置顶");
    printf("        %.300s\n", payload_of(&A, i));
    UNTIL(pinned_of(B.c, m1) && cc_pinned_get(B.c, g_room, buf, sizeof buf) > 0 && strstr(buf, m1), 8000);
    EXPECT(pinned_of(B.c, m1), "B 经 pin_update：窗口里置顶");
    EXPECT(strstr(buf, m1) != NULL, "B 已缓存的置顶列表自动重取：有这条");
    q = cc_message_pin(A.c, g_room, m1, false);
    EXPECT(done_ok(&A, q) && !pinned_of(A.c, m1), "A 取消置顶");
    UNTIL(!pinned_of(B.c, m1) && cc_pinned_get(B.c, g_room, buf, sizeof buf) > 0 && !strstr(buf, m1), 8000);
    EXPECT(!pinned_of(B.c, m1) && !strstr(buf, m1), "B：取消置顶同步到窗口与置顶列表");
    q = cc_message_pin(A.c, g_room, m1, false);
    EXPECT(done_ok(&A, q), "再次取消（没置顶）：服务端幂等成功");

    /* 4. 收藏 */
    EXPECT(cc_message_favorited(B.c, m1) == -1, "B：收藏状态未知");
    q = cc_message_favorite(B.c, g_room, m1, true);
    EXPECT(done_ok(&B, q) && cc_message_favorited(B.c, m1) == 1, "B 收藏");
    q = cc_favorites_load(B.c, 10, 0);
    i = wait_req(&B, q);
    EXPECT(i >= 0 && B.ev[i].kind == CC_EV_DONE && strstr(payload_of(&B, i), m1) && strstr(payload_of(&B, i), "\"total\":1"),
           "B 收藏列表：1 条");
    printf("        %.400s\n", payload_of(&B, i));
    q = cc_message_favorite(B.c, g_room, m1, false);
    EXPECT(done_ok(&B, q) && cc_message_favorited(B.c, m1) == 0, "B 取消收藏");
    q = cc_message_favorite(B.c, g_room, m1, false);
    i = wait_req(&B, q);
    EXPECT(i >= 0 && B.ev[i].kind == CC_EV_DONE && strstr(payload_of(&B, i), "\"unchanged\":true"),
           "再取消（服务端 404/40401）：按已取消成功");
    q = cc_favorites_load(B.c, 0, 0);
    i = wait_req(&B, q);
    EXPECT(i >= 0 && B.ev[i].kind == CC_EV_DONE && strstr(payload_of(&B, i), "\"total\":0"), "B 收藏列表：空");

    /* 5. @所有人 */
    EXPECT(cc_mention_all_allowed(B.c, g_room) == -1, "B：群资料没加载时判定为 -1");
    EXPECT(done_ok(&B, cc_group_load(B.c, g_room)) && cc_mention_all_allowed(B.c, g_room) == 0, "B（成员）：不能 @所有人");
    EXPECT(done_ok(&A, cc_group_load(A.c, g_room)) && cc_mention_all_allowed(A.c, g_room) == 1, "A（群主）：可以 @所有人");
    EXPECT(cc_text_mentions_all("@所有人 hola") && cc_text_mentions_all("@all hola"), "记号识别");
    int ev = -1;
    EXPECT(!core_send(&B, "@all hola", NULL, 0, &ev), "B 发 @all：服务端拒绝");
    if (ev >= 0) printf("        code=%d %.300s\n", B.ev[ev].code, B.ev[ev].payload);
    char m2[64] = "";
    EXPECT(core_send(&A, "@所有人 t031", m2, sizeof m2, NULL), "A 发 @所有人：成功");

    /* 6. 已读：B 读到 A 的末条 → A 的会话行双勾、已读详情有 B */
    UNTIL(msg_of(B.c, m2, buf, 64, NULL), 8000);
    UNTIL(receipt_of(A.c) == CC_RECEIPT_SENT, 5000);
    EXPECT(receipt_of(A.c) == CC_RECEIPT_SENT, "A 的会话行：本人末条单勾");
    cc_read_cond rc;
    memset(&rc, 0, sizeof rc);
    rc.window_active = true;
    rc.visible = true;
    rc.at_latest = true;
    rc.visible_latest_id = m2;
    EXPECT(cc_read_update(B.c, g_room, &rc) == 0, "B 上报读到末条");
    UNTIL(receipt_of(A.c) == CC_RECEIPT_READ, 8000);
    EXPECT(receipt_of(A.c) == CC_RECEIPT_READ, "A 的会话行经 message_read：双勾");
    q = cc_read_details(A.c, g_room, m2);
    i = wait_req(&A, q);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_DONE && strstr(payload_of(&A, i), sb.user_id) &&
               strstr(payload_of(&A, i), "\"restricted\":false"),
           "A 查已读详情：有 B");
    printf("        %.400s\n", payload_of(&A, i));
    q = cc_read_details(B.c, g_room, m2);
    i = wait_req(&B, q);
    EXPECT(i >= 0 && B.ev[i].kind == CC_EV_DONE && strstr(payload_of(&B, i), "\"restricted\":true"),
           "B 查别人消息的已读详情：受限（not_sender）");
    printf("        %.300s\n", payload_of(&B, i));

    /* 7. 退出：缓存清空 */
    EXPECT(done_ok(&A, cc_auth_logout(A.c)), "A 退出登录");
    EXPECT(cc_reactions_get(A.c, g_room, m1, buf, sizeof buf) == 0 && cc_message_favorited(A.c, m1) == -1,
           "退出后回应与收藏缓存清空");
    EXPECT(cc_pinned_get(B.c, g_room, buf, sizeof buf) > 0, "B 的缓存不受 A 退出影响");
    EXPECT(done_ok(&B, cc_auth_logout(B.c)), "B 退出登录");
    cc_core_destroy(A.c);
    cc_core_destroy(B.c);
    cc_auth_destroy(adev);
    cc_api_destroy(api);
    cc_net_destroy(n);
    printf("%s：%d 项失败\n", g_fail ? "未通过" : "全部通过", g_fail);
    return g_fail ? 1 : 0;
}
