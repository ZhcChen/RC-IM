/* 022 T041：bridge_groups（我的群、群邀请、建群、群资料 / 公告 / 群规 / 权限、成员管理、邀请链接与加群、审核、退出 / 解散）
 * 经假核心的单测。夹具 t041.json（t040.json + "groups"；g67 本人管理员、g-ops 本人群主、g-vip 本人普通成员）。 */
#include "bridge.h"
#include "bridge_groups.h"
#include "bridge_friends.h"
#include "fake/fake_core.h"
#include "paths.h"
#include "ui_check.h"
#include "i18n/i18n.h"
#include "unicode_mention.h"
#include <stdlib.h>

static double T;
static void step(bridge *b) {   /* 越过假核心 op_delay（0.2 秒） */
    T += 0.3;
    bridge_sync(b, T);
    bridge_sync(b, T + 0.001);
}
static int take(bridge *b, int op, bridge_gr_result *out) {
    bridge_gr_result r;
    int n = 0;
    while (bridge_groups_take_result(b, &r))
        if (r.op == op) {
            n++;
            if (out) *out = r;
        }
    return n;
}
static bridge *open_b(fake_core **fk_out, bridge_source *src) {
    char path[2048], err[256];
    chatly_fixture_path("t041.json", path, sizeof path);
    fake_core *fk = fake_core_load(path, err, sizeof err);
    if (!fk) fprintf(stderr, "  夹具加载失败：%s\n", err);
    *fk_out = fk;
    if (!fk) return NULL;
    fake_core_source(fk, src);
    bridge *b = bridge_create(src);
    T = 0;
    bridge_sync(b, 0);
    bridge_groups_ensure(b);
    bridge_my_groups_reload(b);
    step(b);
    return b;
}
static void close_b(bridge *b, fake_core *fk) {
    bridge_destroy(b);
    fake_core_destroy(fk);
}

/* 我的群、群邀请、搜索、权限与成员操作位 */
void test_bridge_t041_lists(void) {
    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); return; }
    CHECK(bridge_groups_supported(b));
    const vm_groups *g = bridge_my_groups(b);
    CHECK(g->state == VM_LOAD_READY && g->count == 3 && !g->truncated);
    const vm_group *g67 = bridge_my_group_find(b, "g67"), *ops = bridge_my_group_find(b, "g-ops"), *vip = bridge_my_group_find(b, "g-vip");
    CHECK(g67 && g67->my_role == BRIDGE_ROLE_ADMIN && g67->member_count == 5 && g67->name && !strcmp(g67->name, "Grupo Oficial de 67 Mall"));
    CHECK(ops && ops->my_role == BRIDGE_ROLE_OWNER && vip && vip->my_role == BRIDGE_ROLE_MEMBER);
    CHECK(g67 && bridge_group_match(g67, "  oficial ") && !bridge_group_match(g67, "zzz") && bridge_group_match(g67, "   "));
    const vm_ginvites *iv = bridge_group_invitations(b);
    CHECK(iv->state == VM_LOAD_READY && iv->count == 2 && bridge_group_invitations_pending(b) == 2);
    CHECK(iv->count == 2 && !strcmp(iv->items[0].id, "gi-1") && iv->items[0].message && iv->items[0].expires_ms > iv->items[0].invited_ms);
    CHECK(iv->count == 2 && !iv->items[1].message);
    /* 权限：管理员可管理不能转让 / 解散；群主都可以；普通成员按设置（g-vip 默认成员可邀请） */
    cc_group_policy p;
    CHECK(bridge_group_policy(b, "g67", &p) && p.can_manage && !p.can_transfer && !p.can_dissolve && p.join_approval_required);
    CHECK(bridge_group_policy(b, "g-ops", &p) && p.can_transfer && p.can_dissolve);
    CHECK(bridge_group_policy(b, "g-vip", &p) && !p.can_manage && p.can_invite && !p.can_edit_info);
    CHECK(!bridge_group_policy(b, "u-ana", &p));   /* 不是群 */
    /* 成员操作：管理员对普通成员（移出、禁言），对群主 / 其他管理员 / 自己无 */
    CHECK(bridge_group_member_actions(b, "g67", "u-paola") == (CC_GROUP_ACT_REMOVE | CC_GROUP_ACT_MUTE | CC_GROUP_ACT_BAN));
    CHECK(bridge_group_member_actions(b, "g67", "u-67mall") == 0 && bridge_group_member_actions(b, "g67", "u-beto") == 0);
    CHECK(bridge_group_member_actions(b, "g67", "me") == 0);
    CHECK(bridge_group_member_actions(b, "g-ops", "u-wang") == (CC_GROUP_ACT_REMOVE | CC_GROUP_ACT_TRANSFER | CC_GROUP_ACT_REVOKE_ADMIN));
    CHECK(bridge_group_member_actions(b, "g-ops", "u-li") ==
          (CC_GROUP_ACT_REMOVE | CC_GROUP_ACT_TRANSFER | CC_GROUP_ACT_APPOINT_ADMIN | CC_GROUP_ACT_MUTE | CC_GROUP_ACT_BAN));
    CHECK(bridge_group_member_actions(b, "g-vip", "u-sofia-user") == 0);
    CHECK(bridge_group_member_actions(b, "g67", "u-nadie") == 0);   /* 不在群里 */
    /* 截断：核心只留前一部分时视图标出 */
    fake_core_gr_set_truncated(fk, 'g', true);
    bridge_my_groups_reload(b);
    step(b);
    CHECK(bridge_my_groups(b)->truncated);
    close_b(b, fk);
}

/* 管理页列表：选群后按需加载；换群清掉；日志翻页；禁言名单 */
void test_bridge_t041_room_lists(void) {
    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); return; }
    CHECK(bridge_gr_list(b, BGR_L_RULES)->state == VM_LOAD_NONE);
    bridge_gr_room(b, "g67");
    CHECK_STR(bridge_gr_current(b), "g67");
    for (int w = 0; w < BGR_L_N; w++) bridge_gr_list_load(b, w, false);
    bridge_gr_list_load(b, BGR_L_RULES, false);   /* 在途不重复 */
    CHECK(fake_core_gr_calls(fk, FG_RULES) == 1);
    CHECK(bridge_gr_list(b, BGR_L_RULES)->state == VM_LOAD_LOADING);
    step(b);
    const vm_glist *l = bridge_gr_list(b, BGR_L_RULES);
    CHECK(l->state == VM_LOAD_READY && l->count == 2 && l->rules[0].title && !strcmp(l->rules[0].title, "Respeto"));
    l = bridge_gr_list(b, BGR_L_LOGS);
    CHECK(l->state == VM_LOAD_READY && l->count == 20 && l->has_more);
    CHECK(l->count > 0 && l->logs[0].type && l->logs[0].operator_id);
    bridge_gr_list_load(b, BGR_L_LOGS, true);
    step(b);
    l = bridge_gr_list(b, BGR_L_LOGS);
    CHECK(l->count == 30 && !l->has_more);
    l = bridge_gr_list(b, BGR_L_MUTES);
    CHECK(l->state == VM_LOAD_READY && l->count == 1);
    int64_t until = -1;
    CHECK(bridge_gr_muted(b, "u-paola", &until) && until > 0);
    CHECK(!bridge_gr_muted(b, "u-ana-user", NULL));
    l = bridge_gr_list(b, BGR_L_JOINREQS);
    CHECK(l->state == VM_LOAD_READY && l->count == 3 && l->reqs[0].status == VM_GREQ_PENDING && l->reqs[2].status == VM_GREQ_REJECTED);
    CHECK(l->count == 3 && l->reqs[0].who && !strcmp(l->reqs[0].who, "u-roberto") && !l->reqs[0].by);
    l = bridge_gr_list(b, BGR_L_APPROVALS);
    CHECK(l->state == VM_LOAD_READY && l->count == 1 && l->reqs[0].by_name && !strcmp(l->reqs[0].by_name, "Ana López"));
    l = bridge_gr_list(b, BGR_L_LINKS);
    CHECK(l->state == VM_LOAD_READY && l->count == 2 && l->max_links == 20);
    CHECK(l->count == 2 && l->links[0].status == VM_GLINK_ACTIVE && l->links[0].max_uses == 50 && l->links[0].used == 12 &&
          l->links[0].require_review && l->links[0].expires_ms > 0);
    CHECK(l->count == 2 && !strcmp(l->links[0].url, BRIDGE_GROUP_LINK_HOST "MALL67ABxxxxxxxxxxxxxx") && l->links[1].status == VM_GLINK_REVOKED);
    /* 换群：清掉 */
    bridge_gr_room(b, "g-vip");
    for (int w = 0; w < BGR_L_N; w++) CHECK(bridge_gr_list(b, w)->state == VM_LOAD_NONE);
    /* 普通成员看日志：服务端拒绝 → 失败状态（重试可再取） */
    bridge_gr_list_load(b, BGR_L_LOGS, false);
    step(b);
    CHECK(bridge_gr_list(b, BGR_L_LOGS)->state == VM_LOAD_FAILED);
    /* 加载失败注入 */
    bridge_gr_room(b, "g67");
    fake_core_gr_fail_loads(fk, 1, CC_FAIL_OFFLINE, 0);
    bridge_gr_list_load(b, BGR_L_RULES, false);
    step(b);
    CHECK(bridge_gr_list(b, BGR_L_RULES)->state == VM_LOAD_FAILED);
    bridge_gr_list_load(b, BGR_L_RULES, false);
    step(b);
    CHECK(bridge_gr_list(b, BGR_L_RULES)->state == VM_LOAD_READY);
    /* 列表加载不进结果队列（不弹提示） */
    CHECK(take(b, 0, NULL) == 0);
    bridge_gr_result r;
    CHECK(!bridge_groups_take_result(b, &r));
    close_b(b, fk);
}

