/* 账号本地数据层（022 T078）：会话表、消息去重与待发合并、截断、不落盘规则、草稿、翻译缓存、容量与淘汰、
 * 崩溃后重开、存储线程串行化（多线程并发）、经核心的账号级偏好接口与事件、1 万条会话的读写性能。
 * 测试目录在可执行文件旁的 db-test/，每个用例开始前清空。 */
#include <stdint.h>
#include <stdlib.h>

#include "../include/chatly_core.h"
#include "../src/db.h"
#include "../src/fileio.h"
#include "../src/kvlog.h"
#include "../src/store.h"
#include "../src/thread.h"
#include "test.h"

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

static char g_dir[1024];

static const char *fresh(void) {
    snprintf(g_dir, sizeof g_dir, "%s" SEP ".." SEP "db-test", t_fixtures_dir);
    cc_path_remove_tree(g_dir);
    CHECK_INT(cc_path_mkdirs(g_dir), 0);
    return g_dir;
}

static cc_db *open_db(const char *account) {
    cc_db *db = NULL;
    CHECK_INT(cc_db_open(g_dir, account, &db), 0);
    return db;
}

/* 账号目录里某个文件的路径（名字已按 store 规则编码时直接用） */
static void acct_file(char *out, size_t cap, const char *account, const char *file) {
    char enc[66];
    cc_store_encode_name(account, enc);
    snprintf(out, cap, "%s" SEP "accounts" SEP "%s" SEP "%s", g_dir, enc, file);
}

/* 服务端消息 JSON：created_at 用第 sec 秒 + us 微秒 */
static char *msg_json(char *buf, size_t cap, const char *room, const char *id, int sec, int us, const char *text) {
    snprintf(buf, cap,
             "{\"id\":\"%s\",\"room_id\":\"%s\",\"sender_id\":\"u1\",\"content\":\"%s\",\"message_type\":\"text\","
             "\"created_at\":\"2026-12-06T10:%02d:%02d.%06d+00:00\",\"is_deleted\":false,\"parts\":[]}",
             id, room, text, sec / 60, sec % 60, us);
    return buf;
}

static int64_t at_us(int sec, int us) {
    char b[64];
    snprintf(b, sizeof b, "2026-12-06T10:%02d:%02d.%06d+00:00", sec / 60, sec % 60, us);
    return cc_db_time_us(b);
}

static char *chat_json(char *buf, size_t cap, const char *room, const char *name, const char *last) {
    if (last)
        snprintf(buf, cap,
                 "{\"room_id\":\"%s\",\"name\":\"%s\",\"room_type\":\"private\",\"unread_count\":0,\"translate_mode\":0,"
                 "\"last_message\":{\"id\":\"m1\",\"content\":\"%s\",\"message_type\":\"text\","
                 "\"created_at\":\"2026-12-06T10:00:00Z\"}}",
                 room, name, last);
    else
        snprintf(buf, cap, "{\"room_id\":\"%s\",\"name\":\"%s\",\"room_type\":\"group\",\"unread_count\":0,\"translate_mode\":0}",
                 room, name);
    return buf;
}

static bool memmem_s(const char *hay, size_t n, const char *needle) {
    size_t m = strlen(needle);
    for (size_t i = 0; i + m <= n; i++)
        if (memcmp(hay + i, needle, m) == 0) return true;
    return false;
}

#define LID1 "local-0b7a2c44-1f0e-4d8a-9c31-2f5d6e7a8b90"
#define LID2 "local-4f1e8d2a-7b3c-4a9d-8e21-9c0b1a2d3e4f"

/* ---------------------------------------------------------------- 时间 */

void test_db_time_us(void) {
    CHECK(cc_db_time_us("2026-12-06T10:00:00.123456+00:00") == 1796551200123456LL);
    CHECK(cc_db_time_us("2026-12-06T10:00:00.123+00:00") == 1796551200123000LL);
    CHECK(cc_db_time_us("2026-12-06T10:00:00Z") == 1796551200000000LL);
    CHECK(cc_db_time_us("2026-12-06T18:00:00.000001+08:00") == 1796551200000001LL);
    CHECK(cc_db_time_us("2026-12-06T10:00:00.1234567Z") == 1796551200123456LL); /* 超过 6 位截断 */
    CHECK(cc_db_time_us("bad") == 0);
    CHECK(cc_db_time_us(NULL) == 0);
    /* 截断点取两者较晚的 */
    CHECK(cc_db_chat_cutoff_us("{\"room_id\":\"r\",\"history_cleared_at\":\"2026-12-06T10:00:00.000002Z\","
                               "\"chat_deleted_at\":\"2026-12-06T10:00:00.000001Z\"}") == 1796551200000002LL);
    CHECK(cc_db_chat_cutoff_us("{\"room_id\":\"r\",\"chat_deleted_at\":\"2026-12-06T10:00:01Z\"}") == 1796551201000000LL);
    CHECK(cc_db_chat_cutoff_us("{\"room_id\":\"r\"}") == 0);
    CHECK(cc_db_chat_cutoff_us("not json") == 0);
}

/* ---------------------------------------------------------------- 会话表 */

void test_db_chats(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    char a[512], b[512], c2[512], bad[512];
    cc_db_chat_in in[4] = {
        { "r1", chat_json(a, sizeof a, "r1", "A", "hola") },
        { "r2", chat_json(b, sizeof b, "r2", "B", NULL) },
        { "r1", chat_json(c2, sizeof c2, "r1", "A-dup", NULL) }, /* 重复：取第一个 */
        { "r3", "{\"room_id\":\"r3\",\"name\":\"C\"}" },
    };
    size_t w = 0;
    CHECK_INT(cc_db_chats_replace(db, in, 4, 111, &w), 0);
    CHECK_INT(w, 3);
    /* 同样的列表再写一次：一行都不重写 */
    CHECK_INT(cc_db_chats_replace(db, in, 4, 222, &w), 0);
    CHECK_INT(w, 0);
    /* 不合法的一行让整批失败且不改动 */
    cc_db_chat_in bad_in[2] = { { "r9", "{\"room_id\":\"r9\"}" }, { "r8", chat_json(bad, sizeof bad, "rX", "X", NULL) } };
    CHECK_INT(cc_db_chats_replace(db, bad_in, 2, 333, NULL), CC_ERR_INVALID);
    cc_db_chat_in bad2[1] = { { "r9", "[1]" } };
    CHECK_INT(cc_db_chats_replace(db, bad2, 1, 333, NULL), CC_ERR_INVALID);
    cc_db_chat_in bad3[1] = { { "", "{\"room_id\":\"\"}" } };
    CHECK_INT(cc_db_chats_replace(db, bad3, 1, 333, NULL), CC_ERR_INVALID);
    cc_db_chat *rows = NULL;
    size_t n = 0;
    int64_t va = 0;
    CHECK_INT(cc_db_chats_load(db, &rows, &n, &va), 0);
    CHECK_INT(n, 3);
    CHECK_INT(va, 222);
    if (n == 3) {
        CHECK_STR(rows[0].room_id, "r1");
        CHECK(strstr(rows[0].json, "\"A\"") && strstr(rows[0].json, "hola")); /* 持久化模式保留 last_message */
        CHECK_STR(rows[1].room_id, "r2");
        CHECK_STR(rows[2].room_id, "r3");
        CHECK_INT(rows[2].pos, 2);
    }
    cc_db_chats_free(rows, n);
    /* 新列表：r3 移到最前、r2 消失 */
    cc_db_chat_in in2[2] = { { "r3", "{\"room_id\":\"r3\",\"name\":\"C\"}" }, { "r1", a } };
    CHECK_INT(cc_db_chats_replace(db, in2, 2, 444, &w), 0);
    CHECK_INT(w, 2); /* 位置变了 */
    CHECK_INT(cc_db_chat_put(db, "r5", -1, "{\"room_id\":\"r5\",\"name\":\"E\"}"), 0);
    CHECK_INT(cc_db_chat_put(db, "r5", -1, "{\"room_id\":\"r6\"}"), CC_ERR_INVALID);
    CHECK_INT(cc_db_chat_remove(db, "r1"), 0);
    CHECK_INT(cc_db_chat_remove(db, "nope"), 0);
    cc_db_close(db);

    db = open_db("u1");
    if (!db) return;
    CHECK_INT(cc_db_chats_load(db, &rows, &n, &va), 0);
    CHECK_INT(n, 2);
    CHECK_INT(va, 444);
    if (n == 2) {
        CHECK_STR(rows[0].room_id, "r5");
        CHECK_STR(rows[1].room_id, "r3");
    }
    cc_db_chats_free(rows, n);
    cc_db_close(db);
    /* 账号隔离：另一个账号看不到 */
    db = open_db("u2");
    if (!db) return;
    CHECK_INT(cc_db_chats_load(db, &rows, &n, &va), 0);
    CHECK_INT(n, 0);
    CHECK_INT(va, 0);
    cc_db_close(db);
}

/* ---------------------------------------------------------------- 消息：去重、分页、缓存建立规则 */

void test_db_msgs_dedup_paging(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    char j[20][512];
    const char *page[20];
    for (int i = 0; i < 10; i++) {
        char id[16];
        snprintf(id, sizeof id, "m%02d", i);
        page[i] = msg_json(j[i], sizeof j[i], "r1", id, i, 0, "x");
    }
    /* 没有缓存状态时增量不写（避免假缓存） */
    CHECK_INT(cc_db_msgs_apply(db, "r1", page, 2, NULL, 0, -1), 0);
    cc_db_msg *rows = NULL;
    size_t n = 0;
    cc_db_room_info info;
    CHECK_INT(cc_db_msgs_latest(db, "r1", 50, &rows, &n, &info), 0);
    CHECK_INT(n, 0);
    CHECK(!info.cached);
    /* 整页替换：页内重复 ID 只留一条 */
    page[10] = msg_json(j[10], sizeof j[10], "r1", "m05", 5, 0, "dup");
    CHECK_INT(cc_db_msgs_replace(db, "r1", page, 11, true, 777), 0);
    CHECK_INT(cc_db_msgs_latest(db, "r1", 50, &rows, &n, &info), 0);
    CHECK_INT(n, 10);
    CHECK(info.cached && info.has_more);
    CHECK_INT(info.validated_at_ms, 777);
    CHECK_INT(info.confirmed, 10);
    if (n == 10) {
        CHECK_STR(rows[0].id, "m00");
        CHECK_STR(rows[9].id, "m09");
        CHECK(rows[5].json && strstr(rows[5].json, "dup") != NULL); /* 后写的覆盖 */
        CHECK(rows[3].sort_us == at_us(3, 0));
        CHECK_INT(rows[3].state, CC_DB_SENT);
        CHECK(rows[3].local_id == NULL);
    }
    cc_db_msgs_free(rows, n);
    /* 增量：重复广播同一条只覆盖；同一时刻的两条按 ID 排 */
    const char *up[3];
    char u0[512], u1[512], u2[512];
    up[0] = msg_json(u0, sizeof u0, "r1", "m09", 9, 0, "edited");
    up[1] = msg_json(u1, sizeof u1, "r1", "m10b", 10, 0, "y");
    up[2] = msg_json(u2, sizeof u2, "r1", "m10a", 10, 0, "y");
    const char *dels[1] = { "m00" };
    CHECK_INT(cc_db_msgs_apply(db, "r1", up, 3, dels, 1, 0), 0);
    CHECK_INT(cc_db_msgs_apply(db, "r1", up, 3, NULL, 0, -1), 0);
    CHECK_INT(cc_db_msgs_latest(db, "r1", 3, &rows, &n, &info), 0);
    CHECK_INT(n, 3);
    CHECK(!info.has_more);
    CHECK_INT(info.confirmed, 11);
    if (n == 3) {
        CHECK_STR(rows[0].id, "m09");
        CHECK(strstr(rows[0].json, "edited") != NULL);
        CHECK_STR(rows[1].id, "m10a");
        CHECK_STR(rows[2].id, "m10b");
    }
    /* 往前翻页：严格早于 (sort, id) */
    cc_db_msg *older = NULL;
    size_t no = 0;
    if (n == 3) {
        CHECK_INT(cc_db_msgs_before(db, "r1", rows[2].sort_us, rows[2].id, 2, &older, &no), 0);
        CHECK_INT(no, 2);
        if (no == 2) {
            CHECK_STR(older[0].id, "m09");
            CHECK_STR(older[1].id, "m10a");
        }
        cc_db_msgs_free(older, no);
    }
    cc_db_msgs_free(rows, n);
    CHECK_INT(cc_db_msgs_before(db, "r1", at_us(3, 0), "m03", 100, &older, &no), 0);
    CHECK_INT(no, 2); /* m01 m02（m00 已删） */
    if (no == 2) CHECK_STR(older[0].id, "m01");
    cc_db_msgs_free(older, no);
    /* 不合法：房间不符、服务端行占用本地前缀、不是对象 */
    char bad[512];
    const char *b1[1] = { msg_json(bad, sizeof bad, "r2", "m99", 1, 0, "x") };
    CHECK_INT(cc_db_msgs_apply(db, "r1", b1, 1, NULL, 0, -1), CC_ERR_INVALID);
    const char *b2[1] = { "{\"id\":\"" LID1 "\",\"created_at\":\"2026-12-06T10:00:00Z\"}" };
    CHECK_INT(cc_db_msgs_replace(db, "r1", b2, 1, false, 1), CC_ERR_INVALID);
    const char *b3[1] = { "[]" };
    CHECK_INT(cc_db_msgs_apply(db, "r1", b3, 1, NULL, 0, -1), CC_ERR_INVALID);
    const char *b4[1] = { "{\"id\":\"a\\u0000b\"}" };
    CHECK_INT(cc_db_msgs_apply(db, "r1", b4, 1, NULL, 0, -1), CC_ERR_INVALID);
    cc_db_msg one;
    CHECK_INT(cc_db_msg_get(db, "r1", "m02", &one), 0);
    CHECK_STR(one.id, "m02");
    cc_db_msg_clear(&one);
    CHECK_INT(cc_db_msg_get(db, "r1", "zzz", &one), 1);
    CHECK_INT(cc_db_msg_get(db, "nope", "m02", &one), 1);
    /* 新的一页里没有的已确认行删除 */
    CHECK_INT(cc_db_msgs_replace(db, "r1", page + 1, 3, true, 2), 0);
    CHECK_INT(cc_db_msgs_latest(db, "r1", 100, &rows, &n, &info), 0);
    CHECK_INT(n, 3);
    CHECK_INT(info.validated_at_ms, 2);
    cc_db_msgs_free(rows, n);
    /* 服务端最新一页为空：不留空缓存、删文件 */
    CHECK_INT(cc_db_msgs_replace(db, "r9", page, 1, false, 1), CC_ERR_INVALID); /* room_id 不符 */
    char e0[512];
    const char *p9[1] = { msg_json(e0, sizeof e0, "r9", "m1", 1, 0, "x") };
    CHECK_INT(cc_db_msgs_replace(db, "r9", p9, 1, false, 1), 0);
    CHECK_INT(cc_db_msgs_replace(db, "r9", NULL, 0, false, 2), 0);
    CHECK_INT(cc_db_msgs_latest(db, "r9", 10, &rows, &n, &info), 0);
    CHECK(!info.cached);
    CHECK_INT(n, 0);
    char path[1200];
    acct_file(path, sizeof path, "u1", "m-r9.log");
    CHECK(!cc_path_exists(path));
    cc_db_close(db);
    /* 重开后一致 */
    db = open_db("u1");
    if (!db) return;
    CHECK_INT(cc_db_msgs_latest(db, "r1", 100, &rows, &n, &info), 0);
    CHECK_INT(n, 3);
    CHECK(info.cached && info.has_more);
    cc_db_msgs_free(rows, n);
    cc_db_close(db);
}

/* ---------------------------------------------------------------- 待发行与回执合并 */

static char *pending_json(char *buf, size_t cap, const char *room, const char *lid, int sec) {
    return msg_json(buf, cap, room, lid, sec, 0, "pending");
}

void test_db_pending_confirm(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    char p1[512], p2[512], s1[512], s2[512], pg[512];
    const char *page[1] = { msg_json(pg, sizeof pg, "r1", "m01", 1, 0, "old") };
    CHECK_INT(cc_db_msgs_replace(db, "r1", page, 1, false, 1), 0);
    /* local_id 格式与 JSON id 一致性 */
    CHECK_INT(cc_db_msg_put_pending(db, "r1", "local-xyz", CC_DB_SENDING, pending_json(p1, sizeof p1, "r1", "local-xyz", 5)),
              CC_ERR_INVALID);
    CHECK_INT(cc_db_msg_put_pending(db, "r1", "local-00000000-0000-0000-0000-000000000000", CC_DB_SENDING,
                                    pending_json(p1, sizeof p1, "r1", "local-00000000-0000-0000-0000-000000000000", 5)),
              CC_ERR_INVALID);
    CHECK_INT(cc_db_msg_put_pending(db, "r1", LID1, CC_DB_SENDING, pending_json(p1, sizeof p1, "r1", LID2, 5)), CC_ERR_INVALID);
    CHECK_INT(cc_db_msg_put_pending(db, "r1", LID1, CC_DB_SENT, pending_json(p1, sizeof p1, "r1", LID1, 5)), CC_ERR_INVALID);
    CHECK_INT(cc_db_msg_put_pending(db, "r1", LID1, CC_DB_SENDING, pending_json(p1, sizeof p1, "r1", LID1, 5)), 0);
    CHECK_INT(cc_db_msg_put_pending(db, "r2", LID2, CC_DB_SENDING, pending_json(p2, sizeof p2, "r2", LID2, 6)), 0);
    CHECK_INT(cc_db_msg_set_state(db, "r1", LID1, CC_DB_FAILED), 0);
    CHECK_INT(cc_db_msg_set_state(db, "r1", LID2, CC_DB_FAILED), 1);
    char **ob = NULL;
    size_t on = 0;
    CHECK_INT(cc_db_outbox(db, &ob, &on), 0);
    CHECK_INT(on, 2);
    cc_db_strings_free(ob, 2 * on);
    cc_db_close(db);

    /* 重启后待发行还在，状态保留 */
    db = open_db("u1");
    if (!db) return;
    cc_db_msg *rows = NULL;
    size_t n = 0;
    cc_db_room_info info;
    CHECK_INT(cc_db_msgs_latest(db, "r1", 10, &rows, &n, &info), 0);
    CHECK_INT(n, 2);
    CHECK_INT(info.pending, 1);
    if (n == 2) {
        CHECK_STR(rows[1].id, LID1);
        CHECK_INT(rows[1].state, CC_DB_FAILED);
        CHECK_STR(rows[1].local_id, LID1);
    }
    cc_db_msgs_free(rows, n);
    /* 回执：本地行换成服务端行，记下 local_id；待发索引同步删除 */
    CHECK_INT(cc_db_msg_confirm(db, "r1", LID1, msg_json(s1, sizeof s1, "r1", "srv-1", 7, 0, "pending")), 0);
    CHECK_INT(cc_db_msgs_latest(db, "r1", 10, &rows, &n, &info), 0);
    CHECK_INT(n, 2);
    CHECK_INT(info.pending, 0);
    if (n == 2) {
        CHECK_STR(rows[1].id, "srv-1");
        CHECK_INT(rows[1].state, CC_DB_SENT);
        CHECK_STR(rows[1].local_id, LID1);
    }
    cc_db_msgs_free(rows, n);
    /* 广播先到：服务端行已在，回执后仍只有一行 */
    const char *bc[1] = { msg_json(s2, sizeof s2, "r2", "srv-2", 8, 0, "pending") };
    CHECK_INT(cc_db_msgs_replace(db, "r2", bc, 1, false, 1), 0); /* r2 建立缓存后广播落入 */
    CHECK_INT(cc_db_msgs_latest(db, "r2", 10, &rows, &n, &info), 0);
    CHECK_INT(n, 2); /* 待发 + 广播 */
    cc_db_msgs_free(rows, n);
    CHECK_INT(cc_db_msg_confirm(db, "r2", LID2, s2), 0);
    CHECK_INT(cc_db_msgs_latest(db, "r2", 10, &rows, &n, &info), 0);
    CHECK_INT(n, 1);
    if (n == 1) CHECK_STR(rows[0].id, "srv-2");
    cc_db_msgs_free(rows, n);
    CHECK_INT(cc_db_outbox(db, &ob, &on), 0);
    CHECK_INT(on, 0);
    cc_db_strings_free(ob, 2 * on);
    /* 服务端 ID 不能是本地前缀 */
    char bad[512];
    CHECK_INT(cc_db_msg_confirm(db, "r2", LID2, msg_json(bad, sizeof bad, "r2", LID1, 9, 0, "x")), CC_ERR_INVALID);
    /* 丢弃待发行（apply 删除）同时清索引 */
    CHECK_INT(cc_db_msg_put_pending(db, "r2", LID1, CC_DB_UNCERTAIN, pending_json(p1, sizeof p1, "r2", LID1, 9)), 0);
    const char *dels[1] = { LID1 };
    CHECK_INT(cc_db_msgs_apply(db, "r2", NULL, 0, dels, 1, -1), 0);
    CHECK_INT(cc_db_outbox(db, &ob, &on), 0);
    CHECK_INT(on, 0);
    cc_db_strings_free(ob, 2 * on);
    cc_db_close(db);
}

