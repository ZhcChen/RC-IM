/* 时间线联调探针（022 T081，命令行，不开窗口）：对真实 API 走一遍打开最新页、向前翻页到头、实时消息（room_seq 连续）、
 * 跳转（around_id）脱离最新再向后翻页接回、关闭期间的离线消息在重新打开时按 /messages/sync 补拉、补拉超页只保留最新一页。
 * 用法：core_tl_probe <API 基址> <数据目录>
 *   例：core_tl_probe http://127.0.0.1:8010 .claude/scratch/tl-probe
 * 只注册一个一次性账号（t081p + 随机数字），密码随机生成、不打印；另一个设备会话（同账号）扮演发送方建群、发消息。
 * 只用于本项目自己的开发环境（本机 API）。为了少发消息，页大小改成 10、sync 页大小 10。全部通过时退出码 0。 */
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
#include "../src/timeline.h"

struct cc_tl *cc_core_test_tl(cc_core *c);
int cc_core_test_ws_room(cc_core *c, const char *room); /* bit0 会话列表订阅，bit1 打开会话的额外订阅 */

static int g_fail;
#define EXPECT(cond, what)                                  \
    do {                                                    \
        bool ok_ = (cond);                                  \
        printf("%s %s\n", ok_ ? "[ok]  " : "[FAIL]", what); \
        fflush(stdout);                                     \
        if (!ok_) g_fail++;                                 \
    } while (0)

#define MAXMSG 128
static char g_ids[MAXMSG][64];
static int g_nids;
static char g_room[64];
static cc_core *g_c;
static cc_auth *g_send;

typedef struct {
    uint32_t kind;
    cc_req req;
    int32_t code;
} evr;
static evr g_ev[4096];
static int g_nev;

static void pump(void) {
    const cc_event *v;
    size_t n = cc_events_poll(g_c, &v);
    for (size_t i = 0; i < n && g_nev < 4096; i++) {
        g_ev[g_nev].kind = v[i].kind;
        g_ev[g_nev].req = v[i].req;
        g_ev[g_nev].code = v[i].code;
        if (v[i].kind == CC_EV_FAILED) printf("        失败事件 req=%llu code=%d %s\n", (unsigned long long)v[i].req, v[i].code, v[i].message ? v[i].message : "");
        if (getenv("TL_PROBE_TRACE") && v[i].kind != CC_EV_DONE)
            printf("        事件 kind=%u code=%d %s\n", v[i].kind, v[i].code, v[i].message ? v[i].message : "");
        g_nev++;
    }
}

#define UNTIL(expr, ms)                                \
    do {                                               \
        uint64_t end_ = cc_now_ms() + (uint64_t)(ms);  \
        for (;;) {                                     \
            pump();                                    \
            if ((expr) || cc_now_ms() >= end_) break;  \
            cc_sleep_ms(5);                            \
        }                                              \
    } while (0)

static int find_req(cc_req r) {
    for (int i = 0; i < g_nev; i++)
        if (g_ev[i].req == r && (g_ev[i].kind == CC_EV_DONE || g_ev[i].kind == CC_EV_FAILED)) return i;
    return -1;
}

static bool done_ok(cc_req r) {
    if (!r) return false;
    UNTIL(find_req(r) >= 0, 15000);
    int i = find_req(r);
    return i >= 0 && g_ev[i].kind == CC_EV_DONE;
}

static int count_ev(uint32_t kind, int32_t code) {
    int n = 0;
    for (int i = 0; i < g_nev; i++)
        if (g_ev[i].kind == kind && (code < 0 || g_ev[i].code == code)) n++;
    return n;
}

static cc_tl_test_state st(void) {
    cc_tl_test_state s;
    memset(&s, 0, sizeof s);
    s.synced_seq = -2;
    cc_tl_test_state_get(cc_core_test_tl(g_c), g_room, &s);
    return s;
}

static int idx_of(const char *id) {
    for (int i = 0; i < g_nids; i++)
        if (strcmp(g_ids[i], id) == 0) return i;
    return -1;
}

/* 窗口概况：条数、首尾在发送序列里的下标、是否按发送顺序连续（不缺不乱）、缺口标记数 */
typedef struct {
    size_t count;
    int first, last;
    bool contiguous;
    int gaps;
    bool more_before, more_after;
    bool stale;
} winfo;

