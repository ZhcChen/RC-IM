/* 编译版本与账号权益（022 T017）：版本解析与差异、权益响应解析（服务端 to_response 形状）、fail closed（缺省、解析失败、
 * 不认识的键与取值、到期、本机时钟偏差）、原文保留规则与擦除、账号数据的整体擦除（含磁盘上不留原文），以及经核心的
 * 完整流程：登录后拉取前一律关闭、拉取、WS entitlements_update（假服务端驱动）的放宽 / 收窄擦除 / 坏数据重拉、
 * 403 与 5xx、到期重拉、退出清空。 */
#include <stdint.h>
#include <stdlib.h>

#include "../include/chatly_core.h"
#include "../src/db.h"
#include "../src/fileio.h"
#include "../src/json.h"
#include "../src/model_json.h"
#include "../src/policy.h"
#include "../src/thread.h"
#include "test.h"
#include "wssrv.h"

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

#define FEAT(f) (1u << (f))

/* 服务端 EffectiveEntitlements::to_response 的形状（api/src/services/entitlements.rs） */
static const char *k_full =
    "{\"version\":\"0123456789abcdef\","
    "\"entitlements\":{\"chat.peer_history_view\":true,\"contacts.request_conversion_stats\":false,"
    "\"i18n.translation_zh\":true,\"msg.receive_auto_translate_default\":true,\"msg.send_translation\":\"forced\","
    "\"msg.send_translation.default_pair\":{\"source\":\"zh\",\"target\":\"es\"},\"msg.view_recalled\":true},"
    "\"details\":{\"msg.view_recalled\":{\"value\":true,\"source_plan\":\"zh_customer\",\"expires_at\":null}},"
    "\"plans\":[{\"code\":\"zh_customer\",\"name\":\"中文客户\",\"starts_at\":\"2026-11-01T00:00:00+00:00\",\"expires_at\":null}],"
    "\"next_change_at\":null,\"server_time\":\"2026-12-06T10:00:00+00:00\"}";

/* 未开通账号：全部默认值 */
static const char *k_default =
    "{\"version\":\"aa\",\"entitlements\":{\"chat.peer_history_view\":false,\"contacts.request_conversion_stats\":false,"
    "\"i18n.translation_zh\":false,\"msg.receive_auto_translate_default\":false,\"msg.send_translation\":\"off\","
    "\"msg.send_translation.default_pair\":null,\"msg.view_recalled\":false},\"details\":{},\"plans\":[],"
    "\"next_change_at\":null,\"server_time\":\"2026-12-06T10:00:00+00:00\"}";

static int parse_text(const char *s, uint64_t mono, int64_t wall, cc_ent *out) {
    cj_doc *d = cj_read(s, strlen(s), NULL);
    int rc = cc_policy_ent_parse(cj_doc_get_root(d), mono, wall, out);
    cj_doc_free(d);
    return rc;
}

/* ---------------------------------------------------------------- 编译版本 */

void test_policy_edition(void) {
    CHECK_INT(cc_edition_from_name("normal"), CC_EDITION_NORMAL);
    CHECK_INT(cc_edition_from_name("zh"), CC_EDITION_ZH);
    CHECK_INT(cc_edition_from_name("es"), CC_EDITION_ES);
    CHECK_INT(cc_edition_from_name(" ZH \n"), CC_EDITION_ZH);
    CHECK_INT(cc_edition_from_name("Es"), CC_EDITION_ES);
    CHECK_INT(cc_edition_from_name(NULL), -1);
    CHECK_INT(cc_edition_from_name(""), -1);
    CHECK_INT(cc_edition_from_name("$(RC_EDITION)"), -1);
    CHECK_INT(cc_edition_from_name("zhs"), -1);
    CHECK_INT(cc_edition_from_name("normalx"), -1);
    CHECK(cc_edition_from_name(cc_build_edition()) >= 0); /* CMake 传进来的值合法 */

    cc_edition_policy p;
    cc_edition_policy_for(CC_EDITION_NORMAL, &p);
    CHECK_STR(p.name, "normal");
    CHECK(p.language_switch && !p.language_fixed_es);
    CHECK_STR(p.default_language, "");
    CHECK_STR(p.fallback_language, "es");
    CHECK_STR(p.package_suffix, "");
    cc_edition_policy_for(CC_EDITION_ZH, &p);
    CHECK_STR(p.name, "zh");
    CHECK(p.language_switch && !p.language_fixed_es);
    CHECK_STR(p.default_language, "");
    CHECK_STR(p.fallback_language, "zh-Hans");
    CHECK_STR(p.package_suffix, "-中文特供版");
    cc_edition_policy_for(CC_EDITION_ES, &p);
    CHECK_STR(p.name, "es");
    CHECK(!p.language_switch && p.language_fixed_es);
    CHECK_STR(p.default_language, "es");
    CHECK_STR(p.fallback_language, "es");
    CHECK_STR(p.package_suffix, "-西语固定版");
    cc_edition_policy_for(99, &p); /* 未知按正常版 */
    CHECK_INT(p.edition, CC_EDITION_NORMAL);

    /* 核心实例：cfg.edition 优先；未知按 normal；NULL 用编译值。版本不影响权益（zh 版未拉到权益前同样全部关闭） */
    const char *names[] = { "zh", " ES ", "bogus", NULL };
    int want[] = { CC_EDITION_ZH, CC_EDITION_ES, CC_EDITION_NORMAL, cc_edition_from_name(cc_build_edition()) };
    for (int i = 0; i < 4; i++) {
        cc_config cfg;
        memset(&cfg, 0, sizeof cfg);
        cfg.platform = "macos";
        cfg.edition = names[i];
        cc_core *c = cc_core_create(&cfg);
        CHECK(c != NULL);
        if (!c) continue;
        CHECK_INT(cc_app_edition(c), want[i]);
        for (int f = 0; f < CC_FEAT__COUNT; f++) CHECK(!cc_feature_enabled(c, f));
        CHECK(!cc_feature_retains_deleted(c, CC_DEL_RECALLED, false));
        cc_entitlements e;
        cc_entitlements_get(c, &e);
        CHECK(!e.known);
        CHECK_INT(e.features, 0);
        cc_core_destroy(c);
    }
    CHECK(!cc_feature_enabled(NULL, CC_FEAT_VIEW_RECALLED));
}

/* ---------------------------------------------------------------- 解析与 fail closed */

