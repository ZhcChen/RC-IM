/* 会话列表同步联调探针（022 T080）：只对本机 API（http://127.0.0.1:<端口>）。
 * 注册两个一次性账号（密码随机生成、不打印）：B 走底层 cc_auth，A 走完整核心（cc_core）。B 建群拉 A、发消息；
 * A 验证：登录后自动同步（设置、会话、已归档、分组）、WS 新会话重拉、WS 新消息就地更新（预览、未读）、
 * 置顶 / 静音 / 标未读 / 归档 / 取消归档 / 全部已读 / 分组增删改排序 都经服务端确认（再手动同步一次仍一致）、
 * 失败回滚。用法：core_chats_probe <API 基址> [数据目录]。退出码 0 = 全部通过。 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../include/chatly_core.h"
#include "../include/chatly_model.h"
#include "../src/api.h"
#include "../src/auth.h"
#include "../src/crypto.h"
#include "../src/fileio.h"
#include "../src/net.h"
#include "../src/thread.h"

static int g_fail;
#define EXPECT(cond, what)                                  \
    do {                                                    \
        if (cond) printf("  [通过] %s\n", what);            \
        else {                                              \
            printf("  [失败] %s（%s:%d）\n", what, __FILE__, __LINE__); \
            g_fail++;                                       \
        }                                                   \
        fflush(stdout);                                     \
    } while (0)

typedef struct {
    uint32_t kind;
    cc_req req;
    int32_t code;
    char payload[1024];
} rec;
static rec g_ev[4096];
static int g_n;

static void pump(cc_core *c) {
    const cc_event *e;
    size_t n = cc_events_poll(c, &e);
    for (size_t i = 0; i < n && g_n < 4096; i++) {
        rec *r = &g_ev[g_n++];
        r->kind = e[i].kind;
        r->req = e[i].req;
        r->code = e[i].code;
        snprintf(r->payload, sizeof r->payload, "%s", e[i].payload_json ? e[i].payload_json : "");
    }
}

static int efind(uint32_t kind, cc_req req, const char *needle, int from) {
    for (int i = from; i < g_n; i++)
        if (g_ev[i].kind == kind && (!req || g_ev[i].req == req) && (!needle || strstr(g_ev[i].payload, needle))) return i;
    return -1;
}

static int efinal(cc_req req) {
    for (int i = 0; i < g_n; i++)
        if (g_ev[i].req == req && (g_ev[i].kind == CC_EV_DONE || g_ev[i].kind == CC_EV_FAILED)) return i;
    return -1;
}

#define WAIT(c, expr, ms)                                                      \
    do {                                                                       \
        uint64_t _end = cc_now_ms() + (uint64_t)(ms);                          \
        for (;;) {                                                             \
            pump(c);                                                           \
            if ((expr) || cc_now_ms() >= _end) break;                          \
            cc_sleep_ms(10);                                                   \
        }                                                                      \
    } while (0)

typedef struct {
    bool found;
    uint32_t flags;
    bool pinned, muted, marked;
    int32_t unread, notify;
    char lm[128];
} rowinfo;

static rowinfo row_of(cc_core *c, const char *room) {
    rowinfo ri;
    memset(&ri, 0, sizeof ri);
    const cc_chat_list_view *v = cc_chat_list_acquire(c);
    for (size_t i = 0; v && i < v->count; i++) {
        const cc_chat *ch = &v->rows[i].chat;
        if (!ch->room_id || strcmp(ch->room_id, room) != 0) continue;
        ri.found = true;
        ri.flags = v->rows[i].flags;
        ri.pinned = ch->is_pinned;
        ri.muted = ch->is_muted;
        ri.marked = ch->marked_unread;
        ri.unread = ch->unread_count;
        ri.notify = ch->notification_settings;
        if (ch->last_message && ch->last_message->content) snprintf(ri.lm, sizeof ri.lm, "%s", ch->last_message->content);
    }
    cc_chat_list_release(v);
    return ri;
}

static bool folders_has(cc_core *c, const char *needle) {
    const cc_chat_list_view *v = cc_chat_list_acquire(c);
    bool hit = v && v->folders_json && strstr(v->folders_json, needle);
    cc_chat_list_release(v);
    return hit;
}

static int list_source(cc_core *c, uint32_t *flags) {
    const cc_chat_list_view *v = cc_chat_list_acquire(c);
    int s = v ? v->source : -1;
    if (flags) *flags = v ? v->flags : 0;
    cc_chat_list_release(v);
    return s;
}

/* 发起并等结束；返回终态事件下标 */
static int run(cc_core *c, cc_req r, int ms) {
    if (!r) return -1;
    WAIT(c, efinal(r) >= 0, ms);
    return efinal(r);
}

