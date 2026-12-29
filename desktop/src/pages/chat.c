/* 聊天区：头部、置顶条 / 对方已删除横幅、消息列表（壁纸上）、输入栏、回到底部按钮、提示条。
 * 022 T023：时间线接核心——滚到顶部附近向前翻页（插入更早的消息时保持阅读位置不跳）、翻页失败点击重试、
 * 日期分隔、首条未读落点与“未读消息”分隔（按 id 记）、新消息不打断阅读（“回到最新”按钮带新消息数，定位窗口回到最新）、
 * 按视口内最新一条消息上报已读（015）、发送中 / 失败 / 不确定三态与重发、丢弃（右键或点状态按钮）、按会话保存草稿。
 * 022 T030：编辑消息（↑ / 右键“编辑”→ 编辑条 → cc_msg_edit，结果按请求号对上）；草稿存核心（cc_draft_*，防抖写入）。
 * 022 T031：表情回应（回应条、右键 / 悬停添加、点击切换，不做乐观更新）、消息置顶（右键、置顶条点击跳转、置顶列表）、
 * 收藏（右键、收藏列表经应用菜单打开）、@所有人（按 cc_mention_all_allowed 给候选，发送前 cc_text_mentions_all 预判）、
 * 已读详情（本人消息右键）。弹窗在 page_chat_modals 里构建（外壳每帧调用）。
 * 022 T030：引用回复（右键“回复” / 悬停回复按钮 / 悬停时 ⌘R·Ctrl+R → 引用条 → cc_send_message 带 quoted_message_id；引用条与编辑条
 * 互斥，换会话作废；气泡里的引用块点击跳到原消息）与转发（右键“转发” / 多选头部“转发” → 目标选择弹窗：搜索、多选目标、附言 →
 * cc_send_forward，结果按目标数 n/m 汇总提示）。
 * 022 T032 / T094：附件——回形针菜单（图片或视频 / 文件）→ 系统文件选择框（多选）→ 待发送托盘（缩略图、名称、大小、移除、正文、
 * “发送原图”，最多 32 个，超出提示上限）→ cc_send_files；拖入文件（覆盖层分“以图片发送 / 以文件发送”，目录与云端占位等虚拟文件拒绝）、
 * 粘贴文件或图片（图片先存成 PNG）同样进托盘。气泡：上传 / 下载进度与取消、下载、另存为、在文件夹中显示、复制文件或图片。
 * 文件划分见 chat_internal.h。 */
#include "chat_internal.h"
#include "perf.h"

#include <math.h>

const char *chat_typing_text(const vm_chat *c) {
    static char tbuf[192];
    if (c->type != VM_ROOM_GROUP || !c->typing_names[0]) return TR(v4ChatTypingStatus);
    TRF(tbuf, v4ChatTypingNamed, UI_ARG_STR("names", c->typing_names));
    return tbuf;
}

const char *chat_status(const vm_chat *c, bool *accent) {
    static char buf[96];
    *accent = false;
    if (c->typing && c == bridge_current_chat(g_ui.b)) { *accent = true; return chat_typing_text(c); }
    if (c->type == VM_ROOM_SAVED) return "";
    if (c->type == VM_ROOM_GROUP) {
        int members = c->members;
        if (members <= 0 && c == bridge_current_chat(g_ui.b)) members = bridge_profile(g_ui.b)->member_count;   /* 群资料（022 T025） */
        if (members <= 0) return "";   /* 成员数未知：不显示“0 位成员” */
        char num[32];
        if (members >= 1000) snprintf(num, sizeof num, "%d,%03d", members / 1000, members % 1000);
        else snprintf(num, sizeof num, "%d", members);
        char mem[64];
        TRF(mem, v4ChatMembers, UI_ARG_STR("count", num));
        if (c->online_n) snprintf(buf, sizeof buf, "%s · %d %s", mem, c->online_n, TR(presenceOnline));
        else snprintf(buf, sizeof buf, "%s", mem);
        return buf;
    }
    if (c->online) { *accent = true; return TR(presenceOnline); }
    return c->last_seen ? c->last_seen : "";
}

typedef struct { cui_vec2 mouse; bool hovered; } head_data;
static cui_rect head_btn(int i, float w) { return RECT(w - 10 - 40 - (2 - i) * 52, 8, 40, 40); }   /* 0 搜索 1 侧栏 2 更多 */

static void paint_head(cui_ctx *ui, cui_rect r, void *user) {
    head_data *d = user;
    const vm_chat *c = bridge_current_chat(g_ui.b);
    cui_draw_rect(ui, r, CUI_CORNERS(0), P.bg);
    cui_draw_rect(ui, RECT(r.x, r.y + r.h - 1, r.w, 1), CUI_CORNERS(0), P.sep);
    draw_avatar_src(ui, r.x + 16, r.y + 7, 42, c->name, c->av, c->type == VM_ROOM_SAVED, c->online, P.bg, &c->avs);
    bool acc;
    const char *st = chat_status(c, &acc);
    float maxw = head_btn(0, r.w).x - 12 - 70;
    if (st[0]) {
        draw_line_ell(ui, F_SEMI, 15, r.x + 70, r.y + 9, 18, P.text, c->name, maxw);
        draw_line_ell(ui, F_REG, 13, r.x + 70, r.y + 29, 16, acc ? P.accent : P.text2, st, maxw);
    } else draw_line_ell(ui, F_SEMI, 15, r.x + 70, r.y + 19, 18, P.text, c->name, maxw);
    static const char *ICONS[3] = { "search", "sidebar", "more" };
    for (int i = 0; i < 3; i++) {
        cui_rect b = head_btn(i, r.w);
        cui_rect br = RECT(r.x + b.x, r.y + b.y, b.w, b.h);
        if (d->hovered && in_rect(d->mouse, b)) cui_draw_rect(ui, br, CUI_CORNERS(20), P.bg_hover);
        icon_c(ui, ICONS[i], br, 24, i == 1 && g_ui.info_open ? P.accent : P.icon);
    }
}

/* 多选头部（设计稿 .dk-selhead）：关闭、“已选择 N 条 / 选择消息”、撤回、删除、取消。按钮按文字宽度从右往左排 */
enum { SH_CLOSE, SH_RECALL, SH_DELETE, SH_CANCEL, SH_FORWARD /* 022 T030 */, SH_COPY, SH_FAV, SH_N };
typedef struct {
    cui_vec2 mouse;
    bool hovered;
    cui_rect btn[SH_N];      /* 相对头部；w 为 0 表示不显示 */
    bool enabled[SH_N];
    char title[96];
} selhead_data;

static void selhead_layout(cui_ctx *ui, float w, selhead_data *d) {
    int n = bridge_sel_count(g_ui.b);
    bool can_r, can_h;
    bridge_sel_actions(g_ui.b, &can_r, &can_h);
    if (n > 0) TRF(d->title, v4SelectCount, UI_ARG_INT("count", n));
    else snprintf(d->title, sizeof d->title, "%s", TR(v4SelectTitle));
    memset(d->btn, 0, sizeof d->btn);
    d->btn[SH_CLOSE] = RECT(8, 8, 40, 40);
    d->enabled[SH_CLOSE] = d->enabled[SH_CANCEL] = true;
    d->enabled[SH_RECALL] = can_r;
    d->enabled[SH_DELETE] = can_h;
    d->enabled[SH_COPY] = bridge_sel_can_copy(g_ui.b);
    d->enabled[SH_FAV] = bridge_sel_can_favorite(g_ui.b);
    d->enabled[SH_FORWARD] = bridge_sel_can_forward(g_ui.b);   /* 有不能转发的（投票、加密、在途…）：置灰 */
    const char *lab[SH_N] = { NULL, TR(msgactRecall), TR(v4MsgDelete), TR(msgactCancel), TR(msgactForward), TR(msgactCopy), TR(msgfavAdd) };
    static const int ORDER[] = { SH_CANCEL, SH_DELETE, SH_RECALL, SH_FORWARD, SH_COPY, SH_FAV };   /* 从右往左：取消、删除、撤回、转发、复制、收藏 */
    float x = w - 12;
    for (int k = 0; k < 6; k++) {
        int i = ORDER[k];
        if (i == SH_FAV && !bridge_can_favorite_here(g_ui.b)) continue;   /* 收藏夹等不支持收藏的会话：不显示 */
        if (i == SH_RECALL && !can_r) continue;   /* 选中的里有不能撤回的：不显示撤回 */
        if (i == SH_FORWARD && bridge_e2ee_active(g_ui.b)) continue;   /* E2EE：转发入口整体隐藏（同右键菜单；T032 复核） */
        float bw = text_w(ui, F_MED, 14, lab[i], -1) + (i == SH_CANCEL ? 24 : 24 + 22);
        x -= bw;
        d->btn[i] = RECT(x, 10, bw, 36);
        x -= 8;
    }
}

static void paint_selhead(cui_ctx *ui, cui_rect r, void *user) {
    selhead_data *d = user;
    cui_draw_rect(ui, r, CUI_CORNERS(0), P.bg);
    cui_draw_rect(ui, RECT(r.x, r.y + r.h - 1, r.w, 1), CUI_CORNERS(0), P.sep);
    static const char *ICON[SH_N] = { "close", "recall", "trash", NULL, "forward", "copy", "bookmark" };
    const char *lab[SH_N] = { NULL, TR(msgactRecall), TR(v4MsgDelete), TR(msgactCancel), TR(msgactForward), TR(msgactCopy), TR(msgfavAdd) };
    for (int i = 0; i < SH_N; i++) {
        cui_rect b = d->btn[i];
        if (b.w <= 0) continue;
        cui_rect br = RECT(r.x + b.x, r.y + b.y, b.w, b.h);
        bool h = d->hovered && d->enabled[i] && in_rect(d->mouse, b);
        if (i == SH_CLOSE) {
            if (h) cui_draw_rect(ui, br, CUI_CORNERS(20), P.bg_hover);
            icon_c(ui, "close", br, 24, P.icon);
            continue;
        }
        bool danger = i == SH_RECALL || i == SH_DELETE;
        cui_color fg = !d->enabled[i] ? P.text3 : danger ? P.danger : (i == SH_FORWARD || i == SH_COPY || i == SH_FAV) ? P.accent : P.text2;
        cui_color bg = i == SH_CANCEL ? (h ? P.bg_hover : cui_alpha(P.bg_hover, 0)) : cui_alpha(danger ? P.danger : P.accent, h ? 0.16f : 0.08f);
        cui_draw_rect(ui, br, CUI_CORNERS(18), bg);
        float tx = br.x + 12;
        if (ICON[i]) {
            icon_at(ui, ICON[i], tx, br.y + 9, 18, fg);
            tx += 22;
        }
        draw_str(ui, F_MED, 14, tx, br.y, br.h, fg, lab[i], -1);
    }
    float left = r.w;   /* 最左边那个按钮 */
    for (int i = SH_RECALL; i < SH_N; i++)
        if (d->btn[i].w > 0 && d->btn[i].x < left) left = d->btn[i].x;
    float maxw = left - 12 - 60;
    draw_line_ell(ui, F_SEMI, 15, r.x + 60, r.y + 19, 18, P.text, d->title, maxw);
}

static cui_rect dbg_sel_btn[SH_N];
static void build_selhead(cui_ctx *ui) {
    static selhead_data sd;
    float w = MAX(300.0f, g_ui.lay.chat > 0 ? g_ui.lay.chat : 300.0f);
    selhead_layout(ui, w, &sd);
    cui_canvas_result res = cui_canvas(ui, "chat-selhead", CUI_FILL, CUI_PX(56), paint_selhead, &sd, sizeof sd);
    sd.mouse = res.mouse;
    sd.hovered = res.hovered;
    for (int i = 0; i < SH_N; i++)
        dbg_sel_btn[i] = sd.btn[i].w > 0 ? RECT(res.rect.x + sd.btn[i].x, res.rect.y + sd.btn[i].y, sd.btn[i].w, sd.btn[i].h) : RECT(0, 0, 0, 0);
    if (!res.clicked) return;
    for (int i = 0; i < SH_N; i++) {
        if (sd.btn[i].w <= 0 || !sd.enabled[i] || !in_rect(res.mouse, sd.btn[i])) continue;
        if (i == SH_CLOSE || i == SH_CANCEL) bridge_sel_end(g_ui.b);
        else if (i == SH_FORWARD) chat_open_forward_sel();
        else if (i == SH_COPY) {
            char *txt = bridge_sel_copy_text(g_ui.b);
            ed_clipboard cb = ui_clipboard(NULL);
            bool ok = txt && cb.set_text;
            if (ok) cb.set_text(cb.user, txt);
            free(txt);
            overlay_toast(ok ? TR(msgactCopied) : TR(msgactCopyFailed), 0);
            if (ok) bridge_sel_end(g_ui.b);
        } else if (i == SH_FAV) {
            if (bridge_sel_favorite(g_ui.b) > 0) bridge_sel_end(g_ui.b);
            else overlay_toast(TR(reasonCannotFavorite), 0);
        }
        else chat_open_sel_confirm(i == SH_RECALL);
    }
}

bool chat_debug_selhead_btn(int i, cui_rect *out) {
    if (i < 0 || i >= SH_N || dbg_sel_btn[i].w <= 0) return false;
    if (out) *out = dbg_sel_btn[i];
    return true;
}

static cui_rect dbg_head;
static void build_head(cui_ctx *ui) {
    if (bridge_sel_active(g_ui.b)) { build_selhead(ui); return; }
    memset(dbg_sel_btn, 0, sizeof dbg_sel_btn);
    static head_data hd;
    cui_canvas_result res = cui_canvas(ui, "chat-head", CUI_FILL, CUI_PX(56), paint_head, &hd, sizeof hd);
    hd.mouse = res.mouse;
    hd.hovered = res.hovered;
    dbg_head = res.rect;
    if (res.clicked) {
        if (in_rect(res.mouse, head_btn(1, res.rect.w))) g_ui.info_open = !g_ui.info_open;
        else if (in_rect(res.mouse, head_btn(0, res.rect.w))) cp_search_open();
        else if (in_rect(res.mouse, head_btn(2, res.rect.w))) {
            cui_rect hb = head_btn(2, res.rect.w);
            cp_open_head_menu(RECT(res.rect.x + hb.x, res.rect.y + hb.y, hb.w, hb.h));
        }
        else if (res.mouse.x < head_btn(0, res.rect.w).x) g_ui.info_open = true;   /* 点头像/名字打开资料 */
    }
}

