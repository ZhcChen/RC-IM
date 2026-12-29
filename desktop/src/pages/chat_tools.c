/* 会话页：会话工具（022 T035）——头部“更多”菜单、会话内搜索弹窗、清空聊天记录确认、工具命令结果提示。
 * 投票创建与气泡、翻译、链接预览卡片见 chat_poll.c / chat_translate.c。交互参照 iOS（V4ChatToolsMenu / MessageSearchView）与
 * Android（ConversationSearch / ClearHistoryDialog）：搜索弹窗输入后回车搜索，结果按新到旧，点一条跳到该消息；E2EE / 仅转发
 * 给出“不支持搜索”的说明。 */
#include "chat_internal.h"
#include "bridge_tools.h"

#define TAG_TL_MENU 140
#define TAG_TL_CLEAR 141
enum { MH_POLL = 1, MH_CLEAR = 2, MH_TR_FOLLOW = 3, MH_TR_ON = 4, MH_TR_OFF = 5, MH_SEARCH = 6 };

/* ---- 头部“更多”菜单 ---- */
void cp_open_head_menu(cui_rect anchor) {
    const vm_chat *c = bridge_current_chat(g_ui.b);
    if (!c || !bridge_tools_supported(g_ui.b)) { ui_toast(TR(searchFailureUnknown)); return; }
    static ov_item tr_sub[3];
    tr_sub[0] = (ov_item){ .label = TR(convAutoTranslateFollow), .id = MH_TR_FOLLOW, .flags = c->translate_mode == 0 ? OV_ITEM_CHECKED : 0 };
    tr_sub[1] = (ov_item){ .label = TR(convAutoTranslateOn), .id = MH_TR_ON, .flags = c->translate_mode == 1 ? OV_ITEM_CHECKED : 0 };
    tr_sub[2] = (ov_item){ .label = TR(convAutoTranslateOff), .id = MH_TR_OFF, .flags = c->translate_mode == 2 ? OV_ITEM_CHECKED : 0 };
    ov_item it[5];
    int n = 0;
    it[n++] = (ov_item){ .label = TR(msgsearchTitle), .icon = "search", .id = MH_SEARCH };
    if (c->type == VM_ROOM_GROUP && bridge_poll_can_create(g_ui.b)) it[n++] = (ov_item){ .label = TR(pollCreate), .icon = "poll", .id = MH_POLL };
    if (c->type != VM_ROOM_SAVED && bridge_translate_available(g_ui.b) != 0)
        it[n++] = (ov_item){ .label = TR(convAutoTranslate), .icon = "translate", .flags = OV_ITEM_SUBMENU, .sub = tr_sub, .sub_n = 3 };
    if (bridge_can_clear_chat(g_ui.b)) {
        it[n++] = (ov_item){ .label = TR(convClearHistory), .icon = "trash", .id = MH_CLEAR, .flags = OV_ITEM_DANGER };
    }
    overlay_menu_around(TAG_TL_MENU, it, n, anchor, false, OV_ALIGN_END, 200);
}

/* ---- 会话内搜索弹窗 ---- */
static bool search_open;
static char search_room[257], search_q[BRIDGE_SEARCH_Q_MAX + 1];
static cui_rect dbg_search_q, dbg_search_rows[8];
static int dbg_nsearch_rows;
static cui_rect dbg_search_retry, dbg_search_more, dbg_search_go;

