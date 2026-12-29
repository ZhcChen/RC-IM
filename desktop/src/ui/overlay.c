/* 浮层宿主（022 T090），见 overlay.h。
 *
 * 实现：所有浮层画在一个整窗浮动层里（CUI 内部的 cui__float_begin，z 高于 CUI 自带弹层）。
 * - 菜单 / 确认框打开时，浮动层里铺一块整窗、可获得键盘焦点的画布：拦截下层鼠标，点外部关闭，键盘焦点移到这里；
 *   菜单卡片、确认框卡片与遮罩都在这块画布里自绘。
 * - 提示条与悬浮提示是不可交互的盒子 + 文字（CUI 盒子不参与命中），不挡下层鼠标（设计稿 pointer-events: none）。
 * - 自定义弹窗另用一个浮动层：遮罩画布 + 居中的卡片列，内容由调用方构建。
 * 什么都没打开时不创建任何节点，现有页面的截图不受影响。 */
#include "overlay.h"
#include "controls.h"
#include "geom.h"
#include "icon.h"
#include "text.h"
#include "ui_style.h"
#include "theme/typography.h"
#include "i18n/i18n.h"
#include "perf.h"

#include <stdio.h>
#include <string.h>

/* CUI 内部接口（与 pages/chat.c 引用 cui__text_field 同样方式；随 CUI 升级核对，见 DEPENDENCIES.md） */
int cui__float_begin(cui_ctx *ui, cui_id id, int z, cui_id anchor, int placement, float offset);
void cui__float_end(cui_ctx *ui);
enum { OV_CUI_PLACE_FULL = 100 };   /* CUI__PLACE_FULL */

/* z 序：CUI 自带弹层为 1000+，提示与 toast 为 0x7FFF0000；本宿主在两者之间 */
#define Z_MODAL 0x7F000000
#define Z_HOST 0x7F000100

/* 菜单尺寸（.dk-pop / .ctx-item） */
#define M_PAD_Y 6.0f
#define M_ROW_H 34.0f
#define M_SEP_H 11.0f
#define M_HEAD_H 28.0f
#define M_PAD_X 14.0f
#define M_ICON 20.0f
#define M_GAP 12.0f
#define M_KBD_GAP 16.0f
#define M_MIN_W 220.0f
#define M_MAX_W 360.0f
#define M_RADIUS 12.0f
/* 确认框（.dk-confirm / .dk-tbtn） */
#define D_W 400.0f
#define D_BTN_H 36.0f

#define POOL 96
#define DEPTH 4
#define QUEUE 32

typedef struct {
    char label[96], icon[32], kbd[24];
    int key, mods;
    unsigned flags;
    int id;
    int sub_first, sub_n;
} slot;

typedef struct {
    int first, n;      /* 池里的条目 */
    int hl;            /* 高亮（页内下标，-1 无） */
    char title[96];    /* 子菜单页的返回行标题 */
} page;

enum { K_NONE, K_MENU, K_DIALOG };

static struct {
    /* 菜单 */
    bool menu;
    int menu_tag;
    slot pool[POOL];
    int pool_n;
    page pages[DEPTH];
    int depth;                 /* 当前页 = pages[depth - 1] */
    bool at_point, prefer_leading, above;
    float px, py;
    cui_rect anchor;
    ov_align align;
    float min_w;
    bool kb;                   /* 高亮来自键盘（鼠标移出行时保留） */
    float scroll;              /* 卡片内滚动（超高时） */
    ov_place place;            /* 本帧位置 */
    float content_h;
    /* 确认框 */
    bool dialog;
    int dialog_tag;
    char d_title[160], d_body[512], d_ok[64], d_cancel[64], d_check[128], d_icon[32];
    bool d_danger, d_persistent, d_no_cancel, d_checked;
    int d_focus;               /* 0 取消 1 确定 */
    bool d_kb;                 /* 焦点环可见（键盘操作过） */
    cui_rect d_rect, d_ok_r, d_cancel_r, d_check_r;
    float d_head_h, d_body_h;
    /* 打开后的第一帧不处理点外部（打开它的那次按下） */
    bool fresh;
    /* 结果队列 */
    ov_result q[QUEUE];
    int q_head, q_n;
    /* 提示条 */
    char toast[192];
    double toast_secs, toast_until;
    bool toast_pending;
    /* 悬浮提示 */
    ov_tip_timer tip;
    unsigned tip_key, tip_suppress;
    cui_rect tip_anchor;
    char tip_text[160];
    /* 自定义弹窗 */
    uint64_t modal_frame;
    bool modal_any;
    cui_id modal_card;
    /* 帧状态 */
    cui_vec2 mouse, last_mouse;
    cui_vec2 view;
    uint64_t frame;
    cui_id catch_id;
    bool tab_down, tab_pressed;
    int redraw_settle;     /* 可见状态变了（或刚打开）后还要补的帧数：布局用上一帧结果，要几帧才稳定（重绘闸门，见 overlay_logic.h） */
    bool win_focused;   /* 上一帧窗口是否有焦点 */
    bool focus_lost;    /* 本帧由有焦点变为失焦（失焦时打开的菜单不会被立即关掉） */   /* CUI 在帧开始就把 Tab 用于移焦并清掉按下标志，这里按物理键状态自己取边沿 */
} H;

void overlay_reset(void) {
    memset(&H, 0, sizeof H);
}

/* ---------------- 结果 ---------------- */

static void push_result(int tag, int id, bool checked) {
    if (H.q_n == QUEUE) { H.q_head = (H.q_head + 1) % QUEUE; H.q_n--; }
    H.q[(H.q_head + H.q_n) % QUEUE] = (ov_result){ tag, id, checked };
    H.q_n++;
}

