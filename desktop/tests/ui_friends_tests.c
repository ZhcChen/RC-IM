/* 022 T040：bridge_friends（好友、申请、黑名单、二维码、举报）经假核心的单测。夹具 t040.json。 */
#include "bridge.h"
#include "bridge_friends.h"
#include "fake/fake_core.h"
#include "paths.h"
#include "ui_check.h"
#include "i18n/i18n.h"
#include <stdlib.h>

static fake_core *load_t040(void) {
    char path[2048], err[256];
    chatly_fixture_path("t040.json", path, sizeof path);
    fake_core *fk = fake_core_load(path, err, sizeof err);
    if (!fk) fprintf(stderr, "  夹具加载失败：%s\n", err);
    return fk;
}
static double T;
static void step(bridge *b) {   /* 越过假核心 op_delay（0.2 秒） */
    T += 0.3;
    bridge_sync(b, T);
    bridge_sync(b, T + 0.001);
}
/* 取完本次所有结果：返回某种 op 的条数，最后一条写进 out */
static int take(bridge *b, int op, bridge_fr_result *out) {
    bridge_fr_result r;
    int n = 0;
    while (bridge_friends_take_result(b, &r))
        if (r.op == op) {
            n++;
            if (out) *out = r;
        }
    return n;
}
static bridge *open_b(fake_core **fk_out, bridge_source *src) {
    fake_core *fk = load_t040();
    *fk_out = fk;
    if (!fk) return NULL;
    fake_core_source(fk, src);
    bridge *b = bridge_create(src);
    T = 0;
    bridge_sync(b, 0);
    bridge_friends_ensure(b);
    step(b);
    return b;
}

/* 审查修复 3：改备注只更新核心好友缓存、不回写会话行：会话行与聊天标题要跟着好友缓存变（含清空备注） */
void test_bridge_remark_refreshes_chat_title(void) {
    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); return; }
    const vm_chat *c = bridge_find_chat(b, "u-miguel");
    CHECK(c && c->name && !strcmp(c->name, "老客户") && c->remark);   /* 会话行自带的备注 */
    CHECK(bridge_friend_remark(b, "u-miguel-user", "老米", "m"));
    step(b);
    c = bridge_find_chat(b, "u-miguel");
    CHECK(c && c->name && !strcmp(c->name, "老米") && c->remark && !strcmp(c->remark, "老米"));
    CHECK(bridge_open_room(b, "u-miguel"));
    step(b);
    CHECK(bridge_current_chat(b) && !strcmp(bridge_current_chat(b)->name, "老米"));
    CHECK(bridge_friend_remark(b, "u-miguel-user", "新备注", "m"));
    step(b);
    CHECK(bridge_current_chat(b) && !strcmp(bridge_current_chat(b)->name, "新备注"));
    CHECK(bridge_friend_remark(b, "u-miguel-user", "   ", "m"));   /* 清空：退回昵称 */
    step(b);
    c = bridge_find_chat(b, "u-miguel");
    CHECK(c && !c->remark && c->name && !strcmp(c->name, "miguel"));
    /* 会话行自带备注的好友（u-ana）：好友缓存里清空后也跟着清空 */
    c = bridge_find_chat(b, "u-ana");
    CHECK(c && c->remark && !strcmp(c->remark, "VIP · 墨西哥城"));
    CHECK(bridge_friend_remark(b, "u-ana-user", "", "a"));
    step(b);
    c = bridge_find_chat(b, "u-ana");
    CHECK(c && !c->remark && c->name && strcmp(c->name, "VIP · 墨西哥城") != 0);
    bridge_destroy(b);
    fake_core_destroy(fk);
}