static char hl_room[257], hl_q[BRIDGE_SEARCH_Q_MAX + 1];   /* 点了搜索结果后：该会话里高亮搜索词 */
const char *cp_search_highlight(void) { return hl_q[0] && cp_same_room(hl_room) ? hl_q : NULL; }
/* 退出登录 / 换账号：搜索弹窗与高亮词、链接预览条的状态都属于原账号 */
static void lb_reset_state(void);
void cp_tools_reset(void) {
    search_open = false;
    search_room[0] = search_q[0] = 0;
    hl_room[0] = hl_q[0] = 0;
    lb_reset_state();
}
void cp_search_open(void) {
    hl_q[0] = 0;
    if (!bridge_tools_supported(g_ui.b)) return;
    bridge_msgsearch_clear(g_ui.b);
    search_q[0] = 0;
    cp_remember_room(search_room, sizeof search_room);
    search_open = true;
}
bool cp_search_is_open(void) { return search_open; }
/* 无头场景 / 单测：弹窗里的位置（what：input / more / retry / row0..）与直接设搜索词 */
bool chat_debug_search_rect(const char *what, cui_rect *out) {
    cui_rect r = RECT(0, 0, 0, 0);
    if (!strcmp(what, "input")) r = dbg_search_q;
    else if (!strcmp(what, "more")) r = dbg_search_more;
    else if (!strcmp(what, "go")) r = dbg_search_go;
    else if (!strcmp(what, "retry")) r = dbg_search_retry;
    else if (!strncmp(what, "row", 3)) {
        int k = atoi(what + 3);
        if (k >= 0 && k < dbg_nsearch_rows) r = dbg_search_rows[k];
    }
    if (out) *out = r;
    return r.w > 0;
}
void page_chat_search_set(const char *query) { if (query) snprintf(search_q, sizeof search_q, "%s", query); }

typedef struct { const vm_msgsearch_item *it; char q[BRIDGE_SEARCH_Q_MAX + 1]; cui_vec2 mouse; bool hovered; } srow_data;

/* 不分大小写找 q（Unicode 简单折叠，同正文高亮 text_find_highlights）；写出命中的字节区间，没有返回 false */
static bool find_ci(const char *h, const char *q, int *at, int *end) {
    hl_range r[1];
    if (text_find_highlights(h, q, false, r, 1) < 1) return false;
    *at = r[0].a;
    *end = r[0].b;
    return true;
}
static void paint_srow(cui_ctx *ui, cui_rect r, void *user) {
    const srow_data *d = user;
    if (d->hovered) cui_draw_rect(ui, RECT(r.x + 8, r.y, r.w - 16, r.h), CUI_CORNERS(10), P.bg_hover);
    char when[32] = "";
    time_t ts = (time_t)(d->it->ts_ms / 1000);
    struct tm tmv;
#ifdef _WIN32
    if (d->it->ts_ms > 0 && localtime_s(&tmv, &ts) == 0) strftime(when, sizeof when, "%m-%d %H:%M", &tmv);
#else
    if (d->it->ts_ms > 0 && localtime_r(&ts, &tmv)) strftime(when, sizeof when, "%m-%d %H:%M", &tmv);
#endif
    float ww = text_w(ui, F_REG, 12, when, -1);
    draw_line_ell(ui, F_SEMI, 14, r.x + 20, r.y + 8, 20, P.text, d->it->sender_name[0] ? d->it->sender_name : TR(searchUnknownSender), r.w - 40 - ww - 12);
    draw_str(ui, F_REG, 12, r.x + r.w - 20 - ww, r.y + 10, 16, P.text3, when, -1);
    /* 命中词高亮（服务端不给高亮，按搜索词自己标）：命中靠后时从前面几个字符起显示并加省略号 */
    const char *c = d->it->content;
    int at = -1, at_end = 0;
    if (!find_ci(c, d->q, &at, &at_end)) at = -1;
    int from = 0;
    if (at > 18) {
        from = at - 12;
        while (from < at && ((unsigned char)c[from] & 0xC0) == 0x80) from++;
    }
    float x = r.x + 20, maxx = r.x + r.w - 20, y = r.y + 30;
    if (from > 0) { draw_str(ui, F_REG, 14, x, y, 20, P.text2, "…", -1); x += text_w(ui, F_REG, 14, "…", -1); }
    if (at >= 0) {
        int qn = at_end - at;   /* 命中的字节数（折叠后可能与搜索词字节数不同） */
        draw_str(ui, F_REG, 14, x, y, 20, P.text2, c + from, at - from);
        x += text_w(ui, F_REG, 14, c + from, at - from);
        float hw = text_w(ui, F_SEMI, 14, c + at, qn);
        if (x + hw > maxx) hw = maxx - x;
        cui_draw_rect(ui, RECT(x - 1, y + 1, hw + 2, 18), CUI_CORNERS(4), cui_alpha(P.accent, 0.18f));
        draw_str(ui, F_SEMI, 14, x, y, 20, P.accent, c + at, qn);
        x += text_w(ui, F_SEMI, 14, c + at, qn);
        if (x < maxx) draw_line_ell(ui, F_REG, 14, x, y, 20, P.text2, c + at + qn, maxx - x);
    } else draw_line_ell(ui, F_REG, 14, x, y, 20, P.text2, c, maxx - x);
}