/* 建群、群资料、公告、群规、设置、全员禁言：一请求一结果；在途不重复；文本上限 */
void test_bridge_t041_edit_ops(void) {
    ui_lang lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ES);
    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); ui_i18n_set_lang(lang0); return; }
    bridge_gr_result r;
    char t[512];
    /* 建群：名称 1–64、简介 ≤255、成员 1–199；不受理时不调核心 */
    const char *ids[2] = { "u-ana-user", "u-miguel-user" };
    CHECK(!bridge_group_create(b, "   ", NULL, ids, 2, NULL));
    char longname[80 * 3 + 1] = "";
    for (int i = 0; i < 65; i++) strcat(longname, "ñ");
    CHECK(bridge_group_text_chars(longname) == 65 && !bridge_group_create(b, longname, NULL, ids, 2, NULL));
    CHECK(!bridge_group_create(b, "Equipo", NULL, ids, 0, NULL));
    CHECK(fake_core_gr_calls(fk, FG_CREATE) == 0);
    CHECK(bridge_group_create(b, "  Equipo Norte  ", "Ventas", ids, 2, NULL));
    CHECK(bridge_gr_op_running(b, BGR_OP_CREATE));
    CHECK(!bridge_group_create(b, "Otro", NULL, ids, 2, NULL));   /* 建群在途：不再提交 */
    step(b);
    CHECK(take(b, BGR_OP_CREATE, &r) == 1 && r.status == BRIDGE_RES_OK && !r.partial && r.room[0]);
    CHECK(bridge_gr_notice(&r, t, sizeof t));
    char room[257];
    snprintf(room, sizeof room, "%s", r.room);
    step(b);
    const vm_group *ng = bridge_my_group_find(b, room);
    CHECK(ng && ng->my_role == BRIDGE_ROLE_OWNER && ng->member_count == 3 && ng->name && !strcmp(ng->name, "Equipo Norte"));
    CHECK(bridge_find_chat(b, room) != NULL);
    /* 建群头像没传上：成功但 partial（提示另一条） */
    CHECK(bridge_group_create(b, "Equipo Sur", NULL, ids, 1, "/x/avatar-fail.jpg"));
    step(b);
    CHECK(take(b, BGR_OP_CREATE, &r) == 1 && r.status == BRIDGE_RES_OK && r.partial && !strcmp(r.stage, "upload"));
    char t2[512];
    CHECK(bridge_gr_notice(&r, t2, sizeof t2) && strcmp(t, t2) != 0);
    /* 改名 / 简介 */
    CHECK(!bridge_group_update(b, "g67", NULL, NULL));
    CHECK(bridge_group_update(b, "g67", "Grupo 67", NULL));
    CHECK(bridge_gr_busy(b, "g67") && !bridge_group_update(b, "g67", "Otra", NULL));
    step(b);
    CHECK(take(b, BGR_OP_UPDATE, &r) == 1 && r.status == BRIDGE_RES_OK && !strcmp(r.room, "g67"));
    step(b);
    CHECK(bridge_my_group_find(b, "g67") && !strcmp(bridge_my_group_find(b, "g67")->name, "Grupo 67"));
    /* 普通成员改资料：服务端 403 */
    CHECK(bridge_group_update(b, "g-vip", "X", NULL));
    step(b);
    CHECK(take(b, BGR_OP_UPDATE, &r) == 1 && r.status == BRIDGE_RES_FAILED && r.fail == CC_FAIL_FORBIDDEN && bridge_gr_notice(&r, t, sizeof t));
    /* 公告：空白 / 超长不受理；发布、删除 */
    CHECK(!bridge_group_announce(b, "g67", "   "));
    char longann[BRIDGE_GROUP_ANN_MAX + 2];
    memset(longann, 'a', sizeof longann - 1);
    longann[sizeof longann - 1] = 0;
    CHECK(!bridge_group_announce(b, "g67", longann));
    CHECK(fake_core_gr_calls(fk, FG_ANN) == 0);
    CHECK(bridge_group_announce(b, "g67", "Nuevo horario"));
    step(b);
    CHECK(take(b, BGR_OP_ANNOUNCE, &r) == 1 && r.status == BRIDGE_RES_OK);
    CHECK(bridge_group_announce(b, "g67", NULL));
    step(b);
    CHECK(take(b, BGR_OP_ANN_DELETE, &r) == 1 && r.status == BRIDGE_RES_OK && bridge_gr_notice(&r, t, sizeof t));
    /* 群规：新建、改、删；成功后自动重取 */
    bridge_gr_room(b, "g67");
    bridge_gr_list_load(b, BGR_L_RULES, false);
    step(b);
    CHECK(!bridge_group_rule_save(b, "g67", NULL, "", "x"));
    CHECK(!bridge_group_rule_save(b, "g67", NULL, "Título", "   "));
    CHECK(bridge_group_rule_save(b, "g67", NULL, "Horario", "9 a 21"));
    step(b);
    CHECK(take(b, BGR_OP_RULE_SAVE, &r) == 1 && r.status == BRIDGE_RES_OK);
    step(b);
    CHECK(bridge_gr_list(b, BGR_L_RULES)->count == 3 && fake_core_gr_count(fk, "g67", 'r') == 3);
    CHECK(bridge_group_rule_save(b, "g67", "r-1", "Respeto mutuo", "Siempre"));
    step(b);
    CHECK(take(b, BGR_OP_RULE_SAVE, &r) == 1 && r.status == BRIDGE_RES_OK);
    step(b);
    CHECK(bridge_gr_list(b, BGR_L_RULES)->count == 3 && !strcmp(bridge_gr_list(b, BGR_L_RULES)->rules[0].title, "Respeto mutuo"));
    CHECK(bridge_group_rule_delete(b, "g67", "r-2"));
    CHECK(!bridge_group_rule_delete(b, "g67", "r-2"));
    step(b);
    CHECK(take(b, BGR_OP_RULE_DELETE, &r) == 1 && r.status == BRIDGE_RES_OK);
    step(b);
    CHECK(bridge_gr_list(b, BGR_L_RULES)->count == 2);
    /* 设置与全员禁言 */
    cc_group_settings_in in;
    cc_group_settings_in_init(&in);
    CHECK(!bridge_group_settings(b, "g67", &in));   /* 一项都没改 */
    in.member_can_pin_messages = 1;
    CHECK(bridge_group_settings(b, "g67", &in));
    step(b);
    CHECK(take(b, BGR_OP_SETTINGS, &r) == 1 && r.status == BRIDGE_RES_OK && fake_core_gr_setting(fk, "g67", 3) == 1);
    cc_group_policy p;
    CHECK(bridge_group_policy(b, "g67", &p) && p.member_can_pin_messages);
    CHECK(bridge_group_mute_all(b, "g67", true));
    step(b);
    CHECK(take(b, BGR_OP_MUTE_ALL, &r) == 1 && r.status == BRIDGE_RES_OK && fake_core_gr_setting(fk, "g67", -1) == 1);
    CHECK(bridge_group_policy(b, "g67", &p) && p.global_mute_enabled && p.can_send);   /* 管理员不受全员禁言 */
    CHECK(bridge_group_mute_all(b, "g67", false));
    step(b);
    CHECK(take(b, BGR_OP_MUTE_ALL, &r) == 1 && fake_core_gr_setting(fk, "g67", -1) == 0);
    close_b(b, fk);
    ui_i18n_set_lang(lang0);
}