/* 回执两步之间崩溃：服务端行已写、本地行与索引还在 → 重开后自动去掉本地行 */
void test_db_confirm_crash(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    char p1[512], s1[512], s0[512];
    const char *pg[1] = { msg_json(s0, sizeof s0, "r1", "m0", 1, 0, "zero") };
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg, 1, false, 1), 0); /* 有缓存的会话回执才写服务端行 */
    CHECK_INT(cc_db_msg_put_pending(db, "r1", LID1, CC_DB_SENDING, pending_json(p1, sizeof p1, "r1", LID1, 5)), 0);
    cc_db_test_crash_after_confirm_put(db);
    CHECK_INT(cc_db_msg_confirm(db, "r1", LID1, msg_json(s1, sizeof s1, "r1", "srv-1", 6, 0, "pending")), 0);
    cc_db_msg one;
    CHECK_INT(cc_db_msg_get(db, "r1", LID1, &one), 0); /* 崩溃现场：两行都在 */
    cc_db_msg_clear(&one);
    cc_db_close(db);
    db = open_db("u1");
    if (!db) return;
    cc_db_msg *rows = NULL;
    size_t n = 0;
    cc_db_room_info info;
    CHECK_INT(cc_db_msgs_latest(db, "r1", 10, &rows, &n, &info), 0);
    CHECK_INT(n, 2);
    if (n == 2) {
        CHECK_STR(rows[1].id, "srv-1");
        CHECK_STR(rows[1].local_id, LID1);
    }
    cc_db_msgs_free(rows, n);
    char **ob = NULL;
    size_t on = 0;
    CHECK_INT(cc_db_outbox(db, &ob, &on), 0);
    CHECK_INT(on, 0);
    cc_db_strings_free(ob, 2 * on);
    cc_db_close(db);
}

/* ---------------------------------------------------------------- 截断 */

void test_db_truncate(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    char j[6][512], p1[512];
    const char *page[6];
    /* m1@1s.000000、m2@2s.000001、m3@2s.000002、m4@3s、m5@4s、m6@5s */
    page[0] = msg_json(j[0], sizeof j[0], "r1", "m1", 1, 0, "a");
    page[1] = msg_json(j[1], sizeof j[1], "r1", "m2", 2, 1, "b");
    page[2] = msg_json(j[2], sizeof j[2], "r1", "m3", 2, 2, "c");
    page[3] = msg_json(j[3], sizeof j[3], "r1", "m4", 3, 0, "d");
    page[4] = msg_json(j[4], sizeof j[4], "r1", "m5", 4, 0, "e");
    page[5] = msg_json(j[5], sizeof j[5], "r1", "m6", 5, 0, "f");
    CHECK_INT(cc_db_msgs_replace(db, "r1", page, 6, true, 1), 0);
    /* 待发行在截断点之前（本机时钟偏慢）也不删 */
    CHECK_INT(cc_db_msg_put_pending(db, "r1", LID1, CC_DB_FAILED, pending_json(p1, sizeof p1, "r1", LID1, 0)), 0);
    /* 翻译缓存：m2 的会随截断删除，m5 的保留 */
    cc_db_tr_key k2 = { "r1", "m2", "b", "es", "zh", "srv", at_us(2, 1), false };
    cc_db_tr_key k5 = { "r1", "m5", "e", "es", "zh", "srv", at_us(4, 0), false };

    CHECK_INT(cc_db_tr_put(db, &k2, "{\"text\":\"乙\"}"), 0);
    CHECK_INT(cc_db_tr_put(db, &k5, "{\"text\":\"戊\"}"), 0);
    size_t removed = 9;
    CHECK_INT(cc_db_msgs_truncate(db, "r1", 0, &removed), 0); /* 0：不截断 */
    CHECK_INT(removed, 0);
    /* cutoff = m2 的时刻：m1、m2 删除（<=），m3 晚 1 微秒保留 */
    CHECK_INT(cc_db_msgs_truncate(db, "r1", at_us(2, 1), &removed), 0);
    CHECK_INT(removed, 2);
    cc_db_msg *rows = NULL;
    size_t n = 0;
    cc_db_room_info info;
    CHECK_INT(cc_db_msgs_latest(db, "r1", 10, &rows, &n, &info), 0);
    CHECK_INT(n, 5);
    CHECK(info.cached && !info.has_more); /* 更早的已被服务端隐藏 */
    if (n == 5) {
        CHECK_STR(rows[0].id, LID1);
        CHECK_STR(rows[1].id, "m3");
    }
    cc_db_msgs_free(rows, n);
    char *t = NULL;
    CHECK_INT(cc_db_tr_get(db, &k2, &t), 1);
    CHECK_INT(cc_db_tr_get(db, &k5, &t), 0);
    free(t);
    /* 删除聊天晚于全部：已确认行全删、缓存状态去掉，待发行留下 */
    CHECK_INT(cc_db_msgs_truncate(db, "r1", at_us(59, 0), &removed), 0);
    CHECK_INT(removed, 4);
    CHECK_INT(cc_db_msgs_latest(db, "r1", 10, &rows, &n, &info), 0);
    CHECK_INT(n, 1);
    CHECK(!info.cached);
    cc_db_msgs_free(rows, n);
    CHECK_INT(cc_db_tr_get(db, &k5, &t), 1);
    /* 没有日志的会话 */
    CHECK_INT(cc_db_msgs_truncate(db, "nope", at_us(1, 0), &removed), 0);
    CHECK_INT(removed, 0);
    /* 会话清空：消息、待发、翻译都删 */
    CHECK_INT(cc_db_tr_put(db, &k5, "{\"text\":\"戊\"}"), 0);
    CHECK_INT(cc_db_room_clear(db, "r1"), 0);
    CHECK_INT(cc_db_msgs_latest(db, "r1", 10, &rows, &n, &info), 0);
    CHECK_INT(n, 0);
    CHECK_INT(cc_db_tr_get(db, &k5, &t), 1);
    char **ob = NULL;
    size_t on = 0;
    CHECK_INT(cc_db_outbox(db, &ob, &on), 0);
    CHECK_INT(on, 0);
    cc_db_strings_free(ob, 2 * on);
    cc_db_close(db);
}

/* ---------------------------------------------------------------- 不落盘规则 */

void test_db_no_persist(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    char m1[512], p1[512], c1[512], c2[512];
    CHECK(cc_db_persist(db));
    /* 加密消息任何模式下都不写，并删掉同 ID 的旧行 */
    const char *pg[2] = { msg_json(m1, sizeof m1, "r1", "m1", 1, 0, "plain"),
                          "{\"id\":\"m2\",\"room_id\":\"r1\",\"content\":\"\",\"encrypted_content\":\"QUJD\","
                          "\"created_at\":\"2026-12-06T10:00:02Z\"}" };
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg, 2, false, 1), 0);
    const char *enc1[1] = { "{\"id\":\"m1\",\"room_id\":\"r1\",\"content\":\"\",\"encryption_metadata\":{\"alg\":\"x\"},"
                            "\"created_at\":\"2026-12-06T10:00:01Z\"}" };
    cc_db_msg *rows = NULL;
    size_t n = 0;
    CHECK_INT(cc_db_msgs_latest(db, "r1", 10, &rows, &n, NULL), 0);
    CHECK_INT(n, 1);
    cc_db_msgs_free(rows, n);
    CHECK_INT(cc_db_msgs_apply(db, "r1", enc1, 1, NULL, 0, -1), 0);
    CHECK_INT(cc_db_msgs_latest(db, "r1", 10, &rows, &n, NULL), 0);
    CHECK_INT(n, 0);
    cc_db_msgs_free(rows, n);
    /* 会话的已确认行删光后缓存状态随之去掉（与 Flutter applyChanges 一致），增量不再写 */
    cc_db_room_info ri;
    CHECK_INT(cc_db_msgs_latest(db, "r1", 10, &rows, &n, &ri), 0);
    CHECK(!ri.cached);
    cc_db_msgs_free(rows, n);
    /* encryption_metadata 为 null、encrypted_content 为空串不算加密 */
    const char *notenc[1] = { "{\"id\":\"m3\",\"room_id\":\"r1\",\"content\":\"p\",\"encryption_metadata\":null,"
                              "\"encrypted_content\":\"\",\"created_at\":\"2026-12-06T10:00:03Z\"}" };
    CHECK_INT(cc_db_msgs_replace(db, "r1", notenc, 1, false, 1), 0);
    CHECK_INT(cc_db_msgs_latest(db, "r1", 10, &rows, &n, NULL), 0);
    CHECK_INT(n, 1);
    cc_db_msgs_free(rows, n);
    /* 准备：消息、待发、翻译、带 last_message 的会话 */
    CHECK_INT(cc_db_msg_put_pending(db, "r1", LID1, CC_DB_SENDING, pending_json(p1, sizeof p1, "r1", LID1, 5)), 0);
    cc_db_tr_key k = { "r1", "m3", "p", NULL, "es", NULL };
    CHECK_INT(cc_db_tr_put(db, &k, "{\"text\":\"t\"}"), 0);
    cc_db_chat_in in[2] = { { "r1", chat_json(c1, sizeof c1, "r1", "A", "secreto") }, { "r2", chat_json(c2, sizeof c2, "r2", "B", NULL) } };
    CHECK_INT(cc_db_chats_replace(db, in, 2, 5, NULL), 0);
    CHECK_INT(cc_db_draft_set(db, "r1", "borrador", NULL), 0);

    /* 切到 relay-only / e2ee：全部消息、待发、翻译删除；会话去掉 last_message；草稿保留 */
    CHECK_INT(cc_db_set_persist(db, false), 0);
    CHECK(!cc_db_persist(db));
    CHECK_INT(cc_db_test_open_logs(db), 0);
    CHECK_INT(cc_db_msgs_latest(db, "r1", 10, &rows, &n, NULL), 0);
    CHECK_INT(n, 0);
    char *t = NULL;
    CHECK_INT(cc_db_tr_get(db, &k, &t), 1);
    /* 这期间的写入都不落盘 */
    const char *pg2[1] = { m1 };
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg2, 1, false, 1), 0);
    CHECK_INT(cc_db_msg_put_pending(db, "r1", LID2, CC_DB_SENDING, pending_json(p1, sizeof p1, "r1", LID2, 6)), 0);
    char s1[512];
    CHECK_INT(cc_db_msg_confirm(db, "r1", LID2, msg_json(s1, sizeof s1, "r1", "srv", 7, 0, "x")), 0);
    CHECK_INT(cc_db_tr_put(db, &k, "{\"text\":\"t\"}"), 0);
    CHECK_INT(cc_db_chat_put(db, "r3", 9, chat_json(c1, sizeof c1, "r3", "C", "otro secreto")), 0);
    cc_db_close(db);

    /* 重开：模式记住了；磁盘上确实没有消息日志，会话里没有消息正文 */
    char path[1200];
    acct_file(path, sizeof path, "u1", "m-r1.log");
    CHECK(!cc_path_exists(path));
    db = open_db("u1");
    if (!db) return;
    CHECK(!cc_db_persist(db));
    CHECK_INT(cc_db_msgs_latest(db, "r1", 10, &rows, &n, NULL), 0);
    CHECK_INT(n, 0);
    CHECK_INT(cc_db_tr_get(db, &k, &t), 1);
    CHECK_INT(cc_db_tr_count(db), 0);
    char **ob = NULL;
    size_t on = 0;
    CHECK_INT(cc_db_outbox(db, &ob, &on), 0);
    CHECK_INT(on, 0);
    cc_db_strings_free(ob, 2 * on);
    cc_db_chat *ch = NULL;
    size_t cn = 0;
    CHECK_INT(cc_db_chats_load(db, &ch, &cn, NULL), 0);
    CHECK_INT(cn, 3);
    for (size_t i = 0; i < cn; i++) {
        CHECK(strstr(ch[i].json, "last_message") == NULL);
        CHECK(strstr(ch[i].json, "secreto") == NULL);
    }
    cc_db_chats_free(ch, cn);
    cc_db_close(db);
    /* 磁盘上找不到消息正文：会话日志里被覆盖的旧记录也已压实掉；账号目录里没有消息日志 */
    char *all = NULL;
    size_t al = 0;
    acct_file(path, sizeof path, "u1", "chats.log");
    CHECK_INT(cc_file_read_all(path, 0, &all, &al), 0);
    CHECK(all && !memmem_s(all, al, "secreto"));
    free(all);
    acct_file(path, sizeof path, "u1", "translations.log");
    all = NULL;
    if (cc_file_read_all(path, 0, &all, &al) == 0) CHECK(!memmem_s(all, al, "\"t\""));
    free(all);
    db = open_db("u1");
    if (!db) return;
    char *d = cc_db_draft_get(db, "r1");
    CHECK_STR(d, "borrador");
    free(d);
    /* 回到持久化：可以再写 */
    CHECK_INT(cc_db_set_persist(db, true), 0);
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg2, 1, false, 1), 0);
    CHECK_INT(cc_db_msgs_latest(db, "r1", 10, &rows, &n, NULL), 0);
    CHECK_INT(n, 1);
    cc_db_msgs_free(rows, n);
    cc_db_close(db);
}

/* 已读镜像只在内存：不落盘模式下 replace / apply / confirm 同样维护（T032 独立复核 14：三处统一） */
void test_db_read_mirror_no_persist(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    CHECK_INT(cc_db_set_persist(db, false), 0);
    /* 不落盘时坏数据仍回 0（与改动前一致，二轮复核） */
    const char *bad[1] = { "{\"room_id\":\"r1\"}" };
    CHECK_INT(cc_db_msgs_replace(db, "r1", bad, 1, false, 1), 0);
    const char *a[1] = { "{\"id\":\"m1\",\"room_id\":\"r1\",\"content\":\"x\",\"status\":\"read\","
                         "\"created_at\":\"2026-12-06T10:00:01Z\"}" };
    CHECK_INT(cc_db_msgs_replace(db, "r1", a, 1, false, 1), 0);
    CHECK(cc_db_msg_read_known(db, "r1", "m1"));
    const char *b[1] = { "{\"id\":\"m2\",\"room_id\":\"r1\",\"content\":\"y\",\"status\":\"read\","
                         "\"created_at\":\"2026-12-06T10:00:02Z\"}" };
    CHECK_INT(cc_db_msgs_apply(db, "r1", b, 1, NULL, 0, -1), 0);
    CHECK(cc_db_msg_read_known(db, "r1", "m2"));
    char p1[512];
    CHECK_INT(cc_db_msg_put_pending(db, "r1", LID1, CC_DB_SENDING, pending_json(p1, sizeof p1, "r1", LID1, 5)), 0);
    CHECK_INT(cc_db_msg_confirm(db, "r1", LID1,
                                "{\"id\":\"m3\",\"room_id\":\"r1\",\"content\":\"z\",\"status\":\"read\","
                                "\"created_at\":\"2026-12-06T10:00:03Z\"}"),
              0);
    CHECK(cc_db_msg_read_known(db, "r1", "m3"));
    /* 仍然不落盘 */
    cc_db_msg *rows = NULL;
    size_t n = 0;
    CHECK_INT(cc_db_msgs_latest(db, "r1", 10, &rows, &n, NULL), 0);
    CHECK_INT(n, 0);
    cc_db_msgs_free(rows, n);
    cc_db_close(db);
}

/* ---------------------------------------------------------------- 草稿 */

void test_db_drafts(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    bool ch = false;
    CHECK_INT(cc_db_draft_set(db, "r1", "hola", &ch), 0);
    CHECK(ch);
    CHECK_INT(cc_db_draft_set(db, "r1", "hola", &ch), 0);
    CHECK(!ch);
    CHECK_INT(cc_db_draft_set(db, "r2", "  你好\n", &ch), 0);
    CHECK_INT(cc_db_draft_set(db, "r3", "x", &ch), 0);
    CHECK_INT(cc_db_draft_set(db, "r3", " \t\r\n", &ch), 0); /* 空白 = 删除 */
    CHECK(ch);
    CHECK(!cc_db_draft_has(db, "r3"));
    CHECK_INT(cc_db_draft_set(db, "r3", "\xe3\x80\x80\xc2\xa0\xe2\x80\x83", &ch), 0); /* 全角空格、NBSP、EM SPACE 也算空白 */
    CHECK(!ch);
    CHECK(!cc_db_draft_has(db, "r3"));
    CHECK_INT(cc_db_draft_set(db, "r3", "\xe3\x80\x80" "a", &ch), 0);
    CHECK(cc_db_draft_has(db, "r3"));
    CHECK_INT(cc_db_draft_set(db, "r3", "", &ch), 0);
    CHECK(ch);
    CHECK_INT(cc_db_draft_set(db, "r4", "\xff\xfe", &ch), CC_ERR_INVALID);
    CHECK_INT(cc_db_draft_set(db, "", "x", &ch), CC_ERR_INVALID);
    CHECK_INT(cc_db_draft_set(db, "r\x1f", "x", &ch), CC_ERR_INVALID);
    char *big = malloc(CC_DB_DRAFT_MAX + 2);
    if (big) {
        memset(big, 'a', CC_DB_DRAFT_MAX + 1);
        big[CC_DB_DRAFT_MAX + 1] = 0;
        CHECK_INT(cc_db_draft_set(db, "r5", big, &ch), CC_ERR_TOO_BIG);
        big[CC_DB_DRAFT_MAX] = 0;
        CHECK_INT(cc_db_draft_set(db, "r5", big, &ch), 0);
        free(big);
    }
    CHECK_INT(cc_db_drafts_count(db), 3);
    char *d = cc_db_draft_get(db, "r2");
    CHECK_STR(d, "  你好\n"); /* 原样保存（只用去空白判断是否为空） */
    free(d);
    CHECK(cc_db_draft_get(db, "nope") == NULL);
    CHECK_INT(cc_db_flush(db), 0);
    cc_db_close(db);
    db = open_db("u1");
    if (!db) return;
    CHECK_INT(cc_db_drafts_count(db), 3);
    d = cc_db_draft_get(db, "r1");
    CHECK_STR(d, "hola");
    free(d);
    /* 清空后立即再写：顺序与调用一致 */
    CHECK_INT(cc_db_drafts_clear(db), 0);
    CHECK_INT(cc_db_draft_set(db, "r9", "nuevo", NULL), 0);
    CHECK_INT(cc_db_drafts_count(db), 1);
    cc_db_close(db);
    db = open_db("u1");
    if (!db) return;
    CHECK_INT(cc_db_drafts_count(db), 1);
    CHECK(cc_db_draft_has(db, "r9"));
    /* 关闭前排队的写入会执行完（close 之前不 flush） */
    for (int i = 0; i < 200; i++) {
        char room[16];
        snprintf(room, sizeof room, "q%03d", i);
        CHECK_INT(cc_db_draft_set(db, room, "t", NULL), 0);
    }
    cc_db_close(db);
    db = open_db("u1");
    if (!db) return;
    CHECK_INT(cc_db_drafts_count(db), 201);
    /* 账号级偏好：只改自动翻译也会落盘；无变化不报变化；非法不改 */
    bool at = true;
    char lang[16];
    cc_db_user_prefs_get(db, &at, lang);
    CHECK(!at);
    CHECK_STR(lang, "");
    CHECK_INT(cc_db_user_prefs_set(db, true, "es", &ch), 0);
    CHECK(ch);
    CHECK_INT(cc_db_user_prefs_set(db, true, "es", &ch), 0);
    CHECK(!ch);
    CHECK_INT(cc_db_user_prefs_set(db, false, "e s", &ch), CC_ERR_INVALID);
    CHECK(!ch);
    cc_db_close(db);
    db = open_db("u1");
    if (!db) return;
    cc_db_user_prefs_get(db, &at, lang);
    CHECK(at);
    CHECK_STR(lang, "es");
    cc_db_close(db);
}

/* ---------------------------------------------------------------- 翻译缓存 */