/* 置顶条（设计稿 .dk-pinbar，022 T031）：左侧每条置顶一段竖线（当前那条高亮），“置顶消息 / 置顶消息 n.º k” + 摘要；
 * 点条目跳到这条并换到上一条置顶（循环），右侧按钮打开置顶列表 */
typedef struct { const char *label, *preview; int count, cur; cui_vec2 mouse; bool hovered; } pinbar_data;
static cui_rect pinbar_list_btn(float w) { return RECT(w - 46, 3, 40, 40); }
static void paint_pinbar(cui_ctx *ui, cui_rect r, void *user) {
    const pinbar_data *d = user;
    cui_draw_rect(ui, r, CUI_CORNERS(0), d->hovered && !in_rect(d->mouse, pinbar_list_btn(r.w)) ? P.bg_hover : P.bg);
    cui_draw_rect(ui, RECT(r.x, r.y + r.h - 1, r.w, 1), CUI_CORNERS(0), P.sep);
    int n = d->count > 4 ? 4 : d->count;   /* 竖线最多分 4 段 */
    float seg = (r.h - 14 - (float)(n - 1) * 2) / (float)(n > 0 ? n : 1);
    int on = d->count > 4 ? 3 - (d->cur * 4 / d->count) : n - 1 - d->cur;
    for (int i = 0; i < n; i++)
        cui_draw_rect(ui, RECT(r.x + 12, r.y + 7 + i * (seg + 2), 2, seg), CUI_CORNERS(1), i == on ? P.accent : cui_alpha(P.accent, 0.3f));
    draw_str(ui, F_SEMI, 13, r.x + 22, r.y + 6, 17, P.accent, d->label, -1);
    draw_line_ell(ui, F_REG, 13, r.x + 22, r.y + 23, 17, P.text2, d->preview, r.w - 22 - 56);
    cui_rect b = pinbar_list_btn(r.w);
    cui_rect br = RECT(r.x + b.x, r.y + b.y, b.w, b.h);
    if (d->hovered && in_rect(d->mouse, b)) cui_draw_rect(ui, br, CUI_CORNERS(20), P.bg_hover);
    icon_c(ui, "pin", br, 20, P.icon);
}

/* 顶部提示条：对方已注销（会话快照 peer_deleted），或对方操作记录提示（有权益时，022 T030） */
static void paint_removed_bar(cui_ctx *ui, cui_rect r, void *user) {
    const char *text = *(const char *const *)user;
    cui_draw_rect(ui, r, CUI_CORNERS(0), P.bg);
    cui_draw_rect(ui, RECT(r.x, r.y + r.h - 1, r.w, 1), CUI_CORNERS(0), P.sep);
    icon_at(ui, "alert", r.x + 16, r.y + 8, 16, P.danger);
    draw_line_ell(ui, F_SEMI, 13, r.x + 38, r.y + 7, 18, P.danger, text, r.w - 38 - 16);
}

/* 对方已注销（文案同移动端）：顶部提示条与通讯录行用短句，输入栏位置说明不能发送 */
const char *peer_account_deleted_text(void) { return TR(v4PeerAccountDeleted); }
static const char *peer_account_deleted_send_text(void) { return TR(v4PeerAccountDeletedSend); }
/* 无头场景用：FR-027 提示条（带“重试”时）与发送按钮的位置 */
static cui_rect dbg_send_bar, dbg_send_btn;
static bool dbg_send_retry;
static void dbg_put_send_bar(cui_rect r, bool retry) {
    dbg_send_bar = r;
    dbg_send_retry = retry;
}
bool chat_debug_send_bar(cui_rect *out, bool *retry) {
    if (dbg_send_bar.w <= 0) return false;
    if (out) *out = dbg_send_bar;
    if (retry) *retry = dbg_send_retry;
    return true;
}
bool chat_debug_send_btn(cui_rect *out) {
    if (dbg_send_btn.w <= 0) return false;
    if (out) *out = dbg_send_btn;
    return true;
}
/* FR-027：当前会话不能发的原因（E2EE / 运行模式未知），能发为 NULL */
const char *cp_send_block_text(void) {
    int ck = bridge_send_check(g_ui.b);
    return ck == CC_SEND_DENY_E2EE ? TR(convE2eeNotice) : ck == CC_SEND_DENY_MODE_UNKNOWN ? TR(convModeUnknownNotice) : NULL;
}

/* 对方操作记录提示文案（同移动端：对方删除聊天与清空聊天记录分开写） */
static const char *peer_notice_text(int notice) {
    switch (notice) {
    case VM_PEER_FRIEND_REMOVED: return TR(peerRemovedYou);
    case VM_PEER_CHAT_DELETED: return TR(v4PeerDeletedHistory);
    case VM_PEER_HISTORY_CLEARED: return TR(peerHistoryCleared);
    default: return NULL;
    }
}

void page_chat_switch(const char *from, const char *to) {
    (void)from;
    if (!cp_composer_ready) return;
    bridge_draft_flush(g_ui.b);   /* 旧会话防抖中的草稿立即写（编辑中的正文从不写成草稿） */
    bridge_typing_stop(g_ui.b, NULL);   /* D14：离开会话，先给旧会话发“停止输入” */
    cp_clear_editing();
    cp_fill_drop();                  /* 译到输入框暂存的原文只属于原会话 */
    cp_edit_req = 0;                 /* 旧会话的编辑结果作废 */
    cp_composer_load_draft(to);
    cp_react_open = cp_pins_open = cp_reads_open = false;   /* 会话级弹窗只属于原会话（022 T031） */
    cp_pin_cur = 0;
    cp_quote_clear();   /* 引用只属于原会话（同 iOS 离开会话即清，022 T030） */
    cp_fwd_close();
    cp_tray_close();    /* 托盘只属于原会话（022 T032） */
    cp_viewer_close();  /* 查看器与表情面板只属于原会话，原图请求作废（022 T033 / T034） */
    cp_emoji_close();
    cp_copy_key[0] = 0;
    if (!cp_jump_room[0] || !to || strcmp(cp_jump_room, to) != 0) cp_jump_id[0] = 0;   /* 收藏列表跳过来的保留 */
}

void chat_take_results(void) {
    ov_result res;
    while (overlay_take_tag(TAG_MSG_MENU, &res)) {
        const char *room = bridge_current_room(g_ui.b);
        if (!cp_menu_msg[0] || !room || strcmp(room, cp_menu_room) != 0) continue;
        const vm_msg *m = cp_current_msg(cp_menu_msg);
        if (res.id == MM_RETRY && !bridge_retry(g_ui.b, cp_menu_msg)) overlay_toast(TR(reasonWaitPreviousSend), 0);
        else if (res.id == MM_DISCARD) bridge_discard(g_ui.b, cp_menu_msg);
        else if (res.id == MM_SELECT) bridge_sel_begin(g_ui.b, cp_menu_msg);
        else if (res.id == MM_EDIT && m && !cp_edit_req && bridge_can_edit(g_ui.b, m) && cp_start_edit(m)) cp_want_focus = true;
        else if (res.id == MM_RECALL && m) cp_confirm_recall(TAG_RECALL_CONFIRM, !m->me, 1);
        else if (res.id == MM_DELETE && m) cp_confirm_hide(TAG_HIDE_CONFIRM);
        else if (res.id == MM_REACT && m) cp_open_react_picker(m);
        else if (res.id == MM_REPLY && m) cp_start_quote(m);
        else if (res.id == MM_FORWARD && m && bridge_can_forward(g_ui.b, m)) {
            const char *id = cp_menu_msg;
            cp_open_forward(&id, 1, false);
        }
        else if ((res.id == MM_PIN || res.id == MM_UNPIN) && m && bridge_can_pin(g_ui.b, m) && !bridge_pin(g_ui.b, cp_menu_msg, res.id == MM_PIN))
            overlay_toast(TR(reasonCannotPin), 0);
        else if ((res.id == MM_FAV || res.id == MM_UNFAV) && m && bridge_can_favorite(g_ui.b, m) &&
                 !bridge_favorite(g_ui.b, cp_menu_msg, res.id == MM_FAV))
            overlay_toast(TR(reasonCannotFavorite), 0);
        else if (res.id == MM_READS && m && bridge_can_read_details(g_ui.b, m)) {
            cp_reads_tab = 0;
            cp_remember_room(cp_reads_room, sizeof cp_reads_room);
            cp_reads_open = true;
            bridge_read_details(g_ui.b, cp_menu_msg);
        }
        else if (m && res.id == MM_COPY_TEXT) {
            ed_clipboard cb = ui_clipboard(NULL);   /* ui 参数不用 */
            bool ok = cb.set_text && m->text;
            if (ok) cb.set_text(cb.user, m->text);
            overlay_toast(ok ? TR(msgactCopied) : TR(msgactCopyFailed), 0);
        } else if (m && res.id >= MM_TRANSLATE && res.id <= MM_TRANSLATE_HIDE) cp_translate_menu_action(m, res.id);
        else if (m && (res.id == MM_POLL_REVOKE || res.id == MM_POLL_CLOSE)) cp_poll_menu_action(m, res.id);
        else if (m && res.id >= MM_UP_CANCEL && res.id <= MM_COPY_IMAGE) cp_att_menu_action(m, res.id);
    }
    while (overlay_take_tag(TAG_ATTACH_MENU, &res))   /* 回形针菜单：1 图片或视频，2 文件 */
        if (res.id == 1 || res.id == 2) cp_pick_files(res.id == 1);
    /* 确定时按当前快照重新判断（确认框打开期间消息可能已被撤回、删除或已在途；复核 L6） */
    while (overlay_take_tag(TAG_RECALL_CONFIRM, &res)) {
        const char *id = cp_menu_msg;
        const vm_msg *m = cp_current_msg(cp_menu_msg);
        if (res.id == OV_DLG_OK && cp_confirm_still_valid() && m && bridge_can_recall(g_ui.b, m) && bridge_recall(g_ui.b, &id, 1))
            cp_leave_edit_of(cp_menu_msg);
    }
    while (overlay_take_tag(TAG_HIDE_CONFIRM, &res)) {
        const char *id = cp_menu_msg;
        const vm_msg *m = cp_current_msg(cp_menu_msg);
        if (res.id == OV_DLG_OK && cp_confirm_still_valid() && m && bridge_can_hide(g_ui.b, m) && bridge_hide(g_ui.b, &id, 1)) {
            cp_leave_edit_of(cp_menu_msg);
            cp_viewer_close_if(cp_menu_msg);
        }
    }
    while (overlay_take_tag(TAG_SEL_RECALL_CONFIRM, &res)) {
        bool had = cp_editing_id[0] && bridge_sel_has(g_ui.b, cp_editing_id);   /* 提交后选择会清空：先记下 */
        if (res.id == OV_DLG_OK && cp_confirm_still_valid() && bridge_recall_selected(g_ui.b) && had) cp_leave_edit_of(cp_editing_id);
    }
    while (overlay_take_tag(TAG_SEL_HIDE_CONFIRM, &res)) {
        bool had = cp_editing_id[0] && bridge_sel_has(g_ui.b, cp_editing_id);
        if (res.id == OV_DLG_OK && cp_confirm_still_valid() && bridge_hide_selected(g_ui.b) && had) cp_leave_edit_of(cp_editing_id);
    }
    /* 撤回 / 删除的结果：部分成功、失败、只删了本机给出提示（换会话后的消息操作结果 bridge 已作废） */
    cp_tools_take_results();
    cp_poll_take_results();   /* 022 T035：更多菜单、搜索、清空与工具命令结果 */
    bridge_op_result r;
    char text[512];
    while (bridge_take_op_result(g_ui.b, &r)) {
        if (r.op == BRIDGE_OP_EDIT) { /* 只认当前这次编辑（按请求号；换会话、重新进入后旧结果作废） */
            if (!cp_edit_req || r.req != cp_edit_req) continue;
            cp_edit_req = 0;
            if (r.status == BRIDGE_RES_OK) {
                if (cp_editing_id[0] && strcmp(cp_editing_id, r.msg_id) == 0) cp_end_edit();   /* 含 unchanged：直接退出，不提示 */
            } else {
                if (bridge_op_notice(&r, text, sizeof text)) overlay_toast(text, 0);   /* 失败：保留编辑态与正文 */
                if (cp_editing_id[0]) cp_edit_recheck(false);   /* 期间被撤回 / 删除：退出（已提示过失败，不再提示） */
            }
            continue;
        }
        if (r.op == BRIDGE_OP_DOWNLOAD && r.then == BRIDGE_DL_THEN_COPY) {   /* “复制”等的下载：只认最近这次（022 T032） */
            if (!cp_copy_key[0] || strcmp(cp_copy_key, r.key) != 0) continue;
            cp_copy_key[0] = 0;
            if (r.status == BRIDGE_RES_OK) { cp_att_copy_path(r.path, r.is_image); continue; }
        }
        if (r.op == BRIDGE_OP_JUMP) {   /* 跳转失败：停止等待并提示（成功时消息出现在窗口里由 page_chat 滚过去） */
            if (r.status != BRIDGE_RES_OK && g_ui.land_id[0] && strcmp(g_ui.land_id, r.msg_id) == 0) {   /* 024：@ 落点定位失败：静默回落到第一条未读 */
                cp_jump_id[0] = 0;
                page_land_fallback();
                continue;
            }
            if (r.status != BRIDGE_RES_OK && cp_jump_id[0] && strcmp(cp_jump_id, r.msg_id) == 0) cp_jump_id[0] = 0;
            else continue;
        }
        if (r.left_current) chat_room_gone(r.room);
        if (bridge_op_notice(&r, text, sizeof text)) overlay_toast(text, 0);
    }
}

static void chat_scroll_state_reset(void);