/* 好友列表（按显示名排序、备注优先）、申请、搜索、关系判断 */
void test_bridge_t040_lists(void) {
    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); return; }
    CHECK(bridge_friends_supported(b));
    const vm_friends *f = bridge_friends(b);
    CHECK(f->state == VM_LOAD_READY && f->count == 6 && !f->truncated);
    static const char *const order[6] = { "u-carlos-user", "u-jorge-user", "u-lucia-user", "u-sofia-user", "u-ana-user", "u-miguel-user" };
    for (int i = 0; i < f->count && i < 6; i++) CHECK_STR(f->items[i].user_id, order[i]);   /* 折叠码点序，备注优先 */
    const vm_user *ana = bridge_friend_find(b, "u-ana-user");
    CHECK(ana && ana->remark && !strcmp(ana->display_name, "VIP · 墨西哥城") && ana->nickname && !strcmp(ana->nickname, "Ana López"));
    CHECK(bridge_user_match(ana, "vip") && bridge_user_match(ana, "LÓPEZ") && bridge_user_match(ana, "5255123") && bridge_user_match(ana, "  "));
    CHECK(!bridge_user_match(ana, "zzz"));
    const vm_user *jorge = bridge_friend_find(b, "u-jorge-user");
    CHECK(jorge && jorge->account_deleted);
    CHECK(bridge_friend_requests_pending(b) == 2);
    const vm_freqs *r = bridge_friend_requests(b);
    CHECK(r->state == VM_LOAD_READY && r->nin == 2 && r->nout == 1 && r->nhist == 3);
    CHECK(r->nin == 2 && !strcmp(r->incoming[0].id, "fr-in-1") && r->incoming[0].message && !strcmp(r->incoming[0].user.display_name, "Fernanda Ríos"));
    CHECK(r->nhist == 3 && !strcmp(r->history[0].id, "fr-h-new") && r->history[0].responded_ms > 0 && r->history[0].is_incoming);
    CHECK(r->nhist == 3 && !strcmp(r->history[1].id, "fr-h-fallback") && r->history[1].responded_ms == 0 && r->history[1].created_ms > 0);
    CHECK(r->nhist == 3 && !strcmp(r->history[2].id, "fr-h-old") && r->history[2].responded_ms > 0);
    /* 黑名单没加载：未知 */
    CHECK(bridge_user_blocked(b, "u-promo") == -1);
    bridge_blocked_reload(b);
    step(b);
    CHECK(bridge_user_blocked(b, "u-promo") == 1 && bridge_user_blocked(b, "u-ana-user") == 0);
    const vm_blocked *bl = bridge_blocked_users(b);
    CHECK(bl->count == 2 && bl->blocked_ms[0] > 0);
    /* 搜索：去首尾空白；空关键字与超长拒绝；新搜索替换旧的 */
    CHECK(!bridge_user_search(b, "   "));
    char longkw[BRIDGE_SEARCH_MAX + 2];   /* 上限同核心 256 字节：257 拒绝（不截断后去搜），256 受理 */
    memset(longkw, 'a', sizeof longkw - 1);
    longkw[sizeof longkw - 1] = 0;
    CHECK(!bridge_user_search(b, longkw));
    longkw[BRIDGE_SEARCH_MAX] = 0;
    CHECK(bridge_user_search(b, longkw));
    CHECK(bridge_user_search(b, "  nadie "));
    CHECK(bridge_user_search_result(b)->state == VM_LOAD_LOADING);
    CHECK(bridge_user_search(b, " gabriel "));
    step(b);
    const vm_search *s = bridge_user_search_result(b);
    CHECK(s->state == VM_LOAD_READY && !strcmp(s->keyword, "gabriel") && s->count == 1);
    CHECK(s->count == 1 && !strcmp(s->items[0].user_id, "u-gabriel") && s->is_friend[0] == 0);
    CHECK(take(b, BFR_OP_SEARCH, NULL) == 0);   /* 搜索结果不进结果队列（不弹提示） */
    bridge_user_search_clear(b);
    CHECK(bridge_user_search_result(b)->state == VM_LOAD_NONE);
    bridge_destroy(b);
    fake_core_destroy(fk);
}

/* 头像图片来源：好友 / 申请 / 搜索 / 黑名单项的 JSON 都解析成 vm_user.avs（object key 或 url），没有来源的 kind 为 0（画首字母） */
void test_bridge_t040_avatar_src(void) {
    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); return; }
    const vm_user *carlos = bridge_friend_find(b, "u-carlos-user");   /* 好友列表：avatar_object_key */
    CHECK(carlos && carlos->avs.kind == CC_IMAGE_USER_AVATAR && carlos->avs.key && !strcmp(carlos->avs.key, "viewer-parcel.png"));
    CHECK(carlos && carlos->avs.owner && !strcmp(carlos->avs.owner, "u-carlos-user"));
    const vm_user *lucia = bridge_friend_find(b, "u-lucia-user");   /* 没有头像 */
    CHECK(lucia && lucia->avs.kind == 0 && !lucia->avs.key && !lucia->avs.url);
    const vm_freqs *r = bridge_friend_requests(b);   /* 申请：嵌套的 user */
    CHECK(r->nin == 2 && r->incoming[0].user.avs.kind == CC_IMAGE_USER_AVATAR && !strcmp(r->incoming[0].user.avs.key, "bands.png"));
    CHECK(r->incoming[1].user.avs.kind == 0);
    CHECK(bridge_user_search(b, "gabriel"));   /* 搜索结果 */
    step(b);
    const vm_search *s = bridge_user_search_result(b);
    CHECK(s->count == 1 && s->items[0].avs.kind == CC_IMAGE_USER_AVATAR && !strcmp(s->items[0].avs.key, "face.png"));
    bridge_blocked_reload(b);   /* 黑名单：核心只给 avatar_url */
    step(b);
    const vm_blocked *bl = bridge_blocked_users(b);
    int with_url = 0, none = 0;
    for (int i = 0; i < bl->count; i++) {
        if (bl->items[i].avs.kind == CC_IMAGE_USER_AVATAR && !bl->items[i].avs.key && bl->items[i].avs.url) with_url++;
        else if (bl->items[i].avs.kind == 0) none++;
    }
    CHECK(bl->count == 2 && with_url == 1 && none == 1);
    bridge_destroy(b);
    fake_core_destroy(fk);
}

