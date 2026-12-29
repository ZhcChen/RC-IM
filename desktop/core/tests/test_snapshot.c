/* 视图快照（022 T079）：装配、发布与代号、条件发布、重置、时间线槽淘汰、引用计数回收、多读多写压力、
 * 从账号本地数据装配、经核心公开接口（登录后加载、退出撤下、销毁后释放）。
 * 测试目录在可执行文件旁的 snap-test/，每个用例开始前清空。 */
#include <stdint.h>
#include <stdlib.h>

#include "../include/chatly_core.h"
#include "../src/chat_sync.h"
#include "../src/db.h"
#include "../src/fileio.h"
#include "../src/snapshot.h"
#include "../src/thread.h"
#include "test.h"

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

static char g_dir[1024];

static const char *fresh(void) {
    snprintf(g_dir, sizeof g_dir, "%s" SEP ".." SEP "snap-test", t_fixtures_dir);
    cc_path_remove_tree(g_dir);
    CHECK_INT(cc_path_mkdirs(g_dir), 0);
    return g_dir;
}

static char *chat_json(char *buf, size_t cap, const char *room, const char *name, int unread, bool muted, bool marked) {
    snprintf(buf, cap,
             "{\"room_id\":\"%s\",\"room_type\":\"group\",\"name\":\"%s\",\"unread_count\":%d,\"is_muted\":%s,"
             "\"marked_unread\":%s,\"last_message\":{\"id\":\"m-%s\",\"content\":\"hola\",\"message_type\":\"text\","
             "\"created_at\":\"2026-12-06T10:00:00Z\",\"sender_id\":\"u1\"}}",
             room, name, unread, muted ? "true" : "false", marked ? "true" : "false", room);
    return buf;
}

static char *msg_json(char *buf, size_t cap, const char *room, const char *id, int sec) {
    snprintf(buf, cap,
             "{\"id\":\"%s\",\"room_id\":\"%s\",\"sender_id\":\"u1\",\"content\":\"t%d\",\"message_type\":\"text\","
             "\"created_at\":\"2026-12-06T10:00:%02d.000000+00:00\"}",
             id, room, sec, sec % 60);
    return buf;
}

/* ---------------------------------------------------------------- 装配 */

void test_snap_build_chats(void) {
    long live0 = cc_snap_test_live();
    char j1[512], j2[512], j3[512];
    chat_json(j1, sizeof j1, "r1", "Uno", 3, false, false);
    chat_json(j2, sizeof j2, "r2", "Dos", 5, true, false);
    chat_json(j3, sizeof j3, "r3", "Tres", 0, false, true);
    /* 草稿：前导空行 + 首行带空白；超长多字节草稿截断到 160 字节内且不截断字符 */
    char longd[1024] = "";
    for (int i = 0; i < 100; i++) strcat(longd, "\xe4\xbd\xa0"); /* “你” × 100 = 300 字节 */
    cc_snap_chat_in in[6] = {
        {j1, 10, 0, "\n  \n  hola mundo  \nsegunda"},
        {"{not json", 11, 0, NULL},
        {j2, 12, CC_CHAT_ROW_ARCHIVED | CC_CHAT_ROW_DRAFT, "   "}, /* 只有空白：没有草稿，DRAFT 位被纠正 */
        {"{\"name\":\"no room id\"}", 13, 0, NULL},
        {j3, 14, 0, longd},
        {NULL, 15, 0, NULL},
    };
    cc_snap_chats_meta meta = {CC_VIEW_SRC_SERVER, CC_VIEW_LOADING, -3, 1234, "[{\"id\":\"f1\"}]"};
    cc_chat_list_view *v = NULL;
    CHECK_INT(cc_snap_chats_build(in, 6, &meta, &v), 0);
    CHECK(v != NULL);
    if (!v) return;
    CHECK_INT(cc_snap_test_live(), live0 + 1);
    CHECK_INT(v->count, 3);
    CHECK_INT(v->skipped, 3);
    CHECK_INT(v->generation, 0); /* 未发布 */
    CHECK_INT(v->source, CC_VIEW_SRC_SERVER);
    CHECK_INT(v->flags, CC_VIEW_LOADING);
    CHECK_INT(v->error, -3);
    CHECK_INT(v->validated_at_ms, 1234);
    CHECK_STR(v->folders_json, "[{\"id\":\"f1\"}]");
    CHECK_INT(v->unread_total, 3);
    CHECK_INT(v->unread_unmuted, 3);
    CHECK_INT(v->unread_chats, 2);
    CHECK_STR(v->rows[0].chat.room_id, "r1");
    CHECK_STR(v->rows[0].chat.display_name, "Uno");
    CHECK(v->rows[0].chat.last_message != NULL);
    CHECK_INT(v->rows[0].pos, 10);
    CHECK_STR(v->rows[0].draft, "hola mundo");
    CHECK_INT(v->rows[0].flags, CC_CHAT_ROW_DRAFT);
    CHECK_STR(v->rows[1].chat.room_id, "r2");
    CHECK(v->rows[1].draft == NULL);
    CHECK_INT(v->rows[1].flags, CC_CHAT_ROW_ARCHIVED);
    CHECK_INT(v->rows[2].pos, 14);
    CHECK(v->rows[2].draft != NULL);
    if (v->rows[2].draft) CHECK_INT(strlen(v->rows[2].draft), 159); /* 53 个三字节字符 */
    cc_chat_list_release(v);
    CHECK_INT(cc_snap_test_live(), live0);

    /* 空列表、参数错误 */
    CHECK_INT(cc_snap_chats_build(NULL, 0, NULL, &v), 0);
    CHECK(v && v->count == 0 && v->rows == NULL && v->folders_json == NULL);
    cc_chat_list_release(v);
    CHECK_INT(cc_snap_chats_build(NULL, 2, NULL, &v), CC_ERR_INVALID);
    CHECK(v == NULL);
    CHECK_INT(cc_snap_chats_build(in, 1, NULL, NULL), CC_ERR_INVALID);
    cc_chat_list_release(NULL);
    CHECK_INT(cc_snap_test_live(), live0);
}

void test_snap_build_timeline(void) {
    long live0 = cc_snap_test_live();
    char a[512], b[512], p[512];
    msg_json(a, sizeof a, "r1", "m1", 1);
    msg_json(b, sizeof b, "r1", "m2", 2);
    msg_json(p, sizeof p, "r1", "local-0001", 3);
    cc_snap_msg_in in[4] = {
        {a, 1000, CC_DELIVERY_SENT, NULL, 0},
        {"[]", 1500, CC_DELIVERY_SENT, NULL, 0},
        {b, 2000, CC_DELIVERY_SENT, "local-old", CC_TL_GAP_BEFORE | CC_TL_ANCHOR},
        {p, 3000, CC_DELIVERY_FAILED, "local-0001", 0},
    };
    cc_snap_timeline_meta meta;
    memset(&meta, 0, sizeof meta);
    meta.source = CC_VIEW_SRC_CACHE;
    meta.flags = CC_VIEW_LOADING_OLDER;
    meta.has_more_before = true;
    meta.has_more_after = true;
    meta.anchor_id = "m2";
    meta.validated_at_ms = 77;
    cc_timeline_view *v = NULL;
    CHECK_INT(cc_snap_timeline_build("r1", in, 4, &meta, &v), 0);
    CHECK(v != NULL);
    if (!v) return;
    CHECK_STR(v->room_id, "r1");
    CHECK_INT(v->count, 3);
    CHECK_INT(v->skipped, 1);
    CHECK_INT(v->pending, 1);
    CHECK(v->has_more_before && v->has_more_after);
    CHECK_STR(v->anchor_id, "m2");
    CHECK_INT(v->validated_at_ms, 77);
    CHECK_INT(v->flags, CC_VIEW_LOADING_OLDER);
    CHECK_STR(v->items[0].msg.id, "m1");
    CHECK_STR(v->items[0].msg.content, "t1");
    CHECK(v->items[0].local_id == NULL);
    CHECK_INT(v->items[1].flags, CC_TL_GAP_BEFORE | CC_TL_ANCHOR);
    CHECK_STR(v->items[1].local_id, "local-old");
    CHECK_INT(v->items[2].delivery, CC_DELIVERY_FAILED);
    CHECK_INT(v->items[2].sort_us, 3000);
    CHECK_STR(v->items[2].local_id, "local-0001");
    cc_timeline_release(v);
    CHECK_INT(cc_snap_test_live(), live0);

    char big[CC_DB_ID_MAX + 2];
    memset(big, 'x', sizeof big - 1);
    big[sizeof big - 1] = 0;
    CHECK_INT(cc_snap_timeline_build(big, NULL, 0, NULL, &v), CC_ERR_INVALID);
    CHECK_INT(cc_snap_timeline_build("", NULL, 0, NULL, &v), CC_ERR_INVALID);
    CHECK_INT(cc_snap_timeline_build(NULL, NULL, 0, NULL, &v), CC_ERR_INVALID);
    CHECK(v == NULL);
    CHECK_INT(cc_snap_test_live(), live0);
}

/* ---------------------------------------------------------------- 发布、代号、引用 */

static int g_notifies;
static void count_notify(void *u) {
    (void)u;
#if defined(__GNUC__) || defined(__clang__)
    __atomic_add_fetch(&g_notifies, 1, __ATOMIC_RELAXED);
#else
    g_notifies++;
#endif
}

