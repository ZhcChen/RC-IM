/* 输入状态（022 D14）：上报状态机（节流、false 时机、隐私开关）与显示表（过期、本人过滤、续期、上限）。
 * 用调用方传入的假时钟驱动，不起定时线程，不等真实时间。 */
#include <stdio.h>
#include <string.h>

#include "../src/typing.h"
#include "test.h"

typedef struct {
    char sent[32][80]; /* "room:T" / "room:F" */
    int n;
    int changed;
    char self[64];
} rec;

static void h_send(void *ctx, const char *room, bool on) {
    rec *r = ctx;
    if (r->n < 32) snprintf(r->sent[r->n++], sizeof r->sent[0], "%s:%c", room, on ? 'T' : 'F');
}
static void h_changed(void *ctx) { ((rec *)ctx)->changed++; }
static void h_self(void *ctx, char *uid, size_t cap) { snprintf(uid, cap, "%s", ((rec *)ctx)->self); }

static cc_typing *mk(rec *r) {
    memset(r, 0, sizeof *r);
    snprintf(r->self, sizeof r->self, "me");
    cc_typing_host h = { r, h_send, h_changed, h_self };
    cc_typing *t = cc_typing_new(&h, false);
    CHECK(t != NULL);
    return t;
}

static char g_msg[200];
static const char *ev(const char *room, const char *user, bool on, int ttl) {
    if (ttl >= 0)
        snprintf(g_msg, sizeof g_msg,
                 "{\"type\":\"typing_update\",\"room_id\":\"%s\",\"user_id\":\"%s\",\"is_typing\":%s,\"expires_in_ms\":%d}", room,
                 user, on ? "true" : "false", ttl);
    else
        snprintf(g_msg, sizeof g_msg, "{\"type\":\"typing_update\",\"room_id\":\"%s\",\"user_id\":\"%s\",\"is_typing\":%s}", room,
                 user, on ? "true" : "false");
    return g_msg;
}

static bool on_ev(cc_typing *t, const char *m, uint64_t now) { return cc_typing_on_event(t, m, strlen(m), now); }

/* 3 s 节流、5 s 空闲、清空、发送、切会话、纯空白 */
void test_typing_output(void) {
    rec r;
    cc_typing *t = mk(&r);
    if (!t) return;
    cc_typing_input(t, "r1", true, 1000);
    CHECK_INT(r.n, 1);
    CHECK_STR(r.sent[0], "r1:T");
    cc_typing_input(t, "r1", true, 2000); /* 节流内：不重发 */
    cc_typing_input(t, "r1", true, 3999);
    CHECK_INT(r.n, 1);
    cc_typing_input(t, "r1", true, 4000); /* 满 3 s：重发 */
    CHECK_INT(r.n, 2);
    CHECK_STR(r.sent[1], "r1:T");
    /* 空闲：最后一次输入（4000）后 5 s */
    CHECK(!cc_typing_tick(t, 8999));
    CHECK_INT(r.n, 2);
    cc_typing_tick(t, 9000);
    CHECK_INT(r.n, 3);
    CHECK_STR(r.sent[2], "r1:F");
    cc_typing_tick(t, 20000); /* 已收尾：不再发 */
    CHECK_INT(r.n, 3);
    /* 清空（has_text=false）发 false；纯空白同；没宣告过的什么都不发 */
    cc_typing_input(t, "r1", false, 21000);
    CHECK_INT(r.n, 3);
    cc_typing_input(t, "r1", true, 22000);
    cc_typing_input(t, "r1", false, 22100);
    CHECK_INT(r.n, 5);
    CHECK_STR(r.sent[4], "r1:F");
    /* 发送 / 离开：stop(NULL)；stop(room) 只收尾活动会话 */
    cc_typing_input(t, "r1", true, 30000);
    cc_typing_stop(t, "r2");
    CHECK_INT(r.n, 6);
    cc_typing_stop(t, "r1");
    CHECK_INT(r.n, 7);
    CHECK_STR(r.sent[6], "r1:F");
    cc_typing_input(t, "r1", true, 31000);
    cc_typing_stop(t, NULL);
    CHECK_INT(r.n, 9);
    CHECK_STR(r.sent[8], "r1:F");
    cc_typing_stop(t, NULL);
    CHECK_INT(r.n, 9);
    /* 切会话：先给旧会话发 false，再给新会话发 true；房间 ID 不区分大小写 */
    cc_typing_input(t, "RA", true, 40000);
    cc_typing_input(t, "ra", true, 40500);
    CHECK_INT(r.n, 10);
    cc_typing_input(t, "rb", true, 41000);
    CHECK_INT(r.n, 12);
    CHECK_STR(r.sent[10], "ra:F");
    CHECK_STR(r.sent[11], "rb:T");
    char act[64];
    cc_typing_test_active_room(t, act, sizeof act);
    CHECK_STR(act, "rb");
    /* 重连：活动会话补发 false，之后重新输入照常发 true（不受节流限制） */
    cc_typing_reconnected(t);
    CHECK_INT(r.n, 13);
    CHECK_STR(r.sent[12], "rb:F");
    cc_typing_input(t, "rb", true, 41100);
    CHECK_INT(r.n, 14);
    CHECK_STR(r.sent[13], "rb:T");
    /* 会话结束：丢弃状态、不发 */
    cc_typing_reset(t);
    CHECK_INT(r.n, 14);
    cc_typing_test_active_room(t, act, sizeof act);
    CHECK_STR(act, "");
    /* 无效房间 ID 忽略 */
    cc_typing_input(t, "", true, 50000);
    cc_typing_input(t, NULL, true, 50000);
    CHECK_INT(r.n, 14);
    cc_typing_free(t);
}