static void do_search(void) {
    if (!bridge_msgsearch(g_ui.b, search_q)) {
        int a, e;
        bridge_utf8_trim(search_q, (int)strlen(search_q), &a, &e);
        overlay_toast(e - a < 1 ? TR(searchQueryEmpty) : TR(searchQueryTooLong), 0);
    }
}

void cp_build_search(cui_ctx *ui) {
    dbg_search_q = dbg_search_more = dbg_search_retry = dbg_search_go = RECT(0, 0, 0, 0);
    dbg_nsearch_rows = 0;
    if (search_open && !cp_same_room(search_room)) search_open = false;
    if (!search_open) {
        if (bridge_msgsearch_result(g_ui.b)->state != VM_LOAD_NONE && !bridge_msgsearch_result(g_ui.b)->global) bridge_msgsearch_clear(g_ui.b);   /* 全局搜索（T036）的结果不归这里清 */
        return;
    }
    if (!overlay_modal_begin(ui, "msgsearch", TR(msgsearchTitle), 480, &search_open, false)) return;
    const vm_msgsearch *s = bridge_msgsearch_result(g_ui.b);
    cui_column(ui, .width = CUI_FILL) {
        cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 8, .gap = 10, .align = CUI_ALIGN_CENTER) {
            int fl = ui_input(ui, "msgsearch-q", search_q, sizeof search_q, &(ui_input_opts){ .placeholder = TR(searchHint), .autofocus = true });
            dbg_search_q = cui_last_rect(ui);
            if (fl & CUI_SUBMITTED) do_search();
            if (ui_button(ui, "msgsearch-go", TR(searchSubmit), "search", UI_BTN_PRIMARY, CUI_FIT, s->state == VM_LOAD_LOADING)) do_search();
            dbg_search_go = cui_last_rect(ui);
        }
        if (s->state == VM_LOAD_NONE) {
            cui_column(ui, .width = CUI_FILL, .height = CUI_PX(220)) { ui_empty(ui, "ms-prompt", "search", TR(searchPromptTitle), TR(searchPromptBody)); }
        } else if (s->state == VM_LOAD_LOADING) {
            cui_column(ui, .width = CUI_FILL, .height = CUI_PX(220)) { ui_empty(ui, "ms-loading", "search", TR(searchLoading), NULL); }
        } else if (s->state == VM_LOAD_FAILED) {
            cui_column(ui, .width = CUI_FILL, .height = CUI_PX(290), .align = CUI_ALIGN_CENTER, .gap = 8) {
                cui_column(ui, .width = CUI_FILL, .height = CUI_PX(210)) { ui_empty(ui, "ms-failed", "alert", TR(searchUnknownTitle), TR(searchFailureUnknown)); }
                if (ui_button(ui, "ms-retry", TR(searchRetry), "dpRefresh", UI_BTN_SOFT, CUI_FIT, false)) do_search();
                dbg_search_retry = cui_last_rect(ui);
            }
        } else if (s->unavailable) {
            cui_column(ui, .width = CUI_FILL, .height = CUI_PX(220)) { ui_empty(ui, "ms-unavail", "lock", TR(searchUnsupportedTitle), TR(searchUnsupportedBody)); }
        } else if (s->count == 0) {
            static char none[300];
            TRF(none, searchNoResults, UI_ARG_STR("query", s->query));
            cui_column(ui, .width = CUI_FILL, .height = CUI_PX(220)) { ui_empty(ui, "ms-none", "search", none, NULL); }
        } else {
            cui_scroll(ui, .id = "ms-scroll", .width = CUI_FILL, .height = CUI_PX(cp_list_h(s->count + (s->has_more ? 1 : 0), 380))) cui_column(ui, .width = CUI_FILL) {
                for (int i = 0; i < s->count; i++) {
                    cui_push_id(ui, s->items[i].id);
                    srow_data *st = cui_state(ui, cui_make_id(ui, "row"), sizeof(srow_data));
                    srow_data d = { .it = &s->items[i], .mouse = st->mouse, .hovered = st->hovered };
                    snprintf(d.q, sizeof d.q, "%s", s->query);
                    cui_canvas_result r = cui_canvas(ui, "row", CUI_FILL, CUI_PX(56), paint_srow, &d, sizeof d);
                    st->mouse = r.mouse;
                    st->hovered = r.hovered;
                    cui_pop_id(ui);
                    if (dbg_nsearch_rows < 8) dbg_search_rows[dbg_nsearch_rows++] = r.rect;
                    if (r.clicked) {
                        search_open = false;   /* 关弹窗并跳到这条消息（窗口外的先定位） */
                        snprintf(hl_q, sizeof hl_q, "%s", s->query);
                        cp_remember_room(hl_room, sizeof hl_room);
                        cp_jump_to(s->items[i].id);
                    }
                }
                if (s->has_more) {
                    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(56), .justify = CUI_JUSTIFY_CENTER, .align = CUI_ALIGN_CENTER) {
                        if (ui_button(ui, "ms-more", TR(searchLoadMore), NULL, UI_BTN_TEXT, CUI_FIT, s->loading_more)) bridge_msgsearch_more(g_ui.b);
                        dbg_search_more = cui_last_rect(ui);
                    }
                }
            }
        }
    }
    overlay_modal_end(ui);
}