void test_db_translations(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    cc_db_tr_key k = { "r1", "m1", "hola", "es", "zh", "srv-1" };
    char *t = NULL;
    CHECK_INT(cc_db_tr_get(db, &k, &t), 1);
    CHECK_INT(cc_db_tr_put(db, &k, "{\"text\":\"你好\",\"model\":\"v1\"}"), 0);
    CHECK_INT(cc_db_tr_get(db, &k, &t), 0);
    CHECK_STR(t, "{\"text\":\"你好\",\"model\":\"v1\"}");
    free(t);
    /* 原文、目标语言、引擎任一不同都不命中（消息被编辑后不会用旧译文） */
    cc_db_tr_key k2 = k;
    k2.original = "hola!";
    CHECK_INT(cc_db_tr_get(db, &k2, &t), 1);
    k2 = k;
    k2.target = "en";
    CHECK_INT(cc_db_tr_get(db, &k2, &t), 1);
    k2 = k;
    k2.engine = "srv-2";
    CHECK_INT(cc_db_tr_get(db, &k2, &t), 1);
    /* 字段边界不混淆：("ab","c") 与 ("a","bc") */
    cc_db_tr_key ka = { "r1", "m1", "ab", "c", "", "" }, kb = { "r1", "m1", "a", "bc", "", "" };
    CHECK_INT(cc_db_tr_put(db, &ka, "{\"t\":1}"), 0);
    CHECK_INT(cc_db_tr_get(db, &kb, &t), 1);
    /* 不合法 */
    CHECK_INT(cc_db_tr_put(db, &k, "[1]"), CC_ERR_INVALID);
    CHECK_INT(cc_db_tr_put(db, &k, "not json"), CC_ERR_INVALID);
    cc_db_tr_key kbad = { "r1", NULL, "x", "", "", "" };
    CHECK_INT(cc_db_tr_put(db, &kbad, "{}"), CC_ERR_INVALID);
    char *big = malloc(CC_DB_TR_MAX + 16);
    if (big) {
        memset(big, ' ', CC_DB_TR_MAX + 8);
        memcpy(big, "{}", 2);
        big[CC_DB_TR_MAX + 8] = 0;
        CHECK_INT(cc_db_tr_put(db, &k, big), CC_ERR_TOO_BIG);
        free(big);
    }
    /* 容量：超过上限淘汰最久没用的 */
    for (int i = 0; i < CC_DB_MAX_TRANSLATIONS + 5; i++) {
        char mid[16];
        snprintf(mid, sizeof mid, "x%05d", i);
        cc_db_tr_key ki = { "r2", mid, "o", "es", "zh", "e" };
        if (cc_db_tr_put(db, &ki, "{\"t\":0}") != 0) {
            CHECK(0);
            break;
        }
    }
    CHECK_INT(cc_db_tr_count(db), CC_DB_MAX_TRANSLATIONS);
    CHECK_INT(cc_db_tr_get(db, &k, &t), 1); /* 最早写入的被淘汰 */
    cc_db_tr_key last = { "r2", "x10004", "o", "es", "zh", "e" };
    CHECK_INT(cc_db_tr_get(db, &last, &t), 0);
    free(t);
    cc_db_close(db);
    db = open_db("u1");
    if (!db) return;
    CHECK_INT(cc_db_tr_count(db), CC_DB_MAX_TRANSLATIONS);
    cc_db_close(db);
}

/* ---------------------------------------------------------------- 容量与淘汰 */

void test_db_caps(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    /* 每会话上限：替换 600 条只留最新 500，has_more 置真 */
    enum { N = CC_DB_MAX_MSGS + 100 };
    char **j = calloc(N, sizeof *j);
    const char **page = calloc(N, sizeof *page);
    if (!j || !page) {
        free(j);
        free((void *)page);
        cc_db_close(db);
        return;
    }
    for (int i = 0; i < N; i++) {
        j[i] = malloc(512);
        char id[16];
        snprintf(id, sizeof id, "m%04d", i);
        page[i] = msg_json(j[i], 512, "big", id, i % 3600, i, "x");
    }
    char p1[512];
    CHECK_INT(cc_db_msg_put_pending(db, "big", LID1, CC_DB_SENDING, pending_json(p1, sizeof p1, "big", LID1, 0)), 0);
    CHECK_INT(cc_db_msgs_replace(db, "big", page, N, false, 1), 0);
    cc_db_msg *rows = NULL;
    size_t n = 0;
    cc_db_room_info info;
    CHECK_INT(cc_db_msgs_latest(db, "big", 1000, &rows, &n, &info), 0);
    CHECK_INT(info.confirmed, CC_DB_MAX_MSGS);
    CHECK_INT(info.pending, 1); /* 待发行不计入、不被裁掉 */
    CHECK(info.has_more);
    if (n > 1) CHECK_STR(rows[1].id, "m0100");
    cc_db_msgs_free(rows, n);
    for (int i = 0; i < N; i++) free(j[i]);
    free(j);
    free((void *)page);

    /* 会话数上限：big 之外再建 199 个（共 200），读一次 room000；第 201 个建立时淘汰最久没访问的 big，
     * 它的待发行保留；再建一个淘汰 room001（room000 读过，算新） */
    char m[512];
    for (int r = 0; r < CC_DB_MAX_ROOMS - 1; r++) {
        char room[16];
        snprintf(room, sizeof room, "room%03d", r);
        const char *pg[1] = { msg_json(m, sizeof m, room, "m1", 1, 0, "x") };
        CHECK_INT(cc_db_msgs_replace(db, room, pg, 1, false, 1), 0);
    }
    CHECK(cc_db_test_open_logs(db) <= CC_DB_OPEN_LOGS);
    CHECK_INT(cc_db_msgs_latest(db, "room000", 1, &rows, &n, &info), 0);
    CHECK(info.cached);
    cc_db_msgs_free(rows, n);
    const char *pg[1] = { msg_json(m, sizeof m, "new1", "m1", 1, 0, "x") };
    CHECK_INT(cc_db_msgs_replace(db, "new1", pg, 1, false, 1), 0);
    CHECK_INT(cc_db_msgs_latest(db, "big", 1000, &rows, &n, &info), 0);
    CHECK(!info.cached);
    CHECK_INT(n, 1);
    if (n == 1) CHECK_STR(rows[0].id, LID1);
    cc_db_msgs_free(rows, n);
    const char *pg2[1] = { msg_json(m, sizeof m, "new2", "m1", 1, 0, "x") };
    CHECK_INT(cc_db_msgs_replace(db, "new2", pg2, 1, false, 1), 0);
    CHECK_INT(cc_db_msgs_latest(db, "room001", 1, &rows, &n, &info), 0);
    CHECK(!info.cached);
    CHECK_INT(n, 0);
    cc_db_msgs_free(rows, n);
    CHECK_INT(cc_db_msgs_latest(db, "room000", 1, &rows, &n, &info), 0);
    CHECK(info.cached);
    cc_db_msgs_free(rows, n);
    CHECK_INT(cc_db_msgs_latest(db, "room002", 1, &rows, &n, &info), 0);
    CHECK(info.cached);
    cc_db_msgs_free(rows, n);
    CHECK(cc_db_test_open_logs(db) <= CC_DB_OPEN_LOGS);
    cc_db_close(db);
}

/* ---------------------------------------------------------------- 格式保护、实例锁、meta 损坏 */

void test_db_format_and_lock(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    cc_db *db2 = NULL;
    CHECK_INT(cc_db_open(g_dir, "u1", &db2), CC_ERR_BUSY);
    CHECK_INT(cc_db_set_persist(db, false), 0);
    cc_db_close(db);
    char path[1200];
    acct_file(path, sizeof path, "u1", "meta.dat");
    /* 损坏的 meta：按默认（持久化） */
    CHECK_INT(cc_file_write_atomic(path, "{bad", 4), 0);
    db = open_db("u1");
    if (!db) return;
    CHECK(cc_db_persist(db));
    cc_db_close(db);
    /* 更新版本写的：拒绝打开且不改动 */
    const char *newer = "{\"schema\":2,\"persist\":true}";
    CHECK_INT(cc_file_write_atomic(path, newer, strlen(newer)), 0);
    CHECK_INT(cc_db_open(g_dir, "u1", &db2), CC_ERR_FORMAT);
    char *data = NULL;
    size_t n = 0;
    CHECK_INT(cc_file_read_all(path, 0, &data, &n), 0);
    CHECK_STR(data, newer);
    free(data);
    /* 打开失败后锁已释放：改回来就能打开 */
    CHECK_INT(cc_file_write_atomic(path, "{\"schema\":1}", 12), 0);
    db = open_db("u1");
    cc_db_close(db);
    CHECK_INT(cc_db_open(NULL, "u1", &db2), CC_ERR_INVALID);
    CHECK_INT(cc_db_open(g_dir, "", &db2), CC_ERR_INVALID);
}

/* ---------------------------------------------------------------- 崩溃：消息日志任意位置截断后重开 */

static void copy_prefix(const char *src, const char *dst, uint64_t n) {
    char *data = NULL;
    size_t len = 0;
    if (cc_file_read_all(src, 0, &data, &len) != 0) return;
    cc_path_remove(dst);
    cc_file *f = NULL;
    if (cc_file_open(dst, &f) == 0) {
        if (n > len) n = len;
        if (n) cc_file_write_at(f, 0, data, (size_t)n);
        cc_file_close(f);
    }
    free(data);
}

void test_db_crash_truncation(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    char j[8][512], p[512], s[512];
    const char *page[8];
    for (int i = 0; i < 8; i++) {
        char id[8];
        snprintf(id, sizeof id, "m%d", i);
        page[i] = msg_json(j[i], sizeof j[i], "r1", id, i, 0, "x");
    }
    CHECK_INT(cc_db_msgs_replace(db, "r1", page, 8, false, 1), 0);
    CHECK_INT(cc_db_msg_put_pending(db, "r1", LID1, CC_DB_SENDING, pending_json(p, sizeof p, "r1", LID1, 20)), 0);
    CHECK_INT(cc_db_msg_confirm(db, "r1", LID1, msg_json(s, sizeof s, "r1", "srv1", 21, 0, "x")), 0);
    CHECK_INT(cc_db_msg_put_pending(db, "r1", LID2, CC_DB_SENDING, pending_json(p, sizeof p, "r1", LID2, 22)), 0);
    const char *dels[1] = { "m3" };
    CHECK_INT(cc_db_msgs_apply(db, "r1", NULL, 0, dels, 1, -1), 0);
    cc_db_close(db);
    char logp[1200], saved[1200];
    acct_file(logp, sizeof logp, "u1", "m-r1.log");
    snprintf(saved, sizeof saved, "%s.orig", logp);
    copy_prefix(logp, saved, UINT64_MAX);
    char *all = NULL;
    size_t total = 0;
    CHECK_INT(cc_file_read_all(saved, 0, &all, &total), 0);
    free(all);
    int bad = 0, opened = 0;
    for (uint64_t cut = 0; cut <= total; cut++) {
        copy_prefix(saved, logp, cut);
        db = NULL;
        if (cc_db_open(g_dir, "u1", &db) != 0) {
            bad++;
            continue;
        }
        opened++;
        cc_db_msg *rows = NULL;
        size_t n = 0;
        if (cc_db_msgs_latest(db, "r1", 100, &rows, &n, NULL) != 0) bad++;
        /* 不变式：本地行与带同一 local_id 的服务端行不同时存在；已确认行严格有序；没有重复 ID */
        for (size_t i = 0; i < n; i++) {
            if (rows[i].local_id && strcmp(rows[i].id, rows[i].local_id) != 0)
                for (size_t k = 0; k < n; k++)
                    if (strcmp(rows[k].id, rows[i].local_id) == 0) bad++;
            for (size_t k = i + 1; k < n; k++) {
                if (strcmp(rows[i].id, rows[k].id) == 0) bad++;
                if (rows[k].sort_us < rows[i].sort_us) bad++;
            }
        }
        cc_db_msgs_free(rows, n);
        char **ob = NULL;
        size_t on = 0;
        if (cc_db_outbox(db, &ob, &on) != 0) bad++;
        /* 待发索引里的每一项都对得上消息日志里的本地行 */
        for (size_t i = 0; i < on; i++) {
            cc_db_msg one;
            if (cc_db_msg_get(db, ob[2 * i], ob[2 * i + 1], &one) != 0) bad++;
            cc_db_msg_clear(&one);
        }
        cc_db_strings_free(ob, 2 * on);
        cc_db_close(db);
    }
    CHECK_INT(bad, 0);
    CHECK_INT(opened, (int)total + 1);
    printf("  消息日志 %llu 字节，逐字节截断 %d 次重开全部一致\n", (unsigned long long)total, opened);
    cc_path_remove(saved);
}

/* ---------------------------------------------------------------- 并发：存储线程串行化（TSan） */

typedef struct {
    cc_db *db;
    int id;
    int errors;
} worker_arg;

static void writer_thread(void *p) {
    worker_arg *a = (worker_arg *)p;
    char room[16], j[512];
    snprintf(room, sizeof room, "w%d", a->id);
    const char *pg[1] = { msg_json(j, sizeof j, room, "m0", 0, 0, "x") };
    if (cc_db_msgs_replace(a->db, room, pg, 1, false, 1) != 0) a->errors++;
    for (int i = 1; i <= 200; i++) {
        char id[16];
        snprintf(id, sizeof id, "m%d", i);
        const char *up[1] = { msg_json(j, sizeof j, room, id, i % 3600, 0, "x") };
        if (cc_db_msgs_apply(a->db, room, up, 1, NULL, 0, -1) != 0) a->errors++;
        if (i % 50 == 0) {
            cc_db_msg *rows = NULL;
            size_t n = 0;
            if (cc_db_msgs_latest(a->db, room, 10, &rows, &n, NULL) != 0 || n != 10) a->errors++;
            cc_db_msgs_free(rows, n);
        }
    }
}

static void ui_thread(void *p) {
    worker_arg *a = (worker_arg *)p;
    for (int i = 0; i < 300; i++) {
        char room[16], text[32];
        snprintf(room, sizeof room, "d%d", i % 20);
        snprintf(text, sizeof text, "draft %d", i);
        if (cc_db_draft_set(a->db, room, text, NULL) != 0) a->errors++;
        char *d = cc_db_draft_get(a->db, room);
        if (!d || strcmp(d, text) != 0) a->errors++;
        free(d);
        if (cc_db_user_prefs_set(a->db, i % 2 == 0, i % 3 ? "es" : "zh-Hans", NULL) != 0) a->errors++;
        if (cc_db_chat_state_set(a->db, room, i % 4 ? "{\"x\":1}" : NULL, NULL) != 0) a->errors++;
        bool at;
        char lang[16];
        cc_db_user_prefs_get(a->db, &at, lang);
    }
}

void test_db_concurrency(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    enum { W = 4 };
    cc_thread th[W + 1];
    worker_arg args[W + 1];
    for (int i = 0; i <= W; i++) {
        args[i].db = db;
        args[i].id = i;
        args[i].errors = 0;
        CHECK_INT(cc_thread_start(&th[i], i < W ? writer_thread : ui_thread, &args[i]), 0);
    }
    for (int i = 0; i <= W; i++) cc_thread_join(&th[i]);
    for (int i = 0; i <= W; i++) CHECK_INT(args[i].errors, 0);
    CHECK_INT(cc_db_flush(db), 0);
    cc_db_close(db);
    db = open_db("u1");
    if (!db) return;
    for (int i = 0; i < W; i++) {
        char room[16];
        snprintf(room, sizeof room, "w%d", i);
        cc_db_msg *rows = NULL;
        size_t n = 0;
        CHECK_INT(cc_db_msgs_latest(db, room, 1000, &rows, &n, NULL), 0);
        CHECK_INT(n, 201);
        cc_db_msgs_free(rows, n);
    }
    CHECK_INT(cc_db_drafts_count(db), 20);
    char *d = cc_db_draft_get(db, "d19");
    CHECK_STR(d, "draft 299"); /* 每个会话最后一次写入的值 */
    free(d);
    bool at = true;
    char lang[16];
    cc_db_user_prefs_get(db, &at, lang);
    CHECK(!at); /* 最后一次 i = 299 */
    CHECK_STR(lang, "es");
    char *cs = cc_db_chat_state_get(db, "d19"); /* 299 % 4 = 3：{"x":1} */
    CHECK_STR(cs, "{\"x\":1}");
    free(cs);
    cs = cc_db_chat_state_get(db, "d16"); /* 最后一次 i = 296：删除 */
    CHECK(cs == NULL);
    free(cs);
    cc_db_close(db);
}

/* ---------------------------------------------------------------- 经核心：账号级偏好接口、事件、退出清理 */

static int g_srv_mode; /* 0 正常；1 /auth/me 与刷新都 401（触发会话结束） */
static const char *g_login_uid = "uid-7"; /* 登录与 /auth/me 返回的用户 ID */
static int g_login_delay; /* 登录应答延迟（毫秒） */
static int g_revokes;     /* 撤销设备请求数 */

static void db_srv(void *user, const char *method, const char *path, const char *head, const char *body,
                   testsrv_reply *out) {
    (void)user;
    (void)head;
    (void)body;
    bool post = strcmp(method, "POST") == 0;
    if (post && strcmp(path, "/auth/login") == 0) {
        out->status = 200;
        out->delay_ms = __atomic_load_n(&g_login_delay, __ATOMIC_SEQ_CST);
        snprintf(out->body, sizeof out->body,
                 "{\"token\":\"A1\",\"refresh_token\":\"R1\",\"device_id\":\"dev-1\",\"user\":{\"id\":\"%s\","
                 "\"username\":\"alice\",\"nickname\":\"Alice\",\"status\":\"active\"}}",
                 g_login_uid);
    } else if (!post && strcmp(path, "/auth/me") == 0) {
        if (g_srv_mode == 1) {
            out->status = 401;
        } else {
            out->status = 200;
            snprintf(out->body, sizeof out->body, "{\"id\":\"%s\",\"username\":\"alice\",\"nickname\":\"Alice\"}", g_login_uid);
        }
    } else if (post && strcmp(path, "/auth/refresh") == 0) {
        out->status = 401;
        snprintf(out->body, sizeof out->body, "{\"code\":40101,\"message\":\"expired\"}");
    } else if (!post && strcmp(path, "/auth/devices") == 0) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "[{\"deviceId\":\"dev-1\",\"deviceName\":\"Mac\",\"isCurrent\":true,\"revokedAt\":null}]");
    } else if (post && strncmp(path, "/auth/devices/", 14) == 0) {
        __atomic_fetch_add(&g_revokes, 1, __ATOMIC_SEQ_CST);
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
} dwaker;

static void dw_wake(void *p) {
    dwaker *w = (dwaker *)p;
    cc_mutex_lock(&w->mu);
    w->wakes++;
    cc_cond_broadcast(&w->cv);
    cc_mutex_unlock(&w->mu);
}

static int g_prefs_events, g_prefs_code;
static char g_prefs_msg[64];

static uint32_t wait_for(cc_core *c, dwaker *w, cc_req req, int ms) {
    uint64_t deadline = cc_now_ms() + (uint64_t)ms;
    for (;;) {
        const cc_event *ev = NULL;
        size_t n = cc_events_poll(c, &ev);
        uint32_t kind = 0;
        for (size_t i = 0; i < n; i++) {
            if (ev[i].kind == CC_EV_USER_PREFS_CHANGED) {
                g_prefs_events++;
                g_prefs_code = ev[i].code;
                snprintf(g_prefs_msg, sizeof g_prefs_msg, "%s", ev[i].message);
            }
            if (req && ev[i].req == req) kind = ev[i].kind;
        }
        if (kind || !req) return kind;
        if (cc_now_ms() >= deadline) return 0;
        cc_mutex_lock(&w->mu);
        int before = w->wakes;
        while (w->wakes == before && cc_now_ms() < deadline) cc_cond_timedwait(&w->cv, &w->mu, 50);
        cc_mutex_unlock(&w->mu);
    }
}