/* 命令：每个请求恰好一个结果；在途时同一对象不重复提交；404 删除 / 解除按成功；不确定时刷新 */
void test_bridge_t040_ops(void) {
    ui_lang lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ES);
    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); ui_i18n_set_lang(lang0); return; }
    bridge_fr_result r;
    char t[512];
    /* 同意：在途时再点不提交 */
    CHECK(bridge_friend_respond(b, "fr-in-1", true, "Fernanda"));
    CHECK(bridge_friend_busy(b, "fr-in-1"));
    CHECK(!bridge_friend_respond(b, "fr-in-1", true, "Fernanda"));
    CHECK(!bridge_friend_respond(b, "fr-in-1", false, "Fernanda"));
    step(b);
    CHECK(take(b, BFR_OP_ACCEPT, &r) == 1 && r.status == BRIDGE_RES_OK && !strcmp(r.key, "fr-in-1"));
    CHECK(bridge_fr_notice(&r, t, sizeof t) && !strcmp(t, TR(v4ContactsStatusAdded)));
    CHECK(!bridge_friend_busy(b, "fr-in-1"));
    CHECK(bridge_friend_find(b, "u-fernanda") && bridge_friend_requests_pending(b) == 1);
    CHECK(fake_core_fr_calls(fk, "accept") == 1);
    /* 发申请：重复 409 → 失败、只一个结果 */
    CHECK(bridge_friend_request(b, "u-gabriel", "Hola", "Gabriel"));
    step(b);
    CHECK(take(b, BFR_OP_REQUEST, &r) == 1 && r.status == BRIDGE_RES_OK);
    CHECK(bridge_friend_request(b, "u-gabriel", NULL, "Gabriel"));
    step(b);
    CHECK(take(b, BFR_OP_REQUEST, &r) == 1 && r.status == BRIDGE_RES_FAILED && !r.uncertain);
    CHECK(bridge_fr_notice(&r, t, sizeof t));
    /* 备注：24 个字符（按码点）可以，25 拒绝；去首尾空白；清空 */
    CHECK(bridge_remark_chars("  ñandú  ") == 5);
    CHECK(bridge_remark_chars("一二三四五六七八九十一二三四五六七八九十一二三四") == 24);
    CHECK(!bridge_friend_remark(b, "u-miguel-user", "一二三四五六七八九十一二三四五六七八九十一二三四五", "m"));
    CHECK(fake_core_fr_calls(fk, "remark") == 0);
    CHECK(bridge_friend_remark(b, "u-miguel-user", "  一二三四五六七八九十一二三四五六七八九十一二三四  ", "m"));
    step(b);
    CHECK(take(b, BFR_OP_REMARK, &r) == 1 && r.status == BRIDGE_RES_OK && !r.remark_cleared);
    const vm_user *m = bridge_friend_find(b, "u-miguel-user");
    CHECK(m && m->remark && !strcmp(m->remark, "一二三四五六七八九十一二三四五六七八九十一二三四"));
    CHECK(bridge_friend_remark(b, "u-miguel-user", "   ", "m"));
    step(b);
    CHECK(take(b, BFR_OP_REMARK, &r) == 1 && r.remark_cleared);
    m = bridge_friend_find(b, "u-miguel-user");
    CHECK(m && !m->remark && !strcmp(m->display_name, "miguel"));
    /* 删除不存在的好友：404 → 按成功 */
    CHECK(bridge_friend_delete(b, "u-nadie", "x"));
    step(b);
    CHECK(take(b, BFR_OP_DELETE, &r) == 1 && r.status == BRIDGE_RES_OK);
    /* 解除没拉黑的：404 → 按成功 */
    CHECK(bridge_user_block(b, "u-ana-user", false, "Ana"));
    step(b);
    CHECK(take(b, BFR_OP_UNBLOCK, &r) == 1 && r.status == BRIDGE_RES_OK);
    /* 超时：不确定 → 提示并重取好友 */
    int loads = fake_core_fr_calls(fk, "friends_load");
    fake_core_fr_fail(fk, 1, CC_FAIL_TIMEOUT, 0, 0, NULL, NULL);
    CHECK(bridge_friend_delete(b, "u-carlos-user", "Carlos"));
    step(b);
    CHECK(take(b, BFR_OP_DELETE, &r) == 1 && r.status == BRIDGE_RES_FAILED && r.uncertain);
    CHECK(bridge_fr_notice(&r, t, sizeof t) && !strcmp(t, TR(contactsErrorUncertain)));
    CHECK(fake_core_fr_calls(fk, "friends_load") == loads + 1);
    /* 服务端拒绝带原因 */
    fake_core_fr_fail(fk, 1, CC_FAIL_FORBIDDEN, 403, 40301, "No permitido", NULL);
    CHECK(bridge_user_block(b, "u-carlos-user", true, "Carlos"));
    step(b);
    CHECK(take(b, BFR_OP_BLOCK, &r) == 1 && r.status == BRIDGE_RES_FAILED && !r.uncertain);
    CHECK(bridge_fr_notice(&r, t, sizeof t) && strstr(t, "No permitido") != NULL);
    /* 限流 */
    fake_core_fr_fail(fk, 1, CC_FAIL_UNKNOWN, 429, 42901, NULL, NULL);
    CHECK(bridge_user_block(b, "u-carlos-user", true, "Carlos"));
    step(b);
    CHECK(take(b, BFR_OP_BLOCK, &r) == 1 && bridge_fr_notice(&r, t, sizeof t) && !strcmp(t, TR(contactsErrorRateLimited)));
    /* 拉黑成功：黑名单加载过就就地更新 */
    bridge_blocked_reload(b);
    step(b);
    CHECK(bridge_user_block(b, "u-carlos-user", true, "Carlos"));
    step(b);
    CHECK(take(b, BFR_OP_BLOCK, &r) == 1 && r.status == BRIDGE_RES_OK);
    CHECK(bridge_user_blocked(b, "u-carlos-user") == 1);
    /* 私聊：DONE 带 room_id */
    CHECK(bridge_friend_chat(b, "u-ana-user"));
    step(b);
    CHECK(take(b, BFR_OP_CHAT, &r) == 1 && r.status == BRIDGE_RES_OK && !strcmp(r.room, "u-ana"));
    CHECK(!bridge_fr_notice(&r, t, sizeof t));
    /* 291307d15：群关闭“成员联系群主/管理员”后打开私聊返回 403 + 服务端文案：提示照原话显示，不静默、不退化成通用文案 */
    {
        const char *why = "该群不允许成员私聊群主或管理员";
        fake_core_fr_fail(fk, 1, CC_FAIL_FORBIDDEN, 403, 40301, why, NULL);
        CHECK(bridge_friend_chat(b, "u-ana-user"));
        step(b);
        CHECK(take(b, BFR_OP_CHAT, &r) == 1 && r.status == BRIDGE_RES_FAILED && r.http_status == 403 && !strcmp(r.server_message, why) && !r.room[0]);
        char want403[300];
        TRF(want403, contactsErrorRejectedWithReason, UI_ARG_STR("reason", why));
        CHECK(bridge_fr_notice(&r, t, sizeof t) && !strcmp(t, want403) && strstr(t, why));
        /* 同样的 403 没有说明时仍有提示（通用“被拒绝”），不会空 */
        r.server_message[0] = 0;
        CHECK(bridge_fr_notice(&r, t, sizeof t) && !strcmp(t, TR(contactsErrorRejected)));
    }
    /* 参数不合法：空 id、超长 id 不提交 */
    CHECK(!bridge_friend_delete(b, "", "x") && !bridge_friend_delete(b, NULL, "x"));
    char longid[300];
    memset(longid, 'u', sizeof longid - 1);
    longid[sizeof longid - 1] = 0;
    CHECK(!bridge_user_block(b, longid, true, "x"));
    /* 正在退出：不提交 */
    bridge_set_blocked(b, true);
    CHECK(!bridge_friend_delete(b, "u-lucia-user", "Lucía"));
    bridge_set_blocked(b, false);
    CHECK(fake_core_fr_pending_ops(fk) == 0);
    bridge_destroy(b);
    fake_core_destroy(fk);
    ui_i18n_set_lang(lang0);
}

