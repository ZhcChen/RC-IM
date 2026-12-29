/* 编辑与草稿联调探针（022 T030 核心接口，命令行，不开窗口）：对本机 API 走一遍编辑自己的消息（窗口、会话列表预览）、
 * 对方核心经 WS 收到编辑、编辑他人消息被拒（403 + server_message）、编辑已撤回消息被拒、群成员编辑成 @所有人被拒、
 * 正文未变不发请求、可编辑判定与 ↑ 编辑选行、草稿进会话列表快照。
 * 用法：core_edit_probe <API 基址> <数据目录>
 *   例：core_edit_probe http://127.0.0.1:8010 .claude/scratch/edit-probe
 * 注册两个一次性账号（t030a / t030b + 随机数字），密码随机生成、不打印。核心 A 与核心 B 各登录一个账号（各自 WS）；
 * A 的另一设备会话建群拉 B。只用于本项目自己的开发环境（本机 API）。全部通过时退出码 0。 */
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
    char payload[2048];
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

static int count_resync(side *s) {
    int n = 0;
    for (int i = 0; i < s->n; i++)
        if (s->ev[i].kind == CC_EV_WS_RESYNC && s->ev[i].req == CC_WS_SESSION) n++;
    return n;
}

typedef struct {
    bool found, edited, can_edit;
    int check;
    char content[160];
} mi;

static mi tl(side *s, const char *id) {
    mi m;
    memset(&m, 0, sizeof m);
    const cc_timeline_view *v = cc_timeline_acquire(s->c, g_room);
    for (size_t i = 0; v && i < v->count; i++) {
        const cc_message *x = &v->items[i].msg;
        if (!x->id || strcmp(x->id, id) != 0) continue;
        m.found = true;
        m.edited = x->is_edited && x->edited_at_ms > 0;
        m.check = cc_msg_edit_check(s->c, &v->items[i]);
        m.can_edit = cc_msg_can_edit(s->c, &v->items[i]);
        snprintf(m.content, sizeof m.content, "%s", x->content ? x->content : "");
    }
    cc_timeline_release(v);
    return m;
}

static bool last_editable_is(side *s, const char *id) {
    const cc_timeline_view *v = cc_timeline_acquire(s->c, g_room);
    const cc_timeline_item *it = cc_timeline_last_editable(s->c, v);
    bool ok = it && it->msg.id && strcmp(it->msg.id, id) == 0;
    cc_timeline_release(v);
    return ok;
}

typedef struct {
    bool found;
    uint32_t flags;
    char last[160], draft[200];
} ri;

static ri row(side *s) {
    ri r;
    memset(&r, 0, sizeof r);
    const cc_chat_list_view *v = cc_chat_list_acquire(s->c);
    for (size_t i = 0; v && i < v->count; i++) {
        const cc_chat_row *x = &v->rows[i];
        if (!x->chat.room_id || strcmp(x->chat.room_id, g_room) != 0) continue;
        r.found = true;
        r.flags = x->flags;
        snprintf(r.last, sizeof r.last, "%s", x->chat.last_message && x->chat.last_message->content ? x->chat.last_message->content : "");
        snprintf(r.draft, sizeof r.draft, "%s", x->draft ? x->draft : "");
    }
    cc_chat_list_release(v);
    return r;
}

