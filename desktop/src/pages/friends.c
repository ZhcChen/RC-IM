/* 联系人（022 T040）：好友列表、搜索添加、好友申请、黑名单、用户资料（发消息 / 备注 / 拉黑 / 举报 / 删除好友）、
 * 我的二维码、举报。设计稿 ui-v4/desktop/pages.js：modal contacts / add-friend / requests / blocked / qr / confirm/report，
 * 用户资料取移动端 user/<id> 的内容放进同样的弹窗（桌面稿是会话资料侧栏，这里从联系人进入时不依赖会话）。
 * 入口：分组栏左上角“菜单”（联系人、好友申请（待处理数）、我的二维码、黑名单），菜单按钮带待处理角标。
 * 数据与命令全部经 bridge_friends.h；结果提示用 bridge_fr_notice（现有文案键）。只在界面线程使用。 */
#include "pages.h"
#include "bridge_account.h"
#include "bridge_friends.h"
#include "bridge_groups.h"
#include "i18n/i18n.h"
#include "theme/palette.h"
#include "theme/typography.h"
#include "ui/controls.h"
#include "ui/editor_view.h"
#include "ui/geom.h"
#include "ui/icon.h"
#include "ui/overlay.h"
#include "ui/text.h"
#include "ui/vlist.h"
#include "ui/widgets.h"
#include "platform/platform.h"
#include "platform/platform_common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { TAG_FR_MENU = 120, TAG_FR_CONFIRM = 121, TAG_FR_QRRESET = 122 };
enum { CF_DELETE = 1, CF_BLOCK, CF_UNBLOCK };

/* 当前弹窗（FR_SCR_*）与返回栈：子页压入来时的页，关闭（×、取消、删除后）弹回上一层，栈空即关闭 */
static int scr;
static int stk[8], nstk;
static char cq[128];                   /* 联系人搜索 */
/* 添加好友：关键字、验证消息。缓冲区比上限宽，超长时提示而不是输入框静默截住 */
static char card_text[BRIDGE_SEARCH_MAX * 2];   /* 当前搜索结果来自名片链接时的原文（重试用） */
static char akw[BRIDGE_SEARCH_MAX * 2], amsg[(BRIDGE_REQUEST_MSG_MAX + 48) * 4];
static int rtab;                       /* 申请页签：0 收到 1 发出 2 历史 */
static char pu_id[257], pu_name[160];  /* 资料页的用户（不是好友时名字取打开时的快照） */
static char pu_user[96], pu_nick[96], pu_sig[200];
static char pu_av_url[1024], pu_av_key[512];
static int pu_av;
static char remark_buf[160], remark_for[257];
static char cf_id[257], cf_name[160];  /* 确认框对应的用户 */
static int cf_kind;
/* 举报 */
static int rp_reason = -1;
static char rp_detail[(BRIDGE_REPORT_DETAIL_MAX + 100) * 4];
static char *rp_shots[BRIDGE_REPORT_SHOTS_MAX];
static int rp_nshots;
static bool rp_recent = true, rp_done, rp_tried;
static char rp_uid[257], rp_name[160];
static bool pu_can_msg;  /* 群成员入口且群权限允许私聊：非好友资料卡也显示“发消息” */
static bool pu_no_add;   /* 群成员入口（不满足加好友条件）：资料页不显示“加好友” */
static bool rp_room;   /* 举报的是群聊（rp_uid 放会话 ID） */
/* 发消息：请核心建 / 取私聊，等它出现在会话列表里再打开（最多 10 秒）。发起时记下所在弹窗与当前会话：
 * 关掉弹窗、换到别的弹窗或会话都作废这次等待（不再把用户当前的会话顶掉） */
static char wait_uid[257], wait_chat[257], open_room[257];
static int wait_scr;
static double wait_until;
/* QR 模块矩阵缓存（内容按需复制，长度不受固定缓冲区限制） */
static uint8_t qr_mods[CC_QR_MATRIX_MAX];
static int qr_n;
static char *qr_for;
static ui_vlist_state cl_vs;
static vlist cl_v;

static int (*pick_fn)(char ***out);
static void (*pick_free)(char **p, int n);
void page_friends_set_picker(int (*pick)(char ***out), void (*free_fn)(char **p, int n)) {
    pick_fn = pick;
    pick_free = free_fn;
}

/* ------------------------------------------------------------------ 调试矩形（无头场景） */
static struct { char name[300]; cui_rect r; } dbg[96];
static int ndbg;
static void dbg_put(const char *name, cui_rect r) {
    if (ndbg >= (int)(sizeof dbg / sizeof dbg[0])) return;
    bridge_copy_utf8(dbg[ndbg].name, sizeof dbg[0].name, name);
    dbg[ndbg++].r = r;
}
bool friends_debug_rect(const char *name, cui_rect *out) {
    for (int i = 0; i < ndbg; i++)
        if (!strcmp(dbg[i].name, name)) {
            if (out) *out = dbg[i].r;
            return true;
        }
    return false;
}

static void shots_clear(void) {
    for (int i = 0; i < rp_nshots; i++) free(rp_shots[i]);
    rp_nshots = 0;
}
static void report_reset(void) {
    shots_clear();
    rp_room = false;
    rp_reason = -1;
    rp_detail[0] = 0;
    rp_recent = true;
    rp_done = rp_tried = false;
}
static void wait_clear(void) { wait_uid[0] = wait_chat[0] = open_room[0] = 0; }
void page_friends_reset(void) {
    scr = FR_SCR_NONE;
    nstk = 0;
    cq[0] = akw[0] = amsg[0] = card_text[0] = 0;
    rtab = 0;
    pu_id[0] = remark_for[0] = cf_id[0] = 0;
    wait_clear();
    free(qr_for);
    qr_for = NULL;
    qr_n = 0;
    report_reset();
    memset(&cl_vs, 0, sizeof cl_vs);
    if (g_ui.b) bridge_user_search_clear(g_ui.b);
}
int page_friends_screen(void) { return scr; }

static int user_av(const vm_user *u);
/* 进入某页时的加载（前进与弹回都做） */
static void enter(int s) {
    if (s == FR_SCR_CONTACTS) bridge_friends_reload(g_ui.b);
    if (s == FR_SCR_CONTACTS || s == FR_SCR_REQUESTS) bridge_friend_requests_reload(g_ui.b);
    if (s == FR_SCR_BLOCKED || s == FR_SCR_PROFILE || s == FR_SCR_ADD) bridge_blocked_reload(g_ui.b);   /* 搜索结果标“已屏蔽” */
    if (s == FR_SCR_QR) bridge_my_qr_load(g_ui.b);
}
/* 前进到 s：back 为 FR_SCR_NONE 时从头开（清空返回栈），否则把 back（来时的页）压栈 */
static void go(int s, int back) {
    if (back == FR_SCR_NONE) nstk = 0;
    else if (nstk < (int)(sizeof stk / sizeof stk[0])) stk[nstk++] = back;
    scr = s;
    enter(s);
    if (s == FR_SCR_ADD) {
        akw[0] = amsg[0] = 0;
        bridge_user_search_clear(g_ui.b);
    }
}
/* 弹回上一层（栈空即关闭）；离开举报页时清掉填了一半的举报 */
static void pop(void) {
    if (scr == FR_SCR_REPORT) report_reset();
    scr = nstk ? stk[--nstk] : FR_SCR_NONE;
    if (scr != FR_SCR_NONE) enter(scr);
}
static void close_all(void) {
    if (scr == FR_SCR_REPORT) report_reset();
    scr = FR_SCR_NONE;
    nstk = 0;
}
void page_friends_open(int s) {
    if (!bridge_friends_supported(g_ui.b)) return;
    go(s, FR_SCR_NONE);
}
static void open_profile(const vm_user *u, int back) {
    bridge_copy_utf8(pu_id, sizeof pu_id, u->user_id);
    bridge_copy_utf8(pu_name, sizeof pu_name, u->display_name ? u->display_name : u->user_id);
    bridge_copy_utf8(pu_user, sizeof pu_user, u->username ? u->username : "");
    bridge_copy_utf8(pu_nick, sizeof pu_nick, u->nickname ? u->nickname : "");
    bridge_copy_utf8(pu_sig, sizeof pu_sig, u->signature ? u->signature : "");
    bridge_copy_utf8(pu_av_url, sizeof pu_av_url, u->avs.url ? u->avs.url : "");
    bridge_copy_utf8(pu_av_key, sizeof pu_av_key, u->avs.key ? u->avs.key : "");
    pu_av = user_av(u);
    remark_for[0] = 0;
    pu_no_add = false;
    pu_can_msg = false;
    go(FR_SCR_PROFILE, back);
}
/* 群成员资料：不要求是好友（是好友时同好友资料页）；can_add 为 false 时不显示“加好友”（群权限不允许） */
bool page_friends_open_member(const char *user_id, const char *name, const char *username, bool can_add, bool can_message) {
    if (!user_id || !user_id[0] || !bridge_friends_supported(g_ui.b)) return false;
    const vm_user *f = bridge_friend_find(g_ui.b, user_id);
    if (f) {
        open_profile(f, FR_SCR_NONE);
        return true;
    }
    vm_user u;
    memset(&u, 0, sizeof u);
    u.user_id = user_id;
    u.display_name = name && name[0] ? name : user_id;
    u.username = username && username[0] ? username : NULL;
    open_profile(&u, FR_SCR_NONE);
    pu_no_add = !can_add;
    pu_can_msg = can_message;
    return true;
}
bool page_friends_open_profile(const char *user_id) {
    const vm_user *u = bridge_friend_find(g_ui.b, user_id);
    if (!u) return false;
    open_profile(u, FR_SCR_NONE);
    return true;
}
static void confirm(int kind, const char *uid, const char *name);
static void report_reset(void);
/* 资料面板（私聊）入口：举报不要求是好友（是好友时先进资料页，关掉举报回资料页）；删除好友只对好友，资料页打开后弹二次确认 */
bool page_friends_profile_action(const char *user_id, const char *name, int act) {
    if (!user_id || !user_id[0] || !bridge_friends_supported(g_ui.b)) return false;
    bool friend = page_friends_open_profile(user_id);
    if (act == FR_ACT_DELETE) {
        if (!friend) return false;
        confirm(CF_DELETE, pu_id, pu_name);
        return true;
    }
    if (act == FR_ACT_REMARK) return friend;   /* 资料页里就有备注输入 */
    if (act != FR_ACT_REPORT) return false;
    report_reset();
    bridge_copy_utf8(rp_uid, sizeof rp_uid, user_id);
    bridge_copy_utf8(rp_name, sizeof rp_name, friend ? pu_name : name && name[0] ? name : user_id);
    go(FR_SCR_REPORT, friend ? FR_SCR_PROFILE : FR_SCR_NONE);
    return true;
}
/* 群资料面板入口：举报群聊（不依赖是不是好友，来源页为空，举报完成关闭） */
bool page_friends_report_room(const char *room_id, const char *name) {
    if (!room_id || !room_id[0] || !bridge_friends_supported(g_ui.b)) return false;
    report_reset();
    rp_room = true;
    bridge_copy_utf8(rp_uid, sizeof rp_uid, room_id);
    bridge_copy_utf8(rp_name, sizeof rp_name, name && name[0] ? name : room_id);
    go(FR_SCR_REPORT, FR_SCR_NONE);
    return true;
}
void page_friends_set_text(const char *contacts_q, const char *add_kw, const char *add_msg, const char *remark, const char *report_detail) {
    if (contacts_q) bridge_copy_utf8(cq, sizeof cq, contacts_q);
    if (add_kw) bridge_copy_utf8(akw, sizeof akw, add_kw);
    if (add_msg) bridge_copy_utf8(amsg, sizeof amsg, add_msg);
    if (remark) {
        bridge_copy_utf8(remark_buf, sizeof remark_buf, remark);
        bridge_copy_utf8(remark_for, sizeof remark_for, pu_id);
    }
    if (report_detail) bridge_copy_utf8(rp_detail, sizeof rp_detail, report_detail);
}
bool page_friends_waiting_chat(void) { return wait_uid[0] != 0; }
void page_friends_report_set(int reason, bool recent) {
    rp_reason = reason;
    rp_recent = recent;
}
int page_friends_report_shots(void) { return rp_nshots; }

