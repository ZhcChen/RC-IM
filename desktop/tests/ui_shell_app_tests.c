/* 界面层接入的纯逻辑单测：三种编译版本的对外身份（022 T060）。不开窗口、不发真实通知。 */
#include "chatly_core.h"
#include "edition.h"
#include "i18n/i18n.h"
#include "platform/platform_shell.h"

#include <stdio.h>
#include <string.h>

#include "ui_check.h"

void test_edition_identity(void);

void test_edition_identity(void) {
    app_edition_identity a, b, c, d;
    app_edition_identity_for(CC_EDITION_NORMAL, &a);
    app_edition_identity_for(CC_EDITION_ES, &b);
    app_edition_identity_for(CC_EDITION_ZH, &c);
    app_edition_identity_for(99, &d);   /* 未知按正常版 */
    CHECK_STR(a.display_name, "Chatly");
    CHECK_STR(b.display_name, "Chatly ES");
    CHECK_STR(c.display_name, "Chatly 中文特供版");
    CHECK(strcmp(a.display_name, b.display_name) && strcmp(a.display_name, c.display_name) && strcmp(b.display_name, c.display_name));
    CHECK_STR(a.id_suffix, "");
    CHECK_STR(b.id_suffix, "es");
    CHECK_STR(c.id_suffix, "zh");
    CHECK(d.edition == CC_EDITION_NORMAL && !strcmp(d.display_name, "Chatly"));
    /* 产物尾缀与核心版本策略一致（macOS 打包脚本、--version 自检用同一值） */
    const int eds[3] = { CC_EDITION_NORMAL, CC_EDITION_ES, CC_EDITION_ZH };
    for (int i = 0; i < 3; i++) {
        app_edition_identity x;
        cc_edition_policy pol;
        app_edition_identity_for(eds[i], &x);
        cc_edition_policy_for(eds[i], &pol);
        CHECK_STR(x.package_suffix, pol.package_suffix);
        CHECK(x.edition == eds[i]);
    }
    app_edition_identity cur;
    app_edition_identity_build(&cur);
    CHECK(cur.edition == cc_edition_from_name(cc_build_edition()));

    /* 平台层身份：默认 Chatly；合法值生效；非法值不改 */
    CHECK_STR(plat_app_display_name(), "Chatly");
    CHECK(plat_set_app_identity(c.display_name, c.id_suffix));
    CHECK_STR(plat_app_display_name(), "Chatly 中文特供版");
    CHECK_STR(plat_app_id_suffix(), "zh");
    CHECK(!plat_set_app_identity("", "es"));
    CHECK(!plat_set_app_identity(NULL, NULL));
    CHECK(!plat_set_app_identity("X", "Es"));        /* 大写 */
    CHECK(!plat_set_app_identity("X", "e.s"));       /* 点号会改变 AUMID 层级 */
    CHECK(!plat_set_app_identity("X", "abcdefghijklmnop"));   /* 16 字节超长 */
    CHECK(!plat_set_app_identity("bad\xff", "es"));  /* 非法 UTF-8 */
    char longname[80];
    memset(longname, 'a', sizeof longname - 1);
    longname[sizeof longname - 1] = 0;
    CHECK(!plat_set_app_identity(longname, ""));
    CHECK_STR(plat_app_display_name(), "Chatly 中文特供版");
    CHECK(plat_set_app_identity("Chatly", NULL));
    CHECK_STR(plat_app_id_suffix(), "");
}

/* ---- 新消息系统通知规则（022 T051b） ---- */
#include "notify_rules.h"
#include <limits.h>

void test_notify_rules_decide(void);
void test_notify_rules_body(void);

static nr_context nr_ctx(void) {
    nr_context x = { 0 };
    x.self_id = "me";
    x.enabled = x.preview = true;
    x.server_private = x.server_group = x.server_preview = -1;
    x.now_ms = 1000000;
    return x;
}