/* 隐私开关：关闭不发 true；输入途中关闭补发一次 false；再开恢复 */
void test_typing_privacy(void) {
    rec r;
    cc_typing *t = mk(&r);
    if (!t) return;
    cc_typing_set_enabled(t, false);
    cc_typing_input(t, "r1", true, 1000);
    cc_typing_input(t, "r1", true, 9000);
    CHECK_INT(r.n, 0);
    cc_typing_set_enabled(t, true);
    cc_typing_input(t, "r1", true, 10000);
    CHECK_INT(r.n, 1);
    cc_typing_set_enabled(t, false); /* 途中关闭 */
    CHECK_INT(r.n, 2);
    CHECK_STR(r.sent[1], "r1:F");
    cc_typing_input(t, "r1", true, 10500);
    cc_typing_tick(t, 99999);
    cc_typing_set_enabled(t, false); /* 重复关闭：没有活动，不重复发 */
    CHECK_INT(r.n, 2);
    cc_typing_free(t);
}

/* 显示：过期、续期、false 立即移除、本人过滤、缺省与上限、先后顺序、大小写 */
void test_typing_display(void) {
    rec r;
    cc_typing *t = mk(&r);
    if (!t) return;
    char ids[4][CC_TYPING_ID_MAX];
    CHECK(on_ev(t, ev("R1", "U2", true, 6000), 1000));
    CHECK_INT(r.changed, 1);
    CHECK(cc_typing_active(t, "r1", 1000));
    CHECK(!cc_typing_active(t, "r2", 1000));
    CHECK_INT((int)cc_typing_users(t, "r1", 1000, ids, 4), 1);
    CHECK_STR(ids[0], "u2");
    /* 续期不算变化、不改先后；第二个人排在后面 */
    CHECK(!on_ev(t, ev("r1", "u2", true, 6000), 3000));
    CHECK(on_ev(t, ev("r1", "u3", true, 6000), 3500));
    CHECK_INT((int)cc_typing_users(t, "r1", 3500, ids, 4), 2);
    CHECK_STR(ids[0], "u2");
    CHECK_STR(ids[1], "u3");
    /* u2 续期到 9000，u3 到 9500：8999 时都在，9000 起 u2 过期（未 tick 时查询也按时间判断） */
    CHECK_INT((int)cc_typing_users(t, "r1", 8999, ids, 4), 2);
    CHECK_INT((int)cc_typing_users(t, "r1", 9000, ids, 4), 1);
    CHECK_STR(ids[0], "u3");
    int before = r.changed;
    CHECK(cc_typing_tick(t, 9000)); /* 清掉 u2 */
    CHECK(!cc_typing_tick(t, 9100));
    CHECK(cc_typing_tick(t, 9500)); /* 清掉 u3 */
    CHECK(!cc_typing_active(t, "r1", 9500));
    (void)before;
    /* false 立即移除 */
    CHECK(on_ev(t, ev("r1", "u4", true, 6000), 10000));
    CHECK(on_ev(t, ev("r1", "u4", false, 0), 10100));
    CHECK(!cc_typing_active(t, "r1", 10100));
    CHECK(!on_ev(t, ev("r1", "u4", false, 0), 10200)); /* 重复 false：无变化 */
    /* 本人忽略（不区分大小写） */
    CHECK(!on_ev(t, ev("r1", "ME", true, 6000), 11000));
    CHECK(!cc_typing_active(t, "r1", 11000));
    /* 缺省 6 s、≤ 0 按缺省、超大值钳到 15 s */
    CHECK(on_ev(t, ev("r5", "u5", true, -1), 20000));
    CHECK(cc_typing_active(t, "r5", 25999));
    CHECK(!cc_typing_active(t, "r5", 26000));
    CHECK(on_ev(t, ev("r6", "u5", true, 0), 20000));
    CHECK(!cc_typing_active(t, "r6", 26000));
    CHECK(on_ev(t, ev("r7", "u5", true, 600000), 20000));
    CHECK(cc_typing_active(t, "r7", 34999));
    CHECK(!cc_typing_active(t, "r7", 35000));
    /* 房间互不影响 */
    CHECK(on_ev(t, ev("ra", "u6", true, 6000), 40000));
    CHECK(!cc_typing_active(t, "rb", 40000));
    /* 非法输入：缺字段、类型错、空 ID、非 JSON */
    CHECK(!on_ev(t, "{\"type\":\"typing_update\",\"room_id\":\"r1\"}", 50000));
    CHECK(!on_ev(t, "{\"room_id\":\"r1\",\"user_id\":\"u1\",\"is_typing\":\"yes\"}", 50000));
    CHECK(!on_ev(t, "{\"room_id\":\"\",\"user_id\":\"u1\",\"is_typing\":true}", 50000));
    CHECK(!on_ev(t, "not json", 50000));
    /* 重连：他人的输入状态全部作废并通知 */
    CHECK(cc_typing_active(t, "ra", 40100));
    int c0 = r.changed;
    cc_typing_reconnected(t);
    CHECK(r.changed > c0);
    CHECK(!cc_typing_active(t, "ra", 40100));
    /* 会话结束同 */
    CHECK(on_ev(t, ev("rc", "u7", true, 6000), 60000));
    c0 = r.changed;
    cc_typing_reset(t);
    CHECK(r.changed > c0);
    CHECK(!cc_typing_active(t, "rc", 60000));
    cc_typing_free(t);
}

/* 容量上限：超出时丢最早到期的，不越界 */
void test_typing_capacity(void) {
    rec r;
    cc_typing *t = mk(&r);
    if (!t) return;
    char user[32];
    for (int i = 0; i < CC_TYPING_MAX_ENTRIES + 20; i++) {
        snprintf(user, sizeof user, "u%d", i + 100);
        CHECK(on_ev(t, ev("rr", user, true, 6000), 1000 + (uint64_t)i));
    }
    CHECK_INT((int)cc_typing_users(t, "rr", 2000, NULL, 0), CC_TYPING_MAX_ENTRIES);
    CHECK(!cc_typing_active(t, "none", 2000));
    cc_typing_free(t);
}
