/* 已读联调探针（022 T083，命令行，不开窗口）：对本机 API 走一遍会话页已读上报（条件、成功后列表清零）、他人回执的对方水位、
 * 已读详情（发送者可看、非发送者 not_sender）、标未读后重新进入清标记、会话列表“标为已读”。
 * 用法：core_read_probe <API 基址> <数据目录>
 *   例：core_read_probe http://127.0.0.1:8010 .claude/scratch/read-probe
 * 注册两个一次性账号（t083a / t083b + 随机数字），密码随机生成、不打印。核心登录 A；A 的另一设备会话建群并发消息，
 * B 的会话发消息、上报已读、查名单。只用于本项目自己的开发环境（本机 API）。全部通过时退出码 0。 */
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

static cc_core *g_c;
static char g_room[64];

typedef struct {
    uint32_t kind;
    cc_req req;
    int32_t code;
    char payload[2048];
} evr;
static evr g_ev[4096];
static int g_nev;

static void pump(void) {
    const cc_event *v;
    size_t n = cc_events_poll(g_c, &v);
    for (size_t i = 0; i < n && g_nev < 4096; i++) {
        evr *e = &g_ev[g_nev++];
        e->kind = v[i].kind;
        e->req = v[i].req;
        e->code = v[i].code;
        snprintf(e->payload, sizeof e->payload, "%s", v[i].payload_json ? v[i].payload_json : "");
        if (v[i].kind == CC_EV_FAILED)
            printf("        失败事件 req=%llu code=%d %s\n", (unsigned long long)v[i].req, v[i].code, v[i].message ? v[i].message : "");
    }
}

#define UNTIL(expr, ms)                                \
    do {                                               \
        uint64_t end_ = cc_now_ms() + (uint64_t)(ms);  \
        for (;;) {                                     \
            pump();                                    \
            if ((expr) || cc_now_ms() >= end_) break;  \
            cc_sleep_ms(10);                           \
        }                                              \
    } while (0)

static int find_req(cc_req r) {
    for (int i = 0; i < g_nev; i++)
        if (g_ev[i].req == r && (g_ev[i].kind == CC_EV_DONE || g_ev[i].kind == CC_EV_FAILED)) return i;
    return -1;
}

static int wait_req(cc_req r) {
    if (!r) return -1;
    UNTIL(find_req(r) >= 0, 15000);
    return find_req(r);
}

static bool done_ok(cc_req r) {
    int i = wait_req(r);
    return i >= 0 && g_ev[i].kind == CC_EV_DONE;
}

static int count_ev(uint32_t kind, const char *needle) {
    int n = 0;
    for (int i = 0; i < g_nev; i++)
        if (g_ev[i].kind == kind && (!needle || strstr(g_ev[i].payload, needle))) n++;
    return n;
}

typedef struct {
    bool found, marked;
    int unread;
} rowi;

static rowi row(void) {
    rowi r = { false, false, -1 };
    const cc_chat_list_view *v = cc_chat_list_acquire(g_c);
    for (size_t i = 0; v && i < v->count; i++)
        if (v->rows[i].chat.room_id && strcmp(v->rows[i].chat.room_id, g_room) == 0) {
            r.found = true;
            r.marked = v->rows[i].chat.marked_unread;
            r.unread = v->rows[i].chat.unread_count;
        }
    cc_chat_list_release(v);
    return r;
}

/* 时间线快照里某条消息的 sort_us（没有为 0） */
static int64_t tl_us(const char *id) {
    const cc_timeline_view *v = cc_timeline_acquire(g_c, g_room);
    int64_t us = 0;
    for (size_t i = 0; v && i < v->count; i++)
        if (v->items[i].msg.id && strcmp(v->items[i].msg.id, id) == 0) us = v->items[i].sort_us;
    cc_timeline_release(v);
    return us;
}