void test_policy_parse(void) {
    cc_ent e;
    CHECK_INT(parse_text(k_full, 1000, 0, &e), 0);
    CHECK(e.known);
    CHECK_STR(e.version, "0123456789abcdef");
    CHECK(e.view_recalled && e.peer_history_view && e.translation_zh && e.receive_auto_translate_default);
    CHECK_INT(e.send_translation, CC_SEND_TR_FORCED);
    CHECK(e.has_pair);
    CHECK_STR(e.pair_source, "zh");
    CHECK_STR(e.pair_target, "es");
    CHECK_INT(e.next_change_at_ms, 0);
    CHECK(!e.has_expiry);
    CHECK_INT(e.plans, 1);
    CHECK_INT(e.unknown_keys, 0); /* 已废弃的 contacts.request_conversion_stats 认识但不读 */
    CHECK_INT(e.bad_values, 0);
    uint32_t all = cc_policy_features(&e, 1000);
    CHECK_INT(all, FEAT(CC_FEAT_VIEW_RECALLED) | FEAT(CC_FEAT_PEER_HISTORY_VIEW) | FEAT(CC_FEAT_RETAINS_DELETED) |
                       FEAT(CC_FEAT_SEND_TRANSLATION) | FEAT(CC_FEAT_SEND_TRANSLATION_LOCKED) |
                       FEAT(CC_FEAT_RECEIVE_AUTO_TRANSLATE_DEFAULT) | FEAT(CC_FEAT_TRANSLATION_ZH) |
                       FEAT(CC_FEAT_AUTO_TRANSLATE_SETTINGS));

    /* 未开通：known 但全部关闭 */
    CHECK_INT(parse_text(k_default, 1000, 0, &e), 0);
    CHECK(e.known);
    CHECK_INT(cc_policy_features(&e, 1000), 0);
    CHECK(!e.has_pair);
    CHECK_INT(e.bad_values, 0);

    /* optional 档：可开关但不锁定；只有 optional 时也显示自动翻译设置页 */
    CHECK_INT(parse_text("{\"entitlements\":{\"msg.send_translation\":\"optional\"}}", 0, 0, &e), 0);
    CHECK_INT(cc_policy_features(&e, 0), FEAT(CC_FEAT_SEND_TRANSLATION) | FEAT(CC_FEAT_AUTO_TRANSLATE_SETTINGS));

    /* 只有对方清空保留：RETAINS_DELETED 也开 */
    CHECK_INT(parse_text("{\"entitlements\":{\"chat.peer_history_view\":true}}", 0, 0, &e), 0);
    CHECK_INT(cc_policy_features(&e, 0), FEAT(CC_FEAT_PEER_HISTORY_VIEW) | FEAT(CC_FEAT_RETAINS_DELETED));

    /* 认识的键取值不合法：该项按未开通，其余照常 */
    CHECK_INT(parse_text("{\"entitlements\":{\"msg.view_recalled\":\"true\",\"chat.peer_history_view\":1,"
                         "\"i18n.translation_zh\":true,\"msg.send_translation\":\"turbo\","
                         "\"msg.receive_auto_translate_default\":null,"
                         "\"msg.send_translation.default_pair\":{\"source\":\"zh\",\"target\":\"zh\"}}}",
                         0, 0, &e),
              0);
    CHECK(e.known);
    CHECK(!e.view_recalled && !e.peer_history_view && !e.receive_auto_translate_default);
    CHECK(e.translation_zh);
    CHECK_INT(e.send_translation, CC_SEND_TR_OFF);
    CHECK(!e.has_pair);
    CHECK_INT(e.bad_values, 4);
    CHECK_INT(cc_policy_features(&e, 0), FEAT(CC_FEAT_TRANSLATION_ZH) | FEAT(CC_FEAT_AUTO_TRANSLATE_SETTINGS));
    /* 语言对：语言不在 zh/en/es 内、缺 target、不是对象 */
    const char *bad_pairs[] = { "{\"source\":\"zh\",\"target\":\"fr\"}", "{\"source\":\"zh\"}", "\"zh-es\"",
                                "{\"source\":\"ZH\",\"target\":\"es\"}" };
    for (int i = 0; i < 4; i++) {
        char buf[256];
        snprintf(buf, sizeof buf, "{\"entitlements\":{\"msg.send_translation.default_pair\":%s}}", bad_pairs[i]);
        CHECK_INT(parse_text(buf, 0, 0, &e), 0);
        CHECK(!e.has_pair && e.pair_source[0] == 0);
    }

    /* 不认识的键：忽略并计数，不开启也不关闭任何功能 */
    CHECK_INT(parse_text("{\"entitlements\":{\"msg.view_recalled\":true,\"msg.super_power\":true,\"x\":{}}}", 0, 0, &e), 0);
    CHECK_INT(e.unknown_keys, 2);
    CHECK_INT(cc_policy_features(&e, 0), FEAT(CC_FEAT_VIEW_RECALLED) | FEAT(CC_FEAT_RETAINS_DELETED));

    /* 解析失败：一律未开通并返回 CC_ERR_FORMAT */
    const char *broken[] = {
        "[]", "\"x\"", "{}", "{\"entitlements\":[]}", "{\"entitlements\":null}", "{\"entitlements\":\"msg.view_recalled\"}",
        "{\"entitlements\":{\"msg.view_recalled\":true},\"next_change_at\":\"soon\"}",
        "{\"entitlements\":{\"msg.view_recalled\":true},\"next_change_at\":1767225600000}",
        "{\"data\":{\"entitlements\":{\"msg.view_recalled\":true}}}", /* 不解信封：调用方给的就是响应体 */
    };
    for (size_t i = 0; i < sizeof broken / sizeof broken[0]; i++) {
        memset(&e, 0x5a, sizeof e);
        CHECK_INT(parse_text(broken[i], 0, 0, &e), CC_ERR_FORMAT);
        CHECK(!e.known);
        CHECK_INT(cc_policy_features(&e, 0), 0);
    }
    CHECK_INT(cc_policy_ent_parse(NULL, 0, 0, &e), CC_ERR_FORMAT);
    CHECK(!e.known);

    /* 相同判断：值一样即相同；任一值不同即不同 */
    cc_ent a, b;
    CHECK_INT(parse_text(k_full, 0, 0, &a), 0);
    CHECK_INT(parse_text(k_full, 5000, 0, &b), 0);
    CHECK(cc_policy_ent_same(&a, &b));
    b.translation_zh = false;
    CHECK(!cc_policy_ent_same(&a, &b));
    cc_policy_ent_none(&b);
    CHECK(!cc_policy_ent_same(&a, &b));
}

void test_policy_expiry(void) {
    cc_ent e;
    /* 服务端时间 + next_change_at：剩余 90 秒，换算到单调时钟；本机墙上时钟差多少都不影响 */
    const char *body = "{\"entitlements\":{\"msg.view_recalled\":true},\"next_change_at\":\"2026-12-06T10:01:30Z\","
                       "\"server_time\":\"2026-12-06T10:00:00Z\"}";
    int64_t walls[] = { 0, 1, (int64_t)4102444800000LL /* 2100 年 */ };
    for (int i = 0; i < 3; i++) {
        CHECK_INT(parse_text(body, 50000, walls[i], &e), 0);
        CHECK_INT(e.expires_mono_ms, 50000 + 90000);
        CHECK(cc_policy_features(&e, 50000 + 89999) & FEAT(CC_FEAT_VIEW_RECALLED));
        CHECK_INT(cc_policy_features(&e, 50000 + 90000), 0); /* 到点即失效 */
        CHECK(cc_policy_ent_expired(&e, 50000 + 90000));
        CHECK(!cc_policy_ent_expired(&e, 50000));
    }
    /* 没有 server_time（或不合法）：按本机墙上时钟换算 */
    int64_t next = cc_parse_time_ms("2026-12-06T10:01:30Z");
    const char *nost = "{\"entitlements\":{\"msg.view_recalled\":true},\"next_change_at\":\"2026-12-06T10:01:30Z\","
                       "\"server_time\":\"yesterday\"}";
    CHECK_INT(parse_text(nost, 7000, next - 5000, &e), 0);
    CHECK_INT(e.expires_mono_ms, 7000 + 5000);
    /* 已经过了到期时刻：拿到时就失效 */
    CHECK_INT(parse_text(nost, 7000, next + 1, &e), 0);
    CHECK(cc_policy_ent_expired(&e, 7000));
    CHECK_INT(cc_policy_features(&e, 7000), 0);
    const char *past = "{\"entitlements\":{\"msg.view_recalled\":true},\"next_change_at\":\"2026-12-06T09:00:00Z\","
                       "\"server_time\":\"2026-12-06T10:00:00Z\"}";
    CHECK_INT(parse_text(past, 0, 0, &e), 0); /* 单调时钟为 0 时也不能当成“不到期” */
    CHECK(e.has_expiry);
    CHECK_INT(cc_policy_features(&e, 0), 0);
    /* 未开通永远“已过期” */
    cc_policy_ent_none(&e);
    CHECK(cc_policy_ent_expired(&e, 0));
}