void test_db_core_user_prefs(void) {
    fresh();
    testsrv_handler = db_srv;
    testsrv_handler_user = NULL;
    g_srv_mode = 0;
    g_login_uid = "uid-7";

    int port = 0;
    testsrv *s = testsrv_start(SRV_HTTP_FN, &port);
    CHECK(s != NULL);
    if (!s) return;
    char base[64];
    snprintf(base, sizeof base, "http://127.0.0.1:%d", port);
    dwaker w;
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
    cfg.wake = dw_wake;
    cfg.wake_user = &w;
    cc_core *c = cc_core_create(&cfg);
    CHECK(c != NULL);
    if (!c) {
        testsrv_stop(s, NULL);
        return;
    }
    cc_user_prefs up;
    char buf[64];
    /* 未登录 */
    CHECK_INT(cc_user_prefs_get(c, &up), CC_ERR_CLOSED);
    CHECK(!up.auto_translate);
    up.auto_translate = true;
    snprintf(up.translate_lang, sizeof up.translate_lang, "es");
    CHECK_INT(cc_user_prefs_set(c, &up), CC_ERR_CLOSED);
    CHECK_INT(cc_chat_state_get(c, "r1", buf, sizeof buf), CC_ERR_CLOSED);
    CHECK_INT(cc_chat_state_set(c, "r1", "{}"), CC_ERR_CLOSED);

    /* 上一次运行留下的数据：草稿、会话、消息 */
    cc_db *db = NULL;
    CHECK_INT(cc_db_open(g_dir, "uid-7", &db), 0);
    if (db) {
        CHECK_INT(cc_db_draft_set(db, "r1", "hola", NULL), 0);
        cc_db_chat_in in0[1] = { { "r1", "{\"room_id\":\"r1\"}" } };
        CHECK_INT(cc_db_chats_replace(db, in0, 1, 1, NULL), 0);
        const char *pg0[1] = { "{\"id\":\"m1\",\"room_id\":\"r1\",\"created_at\":\"2026-12-06T10:00:00Z\"}" };
        CHECK_INT(cc_db_msgs_replace(db, "r1", pg0, 1, false, 1), 0);
        cc_db_close(db);
    }
    CHECK_INT(wait_for(c, &w, cc_auth_login(c, "alice", "pw"), 5000), CC_EV_DONE);
    CHECK_INT(cc_user_prefs_get(c, &up), 0);
    CHECK(!up.auto_translate);
    g_prefs_events = 0;
    up.auto_translate = true;
    snprintf(up.translate_lang, sizeof up.translate_lang, "zh-Hans");
    CHECK_INT(cc_user_prefs_set(c, &up), 0);
    CHECK_INT(cc_user_prefs_set(c, &up), 0); /* 无变化：不推事件 */
    snprintf(up.translate_lang, sizeof up.translate_lang, "x y");
    CHECK_INT(cc_user_prefs_set(c, &up), CC_ERR_INVALID);
    memset(up.translate_lang, 'a', sizeof up.translate_lang); /* 没有结尾 0 */
    CHECK_INT(cc_user_prefs_set(c, &up), CC_ERR_INVALID);
    CHECK_INT(cc_chat_state_set(c, "r1", "{\"collapsed\":true}"), 0);
    CHECK_INT(cc_chat_state_set(c, "r1", "[1]"), CC_ERR_INVALID);
    wait_for(c, &w, 0, 0);
    CHECK_INT(g_prefs_events, 2);
    CHECK_INT(g_prefs_code, CC_USER_PREF_CHAT_STATE);
    CHECK_STR(g_prefs_msg, "r1");
    CHECK_INT(cc_chat_state_get(c, "r1", buf, sizeof buf), 18);
    CHECK_STR(buf, "{\"collapsed\":true}");
    CHECK_INT(cc_chat_state_get(c, "r1", buf, 5), CC_ERR_TOO_BIG);
    CHECK_INT(cc_chat_state_get(c, "r2", buf, sizeof buf), 0);
    CHECK_STR(buf, "");

    /* 退出（手动）：偏好保留；账号目录解锁（能直接打开）；草稿与缓存被清 */
    CHECK_INT(wait_for(c, &w, cc_auth_logout(c), 8000), CC_EV_DONE);
    CHECK_INT(cc_user_prefs_get(c, &up), CC_ERR_CLOSED);
    db = NULL;
    CHECK_INT(cc_db_open(g_dir, "uid-7", &db), 0);
    if (db) {
        CHECK_INT(cc_db_drafts_count(db), 0);
        cc_db_chat *cr = NULL;
        size_t cn = 9;
        CHECK_INT(cc_db_chats_load(db, &cr, &cn, NULL), 0);
        CHECK_INT(cn, 0);
        cc_db_chats_free(cr, cn);
        cc_db_msg *mr = NULL;
        size_t mn = 9;
        CHECK_INT(cc_db_msgs_latest(db, "r1", 10, &mr, &mn, NULL), 0);
        CHECK_INT(mn, 0);
        cc_db_msgs_free(mr, mn);
        bool at = false;
        char lang[16];
        cc_db_user_prefs_get(db, &at, lang);
        CHECK(at);
        CHECK_STR(lang, "zh-Hans");
        /* 为下一步准备：草稿与会话 */
        CHECK_INT(cc_db_draft_set(db, "r1", "hola", NULL), 0);
        cc_db_chat_in in[1] = { { "r1", "{\"room_id\":\"r1\"}" } };
        CHECK_INT(cc_db_chats_replace(db, in, 1, 1, NULL), 0);
        cc_db_close(db);
    }
    /* 再登录后会话被动结束：草稿删除、会话缓存保留 */
    CHECK_INT(wait_for(c, &w, cc_auth_login(c, "alice", "pw"), 5000), CC_EV_DONE);
    CHECK_INT(cc_user_prefs_get(c, &up), 0);
    CHECK(up.auto_translate);
    g_srv_mode = 1;
    CHECK_INT(wait_for(c, &w, cc_auth_me(c), 8000), CC_EV_FAILED);
    CHECK_INT(cc_user_prefs_get(c, &up), CC_ERR_CLOSED);
    db = NULL;
    CHECK_INT(cc_db_open(g_dir, "uid-7", &db), 0);
    if (db) {
        CHECK_INT(cc_db_drafts_count(db), 0);
        cc_db_chat *rows = NULL;
        size_t n = 0;
        CHECK_INT(cc_db_chats_load(db, &rows, &n, NULL), 0);
        CHECK_INT(n, 1);
        cc_db_chats_free(rows, n);
        cc_db_close(db);
    }
    /* 已登录时另一个实例占着账号目录：登录照常，本地数据接口返回 CLOSED */
    g_srv_mode = 0;
    db = NULL;
    CHECK_INT(cc_db_open(g_dir, "uid-7", &db), 0);
    CHECK_INT(wait_for(c, &w, cc_auth_login(c, "alice", "pw"), 5000), CC_EV_DONE);
    CHECK_INT(cc_user_prefs_get(c, &up), CC_ERR_CLOSED);
    cc_db_close(db);
    /* 登录中销毁核心：排队的落盘完成，目录解锁 */
    CHECK_INT(wait_for(c, &w, cc_auth_login(c, "alice", "pw"), 5000), CC_EV_DONE);
    CHECK_INT(cc_chat_state_set(c, "r9", "{\"k\":9}"), 0);
    cc_core_destroy(c);
    db = NULL;
    CHECK_INT(cc_db_open(g_dir, "uid-7", &db), 0);
    if (db) {
        char *st = cc_db_chat_state_get(db, "r9");
        CHECK_STR(st, "{\"k\":9}");
        free(st);
        cc_db_close(db);
    }
    testsrv_stop(s, NULL);
    cc_cond_destroy(&w.cv);
    cc_mutex_destroy(&w.mu);
}

/* ---------------------------------------------------------------- 性能：1 万条会话 + 200 个会话各 500 条消息 */

void test_db_perf(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    enum { CHATS = 10000, ROOMS = CC_DB_MAX_ROOMS, MSGS = CC_DB_MAX_MSGS };
    /* 会话 JSON 约 640 字节（与生产 GET /chats 的单项相近：名称、头像、未读、翻译、末条消息） */
    char **cj = calloc(CHATS, sizeof *cj);
    char (*rid)[40] = calloc(CHATS, sizeof *rid);
    cc_db_chat_in *in = calloc(CHATS, sizeof *in);
    if (!cj || !rid || !in) {
        free(cj);
        free(rid);
        free(in);
        cc_db_close(db);
        return;
    }
    for (int i = 0; i < CHATS; i++) {
        snprintf(rid[i], sizeof rid[i], "0b7a2c44-1f0e-4d8a-9c31-%012d", i);
        cj[i] = malloc(800);
        snprintf(cj[i], 800,
                 "{\"room_id\":\"%s\",\"name\":\"Usuario %d\",\"room_type\":\"private\",\"avatar_url\":"
                 "\"https://cdn.example.com/avatars/%d.jpg\",\"description\":null,\"unread_count\":%d,"
                 "\"last_read_message_id\":null,\"last_read_at\":null,\"notification_settings\":0,\"is_muted\":false,"
                 "\"is_pinned\":%s,\"marked_unread\":false,\"friend_user_id\":\"u-%d\",\"friend_nickname\":\"Amigo %d\","
                 "\"translate_mode\":0,\"translate_peer_lang\":null,\"latest_seq\":%d,\"last_message\":{\"id\":"
                 "\"9c0b1a2d-3e4f-4a9d-8e21-%012d\",\"content\":\"Hola, ¿cómo estás? mensaje %d\",\"message_type\":"
                 "\"text\",\"created_at\":\"2026-12-06T10:00:00.123456+00:00\",\"sender_id\":\"u-%d\"}}",
                 rid[i], i, i, i % 7, i % 50 == 0 ? "true" : "false", i, i, i * 3, i, i, i);
        in[i].room_id = rid[i];
        in[i].json = cj[i];
    }
    size_t written = 0;
    uint64_t t0 = cc_now_ms();
    CHECK_INT(cc_db_chats_replace(db, in, CHATS, 1, &written), 0);
    uint64_t t_write = cc_now_ms() - t0;
    CHECK_INT(written, CHATS);
    /* 同样的列表再同步一次（只有 1% 变化） */
    for (int i = 0; i < CHATS; i += 100) cj[i][strlen(cj[i]) - 4] = 'X'; /* sender_id 末位 */
    t0 = cc_now_ms();
    CHECK_INT(cc_db_chats_replace(db, in, CHATS, 2, &written), 0);
    uint64_t t_resync = cc_now_ms() - t0;
    CHECK_INT(written, CHATS / 100);

    /* 消息：200 个会话各 500 条（每会话上限），每条约 275 字节 */
    char **mj = calloc(MSGS, sizeof *mj);
    const char **page = calloc(MSGS, sizeof *page);
    uint64_t t_msgs = 0;
    if (mj && page) {
        for (int k = 0; k < MSGS; k++) mj[k] = malloc(600);
        t0 = cc_now_ms();
        for (int r = 0; r < ROOMS; r++) {
            for (int k = 0; k < MSGS; k++) {
                char id[48];
                snprintf(id, sizeof id, "9c0b1a2d-3e4f-4a9d-%04d-%012d", r, k);
                page[k] = msg_json(mj[k], 600, rid[r], id, k % 3600, k, "Hola, ¿cómo estás? Esto es un mensaje de prueba");
            }
            CHECK_INT(cc_db_msgs_replace(db, rid[r], page, MSGS, true, 1), 0);
        }
        t_msgs = cc_now_ms() - t0;
        for (int k = 0; k < MSGS; k++) free(mj[k]);
    }
    free(mj);
    free((void *)page);
    CHECK_INT(cc_db_flush(db), 0);
    cc_db_close(db);
    for (int i = 0; i < CHATS; i++) free(cj[i]);
    free(cj);
    free(in);

    /* 重开 + 读出全部会话 */
    t0 = cc_now_ms();
    db = open_db("u1");
    uint64_t t_open = cc_now_ms() - t0;
    if (!db) {
        free(rid);
        return;
    }
    cc_db_chat *rows = NULL;
    size_t n = 0;
    t0 = cc_now_ms();
    CHECK_INT(cc_db_chats_load(db, &rows, &n, NULL), 0);
    uint64_t t_load = cc_now_ms() - t0;
    CHECK_INT(n, CHATS);
    if (n == CHATS) CHECK_STR(rows[0].room_id, rid[0]);
    cc_db_chats_free(rows, n);
    /* 打开会话：首次（打开日志 + 回放 500 条）取最新 50 条，再往前翻一页；之后再次打开（日志已在内存） */
    cc_db_msg *msgs = NULL;
    size_t nm = 0;
    uint64_t t_first = 0, t_older = 0, t_again = 0;
    for (int r = 0; r < 20; r++) {
        t0 = cc_now_ms();
        CHECK_INT(cc_db_msgs_latest(db, rid[r], 50, &msgs, &nm, NULL), 0);
        t_first += cc_now_ms() - t0;
        CHECK_INT(nm, 50);
        t0 = cc_now_ms();
        for (int rep = 0; rep < 10 && nm; rep++) { /* 单次不到 1 ms，重复 10 次取平均 */
            cc_db_msg *older = NULL;
            size_t no = 0;
            CHECK_INT(cc_db_msgs_before(db, rid[r], msgs[0].sort_us, msgs[0].id, 50, &older, &no), 0);
            CHECK_INT(no, 50);
            cc_db_msgs_free(older, no);
        }
        t_older += cc_now_ms() - t0;
        cc_db_msgs_free(msgs, nm);
        t0 = cc_now_ms();
        CHECK_INT(cc_db_msgs_latest(db, rid[r], 50, &msgs, &nm, NULL), 0);
        t_again += cc_now_ms() - t0;
        cc_db_msgs_free(msgs, nm);
    }
    /* 单条增量（实时消息）：平均耗时 */
    char j[600];
    t0 = cc_now_ms();
    for (int k = 0; k < 1000; k++) {
        char id[48];
        snprintf(id, sizeof id, "live-%04d", k);
        const char *up[1] = { msg_json(j, sizeof j, rid[k % 10], id, 3000 + k % 600, k, "nuevo") };
        CHECK_INT(cc_db_msgs_apply(db, rid[k % 10], up, 1, NULL, 0, -1), 0);
    }
    uint64_t t_apply = cc_now_ms() - t0;
    cc_db_close(db);
    uint64_t bytes = 0;
    char path[1200];
    acct_file(path, sizeof path, "u1", "chats.log");
    cc_file *f = NULL;
    if (cc_file_open(path, &f) == 0) {
        cc_file_size(f, &bytes);
        cc_file_close(f);
    }
    printf("  1 万条会话：首次写入 %llu ms，1%% 变化的再同步 %llu ms，会话日志 %llu 字节\n", (unsigned long long)t_write,
           (unsigned long long)t_resync, (unsigned long long)bytes);
    printf("  200 会话 x 500 条消息写入 %llu ms；重开 %llu ms，读出 1 万条会话 %llu ms\n", (unsigned long long)t_msgs,
           (unsigned long long)t_open, (unsigned long long)t_load);
    printf("  打开会话取最新 50 条平均 %.2f ms（首次）/ %.2f ms（再次），往前翻 50 条平均 %.2f ms；单条增量平均 %.3f ms\n",
           t_first / 20.0, t_again / 20.0, t_older / 200.0, t_apply / 1000.0);
    CHECK(t_open < 2000);
    CHECK(t_load < 3000);
    free(rid);
}

/* ================================================================ 复核修复（T078 复核） */

typedef struct {
    const char *dir, *needle;
    bool found;
    int unreadable;
} scan_ctx;

static int scan_fn(void *user, const char *name, uint64_t size, bool is_dir) {
    (void)size;
    scan_ctx *s = (scan_ctx *)user;
    if (is_dir) return 0;
    char p[1400];
    snprintf(p, sizeof p, "%s" SEP "%s", s->dir, name);
    char *d = NULL;
    size_t n = 0;
    int rc = cc_file_read_all(p, 0, &d, &n);
    if (rc == 0 && d && memmem_s(d, n, s->needle)) s->found = true;
    else if (rc != 0 && strcmp(name, "LOCK") != 0) s->unreadable++; /* LOCK 在 Windows 上被独占 */
    free(d);
    return 0;
}

static void acct_dir(char *out, size_t cap, const char *account) {
    char enc[66];
    cc_store_encode_name(account, enc);
    snprintf(out, cap, "%s" SEP "accounts" SEP "%s", g_dir, enc);
}

/* 账号目录里任何文件（含压实临时文件、meta、标记）含有 needle */
static bool acct_has(const char *account, const char *needle) {
    char dir[1200];
    acct_dir(dir, sizeof dir, account);
    scan_ctx s = { dir, needle, false, 0 };
    cc_dir_list(dir, scan_fn, &s);
    CHECK_INT(s.unreadable, 0); /* 读不了不能当成“搜不到” */
    return s.found;
}

static bool acct_exists(const char *account, const char *file) {
    char p[1200];
    acct_file(p, sizeof p, account, file);
    return cc_path_exists(p);
}

static void put_file(const char *account, const char *file, const char *text) {
    char p[1200];
    acct_file(p, sizeof p, account, file);
    CHECK_INT(cc_file_write_atomic(p, text, strlen(text)), 0);
}

/* 压实、句柄丢失、清零兜底、标记写入的故障注入 */
static void fx(cc_db *db, int compacts, int lose_handle, int zeroes, int marks) {
    cc_db_test_fault_set f = { compacts, lose_handle, zeroes, marks };
    cc_db_test_faults_ex(db, &f);
}

static char *enc_json(char *buf, size_t cap, const char *room, const char *id, int sec) {
    snprintf(buf, cap,
             "{\"id\":\"%s\",\"room_id\":\"%s\",\"sender_id\":\"u1\",\"content\":\"\",\"encrypted_content\":\"Q0lQSEVS\","
             "\"message_type\":\"text\",\"created_at\":\"2026-12-06T10:%02d:%02d.000000+00:00\"}",
             id, room, sec / 60, sec % 60);
    return buf;
}

/* 第 1、6 条：切非持久化时清理失败可重试（再次调用、重开都会再清），残留与压实临时文件一并删 */
void test_db_scrub_retry(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    char m[512], p1[512], c1[1024];
    const char *pg[1] = { msg_json(m, sizeof m, "r1", "m1", 1, 0, "PLAIN-MSG") };
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg, 1, false, 1), 0);
    CHECK_INT(cc_db_msg_put_pending(db, "r2", LID1, CC_DB_SENDING, pending_json(p1, sizeof p1, "r2", LID1, 5)), 0);
    cc_db_tr_key k = { "r1", "m1", "PLAIN-MSG", NULL, "es", NULL, at_us(1, 0), false };
    CHECK_INT(cc_db_tr_put(db, &k, "{\"text\":\"PLAIN-TR\"}"), 0);
    cc_db_chat_in in[1] = { { "r1", chat_json(c1, sizeof c1, "r1", "A", "PLAIN-LAST") } };
    CHECK_INT(cc_db_chats_replace(db, in, 1, 5, NULL), 0);
    put_file("u1", "m-r9.log.compact", "PLAIN-TMP");   /* 压实中途崩溃留下的临时文件 */
    put_file("u1", "rooms.log.compact", "PLAIN-TMP2"); /* 固定日志的也算 */
    /* 删文件与清零兜底全部失败：返回错误；模式已经切换，meta 记下待清理 */
    cc_db_test_faults(db, 1000, 0);
    fx(db, 0, 0, 1000, 0);
    CHECK(cc_db_set_persist(db, false) != 0);
    CHECK(!cc_db_persist(db));
    CHECK(acct_has("u1", "PLAIN-MSG"));
    CHECK(acct_has("u1", "\"scrub_pending\":true"));
    /* 恢复后在非持久化状态下再次调用：重试并清干净 */
    cc_db_test_faults(db, 0, 0);
    fx(db, 0, 0, 0, 0);
    CHECK_INT(cc_db_set_persist(db, false), 0);
    cc_db_close(db);
    CHECK(!acct_has("u1", "PLAIN-MSG"));
    CHECK(!acct_has("u1", "PLAIN-TR"));
    CHECK(!acct_has("u1", "PLAIN-LAST"));
    CHECK(!acct_has("u1", "PLAIN-TMP"));
    CHECK(!acct_has("u1", "PLAIN-TMP2"));
    CHECK(!acct_exists("u1", "m-r2.log"));
    CHECK(acct_has("u1", "\"scrub_pending\":false"));

    /* 失败后直接关闭：下次打开时重试 */
    db = open_db("u1");
    if (!db) return;
    CHECK_INT(cc_db_set_persist(db, true), 0);
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg, 1, false, 1), 0);
    cc_db_test_faults(db, 1000, 0);
    fx(db, 0, 0, 1000, 0);
    CHECK(cc_db_set_persist(db, false) != 0);
    cc_db_close(db);
    CHECK(acct_has("u1", "PLAIN-MSG"));
    db = open_db("u1");
    if (!db) return;
    CHECK(!cc_db_persist(db));
    cc_db_close(db);
    CHECK(!acct_has("u1", "PLAIN-MSG"));
    CHECK(acct_has("u1", "\"scrub_pending\":false"));

    /* 没有待清理标记但目录里有残留（旧版本或外部写入）：打开时、再次 set_persist(false) 时都清 */
    put_file("u1", "m-r7.log", "PLAIN-STRAY");
    db = open_db("u1");
    if (!db) return;
    CHECK(!acct_has("u1", "PLAIN-STRAY"));
    put_file("u1", "m-r6.log.compact", "PLAIN-STRAY2");
    CHECK_INT(cc_db_set_persist(db, false), 0);
    CHECK(!acct_has("u1", "PLAIN-STRAY2"));
    cc_db_close(db);
}

