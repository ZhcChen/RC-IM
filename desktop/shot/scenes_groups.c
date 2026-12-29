/* cui_shot 场景（022 T041）：群聊目录（我的群聊 / 群邀请 / 加入群聊）、发起群聊、群管理（资料、公告、群规、成员与成员菜单、
 * 添加成员 / 邀请、邀请链接、入群审核、操作日志、群权限、转让、退出、解散）、被移出 / 解散后退出会话、资料面板入口。
 * 夹具 t041.json（t040.json + "groups"），界面西语（最后一个场景中文）。截图放 docs/reviews/assets/2026-12-08-desktop-cui-t041-ui/。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "paths.h"
#include "bridge_friends.h"
#include "bridge_groups.h"
#include "fake/fake_core.h"
#include "i18n/i18n.h"
#include "pages/pages.h"
#include "shot_host.h"
#include "ui/overlay.h"
#include "ui/imgcache.h"
#include "fake/fake_images.h"

static const shot_host *H;
static fake_core *FK;
static bridge *BR;
static const char *SC = "";
#define EXPECT(cond)                         \
    do {                                     \
        if (!(cond)) H->fail(SC, #cond);     \
    } while (0)

static void click_at(float x, float y) {
    cui_input_mouse_move(H->ui, x, y);
    H->frames(2);
    cui_input_mouse_button(H->ui, CUI_MOUSE_LEFT, true);
    H->frames(1);
    cui_input_mouse_button(H->ui, CUI_MOUSE_LEFT, false);
    H->frames(3);
}
/* 滚动区里看不到的行：先往下、再往上滚着找（找不到时停在顶部） */
static bool reveal(const char *name) {
    cui_rect sr;
    if (groups_debug_rect(name, NULL)) return true;
    if (!groups_debug_rect("@scroll", &sr)) return false;
    cui_input_mouse_move(H->ui, sr.x + sr.w / 2, sr.y + sr.h / 2);
    H->frames(2);
    for (int dir = -1; dir <= 1; dir += 2)
        for (int i = 0; i < 16; i++) {
            cui_input_scroll(H->ui, 0, (float)dir);
            H->frames(3);
            if (groups_debug_rect(name, NULL)) return true;
        }
    return false;
}
static bool click(const char *name) {
    cui_rect r;
    if (!reveal(name) || !groups_debug_rect(name, &r)) {
        fprintf(stderr, "  群页没有控件 %s\n", name);
        return false;
    }
    click_at(r.x + r.w / 2, r.y + r.h / 2);
    return true;
}
static bool has(const char *name) { return reveal(name); }
static void wait_s(float s) {
    for (float t = 0; t < s; t += 0.05f) H->frames(3);
}
static void settle(void) { wait_s(0.6f); }
static bool toast_is(const char *t) {
    const char *now = overlay_debug_toast(H->ui);
    if (now && !strcmp(now, t)) return true;
    fprintf(stderr, "  toast「%s」，期望「%s」\n", now ? now : "(无)", t);
    return false;
}
static void wait_toast_gone(void) {
    for (int i = 0; i < 200 && overlay_debug_toast(H->ui); i++) H->frames(3);
}
static bool dialog_ok(void) {
    cui_rect card, ok, cancel, check;
    overlay_debug_dialog_rects(&card, &ok, &cancel, &check);
    if (!overlay_is_open() || ok.w <= 0) {
        fprintf(stderr, "  确认框没有打开\n");
        return false;
    }
    click_at(ok.x + ok.w / 2, ok.y + ok.h / 2);
    return true;
}
static bool dialog_cancel(void) {
    cui_rect card, ok, cancel, check;
    overlay_debug_dialog_rects(&card, &ok, &cancel, &check);
    if (!overlay_is_open() || cancel.w <= 0) return false;
    click_at(cancel.x + cancel.w / 2, cancel.y + cancel.h / 2);
    return true;
}
static bool menu_pick(const char *label) {
    int k = overlay_debug_menu_find(label);
    if (k < 0) {
        fprintf(stderr, "  菜单里没有「%s」\n", label);
        return false;
    }
    ov_place p = overlay_debug_menu_place();
    click_at(p.r.x + p.r.w / 2, p.r.y + 6 + 34 * k + 17);
    return true;
}
static void es(void) {
    ui_i18n_set_lang(UI_LANG_ES);
    bridge_relabel(BR);
    H->frames(10);
}
static void esc(void) { click_at(6, 760); }   /* 点遮罩：弹回上一层 */
static const char *cur(void) {
    const char *r = bridge_current_room(BR);
    return r ? r : "";
}

/* 分组栏左上角菜单 → 群聊：我的群聊、搜索、打开群 */
static void sc_dir(void) {
    es();
    settle();
    EXPECT(bridge_group_invitations_pending(BR) == 2);   /* 登录后拉过群邀请：菜单按钮红点含群邀请 */
    click_at(4 + 34, 8 + 19);
    EXPECT(overlay_menu_open());
    H->shot("t041_01_menu");
    EXPECT(menu_pick(TR(groupdirTitle)));
    settle();
    EXPECT(page_groups_screen() == GR_SCR_DIR && has("grp:g67") && has("grp:g-ops") && has("grp:g-vip") && has("act:create"));
    H->shot("t041_02_mine");
    page_groups_set_text(GT_DQ, "vip");
    H->frames(3);
    EXPECT(has("grp:g-vip") && !has("grp:g67"));
    page_groups_set_text(GT_DQ, "zzz");
    H->frames(3);
    EXPECT(!has("grp:g-vip"));
    H->shot("t041_03_mine_nomatch");
    page_groups_set_text(GT_DQ, "");
    H->frames(3);
    EXPECT(click("grp:g-vip"));
    H->frames(3);
    EXPECT(page_groups_screen() == GR_SCR_NONE && !strcmp(cur(), "g-vip"));
}