bool overlay_take_tag(int tag, ov_result *out) {
    for (int k = 0; k < H.q_n; k++) {
        int i = (H.q_head + k) % QUEUE;
        if (H.q[i].tag != tag) continue;
        *out = H.q[i];
        for (int j = k; j + 1 < H.q_n; j++) H.q[(H.q_head + j) % QUEUE] = H.q[(H.q_head + j + 1) % QUEUE];
        H.q_n--;
        return true;
    }
    return false;
}

bool overlay_take(ov_result *out) {
    if (H.q_n == 0) return false;
    *out = H.q[H.q_head];
    H.q_head = (H.q_head + 1) % QUEUE;
    H.q_n--;
    return true;
}

/* ---------------- 菜单 ---------------- */

/* 拷贝文字：放不下时退回到 UTF-8 字符边界截断，不留半个字符（二轮复核 4：toast、标题、正文等固定缓冲都经它） */
static void copy_str(char *dst, size_t cap, const char *s) {
    if (!cap) return;
    size_t n = s ? strlen(s) : 0;
    if (n >= cap) {
        n = cap - 1;
        while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
    }
    if (n) memcpy(dst, s, n);
    dst[n] = 0;
}

/* 把条目复制进池（先占一段连续位置，再递归复制子菜单）；返回首个下标，池满时 -1 */
static int copy_items(const ov_item *items, int n) {
    if (n < 0 || H.pool_n + n > POOL) return -1;
    int first = H.pool_n;
    H.pool_n += n;
    for (int i = 0; i < n; i++) {
        slot *s = &H.pool[first + i];
        memset(s, 0, sizeof *s);
        copy_str(s->label, sizeof s->label, items[i].label);
        copy_str(s->icon, sizeof s->icon, items[i].icon);
        copy_str(s->kbd, sizeof s->kbd, items[i].kbd);
        s->key = items[i].key;
        s->mods = items[i].mods;
        s->flags = items[i].flags;
        s->id = items[i].id;
        s->sub_first = -1;
        if ((items[i].flags & OV_ITEM_SUBMENU) && items[i].sub && items[i].sub_n > 0) {
            int f = copy_items(items[i].sub, items[i].sub_n);
            if (f >= 0) { s->sub_first = f; s->sub_n = items[i].sub_n; }
            else s->flags |= OV_ITEM_DISABLED;
        }
    }
    return first;
}

static bool open_menu(int tag, const ov_item *items, int n) {
    /* 第一层放不下：不打开、旧菜单保持不变（子菜单放不下时只把该项置灰） */
    if (!items || n <= 0 || n > POOL) return false;
    if (H.menu) push_result(H.menu_tag, OV_DISMISSED, false);   /* 换一个菜单：旧菜单按未选择关闭 */
    H.menu = false;
    H.pool_n = 0;
    int first = copy_items(items, n);
    if (first < 0) return false;
    H.menu = true;
    H.menu_tag = tag;
    H.depth = 1;
    H.pages[0] = (page){ first, n, -1, "" };
    H.kb = false;
    H.scroll = 0;
    H.fresh = true;
    H.redraw_settle = OV_SETTLE_FRAMES + 1;
    return true;
}

bool overlay_menu_at(int tag, const ov_item *items, int n, float x, float y, bool prefer_leading) {
    if (!open_menu(tag, items, n)) return false;
    H.at_point = true;
    H.px = x;
    H.py = y;
    H.prefer_leading = prefer_leading;
    H.min_w = M_MIN_W;
    return true;
}

bool overlay_menu_around(int tag, const ov_item *items, int n, cui_rect anchor, bool above, ov_align align, float min_w) {
    if (!open_menu(tag, items, n)) return false;
    H.at_point = false;
    H.anchor = anchor;
    H.above = above;
    H.align = align;
    H.min_w = MAX(min_w, 160.0f);
    return true;
}

bool overlay_menu_open(void) { return H.menu; }

static page *cur_page(void) { return &H.pages[H.depth - 1]; }
/* 当前页的行数（子菜单页多一行“返回”和一条分隔线） */
static int row_count(void) { return cur_page()->n + (H.depth > 1 ? 2 : 0); }
/* 第 r 行对应的条目（返回行、分隔线为 NULL），并给出该行的标志 */
static slot *row_slot(int r, unsigned *flags) {
    if (H.depth > 1) {
        if (r == 0) { *flags = 0; return NULL; }                  /* 返回行：可选 */
        if (r == 1) { *flags = OV_ITEM_SEPARATOR; return NULL; }
        r -= 2;
    }
    slot *s = &H.pool[cur_page()->first + r];
    *flags = s->flags;
    return s;
}
static float row_h(unsigned flags) { return flags & OV_ITEM_SEPARATOR ? M_SEP_H : flags & OV_ITEM_HEADER ? M_HEAD_H : M_ROW_H; }

static void menu_flags(unsigned *flags, int n) {
    for (int r = 0; r < n; r++) row_slot(r, &flags[r]);
}

static void close_menu(bool dismissed) {
    if (H.menu && dismissed) push_result(H.menu_tag, OV_DISMISSED, false);
    H.menu = false;
}

