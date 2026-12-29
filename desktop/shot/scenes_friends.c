/* cui_shot 场景（022 T040）：联系人、添加好友、好友申请、黑名单、用户资料（备注 / 拉黑 / 删除 / 发消息）、我的二维码、举报。
 * 夹具 t040.json（demo.json + "friends"），界面西语（最后一个场景中文）。截图放 docs/reviews/assets/2026-12-08-desktop-cui-t040-ui/。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "paths.h"
#include "platform/platform_common.h"
#include "bridge_friends.h"
#include "fake/fake_core.h"
#include "i18n/i18n.h"
#include "pages/pages.h"
#include "shot_host.h"
#include "ui/editor_view.h"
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
static bool click(const char *name) {
    cui_rect r;
    if (!friends_debug_rect(name, &r)) {
        fprintf(stderr, "  好友页没有控件 %s\n", name);
        return false;
    }
    click_at(r.x + r.w / 2, r.y + r.h / 2);
    return true;
}
static bool has(const char *name) { return friends_debug_rect(name, NULL); }
static void wait_s(float s) {
    for (float t = 0; t < s; t += 0.05f) H->frames(3);   /* 约 1/60 秒一帧：0.05 秒 ≈ 3 帧 */
}
static bool toast_is(const char *t) {
    const char *now = overlay_debug_toast(H->ui);
    if (now && !strcmp(now, t)) return true;
    fprintf(stderr, "  toast「%s」，期望「%s」\n", now ? now : "(无)", t);
    return false;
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
static ui_lang lang0;
static void es(void) {
    lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ES);
    bridge_relabel(BR);
    H->frames(10);
}
static void settle(void) { wait_s(0.6f); }
static void esc(void) {   /* 点弹窗外的遮罩：关当前弹窗（弹回上一层，同 ×） */
    click_at(6, 760);
}
static void wait_toast_gone(void) {
    for (int i = 0; i < 200 && overlay_debug_toast(H->ui); i++) H->frames(3);
}   /* 假核心 op_delay 0.2 秒；加载完成后再画一帧 */
static const vm_user *friend_(const char *uid) { return bridge_friend_find(BR, uid); }

/* 分组栏左上角菜单 → 联系人；搜索、没有匹配 */
static void sc_contacts(void) {
    es();
    settle();
    EXPECT(bridge_friend_requests_pending(BR) == 2);   /* 登录后拉过申请：菜单按钮红点 */
    H->shot("t040_01_rail_badge");
    click_at(4 + 34, 8 + 19);
    EXPECT(overlay_menu_open());
    H->shot("t040_02_menu");
    int k = overlay_debug_menu_find(TR(contactsTitle));
    EXPECT(k == 0);
    ov_place p = overlay_debug_menu_place();
    click_at(p.r.x + p.r.w / 2, p.r.y + 6 + 34 * k + 17);
    settle();
    EXPECT(page_friends_screen() == FR_SCR_CONTACTS);
    EXPECT(has("row:u-carlos-user") && has("row:u-jorge-user") && has("act:add") && has("act:requests"));
    EXPECT(!has("row:u-miguel-user"));   /* 第 6 行在列表可见区之外 */
    EXPECT(bridge_friends(BR)->count == 6);
    H->shot("t040_03_contacts");
    page_friends_set_text("vip", NULL, NULL, NULL, NULL);   /* 按备注搜 */
    H->frames(3);
    EXPECT(has("row:u-ana-user") && !has("row:u-carlos-user"));
    H->shot("t040_04_contacts_search");
    page_friends_set_text("zzz", NULL, NULL, NULL, NULL);
    H->frames(3);
    EXPECT(!has("row:u-ana-user"));
    H->shot("t040_05_contacts_nomatch");
    page_friends_set_text("lópez", NULL, NULL, NULL, NULL);   /* 按昵称搜 */
    H->frames(3);
    EXPECT(click("row:u-ana-user"));
    settle();
    EXPECT(page_friends_screen() == FR_SCR_PROFILE);
    H->shot("t040_06_profile");
    EXPECT(click("fr-pmsg"));   /* 发消息：已有私聊直接打开 */
    H->frames(3);
    EXPECT(page_friends_screen() == FR_SCR_NONE && !strcmp(bridge_current_room(BR), "u-ana"));
}