/* 群邀请：拒绝、接受（等新群出现在列表后打开）；推来新邀请角标增加 */
static void sc_invites(void) {
    es();
    settle();
    page_groups_open(GR_SCR_DIR);
    page_groups_set_tab(1, -1);
    settle();
    EXPECT(has("invok:gi-1") && has("invno:gi-2"));
    H->shot("t041_04_invites");
    EXPECT(click("invno:gi-2"));
    EXPECT(bridge_gr_busy(BR, "gi-2"));
    settle();
    EXPECT(toast_is(TR(groupdirInviteDeclined)) && bridge_group_invitations_pending(BR) == 1);
    wait_toast_gone();
    EXPECT(click("invok:gi-1"));
    settle();
    settle();
    EXPECT(!strcmp(cur(), "g-nuevo") && page_groups_screen() == GR_SCR_NONE);
    H->shot("t041_05_invite_accepted");
    EXPECT(fake_core_gr_incoming_invite(FK, "gi-9", "g-nueve", "Grupo Nueve", "Carlos"));
    settle();
    EXPECT(bridge_group_invitations_pending(BR) == 1);
    page_groups_open(GR_SCR_DIR);
    page_groups_set_tab(1, -1);
    settle();
    EXPECT(has("invok:gi-9"));
    esc();
    settle();
    page_groups_open(GR_SCR_DIR);
    page_groups_set_tab(1, -1);
    settle();
    EXPECT(click("invno:gi-9"));
    settle();
    EXPECT(bridge_group_invitations_pending(BR) == 0 && has("gr-inv-empty"));
    H->shot("t041_06_invites_empty");
}

/* 加入群聊：无效链接、预览（可加入 / 要审核 / 已撤销 / 已过期 / 已解散 / 已在群里）、加入、申请 */
static void sc_join(void) {
    es();
    settle();
    page_groups_open(GR_SCR_DIR);
    page_groups_set_tab(2, -1);
    settle();
    H->shot("t041_07_join_empty");
    page_groups_set_text(GT_JOIN, "hola");
    H->frames(2);
    EXPECT(click("gr-join-go"));
    H->frames(3);
    EXPECT(fake_core_gr_calls(FK, FG_PREVIEW) == 0);
    H->shot("t041_08_join_invalid");
    page_groups_set_text(GT_JOIN, "https://www.imchatly.com/g/REVOKED5xxxxxxxxxxxxxx");
    EXPECT(click("gr-join-go"));
    settle();
    EXPECT(bridge_group_preview_result(BR)->jstate == VM_GJ_REVOKED && !has("gr-pv-act"));
    H->shot("t041_09_join_revoked");
    page_groups_set_text(GT_JOIN, "EXPIRED6xxxxxxxxxxxxxx");
    EXPECT(click("gr-join-go"));
    settle();
    EXPECT(bridge_group_preview_result(BR)->jstate == VM_GJ_EXPIRED);
    page_groups_set_text(GT_JOIN, "GONEAWAYxxxxxxxxxxxxxx");
    EXPECT(click("gr-join-go"));
    settle();
    EXPECT(bridge_group_preview_result(BR)->jstate == VM_GJ_DISSOLVED);
    H->shot("t041_10_join_dissolved");
    page_groups_set_text(GT_JOIN, "MALL67ABxxxxxxxxxxxxxx");
    EXPECT(click("gr-join-go"));
    settle();
    EXPECT(bridge_group_preview_result(BR)->jstate == VM_GJ_MEMBER && has("gr-pv-act"));
    page_groups_set_text(GT_JOIN, "https://www.imchatly.com/g/REVIEW34xxxxxxxxxxxxxx");
    EXPECT(click("gr-join-go"));
    settle();
    EXPECT(bridge_group_preview_result(BR)->jstate == VM_GJ_REVIEW);
    H->shot("t041_11_join_review");
    EXPECT(click("gr-pv-act"));
    settle();
    settle();
    EXPECT(toast_is(TR(v4GrpJoinPending)) && bridge_group_preview_result(BR)->jstate == VM_GJ_PENDING);
    H->shot("t041_12_join_pending");
    wait_toast_gone();
    page_groups_set_text(GT_JOIN, "JOINME12xxxxxxxxxxxxxx");
    EXPECT(click("gr-join-go"));
    settle();
    EXPECT(bridge_group_preview_result(BR)->jstate == VM_GJ_JOINABLE);
    H->shot("t041_13_join_ok");
    page_groups_set_text(GT_JOIN, "EXPIRED6xxxxxxxxxxxxxx");   /* 预览之后改了输入框但没重新查询：加入的仍是预览的那个群 */
    H->frames(2);
    EXPECT(click("gr-pv-act"));
    settle();
    settle();
    EXPECT(!strcmp(cur(), "g-ext") && page_groups_screen() == GR_SCR_NONE);
}

/* 发起群聊：名称必填、选人、头像；提交后打开新群 */
static void sc_create(void) {
    es();
    settle();
    page_groups_open(GR_SCR_CREATE);
    settle();
    EXPECT(has("gr-cname") && has("pk:u-ana-user"));
    H->shot("t041_14_create_empty");
    EXPECT(click("gr-csubmit"));
    H->frames(3);
    EXPECT(fake_core_gr_calls(FK, FG_CREATE) == 0);
    H->shot("t041_15_create_errors");
    page_groups_set_text(GT_CNAME, "Equipo Norte");
    page_groups_set_text(GT_CDESC, "Ventas zona norte");
    H->frames(2);
    EXPECT(click("pk:u-ana-user") && click("pk:u-carlos-user"));
    EXPECT(page_groups_picked() == 2);
    EXPECT(click("pk:u-carlos-user"));
    EXPECT(page_groups_picked() == 1);
    EXPECT(click("pk:u-carlos-user"));
    H->shot("t041_16_create_filled");
    EXPECT(click("gr-csubmit"));
    EXPECT(bridge_gr_op_running(BR, BGR_OP_CREATE));
    click("gr-csubmit");   /* 在途：按钮禁用 */
    settle();
    settle();
    EXPECT(fake_core_gr_calls(FK, FG_CREATE) == 1);
    EXPECT(!strncmp(cur(), "grp-new-", 8) && page_groups_screen() == GR_SCR_NONE);
    H->shot("t041_17_create_done");
}