static bool call(cc_auth *a, const char *method, const char *path, const char *json, const char *key, char *out, size_t cap,
                 char *body_out, size_t bcap) {
    cc_api_req rq;
    memset(&rq, 0, sizeof rq);
    rq.method = method;
    rq.path = path;
    rq.json = json;
    cc_api_kv lim = { "limit", "50" };
    if (strcmp(method, "GET") == 0) {
        rq.query = &lim;
        rq.nquery = 1;
    }
    cc_api_result r;
    bool ok = cc_auth_call(a, &rq, &r, 0) == 0;
    if (ok && key) {
        const cj_val *obj = cj_obj_get(r.payload, "room") ? cj_obj_get(r.payload, "room")
                            : cj_obj_get(r.payload, "message") ? cj_obj_get(r.payload, "message")
                                                               : r.payload;
        const char *id = cj_get_str(cj_obj_get(obj, key));
        ok = id != NULL;
        if (id) snprintf(out, cap, "%s", id);
    }
    if (ok && body_out) snprintf(body_out, bcap, "%s", r.body ? r.body : "");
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

/* 核心发一条文字，返回服务端 ID */
static bool core_send(side *s, const char *text, char *id, size_t cap) {
    cc_send_in in;
    memset(&in, 0, sizeof in);
    in.text = text;
    cc_req r = cc_send_message(s->c, g_room, &in, NULL, 0);
    int i = wait_req(s, r);
    if (i < 0 || s->ev[i].kind != CC_EV_DONE) return false;
    const char *p = strstr(s->ev[i].payload, "\"message_id\":\"");
    if (!p) return false;
    p += strlen("\"message_id\":\"");
    size_t k = 0;
    while (p[k] && p[k] != '"' && k + 1 < cap) {
        id[k] = p[k];
        k++;
    }
    id[k] = 0;
    return k > 0;
}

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
    uint8_t rnd[20];
    cc_random_bytes(rnd, sizeof rnd);
    unsigned tag = (unsigned)((rnd[0] << 16 | rnd[1] << 8 | rnd[2]) % 1000000);
    char acc_a[64], acc_b[64], pw_a[40], pw_b[40];
    snprintf(acc_a, sizeof acc_a, "t030a%u", tag);
    snprintf(acc_b, sizeof acc_b, "t030b%u", tag);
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
    cc_session_info sb;
    cc_session_get(B.c, &sb);
    char body[512];
    snprintf(body, sizeof body, "{\"name\":\"t030 probe\",\"room_type\":\"group\",\"member_ids\":[\"%s\"]}", sb.user_id);
    EXPECT(call(adev, "POST", "/rooms", body, "id", g_room, sizeof g_room, NULL, 0), "A 建群拉 B");
    printf("        房间 %s\n", g_room);
    EXPECT(cc_ws_start(A.c) == 0 && cc_ws_start(B.c) == 0, "两个核心启动 WS");
    UNTIL(count_resync(&A) > 0 && count_resync(&B) > 0, 10000);
    EXPECT(count_resync(&A) > 0 && count_resync(&B) > 0, "WS 就绪");
    EXPECT(done_ok(&A, cc_chat_list_sync(A.c)) && done_ok(&B, cc_chat_list_sync(B.c)), "同步会话列表");
    EXPECT(done_ok(&A, cc_timeline_open(A.c, g_room)) && done_ok(&B, cc_timeline_open(B.c, g_room)), "两边打开会话");

    char a1[64] = "", b1[64] = "", a2[64] = "";
    EXPECT(core_send(&A, "t030 原文 a1", a1, sizeof a1), "A 发 a1");
    EXPECT(core_send(&B, "t030 b1", b1, sizeof b1), "B 发 b1");
    UNTIL(tl(&A, b1).found && tl(&B, a1).found, 8000);
    EXPECT(tl(&A, a1).can_edit && tl(&A, b1).check == CC_EDIT_DENY_NOT_OWN, "判定：a1 可编辑，b1 不是本人");
    EXPECT(last_editable_is(&A, a1), "↑ 编辑选中 a1");

    /* 1. 编辑自己的消息 */
    cc_req q = cc_msg_edit(A.c, g_room, a1, "  t030 已编辑 a1  ");
    int i = wait_req(&A, q);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_DONE && strstr(A.ev[i].payload, "\"unchanged\":false") &&
               strstr(A.ev[i].payload, "\"content\":\"t030 已编辑 a1\""),
           "A 编辑 a1 成功");
    if (i >= 0) printf("        %.300s\n", A.ev[i].payload);
    mi m = tl(&A, a1);
    EXPECT(m.edited && strcmp(m.content, "t030 已编辑 a1") == 0, "A 的窗口：a1 新正文、已编辑、有编辑时间");
    UNTIL(tl(&B, a1).edited && !strcmp(tl(&B, a1).content, "t030 已编辑 a1"), 8000);
    m = tl(&B, a1);
    EXPECT(m.edited && strcmp(m.content, "t030 已编辑 a1") == 0, "B 经 WS 收到编辑：窗口新正文、已编辑");
    EXPECT(m.check == CC_EDIT_DENY_NOT_OWN, "B 的判定：a1 不是本人");
    char resp[16384], path[256];
    snprintf(path, sizeof path, "/rooms/%s/messages", g_room);
    EXPECT(call(adev, "GET", path, NULL, NULL, NULL, 0, resp, sizeof resp) && strstr(resp, "t030 已编辑 a1") &&
               strstr(resp, "\"is_edited\":true"),
           "服务端：A 的另一设备拿到新正文且 is_edited");

    /* 2. 正文没变：不发请求，unchanged */
    q = cc_msg_edit(A.c, g_room, a1, "t030 已编辑 a1");
    i = wait_req(&A, q);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_DONE && strstr(A.ev[i].payload, "\"unchanged\":true"), "正文未变：DONE unchanged");

    /* 3. 编辑他人消息：403 */
    q = cc_msg_edit(A.c, g_room, b1, "hack");
    i = wait_req(&A, q);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_FAILED && strstr(A.ev[i].payload, "\"status\":403") &&
               strstr(A.ev[i].payload, "\"server_message\":\""),
           "编辑 B 的消息被拒（403，带 server_message）");
    if (i >= 0) printf("        code=%d %s\n", A.ev[i].code, A.ev[i].payload);
    EXPECT(strcmp(tl(&A, b1).content, "t030 b1") == 0, "b1 本地不动");

    /* 4. 编辑已撤回的消息：400 */
    EXPECT(core_send(&A, "t030 a2", a2, sizeof a2), "A 发 a2");
    const char *one[1] = { a2 };
    EXPECT(done_ok(&A, cc_msg_recall(A.c, g_room, one, 1)), "A 撤回 a2");
    q = cc_msg_edit(A.c, g_room, a2, "复活");
    i = wait_req(&A, q);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_FAILED && strstr(A.ev[i].payload, "\"status\":400") &&
               strstr(A.ev[i].payload, "\"server_message\":\""),
           "编辑已撤回的 a2 被拒（400，带 server_message）");
    if (i >= 0) printf("        code=%d %s\n", A.ev[i].code, A.ev[i].payload);
    m = tl(&A, a2);
    printf("        a2：found=%d check=%d\n", m.found, m.check);
    EXPECT(!m.found || m.check == CC_EDIT_DENY_DELETED, "判定：a2 已删除（窗口里的撤回占位不可编辑）");

    /* 5. 群成员 B 编辑成 @所有人：403 */
    q = cc_msg_edit(B.c, g_room, b1, "@所有人 开会");
    i = wait_req(&B, q);
    EXPECT(i >= 0 && B.ev[i].kind == CC_EV_FAILED && strstr(B.ev[i].payload, "\"status\":403"), "普通成员编辑成 @所有人被拒（403）");
    if (i >= 0) printf("        code=%d %s\n", B.ev[i].code, B.ev[i].payload);
    q = cc_msg_edit(B.c, g_room, b1, "t030 b1 改");
    EXPECT(done_ok(&B, q), "B 编辑自己的 b1 成功");
    UNTIL(!strcmp(tl(&A, b1).content, "t030 b1 改"), 8000);
    EXPECT(strcmp(tl(&A, b1).content, "t030 b1 改") == 0 && tl(&A, b1).edited, "A 经 WS 收到 b1 的编辑");

    /* 6. 草稿进会话列表快照 */
    EXPECT(cc_draft_set(A.c, cc_draft_epoch(A.c), g_room, "t030 草稿\n第二行") == 0, "A 写草稿");
    UNTIL(row(&A).flags & CC_CHAT_ROW_DRAFT, 3000);
    ri rr = row(&A);
    EXPECT((rr.flags & CC_CHAT_ROW_DRAFT) && strcmp(rr.draft, "t030 草稿") == 0, "会话列表行带草稿摘要");
    char dbuf[64];
    EXPECT(cc_draft_get(A.c, g_room, dbuf, sizeof dbuf, NULL) == (int)strlen("t030 草稿\n第二行"), "读回草稿全文");
    EXPECT(cc_draft_set(A.c, cc_draft_epoch(A.c), g_room, NULL) == 0, "清草稿");
    UNTIL(!(row(&A).flags & CC_CHAT_ROW_DRAFT), 3000);
    EXPECT(!(row(&A).flags & CC_CHAT_ROW_DRAFT), "会话列表行草稿标记消失");

    EXPECT(done_ok(&A, cc_auth_logout(A.c)) && done_ok(&B, cc_auth_logout(B.c)), "两个核心退出登录");
    cc_core_destroy(A.c);
    cc_core_destroy(B.c);
    cc_auth_destroy(adev);
    cc_api_destroy(api);
    cc_net_destroy(n);
    printf("%s：%d 项失败\n", g_fail ? "未通过" : "全部通过", g_fail);
    return g_fail ? 1 : 0;
}