void test_notify_rules_decide(void) {
    nr_message m = { .id = "m1", .room_id = "r1", .sender_id = "u2", .sender_name = "B", .message_type = "text", .content = "hi" };
    nr_chat dm = { .found = true, .is_group = false, .mode = CC_NOTIFY_ALL, .display_name = "B" };
    nr_chat grp = { .found = true, .is_group = true, .mode = CC_NOTIFY_ALL, .display_name = "G" };
    nr_context x = nr_ctx();
    CHECK(nr_decide(&m, &dm, &x) == NR_SHOW);
    CHECK(nr_decide(&m, NULL, &x) == NR_SHOW);   /* 列表里找不到会话：按“全部” */
    CHECK(nr_decide(NULL, &dm, &x) == NR_SKIP_MALFORMED);
    nr_message bad = m;
    bad.room_id = " ";
    CHECK(nr_decide(&bad, &dm, &x) == NR_SKIP_MALFORMED);
    bad = m;
    bad.id = "";
    CHECK(nr_decide(&bad, &dm, &x) == NR_SKIP_MALFORMED);
    nr_message own = m;
    own.sender_id = "me";
    CHECK(nr_decide(&own, &dm, &x) == NR_SKIP_OWN);
    nr_message sys = m;
    sys.message_type = "system";
    CHECK(nr_decide(&sys, &dm, &x) == NR_SKIP_SYSTEM);
    x.enabled = false;
    CHECK(nr_decide(&m, &dm, &x) == NR_SKIP_DISABLED);
    CHECK(nr_decide(&own, &dm, &x) == NR_SKIP_OWN);   /* 优先级：本人在总开关之前 */
    x = nr_ctx();
    /* 服务端开关分私聊 / 群聊，-1（未加载）按开 */
    x.server_private = 0;
    CHECK(nr_decide(&m, &dm, &x) == NR_SKIP_SERVER_DISABLED);
    CHECK(nr_decide(&m, &grp, &x) == NR_SHOW);
    x.server_private = 1;
    x.server_group = 0;
    CHECK(nr_decide(&m, &dm, &x) == NR_SHOW);
    CHECK(nr_decide(&m, &grp, &x) == NR_SKIP_SERVER_DISABLED);
    x = nr_ctx();
    /* 静音：三态静音、is_muted 一直静音、到期前 / 到期后 */
    nr_chat c = dm;
    c.mode = CC_NOTIFY_MUTED;
    CHECK(nr_decide(&m, &c, &x) == NR_SKIP_MUTED);
    c = dm;
    c.is_muted = true;
    c.muted_until_ms = 0;
    CHECK(nr_chat_muted(&c, x.now_ms) && nr_decide(&m, &c, &x) == NR_SKIP_MUTED);
    c.muted_until_ms = x.now_ms + 1;
    CHECK(nr_decide(&m, &c, &x) == NR_SKIP_MUTED);
    c.muted_until_ms = x.now_ms;
    CHECK(!nr_chat_muted(&c, x.now_ms) && nr_decide(&m, &c, &x) == NR_SHOW);
    nr_chat nf = c;
    nf.found = false;
    nf.mode = CC_NOTIFY_MUTED;
    CHECK(!nr_chat_muted(&nf, x.now_ms) && !nr_chat_muted(NULL, 0));
    /* 仅 @：被 @ 到、@所有人（仅群）才通知 */
    c = grp;
    c.mode = CC_NOTIFY_MENTIONS;
    CHECK(nr_decide(&m, &c, &x) == NR_SKIP_MENTIONS_ONLY);
    nr_message men = m;
    men.mentions_self = true;
    CHECK(nr_decide(&men, &c, &x) == NR_SHOW);
    nr_message all = m;
    all.content = "@所有人 开会";
    CHECK(nr_decide(&all, &c, &x) == NR_SHOW);
    all.content = "@所有人们";
    CHECK(nr_decide(&all, &c, &x) == NR_SKIP_MENTIONS_ONLY);
    all.content = "@all";
    c = dm;
    c.mode = CC_NOTIFY_MENTIONS;
    CHECK(nr_decide(&all, &c, &x) == NR_SKIP_MENTIONS_ONLY);   /* 私聊不认 @所有人 */
    /* 本机“群聊只在被 @ 时通知”：只影响群聊的“全部” */
    x.group_mentions_only = true;
    CHECK(nr_decide(&m, &grp, &x) == NR_SKIP_MENTIONS_ONLY);
    CHECK(nr_decide(&men, &grp, &x) == NR_SHOW);
    CHECK(nr_decide(&m, &dm, &x) == NR_SHOW);
    x = nr_ctx();
    x.already_seen = true;
    CHECK(nr_decide(&m, &dm, &x) == NR_SKIP_DUPLICATE);
    x = nr_ctx();
    x.viewing_room = true;
    CHECK(nr_decide(&m, &dm, &x) == NR_SKIP_VIEWING);
    c = dm;
    c.mode = CC_NOTIFY_MUTED;
    CHECK(nr_decide(&m, &c, &x) == NR_SKIP_MUTED);   /* 静音优先于前台 */
    CHECK_STR(nr_reason_name(NR_SKIP_VIEWING), "foreground-viewing-room");
    CHECK_STR(nr_reason_name(NR_SKIP_MENTIONS_ONLY), "mentions-only-not-mentioned");
    CHECK_STR(nr_reason_name(99), "unknown");
}