static void menu_layout(cui_ctx *ui) {
    int n = row_count();
    float w = 0, h = M_PAD_Y * 2;
    for (int r = 0; r < n; r++) {
        unsigned f;
        slot *s = row_slot(r, &f);
        h += row_h(f);
        if (f & OV_ITEM_SEPARATOR) continue;
        const char *label = s ? s->label : cur_page()->title;
        float rw = M_PAD_X * 2 + line_w(ui, f & OV_ITEM_HEADER ? F_REG : F_REG, f & OV_ITEM_HEADER ? 12 : 15, label);
        if (!s || s->icon[0]) rw += M_ICON + M_GAP;
        if (s && s->kbd[0]) rw += M_KBD_GAP + text_w(ui, F_REG, 12, s->kbd, -1);
        if (s && (s->flags & (OV_ITEM_CHECKED | OV_ITEM_SUBMENU))) rw += M_GAP + 18;
        w = MAX(w, rw);
    }
    w = MAX(MIN(w, M_MAX_W), H.min_w);   /* 下拉至少与锚点同宽 */
    H.content_h = h;
    if (H.at_point) H.place = ov_place_at_point(H.px, H.py, w, h, H.view.x, H.view.y, OV_MARGIN, H.prefer_leading);
    else {
        ov_rect a = { H.anchor.x, H.anchor.y, H.anchor.w, H.anchor.h };
        H.place = ov_place_around(a, w, h, H.view.x, H.view.y, OV_GAP, OV_MARGIN, H.above, H.align);
    }
    H.scroll = MIN(MAX(H.scroll, 0), MAX(0, h - H.place.r.h));
}

/* 鼠标所在行（窗口坐标），没有 -1 */
static int menu_row_at(cui_vec2 m) {
    ov_rect r = H.place.r;
    if (!(m.x >= r.x && m.x < r.x + r.w && m.y >= r.y && m.y < r.y + r.h)) return -1;
    float y = r.y + M_PAD_Y - H.scroll;
    int n = row_count();
    for (int i = 0; i < n; i++) {
        unsigned f;
        row_slot(i, &f);
        float rh = row_h(f);
        if (m.y >= y && m.y < y + rh) return i;
        y += rh;
    }
    return -1;
}

static float menu_row_top(int row) {
    float y = M_PAD_Y;
    for (int i = 0; i < row; i++) {
        unsigned f;
        row_slot(i, &f);
        y += row_h(f);
    }
    return y;
}

static void menu_reveal(int row) {
    if (row < 0 || !H.place.clipped) return;
    float top = menu_row_top(row), view = H.place.r.h;
    if (top - M_PAD_Y < H.scroll) H.scroll = top - M_PAD_Y;
    else if (top + M_ROW_H + M_PAD_Y > H.scroll + view) H.scroll = top + M_ROW_H + M_PAD_Y - view;
}

/* 执行第 row 行：子菜单进入、返回行回到上一页、普通项产生结果并关闭 */
static void menu_activate(int row) {
    unsigned f;
    slot *s = row_slot(row, &f);
    if (!ov_item_selectable(f)) return;
    if (!s) {   /* 返回行 */
        H.depth--;
        H.scroll = 0;
        return;
    }
    if ((s->flags & OV_ITEM_SUBMENU) && s->sub_first >= 0) {
        if (H.depth >= DEPTH) return;
        page *p = &H.pages[H.depth++];
        *p = (page){ s->sub_first, s->sub_n, -1, "" };
        copy_str(p->title, sizeof p->title, s->label);
        H.scroll = 0;
        if (H.kb) {   /* 键盘进入：高亮第一项（跳过返回行） */
            unsigned fl[POOL + 2];
            int n = row_count();
            menu_flags(fl, n);
            p->hl = ov_menu_move(fl, n, 0, 1);
        }
        return;
    }
    push_result(H.menu_tag, s->id, false);
    close_menu(false);
}

static void menu_keys(cui_ctx *ui) {
    unsigned fl[POOL + 2];
    int n = row_count();
    menu_flags(fl, n);
    page *p = cur_page();
    int hl = p->hl;
    if (cui_key_pressed(ui, CUI_KEY_DOWN)) { hl = ov_menu_move(fl, n, hl, 1); H.kb = true; }
    if (cui_key_pressed(ui, CUI_KEY_UP)) { hl = ov_menu_move(fl, n, hl, -1); H.kb = true; }
    if (cui_key_pressed(ui, CUI_KEY_HOME)) { hl = ov_menu_first(fl, n); H.kb = true; }
    if (cui_key_pressed(ui, CUI_KEY_END)) { hl = ov_menu_last(fl, n); H.kb = true; }
    p->hl = hl;
    if (hl != -1 && H.kb) menu_reveal(hl);
    if (cui_key_pressed(ui, CUI_KEY_LEFT) && H.depth > 1) { H.depth--; H.scroll = 0; return; }
    if (cui_key_pressed(ui, CUI_KEY_RIGHT) && hl >= 0) {
        unsigned f;
        slot *s = row_slot(hl, &f);
        if (s && (s->flags & OV_ITEM_SUBMENU)) { H.kb = true; menu_activate(hl); }
        return;
    }
    if ((cui_key_pressed(ui, CUI_KEY_ENTER) || cui_key_pressed(ui, CUI_KEY_SPACE)) && hl >= 0) { menu_activate(hl); return; }
    /* 菜单项快捷键（只匹配当前页） */
    int mods = cui_key_mods(ui) & (CUI_MOD_SHIFT | CUI_MOD_CTRL | CUI_MOD_ALT | CUI_MOD_SUPER);
    ov_shortcut sc[POOL + 2];
    for (int r = 0; r < n; r++) {
        unsigned f;
        slot *s = row_slot(r, &f);
        sc[r] = s ? (ov_shortcut){ s->key, s->mods } : (ov_shortcut){ 0, 0 };
    }
    for (int r = 0; r < n; r++) {
        if (sc[r].key <= 0 || !cui_key_pressed(ui, (cui_key)sc[r].key)) continue;
        int t = ov_menu_shortcut_target(fl, sc, n, sc[r].key, mods);
        if (t >= 0) { menu_activate(t); return; }
    }
}

/* ---------------- 确认框 ---------------- */