/* ------------------------------------------------------------------ 行 */
typedef struct {
    char title[160], sub[200], tag[64], tag2[64];
    char av_name[160];
    int av;                 /* 0：画图标而不是头像 */
    vm_avsrc avs;           /* 头像图片来源（kind 0 为没有，画首字母） */
    const char *icon;
    int badge;
    bool accent_title, danger, sub_danger;
    cui_vec2 mouse;
    bool hovered;
} frow_data;
static void paint_frow(cui_ctx *ui, cui_rect r, void *user) {
    const frow_data *d = user;
    if (d->hovered) cui_draw_rect(ui, RECT(r.x + 8, r.y, r.w - 16, r.h), CUI_CORNERS(10), P.bg_hover);
    float x = r.x + 20;
    if (d->av) {
        draw_avatar_src(ui, x, r.y + 8, 40, d->av_name, d->av, false, false, P.bg, &d->avs);
    } else if (d->icon) {
        cui_color c = d->danger ? P.danger : P.accent;
        icon_c(ui, d->icon, RECT(x + 8, r.y + 16, 24, 24), 22, c);
    }
    x += 56;
    float right = r.x + r.w - 20;
    if (d->badge > 0) {
        char t[16];
        snprintf(t, sizeof t, "%d", d->badge);
        float bw = badge_w(ui, t);
        draw_badge(ui, right - bw, r.y + (r.h - 22) / 2, t, P.accent, CUI_RGB(0xffffff));
        right -= bw + 8;
    }
    if (d->tag[0] && d->tag2[0]) {
        float w1 = MIN(text_w(ui, F_REG, 12, d->tag, -1), 140.0f);
        float w2 = MIN(text_w(ui, F_REG, 11.5f, d->tag2, -1), 160.0f);
        float tw = MAX(w1, w2);
        draw_line_ell(ui, F_REG, 12, right - w1, r.y + 10, 17, P.text3, d->tag, w1);
        draw_line_ell(ui, F_REG, 11.5f, right - w2, r.y + 29, 17, P.text3, d->tag2, w2);
        right -= tw + 10;
    } else if (d->tag[0]) {
        float tw = MIN(text_w(ui, F_REG, 12, d->tag, -1), 140.0f);
        draw_line_ell(ui, F_REG, 12, right - tw, r.y + (r.h - 18) / 2, 18, P.text3, d->tag, tw);
        right -= tw + 8;
    } else if (d->tag2[0]) {
        float tw = MIN(text_w(ui, F_REG, 11.5f, d->tag2, -1), 160.0f);
        draw_line_ell(ui, F_REG, 11.5f, right - tw, r.y + (r.h - 18) / 2, 18, P.text3, d->tag2, tw);
        right -= tw + 8;
    }
    cui_color tc = d->danger ? P.danger : d->accent_title ? P.accent : P.text;
    if (d->sub[0]) {
        draw_line_ell(ui, F_SEMI, 15, x, r.y + 8, 20, tc, d->title, right - x);
        draw_line_ell(ui, F_REG, 13, x, r.y + 29, 18, d->sub_danger ? P.danger : P.text2, d->sub, right - x);
    } else draw_line_ell(ui, F_SEMI, 15, x, r.y + (r.h - 20) / 2, 20, tc, d->title, right - x);
}
/* 一行（宽 FILL、高 56）；返回是否点了 */
static bool frow(cui_ctx *ui, const char *id, frow_data *d) {
    frow_data *st = cui_state(ui, cui_make_id(ui, id), sizeof(frow_data));
    d->mouse = st->mouse;
    d->hovered = st->hovered;
    cui_canvas_result r = cui_canvas(ui, id, CUI_FILL, CUI_PX(56), paint_frow, d, sizeof *d);
    st->mouse = r.mouse;
    st->hovered = r.hovered;
    dbg_put(id, r.rect);
    return r.clicked;
}
static const vm_chat *chat_with(const char *user_id);
/* 头像颜色：有私聊时跟会话列表一致 */
static int user_av(const vm_user *u) {
    const vm_chat *c = chat_with(u->user_id);
    return c && c->av ? c->av : u->av ? u->av : 1;
}
static void user_row_data(frow_data *d, const vm_user *u) {
    memset(d, 0, sizeof *d);
    bridge_copy_utf8(d->title, sizeof d->title, u->display_name ? u->display_name : u->user_id);
    bridge_copy_utf8(d->av_name, sizeof d->av_name, d->title);   /* 头像首字用原名 */
    d->av = user_av(u);
    d->avs = u->avs;
    if (u->account_deleted) {   /* 名字加“（已注销）”后缀（同会话列表与移动端） */
        char t[sizeof d->title];
        TRF(t, v4NameAccountDeleted, UI_ARG_STR("name", d->av_name));
        bridge_copy_utf8(d->title, sizeof d->title, t);
        bridge_copy_utf8(d->sub, sizeof d->sub, peer_account_deleted_text());
        d->sub_danger = true;
    } else if (u->username) {
        d->sub[0] = '@';
        bridge_copy_utf8(d->sub + 1, sizeof d->sub - 1, u->username);
    }
}
/* 字数计数（右对齐，超出时危险色） */
static void counter(cui_ctx *ui, int n, int max) {
    char t[32];
    snprintf(t, sizeof t, "%d/%d", n, max);
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .justify = CUI_JUSTIFY_END) {
        cui_text_ex(ui, t, &(cui_text_opts){ .font = F_REG, .size = 12, .color = n > max ? P.danger : P.text3 });
    }
}
static void section(cui_ctx *ui, const char *t) {
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_top = 10, .pad_bottom = 4) {
        cui_text_ex(ui, t, &(cui_text_opts){ .font = F_SEMI, .size = 14, .color = P.accent, .width = CUI_FILL });
    }
}
static void hint(cui_ctx *ui, const char *t) {
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_top = 6, .pad_bottom = 6) {
        cui_text_ex(ui, t, &(cui_text_opts){ .font = F_REG, .size = 13, .color = P.text2, .width = CUI_FILL, .line_height = 1.45f });
    }
}
static bool btn(cui_ctx *ui, const char *id, const char *label, const char *icon, ui_btn_kind kind, bool disabled) {
    bool r = ui_button(ui, id, label, icon, kind, CUI_FIT, disabled);
    dbg_put(id, cui_last_rect(ui));
    return r;
}
/* 加载失败 / 加载中 / 空态占位（高 220） */
static bool state_box(cui_ctx *ui, const char *id, int state, const char *loading, const char *failed) {
    if (state == VM_LOAD_READY) return false;
    bool retry = false;
    cui_column(ui, .width = CUI_FILL, .pad_top = 28, .pad_bottom = 28, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER) {
        if (state == VM_LOAD_FAILED) {
            ui_empty(ui, id, "alert", failed, NULL);
            cui_gap(ui, 8);
            retry = btn(ui, "fr-retry", TR(contactsRetry), "dpRefresh", UI_BTN_TEXT, false);
        } else ui_loading(ui, id, loading, 28);
    }
    return retry;
}
static void toast_result(const bridge_fr_result *r) {
    char t[400];
    if (bridge_fr_notice(r, t, sizeof t)) overlay_toast(t, 0);
}