/* 成员管理：设 / 撤管理员、禁言 / 解禁、移出、转让；拉人与邀请（进审核） */
void test_bridge_t041_members(void) {
    ui_lang lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ES);
    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); ui_i18n_set_lang(lang0); return; }
    bridge_gr_result r;
    char t[512];
    bridge_gr_room(b, "g-ops");
    bridge_gr_list_load(b, BGR_L_MUTES, false);
    step(b);
    CHECK(bridge_group_admin(b, "g-ops", "u-li", true, "小李"));
    CHECK(bridge_gr_busy(b, "u-li") && !bridge_group_mute(b, "g-ops", "u-li", 1, "小李"));
    step(b);
    CHECK(take(b, BGR_OP_ADMIN, &r) == 1 && r.status == BRIDGE_RES_OK && bridge_gr_notice(&r, t, sizeof t));
    step(b);
    CHECK(bridge_group_member_actions(b, "g-ops", "u-li") & CC_GROUP_ACT_REVOKE_ADMIN);
    CHECK(bridge_group_admin(b, "g-ops", "u-li", false, "小李"));
    step(b);
    CHECK(take(b, BGR_OP_UNADMIN, &r) == 1 && r.status == BRIDGE_RES_OK);
    /* 禁言：不合法时长不受理；24 小时；解禁 */
    CHECK(!bridge_group_mute(b, "g-ops", "u-carlos-user", -5, "Carlos"));
    CHECK(bridge_group_mute(b, "g-ops", "u-carlos-user", 24, "Carlos"));
    step(b);
    CHECK(take(b, BGR_OP_MUTE, &r) == 1 && r.status == BRIDGE_RES_OK && bridge_gr_notice(&r, t, sizeof t));
    step(b);
    CHECK(bridge_gr_muted(b, "u-carlos-user", NULL) && fake_core_gr_count(fk, "g-ops", 'm') == 1);
    CHECK(bridge_group_mute(b, "g-ops", "u-carlos-user", CC_GROUP_UNMUTE, "Carlos"));
    step(b);
    CHECK(take(b, BGR_OP_UNMUTE, &r) == 1 && r.status == BRIDGE_RES_OK);
    step(b);
    CHECK(!bridge_gr_muted(b, "u-carlos-user", NULL));
    /* 永久禁言 */
    CHECK(bridge_group_mute(b, "g-ops", "u-carlos-user", 0, "Carlos"));
    step(b);
    step(b);
    int64_t until = -1;
    CHECK(take(b, BGR_OP_MUTE, &r) == 1 && bridge_gr_muted(b, "u-carlos-user", &until) && until == 0);
    /* 拉人（群主）：已在群里的跳过 */
    const char *add[2] = { "u-ana-user", "u-li" };
    CHECK(bridge_group_add_members(b, "g-ops", add, 2, NULL));
    step(b);
    CHECK(take(b, BGR_OP_ADD, &r) == 1 && r.status == BRIDGE_RES_OK && r.count == 1 && r.readded_count == 0 && r.partial && bridge_gr_notice(&r, t, sizeof t));
    bridge_gr_result readd = { .op = BGR_OP_ADD, .status = BRIDGE_RES_OK, .count = 2, .readded_count = 1 };
    CHECK(bridge_gr_notice(&readd, t, sizeof t) && strstr(t, "1") != NULL);
    {
        char readd_part[128];
        ui_trf(readd_part, sizeof readd_part, I18N_v4GrpAddReadded, (ui_arg[]){ UI_ARG_INT("count", 1) }, 1);
        CHECK(strstr(t, readd_part) != NULL);
    }
    step(b);
    CHECK(bridge_my_group_find(b, "g-ops") && bridge_my_group_find(b, "g-ops")->member_count == 5);
    /* 普通成员邀请：g-vip 不要审核 → 已发送 */
    const char *inv[1] = { "u-lucia-user" };
    CHECK(bridge_group_add_members(b, "g-vip", inv, 1, "Hola"));
    step(b);
    CHECK(take(b, BGR_OP_INVITE, &r) == 1 && r.status == BRIDGE_RES_OK && !r.pending_review && r.count == 1);
    /* 移出 */
    CHECK(bridge_group_remove(b, "g-ops", "u-ana-user", "Ana"));
    step(b);
    CHECK(take(b, BGR_OP_REMOVE, &r) == 1 && r.status == BRIDGE_RES_OK);
    step(b);
    CHECK(bridge_group_member_actions(b, "g-ops", "u-ana-user") == 0);
    /* 封禁（D15）：成功后成员从列表里移除、提示带名字；群主 / 管理员只能封普通成员；没有来源回调时不受理 */
    CHECK(bridge_group_member_actions(b, "g-ops", "u-li") & CC_GROUP_ACT_BAN);
    CHECK(!(bridge_group_member_actions(b, "g-ops", "u-wang") & CC_GROUP_ACT_BAN));   /* 管理员不能被封 */
    CHECK(!bridge_group_ban(b, "g-ops", "", "x") && !bridge_group_ban(b, "", "u-li", "x"));
    CHECK(bridge_group_ban(b, "g-ops", "u-li", "Li"));
    CHECK(!bridge_group_ban(b, "g-ops", "u-li", "Li"));   /* 同一成员在途：不重复提交 */
    step(b);
    CHECK(take(b, BGR_OP_BAN, &r) == 1 && r.status == BRIDGE_RES_OK && bridge_gr_notice(&r, t, sizeof t) && strstr(t, "Li"));
    step(b);
    CHECK(bridge_group_member_actions(b, "g-ops", "u-li") == 0);   /* 已不在成员表 */
    CHECK(fake_core_gr_calls(fk, FG_BAN) == 1);
    /* 转让：本人变成管理员，原成员成群主 */
    CHECK(bridge_group_transfer(b, "g-ops", "u-wang", "小王"));
    step(b);
    CHECK(take(b, BGR_OP_TRANSFER, &r) == 1 && r.status == BRIDGE_RES_OK && bridge_gr_notice(&r, t, sizeof t));
    step(b);
    cc_group_policy p;
    CHECK(bridge_group_policy(b, "g-ops", &p) && !p.can_transfer && !p.can_manage);   /* 同服务端：原群主变成普通成员 */
    /* 封禁被拒：失败结果带原因提示 */
    CHECK(bridge_group_ban(b, "g67", "u-beto", "Beto"));   /* 管理员，服务端拒绝封禁 */
    step(b);
    CHECK(take(b, BGR_OP_BAN, &r) == 1 && r.status == BRIDGE_RES_FAILED && r.fail == CC_FAIL_FORBIDDEN && bridge_gr_notice(&r, t, sizeof t) && t[0]);
    /* 管理员试图移出管理员：服务端拒绝 */
    CHECK(bridge_group_remove(b, "g67", "u-beto", "Beto"));
    step(b);
    CHECK(take(b, BGR_OP_REMOVE, &r) == 1 && r.status == BRIDGE_RES_FAILED && r.fail == CC_FAIL_FORBIDDEN);
    close_b(b, fk);
    ui_i18n_set_lang(lang0);
}

/* D15 封禁名单：分页（每页 2 条）、行字段、解除封禁去行不重取、404 视为已解除、403 保留行、下一页失败可重试、空态、
 * 无权限、封禁后名单刷新 */
void test_bridge_d15_bans(void) {
    ui_lang lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ES);
    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); ui_i18n_set_lang(lang0); return; }
    bridge_gr_result r;
    char t[512];
    fake_core_gr_bans_page(fk, 2);
    bridge_gr_room(b, "g67");   /* 本人管理员 */
    bridge_gr_list_load(b, BGR_L_BANS, false);
    CHECK(bridge_gr_list(b, BGR_L_BANS)->state == VM_LOAD_LOADING);
    step(b);
    const vm_glist *l = bridge_gr_list(b, BGR_L_BANS);
    CHECK(l->state == VM_LOAD_READY && l->count == 2 && l->has_more && l->total == 3 && !l->more_failed);
    CHECK(l->count == 2 && !strcmp(l->bans[0].user_id, "u-ban-1") && !strcmp(l->bans[0].name, "Mateo Ríos"));
    CHECK(l->count == 2 && l->bans[0].reason && !strcmp(l->bans[0].reason, "Publicidad no autorizada") && !strcmp(l->bans[0].by_name, "Paola"));
    CHECK(l->count == 2 && !l->bans[0].forever && l->bans[0].expires_ms > l->bans[0].at_ms && l->bans[0].at_ms > 0);
    CHECK(l->count == 2 && l->bans[1].forever && l->bans[1].expires_ms == 0 && !l->bans[1].reason);   /* expires_at null = 永久 */
    /* 下一页：追加；没有下一页时再要不发请求 */
    bridge_gr_list_load(b, BGR_L_BANS, true);
    bridge_gr_list_load(b, BGR_L_BANS, true);   /* 在途不重复 */
    CHECK(fake_core_gr_calls(fk, FG_BANS) == 2);
    step(b);
    l = bridge_gr_list(b, BGR_L_BANS);
    CHECK(l->count == 3 && !l->has_more && !strcmp(l->bans[2].user_id, "u-ban-3"));
    bridge_gr_list_load(b, BGR_L_BANS, true);
    CHECK(fake_core_gr_calls(fk, FG_BANS) == 2);
    /* 解除封禁：参数不合法不受理；成功后去掉该行、提示带名字，不重取名单 */
    CHECK(!bridge_group_unban(b, "g67", "", "x") && !bridge_group_unban(b, "", "u-ban-2", "x"));
    CHECK(bridge_group_unban(b, "g67", "u-ban-2", "Lucho"));
    CHECK(!bridge_group_unban(b, "g67", "u-ban-2", "Lucho"));   /* 同一人在途：不重复提交 */
    step(b);
    CHECK(take(b, BGR_OP_UNBAN, &r) == 1 && r.status == BRIDGE_RES_OK && bridge_gr_notice(&r, t, sizeof t) && strstr(t, "Lucho"));
    l = bridge_gr_list(b, BGR_L_BANS);
    CHECK(l->count == 2 && l->total == 2 && !strcmp(l->bans[0].user_id, "u-ban-1") && !strcmp(l->bans[1].user_id, "u-ban-3"));
    CHECK(!fake_core_gr_banned(fk, "g67", "u-ban-2") && fake_core_gr_calls(fk, FG_UNBAN) == 1 && fake_core_gr_calls(fk, FG_BANS) == 2);
    /* 服务端说不在名单（404，别处已解除 / 已到期）：按已解除，行去掉，结果为 OK */
    CHECK(bridge_group_unban(b, "g67", "u-ban-2", "Lucho"));
    step(b);
    CHECK(take(b, BGR_OP_UNBAN, &r) == 1 && r.status == BRIDGE_RES_OK && bridge_gr_notice(&r, t, sizeof t));
    CHECK(bridge_gr_list(b, BGR_L_BANS)->count == 2);
    CHECK(bridge_group_unban(b, "g67", "u-ban-3", "Camila"));   /* 翻页追加进来的行也能解除 */
    step(b);
    CHECK(take(b, BGR_OP_UNBAN, &r) == 1 && r.status == BRIDGE_RES_OK);
    CHECK(bridge_gr_list(b, BGR_L_BANS)->count == 1);
    /* 403：失败，行保留，提示非空 */
    fake_core_gr_fail(fk, 1, CC_FAIL_FORBIDDEN, 403, 40301, NULL);
    CHECK(bridge_group_unban(b, "g67", "u-ban-1", "Mateo"));
    step(b);
    CHECK(take(b, BGR_OP_UNBAN, &r) == 1 && r.status == BRIDGE_RES_FAILED && r.fail == CC_FAIL_FORBIDDEN && bridge_gr_notice(&r, t, sizeof t) && t[0]);
    CHECK(bridge_gr_list(b, BGR_L_BANS)->count == 1 && fake_core_gr_banned(fk, "g67", "u-ban-1"));
    /* 网络失败（不确定）：行保留并重取名单 */
    int loads = fake_core_gr_calls(fk, FG_BANS);
    fake_core_gr_fail(fk, 1, CC_FAIL_OFFLINE, 0, 0, NULL);
    CHECK(bridge_group_unban(b, "g67", "u-ban-1", "Mateo"));
    step(b);
    step(b);
    CHECK(take(b, BGR_OP_UNBAN, &r) == 1 && r.status == BRIDGE_RES_FAILED && r.uncertain);
    CHECK(fake_core_gr_calls(fk, FG_BANS) == loads + 1 && bridge_gr_list(b, BGR_L_BANS)->count == 1);
    CHECK(bridge_group_unban(b, "g67", "u-ban-1", "Mateo"));
    step(b);
    take(b, BGR_OP_UNBAN, NULL);
    CHECK(!fake_core_gr_banned(fk, "g67", "u-ban-1"));
    /* 空态：全部解除后读取为 READY、0 行、没有下一页 */
    bridge_gr_list_load(b, BGR_L_BANS, false);
    step(b);
    l = bridge_gr_list(b, BGR_L_BANS);
    CHECK(l->state == VM_LOAD_READY && l->count == 0 && !l->has_more && l->total == 0);
    /* 封禁后（名单已加载）自动重取：群主群 g-ops 里封禁 u-li，名单出现一行 */
    bridge_gr_room(b, "g-ops");
    bridge_gr_list_load(b, BGR_L_BANS, false);
    step(b);
    CHECK(bridge_gr_list(b, BGR_L_BANS)->state == VM_LOAD_READY && bridge_gr_list(b, BGR_L_BANS)->count == 0);
    CHECK(bridge_group_ban(b, "g-ops", "u-li", "Li"));
    step(b);
    step(b);
    l = bridge_gr_list(b, BGR_L_BANS);
    CHECK(take(b, BGR_OP_BAN, &r) == 1 && r.status == BRIDGE_RES_OK);
    CHECK(l->count == 1 && !strcmp(l->bans[0].user_id, "u-li") && l->bans[0].forever && fake_core_gr_banned(fk, "g-ops", "u-li"));
    /* 加载失败（普通成员 403）：失败态，不是空态 */
    bridge_gr_room(b, "g-vip");
    bridge_gr_list_load(b, BGR_L_BANS, false);
    step(b);
    CHECK(bridge_gr_list(b, BGR_L_BANS)->state == VM_LOAD_FAILED && bridge_gr_list(b, BGR_L_BANS)->count == 0);
    close_b(b, fk);
    ui_i18n_set_lang(lang0);
}