/* ---- 清空聊天记录 ---- */
static char clear_room[257];
void cp_confirm_clear(void) {
    if (!bridge_can_clear_chat(g_ui.b) || bridge_clear_busy(g_ui.b)) return;
    cp_remember_room(clear_room, sizeof clear_room);
    overlay_dialog(TAG_TL_CLEAR, &(ov_dialog){ .title = TR(convClearHistoryTitle), .body = TR(convClearHistoryBody), .ok = TR(convClearHistoryConfirm),
                                               .cancel = TR(convClearHistoryCancel), .icon = "trash", .danger = true });
}

/* ---- 菜单、确认与命令结果（chat_take_results 调用） ---- */
void cp_tools_take_results(void) {
    ov_result res;
    while (overlay_take_tag(TAG_TL_MENU, &res)) {
        if (res.id == MH_SEARCH) cp_search_open();
        else if (res.id == MH_POLL) cp_poll_open();
        else if (res.id == MH_CLEAR) cp_confirm_clear();
        else if (res.id == MH_TR_FOLLOW || res.id == MH_TR_ON || res.id == MH_TR_OFF) {
            if (!bridge_room_translation_set(g_ui.b, res.id == MH_TR_FOLLOW ? 0 : res.id == MH_TR_ON ? 1 : 2)) overlay_toast(TR(searchFailureUnknown), 0);
        }
    }
    while (overlay_take_tag(TAG_TL_CLEAR, &res))
        if (res.id == OV_DLG_OK && cp_same_room(clear_room) && !bridge_clear_chat(g_ui.b)) overlay_toast(TR(convClearHistoryFailed), 0);
    bridge_tool_result r;
    char text[512];
    while (bridge_tools_take_result(g_ui.b, &r)) {
        if (cp_tools_result(&r)) continue;   /* 投票、翻译等自己处理的 */
        if (bridge_tool_notice(&r, text, sizeof text)) overlay_toast(text, 0);
    }
}

/* ======================================================================== */
/* 翻译（消息菜单）与链接预览（气泡卡片、输入栏预览条）                        */
/* ======================================================================== */

