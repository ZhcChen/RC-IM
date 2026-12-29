/* 全局搜索（022 T036）：会话列表搜索框回车、或点列表底部“查看全部”进入的弹窗，按聊天、联系人、消息三段显示。
 * 对照 Android GlobalSearchScreen / GlobalSearchViewModel：消息走服务端 GET /messages/search（cc_msg_search，room_id 为空 =
 * 全部会话，bridge_msgsearch_global）；聊天与联系人是本机已缓存的会话列表与好友列表（不发请求，边输入边过滤）。
 * 点聊天 → 打开该会话；点联系人 → 有私聊就打开，没有就新建私聊；点消息 → 打开所在会话并跳到该消息（窗口外的先定位）。
 * E2EE / 仅转发模式服务端不提供搜索：消息段显示说明，聊天与联系人照常。 */
#include "chat_internal.h"
#include "bridge_friends.h"
#include "ui/avatar.h"
#include "bridge_tools.h"

#define GS_LOCAL_MAX 5   /* 聊天、联系人两段各最多显示几条 */

static bool gs_open;
static char gs_q[BRIDGE_SEARCH_Q_MAX + 1];
static bool gs_msg_asked;   /* 当前消息结果对应过一次搜索（用来区分“还没搜”和“搜了没有结果”） */
static cui_rect dbg_q, dbg_go, dbg_more, dbg_retry, dbg_footer, dbg_rows[3][GS_LOCAL_MAX + 3];
static int dbg_n[3];

/* 不分大小写找子串：按码点折叠（bridge_fold_cp，拉丁含扩展 A、希腊、西里尔），同会话内高亮用的 text_find_highlights */
static bool has_ci(const char *h, const char *q) {
    hl_range r[1];
    return h && q && q[0] && text_find_highlights(h, q, false, r, 1) > 0;
}

bool gsearch_debug_has_ci(const char *h, const char *q) { return has_ci(h, q); }   /* 无头场景核对大小写折叠 */

static void trimmed_query(char *out, size_t cap) {
    int a, e;
    bridge_utf8_trim(gs_q, (int)strlen(gs_q), &a, &e);
    size_t n = (size_t)(e - a);
    if (n >= cap) n = cap - 1;
    memcpy(out, gs_q + a, n);
    out[n] = 0;
}

static void do_search(void) {
    if (!bridge_tools_supported(g_ui.b)) return;
    if (!bridge_msgsearch_global(g_ui.b, gs_q)) {
        int a, e;
        bridge_utf8_trim(gs_q, (int)strlen(gs_q), &a, &e);
        overlay_toast(e - a < 1 ? TR(searchQueryEmpty) : TR(searchQueryTooLong), 0);
        return;
    }
    gs_msg_asked = true;
}

void gsearch_open(const char *query) {
    snprintf(gs_q, sizeof gs_q, "%s", query ? query : "");
    gs_open = true;
    gs_msg_asked = false;
    bridge_msgsearch_clear(g_ui.b);
    int a, e;
    bridge_utf8_trim(gs_q, (int)strlen(gs_q), &a, &e);
    if (e > a) do_search();
}
bool gsearch_is_open(void) { return gs_open; }
void gsearch_close(void) { gs_open = false; }

bool gsearch_debug_rect(const char *what, cui_rect *out) {
    cui_rect r = RECT(0, 0, 0, 0);
    if (!strcmp(what, "input")) r = dbg_q;
    else if (!strcmp(what, "go")) r = dbg_go;
    else if (!strcmp(what, "more")) r = dbg_more;
    else if (!strcmp(what, "retry")) r = dbg_retry;
    else if (!strcmp(what, "footer")) r = dbg_footer;
    else {   /* chat<k> / contact<k> / msg<k> */
        int s = !strncmp(what, "chat", 4) ? 0 : !strncmp(what, "contact", 7) ? 1 : !strncmp(what, "msg", 3) ? 2 : -1;
        int k = atoi(what + (s == 0 ? 4 : s == 1 ? 7 : 3));
        if (s >= 0 && k >= 0 && k < dbg_n[s]) r = dbg_rows[s][k];
    }
    if (out) *out = r;
    return r.w > 0;
}
void gsearch_set_query(const char *q) { if (q) snprintf(gs_q, sizeof gs_q, "%s", q); }

