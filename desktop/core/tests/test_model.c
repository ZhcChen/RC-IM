/* 模型解码：时间、枚举、宽松解码规则，以及服务端事件夹具与接口契约夹具全部解析。 */
#include <stdlib.h>

#include "../src/model_json.h"
#include "test.h"

static cj_doc *read_fixture(const char *rel) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", t_fixtures_dir, rel);
    cj_err err;
    cj_doc *d = cj_read_file(path, &err);
    if (!d) fprintf(stderr, "  读取 %s 失败：%s\n", path, err.msg);
    return d;
}

static cj_doc *read_str(const char *json) { return cj_read(json, strlen(json), NULL); }

void test_time_parse(void) {
    CHECK_INT(cc_parse_time_ms("2026-01-01T00:00:10Z"), 1767225610000LL);
    CHECK_INT(cc_parse_time_ms("2026-11-15T08:30:01.123456+00:00"), 1794731401123LL);
    CHECK_INT(cc_parse_time_ms("2026-11-15T16:30:01.123+08:00"), 1794731401123LL); /* 时区偏移 */
    CHECK_INT(cc_parse_time_ms("2026-11-15T03:30:01.1-0500"), 1794731401100LL);    /* 无冒号偏移、1 位小数 */
    CHECK_INT(cc_parse_time_ms("2026-11-15 08:30:01Z"), 1794731401000LL);          /* 空格分隔 */
    CHECK_INT(cc_parse_time_ms("2026-11-15T08:30:01"), 1794731401000LL);           /* 无时区按 UTC */
    CHECK_INT(cc_parse_time_ms("2024-02-29T00:00:00Z"), 1709164800000LL);          /* 闰日 */
    CHECK_INT(cc_parse_time_ms("2026-01-01"), 1767225600000LL);
    CHECK_INT(cc_parse_time_ms(NULL), 0);
    CHECK_INT(cc_parse_time_ms(""), 0);
    CHECK_INT(cc_parse_time_ms("not a date"), 0);
    CHECK_INT(cc_parse_time_ms("2026-13-01T00:00:00Z"), 0);
    CHECK_INT(cc_parse_time_ms("2026-01-01T25:00:00Z"), 0);
    CHECK_INT(cc_parse_time_ms("2026-01-01T00:00:00Zjunk"), 0);
}

void test_enums(void) {
    CHECK_INT(cc_message_type_from("text"), CC_MSG_TEXT);
    CHECK_INT(cc_message_type_from(" Mixed\n"), CC_MSG_MIXED); /* 与 Swift 一致：去空白、不区分大小写 */
    CHECK_INT(cc_message_type_from("sticker_v9"), CC_MSG_UNKNOWN);
    CHECK_INT(cc_room_type_from("public"), CC_ROOM_GROUP);
    CHECK_INT(cc_room_type_from("FAVORITE"), CC_ROOM_FAVORITE);
    CHECK_INT(cc_room_type_from("channel"), CC_ROOM_UNKNOWN);
    CHECK_INT(cc_ws_event_kind_from("message_update"), CC_WSE_MESSAGE_UPDATE);
    CHECK_INT(cc_ws_event_kind_from("future_event"), CC_WSE_UNKNOWN);
    CHECK_INT(cc_ws_event_kind_from(NULL), CC_WSE_UNKNOWN);
    for (int k = 1; k < CC_WSE__COUNT; k++) CHECK_INT(cc_ws_event_kind_from(cc_ws_event_kind_name((cc_ws_event_kind)k)), k);
}