/* 收到的：同意、拒绝；发出的：撤回；新申请（WS）到来角标增加 */
static void sc_requests(void) {
    es();
    settle();
    page_friends_open(FR_SCR_REQUESTS);
    settle();
    EXPECT(has("acc:fr-in-1") && has("rej:fr-in-2"));
    H->shot("t040_07_requests_in");
    EXPECT(click("acc:fr-in-1"));
    EXPECT(bridge_friend_busy(BR, "fr-in-1"));   /* 在途：按钮禁用，不重复提交 */
    click("acc:fr-in-1");   /* 在途时再点：按钮禁用，不发第二次 */
    settle();
    EXPECT(fake_core_fr_calls(FK, "accept") == 1 && toast_is(TR(v4ContactsStatusAdded)));
    EXPECT(friend_("u-fernanda") != NULL && bridge_friend_requests_pending(BR) == 1);
    EXPECT(click("rej:fr-in-2"));
    settle();
    EXPECT(toast_is(TR(contactsStatusDeclined)) && bridge_friend_requests_pending(BR) == 0);
    H->shot("t040_08_requests_in_empty");
    EXPECT(fake_core_fr_incoming(FK, "fr-in-9", "u-gabriel", "Hola"));
    settle();
    EXPECT(bridge_friend_requests_pending(BR) == 1 && has("acc:fr-in-9"));
    cui_rect tab;
    EXPECT(friends_debug_rect("fr-rtab", &tab));
    click_at(tab.x + tab.w * 0.50f, tab.y + tab.h / 2);
    H->frames(3);
    EXPECT(has("wd:fr-out-1"));
    H->shot("t040_09_requests_out");
    EXPECT(click("wd:fr-out-1"));
    settle();
    EXPECT(toast_is(TR(contactsStatusWithdrawn)) && !has("wd:fr-out-1"));
    EXPECT(friends_debug_rect("fr-rtab", &tab));
    click_at(tab.x + tab.w * 0.84f, tab.y + tab.h / 2);
    H->frames(3);
    H->shot("t040_09b_requests_history");
    /* 处理一个已经不存在的申请：404 → 失败提示，只一个结果 */
    fake_core_fr_fail(FK, 1, CC_FAIL_NOT_FOUND, 404, 40404, NULL, NULL);
    EXPECT(friends_debug_rect("fr-rtab", &tab));   /* 内容变了，弹窗重新居中 */
    click_at(tab.x + tab.w * 0.16f, tab.y + tab.h / 2);
    H->frames(3);
    EXPECT(click("rej:fr-in-9"));
    settle();
    EXPECT(overlay_debug_toast(H->ui) != NULL);
    H->shot("t040_10_requests_failed");
}

/* 搜索添加：没找到、找到并发申请、已申请标签；验证消息带上 */
static void sc_add(void) {
    es();
    settle();
    page_friends_open(FR_SCR_ADD);
    H->frames(3);
    H->shot("t040_11_add_empty");
    {   /* 关键字超过 256 字节：提示、不截断后去搜 */
        static char big[300];
        memset(big, 'k', 257);
        big[257] = 0;
        page_friends_set_text(NULL, big, NULL, NULL, NULL);
        H->frames(2);
        EXPECT(click("fr-asearch"));
        H->frames(3);
        EXPECT(toast_is(TR(searchQueryTooLong)) && bridge_user_search_result(BR)->state == VM_LOAD_NONE);
        wait_toast_gone();
    }
    page_friends_set_text(NULL, "nadie", NULL, NULL, NULL);
    H->frames(2);
    EXPECT(click("fr-asearch"));
    settle();
    EXPECT(bridge_user_search_result(BR)->state == VM_LOAD_READY && bridge_user_search_result(BR)->count == 0);
    H->shot("t040_12_add_notfound");
    page_friends_set_text(NULL, "gabriel", "Hola, soy Chen", NULL, NULL);
    H->frames(2);
    EXPECT(click("fr-asearch"));
    settle();
    EXPECT(has("res:u-gabriel") && has("add:u-gabriel"));
    H->shot("t040_13_add_results");
    EXPECT(click("add:u-gabriel"));
    settle();
    EXPECT(fake_core_fr_calls(FK, "request") == 1 && toast_is(TR(contactsAddSent)));
    EXPECT(!has("add:u-gabriel"));   /* 变成“已申请” */
    H->shot("t040_14_add_sent");
    /* 失败：限流 */
    page_friends_set_text(NULL, "luis", NULL, NULL, NULL);
    H->frames(2);
    EXPECT(click("fr-asearch"));
    settle();
    EXPECT(!has("add:u-luis"));   /* 已拉黑的不给加 */
}

/* 名片链接导入：粘贴按钮读剪贴板、输入框里直接放链接，结果同搜索（只有一项）；无效链接给提示、404 走失败态 */
static void sc_add_card(void) {
    es();
    settle();
    page_friends_open(FR_SCR_ADD);
    H->frames(3);
    EXPECT(has("fr-apaste"));
    H->shot("t051_20_add_card_entry");
    ed_clipboard cb = ui_clipboard(NULL);
    cb.set_text(cb.user, "hola");
    EXPECT(click("fr-apaste"));
    H->frames(3);
    EXPECT(toast_is(TR(v4ContactsPasteCardInvalid)) && fake_core_fr_calls(FK, "qr_card") == 0);
    wait_toast_gone();
    cb.set_text(cb.user, "chatly://q/u-gabriel?from=qr");
    EXPECT(click("fr-apaste"));
    settle();
    EXPECT(fake_core_fr_calls(FK, "qr_card") == 1 && bridge_user_search_result(BR)->state == VM_LOAD_READY);
    EXPECT(has("res:u-gabriel") && has("add:u-gabriel"));
    H->shot("t051_21_add_card_result");
    EXPECT(click("add:u-gabriel"));
    settle();
    EXPECT(fake_core_fr_calls(FK, "request") == 1 && toast_is(TR(contactsAddSent)));
    wait_toast_gone();
    page_friends_set_text(NULL, "https://chatly.me/q/zzz-nadie", NULL, NULL, NULL);   /* 输入框里的链接：按名片查，404 */
    H->frames(2);
    EXPECT(click("fr-asearch"));
    settle();
    EXPECT(fake_core_fr_calls(FK, "qr_card") == 2 && fake_core_fr_calls(FK, "search") == 0 && bridge_user_search_result(BR)->state == VM_LOAD_FAILED);
    H->shot("t051_22_add_card_notfound");
}