/* ---------------------------------------------------------------- 原文保留与擦除 */

void test_policy_retention(void) {
    uint32_t none = 0, vr = FEAT(CC_FEAT_VIEW_RECALLED), ph = FEAT(CC_FEAT_PEER_HISTORY_VIEW), both = vr | ph;
    /* 原因 × 权益（同 iOS MessageRetentionPolicy.retains；未知原因 fail closed） */
    struct {
        int64_t reason;
        bool none, vr, ph, both;
    } tbl[] = {
        { 0, false, true, false, true },  /* 缺原因：按撤回 */
        { 1, false, true, false, true },  /* 撤回 */
        { 2, false, false, false, false }, /* 管理员撤回 */
        { 3, false, false, true, true },  /* 清空 */
        { 4, false, true, true, true },   /* 为对方删除 */
        { 5, false, false, false, false }, /* 删号清除 */
        { 6, false, false, false, false }, /* 其他 */
        { 7, false, false, false, false }, /* 以后新增的原因 */
        { -1, false, false, false, false },
    };
    for (size_t i = 0; i < sizeof tbl / sizeof tbl[0]; i++) {
        CHECK_INT(cc_policy_retains(none, tbl[i].reason), tbl[i].none);
        CHECK_INT(cc_policy_retains(vr, tbl[i].reason), tbl[i].vr);
        CHECK_INT(cc_policy_retains(ph, tbl[i].reason), tbl[i].ph);
        CHECK_INT(cc_policy_retains(both, tbl[i].reason), tbl[i].both);
    }

    char *out = NULL;
    size_t ol = 0;
    const char *recalled = "{\"id\":\"m2\",\"content\":\"secret\",\"is_deleted\":true,\"deleted_reason\":1,\"is_pinned\":true,"
                           "\"parts\":[{\"type\":\"text\",\"text\":\"secret\"}],\"attachments\":[{\"key\":\"k\"}],"
                           "\"encrypted_content\":\"enc\",\"encryption_metadata\":{\"v\":1},\"created_at\":\"2026-12-06T10:00:00Z\","
                           "\"quoted_message\":{\"id\":\"m0\"}}";
    /* 开通撤回原文：不动 */
    CHECK_INT(cc_policy_scrub_message(recalled, strlen(recalled), vr, &out, &ol), 0);
    CHECK(out == NULL);
    /* 未开通：擦掉正文、分片、附件、加密字段与置顶，其余字段保留 */
    CHECK_INT(cc_policy_scrub_message(recalled, strlen(recalled), ph, &out, &ol), 1);
    CHECK(out && ol == strlen(out));
    if (out) {
        CHECK(strstr(out, "secret") == NULL);
        CHECK(strstr(out, "enc") == NULL);
        CHECK(strstr(out, "attachments") == NULL);
        CHECK(strstr(out, "\"content\":\"\"") != NULL);
        CHECK(strstr(out, "\"parts\":[]") != NULL);
        CHECK(strstr(out, "\"is_pinned\":false") != NULL);
        CHECK(strstr(out, "\"deleted_reason\":1") != NULL);
        CHECK(strstr(out, "\"quoted_message\":{\"id\":\"m0\"}") != NULL);
        CHECK(strstr(out, "\"created_at\":\"2026-12-06T10:00:00Z\"") != NULL);
        /* 再擦一次：已经没有内容，不再改写（幂等） */
        char *again = NULL;
        CHECK_INT(cc_policy_scrub_message(out, ol, none, &again, NULL), 0);
        CHECK(again == NULL);
    }
    free(out);
    /* 管理员撤回：有原文也一律擦（不论权益） */
    const char *admin = "{\"id\":\"m4\",\"content\":\"secret\",\"is_deleted\":true,\"deleted_reason\":1,\"recalled_by_admin\":true}";
    CHECK_INT(cc_policy_scrub_message(admin, strlen(admin), both, &out, NULL), 1);
    CHECK(out && !strstr(out, "secret"));
    free(out);
    const char *admin2 = "{\"id\":\"m4\",\"content\":\"secret\",\"is_deleted\":true,\"deleted_reason\":2}";
    CHECK_INT(cc_policy_scrub_message(admin2, strlen(admin2), both, &out, NULL), 1);
    free(out);
    /* 原因是数字串；以后新增的原因：fail closed */
    const char *str_reason = "{\"id\":\"m\",\"content\":\"x\",\"is_deleted\":true,\"deleted_reason\":\"3\"}";
    CHECK_INT(cc_policy_scrub_message(str_reason, strlen(str_reason), ph, &out, NULL), 0);
    CHECK_INT(cc_policy_scrub_message(str_reason, strlen(str_reason), vr, &out, NULL), 1);
    free(out);
    const char *future = "{\"id\":\"m\",\"content\":\"x\",\"is_deleted\":true,\"deleted_reason\":9}";
    CHECK_INT(cc_policy_scrub_message(future, strlen(future), both, &out, NULL), 1);
    free(out);
    /* 重复的 content 键：都不按原值写出 */
    const char *dup = "{\"id\":\"m\",\"content\":\"a1\",\"is_deleted\":true,\"content\":\"b2\"}";
    CHECK_INT(cc_policy_scrub_message(dup, strlen(dup), none, &out, NULL), 1);
    CHECK(out && !strstr(out, "a1") && !strstr(out, "b2"));
    free(out);
    /* 不需要擦：没删除、删除但没有内容（正文只有空白、分片为空）、is_deleted 不是布尔 true */
    const char *keep[] = {
        "{\"id\":\"m\",\"content\":\"hola\",\"is_deleted\":false,\"deleted_reason\":1}",
        "{\"id\":\"m\",\"content\":\" \\n\",\"is_deleted\":true,\"deleted_reason\":1,\"parts\":[]}",
        "{\"id\":\"m\",\"content\":\"hola\",\"is_deleted\":\"true\"}",
        "{\"id\":\"m\",\"content\":\"hola\"}",
    };
    for (int i = 0; i < 4; i++) {
        CHECK_INT(cc_policy_scrub_message(keep[i], strlen(keep[i]), none, &out, NULL), 0);
        CHECK(out == NULL);
    }
    /* 只有分片、只有附件也算有内容 */
    const char *parts_only = "{\"id\":\"m\",\"content\":\"\",\"is_deleted\":true,\"parts\":[{\"type\":\"image\"}]}";
    CHECK_INT(cc_policy_scrub_message(parts_only, strlen(parts_only), none, &out, NULL), 1);
    free(out);
    const char *att_only = "{\"id\":\"m\",\"is_deleted\":true,\"attachments\":[{\"key\":\"k\"}]}";
    CHECK_INT(cc_policy_scrub_message(att_only, strlen(att_only), none, &out, NULL), 1);
    CHECK(out && strstr(out, "\"content\":\"\""));
    free(out);
    CHECK_INT(cc_policy_scrub_message("nope", 4, none, &out, NULL), CC_ERR_FORMAT);
    CHECK_INT(cc_policy_scrub_message("[1]", 3, none, &out, NULL), CC_ERR_FORMAT);

    /* 会话预览 */
    const char *chat = "{\"room_id\":\"r1\",\"last_message\":{\"id\":\"m3\",\"content\":\"secret\",\"message_type\":\"text\"},"
                       "\"name\":\"n\",\"last_message\":{\"content\":\"dup-secret\"}}";
    CHECK_INT(cc_policy_scrub_chat_preview(chat, strlen(chat), &out, &ol), 1);
    CHECK(out && !strstr(out, "secret"));
    CHECK(out && strstr(out, "\"retained_purged\":true") && strstr(out, "\"id\":\"m3\"") && strstr(out, "\"name\":\"n\""));
    free(out);
    const char *nolast = "{\"room_id\":\"r1\"}";
    CHECK_INT(cc_policy_scrub_chat_preview(nolast, strlen(nolast), &out, NULL), 0);
    CHECK_INT(cc_policy_scrub_chat_preview("x", 1, &out, NULL), CC_ERR_FORMAT);
}

