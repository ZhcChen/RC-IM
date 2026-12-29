/* 会话页：转发（022 T030）——打开入口与目标选择弹窗。 */
#include "chat_internal.h"

/* 转发目标选择（022 T030）：来源会话、要转发的消息（按时间线顺序）、已选目标、搜索词与附言 */
bool cp_fwd_open;
static char fwd_room[257];
static char *fwd_ids[BRIDGE_FWD_MSGS_MAX];
static int fwd_n;
static bool fwd_from_sel;
static char fwd_tgt[BRIDGE_FWD_TARGETS_MAX][257];
static int fwd_nt;
static char fwd_q[128], fwd_note[1024];
static char fwd_prev[256];
void cp_fwd_close(void) {
    for (int i = 0; i < fwd_n; i++) free(fwd_ids[i]);
    fwd_n = fwd_nt = 0;
    cp_fwd_open = fwd_from_sel = false;
    fwd_q[0] = fwd_note[0] = fwd_prev[0] = 0;
}
char cp_copy_key[257];   /* 最近一次“复制”要等下载完成的附件 key（只认最近这次；换会话、重置作废） */

/* 打开转发目标选择：ids 为当前会话里要转发的消息（按时间线顺序） */
void cp_open_forward(const char *const *ids, int n, bool from_sel) {
    cp_fwd_close();
    for (int i = 0; i < n && fwd_n < BRIDGE_FWD_MSGS_MAX; i++) {
        size_t k = strlen(ids[i]);
        char *s = malloc(k + 1);
        if (!s) break;
        memcpy(s, ids[i], k + 1);
        fwd_ids[fwd_n++] = s;
    }
    if (!fwd_n) return;
    fwd_prev[0] = 0;
    for (int i = 0; i < fwd_n && !fwd_prev[0]; i++) {   /* 摘要取第一条窗口里的（窗口外的没有内容可显示） */
        const vm_msg *m = cp_current_msg(fwd_ids[i]);
        if (m) cp_msg_brief(m, fwd_prev, sizeof fwd_prev);
    }
    fwd_from_sel = from_sel;
    cp_remember_room(fwd_room, sizeof fwd_room);
    cp_fwd_open = true;
}
/* 多选头部“转发”：窗口里的所选全部可转发时打开；窗口外的所选按 id 照常转发（核心只需 message_id 与来源会话）。
 * 超过一次转发的上限（100 条）时提示、不打开（没有专用文案键，用“不能转发”，缺口已登记；独立复核 低1 / 低6） */
void chat_open_forward_sel(void) {
    if (!bridge_sel_can_forward(g_ui.b) || bridge_sel_total(g_ui.b) > BRIDGE_FWD_MSGS_MAX) {
        overlay_toast(TR(reasonCannotForward), 0);
        return;
    }
    const char *ids[BRIDGE_FWD_MSGS_MAX];
    int n = bridge_sel_ids_all(g_ui.b, ids, BRIDGE_FWD_MSGS_MAX);
    cp_open_forward(ids, n, true);
}
void page_chat_open_forward(const char *id) {
    const vm_msg *m = cp_current_msg(id);
    if (m && bridge_can_forward(g_ui.b, m)) cp_open_forward(&id, 1, false);
}
void page_chat_jump(const char *id) { cp_jump_to(id); }

/* ---- 转发目标选择（022 T030，设计稿 modal:forward，宽 420）：搜索、已选目标（可移除）、会话列表（多选）、
 * 预览“转发消息 · 摘要”、附言、发送（n 个目标时“发送 (n)”）。目标排除来源会话与对方已注销的私聊（收藏夹在内）；
 * 一个目标时发送后进入该会话（设计稿），结果按 n/m 汇总提示（bridge_op_notice） ---- */
