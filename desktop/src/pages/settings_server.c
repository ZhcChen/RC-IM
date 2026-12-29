/* 设置里依赖服务端保存的页（022 T050 服务端部分）：通知（私聊 / 群聊开关、预览、一键重置）、隐私（可见性规则、按手机号找到我、
 * 例外名单、已读回执、隐私政策入口）、翻译（自动翻译、目标语言、不翻译的语言）、隐私政策正文。
 * 字段与交互对照 iOS V4PrivacyContent / V4NotificationsContent / V4AutoTranslateContent / V4PrivacyExceptionsPage。
 * 数据经 bridge_usersettings（核心缓存 + 乐观更新）：修改立即显示新值，在途字段旁显示“保存中…”，失败回滚并提示；
 * 老服务端不支持（supported = 0）时这些入口与开关整体隐藏。 */
#include "settings_internal.h"
#include "bridge_friends.h"
#include "bridge_usersettings.h"
#include "i18n/i18n.h"
#include "theme/palette.h"
#include "theme/typography.h"
#include "ui/controls.h"
#include "ui/geom.h"
#include "ui/icon.h"
#include "ui/overlay.h"
#include "ui/text.h"
#include "ui/widgets.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SET_W 420.0f
#define TAG_US_RESET 740

static int open_pick = -1;        /* 隐私页展开的单选（0 手机号 1 最后上线 2 加好友 3 拉群），-1 无 */
static bool tr_target_open;       /* 翻译页：目标语言展开 */
static int exc_rule;              /* 例外名单页的规则（1..3） */
static bool pick_allow;           /* 选人页：选“总是允许”还是“从不允许”那张表 */
static char draft[BUS_EXC_MAX][BUS_ID_LEN];
static int ndraft;

static bridge *BR(void) { return g_ui.b; }

bool set_server_ok(void) { return bridge_us_supported(BR()) && bridge_us(BR())->supported != 0; }

/* ------------------------------------------------------------------ 公共 */
void set_server_enter(int page) {
    open_pick = -1;
    tr_target_open = false;
    if (page == SET_PRIVACY_POLICY) bridge_us_policy_load(BR(), ui_lang_code(ui_i18n_lang()));
}
void set_server_reset(void) {
    open_pick = -1;
    tr_target_open = false;
    exc_rule = 0;
    ndraft = 0;
}

/* 每帧（设置打开时）：保证设置已拉取、取走命令结果给提示 */
void set_server_poll(void) {
    if (!set_server_ok()) return;
    bridge_us_ensure(BR());
    bridge_us_result r;
    while (bridge_us_take_result(BR(), &r)) {
        if (r.status == BRIDGE_RES_OK && r.op == BUS_OP_NOTIF_RESET) overlay_toast(TR(v4NotificationsResetDone), 0);
        else if (r.status == BRIDGE_RES_FAILED) overlay_toast(TR(usSaveFailed), 0);
    }
    ov_result res;
    while (overlay_take_tag(TAG_US_RESET, &res))
        if (res.id == OV_DLG_OK && !bridge_us_notif_reset(BR())) overlay_toast(TR(usSaveFailed), 0);
}

static void text_line(cui_ctx *ui, const char *t, cui_color c) {
    cui_row(ui, .width = CUI_FILL, .pad_left = 22, .pad_right = 22, .pad_top = 10, .pad_bottom = 10) {
        cui_text_ex(ui, t, &(cui_text_opts){ .font = F_REG, .size = 14, .color = c, .width = CUI_FILL });
    }
}

/* 设置还没就绪时的占位（加载中 / 失败重试）；就绪（可显示开关）返回 true */
static bool gate(cui_ctx *ui) {
    const vm_usersettings *v = bridge_us(BR());
    if (v->supported == 1) return true;
    if (v->state == VM_LOAD_FAILED) {
        text_line(ui, TR(meLoadFailed), P.text2);
        cui_row(ui, .width = CUI_FILL, .pad_left = 22, .pad_bottom = 8) {
            if (set_btn(ui, "us:retry", TR(meRetry), "dpRefresh", UI_BTN_TEXT, false)) bridge_us_reload(BR());
        }
    } else {
        cui_row(ui, .width = CUI_FILL, .pad_left = 22, .pad_top = 10, .pad_bottom = 10) { ui_loading(ui, "us:loading", TR(meLoading), 22); }
    }
    return false;
}