/* 管理员（g67）：管理首页、编辑资料、公告、群规、成员菜单（禁言子菜单）、邀请链接、审核、日志、权限 */
static void sc_admin(void) {
    es();
    settle();
    EXPECT(page_groups_manage("g67", GR_SCR_MANAGE));
    settle();
    EXPECT(!strcmp(cur(), "g67") && page_groups_screen() == GR_SCR_MANAGE);
    EXPECT(has("act:edit") && has("act:links") && has("act:perms") && !has("act:transfer") && !has("act:dissolve") && has("act:leave"));
    H->shot("t041_18_manage_admin");
    EXPECT(click("act:edit"));
    settle();
    page_groups_set_text(GT_ENAME, "Grupo 67 Mall");
    H->frames(2);
    H->shot("t041_19_edit");
    EXPECT(click("gr-esave"));
    settle();
    EXPECT(page_groups_screen() == GR_SCR_MANAGE && toast_is(TR(v4GrpSaved)));
    EXPECT(bridge_find_chat(BR, "g67") && !strcmp(bridge_find_chat(BR, "g67")->name, "Grupo 67 Mall"));
    wait_toast_gone();
    EXPECT(click("act:ann"));
    settle();
    H->shot("t041_20_announcement");
    page_groups_set_text(GT_ANN, "Nuevo horario: 10:00–20:00");
    EXPECT(click("gr-ann-pub"));
    settle();
    EXPECT(page_groups_screen() == GR_SCR_MANAGE && toast_is(TR(v4GrpAnnPublished)));
    wait_toast_gone();
    EXPECT(click("act:rules"));
    settle();
    EXPECT(has("rule:r-1") && has("ruledel:r-2"));
    H->shot("t041_21_rules");
    EXPECT(click("ruledel:r-2"));
    EXPECT(dialog_ok());
    settle();
    EXPECT(fake_core_gr_count(FK, "g67", 'r') == 1 && !has("rule:r-2"));
    EXPECT(click("act:rule-add"));
    settle();
    EXPECT(click("gr-rsave"));   /* 空：提示，不提交 */
    H->frames(3);
    H->shot("t041_22_rule_new_errors");
    page_groups_set_text(GT_RTITLE, "Sin spam");
    page_groups_set_text(GT_RCONTENT, "Nada de publicidad");
    H->frames(2);   /* 错误行消失、按钮上移后再点 */
    EXPECT(click("gr-rsave"));
    settle();
    EXPECT(page_groups_screen() == GR_SCR_RULES && fake_core_gr_count(FK, "g67", 'r') == 2);
    esc();
    settle();
    EXPECT(page_groups_screen() == GR_SCR_MANAGE);
    EXPECT(click("act:members"));
    settle();
    EXPECT(has("mb:u-paola") && has("mb:u-67mall"));
    H->shot("t041_23_members");
    EXPECT(click("mb:u-67mall"));   /* 群主：没有管理动作，只有“查看资料”（管理员可看任何人） */
    EXPECT(overlay_menu_open() && overlay_debug_menu_find(TR(groupMemberViewProfile)) >= 0 && overlay_debug_menu_find(TR(groupActionRemove)) < 0);
    esc();
    EXPECT(click("mb:u-ana-user"));
    EXPECT(overlay_menu_open() && overlay_debug_menu_find(TR(groupActionRemove)) >= 0 && overlay_debug_menu_find(TR(groupActionAppoint)) < 0);
    H->shot("t041_24_member_menu");
    EXPECT(menu_pick(TR(groupActionMute)));
    H->frames(4);
    H->shot("t041_25_member_mute_sub");
    EXPECT(menu_pick(TR(groupMuteHours24)));
    settle();
    EXPECT(bridge_gr_muted(BR, "u-ana-user", NULL));
    wait_toast_gone();
    EXPECT(click("mb:u-paola"));   /* 已禁言：菜单给解禁 */
    EXPECT(menu_pick(TR(groupActionUnmute)));
    EXPECT(dialog_ok());
    settle();
    EXPECT(!bridge_gr_muted(BR, "u-paola", NULL));
    /* D15：封禁（管理员对普通成员；确认框说明移出且解封前不能再加入），成功后从成员列表消失 */
    EXPECT(click("mb:u-paola"));
    EXPECT(overlay_debug_menu_find(TR(groupActionBan)) >= 0);
    EXPECT(menu_pick(TR(groupActionBan)));
    H->shot("t041_26a_ban_confirm");
    EXPECT(dialog_ok());
    settle();
    EXPECT(!has("mb:u-paola") && FK && fake_core_gr_calls(FK, FG_BAN) == 1);
    wait_toast_gone();
    EXPECT(click("mb:u-beto"));   /* 管理员（群里另一位）：没有封禁项 */
    EXPECT(overlay_debug_menu_find(TR(groupActionBan)) < 0);
    esc();
    EXPECT(click("mb:u-ana-user"));
    EXPECT(menu_pick(TR(groupActionRemove)));
    H->shot("t041_26_remove_confirm");
    EXPECT(dialog_ok());
    settle();
    EXPECT(!has("mb:u-ana-user"));
    esc();
    settle();
    EXPECT(click("act:links"));
    settle();
    EXPECT(has("lkcopy:lk-1") && !has("lkcopy:lk-0"));
    H->shot("t041_27_links");
    EXPECT(click("lkqr:lk-1"));   /* 群二维码：内容为邀请链接，可复制、可保存为图片 */
    settle();
    EXPECT(page_qrcode_is_open());
    H->shot("t041_27b_group_qr");
    {
        char dir[900] = ".", p[1000];
        chatly_exe_dir(dir, sizeof dir);
        snprintf(p, sizeof p, "%s/gqr_shot.png", dir);
        remove(p);
        shot_qr_save_begin(p);
        cui_rect sr;
        EXPECT(page_qrcode_debug_save_rect(&sr));
        click_at(sr.x + sr.w / 2, sr.y + sr.h / 2);
        H->frames(3);
        EXPECT(shot_file_is_png(p) && toast_is(TR(v4QrSaved)));
        remove(p);
        shot_qr_save_end();
        wait_toast_gone();
    }
    esc();
    settle();
    EXPECT(!page_qrcode_is_open());
    EXPECT(click("lkreset:lk-1"));
    H->shot("t041_28_link_reset_confirm");
    EXPECT(dialog_ok());
    settle();
    EXPECT(toast_is(TR(v4GrpResetDone)) && !has("lkcopy:lk-1") && fake_core_gr_count(FK, "g67", 'l') == 1);
    wait_toast_gone();
    page_groups_link_set(1, 2, false);
    EXPECT(click("gr-lk-create"));
    settle();
    EXPECT(fake_core_gr_count(FK, "g67", 'l') == 2);
    H->shot("t041_29_link_created");
    esc();
    settle();
    EXPECT(click("act:reqs"));
    settle();
    EXPECT(has("rqok:jr-1") && has("rqno:jr-2") && !has("rqok:jr-3"));
    H->shot("t041_30_join_requests");
    EXPECT(click("rqok:jr-1"));
    settle();
    EXPECT(!has("rqok:jr-1"));
    EXPECT(click("rqno:jr-2"));
    EXPECT(dialog_ok());
    settle();
    EXPECT(has("gr-rq-empty"));
    page_groups_set_tab(-1, 1);
    settle();
    EXPECT(has("rqok:ap-1"));
    H->shot("t041_31_approvals");
    esc();
    settle();
    EXPECT(click("act:logs"));
    settle();
    EXPECT(has("log:l-0"));
    H->shot("t041_32_logs");
    esc();
    settle();
    EXPECT(click("act:perms"));
    settle();
    EXPECT(has("perm:pin") && has("perm:gmute"));
    H->shot("t041_33_perms");
    EXPECT(click("perm:pin"));
    settle();
    EXPECT(fake_core_gr_setting(FK, "g67", 3) == 1);
    int af0 = fake_core_gr_setting(FK, "g67", 6), ra0 = fake_core_gr_setting(FK, "g67", 7);   /* 022 T050：加好友两项 */
    EXPECT(has("perm:addfriends") && has("perm:adminadd"));
    EXPECT(click("perm:addfriends"));
    settle();
    EXPECT(fake_core_gr_setting(FK, "g67", 6) == !af0);
    EXPECT(click("perm:adminadd"));
    settle();
    EXPECT(fake_core_gr_setting(FK, "g67", 7) == !ra0);
    H->shot("t051_04_perms_add_friends");
    EXPECT(click("perm:gmute"));
    settle();
    EXPECT(fake_core_gr_setting(FK, "g67", -1) == 1);
    H->shot("t041_34_perms_changed");
}