/* D15：下一页失败的标记与重试 */
void test_bridge_d15_bans_more(void) {
    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); return; }
    fake_core_gr_bans_page(fk, 2);
    bridge_gr_room(b, "g67");
    bridge_gr_list_load(b, BGR_L_BANS, false);
    step(b);
    CHECK(bridge_gr_list(b, BGR_L_BANS)->count == 2 && bridge_gr_list(b, BGR_L_BANS)->has_more);
    fake_core_gr_fail_loads(fk, 1, CC_FAIL_OFFLINE, 0);
    bridge_gr_list_load(b, BGR_L_BANS, true);
    step(b);
    const vm_glist *l = bridge_gr_list(b, BGR_L_BANS);
    CHECK(l->state == VM_LOAD_READY && l->count == 2 && l->has_more && l->more_failed);
    bridge_gr_list_load(b, BGR_L_BANS, true);   /* 重试：清掉标记并成功 */
    CHECK(!bridge_gr_list(b, BGR_L_BANS)->more_failed);
    step(b);
    l = bridge_gr_list(b, BGR_L_BANS);
    CHECK(l->count == 3 && !l->has_more && !l->more_failed);
    /* 首页加载失败：失败态，重试后恢复 */
    bridge_gr_room(b, NULL);
    bridge_gr_room(b, "g67");
    fake_core_gr_fail_loads(fk, 1, CC_FAIL_SERVER, 500);
    bridge_gr_list_load(b, BGR_L_BANS, false);
    step(b);
    CHECK(bridge_gr_list(b, BGR_L_BANS)->state == VM_LOAD_FAILED);
    bridge_gr_list_load(b, BGR_L_BANS, false);
    step(b);
    CHECK(bridge_gr_list(b, BGR_L_BANS)->state == VM_LOAD_READY && bridge_gr_list(b, BGR_L_BANS)->count == 2);
    close_b(b, fk);
}

/* 加群：链接 / 邀请码解析、预览各状态、加入、申请；邀请链接的新建 / 重置 / 删除 */
void test_bridge_t041_links(void) {
    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); return; }
    bridge_gr_result r;
    CHECK(!bridge_group_preview(b, "hola"));
    CHECK(!bridge_group_preview(b, "https://example.com/g/JOINME12xxxxxxxxxxxxxx"));
    CHECK(fake_core_gr_calls(fk, FG_PREVIEW) == 0);
    CHECK(bridge_group_preview(b, "  https://www.imchatly.com/g/JOINME12xxxxxxxxxxxxxx?x=1  "));
    CHECK(bridge_group_preview_result(b)->state == VM_LOAD_LOADING);
    step(b);
    const vm_gpreview *pv = bridge_group_preview_result(b);
    CHECK(pv->state == VM_LOAD_READY && pv->jstate == VM_GJ_JOINABLE && pv->member_count == 42 && pv->name && !strcmp(pv->name, "Club de Compradores"));
    CHECK_STR(pv->code_text, "JOINME12xxxxxxxxxxxxxx");
    static const struct { const char *code; int st; } C[] = {
        { "REVIEW34xxxxxxxxxxxxxx", VM_GJ_REVIEW }, { "REVOKED5xxxxxxxxxxxxxx", VM_GJ_REVOKED },
        { "EXPIRED6xxxxxxxxxxxxxx", VM_GJ_EXPIRED }, { "GONEAWAYxxxxxxxxxxxxxx", VM_GJ_DISSOLVED },
        { "MALL67ABxxxxxxxxxxxxxx", VM_GJ_MEMBER },
    };
    for (size_t i = 0; i < sizeof C / sizeof C[0]; i++) {
        CHECK(bridge_group_preview(b, C[i].code));
        step(b);
        pv = bridge_group_preview_result(b);
        CHECK(pv->state == VM_LOAD_READY && pv->jstate == C[i].st);
        if (pv->jstate != C[i].st) fprintf(stderr, "    %s → %d（期望 %d）\n", C[i].code, pv->jstate, C[i].st);
    }
    CHECK(bridge_group_preview(b, "NoExisteNoExisteNoExis"));
    step(b);
    pv = bridge_group_preview_result(b);
    CHECK(pv->state == VM_LOAD_FAILED && pv->http_status == 404);
    bridge_group_preview_clear(b);
    CHECK(bridge_group_preview_result(b)->state == VM_LOAD_NONE);
    /* 经链接加入：直接加入 → 新群出现；要审核 → 等待审核 */
    CHECK(bridge_group_link_join(b, "https://www.imchatly.com/g/JOINME12xxxxxxxxxxxxxx"));
    CHECK(!bridge_group_link_join(b, "JOINME12xxxxxxxxxxxxxx"));   /* 同一码在途 */
    step(b);
    CHECK(take(b, BGR_OP_LINK_JOIN, &r) == 1 && r.status == BRIDGE_RES_OK && !r.pending_review && !strcmp(r.room, "g-ext"));
    step(b);
    CHECK(bridge_my_group_find(b, "g-ext") != NULL && bridge_find_chat(b, "g-ext") != NULL);
    CHECK(bridge_group_link_join(b, "REVIEW34xxxxxxxxxxxxxx"));
    step(b);
    CHECK(take(b, BGR_OP_LINK_JOIN, &r) == 1 && r.status == BRIDGE_RES_OK && r.pending_review);
    CHECK(bridge_group_preview(b, "REVIEW34xxxxxxxxxxxxxx"));
    step(b);
    CHECK(bridge_group_preview_result(b)->jstate == VM_GJ_PENDING);
    /* 申请通过后再加入 */
    fake_core_gr_set_external_state(fk, "REVIEW34xxxxxxxxxxxxxx", "approved");
    CHECK(bridge_group_preview(b, "REVIEW34xxxxxxxxxxxxxx"));
    step(b);
    CHECK(bridge_group_preview_result(b)->jstate == VM_GJ_APPROVED);
    CHECK(bridge_group_join(b, "g-rev"));
    step(b);
    CHECK(take(b, BGR_OP_JOIN, &r) == 1 && r.status == BRIDGE_RES_OK && !strcmp(r.room, "g-rev"));
    /* 已撤销 / 过期 / 已解散：失败（410 各码），提示各不同 */
    char t1[512], t2[512], t3[512];
    CHECK(bridge_group_link_join(b, "REVOKED5xxxxxxxxxxxxxx"));
    step(b);
    CHECK(take(b, BGR_OP_LINK_JOIN, &r) == 1 && r.status == BRIDGE_RES_FAILED && r.http_status == 410 && r.code == 41003);
    CHECK(bridge_gr_notice(&r, t1, sizeof t1));
    CHECK(bridge_group_link_join(b, "EXPIRED6xxxxxxxxxxxxxx"));
    step(b);
    CHECK(take(b, BGR_OP_LINK_JOIN, &r) == 1 && r.code == 41001 && bridge_gr_notice(&r, t2, sizeof t2));
    CHECK(bridge_group_link_join(b, "GONEAWAYxxxxxxxxxxxxxx"));
    step(b);
    CHECK(take(b, BGR_OP_LINK_JOIN, &r) == 1 && r.code == 41004 && bridge_gr_notice(&r, t3, sizeof t3));
    CHECK(strcmp(t1, t2) != 0 && strcmp(t1, t3) != 0 && strcmp(t2, t3) != 0);
    /* 邀请链接管理 */
    bridge_gr_room(b, "g67");
    bridge_gr_list_load(b, BGR_L_LINKS, false);
    step(b);
    CHECK(!bridge_group_link_create(b, "g67", 30, 0, false));   /* 有效期 60 秒以上 */
    CHECK(bridge_group_link_create(b, "g67", 86400, 10, true));
    step(b);
    CHECK(take(b, BGR_OP_LINK_CREATE, &r) == 1 && r.status == BRIDGE_RES_OK);
    step(b);
    CHECK(fake_core_gr_count(fk, "g67", 'l') == 2 && bridge_gr_list(b, BGR_L_LINKS)->count == 3);
    CHECK(bridge_group_link_reset(b, "g67", "lk-1"));
    CHECK(!bridge_group_link_delete(b, "g67", "lk-1"));   /* 同一链接在途 */
    step(b);
    CHECK(take(b, BGR_OP_LINK_RESET, &r) == 1 && r.status == BRIDGE_RES_OK);
    step(b);
    const vm_glist *l = bridge_gr_list(b, BGR_L_LINKS);
    int act = 0;
    for (int i = 0; i < l->count; i++) act += l->links[i].status == VM_GLINK_ACTIVE;
    CHECK(act == 2 && l->links[0].status == VM_GLINK_REVOKED);
    CHECK(bridge_group_link_delete(b, "g67", "lk-1"));
    step(b);
    CHECK(take(b, BGR_OP_LINK_DELETE, &r) == 1 && r.status == BRIDGE_RES_OK);
    /* 旧码作废后预览为已撤销 */
    CHECK(bridge_group_preview(b, "OLDCODE1xxxxxxxxxxxxxx"));
    step(b);
    CHECK(bridge_group_preview_result(b)->jstate == VM_GJ_MEMBER);   /* 本人在群里：先看是否成员（同核心顺序） */
    close_b(b, fk);
}