/* 消息菜单里的翻译项：可翻文字消息（含带说明文字的图片 / 文件）；己方发送前已翻译保留“原文”的消息不重翻 */
int cp_translate_menu_items(const vm_msg *m, ov_item *it) {
    if ((m->me && m->tr_is_orig) || !bridge_msg_translatable(m) || !bridge_can_react(g_ui.b, m) || m->encrypted || !bridge_tools_supported(g_ui.b)) return 0;   /* 图文 / 文件消息取说明文字 */
    if (bridge_translate_available(g_ui.b) == 0) return 0;
    const vm_translation *t = bridge_translation(g_ui.b, m->id);
    int st = t ? t->state : VM_TR_NONE;
    int n = 0;
    if (st == VM_TR_LOADING) it[n++] = (ov_item){ .label = TR(msgactTranslating), .icon = "translate", .flags = OV_ITEM_DISABLED };
    else if (st == VM_TR_READY) {
        it[n++] = (ov_item){ .label = TR(msgactRetranslate), .icon = "translate", .id = MM_TRANSLATE_REDO };
        it[n++] = (ov_item){ .label = TR(msgactTranslationHide), .icon = "close", .id = MM_TRANSLATE_HIDE };
    } else it[n++] = (ov_item){ .label = st == VM_TR_FAILED ? TR(msgactTranslationRetry) : TR(msgactTranslate), .icon = "translate", .id = MM_TRANSLATE };
    return n;
}
void cp_translate_menu_action(const vm_msg *m, int id) {
    if (id == MM_TRANSLATE_HIDE) { bridge_translation_drop(g_ui.b, m->id); return; }
    if (bridge_translate_available(g_ui.b) == 0) { overlay_toast(TR(msgactTranslationUnavailable), 0); return; }
    if (!bridge_translate_msg(g_ui.b, m->id, m->text, NULL, id == MM_TRANSLATE_REDO)) overlay_toast(TR(msgactTranslationRetry), 0);
}

/* 消息正文 / 预览卡片里的链接（规则同移动端）：群邀请链接（www.imchatly.com 与 a.imchatly.com 的 /g/<code>）走应用内
 * 预览 + 加入流程；其余 http / https（www. 补 https://）交给系统浏览器，打不开时复制到剪贴板并提示 */
void cp_open_link(const char *url) {
    if (!url || !url[0]) return;
    char code[32];
    if (cc_group_invite_code_parse(url, code, sizeof code) > 0 && page_groups_open_invite(url)) return;
    char full[2200];
    if (!strncmp(url, "www.", 4) || !strncmp(url, "WWW.", 4) || !strncmp(url, "Www.", 4)) snprintf(full, sizeof full, "https://%s", url);
    else snprintf(full, sizeof full, "%s", url);
    if (strncasecmp(full, "http://", 7) != 0 && strncasecmp(full, "https://", 8) != 0) return;
    if (plat_open_url(full) != 0) {
        ed_clipboard cb = ui_clipboard(NULL);
        if (cb.set_text) cb.set_text(cb.user, url);
        overlay_toast(TR(textEntityOpenFailed), 0);
    }
}

static void copy_toast(const char *text) {
    ed_clipboard cb = ui_clipboard(NULL);
    if (cb.set_text) cb.set_text(cb.user, text);
    overlay_toast(cb.set_text ? TR(msgactCopied) : TR(msgactCopyFailed), 0);
}
void cp_open_entity(int kind, const char *text) {
    if (!text || !text[0]) return;
    if (kind == 1) cp_open_link(text);
    else if (kind == 2) {   /* 邮箱：mailto: 交给系统邮件程序，打不开复制 */
        char u[2200];
        snprintf(u, sizeof u, "mailto:%s", text);
        if (plat_open_url(u) != 0) copy_toast(text);
    } else if (kind == 3 || kind == 4) copy_toast(text);   /* 电话、银行卡：桌面没有拨号，点击复制 */
}