static bool done_ok(int i) { return i >= 0 && g_ev[i].kind == CC_EV_DONE; }

/* 手动同步一次（服务端确认） */
static bool sync_now(cc_core *c) { return done_ok(run(c, cc_chat_list_sync(c), 15000)); }

/* 从 JSON 文本里取 "key":"value"（只用于探针） */
static bool jget(const char *s, const char *key, char *out, size_t cap) {
    char k[64];
    snprintf(k, sizeof k, "\"%s\":\"", key);
    const char *p = s ? strstr(s, k) : NULL;
    if (!p) return false;
    p += strlen(k);
    const char *q = strchr(p, '"');
    if (!q || (size_t)(q - p) >= cap) return false;
    memcpy(out, p, (size_t)(q - p));
    out[q - p] = 0;
    return true;
}

static void make_account(char *acc, size_t acap, char *pw, const char *prefix) {
    uint8_t rnd[12];
    cc_random_bytes(rnd, sizeof rnd);
    snprintf(acc, acap, "%s%u", prefix, (unsigned)((rnd[0] << 16 | rnd[1] << 8 | rnd[2]) % 1000000));
    cc_hex_lower(rnd + 3, 8, pw);
    strcat(pw, "Aa1");
}

int main(int argc, char **argv) {
    if (argc < 2 || strncmp(argv[1], "http://127.0.0.1:", 17) != 0) {
        fprintf(stderr, "用法：%s http://127.0.0.1:<端口> [数据目录]\n", argv[0]);
        return 2;
    }
    const char *base = argv[1];
    const char *data = argc > 2 ? argv[2] : "chats-probe-data";
    char ws_url[128];
    snprintf(ws_url, sizeof ws_url, "ws://%s/ws", base + 7);
    printf("%s\nAPI %s，WS %s\n", cc_version(), base, ws_url);

    /* ---- B：底层 cc_auth ---- */
    cc_net_config nc = { CC_PROXY_DIRECT, NULL, 0, "Chatly-probe/0" };
    char err[256] = "";
    cc_net *n = cc_net_create(&nc, err, sizeof err);
    cc_api_config acfg = { base, "zh-Hans", "macos", "4.2.0", NULL };
    cc_api *api = n ? cc_api_create(n, &acfg) : NULL;
    cc_auth *b = api ? cc_auth_create(api, "Mac", "macos", NULL, NULL) : NULL;
    if (!b) {
        fprintf(stderr, "初始化失败：%s\n", err);
        return 2;
    }
    char accb[64], pwb[64], uidb[64] = "";
    make_account(accb, sizeof accb, pwb, "t080b");
    cc_api_result r;
    EXPECT(cc_auth_do_register(b, accb, pwb, NULL, NULL, &r) == 0, "B 注册一次性账号");
    cc_api_result_free(&r);
    EXPECT(cc_auth_do_login(b, accb, pwb, NULL, &r) == 0, "B 登录");
    cc_api_result_free(&r);
    memset(pwb, 0, sizeof pwb);
    char *tok = NULL;
    uint64_t s0 = 0, g0 = 0;
    if (cc_auth_token_snapshot(b, &tok, &s0, &g0, uidb) && tok) {
        memset(tok, 0, strlen(tok));
        free(tok);
    }
    printf("账号 B %s（%s）\n", accb, uidb);

    /* ---- A：核心 ---- */
    cc_path_remove_tree(data);
    cc_path_mkdirs(data);
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = base;
    cfg.ws_url = ws_url;
    cfg.data_dir = data;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cfg.ui_language = "es";
    cc_core *c = cc_core_create(&cfg);
    if (!c) {
        fprintf(stderr, "cc_core_create 失败：%s\n", cc_last_error());
        return 2;
    }
    char acca[64], pwa[64], uida[64] = "";
    make_account(acca, sizeof acca, pwa, "t080a");
    int li = run(c, cc_auth_register(c, acca, pwa, NULL), 20000);
    memset(pwa, 0, sizeof pwa);
    EXPECT(done_ok(li), "A 注册并登录（核心）");
    if (li >= 0) jget(g_ev[li].payload, "id", uida, sizeof uida);
    printf("账号 A %s（%s）\n", acca, uida);

    /* 1. 登录后自动同步 */
    WAIT(c, efind(CC_EV_CHATS_SYNCED, 0, NULL, 0) >= 0, 15000);
    int si = efind(CC_EV_CHATS_SYNCED, 0, NULL, 0);
    EXPECT(si >= 0 && strstr(g_ev[si].payload, "\"ok\":true"), "登录后自动同步四项全部成功");
    if (si >= 0) printf("    %s\n", g_ev[si].payload);
    uint32_t fl = 0;
    EXPECT(list_source(c, &fl) == CC_VIEW_SRC_SERVER && !(fl & (CC_VIEW_STALE | CC_VIEW_LOADING)), "快照来源 SERVER，无 STALE/LOADING");
    EXPECT(efind(CC_EV_CHAT_SETTINGS, 0, "message_runtime", 0) >= 0, "收到通用设置（含 message_runtime）");
    EXPECT(folders_has(c, "\"supported\":true"), "服务端支持分组");

    /* 2. WS 就绪 */
    EXPECT(cc_ws_start(c) == 0, "启动实时连接");
    WAIT(c, efind(CC_EV_WS_STATE, 0, "\"state\":\"ready\"", 0) >= 0, 10000);
    EXPECT(efind(CC_EV_WS_STATE, 0, "\"state\":\"ready\"", 0) >= 0, "实时连接就绪");

    /* 3. B 建群拉 A：A 经 room_created 重拉出现新会话 */
    char body[256], room[64] = "";
    snprintf(body, sizeof body, "{\"name\":\"t080 probe\",\"room_type\":\"group\",\"member_ids\":[\"%s\"]}", uida);
    cc_api_req q;
    memset(&q, 0, sizeof q);
    q.method = "POST";
    q.path = "/rooms";
    q.json = body;
    int rc = cc_auth_call(b, &q, &r, 0);
    if (rc == 0 && r.body) {
        if (!jget(r.body, "room_id", room, sizeof room)) jget(r.body, "id", room, sizeof room);
    } else {
        printf("    建群失败 status=%ld %s\n", r.status, r.message);
    }
    cc_api_result_free(&r);
    EXPECT(room[0], "B 建群（拉 A）");
    printf("    房间 %s\n", room);
    WAIT(c, row_of(c, room).found, 10000);
    EXPECT(row_of(c, room).found, "A 的列表经 WS 事件出现新群（未手动同步）");

    /* 4. B 发消息：A 经 join 收到 message 事件，就地更新预览与未读 */
    cc_sleep_ms(500); /* 等 A 的 join 送达 */
    char path[160];
    snprintf(path, sizeof path, "/rooms/%s/messages", room);
    memset(&q, 0, sizeof q);
    q.method = "POST";
    q.path = path;
    q.json = "{\"content\":\"hola t080\",\"parts\":[{\"type\":\"text\",\"text\":\"hola t080\"}]}";
    rc = cc_auth_call(b, &q, &r, 0);
    if (rc != 0) printf("    发消息失败 status=%ld %s\n", r.status, r.message);
    cc_api_result_free(&r);
    EXPECT(rc == 0, "B 发消息");
    int gets_before = efind(CC_EV_CHATS_SYNCED, 0, NULL, 0);
    WAIT(c, strstr(row_of(c, room).lm, "hola t080") != NULL, 10000);
    rowinfo ri = row_of(c, room);
    EXPECT(strstr(ri.lm, "hola t080") && ri.unread >= 1, "A 列表经 WS 就地更新：预览为新消息、未读 ≥1");
    printf("    就地更新：预览 \"%s\"，未读 %d\n", ri.lm, ri.unread);
    (void)gets_before;
    bool synced = sync_now(c);
    rowinfo rs = row_of(c, room);
    printf("    服务端：预览 \"%s\"，未读 %d\n", rs.lm, rs.unread);
    EXPECT(synced && rs.unread == ri.unread && strcmp(rs.lm, ri.lm) == 0, "手动同步后预览与未读和就地更新一致（服务端确认）");

    /* 5. 操作：每项完成后手动同步，以服务端结果为准仍一致 */
    EXPECT(done_ok(run(c, cc_chat_set_pinned(c, room, true), 10000)), "置顶完成");
    EXPECT(sync_now(c) && row_of(c, room).pinned, "置顶经服务端确认");
    EXPECT(done_ok(run(c, cc_chat_set_notify(c, room, CC_NOTIFY_MUTED, 3600), 10000)), "静音 1 小时完成");
    ri = row_of(c, room);
    EXPECT(sync_now(c) && row_of(c, room).muted && row_of(c, room).notify == CC_NOTIFY_MUTED, "静音经服务端确认");
    EXPECT(done_ok(run(c, cc_chat_set_notify(c, room, CC_NOTIFY_MENTIONS, 0), 10000)), "改为仅 @ 提醒完成");
    EXPECT(sync_now(c) && row_of(c, room).notify == CC_NOTIFY_MENTIONS && !row_of(c, room).muted, "仅 @ 提醒经服务端确认");
    EXPECT(done_ok(run(c, cc_chat_set_marked_unread(c, room, true), 10000)), "标为未读完成");
    EXPECT(sync_now(c) && row_of(c, room).marked, "标为未读经服务端确认");
    EXPECT(done_ok(run(c, cc_chat_read_all(c), 10000)), "全部已读完成");
    WAIT(c, !row_of(c, room).marked && row_of(c, room).unread == 0, 5000);
    EXPECT(sync_now(c) && row_of(c, room).unread == 0 && !row_of(c, room).marked, "全部已读经服务端确认（未读 0、未读标记清除）");
    EXPECT(done_ok(run(c, cc_chat_set_archived(c, room, true), 10000)), "归档完成");
    EXPECT(sync_now(c) && (row_of(c, room).flags & CC_CHAT_ROW_ARCHIVED), "归档经服务端确认（出现在已归档）");
    EXPECT(done_ok(run(c, cc_chat_set_archived(c, room, false), 10000)), "取消归档完成");
    EXPECT(sync_now(c) && row_of(c, room).found && !(row_of(c, room).flags & CC_CHAT_ROW_ARCHIVED), "取消归档经服务端确认");
    EXPECT(done_ok(run(c, cc_chat_set_pinned(c, room, false), 10000)), "取消置顶完成");
    EXPECT(sync_now(c) && !row_of(c, room).pinned, "取消置顶经服务端确认");

    /* 6. 失败回滚：不存在的会话 */
    const char *ghost = "00000000-0000-4000-8000-000000000080";
    int fi = run(c, cc_chat_set_pinned(c, ghost, true), 10000);
    EXPECT(fi >= 0 && g_ev[fi].kind == CC_EV_FAILED && strstr(g_ev[fi].payload, "\"rolled_back\":true"), "不存在的会话置顶：失败并回滚");
    if (fi >= 0) printf("    code=%d %s\n", g_ev[fi].code, g_ev[fi].payload);

    /* 7. 分组：新建、改名、排序、删除（每步后同步，含 since 增量） */
    int ci = run(c, cc_chat_folder_create(c, "{\"name\":\"T080 uno\"}"), 10000);
    char f1[64] = "";
    if (ci >= 0) jget(strstr(g_ev[ci].payload, "\"result\"") ? strstr(g_ev[ci].payload, "\"result\"") : "", "id", f1, sizeof f1);
    EXPECT(done_ok(ci) && f1[0], "新建分组 1");
    int ci2 = run(c, cc_chat_folder_create(c, "{\"name\":\"T080 dos\"}"), 10000);
    char f2[64] = "";
    if (ci2 >= 0) jget(strstr(g_ev[ci2].payload, "\"result\"") ? strstr(g_ev[ci2].payload, "\"result\"") : "", "id", f2, sizeof f2);
    EXPECT(done_ok(ci2) && f2[0], "新建分组 2");
    EXPECT(sync_now(c) && folders_has(c, "T080 uno") && folders_has(c, "T080 dos"), "两个分组经服务端确认");
    EXPECT(done_ok(run(c, cc_chat_folder_update(c, f1, "{\"name\":\"T080 uno bis\"}"), 10000)), "分组改名完成");
    EXPECT(sync_now(c) && folders_has(c, "T080 uno bis"), "改名经服务端确认（增量）");
    const char *ord[2] = { f2, f1 };
    EXPECT(done_ok(run(c, cc_chat_folders_reorder(c, ord, 2), 10000)), "分组排序完成");
    {
        const cc_chat_list_view *v = cc_chat_list_acquire(c);
        const char *fj = v && v->folders_json ? v->folders_json : "";
        const char *p2 = strstr(fj, "T080 dos"), *p1 = strstr(fj, "T080 uno bis");
        EXPECT(p1 && p2 && p2 < p1, "排序后“dos”在“uno bis”前");
        cc_chat_list_release(v);
    }
    EXPECT(done_ok(run(c, cc_chat_folder_delete(c, f1), 10000)) && done_ok(run(c, cc_chat_folder_delete(c, f2), 10000)), "删除两个分组");
    EXPECT(sync_now(c) && !folders_has(c, "T080 uno bis") && !folders_has(c, "T080 dos"), "删除经服务端确认（增量带 deleted_at）");
    EXPECT(efind(CC_EV_WS_EVENT, 0, "chat_folders_update", 0) >= 0, "收到 chat_folders_update 推送");

    /* 8. 退出 */
    cc_ws_stop(c);
    EXPECT(done_ok(run(c, cc_auth_logout(c), 15000)), "A 退出");
    EXPECT(list_source(c, NULL) == -1, "退出后会话列表快照撤下");
    cc_core_destroy(c);
    cc_auth_do_logout(b, 5000, NULL);
    cc_auth_destroy(b);
    cc_api_destroy(api);
    cc_net_destroy(n);
    printf("%s：%d 项失败\n", g_fail ? "未通过" : "全部通过", g_fail);
    return g_fail ? 1 : 0;
}