/* ---------------------------------------------------------------- 账号数据整体擦除 */

static char g_pdir[1024];

static const char *pfresh(void) {
    snprintf(g_pdir, sizeof g_pdir, "%s" SEP ".." SEP "policy-test", t_fixtures_dir);
    cc_path_remove_tree(g_pdir);
    CHECK_INT(cc_path_mkdirs(g_pdir), 0);
    return g_pdir;
}

static bool file_has(const char *file, const char *needle) {
    char p[1300];
    snprintf(p, sizeof p, "%s" SEP "accounts" SEP "u1" SEP "%s", g_pdir, file);
    char *all = NULL;
    size_t n = 0;
    if (cc_file_read_all(p, 0, &all, &n) != 0) return false;
    size_t m = strlen(needle);
    bool hit = false;
    for (size_t i = 0; i + m <= n && !hit; i++) hit = memcmp(all + i, needle, m) == 0;
    free(all);
    return hit;
}

static void dmsg(char *buf, size_t cap, const char *id, int sec, const char *text, int reason, bool admin) {
    if (reason < 0)
        snprintf(buf, cap,
                 "{\"id\":\"%s\",\"room_id\":\"r1\",\"sender_id\":\"u2\",\"content\":\"%s\",\"message_type\":\"text\","
                 "\"created_at\":\"2026-12-06T10:00:%02dZ\",\"is_deleted\":false,\"parts\":[]}",
                 id, text, sec);
    else
        snprintf(buf, cap,
                 "{\"id\":\"%s\",\"room_id\":\"r1\",\"sender_id\":\"u2\",\"content\":\"%s\",\"message_type\":\"text\","
                 "\"created_at\":\"2026-12-06T10:00:%02dZ\",\"is_deleted\":true,\"deleted_reason\":%d,"
                 "\"recalled_by_admin\":%s,\"parts\":[{\"type\":\"text\",\"text\":\"%s\"}]}",
                 id, text, sec, reason, admin ? "true" : "false", text);
}

/* 账号目录里放：r1 有 m1 普通、m2 撤回、m3 对方清空（末条）、m4 管理员撤回、m5 为对方删除、一条待发行；m3 有译文；r2 无消息缓存 */
static void seed_account(void) {
    cc_db *db = NULL;
    CHECK_INT(cc_db_open(g_pdir, "u1", &db), 0);
    if (!db) return;
    char m[5][512];
    dmsg(m[0], sizeof m[0], "m1", 1, "visible-normal", -1, false);
    dmsg(m[1], sizeof m[1], "m2", 2, "secret-recalled", 1, false);
    dmsg(m[2], sizeof m[2], "m3", 5, "secret-cleared", 3, false);
    dmsg(m[3], sizeof m[3], "m4", 3, "secret-admin", 2, true);
    dmsg(m[4], sizeof m[4], "m5", 4, "secret-both", 4, false);
    const char *chats_json[2] = {
        "{\"room_id\":\"r1\",\"name\":\"A\",\"room_type\":\"private\",\"unread_count\":0,"
        "\"last_message\":{\"id\":\"m3\",\"content\":\"secret-cleared\",\"message_type\":\"text\","
        "\"created_at\":\"2026-12-06T10:00:05Z\"}}",
        "{\"room_id\":\"r2\",\"name\":\"B\",\"room_type\":\"group\",\"unread_count\":0,"
        "\"last_message\":{\"id\":\"zz\",\"content\":\"other-room-text\",\"message_type\":\"text\","
        "\"created_at\":\"2026-12-06T10:00:05Z\"}}",
    };
    cc_db_chat_in ci[2] = { { "r1", chats_json[0] }, { "r2", chats_json[1] } };
    CHECK_INT(cc_db_chats_replace(db, ci, 2, 1, NULL), 0);
    const char *js[5] = { m[0], m[1], m[2], m[3], m[4] };
    CHECK_INT(cc_db_msgs_replace(db, "r1", js, 5, false, 1), 0);
    const char *pend = "{\"id\":\"local-0b7a2c44-1f0e-4d8a-9c31-2f5d6e7a8b90\",\"room_id\":\"r1\",\"content\":\"pending-text\","
                       "\"created_at\":\"2026-12-06T10:00:09Z\",\"is_deleted\":true}";
    CHECK_INT(cc_db_msg_put_pending(db, "r1", "local-0b7a2c44-1f0e-4d8a-9c31-2f5d6e7a8b90", CC_DB_SENDING, pend), 0);
    cc_db_tr_key k = { "r1", "m3", "secret-cleared", "zh", "es", "srv", cc_db_time_us("2026-12-06T10:00:05Z"), false };
    CHECK_INT(cc_db_tr_put(db, &k, "{\"text\":\"tr-secret-cleared\"}"), 0);
    cc_db_tr_key k1 = { "r1", "m1", "visible-normal", "zh", "es", "srv", cc_db_time_us("2026-12-06T10:00:01Z"), false };
    CHECK_INT(cc_db_tr_put(db, &k1, "{\"text\":\"tr-visible\"}"), 0);
    cc_db_close(db);
}

static int msg_fn(void *user, const char *json, size_t len, char **out, size_t *ol) {
    return cc_policy_scrub_message(json, len, *(uint32_t *)user, out, ol);
}
static int chat_fn(void *user, const char *json, size_t len, char **out, size_t *ol) {
    (void)user;
    return cc_policy_scrub_chat_preview(json, len, out, ol);
}

static char *row_json(cc_db *db, const char *id) {
    cc_db_msg r;
    if (cc_db_msg_get(db, "r1", id, &r) != 0) return NULL;
    char *j = r.json;
    r.json = NULL;
    cc_db_msg_clear(&r);
    return j;
}