/* D15 封禁名单（管理员 g67）：入口、行内容、滚到底自动取下一页（每页 2 条）、解除封禁（应用内确认）、空态 */
static void sc_bans(void) {
    es();
    settle();
    fake_core_gr_bans_page(FK, 2);
    EXPECT(page_groups_manage("g67", GR_SCR_MANAGE));
    settle();
    EXPECT(click("act:bans"));
    settle();
    EXPECT(page_groups_screen() == GR_SCR_BANS && has("ban:u-ban-1") && has("unban:u-ban-1") && has("ban:u-ban-2"));
    H->shot("d15_01_bans");
    EXPECT(has("ban:u-ban-3") && fake_core_gr_calls(FK, FG_BANS) == 2);   /* 两行占不满滚动区：第二页自动取回 */
    EXPECT(click("unban:u-ban-2"));
    H->shot("d15_02_unban_confirm");
    EXPECT(dialog_cancel());
    settle();
    EXPECT(fake_core_gr_calls(FK, FG_UNBAN) == 0 && has("ban:u-ban-2"));
    EXPECT(click("unban:u-ban-2"));
    EXPECT(dialog_ok());
    settle();
    char t[200];
    ui_trf(t, sizeof t, I18N_groupBansUnbanToast, (ui_arg[]){ UI_ARG_STR("name", "Lucho") }, 1);
    EXPECT(toast_is(t) && fake_core_gr_calls(FK, FG_UNBAN) == 1 && !has("ban:u-ban-2") && has("ban:u-ban-3"));
    H->shot("d15_03_unbanned");
    wait_toast_gone();
    EXPECT(click("unban:u-ban-1"));
    EXPECT(dialog_ok());
    settle();
    wait_toast_gone();
    EXPECT(click("unban:u-ban-3"));
    EXPECT(dialog_ok());
    settle();
    EXPECT(has("gr-bans-empty") && !fake_core_gr_banned(FK, "g67", "u-ban-3"));
    H->shot("d15_04_empty");
    esc();
    settle();
    EXPECT(page_groups_screen() == GR_SCR_MANAGE);
}

/* 群主（g-ops）：设管理员、转让（确认）、解散（确认）→ 退出会话、提示 */
static void sc_owner(void) {
    es();
    settle();
    EXPECT(page_groups_manage("g-ops", GR_SCR_MANAGE));
    settle();
    EXPECT(has("act:transfer") && has("act:dissolve") && !has("act:leave"));
    H->shot("t041_35_manage_owner");
    EXPECT(click("act:members"));
    settle();
    EXPECT(click("mb:u-li"));
    EXPECT(menu_pick(TR(groupActionAppoint)));
    EXPECT(dialog_ok());
    settle();
    EXPECT(bridge_group_member_actions(BR, "g-ops", "u-li") & CC_GROUP_ACT_REVOKE_ADMIN);
    esc();
    settle();
    EXPECT(click("act:transfer"));
    settle();
    EXPECT(!has("mb:me") && has("mb:u-wang"));
    H->shot("t041_36_transfer");
    EXPECT(click("mb:u-wang"));
    H->shot("t041_37_transfer_confirm");
    EXPECT(dialog_cancel());
    settle();
    EXPECT(page_groups_screen() == GR_SCR_TRANSFER && fake_core_gr_calls(FK, FG_TRANSFER) == 0);
    EXPECT(click("mb:u-wang"));
    EXPECT(dialog_ok());
    settle();
    EXPECT(page_groups_screen() == GR_SCR_MANAGE && !has("act:transfer") && !has("act:dissolve") && has("act:leave"));
    wait_toast_gone();
    /* 换一个群主群解散：建一个 */
    page_groups_open(GR_SCR_CREATE);
    settle();
    page_groups_set_text(GT_CNAME, "Temporal");
    H->frames(2);
    EXPECT(click("pk:u-ana-user"));
    EXPECT(click("gr-csubmit"));
    settle();
    settle();
    char room[64];
    snprintf(room, sizeof room, "%s", cur());
    EXPECT(!strncmp(room, "grp-new-", 8));
    EXPECT(page_groups_manage(room, GR_SCR_MANAGE));
    settle();
    EXPECT(click("act:dissolve"));
    H->shot("t041_38_dissolve_confirm");
    EXPECT(dialog_ok());
    settle();
    settle();
    EXPECT(page_groups_screen() == GR_SCR_NONE && strcmp(cur(), room) != 0 && toast_is(TR(groupExitDissolved)));
    H->shot("t041_39_dissolved");
}