/* 正在看的会话被删除 / 退群（bridge 已离开该会话）：会话页状态复位（同 app.c leave_main 的会话部分），草稿清掉（复核 L10） */
void chat_room_gone(const char *room) {
    if (cp_composer_ready) {
        editor_clear(&cp_composer.ed);
        ed_view_touch(&cp_composer);
    }
    cp_clear_editing();
    cp_fill_drop();
    cp_edit_req = 0;
    cp_mention_dismissed = -1;
    sel_clear();
    cp_react_open = cp_pins_open = cp_reads_open = false;
    cp_jump_id[0] = 0;
    cp_quote_clear();
    cp_fwd_close();
    cp_tray_close();
    cp_viewer_close();
    cp_emoji_close();
    cp_copy_key[0] = 0;
    if (room && room[0]) bridge_draft_put(g_ui.b, cp_draft_epoch, room, NULL, 0);
    bridge_typing_stop(g_ui.b, NULL);   /* D14：离开 / 切换会话，先给旧会话发 false */
    cp_draft_room[0] = 0;
    g_ui.info_open = false;
    g_ui.anchor_wait = false;
    g_ui.anchor_shown = false;
    g_ui.anchor_user_scrolled = false;
    g_ui.need_initial_jump = false;
    g_ui.await_latest = false;
    g_ui.unread_from = -1;
    g_ui.unread_id[0] = 0;
    g_ui.pending_unread = 0;
    g_ui.land_id[0] = g_ui.mention_after[0] = g_ui.hl_id[0] = 0;   /* 024 */
    g_ui.jump_hl = false;
    g_ui.scroll_req = 0;
    g_ui.scroll_unread = false;
    g_ui.unseen = 0;
    g_ui.visible_id[0] = 0;
    g_ui.at_latest = false;
    chat_scroll_state_reset();
}

static void hcache_invalidate(void);
static bool cp_was_hold;
static char cp_prev_conv[257];
static bool cp_prev_info;
static float cp_prev_w;
static char cp_anchor_id[257];   /* 上一帧视口顶部那条消息与它在内容里的 y：内容在它上方变了就把偏移补回来 */
static float cp_anchor_y;
static float cp_prev_total;
static bool cp_prev_anchor_wait;
static double cp_anchor_scroll_act;
static char unread_jumped_room[257];   /* 已经为这一批未读跳过第一条未读的会话（再点“回到最新”才到最新） */
static int unread_jumped_n;

static void chat_scroll_state_reset(void) {
    cp_was_hold = false;
    cp_prev_conv[0] = 0;
    cp_prev_info = false;
    cp_prev_w = 0;
    cp_anchor_id[0] = 0;
    cp_anchor_y = 0;
    cp_prev_total = 0;
    cp_prev_anchor_wait = false;
    cp_anchor_scroll_act = 0;
}

bool chat_debug_scroll_state_clean(void) {
    return !cp_was_hold && !cp_prev_conv[0] && !cp_prev_info && cp_prev_w == 0 && !cp_anchor_id[0] &&
           cp_anchor_y == 0 && cp_prev_total == 0 && !cp_prev_anchor_wait && cp_anchor_scroll_act == 0 &&
           !unread_jumped_room[0] && unread_jumped_n == 0 && !g_ui.need_initial_jump &&
           !g_ui.anchor_user_scrolled && !g_ui.anchor_wait && !g_ui.anchor_shown;
}

void page_chat_reset(void) {
    if (cp_composer_ready) ed_view_free(&cp_composer);
    cp_composer_ready = ed_view_init(&cp_composer, COMPOSER_MAX, COMPOSER_LINES);
    cp_clear_editing();
    cp_fill_drop();
    cp_edit_req = 0;
    cp_want_focus = false;
    cp_draft_room[0] = 0;
    cp_draft_epoch = 0;
    cp_composer_had_focus = false;
    cp_mention_dismissed = -1;
    sel_clear();
    cp_react_open = cp_pins_open = cp_reads_open = cp_favs_open = false;
    cp_jump_id[0] = 0;
    cp_pin_cur = 0;
    cp_quote_clear();
    cp_fwd_close();
    cp_tray_close();
    cp_viewer_close();
    cp_emoji_close();
    page_chat_media_reset();   /* 022 T095 */
    cp_stkmgr_close();         /* 022 T034 */
    cp_copy_key[0] = 0;
    cp_poll_reset();           /* 投票创建弹窗与草稿 */
    cp_tools_reset();          /* 会话内搜索、搜索高亮、链接预览条 */
    unread_jumped_room[0] = 0;
    unread_jumped_n = 0;
    chat_scroll_state_reset();
    g_ui.anchor_wait = false;
    g_ui.anchor_shown = false;
    g_ui.anchor_user_scrolled = false;
    g_ui.need_initial_jump = false;
    hcache_invalidate();       /* 行高缓存按会话 id 与时间线版本比对，换账号后同 id 的会话不能沿用 */
}

/* 消息行的 CUI id：按消息 id（日期分隔、未读分隔没有 id，按下标） */
static int msg_push_id(const mlay_t *L) {
    if (L->m->kind == VM_K_UNREAD) return -3;
    if (!L->m->id) return -1000 - L->idx;
    unsigned h = 2166136261u;
    for (const char *p = L->m->id; *p; p++) h = (h ^ (unsigned char)*p) * 16777619u;
    return (int)(h & 0x7fffffff);
}

/* ======================================================================== */
/* 聊天区：消息列表 + 输入栏                                                  */
/* ======================================================================== */

typedef struct { cui_vec2 mouse; bool hovered; bool has_text, disabled, focus, blocked; } composer_data;   /* blocked：FR-027 不能发 */

static void paint_composer_box(cui_ctx *ui, cui_rect r, void *user) {
    composer_data *d = user;
    cui_draw_shadow(ui, r, CUI_CORNERS(18), 2, 0, V2(0, 1), P.shadow);
    cui_draw_rect(ui, r, CUI_CORNERS(18), P.bubble_in);
    if (d->disabled) {
        icon_at(ui, "lock", r.x + 16, r.y + 15, 20, P.text3);
        draw_line_ell(ui, F_REG, 15, r.x + 46, r.y + (r.h - 20) / 2, 20, P.text3, peer_account_deleted_send_text(), r.w - 46 - 12);
        return;
    }
    /* 多行时附件与表情按钮留在底行（单行时 r.h == 50，位置不变） */
    bool low = d->mouse.y > r.h - 50;
    bool hc = d->hovered && low && d->mouse.x < 48, hs = d->hovered && low && d->mouse.x > r.w - 48;
    icon_c(ui, "clip", RECT(r.x + 6, r.y + r.h - 50, 42, 50), 24, hc ? P.accent : P.icon);
    icon_c(ui, "smile", RECT(r.x + r.w - 48, r.y + r.h - 50, 42, 50), 24, hs ? P.accent : P.icon);
}

static void paint_send(cui_ctx *ui, cui_rect r, void *user) {
    composer_data *d = user;
    if (d->disabled) {   /* 删除聊天 */
        cui_draw_shadow(ui, r, CUI_CORNERS(18), 2, 0, V2(0, 1), P.shadow);
        cui_draw_rect(ui, r, CUI_CORNERS(18), d->hovered ? cui_mix(P.bubble_in, P.danger, 0.06f) : P.bubble_in);
        icon_at(ui, "trash", r.x + 14, r.y + 15, 20, P.danger);
        draw_line_ell(ui, F_MED, 14, r.x + 38, r.y + (r.h - 20) / 2, 20, P.danger, TR(v4MsgDelete), r.w - 38 - 8);
        return;
    }
    cui_vec2 c = V2(r.x + r.w / 2, r.y + r.h / 2);
    if (d->blocked) {   /* FR-027：不能发（E2EE / 运行模式未知），置灰，原因在顶部提示条 */
        cui_draw_circle(ui, c, 25, P.bubble_in);
        icon_c(ui, "send", r, 24, P.text3);
    } else if (d->has_text) {
        cui_draw_circle(ui, c, 25, d->hovered ? cui_mix(P.accent, CUI_RGB(0x000000), 0.08f) : P.accent);
        icon_c(ui, "send", r, 24, CUI_RGB(0xffffff));
    } else {
        cui_draw_shadow(ui, r, CUI_CORNERS(25), 2, 0, V2(0, 1), P.shadow);
        cui_draw_circle(ui, c, 25, P.bubble_in);
        icon_c(ui, "mic", r, 24, d->hovered ? P.accent : P.icon);
    }
}

static void paint_wallpaper(cui_ctx *ui, cui_rect r, void *user) {
    (void)user;
    cui_draw_image(ui, assets_wallpaper(), r, RECT(0, 0, 1, 1), CUI_CORNERS(0), CUI_RGB(0xffffff));
    /* 纹样：120×120 平铺 4 个圆点 */
    static const float D[4][3] = { { 0.12f, 0.18f, 2.5f }, { 0.62f, 0.42f, 3.0f }, { 0.38f, 0.78f, 2.5f }, { 0.86f, 0.88f, 3.5f } };
    cui_push_clip(ui, r);
    for (float ty = 0; ty < r.h; ty += 120)
        for (float tx = 0; tx < r.w; tx += 120)
            for (int k = 0; k < 4; k++) cui_draw_circle(ui, V2(r.x + tx + D[k][0] * 120, r.y + ty + D[k][1] * 120), D[k][2], P.wall_pattern);
    cui_pop_clip(ui);
}

typedef struct { bool hovered; int count; } down_data;
/* “回到最新”：圆按钮（canvas 比按钮高 10，上方留给新消息数角标） */
static void paint_down_btn(cui_ctx *ui, cui_rect r, void *user) {
    down_data *d = user;
    cui_rect b = RECT(r.x, r.y + r.h - 41, 41, 41);
    cui_draw_shadow(ui, b, CUI_CORNERS(20.5f), 24, 0, V2(0, 6), CUI_RGBA(0x00000029));
    cui_draw_circle(ui, V2(b.x + b.w / 2, b.y + b.h / 2), 20.5f, d->hovered ? P.bg_hover : P.bg);
    icon_c(ui, "down", b, 24, P.icon);
    if (d->count > 0) {
        char t[16];
        if (d->count > 999) snprintf(t, sizeof t, "999+");
        else snprintf(t, sizeof t, "%d", d->count);
        float w = badge_w(ui, t);
        draw_badge(ui, b.x + (b.w - w) * 0.5f, r.y, t, P.accent, CUI_RGB(0xffffff));
    }
}

/* 会话内“@”快捷按钮（024）：圆按钮 + 上方的未读 @ 数角标，样式同“回到最新”；位于它上方（它不显示时落在它的位置） */
static void paint_mention_btn(cui_ctx *ui, cui_rect r, void *user) {
    const down_data *d = user;
    cui_rect b = RECT(r.x, r.y + r.h - 41, 41, 41);
    cui_draw_shadow(ui, b, CUI_CORNERS(20.5f), 24, 0, V2(0, 6), CUI_RGBA(0x00000029));
    cui_draw_circle(ui, V2(b.x + b.w / 2, b.y + b.h / 2), 20.5f, d->hovered ? P.bg_hover : P.bg);
    icon_c(ui, "at", b, 24, P.accent);
    if (d->count > 0) {
        char t[16];
        if (d->count > 999) snprintf(t, sizeof t, "999+");
        else snprintf(t, sizeof t, "%d", d->count);
        float w = badge_w(ui, t);
        draw_badge(ui, b.x + (b.w - w) * 0.5f, r.y, t, P.accent, CUI_RGB(0xffffff));
    }
}

/* 点“@”按钮：按时间顺序跳到下一条还没读的 @ 本人的消息并高亮（窗口里没有就用核心给的最早一条，由核心换窗口）；
 * 逐条往后，到头回到最早一条。未读按已读水位（vm_chat.last_read_ms，随视口已读推进）判断 */
static void cp_mention_jump(cui_ctx *ui, const vm_chat *c, const vm_timeline *tl) {
    cc_mention_item *it = tl->count > 0 ? cui_frame_alloc(ui, sizeof *it * (size_t)tl->count) : NULL;
    int n = 0;
    int64_t first_ms = 0;
    for (int i = 0; it && i < tl->count; i++) {
        const vm_msg *m = &tl->msgs[i];
        if (!m->id || m->local) continue;
        it[n++] = (cc_mention_item){ m->id, m->created_ms, m->mention_me };
        if (c->mention_first && strcmp(m->id, c->mention_first) == 0) first_ms = m->created_ms;
    }
    int64_t wm = c->last_read_ms;
    if (wm <= 0 && first_ms > 0) wm = first_ms - 1;   /* 水位未知：以“最早未读 @”为界 */
    int k = cc_mention_next(it, (size_t)n, wm, g_ui.mention_after[0] ? g_ui.mention_after : NULL);
    const char *target = k >= 0 ? it[k].id : c->mention_first;
    if (!target || !page_chat_jump_mention(target)) {
        overlay_toast(TR(msgpinJumpFailed), 0);
        return;
    }
    snprintf(g_ui.mention_after, sizeof g_ui.mention_after, "%s", target);
}

/* 等服务端页定第一条未读时消息区中间的转圈 */
static void paint_tl_wait(cui_ctx *ui, cui_rect r, void *user) {
    (void)user;
    cui_vec2 c = V2(r.x + r.w / 2, r.y + r.h / 2);
    cui_draw_shadow(ui, r, CUI_CORNERS(r.w / 2), 12, 0, V2(0, 2), P.shadow);
    cui_draw_circle(ui, c, r.w / 2, P.bg);
    float a0 = (float)fmod(g_ui.now * 5.0, 6.283185307);
    cui_draw_arc(ui, c, 11, a0, a0 + 4.4f, 2.5f, P.accent);
}