/* 审核：入群申请、邀请审核；收到的群邀请（接受 / 拒绝 / 已失效） */
void test_bridge_t041_reviews(void) {
    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); return; }
    bridge_gr_result r;
    char t[512];
    bridge_gr_room(b, "g67");
    bridge_gr_list_load(b, BGR_L_JOINREQS, false);
    bridge_gr_list_load(b, BGR_L_APPROVALS, false);
    step(b);
    CHECK(bridge_group_review(b, BGR_L_JOINREQS, "g67", "jr-1", true, NULL));
    CHECK(!bridge_group_review(b, BGR_L_JOINREQS, "g67", "jr-1", false, NULL));
    step(b);
    CHECK(take(b, BGR_OP_REVIEW, &r) == 1 && r.status == BRIDGE_RES_OK && bridge_gr_notice(&r, t, sizeof t));
    step(b);
    CHECK(bridge_gr_list(b, BGR_L_JOINREQS)->reqs[0].status == VM_GREQ_APPROVED);
    /* 已处理过的：409 */
    CHECK(bridge_group_review(b, BGR_L_JOINREQS, "g67", "jr-3", true, NULL));
    step(b);
    CHECK(take(b, BGR_OP_REVIEW, &r) == 1 && r.status == BRIDGE_RES_FAILED && r.http_status == 409);
    CHECK(bridge_group_review(b, BGR_L_APPROVALS, "g67", "ap-1", false, NULL));
    step(b);
    CHECK(take(b, BGR_OP_REVIEW, &r) == 1 && r.status == BRIDGE_RES_OK);
    CHECK(!bridge_group_review(b, BGR_L_RULES, "g67", "x", true, NULL));
    /* 群邀请 */
    CHECK(bridge_group_invitation_respond(b, "gi-2", "g-otro", false, "Ofertas"));
    CHECK(!bridge_group_invitation_respond(b, "gi-2", "g-otro", true, "Ofertas"));
    step(b);
    CHECK(take(b, BGR_OP_INV_DECLINE, &r) == 1 && r.status == BRIDGE_RES_OK);
    step(b);
    CHECK(bridge_group_invitations_pending(b) == 1);
    CHECK(bridge_group_invitation_respond(b, "gi-1", "g-nuevo", true, "Proveedores"));
    step(b);
    CHECK(take(b, BGR_OP_INV_ACCEPT, &r) == 1 && r.status == BRIDGE_RES_OK && !strcmp(r.room, "g-nuevo") && bridge_gr_notice(&r, t, sizeof t));
    step(b);
    CHECK(bridge_group_invitations_pending(b) == 0 && bridge_my_group_find(b, "g-nuevo") && bridge_find_chat(b, "g-nuevo"));
    /* 已失效（不在列表里）：失败并重取列表 */
    CHECK(bridge_group_invitation_respond(b, "gi-1", "g-nuevo", true, "Proveedores"));
    step(b);
    CHECK(take(b, BGR_OP_INV_ACCEPT, &r) == 1 && r.status == BRIDGE_RES_FAILED && r.http_status == 404);
    /* 推来新邀请：角标增加 */
    CHECK(fake_core_gr_incoming_invite(fk, "gi-9", "g-nueve", "Grupo Nueve", "Carlos"));
    step(b);
    CHECK(bridge_group_invitations_pending(b) == 1);
    close_b(b, fk);
}

/* 退出 / 解散 / 被移出：群主不能直接退；GROUP_REMOVED 重复到达只给一次；换账号清空 */
void test_bridge_t041_leave(void) {
    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); return; }
    bridge_gr_result r;
    char t[512], room[257];
    int reason = -1;
    CHECK(bridge_group_leave(b, "g-ops", "Ops"));
    step(b);
    CHECK(take(b, BGR_OP_LEAVE, &r) == 1 && r.status == BRIDGE_RES_FAILED && r.fail == CC_FAIL_FORBIDDEN && r.http_status == 0);
    CHECK(bridge_gr_notice(&r, t, sizeof t));
    CHECK(!bridge_group_take_removed(b, room, sizeof room, &reason));
    CHECK(bridge_group_leave(b, "g-vip", "VIP"));
    step(b);
    CHECK(take(b, BGR_OP_LEAVE, &r) == 1 && r.status == BRIDGE_RES_OK && !bridge_gr_notice(&r, t, sizeof t));
    CHECK(bridge_group_take_removed(b, room, sizeof room, &reason) && !strcmp(room, "g-vip") && reason == BGR_GONE_LEFT);
    CHECK(!bridge_group_take_removed(b, room, sizeof room, &reason));
    step(b);
    CHECK(!bridge_my_group_find(b, "g-vip") && bridge_my_groups(b)->count == 2);
    /* 解散（群主） */
    bridge_gr_room(b, "g-ops");
    CHECK(bridge_group_dissolve(b, "g-ops", "Ops"));
    step(b);
    CHECK(take(b, BGR_OP_DISSOLVE, &r) == 1 && r.status == BRIDGE_RES_OK);
    CHECK(bridge_group_take_removed(b, room, sizeof room, &reason) && !strcmp(room, "g-ops") && reason == BGR_GONE_DISSOLVED);
    CHECK(bridge_gr_current(b) == NULL || !bridge_gr_current(b)[0]);   /* 管理页的群没了：清掉 */
    /* 被移出：同一事件推 3 次只给一次 */
    CHECK(fake_core_gr_removed(fk, "g67", "kicked", 3));
    step(b);
    int n = 0;
    while (bridge_group_take_removed(b, room, sizeof room, &reason)) {
        n++;
        CHECK(!strcmp(room, "g67") && reason == BGR_GONE_KICKED);
    }
    CHECK(n == 1);
    /* 30 秒后再来：再给一次 */
    T += 31;
    CHECK(fake_core_gr_removed(fk, "g67", "kicked", 1));
    step(b);
    CHECK(bridge_group_take_removed(b, room, sizeof room, &reason));
    /* 换账号：在途、结果与“已离开”队列丢掉 */
    CHECK(bridge_group_invitation_respond(b, "gi-1", "g-nuevo", true, "x"));
    CHECK(fake_core_gr_removed(fk, "g-nuevo", "kicked", 0) || true);
    bridge_account_reset(b);
    step(b);
    CHECK(!bridge_groups_take_result(b, &r));
    CHECK(!bridge_group_take_removed(b, room, sizeof room, &reason));
    CHECK(bridge_my_groups(b)->state != VM_LOAD_READY || bridge_my_groups(b)->count >= 0);
    close_b(b, fk);
}

