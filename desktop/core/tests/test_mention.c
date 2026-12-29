/* @ 提及（024 T030）：判定、计数重算、落点选择、逐条跳转、名字匹配的纯函数，以及消息与会话列表项的 JSON 解码（缺省值）。
 * 与核心联动的增量计数、水位下降见 test_read_state.c 的 test_rs_mentions。 */
#include <stdlib.h>

#include "../include/chatly_mention.h"
#include "../src/model_json.h"
#include "test.h"

static bool decode_msg(const char *json, cc_arena *a, cc_message *m) {
    cj_doc *d = cj_read(json, strlen(json), NULL);
    bool ok = d && cc_json_message(cj_doc_get_root(d), a, m);
    cj_doc_free(d);
    return ok;
}

void test_mention_hits(void) {
    const char *ids[] = { "u1", "u7" };
    CHECK(cc_mention_hits(ids, 2, false, "u2", "u1"));
    CHECK(!cc_mention_hits(ids, 2, false, "u2", "u3"));     /* 没有被 @ */
    CHECK(cc_mention_hits(NULL, 0, true, "u2", "u3"));      /* @所有人 */
    CHECK(!cc_mention_hits(ids, 2, true, "u1", "u1"));      /* 自己发的不算 */
    CHECK(!cc_mention_hits(NULL, 0, false, "u2", "u1"));    /* 字段缺省 */
    CHECK(!cc_mention_hits(ids, 2, true, "u2", NULL));      /* 不知道我是谁 */
    CHECK(!cc_mention_hits(ids, 2, true, "u2", ""));
    CHECK(cc_mention_hits(ids, 2, false, NULL, "u7"));      /* 没有发送者字段：按被 @ 算 */
}

void test_mention_decode_message(void) {
    cc_arena *a = cc_arena_new();
    cc_message m;
    CHECK(decode_msg("{\"id\":\"m1\",\"room_id\":\"r\",\"sender_id\":\"u2\",\"content\":\"hi @bob\","
                     "\"mentioned_user_ids\":[\"u1\",\"\",5,\"u3\"],\"mention_all\":true}", a, &m));
    CHECK_INT(m.mentioned_user_count, 2); /* 空串与非字符串跳过 */
    if (m.mentioned_user_count == 2) {
        CHECK_STR(m.mentioned_user_ids[0], "u1");
        CHECK_STR(m.mentioned_user_ids[1], "u3");
    }
    CHECK(m.mention_all);
    CHECK(cc_message_mentions_me(&m, "u1"));
    CHECK(cc_message_mentions_me(&m, "u9")); /* mention_all */
    CHECK(!cc_message_mentions_me(&m, "u2")); /* 发送者本人 */
    /* 缺省：旧服务端 */
    CHECK(decode_msg("{\"id\":\"m2\",\"room_id\":\"r\",\"sender_id\":\"u2\",\"content\":\"x\"}", a, &m));
    CHECK_INT(m.mentioned_user_count, 0);
    CHECK(m.mentioned_user_ids == NULL);
    CHECK(!m.mention_all);
    CHECK(!cc_message_mentions_me(&m, "u1"));
    /* 类型不对：按缺省 */
    CHECK(decode_msg("{\"id\":\"m3\",\"room_id\":\"r\",\"sender_id\":\"u2\",\"mentioned_user_ids\":\"u1\",\"mention_all\":\"x\"}", a, &m));
    CHECK_INT(m.mentioned_user_count, 0);
    CHECK(!m.mention_all);
    CHECK(!cc_message_mentions_me(NULL, "u1"));
    cc_arena_free(a);
}