void test_notify_rules_body(void) {
    nr_context x = nr_ctx();
    CHECK(nr_show_preview(&x));
    x.server_preview = 0;
    CHECK(!nr_show_preview(&x));
    x.server_preview = 1;
    x.preview = false;
    CHECK(!nr_show_preview(&x) && !nr_show_preview(NULL));

    nr_message m = { .id = "m", .room_id = "r", .message_type = "text", .content = "x" };
    CHECK(nr_body_kind(&m, false) == NR_BODY_HIDDEN);
    CHECK(nr_body_kind(&m, true) == NR_BODY_TEXT);
    m.message_type = NULL;
    CHECK(nr_body_kind(&m, true) == NR_BODY_TEXT);
    const struct { const char *t; int k; } kinds[] = {
        { "image", NR_BODY_IMAGE }, { "file", NR_BODY_FILE }, { "audio", NR_BODY_AUDIO }, { "voice", NR_BODY_AUDIO },
        { "video", NR_BODY_VIDEO }, { "sticker", NR_BODY_STICKER }, { "mixed", NR_BODY_TEXT },
    };
    for (size_t i = 0; i < sizeof kinds / sizeof kinds[0]; i++) {
        m.message_type = kinds[i].t;
        CHECK(nr_body_kind(&m, true) == kinds[i].k);
    }
    m.message_type = "text";
    m.encrypted = true;
    CHECK(nr_body_kind(&m, true) == NR_BODY_ENCRYPTED);
    CHECK(nr_body_kind(&m, false) == NR_BODY_HIDDEN);

    /* 预览：折叠 Unicode 空白、去首尾空白、按码点截断加“…”、不截半个字符 */
    char out[512];
    nr_preview("  a\n\n b\xC2\xA0\xC2\xA0" "c\xE3\x80\x80" "d \t", NR_PREVIEW_LIMIT, out, sizeof out);
    CHECK_STR(out, "a b c d");
    CHECK(nr_preview(NULL, 80, out, sizeof out) == 0 && out[0] == 0);
    CHECK(nr_preview(" \xE3\x80\x80 ", 80, out, sizeof out) == 0 && out[0] == 0);
    char lng[400] = { 0 };
    for (int i = 0; i < 90; i++) memcpy(lng + i * 3, "\xE4\xB8\xAD", 3);   /* 90 个“中” */
    nr_preview(lng, NR_PREVIEW_LIMIT, out, sizeof out);
    CHECK(strlen(out) == 80 * 3 + 3 && !strcmp(out + 240, "\xE2\x80\xA6"));
    lng[80 * 3] = 0;   /* 正好 80 个：不加省略号 */
    nr_preview(lng, NR_PREVIEW_LIMIT, out, sizeof out);
    CHECK(strlen(out) == 240);
    char small[10];
    nr_preview(lng, NR_PREVIEW_LIMIT, small, sizeof small);   /* cap 不够：整字符截断 + “…” */
    CHECK_STR(small, "\xE4\xB8\xAD\xE4\xB8\xAD\xE2\x80\xA6");   /* 6 + 3 + 0 = 10 字节正好用满 */
    nr_preview("ab cd", 3, out, sizeof out);   /* 空格也计入上限（同 Swift prefix：保留空格再加 “…”） */
    CHECK_STR(out, "ab \xE2\x80\xA6");

    /* 按字素簇截断：ZWJ 家庭、肤色、国旗、组合附加符号各算一个，不截开 */
    const char *family = "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7";   /* 👨‍👩‍👧 */
    const char *thumbs = "\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD";                                           /* 👍🏽 */
    const char *flag = "\xF0\x9F\x87\xA8\xF0\x9F\x87\xB3";                                             /* 🇨🇳 */
    const char *eacute = "e\xCC\x81";                                                                    /* é（组合） */
    char mix[256];
    snprintf(mix, sizeof mix, "%s%s%s%sZ", family, thumbs, flag, eacute);
    nr_preview(mix, 4, out, sizeof out);   /* 正好前 4 个簇，第 5 个 Z 被截掉 */
    char want[256];
    snprintf(want, sizeof want, "%s%s%s%s\xE2\x80\xA6", family, thumbs, flag, eacute);
    CHECK_STR(out, want);
    nr_preview(mix, 1, out, sizeof out);
    snprintf(want, sizeof want, "%s\xE2\x80\xA6", family);
    CHECK_STR(out, want);
    nr_preview(mix, 5, out, sizeof out);   /* 不超限：原样 */
    CHECK_STR(out, mix);
    char tiny[24];   /* 家庭 18 字节 + “…” 3 + 0 = 22：能放下第一个簇；第二个簇放不下时不拆 */
    nr_preview(mix, NR_PREVIEW_LIMIT, tiny, sizeof tiny);
    snprintf(want, sizeof want, "%s\xE2\x80\xA6", family);
    CHECK_STR(tiny, want);
    char tiny2[8];   /* 第一个簇都放不下：只剩 “…” */
    nr_preview(mix, NR_PREVIEW_LIMIT, tiny2, sizeof tiny2);
    CHECK_STR(tiny2, "\xE2\x80\xA6");
    /* 80 个国旗：截到 80 个整国旗，不留半个区域指示符 */
    char flags[81 * 8 + 1] = { 0 };
    for (int i = 0; i < 81; i++) memcpy(flags + i * 8, flag, 8);
    nr_preview(flags, NR_PREVIEW_LIMIT, out, sizeof out);   /* out 512 字节放不下 80 个（640 字节）：按簇截断 */
    CHECK(strlen(out) % 8 == 3 && !strcmp(out + strlen(out) - 3, "\xE2\x80\xA6"));
    /* 非法 UTF-8 换成 U+FFFD */
    nr_preview("a\xFF" "b", NR_PREVIEW_LIMIT, out, sizeof out);
    CHECK_STR(out, "a\xEF\xBF\xBD" "b");

    /* 去重环：满 200 后淘汰最早的 */
    static nr_seen s;
    nr_seen_reset(&s);
    char id[16];
    for (int i = 0; i < NR_SEEN_MAX; i++) {
        snprintf(id, sizeof id, "id%d", i);
        nr_seen_add(&s, id);
    }
    CHECK(s.n == NR_SEEN_MAX && nr_seen_has(&s, "id0") && nr_seen_has(&s, "id199"));
    nr_seen_add(&s, "id5");   /* 已有的不重复入环 */
    CHECK(nr_seen_has(&s, "id0"));
    nr_seen_add(&s, "new");
    CHECK(!nr_seen_has(&s, "id0") && nr_seen_has(&s, "id1") && nr_seen_has(&s, "new"));
    CHECK(!nr_seen_has(&s, NULL));
    nr_seen_reset(&s);
    CHECK(!nr_seen_has(&s, "new") && s.n == 0);

    CHECK(nr_badge_count(false, true, 5, 3) == 0);
    CHECK(nr_badge_count(true, true, 5, 3) == 5);
    CHECK(nr_badge_count(true, false, 5, 3) == 3);
    CHECK(nr_badge_count(true, true, -2, 0) == 0);
    CHECK(nr_badge_count(true, true, (int64_t)INT_MAX + 10, 0) == INT_MAX);
}