/* ---- 行 ---- */
typedef struct { cui_vec2 mouse; bool hovered; } hover_st;
typedef struct {
    const char *name, *key, *sub;
    int av;
    bool group;
    char q[BRIDGE_SEARCH_Q_MAX + 1];
    cui_vec2 mouse;
    bool hovered;
} lrow_data;

/* 命中词高亮画一行：s 里找 q，命中前后用次级色，命中处用主色加粗 */
static void paint_hl(cui_ctx *ui, float x, float y, float maxw, const char *s, const char *q, cui_color col) {
    float maxx = x + maxw;
    int at = -1, qn = 0;
    if (q && q[0]) {
        hl_range r[1];
        if (text_find_highlights(s, q, false, r, 1) > 0) { at = r[0].a; qn = r[0].b - r[0].a; }   /* 命中范围的字节长度可能与查询词不同（折叠） */
    }
    int from = 0;
    if (at > 18) {   /* 命中靠后：从前面几个字符起显示并加省略号 */
        from = at - 12;
        while (from < at && ((unsigned char)s[from] & 0xC0) == 0x80) from++;
    }
    if (from > 0) { draw_str(ui, F_REG, 14, x, y, 20, col, "…", -1); x += text_w(ui, F_REG, 14, "…", -1); }
    if (at < 0) { draw_line_ell(ui, F_REG, 14, x, y, 20, col, s, maxx - x); return; }
    draw_str(ui, F_REG, 14, x, y, 20, col, s + from, at - from);
    x += text_w(ui, F_REG, 14, s + from, at - from);
    float hw = text_w(ui, F_SEMI, 14, s + at, qn);
    if (x + hw > maxx) hw = maxx - x;
    if (hw <= 0) return;
    cui_draw_rect(ui, RECT(x - 1, y + 1, hw + 2, 18), CUI_CORNERS(4), cui_alpha(P.accent, 0.18f));
    draw_str(ui, F_SEMI, 14, x, y, 20, P.accent, s + at, qn);
    x += text_w(ui, F_SEMI, 14, s + at, qn);
    if (x < maxx) draw_line_ell(ui, F_REG, 14, x, y, 20, col, s + at + qn, maxx - x);
}

static void paint_lrow(cui_ctx *ui, cui_rect r, void *user) {
    const lrow_data *d = user;
    if (d->hovered) cui_draw_rect(ui, RECT(r.x + 8, r.y, r.w - 16, r.h), CUI_CORNERS(10), P.bg_hover);
    ui_avatar_paint(ui, RECT(r.x + 20, r.y + 10, 36, 36), &(ui_avatar_spec){ .name = d->name, .key = d->key, .color = d->av >= 1 && d->av <= 7 ? d->av : 0, .ring = P.bg });
    const char *badge = d->group ? TR(searchGroupBadge) : NULL;
    float bw = badge ? text_w(ui, F_REG, 12, badge, -1) : 0;
    draw_line_ell(ui, F_SEMI, 15, r.x + 68, r.y + 8, 20, P.text, d->name, r.w - 68 - 20 - (badge ? bw + 12 : 0));
    if (badge) draw_str(ui, F_REG, 12, r.x + r.w - 20 - bw, r.y + 10, 16, P.text3, badge, -1);
    if (d->sub && d->sub[0]) draw_line_ell(ui, F_REG, 13, r.x + 68, r.y + 29, 18, P.text2, d->sub, r.w - 68 - 20);
}