static cc_chat_list_view *mk_chats(int n, int marker) {
    cc_snap_chat_in in[8];
    memset(in, 0, sizeof in); /* 未用的字段（last_delivery、pending_json…）须置零 */
    char js[8][256];
    for (int i = 0; i < n && i < 8; i++) {
        char room[16];
        snprintf(room, sizeof room, "r%d", i);
        snprintf(js[i], sizeof js[i], "{\"room_id\":\"%s\",\"unread_count\":%d}", room, marker);
        in[i].json = js[i];
        in[i].pos = i;
        in[i].flags = 0;
        in[i].draft = NULL;
    }
    cc_chat_list_view *v = NULL;
    CHECK_INT(cc_snap_chats_build(in, (size_t)n, NULL, &v), 0);
    return v;
}

static cc_timeline_view *mk_tl(const char *room, int n, int marker) {
    cc_snap_msg_in in[8];
    char js[8][256];
    for (int i = 0; i < n && i < 8; i++) {
        snprintf(js[i], sizeof js[i], "{\"id\":\"m%d\",\"room_id\":\"%s\",\"sender_id\":\"u1\",\"content\":\"%d\"}", i,
                 room, marker);
        in[i].json = js[i];
        in[i].sort_us = marker;
        in[i].delivery = CC_DELIVERY_SENT;
        in[i].local_id = NULL;
        in[i].flags = 0;
    }
    cc_timeline_view *v = NULL;
    CHECK_INT(cc_snap_timeline_build(room, in, (size_t)n, NULL, &v), 0);
    return v;
}

void test_snap_publish_generation(void) {
    long live0 = cc_snap_test_live();
    g_notifies = 0;
    cc_snap_hub *h = cc_snap_hub_new(count_notify, NULL);
    CHECK(h != NULL);
    if (!h) return;
    CHECK_INT(cc_snap_hub_gen(h), 0);
    CHECK_INT(cc_snap_chats_gen(h), 0);
    CHECK(cc_snap_chats_acquire(h) == NULL);

    uint64_t g1 = cc_snap_chats_publish(h, mk_chats(2, 1), CC_SNAP_ANY);
    CHECK_INT(g1, 1);
    CHECK_INT(cc_snap_chats_gen(h), 1);
    const cc_chat_list_view *held = cc_snap_chats_acquire(h);
    CHECK(held && held->generation == 1 && held->count == 2);

    /* 替换后旧快照仍被读方持有：内容不变，release 后才回收 */
    uint64_t g2 = cc_snap_chats_publish(h, mk_chats(3, 2), CC_SNAP_ANY);
    CHECK_INT(g2, 2);
    CHECK_INT(cc_snap_test_live(), live0 + 2);
    CHECK(held && held->count == 2 && held->rows[1].chat.unread_count == 1);
    cc_chat_list_release(held);
    CHECK_INT(cc_snap_test_live(), live0 + 1);

    /* 条件发布：base 之后该槽有更新的发布 → 作废 */
    uint64_t base = cc_snap_hub_gen(h);
    CHECK_INT(base, 2);
    uint64_t g3 = cc_snap_chats_publish(h, mk_chats(1, 3), base);
    CHECK_INT(g3, 3);
    CHECK_INT(cc_snap_chats_publish(h, mk_chats(1, 4), base), 0); /* 慢装配：base 2 < 当前 3 */
    CHECK_INT(cc_snap_chats_gen(h), 3);
    CHECK_INT(cc_snap_test_live(), live0 + 1);                       /* 作废的已回收 */
    /* 别的槽（时间线）发布不影响会话列表的条件发布 */
    base = cc_snap_hub_gen(h);
    CHECK_INT(cc_snap_timeline_publish(h, mk_tl("a", 1, 1), CC_SNAP_ANY), 4);
    CHECK_INT(cc_snap_chats_publish(h, mk_chats(1, 5), base), 5);
    CHECK_INT(cc_snap_timeline_gen(h, "a"), 4);
    CHECK_INT(cc_snap_timeline_gen(h, "b"), 0);

    /* 重置：全部撤下，代号递增，更早 base 的发布作废；读方持有的照常有效 */
    const cc_timeline_view *tl = cc_snap_timeline_acquire(h, "a");
    CHECK(tl && tl->generation == 4 && strcmp(tl->room_id, "a") == 0);
    base = cc_snap_hub_gen(h);
    cc_snap_hub_reset(h);
    CHECK_INT(cc_snap_hub_gen(h), 6);
    CHECK_INT(cc_snap_chats_gen(h), 0);
    CHECK(cc_snap_chats_acquire(h) == NULL);
    CHECK(cc_snap_timeline_acquire(h, "a") == NULL);
    CHECK_INT(cc_snap_timeline_gen(h, "a"), 0);
    CHECK_INT(cc_snap_chats_publish(h, mk_chats(1, 6), base), 0);
    CHECK_INT(cc_snap_timeline_publish(h, mk_tl("a", 1, 6), base), 0);
    CHECK(tl && tl->count == 1 && strcmp(tl->items[0].msg.content, "1") == 0);
    CHECK_INT(cc_snap_test_live(), live0 + 1);
    cc_timeline_release(tl);
    CHECK_INT(cc_snap_test_live(), live0);
    /* 重置之后取的 base 可以发布 */
    CHECK_INT(cc_snap_chats_publish(h, mk_chats(1, 7), cc_snap_hub_gen(h)), 7);

    /* 时间线槽：满 16 个后淘汰最久没用的；取用算“用过” */
    for (int i = 0; i < CC_SNAP_TIMELINES; i++) {
        char room[16];
        snprintf(room, sizeof room, "t%d", i);
        CHECK(cc_snap_timeline_publish(h, mk_tl(room, 1, i), CC_SNAP_ANY) != 0);
    }
    const cc_timeline_view *t0 = cc_snap_timeline_acquire(h, "t0"); /* t0 变成最近用过，t1 最久 */
    CHECK(t0 != NULL);
    cc_timeline_release(t0);
    CHECK(cc_snap_timeline_publish(h, mk_tl("t16", 1, 16), CC_SNAP_ANY) != 0);
    CHECK(cc_snap_timeline_gen(h, "t0") != 0);
    CHECK_INT(cc_snap_timeline_gen(h, "t1"), 0);
    CHECK(cc_snap_timeline_gen(h, "t16") != 0);
    CHECK_INT(cc_snap_test_live(), live0 + 1 + CC_SNAP_TIMELINES);
    /* 同一会话再发布：替换原槽，不占新槽 */
    uint64_t gt = cc_snap_timeline_publish(h, mk_tl("t5", 2, 50), CC_SNAP_ANY);
    CHECK_INT(cc_snap_timeline_gen(h, "t5"), gt);
    CHECK_INT(cc_snap_test_live(), live0 + 1 + CC_SNAP_TIMELINES);
    /* 关闭：撤下并递增全局代号 */
    uint64_t before = cc_snap_hub_gen(h);
    cc_snap_timeline_drop(h, "t5");
    CHECK_INT(cc_snap_hub_gen(h), before + 1);
    CHECK_INT(cc_snap_timeline_gen(h, "t5"), 0);
    /* 没有槽的会话：也记下关闭代号（T081 复核：关闭前已开始的装配晚到时作废），全局代号同样递增 */
    cc_snap_timeline_drop(h, "nope");
    CHECK_INT(cc_snap_hub_gen(h), before + 2);
    CHECK_INT(cc_snap_timeline_publish(h, mk_tl("nope", 1, 1), before + 1), 0);
    CHECK_INT(cc_snap_test_live(), live0 + CC_SNAP_TIMELINES);
    CHECK(g_notifies > 0);

    /* hub 释放后，读方持有的快照照常有效 */
    const cc_chat_list_view *last = cc_snap_chats_acquire(h);
    cc_snap_hub_free(h);
    CHECK_INT(cc_snap_test_live(), live0 + 1);
    CHECK(last && last->count == 1 && last->rows[0].chat.unread_count == 7);
    cc_chat_list_release(last);
    CHECK_INT(cc_snap_test_live(), live0);
    /* NULL hub */
    CHECK_INT(cc_snap_chats_publish(NULL, mk_chats(1, 1), CC_SNAP_ANY), 0);
    CHECK_INT(cc_snap_test_live(), live0);
}

/* ---------------------------------------------------------------- 压力：多读线程 + 多写线程频繁发布 */

enum { ST_READERS = 4, ST_PUBLISHES = 4000 };

typedef struct {
    cc_snap_hub *h;
    int id;
    int errors;
    long reads;
    volatile int *done; /* 原子读写 */
} st_arg;

static int done_get(volatile int *p) {
#if defined(__GNUC__) || defined(__clang__)
    return __atomic_load_n(p, __ATOMIC_ACQUIRE);
#else
    return *p;
#endif
}

/* 写入方 0：会话列表，每个快照 1–8 行，所有行的 unread_count = 行数 + 1000 * 轮次（读方据此核对完整性） */
static void st_writer_chats(void *p) {
    st_arg *a = (st_arg *)p;
    for (int i = 1; i <= ST_PUBLISHES; i++) {
        int n = 1 + i % 8;
        cc_snap_chat_in in[8];
        memset(in, 0, sizeof in);
        char js[8][128];
        for (int k = 0; k < n; k++) {
            snprintf(js[k], sizeof js[k], "{\"room_id\":\"r%d\",\"unread_count\":%d}", k, n + 1000 * (i % 1000));
            in[k].json = js[k];
            in[k].pos = k;
            in[k].flags = 0;
            in[k].draft = NULL;
        }
        cc_chat_list_view *v = NULL;
        if (cc_snap_chats_build(in, (size_t)n, NULL, &v) != 0) {
            a->errors++;
            continue;
        }
        /* 一半走条件发布（可能被另一个写入方抢先而作废），一半无条件 */
        uint64_t base = i % 2 ? cc_snap_hub_gen(a->h) : CC_SNAP_ANY;
        cc_snap_chats_publish(a->h, v, base);
    }
}