/* 私聊：已在会话列表里就直接打开；否则请核心建 / 取，结果到了再打开 */
static const vm_chat *chat_with(const char *user_id) {
    const vm_chat_list *l = bridge_chat_list(g_ui.b);
    for (int i = 0; user_id && i < l->count; i++)
        if (l->rows[i].type == VM_ROOM_PRIVATE && l->rows[i].peer_id && !strcmp(l->rows[i].peer_id, user_id)) return &l->rows[i];
    return NULL;
}
static const char *current_chat_id(void) {
    const vm_chat *c = bridge_current_chat(g_ui.b);
    return c && c->id ? c->id : "";
}
static void message_user(const char *user_id) {
    const vm_chat *c = chat_with(user_id);
    if (c) {
        page_open_chat(c->id);
        close_all();
        return;
    }
    if (!bridge_friend_chat(g_ui.b, user_id)) {
        overlay_toast(TR(contactsErrorUnexpected), 0);
        return;
    }
    wait_clear();
    bridge_copy_utf8(wait_uid, sizeof wait_uid, user_id);
    bridge_copy_utf8(wait_chat, sizeof wait_chat, current_chat_id());
    wait_scr = scr;
    wait_until = g_ui.now + 10;
}

void page_friends_message_user(const char *user_id) { message_user(user_id); }

/* ------------------------------------------------------------------ 联系人 */
typedef struct { const vm_user *const *items; } cl_paint_data;
static void paint_contact(cui_ctx *ui, int index, cui_rect r, bool hovered, void *user) {
    const cl_paint_data *d = user;
    frow_data fd;
    user_row_data(&fd, d->items[index]);
    fd.hovered = hovered;
    paint_frow(ui, r, &fd);
}
static void build_contacts(cui_ctx *ui) {
    const vm_friends *f = bridge_friends(g_ui.b);
    int pending = bridge_friend_requests_pending(g_ui.b);
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 6) {
        ui_input(ui, "fr-cq", cq, sizeof cq, &(ui_input_opts){ .placeholder = TR(v4ContactsSearchHint) });
        dbg_put("fr-cq", cui_last_rect(ui));
    }
    frow_data d;
    memset(&d, 0, sizeof d);
    d.accent_title = true;
    bridge_copy_utf8(d.title, sizeof d.title, TR(v4ContactsAddFriend));
    d.icon = "userPlus";
    if (frow(ui, "act:add", &d)) go(FR_SCR_ADD, FR_SCR_CONTACTS);
    bridge_copy_utf8(d.title, sizeof d.title, TR(v4ContactsRequests));
    d.icon = "users";
    d.badge = pending;
    if (frow(ui, "act:requests", &d)) go(FR_SCR_REQUESTS, FR_SCR_CONTACTS);
    d.badge = 0;
    bridge_copy_utf8(d.title, sizeof d.title, TR(v4SetMyQr));
    d.icon = "qr";
    if (frow(ui, "act:qr", &d)) go(FR_SCR_QR, FR_SCR_CONTACTS);
    bridge_copy_utf8(d.title, sizeof d.title, TR(v4ContactsBlocked));
    d.icon = "dpBan";
    if (frow(ui, "act:blocked", &d)) go(FR_SCR_BLOCKED, FR_SCR_CONTACTS);
    cui_box(ui, .width = CUI_FILL, .height = CUI_PX(8), .bg = P.bg2) {}
    if (f->state != VM_LOAD_READY) {
        if (state_box(ui, "fr-cl-state", f->state == VM_LOAD_NONE ? VM_LOAD_LOADING : f->state, TR(contactsLoading), TR(contactsLoadFailed)))
            bridge_friends_reload(g_ui.b);
        return;
    }
    const vm_user **rows = cui_frame_alloc(ui, sizeof(vm_user *) * (size_t)(f->count + 1));
    int n = 0;
    for (int i = 0; rows && i < f->count; i++)
        if (bridge_user_match(&f->items[i], cq)) rows[n++] = &f->items[i];
    int a, e;
    bridge_utf8_trim(cq, (int)strlen(cq), &a, &e);
    char head[96];
    if (e > a) TRF(head, v4ContactsSearchSection, UI_ARG_INT("count", n));
    else TRF(head, v4ContactsSection, UI_ARG_INT("count", f->count));
    if (f->count) section(ui, head);
    if (f->truncated) hint(ui, TR(v4GrpLinkFull));   /* 超过核心上限：缺专用文案，暂用“已达上限”（缺口已登记） */
    if (!f->count) {
        cui_column(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER) {
            ui_empty(ui, "fr-cl-empty", "dpBook", TR(contactsEmptyTitle), TR(v4ContactsEmptyBody));
        }
        return;
    }
    if (!n) {
        cui_column(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER) {
            ui_empty(ui, "fr-cl-nomatch", "search", TR(v4ContactsNoMatch), NULL);
        }
        return;
    }
    float *hs = cui_frame_alloc(ui, sizeof(float) * (size_t)n);
    if (!hs) return;
    for (int i = 0; i < n; i++) hs[i] = 56;
    vlist_set_heights(&cl_v, hs, n);
    static cl_paint_data pd;
    pd.items = rows;
    float h = MIN(56.0f * (float)n + 8, 232.0f);   /* 弹窗最高约 630：四个入口行之下留出列表 */
    int hit = ui_vlist(ui, "fr-cl", &cl_v, &cl_vs, CUI_FILL, CUI_PX(h), paint_contact, &pd, 112);
    cui_rect lr = cui_last_rect(ui);
    for (int i = cl_vs.first; i >= 0 && i <= cl_vs.last && i < n; i++) {
        char nm[300];
        snprintf(nm, sizeof nm, "row:%s", rows[i]->user_id);
        cui_rect rr = RECT(lr.x, lr.y + vlist_row_top(&cl_v, i) - cl_vs.scroll, lr.w, 56);
        if (rr.y >= lr.y && rr.y + rr.h <= lr.y + lr.h) dbg_put(nm, rr);   /* 只登记完整可见的行（场景按它点） */
    }
    if (hit >= 0 && hit < n) open_profile(rows[hit], FR_SCR_CONTACTS);
}

/* ------------------------------------------------------------------ 添加好友 */
static int outgoing_has(const char *uid) {
    const vm_freqs *r = bridge_friend_requests(g_ui.b);
    for (int i = 0; i < r->nout; i++)
        if (r->outgoing[i].user.user_id && !strcmp(r->outgoing[i].user.user_id, uid)) return 1;
    return 0;
}
static const vm_freq *incoming_from(const char *uid) {
    const vm_freqs *r = bridge_friend_requests(g_ui.b);
    for (int i = 0; i < r->nin; i++)
        if (r->incoming[i].user.user_id && !strcmp(r->incoming[i].user.user_id, uid)) return &r->incoming[i];
    return NULL;
}
static void build_add(cui_ctx *ui) {
    const vm_search *s = bridge_user_search_result(g_ui.b);
    bool submit = false;
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 8, .gap = 10, .align = CUI_ALIGN_END) {
        int f = ui_input(ui, "fr-akw", akw, sizeof akw, &(ui_input_opts){ .label = TR(v4ContactsUsernameLabel),
                                                                          .placeholder = TR(contactsAddSearchHint), .autofocus = true });
        dbg_put("fr-akw", cui_last_rect(ui));
        if (f & CUI_SUBMITTED) submit = true;
        int a, e;
        bridge_utf8_trim(akw, (int)strlen(akw), &a, &e);
        if (btn(ui, "fr-asearch", TR(contactsAddSearch), "search", UI_BTN_ACCENT, e <= a || s->state == VM_LOAD_LOADING)) submit = true;
    }
    if (submit) {
        int a, e;
        bridge_utf8_trim(akw, (int)strlen(akw), &a, &e);
        char tk[132];
        if (e - a <= BRIDGE_SEARCH_MAX && bridge_qr_token_parse(akw, tk, sizeof tk) && strchr(akw, ':')) {   /* 输入框里是名片链接：按名片查 */
            bridge_copy_utf8(card_text, sizeof card_text, akw);
            if (!bridge_user_search_card(g_ui.b, akw)) overlay_toast(TR(v4ContactsPasteCardInvalid), 0);
        } else if (e - a > BRIDGE_SEARCH_MAX) overlay_toast(TR(searchQueryTooLong), 0);   /* 过长：提示，不截断后去搜 */
        else {
            card_text[0] = 0;
            if (!bridge_user_search(g_ui.b, akw)) overlay_toast(TR(contactsAddSearchPrompt), 0);
        }
    }
    int mch = bridge_remark_chars(amsg);
    bool msg_over = mch > BRIDGE_REQUEST_MSG_MAX;
    char merr[128] = "";
    if (msg_over) TRF(merr, groupdirJoinMessageTooLong, UI_ARG_INT("max", BRIDGE_REQUEST_MSG_MAX));
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20) {
        ui_input(ui, "fr-amsg", amsg, sizeof amsg, &(ui_input_opts){ .placeholder = TR(contactsAddMessageHint), .error = msg_over ? merr : NULL });
        dbg_put("fr-amsg", cui_last_rect(ui));
    }
    counter(ui, mch, BRIDGE_REQUEST_MSG_MAX);
    cui_gap(ui, 4);
    if (s->state == VM_LOAD_NONE) {
        hint(ui, TR(contactsAddSearchPrompt));
        cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 16) {
            hint(ui, TR(v4SetQrHint));
            if (btn(ui, "fr-aqr", TR(v4SetMyQr), "qr", UI_BTN_TEXT, false)) go(FR_SCR_QR, FR_SCR_ADD);
        }
        cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 16) {
            if (btn(ui, "fr-apaste", TR(v4ContactsPasteCard), "link", UI_BTN_TEXT, false)) {
                ed_clipboard cb = ui_clipboard(ui);
                const char *txt = cb.get_text ? cb.get_text(cb.user) : NULL;
                if (txt && bridge_user_search_card(g_ui.b, txt)) {
                    bridge_copy_utf8(card_text, sizeof card_text, txt);
                    bridge_copy_utf8(akw, sizeof akw, txt);
                } else {
                    overlay_toast(TR(v4ContactsPasteCardInvalid), 0);
                }
            }
        }
        return;
    }
    if (s->state != VM_LOAD_READY) {
        if (state_box(ui, "fr-a-state", s->state, TR(searchLoading), TR(searchFailureUnknown))) {
            if (card_text[0]) bridge_user_search_card(g_ui.b, card_text);
            else bridge_user_search(g_ui.b, s->keyword);
        }
        return;
    }
    if (!s->count) {
        cui_column(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER) {
            ui_empty(ui, "fr-a-none", "search", TR(v4ContactsNotFound), TR(v4ContactsNotFoundBody));
        }
        return;
    }
    char head[96];
    TRF(head, v4ContactsSearchSection, UI_ARG_INT("count", s->count));
    section(ui, head);
    const char *self = bridge_self_id(g_ui.b);
    cui_scroll(ui, .id = "fr-a-scroll", .width = CUI_FILL, .height = CUI_PX(MIN(56.0f * (float)s->count + 8, 260.0f))) cui_column(ui, .width = CUI_FILL) {
        for (int i = 0; i < s->count; i++) {
            const vm_user *u = &s->items[i];
            cui_push_id(ui, u->user_id);
            char id[300];
            snprintf(id, sizeof id, "res:%s", u->user_id);
            frow_data d;
            user_row_data(&d, u);
            bool is_self = self && !strcmp(self, u->user_id);
            int blocked = bridge_user_blocked(g_ui.b, u->user_id);
            const vm_freq *in = incoming_from(u->user_id);
            bool busy = bridge_friend_busy(g_ui.b, u->user_id) || (in && bridge_friend_busy(g_ui.b, in->id));
            bool friend_ = s->is_friend[i] == 1 || bridge_friend_find(g_ui.b, u->user_id);
            if (is_self) bridge_copy_utf8(d.tag, sizeof d.tag, TR(contactsRelationSelf));
            else if (blocked == 1) bridge_copy_utf8(d.tag, sizeof d.tag, TR(contactsRelationBlocked));
            else if (friend_ && u->account_deleted) bridge_copy_utf8(d.tag, sizeof d.tag, TR(contactsRelationFriend));
            else if (!friend_ && !in && outgoing_has(u->user_id)) bridge_copy_utf8(d.tag, sizeof d.tag, TR(contactsRelationRequestSent));
            cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .pad_right = 16, .gap = 6) {
                if (frow(ui, id, &d) && !is_self) open_profile(u, FR_SCR_ADD);
                char bid[300];
                if (is_self || blocked == 1 || u->account_deleted) {
                } else if (friend_) {
                    snprintf(bid, sizeof bid, "msg:%s", u->user_id);
                    if (btn(ui, bid, TR(contactsSendMessage), "chats", UI_BTN_TEXT, busy)) message_user(u->user_id);
                } else if (in) {
                    snprintf(bid, sizeof bid, "acc:%s", u->user_id);
                    if (btn(ui, bid, TR(v4ContactsAccept), "check", UI_BTN_ACCENT, busy) && !bridge_friend_respond(g_ui.b, in->id, true, d.title))
                        overlay_toast(TR(contactsErrorUnexpected), 0);
                } else if (!outgoing_has(u->user_id)) {
                    snprintf(bid, sizeof bid, "add:%s", u->user_id);
                    if (btn(ui, bid, TR(contactsAddSend), "userPlus", UI_BTN_ACCENT, busy || msg_over) &&
                        !bridge_friend_request(g_ui.b, u->user_id, amsg, d.title))
                        overlay_toast(TR(contactsErrorUnexpected), 0);
                }
            }
            cui_pop_id(ui);
        }
    }
}