typedef struct { const vm_msgsearch_item *it; char q[BRIDGE_SEARCH_Q_MAX + 1]; cui_vec2 mouse; bool hovered; } mrow_data;
static void paint_mrow(cui_ctx *ui, cui_rect r, void *user) {
    const mrow_data *d = user;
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
    /* 标题：会话名 · 发送者；右侧时间 */
    char head[200];
    if (d->it->room_name[0] && d->it->sender_name[0]) snprintf(head, sizeof head, "%s · %s", d->it->room_name, d->it->sender_name);
    else snprintf(head, sizeof head, "%s", d->it->room_name[0] ? d->it->room_name : d->it->sender_name[0] ? d->it->sender_name : TR(searchUnknownSender));
    draw_line_ell(ui, F_SEMI, 14, r.x + 20, r.y + 8, 20, P.text, head, r.w - 40 - ww - 12);
    draw_str(ui, F_REG, 12, r.x + r.w - 20 - ww, r.y + 10, 16, P.text3, when, -1);
    paint_hl(ui, r.x + 20, r.y + 30, r.w - 40, d->it->content, d->q, P.text2);
}

static void section_title(cui_ctx *ui, const char *t) {
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_top = 10, .pad_bottom = 4) {
        cui_text(ui, t, .size = 13, .color = P.accent);
    }
}

/* ---- 聊天 / 联系人的本机匹配 ---- */
static bool chat_match(const vm_chat *c, const char *q) {
    return has_ci(c->name, q) || has_ci(c->remark, q) || has_ci(c->nickname, q) || has_ci(c->username, q);
}
static bool user_match(const vm_user *u, const char *q) {
    return has_ci(u->display_name, q) || has_ci(u->nickname, q) || has_ci(u->remark, q) || has_ci(u->username, q);
}
static const vm_chat *private_chat_with(const char *user_id) {
    const vm_chat_list *l = bridge_chat_list(g_ui.b);
    for (int i = 0; user_id && i < l->count; i++)
        if (l->rows[i].type == VM_ROOM_PRIVATE && l->rows[i].peer_id && !strcmp(l->rows[i].peer_id, user_id)) return &l->rows[i];
    return NULL;
}

static void open_message(const vm_msgsearch_item *it) {
    gs_open = false;
    if (!it->room_id[0] || !bridge_find_chat(g_ui.b, it->room_id)) { overlay_toast(TR(msgpinJumpFailed), 0); return; }
    page_open_chat(it->room_id);
    cp_jump_to(it->id);   /* 窗口外的先定位（cc_timeline_jump），落在窗口里后聊天页把它放到视口上方 */
}

