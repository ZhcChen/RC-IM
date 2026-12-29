/* 会话页：回应选择、置顶列表、已读详情、收藏列表（022 T031）与弹窗总入口 page_chat_modals。 */
#include "chat_internal.h"

/* ---- 022 T031：回应选择、置顶列表、已读详情、收藏列表（弹窗），跳到消息 ---- */
bool cp_react_open;                     /* 回应选择弹窗 */
char cp_react_msg[257], cp_react_room[257];
bool cp_pins_open;                      /* 置顶列表 */
char cp_pins_room[257];
int cp_pin_cur;                         /* 置顶条当前显示第几条（0 = 最新），点一次换上一条 */
bool cp_reads_open;                     /* 已读详情 */
int cp_reads_tab;                       /* 0 已读 1 未读 */
char cp_reads_room[257];
bool cp_favs_open;                      /* 收藏列表 */
char cp_jump_id[257];                   /* 等它出现在窗口里就滚过去（置顶条 / 置顶列表 / 收藏）；空串没有 */
char cp_jump_room[257];
void chat_open_favorites(void) {
    cp_favs_open = true;
    bridge_favorites_open(g_ui.b);
}
bool page_chat_modal_open(int which) {
    return which == 0 ? cp_react_open : which == 1 ? cp_pins_open : which == 2 ? cp_reads_open : which == 3 ? cp_favs_open : which == 4 ? cp_fwd_open : which == 5 ? cp_search_is_open() : which == 6 ? cp_poll_is_open() : false;
}
void page_chat_reads_tab(int tab) { cp_reads_tab = tab == 1 ? 1 : 0; }

/* ======================================================================== */
/* 022 T031：回应选择、置顶列表、已读详情、收藏列表（弹窗，外壳每帧调用）       */
/* ======================================================================== */

/* 列表行（弹窗里共用）：头像或图标、标题、副标题、右侧小字或按钮 */
typedef struct {
    const char *title, *sub, *right;
    char sub_buf[64];       /* 本行现拼的副标题（绘制在帧末，循环里的局部缓冲那时已失效，所以随数据一起拷进画布） */
    const char *icon;       /* 左侧图标（没有头像时）；NULL 且 av_name 为 NULL 时不留左侧 */
    const char *av_name;    /* 头像（名字首字母 + 渐变 av） */
    int av;
    const char *btn_icon;   /* 右侧按钮（取消置顶），NULL 没有 */
    cui_vec2 mouse;
    bool hovered;
} mrow_data;
static cui_rect mrow_btn(float w) { return RECT(w - 44, 10, 36, 36); }
float cp_list_h(int n, float cap) { float h = n * 56.0f + 4; return h < cap ? h : cap; }
/* 置顶 / 收藏的正文：非文本且没有文字时用“非文本消息”占位 */
static const char *pin_text(const char *t, bool non_text) { return (!t || !t[0]) && non_text ? TR(msgpinNonText) : t ? t : ""; }
static void paint_mrow(cui_ctx *ui, cui_rect r, void *user) {
    const mrow_data *d = user;
    bool on_btn = d->btn_icon && in_rect(d->mouse, mrow_btn(r.w));
    if (d->hovered && !on_btn) cui_draw_rect(ui, RECT(r.x + 8, r.y, r.w - 16, r.h), CUI_CORNERS(10), P.bg_hover);
    float x = r.x + 20;
    if (d->av_name) {
        draw_avatar(ui, x, r.y + 8, 40, d->av_name, d->av, false, false, P.bg);
        x += 52;
    } else if (d->icon) {
        cui_draw_circle(ui, V2(x + 20, r.y + 28), 20, P.accent_soft);
        icon_c(ui, d->icon, RECT(x + 8, r.y + 16, 24, 24), 20, P.accent);
        x += 52;
    }
    float right = r.x + r.w - 20 - (d->btn_icon ? 40 : 0);
    float rw = d->right && d->right[0] ? text_w(ui, F_REG, 12, d->right, -1) + 8 : 0;
    if (rw > 0) draw_str(ui, F_REG, 12, right - rw + 8, r.y + 8, 18, P.text3, d->right, -1);
    const char *sub = d->sub_buf[0] ? d->sub_buf : d->sub;
    if (sub && sub[0]) {
        draw_line_ell(ui, F_SEMI, 15, x, r.y + 8, 20, P.text, d->title, right - x - rw);
        draw_line_ell(ui, F_REG, 13, x, r.y + 29, 18, P.text2, sub, right - x);
    } else draw_line_ell(ui, F_SEMI, 15, x, r.y + 18, 20, P.text, d->title, right - x - rw);
    if (d->btn_icon) {
        cui_rect b = mrow_btn(r.w);
        cui_rect br = RECT(r.x + b.x, r.y + b.y, b.w, b.h);
        if (on_btn && d->hovered) cui_draw_rect(ui, br, CUI_CORNERS(18), P.bg_hover);
        icon_c(ui, d->btn_icon, br, 20, P.icon);
    }
}
/* 一行：返回 1 点了行、2 点了右侧按钮、0 没点 */
static int mrow(cui_ctx *ui, const char *id, int key, mrow_data *in, cui_rect *rect_out) {
    cui_push_id_int(ui, key);
    mrow_data *st = cui_state(ui, cui_make_id(ui, id), sizeof(mrow_data));   /* 上一帧的鼠标（悬停态） */
    in->mouse = st->mouse;
    in->hovered = st->hovered;
    cui_canvas_result r = cui_canvas(ui, id, CUI_FILL, CUI_PX(56), paint_mrow, in, sizeof *in);
    st->mouse = r.mouse;
    st->hovered = r.hovered;
    cui_pop_id(ui);
    if (rect_out) *rect_out = r.rect;
    if (!r.clicked) return 0;
    return in->btn_icon && in_rect(r.mouse, mrow_btn(r.rect.w)) ? 2 : 1;
}