/* 资料页：备注上限 24（超出提示且不提交）、保存、清除 */
static void sc_remark(void) {
    es();
    settle();
    EXPECT(page_friends_open_profile("u-miguel-user"));
    settle();
    page_friends_set_text(NULL, NULL, NULL, "1234567890123456789012345", NULL);   /* 25 个字符 */
    H->frames(3);
    H->shot("t040_15_remark_too_long");
    EXPECT(click("fr-rsave"));
    H->frames(2);
    EXPECT(fake_core_fr_calls(FK, "remark") == 0 && overlay_debug_toast(H->ui) == NULL);   /* 按钮禁用：也不走到 bridge 拒绝 */
    page_friends_set_text(NULL, NULL, NULL, "  Cliente  ñandú 24 car.x", NULL);   /* 去首尾空白后 22 个 */
    H->frames(3);
    fake_core_set_op_delay(FK, 3);   /* 拉长在途：回车时一定还在途 */
    EXPECT(click("fr-rsave"));
    EXPECT(bridge_friend_busy(BR, "u-miguel-user"));
    page_friends_set_text(NULL, NULL, NULL, "Otro", NULL);   /* 在途时改了再按回车：不提交、不弹“操作未完成” */
    H->frames(2);
    EXPECT(click("fr-remark"));
    cui_input_key(H->ui, CUI_KEY_ENTER, true, 0);
    H->frames(1);
    cui_input_key(H->ui, CUI_KEY_ENTER, false, 0);
    H->frames(2);
    if (overlay_debug_toast(H->ui)) fprintf(stderr, "  toast「%s」\n", overlay_debug_toast(H->ui));
    EXPECT(overlay_debug_toast(H->ui) == NULL && bridge_friend_busy(BR, "u-miguel-user"));
    wait_s(3.2f);
    fake_core_set_op_delay(FK, 0.2);
    EXPECT(fake_core_fr_calls(FK, "remark") == 1);
    page_friends_set_text(NULL, NULL, NULL, "  Cliente  ñandú 24 car.x", NULL);
    H->frames(2);
    const vm_user *u = friend_("u-miguel-user");
    EXPECT(u && u->remark && !strcmp(u->remark, "Cliente  ñandú 24 car.x"));
    H->shot("t040_16_remark_saved");
    page_friends_set_text(NULL, NULL, NULL, "", NULL);
    H->frames(3);
    EXPECT(click("fr-rsave"));
    settle();
    u = friend_("u-miguel-user");
    EXPECT(u && !u->remark && !strcmp(u->display_name, "miguel"));
}

/* 拉黑（二次确认）→ 黑名单 → 解除；删除好友（二次确认） */
static void sc_block_delete(void) {
    es();
    settle();
    EXPECT(page_friends_open_profile("u-carlos-user"));
    settle();
    EXPECT(click("act:block"));
    H->frames(3);
    H->shot("t040_17_block_confirm");
    EXPECT(dialog_ok());
    settle();
    EXPECT(fake_core_fr_calls(FK, "block") == 1 && bridge_user_blocked(BR, "u-carlos-user") == 1);
    EXPECT(has("act:unblock"));
    H->shot("t040_18_profile_blocked");
    page_friends_open(FR_SCR_BLOCKED);
    settle();
    EXPECT(has("unb:u-carlos-user") && has("unb:u-promo") && has("unb:u-luis"));
    H->shot("t040_19_blocked");
    EXPECT(click("unb:u-promo"));
    H->frames(3);
    EXPECT(dialog_ok());
    settle();
    EXPECT(!has("unb:u-promo") && fake_core_fr_calls(FK, "unblock") == 1);
    EXPECT(page_friends_open_profile("u-sofia-user"));
    settle();
    EXPECT(click("act:delete"));
    H->frames(3);
    H->shot("t040_20_delete_confirm");
    EXPECT(dialog_ok());
    settle();
    EXPECT(fake_core_fr_calls(FK, "delete") == 1 && !friend_("u-sofia-user"));
    EXPECT(page_friends_screen() == FR_SCR_NONE);   /* 已不是好友：资料页关掉 */
}

static chat_file_ops qr_ops;
static const chat_file_ops *qr_prev;
static char qr_path[1024];
static bool qr_save_as(const char *name, char *out, size_t cap) {
    (void)name;
    if (!qr_path[0]) return false;
    snprintf(out, cap, "%s", qr_path);
    return true;
}
void shot_qr_save_begin(const char *path) {
    if (!qr_prev) qr_prev = page_chat_file_ops();
    qr_ops = *qr_prev;
    qr_ops.save_as = qr_save_as;
    snprintf(qr_path, sizeof qr_path, "%s", path ? path : "");
    page_chat_set_file_ops(&qr_ops);
}
void shot_qr_save_end(void) {
    if (qr_prev) page_chat_set_file_ops(qr_prev);
    qr_prev = NULL;
}
bool shot_file_is_png(const char *path) {
    FILE *f = fopen(path, "rb");
    unsigned char m[8] = { 0 };
    bool ok = f && fread(m, 1, 8, f) == 8 && m[0] == 0x89 && m[1] == 'P' && m[2] == 'N' && m[3] == 'G';
    if (f) fclose(f);
    return ok;
}