static bool call(cc_auth *a, const char *method, const char *path, const char *json, const cc_api_kv *q, size_t nq,
                 const char *key, char *out, size_t cap, char *body_out, size_t bcap) {
    cc_api_req rq;
    memset(&rq, 0, sizeof rq);
    rq.method = method;
    rq.path = path;
    rq.json = json;
    rq.query = q;
    rq.nquery = nq;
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

static bool send_msg(cc_auth *a, const char *text, char *id, size_t cap) {
    char path[128], body[128];
    snprintf(path, sizeof path, "/rooms/%s/messages", g_room);
    snprintf(body, sizeof body, "{\"content\":\"%s\"}", text);
    bool ok = call(a, "POST", path, body, NULL, 0, "id", id, cap, NULL, 0);
    cc_sleep_ms(350);
    return ok;
}

static void on_end(void *ctx, int reason, const char *msg) {
    (void)ctx;
    printf("        旁路会话结束 reason=%d %s\n", reason, msg ? msg : "");
}

static cc_read_cond cond(bool ok) {
    cc_read_cond c;
    memset(&c, 0, sizeof c);
    c.window_active = ok;
    c.visible = true;
    c.at_latest = true; /* 无界面：视口视为贴着最新 */
    return c;
}

static bool reg_login(cc_auth *a, const char *acc, char *uid, size_t cap) {
    uint8_t rnd[8];
    char pw[40];
    cc_random_bytes(rnd, sizeof rnd);
    cc_hex_lower(rnd, 8, pw);
    strcat(pw, "Aa1");
    cc_api_result r;
    bool ok = cc_auth_do_register(a, acc, pw, NULL, NULL, &r) == 0;
    cc_api_result_free(&r);
    if (ok) {
        ok = cc_auth_do_login(a, acc, pw, NULL, &r) == 0;
        cc_api_result_free(&r);
    }
    memset(pw, 0, sizeof pw);
    char *tok = NULL;
    uint64_t sess = 0, gen = 0;
    if (ok && cc_auth_token_snapshot(a, &tok, &sess, &gen, uid) && tok) {
        memset(tok, 0, strlen(tok));
        free(tok);
    }
    (void)cap;
    return ok && uid[0];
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
    char ws[128];
    snprintf(ws, sizeof ws, "ws://%s/ws", base + 7);
    printf("%s\nAPI %s，WS %s\n", cc_version(), base, ws);
    cc_path_remove_tree(argv[2]);
    if (cc_path_mkdirs(argv[2]) != 0) return 2;

    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = base;
    cfg.ws_url = ws;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cfg.ui_language = "zh-Hans";
    cfg.data_dir = argv[2];
    g_c = cc_core_create(&cfg);
    cc_net_config nc = { CC_PROXY_DIRECT, NULL, 0, "Chatly-probe/0" };
    char err[256] = "";
    cc_net *n = cc_net_create(&nc, err, sizeof err);
    cc_api_config acfg = { base, "zh-Hans", "macos", "4.2.0", NULL };
    cc_api *api = n ? cc_api_create(n, &acfg) : NULL;
    cc_auth *adev = api ? cc_auth_create(api, "Mac", "macos", on_end, NULL) : NULL; /* A 的另一设备 */
    cc_auth *bdev = api ? cc_auth_create(api, "Mac", "macos", on_end, NULL) : NULL; /* B */
    if (!g_c || !adev || !bdev) {
        fprintf(stderr, "初始化失败：%s %s\n", cc_last_error(), err);
        return 2;
    }

    uint8_t rnd[12];
    cc_random_bytes(rnd, sizeof rnd);
    unsigned tag = (unsigned)((rnd[0] << 16 | rnd[1] << 8 | rnd[2]) % 1000000);
    char acc_a[64], acc_b[64], pw[40], uid_b[64] = "", uid_a[64] = "";
    snprintf(acc_a, sizeof acc_a, "t083a%u", tag);
    snprintf(acc_b, sizeof acc_b, "t083b%u", tag);
    printf("账号 %s / %s\n", acc_a, acc_b);
    cc_hex_lower(rnd + 3, 8, pw);
    strcat(pw, "Aa1");
    EXPECT(done_ok(cc_auth_register(g_c, acc_a, pw, acc_a)), "核心注册并登录 A");
    cc_api_result r;
    EXPECT(cc_auth_do_login(adev, acc_a, pw, NULL, &r) == 0, "A 的另一设备登录");
    cc_api_result_free(&r);
    memset(pw, 0, sizeof pw);
    EXPECT(reg_login(bdev, acc_b, uid_b, sizeof uid_b), "注册并登录 B");
    cc_session_info si;
    cc_session_get(g_c, &si);
    snprintf(uid_a, sizeof uid_a, "%s", si.user_id);
    char body[256];
    snprintf(body, sizeof body, "{\"name\":\"t083 probe\",\"room_type\":\"group\",\"member_ids\":[\"%s\"]}", uid_b);
    EXPECT(call(adev, "POST", "/rooms", body, NULL, 0, "id", g_room, sizeof g_room, NULL, 0), "A 建群拉 B");
    printf("        房间 %s\n", g_room);
    EXPECT(cc_ws_start(g_c) == 0, "核心启动 WS");
    UNTIL(count_ev(CC_EV_WS_RESYNC, NULL) > 0, 10000);
    EXPECT(done_ok(cc_chat_list_sync(g_c)), "同步会话列表");

    /* 1. B 发 3 条；A 打开会话，条件满足 → 上报读到最新，列表未读清零 */
    char b1[64], b2[64], b3[64];
    int32_t u0 = row().unread; /* 建群的系统消息也算未读（服务端口径） */
    /* 不等待：WS 就绪、列表同步后立刻发（join 竞态修复前这里约一半概率漏第一条，修复后靠 join 生效后的补同步补上） */
    printf("        建群后未读 %d\n", (int)u0);
    EXPECT(send_msg(bdev, "t083 b1", b1, sizeof b1) && send_msg(bdev, "t083 b2", b2, sizeof b2) &&
               send_msg(bdev, "t083 b3", b3, sizeof b3),
           "B 发 3 条");
    UNTIL(row().unread >= u0 + 3, 8000);
    printf("        推送后未读 %d\n", (int)row().unread);
    EXPECT(row().unread == u0 + 3, "A 的会话列表未读 +3（实时推送）");
    EXPECT(done_ok(cc_timeline_open(g_c, g_room)), "A 打开会话");
    UNTIL(tl_us(b3) > 0, 5000);
    cc_read_cond c = cond(false);
    EXPECT(cc_read_update(g_c, g_room, &c) == 0, "窗口未激活时登记");
    cc_sleep_ms(1000);
    pump();
    EXPECT(count_ev(CC_EV_READ_REPORTED, NULL) == 0 && row().unread == u0 + 3, "条件不满足：不上报，未读不变");
    c = cond(true);
    EXPECT(cc_read_update(g_c, g_room, &c) == 0, "窗口激活");
    UNTIL(count_ev(CC_EV_READ_REPORTED, "\"ok\":true") > 0, 8000);
    char needle[128];
    snprintf(needle, sizeof needle, "\"message_id\":\"%s\",\"ok\":true", b3);
    EXPECT(count_ev(CC_EV_READ_REPORTED, needle) == 1, "上报读到 b3（read_until）成功");
    UNTIL(row().unread == 0, 5000);
    EXPECT(row().unread == 0, "A 的列表未读清零");
    /* 服务端视角：B 查自己 b3 的已读名单里有 A */
    char path[256], resp[4096];
    snprintf(path, sizeof path, "/rooms/%s/messages/%s/reads", g_room, b3);
    cc_api_kv meta = { "meta", "1" };
    bool got = call(bdev, "GET", path, NULL, &meta, 1, NULL, NULL, 0, resp, sizeof resp);
    EXPECT(got && strstr(resp, uid_a) != NULL, "服务端：B 的 b3 已读名单含 A");
    cc_sleep_ms(1500);
    pump();
    EXPECT(count_ev(CC_EV_READ_REPORTED, NULL) == 1, "没有重复上报");

    /* 2. 窗口失焦时 B 再发 1 条：不报、未读 1；激活后补报 */
    c = cond(false);
    cc_read_update(g_c, g_room, &c);
    char b4[64];
    EXPECT(send_msg(bdev, "t083 b4", b4, sizeof b4), "B 再发 1 条");
    UNTIL(row().unread == 1 && tl_us(b4) > 0, 8000);
    cc_read_update(g_c, g_room, &c);
    cc_sleep_ms(800);
    pump();
    EXPECT(row().unread == 1 && count_ev(CC_EV_READ_REPORTED, NULL) == 1, "失焦：未读 1，不上报");
    c = cond(true);
    cc_read_update(g_c, g_room, &c);
    UNTIL(row().unread == 0 && count_ev(CC_EV_READ_REPORTED, "\"ok\":true") == 2, 8000);
    EXPECT(row().unread == 0 && count_ev(CC_EV_READ_REPORTED, "\"ok\":true") == 2, "激活后补报，未读清零");

    /* 3. 对方水位：A 另一设备发一条，B 读到它 → A 收到 message_read，对方水位前进 */
    char a1[64];
    EXPECT(send_msg(adev, "t083 a1", a1, sizeof a1), "A（另一设备）发 1 条");
    UNTIL(tl_us(a1) > 0, 8000);
    int64_t a1_us = tl_us(a1);
    EXPECT(a1_us > 0, "A 的时间线里有 a1");
    snprintf(path, sizeof path, "/rooms/%s/messages/read_until", g_room);
    snprintf(body, sizeof body, "{\"message_id\":\"%s\"}", a1);
    EXPECT(call(bdev, "POST", path, body, NULL, 0, NULL, NULL, 0, NULL, 0), "B 上报读到 a1");
    UNTIL(cc_read_peer_until_us(g_c, g_room, uid_b) >= a1_us, 8000);
    EXPECT(count_ev(CC_EV_READ_PEER, uid_b) >= 1, "A 收到 CC_EV_READ_PEER（读者 B）");
    EXPECT(cc_read_peer_until_us(g_c, g_room, uid_b) >= a1_us, "B 的水位不早于 a1");
    EXPECT(cc_read_peer_count(g_c, g_room, a1_us) == 1, "a1 已读人数 1");

    /* 4. 已读详情：A 看 a1（发送者）有 B；A 看 b1（非发送者）受限 not_sender */
    cc_req dr = cc_read_details(g_c, g_room, a1);
    int di = wait_req(dr);
    EXPECT(di >= 0 && g_ev[di].kind == CC_EV_DONE && strstr(g_ev[di].payload, uid_b) &&
               strstr(g_ev[di].payload, "\"restricted\":false") && strstr(g_ev[di].payload, "\"member_limit\":100"),
           "已读详情（发送者）：名单含 B，不受限");
    if (di >= 0) printf("        %s\n", g_ev[di].payload);
    dr = cc_read_details(g_c, g_room, b1);
    di = wait_req(dr);
    EXPECT(di >= 0 && g_ev[di].kind == CC_EV_DONE && strstr(g_ev[di].payload, "\"restricted\":true") &&
               strstr(g_ev[di].payload, "\"restricted_reason\":\"not_sender\""),
           "已读详情（非发送者）：not_sender");

    /* 5. 标未读后离开再进入：上报清标记（服务端确认） */
    EXPECT(done_ok(cc_chat_set_marked_unread(g_c, g_room, true)), "标为未读");
    EXPECT(row().marked, "列表显示标未读");
    c = cond(true);
    cc_read_update(g_c, g_room, &c);
    cc_sleep_ms(800);
    pump();
    EXPECT(row().marked, "停留期间不被自动上报清掉");
    cc_read_update(g_c, NULL, NULL);
    int ok0 = count_ev(CC_EV_READ_REPORTED, "\"ok\":true");
    cc_read_update(g_c, g_room, &c);
    UNTIL(count_ev(CC_EV_READ_REPORTED, "\"ok\":true") > ok0 && !row().marked, 8000);
    EXPECT(!row().marked, "重新进入后上报，标记清除");
    EXPECT(done_ok(cc_chat_list_sync(g_c)) && !row().marked, "服务端确认标记已清除");

    /* 6. 会话列表“标为已读”：离开会话，B 发 2 条，标为已读 → 服务端未读 0 */
    cc_read_update(g_c, NULL, NULL);
    char b5[64], b6[64];
    EXPECT(send_msg(bdev, "t083 b5", b5, sizeof b5) && send_msg(bdev, "t083 b6", b6, sizeof b6), "B 再发 2 条");
    UNTIL(row().unread == 2, 8000);
    EXPECT(row().unread == 2, "未读 2");
    cc_req mr = cc_chat_mark_read(g_c, g_room);
    int mi = wait_req(mr);
    EXPECT(mi >= 0 && g_ev[mi].kind == CC_EV_DONE && strstr(g_ev[mi].payload, "\"op\":\"read\""), "标为已读完成");
    EXPECT(done_ok(cc_chat_list_sync(g_c)) && row().unread == 0, "服务端确认未读 0");

    EXPECT(done_ok(cc_auth_logout(g_c)), "核心退出登录");
    EXPECT(cc_read_peer_until_us(g_c, g_room, NULL) == 0, "退出后对方水位清空");
    cc_core_destroy(g_c);
    cc_auth_destroy(adev);
    cc_auth_destroy(bdev);
    cc_api_destroy(api);
    cc_net_destroy(n);
    printf("%s：%d 项失败\n", g_fail ? "未通过" : "全部通过", g_fail);
    return g_fail ? 1 : 0;
}