void test_policy_db_rewrite(void) {
    pfresh();
    seed_account();
    cc_db *db = NULL;
    CHECK_INT(cc_db_open(g_pdir, "u1", &db), 0);
    if (!db) return;
    /* 只开通撤回原文：擦对方清空（m3）与管理员撤回（m4），留 m2、m5 */
    uint32_t f = FEAT(CC_FEAT_VIEW_RECALLED);
    size_t n = 99;
    CHECK_INT(cc_db_msgs_rewrite_all(db, msg_fn, chat_fn, &f, &n), 0);
    CHECK_INT(n, 2);
    char *j = row_json(db, "m3");
    CHECK(j && !strstr(j, "secret") && strstr(j, "\"deleted_reason\":3"));
    free(j);
    j = row_json(db, "m2");
    CHECK(j && strstr(j, "secret-recalled"));
    free(j);
    /* 幂等：同一权益再擦一次没有改动 */
    CHECK_INT(cc_db_msgs_rewrite_all(db, msg_fn, chat_fn, &f, &n), 0);
    CHECK_INT(n, 0);
    /* 全部收回：再擦 m2、m5；m1 与待发行不动 */
    f = 0;
    CHECK_INT(cc_db_msgs_rewrite_all(db, msg_fn, chat_fn, &f, &n), 0);
    CHECK_INT(n, 2);
    j = row_json(db, "m1");
    CHECK(j && strstr(j, "visible-normal"));
    free(j);
    j = row_json(db, "local-0b7a2c44-1f0e-4d8a-9c31-2f5d6e7a8b90");
    CHECK(j && strstr(j, "pending-text"));
    free(j);
    /* 被擦消息的译文删掉，别的留着 */
    cc_db_tr_key k = { "r1", "m3", "secret-cleared", "zh", "es", "srv", 0, false };
    char *t = NULL;
    CHECK_INT(cc_db_tr_get(db, &k, &t), 1);
    cc_db_tr_key k1 = { "r1", "m1", "visible-normal", "zh", "es", "srv", 0, false };
    CHECK_INT(cc_db_tr_get(db, &k1, &t), 0);
    free(t);
    /* 会话预览：r1 末条是被擦的 m3 → 正文清空并标记；r2 不动 */
    cc_db_chat *ch = NULL;
    size_t cn = 0;
    CHECK_INT(cc_db_chats_load(db, &ch, &cn, NULL), 0);
    CHECK_INT(cn, 2);
    for (size_t i = 0; i < cn; i++) {
        if (strcmp(ch[i].room_id, "r1") == 0) CHECK(strstr(ch[i].json, "secret") == NULL && strstr(ch[i].json, "\"retained_purged\":true"));
        else CHECK(strstr(ch[i].json, "other-room-text") != NULL);
    }
    cc_db_chats_free(ch, cn);
    CHECK_INT(cc_db_flush(db), 0);
    cc_db_close(db);
    /* 磁盘上也不留：旧记录已压实掉 */
    CHECK(!file_has("m-r1.log", "secret-"));
    CHECK(file_has("m-r1.log", "visible-normal"));
    CHECK(!file_has("chats.log", "secret-"));
    CHECK(!file_has("translations.log", "tr-secret"));
    CHECK(file_has("translations.log", "tr-visible"));
    CHECK_INT(cc_db_msgs_rewrite_all(NULL, msg_fn, chat_fn, &f, &n), CC_ERR_INVALID);
}

/* 复核 M1：会话预览写失败后重试，预览里的原文仍能擦掉（消息行留到预览改完之后才改） */
static int g_chat_fail;
static int chat_fn_flaky(void *user, const char *json, size_t len, char **out, size_t *ol) {
    if (g_chat_fail > 0) {
        g_chat_fail--;
        *out = NULL;
        return CC_ERR_IO;
    }
    return chat_fn(user, json, len, out, ol);
}

void test_policy_db_rewrite_preview_retry(void) {
    pfresh();
    seed_account();
    cc_db *db = NULL;
    CHECK_INT(cc_db_open(g_pdir, "u1", &db), 0);
    if (!db) return;
    uint32_t f = FEAT(CC_FEAT_VIEW_RECALLED);
    size_t n = 99;
    g_chat_fail = 1;
    CHECK_INT(cc_db_msgs_rewrite_all(db, msg_fn, chat_fn_flaky, &f, &n), CC_ERR_IO);
    /* 预览没改成：r1 的消息行也原样留着，等重试 */
    char *j = row_json(db, "m3");
    CHECK(j && strstr(j, "secret-cleared"));
    free(j);
    CHECK_INT(cc_db_msgs_rewrite_all(db, msg_fn, chat_fn_flaky, &f, &n), 0);
    CHECK_INT(n, 2);
    j = row_json(db, "m3");
    CHECK(j && !strstr(j, "secret"));
    free(j);
    cc_db_chat *ch = NULL;
    size_t cn = 0;
    CHECK_INT(cc_db_chats_load(db, &ch, &cn, NULL), 0);
    for (size_t i = 0; i < cn; i++)
        if (strcmp(ch[i].room_id, "r1") == 0) CHECK(strstr(ch[i].json, "secret") == NULL);
    cc_db_chats_free(ch, cn);
    CHECK_INT(cc_db_flush(db), 0);
    cc_db_close(db);
    CHECK(!file_has("chats.log", "secret-"));
    CHECK(!file_has("m-r1.log", "secret-c"));
}

/* ---------------------------------------------------------------- 经核心：假服务端驱动 */

static struct {
    cc_mutex mu;
    bool inited;
    int ent_status;
    char ent_body[4096];
    int ent_delay_ms;
    int ent_gets;
    char ws_out[8][2048]; /* 待推送的 WS 文本 */
    int ws_n;
    bool ws_authed;
} g_p;

static void p_set_ent(int status, const char *body, int delay) {
    cc_mutex_lock(&g_p.mu);
    g_p.ent_status = status;
    snprintf(g_p.ent_body, sizeof g_p.ent_body, "%s", body ? body : "");
    g_p.ent_delay_ms = delay;
    cc_mutex_unlock(&g_p.mu);
}

static int p_gets(void) {
    cc_mutex_lock(&g_p.mu);
    int v = g_p.ent_gets;
    cc_mutex_unlock(&g_p.mu);
    return v;
}

static void p_push(const char *text) {
    cc_mutex_lock(&g_p.mu);
    if (g_p.ws_n < 8) snprintf(g_p.ws_out[g_p.ws_n++], sizeof g_p.ws_out[0], "%s", text);
    cc_mutex_unlock(&g_p.mu);
}

static void p_http(void *user, const char *method, const char *path, const char *head, const char *body, testsrv_reply *out) {
    (void)user;
    (void)head;
    (void)body;
    cc_mutex_lock(&g_p.mu);
    if (strcmp(method, "POST") == 0 && strcmp(path, "/auth/login") == 0) {
        out->status = 200;
        snprintf(out->body, sizeof out->body,
                 "{\"token\":\"A1\",\"refresh_token\":\"R1\",\"device_id\":\"dev-1\",\"user\":{\"id\":\"u1\",\"username\":\"alice\"}}");
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/users/me/entitlements") == 0) {
        g_p.ent_gets++;
        out->status = g_p.ent_status;
        out->delay_ms = g_p.ent_delay_ms;
        snprintf(out->body, sizeof out->body, "%s", g_p.ent_body);
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/auth/devices") == 0) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "[]");
    } else {
        out->status = 404;
    }
    cc_mutex_unlock(&g_p.mu);
}