/* 我的二维码：生成、复制链接、重置换新码、保存为图片 */
static void sc_qr(void) {
    es();
    settle();
    page_friends_open(FR_SCR_QR);
    settle();
    const vm_my_qr *q = bridge_my_qr(BR);
    EXPECT(q->state == VM_LOAD_READY && q->content);
    char first[256];
    snprintf(first, sizeof first, "%s", q->content ? q->content : "");
    H->shot("t040_21_qr");
    {   /* 保存为图片：取消不写文件也不提示；确认写 PNG 并提示 */
        char dir[900] = ".", p[1000];
        chatly_exe_dir(dir, sizeof dir);
        snprintf(p, sizeof p, "%s/qr_save_shot", dir);
        remove(p);
        shot_qr_save_begin(NULL);
        EXPECT(click("fr-qsave"));
        H->frames(3);
        EXPECT(!shot_file_is_png(p) && !toast_is(TR(v4QrSaved)));
        shot_qr_save_begin(p);   /* 没带扩展名：补 .png */
        EXPECT(click("fr-qsave"));
        H->frames(3);
        strcat(p, ".png");
        EXPECT(shot_file_is_png(p) && toast_is(TR(v4QrSaved)));
        remove(p);
        shot_qr_save_end();
        wait_toast_gone();
    }
    EXPECT(click("fr-qreset"));   /* 重置要二次确认：取消不重置 */
    H->frames(3);
    EXPECT(overlay_is_open() && fake_core_fr_calls(FK, "qr_reset") == 0);
    H->shot("t040_33_qr_reset_confirm");
    cui_rect card, ok, cancel, check;
    overlay_debug_dialog_rects(&card, &ok, &cancel, &check);
    click_at(cancel.x + cancel.w / 2, cancel.y + cancel.h / 2);
    settle();
    EXPECT(fake_core_fr_calls(FK, "qr_reset") == 0);
    EXPECT(click("fr-qreset"));
    H->frames(3);
    EXPECT(dialog_ok());
    settle();
    q = bridge_my_qr(BR);
    EXPECT(q->content && strcmp(q->content, first) != 0 && fake_core_fr_calls(FK, "qr_reset") == 1);
    EXPECT(toast_is(TR(v4GrpResetDone)));   /* 成功提示 */
    wait_toast_gone();
    EXPECT(click("fr-qcopy"));
    H->frames(2);
    EXPECT(toast_is(TR(v4GrpLinkCopied)));
    /* 内容 ≥512 字节也照常编码（不再被固定缓冲区挡掉）；编不进二维码时明确提示 */
    static char longc[3001];
    memcpy(longc, "https://chatly.me/u/qr/", 23);
    memset(longc + 23, 'a', 600 - 23);
    longc[600] = 0;
    fake_core_fr_set_qr_content(FK, longc);
    EXPECT(click("fr-qreset"));
    H->frames(3);
    EXPECT(dialog_ok());
    settle();
    EXPECT(bridge_my_qr(BR)->content && strlen(bridge_my_qr(BR)->content) == 600 && !has("fr-qr-bad"));
    memset(longc + 23, 'b', sizeof longc - 24);
    longc[sizeof longc - 1] = 0;
    fake_core_fr_set_qr_content(FK, longc);
    wait_toast_gone();
    EXPECT(click("fr-qreset"));
    H->frames(3);
    EXPECT(dialog_ok());
    settle();
    EXPECT(has("fr-qr-bad"));
    H->shot("t040_34_qr_too_long");
    fake_core_fr_set_qr_content(FK, NULL);
}

