/* 会话页：贴纸包管理弹窗（022 T034，交互对照 iOS StickerViews：我的贴纸 / 贴纸商店，搜索、添加、移除）。
 *
 * 表情面板包栏的“＋”打开（宽 440，.modal）。两个页签：
 * - 我的贴纸包：已添加的包（图标、名称、“N 个贴纸”、移除），空时提示并可跳到贴纸商店；加载中 / 失败（重试）有对应状态。
 * - 贴纸商店：搜索框（输入停顿 STK_SEARCH_DEBOUNCE 秒、回车或切页签时才查询，新查询作废旧的）+ 可添加的包（说明、添加 / 移除）；空 / 无匹配 / 加载中 / 失败（重试）。
 * 添加 / 移除在途时按钮为“处理中”且不可点；失败由 bridge_op_notice 提示（add / remove 各一句）。包图标走 CC_IMAGE_STICKER
 * （owner = 包 id，version = icon_object_key，没有时用包里第一个贴纸）。 */
#include "chat_internal.h"
#include "ui/controls.h"
#include "ui/debounce.h"
#include "ui/imgcache.h"
#include "ui/ui_style.h"

static struct {
    bool open;
    int tab;   /* 0 我的 1 商店 */
    char q[128];
    ui_debounce deb;   /* 搜索框输入防抖 */
    bool asked;        /* 本次打开后商店已提交过首次查询 */
} M;
#define STK_SEARCH_DEBOUNCE 0.3   /* 秒；同会话草稿 DRAFT_DEBOUNCE */
static cui_rect dbg_seg, dbg_search, dbg_retry, dbg_empty_btn;
static struct { char id[64]; cui_rect row, btn; } dbg_rows[BRIDGE_PACKS_MAX];
static int dbg_nrows;

bool page_chat_stkmgr_open(void) { return M.open; }
int page_chat_stkmgr_tab(void) { return M.tab; }
void cp_stkmgr_close(void) { memset(&M, 0, sizeof M); }

void cp_stkmgr_show(void) {
    memset(&M, 0, sizeof M);
    M.open = true;
    bridge_packs_ensure(g_ui.b);
}

typedef struct {
    const char *name;
    char sub[96];
    cui_texture tex;
    int w, h;
    bool busy;
} row_data;

static void paint_info(cui_ctx *ui, cui_rect r, void *user) {
    const row_data *d = user;
    cui_rect a = RECT(r.x, r.y + (r.h - 46) / 2, 46, 46);
    if (d->tex && d->w > 0 && d->h > 0) {
        float s = MIN(42.0f / (float)d->w, 42.0f / (float)d->h);
        float w = (float)d->w * s, h = (float)d->h * s;
        cui_draw_rect(ui, a, CUI_CORNERS(10), cui_mix(P.bg2, P.text3, 0.08f));
        cui_draw_image(ui, d->tex, RECT(a.x + (a.w - w) / 2, a.y + (a.h - h) / 2, w, h), RECT(0, 0, 1, 1), CUI_CORNERS(0), CUI_RGB(0xffffff));
    } else {
        cui_draw_rect(ui, a, CUI_CORNERS(10), cui_mix(P.bg2, P.text3, 0.12f));
        if (d->busy) {
            float t = (float)g_ui.now * 6;
            cui_draw_arc(ui, V2(a.x + a.w / 2, a.y + a.h / 2), 11, t, t + 4.2f, 2.5f, P.text3);
        } else icon_c(ui, "sticker", a, 24, P.text3);
    }
    float x = a.x + 58, right = r.x + r.w;
    if (d->sub[0]) {
        draw_line_ell(ui, F_SEMI, 15, x, r.y + (r.h - 42) / 2, 20, P.text, d->name, right - x);
        draw_line_ell(ui, F_REG, 13, x, r.y + (r.h - 42) / 2 + 22, 18, P.text2, d->sub, right - x);
    } else draw_line_ell(ui, F_SEMI, 15, x, r.y + (r.h - 20) / 2, 20, P.text, d->name, right - x);
}