/* 消息区顶部：向前翻页的状态（加载中 / 失败点击重试 / 还有更早的） */
typedef struct { int state; bool hovered; } older_data;
enum { OLDER_IDLE, OLDER_LOADING, OLDER_FAILED };
static void paint_older(cui_ctx *ui, cui_rect r, void *user) {
    const older_data *d = user;
    const char *t = d->state == OLDER_FAILED ? TR(convOlderFailed) : d->state == OLDER_LOADING ? TR(convLoadingOlder) : TR(convLoadOlder);
    float w = MIN(text_w(ui, F_MED, 13, t, -1) + 24, r.w);
    cui_rect pill = RECT(r.x + (r.w - w) * 0.5f, r.y + 6, w, 24);
    cui_color bg = d->state == OLDER_FAILED ? cui_alpha(P.danger, 0.85f) : P.system_pill;
    if (d->hovered && d->state != OLDER_LOADING) bg = cui_mix(bg, CUI_RGB(0x000000), 0.12f);
    cui_draw_rect(ui, pill, CUI_CORNERS(12), bg);
    draw_line_ell(ui, F_MED, 13, pill.x + 12, pill.y, 24, CUI_RGB(0xffffff), t, w - 24);
}

/* 消息区滚动状态：读写 CUI 滚动区的当前偏移（cui_scroll_state 开头 8 个 float，见 CUI src/cui_internal.h；
 * 公开接口只有 cui_scroll_to 设目标、会平滑滚过去）。向前翻页插入更早的消息后要瞬间把偏移加上插入的高度，
 * 阅读位置才不跳（022 T023）；视口内最新一条（已读上报）也按这里的偏移算。CUI 升级时核对字段顺序。 */
/* 无头场景用：本帧画出的消息行与按钮在窗口里的位置（CUI 不提供按 id 查位置） */
#define DBG_ROWS 96
static struct { char id[64]; cui_rect row, retry, quote, reply, fwd, att, s_av, s_nm, media, voice, wave, popt[4], pretry, tile[VM_MEDIA_MAX]; } dbg_rows[DBG_ROWS];   /* popt/pretry：投票选项与重试（022 T035） */
static int dbg_nrows;
static cui_rect dbg_mention;
static bool dbg_at_on;
static int dbg_at_n;
static struct { char id[128]; int k; cui_vec2 pt; } dbg_at[24];
static cui_rect dbg_wait;   /* 等服务端页的转圈（无头场景用） */
static cui_rect dbg_older, dbg_down, dbg_editbar_x, dbg_pinbar, dbg_quotebar_x, dbg_clip, dbg_send;
cui_rect cp_dbg_mod[DM_COUNT];
static const char *const DM_NAMES[DM_COUNT] = { "pin0", "pin0_unpin", "fav0", "favs_more", "reads_tabs", "favlast" };
static struct { char id[64]; cui_rect chip[VM_REACT_MAX]; int n; cui_rect add; } dbg_reacts[DBG_ROWS];
static int dbg_nreacts;
/* 无头场景用：消息的第 i 个回应胶囊（i = -1 为悬停“添加回应”按钮）在窗口里的位置 */
bool chat_debug_react_rect(const char *id, int i, cui_rect *out) {
    for (int k = 0; id && k < dbg_nreacts; k++) {
        if (strcmp(dbg_reacts[k].id, id) != 0) continue;
        cui_rect r = i < 0 ? dbg_reacts[k].add : i < dbg_reacts[k].n ? dbg_reacts[k].chip[i] : RECT(0, 0, 0, 0);
        if (out) *out = r;
        return r.w > 0;
    }
    return false;
}
static float dbg_scroll_y, dbg_scroll_ty;
bool chat_debug_msg_rect(const char *id, cui_rect *row, cui_rect *retry) {
    for (int i = 0; id && i < dbg_nrows; i++) {
        if (strcmp(dbg_rows[i].id, id) != 0) continue;
        if (row) *row = dbg_rows[i].row;
        if (retry) *retry = dbg_rows[i].retry;
        return true;
    }
    return false;
}
/* 无头场景用：消息的引用块（which 0；which 7 / 8 为群聊发送者头像 / 名字）/ 悬停回复按钮（which 1）/ 转发来源头（which 2）/ 附件按钮（which 3，022 T032）在窗口里的位置 */
bool chat_debug_msg_part(const char *id, int which, cui_rect *out) {
    for (int i = 0; id && i < dbg_nrows; i++) {
        if (strcmp(dbg_rows[i].id, id) != 0) continue;
        cui_rect r = which == 0 ? dbg_rows[i].quote : which == 1 ? dbg_rows[i].reply : which == 3 ? dbg_rows[i].att
                   : which == 7 ? dbg_rows[i].s_av : which == 8 ? dbg_rows[i].s_nm : which == 4 ? dbg_rows[i].media : which == 5 ? dbg_rows[i].voice : which == 6 ? dbg_rows[i].wave : dbg_rows[i].fwd;
        if (out) *out = r;
        return r.w > 0;
    }
    return false;
}
/* 无头场景用：相册消息第 k 格在窗口里的位置（022 B4） */
bool chat_debug_album_tile(const char *id, int k, cui_rect *out) {
    for (int i = 0; id && k >= 0 && k < VM_MEDIA_MAX && i < dbg_nrows; i++) {
        if (strcmp(dbg_rows[i].id, id) != 0) continue;
        if (out) *out = dbg_rows[i].tile[k];
        return dbg_rows[i].tile[k].w > 0;
    }
    return false;
}
/* 无头场景用：投票消息的第 k 个选项（k < 0 为加载失败的“重试”行）在窗口里的位置（022 T035） */
bool chat_debug_poll_opt(const char *id, int k, cui_rect *out) {
    for (int i = 0; id && i < dbg_nrows; i++) {
        if (strcmp(dbg_rows[i].id, id) != 0) continue;
        cui_rect r = k < 0 ? dbg_rows[i].pretry : k < 4 ? dbg_rows[i].popt[k] : RECT(0, 0, 0, 0);
        if (out) *out = r;
        return r.w > 0;
    }
    return false;
}
/* 无头场景用：消息 id 里第 k 个可点 @名字 的屏幕坐标（首次调用打开采集，下一帧起有值） */
bool chat_debug_mention_pt(const char *id, int k, cui_vec2 *out) {
    dbg_at_on = true;
    for (int i = 0; id && i < dbg_at_n; i++)
        if (dbg_at[i].k == k && strcmp(dbg_at[i].id, id) == 0) { if (out) *out = dbg_at[i].pt; return true; }
    return false;
}
bool chat_debug_rect(const char *what, cui_rect *out) {
    cui_rect r = strcmp(what, "wait") == 0 ? dbg_wait : strcmp(what, "older") == 0 ? dbg_older : strcmp(what, "down") == 0 ? dbg_down : strcmp(what, "mention") == 0 ? dbg_mention
               : strcmp(what, "editbar_x") == 0 ? dbg_editbar_x : strcmp(what, "quotebar_x") == 0 ? dbg_quotebar_x
               : strcmp(what, "pinbar") == 0 ? dbg_pinbar : strcmp(what, "clip") == 0 ? dbg_clip
               : strcmp(what, "send") == 0 ? dbg_send : strcmp(what, "sendtr") == 0 ? cp_dbg_sendtr : strcmp(what, "sendtr_fill") == 0 ? cp_dbg_sendtr_fill
               : strcmp(what, "pinbar_list") == 0 && dbg_pinbar.w > 0
                   ? RECT(dbg_pinbar.x + pinbar_list_btn(dbg_pinbar.w).x, dbg_pinbar.y + pinbar_list_btn(dbg_pinbar.w).y, 40, 40)
                   : RECT(0, 0, 0, 0);
    for (int i = 0; i < DM_COUNT; i++)
        if (strcmp(what, DM_NAMES[i]) == 0) r = cp_dbg_mod[i];
    if (dbg_head.w > 0 && (strcmp(what, "head_search") == 0 || strcmp(what, "head_more") == 0)) {   /* 头部按钮（022 T035） */
        cui_rect hb = head_btn(strcmp(what, "head_search") == 0 ? 0 : 2, dbg_head.w);
        r = RECT(dbg_head.x + hb.x, dbg_head.y + hb.y, hb.w, hb.h);
    }
    if (out) *out = r;
    return r.w > 0;
}
float chat_debug_scroll_y(void) { return dbg_scroll_y; }
float chat_debug_scroll_ty(void) { return dbg_scroll_ty; }

typedef struct {
    float x, y, tx, ty, content_w, content_h, view_w, view_h;
    float bar_t;
    double last_activity;
    bool drag_y, drag_x;
} scroll_peek;
/* 申请的大小要不小于 CUI 内部 cui_scroll_state：cui_state 发现已有的块比请求小会 realloc，
 * 先用小块建出来、之后 cui_scroll / cui_scroll_to 再按完整大小取就会让手里的指针失效（ASan 报过）。
 * 调用 cui_scroll_to 之后仍重新取一次。 */
#define SCROLL_STATE_BYTES 512
/* 锁定 CUI 内部 cui_scroll_state 的布局（复核 L6）：CUI 升级改了字段顺序或变大时编译失败，而不是静默读错 */
#include <stddef.h>
#include <cui/../../src/cui_internal.h>
#define SCROLL_LAYOUT_CHECK(cond, name) typedef char name[(cond) ? 1 : -1]
SCROLL_LAYOUT_CHECK(offsetof(cui_scroll_state, x) == offsetof(scroll_peek, x) &&
                        offsetof(cui_scroll_state, y) == offsetof(scroll_peek, y) &&
                        offsetof(cui_scroll_state, tx) == offsetof(scroll_peek, tx) &&
                        offsetof(cui_scroll_state, ty) == offsetof(scroll_peek, ty) &&
                        offsetof(cui_scroll_state, content_w) == offsetof(scroll_peek, content_w) &&
                        offsetof(cui_scroll_state, content_h) == offsetof(scroll_peek, content_h) &&
                        offsetof(cui_scroll_state, view_w) == offsetof(scroll_peek, view_w) &&
                        offsetof(cui_scroll_state, view_h) == offsetof(scroll_peek, view_h) &&
                        offsetof(cui_scroll_state, bar_t) == offsetof(scroll_peek, bar_t) &&
                        offsetof(cui_scroll_state, last_activity) == offsetof(scroll_peek, last_activity) &&
                        offsetof(cui_scroll_state, drag_y) == offsetof(scroll_peek, drag_y) &&
                        offsetof(cui_scroll_state, drag_x) == offsetof(scroll_peek, drag_x),
                    scroll_peek_layout_matches);
SCROLL_LAYOUT_CHECK(sizeof(cui_scroll_state) <= SCROLL_STATE_BYTES, scroll_state_fits);
static scroll_peek *msgs_scroll(cui_ctx *ui) { return cui_state(ui, cui_make_id(ui, "msgs"), SCROLL_STATE_BYTES); }
static void scroll_jump(scroll_peek *st, float y, float content_h) {
    if (content_h > st->content_h) st->content_h = content_h;   /* 本帧内容已变高：先放宽上限，CUI 按上一帧的高度钳制 */
    float max = MAX(0.0f, st->content_h - st->view_h);
    y = y < 0 ? 0 : y > max ? max : y;
    st->y = st->ty = y;
}
/* 贴底时内容高度变化（变高或变矮）：按本帧实际总高度与视口高度重设底部位置，避免最新消息被推出视口 */
static void scroll_pin_bottom(scroll_peek *st, float content_h, float view_h) {
    st->content_h = content_h;
    float vh = view_h > 0 ? view_h : st->view_h;
    st->y = st->ty = MAX(0.0f, content_h - vh);
}
/* 内容在视口上方变了：当前位置与目标位置一起平移（正在平滑滚动时目标不被改成当前位置；复核 M3） */
static void scroll_shift(scroll_peek *st, float d, float content_h) {
    if (content_h > st->content_h) st->content_h = content_h;
    float max = MAX(0.0f, st->content_h - st->view_h);
    float y = st->y + d, ty = st->ty + d;
    st->y = y < 0 ? 0 : y > max ? max : y;
    st->ty = ty < 0 ? 0 : ty > max ? max : ty;
}

static void paint_toast(cui_ctx *ui, cui_rect r, void *user) {
    (void)user;
    cui_draw_rect(ui, r, CUI_CORNERS(r.h / 2), CUI_RGBA(0x000000c0));
    draw_str(ui, F_REG, 14, r.x + 16, r.y, r.h, CUI_RGB(0xffffff), g_ui.toast, -1);
}

static cui_id last_id;   /* 本帧最后一条消息的 id，用于判断是否离开底部 */
static const vm_msg g_unread_msg = { .kind = VM_K_UNREAD };
/* 行高缓存（022 T024）：key 为产生高度的全部输入（消息 VM 重建次数 rev、宽度、字号、语言、未读分隔位置、会话类型） */
static struct { bool valid; uint64_t rev; const vm_msg *msgs; int n, cap, unread_from, lang, type; float row_w, font, lh, dpi; char room[257]; float *h; } hcache;
static void hcache_invalidate(void) { hcache.valid = false; }

/* 测试用（022 T024）：缓存有效时，把缓存里的每行高度和当场重新排版的高度比一遍，返回不一致的行数（-1 缓存无效 / 没有会话）。
 * 行高缓存过期（高度取决于消息之外的状态却没进失效键）会在这里表现为非 0。链接预览与投票行本来就每帧重排，不比。 */
int page_chat_debug_height_drift(cui_ctx *ui) {
    const vm_chat *c = bridge_current_chat(g_ui.b);
    const vm_timeline *tl = bridge_timeline(g_ui.b);
    if (!c || !hcache.valid || hcache.n != tl->count || hcache.msgs != tl->msgs) return -1;
    int bad = 0;
    for (int i = 0; i < tl->count; i++) {
        const vm_msg *m = &tl->msgs[i];
        if (m->kind == VM_K_POLL || (m->kind == VM_K_TEXT && m->has_lp)) continue;
        float h = layout_msg_measure(ui, c, tl, hcache.unread_from, i, hcache.row_w).h;
        if (h < hcache.h[i] - 0.01f || h > hcache.h[i] + 0.01f) bad++;
    }
    return bad;
}

static float chat_col_width(cui_ctx *ui) {
    (void)ui;
    return MAX(300.0f, g_ui.lay.chat);   /* 外壳按窗口宽度算好的聊天区宽度（shell_layout.h） */
}