/* 举报：原因必选、说明必填、截图上限 4（同核心与 iOS）不静默丢、附带最近消息 */
static int pick_n = 2;
static int fake_pick(char ***out) {
    char **p = calloc((size_t)pick_n, sizeof *p);
    if (!p) return -1;
    for (int i = 0; i < pick_n; i++) {
        p[i] = malloc(64);
        snprintf(p[i], 64, "/fake/shots/captura-%d.png", i + 1);
    }
    *out = p;
    return pick_n;
}
static void fake_pick_free(char **p, int n) {
    for (int i = 0; i < n; i++) free(p[i]);
    free(p);
}
/* 混合选择：图片、视频、超大、读不了 */
static const char *const MIXED[] = { "/fake/shots/a.png", "/fake/shots/clip.mp4", "/fake/shots/big.JPG", "/fake/shots/gone.png", "/fake/shots/b.webp" };
static int fake_pick_mixed(char ***out) {
    int n = (int)(sizeof MIXED / sizeof MIXED[0]);
    char **p = calloc((size_t)n, sizeof *p);
    if (!p) return -1;
    for (int i = 0; i < n; i++) {
        size_t k = strlen(MIXED[i]);
        p[i] = malloc(k + 1);
        if (p[i]) memcpy(p[i], MIXED[i], k + 1);
    }
    *out = p;
    return n;
}
static int fake_kind(const char *path, int64_t *size) {
    *size = strstr(path, "big") ? ((int64_t)11 << 20) : 1000;
    return strstr(path, "gone") ? PLAT_FILE_NONE : PLAT_FILE_REGULAR;
}
static void sc_report(void) {
    es();
    settle();
    page_friends_set_picker(fake_pick, fake_pick_free);
    EXPECT(page_friends_open_profile("u-ana-user"));
    settle();
    EXPECT(click("act:report"));
    H->frames(3);
    EXPECT(page_friends_screen() == FR_SCR_REPORT);
    H->shot("t040_22_report_empty");
    EXPECT(click("fr-rp-submit"));   /* 没选原因：按钮禁用 */
    EXPECT(fake_core_fr_calls(FK, "report") == 0);
    page_friends_report_set(1, true);
    H->frames(2);
    EXPECT(click("fr-rp-submit"));   /* 没填说明：提示，不提交 */
    H->frames(2);
    EXPECT(fake_core_fr_calls(FK, "report") == 0 && overlay_debug_toast(H->ui) == NULL);   /* 界面先拦，不交给核心去拒 */
    H->shot("t040_23_report_invalid");
    pick_n = 3;
    EXPECT(click("fr-rp-add"));
    EXPECT(page_friends_report_shots() == 3);
    EXPECT(click("fr-rp-add"));   /* 只能再加 1 张：其余提示，不静默丢 */
    EXPECT(page_friends_report_shots() == BRIDGE_REPORT_SHOTS_MAX && toast_is(TR(reportScreenshotLimit)));
    EXPECT(click("shotrm0"));
    EXPECT(page_friends_report_shots() == 3);
    page_friends_set_text(NULL, NULL, NULL, NULL, "Me pidió un depósito por adelantado");
    H->frames(3);
    H->shot("t040_24_report_filled");
    EXPECT(click("fr-rp-submit"));
    settle();
    const fake_fr_report *r = fake_core_fr_last_report(FK);
    EXPECT(r->calls == 1 && r->nshots == 3 && r->recent && !strcmp(r->reason, "fraud") && !strcmp(r->target, "u-ana-user"));
    EXPECT(!strcmp(r->room, "u-ana"));
    H->shot("t040_25_report_done");
    EXPECT(has("fr-rp-ok") && click("fr-rp-ok"));   /* 完成：回到资料页（从资料页发起的） */
    EXPECT(page_friends_screen() == FR_SCR_PROFILE);
    page_friends_set_picker(NULL, NULL);
}

/* 举报复核：只收图片、逐张指明不能用的原因；说明上限 500 带计数；核心 / 服务端给的原因照原话显示；取消回资料页 */
static void sc_report_checks(void) {
    es();
    settle();
    page_friends_set_picker(fake_pick_mixed, fake_pick_free);
    page_friends_set_shot_kind(fake_kind);
    EXPECT(page_friends_open_profile("u-ana-user"));
    settle();
    EXPECT(click("act:report"));
    H->frames(3);
    EXPECT(click("fr-rp-add"));
    EXPECT(page_friends_report_shots() == 2);   /* a.png、b.webp */
    char want[200];
    snprintf(want, sizeof want, "#2 clip.mp4: %s (+2)", TR(mediaFailureMimeNotAllowed));
    EXPECT(toast_is(want));
    H->shot("t040_35_report_bad_files");
    wait_toast_gone();
    EXPECT(bridge_report_shot_ok("x.PNG") && bridge_report_shot_ok("a.b/c.jpeg") && !bridge_report_shot_ok("c.mov") &&
           !bridge_report_shot_ok("noext") && !bridge_report_shot_ok("dir.png/file") && !bridge_report_shot_ok("x."));
    /* 说明 501 个字符：提示、计数变红、不能提交 */
    static char longd[501 * 2 + 1];
    for (int i = 0; i < 501; i++) memcpy(longd + i * 2, "ñ", 2);
    longd[501 * 2] = 0;
    page_friends_set_text(NULL, NULL, NULL, NULL, longd);
    page_friends_report_set(3, true);
    H->frames(3);
    H->shot("t040_36_report_detail_long");
    EXPECT(click("fr-rp-submit"));
    H->frames(2);
    EXPECT(fake_core_fr_last_report(FK)->calls == 0);
    page_friends_set_text(NULL, NULL, NULL, NULL, longd + 2);   /* 500 个：可以提交 */
    H->frames(2);
    fake_core_fr_fail(FK, 1, CC_FAIL_UNKNOWN, 400, 40001, "请至少附一张截图", NULL);
    EXPECT(click("fr-rp-submit"));
    settle();
    char reason[200];
    TRF(reason, contactsErrorRejectedWithReason, UI_ARG_STR("reason", "请至少附一张截图"));
    EXPECT(fake_core_fr_last_report(FK)->calls == 1 && toast_is(reason));
    EXPECT(click("fr-rp-cancel"));   /* 取消：回资料页，再关：关闭（资料页是从外面直接打开的） */
    EXPECT(page_friends_screen() == FR_SCR_PROFILE);
    esc();
    EXPECT(page_friends_screen() == FR_SCR_NONE);
    page_friends_set_picker(NULL, NULL);
    page_friends_set_shot_kind(NULL);
}