/* 普通成员（g-vip）：只读管理页、邀请好友；退出（确认）→ 退出会话 */
static void sc_member(void) {
    es();
    settle();
    EXPECT(page_groups_manage("g-vip", GR_SCR_MANAGE));
    settle();
    EXPECT(!has("act:edit") && !has("act:links") && has("act:add") && has("act:leave"));
    H->shot("t041_40_manage_member");
    EXPECT(click("act:add"));
    settle();
    EXPECT(has("gr-amsg") && !has("pk:u-sofia-user"));   /* 已在群里的不列 */
    EXPECT(click("pk:u-lucia-user"));
    page_groups_set_text(GT_AMSG, "Te espero");
    H->frames(2);
    H->shot("t041_41_invite");
    EXPECT(click("gr-asubmit"));
    settle();
    char sent[128];
    ui_trf(sent, sizeof sent, I18N_groupdirInviteSent, (ui_arg[]){ UI_ARG_INT("count", 1) }, 1);
    EXPECT(page_groups_screen() == GR_SCR_MANAGE && toast_is(sent));
    wait_toast_gone();
    EXPECT(click("act:leave"));
    H->shot("t041_42_leave_confirm");
    EXPECT(dialog_ok());
    settle();
    settle();
    EXPECT(page_groups_screen() == GR_SCR_NONE && strcmp(cur(), "g-vip") != 0 && toast_is(TR(groupExitLeft)));
    EXPECT(!bridge_my_group_find(BR, "g-vip"));
    H->shot("t041_43_left");
}

/* 被移出：正在看群会话、开着管理页；事件重复 3 次只处理一次 */
static void sc_kicked(void) {
    es();
    settle();
    EXPECT(page_groups_manage("g67", GR_SCR_MEMBERS));
    settle();
    EXPECT(page_groups_screen() == GR_SCR_MEMBERS);
    EXPECT(fake_core_gr_removed(FK, "g67", "kicked", 3));
    settle();
    EXPECT(page_groups_screen() == GR_SCR_NONE && strcmp(cur(), "g67") != 0 && toast_is(TR(groupExitRemoved)));
    H->shot("t041_44_kicked");
    EXPECT(!page_groups_manage("g67", GR_SCR_MANAGE));   /* 已不在列表：不再打开 */
}

/* 群主退群：提示先转让或解散（确认后转到解散确认） */
static void sc_owner_leave(void) {
    es();
    settle();
    app_open_chat("g-ops");
    settle();
    EXPECT(page_groups_info_action("g-ops", GR_ACT_LEAVE));
    H->frames(3);
    H->shot("t041_45_owner_leave");
    EXPECT(dialog_ok());
    H->frames(4);
    EXPECT(overlay_is_open());   /* 换成解散确认 */
    EXPECT(dialog_cancel());
    H->frames(3);
    EXPECT(fake_core_gr_calls(FK, FG_LEAVE) == 0 && fake_core_gr_calls(FK, FG_DISSOLVE) == 0);
}

/* 资料面板：群会话的“管理群组 / 退出群组”行 */
static int panel_row(const char *title) {
    const char *t[9];
    int n = info_debug_rows(t, NULL, 9);
    for (int i = 0; i < n; i++)
        if (!strcmp(t[i], title)) return i;
    return -1;
}
static void sc_info_panel(void) {
    es();
    settle();
    app_open_chat("g67");
    settle();
    app_set_info_open(true);
    settle();
    int mg = panel_row(TR(v4GrpManage)), lv = panel_row(TR(v4GrpLeave));
    EXPECT(mg >= 0 && lv > mg && panel_row(TR(v4GrpDissolve)) < 0);
    H->shot("t041_46_info_panel");
    if (mg >= 0) {
        cui_rect r = info_debug_row_rect(mg);
        click_at(r.x + r.w / 2, r.y + r.h / 2);
    }
    settle();
    EXPECT(page_groups_screen() == GR_SCR_MANAGE);
}

/* 群举报：群资料面板的“举报群组”→ 举报页（复用私聊举报页）→ 提交，核心收到的是群聊举报 */
static bool click_f(const char *name) {
    cui_rect r;
    H->frames(2);
    if (!friends_debug_rect(name, &r)) {
        fprintf(stderr, "  举报页没有控件 %s\n", name);
        return false;
    }
    click_at(r.x + r.w / 2, r.y + r.h / 2);
    return true;
}
static void sc_report_room(void) {
    es();
    settle();
    app_open_chat("g67");
    settle();
    app_set_info_open(true);
    settle();
    int rp = panel_row(TR(v4GrpReport));
    EXPECT(rp >= 0);
    H->shot("t051_01_group_panel_report");
    if (rp >= 0) {
        cui_rect r = info_debug_row_rect(rp);
        click_at(r.x + r.w / 2, r.y + r.h / 2);
    }
    settle();
    EXPECT(page_friends_screen() == FR_SCR_REPORT);
    H->shot("t051_02_group_report_empty");
    page_friends_report_set(1, true);
    page_friends_set_text(NULL, NULL, NULL, NULL, "Spam constante en el grupo");
    H->frames(3);
    EXPECT(click_f("fr-rp-submit"));
    settle();
    const fake_fr_report *rep = fake_core_fr_last_report(FK);
    EXPECT(rep && rep->calls == 1 && rep->target_type == CC_REPORT_ROOM && !strcmp(rep->target, "g67") && !strcmp(rep->room, "g67"));
    EXPECT(rep && !strcmp(rep->reason, "fraud") && rep->recent);
    H->shot("t051_03_group_report_done");
    EXPECT(click_f("fr-rp-ok"));
    settle();
    EXPECT(page_friends_screen() == FR_SCR_NONE);
}

/* 失败：加载失败 → 重试；服务端说明 */
static void sc_failures(void) {
    es();
    settle();
    fake_core_gr_fail_loads(FK, 1, CC_FAIL_OFFLINE, 0);
    EXPECT(page_groups_manage("g67", GR_SCR_RULES));
    settle();
    EXPECT(has("gr-retry"));
    H->shot("t041_47_rules_failed");
    EXPECT(click("gr-retry"));
    settle();
    EXPECT(has("rule:r-1"));
    esc();
    settle();
    fake_core_gr_fail(FK, 1, CC_FAIL_UNKNOWN, 422, 42201, "nombre reservado");   /* 真实核心：422 归 unknown */
    EXPECT(click("act:edit"));
    settle();
    page_groups_set_text(GT_ENAME, "Admin");
    EXPECT(click("gr-esave"));
    settle();
    const char *t = overlay_debug_toast(H->ui);
    EXPECT(t && strstr(t, "nombre reservado"));
    EXPECT(page_groups_screen() == GR_SCR_EDIT);   /* 失败：留在编辑页 */
    H->shot("t041_48_edit_failed");
}

/* 中文：目录与管理页 */
static void sc_zh(void) {
    settle();
    page_groups_open(GR_SCR_DIR);
    settle();
    H->shot("t041_49_mine_zh");
    EXPECT(page_groups_manage("g67", GR_SCR_MANAGE));
    settle();
    H->shot("t041_50_manage_zh");
}