void test_mention_decode_chat(void) {
    cc_arena *a = cc_arena_new();
    cc_chat c;
    const char *j1 = "{\"room_id\":\"r1\",\"room_type\":\"group\",\"unread_count\":4,\"unread_mention_count\":2,"
                     "\"first_unread_mention_message_id\":\"m3\"}";
    cj_doc *d = cj_read(j1, strlen(j1), NULL);
    CHECK(d && cc_json_chat(cj_doc_get_root(d), a, &c));
    CHECK_INT(c.unread_mention_count, 2);
    CHECK_STR(c.first_unread_mention_message_id, "m3");
    cj_doc_free(d);
    /* 缺省与 null */
    const char *j2 = "{\"room_id\":\"r2\",\"room_type\":\"group\",\"unread_count\":1}";
    d = cj_read(j2, strlen(j2), NULL);
    CHECK(d && cc_json_chat(cj_doc_get_root(d), a, &c));
    CHECK_INT(c.unread_mention_count, 0);
    CHECK(c.first_unread_mention_message_id == NULL);
    cj_doc_free(d);
    const char *j3 = "{\"room_id\":\"r3\",\"unread_mention_count\":-5,\"first_unread_mention_message_id\":null}";
    d = cj_read(j3, strlen(j3), NULL);
    CHECK(d && cc_json_chat(cj_doc_get_root(d), a, &c));
    CHECK_INT(c.unread_mention_count, 0); /* 负数按 0 */
    CHECK(c.first_unread_mention_message_id == NULL);
    cj_doc_free(d);
    cc_arena_free(a);
}

void test_mention_landing(void) {
    cc_landing l = cc_mention_landing("m3", 2, 4, false);
    CHECK_INT(l.kind, CC_LAND_MENTION);
    CHECK_STR(l.message_id, "m3");
    l = cc_mention_landing("m3", 2, 4, true); /* 定位失败：回落第一条未读 */
    CHECK_INT(l.kind, CC_LAND_FIRST_UNREAD);
    CHECK(l.message_id == NULL);
    l = cc_mention_landing(NULL, 2, 4, false); /* 服务端没给落点 */
    CHECK_INT(l.kind, CC_LAND_FIRST_UNREAD);
    l = cc_mention_landing("", 2, 4, false);
    CHECK_INT(l.kind, CC_LAND_FIRST_UNREAD);
    l = cc_mention_landing("m3", 0, 4, false); /* 没有未读 @：不用旧落点 */
    CHECK_INT(l.kind, CC_LAND_FIRST_UNREAD);
    l = cc_mention_landing("m3", 2, 0, false); /* 没有未读：即便残余 @ 计数非零也贴底，不跳旧 @ */
    CHECK_INT(l.kind, CC_LAND_BOTTOM);
    CHECK(l.message_id == NULL);
    l = cc_mention_landing(NULL, 2, 0, false);
    CHECK_INT(l.kind, CC_LAND_BOTTOM);
    l = cc_mention_landing("m3", 1, -1, false);
    CHECK_INT(l.kind, CC_LAND_BOTTOM);
    l = cc_mention_landing("m3", 0, 0, false);
    CHECK_INT(l.kind, CC_LAND_BOTTOM);
    l = cc_mention_landing(NULL, 0, 0, true);
    CHECK_INT(l.kind, CC_LAND_BOTTOM);
}

static const cc_mention_item k_items[] = {
    { "a", 100, true }, { "b", 200, false }, { "c", 300, true }, { "d", 400, true }, { "e", 500, false },
};

void test_mention_recount(void) {
    int32_t n = -1;
    const char *first = "x";
    cc_mention_recount(k_items, 5, 0, 0, &n, &first);
    CHECK_INT(n, 3);
    CHECK_STR(first, "a");
    cc_mention_recount(k_items, 5, 100, 0, &n, &first); /* 水位 = a：a 不再算（严格晚于水位） */
    CHECK_INT(n, 2);
    CHECK_STR(first, "c");
    cc_mention_recount(k_items, 5, 300, 0, &n, &first);
    CHECK_INT(n, 1);
    CHECK_STR(first, "d");
    cc_mention_recount(k_items, 5, 0, 300, &n, &first); /* 上界 */
    CHECK_INT(n, 2);
    cc_mention_recount(k_items, 5, 400, 0, &n, &first);
    CHECK_INT(n, 0);
    CHECK(first == NULL);
    cc_mention_recount(NULL, 0, 0, 0, &n, &first);
    CHECK_INT(n, 0);
    CHECK(first == NULL);
    cc_mention_recount(k_items, 5, 0, 0, NULL, NULL); /* 出参可为 NULL */
}