/* 回应选择：6 个表情（cc_reaction_keys），本人已回应的带主色圈；点一个切换后关闭 */
typedef struct { const char *const *keys; int n; bool mine[8]; cui_vec2 mouse; bool hovered; } picker_data;
static cui_rect picker_cell(int i) { return RECT(14 + i * 54, 4, 50, 50); }
static void paint_picker(cui_ctx *ui, cui_rect r, void *user) {
    const picker_data *d = user;
    for (int i = 0; i < d->n; i++) {
        cui_rect c = picker_cell(i);
        cui_rect cr = RECT(r.x + c.x, r.y + c.y, c.w, c.h);
        bool hov = d->hovered && in_rect(d->mouse, c);
        if (d->mine[i]) cui_draw_rect(ui, cr, CUI_CORNERS(25), cui_alpha(P.accent, 0.18f));
        else if (hov) cui_draw_rect(ui, cr, CUI_CORNERS(25), P.bg_hover);
        cui_draw_emoji(ui, d->keys[i], -1, RECT(cr.x + 9, cr.y + 9, 32, 32));
    }
}
static cui_rect dbg_picker;
bool chat_debug_picker_cell(int i, cui_rect *out) {
    if (dbg_picker.w <= 0 || i < 0 || i >= 6) return false;
    cui_rect c = picker_cell(i);
    if (out) *out = RECT(dbg_picker.x + c.x, dbg_picker.y + c.y, c.w, c.h);
    return true;
}
static void build_react_picker(cui_ctx *ui) {
    dbg_picker = RECT(0, 0, 0, 0);
    if (cp_react_open && !cp_same_room(cp_react_room)) cp_react_open = false;
    const vm_msg *m = cp_react_open ? cp_current_msg(cp_react_msg) : NULL;
    if (cp_react_open && (!m || !bridge_can_react(g_ui.b, m))) cp_react_open = false;   /* 期间被撤回 / 删除 */
    if (!overlay_modal_begin(ui, "react-picker", TR(msgreactTitle), 352, &cp_react_open, false)) return;
    static picker_data pd;
    const char *const *keys;
    pd.n = (int)bridge_reaction_keys(&keys);
    if (pd.n > 6) pd.n = 6;
    pd.keys = keys;
    for (int i = 0; i < pd.n; i++) {
        pd.mine[i] = false;
        for (int k = 0; m && k < m->nreact; k++)
            if (m->reacts[k].mine && strcmp(m->reacts[k].key, keys[i]) == 0) pd.mine[i] = true;
    }
    cui_column(ui, .width = CUI_FILL, .pad_bottom = 16) {
        cui_canvas_result r = cui_canvas(ui, "cells", CUI_FILL, CUI_PX(58), paint_picker, &pd, sizeof pd);
        pd.mouse = r.mouse;
        pd.hovered = r.hovered;
        dbg_picker = r.rect;
        for (int i = 0; r.clicked && i < pd.n; i++)
            if (in_rect(r.mouse, picker_cell(i))) {
                cp_toggle_react(cp_react_msg, keys[i]);
                cp_react_open = false;
            }
    }
    overlay_modal_end(ui);
}