/* ------------------------------------------------------------------ 好友申请 */
static bool freq_local_tm(int64_t ms, struct tm *out) {
    if (ms <= 0) return false;
    time_t t = (time_t)(ms / 1000);
#if defined(_WIN32)
    return localtime_s(out, &t) == 0;
#else
    return localtime_r(&t, out) != NULL;
#endif
}
static int64_t freq_event_ms(const vm_freq *q) {
    return q->status == VM_FREQ_PENDING ? q->created_ms : (q->responded_ms > 0 ? q->responded_ms : q->created_ms);
}
static bool freq_is_same_day(const struct tm *a, const struct tm *b) {
    return a->tm_year == b->tm_year && a->tm_yday == b->tm_yday;
}
static bool freq_is_yesterday(const struct tm *t, const struct tm *now) {
    struct tm y = *now;
    y.tm_mday -= 1;
    y.tm_hour = 12;
    y.tm_min = y.tm_sec = 0;
    y.tm_isdst = -1;
    time_t yt = mktime(&y);
    struct tm yl;
    return yt != (time_t)-1 && freq_local_tm((int64_t)yt * 1000, &yl) && freq_is_same_day(t, &yl);
}
static bool freq_is_today_or_future(const struct tm *t, const struct tm *now) {
    return t->tm_year > now->tm_year || (t->tm_year == now->tm_year && t->tm_yday >= now->tm_yday);
}
static void freq_fmt_time(int64_t ms, int64_t now_ms, char *out, size_t cap) {
    if (!cap) return;
    out[0] = 0;
    struct tm t, now;
    if (!freq_local_tm(ms, &t)) return;
    if (!freq_local_tm(now_ms, &now)) {
        snprintf(out, cap, "%04d-%02d-%02d", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
        return;
    }
    char clock[16];
    snprintf(clock, sizeof clock, "%02d:%02d", t.tm_hour, t.tm_min);
    if (freq_is_today_or_future(&t, &now)) {
        ui_trf(out, cap, I18N_contactsRequestTimeToday, (const ui_arg[]){ UI_ARG_STR("time", clock) }, 1);
    } else if (freq_is_yesterday(&t, &now)) {
        ui_trf(out, cap, I18N_contactsRequestTimeYesterday, (const ui_arg[]){ UI_ARG_STR("time", clock) }, 1);
    } else if (t.tm_year == now.tm_year) {
        snprintf(out, cap, "%02d-%02d %s", t.tm_mon + 1, t.tm_mday, clock);
    } else {
        snprintf(out, cap, "%04d-%02d-%02d", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
    }
}
static void freq_fmt_day(const struct tm *t, const struct tm *now, char *out, size_t cap) {
    if (!cap) return;
    out[0] = 0;
    if (now && freq_is_today_or_future(t, now)) {
        bridge_copy_utf8(out, cap, TR(convToday));
    } else if (now && freq_is_yesterday(t, now)) {
        bridge_copy_utf8(out, cap, TR(convYesterday));
    } else if (now && t->tm_year == now->tm_year) {
        ui_trf(out, cap, I18N_contactsRequestDayDate,
               (const ui_arg[]){ UI_ARG_INT("month", t->tm_mon + 1), UI_ARG_INT("day", t->tm_mday) }, 2);
    } else {
        ui_trf(out, cap, I18N_contactsRequestDayDateYear,
               (const ui_arg[]){ UI_ARG_INT("year", t->tm_year + 1900), UI_ARG_INT("month", t->tm_mon + 1), UI_ARG_INT("day", t->tm_mday) }, 3);
    }
}
static void build_freq_row(cui_ctx *ui, const vm_freq *q, int tab, int64_t now_ms) {
    cui_push_id(ui, q->id);
    frow_data d;
    user_row_data(&d, &q->user);
    if (q->message) TRF(d.sub, contactsRequestMessage, UI_ARG_STR("message", q->message));
    if (tab == 0) {
        freq_fmt_time(q->created_ms, now_ms, d.tag2, sizeof d.tag2);
    } else if (tab == 1) {
        bridge_copy_utf8(d.tag, sizeof d.tag, TR(contactsStatusPending));
        freq_fmt_time(q->created_ms, now_ms, d.tag2, sizeof d.tag2);
    } else {
        const char *st = q->status == VM_FREQ_ACCEPTED ? TR(contactsStatusAccepted)
                       : q->status == VM_FREQ_DECLINED ? TR(contactsStatusDeclined)
                       : q->status == VM_FREQ_WITHDRAWN ? TR(contactsStatusWithdrawn)
                       : TR(contactsStatusPending);
        bridge_copy_utf8(d.tag, sizeof d.tag, st);
        freq_fmt_time(freq_event_ms(q), now_ms, d.tag2, sizeof d.tag2);
    }
    bool busy = bridge_friend_busy(g_ui.b, q->id);
    char id[300], bid[300];
    snprintf(id, sizeof id, "req:%s", q->id);
    cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .pad_right = 16, .gap = 6) {
        if (frow(ui, id, &d)) open_profile(&q->user, FR_SCR_REQUESTS);
        if (tab == 1) {
            if (bridge_friend_withdraw_enabled(g_ui.b)) {
                snprintf(bid, sizeof bid, "wd:%s", q->id);
                if (btn(ui, bid, TR(contactsWithdraw), NULL, UI_BTN_TEXT, busy) && !bridge_friend_withdraw(g_ui.b, q->id, d.title))
                    overlay_toast(TR(contactsErrorUnexpected), 0);
            }
        } else if (tab == 0) {
            snprintf(bid, sizeof bid, "rej:%s", q->id);
            if (btn(ui, bid, TR(contactsReject), NULL, UI_BTN_TEXT, busy) && !bridge_friend_respond(g_ui.b, q->id, false, d.title))
                overlay_toast(TR(contactsErrorUnexpected), 0);
            snprintf(bid, sizeof bid, "acc:%s", q->id);
            if (btn(ui, bid, TR(v4ContactsAccept), NULL, UI_BTN_ACCENT, busy) && !bridge_friend_respond(g_ui.b, q->id, true, d.title))
                overlay_toast(TR(contactsErrorUnexpected), 0);
        }
    }
    cui_pop_id(ui);
}
static void build_requests(cui_ctx *ui) {
    const vm_freqs *r = bridge_friend_requests(g_ui.b);
    int pending = bridge_friend_requests_pending(g_ui.b);
    char in_lab[64];
    if (pending > 0) TRF(in_lab, v4ContactsIncomingCount, UI_ARG_INT("count", pending));
    else bridge_copy_utf8(in_lab, sizeof in_lab, TR(contactsTabIncoming));
    const char *tabs[3] = { in_lab, TR(contactsTabOutgoing), TR(contactsTabHistory) };
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 8) {
        ui_segmented(ui, "fr-rtab", tabs, 3, &rtab, NULL, CUI_FILL);
        dbg_put("fr-rtab", cui_last_rect(ui));
    }
    if (r->state != VM_LOAD_READY) {
        if (state_box(ui, "fr-r-state", r->state == VM_LOAD_NONE ? VM_LOAD_LOADING : r->state, TR(contactsLoading), TR(contactsRequestsLoadFailed)))
            bridge_friend_requests_reload(g_ui.b);
        return;
    }
    if (r->truncated) hint(ui, TR(v4GrpLinkFull));   /* 某个方向超过核心上限（缺专用文案，同联系人） */
    int n = rtab == 0 ? r->nin : rtab == 1 ? r->nout : r->nhist;
    if (!n) {
        const char *empty_sub = rtab == 0 ? TR(v4ContactsRequestsEmptyIn) : rtab == 1 ? TR(v4ContactsRequestsEmptyOut) : TR(contactsRequestsEmptyHistory);
        cui_column(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER) {
            ui_empty(ui, "fr-r-empty", "users", TR(v4ContactsRequestsEmpty), empty_sub);
        }
        return;
    }
    int64_t now_ms = (int64_t)time(NULL) * 1000;
    const char *sid = rtab == 0 ? "fr-r-in" : rtab == 1 ? "fr-r-out" : "fr-r-hist";
    if (rtab != 2) {
        cui_scroll(ui, .id = sid, .width = CUI_FILL, .height = CUI_PX(MIN(56.0f * (float)n + 8, 300.0f))) cui_column(ui, .width = CUI_FILL) {
            for (int i = 0; i < n; i++) {
                const vm_freq *q = rtab == 0 ? &r->incoming[i] : &r->outgoing[i];
                build_freq_row(ui, q, rtab, now_ms);
            }
        }
        return;
    }
    /* 历史：按处理日期（本地时区，缺失回退申请时间）分组，组标题带当日通过人数（is_incoming && accepted && responded_ms > 0）。 */
    struct tm now_tm;
    bool has_now = freq_local_tm(now_ms, &now_tm);
    int ndays = 0;
    bool prev_valid = false;
    struct tm prev_tm;
    memset(&prev_tm, 0, sizeof prev_tm);
    for (int i = 0; i < n; i++) {
        struct tm dt;
        bool valid = freq_local_tm(freq_event_ms(&r->history[i]), &dt);
        if (valid && (!prev_valid || !freq_is_same_day(&prev_tm, &dt))) ndays++;
        prev_valid = valid;
        if (valid) prev_tm = dt;
    }
    float sh = MIN(56.0f * (float)n + 28.0f * (float)ndays + 8.0f, 340.0f);
    cui_scroll(ui, .id = sid, .width = CUI_FILL, .height = CUI_PX(sh)) cui_column(ui, .width = CUI_FILL) {
        int i = 0;
        while (i < n) {
            struct tm dt;
            bool valid = freq_local_tm(freq_event_ms(&r->history[i]), &dt);
            int end = i + 1;
            int accepted_in = 0;
            if (r->history[i].is_incoming && r->history[i].status == VM_FREQ_ACCEPTED && r->history[i].responded_ms > 0) accepted_in++;
            while (end < n) {
                struct tm next_tm;
                bool nv = freq_local_tm(freq_event_ms(&r->history[end]), &next_tm);
                if (nv != valid || (valid && !freq_is_same_day(&dt, &next_tm))) break;
                if (r->history[end].is_incoming && r->history[end].status == VM_FREQ_ACCEPTED && r->history[end].responded_ms > 0) accepted_in++;
                end++;
            }
            if (valid) {
                char dlab[64], cnt[64];
                freq_fmt_day(&dt, has_now ? &now_tm : NULL, dlab, sizeof dlab);
                cnt[0] = 0;
                if (accepted_in > 0) TRF(cnt, contactsRequestDayAccepted, UI_ARG_INT("count", accepted_in));
                cui_row(ui, .width = CUI_FILL, .height = CUI_PX(28), .pad_left = 20, .pad_right = 20, .pad_top = 8, .pad_bottom = 2, .align = CUI_ALIGN_CENTER) {
                    cui_text_ex(ui, dlab, &(cui_text_opts){ .font = F_SEMI, .size = 12.5f, .color = P.text2, .width = CUI_FILL });
                    if (cnt[0]) cui_text_ex(ui, cnt, &(cui_text_opts){ .font = F_REG, .size = 12, .color = P.text3 });
                }
            }
            for (int k = i; k < end; k++) build_freq_row(ui, &r->history[k], 2, now_ms);
            i = end;
        }
    }
}