/* 写入方 1、2：时间线，房间 w<id>-<i % 20>（超过 16 个槽，持续淘汰）；写入方 2 偶尔重置 hub（模拟退出登录） */
static void st_writer_tl(void *p) {
    st_arg *a = (st_arg *)p;
    for (int i = 1; i <= ST_PUBLISHES; i++) {
        char room[32];
        snprintf(room, sizeof room, "w%d-%d", a->id, i % 20);
        int n = 1 + i % 5;
        cc_snap_msg_in in[5];
        char js[5][160];
        for (int k = 0; k < n; k++) {
            snprintf(js[k], sizeof js[k], "{\"id\":\"m%d\",\"room_id\":\"%s\",\"sender_id\":\"u\",\"content\":\"%d\"}", k,
                     room, n);
            in[k].json = js[k];
            in[k].sort_us = k;
            in[k].delivery = k == n - 1 ? CC_DELIVERY_SENDING : CC_DELIVERY_SENT;
            in[k].local_id = NULL;
            in[k].flags = 0;
        }
        cc_timeline_view *v = NULL;
        if (cc_snap_timeline_build(room, in, (size_t)n, NULL, &v) != 0) {
            a->errors++;
            continue;
        }
        cc_snap_timeline_publish(a->h, v, i % 3 ? CC_SNAP_ANY : cc_snap_hub_gen(a->h));
        if (a->id == 2 && i % 97 == 0) cc_snap_hub_reset(a->h);
        if (a->id == 1 && i % 13 == 0) cc_snap_timeline_drop(a->h, room);
    }
}

static bool check_chats(const cc_chat_list_view *v) {
    if (v->count < 1 || v->count > 8 || v->skipped != 0 || v->generation == 0) return false;
    int32_t want = v->rows[0].chat.unread_count;
    if (want % 1000 != (int32_t)v->count) return false;
    for (size_t k = 0; k < v->count; k++) {
        char room[16];
        snprintf(room, sizeof room, "r%zu", k);
        if (v->rows[k].chat.unread_count != want || strcmp(v->rows[k].chat.room_id, room) != 0) return false;
    }
    return v->unread_total == (int64_t)want * (int64_t)v->count;
}

static bool check_tl(const cc_timeline_view *v, const char *room) {
    if (v->count < 1 || v->count > 5 || v->generation == 0 || strcmp(v->room_id, room) != 0 || v->pending != 1)
        return false;
    char want[8];
    snprintf(want, sizeof want, "%zu", v->count);
    for (size_t k = 0; k < v->count; k++)
        if (strcmp(v->items[k].msg.content, want) != 0 || strcmp(v->items[k].msg.room_id, room) != 0) return false;
    return true;
}

/* 读方：模拟界面每帧按代号重取；同时持有最近几份快照跨“帧”再释放（读方持有期间被替换、淘汰、重置） */
static void st_reader(void *p) {
    st_arg *a = (st_arg *)p;
    const cc_chat_list_view *keep[4] = {NULL, NULL, NULL, NULL};
    const cc_timeline_view *tkeep[4] = {NULL, NULL, NULL, NULL};
    uint64_t last_gen = 0, seen = 0;
    unsigned frame = 0;
    while (!done_get(a->done)) {
        frame++;
        uint64_t g = cc_snap_chats_gen(a->h);
        if (g != last_gen) {
            const cc_chat_list_view *v = cc_snap_chats_acquire(a->h);
            if (v) {
                if (!check_chats(v)) a->errors++;
                if (v->generation < seen) a->errors++; /* 同一读方取到的代号不倒退 */
                seen = v->generation;
                cc_chat_list_release(keep[frame % 4]);
                keep[frame % 4] = v;
                a->reads++;
            }
            last_gen = g;
        }
        char room[32];
        snprintf(room, sizeof room, "w%d-%u", 1 + (int)(frame % 2), frame % 20);
        if (cc_snap_timeline_gen(a->h, room)) {
            const cc_timeline_view *t = cc_snap_timeline_acquire(a->h, room);
            if (t) { /* 代号读完到取用之间可能被淘汰或重置：取不到不算错 */
                if (!check_tl(t, room)) a->errors++;
                cc_timeline_release(tkeep[frame % 4]);
                tkeep[frame % 4] = t;
                a->reads++;
            }
        }
        (void)cc_snap_hub_gen(a->h);
    }
    for (int i = 0; i < 4; i++) {
        if (keep[i] && !check_chats(keep[i])) a->errors++; /* 持有到最后的仍完好 */
        cc_chat_list_release(keep[i]);
        if (tkeep[i] && (tkeep[i]->count < 1 || tkeep[i]->pending != 1)) a->errors++;
        cc_timeline_release(tkeep[i]);
    }
}

void test_snap_stress(void) {
    long live0 = cc_snap_test_live();
    g_notifies = 0;
    cc_snap_hub *h = cc_snap_hub_new(count_notify, NULL);
    CHECK(h != NULL);
    if (!h) return;
    volatile int done = 0;
    cc_thread rt[ST_READERS], wt[3];
    st_arg ra[ST_READERS], wa[3];
    uint64_t t0 = cc_now_ms();
    for (int i = 0; i < ST_READERS; i++) {
        ra[i] = (st_arg){h, i, 0, 0, &done};
        CHECK_INT(cc_thread_start(&rt[i], st_reader, &ra[i]), 0);
    }
    for (int i = 0; i < 3; i++) {
        wa[i] = (st_arg){h, i, 0, 0, &done};
        CHECK_INT(cc_thread_start(&wt[i], i == 0 ? st_writer_chats : st_writer_tl, &wa[i]), 0);
    }
    for (int i = 0; i < 3; i++) cc_thread_join(&wt[i]);
#if defined(__GNUC__) || defined(__clang__)
    __atomic_store_n(&done, 1, __ATOMIC_RELEASE);
#else
    done = 1;
#endif
    long reads = 0;
    for (int i = 0; i < ST_READERS; i++) {
        cc_thread_join(&rt[i]);
        CHECK_INT(ra[i].errors, 0);
        reads += ra[i].reads;
    }
    for (int i = 0; i < 3; i++) CHECK_INT(wa[i].errors, 0);
    CHECK(reads > 0);
    CHECK(g_notifies >= ST_PUBLISHES);
    uint64_t gen = cc_snap_hub_gen(h);
    CHECK(gen >= ST_PUBLISHES);
    printf("  压力：%d 读 + 3 写，代号到 %llu，读方取用 %ld 次，用时 %llu ms\n", ST_READERS, (unsigned long long)gen, reads,
           (unsigned long long)(cc_now_ms() - t0));
    cc_snap_hub_free(h);
    CHECK_INT(cc_snap_test_live(), live0); /* 全部回收：没有泄漏、也没有提前回收（提前回收会在读方核对时出错或被 ASan 抓到） */
}

/* ---------------------------------------------------------------- 从账号本地数据装配 */