void page_chat(cui_ctx *ui) {
    const vm_chat *c = bridge_current_chat(g_ui.b);
    const vm_timeline *tl = bridge_timeline(g_ui.b);
    cp_media_frame(ui);   /* 022 T095：播放 / 录音推进，换会话停 */
    if (!c) {   /* 还没有打开会话（或会话已不在列表里）：只铺壁纸 */
        g_ui.at_latest = false;
        cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_FILL) { cui_canvas(ui, "wall", CUI_FILL, CUI_FILL, paint_wallpaper, NULL, 0); }
        return;
    }
    cp_edit_watch();   /* 编辑目标被撤回 / 删除 / 他端编辑（复核 M2） */
    if (cp_quote_id[0]) {   /* 引用目标换了会话或在窗口里被撤回 / 删除：引用条作废（窗口外的保留，交给服务端裁决） */
        const vm_msg *qm = cp_current_msg(cp_quote_id);
        if (!cp_same_room(cp_quote_room) || (qm && (qm->deleted || qm->del_kind != CC_MSG_DEL_NONE))) cp_quote_clear();
    }
    float colw = chat_col_width(ui);
    float vh = cui_viewport_size(ui).y;
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) {
        build_head(ui);
        float bar_h = 0;
        const vm_pins *pins = bridge_pins(g_ui.b);   /* 置顶条（022 T031：cc_pinned_get，pinned_at 倒序） */
        dbg_pinbar = RECT(0, 0, 0, 0);
        dbg_send_bar = RECT(0, 0, 0, 0);
        if (pins->count > 0) {
            if (cp_pin_cur >= pins->count) cp_pin_cur = 0;
            static pinbar_data pb;
            static char label[96];
            if (pins->count > 1) TRF(label, v4PinnedIndex, UI_ARG_INT("index", pins->count - cp_pin_cur));
            else snprintf(label, sizeof label, "%s", TR(msgpinBarLabel));
            pb.label = label;
            pb.preview = pins->items[cp_pin_cur].text;
            pb.count = pins->count;
            pb.cur = cp_pin_cur;
            cui_canvas_result pr = cui_canvas(ui, "pinbar", CUI_FILL, CUI_PX(46), paint_pinbar, &pb, sizeof pb);
            pb.mouse = pr.mouse;
            pb.hovered = pr.hovered;
            dbg_pinbar = pr.rect;
            bar_h = 46;
            cui_rect lb = pinbar_list_btn(pr.rect.w);
            if (pr.hovered && in_rect(pr.mouse, lb)) overlay_tooltip(0x91a0b001u, RECT(pr.rect.x + lb.x, pr.rect.y + lb.y, lb.w, lb.h), TR(msgpinOpenList));
            if (pr.clicked && in_rect(pr.mouse, lb)) {
                cp_remember_room(cp_pins_room, sizeof cp_pins_room);
                cp_pins_open = true;
            } else if (pr.clicked) {
                cp_jump_to(pins->items[cp_pin_cur].id);
                cp_pin_cur = (cp_pin_cur + 1) % pins->count;   /* 下次点换上一条（循环） */
            }
        }
        const char *block = c->peer_account_deleted ? NULL : cp_send_block_text();   /* FR-027 */
        bool retry = block && bridge_send_retry_needed(g_ui.b);
        static char block_buf[512];   /* 画在帧末：不能放栈上 */
        if (retry) {   /* 取不到设置（会话列表同步失败）：提示条带“重试”，点了重新同步 */
            snprintf(block_buf, sizeof block_buf, "%s · %s", TR(convRetry), block);   /* “重试”放前面：原因长时尾部会被省略 */
            block = block_buf;
        }
        const char *bar_text = c->peer_account_deleted ? peer_account_deleted_text() : block ? block : peer_notice_text(tl->peer_notice);
        if (bar_text) {
            cui_canvas_result br2 = cui_canvas(ui, "removed", CUI_FILL, CUI_PX(32), paint_removed_bar, &bar_text, sizeof bar_text);
            dbg_put_send_bar(br2.rect, retry);
            if (retry && br2.clicked) bridge_list_sync(g_ui.b);
            bar_h += 32;
        }

        /* 有未读且尚无缓存时先转圈等待服务端页（最长 ANCHOR_WAIT_MAX_S 秒）；有缓存则立即渲染并保持 anchor_wait，
         * 已读上报仍受 !anchor_wait 门禁保护，服务端页到达后无感标出分隔线 */
        bool hold = g_ui.anchor_wait && g_ui.now < g_ui.anchor_reveal_at && tl->count == 0;
        bool reveal = cp_was_hold && !hold;   /* 转圈结束后的第一帧：这期间滚动区是空的，落点要瞬间到位（不从顶部滚过去） */
        cp_was_hold = hold;
        if (hold) CHATLY_REDRAW(ui, "chat.anchor_wait");
        cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_FILL) {
            cui_canvas_result wall = cui_canvas(ui, "wall", CUI_FILL, CUI_FILL, paint_wallpaper, NULL, 0);
            cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) {
                /* 消息：居中最大 760，内边距 12 20 8；内容不满一屏时贴底 */
                float wrap_w = MIN(760.0f, colw);
                float row_w = wrap_w - 40;
                /* 输入框：先处理本帧按键与文字（可能发送、换行），再按行数定高度 */
                ed_view_style est = ed_view_default_style(ui, TR(convComposerPlaceholder));
                cp_composer.on_enter = cp_mention_enter;
                cp_composer.on_enter_user = (void *)c;
                cp_composer.claim_tab = false;   /* 每帧先清零，候选弹出时再置位；免得残留后吞掉 Tab */
                cp_composer.on_nav = cp_mention_nav;   /* ↑ ↓ Tab：@ 候选（D13） */
                cp_composer.on_nav_user = (void *)c;
                /* 发送快捷键（设置 → 聊天设置，022 T050）：每帧按偏好，改了立即生效 */
                cp_composer.ed.send_mode = g_ui.rt && g_ui.rt->prefs.send_key == CC_SEND_MOD_ENTER ? ED_SEND_CTRL_ENTER : ED_SEND_ENTER;
                cp_composer.paste_attach = cp_paste_has_attach;   /* 粘贴文件 / 图片进托盘（022 T094） */
                if (cp_want_focus && cp_composer_ready && !c->peer_account_deleted) ed_view_focus(&cp_composer, ui);
                cp_want_focus = false;
                int eact = c->peer_account_deleted || !cp_composer_ready ? 0 : ed_view_update(&cp_composer, ui, &est);
                bool efocus = cp_composer_ready && !c->peer_account_deleted && ed_view_focused(&cp_composer, ui);
                /* 草稿：正文变了 → 防抖写；失焦 → 立即写（022 T030）。先于发送：同一帧打字 + 回车时发送后的清空覆盖它 */
                if ((eact & ED_ACT_CHANGED) && !cp_editing_id[0] && cp_draft_room[0]) {
                    bridge_draft_put(g_ui.b, cp_draft_epoch, cp_draft_room, editor_text(&cp_composer.ed), DRAFT_DEBOUNCE);
                    bridge_typing_input(g_ui.b, cp_draft_room, editor_text(&cp_composer.ed));   /* D14：正在输入（载入草稿不经这里） */
                }
                if (cp_composer_had_focus && !efocus) bridge_draft_flush(g_ui.b);
                cp_composer_had_focus = efocus;
                if (eact & ED_ACT_SEND) cp_send_draft(ui);   /* 正文是按下回车那一刻的（ed_view_update 在发送处停下） */
                if (eact & ED_ACT_EDIT_LAST) cp_edit_last();
                if (eact & ED_ACT_PASTE_IMAGE) cp_paste_image();
                int m_at = 0, m_end = 0;
                /* @ 候选（D13）：输入框有焦点时显示；鼠标正按在候选上时输入框可能已失焦，仍保持显示好让点击生效 */
                bool m_press = cp_mention_last.w > 0 && !overlay_is_open() && cui_mouse_down(ui, CUI_MOUSE_LEFT) && cp_mention_in(cp_mention_last, cui_mouse_pos(ui));
                int mention = efocus || m_press ? cp_mention_list(c, &m_at, &m_end) : 0;
                if (!efocus && !m_press) cp_mention_reset();   /* 输入框没焦点：候选收起，状态清掉 */
                cp_composer.claim_tab = efocus && mention > 0;
                /* 一次 Esc 只做一件事：多选已用掉的（app.c）不再关 @ 提示 / 取消编辑；浮层打开时归浮层（复核 L12） */
                if (efocus && !g_ui.esc_used && !overlay_is_open() && !editor_composing(&cp_composer.ed) && cui_key_pressed(ui, CUI_KEY_ESCAPE)) {
                    if (mention) { cp_mention_dismissed = m_at; mention = 0; cp_composer.claim_tab = false; g_ui.esc_used = true; }
                    else if (cp_editing_id[0]) { cp_cancel_edit(); g_ui.esc_used = true; }
                    else if (cp_quote_id[0]) { cp_quote_clear(); g_ui.esc_used = true; }
                }
                if (cp_mention_dismissed >= 0 && !(editor_mention_query(&cp_composer.ed, &m_at, &m_end) && m_at == cp_mention_dismissed))
                    cp_mention_dismissed = -1;   /* 那个 @ 前缀没了：复位 */
                if (!efocus && cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_C) && sel_copy(ui)) ui_toast(TR(msgactCopied));
                float extra = cp_composer_ready && !c->peer_account_deleted ? (ed_view_lines(&cp_composer) - 1) * est.line_h : 0;
                float mention_h = cp_mention_height(mention) + ((cp_editing_id[0] || cp_quote_id[0]) && !c->peer_account_deleted ? 46 : 0);   /* @ 提示 + 编辑条 / 引用条 */
                float view_h = vh - 56 - bar_h - 64 - extra - mention_h;
                cp_msgs_area = RECT(wall.rect.x, wall.rect.y, wall.rect.w, MAX(0.0f, wall.rect.h - 64 - extra - mention_h));   /* 消息区（不含输入栏） */
                int n = hold ? 0 : tl->count;
                /* 首条未读按 id 换算成本帧下标（向前翻页后下标会变） */
                g_ui.unread_from = -1;
                if (g_ui.unread_id[0])
                    for (int i = 0; i < n; i++)
                        if (tl->msgs[i].id && strcmp(tl->msgs[i].id, g_ui.unread_id) == 0) { g_ui.unread_from = i; break; }
                /* 行高：整窗只算一次高度（缓存按 vm_timeline.rev、宽度、字号、语言、未读分隔位置失效），完整排版只对视口附近的行做
                 * （022 T024：1 万条时每帧排版 8.5 ms → 视口附近约 200 行）。lm / lh / lidx 按行（含“未读”分隔行）索引，lidx 为消息下标、分隔行 -1 */
                const vm_msg **lm = cui_frame_alloc(ui, sizeof(vm_msg *) * (size_t)(n + 2));
                float *lh = cui_frame_alloc(ui, sizeof(float) * (size_t)(n + 2));
                int *lidx = cui_frame_alloc(ui, sizeof(int) * (size_t)(n + 2));
                float *cy = cui_frame_alloc(ui, sizeof(float) * (size_t)(n + 2));   /* 每行在内容里的 y（相对首行） */
                float total = 12 + 8, acc = 0;
                int nl = 0, unread_row = -1;
                bool hit = hcache.valid && hcache.rev == tl->rev && hcache.msgs == tl->msgs && hcache.n == n && hcache.row_w == row_w &&
                           hcache.font == g_msg_font && hcache.lh == g_msg_lh && hcache.dpi == cui_dpi_scale(ui) && hcache.lang == (int)ui_i18n_lang() &&
                           hcache.unread_from == g_ui.unread_from && hcache.type == c->type && strcmp(hcache.room, c->id) == 0;
                if (!hit) {
                    if (hcache.cap < n) {   /* 失败时旧缓冲区保留，只是这一帧不缓存（cap 保持原值，can_cache 为假） */
                        float *nh = realloc(hcache.h, sizeof(float) * (size_t)(n + 64));
                        if (nh) {
                            hcache.h = nh;
                            hcache.cap = n + 64;
                        }
                    }
                    hcache.valid = false;
                }
                bool can_cache = hit || hcache.cap >= n;
                for (int i = 0; i < n; i++) {
                    if (g_ui.unread_from == i) {   /* 插入“未读消息”分隔 */
                        lm[nl] = &g_unread_msg; lh[nl] = 42; lidx[nl] = -1;
                        unread_row = nl;
                        cy[nl] = acc;
                        acc += 42 + 2;
                        total += 42 + 2;
                        nl++;
                    }
                    float h;
                    /* 高度还取决于消息之外的状态的行不走缓存：投票（bridge 里的投票数据）；链接预览高度在测量 pass 不再触碰 LRU */
                    const vm_msg *cm = &tl->msgs[i];
                    bool volat = cm->kind == VM_K_POLL || cm->kind == VM_K_VOICE;
                    if (hit && !volat) h = hcache.h[i];
                    else {
                        h = layout_msg_measure(ui, c, tl, g_ui.unread_from, i, row_w).h;
                        if (can_cache && !hit) hcache.h[i] = h;
                    }
                    lm[nl] = &tl->msgs[i]; lh[nl] = h; lidx[nl] = i;
                    cy[nl] = acc;
                    acc += h + 2;
                    total += h + 2;
                    nl++;
                }
                if (!hit && can_cache) {
                    hcache.valid = true; hcache.rev = tl->rev; hcache.msgs = tl->msgs; hcache.n = n; hcache.row_w = row_w;
                    hcache.font = g_msg_font; hcache.lh = g_msg_lh; hcache.dpi = cui_dpi_scale(ui); hcache.lang = (int)ui_i18n_lang();
                    hcache.unread_from = g_ui.unread_from; hcache.type = c->type;
                    snprintf(hcache.room, sizeof hcache.room, "%s", c->id);
                }
                /* 顶部翻页状态行 */
                bool older_failed = bridge_older_failed(g_ui.b);
                bool show_older = n > 0 && (tl->has_more_before || tl->loading_older || older_failed);
                float older_h = show_older ? 36 : 0;
                if (show_older) total += older_h + 2;
                bool fill = total < view_h;
                float head = 12 + (fill ? view_h - total + 2 : 0) + (show_older ? older_h + 2 : 0); /* 首行在内容里的 y */
                scroll_peek *st = msgs_scroll(ui);
                float sv_h = st->view_h > 0 ? st->view_h : view_h;
                bool conv_changed = strcmp(cp_prev_conv, c->id) != 0;
                if (conv_changed && view_h > 0) {
                    st->view_h = view_h;   /* 避免沿用上一会话的视口高度（如无置顶条→有置顶条差 46pt） */
                    sv_h = view_h;
                }
                if (conv_changed || cp_prev_info != g_ui.info_open || cp_prev_w != colw) {
                    /* 换会话：落点由 page_open_chat 定；开关资料面板、窗口宽度变化（换行重排）：在最新处的仍贴底 */
                    if (!conv_changed && g_ui.at_latest) g_ui.scroll_req = MAX(g_ui.scroll_req, 3);
                    if (conv_changed) {
                        cp_anchor_id[0] = 0;
                        cp_prev_total = 0;
                        g_ui.need_initial_jump = true;
                        g_ui.anchor_user_scrolled = false;
                        cp_anchor_scroll_act = st->last_activity;
                    }
                    snprintf(cp_prev_conv, sizeof cp_prev_conv, "%s", c->id); cp_prev_info = g_ui.info_open; cp_prev_w = colw;
                }
                if (g_ui.anchor_wait && !cp_prev_anchor_wait) {
                    g_ui.anchor_user_scrolled = false;
                    cp_anchor_scroll_act = st->last_activity;
                }
                cp_prev_anchor_wait = g_ui.anchor_wait;
                bool height_changed = cp_prev_total > 0 && fabsf(total - cp_prev_total) > 0.5f;
                bool want_pin = !conv_changed && g_ui.at_latest && !g_ui.scroll_unread && !cp_jump_id[0] &&
                                g_ui.scroll_req <= 0 && n > 0 && height_changed &&
                                !(g_ui.anchor_wait && g_ui.anchor_user_scrolled) &&
                                (fill || st->ty >= MAX(0.0f, cp_prev_total - sv_h) - 4);
                if (want_pin) {
                    /* 贴底时消息高度变化（译文、投票、链接预览展开等）：保持贴底，不按顶部锚点把最新消息推出底部 */
                    scroll_pin_bottom(st, total, sv_h);
                    CHATLY_REDRAW(ui, "chat.pin_bottom");
                } else if (cp_anchor_id[0] && g_ui.scroll_req <= 0 && !g_ui.scroll_unread && !cp_jump_id[0] && !g_ui.at_latest) {
                    for (int i = 0; i < nl; i++) {
                        const vm_msg *m = lm[i];
                        if (!m->id || strcmp(m->id, cp_anchor_id) != 0) continue;
                        float d = head + cy[i] - cp_anchor_y;
                        if (d > 0.5f || d < -0.5f) { scroll_shift(st, d, total); CHATLY_REDRAW(ui, "chat.anchor_shift"); }
                        break;
                    }
                }
                bool initial_jump = (reveal || g_ui.need_initial_jump || (g_ui.anchor_wait && !g_ui.anchor_shown)) && n > 0;
                if (initial_jump) {
                    /* 先到底（先按本帧 total 与 view_h 重设范围，避免被上一帧 max_y == 0 钳回 0 或沿用旧会话尺寸）；
                     * 同一帧里随后的首条未读 / 跳转落点会覆盖它。无感先展示缓存时记下 anchor_shown，
                     * 服务端页到了若用户确实主动滚离底部就不再拉走 */
                    scroll_pin_bottom(st, total, sv_h);
                    if (g_ui.anchor_wait) {
                        g_ui.anchor_shown = true;
                        cp_anchor_scroll_act = st->last_activity;
                    }
                    g_ui.need_initial_jump = false;
                    if (g_ui.scroll_req > 0) g_ui.scroll_req = 0;
                }
                if (g_ui.hl_id[0] && g_ui.now < g_ui.hl_until) CHATLY_REDRAW(ui, "chat.mention_hl");   /* 024：高亮渐隐期间持续重绘 */
                if (g_ui.scroll_unread) {   /* 打开会话：首条未读放在视口上方（分隔条上留 8 点） */
                    g_ui.scroll_unread = false;
                    g_ui.need_initial_jump = false;
                    if (unread_row >= 0) scroll_jump(st, head + cy[unread_row] - 8, total);
                    else g_ui.scroll_req = 3;
                }
                /* 跳到消息（022 T031：置顶条 / 置顶列表 / 收藏）：目标出现在窗口里就把它放到视口上方 1/3 处 */
                if (cp_jump_id[0] && !cp_same_room(cp_jump_room)) cp_jump_id[0] = 0;
                for (int i = 0; cp_jump_id[0] && i < nl; i++) {
                    if (!lm[i]->id || strcmp(lm[i]->id, cp_jump_id) != 0) continue;
                    scroll_jump(st, head + cy[i] - sv_h / 3, total);
                    g_ui.scroll_req = 0;
                    g_ui.need_initial_jump = false;
                    if (g_ui.jump_hl) {   /* 024 @ 的跳转与引用 / 置顶 / 搜索等跳到某条：短暂高亮那条；落点到位 */
                        snprintf(g_ui.hl_id, sizeof g_ui.hl_id, "%s", cp_jump_id);
                        g_ui.hl_until = g_ui.now + 1.6;
                        g_ui.jump_hl = false;
                        if (strcmp(g_ui.land_id, cp_jump_id) == 0) g_ui.land_id[0] = 0;
                    }
                    cp_jump_id[0] = 0;
                    CHATLY_REDRAW(ui, "chat.jump");
                }
                /* 换会话：滚动区还是上一个会话的偏移，直接跳到底（不从旧位置动画过去，也不按旧偏移触发翻页；复核 M3） */
                if (conv_changed && n > 0 && g_ui.scroll_req > 0) scroll_jump(st, 1e9f, total);
                if (g_ui.scroll_req > 0) {
                    if (total > st->content_h) st->content_h = total;
                    cui_scroll_to(ui, "msgs", 1e9f);
                    st = msgs_scroll(ui);
                    g_ui.scroll_req--;
                    CHATLY_REDRAW(ui, "chat.scroll_req");
                }
                /* 记下本帧视口顶部的消息；同时算视口内最新一条服务端消息（已读上报）与是否在最新处 */
                cp_anchor_id[0] = 0;
                g_ui.visible_id[0] = 0;
                for (int i = 0; i < nl && !conv_changed; i++) {
                    const vm_msg *m = lm[i];
                    float top = head + cy[i], bot = top + lh[i];
                    if (!cp_anchor_id[0] && m->id && bot > st->y) {
                        snprintf(cp_anchor_id, sizeof cp_anchor_id, "%s", m->id);
                        cp_anchor_y = top;
                    }
                    if (m->id && !m->local && m->kind != VM_K_DATE && bot > st->y && top + MIN(lh[i], 24.0f) <= st->y + sv_h)
                        snprintf(g_ui.visible_id, sizeof g_ui.visible_id, "%s", m->id);
                    /* 视口内的历史消息：惰性取回应（服务端历史不带；bridge 去重、节流；T031 独立复核 M1） */
                    if (m->id && !m->local && bot > st->y && top < st->y + sv_h) bridge_reactions_want(g_ui.b, m->id);
                }
                float last_bot = nl ? head + cy[nl - 1] + lh[nl - 1] : 0;
                bool at_bottom = fill || last_bot <= st->y + sv_h + 4;
                /* 只有排过版的行才能宣称在最新处：时间线还没到（n 为 0 时 fill 恒真）或换会话首帧不算，
                 * 否则 visible_latest_id 为 NULL 的上报会让核心把整窗标成已读（复核 M1）；空会话以服务端页为准 */
                bool laid = nl > 0 || bridge_timeline_ready(g_ui.b);
                g_ui.at_latest = laid && !conv_changed && at_bottom && !tl->has_more_after;
                if (g_ui.at_latest) g_ui.unseen = 0;
                cp_prev_total = n > 0 ? total : 0;
                /* 滚到顶部附近（或内容不满一屏）且更早还有：向前翻一页；失败后等点击重试。换会话首帧或尚未完成首次落点时不判断 */
                /* 提前量约两屏（至少 400）：桌面滚轮 / 拖动滚动条翻得快，近顶才取容易顶到头等加载（同 Android 提前 40 条） */
                float prefetch = MAX(400.0f, 2 * sv_h);
                if (!conv_changed && !g_ui.need_initial_jump && !initial_jump && n > 0 && tl->has_more_before && !tl->loading_older && !older_failed && st->y < prefetch)
                    bridge_load_older(g_ui.b);
                /* 定位窗口滚到底部附近：向后翻一页（复核 M4）；失败后停止自动翻页，“回到最新”照常可用 */
                if (!conv_changed && n > 0 && tl->has_more_after && !tl->loading_newer && !bridge_newer_failed(g_ui.b) &&
                    last_bot - (st->y + sv_h) < prefetch)
                    bridge_load_newer(g_ui.b);
                /* 视口附近（含滚动目标、上下各留约两屏）的行做完整排版；其余行只占高度（022 T024） */
                int la = 0, lb = nl - 1;
                {
                    float lo = MIN(st->y, st->ty), hi = MAX(st->y, MIN(st->ty, total)) + sv_h;
                    float ov = MAX(1500.0f, 2 * sv_h);
                    la = nl; lb = -1;
                    for (int i = 0; i < nl; i++) {
                        float top = head + cy[i];
                        if (top + lh[i] < lo - ov) continue;
                        if (top > hi + ov) break;
                        if (i < la) la = i;
                        lb = i;
                    }
                    if (lb < 0) { la = 0; lb = nl - 1; }   /* 没有行落在范围内（滚动位置异常）：全部排版，保证内容高度不丢 */
                    /* 上报当前可视区（上下各留半屏缓冲）的消息下标范围，按需自动补翻历史消息；等待服务端锚点期间暂停以免译文撑高破坏落点。 */
                    if (!conv_changed && !g_ui.anchor_wait && nl > 0) {
                        float tr_ov = 0.5f * sv_h;
                        int va = -1, vb = -1;
                        for (int i = la; i <= lb; i++) {
                            if (lidx[i] < 0) continue;
                            float top = head + cy[i];
                            if (top + lh[i] < lo - tr_ov) continue;
                            if (top > hi + tr_ov) break;
                            if (va < 0) va = lidx[i];
                            vb = lidx[i];
                        }
                        bridge_translate_auto_range(g_ui.b, va, vb);
                    }
                }
                mlay_t *lays = cui_frame_alloc(ui, sizeof(mlay_t) * (size_t)(lb - la + 2));
                for (int i = la; i <= lb; i++) {
                    if (lidx[i] < 0) {
                        mlay_t *u = &lays[i - la];
                        memset(u, 0, sizeof *u);
                        u->m = lm[i]; u->c = c; u->mt = 8; u->bh = 26; u->h = 42; u->row_w = row_w; u->idx = -1;
                    } else {
                        lays[i - la] = layout_msg(ui, c, tl, g_ui.unread_from, lidx[i], row_w);
                    }
                }