/* ---- 气泡里的链接预览卡片：点击用系统浏览器打开（只认 http / https） ---- */
static bool http_url(const char *u) { return u && (!strncmp(u, "http://", 7) || !strncmp(u, "https://", 8)); }
bool cp_link_card(const mlay_t *L, cui_ctx *ui, cui_vec2 mouse, bool hovered, bool clicked) {
    cui_rect r = link_card_rect(L);
    if (r.w <= 0 || !in_rect(mouse, r) || !http_url(L->m->lp_url)) return false;
    if (hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
    if (clicked) {
        if (plat_open_url(L->m->lp_url) != 0) overlay_toast(TR(textEntityOpenFailed), 0);
        return true;
    }
    return false;
}

/* ---- 输入栏的预览条：正文里第一个链接稳定 0.5 秒后解析；解析中显示“正在获取链接预览…”，成功显示站点与标题，× 不再为这个链接预览；
 * 发送时预览成功且没被关掉就带上令牌（cp_send_draft） ---- */
static char lb_url[2100], lb_dismissed[2100];
static double lb_since;
static char lb_title[192], lb_prev[320];
static bool lb_cur_ok;   /* 当前链接的预览可随消息发出 */
static void lb_reset_state(void) {
    lb_url[0] = lb_dismissed[0] = lb_title[0] = lb_prev[0] = 0;
    lb_since = 0;
    lb_cur_ok = false;
}
static cui_rect dbg_lb_x;
bool chat_debug_linkbar(cui_rect *x_btn, char *title, size_t cap) {
    if (title && cap) snprintf(title, cap, "%s", lb_title);
    if (x_btn) *x_btn = dbg_lb_x;
    return lb_title[0] != 0;
}
/* 要随消息发出的预览链接（没有为 NULL） */
const char *cp_link_send_url(const char *text) {
    char u[2100];
    if (!lb_cur_ok || !bridge_first_url(text, u, sizeof u) || strcmp(u, lb_url) != 0) return NULL;
    return lb_url;
}
void cp_link_sent(void) { lb_url[0] = lb_dismissed[0] = lb_title[0] = 0; lb_cur_ok = false; }
void cp_build_linkbar(cui_ctx *ui, float wrap_w, const vm_chat *c) {
    static editbar_data bd;
    dbg_lb_x = RECT(0, 0, 0, 0);
    lb_title[0] = 0;
    lb_cur_ok = false;
    if (!cp_composer_ready || cp_editing_id[0] || c->peer_account_deleted || cp_send_block_text()) return;
    char u[2100];
    if (!bridge_first_url(editor_text(&cp_composer.ed), u, sizeof u)) { lb_url[0] = 0; return; }
    if (strcmp(u, lb_url) != 0) { snprintf(lb_url, sizeof lb_url, "%s", u); lb_since = g_ui.now; }
    if (!strcmp(lb_url, lb_dismissed) || g_ui.now - lb_since < 0.5) return;
    const vm_link_preview *lp = bridge_link_preview(g_ui.b, lb_url);
    if (!lp) return;
    if (lp->state == VM_LP_LOADING) {
        snprintf(lb_title, sizeof lb_title, "%s", TR(v4LinkPreviewLoading));
        lb_prev[0] = 0;
    } else {
        snprintf(lb_title, sizeof lb_title, "%s", lp->site[0] ? lp->site : TR(v4LinkPreviewLabel));
        snprintf(lb_prev, sizeof lb_prev, "%s", lp->title[0] ? lp->title : lp->description);
        lb_cur_ok = true;
    }
    bd.preview = lb_prev;
    bd.icon = "link";
    bd.title = lb_title;
    bd.wrap_w = wrap_w;
    cui_canvas_result r = cui_canvas(ui, "linkbar", CUI_FILL, CUI_PX(46), cp_paint_editbar, &bd, sizeof bd);
    bd.mouse = r.mouse;
    bd.hovered = r.hovered;
    cui_rect xl = cp_editbar_close(r.rect.w, wrap_w);
    dbg_lb_x = RECT(r.rect.x + xl.x, r.rect.y + xl.y, xl.w, xl.h);
    if (r.hovered && in_rect(r.mouse, xl)) overlay_tooltip(0xa11b0001u, dbg_lb_x, TR(v4LinkPreviewRemove));
    if (r.clicked && in_rect(r.mouse, xl)) {
        snprintf(lb_dismissed, sizeof lb_dismissed, "%s", lb_url);
        lb_title[0] = 0;
        lb_cur_ok = false;
    }
}