/* 置顶列表：后置顶的在前；点一条跳过去并关闭；有权限时每条可取消置顶 */
static void build_pins_list(cui_ctx *ui) {
    if (cp_pins_open && !cp_same_room(cp_pins_room)) cp_pins_open = false;
    if (!cp_pins_open) return;
    const vm_pins *pins = bridge_pins(g_ui.b);
    char title[96];
    if (pins->count > 0) TRF(title, v4PinsCountTitle, UI_ARG_INT("count", pins->count));
    else snprintf(title, sizeof title, "%s", TR(msgpinListTitle));
    if (!overlay_modal_begin(ui, "pins-list", title, 440, &cp_pins_open, false)) return;
    /* 取消置顶的权限按会话与角色（同 bridge_can_pin），用一条最小的“服务端文本消息”判定 */
    vm_msg probe = { .id = "probe", .kind = VM_K_TEXT };
    bool can_unpin = bridge_can_pin(g_ui.b, &probe);
    cui_column(ui, .width = CUI_FILL, .pad_bottom = 12) {
        if (!pins->count) {
            cui_column(ui, .width = CUI_FILL, .height = CUI_PX(220)) { ui_empty(ui, "pins-empty", "pin", TR(v4PinsEmpty), TR(v4PinsEmptyHint)); }
        } else {
            cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 8) {
                cui_text_ex(ui, TR(msgpinListHint), &(cui_text_opts){ .font = F_REG, .size = 13, .color = P.text2, .width = CUI_FILL });
            }
            cui_scroll(ui, .id = "pins-scroll", .width = CUI_FILL, .height = CUI_PX(cp_list_h(pins->count, 420))) cui_column(ui, .width = CUI_FILL) {
                for (int i = 0; i < pins->count; i++) {
                    const vm_pin *p = &pins->items[i];
                    mrow_data d = { .title = p->sender ? p->sender : TR(msgpinBarLabel), .sub = pin_text(p->text, p->non_text), .right = p->time_buf,
                                    .icon = "pin", .btn_icon = can_unpin ? "unpin" : NULL };
                    int hit = mrow(ui, "pin", i, &d, i == 0 ? &cp_dbg_mod[DM_PIN0] : NULL);
                    if (i == 0 && d.btn_icon) {
                        cui_rect b = mrow_btn(cp_dbg_mod[DM_PIN0].w);
                        cp_dbg_mod[DM_PIN0_UNPIN] = RECT(cp_dbg_mod[DM_PIN0].x + b.x, cp_dbg_mod[DM_PIN0].y + b.y, b.w, b.h);
                    }
                    if (hit == 2) {
                        if (!bridge_pin(g_ui.b, p->id, false)) overlay_toast(TR(reasonCannotPin), 0);
                    } else if (hit == 1) {
                        char id[257];
                        snprintf(id, sizeof id, "%s", p->id);
                        cp_pins_open = false;
                        cp_jump_to(id);
                    }
                }
            }
        }
    }
    overlay_modal_end(ui);
}