/* ------------------------------------------------------------------ 黑名单 */
static void confirm(int kind, const char *uid, const char *name) {
    cf_kind = kind;
    bridge_copy_utf8(cf_id, sizeof cf_id, uid);
    bridge_copy_utf8(cf_name, sizeof cf_name, name);
    static char title[300];
    if (kind == CF_DELETE) {
        TRF(title, v4ContactsDeleteTitle, UI_ARG_STR("name", name));
        overlay_dialog(TAG_FR_CONFIRM, &(ov_dialog){ .title = title, .body = TR(v4ContactsDeleteBody), .ok = TR(contactsDeleteConfirm),
                                                      .icon = "dpUserMinus", .danger = true });
    } else if (kind == CF_BLOCK) {
        TRF(title, v4ContactsBlockTitle, UI_ARG_STR("name", name));
        overlay_dialog(TAG_FR_CONFIRM, &(ov_dialog){ .title = title, .body = TR(v4ContactsBlockBody), .ok = TR(v4ContactsBlock),
                                                      .icon = "dpBan", .danger = true });
    } else {
        TRF(title, v4ContactsUnblockTitle, UI_ARG_STR("name", name));
        overlay_dialog(TAG_FR_CONFIRM, &(ov_dialog){ .title = title, .body = TR(v4ContactsUnblockBody), .ok = TR(v4ContactsUnblockShort),
                                                      .icon = "dpBan" });
    }
}
static void build_blocked(cui_ctx *ui) {
    const vm_blocked *bl = bridge_blocked_users(g_ui.b);
    if (bl->state != VM_LOAD_READY) {
        if (state_box(ui, "fr-b-state", bl->state == VM_LOAD_NONE ? VM_LOAD_LOADING : bl->state, TR(contactsLoading), TR(contactsBlockedLoadFailed)))
            bridge_blocked_reload(g_ui.b);
        return;
    }
    if (!bl->count) {
        cui_column(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER) {
            ui_empty(ui, "fr-b-empty", "dpBan", TR(v4ContactsBlockedEmpty), TR(v4ContactsBlockedEmptyBody));
        }
        return;
    }
    hint(ui, TR(v4ContactsBlockedHint));
    char head[96];
    TRF(head, v4ContactsBlockedSection, UI_ARG_INT("count", bl->count));
    section(ui, head);
    if (bl->truncated) hint(ui, TR(v4GrpLinkFull));   /* 超过核心上限（缺口同联系人） */
    int64_t now_ms = (int64_t)time(NULL) * 1000;
    cui_scroll(ui, .id = "fr-b-scroll", .width = CUI_FILL, .height = CUI_PX(MIN(56.0f * (float)bl->count + 8, 260.0f))) cui_column(ui, .width = CUI_FILL) {
        for (int i = 0; i < bl->count; i++) {
            const vm_user *u = &bl->items[i];
            cui_push_id(ui, u->user_id);
            frow_data d;
            user_row_data(&d, u);
            if (bl->blocked_ms[i] > 0) {
                char day[48];
                bridge_day_label(bl->blocked_ms[i], now_ms, day, sizeof day);
                TRF(d.sub, v4ContactsBlockedAt, UI_ARG_STR("date", day));
            }
            char id[300], bid[300];
            snprintf(id, sizeof id, "blk:%s", u->user_id);
            snprintf(bid, sizeof bid, "unb:%s", u->user_id);
            cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .pad_right = 16) {
                frow(ui, id, &d);
                if (btn(ui, bid, TR(v4ContactsUnblockShort), NULL, UI_BTN_TEXT, bridge_friend_busy(g_ui.b, u->user_id)))
                    confirm(CF_UNBLOCK, u->user_id, d.title);
            }
            cui_pop_id(ui);
        }
    }
}