void test_mention_next(void) {
    CHECK_INT(cc_mention_next(k_items, 5, 0, NULL), 0);
    CHECK_INT(cc_mention_next(k_items, 5, 0, "a"), 2);      /* 逐条往后 */
    CHECK_INT(cc_mention_next(k_items, 5, 0, "c"), 3);
    CHECK_INT(cc_mention_next(k_items, 5, 0, "d"), 0);      /* 到头循环回最早一条 */
    CHECK_INT(cc_mention_next(k_items, 5, 0, "b"), 2);      /* 上一次落在非 @ 消息上：取它之后的 */
    CHECK_INT(cc_mention_next(k_items, 5, 0, "zz"), 0);     /* 不在列表里：从头 */
    CHECK_INT(cc_mention_next(k_items, 5, 100, NULL), 2);   /* 水位之前的已读不再跳 */
    CHECK_INT(cc_mention_next(k_items, 5, 300, "d"), 3);    /* 只剩一条：循环回它自己 */
    CHECK_INT(cc_mention_next(k_items, 5, 400, NULL), -1);  /* 全部读过 */
    CHECK_INT(cc_mention_next(NULL, 0, 0, NULL), -1);
}

static bool eq_len_only(const char *t, size_t n, const char *name) { (void)t; return strlen(name) == n; }

void test_mention_match_member(void) {
    const cc_mention_member ms[] = {
        { "u1", "alice", "Alicia" },
        { "u2", NULL, "Bob" },        /* 受限成员：账号为空 */
        { "u3", "", "Carlos" },
        { "u4", "bob", "Roberto" },   /* 别人的账号恰好叫 bob，但没被 @ */
        { "u5", "dave", NULL },
    };
    const char *ids[] = { "u1", "u2", "u3", "u5" };
    CHECK_INT(cc_mention_match_member("alice", 5, ms, 5, ids, 4, NULL), 0);   /* 账号 */
    CHECK_INT(cc_mention_match_member("ALICE", 5, ms, 5, ids, 4, NULL), 0);   /* 不区分大小写 */
    CHECK_INT(cc_mention_match_member("alicia", 6, ms, 5, ids, 4, NULL), 0);  /* 昵称 */
    CHECK_INT(cc_mention_match_member("bob", 3, ms, 5, ids, 4, NULL), 1);     /* 受限成员只按昵称；u4 没被 @，不抢 */
    CHECK_INT(cc_mention_match_member("CARLOS", 6, ms, 5, ids, 4, NULL), 2);  /* 账号为空串也只按昵称 */
    CHECK_INT(cc_mention_match_member("dave", 4, ms, 5, ids, 4, NULL), 4);
    CHECK_INT(cc_mention_match_member("roberto", 7, ms, 5, ids, 4, NULL), -1); /* 没被 @ */
    CHECK_INT(cc_mention_match_member("nobody", 6, ms, 5, ids, 4, NULL), -1);
    CHECK_INT(cc_mention_match_member("ali", 3, ms, 5, ids, 4, NULL), -1);    /* 必须整段相同 */
    CHECK_INT(cc_mention_match_member("bobby", 3, ms, 5, ids, 4, NULL), 1);   /* token_len 截断到 "bob" */
    CHECK_INT(cc_mention_match_member("alice", 5, ms, 5, NULL, 0, NULL), -1); /* 没有 @ 数据（历史消息）：不可点 */
    CHECK_INT(cc_mention_match_member("", 0, ms, 5, ids, 4, NULL), -1);
    CHECK_INT(cc_mention_match_member(NULL, 3, ms, 5, ids, 4, NULL), -1);
    CHECK_INT(cc_mention_match_member("alice", 5, NULL, 0, ids, 4, NULL), -1);
    /* 账号优先于昵称：u1 昵称叫 zed，u6 账号叫 zed，两人都被 @，取账号命中的 */
    const cc_mention_member ms2[] = { { "u1", "alice", "zed" }, { "u6", "zed", "Zed2" } };
    const char *ids2[] = { "u1", "u6" };
    CHECK_INT(cc_mention_match_member("zed", 3, ms2, 2, ids2, 2, NULL), 1);
    /* 自定义比较函数（界面传服务端同款 Unicode 规整） */
    CHECK_INT(cc_mention_match_member("xxxxx", 5, ms, 5, ids, 4, eq_len_only), 0);
}