/* 已读详情：已读 / 未读两个页签；受限（不是发送者、群太大、消息太旧）显示“不能查看” */
static void build_reads(cui_ctx *ui) {
    if (cp_reads_open && !cp_same_room(cp_reads_room)) cp_reads_open = false;
    if (!cp_reads_open) return;
    if (!overlay_modal_begin(ui, "reads", TR(msgReadsTitle), 420, &cp_reads_open, false)) return;
    const vm_reads *rd = bridge_reads(g_ui.b);
    cui_column(ui, .width = CUI_FILL, .pad_bottom = 12) {
        if (rd->state == VM_LOAD_LOADING || rd->state == VM_LOAD_NONE) {
            cui_column(ui, .width = CUI_FILL, .height = CUI_PX(160)) { ui_loading(ui, "reads-loading", TR(meLoading), 28); }
        } else if (rd->state == VM_LOAD_FAILED) {
            cui_column(ui, .width = CUI_FILL, .height = CUI_PX(160), .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER, .gap = 12) {
                cui_text_ex(ui, TR(msgReadsLoadFailed), &(cui_text_opts){ .font = F_REG, .size = 14, .color = P.text2 });
                if (ui_button(ui, "reads-retry", TR(msgReadsRetry), NULL, UI_BTN_TEXT, CUI_FIT, false)) {
                    char id[257];
                    snprintf(id, sizeof id, "%s", rd->msg_id);
                    bridge_read_details(g_ui.b, id);
                }
            }
        } else if (rd->restricted) {
            cui_column(ui, .width = CUI_FILL, .height = CUI_PX(200)) { ui_empty(ui, "reads-restricted", "eye", TR(msgReadsUnavailable), NULL); }
        } else {
            char t0[64], t1[64];
            TRF(t0, msgReadsReadTab, UI_ARG_INT("count", rd->nreaders));
            TRF(t1, msgReadsUnreadTab, UI_ARG_INT("count", rd->nunread));
            const char *tabs[2] = { t0, t1 };
            cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 8) {
                ui_segmented(ui, "reads-tabs", tabs, 2, &cp_reads_tab, NULL, CUI_FILL);
                cp_dbg_mod[DM_READS_TABS] = cui_last_rect(ui);
            }
            int n = cp_reads_tab == 0 ? rd->nreaders : rd->nunread;
            if (!n) {
                cui_column(ui, .width = CUI_FILL, .height = CUI_PX(140)) {
                    ui_empty(ui, "reads-empty", "eye", cp_reads_tab == 0 ? TR(msgReadsEmptyRead) : TR(msgReadsEmptyUnread), NULL);
                }
            } else {
                cui_scroll(ui, .id = "reads-scroll", .width = CUI_FILL, .height = CUI_PX(cp_list_h(n, 400))) cui_column(ui, .width = CUI_FILL) {
                    for (int i = 0; i < n; i++) {
                        mrow_data d = { 0 };
                        if (cp_reads_tab == 0) {
                            const vm_reader *x = &rd->readers[i];
                            d = (mrow_data){ .title = x->name, .av_name = x->name, .av = x->av };
                            if (x->time_buf[0]) TRF(d.sub_buf, v4ReadsReadAt, UI_ARG_STR("time", x->time_buf));
                            else snprintf(d.sub_buf, sizeof d.sub_buf, "%s", TR(v4ReadsRead));   /* 只给了大概时间：不显示精确时间 */
                        } else {
                            const vm_member *x = &rd->unread[i];
                            d = (mrow_data){ .title = x->name, .sub = TR(v4ReadsUnread), .av_name = x->name, .av = x->av };
                        }
                        mrow(ui, "reader", i, &d, NULL);
                    }
                }
            }
        }
    }
    overlay_modal_end(ui);
}