void overlay_dialog(int tag, const ov_dialog *d) {
    if (H.dialog) push_result(H.dialog_tag, OV_DISMISSED, false);
    H.dialog = true;
    H.dialog_tag = tag;
    copy_str(H.d_title, sizeof H.d_title, d->title);
    copy_str(H.d_body, sizeof H.d_body, d->body);
    copy_str(H.d_ok, sizeof H.d_ok, d->ok);
    copy_str(H.d_cancel, sizeof H.d_cancel, d->cancel);
    copy_str(H.d_check, sizeof H.d_check, d->check);
    copy_str(H.d_icon, sizeof H.d_icon, d->icon);
    H.d_danger = d->danger;
    H.d_persistent = d->persistent;
    H.d_no_cancel = d->no_cancel;
    H.d_checked = false;
    H.d_focus = d->danger && !d->no_cancel ? 0 : 1;   /* 危险操作默认焦点在“取消” */
    H.d_kb = false;
    H.fresh = true;
    H.redraw_settle = OV_SETTLE_FRAMES + 1;
}

static const char *d_ok_text(void) { return H.d_ok[0] ? H.d_ok : TR(groupConfirm); }
static const char *d_cancel_text(void) { return H.d_cancel[0] ? H.d_cancel : TR(meCancel); }

static void dialog_layout(cui_ctx *ui) {
    float w = MIN(D_W, H.view.x - 2 * OV_MARGIN);
    float tx = 24 + (H.d_icon[0] ? 52 : 0);
    para_t tp = para_layout(ui, H.d_title, F_SEMI, 17, 24, w - tx - 24, 0);
    H.d_head_h = MAX(H.d_icon[0] ? 40.0f : 0.0f, tp.h);
    H.d_body_h = H.d_body[0] ? para_layout(ui, H.d_body, F_REG, 15, 22, w - 48, 0).h : 0;
    float h = 20 + H.d_head_h + (H.d_body[0] ? 12 + H.d_body_h + 6 : 6) + (H.d_check[0] ? 46 : 0) + 10 + D_BTN_H + 14;
    float x = (H.view.x - w) * 0.5f, y = MAX(OV_MARGIN, (H.view.y - h) * 0.5f);
    H.d_rect = RECT(x, y, w, h);
    float by = y + h - 14 - D_BTN_H;
    float okw = text_w(ui, F_SEMI, 15, d_ok_text(), -1) + 32;
    H.d_ok_r = RECT(x + w - 14 - okw, by, okw, D_BTN_H);
    if (!H.d_no_cancel) {
        float cw = text_w(ui, F_SEMI, 15, d_cancel_text(), -1) + 32;
        H.d_cancel_r = RECT(H.d_ok_r.x - 6 - cw, by, cw, D_BTN_H);
    } else H.d_cancel_r = RECT(0, 0, 0, 0);
    H.d_check_r = H.d_check[0] ? RECT(x + 8, by - 10 - 4 - 38, w - 16, 38) : RECT(0, 0, 0, 0);
}

static void dialog_finish(int id) {
    push_result(H.dialog_tag, id, H.d_checked);
    H.dialog = false;
}

static void dialog_keys(cui_ctx *ui) {
    int n = H.d_no_cancel ? 1 : 2;
    if (H.tab_pressed || cui_key_pressed(ui, CUI_KEY_LEFT) || cui_key_pressed(ui, CUI_KEY_RIGHT)) {
        if (n == 2) H.d_focus = 1 - H.d_focus;
        H.d_kb = true;
    }
    if (cui_key_pressed(ui, CUI_KEY_ENTER)) { dialog_finish(n == 1 || H.d_focus == 1 ? OV_DLG_OK : OV_DLG_CANCEL); return; }
    if (cui_key_pressed(ui, CUI_KEY_SPACE)) {
        H.d_kb = true;
        dialog_finish(n == 1 || H.d_focus == 1 ? OV_DLG_OK : OV_DLG_CANCEL);
    }
}

/* ---------------- 关闭控制 ---------------- */

void overlay_close(void) {
    H.menu = false;
    H.dialog = false;
}

bool overlay_is_open(void) { return H.menu || H.dialog || (H.modal_any && H.modal_frame + 1 >= H.frame); }

/* ---------------- 提示 ---------------- */

void overlay_toast(const char *text, double seconds) {
    copy_str(H.toast, sizeof H.toast, text);
    H.toast_secs = seconds > 0 ? seconds : 1.8;
    H.toast_pending = true;
}

void overlay_tooltip(unsigned key, cui_rect anchor, const char *text) {
    if (!key || !text || !*text) return;
    H.tip_key = key;
    H.tip_anchor = anchor;
    copy_str(H.tip_text, sizeof H.tip_text, text);
}

/* ---------------- 绘制 ---------------- */