static void label_pending(char *out, size_t cap, const char *label, bool pending) {
    if (pending) snprintf(out, cap, "%s · %s", label, TR(meSaving));
    else snprintf(out, cap, "%s", label);
}
/* 开关行（改动乐观显示；在途时标签带“保存中…”） */
static void us_switch(cui_ctx *ui, const char *id, const char *label, bool val, unsigned bit, const char *key) {
    const vm_usersettings *v = bridge_us(BR());
    char l[300];
    label_pending(l, sizeof l, label, (v->pending & bit) != 0);
    bool on = val;
    cui_column(ui, .width = CUI_FILL, .pad_left = 12, .pad_right = 12) {
        if (ui_switch_row(ui, id, l, &on, false) && !bridge_us_patch_bool(BR(), key, on)) overlay_toast(TR(usSaveFailed), 0);
        set_dbg_put(id, cui_last_rect(ui));
    }
}

/* ------------------------------------------------------------------ 通知（服务端部分，嵌在“通知与声音”上方） */
void set_build_notify_server(cui_ctx *ui) {
    if (!set_server_ok() || !gate(ui)) return;
    const vm_usersettings *v = bridge_us(BR());
    set_sec(ui, TR(v4NotificationsPrivate));
    us_switch(ui, "us:notify_private", TR(v4NotificationsPrivateToggle), v->notify_private, BUS_F_NOTIFY_PRIVATE, "notify_private");
    us_switch(ui, "us:notify_preview", TR(v4NotificationsPreview), v->notify_preview, BUS_F_NOTIFY_PREVIEW, "notify_show_preview");
    set_hint(ui, TR(v4NotificationsPreviewHint));
    set_sec(ui, TR(v4NotificationsGroup));
    us_switch(ui, "us:notify_group", TR(v4NotificationsGroupToggle), v->notify_group, BUS_F_NOTIFY_GROUP, "notify_group");
    set_gap(ui);
    bool busy = bridge_us_notif_reset_busy(BR());
    char l[200];
    label_pending(l, sizeof l, TR(v4NotificationsReset), busy);
    if (set_row(ui, "us:notify_reset", &(set_row_opts){ .icon = "dpRefresh", .label = l, .danger = true, .disabled = busy }))
        overlay_dialog(TAG_US_RESET, &(ov_dialog){ .title = TR(v4NotificationsResetTitle), .body = TR(v4NotificationsResetFooter),
                                                   .ok = TR(v4NotificationsResetConfirm), .icon = "dpRefresh", .danger = true });
    set_hint(ui, TR(v4NotificationsResetFooter));
}

/* ------------------------------------------------------------------ 隐私 */
static const char *vis_name(int v, bool fof) {
    return v == BUS_VIS_NOBODY ? TR(v4PrivacyNobody) : v == BUS_VIS_CONTACTS ? (fof ? TR(v4PrivacyFriendsOfFriends) : TR(v4PrivacyContacts))
                                                                              : TR(v4PrivacyEveryone);
}
static void enum_row(cui_ctx *ui, int idx, const char *id, const char *label, int cur, unsigned bit, const char *key, bool fof) {
    const vm_usersettings *v = bridge_us(BR());
    char val[160];
    label_pending(val, sizeof val, vis_name(cur, fof), (v->pending & bit) != 0);
    if (set_row(ui, id, &(set_row_opts){ .label = label, .value = val, .chevron = true })) open_pick = open_pick == idx ? -1 : idx;
    if (open_pick != idx) return;
    const char *items[3] = { vis_name(0, fof), vis_name(1, fof), vis_name(2, fof) };
    int sel = cur < 0 || cur > 2 ? 0 : cur;
    char rid[48];
    snprintf(rid, sizeof rid, "%s:radio", id);
    char bid[56];
    snprintf(bid, sizeof bid, "%s-box", rid);
    cui_column(ui, .id = bid, .width = CUI_FILL, .pad_left = 40, .pad_right = 22, .pad_bottom = 6) {
        if (ui_radio_group(ui, rid, items, 3, &sel, NULL) && !bridge_us_patch_int(BR(), key, sel)) overlay_toast(TR(usSaveFailed), 0);
        set_dbg_put(rid, cui_get_rect(ui, cui_make_id(ui, bid)));
    }
}