typedef struct { const char *name; char sub[96]; int av; bool saved, online, on; cui_vec2 mouse; bool hovered; } fwdrow_data;
static void paint_fwdrow(cui_ctx *ui, cui_rect r, void *user) {
    const fwdrow_data *d = user;
    if (d->hovered) cui_draw_rect(ui, RECT(r.x + 8, r.y, r.w - 16, r.h), CUI_CORNERS(10), P.bg_hover);
    draw_avatar(ui, r.x + 20, r.y + 8, 40, d->name, d->av, d->saved, d->online, P.bg);
    float x = r.x + 72, right = r.x + r.w - 20 - 22 - 12;
    if (d->sub[0]) {
        draw_line_ell(ui, F_SEMI, 15, x, r.y + 8, 20, P.text, d->name, right - x);
        draw_line_ell(ui, F_REG, 13, x, r.y + 29, 18, P.text2, d->sub, right - x);
    } else draw_line_ell(ui, F_SEMI, 15, x, r.y + 18, 20, P.text, d->name, right - x);
    ui_paint_round_check(ui, r.x + r.w - 20 - 22, r.y + 17, d->on, false);
}
#define FWD_CHIP_H 30.0f
typedef struct { const char *name[BRIDGE_FWD_TARGETS_MAX]; int av[BRIDGE_FWD_TARGETS_MAX]; bool saved[BRIDGE_FWD_TARGETS_MAX];
                 cui_rect rc[BRIDGE_FWD_TARGETS_MAX]; int n; cui_vec2 mouse; bool hovered; } fwdchips_data;