void test_notify_rules_missed(void);
void test_notify_rules_missed(void) {
    /* 基线：新未读 − 基线未读 − 基线后实时到达 */
    nr_baseline b = { 0 };
    CHECK(nr_baseline_missed(&b, "r1", 5) == 0);   /* 没开始 */
    nr_baseline_begin(&b);
    CHECK(nr_baseline_missed(&b, "r1", 5) == 0);   /* 基线为空（从没加载过列表）不补 */
    nr_baseline_arrived(&b, "r1");                 /* 空基线不记 */
    CHECK(b.n == 0);
    nr_baseline_put(&b, "r1", 2);
    nr_baseline_put(&b, "r2", 0);
    nr_baseline_put(&b, "r3", 4);
    nr_baseline_put(&b, "r3", -1);                 /* 重复：更新，负数按 0 */
    nr_baseline_put(&b, NULL, 1);
    nr_baseline_put(&b, "", 1);
    CHECK(b.n == 3);
    nr_baseline_arrived(&b, "r1");
    nr_baseline_arrived(&b, "new");                /* 基线里没有的会话：基线未读 0 */
    CHECK(nr_baseline_missed(&b, "r1", 5) == 2);   /* 5 − 2 − 1 */
    CHECK(nr_baseline_missed(&b, "r1", 3) == 0);   /* 3 − 2 − 1 */
    CHECK(nr_baseline_missed(&b, "r1", 1) == 0);   /* 服务端未读变少（别处读过）不补 */
    CHECK(nr_baseline_missed(&b, "r2", 3) == 3);
    CHECK(nr_baseline_missed(&b, "r3", 1) == 1);
    CHECK(nr_baseline_missed(&b, "new", 4) == 3);
    CHECK(nr_baseline_missed(&b, "other", 2) == 2);
    CHECK(nr_baseline_missed(&b, NULL, 2) == 0);
    /* 很多会话：扩容后照常 */
    char room[32];
    for (int i = 0; i < 300; i++) {
        snprintf(room, sizeof room, "x%d", i);
        nr_baseline_put(&b, room, i);
    }
    CHECK(b.n == 304 && b.active);
    CHECK(nr_baseline_missed(&b, "x299", 300) == 1);
    /* 重新开始：旧基线清掉 */
    nr_baseline_begin(&b);
    CHECK(b.n == 0 && nr_baseline_missed(&b, "r1", 9) == 0);
    b.active = false;
    nr_baseline_put(&b, "r1", 1);   /* 没激活不记 */
    CHECK(b.n == 0);
    nr_baseline_free(&b);
    CHECK(b.rooms == NULL && b.n == 0 && !b.active);

    /* 会话级判断 */
    nr_context x = nr_ctx();
    nr_chat dm = { .found = true, .is_group = false, .mode = CC_NOTIFY_ALL };
    nr_chat grp = { .found = true, .is_group = true, .mode = CC_NOTIFY_MENTIONS };
    CHECK(nr_missed_decide(&dm, "u2", "hi", false, &x) == NR_SHOW);
    CHECK(nr_missed_decide(NULL, "u2", "hi", false, &x) == NR_SHOW);
    CHECK(nr_missed_decide(&dm, "u2", "hi", false, NULL) == NR_SKIP_MALFORMED);
    CHECK(nr_missed_decide(&grp, "u2", "hi", false, &x) == NR_SKIP_MENTIONS_ONLY);
    CHECK(nr_missed_decide(&grp, "u2", "@所有人 看", false, &x) == NR_SHOW);
    CHECK(nr_missed_decide(&grp, "u2", "hi", true, &x) == NR_SHOW);
    CHECK(nr_missed_decide(&grp, "me", "@所有人 看", false, &x) == NR_SKIP_MENTIONS_ONLY);   /* 最新一条是自己发的 */
    nr_chat dm_men = dm;
    dm_men.mode = CC_NOTIFY_MENTIONS;
    CHECK(nr_missed_decide(&dm_men, "u2", "@all", false, &x) == NR_SKIP_MENTIONS_ONLY);   /* 私聊不认 @所有人 */
    nr_chat grp_all = grp;
    grp_all.mode = CC_NOTIFY_ALL;
    CHECK(nr_missed_decide(&grp_all, "u2", "hi", false, &x) == NR_SHOW);
    x.group_mentions_only = true;
    CHECK(nr_missed_decide(&grp_all, "u2", "hi", false, &x) == NR_SKIP_MENTIONS_ONLY);
    CHECK(nr_missed_decide(&dm, "u2", "hi", false, &x) == NR_SHOW);
    x = nr_ctx();
    nr_chat muted = dm;
    muted.is_muted = true;
    CHECK(nr_missed_decide(&muted, "u2", "hi", false, &x) == NR_SKIP_MUTED);
    muted.muted_until_ms = x.now_ms - 1;   /* 已到期 */
    CHECK(nr_missed_decide(&muted, "u2", "hi", false, &x) == NR_SHOW);
    x.viewing_room = true;
    CHECK(nr_missed_decide(&dm, "u2", "hi", false, &x) == NR_SKIP_VIEWING);
    x = nr_ctx();
    x.server_group = 0;
    CHECK(nr_missed_decide(&grp_all, "u2", "hi", false, &x) == NR_SKIP_SERVER_DISABLED);
    CHECK(nr_missed_decide(&dm, "u2", "hi", false, &x) == NR_SHOW);
    x.enabled = false;
    CHECK(nr_missed_decide(&dm, "u2", "hi", false, &x) == NR_SKIP_DISABLED);

    /* 群邀请：只看 ID、总开关、去重 */
    x = nr_ctx();
    CHECK(nr_invitation_decide("inv1", &x) == NR_SHOW);
    CHECK(nr_invitation_decide(NULL, &x) == NR_SKIP_MALFORMED);
    CHECK(nr_invitation_decide("  ", &x) == NR_SKIP_MALFORMED);
    CHECK(nr_invitation_decide("inv1", NULL) == NR_SKIP_MALFORMED);
    x.server_group = 0;   /* 服务端群聊通知开关不影响群邀请 */
    CHECK(nr_invitation_decide("inv1", &x) == NR_SHOW);
    x.already_seen = true;
    CHECK(nr_invitation_decide("inv1", &x) == NR_SKIP_DUPLICATE);
    x.enabled = false;
    CHECK(nr_invitation_decide("inv1", &x) == NR_SKIP_DISABLED);
}