static void p_ws(void *user, int idx, const char *head, wsconn *c) {
    (void)user;
    (void)head;
    if (wsc_accept(c) != 0) return;
    char buf[2048];
    if (wsc_wait_text(c, "\"type\":\"auth\"", buf, sizeof buf, 3000) != 1) return;
    char m[128];
    snprintf(m, sizeof m, "{\"type\":\"authed\",\"user_id\":\"u1\",\"conn_id\":\"c%d\"}", idx);
    if (wsc_send_text(c, m) != 0) return;
    cc_mutex_lock(&g_p.mu);
    g_p.ws_authed = true;
    cc_mutex_unlock(&g_p.mu);
    for (;;) {
        cc_mutex_lock(&g_p.mu);
        int n = g_p.ws_n;
        char out[8][2048];
        for (int i = 0; i < n; i++) memcpy(out[i], g_p.ws_out[i], sizeof out[i]);
        g_p.ws_n = 0;
        cc_mutex_unlock(&g_p.mu);
        for (int i = 0; i < n; i++) wsc_send_text(c, out[i]);
        int r = wsc_recv(c, buf, sizeof buf, 30);
        if (r < 0) return;
        if (r == 1 && strstr(buf, "\"type\":\"ping\"")) wsc_send_text(c, "{\"type\":\"pong\"}");
    }
}

typedef struct {
    uint32_t kind;
    cc_req req;
    int32_t code;
    char payload[512];
} prec;

typedef struct {
    prec ev[1024];
    int n;
} plog;

static void ppump(cc_core *c, plog *L) {
    const cc_event *e;
    size_t n = cc_events_poll(c, &e);
    for (size_t i = 0; i < n && L->n < 1024; i++) {
        prec *r = &L->ev[L->n++];
        r->kind = e[i].kind;
        r->req = e[i].req;
        r->code = e[i].code;
        snprintf(r->payload, sizeof r->payload, "%s", e[i].payload_json);
    }
}

/* from 之后第一条 kind 事件且 payload 含 needle（NULL 不看） */
static int pfind(const plog *L, uint32_t kind, const char *needle, int from) {
    for (int i = from; i < L->n; i++)
        if (L->ev[i].kind == kind && (!needle || strstr(L->ev[i].payload, needle))) return i;
    return -1;
}

#define PWAIT(c, L, expr, ms)                                                  \
    do {                                                                       \
        uint64_t _end = cc_now_ms() + (uint64_t)(ms);                          \
        for (;;) {                                                             \
            ppump(c, L);                                                       \
            if ((expr) || cc_now_ms() >= _end) break;                          \
            cc_sleep_ms(5);                                                    \
        }                                                                      \
    } while (0)

static int purged_of(const plog *L, int i) {
    const char *p = i >= 0 ? strstr(L->ev[i].payload, "\"purged\":") : NULL;
    return p ? atoi(p + 9) : -1;
}

static const char *k_vr_only =
    "{\"version\":\"v1\",\"entitlements\":{\"msg.view_recalled\":true,\"chat.peer_history_view\":false,"
    "\"msg.send_translation\":\"off\"},\"plans\":[{\"code\":\"p\"}],\"next_change_at\":null,"
    "\"server_time\":\"2026-12-06T10:00:00Z\"}";