void test_snap_db_load(void) {
    long live0 = cc_snap_test_live();
    fresh();
    cc_db *db = NULL;
    CHECK_INT(cc_db_open(g_dir, "u1", &db), 0);
    if (!db) return;
    char j1[512], j2[512], j3[512];
    cc_db_chat_in chats[3] = {
        {"r2", chat_json(j2, sizeof j2, "r2", "Dos", 1, false, false)},
        {"r1", chat_json(j1, sizeof j1, "r1", "Uno", 4, true, false)},
        {"r3", chat_json(j3, sizeof j3, "r3", "Tres", 0, false, false)},
    };
    CHECK_INT(cc_db_chats_replace(db, chats, 3, 4242, NULL), 0);
    CHECK_INT(cc_db_draft_set(db, "r1", "borrador\nsegunda", NULL), 0);
    char m1[512], m2[512], m3[512], lp[512];
    const char *page[3] = {msg_json(m1, sizeof m1, "r1", "m1", 1), msg_json(m2, sizeof m2, "r1", "m2", 2),
                           msg_json(m3, sizeof m3, "r1", "m3", 3)};
    CHECK_INT(cc_db_msgs_replace(db, "r1", page, 3, true, 99), 0);
    const char *lid = "local-0f4e5a6b-0000-4000-8000-000000000001";
    msg_json(lp, sizeof lp, "r1", lid, 9);
    CHECK_INT(cc_db_msg_put_pending(db, "r1", lid, CC_DB_UNCERTAIN, lp), 0);

    cc_snap_hub *h = cc_snap_hub_new(NULL, NULL);
    CHECK(h != NULL);
    if (!h) {
        cc_db_close(db);
        return;
    }
    cc_snap_load_result res;
    CHECK_INT(cc_snap_load_chats(h, db, CC_SNAP_ANY, &res), 0);
    CHECK_INT(res.gen, 1);
    CHECK_INT(res.count, 3);
    CHECK_INT(res.skipped, 0);
    const cc_chat_list_view *v = cc_snap_chats_acquire(h);
    CHECK(v != NULL);
    if (v) {
        CHECK_INT(v->source, CC_VIEW_SRC_CACHE);
        CHECK(v->flags & CC_VIEW_STALE);
        CHECK_INT(v->validated_at_ms, 4242);
        CHECK_STR(v->rows[0].chat.room_id, "r2"); /* 服务端顺序 */
        CHECK_STR(v->rows[1].chat.room_id, "r1");
        CHECK_STR(v->rows[2].chat.room_id, "r3");
        CHECK_STR(v->rows[1].draft, "borrador");
        CHECK(v->rows[1].flags & CC_CHAT_ROW_DRAFT);
        CHECK(v->rows[0].draft == NULL);
        CHECK_INT(v->unread_total, 5);
        CHECK_INT(v->unread_unmuted, 1);
        CHECK_INT(v->unread_chats, 2);
    }
    cc_chat_list_release(v);

    CHECK_INT(cc_snap_load_timeline(h, db, "r1", 3, CC_SNAP_ANY, &res), 0);
    CHECK_INT(res.count, 3);
    const cc_timeline_view *t = cc_snap_timeline_acquire(h, "r1");
    CHECK(t != NULL);
    if (t) {
        CHECK_INT(t->generation, res.gen);
        CHECK_INT(t->count, 3);
        CHECK_STR(t->items[0].msg.id, "m2"); /* 最新 3 条，升序，含待发行 */
        CHECK_STR(t->items[2].msg.id, lid);
        CHECK_INT(t->items[2].delivery, CC_DELIVERY_UNCERTAIN);
        CHECK_STR(t->items[2].local_id, lid);
        CHECK_INT(t->pending, 1);
        CHECK(t->has_more_before);
        CHECK(!t->has_more_after);
        CHECK_INT(t->validated_at_ms, 99);
        CHECK(t->items[0].sort_us < t->items[1].sort_us);
    }
    cc_timeline_release(t);
    /* 没有缓存的会话：空窗口照样发布 */
    CHECK_INT(cc_snap_load_timeline(h, db, "nada", 0, CC_SNAP_ANY, &res), 0);
    CHECK(res.gen != 0);
    CHECK_INT(res.count, 0);
    /* base 过期（期间有更新的发布或重置）：作废 */
    uint64_t base = cc_snap_hub_gen(h);
    cc_snap_hub_reset(h);
    CHECK_INT(cc_snap_load_chats(h, db, base, &res), 0);
    CHECK_INT(res.gen, 0);
    CHECK(cc_snap_chats_acquire(h) == NULL);
    CHECK_INT(cc_snap_load_timeline(h, db, "", 0, CC_SNAP_ANY, &res), CC_ERR_INVALID);
    cc_snap_hub_free(h);
    cc_db_close(db);
    CHECK_INT(cc_snap_test_live(), live0);
}

/* ---------------------------------------------------------------- 经核心公开接口 */

static const char *g_uid = "snap-u1";

static cc_mutex g_slow_mu;
static cc_cond g_slow_cv;
static bool g_block_devices, g_in_slow, g_release_slow;
static bool g_delay_room_msgs;

static void snap_srv(void *user, const char *method, const char *path, const char *head, const char *body,
                     testsrv_reply *out) {
    (void)user;
    (void)head;
    (void)body;
    bool post = strcmp(method, "POST") == 0;
    if (post && strcmp(path, "/auth/login") == 0) {
        out->status = 200;
        snprintf(out->body, sizeof out->body,
                 "{\"token\":\"A1\",\"refresh_token\":\"R1\",\"device_id\":\"dev-1\",\"user\":{\"id\":\"%s\","
                 "\"username\":\"alice\",\"nickname\":\"Alice\",\"status\":\"active\"}}",
                 g_uid);
    } else if (!post && strcmp(path, "/auth/devices") == 0) {
        cc_mutex_lock(&g_slow_mu);
        if (g_block_devices) {
            g_in_slow = true;
            cc_cond_broadcast(&g_slow_cv);
            uint64_t end = cc_now_ms() + 3000;
            while (!g_release_slow && cc_now_ms() < end) cc_cond_timedwait(&g_slow_cv, &g_slow_mu, 50);
        }
        cc_mutex_unlock(&g_slow_mu);
        out->status = 200;
        snprintf(out->body, sizeof out->body, "[{\"deviceId\":\"dev-1\",\"deviceName\":\"Mac\",\"isCurrent\":true}]");
    } else if (!post && strncmp(path, "/rooms/", 7) == 0 && strstr(path, "/messages") != NULL) {
        const char *room = strncmp(path + 7, "r_empty", 7) == 0 ? "r_empty" : "r_cached";
        if (g_delay_room_msgs) {
            cc_mutex_lock(&g_slow_mu);
            cc_cond_timedwait(&g_slow_cv, &g_slow_mu, 120);
            cc_mutex_unlock(&g_slow_mu);
        }
        out->status = 200;
        snprintf(out->body, sizeof out->body,
                 "[{\"id\":\"srv-1\",\"room_id\":\"%s\",\"sender_id\":\"u2\",\"content\":\"hola\","
                 "\"message_type\":\"text\",\"created_at\":\"2026-12-28T11:44:00.000000+00:00\","
                 "\"room_seq\":1,\"is_deleted\":false,\"is_edited\":false,\"is_pinned\":false,\"parts\":[]}]",
                 room);
    } else if (post && strncmp(path, "/auth/devices/", 14) == 0) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "{}");
    } else {
        out->status = 404;
    }
}

typedef struct {
    cc_mutex mu;
    cc_cond cv;
    int wakes;
} swaker;

static void sw_wake(void *p) {
    swaker *w = (swaker *)p;
    cc_mutex_lock(&w->mu);
    w->wakes++;
    cc_cond_broadcast(&w->cv);
    cc_mutex_unlock(&w->mu);
}

static int sw_wakes(swaker *w) {
    cc_mutex_lock(&w->mu);
    int n = w->wakes;
    cc_mutex_unlock(&w->mu);
    return n;
}

static char g_last_payload[256];
static int g_last_code;

static uint32_t swait(cc_core *c, swaker *w, cc_req req, int ms) {
    uint64_t deadline = cc_now_ms() + (uint64_t)ms;
    for (;;) {
        const cc_event *ev = NULL;
        size_t n = cc_events_poll(c, &ev);
        uint32_t kind = 0;
        for (size_t i = 0; i < n; i++)
            if (req && ev[i].req == req) {
                kind = ev[i].kind;
                g_last_code = ev[i].code;
                snprintf(g_last_payload, sizeof g_last_payload, "%s", ev[i].payload_json);
            }
        if (kind || !req) return kind;
        if (cc_now_ms() >= deadline) return 0;
        cc_mutex_lock(&w->mu);
        int before = w->wakes;
        while (w->wakes == before && cc_now_ms() < deadline) cc_cond_timedwait(&w->cv, &w->mu, 50);
        cc_mutex_unlock(&w->mu);
    }
}

typedef struct {
    cc_core *c;
    volatile int *done;
    int errors;
    long reads;
} core_reader_arg;

static void core_reader(void *p) {
    core_reader_arg *a = (core_reader_arg *)p;
    const cc_chat_list_view *held = NULL;
    const cc_timeline_view *th = NULL;
    while (!done_get(a->done)) {
        if (!held || held->generation != cc_chat_list_generation(a->c)) {
            const cc_chat_list_view *v = cc_chat_list_acquire(a->c);
            if (v && (v->count != 2 || strcmp(v->rows[0].chat.room_id, "r1") != 0)) a->errors++;
            cc_chat_list_release(held);
            held = v;
            a->reads++;
        }
        if (!th || th->generation != cc_timeline_generation(a->c, "r1")) {
            const cc_timeline_view *t = cc_timeline_acquire(a->c, "r1");
            if (t && (t->count != 2 || strcmp(t->items[1].msg.id, "m2") != 0)) a->errors++;
            cc_timeline_release(th);
            th = t;
        }
        (void)cc_views_generation(a->c);
    }
    cc_chat_list_release(held);
    cc_timeline_release(th);
}

struct cc_cs *cc_core_test_cs(cc_core *c);