/* ------------------------------------------------------------------ 我的二维码 */
typedef struct { const uint8_t *mods; int n; const char *name; int av; vm_avsrc avs; } qr_paint;
#define QR_SIZE 220.0f
static void paint_qrcard(cui_ctx *ui, cui_rect r, void *user) {
    const qr_paint *d = user;
    float cx = r.x + r.w / 2;
    draw_avatar_src(ui, cx - 32, r.y, 64, d->name, d->av, false, false, P.bg, &d->avs);
    float tw = MIN(text_w(ui, F_SEMI, 17, d->name, -1), r.w - 40);
    draw_line_ell(ui, F_SEMI, 17, cx - tw / 2, r.y + 72, 24, P.text, d->name, r.w - 40);
    cui_rect b = RECT(cx - QR_SIZE / 2, r.y + 108, QR_SIZE, QR_SIZE);
    page_qrcode_draw_code(ui, b, d->mods, d->n);
    const char *h = TR(v4SetQrHint);
    float hw = MIN(text_w(ui, F_REG, 13, h, -1), r.w - 40);
    draw_line_ell(ui, F_REG, 13, cx - hw / 2, b.y + QR_SIZE + 14, 18, P.text2, h, r.w - 40);
}
static void build_qr(cui_ctx *ui) {
    const vm_my_qr *q = bridge_my_qr(g_ui.b);
    if (q->state != VM_LOAD_READY || !q->content) {
        if (state_box(ui, "fr-q-state", q->state == VM_LOAD_NONE ? VM_LOAD_LOADING : q->state, TR(qrCreating), TR(searchFailureUnknown)))
            bridge_my_qr_load(g_ui.b);
        return;
    }
    if (!qr_for || strcmp(qr_for, q->content) != 0) {
        size_t n = strlen(q->content);
        free(qr_for);
        qr_for = malloc(n + 1);
        if (qr_for) memcpy(qr_for, q->content, n + 1);
        if (!qr_for || cc_qr_matrix(q->content, qr_mods, sizeof qr_mods, &qr_n) != 0) qr_n = 0;   /* 编不进二维码（过长等） */
    }
    if (bridge_acct_supported(g_ui.b) && bridge_acct_me(g_ui.b)->state == VM_LOAD_NONE) bridge_acct_me_load(g_ui.b);
    static qr_paint pd;
    pd.mods = qr_mods;
    pd.n = qr_n;
    pd.name = bridge_self_name(g_ui.b);
    pd.av = bridge_user_av(bridge_self_id(g_ui.b));
    pd.avs = bridge_acct_me(g_ui.b)->avs;
    cui_column(ui, .width = CUI_FILL, .pad_top = 8, .pad_bottom = 8) {
        cui_canvas_result r = cui_canvas(ui, "fr-qrcard", CUI_FILL, CUI_PX(108 + QR_SIZE + 40), paint_qrcard, &pd, sizeof pd);
        dbg_put("fr-qrcard", r.rect);
    }
    if (!qr_n) {   /* 内容编不进二维码：明确提示（缺专用文案，同加载失败），链接仍可复制 */
        hint(ui, TR(searchFailureUnknown));
        dbg_put("fr-qr-bad", cui_last_rect(ui));
    }
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 4, .justify = CUI_JUSTIFY_CENTER) {
        if (btn(ui, "fr-qsave", TR(v4QrSaveImage), "download", UI_BTN_ACCENT, qr_n <= 0)) page_qrcode_save_image(q->content, "chatly-my-qr.png");
    }
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 16, .gap = 10, .justify = CUI_JUSTIFY_CENTER) {
        if (q->url && btn(ui, "fr-qcopy", TR(textEntityCopyLink), "link", UI_BTN_TEXT, false)) {
            ed_clipboard cb = ui_clipboard(ui);
            if (cb.set_text) cb.set_text(cb.user, q->url);
            overlay_toast(TR(v4GrpLinkCopied), 0);
        }
        if (btn(ui, "fr-qreset", TR(v4NotifResetConfirm), "dpRefresh", UI_BTN_TEXT, bridge_my_qr_busy(g_ui.b)))   /* 二次确认（缺专用文案，借邀请链接重置的说明） */
            overlay_dialog(TAG_FR_QRRESET, &(ov_dialog){ .title = TR(v4SetMyQr), .body = TR(v4GrpResetBody), .ok = TR(v4NotifResetConfirm),
                                                          .icon = "dpRefresh", .danger = true });
    }
}

/* ------------------------------------------------------------------ 用户资料 */
typedef struct { char name[160], line1[200], line2[200], line3[220], tag[64]; int av; vm_avsrc avs; } prof_paint;
static void paint_prof(cui_ctx *ui, cui_rect r, void *user) {
    const prof_paint *d = user;
    float cx = r.x + r.w / 2;
    draw_avatar_src(ui, cx - 40, r.y + 4, 80, d->name, d->av, false, false, P.bg, &d->avs);
    float y = r.y + 94;
    float tw = MIN(text_w(ui, F_SEMI, 19, d->name, -1), r.w - 40);
    draw_line_ell(ui, F_SEMI, 19, cx - tw / 2, y, 26, P.text, d->name, r.w - 40);
    y += 28;
    const char *lines[3] = { d->line1, d->line2, d->line3 };
    for (int i = 0; i < 3; i++) {
        if (!lines[i][0]) continue;
        float w = MIN(text_w(ui, F_REG, 13, lines[i], -1), r.w - 40);
        draw_line_ell(ui, F_REG, 13, cx - w / 2, y, 18, P.text2, lines[i], r.w - 40);
        y += 20;
    }
    if (d->tag[0]) {
        float w = text_w(ui, F_MED, 12, d->tag, -1) + 16;
        cui_draw_rect(ui, RECT(cx - w / 2, y + 4, w, 22), CUI_CORNERS(11), cui_alpha(P.danger, 0.12f));
        draw_str(ui, F_MED, 12, cx - w / 2 + 8, y + 4, 22, P.danger, d->tag, -1);
    }
}
static void build_profile(cui_ctx *ui) {
    const vm_user *f = bridge_friend_find(g_ui.b, pu_id);
    if (f) {   /* 好友：资料以好友列表为准（备注改了立即反映） */
        bridge_copy_utf8(pu_name, sizeof pu_name, f->display_name ? f->display_name : pu_id);
        bridge_copy_utf8(pu_user, sizeof pu_user, f->username ? f->username : "");
        bridge_copy_utf8(pu_nick, sizeof pu_nick, f->nickname ? f->nickname : "");
        bridge_copy_utf8(pu_sig, sizeof pu_sig, f->signature ? f->signature : "");
    }
    if (f && strcmp(remark_for, pu_id) != 0) {   /* 进入资料页时带出当前备注 */
        bridge_copy_utf8(remark_for, sizeof remark_for, pu_id);
        bridge_copy_utf8(remark_buf, sizeof remark_buf, f->remark ? f->remark : "");
    }
    int blocked = bridge_user_blocked(g_ui.b, pu_id);
    if (blocked < 0 && bridge_blocked_users(g_ui.b)->state == VM_LOAD_NONE) bridge_blocked_reload(g_ui.b);
    bool busy = bridge_friend_busy(g_ui.b, pu_id);
    static prof_paint pp;
    memset(&pp, 0, sizeof pp);
    bridge_copy_utf8(pp.name, sizeof pp.name, pu_name);
    pp.av = pu_av ? pu_av : 1;
    pp.avs = f && f->avs.kind ? f->avs : bridge_avsrc(CC_IMAGE_USER_AVATAR, pu_id, pu_av_key, pu_av_url);
    if (f && f->remark && pu_nick[0]) TRF(pp.line1, contactsDetailNickname, UI_ARG_STR("nickname", pu_nick));
    if (pu_user[0]) TRF(pp.line2, contactsDetailUsername, UI_ARG_STR("username", pu_user));
    if (pu_sig[0]) TRF(pp.line3, contactsDetailSignature, UI_ARG_STR("signature", pu_sig));
    if (blocked == 1) bridge_copy_utf8(pp.tag, sizeof pp.tag, TR(v4ContactsBlockedTag));
    else if (f && f->account_deleted) bridge_copy_utf8(pp.tag, sizeof pp.tag, peer_account_deleted_text());
    float ph = 94 + 28 + (pp.line1[0] ? 20 : 0) + (pp.line2[0] ? 20 : 0) + (pp.line3[0] ? 20 : 0) + (pp.tag[0] ? 30 : 0) + 8;
    cui_column(ui, .width = CUI_FILL, .pad_top = 4) {
        cui_canvas(ui, "fr-prof", CUI_FILL, CUI_PX(ph), paint_prof, &pp, sizeof pp);
    }
    if (f) {
        cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 10, .justify = CUI_JUSTIFY_CENTER) {
            if (btn(ui, "fr-pmsg", TR(contactsSendMessage), "chats", UI_BTN_PRIMARY, busy || f->account_deleted)) message_user(pu_id);
        }
        /* 备注：去首尾空白后最多 24 个字符；超出时提示、不提交（不静默截断） */
        int nch = bridge_remark_chars(remark_buf);
        char note[128], err[128] = "";
        TRF(note, v4ContactsRemarkNote, UI_ARG_INT("count", BRIDGE_REMARK_MAX));
        if (nch > BRIDGE_REMARK_MAX) TRF(err, contactsRemarkHint, UI_ARG_INT("count", BRIDGE_REMARK_MAX));
        bool same = !strcmp(remark_buf, f->remark ? f->remark : "");
        bool save = false;
        cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .gap = 10, .align = CUI_ALIGN_END) {
            int fl = ui_input(ui, "fr-remark", remark_buf, sizeof remark_buf,
                              &(ui_input_opts){ .label = TR(v4ContactsRemarkShort), .placeholder = TR(v4ContactsRemarkPlaceholder),
                                                .error = err[0] ? err : NULL });
            dbg_put("fr-remark", cui_last_rect(ui));
            if ((fl & CUI_SUBMITTED) && !same && !err[0] && !busy) save = true;   /* 回车同按钮：在途时不再提交 */
            if (btn(ui, "fr-rsave", TR(contactsRemarkSave), NULL, UI_BTN_ACCENT, same || err[0] || busy)) save = true;
        }
        hint(ui, note);
        if (save && !bridge_friend_remark(g_ui.b, pu_id, remark_buf, pu_name)) overlay_toast(TR(contactsErrorUnexpected), 0);
    } else if (blocked != 1) {
        if (bridge_profile_show_message(false, pu_can_msg)) {
            cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 10, .justify = CUI_JUSTIFY_CENTER) {
                if (btn(ui, "fr-pmsg", TR(contactsSendMessage), "chats", UI_BTN_PRIMARY, busy)) message_user(pu_id);
            }
        }
        const vm_freq *in = incoming_from(pu_id);
        cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 10, .justify = CUI_JUSTIFY_CENTER) {
            if (in) {
                if (btn(ui, "fr-pacc", TR(v4ContactsAccept), "check", UI_BTN_PRIMARY, bridge_friend_busy(g_ui.b, in->id)) &&
                    !bridge_friend_respond(g_ui.b, in->id, true, pu_name))
                    overlay_toast(TR(contactsErrorUnexpected), 0);
            } else if (outgoing_has(pu_id)) {
                btn(ui, "fr-psent", TR(v4ContactsSentWaiting), "clock", UI_BTN_SOFT, true);
            } else if (pu_no_add) {
                /* 群权限不允许加好友：不给按钮 */
            } else if (btn(ui, "fr-padd", TR(v4ContactsAddFriend), "userPlus", UI_BTN_PRIMARY, busy || bridge_remark_chars(amsg) > BRIDGE_REQUEST_MSG_MAX) &&
                       !bridge_friend_request(g_ui.b, pu_id, amsg, pu_name))
                overlay_toast(TR(contactsErrorUnexpected), 0);
        }
    }
    cui_box(ui, .width = CUI_FILL, .height = CUI_PX(8), .bg = P.bg2) {}
    frow_data d;
    memset(&d, 0, sizeof d);
    d.danger = true;
    if (blocked < 0) {   /* 黑名单还没加载：不按“未拉黑”显示；失败时可重试 */
        bool failed = bridge_blocked_users(g_ui.b)->state == VM_LOAD_FAILED;
        bridge_copy_utf8(d.title, sizeof d.title, failed ? TR(contactsBlockedLoadFailed) : TR(contactsLoading));
        d.icon = failed ? "dpRefresh" : "dpBan";
        d.danger = false;
        d.accent_title = failed;
        if (frow(ui, "act:blk-state", &d) && failed) bridge_blocked_reload(g_ui.b);
        d.accent_title = false;
    } else if (blocked == 1) {
        bridge_copy_utf8(d.title, sizeof d.title, TR(v4ContactsUnblock));
        d.icon = "dpBan";
        d.danger = false;
        d.accent_title = true;
        if (frow(ui, "act:unblock", &d) && !busy) confirm(CF_UNBLOCK, pu_id, pu_name);
    } else {
        bridge_copy_utf8(d.title, sizeof d.title, TR(v4ContactsBlock));
        d.icon = "dpBan";
        if (frow(ui, "act:block", &d) && !busy) confirm(CF_BLOCK, pu_id, pu_name);
    }
    d.danger = true;
    d.accent_title = false;
    bridge_copy_utf8(d.title, sizeof d.title, TR(v4ContactsReport));
    d.icon = "dpFlag";
    if (frow(ui, "act:report", &d)) {
        report_reset();
        bridge_copy_utf8(rp_uid, sizeof rp_uid, pu_id);
        bridge_copy_utf8(rp_name, sizeof rp_name, pu_name);
        go(FR_SCR_REPORT, FR_SCR_PROFILE);
    }
    if (f) {
        bridge_copy_utf8(d.title, sizeof d.title, TR(contactsDeleteFriend));
        d.icon = "dpUserMinus";
        if (frow(ui, "act:delete", &d) && !busy) confirm(CF_DELETE, pu_id, pu_name);
    }
    cui_gap(ui, 8);
}