/* 后台开关“群成员资料仅群主 / 管理员可见”：普通成员看不到同群普通成员的用户名（手机号），改显示占位 */
static const char *sender_of(const char *id) {
    const vm_timeline *t = bridge_timeline(BR);
    for (int i = 0; t && i < t->count; i++)
        if (t->msgs[i].id && !strcmp(t->msgs[i].id, id)) return t->msgs[i].sender;
    return NULL;
}
static void sc_privacy(void) {
    es();
    settle();
    page_open_chat("g-vip");
    settle();
    const char *s = sender_of("80");
    EXPECT(s && !strcmp(s, "+5215512345678"));
    H->shot("t041_51_privacy_off");
    fake_core_gr_set_profile_admin_only(FK, 1);
    settle();
    s = sender_of("80");
    EXPECT(s && !strcmp(s, "Usuario 77665544"));
    H->shot("t041_52_privacy_on");
}

/* 入群申请“全部同意”：两条待处理一次确认后逐条提交，列表清空；只有一条时不给按钮 */
static void sc_approve_all(void) {
    es();
    settle();
    EXPECT(page_groups_manage("g67", GR_SCR_REQS));
    settle();
    EXPECT(has("rqok:jr-1") && has("rqok:jr-2") && has("rq-all"));
    H->shot("t051_30_approve_all_button");
    EXPECT(click("rq-all"));
    H->frames(3);
    H->shot("t051_31_approve_all_confirm");
    EXPECT(dialog_ok());
    settle();
    settle();
    EXPECT(fake_core_gr_calls(FK, FG_JR_REVIEW) == 2 && has("gr-rq-empty") && !has("rq-all"));
    H->shot("t051_32_approve_all_done");
}

/* 全部同意的边界：确认框打开期间新到的申请不算（只提交点击那一刻的快照）；有一条失败时只弹一次汇总提示 */
static void sc_approve_all_edge(void) {
    es();
    settle();
    EXPECT(page_groups_manage("g67", GR_SCR_REQS));
    settle();
    EXPECT(has("rqok:jr-1") && has("rqok:jr-2") && has("rq-all"));
    EXPECT(click("rq-all"));
    H->frames(3);
    EXPECT(fake_core_gr_add_join_request(FK, "g67", "jr-9", "u-nuevo"));
    bridge_gr_list_load(BR, BGR_L_JOINREQS, false);
    settle();
    fake_core_gr_fail(FK, 1, CC_FAIL_SERVER, 500, 0, "");   /* 快照里的第一条提交失败 */
    EXPECT(dialog_ok());
    settle();
    settle();
    settle();
    EXPECT(fake_core_gr_calls(FK, FG_JR_REVIEW) == 2);   /* jr-9 不在快照里，没有被提交 */
    EXPECT(has("rqok:jr-9"));
    char t[160];
    TRF(t, v4GrpApproveAllResult, UI_ARG_INT("ok", 1), UI_ARG_INT("fail", 1));
    EXPECT(toast_is(t));
    H->shot("t051_33_approve_all_snapshot_summary");
}

/* 群成员菜单：管理员看到“查看资料”“加好友”；普通成员受群设置约束；后台开“成员资料仅管理员可见”时给提示 */
static void sc_member_menu(void) {
    es();
    settle();
    EXPECT(page_groups_manage("g67", GR_SCR_MEMBERS));
    settle();
    EXPECT(click("mb:u-paola"));
    EXPECT(overlay_menu_open() && overlay_debug_menu_find(TR(groupMemberViewProfile)) >= 0 && overlay_debug_menu_find(TR(v4ContactsAddFriend)) >= 0);
    H->shot("t051_10_member_menu_admin");
    EXPECT(menu_pick(TR(v4ContactsAddFriend)));
    settle();
    EXPECT(fake_core_fr_calls(FK, "request") == 1);
    wait_toast_gone();
    EXPECT(click("mb:u-paola"));
    EXPECT(menu_pick(TR(groupMemberViewProfile)));
    settle();
    EXPECT(page_groups_screen() == GR_SCR_NONE && page_friends_screen() == FR_SCR_PROFILE);
    H->shot("t051_11_member_profile");
    /* 普通成员（g-vip 没有群设置：加好友、联系管理员都关）：群主行无菜单；好友只能“查看资料”，不给加好友 */
    esc();
    settle();
    EXPECT(page_groups_manage("g-vip", GR_SCR_MEMBERS));
    settle();
    EXPECT(click("mb:u-vipowner"));
    EXPECT(!overlay_menu_open());
    EXPECT(click("mb:u-sofia-user"));
    EXPECT(overlay_menu_open() && overlay_debug_menu_find(TR(groupMemberViewProfile)) >= 0 && overlay_debug_menu_find(TR(v4ContactsAddFriend)) < 0);
    H->shot("t051_12_member_menu_friend");
    /* 非好友、非管理的普通成员：群设置没开联系管理员 / 加好友时没有菜单；后台开“成员资料仅管理员可见”后点它给提示 */
    esc();
    EXPECT(click("mb:u-ghost"));
    EXPECT(!overlay_menu_open());
    fake_core_gr_set_profile_admin_only(FK, 1);
    settle();
    EXPECT(click("mb:u-ghost"));
    EXPECT(!overlay_menu_open() && toast_is(TR(groupMemberProfileRestricted)));
    H->shot("t051_13_member_restricted");
    EXPECT(click("mb:u-sofia-user"));   /* 好友不受限制 */
    EXPECT(overlay_menu_open() && overlay_debug_menu_find(TR(groupMemberViewProfile)) >= 0);
}

/* 审查修复 1/2：群成员菜单与资料卡有“发消息”（管理员 / 群主对任何成员；普通成员只对管理员且群设置开）；
 * 群信息面板成员行与群消息发送者头像 / 名字可点，打开同一成员菜单 */