void gsearch_build(cui_ctx *ui) {
    dbg_q = dbg_go = dbg_more = dbg_retry = RECT(0, 0, 0, 0);
    dbg_n[0] = dbg_n[1] = dbg_n[2] = 0;
    if (!gs_open) {
        if (gs_msg_asked) { gs_msg_asked = false; if (bridge_msgsearch_result(g_ui.b)->global) bridge_msgsearch_clear(g_ui.b); }
        return;
    }
    if (!overlay_modal_begin(ui, "gsearch", TR(navSearch), 520, &gs_open, false)) return;
    char q[BRIDGE_SEARCH_Q_MAX + 1];
    trimmed_query(q, sizeof q);
    const vm_msgsearch *s = bridge_msgsearch_result(g_ui.b);
    bool tools = bridge_tools_supported(g_ui.b);
    cui_column(ui, .width = CUI_FILL) {
        cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 8, .gap = 10, .align = CUI_ALIGN_CENTER) {
            int fl = ui_input(ui, "gsearch-q", gs_q, sizeof gs_q, &(ui_input_opts){ .placeholder = TR(searchHint), .autofocus = true });
            dbg_q = cui_last_rect(ui);
            if (fl & CUI_SUBMITTED) do_search();
            if (ui_button(ui, "gsearch-go", TR(searchSubmit), "search", UI_BTN_PRIMARY, CUI_FIT, s->state == VM_LOAD_LOADING)) do_search();
            dbg_go = cui_last_rect(ui);
        }
        if (!q[0]) {
            cui_column(ui, .width = CUI_FILL, .height = CUI_PX(220)) { ui_empty(ui, "gs-prompt", "search", TR(searchHint), NULL); }
        } else {
            cui_scroll(ui, .id = "gs-scroll", .width = CUI_FILL, .height = CUI_PX(420)) cui_column(ui, .width = CUI_FILL, .pad_bottom = 8) {
                /* 聊天 */
                const vm_chat_list *cl = bridge_chat_list(g_ui.b);
                int nc = 0;
                for (int i = 0; i < cl->count && nc < GS_LOCAL_MAX; i++) {
                    const vm_chat *c = &cl->rows[i];
                    if (c->type == VM_ROOM_SAVED || !chat_match(c, q)) continue;
                    if (!nc) section_title(ui, TR(navChats));
                    cui_push_id_int(ui, i);
                    hover_st *st = cui_state(ui, cui_make_id(ui, "lrow"), sizeof(hover_st));
                    lrow_data d = { .name = c->remark && c->remark[0] ? c->remark : c->name, .key = c->id, .sub = c->type == VM_ROOM_PRIVATE ? c->username : c->description,
                                    .av = c->av, .group = c->type == VM_ROOM_GROUP, .mouse = st->mouse, .hovered = st->hovered };
                    cui_canvas_result r = cui_canvas(ui, "lrow", CUI_FILL, CUI_PX(56), paint_lrow, &d, sizeof d);
                    st->mouse = r.mouse;
                    st->hovered = r.hovered;
                    cui_pop_id(ui);
                    if (dbg_n[0] < GS_LOCAL_MAX) dbg_rows[0][dbg_n[0]++] = r.rect;
                    nc++;
                    if (r.clicked) { gs_open = false; page_open_chat(c->id); }
                }
                /* 联系人 */
                const vm_friends *fr = bridge_friends(g_ui.b);
                int nf = 0;
                for (int i = 0; i < fr->count && nf < GS_LOCAL_MAX; i++) {
                    const vm_user *u = &fr->items[i];
                    if (!user_match(u, q)) continue;
                    if (!nf) section_title(ui, TR(navContacts));
                    cui_push_id_int(ui, 1000 + i);
                    hover_st *st = cui_state(ui, cui_make_id(ui, "lrow"), sizeof(hover_st));
                    lrow_data d = { .name = u->display_name ? u->display_name : "", .key = u->user_id, .sub = u->username, .av = u->av, .mouse = st->mouse, .hovered = st->hovered };
                    cui_canvas_result r = cui_canvas(ui, "lrow", CUI_FILL, CUI_PX(56), paint_lrow, &d, sizeof d);
                    st->mouse = r.mouse;
                    st->hovered = r.hovered;
                    cui_pop_id(ui);
                    if (dbg_n[1] < GS_LOCAL_MAX) dbg_rows[1][dbg_n[1]++] = r.rect;
                    nf++;
                    if (r.clicked) {
                        gs_open = false;
                        const vm_chat *pc = private_chat_with(u->user_id);
                        if (pc) page_open_chat(pc->id);
                        else page_friends_message_user(u->user_id);   /* 没有私聊：新建后打开（好友页的流程） */
                    }
                }
                /* 消息（服务端） */
                section_title(ui, TR(searchTabMessages));
                if (!tools) {
                    cui_column(ui, .width = CUI_FILL, .height = CUI_PX(150)) { ui_empty(ui, "gs-notools", "lock", TR(searchUnsupportedTitle), TR(searchUnsupportedBody)); }
                } else if (!gs_msg_asked || s->state == VM_LOAD_NONE || !s->global) {
                    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(56), .justify = CUI_JUSTIFY_CENTER, .align = CUI_ALIGN_CENTER) {
                        if (ui_button(ui, "gs-run", TR(searchSubmit), "search", UI_BTN_SOFT, CUI_FIT, false)) do_search();
                        dbg_go = cui_last_rect(ui);
                    }
                } else if (s->state == VM_LOAD_LOADING) {
                    cui_column(ui, .width = CUI_FILL, .height = CUI_PX(150)) { ui_empty(ui, "gs-loading", "search", TR(searchLoading), NULL); }
                } else if (s->state == VM_LOAD_FAILED) {
                    cui_column(ui, .width = CUI_FILL, .height = CUI_PX(210), .align = CUI_ALIGN_CENTER, .gap = 8) {
                        cui_column(ui, .width = CUI_FILL, .height = CUI_PX(140)) { ui_empty(ui, "gs-failed", "alert", TR(searchUnknownTitle), TR(searchFailureUnknown)); }
                        if (ui_button(ui, "gs-retry", TR(searchRetry), "dpRefresh", UI_BTN_SOFT, CUI_FIT, false)) do_search();
                        dbg_retry = cui_last_rect(ui);
                    }
                } else if (s->unavailable) {
                    cui_column(ui, .width = CUI_FILL, .height = CUI_PX(150)) { ui_empty(ui, "gs-unavail", "lock", TR(searchUnsupportedTitle), TR(searchUnsupportedBody)); }
                } else if (s->count == 0) {
                    static char none[300];
                    TRF(none, searchNoResults, UI_ARG_STR("query", s->query));
                    cui_column(ui, .width = CUI_FILL, .height = CUI_PX(150)) { ui_empty(ui, "gs-none", "search", none, NULL); }
                } else {
                    for (int i = 0; i < s->count; i++) {
                        cui_push_id_int(ui, 2000 + i);
                        hover_st *st = cui_state(ui, cui_make_id(ui, "mrow"), sizeof(hover_st));
                        mrow_data d = { .it = &s->items[i], .mouse = st->mouse, .hovered = st->hovered };
                        snprintf(d.q, sizeof d.q, "%s", s->query);
                        cui_canvas_result r = cui_canvas(ui, "mrow", CUI_FILL, CUI_PX(56), paint_mrow, &d, sizeof d);
                        st->mouse = r.mouse;
                        st->hovered = r.hovered;
                        cui_pop_id(ui);
                        if (dbg_n[2] < GS_LOCAL_MAX + 3) dbg_rows[2][dbg_n[2]++] = r.rect;
                        if (r.clicked) { open_message(&s->items[i]); break; }
                    }
                    if (gs_open && s->has_more) {
                        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(56), .justify = CUI_JUSTIFY_CENTER, .align = CUI_ALIGN_CENTER) {
                            if (ui_button(ui, "gs-more", TR(searchLoadMore), NULL, UI_BTN_TEXT, CUI_FIT, s->loading_more)) bridge_msgsearch_more(g_ui.b);
                            dbg_more = cui_last_rect(ui);
                        }
                    }
                }
            }
        }
    }
    overlay_modal_end(ui);
}

/* 会话列表底部的“查看全部”入口：搜索框有内容时显示，点它打开全局搜索 */
void gsearch_list_footer(cui_ctx *ui, const char *query) {
    int a, e;
    bridge_utf8_trim(query, (int)strlen(query), &a, &e);
    dbg_footer = RECT(0, 0, 0, 0);
    if (e <= a) return;
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(48), .justify = CUI_JUSTIFY_CENTER, .align = CUI_ALIGN_CENTER) {
        if (ui_button(ui, "gsearch-all", TR(v4GsearchViewAll), "search", UI_BTN_TEXT, CUI_FIT, false)) gsearch_open(query);
        dbg_footer = cui_last_rect(ui);
    }
}