/* 二维码、举报、WS 新申请、切账号 */
void test_bridge_t040_qr_report_reset(void) {
    ui_lang lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ES);
    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); ui_i18n_set_lang(lang0); return; }
    bridge_fr_result r;
    char t[512];
    bridge_my_qr_load(b);
    step(b);
    const vm_my_qr *q = bridge_my_qr(b);
    CHECK(q->state == VM_LOAD_READY && q->content && q->url);
    char first[256];
    snprintf(first, sizeof first, "%s", q->content ? q->content : "");
    CHECK(bridge_my_qr_reset(b));
    CHECK(bridge_my_qr_busy(b) && !bridge_my_qr_reset(b));
    step(b);
    CHECK(take(b, BFR_OP_QR_RESET, &r) == 1 && r.status == BRIDGE_RES_OK);
    q = bridge_my_qr(b);
    CHECK(q->content && strcmp(q->content, first) != 0);
    /* 举报：截图上限 4（同核心 FR_REPORT_SHOTS_MAX 与 iOS），超过不提交（不静默截断）；在途时不重复 */
    CHECK(BRIDGE_REPORT_SHOTS_MAX == 4);
    const char *shots[5] = { "/a/1.png", "/a/2.png", "/a/3.png", "/a/4.png", "/a/5.png" };
    CHECK(!bridge_report_user(b, "u-ana-user", "u-ana", "fraud", "x", shots, 5, false, "Ana"));
    CHECK(fake_core_fr_last_report(fk)->calls == 0);
    CHECK(bridge_report_user(b, "u-ana-user", "u-ana", "fraud", "Me pidió dinero", shots, 4, true, "Ana"));
    CHECK(bridge_report_busy(b));
    CHECK(!bridge_report_user(b, "u-ana-user", "u-ana", "fraud", "otra vez", shots, 1, true, "Ana"));
    step(b);
    CHECK(take(b, BFR_OP_REPORT, &r) == 1 && r.status == BRIDGE_RES_OK && !strcmp(r.key, "u-ana-user"));
    CHECK(bridge_fr_notice(&r, t, sizeof t) && !strcmp(t, TR(reportSubmitted)));
    const fake_fr_report *rp = fake_core_fr_last_report(fk);
    CHECK(rp->calls == 1 && rp->nshots == 4 && rp->recent && !strcmp(rp->room, "u-ana") && !strcmp(rp->reason, "fraud"));
    /* 举报截图上传失败：提示上传失败，不按不确定刷新 */
    fake_core_fr_fail(fk, 1, CC_FAIL_TIMEOUT, 0, 0, NULL, "upload");
    CHECK(bridge_report_user(b, "u-ana-user", NULL, "other", "x", shots, 1, false, "Ana"));
    step(b);
    CHECK(take(b, BFR_OP_REPORT, &r) == 1 && r.status == BRIDGE_RES_FAILED && !r.uncertain && !strcmp(r.stage, "upload"));
    CHECK(bridge_fr_notice(&r, t, sizeof t) && !strcmp(t, TR(reportUploadFailed)));
    /* WS 新申请 */
    CHECK(fake_core_fr_incoming(fk, "fr-in-9", "u-gabriel", "Hola"));
    step(b);
    CHECK(bridge_friend_requests_pending(b) == 3);
    CHECK(bridge_friend_requests(b)->nin == 3);   /* 视图跟着 CC_EV_FRIEND_REQUESTS 重建 */
    /* 切账号：在途的结果不带到下一个账号；视图清空 */
    CHECK(bridge_friend_delete(b, "u-ana-user", "Ana"));
    bridge_account_reset(b);
    CHECK(bridge_friends(b)->count == 0 && bridge_friends(b)->state == VM_LOAD_NONE);
    CHECK(!bridge_friend_busy(b, "u-ana-user"));
    step(b);
    CHECK(take(b, BFR_OP_DELETE, NULL) == 0);
    bridge_friends_ensure(b);
    step(b);
    CHECK(bridge_friends(b)->state == VM_LOAD_READY);
    /* 加载失败（核心还没有缓存：新的假核心）：FAILED，重试成功 */
    bridge_destroy(b);
    fake_core_destroy(fk);
    fk = load_t040();
    if (!fk) { CHECK(fk != NULL); ui_i18n_set_lang(lang0); return; }
    fake_core_source(fk, &src);
    b = bridge_create(&src);
    bridge_sync(b, T);
    fake_core_fr_fail_loads(fk, 2, CC_FAIL_OFFLINE, 0);
    bridge_friends_ensure(b);
    CHECK(bridge_friends(b)->state == VM_LOAD_LOADING);
    step(b);
    CHECK(bridge_friends(b)->state == VM_LOAD_FAILED && bridge_friend_requests(b)->state == VM_LOAD_FAILED);
    CHECK(bridge_friend_requests_pending(b) == 0);   /* 不知道时不显示角标 */
    bridge_friends_reload(b);
    step(b);
    CHECK(bridge_friends(b)->state == VM_LOAD_READY);
    /* 已有数据时重取失败：数据留着（不回到失败页） */
    fake_core_fr_fail_loads(fk, 1, CC_FAIL_OFFLINE, 0);
    bridge_friends_reload(b);
    CHECK(bridge_friends(b)->state == VM_LOAD_READY);
    step(b);
    CHECK(bridge_friends(b)->count > 0);
    bridge_destroy(b);
    fake_core_destroy(fk);
    ui_i18n_set_lang(lang0);
}