static const char *RULE_LABEL(int rule) {
    return rule == 1 ? TR(v4PrivacyPhone) : rule == 2 ? TR(v4PrivacyFindByPhone) : TR(v4PrivacyGroupInvite);
}
static const char *rule_title(int rule) {
    return rule == 1 ? TR(v4PrivacyExceptionsPhoneTitle) : rule == 2 ? TR(v4PrivacyExceptionsDiscoveryTitle) : TR(v4PrivacyExceptionsGroupTitle);
}
const char *set_server_title(int page) {
    switch (page) {
    case SET_PRIVACY: return TR(v4SetPrivacy);
    case SET_TRANSLATE: return TR(v4AutoTranslateTitle);
    case SET_PRIVACY_POLICY: return TR(usPolicyTitle);
    case SET_PRIVACY_EXC: return rule_title(exc_rule >= 1 && exc_rule <= 3 ? exc_rule : 1);
    case SET_PRIVACY_PICK: return pick_allow ? TR(v4PrivacyAlwaysAllow) : TR(v4PrivacyNeverAllow);
    default: return "";
    }
}

/* “输入状态”：向对方显示“正在输入”。服务端用户设置没有这个字段，同 iOS / Android 存本机偏好（cc_app_prefs.typing_status）；
 * 关闭后核心不再上报，输入途中关闭会补发一次“停止输入” */
static void typing_status_switch(cui_ctx *ui) {
    const cc_app_prefs *p = &g_ui.rt->prefs;
    bool on = p->typing_status;
    cui_column(ui, .width = CUI_FILL, .pad_left = 12, .pad_right = 12) {
        if (ui_switch_row(ui, "us:typing_status", TR(v4PrivacyTypingStatus), &on, false)) {
            cc_app_prefs np = *p;
            np.typing_status = on;
            if (router_set_prefs(g_ui.rt, &np, false) != 0) overlay_toast(TR(usSaveFailed), 0);
        }
        set_dbg_put("us:typing_status", cui_last_rect(ui));
    }
    set_hint(ui, TR(v4PrivacyTypingStatusHint));
}

void set_build_privacy(cui_ctx *ui) {
    bool ok = gate(ui);
    const vm_usersettings *v = bridge_us(BR());
    if (ok) {
        set_sec(ui, TR(usPrivacySection));
        enum_row(ui, 0, "us:phone", TR(v4PrivacyPhone), v->phone, BUS_F_PHONE, "phone_visibility", false);
        enum_row(ui, 1, "us:last_seen", TR(v4PrivacyLastSeen), v->last_seen, BUS_F_LAST_SEEN, "last_seen_visibility", false);
        enum_row(ui, 2, "us:friend_req", TR(v4PrivacyFriendRequests), v->friend_req, BUS_F_FRIEND_REQ, "friend_request_policy", true);
        us_switch(ui, "us:discoverable", TR(v4PrivacyFindByPhone), v->discoverable, BUS_F_DISCOVERABLE, "discoverable_by_phone");
        set_hint(ui, TR(v4PrivacyLastSeenFooter));
        set_gap(ui);
        enum_row(ui, 3, "us:group_invite", TR(v4PrivacyGroupInvite), v->group_invite, BUS_F_GROUP_INVITE, "group_invite_policy", false);
        set_hint(ui, TR(v4PrivacyGroupInviteFooter));
        /* 例外名单：每条规则一行，值为人数；列表首次进入时各拉一次 */
        set_sec(ui, TR(v4PrivacyExceptions));
        for (int r = 1; r <= 3; r++) {
            const vm_us_exc *e = bridge_us_exc(BR(), r);
            if (e->state == VM_LOAD_NONE) bridge_us_exc_load(BR(), r);
            char val[64] = "", id[24];
            int n = e->n_always + e->n_never;
            if (e->state == VM_LOAD_READY && n > 0) TRF(val, v4PrivacyExceptionsCount, UI_ARG_INT("count", n));
            snprintf(id, sizeof id, "us:exc:%d", r);
            if (set_row(ui, id, &(set_row_opts){ .label = RULE_LABEL(r), .value = val, .chevron = true })) {
                exc_rule = r;
                page_settings_push(SET_PRIVACY_EXC);
            }
        }
        set_hint(ui, TR(v4PrivacyExceptionsFooter));
        set_sec(ui, TR(v4PrivacyMessages));
        us_switch(ui, "us:read_receipts", TR(usReadReceipts), v->read_receipts, BUS_F_READ_RECEIPTS, "read_receipts_enabled");
        set_hint(ui, TR(v4PrivacyReadReceiptsHint));
        typing_status_switch(ui);
    } else {   /* 服务端设置没就绪（或不支持）：正在输入开关是本机偏好，照常显示 */
        set_sec(ui, TR(v4PrivacyMessages));
        typing_status_switch(ui);
    }
    set_gap(ui);
    if (bridge_friends_supported(BR()) && set_row(ui, "us:blocked", &(set_row_opts){ .icon = "dpBan", .label = TR(usBlockedUsers), .chevron = true })) {
        page_settings_close();
        page_friends_open(FR_SCR_BLOCKED);
    }
    if (set_row(ui, "us:policy", &(set_row_opts){ .icon = "shield", .label = TR(usPolicyTitle), .chevron = true })) page_settings_push(SET_PRIVACY_POLICY);
    set_hint(ui, TR(v4PrivacyBlockedFooter));
}