void test_snap_core_api(void) {
    long live0 = cc_snap_test_live();
    fresh();
    /* 上一次运行留下的缓存 */
    cc_db *db = NULL;
    CHECK_INT(cc_db_open(g_dir, g_uid, &db), 0);
    if (db) {
        char j1[512], j2[512], m1[512], m2[512];
        cc_db_chat_in chats[2] = {{"r1", chat_json(j1, sizeof j1, "r1", "Uno", 2, false, false)},
                                  {"r2", chat_json(j2, sizeof j2, "r2", "Dos", 0, false, false)}};
        CHECK_INT(cc_db_chats_replace(db, chats, 2, 1, NULL), 0);
        const char *page[2] = {msg_json(m1, sizeof m1, "r1", "m1", 1), msg_json(m2, sizeof m2, "r1", "m2", 2)};
        CHECK_INT(cc_db_msgs_replace(db, "r1", page, 2, false, 1), 0);
        cc_db_close(db);
    }
    testsrv_handler = snap_srv;
    testsrv_handler_user = NULL;
    int port = 0;
    testsrv *s = testsrv_start(SRV_HTTP_FN, &port);
    CHECK(s != NULL);
    if (!s) return;
    char base[64];
    snprintf(base, sizeof base, "http://127.0.0.1:%d", port);
    swaker w;
    cc_mutex_init(&w.mu);
    cc_cond_init(&w.cv);
    w.wakes = 0;
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = base;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cfg.ui_language = "es";
    cfg.data_dir = g_dir;
    cfg.wake = sw_wake;
    cfg.wake_user = &w;
    cc_core *c = cc_core_create(&cfg);
    CHECK(c != NULL);
    if (!c) {
        testsrv_stop(s, NULL);
        return;
    }
    /* 未登录：没有快照，加载以 CC_ERR_CLOSED 失败 */
    CHECK_INT(cc_views_generation(c), 0);
    CHECK(cc_chat_list_acquire(c) == NULL);
    CHECK_INT(cc_chat_list_generation(c), 0);
    CHECK(cc_timeline_acquire(c, "r1") == NULL);
    CHECK_INT(cc_timeline_generation(c, "r1"), 0);
    cc_timeline_close(c, "r1");
    CHECK_INT(swait(c, &w, cc_chat_list_load_cached(c), 5000), CC_EV_FAILED);
    CHECK_INT(g_last_code, CC_ERR_CLOSED);
    CHECK_INT(cc_timeline_load_cached(c, "", 10), 0);
    CHECK_INT(cc_timeline_load_cached(c, NULL, 10), 0);
    CHECK_INT(cc_views_generation(NULL), 0);
    CHECK(cc_chat_list_acquire(NULL) == NULL);

    CHECK_INT(swait(c, &w, cc_auth_login(c, "alice", "pw"), 5000), CC_EV_DONE);
    int wakes0 = sw_wakes(&w);
    CHECK_INT(swait(c, &w, cc_chat_list_load_cached(c), 5000), CC_EV_DONE);
    CHECK(strstr(g_last_payload, "\"count\":2") != NULL);
    CHECK(strstr(g_last_payload, "\"generation\":0") == NULL);
    CHECK(sw_wakes(&w) > wakes0);
    /* 登录排的那次同步（这里 /chats 回 404）在加载之前已执行完，但它登记的变化由发布线程异步发布，可能晚于
     * 加载的同步发布、再把代号加一。等发布线程空闲后再取代号（Windows 上实测偶发） */
    CHECK(cc_cs_test_idle(cc_core_test_cs(c), 3000));
    uint64_t gl = cc_chat_list_generation(c);
    CHECK(gl != 0);
    CHECK_INT(cc_views_generation(c), gl);
    const cc_chat_list_view *v = cc_chat_list_acquire(c);
    CHECK(v && v->generation == gl && v->count == 2);
    CHECK_INT(swait(c, &w, cc_timeline_load_cached(c, "r1", 0), 5000), CC_EV_DONE);
    uint64_t gt = cc_timeline_generation(c, "r1");
    CHECK(gt > gl);
    CHECK(cc_chat_list_generation(c) == gl); /* 时间线发布不改会话列表的代号 */

    /* 并发：两个读线程按代号重取，主线程反复提交加载并处理事件 */
    volatile int done = 0;
    core_reader_arg ra[2];
    cc_thread rt[2];
    for (int i = 0; i < 2; i++) {
        ra[i] = (core_reader_arg){c, &done, 0, 0};
        CHECK_INT(cc_thread_start(&rt[i], core_reader, &ra[i]), 0);
    }
    for (int i = 0; i < 100; i++) {
        cc_req r = i % 2 ? cc_chat_list_load_cached(c) : cc_timeline_load_cached(c, "r1", 10);
        if (swait(c, &w, r, 5000) != CC_EV_DONE) ra[0].errors++;
        if (i % 25 == 0) cc_timeline_close(c, "r1");
    }
#if defined(__GNUC__) || defined(__clang__)
    __atomic_store_n(&done, 1, __ATOMIC_RELEASE);
#else
    done = 1;
#endif
    for (int i = 0; i < 2; i++) {
        cc_thread_join(&rt[i]);
        CHECK_INT(ra[i].errors, 0);
        CHECK(ra[i].reads > 0);
    }
    CHECK(cc_chat_list_generation(c) > gl);
    /* 关闭会话：撤下时间线 */
    cc_timeline_close(c, "r1");
    CHECK_INT(cc_timeline_generation(c, "r1"), 0);
    CHECK(cc_timeline_acquire(c, "r1") == NULL);

    /* 退出：全部撤下；界面持有的旧快照照常可读 */
    uint64_t before = cc_views_generation(c);
    CHECK_INT(swait(c, &w, cc_auth_logout(c), 5000), CC_EV_DONE);
    CHECK(cc_views_generation(c) > before);
    CHECK_INT(cc_chat_list_generation(c), 0);
    CHECK(cc_chat_list_acquire(c) == NULL);
    CHECK(v && v->count == 2 && strcmp(v->rows[1].chat.room_id, "r2") == 0);
    CHECK_INT(swait(c, &w, cc_chat_list_load_cached(c), 5000), CC_EV_FAILED);
    CHECK_INT(g_last_code, CC_ERR_CLOSED);

    /* 再登录后加载，再持有一份到核心销毁之后才释放 */
    CHECK_INT(swait(c, &w, cc_auth_login(c, "alice", "pw"), 5000), CC_EV_DONE);
    CHECK_INT(swait(c, &w, cc_chat_list_load_cached(c), 5000), CC_EV_DONE); /* 手动退出清了缓存：空列表 */
    const cc_chat_list_view *v2 = cc_chat_list_acquire(c);
    CHECK(v2 && v2->count == 0);
    cc_core_destroy(c);
    testsrv_stop(s, NULL);
    CHECK(v && v->count == 2);
    cc_chat_list_release(v);
    cc_chat_list_release(v2);
    CHECK_INT(cc_snap_test_live(), live0);
    cc_cond_destroy(&w.cv);
    cc_mutex_destroy(&w.mu);
}

/* ---------------------------------------------------------------- 复核修复（M-1、M-2、L-1、L-2、L-3） */

static uint32_t tl_has_more(cc_snap_hub *h, cc_db *db, const char *room, size_t limit) {
    cc_snap_load_result res;
    CHECK_INT(cc_snap_load_timeline(h, db, room, limit, CC_SNAP_ANY, &res), 0);
    const cc_timeline_view *t = cc_snap_timeline_acquire(h, room);
    uint32_t r = t ? (uint32_t)t->has_more_before : 2u;
    cc_timeline_release(t);
    return r;
}

/* M-1：服务端没有更早的（has_more = false），但缓存比窗口多时，窗口之前仍“还有更早的” */
void test_snap_r_window_has_more(void) {
    long live0 = cc_snap_test_live();
    fresh();
    cc_db *db = NULL;
    CHECK_INT(cc_db_open(g_dir, "u1", &db), 0);
    if (!db) return;
    char m1[512], m2[512], m3[512], lp[512];
    const char *page[3] = {msg_json(m1, sizeof m1, "r1", "m1", 1), msg_json(m2, sizeof m2, "r1", "m2", 2),
                           msg_json(m3, sizeof m3, "r1", "m3", 3)};
    CHECK_INT(cc_db_msgs_replace(db, "r1", page, 3, false, 1), 0);
    char n1[512], n2[512];
    const char *page2[2] = {msg_json(n1, sizeof n1, "r2", "n1", 1), msg_json(n2, sizeof n2, "r2", "n2", 2)};
    CHECK_INT(cc_db_msgs_replace(db, "r2", page2, 2, false, 1), 0);
    const char *lid = "local-0f4e5a6b-0000-4000-8000-000000000002";
    CHECK_INT(cc_db_msg_put_pending(db, "r2", lid, CC_DB_SENDING, msg_json(lp, sizeof lp, "r2", lid, 9)), 0);
    cc_snap_hub *h = cc_snap_hub_new(NULL, NULL);
    if (h) {
        CHECK_INT(tl_has_more(h, db, "r1", 2), 1);  /* 缓存 3 条、窗口 2 条：还有更早的 */
        CHECK_INT(tl_has_more(h, db, "r1", 3), 0);  /* 窗口覆盖整个缓存、服务端也没有：没有了 */
        CHECK_INT(tl_has_more(h, db, "r1", 10), 0);
        CHECK_INT(tl_has_more(h, db, "r2", 2), 1);  /* 2 条已确认 + 1 条待发行，窗口 2 条 */
        CHECK_INT(tl_has_more(h, db, "r2", 3), 0);
        cc_snap_hub_free(h);
    }
    cc_db_close(db);
    CHECK_INT(cc_snap_test_live(), live0);
}

static uint64_t pub_tl(cc_snap_hub *h, const char *room, uint64_t base) {
    return cc_snap_timeline_publish(h, mk_tl(room, 1, 1), base);
}

static int tl_slots_used(cc_snap_hub *h, int n_rooms, const char *prefix) {
    int k = 0;
    for (int i = 0; i < n_rooms; i++) {
        char room[16];
        snprintf(room, sizeof room, "%s%d", prefix, i);
        if (cc_snap_timeline_gen(h, room)) k++;
    }
    return k;
}