/* 加载在途时不重复发；私聊 DONE 没有 room_id 按失败（合同要求） */
static cc_req stub_chat(void *core, const char *uid) { (void)core; (void)uid; return 987654; }
void test_bridge_t040_guards(void) {
    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); return; }
    int n0 = fake_core_fr_calls(fk, "friends_load");
    bridge_friends_reload(b);
    bridge_friends_reload(b);
    bridge_friends_reload(b);
    step(b);
    CHECK(fake_core_fr_calls(fk, "friends_load") == n0 + 1);
    bridge_destroy(b);
    bridge_friend_ops ops = *src.friends;
    ops.friend_chat = stub_chat;
    src.friends = &ops;
    b = bridge_create(&src);
    bridge_sync(b, T);
    CHECK(bridge_friend_chat(b, "u-ana-user"));
    cc_event ev;
    memset(&ev, 0, sizeof ev);
    ev.kind = CC_EV_DONE;
    ev.req = 987654;
    ev.payload_json = "{\"room_type\":\"private\"}";
    bridge_on_event(b, &ev);
    bridge_fr_result r;
    CHECK(take(b, BFR_OP_CHAT, &r) == 1 && r.status == BRIDGE_RES_FAILED && r.fail == CC_FAIL_DECODING && !r.room[0]);
    bridge_destroy(b);
    fake_core_destroy(fk);
}