/* ------------------------------------------------------------------ 例外名单 */
static const char *person_name(const char *id, char *buf, size_t cap) {
    const vm_user *u = bridge_friend_find(BR(), id);
    if (u && u->display_name && *u->display_name) return u->display_name;
    snprintf(buf, cap, "%.8s…", id);
    return buf;
}

static void exc_save_without(int rule, bool allow, const char *id) {
    const vm_us_exc *e = bridge_us_exc(BR(), rule);
    static char al[BUS_EXC_MAX][BUS_ID_LEN], nv[BUS_EXC_MAX][BUS_ID_LEN];
    int na = 0, nn = 0;
    for (int i = 0; i < e->n_always; i++) if (!(allow && !strcmp(e->always[i], id))) memcpy(al[na++], e->always[i], BUS_ID_LEN);
    for (int i = 0; i < e->n_never; i++) if (!(!allow && !strcmp(e->never[i], id))) memcpy(nv[nn++], e->never[i], BUS_ID_LEN);
    if (!bridge_us_exc_save(BR(), rule, al, na, nv, nn)) overlay_toast(TR(usSaveFailed), 0);
}

static void exc_list(cui_ctx *ui, int rule, bool allow, const vm_us_exc *e) {
    int n = allow ? e->n_always : e->n_never;
    char (*ids)[BUS_ID_LEN] = allow ? e->always : e->never;
    set_sec(ui, allow ? TR(v4PrivacyAlwaysAllow) : TR(v4PrivacyNeverAllow));
    if (n == 0) text_line(ui, TR(v4PrivacyExceptionsEmpty), P.text2);
    for (int i = 0; i < n; i++) {
        char nb[48], id[64];
        snprintf(id, sizeof id, "us:exc-%s:%d", allow ? "a" : "n", i);
        if (set_row(ui, id, &(set_row_opts){ .label = person_name(ids[i], nb, sizeof nb), .value = TR(v4PrivacyExceptionsRemove), .disabled = e->saving }))
            exc_save_without(rule, allow, ids[i]);
    }
    if (n < BUS_EXC_MAX && set_row(ui, allow ? "us:exc-add-a" : "us:exc-add-n", &(set_row_opts){ .icon = "plus", .label = TR(v4PrivacyExceptionsAdd), .accent = true, .disabled = e->saving })) {
        pick_allow = allow;
        ndraft = n;
        for (int i = 0; i < n; i++) memcpy(draft[i], ids[i], BUS_ID_LEN);
        bridge_friends_ensure(BR());
        page_settings_push(SET_PRIVACY_PICK);
    }
}