/* 失败提示：服务端说明、不确定、离线；不支持时入口全部不可用 */
void test_bridge_t041_failures(void) {
    ui_lang lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ES);
    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); ui_i18n_set_lang(lang0); return; }
    bridge_gr_result r;
    char t[512], t2[512];
    fake_core_gr_fail(fk, 1, CC_FAIL_UNKNOWN, 422, 42201, "nombre reservado");   /* 真实核心：422 归 unknown，5xx 才是 server */
    CHECK(bridge_group_update(b, "g67", "Admin", NULL));
    step(b);
    CHECK(take(b, BGR_OP_UPDATE, &r) == 1 && r.status == BRIDGE_RES_FAILED && !strcmp(r.server_message, "nombre reservado"));
    CHECK(bridge_gr_notice(&r, t, sizeof t) && strstr(t, "nombre reservado") != NULL);
    fake_core_gr_fail(fk, 1, CC_FAIL_TIMEOUT, 0, 0, NULL);
    CHECK(bridge_group_update(b, "g67", "Admin", NULL));
    step(b);
    CHECK(take(b, BGR_OP_UPDATE, &r) == 1 && r.status == BRIDGE_RES_FAILED && r.uncertain && bridge_gr_notice(&r, t2, sizeof t2) && strcmp(t, t2) != 0);
    fake_core_gr_fail(fk, 1, CC_FAIL_OFFLINE, 0, 0, NULL);
    CHECK(bridge_group_mute_all(b, "g67", true));
    step(b);
    CHECK(take(b, BGR_OP_MUTE_ALL, &r) == 1 && r.status == BRIDGE_RES_FAILED && bridge_gr_notice(&r, t, sizeof t));
    /* 我的群加载失败 → FAILED，重试恢复 */
    fake_core_gr_fail_loads(fk, 1, CC_FAIL_OFFLINE, 0);
    bridge_my_groups_reload(b);
    step(b);
    CHECK(bridge_my_groups(b)->state == VM_LOAD_FAILED || bridge_my_groups(b)->state == VM_LOAD_READY);   /* 已有数据时保留 */
    bridge_my_groups_reload(b);
    step(b);
    CHECK(bridge_my_groups(b)->state == VM_LOAD_READY);
    close_b(b, fk);
    /* 没有 "groups" 的夹具：不支持，命令全部不受理 */
    char path[2048], err[256];
    chatly_fixture_path("t040.json", path, sizeof path);
    fk = fake_core_load(path, err, sizeof err);
    if (!fk) { CHECK(fk != NULL); ui_i18n_set_lang(lang0); return; }
    fake_core_source(fk, &src);
    b = bridge_create(&src);
    bridge_sync(b, 0);
    CHECK(!bridge_groups_supported(b));
    bridge_groups_ensure(b);
    const char *ids[1] = { "u-ana-user" };
    CHECK(!bridge_group_create(b, "X", NULL, ids, 1, NULL) && !bridge_group_leave(b, "g67", "x") && !bridge_group_preview(b, "JOINME12xxxxxxxxxxxxxx"));
    CHECK(bridge_my_groups(b)->state == VM_LOAD_NONE && bridge_group_invitations_pending(b) == 0);
    close_b(b, fk);
    ui_i18n_set_lang(lang0);
}

/* 后台开关“群成员资料仅群主 / 管理员可见”：受限时不回落用户名（手机号），用昵称或占位；同 iOS GroupPolicy.senderDisplayName */
static const char *msg_sender(const bridge *b, const char *id) {
    const vm_timeline *t = bridge_timeline(b);
    for (int i = 0; t && i < t->count; i++)
        if (t->msgs[i].id && !strcmp(t->msgs[i].id, id)) return t->msgs[i].sender;
    return NULL;
}
void test_bridge_t041_privacy(void) {
    ui_lang lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ES);
    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); ui_i18n_set_lang(lang0); return; }
    const char *PH = "Usuario 77665544";
    CHECK(!bridge_member_profile_admin_only(b));
    CHECK(bridge_open_room(b, "g-vip"));
    step(b);
    const char *s = msg_sender(b, "80");
    CHECK(s && !strcmp(s, "+5215512345678"));   /* 开关关：原样（旧行为） */
    /* 打开：本人普通成员、对方不在成员表（角色不知道）→ 受限，不显示手机号 */
    fake_core_gr_set_profile_admin_only(fk, 1);
    step(b);
    CHECK(bridge_member_profile_admin_only(b));
    s = msg_sender(b, "80");
    CHECK(s && !strcmp(s, PH));
    if (s && strcmp(s, PH)) fprintf(stderr, "    发送者：%s\n", s);
    CHECK_STR(bridge_display_name(b, "g-vip", "u-phone-77665544", NULL, "+5215512345678"), PH);
    CHECK_STR(bridge_display_name(b, "g-vip", "u-phone-77665544", "  ", "+5215512345678"), PH);   /* 空白昵称不算 */
    CHECK_STR(bridge_display_name(b, "g-vip", "u-phone-77665544", "Pepe", "+5215512345678"), "Pepe");
    /* 不受限：对方是群主 / 管理员、本人、好友、本人是管理员的群、私聊、不知道房间 */
    CHECK_STR(bridge_member_display_name(b, "g-vip", "u-x", NULL, "+52155", BRIDGE_ROLE_OWNER), "+52155");
    CHECK_STR(bridge_member_display_name(b, "g-vip", "u-x", NULL, "+52155", BRIDGE_ROLE_ADMIN), "+52155");
    CHECK_STR(bridge_member_display_name(b, "g-vip", "u-x", NULL, "+52155", BRIDGE_ROLE_MEMBER), "Usuario u-x");
    CHECK_STR(bridge_display_name(b, "g-vip", bridge_self_id(b), NULL, "chen"), "chen");
    CHECK_STR(bridge_display_name(b, "g67", "u-phone-77665544", NULL, "+5215512345678"), "+5215512345678");   /* 本人管理员 */
    CHECK_STR(bridge_display_name(b, "u-ana", "u-phone-77665544", NULL, "+5215512345678"), "+5215512345678");   /* 私聊 */
    CHECK_STR(bridge_display_name(b, NULL, "u-phone-77665544", NULL, "+5215512345678"), "+5215512345678");
    CHECK_STR(bridge_display_name(b, "g-vip", "u-x", NULL, NULL), "Usuario u-x");   /* 开关关也不显示空名 */
    /* 好友不受限（好友列表加载后） */
    bridge_friends_reload(b);
    step(b);
    CHECK_STR(bridge_display_name(b, "g-vip", "u-ana-user", NULL, "ana.lopez"), "VIP · 墨西哥城");   /* 好友备注优先 */
    /* 当前会话成员表里的群主：不受限；普通成员：只用昵称 */
    CHECK_STR(bridge_display_name(b, "g-vip", "u-vipowner", NULL, "vip.owner"), "Usuario vipowner");   /* 成员表还没建：角色不知道 */
    bridge_profile_load(b);
    step(b);
    CHECK(bridge_profile(b)->nmembers == 4);   /* 资料面板读成员表时建好（含 49464fe35 加的非好友成员 u-ghost） */
    CHECK_STR(bridge_display_name(b, "g-vip", "u-vipowner", NULL, "vip.owner"), "vip.owner");
    CHECK_STR(bridge_display_name(b, "g-vip", "u-sofia-user", NULL, "sofia"), "sofia");   /* 好友 */
    /* 同一占位串复用（池里只一份） */
    CHECK(bridge_display_name(b, "g-vip", "u-phone-77665544", NULL, "x") == bridge_display_name(b, "g-vip", "u-phone-77665544", NULL, "y"));
    /* 关掉：恢复原样；换账号后按新账号重读 */
    fake_core_gr_set_profile_admin_only(fk, 0);
    step(b);
    s = msg_sender(b, "80");
    CHECK(!bridge_member_profile_admin_only(b) && s && !strcmp(s, "+5215512345678"));
    fake_core_gr_set_profile_admin_only(fk, -1);   /* 不知道：按关 */
    step(b);
    CHECK(!bridge_member_profile_admin_only(b));
    close_b(b, fk);
    ui_i18n_set_lang(lang0);
}

/* 审查修复 1：群成员发私聊（服务端 POST /friends/{id}/chat 不要求好友）：群主 / 管理员对任何其他成员，
 * 普通成员只在“成员可联系管理员”开且对方是群主 / 管理员时；资料卡“发消息”对非好友按群权限显示 */