/* 返回栈：联系人 → 资料 → 举报 → 关 → 资料 → 关 → 联系人 → 关；联系人 → 资料 → 删除好友 → 联系人 → 关 */
static void sc_nav(void) {
    es();
    settle();
    page_friends_open(FR_SCR_CONTACTS);
    settle();
    page_friends_set_text("carlos", NULL, NULL, NULL, NULL);
    H->frames(3);
    EXPECT(click("row:u-carlos-user"));
    settle();
    EXPECT(page_friends_screen() == FR_SCR_PROFILE);
    EXPECT(click("act:report"));
    H->frames(3);
    EXPECT(page_friends_screen() == FR_SCR_REPORT);
    esc();
    EXPECT(page_friends_screen() == FR_SCR_PROFILE);
    esc();
    EXPECT(page_friends_screen() == FR_SCR_CONTACTS);
    esc();
    EXPECT(page_friends_screen() == FR_SCR_NONE);
    /* 从头打开（菜单）时清空返回栈：联系人 → 资料后直接打开申请页，关掉不回到资料 / 联系人 */
    page_friends_open(FR_SCR_CONTACTS);
    settle();
    page_friends_set_text("carlos", NULL, NULL, NULL, NULL);
    H->frames(3);
    EXPECT(click("row:u-carlos-user"));
    settle();
    page_friends_open(FR_SCR_REQUESTS);
    settle();
    esc();
    EXPECT(page_friends_screen() == FR_SCR_NONE);
    for (int i = 0; i < 10; i++) {   /* 反复在开着时从头打开：返回栈不累积（否则栈满后子页弹不回来） */
        page_friends_open(FR_SCR_CONTACTS);
        H->frames(3);
        page_friends_open(FR_SCR_REQUESTS);
        H->frames(3);
        esc();
    }
    page_friends_open(FR_SCR_CONTACTS);
    settle();
    page_friends_set_text("carlos", NULL, NULL, NULL, NULL);
    H->frames(3);
    EXPECT(click("row:u-carlos-user"));
    settle();
    esc();
    EXPECT(page_friends_screen() == FR_SCR_CONTACTS);
    esc();
    EXPECT(page_friends_screen() == FR_SCR_NONE);
    page_friends_open(FR_SCR_CONTACTS);
    settle();
    page_friends_set_text("carlos", NULL, NULL, NULL, NULL);
    H->frames(3);
    EXPECT(click("row:u-carlos-user"));
    settle();
    EXPECT(click("act:delete"));
    H->frames(3);
    EXPECT(dialog_ok());
    settle();
    EXPECT(!friend_("u-carlos-user") && page_friends_screen() == FR_SCR_CONTACTS);   /* 删除后回到联系人 */
    esc();
    EXPECT(page_friends_screen() == FR_SCR_NONE);   /* 不会再弹回联系人 */
}

/* 发消息等私聊：关弹窗 / 换会话作废等待，私聊不顶掉当前会话；10 秒没出现提示“操作未完成” */
static void sc_wait_chat(void) {
    es();
    settle();
    page_friends_open(FR_SCR_REQUESTS);
    settle();
    EXPECT(click("acc:fr-in-1"));   /* u-fernanda 成为好友（会话列表里没有与她的私聊） */
    settle();
    EXPECT(friend_("u-fernanda") != NULL);
    app_open_chat("u-ana");
    H->frames(3);
    EXPECT(page_friends_open_profile("u-fernanda"));
    settle();
    EXPECT(click("fr-pmsg"));
    settle();
    EXPECT(fake_core_fr_calls(FK, "chat") == 1 && page_friends_waiting_chat());
    esc();   /* 关掉弹窗：等待作废 */
    H->frames(2);
    EXPECT(!page_friends_waiting_chat());
    wait_s(10.5f);
    EXPECT(overlay_debug_toast(H->ui) == NULL && !strcmp(bridge_current_room(BR), "u-ana"));
    EXPECT(page_friends_open_profile("u-fernanda"));
    settle();
    EXPECT(click("fr-pmsg"));
    H->frames(2);
    app_open_chat("u-miguel");   /* 结果到之前换了会话：到了也不打开、不提示 */
    settle();
    EXPECT(!page_friends_waiting_chat() && !strcmp(bridge_current_room(BR), "u-miguel"));
    EXPECT(page_friends_open_profile("u-fernanda"));
    settle();
    EXPECT(click("fr-pmsg"));
    settle();
    EXPECT(page_friends_waiting_chat());
    wait_s(10.5f);   /* 一直没出现：提示没完成（不是“已刷新”） */
    EXPECT(!page_friends_waiting_chat() && toast_is(TR(contactsErrorUnexpected)));
    EXPECT(!strcmp(bridge_current_room(BR), "u-miguel"));
    /* 私聊会出现在列表里（假核心让它返回已有的会话 u-carlos）：作废后结果到了也不打开；没作废时打开并关掉弹窗 */
    fake_core_fr_set_chat_room(FK, "u-fernanda", "u-carlos");
    EXPECT(page_friends_open_profile("u-fernanda"));
    settle();
    EXPECT(click("fr-pmsg"));
    H->frames(2);
    app_open_chat("u-sofia");
    settle();
    EXPECT(!strcmp(bridge_current_room(BR), "u-sofia") && !page_friends_waiting_chat());
    EXPECT(page_friends_open_profile("u-fernanda"));
    settle();
    EXPECT(click("fr-pmsg"));
    settle();
    EXPECT(!strcmp(bridge_current_room(BR), "u-carlos") && page_friends_screen() == FR_SCR_NONE && !page_friends_waiting_chat());
}