static void paint_menu(cui_ctx *ui) {
    ov_rect pr = H.place.r;
    cui_rect r = RECT(pr.x, pr.y, pr.w, pr.h);
    ui_pop_card(ui, r, M_RADIUS, ui_c(ui_tk()->bg_elevated));
    cui_push_clip(ui, r);
    page *p = cur_page();
    int hover = H.kb ? -1 : menu_row_at(H.mouse);
    float y = r.y + M_PAD_Y - H.scroll;
    int n = row_count();
    for (int i = 0; i < n; i++) {
        unsigned f;
        slot *s = row_slot(i, &f);
        float rh = row_h(f);
        if (f & OV_ITEM_SEPARATOR) {
            cui_draw_rect(ui, RECT(r.x, y + 5, r.w, 1), CUI_CORNERS(0), P.sep);
            y += rh;
            continue;
        }
        if (f & OV_ITEM_HEADER) {
            draw_line_ell(ui, F_REG, 12, r.x + M_PAD_X, y + 6, 18, P.text3, s ? s->label : "", r.w - 2 * M_PAD_X);
            y += rh;
            continue;
        }
        bool disabled = f & OV_ITEM_DISABLED;
        bool hl = !disabled && (H.kb ? p->hl == i : hover == i);
        if (hl) cui_draw_rect(ui, RECT(r.x + 6, y, r.w - 12, rh), CUI_CORNERS(8), P.bg_hover);
        cui_color tc = disabled ? P.text3 : (f & OV_ITEM_DANGER) ? P.danger : P.text;
        cui_color ic = disabled ? P.text3 : (f & OV_ITEM_DANGER) ? P.danger : P.icon;
        float x = r.x + M_PAD_X, right = r.x + r.w - M_PAD_X;
        const char *icon = s ? s->icon : "back";
        const char *label = s ? s->label : p->title;
        if (icon[0]) {
            icon_at(ui, icon, x, y + (rh - M_ICON) * 0.5f, M_ICON, ic);
            x += M_ICON + M_GAP;
        }
        if (s && (s->flags & OV_ITEM_CHECKED)) {
            icon_at(ui, "check", right - 18, y + (rh - 18) * 0.5f, 18, disabled ? P.text3 : P.accent);
            right -= 18 + M_GAP;
        } else if (s && (s->flags & OV_ITEM_SUBMENU)) {
            icon_at(ui, "next", right - 18, y + (rh - 18) * 0.5f, 18, P.text3);
            right -= 18 + M_GAP;
        }
        if (s && s->kbd[0]) {
            float kw = text_w(ui, F_REG, 12, s->kbd, -1);
            draw_str(ui, F_REG, 12, right - kw, y, rh, P.text3, s->kbd, -1);
            right -= kw + M_KBD_GAP;
        }
        draw_line_ell(ui, s ? F_REG : F_MED, 15, x, y + (rh - 20) * 0.5f, 20, tc, label, right - x);
        y += rh;
    }
    cui_pop_clip(ui);
}

static void paint_tbtn(cui_ctx *ui, cui_rect b, const char *t, bool danger, bool hovered, bool focus_ring) {
    cui_color fg = danger ? P.danger : P.accent;
    if (hovered) cui_draw_rect(ui, b, CUI_CORNERS(V4_R_SM), danger ? cui_alpha(P.danger, 0.10f) : P.accent_soft);
    if (focus_ring) cui_draw_rect_border(ui, b, CUI_CORNERS(V4_R_SM), CUI_RGBA(0x00000000), fg, 2);
    float tw = text_w(ui, F_SEMI, 15, t, -1);
    draw_str(ui, F_SEMI, 15, b.x + (b.w - tw) * 0.5f, b.y, b.h, fg, t, -1);
}

static void paint_dialog(cui_ctx *ui) {
    cui_draw_rect(ui, RECT(0, 0, H.view.x, H.view.y), CUI_CORNERS(0), ui_c(ui_tk()->overlay));
    cui_rect r = H.d_rect;
    ui_pop_card(ui, r, V4_R_MD, P.bg);
    float x = r.x + 24, y = r.y + 20;
    if (H.d_icon[0]) {
        cui_rect ir = RECT(x, y, 40, 40);
        cui_draw_rect(ui, ir, CUI_CORNERS(20), H.d_danger ? cui_alpha(P.danger, 0.12f) : P.accent_soft);
        icon_c(ui, H.d_icon, ir, 22, H.d_danger ? P.danger : P.accent);
        x += 52;
    }
    para_t tp = para_layout(ui, H.d_title, F_SEMI, 17, 24, r.x + r.w - 24 - x, 0);
    para_draw(ui, &tp, x, y + (H.d_head_h - tp.h) * 0.5f, P.text, P.text, false);
    y += H.d_head_h;
    if (H.d_body[0]) {
        para_t bp = para_layout(ui, H.d_body, F_REG, 15, 22, r.w - 48, 0);
        para_draw(ui, &bp, r.x + 24, y + 12, P.text2, P.link, false);
    }
    if (H.d_check[0]) {
        cui_rect c = H.d_check_r;
        if (in_rect(H.mouse, c)) cui_draw_rect(ui, c, CUI_CORNERS(V4_R_SM), P.bg_hover);
        ui_paint_round_check(ui, c.x + 8, c.y + 8, H.d_checked, false);
        draw_line_ell(ui, F_REG, 15, c.x + 8 + 22 + 12, c.y, c.h, P.text, H.d_check, c.w - 50);
    }
    paint_tbtn(ui, H.d_ok_r, d_ok_text(), H.d_danger, in_rect(H.mouse, H.d_ok_r), H.d_kb && H.d_focus == 1);
    if (!H.d_no_cancel) paint_tbtn(ui, H.d_cancel_r, d_cancel_text(), false, in_rect(H.mouse, H.d_cancel_r), H.d_kb && H.d_focus == 0);
}

static void paint_host(cui_ctx *ui, cui_rect rect, void *user) {
    (void)user;
    (void)rect;
    cui_wheel_region(ui, H.catch_id ^ 0x5745u, RECT(0, 0, H.view.x, H.view.y));
    if (H.dialog) paint_dialog(ui);
    if (H.menu) paint_menu(ui);
}

/* ---------------- 每帧 ---------------- */