/* 收藏列表（应用菜单打开）：收藏时间倒序，has_more 时底部“加载更多”；点一条打开会话并跳过去 */
static void build_favorites(cui_ctx *ui) {
    if (!cp_favs_open) return;
    if (!overlay_modal_begin(ui, "favorites", TR(searchTabFavorites), 440, &cp_favs_open, false)) return;
    const vm_favs *fv = bridge_favorites(g_ui.b);
    cui_column(ui, .width = CUI_FILL, .pad_bottom = 12) {
        if (!fv->count && (fv->state == VM_LOAD_LOADING || fv->state == VM_LOAD_NONE)) {
            cui_column(ui, .width = CUI_FILL, .height = CUI_PX(160)) { ui_loading(ui, "favs-loading", TR(meLoading), 28); }
        } else if (!fv->count && fv->state == VM_LOAD_FAILED) {
            cui_column(ui, .width = CUI_FILL, .height = CUI_PX(160), .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER, .gap = 12) {
                cui_text_ex(ui, TR(meFailureUnknown), &(cui_text_opts){ .font = F_REG, .size = 14, .color = P.text2 });
                if (ui_button(ui, "favs-retry", TR(msgReadsRetry), NULL, UI_BTN_TEXT, CUI_FIT, false)) bridge_favorites_open(g_ui.b);
            }
        } else if (!fv->count) {
            cui_column(ui, .width = CUI_FILL, .height = CUI_PX(220)) {
                ui_empty(ui, "favs-empty", "bookmark", TR(searchFavEmptyTitle), TR(searchFavEmptyBody));
            }
        } else {
            cui_scroll(ui, .id = "favs-scroll", .width = CUI_FILL, .height = CUI_PX(cp_list_h(fv->count + (fv->has_more || fv->state == VM_LOAD_LOADING ? 1 : 0), 460))) cui_column(ui, .width = CUI_FILL) {
                for (int i = 0; i < fv->count; i++) {
                    const vm_fav *f = &fv->items[i];
                    const vm_chat *c = f->room_id ? bridge_find_chat(g_ui.b, f->room_id) : NULL;
                    mrow_data d = { .title = pin_text(f->text, f->non_text), .sub = c ? c->name : NULL, .right = f->time_buf, .icon = "bookmark" };
                    cui_rect frr;
                    int fhit = mrow(ui, "fav", i, &d, &frr);
                    if (i == 0) cp_dbg_mod[DM_FAV0] = frr;
                    cp_dbg_mod[DM_FAVLAST] = frr;   /* 最后一条（无头场景点别的会话的收藏） */
                    if (fhit == 1 && c) {
                        char id[257], room[257];
                        snprintf(id, sizeof id, "%s", f->message_id);
                        snprintf(room, sizeof room, "%s", f->room_id);
                        cp_favs_open = false;
                        page_open_chat(room);
                        if (cp_same_room(room)) cp_jump_to(id);
                    }
                }
                if (fv->has_more || fv->state == VM_LOAD_LOADING) {
                    cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_CENTER, .pad = 8) {
                        if (fv->state == VM_LOAD_LOADING) ui_loading(ui, "favs-more-loading", NULL, 20);
                        else {
                            if (ui_button(ui, "favs-more", TR(searchLoadMore), NULL, UI_BTN_TEXT, CUI_FIT, false)) bridge_favorites_more(g_ui.b);
                            cp_dbg_mod[DM_FAVS_MORE] = cui_last_rect(ui);
                        }
                    }
                }
            }
        }
    }
    overlay_modal_end(ui);
}

void page_chat_modals(cui_ctx *ui) {
    memset(cp_dbg_mod, 0, sizeof cp_dbg_mod);
    cp_build_tray(ui);
    cp_build_forward(ui);
    cp_build_search(ui);   /* 022 T035 */
    cp_build_poll(ui);
    build_react_picker(ui);
    build_pins_list(ui);
    build_reads(ui);
    build_favorites(ui);
    cp_build_emoji(ui);    /* 022 T034 */
    cp_build_stkmgr(ui);   /* 022 T034：贴纸包管理 */
    cp_build_viewer(ui);   /* 022 T033：整窗，在其它弹窗之上 */
}