void set_build_privacy_exc(cui_ctx *ui) {
    if (exc_rule < 1 || exc_rule > 3) {
        page_settings_back();
        return;
    }
    const vm_us_exc *e = bridge_us_exc(BR(), exc_rule);
    if (e->state == VM_LOAD_NONE) bridge_us_exc_load(BR(), exc_rule);
    if (e->state != VM_LOAD_READY) {
        if (e->state == VM_LOAD_FAILED) {
            text_line(ui, TR(meLoadFailed), P.text2);
            cui_row(ui, .width = CUI_FILL, .pad_left = 22) {
                if (set_btn(ui, "us:exc-retry", TR(meRetry), "dpRefresh", UI_BTN_TEXT, false)) bridge_us_exc_load(BR(), exc_rule);
            }
        } else cui_row(ui, .width = CUI_FILL, .pad_left = 22, .pad_top = 10) { ui_loading(ui, "us:exc-loading", TR(meLoading), 22); }
        return;
    }
    if (e->saving) {
        cui_row(ui, .width = CUI_FILL, .pad_left = 22, .pad_top = 8) { ui_loading(ui, "us:exc-saving", TR(meSaving), 18); }
    }
    exc_list(ui, exc_rule, true, e);
    set_gap(ui);
    exc_list(ui, exc_rule, false, e);
    set_hint(ui, TR(v4PrivacyExceptionsFooter));
}

/* ------------------------------------------------------------------ 选人（从联系人里勾选，完成时整体替换） */
static int draft_find(const char *id) {
    for (int i = 0; i < ndraft; i++) if (!strcmp(draft[i], id)) return i;
    return -1;
}
static bool in_other(const vm_us_exc *e, const char *id) {
    int n = pick_allow ? e->n_never : e->n_always;
    char (*ids)[BUS_ID_LEN] = pick_allow ? e->never : e->always;
    for (int i = 0; i < n; i++) if (!strcmp(ids[i], id)) return true;
    return false;
}
static void pick_commit(void) {
    const vm_us_exc *e = bridge_us_exc(BR(), exc_rule);
    static char other[BUS_EXC_MAX][BUS_ID_LEN];
    int no = 0, n = pick_allow ? e->n_never : e->n_always;
    char (*ids)[BUS_ID_LEN] = pick_allow ? e->never : e->always;
    for (int i = 0; i < n; i++) if (draft_find(ids[i]) < 0) memcpy(other[no++], ids[i], BUS_ID_LEN);   /* 被选进这张表的人从另一张表移走 */
    bool ok = pick_allow ? bridge_us_exc_save(BR(), exc_rule, draft, ndraft, other, no) : bridge_us_exc_save(BR(), exc_rule, other, no, draft, ndraft);
    if (!ok) overlay_toast(TR(usSaveFailed), 0);
    else page_settings_back();
}

void set_build_privacy_pick(cui_ctx *ui) {
    const vm_us_exc *e = bridge_us_exc(BR(), exc_rule);
    const vm_friends *f = bridge_friends(BR());
    if (f->count == 0) text_line(ui, TR(v4PrivacyExceptionsEmpty), P.text2);
    for (int i = 0; i < f->count; i++) {
        const vm_user *u = &f->items[i];
        char id[48], lab[220];
        snprintf(id, sizeof id, "us:pick:%d", i);
        const char *nm = (u->display_name && *u->display_name) ? u->display_name : u->user_id;
        if (in_other(e, u->user_id)) {
            char o[100];
            TRF(o, usExcOtherList, UI_ARG_STR("list", pick_allow ? TR(v4PrivacyNeverAllow) : TR(v4PrivacyAlwaysAllow)));
            snprintf(lab, sizeof lab, "%s · %s", nm, o);
        } else snprintf(lab, sizeof lab, "%s", nm);
        bool on = draft_find(u->user_id) >= 0;
        cui_column(ui, .width = CUI_FILL, .pad_left = 12, .pad_right = 12) {
            if (ui_switch_row(ui, id, lab, &on, false)) {
                int at = draft_find(u->user_id);
                if (on && at < 0) {
                    if (ndraft >= BUS_EXC_MAX) {
                        char t[96];
                        TRF(t, v4PrivacyExceptionLimit, UI_ARG_INT("count", BUS_EXC_MAX));
                        overlay_toast(t, 0);
                    } else snprintf(draft[ndraft++], BUS_ID_LEN, "%s", u->user_id);
                } else if (!on && at >= 0) {
                    memmove(draft[at], draft[at + 1], (size_t)(ndraft - at - 1) * BUS_ID_LEN);
                    ndraft--;
                }
            }
            set_dbg_put(id, cui_last_rect(ui));
        }
    }
    char lim[96];
    TRF(lim, v4PrivacyExceptionLimit, UI_ARG_INT("count", BUS_EXC_MAX));
    set_hint(ui, lim);
    cui_row(ui, .width = CUI_FILL, .pad_left = 22, .pad_right = 22, .pad_bottom = 14, .pad_top = 4) {
        if (set_btn(ui, "us:pick-done", TR(usPickDone), NULL, UI_BTN_ACCENT, e->saving)) pick_commit();
    }
}