/* ------------------------------------------------------------------ 举报 */
static const char *const RP_CODES[] = { "harassment", "fraud", "inappropriate_content", "other" };   /* spam / illegal 缺文案键 */
/* 举报截图选择：对话框只列图片（同核心收的扩展名）；选回来的逐张核对，不能用的不加入，并指明第几张、因为什么
 * （不是图片、读不了、超过 10 MB）；超出张数上限另提示。都不静默丢 */
static int (*shot_kind_fn)(const char *path, int64_t *size);
void page_friends_set_shot_kind(int (*fn)(const char *path, int64_t *size)) { shot_kind_fn = fn; }
static void pick_shots(void) {
    char **p = NULL;
    int n;
    if (pick_fn) n = pick_fn(&p);
    else n = plat_file_open_multi(NULL, &(plat_file_dialog){ .filter_name = TR(searchTypeImage),
                                                            .filter = "jpg;jpeg;png;gif;webp;heic;heif;bmp;tif;tiff;svg" }, &p);
    if (n < 0) { overlay_toast(TR(reportPickerOpenFailed), 0); return; }
    int (*kind)(const char *, int64_t *) = shot_kind_fn ? shot_kind_fn : pick_fn ? NULL : page_chat_file_ops()->file_kind;
    int over = 0, bad = 0;
    char why[400] = "";
    for (int i = 0; i < n; i++) {
        if (!p[i]) continue;
        const char *reason = NULL;
        char lim[96];
        int64_t sz = 0;
        if (!bridge_report_shot_ok(p[i])) reason = TR(mediaFailureMimeNotAllowed);
        else if (kind && kind(p[i], &sz) != PLAT_FILE_REGULAR) reason = TR(mediaFailureFileUnreadable);
        else if (kind && sz > BRIDGE_REPORT_SHOT_MAX_BYTES) {
            TRF(lim, mediaFailureTooLargeLimit, UI_ARG_STR("limit", "10 MB"));
            reason = lim;
        }
        if (reason) {
            if (!bad++) {   /* 第一张不能用的：#序号（本次选择里的第几张） 文件名：原因 */
                const char *base = p[i];
                for (const char *s = p[i]; *s; s++)
                    if (*s == '/' || *s == '\\') base = s + 1;
                char nm[160];
                bridge_copy_utf8(nm, sizeof nm, base);
                snprintf(why, sizeof why, "#%d %s: %s", i + 1, nm, reason);
            }
            continue;
        }
        if (rp_nshots >= BRIDGE_REPORT_SHOTS_MAX) { over++; continue; }
        size_t k = strlen(p[i]);
        char *s = malloc(k + 1);
        if (!s) continue;
        memcpy(s, p[i], k + 1);
        rp_shots[rp_nshots++] = s;
    }
    if (pick_fn) { if (pick_free) pick_free(p, n); }
    else plat_paths_free(p, n);
    if (bad) {
        char t[460];
        if (bad > 1) snprintf(t, sizeof t, "%s (+%d)", why, bad - 1);
        else bridge_copy_utf8(t, sizeof t, why);
        if (over) {
            size_t l = strlen(t);
            snprintf(t + l, sizeof t - l, " · %s", TR(reportScreenshotLimit));
        }
        overlay_toast(t, 0);
    } else if (over) overlay_toast(TR(reportScreenshotLimit), 0);   /* 超出上限：不静默丢弃，提示“最多 4 张” */
}
static void build_report(cui_ctx *ui) {
    if (rp_done) {
        cui_column(ui, .width = CUI_FILL, .pad_top = 24, .pad_bottom = 24, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER) {   /* 不定高：固定 240 时“完成”按钮被裁掉（复核修复轮变异发现） */
            ui_empty(ui, "fr-rp-done", "dpCheckCircle", TR(reportSubmitted), TR(reportSuccessDescription));
            cui_gap(ui, 10);
            if (btn(ui, "fr-rp-ok", TR(v4ReportDone), NULL, UI_BTN_PRIMARY, false)) pop();   /* 回到发起举报的地方 */
        }
        return;
    }
    char tgt[220];
    TRF(tgt, reportTarget, UI_ARG_STR("name", rp_name));
    hint(ui, tgt);
    hint(ui, TR(v4ReportIntro));
    const char *labels[4] = { TR(reportReasonHarassment), TR(reportReasonFraud), TR(reportReasonInappropriate), TR(reportReasonOther) };
    cui_column(ui, .width = CUI_FILL, .pad_left = 12, .pad_right = 12) {
        int idx = rp_reason < 0 ? -1 : rp_reason;
        ui_radio_group(ui, "fr-rp-reason", labels, 4, &idx, NULL);
        rp_reason = idx;
        dbg_put("fr-rp-reason", cui_last_rect(ui));
    }
    int a, e;
    bridge_utf8_trim(rp_detail, (int)strlen(rp_detail), &a, &e);
    int dch = bridge_remark_chars(rp_detail);
    bool too_long = dch > BRIDGE_REPORT_DETAIL_MAX;
    bool invalid = rp_tried && (e <= a || (!rp_nshots && !rp_recent));
    char derr[128] = "";
    if (too_long) TRF(derr, groupdirJoinMessageTooLong, UI_ARG_INT("max", BRIDGE_REPORT_DETAIL_MAX));   /* 缺举报专用文案 */
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_top = 6) {
        ui_input(ui, "fr-rp-detail", rp_detail, sizeof rp_detail,
                 &(ui_input_opts){ .label = TR(reportDetail), .placeholder = TR(reportDetailHint),
                                   .error = too_long ? derr : invalid ? TR(reportInvalid) : NULL });
        dbg_put("fr-rp-detail", cui_last_rect(ui));
    }
    counter(ui, dch, BRIDGE_REPORT_DETAIL_MAX);
    char sh[96];
    snprintf(sh, sizeof sh, "%s · %d/%d", TR(reportScreenshots), rp_nshots, BRIDGE_REPORT_SHOTS_MAX);
    section(ui, sh);
    int rm_at = -1;
    if (rp_nshots) cui_scroll(ui, .id = "fr-rp-shots", .width = CUI_FILL, .height = CUI_PX(MIN(56.0f * (float)rp_nshots, 168.0f))) cui_column(ui, .width = CUI_FILL) {
    for (int i = 0; i < rp_nshots; i++) {
        const char *base = rp_shots[i];
        for (const char *s = rp_shots[i]; *s; s++)
            if (*s == '/' || *s == '\\') base = s + 1;
        frow_data d;
        memset(&d, 0, sizeof d);
        bridge_copy_utf8(d.title, sizeof d.title, base);
        d.icon = "image";
        char id[32], bid[32];
        snprintf(id, sizeof id, "shot%d", i);
        snprintf(bid, sizeof bid, "shotrm%d", i);
        bool rm = false;
        cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .pad_right = 16) {
            frow(ui, id, &d);
            rm = ui_icon_button(ui, bid, "trash", TR(reportRemoveScreenshot), false);
            dbg_put(bid, cui_last_rect(ui));
        }
        if (rm) rm_at = i;
    }
    }
    if (rm_at >= 0) {
        free(rp_shots[rm_at]);
        memmove(&rp_shots[rm_at], &rp_shots[rm_at + 1], sizeof rp_shots[0] * (size_t)(rp_nshots - rm_at - 1));
        rp_nshots--;
    }
    bool busy = bridge_report_busy(g_ui.b);
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20) {
        if (btn(ui, "fr-rp-add", TR(reportAddScreenshot), "image", UI_BTN_TEXT, rp_nshots >= BRIDGE_REPORT_SHOTS_MAX || busy)) pick_shots();
    }
    cui_row(ui, .width = CUI_FILL, .pad_left = 12, .pad_right = 12) {
        ui_checkbox(ui, "fr-rp-recent", TR(contactsTabHistory), &rp_recent, busy);   /* “附带最近消息”缺文案键，暂用“历史” */
        dbg_put("fr-rp-recent", cui_last_rect(ui));
    }
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_top = 8, .pad_bottom = 16, .gap = 10, .justify = CUI_JUSTIFY_END) {
        if (btn(ui, "fr-rp-cancel", TR(contactsCancel), NULL, UI_BTN_TEXT, false)) pop();
        if (btn(ui, "fr-rp-submit", busy ? TR(reportSubmitting) : TR(reportSubmit), NULL, UI_BTN_DANGER, busy || rp_reason < 0 || too_long)) {
            rp_tried = true;
            bridge_utf8_trim(rp_detail, (int)strlen(rp_detail), &a, &e);
            if (rp_reason >= 0 && e > a && !too_long && (rp_nshots || rp_recent)) {
                const vm_chat *c = rp_room ? NULL : chat_with(rp_uid);
                bool ok = rp_room ? bridge_report_room(g_ui.b, rp_uid, RP_CODES[rp_reason], rp_detail, (const char *const *)rp_shots,
                                                       rp_nshots, rp_recent, rp_name)
                                  : bridge_report_user(g_ui.b, rp_uid, c ? c->id : NULL, RP_CODES[rp_reason], rp_detail,
                                                       (const char *const *)rp_shots, rp_nshots, rp_recent, rp_name);
                if (!ok) overlay_toast(TR(reportSubmitFailed), 0);
            }
        }
    }
}