/* M-2：正在看的会话不被后台发布别的会话挤掉 */
void test_snap_r_viewed_not_evicted(void) {
    long live0 = cc_snap_test_live();
    cc_snap_hub *h = cc_snap_hub_new(NULL, NULL);
    if (!h) return;
    char room[16];
    /* a. 界面持有快照、整段时间里不读代号：后台再发布 20 个别的会话，它仍在 */
    pub_tl(h, "v", CC_SNAP_ANY);
    const cc_timeline_view *held = cc_snap_timeline_acquire(h, "v");
    for (int i = 0; i < 20; i++) {
        snprintf(room, sizeof room, "a%d", i);
        pub_tl(h, room, CC_SNAP_ANY);
    }
    CHECK(cc_snap_timeline_gen(h, "v") != 0);
    /* b. 替换后上一版仍被持有、新版还没取：也算在用 */
    pub_tl(h, "v", CC_SNAP_ANY);
    for (int i = 0; i < 20; i++) {
        snprintf(room, sizeof room, "b%d", i);
        cc_snap_timeline_publish(h, mk_tl(room, 1, 1), CC_SNAP_ANY);
    }
    uint64_t gv = 0;
    {
        /* 用 acquire 检查还在不在（不用 gen：gen 本身会刷新“用过”） */
        const cc_timeline_view *now = cc_snap_timeline_acquire(h, "v");
        CHECK(now != NULL);
        if (now) gv = now->generation;
        cc_timeline_release(held);
        held = now; /* 取到新版，释放旧版：之后靠当前版的引用数 */
    }
    for (int i = 0; i < 20; i++) {
        snprintf(room, sizeof room, "c%d", i);
        pub_tl(h, room, CC_SNAP_ANY);
    }
    CHECK_INT(cc_snap_timeline_gen(h, "v"), gv);
    cc_timeline_release(held);
    /* c. 不持有快照、只每帧读代号：后台每帧发布一个别的会话，它仍在 */
    CHECK(cc_snap_timeline_gen(h, "v") != 0);
    for (int i = 0; i < 40; i++) {
        snprintf(room, sizeof room, "d%d", i);
        pub_tl(h, room, CC_SNAP_ANY);
        CHECK(cc_snap_timeline_gen(h, "v") != 0);
    }
    /* d. 不持有也不读代号：照常按 LRU 淘汰 */
    for (int i = 0; i < CC_SNAP_TIMELINES; i++) {
        snprintf(room, sizeof room, "e%d", i);
        pub_tl(h, room, CC_SNAP_ANY);
    }
    CHECK_INT(cc_snap_timeline_gen(h, "v"), 0);
    CHECK_INT(tl_slots_used(h, CC_SNAP_TIMELINES, "e"), CC_SNAP_TIMELINES);
    /* e. 全部 16 个都被持有：仍能发布（淘汰最久未用的），被淘汰的持有者照常可读 */
    const cc_timeline_view *hs[CC_SNAP_TIMELINES];
    for (int i = 0; i < CC_SNAP_TIMELINES; i++) {
        snprintf(room, sizeof room, "e%d", i);
        hs[i] = cc_snap_timeline_acquire(h, room);
        CHECK(hs[i] != NULL);
    }
    CHECK(pub_tl(h, "f0", CC_SNAP_ANY) != 0);
    CHECK_INT(cc_snap_timeline_gen(h, "e0"), 0); /* e0 最久未用 */
    CHECK(hs[0] && hs[0]->count == 1 && strcmp(hs[0]->room_id, "e0") == 0);
    for (int i = 0; i < CC_SNAP_TIMELINES; i++) cc_timeline_release(hs[i]);
    cc_snap_hub_free(h);
    CHECK_INT(cc_snap_test_live(), live0);
}

/* L-1：关闭或淘汰后，更早提交的加载晚到时作废，不把会话放回来、不挤掉别的会话 */
void test_snap_r_closed_not_revived(void) {
    long live0 = cc_snap_test_live();
    cc_snap_hub *h = cc_snap_hub_new(NULL, NULL);
    if (!h) return;
    char room[16];
    pub_tl(h, "x", CC_SNAP_ANY);
    uint64_t base = cc_snap_hub_gen(h); /* 一次加载在这里开始 */
    cc_snap_timeline_drop(h, "x");      /* 界面离开会话 */
    CHECK_INT(pub_tl(h, "x", base), 0); /* 加载晚到：作废 */
    CHECK_INT(cc_snap_timeline_gen(h, "x"), 0);
    CHECK(pub_tl(h, "x", cc_snap_hub_gen(h)) != 0); /* 重新打开（新的 base）照常 */
    CHECK(pub_tl(h, "never", base) != 0);           /* 没被关过的会话用旧 base 不受影响 */

    /* 淘汰：16 个槽满，base 之后 y0 被挤出；旧加载不放回 y0，也不挤掉别的 */
    cc_snap_hub_reset(h);
    for (int i = 0; i < CC_SNAP_TIMELINES; i++) {
        snprintf(room, sizeof room, "y%d", i);
        pub_tl(h, room, CC_SNAP_ANY);
    }
    base = cc_snap_hub_gen(h);
    pub_tl(h, "z", CC_SNAP_ANY); /* 挤掉 y0 */
    CHECK_INT(cc_snap_timeline_gen(h, "y0"), 0);
    CHECK_INT(pub_tl(h, "y0", base), 0);
    CHECK_INT(tl_slots_used(h, CC_SNAP_TIMELINES, "y"), CC_SNAP_TIMELINES - 1);
    CHECK(cc_snap_timeline_gen(h, "z") != 0);

    /* 记录环溢出：base 之后开过又关了 CC_SNAP_GONE + 6 个会话，最早关的已挤出环，仍按下界作废 */
    cc_snap_hub_reset(h);
    base = cc_snap_hub_gen(h);
    for (int i = 0; i < CC_SNAP_GONE + 6; i++) {
        snprintf(room, sizeof room, "g%d", i);
        pub_tl(h, room, CC_SNAP_ANY);
        cc_snap_timeline_drop(h, room);
    }
    CHECK_INT(pub_tl(h, "g0", base), 0);
    CHECK_INT(pub_tl(h, "g1", base), 0);
    CHECK_INT(pub_tl(h, "g69", base), 0);
    CHECK(pub_tl(h, "g0", cc_snap_hub_gen(h)) != 0);
    /* 重置清掉记录：重置后取的 base 发布照常 */
    cc_snap_hub_reset(h);
    CHECK(pub_tl(h, "g1", cc_snap_hub_gen(h)) != 0);
    cc_snap_hub_free(h);
    CHECK_INT(cc_snap_test_live(), live0);
}

/* L-2：内存不足不静默丢数据 */
void test_snap_r_nomem(void) {
    long live0 = cc_snap_test_live();
    char j1[512], j2[512], m1[512];
    chat_json(j1, sizeof j1, "r1", "Uno", 1, false, false);
    chat_json(j2, sizeof j2, "r2", "Dos", 1, false, false);
    cc_snap_chat_in in[3] = {{"{\"name\":\"sin id\"}", 0, 0, NULL}, {j1, 1, 0, NULL}, {j2, 2, 0, "borrador"}};
    cc_chat_list_view *v = NULL;
    /* 第 2 次解码（j1）失败但必需字段齐全：只能是内存不足 */
    cc_snap_test_faults(2, 0);
    CHECK_INT(cc_snap_chats_build(in, 3, NULL, &v), CC_ERR_NOMEM);
    CHECK(v == NULL);
    /* 第 1 次解码（缺 room_id 的行）失败：是坏数据，照常跳过 */
    cc_snap_test_faults(1, 0);
    CHECK_INT(cc_snap_chats_build(in, 3, NULL, &v), 0);
    CHECK(v && v->count == 2 && v->skipped == 1);
    cc_chat_list_release(v);
    /* 草稿摘要分配失败：不能当成没有草稿 */
    cc_snap_test_faults(0, 1);
    CHECK_INT(cc_snap_chats_build(in, 3, NULL, &v), CC_ERR_NOMEM);
    CHECK(v == NULL);
    cc_snap_test_faults(0, 0);
    /* 时间线 */
    cc_snap_msg_in mi[2] = {{"{\"id\":\"x\"}", 1, 0, NULL, 0}, {msg_json(m1, sizeof m1, "r1", "m1", 1), 2, 0, NULL, 0}};
    cc_timeline_view *t = NULL;
    cc_snap_test_faults(2, 0);
    CHECK_INT(cc_snap_timeline_build("r1", mi, 2, NULL, &t), CC_ERR_NOMEM);
    CHECK(t == NULL);
    cc_snap_test_faults(1, 0);
    CHECK_INT(cc_snap_timeline_build("r1", mi, 2, NULL, &t), 0);
    CHECK(t && t->count == 1 && t->skipped == 1);
    cc_timeline_release(t);
    cc_snap_test_faults(0, 0);
    CHECK_INT(cc_snap_test_live(), live0);
}