/* 没有好友能力的来源（demo.json 没有 "friends"）：全部安静失败 */
void test_bridge_t040_unsupported(void) {
    char path[2048], err[256];
    chatly_fixture_path("demo.json", path, sizeof path);
    fake_core *fk = fake_core_load(path, err, sizeof err);
    if (!fk) { CHECK(fk != NULL); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    CHECK(src.friends == NULL);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    bridge_friends_ensure(b);
    CHECK(!bridge_friends_supported(b));
    CHECK(!bridge_friend_request(b, "u", NULL, "x") && !bridge_user_search(b, "x") && !bridge_my_qr_reset(b));
    CHECK(bridge_friend_requests_pending(b) <= 0 && bridge_friends(b)->count == 0);
    bridge_destroy(b);
    fake_core_destroy(fk);
}

/* 独立复核修复（M4、L2、L7、L4、QR 重置提示）与假核心对齐真实核心的入参规则 */
void test_bridge_t040_review(void) {
    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); return; }
    const bridge_friend_ops *o = src.friends;
    bridge_fr_result r;
    char t[400];
    take(b, 0, NULL);
    /* L2：truncated 从缓存 JSON 读（加载 DONE 之外，WS 推来的 CC_EV_FRIENDS 也算）；申请列表同样带出 */
    CHECK(!bridge_friends(b)->truncated && !bridge_friend_requests(b)->truncated);
    fake_core_fr_set_truncated(fk, 'f', true);
    cc_event ev;
    memset(&ev, 0, sizeof ev);
    ev.kind = CC_EV_FRIENDS;
    ev.payload_json = "{\"count\":6,\"source\":\"server\",\"truncated\":true}";
    bridge_on_event(b, &ev);
    bridge_sync(b, T += 0.01);
    CHECK(bridge_friends(b)->truncated);
    fake_core_fr_set_truncated(fk, 'r', true);
    bridge_friend_requests_reload(b);
    step(b);
    CHECK(bridge_friend_requests(b)->truncated);
    /* L7：加载成功但读不出缓存 → 失败态（可重试），不一直转圈；已有数据时保留 */
    bridge_blocked_reload(b);
    fake_core_fr_fail_gets(fk, 1);
    step(b);
    CHECK(bridge_blocked_users(b)->state == VM_LOAD_FAILED && bridge_user_blocked(b, "u-promo") == -1);
    bridge_blocked_reload(b);
    step(b);
    CHECK(bridge_blocked_users(b)->state == VM_LOAD_READY && bridge_user_blocked(b, "u-promo") == 1);
    fake_core_fr_fail_gets(fk, 1);
    bridge_friends_reload(b);
    step(b);
    CHECK(bridge_friends(b)->state == VM_LOAD_READY && bridge_friends(b)->count == 6);
    /* QR 重置成功有提示 */
    bridge_my_qr_load(b);
    step(b);
    CHECK(bridge_my_qr_reset(b));
    step(b);
    CHECK(take(b, BFR_OP_QR_RESET, &r) == 1 && r.status == BRIDGE_RES_OK);
    CHECK(bridge_fr_notice(&r, t, sizeof t) && !strcmp(t, TR(v4GrpResetDone)));
    /* M4：举报失败带 server_message → 照原话显示；截图阶段失败没有原话仍是上传失败 */
    fake_core_fr_fail(fk, 1, CC_FAIL_UNKNOWN, 400, 40001, "请至少附一张截图", NULL);
    CHECK(bridge_report_user(b, "u-ana-user", NULL, "other", "x", NULL, 0, true, "Ana"));
    step(b);
    CHECK(take(b, BFR_OP_REPORT, &r) == 1 && r.status == BRIDGE_RES_FAILED && !strcmp(r.server_message, "请至少附一张截图"));
    char want[300];
    TRF(want, contactsErrorRejectedWithReason, UI_ARG_STR("reason", "请至少附一张截图"));
    CHECK(bridge_fr_notice(&r, t, sizeof t) && !strcmp(t, want));
    r.server_message[0] = 0;
    snprintf(r.stage, sizeof r.stage, "upload");
    CHECK(bridge_fr_notice(&r, t, sizeof t) && !strcmp(t, TR(reportUploadFailed)));
    r.http_status = 429;   /* 限流照旧 */
    snprintf(r.server_message, sizeof r.server_message, "slow down");
    CHECK(bridge_fr_notice(&r, t, sizeof t) && !strcmp(t, TR(contactsErrorRateLimited)));
    /* M2：非图片截图 bridge 不受理（核心整次拒收） */
    const char *mixed[2] = { "/a/1.png", "/a/clip.mp4" };
    CHECK(!bridge_report_user(b, "u-ana-user", NULL, "other", "x", mixed, 2, false, "Ana"));
    CHECK(bridge_report_user(b, "u-ana-user", NULL, "other", "x", mixed, 1, false, "Ana"));
    step(b);
    take(b, 0, NULL);
    /* L4：说明 500 字符（码点）、验证消息 80 字符：超过不受理 */
    static char d[502 * 2 + 1];
    for (int i = 0; i < 501; i++) memcpy(d + i * 2, "ñ", 2);
    d[501 * 2] = 0;
    CHECK(!bridge_report_user(b, "u-ana-user", NULL, "other", d, NULL, 0, true, "Ana"));
    CHECK(bridge_report_user(b, "u-ana-user", NULL, "other", d + 2, NULL, 0, true, "Ana"));
    step(b);
    take(b, 0, NULL);
    char m[82];
    memset(m, 'm', 81);
    m[81] = 0;
    CHECK(!bridge_friend_request(b, "u-gabriel", m, "Gabriel"));
    CHECK(bridge_friend_request(b, "u-gabriel", m + 1, "Gabriel"));
    step(b);
    take(b, 0, NULL);
    /* 假核心入参规则同真实核心 */
    const char *vid[1] = { "/a/clip.MOV" };
    const char *img[1] = { "/a/shot.HEIC" };
    cc_report_in in = { .target_type = CC_REPORT_USER, .target_id = "u-ana-user", .reason = "other", .content = "x",
                        .screenshots = vid, .screenshot_count = 1 };
    CHECK(o->report_submit(src.core, &in) == 0);   /* 扩展名不是图片 */
    in.screenshots = img;
    in.content = " \t ";
    CHECK(o->report_submit(src.core, &in) == 0);   /* 说明去空白后为空 */
    in.content = " ok ";
    CHECK(o->report_submit(src.core, &in) != 0);
    step(b);
    take(b, 0, NULL);
    CHECK(o->remark_set(src.core, "u-miguel-user", "  abcdefghijklmnopqrstuvw xyz  ") != 0);   /* 去空白后 27 个：截到 24 再去尾空白 */
    step(b);
    take(b, 0, NULL);
    const vm_user *mg = bridge_friend_find(b, "u-miguel-user");
    CHECK(mg && mg->remark && !strcmp(mg->remark, "abcdefghijklmnopqrstuvw"));
    CHECK(o->user_search(src.core, "   ", 0) == 0);
    char big[300];
    memset(big, 'k', 257);
    big[257] = 0;
    CHECK(o->user_search(src.core, big, 0) == 0);   /* 超过 256 字节 */
    bridge_destroy(b);
    fake_core_destroy(fk);
    /* L7 只针对加载 DONE 之后：加载中途来的变化事件读不出缓存时仍是加载中（不提前给失败） */
    fk = load_t040();
    if (!fk) { CHECK(fk != NULL); return; }
    fake_core_source(fk, &src);
    b = bridge_create(&src);
    T = 0;
    bridge_sync(b, 0);
    bridge_friend_requests_reload(b);
    CHECK(bridge_friend_requests(b)->state == VM_LOAD_LOADING);
    fake_core_fr_fail_gets(fk, 1);
    CHECK(fake_core_fr_incoming(fk, "fr-in-8", "u-gabriel", "Hola"));
    bridge_sync(b, 0.05);
    bridge_sync(b, 0.06);
    CHECK(bridge_friend_requests(b)->state == VM_LOAD_LOADING);
    step(b);
    CHECK(bridge_friend_requests(b)->state == VM_LOAD_READY);
    bridge_destroy(b);
    fake_core_destroy(fk);
}