/* 一行：左边图标 + 名称 + 副标题，右边按钮。mine：来自“我的贴纸包”（可拿第一个贴纸当图标） */
static void pack_row(cui_ctx *ui, const bridge_pack *p, int mine_idx, bool added) {
    bridge *b = g_ui.b;
    row_data d;
    memset(&d, 0, sizeof d);
    d.name = p->name;
    if (mine_idx >= 0) TRF(d.sub, v4StkpackCount, UI_ARG_INT("count", p->count));
    else snprintf(d.sub, sizeof d.sub, "%s", p->desc);
    const char *key = p->icon[0] ? p->icon : mine_idx >= 0 && p->count > 0 ? bridge_pack_items(b, mine_idx)[0].key : "";
    if (key[0] && imgcache_active()) {
        cc_image_ref ref = { .kind = CC_IMAGE_STICKER, .owner = p->id, .version = key, .max_px = 128 };
        int st = 0;
        d.tex = imgcache_get(&ref, &st, &d.w, &d.h);
        d.busy = st == IMGCACHE_LOADING;
        if (d.busy) cui_request_wakeup(ui, 1.0f / 30);
    }
    bool busy = bridge_pack_busy(b, p->id);
    cui_push_id(ui, p->id);
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(68), .pad_left = 20, .pad_right = 20, .gap = 12, .align = CUI_ALIGN_CENTER) {
        cui_canvas(ui, "info", CUI_FILL, CUI_PX(68), paint_info, &d, sizeof d);
        bool click = ui_button(ui, "act", busy ? TR(v4StkpackWorking) : added ? TR(v4StkpackRemove) : TR(v4StkpackAdd), NULL,
                               added ? UI_BTN_DANGER : UI_BTN_ACCENT, CUI_FIT, busy);
        if (dbg_nrows < BRIDGE_PACKS_MAX) {
            snprintf(dbg_rows[dbg_nrows].id, sizeof dbg_rows[0].id, "%s", p->id);
            dbg_rows[dbg_nrows].btn = cui_last_rect(ui);
        }
        if (click && !bridge_pack_set(b, p->id, !added)) overlay_toast(added ? TR(v4StkpackRemoveFailed) : TR(v4StkpackAddFailed), 0);
    }
    if (dbg_nrows < BRIDGE_PACKS_MAX) dbg_rows[dbg_nrows++].row = cui_last_rect(ui);
    cui_pop_id(ui);
}

static void list_state(cui_ctx *ui, const char *id, int state, const char *empty_title, const char *empty_desc, bool *retry, bool *to_store) {
    cui_column(ui, .width = CUI_FILL, .height = CUI_PX(300), .align = CUI_ALIGN_CENTER) {
        if (state == BRIDGE_PK_LOADING) ui_loading(ui, id, TR(v4StkpackLoading), 28);
        else if (state == BRIDGE_PK_FAILED) {
            ui_empty(ui, id, "alert", TR(v4StkpackLoadFailed), NULL);
            if (ui_button(ui, "retry", TR(v4StkpackRetry), NULL, UI_BTN_SOFT, CUI_FIT, false)) *retry = true;
            dbg_retry = cui_last_rect(ui);
        } else {
            ui_empty(ui, id, "sticker", empty_title, empty_desc);
            if (to_store) {
                if (ui_button(ui, "tostore", TR(v4StkpackStore), NULL, UI_BTN_SOFT, CUI_FIT, false)) *to_store = true;
                dbg_empty_btn = cui_last_rect(ui);
            }
        }
    }
}