void test_policy_core_flow(void) {
    static plog L;
    memset(&L, 0, sizeof L);
    if (!g_p.inited) cc_mutex_init(&g_p.mu);
    g_p.inited = true;
    cc_mutex_lock(&g_p.mu);
    g_p.ent_gets = 0;
    g_p.ws_n = 0;
    g_p.ws_authed = false;
    cc_mutex_unlock(&g_p.mu);
    pfresh();
    seed_account();
    p_set_ent(200, k_vr_only, 400);
    testsrv_handler = p_http;
    testsrv_handler_user = NULL;
    int hp = 0, wp = 0;
    testsrv *http = testsrv_start(SRV_HTTP_FN, &hp);
    wssrv *ws = wssrv_start(p_ws, NULL, &wp);
    char base[64], url[64];
    snprintf(base, sizeof base, "http://127.0.0.1:%d", hp);
    snprintf(url, sizeof url, "ws://127.0.0.1:%d/ws", wp);
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = base;
    cfg.ws_url = url;
    cfg.data_dir = g_pdir;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cfg.ui_language = "es";
    cfg.edition = "zh"; /* 中文特供版也要读权益：拉到之前一样全部关闭 */
    cc_core *c = http && ws ? cc_core_create(&cfg) : NULL;
    CHECK(c != NULL);
    if (!c) goto out;

    /* 1. 登录：拉到权益之前一律关闭（服务端故意慢 400 ms） */
    cc_req lr = cc_auth_login(c, "alice", "pw");
    PWAIT(c, &L, pfind(&L, CC_EV_DONE, NULL, 0) >= 0, 5000);
    CHECK(pfind(&L, CC_EV_DONE, NULL, 0) >= 0 && L.ev[pfind(&L, CC_EV_DONE, NULL, 0)].req == lr);
    CHECK(!cc_feature_enabled(c, CC_FEAT_VIEW_RECALLED));
    CHECK(!cc_feature_retains_deleted(c, CC_DEL_RECALLED, false));
    cc_entitlements ei;
    cc_entitlements_get(c, &ei);
    CHECK(!ei.known);

    /* 2. 拉到：撤回原文开通，对方清空未开通 → 服务端确认未开通的那项做一次幂等擦除（m3 对方清空、m4 管理员撤回） */
    PWAIT(c, &L, pfind(&L, CC_EV_ENTITLEMENTS_CHANGED, "\"reason\":\"purged\"", 0) >= 0, 5000);
    int i_fetch = pfind(&L, CC_EV_ENTITLEMENTS_CHANGED, "\"reason\":\"fetch\"", 0);
    CHECK(i_fetch >= 0);
    if (i_fetch >= 0) {
        CHECK_INT(L.ev[i_fetch].code, FEAT(CC_FEAT_VIEW_RECALLED) | FEAT(CC_FEAT_RETAINS_DELETED));
        CHECK(strstr(L.ev[i_fetch].payload, "\"known\":true") != NULL);
    }
    CHECK_INT(purged_of(&L, pfind(&L, CC_EV_ENTITLEMENTS_CHANGED, "\"reason\":\"purged\"", 0)), 2);
    CHECK(cc_feature_enabled(c, CC_FEAT_VIEW_RECALLED));
    CHECK(cc_feature_enabled(c, CC_FEAT_RETAINS_DELETED));
    CHECK(!cc_feature_enabled(c, CC_FEAT_PEER_HISTORY_VIEW));
    CHECK(!cc_feature_enabled(c, CC_FEAT_SEND_TRANSLATION));
    CHECK(cc_feature_retains_deleted(c, CC_DEL_RECALLED, false));
    CHECK(!cc_feature_retains_deleted(c, CC_DEL_RECALLED, true));
    CHECK(!cc_feature_retains_deleted(c, CC_DEL_HISTORY_CLEARED, false));
    CHECK(!cc_feature_enabled(c, -1) && !cc_feature_enabled(c, CC_FEAT__COUNT));
    cc_entitlements_get(c, &ei);
    CHECK(ei.known);
    CHECK_STR(ei.version, "v1");
    uint64_t gen1 = ei.generation;

    /* 3. WS 就绪后重拉；结果相同：不推变化、不再擦 */
    p_set_ent(200, k_vr_only, 0);
    int gets = p_gets();
    CHECK_INT(cc_ws_start(c), 0);
    int at = L.n;
    PWAIT(c, &L, p_gets() > gets, 5000);
    CHECK(p_gets() > gets);
    cc_sleep_ms(200);
    ppump(c, &L);
    CHECK_INT(pfind(&L, CC_EV_ENTITLEMENTS_CHANGED, NULL, at), -1);
    cc_entitlements_get(c, &ei);
    CHECK_INT(ei.generation, gen1);

    /* 4. WS 推送放宽：发送翻译 forced + 不认识的键（忽略） */
    at = L.n;
    p_push("{\"type\":\"entitlements_update\",\"reason\":\"updated\",\"plan_code\":\"p\",\"data\":{\"version\":\"v2\","
           "\"entitlements\":{\"msg.view_recalled\":true,\"msg.send_translation\":\"forced\",\"msg.future_key\":true},"
           "\"plans\":[],\"next_change_at\":null}}");
    PWAIT(c, &L, pfind(&L, CC_EV_ENTITLEMENTS_CHANGED, "\"reason\":\"event\"", at) >= 0, 5000);
    CHECK(pfind(&L, CC_EV_WS_EVENT, "entitlements_update", at) >= 0); /* 原文照常推给界面 */
    CHECK(cc_feature_enabled(c, CC_FEAT_SEND_TRANSLATION));
    CHECK(cc_feature_enabled(c, CC_FEAT_SEND_TRANSLATION_LOCKED));
    CHECK(cc_feature_enabled(c, CC_FEAT_AUTO_TRANSLATE_SETTINGS));
    CHECK(cc_feature_enabled(c, CC_FEAT_VIEW_RECALLED));
    CHECK_INT(pfind(&L, CC_EV_ENTITLEMENTS_CHANGED, "\"reason\":\"purged\"", at), -1); /* 没收窄：不擦 */

    /* 5. WS 推送收窄（撤销）：立即关闭并擦掉 m2 撤回、m5 为对方删除 */
    at = L.n;
    p_push("{\"type\":\"entitlements_update\",\"reason\":\"revoked\",\"plan_code\":\"p\",\"data\":{\"version\":\"v3\","
           "\"entitlements\":{\"msg.view_recalled\":false},\"plans\":[],\"next_change_at\":null}}");
    PWAIT(c, &L, pfind(&L, CC_EV_ENTITLEMENTS_CHANGED, "\"reason\":\"purged\"", at) >= 0, 5000);
    int i_ev = pfind(&L, CC_EV_ENTITLEMENTS_CHANGED, "\"reason\":\"event\"", at);
    CHECK(i_ev >= 0);
    if (i_ev >= 0) CHECK(strstr(L.ev[i_ev].payload, "\"narrowed\":1") != NULL);
    CHECK_INT(purged_of(&L, pfind(&L, CC_EV_ENTITLEMENTS_CHANGED, "\"reason\":\"purged\"", at)), 2);
    CHECK(!cc_feature_enabled(c, CC_FEAT_VIEW_RECALLED));
    CHECK(!cc_feature_enabled(c, CC_FEAT_SEND_TRANSLATION));

    /* 6. 推送不带合法 data：按未开通并重拉；服务端这时给开通 → 恢复 */
    p_set_ent(200, k_vr_only, 0);
    gets = p_gets();
    at = L.n;
    p_push("{\"type\":\"entitlements_update\",\"reason\":\"granted\",\"plan_code\":\"p\",\"data\":\"oops\"}");
    PWAIT(c, &L, pfind(&L, CC_EV_ENTITLEMENTS_CHANGED, "\"reason\":\"fetch\"", at) >= 0, 5000);
    CHECK(p_gets() > gets);
    CHECK(cc_feature_enabled(c, CC_FEAT_VIEW_RECALLED));
    /* 推送 data 里 entitlements 不是对象：关闭（之前开着 → 推一条 invalid） */
    at = L.n;
    p_set_ent(500, "{}", 0);
    p_push("{\"type\":\"entitlements_update\",\"data\":{\"entitlements\":[true]}}");
    PWAIT(c, &L, pfind(&L, CC_EV_ENTITLEMENTS_CHANGED, "\"reason\":\"invalid\"", at) >= 0, 5000);
    CHECK(pfind(&L, CC_EV_ENTITLEMENTS_CHANGED, "\"reason\":\"invalid\"", at) >= 0);
    CHECK(!cc_feature_enabled(c, CC_FEAT_VIEW_RECALLED));

    /* 7. 手动刷新：200 开通；5xx 保留；坏正文关闭；403 关闭；旧服务端 404 关闭 */
    p_set_ent(200, k_vr_only, 0);
    at = L.n;
    cc_req rr = cc_entitlements_refresh(c);
    CHECK(rr != 0);
    PWAIT(c, &L, pfind(&L, CC_EV_DONE, NULL, at) >= 0, 5000);
    CHECK(cc_feature_enabled(c, CC_FEAT_VIEW_RECALLED));
    p_set_ent(503, "{\"message\":\"down\"}", 0);
    at = L.n;
    rr = cc_entitlements_refresh(c);
    PWAIT(c, &L, pfind(&L, CC_EV_FAILED, NULL, at) >= 0, 5000);
    CHECK(pfind(&L, CC_EV_FAILED, "\"kind\":\"server\"", at) >= 0);
    CHECK(cc_feature_enabled(c, CC_FEAT_VIEW_RECALLED)); /* 暂时失败：保留本次登录内的结果 */
    p_set_ent(200, "{\"entitlements\":\"nope\"}", 0);
    at = L.n;
    cc_entitlements_refresh(c);
    PWAIT(c, &L, pfind(&L, CC_EV_FAILED, NULL, at) >= 0, 5000);
    CHECK(pfind(&L, CC_EV_FAILED, "\"kind\":\"decoding\"", at) >= 0); /* 正文看不懂：刷新回报失败 */
    CHECK_INT(pfind(&L, CC_EV_DONE, NULL, at), -1);
    CHECK(!cc_feature_enabled(c, CC_FEAT_VIEW_RECALLED)); /* 正文看不懂：关闭 */
    p_set_ent(200, k_vr_only, 0);
    at = L.n;
    cc_entitlements_refresh(c);
    PWAIT(c, &L, pfind(&L, CC_EV_DONE, NULL, at) >= 0, 5000);
    CHECK(cc_feature_enabled(c, CC_FEAT_VIEW_RECALLED));
    p_set_ent(403, "{\"code\":40300,\"message\":\"forbidden\"}", 0);
    at = L.n;
    cc_entitlements_refresh(c);
    PWAIT(c, &L, pfind(&L, CC_EV_FAILED, NULL, at) >= 0, 5000);
    CHECK(!cc_feature_enabled(c, CC_FEAT_VIEW_RECALLED));
    p_set_ent(200, k_vr_only, 0);
    at = L.n;
    cc_entitlements_refresh(c);
    PWAIT(c, &L, pfind(&L, CC_EV_DONE, NULL, at) >= 0, 5000);
    p_set_ent(404, "", 0);
    at = L.n;
    cc_entitlements_refresh(c);
    PWAIT(c, &L, pfind(&L, CC_EV_FAILED, NULL, at) >= 0, 5000);
    CHECK(!cc_feature_enabled(c, CC_FEAT_VIEW_RECALLED));

    /* 8. 到期：服务端时间与本机无关（2030 年），剩 1.2 秒；到点重拉，重拉失败 → 关闭 */
    p_set_ent(200,
              "{\"version\":\"v9\",\"entitlements\":{\"msg.view_recalled\":true},\"plans\":[{\"code\":\"p\"}],"
              "\"next_change_at\":\"2030-01-01T00:00:01.200Z\",\"server_time\":\"2030-01-01T00:00:00Z\"}",
              0);
    at = L.n;
    cc_entitlements_refresh(c);
    PWAIT(c, &L, pfind(&L, CC_EV_DONE, NULL, at) >= 0, 5000);
    CHECK(cc_feature_enabled(c, CC_FEAT_VIEW_RECALLED));
    p_set_ent(503, "{}", 0);
    gets = p_gets();
    uint64_t t0 = cc_now_ms();
    PWAIT(c, &L, pfind(&L, CC_EV_ENTITLEMENTS_CHANGED, "\"reason\":\"expired\"", at) >= 0, 6000);
    CHECK(pfind(&L, CC_EV_ENTITLEMENTS_CHANGED, "\"reason\":\"expired\"", at) >= 0);
    CHECK(cc_now_ms() - t0 >= 900);
    CHECK(p_gets() > gets); /* 到点先重拉 */
    CHECK(!cc_feature_enabled(c, CC_FEAT_VIEW_RECALLED));

    /* 9. 退出：清空 */
    p_set_ent(200, k_vr_only, 0);
    at = L.n;
    cc_entitlements_refresh(c);
    PWAIT(c, &L, pfind(&L, CC_EV_DONE, NULL, at) >= 0, 5000);
    CHECK(cc_feature_enabled(c, CC_FEAT_VIEW_RECALLED));
    at = L.n;
    cc_req lo = cc_auth_logout(c);
    PWAIT(c, &L, pfind(&L, CC_EV_DONE, NULL, at) >= 0, 8000);
    CHECK(lo != 0);
    CHECK(pfind(&L, CC_EV_ENTITLEMENTS_CHANGED, "\"reason\":\"reset\"", at) >= 0);
    CHECK(!cc_feature_enabled(c, CC_FEAT_VIEW_RECALLED));
    cc_entitlements_get(c, &ei);
    CHECK(!ei.known);
    at = L.n;
    cc_entitlements_refresh(c); /* 未登录 */
    PWAIT(c, &L, pfind(&L, CC_EV_FAILED, NULL, at) >= 0, 3000);
    CHECK(pfind(&L, CC_EV_FAILED, "\"kind\":\"unauthorized\"", at) >= 0);

out:
    cc_core_destroy(c);
    wssrv_stop(ws);
    testsrv_stop(http, NULL);
    testsrv_handler = NULL;
}