#define LAY(i) lays[(i) - la]
                last_id = 0;
                dbg_nrows = 0;
                dbg_nreacts = 0;
                dbg_older = dbg_down = dbg_mention = RECT(0, 0, 0, 0);
                dbg_at_n = 0;
                dbg_scroll_y = st->y;
                dbg_scroll_ty = st->ty;
                sel_frame_begin(ui);
                bool right_click = cui_mouse_clicked(ui, CUI_MOUSE_RIGHT);
                bool sel_mode = bridge_sel_active(g_ui.b);   /* 多选（022 T030）：点行切换选中，不做文字选择 */
                bool mod_click = (cui_key_mods(ui) & (CUI_MOD_CTRL | CUI_MOD_SUPER)) != 0;   /* Ctrl / Cmd + 单击进入多选 */
                /* 多选时 Del / Backspace 删除所选（设计稿）：没有任何文本框有焦点（输入框、会话搜索框、其他 CUI 文本框），
                 * 且消息区有焦点（上次点的是消息行）或鼠标在消息区上（复核 M1） */
                if (efocus || g_ui.search_focus || cui_wants_keyboard(ui)) cp_msgs_focus = false;
                cui_vec2 mp = cui_mouse_pos(ui);
                bool msgs_hover = in_rect(mp, cp_msgs_area);
                if (sel_mode && !efocus && !g_ui.search_focus && !cui_wants_keyboard(ui) && (cp_msgs_focus || msgs_hover) && !overlay_is_open() &&
                    (cui_key_pressed(ui, CUI_KEY_DELETE) || cui_key_pressed(ui, CUI_KEY_BACKSPACE)))
                    chat_open_sel_confirm(false);
                cui_scroll(ui, .id = "msgs", .width = CUI_FILL, .height = CUI_FILL) {
                    cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_CENTER) {
                        cui_column(ui, .width = CUI_PX(wrap_w), .pad_top = 12, .pad_left = 20, .pad_right = 20, .pad_bottom = 8, .gap = 2) {
                            if (fill) cui_gap(ui, view_h - total);
                            if (show_older) {
                                static older_data od;
                                od.state = older_failed ? OLDER_FAILED : tl->loading_older ? OLDER_LOADING : OLDER_IDLE;
                                cui_canvas_result r = cui_canvas(ui, "older", CUI_FILL, CUI_PX(older_h), paint_older, &od, sizeof od);
                                od.hovered = r.hovered;
                                dbg_older = r.rect;
                                if (r.clicked && od.state != OLDER_LOADING) bridge_load_older(g_ui.b);
                            }
                            if (la > 0) cui_gap(ui, cy[la] - 2);   /* 视口外的行只占高度（行间距 2 与相邻元素的间距合并计算） */
                            for (int i = la; i <= lb; i++) {
                                static cui_vec2 mouse_of[256];
                                static bool hov_of[256];
                                int key = (LAY(i).idx + 1) & 255;
                                LAY(i).mouse = mouse_of[key];
                                LAY(i).hovered = hov_of[key];
                                LAY(i).sel_mode = sel_mode;
                                LAY(i).selectable = bridge_can_select(g_ui.b, LAY(i).m);
                                LAY(i).selected = sel_mode && LAY(i).m->id && bridge_sel_has(g_ui.b, LAY(i).m->id);
                                LAY(i).can_react = bridge_can_react(g_ui.b, LAY(i).m) && !bridge_msg_busy(g_ui.b, LAY(i).m->id);
                                LAY(i).react_busy = LAY(i).m->nreact && LAY(i).m->id && bridge_react_busy(g_ui.b, LAY(i).m->id);
                                LAY(i).can_quote = bridge_can_quote(g_ui.b, LAY(i).m);   /* 022 T030 */
                                LAY(i).quote_link = LAY(i).m->has_quote && LAY(i).m->quote_id && !LAY(i).m->quote_deleted;
                                cp_att_fill(&LAY(i));   /* 022 T032 */
                                cp_voice_fill(&LAY(i));   /* 022 T095 */
                                cui_push_id_int(ui, msg_push_id(&LAY(i)));
                                cui_canvas_result res = cui_canvas(ui, "m", CUI_FILL, CUI_PX(LAY(i).h), paint_msg, &LAY(i), sizeof LAY(i));
                                last_id = cui_last_id(ui);
                                cui_pop_id(ui);
                                mouse_of[key] = res.mouse;
                                hov_of[key] = res.hovered;
                                const vm_msg *m = LAY(i).m;
                                if (m->id && dbg_nrows < DBG_ROWS) {
                                    cui_rect rr0 = retry_rect(&LAY(i));
                                    snprintf(dbg_rows[dbg_nrows].id, sizeof dbg_rows[dbg_nrows].id, "%s", m->id);
                                    dbg_rows[dbg_nrows].row = res.rect;
                                    dbg_rows[dbg_nrows].retry = RECT(res.rect.x + rr0.x, res.rect.y + rr0.y, rr0.w, rr0.h);
                                    cui_rect q0 = LAY(i).quote_link ? quote_rect(&LAY(i)) : RECT(0, 0, 0, 0);
                                    dbg_rows[dbg_nrows].quote = q0.w > 0 ? RECT(res.rect.x + q0.x, res.rect.y + q0.y, q0.w, q0.h) : q0;
                                    cui_rect p0 = reply_btn_rect(&LAY(i));
                                    cui_rect sa0 = sender_avatar_rect(&LAY(i)), sn0 = sender_name_rect(ui, &LAY(i));
                                    dbg_rows[dbg_nrows].s_av = sa0.w > 0 ? RECT(res.rect.x + sa0.x, res.rect.y + sa0.y, sa0.w, sa0.h) : sa0;
                                    dbg_rows[dbg_nrows].s_nm = sn0.w > 0 ? RECT(res.rect.x + sn0.x, res.rect.y + sn0.y, sn0.w, sn0.h) : sn0;
                                    cui_rect a0 = att_btn_rect(&LAY(i));
                                    dbg_rows[dbg_nrows].att = a0.w > 0 ? RECT(res.rect.x + a0.x, res.rect.y + a0.y, a0.w, a0.h) : a0;
                                    cui_rect md = media_rect(&LAY(i));
                                    for (int pk = 0; pk < 4; pk++) {
                                        cui_rect po = poll_opt_rect(&LAY(i), pk);
                                        dbg_rows[dbg_nrows].popt[pk] = po.w > 0 ? RECT(res.rect.x + po.x, res.rect.y + po.y, po.w, po.h) : po;
                                    }
                                    cui_rect pr0 = poll_retry_rect(&LAY(i));
                                    dbg_rows[dbg_nrows].pretry = pr0.w > 0 ? RECT(res.rect.x + pr0.x, res.rect.y + pr0.y, pr0.w, pr0.h) : pr0;
                                    dbg_rows[dbg_nrows].media = md.w > 0 ? RECT(res.rect.x + md.x, res.rect.y + md.y, md.w, md.h) : md;
                                    for (int tk = 0; tk < VM_MEDIA_MAX; tk++) {   /* 相册各格（022 B4） */
                                        cui_rect tr0 = album_tile_rect(&LAY(i), tk);
                                        dbg_rows[dbg_nrows].tile[tk] = tr0.w > 0 ? RECT(res.rect.x + tr0.x, res.rect.y + tr0.y, tr0.w, tr0.h) : tr0;
                                    }
                                    cui_rect vb0 = m->kind == VM_K_VOICE ? voice_btn_rect(&LAY(i)) : RECT(0, 0, 0, 0);   /* 022 T095 */
                                    cui_rect vw0 = m->kind == VM_K_VOICE ? voice_wave_rect(&LAY(i)) : RECT(0, 0, 0, 0);
                                    dbg_rows[dbg_nrows].voice = vb0.w > 0 ? RECT(res.rect.x + vb0.x, res.rect.y + vb0.y, vb0.w, vb0.h) : vb0;
                                    dbg_rows[dbg_nrows].wave = vw0.w > 0 ? RECT(res.rect.x + vw0.x, res.rect.y + vw0.y, vw0.w, vw0.h) : vw0;
                                    dbg_rows[dbg_nrows].fwd = LAY(i).fwd ? RECT(res.rect.x + LAY(i).bx + 10, res.rect.y + LAY(i).mt + 6 + LAY(i).fwd_y,
                                                                                LAY(i).bw - 20, 18) : RECT(0, 0, 0, 0);
                                    dbg_rows[dbg_nrows++].reply = reply_btn_shown(&LAY(i))
                                        ? RECT(res.rect.x + p0.x, res.rect.y + p0.y, p0.w, p0.h) : RECT(0, 0, 0, 0);
                                }
                                if (m->id && dbg_nreacts < DBG_ROWS) {
                                    snprintf(dbg_reacts[dbg_nreacts].id, sizeof dbg_reacts[dbg_nreacts].id, "%s", m->id);
                                    dbg_reacts[dbg_nreacts].n = LAY(i).nreact_r;
                                    for (int k = 0; k < LAY(i).nreact_r; k++) {
                                        cui_rect q = react_rect(&LAY(i), k);
                                        dbg_reacts[dbg_nreacts].chip[k] = RECT(res.rect.x + q.x, res.rect.y + q.y, q.w, q.h);
                                    }
                                    cui_rect qa = react_add_rect(&LAY(i));
                                    dbg_reacts[dbg_nreacts++].add = LAY(i).can_react && !sel_mode && !LAY(i).nbig
                                        ? RECT(res.rect.x + qa.x, res.rect.y + qa.y, qa.w, qa.h) : RECT(0, 0, 0, 0);
                                }
                                if (res.clicked) cp_msgs_focus = true;
                                if (sel_mode) {   /* 多选：点行切换；右键照常给菜单 */
                                    if (res.clicked && m->id) bridge_sel_toggle(g_ui.b, m->id);
                                    if (right_click && res.hovered && m->id) cp_open_msg_menu(m, res.rect.x + res.mouse.x, res.rect.y + res.mouse.y);
                                    continue;
                                }
                                if (res.clicked && mod_click && LAY(i).selectable) {
                                    bridge_sel_begin(g_ui.b, m->id);
                                    continue;
                                }
                                if (res.clicked && m->sender_id && c->type == VM_ROOM_GROUP) {   /* 点发送者头像 / 名字：成员菜单（发消息 / 资料） */
                                    cui_rect sa = sender_avatar_rect(&LAY(i)), sn = sender_name_rect(ui, &LAY(i));
                                    cui_rect sq = sa.w > 0 && in_rect(res.mouse, sa) ? sa : sn.w > 0 && in_rect(res.mouse, sn) ? sn : RECT(0, 0, 0, 0);
                                    if (sq.w > 0) {
                                        page_groups_member_menu(c->id, m->sender_id, m->sender, NULL, m->admin ? BRIDGE_ROLE_ADMIN : BRIDGE_ROLE_UNKNOWN,
                                                                RECT(res.rect.x + sq.x, res.rect.y + sq.y, sq.w, sq.h));
                                        continue;
                                    }
                                }
                                if (m->kind == VM_K_TEXT && m->has_lp && cp_link_card(&LAY(i), ui, res.mouse, res.hovered, res.clicked)) continue;   /* 022 T035 */
                                if (m->kind == VM_K_POLL && cp_poll_row(&LAY(i), ui, res.mouse, res.hovered, res.clicked)) continue;   /* 022 T035 */
                                /* 附件按钮（022 T032）：上传 / 下载中取消，文件没下载时下载，已有时在文件夹中显示 */
                                cui_rect abr = att_btn_rect(&LAY(i));
                                if (abr.w > 0 && in_rect(res.mouse, abr)) {
                                    int st = LAY(i).att_state;
                                    if (res.hovered) {
                                        cui_set_cursor(ui, CUI_CURSOR_HAND);
                                        const char *tip = st == ATT_UPLOADING ? TR(outgoingCancel) : st == ATT_DOWNLOADING ? TR(msgactCancel)
                                                        : st == ATT_SAVED ? TR(attachOpenFolder) : m->att_key && m->att_key[0] ? TR(attachDownload) : NULL;
                                        if (tip) overlay_tooltip(0xa77a0000u ^ (unsigned)msg_push_id(&LAY(i)), RECT(res.rect.x + abr.x, res.rect.y + abr.y, abr.w, abr.h), tip);
                                    }
                                    if (res.clicked) { cp_att_click(&LAY(i)); continue; }
                                }
                                /* 语音气泡：播放 / 暂停、点波形跳转（022 T095） */
                                if (cp_voice_click(ui, &LAY(i), &res)) continue;
                                /* 点图片 / 视频卡片：打开查看器（022 T033；视频在查看器里播放，022 T095） */
                                cui_rect mrc = media_rect(&LAY(i));
                                if (mrc.w > 0 && in_rect(res.mouse, mrc) && cp_viewer_can_open(m)) {
                                    if (res.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
                                    if (res.clicked) { cp_viewer_open(m, album_hit(&LAY(i), res.mouse)); continue; }
                                }
                                /* 引用块：跳到被引用的消息（原消息已撤回 / 删除时引用块显示占位、不可点；022 T030） */
                                cui_rect qrc = quote_rect(&LAY(i));
                                if (LAY(i).quote_link && qrc.w > 0 && in_rect(res.mouse, qrc)) {
                                    if (res.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
                                    if (res.clicked) { cp_jump_to(m->quote_id); continue; }
                                }
                                /* 悬停回复按钮、悬停时 ⌘R / Ctrl+R：引用这条 */
                                if (reply_btn_shown(&LAY(i)) && in_rect(res.mouse, reply_btn_rect(&LAY(i)))) {
                                    cui_rect qa = reply_btn_rect(&LAY(i));
                                    if (res.hovered) overlay_tooltip(0x4e9b0000u ^ (unsigned)msg_push_id(&LAY(i)), RECT(res.rect.x + qa.x, res.rect.y + qa.y, qa.w, qa.h),
                                                                     TR(msgactReply));
                                    if (res.clicked) { cp_start_quote(m); continue; }
                                }
                                if (res.hovered && LAY(i).can_quote && !overlay_is_open() && cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_R)) cp_start_quote(m);
                                cui_vec2 to;   /* 正文可选中复制（T091） */
                                if (dbg_at_on && LAY(i).nat > 0 && m->id && msg_text_origin(&LAY(i), &to)) {   /* 无头场景：找每个 @名字 里的一个点 */
                                    for (int k = 0; k < LAY(i).nat; k++) {
                                        dbg_at_n = dbg_at_n < 24 ? dbg_at_n : 23;
                                        for (float yy = 0; yy < LAY(i).text.h; yy += 3) {
                                            bool got = false;
                                            for (float xx = 0; xx < LAY(i).text.w; xx += 3)
                                                if (msg_mention_at(ui, &LAY(i), xx, yy) == k) {
                                                    snprintf(dbg_at[dbg_at_n].id, sizeof dbg_at[0].id, "%s", m->id);
                                                    dbg_at[dbg_at_n].k = k;
                                                    dbg_at[dbg_at_n].pt = V2(res.rect.x + to.x + xx, res.rect.y + to.y + yy);
                                                    dbg_at_n++;
                                                    got = true;
                                                    break;
                                                }
                                            if (got) break;
                                        }
                                    }
                                }
                                if (msg_text_origin(&LAY(i), &to) && sel_pointer(ui, m->id, LAY(i).mtext ? LAY(i).mtext : m->text, &LAY(i).text, to, res)) {
                                    cui_set_cursor(ui, CUI_CURSOR_TEXT);
                                    char lurl[2100];   /* 链接：悬停手形，点击打开（拖选后松手不算点击） */
                                    int lkind = text_link_at(&LAY(i).text, res.mouse.x - to.x, res.mouse.y - to.y, lurl, sizeof lurl);
                                    if (lkind) {
                                        cui_set_cursor(ui, CUI_CURSOR_HAND);
                                        int sa = 0, sb = 0;
                                        if (res.clicked && !(sel_range(m->id, &sa, &sb) && sa < sb)) { cp_open_entity(lkind, lurl); continue; }
                                    }
                                    int atk = lkind ? -1 : msg_mention_at(ui, &LAY(i), res.mouse.x - to.x, res.mouse.y - to.y);   /* 024：@名字 */
                                    if (atk >= 0) {
                                        cui_set_cursor(ui, CUI_CURSOR_HAND);
                                        int sa = 0, sb = 0;
                                        if (res.clicked && !(sel_range(m->id, &sa, &sb) && sa < sb)) {
                                            const vm_mention_who *w = &LAY(i).at[atk].who;
                                            page_groups_member_menu(c->id, w->id, w->name, w->username[0] ? w->username : NULL, w->role,
                                                                    RECT(res.rect.x + res.mouse.x, res.rect.y + res.mouse.y, 1, 1));
                                            continue;
                                        }
                                    }
                                }
                                int rk = res.clicked ? react_hit(&LAY(i), res.mouse) : -1;   /* 点回应胶囊：切换（022 T031） */
                                if (rk >= 0 && bridge_can_react(g_ui.b, m)) cp_toggle_react(m->id, m->reacts[rk].key);
                                if (res.clicked && react_add_shown(&LAY(i)) && in_rect(res.mouse, react_add_rect(&LAY(i)))) cp_open_react_picker(m);
                                if (res.hovered && react_add_shown(&LAY(i)) && in_rect(res.mouse, react_add_rect(&LAY(i)))) {
                                    cui_rect qa = react_add_rect(&LAY(i));
                                    overlay_tooltip(0x7eac0000u ^ (unsigned)msg_push_id(&LAY(i)), RECT(res.rect.x + qa.x, res.rect.y + qa.y, qa.w, qa.h),
                                                    TR(msgreactAction));
                                }
                                bool undelivered = m->me && (m->status == VM_ST_FAILED || m->status == VM_ST_UNCERTAIN);
                                cui_rect rr = retry_rect(&LAY(i));
                                bool on_retry = undelivered && in_rect(res.mouse, rr);
                                float wx = res.rect.x + res.mouse.x, wy = res.rect.y + res.mouse.y;
                                if (on_retry && res.hovered)
                                    overlay_tooltip(0x5e7d0000u ^ (unsigned)msg_push_id(&LAY(i)), RECT(res.rect.x + rr.x, res.rect.y + rr.y, rr.w, rr.h),
                                                    m->status == VM_ST_UNCERTAIN ? TR(outgoingUncertain) : TR(convSendFailed));
                                if (res.clicked && on_retry) {
                                    /* 确定没发出去：直接重发；不确定：可能已经发出，先给出重发 / 丢弃让用户决定 */
                                    if (m->status == VM_ST_FAILED) {
                                        if (!bridge_retry(g_ui.b, m->id)) overlay_toast(TR(reasonWaitPreviousSend), 0);   /* 上传记录满（复核 L5） */
                                    } else cp_open_msg_menu(m, wx, wy);
                                } else if (right_click && res.hovered && m->id) {
                                    cp_open_msg_menu(m, wx, wy);   /* 没有可用条目时不打开 */
                                }
                            }
                            if (lb >= 0 && lb < nl - 1) cui_gap(ui, acc - cy[lb + 1] - 2);
                        }
                    }
                }
                sel_frame_end(ui);
                if (g_ui.anchor_wait && g_ui.anchor_shown && !initial_jump) {
                    st = msgs_scroll(ui);
                    bool user_input = st->last_activity != cp_anchor_scroll_act || st->drag_y;
                    if (user_input) {
                        g_ui.anchor_user_scrolled = !fill && last_bot > st->ty + sv_h + 4;
                        cp_anchor_scroll_act = st->last_activity;
                    }
                }