void test_ws_fixture_events(void) {
    cj_doc *d = read_fixture("ws_server_events.json");
    CHECK(d != NULL);
    if (!d) return;
    cj_val *events = cj_obj_get(cj_doc_get_root(d), "events");
    size_t idx, max, unknown = 0, messages = 0;
    cj_val *e;
    cc_arena *a = cc_arena_new();
    cj_arr_foreach(events, idx, max, e) {
        cj_val *json = cj_obj_get(e, "json");
        cc_ws_event_kind k = cc_ws_event_kind_from(cj_get_str(cj_obj_get(json, "type")));
        if (k == CC_WSE_UNKNOWN) {
            unknown++;
            fprintf(stderr, "  未识别的事件类型：%s\n", cj_get_str(cj_obj_get(json, "type")));
        }
        if (k != CC_WSE_MESSAGE) continue;
        messages++;
        cc_message m;
        CHECK(cc_json_message(json, a, &m));
        const char *variant = cj_get_str(cj_obj_get(e, "variant"));
        if (strcmp(variant, "text") == 0) {
            CHECK_STR(m.content, "hola 你好");
            CHECK_INT(m.type, CC_MSG_TEXT);
            CHECK_INT(m.part_count, 1);
            CHECK_STR(m.sender_nickname, "Alice");
            CHECK_INT(m.created_at_ms, 1794731401123LL); /* 只有 timestamp 字段，没有 created_at */
        } else if (strcmp(variant, "full") == 0) {
            CHECK_INT(m.type, CC_MSG_MIXED);
            CHECK_STR(m.encrypted_content, "AAEC+v8=");
            CHECK(m.encryption_metadata_json && strstr(m.encryption_metadata_json, "\"alg\":\"x\""));
            CHECK(m.forward && strcmp(m.forward->sender_nickname, "Carol") == 0);
            CHECK(m.quoted && m.quoted->is_deleted && strcmp(m.quoted->content, "quoted") == 0);
            CHECK_INT(m.part_count, 2);
            if (m.part_count == 2) {
                CHECK_INT(m.parts[1].type, CC_MSG_IMAGE);
                CHECK(m.parts[1].attachment != NULL);
                if (m.parts[1].attachment) {
                    CHECK_INT(m.parts[1].attachment->size, 123456789012LL); /* 超过 32 位 */
                    CHECK_INT(m.parts[1].attachment->width, 1080);
                    CHECK_STR(m.parts[1].attachment->thumbnail_key, "rooms/a/b_thumb.jpg");
                }
                CHECK_STR(m.parts[1].poll_id, "01920000-0000-7000-8000-00000000005a");
                CHECK(m.parts[1].extra_json && strstr(m.parts[1].extra_json, "\"n\":1")); /* 未知 extra 字段原样保留 */
            }
        } else if (strcmp(variant, "minimal") == 0) {
            CHECK_STR(m.content, "");
            CHECK(m.sender_nickname == NULL);
            CHECK_INT(m.part_count, 1);
            if (m.part_count == 1) CHECK(m.parts[0].attachment == NULL); /* key 为 null 的附件视为没有 */
        }
    }
    CHECK_INT(unknown, 0);
    CHECK_INT(messages, 3);
    cc_arena_free(a);
    cj_doc_free(d);
}