/* 擦除结果落到磁盘：经核心的流程（不退出，保留缓存）后重开账号检查 */
void test_policy_core_purge_disk(void) {
    static plog L;
    memset(&L, 0, sizeof L);
    if (!g_p.inited) cc_mutex_init(&g_p.mu);
    g_p.inited = true;
    pfresh();
    seed_account();
    p_set_ent(200, k_default, 0); /* 服务端确认全部未开通：幂等擦除 4 条 */
    testsrv_handler = p_http;
    int hp = 0;
    testsrv *http = testsrv_start(SRV_HTTP_FN, &hp);
    char base[64];
    snprintf(base, sizeof base, "http://127.0.0.1:%d", hp);
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = base;
    cfg.data_dir = g_pdir;
    cfg.platform = "windows";
    cfg.app_version = "4.2.0";
    cc_core *c = http ? cc_core_create(&cfg) : NULL;
    CHECK(c != NULL);
    if (c) {
        cc_auth_login(c, "alice", "pw");
        PWAIT(c, &L, pfind(&L, CC_EV_ENTITLEMENTS_CHANGED, "\"reason\":\"purged\"", 0) >= 0, 5000);
        CHECK_INT(purged_of(&L, pfind(&L, CC_EV_ENTITLEMENTS_CHANGED, "\"reason\":\"purged\"", 0)), 4);
        /* 同一登录内再确认一次：不再扫 */
        int at = L.n;
        cc_entitlements_refresh(c);
        PWAIT(c, &L, pfind(&L, CC_EV_DONE, NULL, at) >= 0, 5000);
        CHECK_INT(pfind(&L, CC_EV_ENTITLEMENTS_CHANGED, "\"reason\":\"purged\"", at), -1);
        cc_core_destroy(c);
    }
    testsrv_stop(http, NULL);
    testsrv_handler = NULL;
    CHECK(!file_has("m-r1.log", "secret-"));
    CHECK(file_has("m-r1.log", "visible-normal"));
    CHECK(file_has("m-r1.log", "pending-text"));
    CHECK(!file_has("chats.log", "secret-"));
    CHECK(file_has("chats.log", "retained_purged"));
    CHECK(!file_has("translations.log", "tr-secret"));
}

/* 复核 M3：看不懂的 200 响应只关功能、不擦保留的原文；服务端随后明确确认未开通时再擦 */
void test_policy_core_invalid_no_purge(void) {
    static plog L;
    memset(&L, 0, sizeof L);
    if (!g_p.inited) cc_mutex_init(&g_p.mu);
    g_p.inited = true;
    pfresh();
    seed_account();
    p_set_ent(200, k_full, 0); /* 全部保留：不擦 */
    testsrv_handler = p_http;
    int hp = 0;
    testsrv *http = testsrv_start(SRV_HTTP_FN, &hp);
    char base[64];
    snprintf(base, sizeof base, "http://127.0.0.1:%d", hp);
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = base;
    cfg.data_dir = g_pdir;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cc_core *c = http ? cc_core_create(&cfg) : NULL;
    CHECK(c != NULL);
    if (c) {
        cc_auth_login(c, "alice", "pw");
        PWAIT(c, &L, cc_feature_enabled(c, CC_FEAT_VIEW_RECALLED), 5000);
        CHECK(cc_feature_enabled(c, CC_FEAT_RETAINS_DELETED));
        /* next_change_at 是数字：服务端格式变了或网关回了别的 JSON */
        p_set_ent(200,
                  "{\"version\":\"x\",\"entitlements\":{\"msg.view_recalled\":true},\"plans\":[],"
                  "\"next_change_at\":123,\"server_time\":\"2026-12-06T10:00:00Z\"}",
                  0);
        int at = L.n;
        cc_entitlements_refresh(c);
        PWAIT(c, &L, pfind(&L, CC_EV_FAILED, NULL, at) >= 0, 5000);
        CHECK(pfind(&L, CC_EV_FAILED, "\"kind\":\"decoding\"", at) >= 0);
        CHECK(!cc_feature_enabled(c, CC_FEAT_VIEW_RECALLED));
        CHECK(pfind(&L, CC_EV_ENTITLEMENTS_CHANGED, "\"reason\":\"invalid\"", at) >= 0);
        cc_sleep_ms(200);
        ppump(c, &L);
        CHECK_INT(pfind(&L, CC_EV_ENTITLEMENTS_CHANGED, "\"reason\":\"purged\"", at), -1);
        CHECK(file_has("m-r1.log", "secret-recalled"));
        CHECK(file_has("chats.log", "secret-cleared"));
        /* 服务端明确确认未开通：这时才擦 */
        p_set_ent(200, k_default, 0);
        at = L.n;
        cc_entitlements_refresh(c);
        PWAIT(c, &L, pfind(&L, CC_EV_ENTITLEMENTS_CHANGED, "\"reason\":\"purged\"", at) >= 0, 5000);
        CHECK_INT(purged_of(&L, pfind(&L, CC_EV_ENTITLEMENTS_CHANGED, "\"reason\":\"purged\"", at)), 4);
        cc_core_destroy(c);
    }
    testsrv_stop(http, NULL);
    testsrv_handler = NULL;
    CHECK(!file_has("m-r1.log", "secret-"));
    CHECK(!file_has("chats.log", "secret-"));
}