/* 第 6、9 条：手动退出删压实临时文件；没打开 db 时按目录清理（取实例锁、不碰偏好） */
void test_db_wipe_files(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    char m[512], c1[1024];
    const char *pg[1] = { msg_json(m, sizeof m, "r1", "m1", 1, 0, "PLAIN-MSG") };
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg, 1, false, 1), 0);
    cc_db_chat_in in[1] = { { "r1", chat_json(c1, sizeof c1, "r1", "A", "PLAIN-LAST") } };
    CHECK_INT(cc_db_chats_replace(db, in, 1, 5, NULL), 0);
    CHECK_INT(cc_db_draft_set(db, "r1", "PLAIN-DRAFT", NULL), 0);
    CHECK_INT(cc_db_user_prefs_set(db, true, "es", NULL), 0);
    put_file("u1", "m-r9.log.compact", "PLAIN-TMP");
    put_file("u1", "drafts.log.compact", "PLAIN-TMP3");
    CHECK_INT(cc_db_clear_caches(db), 0);
    CHECK_INT(cc_db_drafts_clear(db), 0);
    CHECK_INT(cc_db_flush(db), 0);
    cc_db_close(db);
    CHECK(!acct_has("u1", "PLAIN-MSG"));
    CHECK(!acct_has("u1", "PLAIN-LAST"));
    CHECK(!acct_has("u1", "PLAIN-DRAFT"));
    CHECK(!acct_has("u1", "PLAIN-TMP"));
    CHECK(!acct_has("u1", "PLAIN-TMP3"));

    /* 不打开 db 的清理 */
    db = open_db("u1");
    if (!db) return;
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg, 1, false, 1), 0);
    CHECK_INT(cc_db_chats_replace(db, in, 1, 5, NULL), 0);
    CHECK_INT(cc_db_draft_set(db, "r1", "PLAIN-DRAFT", NULL), 0);
    cc_db_close(db);
    put_file("u1", "m-r9.log.compact", "PLAIN-TMP");
    /* 另一个实例在用：BUSY，不动任何文件 */
    db = open_db("u1");
    if (!db) return;
    CHECK_INT(cc_db_wipe_account_caches(g_dir, "u1"), CC_ERR_BUSY);
    cc_db_close(db);
    CHECK(acct_has("u1", "PLAIN-MSG"));
    CHECK(acct_has("u1", "PLAIN-DRAFT"));
    CHECK(acct_exists("u1", "caches-clear.dat")); /* 只留下两个清理标记 */
    CHECK(acct_exists("u1", "drafts-clear.dat"));
    CHECK_INT(cc_db_wipe_account_caches(g_dir, "u1"), 0);
    CHECK(!acct_exists("u1", "caches-clear.dat"));
    CHECK(!acct_has("u1", "PLAIN-MSG"));
    CHECK(!acct_has("u1", "PLAIN-LAST"));
    CHECK(!acct_has("u1", "PLAIN-DRAFT"));
    CHECK(!acct_has("u1", "PLAIN-TMP"));
    CHECK(!acct_exists("u1", "drafts-clear.dat"));
    CHECK(acct_exists("u1", "prefs.dat"));
    CHECK(acct_has("u1", "\"chats_validated_at\":0"));
    db = open_db("u1");
    if (!db) return;
    bool at = false;
    char lang[16];
    cc_db_user_prefs_get(db, &at, lang);
    CHECK(at);
    CHECK_STR(lang, "es");
    CHECK_INT(cc_db_drafts_count(db), 0);
    cc_db_chat *rows = NULL;
    size_t n = 9;
    int64_t v = 9;
    CHECK_INT(cc_db_chats_load(db, &rows, &n, &v), 0);
    CHECK_INT(n, 0);
    CHECK(v == 0);
    cc_db_chats_free(rows, n);
    cc_db_close(db);
    /* 没有账号目录：返回 0，也不建目录 */
    CHECK_INT(cc_db_wipe_account_caches(g_dir, "nobody"), 0);
    char dir[1200];
    acct_dir(dir, sizeof dir, "nobody");
    CHECK(!cc_path_exists(dir));
    CHECK_INT(cc_db_wipe_account_caches(g_dir, ""), CC_ERR_INVALID);
    CHECK_INT(cc_db_wipe_account_caches(NULL, "u1"), CC_ERR_INVALID);

    /* BUSY 时留下的标记：该账号下次打开时先清缓存与草稿再用，偏好保留 */
    db = open_db("u1");
    if (!db) return;
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg, 1, false, 1), 0);
    CHECK_INT(cc_db_chats_replace(db, in, 1, 5, NULL), 0);
    CHECK_INT(cc_db_draft_set(db, "r1", "PLAIN-DRAFT", NULL), 0);
    CHECK_INT(cc_db_flush(db), 0);
    CHECK_INT(cc_db_wipe_account_caches(g_dir, "u1"), CC_ERR_BUSY);
    cc_db_close(db);
    CHECK(acct_has("u1", "PLAIN-MSG"));
    db = open_db("u1");
    if (!db) return;
    CHECK_INT(cc_db_drafts_count(db), 0);
    CHECK_INT(cc_db_chats_load(db, &rows, &n, NULL), 0);
    CHECK_INT(n, 0);
    cc_db_chats_free(rows, n);
    cc_db_msg *mr = NULL;
    CHECK_INT(cc_db_msgs_latest(db, "r1", 10, &mr, &n, NULL), 0);
    CHECK_INT(n, 0);
    cc_db_msgs_free(mr, n);
    at = false;
    cc_db_user_prefs_get(db, &at, lang);
    CHECK(at);
    cc_db_close(db);
    CHECK(!acct_has("u1", "PLAIN-MSG"));
    CHECK(!acct_has("u1", "PLAIN-LAST"));
    CHECK(!acct_has("u1", "PLAIN-DRAFT"));
    CHECK(!acct_exists("u1", "caches-clear.dat"));
    CHECK(!acct_exists("u1", "drafts-clear.dat"));
}

/* 第 2 条：会话 last_message 里的加密字段任何模式下都不落盘 */
void test_db_chat_last_encrypted(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    const char *c1 = "{\"room_id\":\"r1\",\"name\":\"A\",\"last_message\":{\"id\":\"m1\",\"content\":\"hola\","
                     "\"encrypted_content\":\"CIPHER-X\",\"encryption_metadata\":{\"alg\":\"META-Y\"},\"message_type\":\"text\"}}";
    const char *c2 = "{\"room_id\":\"r2\",\"name\":\"B\",\"last_message\":{\"id\":\"m2\",\"content\":\"adios\","
                     "\"encryption_metadata\":null}}";
    const char *c3 = "{\"room_id\":\"r3\",\"name\":\"C\",\"last_message\":{\"id\":\"m3\",\"content\":\"plain\"}}";
    cc_db_chat_in in[2] = { { "r1", c1 }, { "r2", c2 } };
    CHECK_INT(cc_db_chats_replace(db, in, 2, 5, NULL), 0);
    CHECK_INT(cc_db_chat_put(db, "r3", 2, c3), 0);
    cc_db_chat *rows = NULL;
    size_t n = 0;
    CHECK_INT(cc_db_chats_load(db, &rows, &n, NULL), 0);
    CHECK_INT(n, 3);
    for (size_t i = 0; i < n; i++) {
        CHECK(strstr(rows[i].json, "encrypted_content") == NULL);
        CHECK(strstr(rows[i].json, "encryption_metadata") == NULL);
        CHECK(strstr(rows[i].json, "last_message") != NULL); /* 其余预览字段保留 */
        if (strcmp(rows[i].room_id, "r1") == 0) CHECK(strstr(rows[i].json, "\"hola\"") != NULL);
        if (strcmp(rows[i].room_id, "r3") == 0) CHECK_STR(rows[i].json, c3); /* 不带加密字段的原样保存 */
    }
    cc_db_chats_free(rows, n);
    cc_db_close(db);
    CHECK(!acct_has("u1", "CIPHER-X"));
    CHECK(!acct_has("u1", "META-Y"));
}

/* 第 3 条：翻译带消息时间，截断按时间删（没有消息日志也删）；加密消息不写翻译；删加密行与删消息同时删翻译 */
void test_db_tr_rules(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    char *t = NULL;
    cc_db_tr_key a = { "r2", "m1", "o1", NULL, "es", NULL, at_us(2, 0), false };
    cc_db_tr_key b = { "r2", "m2", "o2", NULL, "es", NULL, at_us(5, 0), false };
    cc_db_tr_key u = { "r2", "m3", "o3", NULL, "es", NULL, 0, false };
    cc_db_tr_key o = { "r3", "m1", "o1", NULL, "es", NULL, at_us(1, 0), false };
    cc_db_tr_key q = { "r2", "m4", "o4", NULL, "es", NULL, at_us(3, 0), false }; /* 恰好等于 cutoff */
    CHECK_INT(cc_db_tr_put(db, &q, "{\"text\":\"TR-Q\"}"), 0);
    CHECK_INT(cc_db_tr_put(db, &a, "{\"text\":\"TR-A\"}"), 0);
    CHECK_INT(cc_db_tr_put(db, &b, "{\"text\":\"TR-B\"}"), 0);
    CHECK_INT(cc_db_tr_put(db, &u, "{\"text\":\"TR-U\"}"), 0);
    CHECK_INT(cc_db_tr_put(db, &o, "{\"text\":\"TR-O\"}"), 0);
    size_t removed = 9;
    CHECK_INT(cc_db_msgs_truncate(db, "r2", at_us(3, 0), &removed), 0); /* r2 没有消息日志 */
    CHECK_INT(removed, 0);
    CHECK(!acct_exists("u1", "m-r2.log"));
    CHECK_INT(cc_db_tr_get(db, &a, &t), 1);
    CHECK_INT(cc_db_tr_get(db, &u, &t), 1); /* 时间不知道的也删 */
    CHECK_INT(cc_db_tr_get(db, &q, &t), 1); /* 消息时间恰好等于 cutoff 的删（<= cutoff） */
    CHECK_INT(cc_db_tr_get(db, &b, &t), 0);
    CHECK_STR(t, "{\"text\":\"TR-B\"}"); /* 读出来不带时间前缀 */
    free(t);
    t = NULL;
    CHECK_INT(cc_db_tr_get(db, &o, &t), 0); /* 别的会话不动 */
    free(t);
    t = NULL;
    /* 加密消息：不写，并删同键旧条目 */
    cc_db_tr_key e = { "r3", "m9", "o9", NULL, "es", NULL, at_us(1, 0), false };
    CHECK_INT(cc_db_tr_put(db, &e, "{\"text\":\"TR-E\"}"), 0);
    CHECK_INT(cc_db_tr_get(db, &e, &t), 0);
    free(t);
    t = NULL;
    e.encrypted = true;
    CHECK_INT(cc_db_tr_put(db, &e, "{\"text\":\"TR-E2\"}"), 0);
    CHECK_INT(cc_db_tr_get(db, &e, &t), 1);
    CHECK_INT(cc_db_tr_put(db, &e, "{\"text\":\"TR-E2\"}"), 0);
    CHECK_INT(cc_db_tr_get(db, &e, &t), 1);

    /* 删加密行 / 删消息时同时删翻译：apply（加密覆盖、delete_ids）、replace、confirm，以及没有日志的会话 */
    char j[6][512];
    const char *pg[3] = { msg_json(j[0], sizeof j[0], "r1", "m1", 1, 0, "x1"), msg_json(j[1], sizeof j[1], "r1", "m2", 2, 0, "x2"),
                          msg_json(j[2], sizeof j[2], "r1", "m3", 3, 0, "x3") };
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg, 3, false, 1), 0);
    cc_db_tr_key t1 = { "r1", "m1", "x1", NULL, "es", NULL, at_us(1, 0), false };
    cc_db_tr_key t2 = { "r1", "m2", "x2", NULL, "es", NULL, at_us(2, 0), false };
    cc_db_tr_key t3 = { "r1", "m3", "x3", NULL, "es", NULL, at_us(3, 0), false };
    cc_db_tr_key t4 = { "r1", "m4", "x4", NULL, "es", NULL, at_us(4, 0), false };
    cc_db_tr_key t5 = { "r5", "m1", "x5", NULL, "es", NULL, at_us(4, 0), false };
    CHECK_INT(cc_db_tr_put(db, &t1, "{\"text\":\"TR-1\"}"), 0);
    CHECK_INT(cc_db_tr_put(db, &t2, "{\"text\":\"TR-2\"}"), 0);
    CHECK_INT(cc_db_tr_put(db, &t3, "{\"text\":\"TR-3\"}"), 0);
    CHECK_INT(cc_db_tr_put(db, &t4, "{\"text\":\"TR-4\"}"), 0);
    CHECK_INT(cc_db_tr_put(db, &t5, "{\"text\":\"TR-5\"}"), 0);
    const char *up[1] = { enc_json(j[3], sizeof j[3], "r1", "m1", 1) };
    CHECK_INT(cc_db_msgs_apply(db, "r1", up, 1, NULL, 0, -1), 0);
    CHECK_INT(cc_db_tr_get(db, &t1, &t), 1);
    cc_db_msg one;
    CHECK_INT(cc_db_msg_get(db, "r1", "m1", &one), 1);
    const char *dels[1] = { "m2" };
    CHECK_INT(cc_db_msgs_apply(db, "r1", NULL, 0, dels, 1, -1), 0);
    CHECK_INT(cc_db_tr_get(db, &t2, &t), 1);
    const char *pg2[2] = { enc_json(j[4], sizeof j[4], "r1", "m3", 3), msg_json(j[5], sizeof j[5], "r1", "m5", 5, 0, "x5") };
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg2, 2, false, 2), 0);
    CHECK_INT(cc_db_tr_get(db, &t3, &t), 1);
    CHECK_INT(cc_db_msg_confirm(db, "r1", LID1, enc_json(j[3], sizeof j[3], "r1", "m4", 4)), 0);
    CHECK_INT(cc_db_tr_get(db, &t4, &t), 1);
    const char *dels5[1] = { "m1" };
    CHECK_INT(cc_db_msgs_apply(db, "r5", NULL, 0, dels5, 1, -1), 0); /* r5 没有消息日志 */
    CHECK_INT(cc_db_tr_get(db, &t5, &t), 1);
    CHECK(!acct_exists("u1", "m-r5.log"));
    cc_db_close(db);
    /* 被删的译文已压实掉 */
    CHECK(!acct_has("u1", "TR-A"));
    CHECK(!acct_has("u1", "TR-Q"));
    CHECK(!acct_has("u1", "TR-U"));
    CHECK(!acct_has("u1", "TR-E"));
    CHECK(!acct_has("u1", "TR-1"));
    CHECK(!acct_has("u1", "TR-2"));
    CHECK(!acct_has("u1", "TR-3"));
    CHECK(!acct_has("u1", "TR-4"));
    CHECK(!acct_has("u1", "TR-5"));
    CHECK(acct_has("u1", "TR-B"));
    CHECK(acct_has("u1", "TR-O"));
}

/* 第 4 条：回执不为没有缓存的会话建日志 */
void test_db_confirm_no_orphan(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    char s[512], p1[512], p2[512];
    /* 没有日志：什么都不建 */
    CHECK_INT(cc_db_msg_confirm(db, "r1", LID1, msg_json(s, sizeof s, "r1", "srv-1", 5, 0, "x")), 0);
    CHECK(!acct_exists("u1", "m-r1.log"));
    /* 只有待发行（没有缓存状态）：删本地行，日志空了删文件，不写服务端行 */
    CHECK_INT(cc_db_msg_put_pending(db, "r2", LID2, CC_DB_SENDING, pending_json(p1, sizeof p1, "r2", LID2, 5)), 0);
    CHECK(acct_exists("u1", "m-r2.log"));
    CHECK_INT(cc_db_msg_confirm(db, "r2", LID2, msg_json(s, sizeof s, "r2", "srv-2", 5, 0, "x")), 0);
    CHECK(!acct_exists("u1", "m-r2.log"));
    cc_db_msg one;
    CHECK_INT(cc_db_msg_get(db, "r2", "srv-2", &one), 1);
    char **ob = NULL;
    size_t on = 9;
    CHECK_INT(cc_db_outbox(db, &ob, &on), 0);
    CHECK_INT(on, 0);
    cc_db_strings_free(ob, 2 * on);
    /* 还有别的待发行：日志留着，只剩那条 */
    CHECK_INT(cc_db_msg_put_pending(db, "r3", LID1, CC_DB_SENDING, pending_json(p1, sizeof p1, "r3", LID1, 5)), 0);
    CHECK_INT(cc_db_msg_put_pending(db, "r3", LID2, CC_DB_SENDING, pending_json(p2, sizeof p2, "r3", LID2, 6)), 0);
    CHECK_INT(cc_db_msg_confirm(db, "r3", LID1, msg_json(s, sizeof s, "r3", "srv-3", 5, 0, "x")), 0);
    cc_db_msg *rows = NULL;
    size_t n = 0;
    cc_db_room_info info;
    CHECK_INT(cc_db_msgs_latest(db, "r3", 10, &rows, &n, &info), 0);
    CHECK_INT(n, 1);
    if (n == 1) CHECK_STR(rows[0].id, LID2);
    CHECK(!info.cached);
    CHECK_INT(info.confirmed, 0);
    cc_db_msgs_free(rows, n);
    cc_db_close(db);
}

/* 第 5 条：日志暂时打不开时保留待发索引 */
void test_db_outbox_transient(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    char p1[512];
    CHECK_INT(cc_db_msg_put_pending(db, "r1", LID1, CC_DB_SENDING, pending_json(p1, sizeof p1, "r1", LID1, 5)), 0);
    cc_db_close(db);
    db = open_db("u1"); /* 日志没打开：下面 outbox 要去打开它 */
    if (!db) return;
    cc_db_test_faults(db, 0, 1);
    char **ob = NULL;
    size_t on = 9;
    CHECK_INT(cc_db_outbox(db, &ob, &on), 0);
    CHECK_INT(on, 0); /* 这次核对不了：不返回，但也不删 */
    cc_db_strings_free(ob, 2 * on);
    CHECK_INT(cc_db_outbox(db, &ob, &on), 0);
    CHECK_INT(on, 1);
    if (on == 1) {
        CHECK_STR(ob[0], "r1");
        CHECK_STR(ob[1], LID1);
    }
    cc_db_strings_free(ob, 2 * on);
    cc_db_close(db);
    /* 文件确实不在：清掉 */
    char path[1200];
    acct_file(path, sizeof path, "u1", "m-r1.log");
    CHECK_INT(cc_path_remove(path), 0);
    db = open_db("u1");
    if (!db) return;
    CHECK_INT(cc_db_outbox(db, &ob, &on), 0);
    CHECK_INT(on, 0);
    cc_db_strings_free(ob, 2 * on);
    cc_db_close(db);
    db = open_db("u1");
    if (!db) return;
    cc_db_test_faults(db, 0, 1); /* 索引已清：不会再去开日志 */
    CHECK_INT(cc_db_outbox(db, &ob, &on), 0);
    CHECK_INT(on, 0);
    cc_db_strings_free(ob, 2 * on);
    cc_db_close(db);
}

/* 第 7 条：截断、删消息、加密覆盖之后，被删的正文不留在磁盘上 */
void test_db_compact_after_delete(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    char j[4][512];
    const char *pg[3] = { msg_json(j[0], sizeof j[0], "r1", "m1", 1, 0, "GONE-TRUNC"),
                          msg_json(j[1], sizeof j[1], "r1", "m2", 2, 0, "GONE-DEL"),
                          msg_json(j[2], sizeof j[2], "r1", "m3", 3, 0, "GONE-ENC") };
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg, 3, false, 1), 0);
    size_t removed = 0;
    CHECK_INT(cc_db_msgs_truncate(db, "r1", at_us(1, 0), &removed), 0);
    CHECK_INT(removed, 1);
    CHECK(!acct_has("u1", "GONE-TRUNC"));
    CHECK(acct_has("u1", "GONE-DEL"));
    const char *dels[1] = { "m2" };
    CHECK_INT(cc_db_msgs_apply(db, "r1", NULL, 0, dels, 1, -1), 0);
    CHECK(!acct_has("u1", "GONE-DEL"));
    const char *up[1] = { enc_json(j[3], sizeof j[3], "r1", "m3", 3) };
    CHECK_INT(cc_db_msgs_apply(db, "r1", up, 1, NULL, 0, -1), 0);
    CHECK(!acct_has("u1", "GONE-ENC"));
    /* 没有缓存状态的日志里删待发行：还有别的就压实，空了就删文件 */
    char p1[512], p2[512];
    CHECK_INT(cc_db_msg_put_pending(db, "r4", LID1, CC_DB_FAILED, msg_json(p2, sizeof p2, "r4", LID1, 5, 0, "GONE-PEND")), 0);
    CHECK_INT(cc_db_msg_put_pending(db, "r4", LID2, CC_DB_FAILED, pending_json(p1, sizeof p1, "r4", LID2, 6)), 0);
    const char *d4[1] = { LID1 };
    CHECK_INT(cc_db_msgs_apply(db, "r4", NULL, 0, d4, 1, -1), 0);
    CHECK(!acct_has("u1", "GONE-PEND"));
    CHECK(acct_exists("u1", "m-r4.log"));
    /* 会话清空：日志连同它的压实临时文件一起删 */
    const char *pg3[1] = { msg_json(j[0], sizeof j[0], "r3", "m1", 1, 0, "x") };
    CHECK_INT(cc_db_msgs_replace(db, "r3", pg3, 1, false, 1), 0);
    put_file("u1", "m-r3.log.compact", "GONE-TMP");
    CHECK_INT(cc_db_room_clear(db, "r3"), 0);
    CHECK(!acct_has("u1", "GONE-TMP"));
    CHECK(!acct_exists("u1", "m-r3.log"));

    CHECK_INT(cc_db_msg_put_pending(db, "r2", LID1, CC_DB_FAILED, pending_json(p1, sizeof p1, "r2", LID1, 5)), 0);
    const char *dl[1] = { LID1 };
    CHECK_INT(cc_db_msgs_apply(db, "r2", NULL, 0, dl, 1, -1), 0);
    CHECK(!acct_exists("u1", "m-r2.log"));
    cc_db_close(db);
}