void test_api_contract_fixtures(void) {
    cc_arena *a = cc_arena_new();
    cj_doc *d;

    if ((d = read_fixture("api_contract/auth_login.json"))) {
        cc_login_result r;
        CHECK(cc_json_login(cj_doc_get_root(d), a, &r));
        CHECK_STR(r.user.nickname, "Alice");
        CHECK_STR(r.device_id, "00000000-0000-4000-8000-000000000001");
        CHECK(r.refresh_token != NULL);
        CHECK(r.user.signature == NULL);
        cj_doc_free(d);
    } else CHECK(0);

    if ((d = read_fixture("api_contract/chats.json"))) {
        void *arr = NULL;
        size_t skipped = 0;
        size_t n = cc_json_array(cj_doc_get_root(d), a, sizeof(cc_chat), (cc_json_decode_fn)cc_json_chat, &arr, &skipped);
        cc_chat *c = (cc_chat *)arr;
        CHECK_INT(n, 3);
        CHECK_INT(skipped, 0);
        if (n == 3) {
            CHECK_INT(c[0].room_type, CC_ROOM_FAVORITE);
            CHECK_STR(c[0].display_name, "收藏夹");
            CHECK(c[0].last_message == NULL);
            CHECK_INT(c[1].room_type, CC_ROOM_GROUP);
            CHECK_STR(c[1].avatar_object_key, "rooms/00000000-0000-4000-8000-000000000004/20261105000000_roomavatar.png");
            CHECK(c[1].last_message && strcmp(c[1].last_message->content, "群里大家好") == 0);
            CHECK_INT(c[1].unread_count, 1);
            CHECK_INT(c[2].room_type, CC_ROOM_PRIVATE);
            CHECK_STR(c[2].display_name, "Bobby"); /* 私聊：备注优先 */
            CHECK_STR(c[2].avatar_object_key, "avatars/00000000-0000-4000-8000-000000000006/20261105000000_bobavatar.png");
            CHECK_INT(c[2].latest_seq, -1);
        }
        cj_doc_free(d);
    } else CHECK(0);

    if ((d = read_fixture("api_contract/private_messages.json"))) {
        void *arr = NULL;
        size_t n = cc_json_array(cj_doc_get_root(d), a, sizeof(cc_message), (cc_json_decode_fn)cc_json_message, &arr, NULL);
        cc_message *m = (cc_message *)arr;
        CHECK_INT(n, 3);
        if (n == 3) {
            CHECK_STR(m[0].content, "收到，回复你");
            CHECK(m[0].quoted && strcmp(m[0].quoted->content, "你好 Alice") == 0);
            CHECK(m[0].quoted && m[0].quoted->part_count == 1);
            CHECK_STR(m[0].status, "sent");
            CHECK_INT(m[0].created_at_ms, 1767225605000LL);
            CHECK(m[1].quoted == NULL);
        }
        cj_doc_free(d);
    } else CHECK(0);

    if ((d = read_fixture("api_contract/group_messages.json"))) {
        void *arr = NULL;
        size_t n = cc_json_array(cj_doc_get_root(d), a, sizeof(cc_message), (cc_json_decode_fn)cc_json_message, &arr, NULL);
        CHECK_INT(n, 1);
        if (n == 1) CHECK_STR(((cc_message *)arr)[0].content, "群里大家好");
        cj_doc_free(d);
    } else CHECK(0);

    if ((d = read_fixture("api_contract/send_message_response.json"))) {
        cc_message m;
        CHECK(cc_json_message(cc_json_unwrap(cj_doc_get_root(d), "message"), a, &m));
        CHECK_STR(m.content, "你好 Alice");
        cj_doc_free(d);
    } else CHECK(0);

    if ((d = read_fixture("api_contract/user_profile.json"))) {
        cc_user u;
        CHECK(cc_json_user(cj_doc_get_root(d), a, &u));
        CHECK_STR(u.nickname, "Bob");
        cj_doc_free(d);
    } else CHECK(0);

    if ((d = read_fixture("api_contract/friends.json"))) {
        void *arr = NULL;
        size_t n = cc_json_array(cj_doc_get_root(d), a, sizeof(cc_friend), (cc_json_decode_fn)cc_json_friend, &arr, NULL);
        CHECK_INT(n, 1);
        if (n == 1) {
            CHECK_STR(((cc_friend *)arr)[0].friend_remark, "Bobby");
            CHECK_STR(((cc_friend *)arr)[0].user.nickname, "Bob");
        }
        cj_doc_free(d);
    } else CHECK(0);

    if ((d = read_fixture("api_contract/friend_requests.json"))) {
        void *arr = NULL;
        size_t n = cc_json_array(cj_doc_get_root(d), a, sizeof(cc_friend_request), (cc_json_decode_fn)cc_json_friend_request, &arr, NULL);
        cc_friend_request *r = (cc_friend_request *)arr;
        CHECK_INT(n, 2);
        if (n == 2) {
            CHECK_STR(r[0].status, "pending");
            CHECK(r[0].is_incoming);
            CHECK_STR(r[0].requester.username, "carol_user");
            CHECK(!r[1].is_incoming);
        }
        cj_doc_free(d);
    } else CHECK(0);

    if ((d = read_fixture("api_contract/group_members.json"))) {
        void *arr = NULL;
        size_t n = cc_json_array(cj_doc_get_root(d), a, sizeof(cc_group_member), (cc_json_decode_fn)cc_json_group_member, &arr, NULL);
        CHECK_INT(n, 3);
        if (n == 3) CHECK_STR(((cc_group_member *)arr)[0].role, "owner");
        cj_doc_free(d);
    } else CHECK(0);

    if ((d = read_fixture("api_contract/group_room.json"))) {
        cc_room r;
        CHECK(cc_json_room(cj_doc_get_root(d), a, &r)); /* {success, room} 包装 */
        CHECK_STR(r.name, "契约测试群");
        CHECK_INT(r.room_type, CC_ROOM_GROUP);
        cj_doc_free(d);
    } else CHECK(0);

    if ((d = read_fixture("api_contract/private_chat_target.json"))) {
        cc_private_chat_target t;
        CHECK(cc_json_private_chat_target(cj_doc_get_root(d), a, &t));
        CHECK_STR(t.friend_name, "Bob");
        CHECK_INT(t.room_type, CC_ROOM_PRIVATE);
        cj_doc_free(d);
    } else CHECK(0);

    if ((d = read_fixture("api_contract/user_avatar_url.json"))) {
        CHECK(cj_is_str(cj_obj_get(cj_doc_get_root(d), "download_url")));
        cj_doc_free(d);
    } else CHECK(0);

    cc_arena_free(a);
}