/* 截断提示（申请）；黑名单未加载时资料页不按“未拉黑”显示，失败可重试 */
static void sc_trunc_blocked(void) {
    es();
    fake_core_fr_set_truncated(FK, 'r', true);
    settle();
    page_friends_open(FR_SCR_REQUESTS);
    settle();
    EXPECT(bridge_friend_requests(BR)->truncated);
    H->shot("t040_37_requests_truncated");
    fake_core_fr_set_truncated(FK, 'r', false);
    fake_core_fr_fail_loads(FK, 1, CC_FAIL_OFFLINE, 0);
    EXPECT(page_friends_open_profile("u-ana-user"));   /* 资料页触发黑名单加载，失败 */
    settle();
    EXPECT(bridge_user_blocked(BR, "u-ana-user") == -1 && has("act:blk-state") && !has("act:block") && !has("act:unblock"));
    H->shot("t040_38_profile_blocked_unknown");
    EXPECT(click("act:blk-state"));   /* 重试 */
    settle();
    EXPECT(bridge_user_blocked(BR, "u-ana-user") == 0 && has("act:block") && !has("act:blk-state"));
}

/* 失败：加载失败与重试；结果不确定时刷新并提示；切账号清掉弹窗 */
static void sc_failures(void) {
    es();
    fake_core_fr_fail_loads(FK, 3, CC_FAIL_OFFLINE, 0);
    settle();
    page_friends_open(FR_SCR_CONTACTS);
    settle();
    EXPECT(bridge_friends(BR)->state == VM_LOAD_FAILED && has("fr-retry"));
    H->shot("t040_26_contacts_failed");
    EXPECT(click("fr-retry"));
    settle();
    EXPECT(bridge_friends(BR)->state == VM_LOAD_READY);
    int before = fake_core_fr_calls(FK, "friends_load");
    EXPECT(page_friends_open_profile("u-jorge-user"));
    settle();
    fake_core_fr_fail(FK, 1, CC_FAIL_TIMEOUT, 0, 0, NULL, NULL);
    page_friends_set_text(NULL, NULL, NULL, "Jorge MX", NULL);
    H->frames(2);
    EXPECT(click("fr-rsave"));
    settle();
    EXPECT(toast_is(TR(contactsErrorUncertain)));
    EXPECT(fake_core_fr_calls(FK, "friends_load") > before);   /* 结果不确定：重取好友 */
    H->shot("t040_27_uncertain");
    int loads = fake_core_fr_calls(FK, "friends_load");
    bridge_account_reset(BR);   /* 切账号：视图清空、弹窗关闭，下一帧按新账号重新拉 */
    page_friends_reset();
    EXPECT(bridge_friends(BR)->state == VM_LOAD_NONE && bridge_friends(BR)->count == 0);
    H->frames(3);
    EXPECT(page_friends_screen() == FR_SCR_NONE && fake_core_fr_calls(FK, "friends_load") == loads + 1);
}

/* 会话资料面板（私聊）：举报 / 删除好友两行交给 friends.c；删除后只剩举报，举报进举报页 */
static int panel_row(const char *title) {
    const char *t[8];
    int n = info_debug_rows(t, NULL, 8);
    for (int i = 0; i < n; i++)
        if (!strcmp(t[i], title)) return i;
    return -1;
}
static void sc_info_panel(void) {
    es();
    settle();
    app_open_chat("u-sofia");
    app_set_info_open(true);
    H->frames(6);
    int rep = panel_row(TR(v4ContactsReport)), del = panel_row(TR(contactsDeleteFriend));
    EXPECT(rep >= 0 && del == rep + 1);
    H->shot("t040_30_info_panel_actions");
    if (del >= 0) {
        cui_rect r = info_debug_row_rect(del);
        click_at(r.x + r.w / 2, r.y + r.h / 2);
    }
    EXPECT(overlay_is_open() && page_friends_screen() == FR_SCR_PROFILE);   /* 资料页 + 删除二次确认 */
    H->shot("t040_31_info_panel_delete_confirm");
    EXPECT(dialog_ok());
    settle();
    EXPECT(fake_core_fr_calls(FK, "delete") == 1 && !friend_("u-sofia-user") && page_friends_screen() == FR_SCR_NONE);
    H->frames(3);
    EXPECT(panel_row(TR(contactsDeleteFriend)) < 0);   /* 已不是好友：只剩举报 */
    rep = panel_row(TR(v4ContactsReport));
    EXPECT(rep >= 0);
    if (rep >= 0) {
        cui_rect r = info_debug_row_rect(rep);
        click_at(r.x + r.w / 2, r.y + r.h / 2);
    }
    EXPECT(page_friends_screen() == FR_SCR_REPORT && has("fr-rp-submit"));
    H->shot("t040_32_info_panel_report");
}

/* 会话资料面板的备注行（反馈 2026-12-15）：好友恒有可点的备注行，点击进好友资料页的备注输入；自己 / 收藏夹不给可点行 */
static int panel_row_sub(const char *sub, const char **title) {
    const char *t[10], *u[10];
    int n = info_debug_rows(t, u, 10);
    for (int i = 0; i < n; i++)
        if (!strcmp(u[i], sub)) { if (title) *title = t[i]; return i; }
    return -1;
}
static void sc_info_remark(void) {
    es();
    settle();
    app_open_chat("u-sofia");
    app_set_info_open(true);
    H->frames(6);
    const char *title = NULL;
    int rr = panel_row_sub(TR(v4ContactsRemarkLabel), &title);
    EXPECT(rr >= 0 && title != NULL);
    H->shot("t040_33_info_remark_row");
    if (rr >= 0) {
        cui_rect r = info_debug_row_rect(rr);
        click_at(r.x + r.w / 2, r.y + r.h / 2);
    }
    EXPECT(page_friends_screen() == FR_SCR_PROFILE && has("fr-remark"));   /* 进入好友资料页，备注输入可用 */
    H->shot("t040_34_info_remark_profile");
}