/* 第 8 条：草稿清空失败时内存与磁盘一致——重启不复活，句柄丢了下次清空照样去删 */
void test_db_drafts_clear_fault(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    /* 删文件失败：逐条删再压实兜底 */
    CHECK_INT(cc_db_draft_set(db, "r1", "DRAFT-A", NULL), 0);
    CHECK_INT(cc_db_flush(db), 0);
    cc_db_test_faults(db, 1000, 0);
    CHECK_INT(cc_db_drafts_clear(db), 0);
    CHECK_INT(cc_db_flush(db), 0);
    cc_db_test_faults(db, 0, 0);
    CHECK_INT(cc_db_drafts_count(db), 0);
    cc_db_close(db);
    CHECK(!acct_has("u1", "DRAFT-A"));
    CHECK(!acct_exists("u1", "drafts-clear.dat"));
    /* 删文件与重开都失败（关闭时的重试也失败）：内存已清，标记留下；重启时先清再加载 */
    db = open_db("u1");
    if (!db) return;
    CHECK_INT(cc_db_drafts_count(db), 0);
    CHECK_INT(cc_db_draft_set(db, "r1", "DRAFT-B", NULL), 0);
    CHECK_INT(cc_db_flush(db), 0);
    cc_db_test_faults(db, 1000, 1000);
    CHECK_INT(cc_db_drafts_clear(db), 0);
    CHECK(cc_db_flush(db) != 0);
    CHECK_INT(cc_db_drafts_count(db), 0);
    CHECK(acct_exists("u1", "drafts-clear.dat"));
    cc_db_close(db);
    CHECK(acct_has("u1", "DRAFT-B"));
    db = open_db("u1");
    if (!db) return;
    CHECK_INT(cc_db_drafts_count(db), 0);
    cc_db_close(db);
    CHECK(!acct_has("u1", "DRAFT-B"));
    CHECK(!acct_exists("u1", "drafts-clear.dat"));
    /* 失败之后下一次清空照样去删（不因句柄丢失直接返回错误） */
    db = open_db("u1");
    if (!db) return;
    CHECK_INT(cc_db_draft_set(db, "r1", "DRAFT-C", NULL), 0);
    CHECK_INT(cc_db_flush(db), 0);
    cc_db_test_faults(db, 1000, 1);
    CHECK_INT(cc_db_drafts_clear(db), 0);
    CHECK(cc_db_flush(db) != 0);
    cc_db_test_faults(db, 0, 0);
    CHECK_INT(cc_db_drafts_clear(db), 0);
    CHECK_INT(cc_db_flush(db), 0);
    CHECK(!acct_has("u1", "DRAFT-C"));
    CHECK(!acct_exists("u1", "drafts-clear.dat"));
    CHECK_INT(cc_db_draft_set(db, "r2", "DRAFT-D", NULL), 0); /* 之后的草稿正常落盘 */
    cc_db_close(db);
    db = open_db("u1");
    if (!db) return;
    char *d = cc_db_draft_get(db, "r2");
    CHECK_STR(d, "DRAFT-D");
    free(d);
    /* 清空失败后、重启前写的草稿：下一次写入先重试清空，已清的不复活 */
    CHECK_INT(cc_db_draft_set(db, "r1", "DRAFT-E", NULL), 0);
    CHECK_INT(cc_db_flush(db), 0);
    cc_db_test_faults(db, 1000, 1);
    CHECK_INT(cc_db_drafts_clear(db), 0);
    CHECK(cc_db_flush(db) != 0);
    cc_db_test_faults(db, 0, 0);
    CHECK_INT(cc_db_draft_set(db, "r3", "DRAFT-F", NULL), 0);
    CHECK_INT(cc_db_flush(db), 0);
    cc_db_close(db);
    CHECK(!acct_has("u1", "DRAFT-E"));
    CHECK(!acct_has("u1", "DRAFT-D"));
    db = open_db("u1");
    if (!db) return;
    CHECK_INT(cc_db_drafts_count(db), 1);
    d = cc_db_draft_get(db, "r3");
    CHECK_STR(d, "DRAFT-F");
    free(d);
    cc_db_close(db);
}

/* 第 9 条：未退出换账号登录按被动结束处理；打开失败后手动退出按目录清理 */
void test_db_core_switch_account(void) {
    fresh();
    testsrv_handler = db_srv;
    testsrv_handler_user = NULL;
    g_srv_mode = 0;
    g_login_uid = "uid-7";
    int port = 0;
    testsrv *s = testsrv_start(SRV_HTTP_FN, &port);
    CHECK(s != NULL);
    if (!s) return;
    char base[64];
    snprintf(base, sizeof base, "http://127.0.0.1:%d", port);
    dwaker w;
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
    cfg.wake = dw_wake;
    cfg.wake_user = &w;
    cc_core *c = cc_core_create(&cfg);
    CHECK(c != NULL);
    if (!c) {
        testsrv_stop(s, NULL);
        return;
    }
    cc_user_prefs up;
    cc_db *db = NULL;
    CHECK_INT(cc_db_open(g_dir, "uid-7", &db), 0);
    if (db) {
        CHECK_INT(cc_db_draft_set(db, "r1", "DA", NULL), 0);
        cc_db_chat_in in0[1] = { { "r1", "{\"room_id\":\"r1\"}" } };
        CHECK_INT(cc_db_chats_replace(db, in0, 1, 1, NULL), 0);
        cc_db_close(db);
    }
    db = NULL;
    CHECK_INT(cc_db_open(g_dir, "uid-8", &db), 0);
    if (db) {
        CHECK_INT(cc_db_draft_set(db, "r2", "DRAFT-8", NULL), 0);
        cc_db_close(db);
    }
    CHECK_INT(wait_for(c, &w, cc_auth_login(c, "alice", "pw"), 5000), CC_EV_DONE);
    CHECK_INT(cc_user_prefs_get(c, &up), 0);
    /* 没退出就登录 uid-8：uid-7 按被动结束处理（删草稿、留缓存），uid-8 打开 */
    g_login_uid = "uid-8";
    CHECK_INT(wait_for(c, &w, cc_auth_login(c, "bob", "pw"), 5000), CC_EV_DONE);
    CHECK_INT(cc_user_prefs_get(c, &up), 0);
    db = NULL;
    CHECK_INT(cc_db_open(g_dir, "uid-8", &db), CC_ERR_BUSY); /* uid-8 由核心打开着 */
    cc_db_close(db);
    db = NULL;
    CHECK_INT(cc_db_open(g_dir, "uid-7", &db), 0);
    if (db) {
        CHECK_INT(cc_db_drafts_count(db), 0);
        cc_db_chat *rows = NULL;
        size_t n = 0;
        CHECK_INT(cc_db_chats_load(db, &rows, &n, NULL), 0);
        CHECK_INT(n, 1);
        cc_db_chats_free(rows, n);
        cc_db_close(db);
    }
    /* 同一账号再登录：数据照常可用 */

    CHECK_INT(cc_chat_state_set(c, "r1", "{\"k\":1}"), 0);
    CHECK(acct_has("uid-8", "DRAFT-8"));
    CHECK_INT(wait_for(c, &w, cc_auth_login(c, "bob", "pw"), 5000), CC_EV_DONE);
    char buf[64];
    CHECK_INT(cc_chat_state_get(c, "r1", buf, sizeof buf), 7);
    CHECK(acct_has("uid-8", "DRAFT-8")); /* 沿用已打开的账号数据：不按被动结束删草稿 */
    /* uid-9 被另一个实例占着：登录照常、本地数据关闭；之后手动退出按目录清缓存，偏好留着 */
    db = NULL;
    CHECK_INT(cc_db_open(g_dir, "uid-9", &db), 0);
    if (db) {
        char m[512];
        const char *pg[1] = { msg_json(m, sizeof m, "r1", "m1", 1, 0, "PLAIN-9") };
        CHECK_INT(cc_db_msgs_replace(db, "r1", pg, 1, false, 1), 0);
        CHECK_INT(cc_db_draft_set(db, "r1", "DRAFT-9", NULL), 0);
        CHECK_INT(cc_db_user_prefs_set(db, true, "es", NULL), 0);
    }
    g_login_uid = "uid-9";
    CHECK_INT(wait_for(c, &w, cc_auth_login(c, "carol", "pw"), 5000), CC_EV_DONE);
    CHECK_INT(cc_user_prefs_get(c, &up), CC_ERR_CLOSED);
    cc_db_close(db);
    CHECK(acct_has("uid-9", "PLAIN-9"));
    CHECK_INT(wait_for(c, &w, cc_auth_logout(c), 8000), CC_EV_DONE);
    CHECK(!acct_has("uid-9", "PLAIN-9"));
    CHECK(!acct_has("uid-9", "DRAFT-9"));
    db = NULL;
    CHECK_INT(cc_db_open(g_dir, "uid-9", &db), 0);
    if (db) {
        bool at = false;
        char lang[16];
        cc_db_user_prefs_get(db, &at, lang);
        CHECK(at);
        CHECK_STR(lang, "es");
        cc_db_close(db);
    }
    cc_core_destroy(c);
    testsrv_stop(s, NULL);
    cc_cond_destroy(&w.cv);
    cc_mutex_destroy(&w.mu);
    g_login_uid = "uid-7";
}

/* T020/T021 登记的核心缺口 2：被动结束入口（被踢）。只删草稿与令牌，会话表、消息与待发消息保留，不撤销设备，推一次
 * CC_EV_SESSION_ENDED（code 为传入原因）；与手动退出对比；未登录 / 原因不合法拒绝；排队时已换会话不动新会话 */
static int g_pe_ended, g_pe_code;
static uint32_t pe_wait(cc_core *c, dwaker *w, cc_req req, int ms, char *payload, size_t cap) {
    uint64_t deadline = cc_now_ms() + (uint64_t)ms;
    for (;;) {
        const cc_event *ev = NULL;
        size_t n = cc_events_poll(c, &ev);
        uint32_t kind = 0;
        for (size_t i = 0; i < n; i++) {
            if (ev[i].kind == CC_EV_SESSION_ENDED) {
                g_pe_ended++;
                g_pe_code = ev[i].code;
            }
            if (req && ev[i].req == req) {
                kind = ev[i].kind;
                if (payload) snprintf(payload, cap, "%s", ev[i].payload_json);
            }
        }
        if (kind || !req) return kind;
        if (cc_now_ms() >= deadline) return 0;
        cc_mutex_lock(&w->mu);
        int before = w->wakes;
        while (w->wakes == before && cc_now_ms() < deadline) cc_cond_timedwait(&w->cv, &w->mu, 50);
        cc_mutex_unlock(&w->mu);
    }
}

/* 预置账号数据：草稿、会话表、一条已确认消息与一条待发消息 */
static void pe_seed(const char *uid) {
    cc_db *db = NULL;
    CHECK_INT(cc_db_open(g_dir, uid, &db), 0);
    if (!db) return;
    CHECK_INT(cc_db_draft_set(db, "r1", "DRAFT-PE", NULL), 0);
    cc_db_chat_in in0[1] = { { "r1", "{\"room_id\":\"r1\"}" } };
    CHECK_INT(cc_db_chats_replace(db, in0, 1, 1, NULL), 0);
    char m[512];
    const char *pg[1] = { msg_json(m, sizeof m, "r1", "m1", 1, 0, "PLAIN-PE") };
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg, 1, false, 1), 0);
    char pj[512];
    CHECK_INT(cc_db_msg_put_pending(db, "r1", LID1, CC_DB_FAILED, msg_json(pj, sizeof pj, "r1", LID1, 5, 0, "PENDING-PE")), 0);
    cc_db_close(db);
}

void test_db_core_end_passive(void) {
    fresh();
    testsrv_handler = db_srv;
    testsrv_handler_user = NULL;
    g_srv_mode = 0;
    g_login_uid = "uid-7";
    int port = 0;
    testsrv *s = testsrv_start(SRV_HTTP_FN, &port);
    CHECK(s != NULL);
    if (!s) return;
    char base[64];
    snprintf(base, sizeof base, "http://127.0.0.1:%d", port);
    dwaker w;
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
    cfg.wake = dw_wake;
    cfg.wake_user = &w;
    cc_core *c = cc_core_create(&cfg);
    CHECK(c != NULL);
    if (!c) {
        testsrv_stop(s, NULL);
        return;
    }
    /* 未登录、原因不合法：不提交 */
    CHECK(cc_auth_end_passive(c, CC_SESSION_KICKED) == 0);
    CHECK(cc_auth_end_passive(NULL, CC_SESSION_KICKED) == 0);
    pe_seed("uid-7");
    CHECK_INT(pe_wait(c, &w, cc_auth_login(c, "alice", "pw"), 5000, NULL, 0), CC_EV_DONE);
    CHECK(cc_auth_end_passive(c, 0) == 0);
    CHECK(cc_auth_end_passive(c, CC_SESSION_KICKED + 1) == 0);
    int revokes = __atomic_load_n(&g_revokes, __ATOMIC_SEQ_CST);
    g_pe_ended = 0;
    char pl[256];
    cc_req r = cc_auth_end_passive(c, CC_SESSION_KICKED);
    CHECK(r != 0);
    CHECK_INT(pe_wait(c, &w, r, 5000, pl, sizeof pl), CC_EV_DONE);
    CHECK(strstr(pl, "\"ended\":true") != NULL);
    pe_wait(c, &w, 0, 0, NULL, 0);
    CHECK_INT(g_pe_ended, 1);
    CHECK_INT(g_pe_code, CC_SESSION_KICKED);
    CHECK_INT(__atomic_load_n(&g_revokes, __ATOMIC_SEQ_CST), revokes); /* 不撤销设备（服务端已经踢了） */
    cc_session_info si;
    cc_session_get(c, &si);
    CHECK(!si.logged_in);
    /* 账号数据已关：草稿删了，会话表、已确认消息与待发消息都在 */
    cc_db *db = NULL;
    CHECK_INT(cc_db_open(g_dir, "uid-7", &db), 0);
    if (db) {
        CHECK_INT(cc_db_drafts_count(db), 0);
        cc_db_chat *rows = NULL;
        size_t n = 0;
        CHECK_INT(cc_db_chats_load(db, &rows, &n, NULL), 0);
        CHECK_INT(n, 1);
        cc_db_chats_free(rows, n);
        cc_db_msg *ms = NULL;
        size_t nm = 0;
        cc_db_room_info info;
        memset(&info, 0, sizeof info);
        CHECK_INT(cc_db_msgs_latest(db, "r1", 50, &ms, &nm, &info), 0);
        bool sent = false, pend = false;
        for (size_t i = 0; i < nm; i++) {
            sent |= !strcmp(ms[i].id, "m1");
            pend |= !strcmp(ms[i].id, LID1);
        }
        CHECK(sent && pend);
        cc_db_msgs_free(ms, nm);
        cc_db_close(db);
    }
    /* 已经结束：再提交返回 0 */
    CHECK(cc_auth_end_passive(c, CC_SESSION_KICKED) == 0);
    /* 排队时换了会话：被动结束提交时属于旧会话，执行前排在前面的登录已换成新会话——什么都不做（ended false、不推事件） */
    CHECK_INT(pe_wait(c, &w, cc_auth_login(c, "alice", "pw"), 5000, NULL, 0), CC_EV_DONE);
    __atomic_store_n(&g_login_delay, 300, __ATOMIC_SEQ_CST);
    cc_req relog = cc_auth_login(c, "alice", "pw");
    cc_req stale = cc_auth_end_passive(c, CC_SESSION_KICKED);
    CHECK(stale != 0);
    g_pe_ended = 0;
    CHECK(relog != 0);
    /* 被动结束排在登录之后执行：等到它的结果时登录已完成（两条结果可能同一批到达，只等后者） */
    CHECK_INT(pe_wait(c, &w, stale, 8000, pl, sizeof pl), CC_EV_DONE);
    __atomic_store_n(&g_login_delay, 0, __ATOMIC_SEQ_CST);
    CHECK(strstr(pl, "\"ended\":false") != NULL);
    pe_wait(c, &w, 0, 0, NULL, 0);
    CHECK_INT(g_pe_ended, 0);
    cc_session_get(c, &si);
    CHECK(si.logged_in);
    g_pe_ended = 0;
    /* 对比：手动退出清掉会话表、消息与待发 */
    CHECK_INT(pe_wait(c, &w, cc_auth_logout(c), 8000, NULL, 0), CC_EV_DONE);
    pe_wait(c, &w, 0, 0, NULL, 0);
    CHECK_INT(g_pe_ended, 0);
    db = NULL;
    CHECK_INT(cc_db_open(g_dir, "uid-7", &db), 0);
    if (db) {
        cc_db_chat *rows = NULL;
        size_t n = 0;
        cc_db_chats_load(db, &rows, &n, NULL);
        CHECK_INT(n, 0);
        cc_db_chats_free(rows, n);
        cc_db_close(db);
    }
    CHECK(!acct_has("uid-7", "PENDING-PE"));
    cc_core_destroy(c);
    testsrv_stop(s, NULL);
    cc_cond_destroy(&w.cv);
    cc_mutex_destroy(&w.mu);
}

/* ---------------------------------------------------------------- 第二轮复核 */

/* M2：手动退出的缓存清理失败要持久重试：删不掉清零兜底；全失败留 caches-clear.dat，关闭时再试，下次打开先清再用 */
void test_db_caches_clear_retry(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    char m[512], c1[1024];
    const char *pg[1] = { msg_json(m, sizeof m, "r1", "m1", 1, 0, "CC-MSG") };
    cc_db_chat_in in[1] = { { "r1", chat_json(c1, sizeof c1, "r1", "A", "CC-LAST") } };
    cc_db_tr_key k = { "r1", "m1", "CC-MSG", NULL, "es", NULL, at_us(1, 0), false };
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg, 1, false, 1), 0);
    CHECK_INT(cc_db_chats_replace(db, in, 1, 5, NULL), 0);
    CHECK_INT(cc_db_tr_put(db, &k, "{\"text\":\"CC-TR\"}"), 0);
    CHECK_INT(cc_db_draft_set(db, "r1", "CC-DRAFT", NULL), 0);
    /* 删文件全部失败：清成 0 字节兜底，照样算清干净 */
    cc_db_test_faults(db, 1000, 0);
    CHECK_INT(cc_db_clear_caches(db), 0);
    cc_db_test_faults(db, 0, 0);
    cc_db_close(db);
    CHECK(!acct_has("u1", "CC-MSG"));
    CHECK(!acct_has("u1", "CC-LAST"));
    CHECK(!acct_has("u1", "CC-TR"));
    CHECK(!acct_exists("u1", "caches-clear.dat"));
    CHECK(acct_has("u1", "CC-DRAFT")); /* 缓存清理不动草稿 */

    /* 删除与清零都失败：返回错误、留标记；关闭时的重试也失败；下次打开先清再用 */
    db = open_db("u1");
    if (!db) return;
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg, 1, false, 1), 0);
    CHECK_INT(cc_db_chats_replace(db, in, 1, 5, NULL), 0);
    CHECK_INT(cc_db_tr_put(db, &k, "{\"text\":\"CC-TR\"}"), 0);
    cc_db_test_faults(db, 1000, 0);
    fx(db, 0, 0, 1000, 0);
    CHECK(cc_db_clear_caches(db) != 0);
    CHECK(acct_exists("u1", "caches-clear.dat"));
    cc_db_close(db);
    CHECK(acct_has("u1", "CC-MSG"));
    CHECK(acct_has("u1", "CC-LAST"));
    CHECK(acct_exists("u1", "caches-clear.dat"));
    db = open_db("u1");
    if (!db) return;
    cc_db_chat *rows = NULL;
    size_t n = 9;
    CHECK_INT(cc_db_chats_load(db, &rows, &n, NULL), 0);
    CHECK_INT(n, 0);
    cc_db_chats_free(rows, n);
    cc_db_msg *mr = NULL;
    CHECK_INT(cc_db_msgs_latest(db, "r1", 10, &mr, &n, NULL), 0);
    CHECK_INT(n, 0);
    cc_db_msgs_free(mr, n);
    char *t = NULL;
    CHECK_INT(cc_db_tr_get(db, &k, &t), 1);
    CHECK_INT(cc_db_drafts_count(db), 1);
    cc_db_close(db);
    CHECK(!acct_has("u1", "CC-MSG"));
    CHECK(!acct_has("u1", "CC-LAST"));
    CHECK(!acct_has("u1", "CC-TR"));
    CHECK(!acct_exists("u1", "caches-clear.dat"));

    /* 清理失败后故障消失：关闭时的重试就清掉 */
    db = open_db("u1");
    if (!db) return;
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg, 1, false, 1), 0);
    cc_db_test_faults(db, 1000, 0);
    fx(db, 0, 0, 1000, 0);
    CHECK(cc_db_clear_caches(db) != 0);
    cc_db_test_faults(db, 0, 0);
    fx(db, 0, 0, 0, 0);
    cc_db_close(db);
    CHECK(!acct_has("u1", "CC-MSG"));
    CHECK(!acct_exists("u1", "caches-clear.dat"));
}