/* ------------------------------------------------------------------ 翻译 */
static const struct { const char *code; } TR_LANGS[3] = { { "zh" }, { "en" }, { "es" } };
static const char *tr_lang_name(int i) { return i == 0 ? TR(sendTranslationChinese) : i == 1 ? TR(sendTranslationEnglish) : TR(sendTranslationSpanish); }

void set_build_translate(cui_ctx *ui) {
    set_hint(ui, TR(v4AutoTranslateHero));
    if (!gate(ui)) return;
    const vm_usersettings *v = bridge_us(BR());
    us_switch(ui, "us:tr_receive", TR(v4AutoTranslateReceive), v->tr_receive, BUS_F_TR_RECEIVE, "translate_receive_auto");
    /* 权益（同 Android V4AutoTranslateOptions）：发送翻译未开通时没有“保留原文”；翻译语言不含中文时目标与不翻译列表都去掉中文 */
    if (bridge_us_feature(BR(), CC_FEAT_SEND_TRANSLATION))
        us_switch(ui, "us:tr_keep", TR(v4AutoTranslateKeepOriginal), v->tr_keep, BUS_F_TR_KEEP, "translate_keep_original");
    bool zh_ok = bridge_us_feature(BR(), CC_FEAT_TRANSLATION_ZH);
    int cur = 0;   /* 0 跟随界面语言，1..3 zh/en/es */
    for (int i = 0; i < 3; i++) if (!strcmp(v->tr_target, TR_LANGS[i].code)) cur = i + 1;
    char val[160];
    label_pending(val, sizeof val, cur ? tr_lang_name(cur - 1) : TR(v4AutoTranslateFollowUi), (v->pending & BUS_F_TR_TARGET) != 0);
    if (set_row(ui, "us:tr_target", &(set_row_opts){ .label = TR(v4AutoTranslateTarget), .value = val, .chevron = true })) tr_target_open = !tr_target_open;
    if (tr_target_open) {
        const char *items[4] = { TR(v4AutoTranslateFollowUi) };
        int map[4] = { 0 }, n_items = 1, sel = 0;   /* map：选项序号 → cur 编号（0 跟随，1..3 zh/en/es） */
        for (int i = 0; i < 3; i++) {
            if (i == 0 && !zh_ok) continue;
            items[n_items] = tr_lang_name(i);
            map[n_items++] = i + 1;
        }
        for (int i = 0; i < n_items; i++) if (map[i] == cur) sel = i;
        cui_column(ui, .id = "us:tr_target:box", .width = CUI_FILL, .pad_left = 40, .pad_right = 22, .pad_bottom = 6) {
            if (ui_radio_group(ui, "us:tr_target:radio", items, n_items, &sel, NULL) &&
                !bridge_us_patch_text(BR(), "translate_target_lang", map[sel] ? TR_LANGS[map[sel] - 1].code : NULL))
                overlay_toast(TR(usSaveFailed), 0);
            set_dbg_put("us:tr_target:radio", cui_get_rect(ui, cui_make_id(ui, "us:tr_target:box")));
        }
    }
    set_hint(ui, TR(v4AutoTranslateFooter));
    set_sec(ui, TR(v4AutoTranslateSkip));
    for (int i = 0; i < 3; i++) {
        if (i == 0 && !zh_ok) continue;
        bool on = false;
        for (int k = 0; k < v->n_skip; k++) if (!strncmp(v->tr_skip[k], TR_LANGS[i].code, 2)) on = true;
        char id[24], l[200];
        snprintf(id, sizeof id, "us:tr_skip:%s", TR_LANGS[i].code);
        label_pending(l, sizeof l, tr_lang_name(i), (v->pending & BUS_F_TR_SKIP) != 0);
        bool want = on;
        cui_column(ui, .width = CUI_FILL, .pad_left = 12, .pad_right = 12) {
            if (ui_switch_row(ui, id, l, &want, false)) {
                char (*next)[8] = calloc(BUS_SKIP_MAX, 8);
                int n = 0;
                for (int k = 0; next && k < v->n_skip; k++)
                    if (strncmp(v->tr_skip[k], TR_LANGS[i].code, 2) != 0 && n < BUS_SKIP_MAX) snprintf(next[n++], 8, "%s", v->tr_skip[k]);
                if (next && want && n < BUS_SKIP_MAX) snprintf(next[n++], 8, "%s", TR_LANGS[i].code);
                if (!next || !bridge_us_patch_skip(BR(), (const char (*)[8])next, n)) overlay_toast(TR(usSaveFailed), 0);
                free(next);
            }
            set_dbg_put(id, cui_last_rect(ui));
        }
    }
    set_hint(ui, TR(v4AutoTranslateSkipFooter));
    set_hint(ui, TR(v4AutoTranslateNote));
}