static winfo win(void) {
    winfo w;
    memset(&w, 0, sizeof w);
    w.first = w.last = -1;
    const cc_timeline_view *v = cc_timeline_acquire(g_c, g_room);
    if (!v) return w;
    w.contiguous = true;
    int prev = -1;
    for (size_t i = 0; i < v->count; i++) {
        if (v->items[i].flags & CC_TL_GAP_BEFORE) w.gaps++;
        int k = v->items[i].msg.id ? idx_of(v->items[i].msg.id) : -1;
        if (k < 0) continue; /* 建群等系统消息不在发送序列里：只统计本探针发的 */
        if (w.count == 0) w.first = k;
        w.count++;
        if (prev >= 0 && k != prev + 1) w.contiguous = false;
        prev = k;
    }
    w.last = prev;
    w.more_before = v->has_more_before;
    w.more_after = v->has_more_after;
    w.stale = (v->flags & CC_VIEW_STALE) != 0;
    cc_timeline_release(v);
    return w;
}

static void show(const char *tag) {
    winfo w = win();
    cc_tl_test_state s = st();
    printf("        %s：%zu 条 [%d..%d] 连续=%d 缺口=%d before=%d after=%d stale=%d mode=%d synced=%d seq=%lld\n", tag, w.count,
           w.first, w.last, w.contiguous, w.gaps, w.more_before, w.more_after, w.stale, s.mode, s.synced,
           (long long)s.synced_seq);
}

static bool post_json(const char *path, const char *json, char *id_out, size_t cap) {
    cc_api_req q;
    memset(&q, 0, sizeof q);
    q.method = "POST";
    q.path = path;
    q.json = json;
    cc_api_result r;
    int rc = cc_auth_call(g_send, &q, &r, 0);
    bool ok = rc == 0;
    if (ok && id_out) {
        /* 建群回 {room:{…}}，发消息回 {message:{…}} */
        const cj_val *obj = cj_obj_get(r.payload, "room") ? cj_obj_get(r.payload, "room")
                            : cj_obj_get(r.payload, "message") ? cj_obj_get(r.payload, "message")
                                                               : r.payload;
        const char *id = cj_get_str(cj_obj_get(obj, "id"));
        ok = id != NULL;
        if (id) snprintf(id_out, cap, "%s", id);
    }
    if (!ok) printf("        请求失败 %s：HTTP %ld %s\n", path, r.status, r.message);
    cc_api_result_free(&r);
    return ok;
}

static bool send_n(int n) {
    char path[128], body[128];
    snprintf(path, sizeof path, "/rooms/%s/messages", g_room);
    for (int i = 0; i < n; i++) {
        if (g_nids >= MAXMSG) return false;
        snprintf(body, sizeof body, "{\"content\":\"t081 p%03d\"}", g_nids + 1);
        if (!post_json(path, body, g_ids[g_nids], sizeof g_ids[g_nids])) return false;
        g_nids++;
        cc_sleep_ms(350); /* 服务端限速：每 10 秒最多 30 条 */
    }
    return true;
}