#undef LAY
                static bool m_was_down;
                bool m_down = cui_mouse_down(ui, CUI_MOUSE_LEFT);
                cp_mention_last = RECT(0, 0, 0, 0);
                if (mention) {
                    mention_data md = { mention, wrap_w };
                    cui_canvas_result mr = cui_canvas(ui, "mention", CUI_FILL, CUI_PX(cp_mention_height(mention)), cp_paint_mention, &md, sizeof md);
                    cp_mention_last = cp_mention_box(mr.rect, wrap_w, mention);
                    /* 按下即接受：按下时输入框已失焦，等松开候选就收了 */
                    int hit = cp_mention_hit(mr.rect, wrap_w, cui_mouse_pos(ui), mention);
                    if (hit >= 0 && m_down && !m_was_down && !overlay_is_open()) cp_mention_click(hit);
                }
                m_was_down = m_down;
                dbg_editbar_x = RECT(0, 0, 0, 0);
                if (cp_editing_id[0] && !c->peer_account_deleted) {
                    static editbar_data ebd;
                    const char *craw = bridge_msg_content(g_ui.b, cp_editing_id);
                    char *eraw = craw ? cp_plain_dup(craw) : NULL;   /* 当前原文（去掉片段标记，复核 L3）；不在窗口时用最后所知的原文 */
                    bridge_draft_summary(eraw ? eraw : cp_edit_src ? cp_edit_src : "", cp_ebprev, sizeof cp_ebprev);   /* 原文首行 */
                    free(eraw);
                    ebd.preview = cp_ebprev;
                    ebd.icon = "edit";
                    ebd.title = TR(msgactEditing);
                    ebd.wrap_w = wrap_w;
                    cui_canvas_result er = cui_canvas(ui, "editbar", CUI_FILL, CUI_PX(46), cp_paint_editbar, &ebd, sizeof ebd);
                    ebd.mouse = er.mouse;
                    ebd.hovered = er.hovered;
                    cui_rect xl = cp_editbar_close(er.rect.w, wrap_w);
                    dbg_editbar_x = RECT(er.rect.x + xl.x, er.rect.y + xl.y, xl.w, xl.h);
                    if (er.clicked && in_rect(er.mouse, xl)) cp_cancel_edit();
                }
                dbg_quotebar_x = RECT(0, 0, 0, 0);
                cp_build_linkbar(ui, wrap_w, c);   /* 022 T035：链接预览条 */
                cp_build_sendtr(ui, wrap_w, c);    /* 发送前翻译开关（014 / 019 FR-030） */
                cp_build_asr_bar(ui, wrap_w);      /* TinyASR 录音转文字进度条 */
                if (cp_quote_id[0] && !cp_editing_id[0] && !c->peer_account_deleted) {   /* 引用条（022 T030，设计稿 .dk-bar 的回复态） */
                    static editbar_data qbd;
                    qbd.preview = cp_quote_prev;
                    qbd.icon = "reply";
                    qbd.title = cp_quote_title;
                    qbd.wrap_w = wrap_w;
                    cui_canvas_result qr = cui_canvas(ui, "quotebar", CUI_FILL, CUI_PX(46), cp_paint_editbar, &qbd, sizeof qbd);
                    qbd.mouse = qr.mouse;
                    qbd.hovered = qr.hovered;
                    cui_rect xl = cp_editbar_close(qr.rect.w, wrap_w);
                    dbg_quotebar_x = RECT(qr.rect.x + xl.x, qr.rect.y + xl.y, xl.w, xl.h);
                    if (qr.clicked && in_rect(qr.mouse, xl)) cp_quote_clear();
                    else if (qr.clicked) cp_jump_to(cp_quote_id);   /* 点引用条：跳到被引用的消息 */
                }
                /* 输入栏：居中最大 760，pad 0 14 14 */
                cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_CENTER) {
                    cui_row(ui, .width = CUI_PX(wrap_w), .pad_left = 14, .pad_right = 14, .pad_bottom = 14, .gap = 8, .height = CUI_PX(64 + extra),
                            .align = CUI_ALIGN_END) {
                        static composer_data cd;
                        cd.disabled = c->peer_account_deleted;
                        cd.has_text = cp_composer_ready && editor_len(&cp_composer.ed) > 0;
                        if (cp_rec_active() && !cd.disabled) {   /* 录音中：录音条替换输入框与发送（022 T095） */
                            cp_build_rec_bar(ui);
                            dbg_send = RECT(0, 0, 0, 0);
                        }
                        else {
                        cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_PX(50 + extra)) {
                            cui_canvas_result res = cui_canvas(ui, "cbox", CUI_FILL, CUI_FILL, paint_composer_box, &cd, sizeof cd);
                            dbg_clip = cd.disabled ? RECT(0, 0, 0, 0) : RECT(res.rect.x + 6, res.rect.y + res.rect.h - 50, 42, 50);
                            cp_emoji_anchor = cd.disabled ? RECT(0, 0, 0, 0) : RECT(res.rect.x + res.rect.w - 48, res.rect.y + res.rect.h - 50, 42, 50);
                            cd.mouse = res.mouse;
                            cd.hovered = res.hovered;
                            if (res.clicked && !cd.disabled) {
                                bool bottom = res.mouse.y > res.rect.h - 50;   /* 图标在底行 */
                                if (bottom && res.mouse.x < 48) {   /* 附件菜单（设计稿：图片或视频、文件、拖入提示；022 T032） */
                                    if (cp_send_block_text()) overlay_toast(cp_send_block_text(), 0);   /* FR-027 */
                                    else if (!bridge_can_attach(g_ui.b)) overlay_toast(TR(attachUnavailable), 0);
                                    else {
                                        ov_item ai[3] = { { .label = TR(v4AttachPhotoOrVideo), .icon = "image", .id = 1 },
                                                          { .label = TR(v4AttachFile), .icon = "file", .id = 2 },
                                                          { .label = TR(v4AttachDropHint), .flags = OV_ITEM_HEADER } };
                                        overlay_menu_around(TAG_ATTACH_MENU, ai, 3, RECT(res.rect.x + 6, res.rect.y + res.rect.h - 50, 42, 50), true,
                                                            OV_ALIGN_START, 0);
                                    }
                                }
                                else if (bottom && res.mouse.x > res.rect.w - 48) cp_emoji_toggle();   /* 表情面板（022 T034） */
                                else ed_view_focus(&cp_composer, ui);   /* 点输入框空白处也聚焦 */
                            }
                            if (!cd.disabled && cp_composer_ready) {
                                cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .pad_left = 52, .pad_right = 52, .align = CUI_ALIGN_CENTER) {
                                    ed_view_build(&cp_composer, ui, "composer", CUI_FILL, &est);
                                }
                            }
                        }
                        static composer_data sd2;
                        sd2.disabled = cd.disabled;
                        sd2.has_text = cd.has_text;
                        sd2.blocked = !cd.disabled && block != NULL;
                        cui_canvas_result sr = cui_canvas(ui, "send", cd.disabled ? CUI_PX(112) : CUI_PX(50), CUI_PX(50), paint_send, &sd2, sizeof sd2);
                        dbg_send_btn = sr.rect;
                        sd2.hovered = sr.hovered;
                        dbg_send = sr.rect;
                        static bool mic_was_down;   /* 麦克风：按下即开始录（松开由 chat_media.c 判断发送 / 免按 / 取消） */
                        bool mic_down = sr.pressed && !cd.disabled && !cd.has_text;
                        if (mic_down && !mic_was_down) cp_rec_press(ui, sr.rect);
                        mic_was_down = mic_down;
                        if (sr.hovered && !cd.disabled && !cd.has_text) overlay_tooltip(0x6d696301u, sr.rect, TR(voiceStart));
                        if (sr.clicked) {
                            if (cd.disabled) chat_list_confirm_delete(c, false);   /* 对方已注销：删除聊天（022 T030） */
                            else if (sd2.blocked) overlay_toast(cp_send_block_text(), 0);   /* FR-027：说明原因，正文留在输入框 */
                            else if (cd.has_text) cp_send_draft(ui);
                        }
                        }
                    }
                }
                /* 是否离开底部：最后一条消息的底边超出滚动视口 */
                (void)last_id;
            }
            cp_build_drop(ui, c);   /* 拖入文件（022 T094） */
            /* 回到最新按钮（右下，带新消息数；定位窗口里点它回到最新）与 toast（顶部居中） */
            if (c->unread <= 0 || c->unread > unread_jumped_n) unread_jumped_room[0] = 0;   /* 未读清零或又来新的：下一次点击重新先跳第一条未读 */
            dbg_wait = RECT(0, 0, 0, 0);
            bool can_down = tl->count > 0 || bridge_timeline_ready(g_ui.b);
            if (hold || (tl->count == 0 && (tl->loading || !bridge_timeline_ready(g_ui.b)))) {
                cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER, .pad_bottom = 64) {
                    dbg_wait = cui_canvas(ui, "tl-wait", CUI_PX(44), CUI_PX(44), paint_tl_wait, NULL, 0).rect;
                }
            }
            if (!hold && c->type == VM_ROOM_GROUP && c->mention_n > 0 && !g_ui.land_id[0]) {   /* 024：未读 @ 快捷按钮 */
                bool down_vis = can_down && (!g_ui.at_latest || tl->has_more_after);
                static down_data md;
                md.count = c->mention_n;
                cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_END, .justify = CUI_JUSTIFY_END,
                           .pad_right = 23, .pad_bottom = 83 + (down_vis ? 51 + 8 : 0)) {
                    cui_canvas_result r = cui_canvas(ui, "mention-btn", CUI_PX(41), CUI_PX(51), paint_mention_btn, &md, sizeof md);
                    dbg_mention = r.rect;
                    md.hovered = r.hovered;
                    if (r.clicked) cp_mention_jump(ui, c, tl);
                    if (r.hovered) overlay_tooltip(0x024b7e01u, r.rect, TR(convJumpToMention));
                }
            }
            if (!hold && can_down && (!g_ui.at_latest || tl->has_more_after)) {
                static down_data dd;
                dd.count = c->unread;   /* 会话当前未读数（随视口已读递减，015 FR-023），不是离开底部后的新消息数 */
                cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_END, .justify = CUI_JUSTIFY_END,
                           .pad_right = 23, .pad_bottom = 83) {
                    cui_canvas_result r = cui_canvas(ui, "down", CUI_PX(41), CUI_PX(51), paint_down_btn, &dd, sizeof dd);
                    dd.hovered = r.hovered;
                    dbg_down = r.rect;
                    if (r.clicked) {
                        /* 有未读：第一次点击跳到第一条未读，再点才到最新（015 FR-023） */
                        bool partial = false;
                        const char *first = c->unread > 0 && strcmp(unread_jumped_room, c->id) != 0 ? bridge_unread_anchor(tl, c->unread, &partial) : NULL;
                        if (first) {
                            snprintf(unread_jumped_room, sizeof unread_jumped_room, "%s", c->id);
                            unread_jumped_n = c->unread;
                            cp_jump_to_plain(first);
                            r.clicked = false;
                        }
                    }
                    if (r.clicked) {
                        /* 定位窗口：最新窗口异步到达，到了再滚到底（app_frame 看 await_latest；复核 M4） */
                        if (tl->has_more_after) {
                            bridge_open_latest(g_ui.b);
                            g_ui.await_latest = true;
                        } else {
                            g_ui.scroll_req = 3;
                        }
                        g_ui.unseen = 0;
                    }
                    if (r.hovered) overlay_tooltip(0x0d0e0f01u, r.rect, TR(convJumpToLatest));
                }
            }
            if (g_ui.toast_until > g_ui.now && g_ui.toast[0]) {
                float w = text_w(ui, F_REG, 14, g_ui.toast, -1) + 32;
                cui_column(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .pad_top = 16) {
                    cui_canvas(ui, "toast", CUI_PX(w), CUI_PX(36), paint_toast, NULL, 0);
                }
            }
        }
    }
}