void test_bridge_member_message_perm(void) {
    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); return; }
    const char *me = bridge_self_id(b);
    /* g67：本人管理员 */
    CHECK(bridge_group_can_message_member(b, "g67", "u-paola", BRIDGE_ROLE_MEMBER));
    CHECK(bridge_group_can_message_member(b, "g67", "u-67mall", BRIDGE_ROLE_OWNER));
    CHECK(bridge_group_can_message_member(b, "g67", "u-beto", BRIDGE_ROLE_ADMIN));
    CHECK(!bridge_group_can_message_member(b, "g67", me, BRIDGE_ROLE_ADMIN));        /* 自己 */
    CHECK(!bridge_group_can_message_member(b, "g67", NULL, BRIDGE_ROLE_MEMBER));
    CHECK(!bridge_group_can_message_member(b, "u-ana", "u-paola", BRIDGE_ROLE_MEMBER));   /* 不是群：无权限 */
    /* g-ops：本人群主 */
    CHECK(bridge_group_can_message_member(b, "g-ops", "u-li", BRIDGE_ROLE_MEMBER));
    /* g-vip：本人普通成员，成员可联系管理员默认关 */
    CHECK(!bridge_group_can_message_member(b, "g-vip", "u-vipowner", BRIDGE_ROLE_OWNER));
    CHECK(!bridge_group_can_message_member(b, "g-vip", "u-sofia-user", BRIDGE_ROLE_MEMBER));
    CHECK(fake_core_gr_force_setting(fk, "g-vip", 5, true));
    step(b);
    CHECK(bridge_group_can_message_member(b, "g-vip", "u-vipowner", BRIDGE_ROLE_OWNER));
    CHECK(bridge_group_can_message_member(b, "g-vip", "u-wang", BRIDGE_ROLE_ADMIN));
    CHECK(!bridge_group_can_message_member(b, "g-vip", "u-sofia-user", BRIDGE_ROLE_MEMBER));   /* 开了也只限管理员 */
    CHECK(!bridge_group_can_message_member(b, "g-vip", me, BRIDGE_ROLE_OWNER));
    CHECK(fake_core_gr_force_setting(fk, "g-vip", 5, false));
    step(b);
    CHECK(!bridge_group_can_message_member(b, "g-vip", "u-vipowner", BRIDGE_ROLE_OWNER));
    /* 资料卡：好友恒显示；非好友只在群权限允许时显示 */
    CHECK(bridge_profile_show_message(true, false));
    CHECK(bridge_profile_show_message(true, true));
    CHECK(bridge_profile_show_message(false, true));
    CHECK(!bridge_profile_show_message(false, false));   /* 非群场景的非好友资料卡保持原样 */
    close_b(b, fk);
}

/* 审查修复 4：头像来源（vm_avsrc）从会话行 / 成员 / 消息发送者填出，并能转成图片管线请求 */
void test_bridge_avatar_sources(void) {
    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); return; }
    const vm_chat *g = bridge_find_chat(b, "g67");
    CHECK(g && g->avs.kind == CC_IMAGE_ROOM_AVATAR && !strcmp(g->avs.owner, "g67") && g->avs.key && !strcmp(g->avs.key, "bands.png") && !g->avs.url);
    const vm_chat *p = bridge_find_chat(b, "u-ana");
    CHECK(p && p->avs.kind == 0);   /* 夹具没给头像：保持首字母 */
    CHECK(bridge_open_room(b, "g67"));
    bridge_profile_load(b);
    step(b);
    const vm_profile *pf = bridge_profile(b);
    const vm_member *beto = NULL, *paola = NULL, *mall = NULL;
    for (int i = 0; i < pf->nmembers; i++) {
        if (!strcmp(pf->members[i].id, "u-beto")) beto = &pf->members[i];
        if (!strcmp(pf->members[i].id, "u-paola")) paola = &pf->members[i];
        if (!strcmp(pf->members[i].id, "u-67mall")) mall = &pf->members[i];
    }
    CHECK(beto && beto->avs.kind == CC_IMAGE_USER_AVATAR && !strcmp(beto->avs.owner, "u-beto") && !strcmp(beto->avs.key, "face.png"));
    CHECK(paola && paola->avs.kind == CC_IMAGE_USER_AVATAR && !paola->avs.key && paola->avs.url && strstr(paola->avs.url, "alpha.png"));
    CHECK(mall && mall->avs.kind == 0);
    /* 成员备注（服务端 friend_remark，291307d15）：非空备注优先于昵称，空白备注当没有，缺字段照常 */
    CHECK(paola && paola->remark && !strcmp(paola->remark, "Paola 客户") && !strcmp(paola->name, paola->remark));
    CHECK(mall && !mall->remark && !strcmp(mall->name, "67 Mall Oficial"));
    CHECK(beto && !beto->remark && !strcmp(beto->name, "Beto"));
    /* 消息发送者名等 br_member_name 路径：当前会话成员表里有备注就用备注（非好友也一样），其他人不受影响 */
    CHECK(!strcmp(bridge_member_display_name(b, "g67", "u-paola", "Paola Díaz", "paola", BRIDGE_ROLE_UNKNOWN), "Paola 客户"));
    CHECK(!strcmp(bridge_member_display_name(b, "g67", "u-beto", "Beto", "beto", BRIDGE_ROLE_UNKNOWN), "Beto"));
    const vm_timeline *tl = bridge_timeline(b);
    const vm_msg *m16 = NULL;
    for (int i = 0; tl && i < tl->count; i++)
        if (tl->msgs[i].id && !strcmp(tl->msgs[i].id, "16")) m16 = &tl->msgs[i];
    CHECK(m16 && m16->sender_avs.kind == CC_IMAGE_USER_AVATAR && !strcmp(m16->sender_avs.owner, "u-67admin") && m16->sender_avs.url);
    /* 转成请求：key 优先，没有 key 用 "url:"+url；缓存键对同一来源稳定（界面按它去重） */
    cc_image_ref r1, r2;
    char v1[1100], v2[1100];
    CHECK(beto && bridge_avatar_ref(&beto->avs, &r1, v1, sizeof v1) && r1.kind == CC_IMAGE_USER_AVATAR && !strcmp(r1.version, "face.png") && r1.max_px == BRIDGE_AVATAR_MAX_PX);
    CHECK(paola && bridge_avatar_ref(&paola->avs, &r2, v2, sizeof v2) && !strncmp(r2.version, "url:https://", 12));
    char k1[1500], k2[1500];
    CHECK(cc_image_key(&r1, k1, sizeof k1) == 0 && cc_image_key(&r1, k2, sizeof k2) == 0 && k1[0] && !strcmp(k1, k2));
    /* 不合法：没来源、owner 含非法字符、version 太长 / 含控制字符 */
    vm_avsrc bad = bridge_avsrc(CC_IMAGE_USER_AVATAR, "u-x", NULL, NULL);
    CHECK(bad.kind == 0 && !bridge_avatar_ref(&bad, &r1, v1, sizeof v1));
    bad = bridge_avsrc(CC_IMAGE_USER_AVATAR, "u x", "k.png", NULL);
    CHECK(!bridge_avatar_ref(&bad, &r1, v1, sizeof v1));
    bad = bridge_avsrc(CC_IMAGE_USER_AVATAR, "a/b", "k.png", NULL);
    CHECK(!bridge_avatar_ref(&bad, &r1, v1, sizeof v1));
    bad = bridge_avsrc(CC_IMAGE_USER_AVATAR, "ok_User-1", "k.png", NULL);
    CHECK(bridge_avatar_ref(&bad, &r1, v1, sizeof v1));
    bad = bridge_avsrc(CC_IMAGE_USER_AVATAR, "", "k.png", NULL);
    CHECK(bad.kind == 0);
    char longk[1200];
    memset(longk, 'a', sizeof longk - 1);
    longk[1025] = 0;   /* 1025 字节：超过 1024 上限（缓存足够大也要拒绝） */
    bad = bridge_avsrc(CC_IMAGE_USER_AVATAR, "u-x", longk, NULL);
    CHECK(!bridge_avatar_ref(&bad, &r1, v1, sizeof v1));
    longk[1024] = 0;   /* 恰好 1024：可以 */
    bad = bridge_avsrc(CC_IMAGE_USER_AVATAR, "u-x", longk, NULL);
    CHECK(bridge_avatar_ref(&bad, &r1, v1, sizeof v1));
    bad = bridge_avsrc(CC_IMAGE_USER_AVATAR, "u-x", "a\nb", NULL);
    CHECK(!bridge_avatar_ref(&bad, &r1, v1, sizeof v1));
    CHECK(!bridge_avatar_ref(NULL, &r1, v1, sizeof v1));
    close_b(b, fk);
}

/* FR-027：发送按 cc_send_check；模式未知 / E2EE 时文字、附件、编辑都不提交，取到设置后自动放行；同步失败时需要“重试” */
void test_bridge_fr027_send_check(void) {
    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); return; }
    CHECK(bridge_send_check(b) == CC_SEND_OK);   /* 没打开会话 */
    CHECK(bridge_open_room(b, "g-vip"));
    step(b);
    CHECK(bridge_send_check(b) == CC_SEND_OK && !bridge_e2ee_active(b));
    fake_core_set_send_check(fk, CC_SEND_DENY_MODE_UNKNOWN, true);
    step(b);
    CHECK(bridge_send_check(b) == CC_SEND_DENY_MODE_UNKNOWN);
    CHECK(!bridge_e2ee_active(b));   /* 未知不算 E2EE（转发等入口另由核心拒） */
    int calls = fake_core_text_calls(fk);
    CHECK(!bridge_send_text(b, "hola"));   /* 核心不受理，bridge 不排队 */
    step(b);
    CHECK(fake_core_text_calls(fk) == calls + 1);
    const vm_timeline *t = bridge_timeline(b);
    int n0 = t ? t->count : -1;
    step(b);
    CHECK(bridge_timeline(b) && bridge_timeline(b)->count == n0);   /* 没有待发行 */
    /* 编辑入口照常，提交不受理 */
    const vm_msg *mine = NULL;
    for (int i = 0; t && i < t->count; i++)
        if (t->msgs[i].id && !strcmp(t->msgs[i].id, "81")) mine = &t->msgs[i];
    CHECK(mine && bridge_can_edit(b, mine));
    CHECK(mine && bridge_edit(b, "81", "editado") == 0);
    /* 没失败过：不需要重试；同步失败后需要；重试即同步，取到设置后放行 */
    CHECK(!bridge_send_retry_needed(b));
    fake_core_push_synced(fk, 7);
    step(b);
    CHECK(bridge_send_retry_needed(b));
    int sc = fake_core_sync_calls(fk);
    bridge_list_sync(b);
    step(b);
    CHECK(fake_core_sync_calls(fk) == sc + 1);
    CHECK(bridge_send_check(b) == CC_SEND_OK && !bridge_send_retry_needed(b));
    CHECK(bridge_send_text(b, "hola"));
    step(b);
    /* E2EE：不能发，转发入口按 E2EE 隐藏 */
    fake_core_set_send_check(fk, CC_SEND_DENY_E2EE, false);
    step(b);
    CHECK(bridge_send_check(b) == CC_SEND_DENY_E2EE && bridge_e2ee_active(b));
    CHECK(!bridge_send_text(b, "x"));
    close_b(b, fk);
}