void test_lossy_decoding(void) {
    cc_arena *a = cc_arena_new();
    /* 第 2 个元素缺 sender_id、第 3 个不是对象：跳过；未知字段与未知类型保留 */
    cj_doc *d = read_str(
        "[{\"id\":\"m1\",\"room_id\":\"r\",\"sender_id\":\"u\",\"message_type\":\"sticker_v9\",\"future\":{\"x\":1},"
        "\"deleted_reason\":\"3\",\"is_deleted\":true,\"room_seq\":42,\"content\":null,"
        "\"parts\":[{\"part_type\":\"text\",\"position\":2,\"text\":\"b\"},{\"part_type\":\"hologram\",\"position\":1},7],"
        "\"reactions\":[{\"reaction_key\":\"❤️\",\"count\":\"2\",\"has_self\":true},{\"count\":1}]},"
        "{\"id\":\"m2\",\"room_id\":\"r\"},"
        "3]");
    void *arr = NULL;
    size_t skipped = 0;
    size_t n = cc_json_array(cj_doc_get_root(d), a, sizeof(cc_message), (cc_json_decode_fn)cc_json_message, &arr, &skipped);
    CHECK_INT(n, 1);
    CHECK_INT(skipped, 2);
    if (n == 1) {
        cc_message *m = (cc_message *)arr;
        CHECK_INT(m->type, CC_MSG_UNKNOWN);
        CHECK_STR(m->type_raw, "sticker_v9");
        CHECK_INT(m->deleted_reason, CC_DEL_HISTORY_CLEARED); /* 数字字符串 */
        CHECK_INT(m->room_seq, 42);
        CHECK_STR(m->content, "");
        CHECK_INT(m->part_count, 2);
        if (m->part_count == 2) {
            CHECK_INT(m->parts[0].position, 1); /* 按 position 排序 */
            CHECK_STR(m->parts[0].type_raw, "hologram");
            CHECK_INT(m->parts[0].type, CC_MSG_UNKNOWN);
            CHECK_STR(m->parts[1].text, "b");
        }
        CHECK_INT(m->reaction_count, 1);
        if (m->reaction_count == 1) {
            CHECK_INT(m->reactions[0].count, 2);
            CHECK(m->reactions[0].has_self);
        }
    }
    cj_doc_free(d);

    /* 会话：数字字符串未读数、只有 id、未知房间类型按房间名显示 */
    d = read_str("{\"id\":\"r9\",\"room_type\":\"channel\",\"room_name\":\"公告\",\"unread_count\":\"5\",\"is_muted\":1,"
                 "\"muted_until\":\"2026-12-31T00:00:00Z\",\"history_cleared_at\":\"2026-12-01T00:00:00Z\",\"latest_seq\":7}");
    cc_chat c;
    CHECK(cc_json_chat(cj_doc_get_root(d), a, &c));
    CHECK_STR(c.room_id, "r9");
    CHECK_INT(c.room_type, CC_ROOM_UNKNOWN);
    CHECK_STR(c.room_type_raw, "channel");
    CHECK_STR(c.display_name, "公告");
    CHECK_INT(c.unread_count, 5);
    CHECK(c.is_muted);
    CHECK(c.muted_until_ms > 0);
    CHECK(c.history_cleared_at_ms > 0);
    CHECK_INT(c.latest_seq, 7);
    cj_doc_free(d);

    /* 私聊没有任何名字：显示名为 NULL，由界面本地化 */
    d = read_str("{\"room_id\":\"r1\",\"room_type\":\"private\"}");
    CHECK(cc_json_chat(cj_doc_get_root(d), a, &c));
    CHECK(c.display_name == NULL);
    cj_doc_free(d);

    /* 非对象、缺必需字段 */
    d = read_str("[1,\"x\",null,{}]");
    cj_val *root = cj_doc_get_root(d);
    cc_user u;
    CHECK(!cc_json_user(cj_arr_get(root, 0), a, &u));
    CHECK(!cc_json_chat(cj_arr_get(root, 3), a, &c));
    cc_login_result lr;
    CHECK(!cc_json_login(cj_arr_get(root, 3), a, &lr));
    cj_doc_free(d);
    cc_arena_free(a);
}

void test_arena(void) {
    cc_arena *a = cc_arena_new();
    char *s = cc_arena_strdup(a, "hola");
    CHECK_STR(s, "hola");
    /* 大块分配后继续小块分配，之前的内容不变 */
    unsigned char *big = cc_arena_alloc(a, 100000);
    CHECK(big != NULL);
    if (big) big[99999] = 7;
    for (int i = 0; i < 1000; i++) cc_arena_strdup(a, "0123456789");
    CHECK_STR(s, "hola");
    CHECK(big && big[99999] == 7);
    CHECK(((uintptr_t)cc_arena_alloc(a, 3) & 7) == 0);
    CHECK(cc_arena_used(a) >= 100000 + 1000 * 16);
    cc_arena_free(a);
}