static void paint_fwdchips(cui_ctx *ui, cui_rect r, void *user) {
    const fwdchips_data *d = user;
    for (int i = 0; i < d->n; i++) {
        cui_rect c = RECT(r.x + d->rc[i].x, r.y + d->rc[i].y, d->rc[i].w, d->rc[i].h);
        bool hov = d->hovered && in_rect(d->mouse, d->rc[i]);
        cui_draw_rect(ui, c, CUI_CORNERS(FWD_CHIP_H / 2), hov ? cui_mix(P.accent_soft, P.accent, 0.12f) : P.accent_soft);
        draw_avatar(ui, c.x + 3, c.y + 3, 24, d->name[i], d->av[i], d->saved[i], false, P.accent_soft);
        draw_line_ell(ui, F_MED, 13, c.x + 32, c.y, FWD_CHIP_H, P.accent, d->name[i], c.w - 32 - 24);
        icon_c(ui, "close", RECT(c.x + c.w - 24, c.y + 5, 20, 20), 14, P.accent);
    }
}
typedef struct { char title[96]; const char *prev; } fwdprev_data;
static void paint_fwdprev(cui_ctx *ui, cui_rect r, void *user) {
    const fwdprev_data *d = user;
    cui_draw_rect(ui, RECT(r.x, r.y, r.w, 1), CUI_CORNERS(0), P.sep);
    icon_at(ui, "forward", r.x + 20, r.y + 10, 18, P.accent);
    float tw = text_w(ui, F_SEMI, 13, d->title, -1);
    draw_str(ui, F_SEMI, 13, r.x + 44, r.y + 1, 36, P.accent, d->title, -1);
    if (d->prev && d->prev[0]) {
        char tail[300];
        snprintf(tail, sizeof tail, " · %s", d->prev);
        draw_line_ell(ui, F_REG, 13, r.x + 44 + tw, r.y + 1, 36, P.text2, tail, r.w - 44 - tw - 20);
    }
}
static bool fwd_has(const char *room) {
    for (int i = 0; i < fwd_nt; i++)
        if (strcmp(fwd_tgt[i], room) == 0) return true;
    return false;
}
static void fwd_toggle(const char *room) {
    for (int i = 0; i < fwd_nt; i++)
        if (strcmp(fwd_tgt[i], room) == 0) {
            memmove(fwd_tgt[i], fwd_tgt[i + 1], sizeof fwd_tgt[0] * (size_t)(fwd_nt - i - 1));
            fwd_nt--;
            return;
        }
    if (fwd_nt >= BRIDGE_FWD_TARGETS_MAX) { overlay_toast(TR(reasonCannotForward), 0); return; }
    snprintf(fwd_tgt[fwd_nt++], sizeof fwd_tgt[0], "%s", room);
}
/* 转发提交成功之后收尾：关弹窗、结束选择；只转发给一个聊天时进入它 */
static void fwd_done(void) {
    bool from_sel = fwd_from_sel;
    int nt = fwd_nt;
    char first[257];
    snprintf(first, sizeof first, "%s", fwd_nt > 0 ? fwd_tgt[0] : "");
    cp_fwd_close();
    if (from_sel) bridge_sel_end(g_ui.b);
    if (nt == 1 && first[0]) page_open_chat(first);   /* 设计稿：转发给一个聊天后进入它 */
}
/* 附言先翻译再转发的结果：成功（已交给核心）收尾；失败弹窗留着（目标与附言不丢），提示走通用路径 */
bool cp_fwd_sendtr_result(const bridge_tool_result *r) {
    if (r->status == BRIDGE_RES_OK) {
        if (cp_fwd_open && cp_same_room(r->key)) fwd_done();
        return true;
    }
    if (r->status == BRIDGE_RES_FAILED && r->submit_failed) {   /* 译文有了，核心没受理转发 */
        overlay_toast(TR(reasonCannotForward), 0);
        return true;
    }
    return r->status == BRIDGE_RES_CANCELLED;
}
static void fwd_send(void) {
    if (bridge_send_tr_busy(g_ui.b)) { overlay_toast(TR(reasonWaitPreviousSend), 0); return; }
    const char *ids[BRIDGE_FWD_MSGS_MAX], *tg[BRIDGE_FWD_TARGETS_MAX];
    int n = 0;
    for (int i = 0; i < fwd_n; i++) {   /* 窗口里期间被撤回 / 删除的不再转发；窗口外的按 id 照常转发（独立复核 低1） */
        const vm_msg *m = cp_current_msg(fwd_ids[i]);
        if (!m || bridge_can_forward(g_ui.b, m)) ids[n++] = fwd_ids[i];
    }
    for (int i = 0; i < fwd_nt; i++) tg[i] = fwd_tgt[i];
    /* 发送前翻译：附言先译成默认语言对的目标语言再转发（译文进附言、原文随请求带 original_text；收藏夹目标发原文）。
     * 语言对目前取账号默认（没有按目标会话取语言的来源）；只剩链接 / 提及 / 表情的附言不翻译 */
    int a = 0, b = 0;
    bridge_utf8_trim(fwd_note, (int)strlen(fwd_note), &a, &b);
    if (n && fwd_nt && b > a && cp_sendtr_effective(NULL) && bridge_send_tr_needed(fwd_note + a)) {
        char note[sizeof fwd_note];
        snprintf(note, sizeof note, "%.*s", b - a, fwd_note + a);
        for (int i = 0; i < n; i++)   /* 与直接转发同一检查：目标与消息都合法才翻译（免得译完才发现不能转发） */
            if (!ids[i][0]) { overlay_toast(TR(reasonCannotForward), 0); return; }
        bridge_send_tr_job j = { .kind = BRIDGE_STX_FORWARD, .text = note, .fwd_ids = ids, .nfwd = n, .fwd_targets = tg, .ntargets = fwd_nt };
        if (!bridge_send_tr_begin(g_ui.b, &j)) overlay_toast(TR(sendTranslationFailed), 0);
        return;   /* 结果到了再收尾（cp_fwd_sendtr_result） */
    }
    if (!n || !fwd_nt || !bridge_forward(g_ui.b, ids, n, tg, fwd_nt, fwd_note)) {
        overlay_toast(TR(reasonCannotForward), 0);   /* 弹窗留着（目标与附言不丢） */
        return;
    }
    fwd_done();
}
static cui_rect dbg_fwd_send, dbg_fwd_note, dbg_fwd_q;
static struct { char room[64]; cui_rect r; } dbg_fwd_rows[64];
static int dbg_nfwd_rows;
static cui_rect dbg_fwd_chip[BRIDGE_FWD_TARGETS_MAX];
static int dbg_nfwd_chips;
/* 无头场景用：转发弹窗里的位置（what：send / note / search / chip0..；row:<room_id>） */
bool chat_debug_fwd_rect(const char *what, cui_rect *out) {
    cui_rect r = RECT(0, 0, 0, 0);
    if (strcmp(what, "send") == 0) r = dbg_fwd_send;
    else if (strcmp(what, "note") == 0) r = dbg_fwd_note;
    else if (strcmp(what, "search") == 0) r = dbg_fwd_q;
    else if (strncmp(what, "chip", 4) == 0) {
        int k = atoi(what + 4);
        if (k >= 0 && k < dbg_nfwd_chips) r = dbg_fwd_chip[k];
    } else if (strncmp(what, "row:", 4) == 0) {
        for (int i = 0; i < dbg_nfwd_rows; i++)
            if (strcmp(dbg_fwd_rows[i].room, what + 4) == 0) r = dbg_fwd_rows[i].r;
    }
    if (out) *out = r;
    return r.w > 0;
}
/* 无头场景 / 单测：直接设搜索词与附言 */
void page_chat_forward_set(const char *query, const char *note) {
    if (query) snprintf(fwd_q, sizeof fwd_q, "%s", query);
    if (note) snprintf(fwd_note, sizeof fwd_note, "%s", note);
}
int page_chat_forward_targets(void) { return fwd_nt; }