void cp_build_stkmgr(cui_ctx *ui) {
    dbg_seg = dbg_search = dbg_retry = dbg_empty_btn = RECT(0, 0, 0, 0);
    dbg_nrows = 0;
    if (!M.open) return;
    if (!overlay_modal_begin(ui, "stkmgr", TR(v4StkpackManage), 440, &M.open, false)) return;
    bridge *b = g_ui.b;
    bool retry = false, to_store = false;
    cui_column(ui, .width = CUI_FILL) {
        cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 10) {
            const char *items[2] = { TR(v4StkpackMine), TR(v4StkpackStore) };
            int idx = M.tab;
            if (ui_segmented(ui, "stk-seg", items, 2, &idx, NULL, CUI_FILL)) {
                M.tab = idx;
                if (idx == 1) {
                    ui_debounce_cancel(&M.deb);
                    bridge_catalog_query(b, M.q, false);
                    M.asked = true;
                }
            }
            dbg_seg = cui_last_rect(ui);
        }
        if (M.tab == 1) {
            cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 8) {
                int fl = ui_input(ui, "stk-q", M.q, sizeof M.q, &(ui_input_opts){ .placeholder = TR(v4StkpackSearch) });
                dbg_search = cui_last_rect(ui);
                if (fl & CUI_SUBMITTED) {   /* 回车：立即查 */
                    ui_debounce_cancel(&M.deb);
                    bridge_catalog_query(b, M.q, false);
                } else if (fl & CUI_CHANGED) ui_debounce_touch(&M.deb, g_ui.now, STK_SEARCH_DEBOUNCE);   /* 打字中：停顿后再查，不是每个键一个请求 */
            }
            if (!M.asked) {   /* 首次进入商店：提交一次（相同查询不重复） */
                bridge_catalog_query(b, M.q, false);
                M.asked = true;
            }
            if (ui_debounce_fire(&M.deb, g_ui.now)) bridge_catalog_query(b, M.q, false);
            else if (M.deb.pending) cui_request_wakeup(ui, (float)ui_debounce_wait(&M.deb, g_ui.now));
            const bridge_pack *cat = NULL;
            int n = bridge_catalog(b, &cat), st = bridge_catalog_state(b);
            if (st == BRIDGE_PK_READY && n > 0) {
                cui_scroll(ui, .id = "stk-store", .width = CUI_FILL, .height = CUI_PX(MIN(340.0f, (float)n * 68))) cui_column(ui, .width = CUI_FILL) {
                    for (int i = 0; i < n; i++) pack_row(ui, &cat[i], -1, cat[i].added);
                }
            } else {
                bool blank = true;
                for (const char *c = M.q; *c; c++) blank = blank && (*c == ' ' || *c == '\t');
                bool r2 = false;
                list_state(ui, "stk-st", st == BRIDGE_PK_IDLE ? BRIDGE_PK_LOADING : st, blank ? TR(v4StkpackStoreEmpty) : TR(v4StkpackNoMatch),
                           blank ? NULL : TR(v4StkpackNoMatchHint), &r2, NULL);
                if (r2) bridge_catalog_query(b, M.q, true);
            }
        } else {
            const bridge_pack *mine = NULL;
            int n = bridge_my_packs(b, &mine), st = bridge_packs_state(b);
            if (n > 0) {
                cui_scroll(ui, .id = "stk-mine", .width = CUI_FILL, .height = CUI_PX(MIN(340.0f, (float)n * 68))) cui_column(ui, .width = CUI_FILL) {
                    for (int i = 0; i < n; i++) pack_row(ui, &mine[i], i, true);
                }
            } else list_state(ui, "stk-my", st, TR(v4StkpackMineEmpty), TR(v4StkpackMineEmptyHint), &retry, &to_store);
        }
        cui_box(ui, .width = CUI_FILL, .height = CUI_PX(12)) {}
    }
    overlay_modal_end(ui);
    if (retry) bridge_packs_ensure(b);
    if (to_store) {
        M.tab = 1;
        ui_debounce_cancel(&M.deb);
        bridge_catalog_query(b, M.q, false);
        M.asked = true;
    }
}

bool chat_debug_stkmgr_rect(const char *what, cui_rect *out) {
    cui_rect r = RECT(0, 0, 0, 0);
    if (strcmp(what, "seg") == 0) r = dbg_seg;
    else if (strcmp(what, "search") == 0) r = dbg_search;
    else if (strcmp(what, "retry") == 0) r = dbg_retry;
    else if (strcmp(what, "empty_btn") == 0) r = dbg_empty_btn;
    else if (strncmp(what, "row:", 4) == 0 || strncmp(what, "btn:", 4) == 0)
        for (int i = 0; i < dbg_nrows; i++)
            if (strcmp(dbg_rows[i].id, what + 4) == 0) r = what[0] == 'r' ? dbg_rows[i].row : dbg_rows[i].btn;
    if (out) *out = r;
    return M.open && r.w > 0;
}