static void sc_member_message(void) {
    es();
    settle();
    EXPECT(page_groups_manage("g67", GR_SCR_MEMBERS));
    settle();
    int chat0 = fake_core_fr_calls(FK, "chat");
    EXPECT(click("mb:u-paola"));   /* 本人管理员、对方是非好友的普通成员 */
    EXPECT(overlay_menu_open() && overlay_debug_menu_find(TR(contactsSendMessage)) >= 0);
    H->shot("rv1_01_member_menu_message");
    EXPECT(menu_pick(TR(contactsSendMessage)));
    settle();
    EXPECT(page_groups_screen() == GR_SCR_NONE && fake_core_fr_calls(FK, "chat") == chat0 + 1);
    wait_toast_gone();
    /* 资料卡：非好友也有“发消息”；点它走同一个私聊入口 */
    EXPECT(page_groups_manage("g67", GR_SCR_MEMBERS));
    settle();
    EXPECT(click("mb:u-paola"));
    EXPECT(menu_pick(TR(groupMemberViewProfile)));
    settle();
    cui_rect r;
    EXPECT(page_friends_screen() == FR_SCR_PROFILE && friends_debug_rect("fr-pmsg", &r));
    H->shot("rv1_02_nonfriend_profile_message");
    chat0 = fake_core_fr_calls(FK, "chat");
    if (friends_debug_rect("fr-pmsg", &r)) click_at(r.x + r.w / 2, r.y + r.h / 2);
    settle();
    EXPECT(fake_core_fr_calls(FK, "chat") == chat0 + 1);
    wait_toast_gone();
    /* 非群场景的非好友资料卡（can_message 为 false）保持原样：没有“发消息” */
    EXPECT(page_friends_open_member("u-paola", "Paola Díaz", "paola", false, false));
    settle();
    EXPECT(page_friends_screen() == FR_SCR_PROFILE && !friends_debug_rect("fr-pmsg", NULL));
    esc();
    settle();
    /* 普通成员（g-vip）：联系管理员关时群主行没有菜单；打开后群主 / 管理员有“发消息”，普通成员（好友）没有 */
    EXPECT(page_groups_manage("g-vip", GR_SCR_MEMBERS));
    settle();
    EXPECT(click("mb:u-vipowner"));
    EXPECT(!overlay_menu_open());
    EXPECT(fake_core_gr_force_setting(FK, "g-vip", 5, true));
    settle();
    EXPECT(click("mb:u-vipowner"));
    EXPECT(overlay_menu_open() && overlay_debug_menu_find(TR(contactsSendMessage)) >= 0);
    H->shot("rv1_03_member_menu_contact_admin");
    esc();
    EXPECT(click("mb:u-sofia-user"));
    EXPECT(overlay_menu_open() && overlay_debug_menu_find(TR(contactsSendMessage)) < 0);
    esc();
    EXPECT(fake_core_gr_force_setting(FK, "g-vip", 5, false));
}
static void sc_member_click(void) {
    es();
    settle();
    app_open_chat("g67");
    settle();
    app_set_info_open(true);
    settle();
    /* 信息面板成员行：滚到可见后点 u-paola（第 5 行）→ 成员菜单有“发消息” */
    cui_rect body, r = { 0 };
    EXPECT(info_debug_body_rect(&body));
    for (int i = 0; i < 40; i++) {
        r = info_debug_member_rect(4);
        if (r.w > 0 && r.y + r.h < 740 && r.y > 60) break;
        cui_input_mouse_move(H->ui, body.x + body.w / 2, 400);
        H->frames(2);
        cui_input_scroll(H->ui, 0, -1);
        H->frames(3);
    }
    EXPECT(r.w > 0 && r.y + r.h < 740);
    H->shot("rv2_01_info_panel_members");
    click_at(r.x + r.w / 2, r.y + r.h / 2);
    EXPECT(overlay_menu_open() && overlay_debug_menu_find(TR(contactsSendMessage)) >= 0);
    H->shot("rv2_02_info_member_menu");
    esc();
    settle();
    EXPECT(!overlay_menu_open());
    app_set_info_open(false);
    settle();
    /* 群消息发送者：点头像与点名字都打开成员菜单（67 Administración 是管理员，本人也是管理员：有“发消息”） */
    EXPECT(chat_debug_msg_part("16", 7, &r) && r.y > 0 && r.y + r.h < 770);
    H->shot("rv2_03_group_messages");
    click_at(r.x + r.w / 2, r.y + r.h / 2);
    EXPECT(overlay_menu_open() && overlay_debug_menu_find(TR(contactsSendMessage)) >= 0);
    H->shot("rv2_04_sender_menu");
    esc();
    settle();
    EXPECT(!overlay_menu_open());
    if (chat_debug_msg_part("16", 8, &r)) {
        click_at(r.x + r.w / 2, r.y + r.h / 2);
        EXPECT(overlay_menu_open() && overlay_debug_menu_find(TR(contactsSendMessage)) >= 0);
        esc();
        settle();
    } else EXPECT(false);
}

/* 审查修复 4：真实头像。会话行 / 聊天顶栏 / 信息面板成员行 / 消息发送者按头像来源经图片管线取图，就绪后画圆形图片，
 * 没有来源 / 加载中 / 失败仍画首字母；同一来源只请求一次（不随帧重复）；失败不反复重试 */