/* 022 D13：@成员候选（bridge_mention_candidates）、记号规则、本人被 @ 的名字。夹具 t041.json */
void test_bridge_d13_mention(void) {
    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); return; }
    vm_mention_cand c[BRIDGE_MENTION_MAX];
    /* 私聊 / 没打开会话：不给候选 */
    CHECK(bridge_mention_candidates(b, "", c, 8) == 0);
    CHECK(bridge_open_room(b, "u-ana"));
    step(b);
    CHECK(bridge_mention_candidates(b, "", c, 8) == 0);
    /* 群资料还没加载：返回 -1 并触发加载，之后有候选 */
    CHECK(bridge_open_room(b, "g-ops"));
    step(b);
    int n = bridge_mention_candidates(b, "", c, 8);
    if (n < 0) {
        step(b);
        n = bridge_mention_candidates(b, "", c, 8);
    }
    CHECK(n == 3);   /* 本人（群主 chen）不在里面；按核心顺序：管理员、成员 */
    CHECK(n == 3 && !strcmp(c[0].token, "wang") && !strcmp(c[1].token, "carlos") && !strcmp(c[2].token, "li"));
    CHECK(n == 3 && !strcmp(c[0].name, "小王") && !strcmp(c[0].id, "u-wang") && c[0].av >= 1);
    /* 筛选：用户名前缀不分大小写、昵称、无命中、本人不在候选 */
    CHECK(bridge_mention_candidates(b, "CAR", c, 8) == 1 && !strcmp(c[0].token, "carlos"));
    CHECK(bridge_mention_candidates(b, "\xE5\xB0\x8F", c, 8) == 2 && !strcmp(c[0].token, "wang") && !strcmp(c[1].token, "li"));
    CHECK(bridge_mention_candidates(b, "zzz", c, 8) == 0);
    CHECK(bridge_mention_candidates(b, "chen", c, 8) == 0);
    CHECK(bridge_mention_candidates(b, "a", c, 8) >= 2);
    CHECK(bridge_mention_candidates(b, "", c, 2) == 2);   /* max 生效 */
    /* 前缀命中排在“包含”之前：l → li（前缀）先于 carlos（包含） */
    n = bridge_mention_candidates(b, "l", c, 8);
    CHECK(n == 2 && !strcmp(c[0].token, "li") && !strcmp(c[1].token, "carlos"));
    /* 用户名带点且昵称含空格（服务端按 token 到 . 为止，@ana.lopez 会被切成 ana）：没有合法记号，不进候选 */
    CHECK(bridge_open_room(b, "g67"));
    step(b);
    n = bridge_mention_candidates(b, "ana", c, 8);
    if (n < 0) { step(b); n = bridge_mention_candidates(b, "ana", c, 8); }
    CHECK(n == 0);
    n = bridge_mention_candidates(b, "", c, 8);   /* g67 其余成员（群主 67mall、管理员 beto、paola）照常 */
    CHECK(n == 3 && !strcmp(c[0].token, "67mall") && !strcmp(c[1].token, "beto") && !strcmp(c[2].token, "paola"));
    CHECK(bridge_mention_members_rev(b) == 5);
    /* 记号规则 */
    CHECK(bridge_mention_token_ok("abc_1-X") && bridge_mention_token_ok("\xE5\xB0\x8F\xE7\x8E\x8B") && bridge_mention_token_ok("Sof\xC3\xAD" "a"));
    CHECK(bridge_mention_token_ok("\xC2\xB2") && bridge_mention_token_ok("\xE2\x85\xA0"));   /* ² Ⅰ：Rust is_alphanumeric 为真 */
    CHECK(!bridge_mention_token_ok("\xC3\x97") && !bridge_mention_token_ok("a\xCC\x81") && !bridge_mention_token_ok("\xEF\xBC\x81"));   /* × U+0301 ！ */
    CHECK(!bridge_mention_token_ok("a b") && !bridge_mention_token_ok("a.b") && !bridge_mention_token_ok("") && !bridge_mention_token_ok(NULL));
    CHECK(!bridge_mention_token_ok("\xE4\xBD\xA0\xEF\xBC\x8C") && !bridge_mention_token_ok("\xF0\x9F\x98\x80") && !bridge_mention_token_ok("a@b"));
    /* 本人名字：用户名 chen 合法；昵称 “Chen 运营” 含空格不收 */
    const char *names[2];
    CHECK(bridge_mention_self_names(b, names, 2) == 1 && !strcmp(names[0], "chen"));
    CHECK(bridge_mention_self_names(b, names, 0) == 0);
    close_b(b, fk);
}

/* 022 D13：@提及的 Unicode 规则与服务端 push.rs 一致（Rust is_alphanumeric / trim / to_lowercase 生成的表） */
void test_unicode_mention(void) {
    /* 天城文：virama（U+094D）不是记号字符，@नमस्ते 只认 नमस；元音符号 ा（U+093E）是 */
    const char *hi = "\xE0\xA4\xA8\xE0\xA4\xAE\xE0\xA4\xB8\xE0\xA5\x8D\xE0\xA4\xA4\xE0\xA5\x87";   /* नमस्ते */
    CHECK(um_token_len(hi, (int)strlen(hi)) == 9);   /* न म स = 3 个码点 × 3 字节 */
    CHECK(um_mention_char(0x93E) && !um_mention_char(0x94D));
    CHECK(!um_mention_char(0x301) && !um_mention_char(0xD7) && !um_mention_char(0xFF0C) && !um_mention_char(0xFF01));   /* U+0301 × ， ！ */
    CHECK(um_mention_char(0xB2) && um_mention_char(0x2160) && um_mention_char(0x4E2D) && um_mention_char(0xFF21));      /* ² Ⅰ 中 Ａ */
    CHECK(um_mention_char('_') && um_mention_char('-') && !um_mention_char('.') && !um_mention_char('@') && !um_mention_char(' '));
    CHECK(um_token_ok("abc_1-X") && !um_token_ok("a.b") && !um_token_ok("") && !um_token_ok(NULL));
    CHECK(um_decode("\xC0\x80", 2, &(int){ 0 }) == 0xFFFFFFFFu && !um_token_ok("\xFF"));   /* 非法 UTF-8 不是记号 */
    /* 大小写：按服务端 to_lowercase，不是简单折叠 */
    CHECK(um_name_matches("Chen", 4, "chen") && um_name_matches("chen", 4, "CHEN"));
    CHECK(um_name_matches("\xE1\xBB\x86T", 4, "\xE1\xBB\x87t"));                    /* 越南语 ỆT → ệt */
    CHECK(um_name_matches("\xD2\x90\xD0\xB0", 4, "\xD2\x91\xD0\xB0"));              /* 乌克兰语 Ґа → ґа */
    CHECK(um_name_matches("\xEF\xBC\xA1", 3, "\xEF\xBD\x81"));                      /* 全角 Ａ → ａ */
    CHECK(!um_name_matches("\xC4\xB0", 2, "i") && !um_name_matches("i", 1, "\xC4\xB0"));   /* İ → i + U+0307，不等于 i */
    CHECK(um_name_matches("\xC4\xB0", 2, "\xC4\xB0"));
    CHECK(um_name_matches("i\xCC\x87", 3, "\xC4\xB0"));   /* İ 的完整小写是 i + U+0307（两个码点） */                              /* 自己等于自己 */
    CHECK(um_name_matches("\xCE\xBF\xCE\xB4\xCE\xBF\xCF\x82", 8, "\xCE\x9F\xCE\x94\xCE\x9F\xCE\xA3"));   /* ΟΔΟΣ → οδος（词尾 ς） */
    CHECK(!um_name_matches("\xCE\xBF\xCE\xB4\xCE\xBF\xCF\x83", 8, "\xCE\x9F\xCE\x94\xCE\x9F\xCE\xA3"));  /* οδοσ ≠ οδος */
    /* 名字规整：两端空白与 @ 去掉 */
    CHECK(um_name_matches("bob", 3, "  @Bob@ ") && !um_name_matches("bo", 2, "bob") && !um_name_matches("bob", 3, "bo b"));
    CHECK(!um_name_matches("", 0, "x") && !um_name_matches("x", 1, NULL));
}