/* L-3：公开的夹具构造（不需要 core） */
void test_snap_r_fixture_api(void) {
    long live0 = cc_snap_test_live();
    char j1[512], m1[512], m2[512];
    cc_chat_row_in rows[2] = {{chat_json(j1, sizeof j1, "r1", "Uno", 2, false, false), 5, CC_CHAT_ROW_ARCHIVED, "hola"},
                              {"basura", 6, 0, NULL}};
    cc_chat_list_meta cm = {CC_VIEW_SRC_SERVER, 0, 0, 99, NULL};
    const cc_chat_list_view *v = NULL;
    CHECK_INT(cc_chat_list_view_create(rows, 2, &cm, 42, &v), 0);
    CHECK(v != NULL);
    if (v) {
        CHECK_INT(v->generation, 42);
        CHECK_INT(v->count, 1);
        CHECK_INT(v->skipped, 1);
        CHECK_INT(v->source, CC_VIEW_SRC_SERVER);
        CHECK_STR(v->rows[0].chat.display_name, "Uno");
        CHECK_STR(v->rows[0].draft, "hola");
        CHECK_INT(v->rows[0].flags, CC_CHAT_ROW_ARCHIVED | CC_CHAT_ROW_DRAFT);
    }
    cc_chat_list_release(v);
    CHECK_INT(cc_chat_list_view_create(NULL, 0, NULL, 1, &v), 0);
    CHECK(v && v->count == 0 && v->generation == 1);
    cc_chat_list_release(v);
    CHECK_INT(cc_chat_list_view_create(NULL, 1, NULL, 1, &v), CC_ERR_INVALID);
    CHECK(v == NULL);
    CHECK_INT(cc_chat_list_view_create(rows, 1, NULL, 1, NULL), CC_ERR_INVALID);

    cc_timeline_item_in items[2] = {{msg_json(m1, sizeof m1, "r1", "m1", 1), 0, CC_DELIVERY_SENT, NULL, 0},
                                    {msg_json(m2, sizeof m2, "r1", "m2", 2), 777, CC_DELIVERY_FAILED, "local-x", 0}};
    cc_timeline_meta tm;
    memset(&tm, 0, sizeof tm);
    tm.has_more_before = true;
    const cc_timeline_view *t = NULL;
    CHECK_INT(cc_timeline_view_create("r1", items, 2, &tm, 7, &t), 0);
    CHECK(t != NULL);
    if (t) {
        CHECK_INT(t->generation, 7);
        CHECK_INT(t->count, 2);
        CHECK_INT(t->items[0].sort_us, t->items[0].msg.created_at_ms * 1000); /* 0 取 created_at */
        CHECK(t->items[0].sort_us > 0);
        CHECK_INT(t->items[1].sort_us, 777);
        CHECK_INT(t->pending, 1);
        CHECK(t->has_more_before);
    }
    cc_timeline_release(t);
    CHECK_INT(cc_timeline_view_create("", items, 2, NULL, 1, &t), CC_ERR_INVALID);
    CHECK(t == NULL);
    CHECK_INT(cc_snap_test_live(), live0);
}

/* ---------------------------------------------------------------- 第二轮复核 */

void test_snap_r2_review(void) {
    long live0 = cc_snap_test_live();
    cc_snap_hub *h = cc_snap_hub_new(NULL, NULL);
    if (!h) return;
    char room[16];
    /* M-a：界面持有 v1，下一帧之前同一会话连发两次，同帧再发 16 个别的会话：仍不被淘汰 */
    pub_tl(h, "v", CC_SNAP_ANY);
    const cc_timeline_view *held = cc_snap_timeline_acquire(h, "v");
    pub_tl(h, "v", CC_SNAP_ANY);
    pub_tl(h, "v", CC_SNAP_ANY);
    for (int i = 0; i < CC_SNAP_TIMELINES; i++) {
        snprintf(room, sizeof room, "m%d", i);
        pub_tl(h, room, CC_SNAP_ANY);
    }
    const cc_timeline_view *now = cc_snap_timeline_acquire(h, "v");
    CHECK(now != NULL);
    cc_timeline_release(now);
    cc_timeline_release(held);

    /* 关 X → 重开 X → 开始一次加载 → 再关 X → 加载晚到：作废（同一房间的关闭记录原地更新） */
    cc_snap_hub_reset(h);
    pub_tl(h, "x", CC_SNAP_ANY);
    cc_snap_timeline_drop(h, "x");
    CHECK(pub_tl(h, "x", cc_snap_hub_gen(h)) != 0);
    uint64_t base = cc_snap_hub_gen(h);
    cc_snap_timeline_drop(h, "x");
    CHECK_INT(pub_tl(h, "x", base), 0);
    CHECK_INT(cc_snap_timeline_gen(h, "x"), 0);
    cc_snap_hub_free(h);

    /* 必需字段：有 id、room_id 但缺 sender_id 的消息是坏数据（跳过），不能当成内存不足 */
    char m1[512];
    cc_timeline_item_in it[2] = {
        { "{\"id\":\"b1\",\"room_id\":\"r\",\"content\":\"x\",\"message_type\":\"text\","
          "\"created_at\":\"2026-12-06T10:00:01.000000+00:00\"}",
          0, CC_DELIVERY_SENT, NULL, 0 },
        { msg_json(m1, sizeof m1, "r", "g1", 2), 0, CC_DELIVERY_SENT, NULL, 0 },
    };
    const cc_timeline_view *tv = NULL;
    CHECK_INT(cc_timeline_view_create("r", it, 2, NULL, 7, &tv), 0);
    CHECK(tv && tv->count == 1 && tv->skipped == 1);
    /* 夹具构造：sort_us 为 0 时取 created_at */
    CHECK(tv && tv->count == 1 && tv->items[0].sort_us != 0);
    cc_timeline_release(tv);
    /* 核心路径（照搬 db 排序键）：sort_us 为 0 原样保留，不回落 */
    cc_timeline_view *cv = NULL;
    CHECK_INT(cc_snap_timeline_build("r", &it[1], 1, NULL, &cv), 0);
    CHECK(cv && cv->count == 1 && cv->items[0].sort_us == 0);
    cc_timeline_release(cv);
    /* generation 0 对外表示“没有快照”：夹具构造拒绝 */
    const cc_chat_list_view *lv = NULL;
    CHECK_INT(cc_chat_list_view_create(NULL, 0, NULL, 0, &lv), CC_ERR_INVALID);
    CHECK_INT(cc_timeline_view_create("r", NULL, 0, NULL, 0, &tv), CC_ERR_INVALID);
    CHECK_INT(cc_snap_test_live(), live0);
}

/* T087 复核 M-1：界面无锁地先读全局代号、再读会话列表代号；看到新的全局代号时列表代号不得还是旧的
 * （否则界面记下新全局代号后再也不取这份列表）。只发布会话列表时两者相等，读方必须看到 chats >= views。 */
typedef struct {
    cc_snap_hub *h;
    volatile int *done;
    long reads, bad;
} go_arg;

static void go_reader(void *p) {
    go_arg *a = (go_arg *)p;
    for (;;) {
#if defined(__GNUC__) || defined(__clang__)
        if (__atomic_load_n(a->done, __ATOMIC_ACQUIRE)) break;
#else
        if (*a->done) break;
#endif
        uint64_t g = cc_snap_hub_gen(a->h);
        uint64_t c = cc_snap_chats_gen(a->h);
        if (c < g) a->bad++;
        a->reads++;
    }
}

void test_snap_gen_order(void) {
    cc_snap_hub *h = cc_snap_hub_new(NULL, NULL);
    CHECK(h != NULL);
    if (!h) return;
    volatile int done = 0;
    go_arg ra = { h, &done, 0, 0 };
    cc_thread rt;
    CHECK_INT(cc_thread_start(&rt, go_reader, &ra), 0);
    cc_snap_chat_in in = { "{\"room_id\":\"r1\",\"unread_count\":1}", 0, 0, NULL };
    int errors = 0;
    for (int i = 0; i < 100000; i++) {
        cc_chat_list_view *v = NULL;
        if (cc_snap_chats_build(&in, 1, NULL, &v) != 0) {
            errors++;
            continue;
        }
        cc_snap_chats_publish(h, v, CC_SNAP_ANY);
    }
#if defined(__GNUC__) || defined(__clang__)
    __atomic_store_n(&done, 1, __ATOMIC_RELEASE);
#else
    done = 1;
#endif
    cc_thread_join(&rt);
    CHECK_INT(errors, 0);
    CHECK(ra.reads > 0);
    if (ra.bad) printf("  代号顺序：%ld 次读到“全局新、列表旧”（共 %ld 次读）\n", ra.bad, ra.reads);
    CHECK_INT(ra.bad, 0);
    /* 重置：列表代号先归 0 再公布新全局代号；之后读到的全局代号对应的列表代号是 0（没有快照） */
    cc_snap_hub_reset(h);
    CHECK_INT(cc_snap_chats_gen(h), 0);
    cc_snap_hub_free(h);
}