/* ------------------------------------------------------------------ 隐私政策 */
void set_build_policy(cui_ctx *ui) {
    bridge_us_policy_load(BR(), ui_lang_code(ui_i18n_lang()));
    const vm_us_policy *p = bridge_us_policy(BR());
    if (p->state == VM_LOAD_READY && p->content) {
        if (p->title) set_sec(ui, p->title);
        if (p->updated_at) {
            char d[64], t[120];
            snprintf(d, sizeof d, "%.10s", p->updated_at);
            TRF(t, usPolicyUpdated, UI_ARG_STR("date", d));
            set_hint(ui, t);
        }
        set_dbg_put("us:policy-text", cui_get_rect(ui, cui_make_id(ui, "us:policy-body")));
        set_text_paragraphs(ui, p->content);
        return;
    }
    if (p->state == VM_LOAD_FAILED) {
        text_line(ui, TR(meLoadFailed), P.text2);
        cui_row(ui, .width = CUI_FILL, .pad_left = 22) {
            if (set_btn(ui, "us:policy-retry", TR(meRetry), "dpRefresh", UI_BTN_TEXT, false)) bridge_us_policy_retry(BR(), ui_lang_code(ui_i18n_lang()));
        }
        return;
    }
    cui_row(ui, .width = CUI_FILL, .pad_left = 22, .pad_top = 12) { ui_loading(ui, "us:policy-loading", TR(meLoading), 22); }
}

/* 多段文字（按换行拆成段落，每段自动折行）；用户协议与隐私政策共用 */
void set_text_paragraphs(cui_ctx *ui, const char *text) {
    cui_column(ui, .width = CUI_FILL, .pad_left = 22, .pad_right = 22, .pad_bottom = 16, .gap = 8) {
        const char *s = text ? text : "";
        while (*s) {
            const char *e = strchr(s, '\n');
            size_t n = e ? (size_t)(e - s) : strlen(s);
            if (n > 0) {
                char *ln = cui_frame_alloc(ui, n + 1);
                if (ln) {
                    memcpy(ln, s, n);
                    ln[n] = 0;
                    cui_text_ex(ui, ln, &(cui_text_opts){ .font = F_REG, .size = 14, .color = P.text, .width = CUI_PX(SET_W - 44), .line_height = 1.5f });
                }
            }
            s += n + (e ? 1 : 0);
        }
    }
}