void cp_build_forward(cui_ctx *ui) {
    dbg_fwd_send = dbg_fwd_note = dbg_fwd_q = RECT(0, 0, 0, 0);
    dbg_nfwd_rows = dbg_nfwd_chips = 0;
    if (cp_fwd_open && !cp_same_room(fwd_room)) cp_fwd_close();
    if (!cp_fwd_open) {
        if (fwd_n) cp_fwd_close();   /* Esc / 点遮罩关掉的：放下消息与目标 */
        return;
    }
    if (!overlay_modal_begin(ui, "forward", TR(v4FwdTitle), 420, &cp_fwd_open, false)) return;
    const vm_chat_list *cl = bridge_chat_list(g_ui.b);
    const char *from = bridge_current_room(g_ui.b);
    for (int i = fwd_nt - 1; i >= 0; i--) {   /* 已选的目标不再可转发（被删除、对方注销）：去掉 */
        const vm_chat *c = bridge_find_chat(g_ui.b, fwd_tgt[i]);
        if (!bridge_forward_target_ok(g_ui.b, c, from)) fwd_toggle(fwd_tgt[i]);
    }
    int *rows = cui_frame_alloc(ui, sizeof(int) * (size_t)(cl->count + 1));
    int nrows = 0, nok = 0;
    for (int i = 0; rows && i < cl->count; i++) {
        const vm_chat *c = &cl->rows[i];
        if (!bridge_forward_target_ok(g_ui.b, c, from)) continue;
        nok++;
        if (bridge_chat_match(c, fwd_q)) rows[nrows++] = i;
    }
    cui_column(ui, .width = CUI_FILL) {
        cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 8) {
            ui_input(ui, "fwd-q", fwd_q, sizeof fwd_q, &(ui_input_opts){ .placeholder = TR(v4FwdSearch) });
            dbg_fwd_q = cui_last_rect(ui);
        }
        if (fwd_nt > 0) {   /* 已选目标：头像 + 名字 + ×，按宽度换行 */
            static fwdchips_data cd;
            cd.n = 0;
            float x = 0, y = 0, maxw = 420 - 40;
            for (int i = 0; i < fwd_nt; i++) {
                const vm_chat *c = bridge_find_chat(g_ui.b, fwd_tgt[i]);
                if (!c) continue;
                float w = MIN(32 + text_w(ui, F_MED, 13, c->name, -1) + 26, 180.0f);
                if (x > 0 && x + w > maxw) { x = 0; y += FWD_CHIP_H + 6; }
                cd.name[cd.n] = c->name;
                cd.av[cd.n] = c->av;
                cd.saved[cd.n] = c->type == VM_ROOM_SAVED;
                cd.rc[cd.n++] = RECT(x, y, w, FWD_CHIP_H);
                x += w + 6;
            }
            cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 8) {
                cui_canvas_result cr = cui_canvas(ui, "fwd-chips", CUI_FILL, CUI_PX(y + FWD_CHIP_H), paint_fwdchips, &cd, sizeof cd);
                cd.mouse = cr.mouse;
                cd.hovered = cr.hovered;
                for (int i = 0; i < cd.n; i++) dbg_fwd_chip[i] = RECT(cr.rect.x + cd.rc[i].x, cr.rect.y + cd.rc[i].y, cd.rc[i].w, cd.rc[i].h);
                dbg_nfwd_chips = cd.n;
                for (int i = 0; i < cd.n; i++) {
                    if (!in_rect(cr.mouse, cd.rc[i])) continue;
                    if (cr.hovered) overlay_tooltip(0xf3d0c000u + (unsigned)i, dbg_fwd_chip[i], TR(v4FwdRemove));
                    if (cr.clicked) { fwd_toggle(fwd_tgt[i]); break; }
                }
            }
        }
        if (!nok) {
            cui_column(ui, .width = CUI_FILL, .height = CUI_PX(200)) { ui_empty(ui, "fwd-none", "forward", TR(msgactForwardEmpty), NULL); }
        } else if (!nrows) {
            cui_column(ui, .width = CUI_FILL, .height = CUI_PX(200)) { ui_empty(ui, "fwd-nomatch", "search", TR(v4FwdNoMatch), TR(v4FwdNoMatchHint)); }
        } else {
            if (!fwd_q[0])   /* 没搜索时列表是最近聊天（会话列表顺序）：加分组标题 */
                cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 4)
                    cui_text_ex(ui, TR(v4FwdRecent), &(cui_text_opts){ .font = F_SEMI, .size = 13, .color = P.accent, .width = CUI_FILL });
            cui_scroll(ui, .id = "fwd-scroll", .width = CUI_FILL, .height = CUI_PX(cp_list_h(nrows, 340))) cui_column(ui, .width = CUI_FILL) {
                for (int k = 0; k < nrows; k++) {
                    const vm_chat *c = &cl->rows[rows[k]];
                    cui_push_id(ui, c->id);
                    fwdrow_data *st = cui_state(ui, cui_make_id(ui, "row"), sizeof(fwdrow_data));
                    fwdrow_data d = { .name = c->name, .av = c->av, .saved = c->type == VM_ROOM_SAVED, .online = c->online, .on = fwd_has(c->id),
                                      .mouse = st->mouse, .hovered = st->hovered };
                    bool acc;
                    if (c->type == VM_ROOM_SAVED) snprintf(d.sub, sizeof d.sub, "%s", TR(v4ChatSavedSubtitle));
                    else snprintf(d.sub, sizeof d.sub, "%s", chat_status(c, &acc));
                    cui_canvas_result r = cui_canvas(ui, "row", CUI_FILL, CUI_PX(56), paint_fwdrow, &d, sizeof d);
                    st->mouse = r.mouse;
                    st->hovered = r.hovered;
                    cui_pop_id(ui);
                    if (dbg_nfwd_rows < 64) {
                        snprintf(dbg_fwd_rows[dbg_nfwd_rows].room, sizeof dbg_fwd_rows[0].room, "%s", c->id);
                        dbg_fwd_rows[dbg_nfwd_rows++].r = r.rect;
                    }
                    if (r.clicked) fwd_toggle(c->id);
                }
            }
        }
        static fwdprev_data pd;
        if (fwd_n > 1) TRF(pd.title, v4FwdMany, UI_ARG_INT("count", fwd_n));
        else snprintf(pd.title, sizeof pd.title, "%s", TR(v4FwdOne));
        pd.prev = fwd_prev;
        cui_canvas(ui, "fwd-prev", CUI_FILL, CUI_PX(38), paint_fwdprev, &pd, sizeof pd);
        cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 16, .gap = 10, .align = CUI_ALIGN_CENTER) {
            ui_input(ui, "fwd-note", fwd_note, sizeof fwd_note, &(ui_input_opts){ .placeholder = TR(v4FwdNote) });
            dbg_fwd_note = cui_last_rect(ui);
            char lab[64];
            if (fwd_nt > 1) TRF(lab, v4FwdSendCount, UI_ARG_INT("count", fwd_nt));
            else snprintf(lab, sizeof lab, "%s", TR(v4FwdSend));
            if (ui_button(ui, "fwd-send", lab, "send", UI_BTN_ACCENT, CUI_FIT, fwd_nt == 0)) fwd_send();
            dbg_fwd_send = cui_last_rect(ui);
        }
    }
    overlay_modal_end(ui);
}