/* 回归：主 worker 线程被慢请求堵住时，独立 cache_thread 仍立即完成本地时间线缓存首显 */
void test_snap_cache_unblocked_by_worker(void) {
    long live0 = cc_snap_test_live();
    fresh();
    cc_db *db = NULL;
    CHECK_INT(cc_db_open(g_dir, g_uid, &db), 0);
    if (db) {
        char m1[512], m2[512];
        const char *page[2] = {msg_json(m1, sizeof m1, "r1", "m1", 1), msg_json(m2, sizeof m2, "r1", "m2", 2)};
        CHECK_INT(cc_db_msgs_replace(db, "r1", page, 2, false, 1), 0);
        cc_db_close(db);
    }
    cc_mutex_init(&g_slow_mu);
    cc_cond_init(&g_slow_cv);
    g_block_devices = g_in_slow = g_release_slow = false;
    testsrv_handler = snap_srv;
    testsrv_handler_user = NULL;
    int port = 0;
    testsrv *s = testsrv_start(SRV_HTTP_FN, &port);
    CHECK(s != NULL);
    if (!s) {
        cc_cond_destroy(&g_slow_cv);
        cc_mutex_destroy(&g_slow_mu);
        return;
    }
    char base[64];
    snprintf(base, sizeof base, "http://127.0.0.1:%d", port);
    swaker w;
    cc_mutex_init(&w.mu);
    cc_cond_init(&w.cv);
    w.wakes = 0;
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = base;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cfg.ui_language = "es";
    cfg.data_dir = g_dir;
    cfg.wake = sw_wake;
    cfg.wake_user = &w;
    cc_core *c = cc_core_create(&cfg);
    CHECK(c != NULL);
    if (!c) {
        testsrv_stop(s, NULL);
        cc_cond_destroy(&w.cv);
        cc_mutex_destroy(&w.mu);
        cc_cond_destroy(&g_slow_cv);
        cc_mutex_destroy(&g_slow_mu);
        return;
    }
    CHECK_INT(swait(c, &w, cc_auth_login(c, "alice", "pw"), 5000), CC_EV_DONE);
    cc_mutex_lock(&g_slow_mu);
    g_block_devices = true;
    cc_mutex_unlock(&g_slow_mu);
    cc_req slow_req = cc_devices_load(c);
    CHECK(slow_req != 0);
    cc_mutex_lock(&g_slow_mu);
    uint64_t wait_end = cc_now_ms() + 3000;
    while (!g_in_slow && cc_now_ms() < wait_end) cc_cond_timedwait(&g_slow_cv, &g_slow_mu, 50);
    bool entered = g_in_slow;
    cc_mutex_unlock(&g_slow_mu);
    CHECK(entered);

    /* c->thread 此时卡在 GET /auth/devices 里：本地缓存加载仍须立刻返回并发布 */
    CHECK_INT(swait(c, &w, cc_timeline_load_cached(c, "r1", 50), 1000), CC_EV_DONE);
    CHECK(strstr(g_last_payload, "\"count\":2") != NULL);
    const cc_timeline_view *tv = cc_timeline_acquire(c, "r1");
    CHECK(tv && tv->count == 2 && tv->source == CC_VIEW_SRC_CACHE);
    cc_timeline_release(tv);

    cc_mutex_lock(&g_slow_mu);
    g_release_slow = true;
    g_block_devices = false;
    cc_cond_broadcast(&g_slow_cv);
    cc_mutex_unlock(&g_slow_mu);
    CHECK_INT(swait(c, &w, slow_req, 5000), CC_EV_DONE);

    cc_core_destroy(c);
    testsrv_stop(s, NULL);
    CHECK_INT(cc_snap_test_live(), live0);
    cc_cond_destroy(&w.cv);
    cc_mutex_destroy(&w.mu);
    cc_cond_destroy(&g_slow_cv);
    cc_mutex_destroy(&g_slow_mu);
}

/* 回归：异步本地缓存预显（precache）与主 worker 权威发布的所有交错时序均不得静默丢弃服务端页或复活已关闭房间 */
void test_snap_precache_never_drops_authoritative(void) {
    long live0 = cc_snap_test_live();
    fresh();
    cc_db *db = NULL;
    CHECK_INT(cc_db_open(g_dir, g_uid, &db), 0);
    CHECK(db != NULL);
    if (!db) return;
    char m1[512], m2[512];
    const char *page[2] = {msg_json(m1, sizeof m1, "r_cached", "c1", 1), msg_json(m2, sizeof m2, "r_cached", "c2", 2)};
    CHECK_INT(cc_db_msgs_replace(db, "r_cached", page, 2, false, 1), 0);

    cc_snap_hub *h = cc_snap_hub_new(NULL, NULL);
    CHECK(h != NULL);
    if (!h) {
        cc_db_close(db);
        return;
    }
    cc_snap_load_result res;

    /* 1. 未缓存房间（n == 0）：precache 不发布空 CACHE 快照，也不破坏 worker 的 LOADING -> SERVER 发布 */
    uint64_t b0 = cc_snap_hub_gen(h);
    uint64_t g_load = cc_snap_timeline_publish(h, mk_tl("r_empty", 0, 1), b0);
    CHECK(g_load != 0);
    CHECK_INT(cc_snap_load_timeline_precache(h, db, "r_empty", 50, g_load, &res), 0);
    CHECK_INT(res.gen, 0);
    CHECK_INT(res.count, 0);
    CHECK_INT(cc_snap_timeline_gen(h, "r_empty"), g_load);
    uint64_t g_srv = cc_snap_timeline_publish(h, mk_tl("r_empty", 3, 2), g_load);
    CHECK(g_srv > g_load);
    const cc_timeline_view *v = cc_snap_timeline_acquire(h, "r_empty");
    CHECK(v && v->count == 3);
    cc_timeline_release(v);

    /* 2. 有缓存房间：worker 已读 base，precache 抢先写入 CACHE（cache_only）后，worker 仍能成功覆盖为权威快照 */
    uint64_t b1 = cc_snap_hub_gen(h);
    CHECK_INT(cc_snap_load_timeline_precache(h, db, "r_cached", 50, b1, &res), 0);
    CHECK(res.gen > b1);
    CHECK_INT(res.count, 2);
    uint64_t g_auth = cc_snap_timeline_publish(h, mk_tl("r_cached", 4, 3), b1);
    CHECK(g_auth > res.gen);
    v = cc_snap_timeline_acquire(h, "r_cached");
    CHECK(v && v->count == 4);
    cc_timeline_release(v);

    /* 3. 有缓存房间：worker 已发布权威快照后，晚到的 precache 绝不覆盖、也不推高槽位代号 */
    CHECK_INT(cc_snap_load_timeline_precache(h, db, "r_cached", 50, g_auth, &res), 0);
    CHECK_INT(res.gen, 0);
    CHECK_INT(cc_snap_timeline_gen(h, "r_cached"), g_auth);
    uint64_t g_srv2 = cc_snap_timeline_publish(h, mk_tl("r_cached", 5, 4), g_auth);
    CHECK(g_srv2 > g_auth);

    /* 4. 提交 precache 后房间被关闭：precache 不得复活已关闭房间；重开后由 precache 填入时旧关闭前的权威发布仍作废 */
    uint64_t b_open1 = cc_snap_hub_gen(h);
    cc_snap_timeline_drop(h, "r_cached");
    CHECK_INT(cc_snap_load_timeline_precache(h, db, "r_cached", 50, b_open1, &res), 0);
    CHECK_INT(res.gen, 0);
    CHECK(cc_snap_timeline_acquire(h, "r_cached") == NULL);
    uint64_t b_open2 = cc_snap_hub_gen(h);
    CHECK_INT(cc_snap_load_timeline_precache(h, db, "r_cached", 50, b_open2, &res), 0);
    CHECK(res.gen > b_open2);
    CHECK_INT(cc_snap_timeline_publish(h, mk_tl("r_cached", 1, 5), b_open1), 0);

    cc_snap_hub_free(h);
    cc_db_close(db);
    CHECK_INT(cc_snap_test_live(), live0);
}

/* 回归：真实双线程（cache_worker + worker）并发 open 未缓存与已缓存房间，均须到达 SERVER 快照且不永久转圈 */
void test_snap_open_room_concurrent_cache_and_server(void) {
    long live0 = cc_snap_test_live();
    fresh();
    cc_db *db = NULL;
    CHECK_INT(cc_db_open(g_dir, g_uid, &db), 0);
    if (db) {
        char m1[512];
        const char *page[1] = {msg_json(m1, sizeof m1, "r_cached", "old-1", 1)};
        CHECK_INT(cc_db_msgs_replace(db, "r_cached", page, 1, false, 1), 0);
        cc_db_close(db);
    }
    cc_mutex_init(&g_slow_mu);
    cc_cond_init(&g_slow_cv);
    g_block_devices = g_in_slow = g_release_slow = false;
    g_delay_room_msgs = true;
    testsrv_handler = snap_srv;
    testsrv_handler_user = NULL;
    int port = 0;
    testsrv *s = testsrv_start(SRV_HTTP_FN, &port);
    CHECK(s != NULL);
    if (!s) {
        g_delay_room_msgs = false;
        cc_cond_destroy(&g_slow_cv);
        cc_mutex_destroy(&g_slow_mu);
        return;
    }
    char base[64];
    snprintf(base, sizeof base, "http://127.0.0.1:%d", port);
    swaker w;
    cc_mutex_init(&w.mu);
    cc_cond_init(&w.cv);
    w.wakes = 0;
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = base;
    cfg.platform = "windows";
    cfg.app_version = "4.0.21";
    cfg.ui_language = "es";
    cfg.data_dir = g_dir;
    cfg.wake = sw_wake;
    cfg.wake_user = &w;
    cc_core *c = cc_core_create(&cfg);
    CHECK(c != NULL);
    if (c) {
        CHECK_INT(swait(c, &w, cc_auth_login(c, "alice", "pw"), 5000), CC_EV_DONE);
        const char *rooms[2] = {"r_empty", "r_cached"};
        for (int i = 0; i < 2; i++) {
            /* 模拟 bridge_core.c:open_room：连续投递 cache_worker 与 worker */
            cc_req rc_cache = cc_timeline_load_cached(c, rooms[i], 50);
            cc_req rc_open = cc_timeline_open(c, rooms[i]);
            CHECK(rc_cache != 0 && rc_open != 0);
            CHECK_INT(swait(c, &w, rc_open, 5000), CC_EV_DONE);
            const cc_timeline_view *tv = cc_timeline_acquire(c, rooms[i]);
            CHECK(tv != NULL);
            if (tv) {
                CHECK_INT(tv->source, CC_VIEW_SRC_SERVER);
                CHECK((tv->flags & CC_VIEW_LOADING) == 0);
                CHECK(tv->count >= 1);
                CHECK_STR(tv->items[tv->count - 1].msg.id, "srv-1");
            }
            cc_timeline_release(tv);
            cc_timeline_close(c, rooms[i]);
        }
        cc_core_destroy(c);
    }
    g_delay_room_msgs = false;
    testsrv_stop(s, NULL);
    CHECK_INT(cc_snap_test_live(), live0);
    cc_cond_destroy(&w.cv);
    cc_mutex_destroy(&w.mu);
    cc_cond_destroy(&g_slow_cv);
    cc_mutex_destroy(&g_slow_mu);
}