/* 中文：联系人与申请 */
static void sc_zh(void) {
    settle();
    page_friends_open(FR_SCR_CONTACTS);
    settle();
    H->shot("t040_28_contacts_zh");
    page_friends_open(FR_SCR_REQUESTS);
    settle();
    H->shot("t040_29_requests_zh");
}

/* 好友相关行显示头像图片：联系人（carlos 的 object key）、搜索结果（gabriel）、好友申请（fernanda）、黑名单（luis，只有 avatar_url）；
 * 没有来源的行（如 Lucía、Roberto）仍是首字母 */
static void sc_avatars(void) {
    es();
    char dir[1024] = ".", idir[1100];
    chatly_exe_dir(dir, sizeof dir);
    snprintf(idir, sizeof idir, "%s/fixtures/images", dir);
    fake_images *fi = fake_images_create(idir, 0);
    imgcache_source isrc;
    fake_images_source(fi, &isrc);
    imgcache_init(H->ui, &isrc, 0);
    imgcache_set_account(bridge_self_id(BR));
    settle();
    const vm_user *c = friend_("u-carlos-user");
    EXPECT(c && c->avs.kind == CC_IMAGE_USER_AVATAR && !strcmp(c->avs.key, "viewer-parcel.png"));
    page_friends_open(FR_SCR_CONTACTS);
    settle();
    cc_image_ref cref = { CC_IMAGE_USER_AVATAR, "u-carlos-user", "viewer-parcel.png", BRIDGE_AVATAR_MAX_PX, 0 };
    EXPECT(imgcache_debug_state(&cref, NULL, NULL) == IMGCACHE_READY);
    H->shot("t040_avatars_01_contacts");
    page_friends_open(FR_SCR_ADD);
    page_friends_set_text(NULL, "gabriel", NULL, NULL, NULL);
    H->frames(2);
    EXPECT(click("fr-asearch"));
    settle();
    EXPECT(has("res:u-gabriel") && bridge_user_search_result(BR)->items[0].avs.kind != 0);
    cc_image_ref gref = { CC_IMAGE_USER_AVATAR, "u-gabriel", "face.png", BRIDGE_AVATAR_MAX_PX, 0 };
    EXPECT(imgcache_debug_state(&gref, NULL, NULL) == IMGCACHE_READY);
    H->shot("t040_avatars_02_add_results");
    page_friends_open(FR_SCR_REQUESTS);
    settle();
    cc_image_ref fref = { CC_IMAGE_USER_AVATAR, "u-fernanda", "bands.png", BRIDGE_AVATAR_MAX_PX, 0 };
    EXPECT(imgcache_debug_state(&fref, NULL, NULL) == IMGCACHE_READY);
    H->shot("t040_avatars_03_requests");
    page_friends_open(FR_SCR_BLOCKED);
    settle();
    {
        const vm_blocked *bl = bridge_blocked_users(BR);
        int with = 0;
        for (int i = 0; i < bl->count; i++) with += bl->items[i].avs.kind != 0;
        EXPECT(bl->count == 2 && with == 1);   /* luis 有头像（只有 url）；promo 没有来源 */
    }
    cc_image_ref lref = { CC_IMAGE_USER_AVATAR, "u-luis", "url:https://example.invalid/avatars/alpha.png", BRIDGE_AVATAR_MAX_PX, 0 };
    EXPECT(imgcache_debug_state(&lref, NULL, NULL) == IMGCACHE_READY);
    H->shot("t040_avatars_04_blocked");
    imgcache_shutdown();
    fake_images_destroy(fi);
}

static const struct { const char *name; void (*fn)(void); } SCN[] = {
    { "t040_contacts", sc_contacts }, { "t040_requests", sc_requests }, { "t040_add", sc_add }, { "t051_add_card", sc_add_card },
    { "t040_remark", sc_remark }, { "t040_block_delete", sc_block_delete }, { "t040_qr", sc_qr },
    { "t040_report", sc_report }, { "t040_failures", sc_failures }, { "t040_info_panel", sc_info_panel }, { "t040_info_remark", sc_info_remark },
    { "t040_report_checks", sc_report_checks }, { "t040_nav", sc_nav }, { "t040_wait_chat", sc_wait_chat },
    { "t040_trunc_blocked", sc_trunc_blocked }, { "t040_zh", sc_zh }, { "t040_avatars", sc_avatars },
};
int friends_scene_count(void) { return (int)(sizeof SCN / sizeof SCN[0]); }
const char *friends_scene_name(int i) { return SCN[i].name; }
void friends_scene_run(int i, const shot_host *h, struct fake_core *fk, struct bridge *br) {
    H = h;
    FK = fk;
    BR = br;
    SC = SCN[i].name;
    lang0 = ui_i18n_lang();
    SCN[i].fn();
    ui_i18n_set_lang(lang0);
}