/* 缺口 1：scrub_pending 的独有场景——消息文件都删掉了、只有会话表压实失败（旧记录里还有 last_message）。
 * 这时目录里看不出残留，只能靠 scrub_pending 在下次打开时再清 */
void test_db_scrub_pending_only(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    char m[512], c1[1024];
    const char *pg[1] = { msg_json(m, sizeof m, "r1", "m1", 1, 0, "SP-MSG") };
    cc_db_chat_in in[1] = { { "r1", chat_json(c1, sizeof c1, "r1", "A", "SP-LAST") } };
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg, 1, false, 1), 0);
    CHECK_INT(cc_db_chats_replace(db, in, 1, 5, NULL), 0);
    fx(db, 1000, 0, 0, 0); /* 压实全部失败（含关闭时的重试） */
    CHECK(cc_db_set_persist(db, false) != 0);
    CHECK(!acct_exists("u1", "m-r1.log"));
    CHECK(!acct_has("u1", "SP-MSG"));
    CHECK(acct_has("u1", "\"scrub_pending\":true"));
    cc_db_chat *rows = NULL;
    size_t n = 0;
    CHECK_INT(cc_db_chats_load(db, &rows, &n, NULL), 0); /* 有效值里已经没有预览 */
    CHECK_INT(n, 1);
    if (n == 1) CHECK(strstr(rows[0].json, "SP-LAST") == NULL);
    cc_db_chats_free(rows, n);
    cc_db_close(db);
    CHECK(acct_has("u1", "SP-LAST")); /* 旧记录里还在 */
    db = open_db("u1");
    if (!db) return;
    cc_db_close(db);
    CHECK(!acct_has("u1", "SP-LAST"));
    CHECK(acct_has("u1", "\"scrub_pending\":false"));
}

/* L1、L6：截断时翻译按会话索引跳过（没有译文、时间下界晚于 cutoff 时不扫描不读值）；读不出值的按时间未知删 */
void test_db_tr_index(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    char *t = NULL;
    cc_db_tr_key a = { "r1", "m1", "o1", NULL, "es", NULL, at_us(5, 0), false };
    cc_db_tr_key b = { "r1", "m2", "o2", NULL, "es", NULL, at_us(8, 0), false };
    CHECK_INT(cc_db_tr_put(db, &a, "{\"text\":\"TI-A\"}"), 0);
    CHECK_INT(cc_db_tr_put(db, &b, "{\"text\":\"TI-B\"}"), 0);
    for (int i = 0; i < 50; i++) { /* 别的会话的译文：扫描它们才有代价 */
        char room[16];
        snprintf(room, sizeof room, "x%d", i);
        cc_db_tr_key x = { room, "m1", "o", NULL, "es", NULL, at_us(1, 0), false };
        CHECK_INT(cc_db_tr_put(db, &x, "{\"text\":\"x\"}"), 0);
    }
    cc_db_test_counters c0, c1, c2, c3;
    cc_db_test_counters_get(db, &c0);
    size_t removed = 9;
    CHECK_INT(cc_db_msgs_truncate(db, "r9", at_us(3, 0), &removed), 0); /* 没有译文的会话 */
    cc_db_test_counters_get(db, &c1);
    CHECK_INT(c1.tr_keys_scanned - c0.tr_keys_scanned, 0);
    CHECK_INT(c1.tr_values_read - c0.tr_values_read, 0);
    CHECK_INT(cc_db_msgs_truncate(db, "r1", at_us(3, 0), &removed), 0); /* 第一次：读该会话的值，得到下界 */
    cc_db_test_counters_get(db, &c2);
    CHECK_INT(c2.tr_values_read - c1.tr_values_read, 2);
    CHECK_INT(cc_db_msgs_truncate(db, "r1", at_us(3, 0), &removed), 0); /* 之后：下界 5s > cutoff，直接跳过 */
    CHECK_INT(cc_db_msgs_truncate(db, "r1", at_us(4, 999999), &removed), 0);
    cc_db_test_counters_get(db, &c3);
    CHECK_INT(c3.tr_keys_scanned - c2.tr_keys_scanned, 0);
    CHECK_INT(c3.tr_values_read - c2.tr_values_read, 0);
    CHECK_INT(cc_db_tr_get(db, &a, &t), 0);
    free(t);
    t = NULL;
    /* 新写一条更早的：下界跟着变，截断照样删到它 */
    cc_db_tr_key e = { "r1", "m3", "o3", NULL, "es", NULL, at_us(2, 0), false };
    CHECK_INT(cc_db_tr_put(db, &e, "{\"text\":\"TI-E\"}"), 0);
    CHECK_INT(cc_db_msgs_truncate(db, "r1", at_us(3, 0), &removed), 0);
    CHECK_INT(cc_db_tr_get(db, &e, &t), 1);
    /* cutoff 等于下界：要删 */
    CHECK_INT(cc_db_msgs_truncate(db, "r1", at_us(5, 0), &removed), 0);
    CHECK_INT(cc_db_tr_get(db, &a, &t), 1);
    CHECK_INT(cc_db_tr_get(db, &b, &t), 0);
    free(t);
    t = NULL;
    /* 值读不出来：按时间未知删（不保留）。重开后索引只从键重建、下界未知，截断要读值 */
    cc_db_tr_key d = { "r2", "m1", "o1", NULL, "es", NULL, at_us(9, 0), false };
    CHECK_INT(cc_db_tr_put(db, &d, "{\"text\":\"TI-D\"}"), 0);
    cc_db_close(db);
    db = open_db("u1");
    if (!db) return;
    CHECK_INT(cc_db_flush(db), 0); /* 没有排着的维护，存储线程空闲 */
    cc_fileio_test_faults(0, -1, -1);
    CHECK_INT(cc_db_msgs_truncate(db, "r2", at_us(3, 0), &removed), 0);
    cc_fileio_test_faults(-1, -1, -1);
    CHECK_INT(cc_db_flush(db), 0);
    CHECK_INT(cc_db_tr_get(db, &d, &t), 1);
    /* 重开后索引从键重建，规则不变 */
    cc_db_close(db);
    CHECK(!acct_has("u1", "TI-D"));
    db = open_db("u1");
    if (!db) return;
    CHECK_INT(cc_db_msgs_truncate(db, "r1", at_us(8, 0), &removed), 0);
    CHECK_INT(cc_db_tr_get(db, &b, &t), 1);
    CHECK_INT(cc_db_tr_count(db), 50);
    cc_db_close(db);
}

/* L2：压实失败后排定重试（flush 时立即做）；句柄丢失时关闭重开、之后照常读写；撤回带翻译时翻译日志延后合并压实，
 * 加密覆盖仍立即压实 */
void test_db_compact_retry(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    char j[6][512];
    const char *pg[3] = { msg_json(j[0], sizeof j[0], "r1", "m1", 1, 0, "CR-1"), msg_json(j[1], sizeof j[1], "r1", "m2", 2, 0, "CR-2"),
                          msg_json(j[2], sizeof j[2], "r1", "m3", 3, 0, "CR-3") };
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg, 3, false, 1), 0);
    /* 压实失败：排定重试、不影响返回值（第三轮 L7），被删正文暂时还在；之后重试把它压掉 */
    fx(db, 1, 0, 0, 0);
    const char *d1[1] = { "m1" };
    CHECK_INT(cc_db_msgs_apply(db, "r1", NULL, 0, d1, 1, -1), 0);
    CHECK(acct_has("u1", "CR-1"));
    CHECK_INT(cc_db_flush(db), 0);
    CHECK(!acct_has("u1", "CR-1"));
    /* 句柄丢失：关闭并重开，之后照常读写 */
    fx(db, 0, 1, 0, 0);
    const char *d2[1] = { "m2" };
    CHECK_INT(cc_db_msgs_apply(db, "r1", NULL, 0, d2, 1, -1), 0);
    cc_db_msg *rows = NULL;
    size_t n = 0;
    CHECK_INT(cc_db_msgs_latest(db, "r1", 10, &rows, &n, NULL), 0);
    CHECK_INT(n, 1);
    cc_db_msgs_free(rows, n);
    const char *up[1] = { msg_json(j[3], sizeof j[3], "r1", "m4", 4, 0, "CR-4") };
    CHECK_INT(cc_db_msgs_apply(db, "r1", up, 1, NULL, 0, -1), 0);
    CHECK_INT(cc_db_msgs_latest(db, "r1", 10, &rows, &n, NULL), 0);
    CHECK_INT(n, 2);
    cc_db_msgs_free(rows, n);
    CHECK_INT(cc_db_flush(db), 0);
    CHECK(!acct_has("u1", "CR-2"));
    /* 翻译日志句柄丢失（加密覆盖的立即压实时）：重开，之后照常读写 */
    char *t = NULL;
    cc_db_tr_key e = { "r1", "m9", "o9", NULL, "es", NULL, at_us(9, 0), false };
    CHECK_INT(cc_db_tr_put(db, &e, "{\"text\":\"CR-TE\"}"), 0);
    e.encrypted = true;
    fx(db, 0, 1, 0, 0);
    CHECK_INT(cc_db_tr_put(db, &e, "{\"text\":\"x\"}"), 0);
    e.encrypted = false;
    CHECK_INT(cc_db_tr_put(db, &e, "{\"text\":\"CR-TF\"}"), 0);
    CHECK_INT(cc_db_tr_get(db, &e, &t), 0);
    CHECK_STR(t, "{\"text\":\"CR-TF\"}");
    free(t);
    t = NULL;
    /* 撤回带翻译：连续几次删除不各自重写翻译日志，合并成一次 */
    cc_db_tr_key t3 = { "r1", "m3", "CR-3", NULL, "es", NULL, at_us(3, 0), false };
    cc_db_tr_key t4 = { "r1", "m4", "CR-4", NULL, "es", NULL, at_us(4, 0), false };
    CHECK_INT(cc_db_tr_put(db, &t3, "{\"text\":\"CR-T3\"}"), 0);
    CHECK_INT(cc_db_tr_put(db, &t4, "{\"text\":\"CR-T4\"}"), 0);
    cc_db_test_counters c0, c1, c2;
    cc_db_test_counters_get(db, &c0);
    const char *d3[1] = { "m3" }, *d4[1] = { "m4" };
    CHECK_INT(cc_db_msgs_apply(db, "r1", NULL, 0, d3, 1, -1), 0);
    CHECK_INT(cc_db_msgs_apply(db, "r1", NULL, 0, d4, 1, -1), 0);
    CHECK_INT(cc_db_tr_get(db, &t3, &t), 1);
    CHECK_INT(cc_db_tr_get(db, &t4, &t), 1);
    cc_db_test_counters_get(db, &c1);
    CHECK_INT(c1.tr_compactions - c0.tr_compactions, 0);
    CHECK_INT(cc_db_flush(db), 0);
    cc_db_test_counters_get(db, &c2);
    CHECK_INT(c2.tr_compactions - c1.tr_compactions, 1);
    CHECK(!acct_has("u1", "CR-T3"));
    CHECK(!acct_has("u1", "CR-T4"));
    /* 加密覆盖：立即压实（加密内容的译文不落盘，不等延后） */
    const char *pg5[1] = { msg_json(j[4], sizeof j[4], "r1", "m5", 5, 0, "CR-5") };
    CHECK_INT(cc_db_msgs_apply(db, "r1", pg5, 1, NULL, 0, -1), 0);
    cc_db_tr_key t5 = { "r1", "m5", "CR-5", NULL, "es", NULL, at_us(5, 0), false };
    CHECK_INT(cc_db_tr_put(db, &t5, "{\"text\":\"CR-T5\"}"), 0);
    const char *e5[1] = { enc_json(j[5], sizeof j[5], "r1", "m5", 5) };
    CHECK_INT(cc_db_msgs_apply(db, "r1", e5, 1, NULL, 0, -1), 0);
    CHECK(!acct_has("u1", "CR-T5"));
    CHECK(!acct_has("u1", "CR-5"));
    cc_db_close(db);
}

/* L5：删掉的会话（单删、整体替换时不在新列表里）的预览正文不留在会话表旧记录里 */
void test_db_chats_compact(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    char c1[1024], c2[1024], c3[1024];
    cc_db_chat_in in[2] = { { "r1", chat_json(c1, sizeof c1, "r1", "A", "CH-1") }, { "r2", chat_json(c2, sizeof c2, "r2", "B", "CH-2") } };
    CHECK_INT(cc_db_chats_replace(db, in, 2, 5, NULL), 0);
    CHECK_INT(cc_db_chat_remove(db, "r1"), 0);
    CHECK_INT(cc_db_flush(db), 0);
    CHECK(!acct_has("u1", "CH-1"));
    CHECK(acct_has("u1", "CH-2"));
    cc_db_chat_in in2[1] = { { "r3", chat_json(c3, sizeof c3, "r3", "C", "CH-3") } };
    CHECK_INT(cc_db_chats_replace(db, in2, 1, 6, NULL), 0);
    CHECK_INT(cc_db_flush(db), 0);
    CHECK(!acct_has("u1", "CH-2"));
    CHECK(acct_has("u1", "CH-3"));
    /* 不存在的会话删除：什么都不做 */
    cc_db_test_counters a, b;
    cc_db_test_counters_get(db, &a);
    CHECK_INT(cc_db_chat_remove(db, "r9"), 0);
    CHECK_INT(cc_db_flush(db), 0);
    cc_db_test_counters_get(db, &b);
    CHECK_INT(b.chats_compactions - a.chats_compactions, 0);
    cc_db_close(db);
}

/* L4：草稿清空持续失败时按写入次数退避重试；标记写不进去时关闭前补写并重试，重启后已清的草稿不复活 */
void test_db_drafts_backoff(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    CHECK_INT(cc_db_draft_set(db, "r1", "DB-A", NULL), 0);
    CHECK_INT(cc_db_flush(db), 0);
    cc_db_test_faults(db, 1000, 1000);
    cc_db_test_counters c0, c1;
    cc_db_test_counters_get(db, &c0);
    CHECK_INT(cc_db_drafts_clear(db), 0);
    for (int i = 0; i < 10; i++) {
        char txt[16];
        snprintf(txt, sizeof txt, "w%d", i);
        CHECK_INT(cc_db_draft_set(db, "r2", txt, NULL), 0);
    }
    CHECK(cc_db_flush(db) != 0);
    cc_db_test_counters_get(db, &c1);
    CHECK_INT(c1.drafts_wipes - c0.drafts_wipes, 4); /* 清空 1 次 + 第 1、3、7 次写入时重试 */
    cc_db_close(db);
    db = open_db("u1");
    if (!db) return;
    CHECK_INT(cc_db_drafts_count(db), 0);
    CHECK_INT(cc_db_draft_set(db, "r1", "DB-B", NULL), 0);
    CHECK_INT(cc_db_flush(db), 0);
    /* 标记写失败 + 删文件与重开都失败：磁盘上没有标记；关闭时重试补写标记 */
    cc_db_test_faults(db, 1000, 1000);
    fx(db, 0, 0, 0, 1);
    CHECK_INT(cc_db_drafts_clear(db), 0);
    CHECK(cc_db_flush(db) != 0);
    CHECK(!acct_exists("u1", "drafts-clear.dat"));
    cc_db_close(db);
    CHECK(acct_exists("u1", "drafts-clear.dat"));
    CHECK(acct_has("u1", "DB-B"));
    db = open_db("u1");
    if (!db) return;
    CHECK_INT(cc_db_drafts_count(db), 0);
    cc_db_close(db);
    CHECK(!acct_has("u1", "DB-B"));
    CHECK(!acct_exists("u1", "drafts-clear.dat"));
}

/* ---------------------------------------------------------------- 第三轮复核 */

static size_t outbox_n(cc_db *db) {
    char **ob = NULL;
    size_t on = 0;
    CHECK_INT(cc_db_outbox(db, &ob, &on), 0);
    cc_db_strings_free(ob, 2 * on);
    return on;
}

static size_t latest_n(cc_db *db, const char *room, cc_db_room_info *info) {
    cc_db_msg *rows = NULL;
    size_t n = 0;
    CHECK_INT(cc_db_msgs_latest(db, room, 50, &rows, &n, info), 0);
    cc_db_msgs_free(rows, n);
    return n;
}

/* 中 1：打开时执行 caches-clear.dat 失败（删除与清零都失败），会话照常进行、离线写了待发行；关闭时的重试只删会话表、
 * 已确认消息、翻译，待发行与待发索引保留。有待发行的日志删了已确认行但压实失败时标记留着，重试时补压实 */
void test_db_r3_open_wipe_keeps_pending(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    char m[512], c1[1024], p1[512], p2[512];
    const char *pg[1] = { msg_json(m, sizeof m, "r1", "m1", 1, 0, "R3-OLD") };
    cc_db_chat_in in[1] = { { "r1", chat_json(c1, sizeof c1, "r1", "A", "R3-LAST") } };
    cc_db_tr_key k = { "r1", "m1", "R3-OLD", NULL, "es", NULL, at_us(1, 0), false };
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg, 1, false, 1), 0);
    CHECK_INT(cc_db_chats_replace(db, in, 1, 5, NULL), 0);
    CHECK_INT(cc_db_tr_put(db, &k, "{\"text\":\"R3-TR\"}"), 0);
    cc_db_close(db);
    put_file("u1", "caches-clear.dat", "1");
    cc_db_test_fault_set f = { 0, 0, 1000, 0 };
    cc_db_test_next_open_faults(1000, 0, &f); /* 打开时的清理：删除与清零全部失败 */
    db = open_db("u1");
    if (!db) return;
    cc_db_test_faults(db, 0, 0);
    fx(db, 0, 0, 0, 0);
    CHECK(acct_exists("u1", "caches-clear.dat"));
    CHECK(acct_has("u1", "R3-OLD"));
    CHECK_INT(cc_db_msg_put_pending(db, "r2", LID1, CC_DB_FAILED, msg_json(p1, sizeof p1, "r2", LID1, 5, 0, "R3-PEND1")), 0);
    CHECK_INT(cc_db_msg_put_pending(db, "r1", LID2, CC_DB_FAILED, msg_json(p2, sizeof p2, "r1", LID2, 6, 0, "R3-PEND2")), 0);
    cc_db_close(db); /* 关闭时重试清理：保留待发行 */
    CHECK(!acct_exists("u1", "caches-clear.dat"));
    CHECK(!acct_has("u1", "R3-OLD"));
    CHECK(!acct_has("u1", "R3-LAST"));
    CHECK(!acct_has("u1", "R3-TR"));
    CHECK(acct_has("u1", "R3-PEND1"));
    CHECK(acct_has("u1", "R3-PEND2"));
    db = open_db("u1");
    if (!db) return;
    CHECK_INT(outbox_n(db), 2);
    cc_db_room_info info;
    CHECK_INT(latest_n(db, "r1", &info), 1);
    CHECK(!info.cached);
    CHECK_INT(info.pending, 1);
    CHECK_INT(latest_n(db, "r2", NULL), 1);
    cc_db_chat *rows = NULL;
    size_t n = 9;
    CHECK_INT(cc_db_chats_load(db, &rows, &n, NULL), 0);
    CHECK_INT(n, 0);
    cc_db_chats_free(rows, n);

    /* 有待发行的日志：已确认行删了但压实失败 → 标记留着；关闭时重试补压实（这时已没有已确认行可删） */
    const char *pg3[1] = { msg_json(m, sizeof m, "r1", "m3", 3, 0, "R3-OLD3") };
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg3, 1, false, 1), 0);
    cc_db_close(db);
    put_file("u1", "caches-clear.dat", "1");
    cc_db_test_fault_set f2 = { 1000, 0, 0, 0 };
    cc_db_test_next_open_faults(0, 0, &f2);
    db = open_db("u1");
    if (!db) return;
    fx(db, 0, 0, 0, 0);
    CHECK(acct_exists("u1", "caches-clear.dat"));
    CHECK(acct_has("u1", "R3-OLD3"));
    CHECK_INT(latest_n(db, "r1", NULL), 1); /* 有效内容里已只剩待发行 */
    cc_db_close(db);
    CHECK(!acct_exists("u1", "caches-clear.dat"));
    CHECK(!acct_has("u1", "R3-OLD3"));
    CHECK(acct_has("u1", "R3-PEND2"));
    db = open_db("u1");
    if (!db) return;
    CHECK_INT(outbox_n(db), 2);
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg3, 1, false, 1), 0);
    cc_db_close(db);

    /* 低 3：标记读不出来（这里是超长）按“有”处理：照样清缓存，待发行保留 */
    char big[200];
    memset(big, 'x', sizeof big - 1);
    big[sizeof big - 1] = 0;
    put_file("u1", "caches-clear.dat", big);
    db = open_db("u1");
    if (!db) return;
    CHECK_INT(outbox_n(db), 2);
    cc_db_close(db);
    CHECK(!acct_has("u1", "R3-OLD3"));
    CHECK(!acct_exists("u1", "caches-clear.dat"));
}