/* ------------------------------------------------------------------ 入口菜单与结果 */
enum { FM_CONTACTS = 1, FM_REQUESTS, FM_QR, FM_BLOCKED, FM_GROUPS, FM_GROUP_CREATE };
void page_friends_menu(cui_rect anchor) {
    if (!bridge_friends_supported(g_ui.b)) {
        ui_toast("菜单（演示）");
        return;
    }
    static ov_item it[6];
    static char cnt[16], gcnt[16];
    int pending = bridge_friend_requests_pending(g_ui.b), gpending = bridge_group_invitations_pending(g_ui.b);
    snprintf(cnt, sizeof cnt, "%d", pending);
    snprintf(gcnt, sizeof gcnt, "%d", gpending);
    it[0] = (ov_item){ .label = TR(contactsTitle), .icon = "dpBook", .id = FM_CONTACTS };
    it[1] = (ov_item){ .label = TR(v4ContactsRequests), .icon = "users", .id = FM_REQUESTS, .kbd = pending > 0 ? cnt : NULL };
    it[2] = (ov_item){ .label = TR(v4SetMyQr), .icon = "qr", .id = FM_QR };
    it[3] = (ov_item){ .label = TR(v4ContactsBlocked), .icon = "dpBan", .id = FM_BLOCKED };
    int n = 4;
    if (bridge_groups_supported(g_ui.b)) {   /* 群聊目录与发起群聊（022 T041，groups.c） */
        it[n++] = (ov_item){ .label = TR(groupdirTitle), .icon = "users", .id = FM_GROUPS, .kbd = gpending > 0 ? gcnt : NULL };
        it[n++] = (ov_item){ .label = TR(groupCreateTitle), .icon = "userPlus", .id = FM_GROUP_CREATE };
    }
    overlay_menu_around(TAG_FR_MENU, it, n, anchor, false, OV_ALIGN_START, 220);
}

static void take_results(void) {
    ov_result res;
    while (overlay_take_tag(TAG_FR_MENU, &res)) {
        if (res.id == FM_CONTACTS) go(FR_SCR_CONTACTS, FR_SCR_NONE);
        else if (res.id == FM_REQUESTS) go(FR_SCR_REQUESTS, FR_SCR_NONE);
        else if (res.id == FM_QR) go(FR_SCR_QR, FR_SCR_NONE);
        else if (res.id == FM_BLOCKED) go(FR_SCR_BLOCKED, FR_SCR_NONE);
        else if (res.id == FM_GROUPS) page_groups_open(GR_SCR_DIR);
        else if (res.id == FM_GROUP_CREATE) page_groups_open(GR_SCR_CREATE);
    }
    while (overlay_take_tag(TAG_FR_QRRESET, &res))
        if (res.id == OV_DLG_OK && !bridge_my_qr_reset(g_ui.b)) overlay_toast(TR(contactsErrorUnexpected), 0);
    while (overlay_take_tag(TAG_FR_CONFIRM, &res)) {
        if (res.id != OV_DLG_OK || !cf_id[0]) continue;
        bool ok = cf_kind == CF_DELETE ? bridge_friend_delete(g_ui.b, cf_id, cf_name)
                : bridge_user_block(g_ui.b, cf_id, cf_kind == CF_BLOCK, cf_name);
        if (!ok) overlay_toast(TR(contactsErrorUnexpected), 0);
    }
    /* 等私聊期间关了弹窗、换了弹窗或会话：作废这次等待（结果到了也不再打开） */
    if (wait_uid[0] && (scr != wait_scr || strcmp(wait_chat, current_chat_id()) != 0)) wait_clear();
    bridge_fr_result r;
    while (bridge_friends_take_result(g_ui.b, &r)) {
        if (r.op == BFR_OP_CHAT) {
            if (!wait_uid[0] || strcmp(r.key, wait_uid) != 0) continue;   /* 已作废的等待：不打开也不提示 */
            if (r.status == BRIDGE_RES_OK) {
                bridge_list_sync(g_ui.b);   /* 新建的私聊等会话列表同步后出现 */
                bridge_copy_utf8(open_room, sizeof open_room, r.room);
            } else {
                wait_clear();
                toast_result(&r);
            }
            continue;
        }
        if (r.op == BFR_OP_REPORT && r.status == BRIDGE_RES_OK && scr == FR_SCR_REPORT && !strcmp(r.key, rp_uid)) {
            rp_done = true;
            shots_clear();
            continue;
        }
        if (r.op == BFR_OP_DELETE && r.status == BRIDGE_RES_OK && scr == FR_SCR_PROFILE && !strcmp(r.key, pu_id))
            pop();   /* 已不是好友：回到来时的页 */
        toast_result(&r);
    }
    if (open_room[0] && bridge_find_chat(g_ui.b, open_room)) {   /* 私聊出现在会话列表里就打开 */
        page_open_chat(open_room);
        wait_clear();
        close_all();
    } else if (wait_uid[0] && g_ui.now > wait_until) {   /* 10 秒还没出现：提示没完成（没有刷新，不用“已刷新”的文案） */
        wait_clear();
        overlay_toast(TR(contactsErrorUnexpected), 0);
    }
}

static const char *title_of(int s) {
    switch (s) {
    case FR_SCR_CONTACTS: return TR(contactsTitle);
    case FR_SCR_ADD: return TR(v4ContactsAddFriend);
    case FR_SCR_REQUESTS: return TR(v4ContactsRequests);
    case FR_SCR_BLOCKED: return TR(v4ContactsBlocked);
    case FR_SCR_QR: return TR(v4SetMyQr);
    case FR_SCR_PROFILE: return TR(v4ContactsProfileTitle);
    case FR_SCR_REPORT: return rp_room ? TR(v4GrpReport) : TR(reportTitle);
    default: return "";
    }
}

void page_friends(cui_ctx *ui) {
    ndbg = 0;
    if (!bridge_friends_supported(g_ui.b)) return;
    bridge_friends_ensure(g_ui.b);
    take_results();
    if (scr == FR_SCR_NONE) return;
    static const char *const IDS[] = { "", "fr-contacts", "fr-add", "fr-requests", "fr-blocked", "fr-qr", "fr-profile", "fr-report" };
    bool open = true;
    int s = scr;
    float w = s == FR_SCR_REQUESTS ? 560 : s == FR_SCR_QR ? 400 : s == FR_SCR_REPORT ? 440 : 440;
    if (!overlay_modal_begin(ui, IDS[s], title_of(s), w, &open, false)) return;
    cui_column(ui, .width = CUI_FILL) {
        switch (s) {
        case FR_SCR_CONTACTS: build_contacts(ui); break;
        case FR_SCR_ADD: build_add(ui); break;
        case FR_SCR_REQUESTS: build_requests(ui); break;
        case FR_SCR_BLOCKED: build_blocked(ui); break;
        case FR_SCR_QR: build_qr(ui); break;
        case FR_SCR_PROFILE: build_profile(ui); break;
        case FR_SCR_REPORT: build_report(ui); break;
        }
    }
    overlay_modal_end(ui);
    if (!open && scr == s) pop();   /* 关闭：回到上一层（栈空即关闭） */
}