static void handle_blocking_input(cui_ctx *ui, cui_canvas_result res) {
    bool pressed = cui_mouse_clicked(ui, CUI_MOUSE_LEFT) || cui_mouse_clicked(ui, CUI_MOUSE_RIGHT);
    bool fresh = H.fresh;
    H.fresh = false;
    cui_vec2 wheel = { 0, 0 };
    bool wheeled = cui_wheel_take(ui, H.catch_id ^ 0x5745u, &wheel);
    if (H.menu) {
        ov_rect pr = H.place.r;
        bool inside = in_rect(H.mouse, RECT(pr.x, pr.y, pr.w, pr.h));
        if (wheeled && inside && H.place.clipped) {
            H.scroll = MIN(MAX(H.scroll - wheel.y * 40, 0), MAX(0, H.content_h - pr.h));
            wheeled = false;
        }
        /* 菜单内滚轮（菜单没超高时）不关菜单 */
        ov_events ev = { .esc = !fresh && cui_key_pressed(ui, CUI_KEY_ESCAPE), .press_outside = pressed && !inside && !fresh,
                         .focus_lost = H.focus_lost, .scroll = wheeled && !inside };
        if (ov_should_close(OV_KIND_MENU, false, ev)) { close_menu(true); return; }
        /* 鼠标移动时高亮跟随鼠标 */
        if (H.mouse.x != H.last_mouse.x || H.mouse.y != H.last_mouse.y) {
            int row = menu_row_at(H.mouse);
            unsigned f = OV_ITEM_DISABLED;
            if (row >= 0) row_slot(row, &f);
            if (row >= 0 && ov_item_selectable(f)) { cur_page()->hl = row; H.kb = false; }
            else if (!H.kb) cur_page()->hl = -1;
        }
        if (res.clicked && inside && !fresh) {
            int row = menu_row_at(H.mouse);
            if (row >= 0) { H.kb = false; menu_activate(row); }
            return;
        }
        /* 打开当帧不处理按键：打开它的那次回车 / 空格 / 方向键还留在本帧（CUI 自带弹层同样在打开帧清掉） */
        if (!fresh) menu_keys(ui);
        return;   /* 菜单在最上层：确认框本帧不处理输入 */
    }
    if (H.dialog) {
        bool inside = in_rect(H.mouse, H.d_rect);
        ov_events ev = { .esc = !fresh && cui_key_pressed(ui, CUI_KEY_ESCAPE), .press_outside = pressed && !inside && !fresh,
                         .focus_lost = H.focus_lost, .scroll = wheeled };
        if (ov_should_close(OV_KIND_DIALOG, H.d_persistent, ev)) { dialog_finish(OV_DISMISSED); return; }
        if (res.clicked && !fresh) {
            if (in_rect(H.mouse, H.d_ok_r)) { dialog_finish(OV_DLG_OK); return; }
            if (!H.d_no_cancel && in_rect(H.mouse, H.d_cancel_r)) { dialog_finish(OV_DLG_CANCEL); return; }
            if (H.d_check[0] && in_rect(H.mouse, H.d_check_r)) H.d_checked = !H.d_checked;
        }
        if (!fresh) dialog_keys(ui);   /* 同上：打开它的回车不能当帧就“确认” */
    }
}

static void build_passive(cui_ctx *ui, double now) {
    /* 提示条：顶部 16 居中，9 16 内边距，黑 75%，13px 白字 */
    if (H.toast_until > now && H.toast[0]) {
        float w = MIN(text_w(ui, F_REG, 13, H.toast, -1) + 32, H.view.x - 32);
        cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_CENTER, .pad_top = 16) {
            cui_row(ui, .width = CUI_PX(w), .height = CUI_PX(34), .bg = CUI_RGBA(0x000000bf), .radius = 17, .pad_x = 16,
                    .align = CUI_ALIGN_CENTER) {
                cui_text_ex(ui, H.toast, &(cui_text_opts){ .font = F_REG, .size = 13, .color = CUI_RGB(0xffffff), .nowrap = true,
                                                          .line_height = 1.2f, .width = CUI_FILL });
            }
        }
    }
    /* 悬浮提示：--bg-elevated 卡片、--fs-sm、5 10 内边距，锚点下方（放不下翻到上方），居中对齐 */
    if (H.tip.shown && H.tip_text[0]) {
        float tw = MIN(text_w(ui, F_REG, 13, H.tip_text, -1), 320.0f);
        float w = tw + 20, h = 26;
        ov_rect a = { H.tip_anchor.x, H.tip_anchor.y, H.tip_anchor.w, H.tip_anchor.h };
        ov_place pl = ov_place_around(a, w, h, H.view.x, H.view.y, OV_GAP, OV_MARGIN, false, OV_ALIGN_CENTER);
        cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .pad_left = pl.r.x, .pad_top = pl.r.y) {
            cui_row(ui, .width = CUI_PX(pl.r.w), .height = CUI_PX(h), .bg = ui_c(ui_tk()->bg_elevated), .radius = 6, .pad_x = 10,
                    .align = CUI_ALIGN_CENTER, .elevation = CUI_ELEVATION_FLOATING, .border = 1, .border_color = P.sep) {
                cui_text_ex(ui, H.tip_text, &(cui_text_opts){ .font = F_REG, .size = 13, .color = P.text, .nowrap = true,
                                                             .line_height = 1.2f, .width = CUI_FILL });
            }
        }
    }
}

/* 重绘闸门用的状态签名：只含会改变菜单 / 对话框画面的量（鼠标位置经高亮体现，不直接放进去） */
static ov_sig sig_now(void) {
    ov_sig g = { 0 };
    g.kind = H.menu ? 1 : H.dialog ? 2 : 0;
    g.c = H.q_n;
    if (H.menu) {
        g.a = H.depth;
        g.b = H.depth > 0 ? cur_page()->hl : -1;
        g.x = H.scroll;
        g.flags = H.kb ? 1u : 0u;
    } else if (H.dialog) {
        g.b = H.d_focus;
        g.flags = (H.d_kb ? 1u : 0u) | (H.d_checked ? 2u : 0u);
    }
    return g;
}