static void on_end(void *ctx, int reason, const char *msg) {
    (void)ctx;
    printf("        发送方会话结束 reason=%d %s\n", reason, msg ? msg : "");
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
    if (cc_path_mkdirs(argv[2]) != 0) {
        fprintf(stderr, "建数据目录失败\n");
        return 2;
    }

    cc_tl_test_limits(10, 0, 0, 0, 10);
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
    g_send = api ? cc_auth_create(api, "Mac", "macos", on_end, NULL) : NULL;
    if (!g_c || !g_send) {
        fprintf(stderr, "初始化失败：%s %s\n", cc_last_error(), err);
        return 2;
    }

    /* 一次性账号：核心注册并登录；同账号另一个设备会话做发送方 */
    uint8_t rnd[12];
    cc_random_bytes(rnd, sizeof rnd);
    char acc[64], pw[64];
    snprintf(acc, sizeof acc, "t081p%u", (unsigned)((rnd[0] << 16 | rnd[1] << 8 | rnd[2]) % 1000000));
    cc_hex_lower(rnd + 3, 8, pw);
    strcat(pw, "Aa1");
    printf("账号 %s\n", acc);
    EXPECT(done_ok(cc_auth_register(g_c, acc, pw, acc)), "核心注册并登录一次性账号");    cc_api_result r;
    EXPECT(cc_auth_do_login(g_send, acc, pw, NULL, &r) == 0, "发送方（同账号另一设备）登录");
    cc_api_result_free(&r);
    /* 建群至少要一个其他成员：再注册一个一次性账号只当群成员（密码同样随机、不打印） */
    cc_auth *mem = cc_auth_create(api, "Mac", "macos", on_end, NULL);
    char macc[64], mpw[64], mid[64] = "";
    snprintf(macc, sizeof macc, "%sm", acc);
    cc_random_bytes(rnd, sizeof rnd);
    cc_hex_lower(rnd, 8, mpw);
    strcat(mpw, "Aa1");
    bool mok = mem && cc_auth_do_register(mem, macc, mpw, NULL, NULL, &r) == 0;
    if (mok) { /* 注册不建会话（核心也是注册后再登录） */
        cc_api_result_free(&r);
        mok = cc_auth_do_login(mem, macc, mpw, NULL, &r) == 0;
    }
    if (mok) {
        char *tok = NULL;
        uint64_t sess = 0, gen = 0;
        if (cc_auth_token_snapshot(mem, &tok, &sess, &gen, mid) && tok) {
            memset(tok, 0, strlen(tok));
            free(tok);
        }
    }
    if (mem && !mok) printf("        注册失败：HTTP %ld %s\n", r.status, r.message);
    if (mem) cc_api_result_free(&r);
    memset(mpw, 0, sizeof mpw);
    EXPECT(mok && mid[0], "注册群成员账号");
    if (!mok || !mid[0]) {
        printf("准备失败，停止\n");
        return 1;
    }
    memset(pw, 0, sizeof pw);
    char body[256];
    snprintf(body, sizeof body, "{\"name\":\"t081 probe\",\"room_type\":\"group\",\"member_ids\":[\"%s\"]}", mid);
    EXPECT(post_json("/rooms", body, g_room, sizeof g_room), "建群");
    /* 之后由群成员发消息：服务端按发送设备排除实时推送，同账号的另一设备收不到自己这台发的 message */
    cc_auth *owner_dev = g_send;
    g_send = mem;
    /* 建群之后再连 WS（先连的连接是否订阅到新房间不在 T081 范围，见验收记录） */
    EXPECT(cc_ws_start(g_c) == 0, "核心启动 WS 会话");
    printf("        房间 %s\n", g_room);
    EXPECT(send_n(35), "发 35 条");

    /* 1. 打开：最新页 10 条，还有更早；WS 就绪后确认连续 */
    EXPECT(done_ok(cc_timeline_open(g_c, g_room)), "打开会话（最新页）");
    winfo w = win();
    show("打开后");
    EXPECT(w.count == 10 && w.first == 25 && w.last == 34 && w.contiguous && w.more_before, "最新页 p026..p035，还有更早");
    UNTIL(st().synced, 15000);
    show("WS 就绪后");
    EXPECT(st().synced && !win().stale, "WS 就绪后补拉确认连续，快照不再 STALE");
    EXPECT(st().synced_seq >= 35, "服务端消息带 room_seq，连续序号已记录");

    /* 2. 向前翻页到头 */
    for (int i = 0; i < 4 && win().more_before; i++) EXPECT(done_ok(cc_timeline_load_older(g_c, g_room)), "向前翻页");
    w = win();
    show("翻页到头");
    EXPECT(w.count == 35 && w.first == 0 && w.last == 34 && w.contiguous && !w.more_before && w.gaps == 0,
           "翻到最早：35 条连续，没有更早");

    /* 3. 实时消息：序号恰为 +1，并入、不标缺口、序号前进 */
    int64_t seq0 = st().synced_seq;
    int inc0 = count_ev(CC_EV_TIMELINE_INCOMING, -1);
    EXPECT(send_n(1), "发送方再发 1 条");
    int wse0 = count_ev(CC_EV_WS_EVENT, -1);
    int sub = cc_core_test_ws_room(g_c, g_room);
    printf("        WS 订阅来源：会话列表=%d 打开会话=%d\n", sub & 1, (sub >> 1) & 1);
    EXPECT(sub & 2, "打开的会话在 WS 额外订阅集合里（不依赖会话列表）");
    UNTIL(win().last == 35 || count_ev(CC_EV_WS_EVENT, -1) > wse0, 8000);
    UNTIL(win().last == 35, 500);
    w = win();
    show("实时后");
    if (count_ev(CC_EV_WS_EVENT, -1) == wse0 && w.last != 35) {
        /* 服务端只把房间消息推给发过 {"type":"join","room_id":…} 的连接（api/src/websocket/mod.rs send_to_room_snapshot）；
         * 打开的会话由额外订阅集合 join（T080 复核修复），推送仍没到达时如实记为失败 */
        EXPECT(false, "实时推送到达");
    } else {
        EXPECT(w.last == 35 && w.contiguous && w.gaps == 0 && count_ev(CC_EV_TIMELINE_INCOMING, -1) > inc0,
               "实时消息并入窗口末尾，推 INCOMING，无缺口");
        EXPECT(st().synced_seq == seq0 + 1, "实时消息 room_seq 连续：已同步序号 +1");
    }

    /* 4. 跳转：重新打开回到最新（窗口仍保留），跳到 p005 → 不在窗口时脱离；这里先关再开让窗口只剩最新页 */
    cc_timeline_close(g_c, g_room);
    EXPECT(done_ok(cc_timeline_open(g_c, g_room)), "关闭后重新打开");
    show("重新打开");
    int reset0 = count_ev(CC_EV_TIMELINE_RESET, CC_TL_RESET_JUMP);
    EXPECT(done_ok(cc_timeline_jump(g_c, g_room, g_ids[4])), "跳转到 p005（around_id）");
    w = win();
    show("跳转后");
    if (w.count && w.first > 4) {
        EXPECT(false, "跳转结果应包含 p005");
    } else {
        EXPECT(w.contiguous && w.first <= 4 && w.last >= 4, "窗口包含 p005 且连续");
    }
    if (st().mode == 1) {
        EXPECT(count_ev(CC_EV_TIMELINE_RESET, CC_TL_RESET_JUMP) > reset0 && w.more_after, "脱离最新：RESET(JUMP)，还有更新");
        for (int i = 0; i < 8 && st().mode == 1; i++) EXPECT(done_ok(cc_timeline_load_newer(g_c, g_room)), "向后翻页");
        w = win();
        show("向后翻到最新");
        EXPECT(st().mode == 0 && w.last == 35 && w.contiguous && !w.more_after, "向后翻页接回最新（LATEST），窗口连续");
    } else {
        printf("        跳转结果与窗口重叠，没有脱离最新（缓存窗口含 p005）\n");
        EXPECT(w.last == 35, "仍贴着最新");
    }

    /* 5. 关闭期间离线消息：重新打开从缓存游标补拉（/messages/sync） */
    cc_timeline_close(g_c, g_room);
    EXPECT(send_n(25), "关闭期间发送方发 25 条（超过一页）");
    EXPECT(done_ok(cc_timeline_open(g_c, g_room)), "重新打开（缓存 + 补拉）");
    w = win();
    show("补拉后");
    EXPECT(w.last == 60 && w.contiguous && w.gaps == 0 && w.count >= 35, "补拉补齐 25 条，窗口从缓存连续到 p061");
    EXPECT(!cc_tl_test_sync_unsupported(cc_core_test_tl(g_c)), "服务端支持 /messages/sync（没有回落 since_id）");
    EXPECT(st().synced_seq >= seq0 + 26, "补拉后已同步序号推进");

    /* 6. 补拉超页：上限改成 2 页（sync 页 10 条），离线 30 条 → 只保留最新一页 */
    cc_tl_test_limits(0, 0, 2, 0, 0);
    cc_timeline_close(g_c, g_room);
    EXPECT(send_n(30), "关闭期间再发 30 条（超过 2 页补拉上限）");
    int reload0 = count_ev(CC_EV_TIMELINE_RESET, CC_TL_RESET_RELOAD);
    EXPECT(done_ok(cc_timeline_open(g_c, g_room)), "重新打开（补拉超页）");
    w = win();
    show("超页后");
    EXPECT(count_ev(CC_EV_TIMELINE_RESET, CC_TL_RESET_RELOAD) > reload0, "超页：RESET(RELOAD)");
    EXPECT(w.count == 10 && w.last == 90 && w.contiguous && w.more_before && w.gaps == 0, "只保留最新一页 p082..p091");
    EXPECT(done_ok(cc_timeline_load_older(g_c, g_room)), "超页后向前翻页");
    w = win();
    EXPECT(w.count == 20 && w.first == 71 && w.contiguous, "向前翻页接上（服务端 before_id）");

    cc_timeline_close(g_c, g_room);
    EXPECT(done_ok(cc_auth_logout(g_c)), "核心退出登录");
    cc_core_destroy(g_c);
    cc_auth_destroy(owner_dev);
    cc_auth_destroy(mem);
    cc_api_destroy(api);
    cc_net_destroy(n);
    cc_tl_test_reset_limits();
    printf("%s：%d 项失败\n", g_fail ? "未通过" : "全部通过", g_fail);
    return g_fail ? 1 : 0;
}