static bool px_diff(float x, float y, const unsigned char a[4]) {
    unsigned char p[4];
    if (!H->pixel(x, y, p)) return false;
    return abs(p[0] - a[0]) + abs(p[1] - a[1]) + abs(p[2] - a[2]) > 40;
}
static void sc_avatars(void) {
    es();
    char dir[1024] = ".", idir[1100];
    chatly_exe_dir(dir, sizeof dir);
    snprintf(idir, sizeof idir, "%s/fixtures/images", dir);
    fake_images *fi = fake_images_create(idir, 4);   /* 提交后第 4 次取结果才出：先看到首字母占位 */
    imgcache_source isrc;
    fake_images_source(fi, &isrc);
    imgcache_init(H->ui, &isrc, 0);
    imgcache_set_account(bridge_self_id(BR));
    app_open_chat("g67");
    H->frames(2);
    /* 聊天顶栏头像（42 见方，左上 (16, 7)）的中心：加载中是首字母渐变，就绪后换成 bands.png 的图 */
    const float HX = 453, HY = 7 + 21;
    unsigned char before[4] = { 0 };
    H->shot("rv4_01_loading");
    EXPECT(H->pixel(HX, HY, before));
    settle();
    EXPECT(fake_images_requests_for(fi, "bands.png") == 1);   /* 会话行 + 顶栏共用同一来源：只请求一次 */
    cc_image_ref gref = { CC_IMAGE_ROOM_AVATAR, "g67", "bands.png", BRIDGE_AVATAR_MAX_PX, 0 };
    EXPECT(imgcache_debug_state(&gref, NULL, NULL) == IMGCACHE_READY);
    int reqs = fake_images_requests(fi);
    wait_s(0.5f);
    EXPECT(fake_images_requests(fi) == reqs);   /* 之后每帧不再重复请求 */
    /* 信息面板成员行（beto：object key；paola：只有 url；67mall：没有来源）与消息发送者（url） */
    app_set_info_open(true);
    settle();
    EXPECT(fake_images_requests_for(fi, "face.png") >= 1 && fake_images_requests_for(fi, "alpha.png") == 0);
    cc_image_ref bref = { CC_IMAGE_USER_AVATAR, "u-beto", "face.png", BRIDGE_AVATAR_MAX_PX, 0 };
    EXPECT(imgcache_debug_state(&bref, NULL, NULL) == IMGCACHE_READY);
    cui_rect r;
    for (int i = 0; i < 40; i++) {   /* 滚到成员行可见（paola 的来源只在可见时才请求） */
        r = info_debug_member_rect(4);
        cui_rect body;
        if (r.w > 0 && r.y + r.h < 740 && r.y > 60) break;
        if (!info_debug_body_rect(&body)) break;
        cui_input_mouse_move(H->ui, body.x + body.w / 2, 400);
        H->frames(2);
        cui_input_scroll(H->ui, 0, -1);
        H->frames(3);
    }
    settle();
    cc_image_ref pref = { CC_IMAGE_USER_AVATAR, "u-paola", "url:https://example.invalid/avatars/alpha.png", BRIDGE_AVATAR_MAX_PX, 0 };
    EXPECT(imgcache_debug_state(&pref, NULL, NULL) == IMGCACHE_READY);
    H->shot("rv4_02_info_members");
    app_set_info_open(false);
    settle();
    cc_image_ref mref = { CC_IMAGE_USER_AVATAR, "u-67admin", "url:https://example.invalid/avatars/face.png", BRIDGE_AVATAR_MAX_PX, 0 };
    EXPECT(imgcache_debug_state(&mref, NULL, NULL) == IMGCACHE_READY);
    EXPECT(chat_debug_msg_part("16", 7, &r) && r.w > 0);
    H->shot("rv4_03_ready");
    EXPECT(px_diff(HX, HY, before));   /* 像素变了：画的不再是首字母渐变 */
    /* 失败：换账号清缓存后 face.png 改为“没有头像”，回落首字母，且不再请求 */
    fake_images_set_status(fi, "bands.png", CC_IMAGE_NOT_FOUND);
    imgcache_clear();
    H->frames(2);
    settle();
    EXPECT(imgcache_debug_state(&gref, NULL, NULL) == IMGCACHE_FAILED);
    int rq = fake_images_requests_for(fi, "bands.png");
    wait_s(0.5f);
    EXPECT(fake_images_requests_for(fi, "bands.png") == rq);
    H->shot("rv4_04_failed_fallback");
    EXPECT(!px_diff(HX, HY, before));   /* 失败回落到首字母渐变：与加载中同色 */
    imgcache_shutdown();
    fake_images_destroy(fi);
}

/* FR-027：运行模式未知 / E2EE 时发送按钮置灰并在顶部说明；取设置失败给“重试”，重试即会话列表同步，取到后放行 */
static void sc_send_check(void) {
    es();
    settle();
    page_open_chat("g-vip");
    settle();
    EXPECT(!chat_debug_send_bar(NULL, NULL));
    fake_core_set_send_check(FK, CC_SEND_DENY_MODE_UNKNOWN, true);
    settle();
    bool retry = true;
    EXPECT(chat_debug_send_bar(NULL, &retry) && !retry && cp_send_block_text() && !strcmp(cp_send_block_text(), TR(convModeUnknownNotice)));
    H->shot("fr027_01_mode_unknown");
    cui_rect r = { 0 }, box = { 0 };
    EXPECT(chat_debug_rect("clip", &box));
    click_at(box.x + 200, box.y + box.h / 2);   /* 输入框取得焦点，写一段正文（空正文点发送本来就不动作；不依赖前面场景留下的草稿） */
    cui_input_text(H->ui, "hola");
    H->frames(3);
    int calls = fake_core_text_calls(FK);
    EXPECT(chat_debug_send_btn(&r));
    click_at(r.x + r.w / 2, r.y + r.h / 2);   /* 置灰：只提示原因，不调发送 */
    settle();
    EXPECT(fake_core_text_calls(FK) == calls && toast_is(TR(convModeUnknownNotice)));
    fake_core_push_synced(FK, 7);
    settle();
    EXPECT(chat_debug_send_bar(&r, &retry) && retry);
    H->shot("fr027_02_retry");
    int sc = fake_core_sync_calls(FK);
    click_at(r.x + r.w / 2, r.y + r.h / 2);
    settle();
    EXPECT(fake_core_sync_calls(FK) == sc + 1 && !chat_debug_send_bar(NULL, NULL) && !cp_send_block_text());
    H->shot("fr027_03_released");
    fake_core_set_send_check(FK, CC_SEND_DENY_E2EE, false);
    settle();
    EXPECT(chat_debug_send_bar(NULL, &retry) && !retry && !strcmp(cp_send_block_text(), TR(convE2eeNotice)));
    H->shot("fr027_04_e2ee");
}

static const struct { const char *name; void (*fn)(void); } SCN[] = {
    { "t051_approve_all_edge", sc_approve_all_edge }, { "t041_dir", sc_dir }, { "t041_invites", sc_invites }, { "t041_join", sc_join }, { "t041_create", sc_create },
    { "t041_admin", sc_admin }, { "d15_bans", sc_bans }, { "t041_owner", sc_owner }, { "t041_member", sc_member }, { "t041_kicked", sc_kicked },
    { "t041_owner_leave", sc_owner_leave }, { "t041_info_panel", sc_info_panel }, { "t041_failures", sc_failures },
    { "t041_zh", sc_zh }, { "t041_privacy", sc_privacy }, { "t051_report_room", sc_report_room }, { "t051_member_menu", sc_member_menu }, { "t051_approve_all", sc_approve_all }, { "fr027_send_check", sc_send_check },
    { "rv1_member_message", sc_member_message }, { "rv2_member_click", sc_member_click }, { "rv4_avatars", sc_avatars },
};
int groups_scene_count(void) { return (int)(sizeof SCN / sizeof SCN[0]); }
const char *groups_scene_name(int i) { return SCN[i].name; }
void groups_scene_run(int i, const shot_host *h, struct fake_core *fk, struct bridge *br) {
    H = h;
    FK = fk;
    BR = br;
    SC = SCN[i].name;
    ui_lang lang0 = ui_i18n_lang();
    SCN[i].fn();
    ui_i18n_set_lang(lang0);
}