void overlay_frame(cui_ctx *ui) {
    double now = cui_time(ui);
    H.frame = cui_frame_count(ui);
    H.last_mouse = H.mouse;
    H.mouse = cui_mouse_pos(ui);
    bool wf = cui_window_focused(ui);
    H.focus_lost = H.win_focused && !wf;
    H.win_focused = wf;
    bool tab = cui_key_down(ui, CUI_KEY_TAB);
    H.tab_pressed = tab && !H.tab_down;
    H.tab_down = tab;
    cui_vec2 view = cui_viewport_size(ui);
    bool resized = H.view.x != 0 && (view.x != H.view.x || view.y != H.view.y);
    H.view = view;
    if (resized && H.menu) close_menu(true);
    if (H.toast_pending) { H.toast_until = now + H.toast_secs; H.toast_pending = false; }
    if (H.toast_until > now) cui_request_wakeup(ui, (float)MAX(0.016, H.toast_until - now));

    /* 悬浮提示：有阻断浮层或失焦时不显示；按下鼠标、按 Esc 时收起 */
    unsigned tip_key = H.tip_key;
    H.tip_key = 0;
    /* CUI 1.5 没有公开的滚轮 / 任意按键查询：滚动与打字由“鼠标离开目标即不再调用 overlay_tooltip”间接收起 */
    ov_events tev = { .esc = cui_key_pressed(ui, CUI_KEY_ESCAPE),
                      .press_outside = cui_mouse_clicked(ui, CUI_MOUSE_LEFT) || cui_mouse_clicked(ui, CUI_MOUSE_RIGHT),
                      .focus_lost = !wf };
    /* 按下 / 按键收起后，同一目标在鼠标离开前不再显示 */
    if (tip_key && ov_should_close(OV_KIND_TOOLTIP, false, tev)) H.tip_suppress = tip_key;
    if (tip_key != H.tip_suppress) H.tip_suppress = 0;
    if (H.menu || H.dialog || (tip_key && tip_key == H.tip_suppress)) tip_key = 0;
    bool was = H.tip.shown;
    ov_tip_update(&H.tip, tip_key, now);
    if (tip_key && !H.tip.shown) cui_request_wakeup(ui, (float)OV_TIP_DELAY);
    if (was != H.tip.shown) CHATLY_REDRAW(ui, "overlay.tip");

    bool blocking = H.menu || H.dialog;
    bool passive = (H.toast_until > now && H.toast[0]) || H.tip.shown;
    if (!blocking && !passive) return;

    ov_sig sig_before = sig_now();
    if (H.menu) menu_layout(ui);
    if (H.dialog) dialog_layout(ui);
    cui__float_begin(ui, cui_make_id(ui, "ov.host"), Z_HOST, 0, OV_CUI_PLACE_FULL, 0);
    cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_FILL) {
        if (blocking) {
            /* 独占焦点范围：Tab 不会把焦点移到下层控件 */
            cui_push_focus_scope(ui, cui_make_id(ui, "ov.scope"), true);
            cui_canvas_result res = cui_canvas_ex(ui, "ov.catch", CUI_FILL, CUI_FILL, paint_host, NULL, 0,
                                                  &(cui_canvas_opts){ .focusable = true, .component_input = true });
            cui_pop_focus_scope(ui);
            H.catch_id = cui_last_id(ui);
            cui_request_component_focus(ui, H.catch_id);
            handle_blocking_input(ui, res);
            if (H.menu) menu_layout(ui);   /* 换页后尺寸变化：本帧绘制用新位置 */
            if (H.dialog) dialog_layout(ui);
        }
        build_passive(ui, now);
    }
    cui__float_end(ui);
    /* 阻断浮层静止时不再每帧重绘：可见状态变了（高亮、翻页、滚动、关闭、结果入队）或刚打开时再来一帧，其余等输入事件 */
    if (blocking) {
        ov_sig sig_after = sig_now();
        if (ov_redraw_gate(false, !ov_sig_equal(&sig_before, &sig_after), &H.redraw_settle)) CHATLY_REDRAW(ui, "overlay.blocking");
    }
}

/* ---------------- 自定义弹窗 ---------------- */

typedef struct { cui_rect card; } modal_paint;
static void paint_modal_scrim(cui_ctx *ui, cui_rect r, void *user) {
    modal_paint *m = user;
    cui_draw_rect(ui, r, CUI_CORNERS(0), ui_c(ui_tk()->overlay));
    if (m->card.w > 0) {
        const v4_shadow *s = &ui_tk()->shadow_pop;
        cui_draw_shadow(ui, m->card, CUI_CORNERS(V4_R_MD), s->blur, s->spread, V2(s->x, s->y), CUI_RGBA(s->color));
    }
}
typedef struct { bool hovered; const char *icon; } close_paint;
static void paint_modal_close(cui_ctx *ui, cui_rect r, void *user) {
    close_paint *c = user;
    if (c->hovered) cui_draw_circle(ui, V2(r.x + r.w / 2, r.y + r.h / 2), r.w / 2, P.bg_hover);
    icon_c(ui, c->icon ? c->icon : "close", r, 24, P.icon);
}

bool overlay_modal_begin(cui_ctx *ui, const char *id, const char *title, float width, bool *open, bool persistent) {
    return overlay_modal_begin_ex(ui, id, title, width, open, persistent, NULL);
}