static int g_stub_withdraw_enabled = -1;
static int stub_withdraw_enabled(void *c) { (void)c; return g_stub_withdraw_enabled; }

/* 好友申请撤回开关：未拉到通用设置或后台关闭时隐藏按钮并拒绝提交；403 后立即隐藏，设置刷新后恢复 */
void test_bridge_friend_withdraw_policy(void) {
    fake_core *fk = load_t040();
    if (!fk) { CHECK(fk != NULL); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    bridge_friend_ops ops = *src.friends;
    ops.withdraw_enabled = stub_withdraw_enabled;
    src.friends = &ops;
    bridge *b = bridge_create(&src);
    T = 0;
    bridge_sync(b, 0);
    bridge_friend_requests_reload(b);
    step(b);

    /* 未拉到通用设置（-1）：保守隐藏，禁止提交 */
    g_stub_withdraw_enabled = -1;
    CHECK(!bridge_friend_withdraw_enabled(b));
    CHECK(!bridge_friend_withdraw(b, "fr-out-1", "Carlos"));

    /* 后台关闭（0）：隐藏并拒绝提交 */
    g_stub_withdraw_enabled = 0;
    CHECK(!bridge_friend_withdraw_enabled(b));
    CHECK(!bridge_friend_withdraw(b, "fr-out-1", "Carlos"));

    /* 通用设置刷新为允许（1）：恢复展示与提交 */
    g_stub_withdraw_enabled = 1;
    cc_event set_ev;
    memset(&set_ev, 0, sizeof set_ev);
    set_ev.kind = CC_EV_CHAT_SETTINGS;
    bridge_on_event(b, &set_ev);
    CHECK(bridge_friend_withdraw_enabled(b));

    /* 途中后台改为禁止导致 403：立即本地隐藏按钮，不需等待下次刷新 */
    fake_core_fr_fail(fk, 1, CC_FAIL_FORBIDDEN, 403, 0, "当前不允许撤回好友申请", NULL);
    CHECK(bridge_friend_withdraw(b, "fr-out-1", "Carlos"));
    step(b);
    bridge_fr_result r;
    CHECK(take(b, BFR_OP_WITHDRAW, &r) == 1 && r.status == BRIDGE_RES_FAILED && r.http_status == 403);
    CHECK(!bridge_friend_withdraw_enabled(b));
    CHECK(!bridge_friend_withdraw(b, "fr-out-1", "Carlos"));

    /* 再次收到 CC_EV_CHAT_SETTINGS（后台重新允许）：解除本地强制隐藏 */
    g_stub_withdraw_enabled = 1;
    bridge_on_event(b, &set_ev);
    CHECK(bridge_friend_withdraw_enabled(b));

    bridge_destroy(b);
    fake_core_destroy(fk);
}