/* 中 2：目录清理遇 BUSY 时在另一个实例的目录留下标记；那个实例下次打开执行标记时保留它的待发行与待发索引，草稿照清。
 * 目录清理遇 IO 错误时同样留标记 */
void test_db_r3_busy_mark_keeps_pending(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    char m[512], c1[1024], p1[512], p2[512];
    const char *pg[1] = { msg_json(m, sizeof m, "r1", "m1", 1, 0, "B-OLD") };
    cc_db_chat_in in[1] = { { "r1", chat_json(c1, sizeof c1, "r1", "A", "B-LAST") } };
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg, 1, false, 1), 0);
    CHECK_INT(cc_db_chats_replace(db, in, 1, 5, NULL), 0);
    CHECK_INT(cc_db_msg_put_pending(db, "r1", LID1, CC_DB_FAILED, msg_json(p1, sizeof p1, "r1", LID1, 5, 0, "B-PEND1")), 0);
    CHECK_INT(cc_db_msg_put_pending(db, "r2", LID2, CC_DB_SENDING, msg_json(p2, sizeof p2, "r2", LID2, 6, 0, "B-PEND2")), 0);
    CHECK_INT(cc_db_draft_set(db, "r1", "B-DRAFT", NULL), 0);
    CHECK_INT(cc_db_flush(db), 0);
    CHECK_INT(cc_db_wipe_account_caches(g_dir, "u1"), CC_ERR_BUSY);
    cc_db_close(db);
    CHECK(acct_exists("u1", "caches-clear.dat"));
    db = open_db("u1");
    if (!db) return;
    CHECK_INT(outbox_n(db), 2);
    CHECK_INT(latest_n(db, "r1", NULL), 1);
    CHECK_INT(latest_n(db, "r2", NULL), 1);
    CHECK_INT(cc_db_drafts_count(db), 0);
    cc_db_close(db);
    CHECK(!acct_has("u1", "B-OLD"));
    CHECK(!acct_has("u1", "B-LAST"));
    CHECK(!acct_has("u1", "B-DRAFT"));
    CHECK(acct_has("u1", "B-PEND1"));
    CHECK(acct_has("u1", "B-PEND2"));
    CHECK(!acct_exists("u1", "caches-clear.dat"));
    CHECK(!acct_exists("u1", "drafts-clear.dat"));

    /* 目录清理删文件出错（不是 BUSY）：同样留下两个标记，下次打开先清 */
    db = open_db("u1");
    if (!db) return;
    const char *pg2[1] = { msg_json(m, sizeof m, "r3", "m1", 1, 0, "B-IO") };
    CHECK_INT(cc_db_msgs_replace(db, "r3", pg2, 1, false, 1), 0);
    CHECK_INT(cc_db_draft_set(db, "r3", "B-IODRAFT", NULL), 0);
    cc_db_close(db);
    cc_db_test_next_open_faults(1000, 0, NULL);
    CHECK(cc_db_wipe_account_caches(g_dir, "u1") != 0);
    CHECK(acct_exists("u1", "caches-clear.dat"));
    CHECK(acct_exists("u1", "drafts-clear.dat"));
    CHECK(acct_has("u1", "B-IO"));
    db = open_db("u1");
    if (!db) return;
    CHECK_INT(cc_db_drafts_count(db), 0);
    cc_db_close(db);
    CHECK(!acct_has("u1", "B-IO"));
    CHECK(!acct_has("u1", "B-IODRAFT"));
}

/* 让翻译日志句柄丢失且之后 reopen_fails 次重开都失败（加密译文覆盖触发的立即压实里丢句柄） */
static void drop_tr(cc_db *db, const char *room, const char *mid, int reopen_fails) {
    cc_db_tr_key x = { room, mid, "drop", NULL, "es", NULL, at_us(1, 0), false };
    CHECK_INT(cc_db_tr_put(db, &x, "{\"text\":\"drop\"}"), 0);
    cc_db_test_faults(db, 0, reopen_fails);
    fx(db, 0, 1, 0, 0);
    x.encrypted = true;
    CHECK_INT(cc_db_tr_put(db, &x, "{\"text\":\"x\"}"), 0);
}

/* 低 4：翻译日志不可用时，加密回执照样删本地行与待发索引，加密覆盖照样压实与写缓存状态；没删成的译文在句柄可用后删掉。
 * 低 5：空闲时句柄缺失，到期的维护会重开句柄，不再无限失败重试 */
void test_db_r3_tr_unavailable(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    cc_db_test_delays(db, 60000, 60000); /* 不让定时维护插进来 */
    char j[4][512], p1[512];
    const char *pg[1] = { msg_json(j[0], sizeof j[0], "r1", "m1", 1, 0, "T4-M1") };
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg, 1, false, 1), 0);
    CHECK_INT(cc_db_msg_put_pending(db, "r1", LID1, CC_DB_SENDING, pending_json(p1, sizeof p1, "r1", LID1, 5)), 0);
    cc_db_tr_key k5 = { "r1", "m5", "o5", NULL, "es", NULL, at_us(5, 0), false };
    CHECK_INT(cc_db_tr_put(db, &k5, "{\"text\":\"T4-TR5\"}"), 0);
    drop_tr(db, "r1", "m9", 2); /* 压实后的重开失败一次、下个任务前再失败一次 */
    CHECK_INT(cc_db_msg_confirm(db, "r1", LID1, enc_json(j[1], sizeof j[1], "r1", "m5", 5)), 0);
    CHECK_INT(outbox_n(db), 0); /* 这个任务前句柄重开成功，补删 r1 的译文 */
    cc_db_room_info info;
    CHECK_INT(latest_n(db, "r1", &info), 1);
    CHECK_INT(info.pending, 0);
    char *t = NULL;
    CHECK_INT(cc_db_tr_get(db, &k5, &t), 1);
    CHECK(!acct_has("u1", "T4-TR5"));

    /* 加密覆盖：翻译日志不可用也照样删旧行、压实、写缓存状态 */
    CHECK_INT(cc_db_tr_put(db, &k5, "{\"text\":\"T4-TR5B\"}"), 0);
    drop_tr(db, "r1", "m8", 2);
    const char *pg2[2] = { enc_json(j[2], sizeof j[2], "r1", "m1", 1), msg_json(j[3], sizeof j[3], "r1", "m2", 2, 0, "T4-M2") };
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg2, 2, true, 77), 0);
    CHECK(!acct_has("u1", "T4-M1"));
    CHECK_INT(latest_n(db, "r1", &info), 1);
    CHECK(info.cached);
    CHECK(info.has_more);
    CHECK(info.validated_at_ms == 77);
    CHECK_INT(cc_db_tr_get(db, &k5, &t), 1);
    CHECK(!acct_has("u1", "T4-TR5B"));

    /* 加密译文覆盖时翻译日志不可用：记下会话，句柄可用后删掉旧译文 */
    cc_db_tr_key k6 = { "r6", "m6", "o6", NULL, "es", NULL, at_us(6, 0), false };
    CHECK_INT(cc_db_tr_put(db, &k6, "{\"text\":\"T4-TR6\"}"), 0);
    drop_tr(db, "r1", "m6", 2);
    k6.encrypted = true;
    CHECK_INT(cc_db_tr_put(db, &k6, "{\"text\":\"x\"}"), 0);
    k6.encrypted = false;
    CHECK_INT(cc_db_tr_get(db, &k6, &t), 1);
    CHECK(!acct_has("u1", "T4-TR6"));

    /* 删译文时写入出错：记下会话，下个任务前补删 */
    cc_db_tr_key k7 = { "r7", "m1", "o7", NULL, "es", NULL, at_us(1, 0), false };
    CHECK_INT(cc_db_tr_put(db, &k7, "{\"text\":\"T4-TR7\"}"), 0);
    size_t removed = 0;
    cc_fileio_test_faults(-1, 0, -1);
    int trc = cc_db_msgs_truncate(db, "r7", at_us(3, 0), &removed);
    cc_fileio_test_faults(-1, -1, -1);
    CHECK(trc != 0);
    CHECK_INT(cc_db_tr_get(db, &k7, &t), 1);
    CHECK_INT(cc_db_flush(db), 0);
    CHECK(!acct_has("u1", "T4-TR7"));

    /* 低 5：只有压实后的那次重开失败，之后存储线程空闲；到期的维护里重开句柄，不再一直失败重试 */
    cc_db_test_delays(db, 50, 50);
    cc_db_test_counters c0, c1;
    cc_db_test_counters_get(db, &c0);
    drop_tr(db, "r1", "m7", 1);
    cc_sleep_ms(600);
    cc_db_test_counters_get(db, &c1);
    CHECK_INT(c1.tr_compactions - c0.tr_compactions, 1); /* 只有触发的那一次 */
    CHECK_INT(cc_db_flush(db), 0);
    cc_db_close(db);
}

/* 低 6：flush 时立即做的压实失败如实返回；低 7：替换时加密覆盖的压实失败不影响缓存状态与返回值 */
void test_db_r3_flush_and_replace_compact(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    cc_db_test_delays(db, 60000, 60000);
    char j[3][512];
    const char *pg[2] = { msg_json(j[0], sizeof j[0], "r1", "m1", 1, 0, "F-1"), msg_json(j[1], sizeof j[1], "r1", "m2", 2, 0, "F-2") };
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg, 2, false, 1), 0);
    fx(db, 1, 0, 0, 0);
    const char *pg2[2] = { enc_json(j[2], sizeof j[2], "r1", "m1", 1), pg[1] };
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg2, 2, true, 42), 0);
    cc_db_room_info info;
    CHECK_INT(latest_n(db, "r1", &info), 1);
    CHECK(info.cached);
    CHECK(info.has_more);
    CHECK(info.validated_at_ms == 42);
    CHECK(acct_has("u1", "F-1")); /* 压实失败：暂时还在，已排定重试 */
    CHECK_INT(cc_db_flush(db), 0);
    CHECK(!acct_has("u1", "F-1"));
    /* flush 里的重试也失败：flush 返回错误；下一次 flush 成功 */
    fx(db, 2, 0, 0, 0);
    const char *d2[1] = { "m2" };
    CHECK_INT(cc_db_msgs_apply(db, "r1", NULL, 0, d2, 1, -1), 0);
    CHECK(cc_db_flush(db) != 0);
    CHECK(acct_has("u1", "F-2"));
    CHECK_INT(cc_db_flush(db), 0);
    CHECK(!acct_has("u1", "F-2"));
    cc_db_close(db);
}

/* 会话表里留一条被覆盖的旧预览（旧记录里有 secret），确认 flush 本身不压它 */
static void chat_garbage(cc_db *db, const char *room, const char *secret) {
    char c[1024];
    CHECK_INT(cc_db_chat_put(db, room, 0, chat_json(c, sizeof c, room, "A", secret)), 0);
    CHECK_INT(cc_db_chat_put(db, room, 0, chat_json(c, sizeof c, room, "A", "later")), 0);
    CHECK_INT(cc_db_flush(db), 0);
    CHECK(acct_has("u1", secret));
}

/* 缺口：截断、增量删除（有缓存 / 只有待发行）、清空会话之后排定会话表压实 */
void test_db_r3_chats_due(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    char j[2][512], p1[512], p2[512];
    const char *pg[2] = { msg_json(j[0], sizeof j[0], "r1", "m1", 1, 0, "x1"), msg_json(j[1], sizeof j[1], "r1", "m2", 2, 0, "x2") };
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg, 2, false, 1), 0);
    chat_garbage(db, "r1", "CD-TRUNC");
    size_t removed = 0;
    CHECK_INT(cc_db_msgs_truncate(db, "r1", at_us(1, 0), &removed), 0);
    CHECK_INT(removed, 1);
    CHECK_INT(cc_db_flush(db), 0);
    CHECK(!acct_has("u1", "CD-TRUNC"));

    chat_garbage(db, "r1", "CD-APPLY");
    const char *d2[1] = { "m2" };
    CHECK_INT(cc_db_msgs_apply(db, "r1", NULL, 0, d2, 1, -1), 0);
    CHECK_INT(cc_db_flush(db), 0);
    CHECK(!acct_has("u1", "CD-APPLY"));

    CHECK_INT(cc_db_msg_put_pending(db, "r4", LID1, CC_DB_FAILED, pending_json(p1, sizeof p1, "r4", LID1, 5)), 0);
    CHECK_INT(cc_db_msg_put_pending(db, "r4", LID2, CC_DB_FAILED, pending_json(p2, sizeof p2, "r4", LID2, 6)), 0);
    chat_garbage(db, "r4", "CD-PEND");
    const char *d4[1] = { LID1 };
    CHECK_INT(cc_db_msgs_apply(db, "r4", NULL, 0, d4, 1, -1), 0);
    CHECK_INT(cc_db_flush(db), 0);
    CHECK(!acct_has("u1", "CD-PEND"));

    chat_garbage(db, "r5", "CD-CLEAR");
    CHECK_INT(cc_db_room_clear(db, "r5"), 0);
    CHECK_INT(cc_db_flush(db), 0);
    CHECK(!acct_has("u1", "CD-CLEAR"));
    cc_db_close(db);
}

/* 缺口：存储线程空闲时按到期时间醒来做延后压实（不靠 flush） */
void test_db_r3_idle_timer(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    cc_db_test_delays(db, 50, 50);
    char j[2][512];
    const char *pg[2] = { msg_json(j[0], sizeof j[0], "r1", "m1", 1, 0, "x1"), msg_json(j[1], sizeof j[1], "r1", "m2", 2, 0, "x2") };
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg, 2, false, 1), 0);
    cc_db_tr_key k = { "r1", "m1", "x1", NULL, "es", NULL, at_us(1, 0), false };
    CHECK_INT(cc_db_tr_put(db, &k, "{\"text\":\"ND-TR\"}"), 0);
    const char *d1[1] = { "m1" };
    CHECK_INT(cc_db_msgs_apply(db, "r1", NULL, 0, d1, 1, -1), 0); /* 翻译日志延后压实 */
    cc_sleep_ms(600);
    CHECK(!acct_has("u1", "ND-TR"));
    cc_db_close(db);
}

/* 缺口：欠一次压实的消息日志被 LRU 挤出前再压一次 */
void test_db_r3_lru_compact(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    cc_db_test_delays(db, 60000, 60000);
    char j[2][512];
    const char *pg[2] = { msg_json(j[0], sizeof j[0], "ra", "m1", 1, 0, "LRU-1"), msg_json(j[1], sizeof j[1], "ra", "m2", 2, 0, "x2") };
    CHECK_INT(cc_db_msgs_replace(db, "ra", pg, 2, false, 1), 0);
    fx(db, 1, 0, 0, 0);
    const char *d1[1] = { "m1" };
    CHECK_INT(cc_db_msgs_apply(db, "ra", NULL, 0, d1, 1, -1), 0);
    CHECK(acct_has("u1", "LRU-1"));
    for (int i = 0; i < CC_DB_OPEN_LOGS + 1; i++) {
        char room[16], b[512];
        snprintf(room, sizeof room, "x%d", i);
        const char *p[1] = { msg_json(b, sizeof b, room, "m1", 1, 0, "y") };
        CHECK_INT(cc_db_msgs_replace(db, room, p, 1, false, 1), 0);
    }
    CHECK(!acct_has("u1", "LRU-1"));
    cc_db_close(db);
}

/* 缺口：替换与回执里的加密消息，其译文立即压实（不等延后） */
void test_db_r3_encrypted_now(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    cc_db_test_delays(db, 60000, 60000);
    char j[4][512], p1[512];
    const char *pg[1] = { msg_json(j[0], sizeof j[0], "r1", "m1", 1, 0, "x1") };
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg, 1, false, 1), 0);
    cc_db_tr_key k1 = { "r1", "m1", "x1", NULL, "es", NULL, at_us(1, 0), false };
    CHECK_INT(cc_db_tr_put(db, &k1, "{\"text\":\"EN-TR1\"}"), 0);
    const char *pg2[1] = { enc_json(j[1], sizeof j[1], "r1", "m1", 1) };
    CHECK_INT(cc_db_msgs_replace(db, "r1", pg2, 1, false, 2), 0);
    CHECK(!acct_has("u1", "EN-TR1"));

    const char *pg3[1] = { msg_json(j[2], sizeof j[2], "r2", "m0", 1, 0, "x0") };
    CHECK_INT(cc_db_msgs_replace(db, "r2", pg3, 1, false, 1), 0);
    CHECK_INT(cc_db_msg_put_pending(db, "r2", LID1, CC_DB_SENDING, pending_json(p1, sizeof p1, "r2", LID1, 5)), 0);
    cc_db_tr_key k7 = { "r2", "m7", "x7", NULL, "es", NULL, at_us(7, 0), false };
    CHECK_INT(cc_db_tr_put(db, &k7, "{\"text\":\"EN-TR7\"}"), 0);
    CHECK_INT(cc_db_msg_confirm(db, "r2", LID1, enc_json(j[3], sizeof j[3], "r2", "m7", 7)), 0);
    CHECK(!acct_has("u1", "EN-TR7"));
    cc_db_close(db);
}

/* 第四轮复核：本实例手动退出当场没清完 → 关闭时的重试仍全删（含待发行），退出的会话下次登录不会接着发 */
void test_db_r4_logout_retry_full(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    char p1[512];
    CHECK_INT(cc_db_msg_put_pending(db, "r1", LID1, CC_DB_FAILED, msg_json(p1, sizeof p1, "r1", LID1, 5, 0, "R4-PEND")), 0);
    cc_db_test_faults(db, 1000, 0);
    fx(db, 0, 0, 1000, 0);
    CHECK(cc_db_clear_caches(db) != 0);
    cc_db_test_faults(db, 0, 0);
    fx(db, 0, 0, 0, 0);
    cc_db_close(db);
    CHECK(!acct_has("u1", "R4-PEND"));
    CHECK(!acct_exists("u1", "caches-clear.dat"));
    db = open_db("u1");
    if (!db) return;
    CHECK_INT(outbox_n(db), 0);
    CHECK_INT(latest_n(db, "r1", NULL), 0);
    cc_db_close(db);
}

/* 第四轮复核：待发索引已没有、行还在的孤儿待发行，标记驱动的清理不保留（否则永久显示“发送中”且不会重发） */
void test_db_r4_orphan_pending(void) {
    fresh();
    cc_db *db = open_db("u1");
    if (!db) return;
    char p1[512], p2[512];
    CHECK_INT(cc_db_msg_put_pending(db, "r1", LID1, CC_DB_FAILED, msg_json(p1, sizeof p1, "r1", LID1, 5, 0, "R4-ORPHAN")), 0);
    cc_db_close(db);
    char path[1200];
    acct_file(path, sizeof path, "u1", "outbox.log");
    CHECK_INT(remove(path), 0);
    put_file("u1", "caches-clear.dat", "1");
    db = open_db("u1");
    if (!db) return;
    CHECK(!acct_exists("u1", "caches-clear.dat"));
    CHECK_INT(outbox_n(db), 0);
    CHECK_INT(latest_n(db, "r1", NULL), 0);
    /* 同一会话里有登记的待发行照样保留，孤儿删掉 */
    CHECK_INT(cc_db_msg_put_pending(db, "r1", LID2, CC_DB_FAILED, msg_json(p2, sizeof p2, "r1", LID2, 6, 0, "R4-KEPT")), 0);
    cc_db_close(db);
    CHECK(!acct_has("u1", "R4-ORPHAN"));
    put_file("u1", "caches-clear.dat", "1");
    db = open_db("u1");
    if (!db) return;
    CHECK_INT(outbox_n(db), 1);
    CHECK_INT(latest_n(db, "r1", NULL), 1);
    cc_db_close(db);
    CHECK(acct_has("u1", "R4-KEPT"));
}