bool overlay_modal_begin_ex(cui_ctx *ui, const char *id, const char *title, float width, bool *open, bool persistent, bool *back) {
    if (!open || !*open) return false;
    /* Esc 只给最上层：宿主菜单 / 确认框打开时由它们处理；有返回按钮时 Esc 先返回上一级（.modal-head.dp-hb） */
    if (!persistent && !H.menu && !H.dialog && cui_key_pressed(ui, CUI_KEY_ESCAPE)) {
        if (back) *back = true;
        else {
            *open = false;
            return false;
        }
    }
    bool opened = !(H.modal_any && H.modal_frame + 1 >= cui_frame_count(ui));   /* 上一帧没有弹窗：本帧刚打开 */
    H.modal_any = true;
    H.modal_frame = cui_frame_count(ui);
    cui__float_begin(ui, cui_make_id(ui, id), Z_MODAL, 0, OV_CUI_PLACE_FULL, 0);
    cui_push_id(ui, id);
    /* 独占焦点范围：Tab 只在弹窗内移动；打开时把焦点从下层控件移到遮罩上，下层输入框不再收字 */
    cui_push_focus_scope(ui, cui_make_id(ui, "scope"), true);
    cui_rect card = cui_get_rect(ui, cui_make_id(ui, "card"));   /* 上一帧的卡片位置 */
    cui_box_begin(ui, &(cui_box){ .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_FILL });
    modal_paint mp = { card };
    cui_canvas_result sr = cui_canvas_ex(ui, "scrim", CUI_FILL, CUI_FILL, paint_modal_scrim, &mp, sizeof mp,
                                         &(cui_canvas_opts){ .focusable = true, .component_input = true });
    if (opened) cui_request_component_focus(ui, cui_last_id(ui));
    if (sr.clicked && !persistent && card.w > 0 && !in_rect(cui_mouse_pos(ui), card)) *open = false;
    cui_column_begin(ui, &(cui_box){ .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER });
    float vh = cui_viewport_size(ui).y;
    cui_box_begin(ui, &(cui_box){ .id = "card", .width = CUI_PX(width), .max_height = vh * 0.92f, .bg = P.bg, .radius = V4_R_MD,
                                  .clip = true });
    /* 标题栏 56：左 20，右 8 放关闭按钮（.modal-head）；有返回按钮时左 8 放返回、与标题间距 4（.dp-hb） */
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(56), .pad_left = back ? 8 : 20, .pad_right = 8, .gap = back ? 4 : 0,
            .align = CUI_ALIGN_CENTER) {
        if (back) {
            cui_rect br = cui_get_rect(ui, cui_make_id(ui, "back"));
            close_paint bp = { br.w > 0 && in_rect(cui_mouse_pos(ui), br), "back" };
            cui_canvas_result bk = cui_canvas(ui, "back", CUI_PX(40), CUI_PX(40), paint_modal_close, &bp, sizeof bp);
            if (bk.clicked) *back = true;
        }
        cui_text_ex(ui, title ? title : "", &(cui_text_opts){ .font = F_SEMI, .size = 17, .color = P.text, .nowrap = true,
                                                             .line_height = 1.2f, .width = CUI_FILL });
        close_paint cp = { cui_get_rect(ui, cui_make_id(ui, "close")).w > 0 && in_rect(cui_mouse_pos(ui), cui_get_rect(ui, cui_make_id(ui, "close"))), "close" };
        cui_canvas_result cr = cui_canvas(ui, "close", CUI_PX(40), CUI_PX(40), paint_modal_close, &cp, sizeof cp);
        if (cr.clicked) *open = false;
    }
    return true;
}

void overlay_modal_end(cui_ctx *ui) {
    cui_box_end(ui);   /* 卡片 */
    cui_box_end(ui);   /* 居中列 */
    cui_box_end(ui);   /* 叠放层 */
    cui_pop_focus_scope(ui);
    cui_pop_id(ui);
    cui__float_end(ui);
}

ov_place overlay_debug_menu_place(void) {
    ov_place p = { { 0, 0, 0, 0 }, false, false, false };
    return H.menu ? H.place : p;
}
int overlay_debug_menu_highlight(void) { return H.menu ? cur_page()->hl : -2; }
int overlay_debug_menu_find(const char *label) {
    if (!H.menu || !label) return -1;
    const page *p = cur_page();
    for (int i = 0; i < p->n; i++)
        if (strcmp(H.pool[p->first + i].label, label) == 0) return i;
    return -1;
}
void overlay_debug_dialog_rects(cui_rect *card, cui_rect *ok, cui_rect *cancel, cui_rect *check) {
    *card = H.d_rect;
    *ok = H.d_ok_r;
    *cancel = H.d_cancel_r;
    *check = H.d_check_r;
}
bool overlay_debug_tooltip_shown(void) { return H.tip.shown; }
/* 正在显示（或本帧刚提交）的 toast 文字，没有为 NULL；ui 为 NULL 时只看是否刚提交 */
const char *overlay_debug_toast(cui_ctx *ui) {
    if (!H.toast[0]) return NULL;
    return H.toast_pending || (ui && H.toast_until > cui_time(ui)) ? H.toast : NULL;
}

/* ---------------- 整窗自定义层（022 T033 查看器、T034 表情面板） ---------------- */

bool overlay_layer_begin(cui_ctx *ui, const char *id) {
    bool opened = !(H.modal_any && H.modal_frame + 1 >= cui_frame_count(ui));
    H.modal_any = true;
    H.modal_frame = cui_frame_count(ui);
    cui__float_begin(ui, cui_make_id(ui, id), Z_MODAL, 0, OV_CUI_PLACE_FULL, 0);
    cui_push_id(ui, id);
    cui_push_focus_scope(ui, cui_make_id(ui, "scope"), true);
    cui_box_begin(ui, &(cui_box){ .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_FILL });
    return opened;
}

void overlay_layer_end(cui_ctx *ui) {
    cui_box_end(ui);
    cui_pop_focus_scope(ui);
    cui_pop_id(ui);
    cui__float_end(ui);
}

bool overlay_layer_esc(cui_ctx *ui) { return !H.menu && !H.dialog && cui_key_pressed(ui, CUI_KEY_ESCAPE); }
bool overlay_host_busy(void) { return H.menu || H.dialog; }
