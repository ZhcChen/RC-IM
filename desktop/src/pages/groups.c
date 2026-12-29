/* 群管理（022 T041）：群聊目录（我的群聊 / 群邀请 / 加入群聊）、发起群聊、群管理（群资料、公告、群规、成员与成员操作、
 * 添加成员 / 邀请、邀请链接、入群申请与入群审核、操作日志、群权限、转让、退出、解散）。
 * 设计稿 ui-v4/desktop/pages.js 的 group-* 弹窗与移动端 group/<id> 的内容放进同样的弹窗（一次只开一个，带返回栈，同 friends.c）。
 * 入口：分组栏左上角菜单（群聊、发起群聊，菜单按钮角标含待处理群邀请）、群会话资料面板的“管理群组 / 退出 / 解散”行。
 * 群管理只对当前打开的群会话（成员、公告取资料面板同一份群资料）；从目录进入时先打开该群会话。
 * 本人已不在某群（退群、解散、被移出；CC_EV_GROUP_REMOVED 可能重复）：关掉该群的管理弹窗，正在看的会话退出，提示一次。
 * 数据与命令全部经 bridge_groups.h；结果提示用 bridge_gr_notice（现有文案键）。只在界面线程使用。 */
#include "pages.h"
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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { TAG_GR_CONFIRM = 130, TAG_GR_MEMBER = 131 };
enum { CF_LEAVE = 1, CF_DISSOLVE, CF_OWNER_LEAVE, CF_TRANSFER, CF_REMOVE, CF_ADMIN, CF_UNADMIN, CF_UNMUTE, CF_ANN_CLEAR, CF_RULE_DEL, CF_BAN,
       CF_LINK_RESET, CF_LINK_DEL, CF_REJECT, CF_APPROVE_ALL, CF_UNBAN };
enum { MA_PROFILE = 20, MA_ADDFRIEND = 21, MA_MESSAGE = 22, MA_APPOINT = 1, MA_DEMOTE, MA_REMOVE, MA_TRANSFER, MA_UNMUTE, MA_MUTE_1, MA_MUTE_24, MA_MUTE_168, MA_MUTE_720, MA_MUTE_0, MA_BAN };

static int scr;
static int stk[8], nstk;
static int dtab, rqtab;
static char dq[128], jtext[512];
/* 建群 / 添加成员的选择（user_id 副本） */
static char **pick;
static int npick;
static char cq[128];
static char cname[(BRIDGE_GROUP_NAME_MAX + 40) * 4], cdesc[(BRIDGE_GROUP_DESC_MAX + 40) * 4], cavatar[1024];
static char amsg[(BRIDGE_GROUP_NOTE_MAX + 40) * 4];
static bool tried;
/* 群管理：当前群 */
static char g_room[257], g_name[160];
static char ename[(BRIDGE_GROUP_NAME_MAX + 40) * 4], edesc[(BRIDGE_GROUP_DESC_MAX + 40) * 4], edit_for[257];
static char ann[(BRIDGE_GROUP_ANN_MAX + 60) * 4];
static bool ann_loaded;
static char rid[64], rtitle[(BRIDGE_GROUP_RULE_TITLE_MAX + 40) * 4], rcontent[4096];
static char mq[128];
static int lk_exp = 2, lk_lim;
static bool lk_review;
/* 确认框与成员菜单对应的对象 */
static int cf_kind, cf_count;
/* 全部同意：确认时记下当前待处理申请的 ID，逐帧提交（同时在途的请求有上限，提交不下的下一帧接着来） */
#define AA_MAX 200
static char aa_ids[AA_MAX][65];
static int aa_n, aa_at, aa_which;
static char aa_room[257];          /* 批次所属的群：页面离开或换群后作废，不能把旧批次的申请 ID 提交给别的群 */
static int aa_ok, aa_fail;         /* 批次内已完成 / 失败的条数，结束时只弹一次汇总 */
static bool aa_active;
static char sn_ids[AA_MAX][65];    /* 点“全部同意”那一刻的待处理申请快照（确认框打开期间新到的不算） */
static int sn_n, sn_which;
static char sn_room[257];
static void aa_clear(void) {
    aa_n = aa_at = aa_ok = aa_fail = 0;
    aa_active = false;
    aa_room[0] = 0;
}
static char cf_id[257], cf_name[160], mm_id[257], mm_name[160], mm_user[128];
static bool mm_can_add, mm_can_msg;
/* 建群 / 接受邀请 / 加入：等新群出现在会话列表里再打开（最多 10 秒；关掉弹窗或换会话作废） */
static char open_room[257], wait_chat[257];
static double wait_until;

static ui_vlist_state pk_vs, mb_vs;
static vlist pk_v, mb_v;

static bool (*avatar_pick)(char *out, size_t cap);
void page_groups_set_avatar_picker(bool (*fn)(char *out, size_t cap)) { avatar_pick = fn; }

/* ------------------------------------------------------------------ 调试矩形（无头场景） */
static struct { char name[300]; cui_rect r; } dbg[128];
static int ndbg;
static void dbg_put(const char *name, cui_rect r) {
    if (ndbg >= (int)(sizeof dbg / sizeof dbg[0])) return;
    bridge_copy_utf8(dbg[ndbg].name, sizeof dbg[0].name, name);
    dbg[ndbg++].r = r;
}
/* 滚动区里的行：裁到滚动区内，中心不在可见范围的去掉（点它会落到弹窗外的遮罩上） */
static void dbg_clip_from(int from, cui_rect v) {
    int k = from;
    for (int i = from; i < ndbg; i++) {
        cui_rect r = dbg[i].r;
        float cy = r.y + r.h / 2;
        if (cy < v.y || cy > v.y + v.h) continue;
        float y0 = MAX(r.y, v.y), y1 = MIN(r.y + r.h, v.y + v.h);
        dbg[i].r = RECT(r.x, y0, r.w, y1 - y0);
        dbg[k++] = dbg[i];
    }
    ndbg = k;
}
bool groups_debug_rect(const char *name, cui_rect *out) {
    for (int i = 0; i < ndbg; i++)
        if (!strcmp(dbg[i].name, name)) {
            if (out) *out = dbg[i].r;
            return true;
        }
    return false;
}

static void pick_clear(void) {
    for (int i = 0; i < npick; i++) free(pick[i]);
    free(pick);
    pick = NULL;
    npick = 0;
}
static int pick_find(const char *uid) {
    for (int i = 0; uid && i < npick; i++)
        if (!strcmp(pick[i], uid)) return i;
    return -1;
}
static void pick_toggle(const char *uid) {
    int at = pick_find(uid);
    if (at >= 0) {
        free(pick[at]);
        memmove(&pick[at], &pick[at + 1], sizeof pick[0] * (size_t)(npick - at - 1));
        npick--;
        return;
    }
    if (npick >= BRIDGE_GROUP_PICK_MAX) {
        char t[96];
        TRF(t, v4GrpPicked, UI_ARG_INT("count", npick), UI_ARG_INT("max", BRIDGE_GROUP_PICK_MAX));
        overlay_toast(t, 0);
        return;
    }
    char **np = realloc(pick, sizeof(char *) * (size_t)(npick + 1));
    if (!np) return;
    pick = np;
    size_t n = strlen(uid);
    pick[npick] = malloc(n + 1);
    if (pick[npick]) memcpy(pick[npick++], uid, n + 1);
}
static void wait_clear(void) { open_room[0] = wait_chat[0] = 0; }
void page_groups_reset(void) {
    scr = GR_SCR_NONE;
    nstk = 0;
    dtab = rqtab = 0;
    dq[0] = jtext[0] = cq[0] = cname[0] = cdesc[0] = cavatar[0] = amsg[0] = 0;
    g_room[0] = g_name[0] = edit_for[0] = rid[0] = mq[0] = 0;
    ann_loaded = tried = false;
    pick_clear();
    aa_clear();   /* 批量同意做到一半退出登录：新账号不能接着提交旧批次 */
    wait_clear();
    memset(&pk_vs, 0, sizeof pk_vs);
    memset(&mb_vs, 0, sizeof mb_vs);
    if (g_ui.b) {
        bridge_group_preview_clear(g_ui.b);
        bridge_gr_room(g_ui.b, NULL);
    }
}
int page_groups_screen(void) { return scr; }
const char *page_groups_room(void) { return g_room; }
int page_groups_picked(void) { return npick; }

static bool room_scoped(int s) { return s >= GR_SCR_MANAGE; }
/* 当前群的权限（群资料没加载时全 false，并已请求加载） */
static cc_group_policy pol(void) {
    cc_group_policy p;
    bridge_group_policy(g_ui.b, g_room, &p);
    return p;
}
static void enter(int s) {
    if (s == GR_SCR_DIR) {
        bridge_my_groups_reload(g_ui.b);
        bridge_group_invitations_reload(g_ui.b);
    }
    if (s == GR_SCR_CREATE || s == GR_SCR_ADD) bridge_friends_reload(g_ui.b);
    if (room_scoped(s)) {
        bridge_gr_room(g_ui.b, g_room);
        if (s == GR_SCR_MANAGE || s == GR_SCR_MEMBERS || s == GR_SCR_ANN || s == GR_SCR_TRANSFER) bridge_profile_load(g_ui.b);
        if (s == GR_SCR_MEMBERS && pol().can_manage) bridge_gr_list_load(g_ui.b, BGR_L_MUTES, false);
        if (s == GR_SCR_RULES) bridge_gr_list_load(g_ui.b, BGR_L_RULES, false);
        if (s == GR_SCR_LINKS) bridge_gr_list_load(g_ui.b, BGR_L_LINKS, false);
        if (s == GR_SCR_LOGS) bridge_gr_list_load(g_ui.b, BGR_L_LOGS, false);
        if (s == GR_SCR_BANS) bridge_gr_list_load(g_ui.b, BGR_L_BANS, false);
        if (s == GR_SCR_REQS) {
            bridge_gr_list_load(g_ui.b, BGR_L_JOINREQS, false);
            bridge_gr_list_load(g_ui.b, BGR_L_APPROVALS, false);
        }
    }
}
static void go(int s, int back) {
    aa_clear();
    if (back == GR_SCR_NONE) nstk = 0;
    else if (nstk < (int)(sizeof stk / sizeof stk[0])) stk[nstk++] = back;
    if (s == GR_SCR_CREATE || s == GR_SCR_ADD) {
        pick_clear();
        cq[0] = amsg[0] = 0;
        tried = false;
        memset(&pk_vs, 0, sizeof pk_vs);
    }
    if (s == GR_SCR_CREATE) cname[0] = cdesc[0] = cavatar[0] = 0;
    if (s == GR_SCR_ANN) ann_loaded = false;
    if (s == GR_SCR_RULE_EDIT) tried = false;
    if (s == GR_SCR_MEMBERS || s == GR_SCR_TRANSFER) {
        mq[0] = 0;
        memset(&mb_vs, 0, sizeof mb_vs);
    }
    scr = s;
    enter(s);
}
static void pop(void) {
    aa_clear();   /* 离开入群申请页：未提交完的批次作废 */
    scr = nstk ? stk[--nstk] : GR_SCR_NONE;
    if (scr != GR_SCR_NONE) enter(scr);
}
static void close_all(void) {
    aa_clear();
    scr = GR_SCR_NONE;
    nstk = 0;
}
void page_groups_open(int s) {
    if (!bridge_groups_supported(g_ui.b) || room_scoped(s)) return;
    go(s, GR_SCR_NONE);
}
bool page_groups_open_invite(const char *url) {
    char code[32];
    if (!bridge_groups_supported(g_ui.b) || !url || cc_group_invite_code_parse(url, code, sizeof code) <= 0) return false;
    go(GR_SCR_DIR, GR_SCR_NONE);
    dtab = 2;
    bridge_copy_utf8(jtext, sizeof jtext, url);
    bridge_group_preview(g_ui.b, jtext);
    return true;
}
/* 群管理（当前不是这个群会话时先打开它） */
bool page_groups_manage(const char *room_id, int s) {
    if (!bridge_groups_supported(g_ui.b) || !room_id || !room_id[0]) return false;
    const vm_chat *c = bridge_find_chat(g_ui.b, room_id);
    if (!c || c->type != VM_ROOM_GROUP) return false;
    const char *cur = bridge_current_room(g_ui.b);
    if (!cur || strcmp(cur, room_id) != 0) page_open_chat(room_id);
    cur = bridge_current_room(g_ui.b);
    if (!cur || strcmp(cur, room_id) != 0) return false;
    bridge_copy_utf8(g_room, sizeof g_room, room_id);
    bridge_copy_utf8(g_name, sizeof g_name, c->name ? c->name : room_id);
    s = s ? s : GR_SCR_MANAGE;
    go(GR_SCR_MANAGE, GR_SCR_NONE);
    if (s != GR_SCR_MANAGE) go(s, GR_SCR_MANAGE);   /* 直接打开子页：返回到管理首页 */
    return true;
}
static void confirm(int kind, const char *id, const char *name);
/* 资料面板（群）入口：管理、退出、解散 */
bool page_groups_info_action(const char *room_id, int act) {
    if (!bridge_groups_supported(g_ui.b) || !room_id || !room_id[0]) return false;
    const vm_chat *c = bridge_find_chat(g_ui.b, room_id);
    if (!c || c->type != VM_ROOM_GROUP) return false;
    if (act == GR_ACT_MANAGE) return page_groups_manage(room_id, GR_SCR_MANAGE);
    bridge_copy_utf8(g_room, sizeof g_room, room_id);
    bridge_copy_utf8(g_name, sizeof g_name, c->name ? c->name : room_id);
    if (act == GR_ACT_DISSOLVE) confirm(CF_DISSOLVE, room_id, g_name);
    else if (act == GR_ACT_LEAVE) confirm(pol().role == BRIDGE_ROLE_OWNER ? CF_OWNER_LEAVE : CF_LEAVE, room_id, g_name);
    else return false;
    return true;
}
void page_groups_set_text(int which, const char *t) {
    if (!t) return;
    switch (which) {
    case GT_DQ: bridge_copy_utf8(dq, sizeof dq, t); break;
    case GT_JOIN: bridge_copy_utf8(jtext, sizeof jtext, t); break;
    case GT_CNAME: bridge_copy_utf8(cname, sizeof cname, t); break;
    case GT_CDESC: bridge_copy_utf8(cdesc, sizeof cdesc, t); break;
    case GT_CQ: bridge_copy_utf8(cq, sizeof cq, t); break;
    case GT_ENAME: bridge_copy_utf8(ename, sizeof ename, t); bridge_copy_utf8(edit_for, sizeof edit_for, g_room); break;
    case GT_EDESC: bridge_copy_utf8(edesc, sizeof edesc, t); bridge_copy_utf8(edit_for, sizeof edit_for, g_room); break;
    case GT_ANN: bridge_copy_utf8(ann, sizeof ann, t); ann_loaded = true; break;
    case GT_RTITLE: bridge_copy_utf8(rtitle, sizeof rtitle, t); break;
    case GT_RCONTENT: bridge_copy_utf8(rcontent, sizeof rcontent, t); break;
    case GT_MQ: bridge_copy_utf8(mq, sizeof mq, t); break;
    case GT_AMSG: bridge_copy_utf8(amsg, sizeof amsg, t); break;
    }
}
void page_groups_set_tab(int dir_tab, int req_tab) {
    if (dir_tab >= 0) dtab = dir_tab;
    if (req_tab >= 0) rqtab = req_tab;
}
void page_groups_link_set(int exp_idx, int lim_idx, bool review) {
    lk_exp = exp_idx;
    lk_lim = lim_idx;
    lk_review = review;
}

/* ------------------------------------------------------------------ 行（同 friends.c 的样式） */
typedef struct {
    char title[200], sub[240], sub2[200], tag[64], av_name[160];   /* sub2 非空时行高 72，多画一行小字 */
    int av;
    vm_avsrc avs;            /* 头像图片来源（成员行；kind 0 为没有） */
    const char *icon;
    int badge, check;        /* check：0 不画，1 未选，2 已选 */
    bool accent_title, danger, sub_danger, tag_accent;
    cui_vec2 mouse;
    bool hovered;
} grow_data;
static void paint_grow(cui_ctx *ui, cui_rect r, void *user) {
    const grow_data *d = user;
    if (d->hovered) cui_draw_rect(ui, RECT(r.x + 8, r.y, r.w - 16, r.h), CUI_CORNERS(10), P.bg_hover);
    float x = r.x + 20;
    if (d->check) {
        ui_paint_round_check(ui, x, r.y + (r.h - 22) / 2, d->check == 2, false);
        x += 34;
    }
    if (d->av) draw_avatar_src(ui, x, r.y + (d->sub2[0] ? (r.h - 40) / 2 : 8), 40, d->av_name, d->av, false, false, P.bg, &d->avs);
    else if (d->icon) icon_c(ui, d->icon, RECT(x + 8, r.y + 16, 24, 24), 22, d->danger ? P.danger : P.accent);
    x += 56;
    float right = r.x + r.w - 20;
    if (d->badge > 0) {
        char t[16];
        snprintf(t, sizeof t, "%d", d->badge);
        float bw = badge_w(ui, t);
        draw_badge(ui, right - bw, r.y + (r.h - 22) / 2, t, P.accent, CUI_RGB(0xffffff));
        right -= bw + 8;
    }
    if (d->tag[0]) {
        float tw = MIN(text_w(ui, F_REG, 12, d->tag, -1), 150.0f);
        draw_line_ell(ui, F_REG, 12, right - tw, r.y + (r.h - 18) / 2, 18, d->tag_accent ? P.accent : P.text3, d->tag, tw);
        right -= tw + 8;
    }
    cui_color tc = d->danger ? P.danger : d->accent_title ? P.accent : P.text;
    if (d->sub2[0]) {
        draw_line_ell(ui, F_SEMI, 15, x, r.y + 7, 20, tc, d->title, right - x);
        draw_line_ell(ui, F_REG, 13, x, r.y + 27, 18, d->sub_danger ? P.danger : P.text2, d->sub, right - x);
        draw_line_ell(ui, F_REG, 12, x, r.y + 47, 17, P.text3, d->sub2, right - x);
    } else if (d->sub[0]) {
        draw_line_ell(ui, F_SEMI, 15, x, r.y + 8, 20, tc, d->title, right - x);
        draw_line_ell(ui, F_REG, 13, x, r.y + 29, 18, d->sub_danger ? P.danger : P.text2, d->sub, right - x);
    } else draw_line_ell(ui, F_SEMI, 15, x, r.y + (r.h - 20) / 2, 20, tc, d->title, right - x);
}
static bool grow(cui_ctx *ui, const char *id, grow_data *d) {
    grow_data *st = cui_state(ui, cui_make_id(ui, id), sizeof(grow_data));
    d->mouse = st->mouse;
    d->hovered = st->hovered;
    cui_canvas_result r = cui_canvas(ui, id, CUI_FILL, CUI_PX(d->sub2[0] ? 72 : 56), paint_grow, d, sizeof *d);
    st->mouse = r.mouse;
    st->hovered = r.hovered;
    dbg_put(id, r.rect);
    return r.clicked;
}
static void act_row(grow_data *d, const char *title, const char *icon) {
    memset(d, 0, sizeof *d);
    bridge_copy_utf8(d->title, sizeof d->title, title);
    d->icon = icon;
}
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
static bool state_box(cui_ctx *ui, const char *id, int state, const char *loading, const char *failed) {
    if (state == VM_LOAD_READY) return false;
    bool retry = false;
    cui_column(ui, .width = CUI_FILL, .pad_top = 28, .pad_bottom = 28, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER) {
        if (state == VM_LOAD_FAILED) {
            ui_empty(ui, id, "alert", failed, NULL);
            cui_gap(ui, 8);
            retry = btn(ui, "gr-retry", TR(groupRetry), "dpRefresh", UI_BTN_TEXT, false);
        } else ui_loading(ui, id, loading, 28);
    }
    return retry;
}
/* 弹窗里滚动区的可用高度：卡片最高为视口的 92%，减标题栏 56 与本页滚动区外的内容（reserve），不超过 cap */
static float avail_h(cui_ctx *ui, float reserve, float cap) {
    float h = cui_viewport_size(ui).y * 0.92f - 56 - reserve;
    return MAX(120.0f, MIN(cap, h));
}
static void empty_box(cui_ctx *ui, const char *id, const char *icon, const char *title, const char *body) {
    cui_column(ui, .width = CUI_FILL, .height = CUI_PX(200), .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER) {
        ui_empty(ui, id, icon, title, body);
    }
    dbg_put(id, cui_last_rect(ui));
}
static void input(cui_ctx *ui, const char *id, char *buf, size_t cap, const char *label, const char *ph, const char *err, bool focus) {
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_top = 4) {
        ui_input(ui, id, buf, cap, &(ui_input_opts){ .label = label, .placeholder = ph, .error = err, .autofocus = focus });
        dbg_put(id, cui_last_rect(ui));
    }
}
static void toast_result(const bridge_gr_result *r) {
    char t[400];
    if (bridge_gr_notice(r, t, sizeof t)) overlay_toast(t, 0);
}
static void fmt_time(int64_t ms, char *out, size_t cap) {
    if (ms <= 0) {
        bridge_copy_utf8(out, cap, TR(v4GrpXLogsUndated));
        return;
    }
    time_t t = (time_t)(ms / 1000);
    struct tm tmv;
#ifdef _WIN32
    bool tm_ok = localtime_s(&tmv, &t) == 0;
#else
    bool tm_ok = localtime_r(&t, &tmv) != NULL;
#endif
    if (!tm_ok) {   /* 转换失败：给占位，不读未初始化的 tmv */
        bridge_copy_utf8(out, cap, TR(v4GrpXLogsUndated));
        return;
    }
    char d[64];
    TRF(d, v4GrpDateMonthDay, UI_ARG_INT("month", tmv.tm_mon + 1), UI_ARG_INT("day", tmv.tm_mday));
    snprintf(out, cap, "%s %02d:%02d", d, tmv.tm_hour, tmv.tm_min);
}
static const char *role_label(int role) {
    return role == BRIDGE_ROLE_OWNER ? TR(groupRoleOwner) : role == BRIDGE_ROLE_ADMIN ? TR(groupRoleAdmin) : TR(v4GrpRoleMember);
}
/* 用户显示名：群成员 → 好友 → “用户 {id}” */
static const char *name_of(const char *uid, char *buf, size_t cap) {
    const vm_profile *pf = bridge_profile(g_ui.b);
    for (int i = 0; uid && i < pf->nmembers; i++)
        if (pf->members[i].id && !strcmp(pf->members[i].id, uid) && pf->members[i].name) return pf->members[i].name;
    const vm_user *u = uid ? bridge_friend_find(g_ui.b, uid) : NULL;
    if (u && u->display_name) return u->display_name;
    char t[160];
    ui_trf(t, sizeof t, I18N_groupreqUnknownUser, (ui_arg[]){ UI_ARG_STR("id", uid ? uid : "") }, 1);
    bridge_copy_utf8(buf, cap, t);
    return buf;
}
static int chat_av(const char *room, int fallback) {
    const vm_chat *c = bridge_find_chat(g_ui.b, room);
    return c && c->av ? c->av : fallback ? fallback : 1;
}

/* ------------------------------------------------------------------ 目录：我的群聊 */
static void build_mine(cui_ctx *ui) {
    const vm_groups *gv = bridge_my_groups(g_ui.b);
    grow_data d;
    act_row(&d, TR(groupCreateTitle), "userPlus");
    d.accent_title = true;
    if (grow(ui, "act:create", &d)) go(GR_SCR_CREATE, GR_SCR_DIR);
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 6, .pad_top = 4) {
        ui_input(ui, "gr-dq", dq, sizeof dq, &(ui_input_opts){ .placeholder = TR(groupdirSearchHint) });
        dbg_put("gr-dq", cui_last_rect(ui));
    }
    if (gv->state != VM_LOAD_READY) {
        if (state_box(ui, "gr-mine-state", gv->state == VM_LOAD_NONE ? VM_LOAD_LOADING : gv->state, TR(groupLoading), TR(groupdirLoadFailed)))
            bridge_my_groups_reload(g_ui.b);
        return;
    }
    if (!gv->count) {
        empty_box(ui, "gr-mine-empty", "users", TR(groupdirEmpty), TR(groupdirNote));
        return;
    }
    char head[64];
    TRF(head, v4GrpMyGroupsCount, UI_ARG_INT("count", gv->count));
    section(ui, head);
    if (gv->truncated) hint(ui, TR(v4GrpLinkFull));   /* 超过核心上限（缺专用文案，同 T040） */
    int shown = 0;
    {
    int dbg0 = ndbg;
    cui_scroll(ui, .id = "gr-mine", .width = CUI_FILL, .height = CUI_PX(MIN(56.0f * (float)gv->count + 8, 300.0f))) cui_column(ui, .width = CUI_FILL) {
        for (int i = 0; i < gv->count; i++) {
            const vm_group *g = &gv->items[i];
            if (!bridge_group_match(g, dq)) continue;
            shown++;
            grow_data r;
            memset(&r, 0, sizeof r);
            bridge_copy_utf8(r.title, sizeof r.title, g->name ? g->name : g->room_id);
            bridge_copy_utf8(r.av_name, sizeof r.av_name, r.title);
            r.av = chat_av(g->room_id, g->av);
            TRF(r.sub, groupdirMembersCount, UI_ARG_INT("count", g->member_count));
            if (g->my_role == BRIDGE_ROLE_OWNER || g->my_role == BRIDGE_ROLE_ADMIN) {
                bridge_copy_utf8(r.tag, sizeof r.tag, role_label(g->my_role));
                r.tag_accent = true;
            }
            char id[300];
            snprintf(id, sizeof id, "grp:%s", g->room_id);
            cui_push_id(ui, g->room_id);
            if (grow(ui, id, &r)) {
                if (bridge_find_chat(g_ui.b, g->room_id)) {
                    page_open_chat(g->room_id);
                    close_all();
                } else {   /* 会话列表里还没有（刚入群、列表在同步）：等它出现 */
                    bridge_list_sync(g_ui.b);
                    bridge_copy_utf8(open_room, sizeof open_room, g->room_id);
                    bridge_copy_utf8(wait_chat, sizeof wait_chat, "");
                    wait_until = g_ui.now + 10;
                }
            }
            cui_pop_id(ui);
        }
    }
    dbg_clip_from(dbg0, cui_get_rect(ui, cui_make_id(ui, "gr-mine")));
        dbg_put("@scroll", cui_get_rect(ui, cui_make_id(ui, "gr-mine")));   /* 场景用：看不到的行先滚到 */
    }
    if (!shown) hint(ui, TR(groupdirNoMatch));
}

/* ------------------------------------------------------------------ 目录：群邀请 */
static void build_invites(cui_ctx *ui) {
    const vm_ginvites *iv = bridge_group_invitations(g_ui.b);
    if (iv->state != VM_LOAD_READY) {
        if (state_box(ui, "gr-inv-state", iv->state == VM_LOAD_NONE ? VM_LOAD_LOADING : iv->state, TR(groupLoading), TR(groupdirInvitesLoadFailed)))
            bridge_group_invitations_reload(g_ui.b);
        return;
    }
    if (!iv->count) {
        empty_box(ui, "gr-inv-empty", "mail", TR(groupdirInvitesEmpty), TR(v4GrpXInvEmptyBody));
        return;
    }
    char head[64];
    TRF(head, v4GrpXInvPendingSection, UI_ARG_INT("count", iv->count));
    section(ui, head);
    if (iv->truncated) hint(ui, TR(v4GrpLinkFull));
    {
    int dbg0 = ndbg;
    cui_scroll(ui, .id = "gr-inv", .width = CUI_FILL, .height = CUI_PX(MIN(56.0f * (float)iv->count + 8, 300.0f))) cui_column(ui, .width = CUI_FILL) {
        for (int i = 0; i < iv->count; i++) {
            const vm_ginvite *x = &iv->items[i];
            cui_push_id(ui, x->id);
            grow_data r;
            memset(&r, 0, sizeof r);
            bridge_copy_utf8(r.title, sizeof r.title, x->room_name ? x->room_name : x->room_id);
            bridge_copy_utf8(r.av_name, sizeof r.av_name, r.title);
            r.av = x->av ? x->av : 1;
            char from[200];
            TRF(from, groupdirInviteFrom, UI_ARG_STR("name", x->inviter_name ? x->inviter_name : x->inviter_id ? x->inviter_id : ""));
            if (x->message) snprintf(r.sub, sizeof r.sub, "%s · %s", from, x->message);
            else bridge_copy_utf8(r.sub, sizeof r.sub, from);
            bool busy = bridge_gr_busy(g_ui.b, x->id);
            char id[300], bid[300];
            snprintf(id, sizeof id, "inv:%s", x->id);
            cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .pad_right = 16, .gap = 6) {
                grow(ui, id, &r);
                snprintf(bid, sizeof bid, "invno:%s", x->id);
                if (btn(ui, bid, TR(groupdirInviteDecline), NULL, UI_BTN_TEXT, busy) &&
                    !bridge_group_invitation_respond(g_ui.b, x->id, x->room_id, false, r.title))
                    overlay_toast(TR(groupFailureUnexpected), 0);
                snprintf(bid, sizeof bid, "invok:%s", x->id);
                if (btn(ui, bid, TR(groupdirInviteAccept), NULL, UI_BTN_ACCENT, busy) &&
                    !bridge_group_invitation_respond(g_ui.b, x->id, x->room_id, true, r.title))
                    overlay_toast(TR(groupFailureUnexpected), 0);
            }
            cui_pop_id(ui);
        }
    }
    dbg_clip_from(dbg0, cui_get_rect(ui, cui_make_id(ui, "gr-inv")));
        dbg_put("@scroll", cui_get_rect(ui, cui_make_id(ui, "gr-inv")));   /* 场景用：看不到的行先滚到 */
    }
}

/* ------------------------------------------------------------------ 目录：加入群聊（链接 / 邀请码） */
static void preview_card(cui_ctx *ui, const vm_gpreview *pv) {
    if (pv->state == VM_LOAD_LOADING) {
        cui_column(ui, .width = CUI_FILL, .pad_top = 24, .pad_bottom = 24, .align = CUI_ALIGN_CENTER) { ui_loading(ui, "gr-pv-loading", TR(v4GrpJoinLoading), 28); }
        return;
    }
    if (pv->state == VM_LOAD_FAILED) {
        bool nf = pv->http_status == 404 || pv->fail == CC_FAIL_NOT_FOUND;
        empty_box(ui, "gr-pv-failed", "alert", TR(v4GrpJoinFailedTitle), nf ? TR(v4GrpJoinNotFoundBody) : TR(groupFailureNetwork));
        cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_CENTER) {
            if (btn(ui, "gr-pv-retry", TR(groupRetry), "dpRefresh", UI_BTN_TEXT, false)) bridge_group_preview(g_ui.b, pv->code_text[0] ? pv->code_text : jtext);
        }
        return;
    }
    if (pv->state != VM_LOAD_READY) return;
    const char *title = NULL, *body = NULL, *act = NULL;
    int action = 0;   /* 1 加入（链接）2 申请（链接，进审核）3 加入（申请已通过）4 打开 5 刷新 */
    switch (pv->jstate) {
    case VM_GJ_JOINABLE: body = TR(v4GrpJoinOk); act = TR(v4GrpJoinBtn); action = 1; break;
    case VM_GJ_REVIEW: body = TR(v4GrpJoinReview); act = TR(v4GrpApplyBtn); action = 2; break;
    case VM_GJ_PENDING: body = TR(v4GrpJoinPending); act = TR(v4GrpRefreshStatus); action = 5; break;
    case VM_GJ_APPROVED: body = TR(v4GrpJoinApproved); act = TR(v4GrpJoinBtn); action = 3; break;
    case VM_GJ_MEMBER: body = TR(v4GrpJoinMember); act = TR(v4GrpOpenChat); action = 4; break;
    case VM_GJ_BANNED: title = TR(v4GrpJoinBannedTitle); body = TR(v4GrpJoinBannedBody); break;
    case VM_GJ_DISSOLVED: title = TR(v4GrpLinkDissolved); body = TR(v4GrpJoinDissolvedBody); break;
    case VM_GJ_REVOKED: title = TR(v4GrpJoinRevokedTitle); body = TR(v4GrpJoinRevokedBody); break;
    case VM_GJ_EXPIRED: title = TR(v4GrpJoinExpiredTitle); body = TR(v4GrpJoinExpiredBody); break;
    case VM_GJ_FULL: title = TR(v4GrpCannotJoin); body = TR(v4GrpErrFull); break;
    default: title = TR(v4GrpCannotJoin); body = TR(v4GrpJoinNotFoundBody); break;
    }
    grow_data r;
    memset(&r, 0, sizeof r);
    bridge_copy_utf8(r.title, sizeof r.title, pv->name ? pv->name : title ? title : pv->code_text);
    bridge_copy_utf8(r.av_name, sizeof r.av_name, r.title);
    r.av = pv->av ? pv->av : 1;
    char cnt[64] = "", code[64];
    if (pv->member_count > 0) TRF(cnt, v4GrpMembersCount, UI_ARG_INT("count", pv->member_count));
    TRF(code, v4GrpJoinCode, UI_ARG_STR("code", pv->code_text));
    snprintf(r.sub, sizeof r.sub, "%s%s%s", cnt, cnt[0] ? " · " : "", code);
    grow(ui, "gr-pv-card", &r);
    if (title && pv->name) section(ui, title);
    if (body) hint(ui, body);
    if (!action) return;
    bool busy = (pv->room_id && bridge_gr_busy(g_ui.b, pv->room_id)) || bridge_gr_busy(g_ui.b, pv->code_text);
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 12, .justify = CUI_JUSTIFY_END) {
        if (btn(ui, "gr-pv-act", act, NULL, action == 5 ? UI_BTN_TEXT : UI_BTN_ACCENT, busy)) {
            bool ok = true;
            if (action == 1 || action == 2) ok = bridge_group_link_join(g_ui.b, pv->code_text);   /* 预览时的邀请码，不看输入框现在的文字 */
            else if (action == 3) ok = pv->room_id && bridge_group_join(g_ui.b, pv->room_id);
            else if (action == 4 && pv->room_id) {
                if (bridge_find_chat(g_ui.b, pv->room_id)) {
                    page_open_chat(pv->room_id);
                    close_all();
                }
            } else if (action == 5) ok = bridge_group_preview(g_ui.b, pv->code_text);
            if (!ok) overlay_toast(TR(groupFailureUnexpected), 0);
        }
    }
}
static void build_join(cui_ctx *ui) {
    static bool bad;
    bool submit = false;
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 8, .gap = 10, .align = CUI_ALIGN_END) {
        int f = ui_input(ui, "gr-join", jtext, sizeof jtext, &(ui_input_opts){ .label = TR(v4GrpJoinLinkLabel), .placeholder = TR(v4GrpJoinLinkPlaceholder),
                                                                            .error = bad ? TR(v4GrpJoinLinkInvalid) : NULL });
        dbg_put("gr-join", cui_last_rect(ui));
        if (f & CUI_CHANGED) bad = false;
        if (f & CUI_SUBMITTED) submit = true;
        if (btn(ui, "gr-join-go", TR(v4GrpJoinLookup), "search", UI_BTN_ACCENT, !jtext[0])) submit = true;
    }
    if (submit) bad = !bridge_group_preview(g_ui.b, jtext);
    const vm_gpreview *pv = bridge_group_preview_result(g_ui.b);
    if (pv->state == VM_LOAD_NONE) {
        hint(ui, TR(v4GrpJoinByLink));
        return;
    }
    preview_card(ui, pv);
}

static void build_dir(cui_ctx *ui) {
    int pend = bridge_group_invitations_pending(g_ui.b);
    char inv_lab[64];
    if (pend > 0) snprintf(inv_lab, sizeof inv_lab, "%s (%d)", TR(groupdirTabInvites), pend);
    else bridge_copy_utf8(inv_lab, sizeof inv_lab, TR(groupdirTabInvites));
    const char *tabs[3] = { TR(groupdirTabMine), inv_lab, TR(groupdirTabJoin) };
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 8) {
        ui_segmented(ui, "gr-dtab", tabs, 3, &dtab, NULL, CUI_FILL);
        dbg_put("gr-dtab", cui_last_rect(ui));
    }
    if (dtab == 0) build_mine(ui);
    else if (dtab == 1) build_invites(ui);
    else build_join(ui);
}

/* ------------------------------------------------------------------ 选择联系人（建群 / 添加成员） */
typedef struct { const vm_user *const *items; } pk_paint;
static void paint_pick(cui_ctx *ui, int index, cui_rect r, bool hovered, void *user) {
    const pk_paint *pd = user;
    const vm_user *u = pd->items[index];
    grow_data d;
    memset(&d, 0, sizeof d);
    bridge_copy_utf8(d.title, sizeof d.title, u->display_name ? u->display_name : u->user_id);
    bridge_copy_utf8(d.av_name, sizeof d.av_name, d.title);
    d.av = bridge_user_av(u->user_id);
    if (u->username) {
        d.sub[0] = '@';
        bridge_copy_utf8(d.sub + 1, sizeof d.sub - 1, u->username);
    }
    d.check = pick_find(u->user_id) >= 0 ? 2 : 1;
    d.hovered = hovered;
    paint_grow(ui, r, &d);
}
static bool is_member(const char *uid) {
    const vm_profile *pf = bridge_profile(g_ui.b);
    for (int i = 0; uid && i < pf->nmembers; i++)
        if (pf->members[i].id && !strcmp(pf->members[i].id, uid)) return true;
    return false;
}
/* 返回可选人数 */
static int build_picker(cui_ctx *ui, bool exclude_members, float max_h) {
    const vm_friends *f = bridge_friends(g_ui.b);
    char head[96];
    TRF(head, v4GrpPicked, UI_ARG_INT("count", npick), UI_ARG_INT("max", BRIDGE_GROUP_PICK_MAX));
    char sec[160];
    snprintf(sec, sizeof sec, "%s · %s", TR(v4GrpSecContacts), head);
    section(ui, sec);
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 4) {
        ui_input(ui, "gr-cq", cq, sizeof cq, &(ui_input_opts){ .placeholder = TR(v4GrpSearchContacts) });
        dbg_put("gr-cq", cui_last_rect(ui));
    }
    if (f->state != VM_LOAD_READY) {
        if (state_box(ui, "gr-pk-state", f->state == VM_LOAD_NONE ? VM_LOAD_LOADING : f->state, TR(contactsLoading), TR(groupCreateFriendsFailed)))
            bridge_friends_reload(g_ui.b);
        return 0;
    }
    const vm_user **rows = cui_frame_alloc(ui, sizeof(vm_user *) * (size_t)(f->count + 1));
    int n = 0, cand = 0;
    for (int i = 0; rows && i < f->count; i++) {
        const vm_user *u = &f->items[i];
        if (u->account_deleted || (exclude_members && is_member(u->user_id))) continue;
        cand++;
        if (bridge_user_match(u, cq)) rows[n++] = u;
    }
    if (!cand) {
        empty_box(ui, "gr-pk-empty", "users", exclude_members ? TR(groupAddMembersNoCandidates) : TR(groupCreateNoFriends), NULL);
        return 0;
    }
    if (!n) {
        hint(ui, TR(groupCreateNoMatch));
        return cand;
    }
    float *hs = cui_frame_alloc(ui, sizeof(float) * (size_t)n);
    if (!hs) return cand;
    for (int i = 0; i < n; i++) hs[i] = 56;
    vlist_set_heights(&pk_v, hs, n);
    static pk_paint pd;
    pd.items = rows;
    int hit = ui_vlist(ui, "gr-pk", &pk_v, &pk_vs, CUI_FILL, CUI_PX(MIN(56.0f * (float)n + 4, max_h)), paint_pick, &pd, 112);
    cui_rect lr = cui_last_rect(ui);
    for (int i = pk_vs.first; i >= 0 && i <= pk_vs.last && i < n; i++) {
        char nm[300];
        snprintf(nm, sizeof nm, "pk:%s", rows[i]->user_id);
        cui_rect rr = RECT(lr.x, lr.y + vlist_row_top(&pk_v, i) - pk_vs.scroll, lr.w, 56);
        float y0 = MAX(rr.y, lr.y), y1 = MIN(rr.y + rr.h, lr.y + lr.h);   /* 中心可见的行（裁到列表内） */
        if (rr.y + rr.h / 2 >= lr.y && rr.y + rr.h / 2 <= lr.y + lr.h) dbg_put(nm, RECT(rr.x, y0, rr.w, y1 - y0));
    }
    if (hit >= 0 && hit < n) pick_toggle(rows[hit]->user_id);
    return cand;
}
static void pick_avatar(char *out, size_t cap) {
    char p[1024] = "";
    bool ok = avatar_pick ? avatar_pick(p, sizeof p)
                          : plat_file_open(NULL, &(plat_file_dialog){ .filter_name = TR(searchTypeImage),
                                                                     .filter = "jpg;jpeg;png;gif;webp;heic;heif;bmp;tif;tiff" }, p, sizeof p);
    if (!ok || !p[0]) return;
    if (!bridge_report_shot_ok(p)) {   /* 只收图片（同核心按扩展名判断） */
        overlay_toast(TR(mediaFailureMimeNotAllowed), 0);
        return;
    }
    bridge_copy_utf8(out, cap, p);
}
static const char *base_name(const char *p) {
    const char *b = p;
    for (const char *s = p; *s; s++)
        if (*s == '/' || *s == '\\') b = s + 1;
    return b;
}

/* ------------------------------------------------------------------ 发起群聊 */
static void build_create(cui_ctx *ui) {
    int nc = bridge_group_text_chars(cname), dc = bridge_group_text_chars(cdesc);
    bool name_bad = nc > BRIDGE_GROUP_NAME_MAX || (tried && nc < 1), desc_bad = dc > BRIDGE_GROUP_DESC_MAX;
    char nerr[128] = "", derr[128] = "";
    if (name_bad) TRF(nerr, groupCreateInvalidName, UI_ARG_INT("max", BRIDGE_GROUP_NAME_MAX));
    if (desc_bad) TRF(derr, groupdirJoinMessageTooLong, UI_ARG_INT("max", BRIDGE_GROUP_DESC_MAX));   /* 缺简介专用文案 */
    input(ui, "gr-cname", cname, sizeof cname, TR(v4GrpNameField), TR(v4GrpNamePlaceholder), name_bad ? nerr : NULL, true);
    counter(ui, nc, BRIDGE_GROUP_NAME_MAX);
    input(ui, "gr-cdesc", cdesc, sizeof cdesc, TR(v4GrpDescOptional), TR(v4GrpDescPlaceholder), desc_bad ? derr : NULL, false);
    counter(ui, dc, BRIDGE_GROUP_DESC_MAX);
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .gap = 8, .align = CUI_ALIGN_CENTER) {
        if (btn(ui, "gr-cavatar", TR(v4GrpSetAvatar), "camera", UI_BTN_TEXT, false)) pick_avatar(cavatar, sizeof cavatar);
        if (cavatar[0]) {
            cui_text_ex(ui, base_name(cavatar), &(cui_text_opts){ .font = F_REG, .size = 13, .color = P.text2, .width = CUI_FILL });
            if (ui_icon_button(ui, "gr-cavatar-rm", "close", TR(groupCancel), false)) cavatar[0] = 0;
            dbg_put("gr-cavatar-rm", cui_last_rect(ui));
        }
    }
    build_picker(ui, false, 220);
    if (tried && !npick) hint(ui, TR(groupCreateInvalidMembers));
    bool busy = bridge_gr_op_running(g_ui.b, BGR_OP_CREATE);
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_top = 8, .pad_bottom = 16, .gap = 10, .justify = CUI_JUSTIFY_END) {
        if (btn(ui, "gr-ccancel", TR(groupCancel), NULL, UI_BTN_TEXT, false)) pop();
        if (btn(ui, "gr-csubmit", TR(groupCreateSubmit), NULL, UI_BTN_ACCENT, busy || nc > BRIDGE_GROUP_NAME_MAX || desc_bad)) {
            tried = true;
            if (nc >= 1 && npick > 0 &&
                !bridge_group_create(g_ui.b, cname, cdesc, (const char *const *)pick, npick, cavatar[0] ? cavatar : NULL))
                overlay_toast(TR(groupFailureUnexpected), 0);
        }
    }
}

/* ------------------------------------------------------------------ 群管理首页 */
static void build_manage(cui_ctx *ui) {
    const vm_profile *pf = bridge_profile(g_ui.b);
    cc_group_policy p = pol();
    const vm_chat *c = bridge_find_chat(g_ui.b, g_room);
    grow_data h;
    memset(&h, 0, sizeof h);
    bridge_copy_utf8(h.title, sizeof h.title, c && c->name ? c->name : g_name);
    bridge_copy_utf8(h.av_name, sizeof h.av_name, h.title);
    h.av = chat_av(g_room, 1);
    int members = pf->member_count > 0 ? pf->member_count : c ? c->members : 0;
    if (p.role != BRIDGE_ROLE_UNKNOWN)
        TRF(h.sub, v4GrpManageMeta, UI_ARG_INT("count", members), UI_ARG_STR("role", role_label(p.role)));
    else bridge_copy_utf8(h.sub, sizeof h.sub, TR(groupLoading));
    grow(ui, "gr-m-head", &h);
    if (p.role == BRIDGE_ROLE_UNKNOWN) {   /* 群资料还没到：按无权限，只列只读项 */
        if (pf->state == VM_LOAD_FAILED && btn(ui, "gr-m-retry", TR(groupRetry), "dpRefresh", UI_BTN_TEXT, false)) bridge_profile_load(g_ui.b);
    }
    cui_box(ui, .width = CUI_FILL, .height = CUI_PX(8), .bg = P.bg2) {}
    {
    int dbg0 = ndbg;
    cui_scroll(ui, .id = "gr-m-scroll", .width = CUI_FILL, .height = CUI_PX(avail_h(ui, 100, 470))) cui_column(ui, .width = CUI_FILL) {
        grow_data d;
        if (p.can_edit_info) {
            act_row(&d, TR(v4GrpEdit), "pencil");
            if (grow(ui, "act:edit", &d)) go(GR_SCR_EDIT, GR_SCR_MANAGE);
        }
        act_row(&d, TR(groupAnnouncementTitle), "dpMega");
        bridge_copy_utf8(d.sub, sizeof d.sub, pf->announcement ? pf->announcement : TR(v4GrpAnnUnset));
        if (grow(ui, "act:ann", &d)) go(GR_SCR_ANN, GR_SCR_MANAGE);
        act_row(&d, TR(v4GrpRulesRow), "dpRules");
        if (grow(ui, "act:rules", &d)) go(GR_SCR_RULES, GR_SCR_MANAGE);
        act_row(&d, TR(v4GrpMembersRow), "users");
        TRF(d.sub, v4GrpMembersCount, UI_ARG_INT("count", members));
        if (grow(ui, "act:members", &d)) go(GR_SCR_MEMBERS, GR_SCR_MANAGE);
        if (p.can_invite) {
            act_row(&d, TR(groupAddMembers), "userPlus");
            if (grow(ui, "act:add", &d)) go(GR_SCR_ADD, GR_SCR_MANAGE);
        }
        if (p.can_manage) {
            act_row(&d, TR(v4GrpInviteLinks), "link");
            if (grow(ui, "act:links", &d)) go(GR_SCR_LINKS, GR_SCR_MANAGE);
            act_row(&d, TR(groupreqManageTitle), "dpList");
            bridge_copy_utf8(d.sub, sizeof d.sub, TR(groupreqTabRequests));
            if (grow(ui, "act:reqs", &d)) go(GR_SCR_REQS, GR_SCR_MANAGE);
            act_row(&d, TR(groupreqTabLogs), "clock");
            if (grow(ui, "act:logs", &d)) go(GR_SCR_LOGS, GR_SCR_MANAGE);
            act_row(&d, TR(groupBansTitle), "dpBan");
            bridge_copy_utf8(d.sub, sizeof d.sub, TR(groupBansEntryHint));
            if (grow(ui, "act:bans", &d)) go(GR_SCR_BANS, GR_SCR_MANAGE);
            act_row(&d, TR(v4GrpSecPermissions), "shield");
            bridge_copy_utf8(d.sub, sizeof d.sub, TR(v4GrpManageHint));
            if (grow(ui, "act:perms", &d)) go(GR_SCR_PERMS, GR_SCR_MANAGE);
        } else if (p.role != BRIDGE_ROLE_UNKNOWN) hint(ui, TR(v4GrpAdminOnlyBody));
        if (p.can_transfer) {
            act_row(&d, TR(groupActionTransfer), "user");
            if (grow(ui, "act:transfer", &d)) go(GR_SCR_TRANSFER, GR_SCR_MANAGE);
        }
        bool busy = bridge_gr_busy(g_ui.b, g_room);
        if (p.role != BRIDGE_ROLE_OWNER) {
            act_row(&d, TR(v4GrpLeave), "logout");
            d.danger = true;
            if (grow(ui, "act:leave", &d) && !busy) confirm(CF_LEAVE, g_room, h.title);
        }
        if (p.can_dissolve) {
            act_row(&d, TR(v4GrpDissolve), "trash");
            d.danger = true;
            if (grow(ui, "act:dissolve", &d) && !busy) confirm(CF_DISSOLVE, g_room, h.title);
        }
    }
    dbg_clip_from(dbg0, cui_get_rect(ui, cui_make_id(ui, "gr-m-scroll")));
        dbg_put("@scroll", cui_get_rect(ui, cui_make_id(ui, "gr-m-scroll")));   /* 场景用：看不到的行先滚到 */
    }
}

/* ------------------------------------------------------------------ 群资料编辑 */
static void build_edit(cui_ctx *ui) {
    const vm_profile *pf = bridge_profile(g_ui.b);
    const vm_chat *c = bridge_find_chat(g_ui.b, g_room);
    if (strcmp(edit_for, g_room) != 0) {   /* 进来时带上当前值 */
        bridge_copy_utf8(ename, sizeof ename, c && c->name ? c->name : g_name);
        bridge_copy_utf8(edesc, sizeof edesc, pf->description ? pf->description : "");
        bridge_copy_utf8(edit_for, sizeof edit_for, g_room);
    }
    int nc = bridge_group_text_chars(ename), dc = bridge_group_text_chars(edesc);
    bool name_bad = nc < 1 || nc > BRIDGE_GROUP_NAME_MAX, desc_bad = dc > BRIDGE_GROUP_DESC_MAX;
    char nerr[128] = "", derr[128] = "";
    if (name_bad) TRF(nerr, groupNameInvalid, UI_ARG_INT("max", BRIDGE_GROUP_NAME_MAX));
    if (desc_bad) TRF(derr, groupdirJoinMessageTooLong, UI_ARG_INT("max", BRIDGE_GROUP_DESC_MAX));
    hint(ui, TR(v4GrpEditHint));
    input(ui, "gr-ename", ename, sizeof ename, TR(v4GrpNameField), TR(v4GrpNamePlaceholder), name_bad ? nerr : NULL, true);
    counter(ui, nc, BRIDGE_GROUP_NAME_MAX);
    input(ui, "gr-edesc", edesc, sizeof edesc, TR(v4GrpDescField), TR(v4GrpDescPlaceholder), desc_bad ? derr : NULL, false);
    counter(ui, dc, BRIDGE_GROUP_DESC_MAX);
    char akey[300];
    snprintf(akey, sizeof akey, "%s", g_room);
    bool av_busy = bridge_gr_op_running(g_ui.b, BGR_OP_AVATAR);
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_top = 6) {
        if (btn(ui, "gr-eavatar", av_busy ? TR(groupAvatarBusy) : TR(groupAvatarChange), "camera", UI_BTN_TEXT, av_busy)) {
            char p[1024] = "";
            pick_avatar(p, sizeof p);
            if (p[0] && !bridge_group_avatar(g_ui.b, g_room, p)) overlay_toast(TR(groupAvatarBusy), 0);
        }
    }
    bool busy = bridge_gr_op_running(g_ui.b, BGR_OP_UPDATE);
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_top = 8, .pad_bottom = 16, .gap = 10, .justify = CUI_JUSTIFY_END) {
        if (btn(ui, "gr-ecancel", TR(groupCancel), NULL, UI_BTN_TEXT, false)) pop();
        if (btn(ui, "gr-esave", TR(v4GrpSave), NULL, UI_BTN_ACCENT, busy || name_bad || desc_bad)) {
            const char *old_name = c && c->name ? c->name : "";
            const char *old_desc = pf->description ? pf->description : "";
            const char *nn = strcmp(ename, old_name) != 0 ? ename : NULL, *nd = strcmp(edesc, old_desc) != 0 ? edesc : NULL;
            if (!nn && !nd) pop();   /* 没改：直接回去 */
            else if (!bridge_group_update(g_ui.b, g_room, nn, nd)) overlay_toast(TR(groupFailureUnexpected), 0);
        }
    }
}

/* ------------------------------------------------------------------ 公告 */
static void build_ann(cui_ctx *ui) {
    const vm_profile *pf = bridge_profile(g_ui.b);
    cc_group_policy p = pol();
    if (!p.can_edit_info) {
        if (pf->announcement) hint(ui, pf->announcement);
        else empty_box(ui, "gr-ann-empty", "dpMega", TR(groupAnnouncementEmpty), TR(v4GrpAnnEmptyMember));
        return;
    }
    if (!ann_loaded) {
        bridge_copy_utf8(ann, sizeof ann, pf->announcement ? pf->announcement : "");
        ann_loaded = true;
    }
    if (!pf->announcement) hint(ui, TR(v4GrpAnnEmptyAdmin));
    int n = bridge_group_text_chars(ann);
    bool over = n > BRIDGE_GROUP_ANN_MAX;
    char err[128] = "";
    if (over) TRF(err, groupdirJoinMessageTooLong, UI_ARG_INT("max", BRIDGE_GROUP_ANN_MAX));   /* 缺公告专用文案 */
    else if (tried && n < 1) bridge_copy_utf8(err, sizeof err, TR(groupAnnouncementBlank));
    input(ui, "gr-ann", ann, sizeof ann, TR(groupAnnouncementEdit), TR(groupAnnouncementHint), err[0] ? err : NULL, true);
    counter(ui, n, BRIDGE_GROUP_ANN_MAX);
    bool busy = bridge_gr_op_running(g_ui.b, BGR_OP_ANNOUNCE) || bridge_gr_op_running(g_ui.b, BGR_OP_ANN_DELETE);
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_top = 8, .pad_bottom = 16, .gap = 10, .justify = CUI_JUSTIFY_END) {
        if (pf->announcement && btn(ui, "gr-ann-clear", TR(groupAnnouncementClear), NULL, UI_BTN_DANGER, busy)) confirm(CF_ANN_CLEAR, g_room, "");
        if (btn(ui, "gr-ann-pub", TR(v4GrpAnnPublishBtn), NULL, UI_BTN_ACCENT, busy || over)) {
            tried = true;
            if (n >= 1 && !bridge_group_announce(g_ui.b, g_room, ann)) overlay_toast(TR(groupFailureUnexpected), 0);
        }
    }
}

/* ------------------------------------------------------------------ 群规 */
static void build_rules(cui_ctx *ui) {
    const vm_glist *l = bridge_gr_list(g_ui.b, BGR_L_RULES);
    cc_group_policy p = pol();
    if (p.can_manage) {
        grow_data d;
        act_row(&d, TR(groupruleAdd), "plus");
        d.accent_title = true;
        if (grow(ui, "act:rule-add", &d)) {
            rid[0] = rtitle[0] = rcontent[0] = 0;
            go(GR_SCR_RULE_EDIT, GR_SCR_RULES);
        }
    }
    if (l->state != VM_LOAD_READY) {
        if (state_box(ui, "gr-rules-state", l->state == VM_LOAD_NONE ? VM_LOAD_LOADING : l->state, TR(groupreqLogsLoading), TR(groupruleLoadFailed)))
            bridge_gr_list_load(g_ui.b, BGR_L_RULES, false);
        return;
    }
    if (!l->count) {
        empty_box(ui, "gr-rules-empty", "dpRules", p.can_manage ? TR(groupruleEmpty) : TR(groupruleEmptyMember),
                  p.can_manage ? TR(v4GrpXRulesEmptyAdmin) : NULL);
        return;
    }
    {
    int dbg0 = ndbg;
    cui_scroll(ui, .id = "gr-rules", .width = CUI_FILL, .height = CUI_PX(MIN(56.0f * (float)l->count + 8, avail_h(ui, 70, 380.0f)))) cui_column(ui, .width = CUI_FILL) {
        for (int i = 0; i < l->count; i++) {
            const vm_grule *x = &l->rules[i];
            if (!x->active && !p.can_manage) continue;
            cui_push_id(ui, x->id);
            grow_data d;
            act_row(&d, x->title ? x->title : "", "dpRules");
            bridge_copy_utf8(d.sub, sizeof d.sub, x->content ? x->content : "");
            if (!x->active) bridge_copy_utf8(d.tag, sizeof d.tag, TR(groupruleInactive));
            char id[300], bid[300];
            snprintf(id, sizeof id, "rule:%s", x->id);
            bool busy = bridge_gr_busy(g_ui.b, x->id);
            cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .pad_right = 16, .gap = 4) {
                grow(ui, id, &d);
                if (p.can_manage) {
                    snprintf(bid, sizeof bid, "ruleed:%s", x->id);
                    if (btn(ui, bid, TR(groupruleEdit), NULL, UI_BTN_TEXT, busy)) {
                        bridge_copy_utf8(rid, sizeof rid, x->id);
                        bridge_copy_utf8(rtitle, sizeof rtitle, x->title ? x->title : "");
                        bridge_copy_utf8(rcontent, sizeof rcontent, x->content ? x->content : "");
                        go(GR_SCR_RULE_EDIT, GR_SCR_RULES);
                    }
                    snprintf(bid, sizeof bid, "ruledel:%s", x->id);
                    if (btn(ui, bid, TR(groupruleDelete), NULL, UI_BTN_DANGER, busy)) confirm(CF_RULE_DEL, x->id, x->title ? x->title : "");
                }
            }
            cui_pop_id(ui);
        }
    }
    dbg_clip_from(dbg0, cui_get_rect(ui, cui_make_id(ui, "gr-rules")));
        dbg_put("@scroll", cui_get_rect(ui, cui_make_id(ui, "gr-rules")));   /* 场景用：看不到的行先滚到 */
    }
}
static void build_rule_edit(cui_ctx *ui) {
    int tc = bridge_group_text_chars(rtitle);
    bool tbad = tc > BRIDGE_GROUP_RULE_TITLE_MAX || (tried && tc < 1), cbad = tried && bridge_group_text_chars(rcontent) < 1;
    char terr[128] = "";
    if (tc > BRIDGE_GROUP_RULE_TITLE_MAX) TRF(terr, groupdirJoinMessageTooLong, UI_ARG_INT("max", BRIDGE_GROUP_RULE_TITLE_MAX));
    else if (tbad) bridge_copy_utf8(terr, sizeof terr, TR(groupruleTitleEmpty));
    input(ui, "gr-rtitle", rtitle, sizeof rtitle, TR(groupruleTitleLabel), NULL, tbad ? terr : NULL, true);
    counter(ui, tc, BRIDGE_GROUP_RULE_TITLE_MAX);
    input(ui, "gr-rcontent", rcontent, sizeof rcontent, TR(groupruleContentLabel), NULL, cbad ? TR(groupruleContentEmpty) : NULL, false);
    char key[80];
    snprintf(key, sizeof key, "%s", rid[0] ? rid : "new");
    bool busy = bridge_gr_busy(g_ui.b, key);
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_top = 8, .pad_bottom = 16, .gap = 10, .justify = CUI_JUSTIFY_END) {
        if (btn(ui, "gr-rcancel", TR(groupCancel), NULL, UI_BTN_TEXT, false)) pop();
        if (btn(ui, "gr-rsave", TR(v4GrpSave), NULL, UI_BTN_ACCENT, busy || tc > BRIDGE_GROUP_RULE_TITLE_MAX)) {
            tried = true;
            if (tc >= 1 && bridge_group_text_chars(rcontent) >= 1 && !bridge_group_rule_save(g_ui.b, g_room, rid[0] ? rid : NULL, rtitle, rcontent))
                overlay_toast(TR(groupFailureUnexpected), 0);
        }
    }
}

/* ------------------------------------------------------------------ 成员 */
typedef struct { const vm_member *const *items; bool show_mute; } mb_paint;
static void member_row(grow_data *d, const vm_member *m, bool show_mute) {
    memset(d, 0, sizeof *d);
    const char *self = bridge_self_id(g_ui.b);
    const char *nm = m->name ? m->name : m->id ? m->id : "";
    if (self && m->id && !strcmp(self, m->id)) snprintf(d->title, sizeof d->title, "%s%s", nm, TR(groupSelfMarker));
    else bridge_copy_utf8(d->title, sizeof d->title, nm);
    bridge_copy_utf8(d->av_name, sizeof d->av_name, nm);
    d->av = m->av ? m->av : 1;
    d->avs = m->avs;
    if (m->username) {
        d->sub[0] = '@';
        bridge_copy_utf8(d->sub + 1, sizeof d->sub - 1, m->username);
    }
    int64_t until = 0;
    if (show_mute && bridge_gr_muted(g_ui.b, m->id, &until)) {
        char t[96];
        if (!until) bridge_copy_utf8(t, sizeof t, TR(groupMemberMutedForever));
        else {
            char tm[64];
            fmt_time(until, tm, sizeof tm);
            TRF(t, groupMemberMutedUntil, UI_ARG_STR("time", tm));
        }
        bridge_copy_utf8(d->sub, sizeof d->sub, t);
        d->sub_danger = true;
    }
    if (m->role == BRIDGE_ROLE_OWNER || m->role == BRIDGE_ROLE_ADMIN) {
        bridge_copy_utf8(d->tag, sizeof d->tag, role_label(m->role));
        d->tag_accent = true;
    }
}
static void paint_member(cui_ctx *ui, int index, cui_rect r, bool hovered, void *user) {
    const mb_paint *pd = user;
    grow_data d;
    member_row(&d, pd->items[index], pd->show_mute);
    d.hovered = hovered;
    paint_grow(ui, r, &d);
}
/* 成员资料与加好友的权限（同 Android resolveGroupMemberTap + 群设置）：
 * 受限（后台“群成员资料仅群主/管理员可见”开、不是自己、不是好友、双方都不是管理）→ 给提示；
 * 查看资料：不是自己，群主 / 管理员可看任何人，普通成员仅在“成员可直接联系管理员”开时看群主 / 管理员；
 * 加好友：不是自己、还不是好友，群主 / 管理员可以，普通成员需“成员可互加好友”开且“加好友需管理员审批”关 */
typedef struct { bool restricted, view, add; } mm_perm;
static mm_perm member_perm(const vm_member *m) {
    mm_perm r = { false, false, false };
    const char *self = bridge_self_id(g_ui.b);
    if (!m->id || (self && !strcmp(self, m->id)) || !bridge_friends_supported(g_ui.b)) return r;
    cc_group_policy p = pol();
    bool mgr = p.can_manage, target_mgr = m->role == BRIDGE_ROLE_OWNER || m->role == BRIDGE_ROLE_ADMIN;
    bool is_friend = bridge_friend_find(g_ui.b, m->id) != NULL;
    if (bridge_member_profile_admin_only(g_ui.b) && !is_friend && !mgr && !target_mgr) {
        r.restricted = true;
        return r;
    }
    r.view = mgr || is_friend || (p.settings_known && p.member_can_contact_admins && target_mgr);
    r.add = !is_friend && (mgr || (p.settings_known && p.member_can_add_friends && !p.require_admin_to_add_friends));
    return r;
}
static void member_menu(const vm_member *m, cui_rect anchor) {
    unsigned a = bridge_group_member_actions(g_ui.b, g_room, m->id);
    mm_perm mp = member_perm(m);
    if (!a && mp.restricted) {
        overlay_toast(TR(groupMemberProfileRestricted), 0);
        return;
    }
    bool can_msg = bridge_group_can_message_member(g_ui.b, g_room, m->id, m->role);
    if (!a && !mp.view && !mp.add && !can_msg) return;
    bridge_copy_utf8(mm_id, sizeof mm_id, m->id);
    bridge_copy_utf8(mm_name, sizeof mm_name, m->name ? m->name : m->id);
    bridge_copy_utf8(mm_user, sizeof mm_user, m->username ? m->username : "");
    mm_can_add = mp.add;
    mm_can_msg = can_msg;
    static ov_item it[10], sub[5];
    static char subl[5][48];
    int n = 0;
    if (mp.view) it[n++] = (ov_item){ .label = TR(groupMemberViewProfile), .icon = "user", .id = MA_PROFILE };
    if (can_msg) it[n++] = (ov_item){ .label = TR(contactsSendMessage), .icon = "chats", .id = MA_MESSAGE };
    if (mp.add) it[n++] = (ov_item){ .label = TR(v4ContactsAddFriend), .icon = "userPlus", .id = MA_ADDFRIEND };
    if (a & CC_GROUP_ACT_APPOINT_ADMIN) it[n++] = (ov_item){ .label = TR(groupActionAppoint), .icon = "shield", .id = MA_APPOINT };
    if (a & CC_GROUP_ACT_REVOKE_ADMIN) it[n++] = (ov_item){ .label = TR(groupActionDemote), .icon = "shield", .id = MA_DEMOTE };
    if (a & CC_GROUP_ACT_MUTE) {
        if (bridge_gr_muted(g_ui.b, m->id, NULL)) it[n++] = (ov_item){ .label = TR(groupActionUnmute), .icon = "bell", .id = MA_UNMUTE };
        else {
            bridge_copy_utf8(subl[0], sizeof subl[0], TR(groupMuteHours1));
            bridge_copy_utf8(subl[1], sizeof subl[1], TR(groupMuteHours24));
            bridge_copy_utf8(subl[2], sizeof subl[2], TR(groupMuteHours168));
            bridge_copy_utf8(subl[3], sizeof subl[3], TR(v4GrpExpMonth));
            bridge_copy_utf8(subl[4], sizeof subl[4], TR(groupMuteForever));
            static const int ids[5] = { MA_MUTE_1, MA_MUTE_24, MA_MUTE_168, MA_MUTE_720, MA_MUTE_0 };
            for (int i = 0; i < 5; i++) sub[i] = (ov_item){ .label = subl[i], .id = ids[i] };
            it[n++] = (ov_item){ .label = TR(groupActionMute), .icon = "mute", .flags = OV_ITEM_SUBMENU, .sub = sub, .sub_n = 5 };
        }
    }
    if (a & CC_GROUP_ACT_TRANSFER) it[n++] = (ov_item){ .label = TR(groupActionTransfer), .icon = "user", .id = MA_TRANSFER };
    if (a & CC_GROUP_ACT_BAN) it[n++] = (ov_item){ .label = TR(groupActionBan), .icon = "dpBan", .id = MA_BAN, .flags = OV_ITEM_DANGER };
    if (a & CC_GROUP_ACT_REMOVE) it[n++] = (ov_item){ .label = TR(groupActionRemove), .icon = "dpUserMinus", .id = MA_REMOVE, .flags = OV_ITEM_DANGER };
    overlay_menu_around(TAG_GR_MEMBER, it, n, anchor, false, OV_ALIGN_END, 200);
}
/* 群里点某个成员（资料面板成员行、消息发送者头像 / 名字）：打开同一个成员菜单（发消息 / 查看资料 / 加好友 / 管理）。
 * 成员表里能找到的用表里的角色；找不到（面板还没加载）用 role_hint（消息里的 admin 标记给 BRIDGE_ROLE_ADMIN，否则 UNKNOWN） */
bool page_groups_member_menu(const char *room_id, const char *user_id, const char *name, const char *username, int role_hint, cui_rect anchor) {
    if (!bridge_groups_supported(g_ui.b) || !room_id || !room_id[0] || !user_id || !user_id[0]) return false;
    const vm_chat *c = bridge_find_chat(g_ui.b, room_id);
    if (!c || c->type != VM_ROOM_GROUP) return false;
    bridge_copy_utf8(g_room, sizeof g_room, room_id);
    bridge_copy_utf8(g_name, sizeof g_name, c->name ? c->name : room_id);
    vm_member tmp;
    memset(&tmp, 0, sizeof tmp);
    tmp.id = user_id;
    tmp.name = name;
    tmp.username = username;
    tmp.role = role_hint;
    const vm_profile *pf = bridge_profile(g_ui.b);
    const char *cur = bridge_current_room(g_ui.b);
    const vm_member *m = &tmp;
    if (cur && !strcmp(cur, room_id))
        for (int i = 0; i < pf->nmembers; i++)
            if (pf->members[i].id && !strcmp(pf->members[i].id, user_id)) { m = &pf->members[i]; break; }
    if (bridge_gr_busy(g_ui.b, user_id)) return true;
    member_menu(m, anchor);
    return true;
}
/* 成员列表（members：管理；transfer：选新群主） */
static void build_members(cui_ctx *ui, bool transfer) {
    const vm_profile *pf = bridge_profile(g_ui.b);
    cc_group_policy p = pol();
    if (transfer) hint(ui, TR(v4GrpTransferHint));
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 6) {
        ui_input(ui, "gr-mq", mq, sizeof mq, &(ui_input_opts){ .placeholder = TR(v4GrpMemberSearch) });
        dbg_put("gr-mq", cui_last_rect(ui));
    }
    if (pf->state != VM_LOAD_READY && !pf->nmembers) {
        if (state_box(ui, "gr-mb-state", pf->state == VM_LOAD_NONE ? VM_LOAD_LOADING : pf->state, TR(groupLoading), TR(groupLoadFailed)))
            bridge_profile_load(g_ui.b);
        return;
    }
    const char *self = bridge_self_id(g_ui.b);
    const vm_member **rows = cui_frame_alloc(ui, sizeof(vm_member *) * (size_t)(pf->nmembers + 1));
    int n = 0;
    int a, e;
    bridge_utf8_trim(mq, (int)strlen(mq), &a, &e);
    uint32_t dummy;
    (void)dummy;
    for (int i = 0; rows && i < pf->nmembers; i++) {
        const vm_member *m = &pf->members[i];
        if (!m->id) continue;
        if (transfer && self && !strcmp(self, m->id)) continue;
        if (e > a) {   /* 名字或 @用户名包含（不分大小写，同联系人搜索） */
            vm_user u = { .user_id = m->id, .display_name = m->name, .username = m->username };
            if (!bridge_user_match(&u, mq)) continue;
        }
        rows[n++] = m;
    }
    char head[64];
    TRF(head, v4GrpMembersSec, UI_ARG_INT("count", pf->member_count > 0 ? pf->member_count : pf->nmembers));
    section(ui, head);
    if (!transfer && p.can_manage) hint(ui, TR(v4GrpMembersHint));
    if (!n) {
        hint(ui, TR(groupMemberNoMatch));
        return;
    }
    float *hs = cui_frame_alloc(ui, sizeof(float) * (size_t)n);
    if (!hs) return;
    for (int i = 0; i < n; i++) hs[i] = 56;
    vlist_set_heights(&mb_v, hs, n);
    static mb_paint pd;
    pd.items = rows;
    pd.show_mute = p.can_manage;
    int hit = ui_vlist(ui, "gr-mb", &mb_v, &mb_vs, CUI_FILL, CUI_PX(MIN(56.0f * (float)n + 4, 340.0f)), paint_member, &pd, 112);
    cui_rect lr = cui_last_rect(ui);
    cui_rect hit_r = lr;
    for (int i = mb_vs.first; i >= 0 && i <= mb_vs.last && i < n; i++) {
        char nm[300];
        snprintf(nm, sizeof nm, "mb:%s", rows[i]->id);
        cui_rect rr = RECT(lr.x, lr.y + vlist_row_top(&mb_v, i) - mb_vs.scroll, lr.w, 56);
        if (i == hit) hit_r = rr;
        float y0 = MAX(rr.y, lr.y), y1 = MIN(rr.y + rr.h, lr.y + lr.h);   /* 中心可见的行（裁到列表内） */
        if (rr.y + rr.h / 2 >= lr.y && rr.y + rr.h / 2 <= lr.y + lr.h) dbg_put(nm, RECT(rr.x, y0, rr.w, y1 - y0));
    }
    if (hit < 0 || hit >= n) return;
    const vm_member *m = rows[hit];
    if (transfer) {
        if (bridge_group_member_actions(g_ui.b, g_room, m->id) & CC_GROUP_ACT_TRANSFER) confirm(CF_TRANSFER, m->id, m->name ? m->name : m->id);
        return;
    }
    if (!bridge_gr_busy(g_ui.b, m->id)) member_menu(m, hit_r);
}

/* ------------------------------------------------------------------ 添加成员 / 邀请 */
static void build_add(cui_ctx *ui) {
    cc_group_policy p = pol();
    bool add = p.can_manage;
    if (!add) hint(ui, TR(groupdirInviteHint));
    int cand = build_picker(ui, true, 240);
    int mc = bridge_group_text_chars(amsg);
    bool over = mc > BRIDGE_GROUP_NOTE_MAX;
    if (!add) {
        char err[128] = "";
        if (over) TRF(err, groupdirJoinMessageTooLong, UI_ARG_INT("max", BRIDGE_GROUP_NOTE_MAX));
        input(ui, "gr-amsg", amsg, sizeof amsg, TR(groupdirInviteMessage), NULL, over ? err : NULL, false);
        counter(ui, mc, BRIDGE_GROUP_NOTE_MAX);
    }
    if (tried && !npick) hint(ui, TR(groupdirInviteNoSelection));
    char key[300];
    snprintf(key, sizeof key, "%s", g_room);
    bool busy = bridge_gr_op_running(g_ui.b, BGR_OP_ADD) || bridge_gr_op_running(g_ui.b, BGR_OP_INVITE);
    char lab[64];
    if (add) TRF(lab, v4GrpAddSubmit, UI_ARG_INT("count", npick));
    else bridge_copy_utf8(lab, sizeof lab, TR(groupdirInviteSubmit));
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_top = 8, .pad_bottom = 16, .gap = 10, .justify = CUI_JUSTIFY_END) {
        if (btn(ui, "gr-acancel", TR(groupCancel), NULL, UI_BTN_TEXT, false)) pop();
        if (btn(ui, "gr-asubmit", lab, NULL, UI_BTN_ACCENT, busy || !cand || (!add && over))) {
            tried = true;
            if (npick && !bridge_group_add_members(g_ui.b, g_room, (const char *const *)pick, npick, add ? NULL : amsg))
                overlay_toast(TR(groupFailureUnexpected), 0);
        }
    }
}

/* ------------------------------------------------------------------ 邀请链接 */
static const int64_t EXP_S[5] = { 3600, 86400, 604800, 2592000, 0 };
static const int LIM_N[4] = { 0, 10, 50, 100 };
static void build_links(cui_ctx *ui) {
    const vm_glist *l = bridge_gr_list(g_ui.b, BGR_L_LINKS);
    char t[160];
    if (l->state != VM_LOAD_READY) {
        if (state_box(ui, "gr-links-state", l->state == VM_LOAD_NONE ? VM_LOAD_LOADING : l->state, TR(groupreqLogsLoading), TR(v4GrpLinksLoadFailed)))
            bridge_gr_list_load(g_ui.b, BGR_L_LINKS, false);
        return;
    }
    TRF(t, v4GrpLinkLimit, UI_ARG_INT("max", l->max_links > 0 ? l->max_links : 20));
    hint(ui, t);
    int active = 0;
    for (int i = 0; i < l->count; i++) active += l->links[i].status == VM_GLINK_ACTIVE;
    if (!active) empty_box(ui, "gr-links-empty", "link", TR(v4GrpNoLink), TR(v4GrpNoLinkBody));
    else cui_scroll(ui, .id = "gr-links", .width = CUI_FILL, .height = CUI_PX(MIN(56.0f * (float)active + 8, 230.0f))) cui_column(ui, .width = CUI_FILL) {
        for (int i = 0; i < l->count; i++) {
            const vm_glink *x = &l->links[i];
            if (x->status != VM_GLINK_ACTIVE) continue;   /* 失效的不列（重置后旧码作废） */
            cui_push_id(ui, x->id);
            grow_data d;
            act_row(&d, x->url[0] ? x->url : x->id, "link");
            char uses[96], exp[96];
            if (x->max_uses) TRF(uses, v4GrpLinkUses, UI_ARG_INT("used", x->used), UI_ARG_INT("max", x->max_uses));
            else TRF(uses, v4GrpLinkUsesUnlimited, UI_ARG_INT("used", x->used));
            if (x->expires_ms) {
                char tm[64];
                fmt_time(x->expires_ms, tm, sizeof tm);
                TRF(exp, v4GrpLinkExpiresAt, UI_ARG_STR("time", tm));
            } else bridge_copy_utf8(exp, sizeof exp, TR(v4GrpLinkForever));
            snprintf(d.sub, sizeof d.sub, "%s · %s", uses, exp);
            if (x->require_review) bridge_copy_utf8(d.tag, sizeof d.tag, TR(v4GrpLinkNeedsReview));
            bool busy = bridge_gr_busy(g_ui.b, x->id);
            char id[300], bid[300];
            snprintf(id, sizeof id, "link:%s", x->id);
            cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .pad_right = 12, .gap = 2) {
                grow(ui, id, &d);
                snprintf(bid, sizeof bid, "lkcopy:%s", x->id);
                if (ui_icon_button(ui, bid, "copy", TR(v4GrpCopyLink), false) && x->url[0]) {
                    ed_clipboard cb = ui_clipboard(ui);
                    if (cb.set_text) cb.set_text(cb.user, x->url);
                    overlay_toast(TR(v4GrpLinkCopied), 0);
                }
                dbg_put(bid, cui_last_rect(ui));
                snprintf(bid, sizeof bid, "lkqr:%s", x->id);
                if (ui_icon_button(ui, bid, "qr", TR(v4GrpQr), !x->url[0])) {   /* 群二维码：内容为邀请链接 */
                    const vm_chat *gc = bridge_find_chat(g_ui.b, g_room);
                    page_qrcode_show(TR(v4GrpQr), gc && gc->name ? gc->name : g_name, x->url, TR(v4GrpQrHint));
                }
                dbg_put(bid, cui_last_rect(ui));
                snprintf(bid, sizeof bid, "lkreset:%s", x->id);
                if (ui_icon_button(ui, bid, "dpRefresh", TR(v4GrpResetLink), busy)) confirm(CF_LINK_RESET, x->id, "");
                dbg_put(bid, cui_last_rect(ui));
                snprintf(bid, sizeof bid, "lkdel:%s", x->id);
                if (ui_icon_button(ui, bid, "trash", TR(v4GrpDeleteLink), busy)) confirm(CF_LINK_DEL, x->id, "");
                dbg_put(bid, cui_last_rect(ui));
            }
            cui_pop_id(ui);
        }
    }
    section(ui, TR(v4GrpLinkSettings));
    hint(ui, TR(v4GrpSettingsNewOnly));
    const char *exps[5] = { TR(v4GrpExpHour), TR(v4GrpExpDay), TR(v4GrpExpWeek), TR(v4GrpExpMonth), TR(v4GrpExpForever) };
    const char *lims[4] = { TR(v4GrpLimitNone), "10", "50", "100" };
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 6, .gap = 8, .align = CUI_ALIGN_CENTER) {
        cui_text_ex(ui, TR(v4GrpExpiry), &(cui_text_opts){ .font = F_REG, .size = 13, .color = P.text2 });
        ui_segmented(ui, "gr-lk-exp", exps, 5, &lk_exp, NULL, CUI_FILL);
        dbg_put("gr-lk-exp", cui_last_rect(ui));
    }
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 6, .gap = 8, .align = CUI_ALIGN_CENTER) {
        cui_text_ex(ui, TR(v4GrpLimit), &(cui_text_opts){ .font = F_REG, .size = 13, .color = P.text2 });
        ui_segmented(ui, "gr-lk-lim", lims, 4, &lk_lim, NULL, CUI_FILL);
        dbg_put("gr-lk-lim", cui_last_rect(ui));
    }
    cc_group_policy p = pol();
    bool forced = p.join_approval_required;   /* 群开了入群审批：链接一律要审核 */
    cui_column(ui, .width = CUI_FILL, .pad_left = 12, .pad_right = 12) {
        bool rv = forced || lk_review;
        ui_switch_row(ui, "gr-lk-review", TR(v4GrpRequireReview), &rv, forced);
        if (!forced) lk_review = rv;
        dbg_put("gr-lk-review", cui_last_rect(ui));
    }
    if (forced) hint(ui, TR(v4GrpReviewForced));
    bool full = l->max_links > 0 && active >= l->max_links;
    char key[300];
    snprintf(key, sizeof key, "%s", g_room);
    bool busy = bridge_gr_op_running(g_ui.b, BGR_OP_LINK_CREATE);
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_top = 6, .pad_bottom = 16, .justify = CUI_JUSTIFY_END) {
        if (btn(ui, "gr-lk-create", TR(v4GrpCreateLink), "plus", UI_BTN_ACCENT, busy || full) &&
            !bridge_group_link_create(g_ui.b, g_room, EXP_S[lk_exp < 0 || lk_exp > 4 ? 4 : lk_exp], LIM_N[lk_lim < 0 || lk_lim > 3 ? 0 : lk_lim],
                                      forced || lk_review))
            overlay_toast(TR(groupFailureUnexpected), 0);
    }
}

/* ------------------------------------------------------------------ 入群申请 / 入群审核 */
static void build_reqs(cui_ctx *ui) {
    int which = rqtab ? BGR_L_APPROVALS : BGR_L_JOINREQS;
    const vm_glist *jl = bridge_gr_list(g_ui.b, BGR_L_JOINREQS), *al = bridge_gr_list(g_ui.b, BGR_L_APPROVALS);
    int pj = 0, pa = 0;
    for (int i = 0; jl->state == VM_LOAD_READY && i < jl->count; i++) pj += jl->reqs[i].status == VM_GREQ_PENDING;
    for (int i = 0; al->state == VM_LOAD_READY && i < al->count; i++) pa += al->reqs[i].status == VM_GREQ_PENDING;
    char t0[64], t1[64];
    if (pj) snprintf(t0, sizeof t0, "%s (%d)", TR(groupreqTabRequests), pj);
    else bridge_copy_utf8(t0, sizeof t0, TR(groupreqTabRequests));
    if (pa) TRF(t1, groupreqTabInviteApprovalsBadge, UI_ARG_INT("count", pa));
    else bridge_copy_utf8(t1, sizeof t1, TR(groupreqTabInviteApprovals));
    const char *tabs[2] = { t0, t1 };
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 8) {
        ui_segmented(ui, "gr-rqtab", tabs, 2, &rqtab, NULL, CUI_FILL);
        dbg_put("gr-rqtab", cui_last_rect(ui));
    }
    const vm_glist *l = rqtab ? al : jl;
    if (l->state != VM_LOAD_READY) {
        if (state_box(ui, "gr-rq-state", l->state == VM_LOAD_NONE ? VM_LOAD_LOADING : l->state, TR(groupreqLogsLoading), TR(groupreqLoadFailed)))
            bridge_gr_list_load(g_ui.b, which, false);
        return;
    }
    hint(ui, rqtab ? TR(v4GrpXApprovalsHint) : TR(groupreqApprovedHint));
    int pend = rqtab ? pa : pj;
    if (aa_active && (scr != GR_SCR_REQS || strcmp(aa_room, g_room) != 0)) aa_clear();
    while (aa_at < aa_n && aa_which == which && bridge_group_review(g_ui.b, which, g_room, aa_ids[aa_at], true, NULL)) aa_at++;
    if (aa_at < aa_n && aa_which == which && !bridge_gr_busy(g_ui.b, aa_ids[aa_at]) && !bridge_gr_op_running(g_ui.b, BGR_OP_REVIEW)) {
        aa_at++;
        aa_fail++;   /* 被拒且没有在途的（不是在途满）：跳过这条，算失败 */
    }
    if (pend >= 2) {
        cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 6, .justify = CUI_JUSTIFY_END) {
            if (btn(ui, "rq-all", TR(v4GrpApproveAll), "check", UI_BTN_ACCENT, aa_active)) {
                sn_which = which;   /* 此刻的待处理申请做快照：确认后只提交这些 */
                bridge_copy_utf8(sn_room, sizeof sn_room, g_room);
                sn_n = 0;
                for (int i = 0; i < l->count && sn_n < AA_MAX; i++)
                    if (l->reqs[i].status == VM_GREQ_PENDING && l->reqs[i].id && strlen(l->reqs[i].id) < sizeof sn_ids[0])
                        bridge_copy_utf8(sn_ids[sn_n++], sizeof sn_ids[0], l->reqs[i].id);
                cf_count = sn_n;
                if (sn_n) confirm(CF_APPROVE_ALL, "all", "");
            }
        }
    }
    if (!pend) {
        empty_box(ui, "gr-rq-empty", "dpList", TR(groupreqRequestsEmpty), rqtab ? TR(v4GrpXApprovalsEmptyBody) : TR(v4GrpRequestsEmptyBody));
        return;
    }
    {
    int dbg0 = ndbg;
    cui_scroll(ui, .id = "gr-rq", .width = CUI_FILL, .height = CUI_PX(MIN(56.0f * (float)pend + 8, avail_h(ui, 110, 320.0f)))) cui_column(ui, .width = CUI_FILL) {
        for (int i = 0; i < l->count; i++) {
            const vm_greq *q = &l->reqs[i];
            if (q->status != VM_GREQ_PENDING) continue;
            cui_push_id(ui, q->id);
            grow_data d;
            memset(&d, 0, sizeof d);
            char nb[160];
            const char *nm = q->who_name ? q->who_name : name_of(q->who, nb, sizeof nb);
            bridge_copy_utf8(d.title, sizeof d.title, nm);
            bridge_copy_utf8(d.av_name, sizeof d.av_name, nm);
            d.av = bridge_user_av(q->who);
            char msg[240] = "";
            if (q->message) TRF(msg, groupreqMessage, UI_ARG_STR("text", q->message));
            if (q->by_name) {
                char by[160];
                TRF(by, v4GrpXInvitedBy, UI_ARG_STR("name", q->by_name));
                snprintf(d.sub, sizeof d.sub, "%s%s%s", by, msg[0] ? " · " : "", msg);
            } else bridge_copy_utf8(d.sub, sizeof d.sub, msg);
            bool busy = bridge_gr_busy(g_ui.b, q->id);
            char id[300], bid[300];
            snprintf(id, sizeof id, "rq:%s", q->id);
            cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .pad_right = 16, .gap = 6) {
                grow(ui, id, &d);
                snprintf(bid, sizeof bid, "rqno:%s", q->id);
                if (btn(ui, bid, TR(groupreqReject), NULL, UI_BTN_TEXT, busy)) confirm(CF_REJECT, q->id, nm);
                snprintf(bid, sizeof bid, "rqok:%s", q->id);
                if (btn(ui, bid, TR(groupreqApprove), NULL, UI_BTN_ACCENT, busy) && !bridge_group_review(g_ui.b, which, g_room, q->id, true, NULL))
                    overlay_toast(TR(groupFailureUnexpected), 0);
            }
            cui_pop_id(ui);
        }
    }
    dbg_clip_from(dbg0, cui_get_rect(ui, cui_make_id(ui, "gr-rq")));
        dbg_put("@scroll", cui_get_rect(ui, cui_make_id(ui, "gr-rq")));   /* 场景用：看不到的行先滚到 */
    }
}

/* ------------------------------------------------------------------ 操作日志 */
static const char *log_label(const char *type) {
    static const struct { const char *t; int key; } M[] = {
        { "add_members", I18N_groupreqOpAddMembers }, { "appoint_admin", I18N_groupreqOpAppointAdmin },
        { "create_invites", I18N_groupreqOpCreateInvites }, { "create_rule", I18N_groupreqOpCreateRule },
        { "delete_rule", I18N_groupreqOpDeleteRule }, { "disable_mute_all", I18N_groupreqOpDisableMuteAll },
        { "dissolve", I18N_groupreqOpDissolve }, { "enable_mute_all", I18N_groupreqOpEnableMuteAll }, { "mute_user", I18N_groupreqOpMuteUser },
        { "remove_admin", I18N_groupreqOpRemoveAdmin }, { "remove_member", I18N_groupreqOpRemoveMember },
        { "respond_invite", I18N_groupreqOpRespondInvite }, { "review_join", I18N_groupreqOpReviewJoin },
        { "transfer_owner", I18N_groupreqOpTransferOwner }, { "unmute_user", I18N_groupreqOpUnmuteUser },
        { "update_rule", I18N_groupreqOpUpdateRule }, { "update_settings", I18N_groupreqOpUpdateSettings },
    };
    for (size_t i = 0; type && i < sizeof M / sizeof M[0]; i++)
        if (!strcmp(type, M[i].t)) return ui_tr(M[i].key);
    return NULL;
}
static void build_logs(cui_ctx *ui) {
    const vm_glist *l = bridge_gr_list(g_ui.b, BGR_L_LOGS);
    hint(ui, TR(v4GrpXLogsHint));
    if (l->state != VM_LOAD_READY) {
        if (state_box(ui, "gr-logs-state", l->state == VM_LOAD_NONE ? VM_LOAD_LOADING : l->state, TR(groupreqLogsLoading), TR(groupreqLogsLoadFailed)))
            bridge_gr_list_load(g_ui.b, BGR_L_LOGS, false);
        return;
    }
    if (!l->count) {
        empty_box(ui, "gr-logs-empty", "clock", TR(groupreqLogsEmpty), TR(v4GrpXLogsEmptyBody));
        return;
    }
    {
    int dbg0 = ndbg;
    cui_scroll(ui, .id = "gr-logs", .width = CUI_FILL, .height = CUI_PX(MIN(56.0f * (float)l->count + 52, avail_h(ui, 16, 400.0f)))) cui_column(ui, .width = CUI_FILL) {
        for (int i = 0; i < l->count; i++) {
            const vm_glog *x = &l->logs[i];
            cui_push_id(ui, x->id);
            grow_data d;
            const char *lab = log_label(x->type);
            char other[160];
            if (!lab) {
                TRF(other, groupreqOpUnknown, UI_ARG_STR("type", x->type ? x->type : "?"));
                lab = other;
            }
            act_row(&d, lab, "clock");
            char nb[160], tm[64], op[240];
            fmt_time(x->at_ms, tm, sizeof tm);
            TRF(op, groupreqLogOperator, UI_ARG_STR("name", name_of(x->operator_id, nb, sizeof nb)), UI_ARG_STR("time", tm));
            if (x->target_id) {
                char tg[200], nb2[160];
                TRF(tg, groupreqLogTarget, UI_ARG_STR("name", name_of(x->target_id, nb2, sizeof nb2)));
                snprintf(d.sub, sizeof d.sub, "%s · %s", op, tg);
            } else bridge_copy_utf8(d.sub, sizeof d.sub, op);
            char id[300];
            snprintf(id, sizeof id, "log:%s", x->id);
            grow(ui, id, &d);
            cui_pop_id(ui);
        }
        if (l->has_more) {
            cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_CENTER, .pad_top = 4, .pad_bottom = 8) {
                if (btn(ui, "gr-logs-more", TR(groupreqLogsMore), NULL, UI_BTN_TEXT, false)) bridge_gr_list_load(g_ui.b, BGR_L_LOGS, true);
            }
        }
    }
    dbg_clip_from(dbg0, cui_get_rect(ui, cui_make_id(ui, "gr-logs")));
        dbg_put("@scroll", cui_get_rect(ui, cui_make_id(ui, "gr-logs")));   /* 场景用：看不到的行先滚到 */
    }
}

/* ------------------------------------------------------------------ 封禁名单（D15） */
static void fmt_full(int64_t ms, bool with_time, char *out, size_t cap) {   /* 带年份的本地时间：YYYY-MM-DD[ hh:mm] */
    time_t t = (time_t)(ms / 1000);
    struct tm tmv;
#ifdef _WIN32
    bool tm_ok = ms > 0 && localtime_s(&tmv, &t) == 0;
#else
    bool tm_ok = ms > 0 && localtime_r(&t, &tmv) != NULL;
#endif
    if (!tm_ok) {
        bridge_copy_utf8(out, cap, TR(v4GrpXLogsUndated));
        return;
    }
    if (with_time) snprintf(out, cap, "%04d-%02d-%02d %02d:%02d", tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min);
    else snprintf(out, cap, "%04d-%02d-%02d", tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday);
}
static void build_bans(cui_ctx *ui) {
    const vm_glist *l = bridge_gr_list(g_ui.b, BGR_L_BANS);
    static int seen_count = -1;   /* 上一帧的行数：行数变了的那一帧，“加载更多”行的位置还是旧的，不据此翻页 */
    hint(ui, TR(groupBansHint));
    if (l->state != VM_LOAD_READY) {
        seen_count = -1;
        if (state_box(ui, "gr-bans-state", l->state == VM_LOAD_NONE ? VM_LOAD_LOADING : l->state, TR(groupBansLoading), TR(groupBansLoadFailed)))
            bridge_gr_list_load(g_ui.b, BGR_L_BANS, false);
        return;
    }
    if (!l->count && !l->has_more) {
        empty_box(ui, "gr-bans-empty", "dpBan", TR(groupBansEmpty), TR(groupBansEmptyBody));
        return;
    }
    {
    int dbg0 = ndbg;
    cui_rect sr = cui_get_rect(ui, cui_make_id(ui, "gr-bans"));   /* 上一帧的滚动区位置 */
    cui_scroll(ui, .id = "gr-bans", .width = CUI_FILL, .height = CUI_PX(MIN(72.0f * (float)l->count + 52, avail_h(ui, 70, 400.0f)))) cui_column(ui, .width = CUI_FILL) {
        for (int i = 0; i < l->count; i++) {
            const vm_gban *x = &l->bans[i];
            cui_push_id(ui, x->user_id);
            grow_data d;
            memset(&d, 0, sizeof d);
            char nb[160];
            const char *nm = x->name ? x->name : name_of(x->user_id, nb, sizeof nb);
            bridge_copy_utf8(d.title, sizeof d.title, nm);
            bridge_copy_utf8(d.av_name, sizeof d.av_name, nm);
            d.av = bridge_user_av(x->user_id);
            if (x->reason) TRF(d.sub, groupBansReason, UI_ARG_STR("reason", x->reason));
            else bridge_copy_utf8(d.sub, sizeof d.sub, TR(groupBansNoReason));
            char tm[64];
            fmt_full(x->at_ms, true, tm, sizeof tm);
            char ex[96];   /* 到期 / 永久放在第三行最前（右侧标签会把名字和原因挤成省略号） */
            if (x->forever) bridge_copy_utf8(ex, sizeof ex, TR(groupBansPermanent));
            else {
                char ed[64];
                fmt_full(x->expires_ms, false, ed, sizeof ed);
                TRF(ex, groupBansUntil, UI_ARG_STR("time", ed));
            }
            char by[160];
            if (x->by_name) TRF(by, groupBansBy, UI_ARG_STR("name", x->by_name), UI_ARG_STR("time", tm));
            else TRF(by, groupBansAt, UI_ARG_STR("time", tm));
            snprintf(d.sub2, sizeof d.sub2, "%s · %s", ex, by);
            bool busy = bridge_gr_busy(g_ui.b, x->user_id);
            char id[300], bid[300];
            snprintf(id, sizeof id, "ban:%s", x->user_id);
            cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .pad_right = 16, .gap = 6) {
                grow(ui, id, &d);
                snprintf(bid, sizeof bid, "unban:%s", x->user_id);
                if (btn(ui, bid, TR(groupBansUnban), NULL, UI_BTN_TEXT, busy)) confirm(CF_UNBAN, x->user_id, nm);
            }
            cui_pop_id(ui);
        }
        if (l->has_more) {   /* 滚到底自动取下一页；失败后停在“点击重试”，不循环重试 */
            bool seen = false;
            cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_CENTER, .pad_top = 4, .pad_bottom = 8) {
                if (btn(ui, "gr-bans-more", l->more_failed ? TR(groupBansMoreFailed) : TR(groupBansLoadingMore), NULL, UI_BTN_TEXT, !l->more_failed))
                    bridge_gr_list_load(g_ui.b, BGR_L_BANS, true);
                cui_rect tr = cui_last_rect(ui);
                seen = tr.h > 0 && sr.h > 0 && tr.y < sr.y + sr.h && tr.y + tr.h > sr.y;
            }
            if (!l->more_failed && ((seen && seen_count == l->count) || !l->count)) bridge_gr_list_load(g_ui.b, BGR_L_BANS, true);
        }
        seen_count = l->count;
    }
    dbg_clip_from(dbg0, cui_get_rect(ui, cui_make_id(ui, "gr-bans")));
        dbg_put("@scroll", cui_get_rect(ui, cui_make_id(ui, "gr-bans")));   /* 场景用：看不到的行先滚到 */
    }
}

/* ------------------------------------------------------------------ 群权限 */
static void build_perms(cui_ctx *ui) {
    cc_group_policy p = pol();
    char key[300];
    snprintf(key, sizeof key, "%s", g_room);
    bool busy = bridge_gr_op_running(g_ui.b, BGR_OP_SETTINGS) || bridge_gr_op_running(g_ui.b, BGR_OP_MUTE_ALL);
    if (!p.settings_known) {
        hint(ui, TR(groupreqAccessLoadFailed));
        if (btn(ui, "gr-perm-retry", TR(groupRetry), "dpRefresh", UI_BTN_TEXT, false)) bridge_profile_load(g_ui.b);
        return;
    }
    struct { const char *id; int lab, hint_; bool v; int field; } rows[] = {
        { "perm:join", I18N_groupreqAccessJoinApproval, I18N_groupreqAccessJoinApprovalHint, p.join_approval_required, 0 },
        { "perm:invite", I18N_groupreqAccessMemberInvite, I18N_groupreqAccessMemberInviteHint, p.member_can_invite, 1 },
        { "perm:invreview", I18N_groupreqAccessInviteApproval, I18N_groupreqAccessInviteApprovalHint, p.invite_requires_approval, 2 },
        { "perm:pin", I18N_groupreqAccessMemberPin, I18N_groupreqAccessMemberPinHint, p.member_can_pin_messages, 3 },
        { "perm:poll", I18N_groupreqAccessMemberPoll, I18N_groupreqAccessMemberPollHint, p.member_can_create_polls, 4 },
        { "perm:contact", I18N_groupreqAccessMemberContactAdmins, I18N_groupreqAccessMemberContactAdminsHint, p.member_can_contact_admins, 5 },
        { "perm:addfriends", I18N_groupreqAccessMemberAddFriends, I18N_groupreqAccessMemberAddFriendsHint, p.member_can_add_friends, 6 },
        { "perm:adminadd", I18N_groupreqAccessRequireAdminAddFriends, I18N_groupreqAccessRequireAdminAddFriendsHint, p.require_admin_to_add_friends, 7 },
    };
    {
    int dbg0 = ndbg;
    cui_scroll(ui, .id = "gr-perms", .width = CUI_FILL, .height = CUI_PX(avail_h(ui, 90, 470))) cui_column(ui, .width = CUI_FILL) {
        for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
            bool v = rows[i].v;
            cui_column(ui, .width = CUI_FILL, .pad_left = 12, .pad_right = 12) {
                if (ui_switch_row(ui, rows[i].id, ui_tr(rows[i].lab), &v, busy)) {
                    cc_group_settings_in in;
                    cc_group_settings_in_init(&in);
                    int *f[8] = { &in.join_approval_required, &in.member_can_invite, &in.invite_requires_approval, &in.member_can_pin_messages,
                                  &in.member_can_create_polls, &in.member_can_contact_admins, &in.member_can_add_friends,
                                  &in.require_admin_to_add_friends };
                    *f[rows[i].field] = v ? 1 : 0;
                    if (!bridge_group_settings(g_ui.b, g_room, &in)) overlay_toast(TR(groupFailureUnexpected), 0);
                }
                dbg_put(rows[i].id, cui_last_rect(ui));
            }
            hint(ui, ui_tr(rows[i].hint_));
        }
        bool gm = p.global_mute_enabled;
        cui_column(ui, .width = CUI_FILL, .pad_left = 12, .pad_right = 12) {
            if (ui_switch_row(ui, "perm:gmute", TR(groupGlobalMuteLabel), &gm, busy) && !bridge_group_mute_all(g_ui.b, g_room, gm))
                overlay_toast(TR(groupFailureUnexpected), 0);
            dbg_put("perm:gmute", cui_last_rect(ui));
        }
        hint(ui, TR(groupGlobalMuteHint));
    }
    dbg_clip_from(dbg0, cui_get_rect(ui, cui_make_id(ui, "gr-perms")));
        dbg_put("@scroll", cui_get_rect(ui, cui_make_id(ui, "gr-perms")));   /* 场景用：看不到的行先滚到 */
    }
}

/* ------------------------------------------------------------------ 确认框 */
static void confirm(int kind, const char *id, const char *name) {
    cf_kind = kind;
    bridge_copy_utf8(cf_id, sizeof cf_id, id);
    bridge_copy_utf8(cf_name, sizeof cf_name, name);
    static char title[300];
    ov_dialog d = { .danger = true };
    switch (kind) {
    case CF_LEAVE:
        TRF(title, v4GrpLeaveTitle, UI_ARG_STR("name", name));
        d = (ov_dialog){ .title = title, .body = TR(v4GrpLeaveBody), .ok = TR(v4GrpLeave), .icon = "logout", .danger = true };
        break;
    case CF_OWNER_LEAVE:   /* 群主不能直接退：先转让或解散 */
        TRF(title, v4GrpLeaveTitle, UI_ARG_STR("name", name));
        d = (ov_dialog){ .title = title, .body = TR(v4GrpOwnerLeaveBody), .ok = TR(v4GrpGoDissolve), .icon = "logout", .danger = true };
        break;
    case CF_DISSOLVE:
        TRF(title, v4GrpDissolveTitle, UI_ARG_STR("name", name));
        d = (ov_dialog){ .title = title, .body = TR(v4GrpDissolveBody), .ok = TR(v4GrpDissolve), .icon = "trash", .danger = true };
        break;
    case CF_TRANSFER:
        TRF(title, groupTransferTitle, UI_ARG_STR("name", name));
        d = (ov_dialog){ .title = title, .body = TR(groupTransferBody), .ok = TR(groupActionTransfer), .icon = "user", .danger = true };
        break;
    case CF_REMOVE:
        TRF(title, groupRemoveTitle, UI_ARG_STR("name", name));
        d = (ov_dialog){ .title = title, .body = TR(groupRemoveBody), .ok = TR(groupActionRemove), .icon = "dpUserMinus", .danger = true };
        break;
    case CF_BAN:
        TRF(title, groupBanTitle, UI_ARG_STR("name", name));
        d = (ov_dialog){ .title = title, .body = TR(groupBanBody), .ok = TR(groupActionBan), .icon = "dpBan", .danger = true };
        break;
    case CF_UNBAN:
        TRF(title, groupBansUnbanTitle, UI_ARG_STR("name", name));
        d = (ov_dialog){ .title = title, .body = TR(groupBansUnbanBody), .ok = TR(groupBansUnban), .icon = "dpBan" };
        break;
    case CF_ADMIN:
        TRF(title, groupAppointTitle, UI_ARG_STR("name", name));
        d = (ov_dialog){ .title = title, .body = TR(groupAppointBody), .ok = TR(groupActionAppoint), .icon = "shield" };
        break;
    case CF_UNADMIN:
        TRF(title, groupDemoteTitle, UI_ARG_STR("name", name));
        d = (ov_dialog){ .title = title, .body = TR(groupDemoteBody), .ok = TR(groupActionDemote), .icon = "shield", .danger = true };
        break;
    case CF_UNMUTE:
        TRF(title, groupUnmuteTitle, UI_ARG_STR("name", name));
        d = (ov_dialog){ .title = title, .ok = TR(groupActionUnmute), .icon = "bell" };
        break;
    case CF_ANN_CLEAR:
        d = (ov_dialog){ .title = TR(groupAnnouncementClearTitle), .body = TR(groupAnnouncementClearBody), .ok = TR(groupAnnouncementClear),
                         .icon = "dpMega", .danger = true };
        break;
    case CF_RULE_DEL:
        TRF(title, groupruleDeleteTitle, UI_ARG_STR("title", name));
        d = (ov_dialog){ .title = title, .body = TR(groupruleDeleteBody), .ok = TR(groupruleDelete), .icon = "trash", .danger = true };
        break;
    case CF_LINK_RESET:
        d = (ov_dialog){ .title = TR(v4GrpResetTitle), .body = TR(v4GrpResetBody), .ok = TR(v4GrpResetLink), .icon = "dpRefresh", .danger = true };
        break;
    case CF_LINK_DEL:
        d = (ov_dialog){ .title = TR(v4GrpDeleteTitle), .body = TR(v4GrpDeleteBody), .ok = TR(v4GrpDeleteLink), .icon = "trash", .danger = true };
        break;
    case CF_APPROVE_ALL:
        TRF(title, v4GrpApproveAllTitle, UI_ARG_INT("count", cf_count));
        d = (ov_dialog){ .title = title, .ok = TR(v4GrpApproveAll), .icon = "check" };
        break;
    case CF_REJECT:
        TRF(title, groupreqReviewRejectTitle, UI_ARG_STR("name", name));
        d = (ov_dialog){ .title = title, .ok = TR(v4GrpXRejectConfirm), .icon = "dpBan", .danger = true };
        break;
    default: return;
    }
    overlay_dialog(TAG_GR_CONFIRM, &d);
}
static void run_confirm(void) {
    bool ok = true;
    switch (cf_kind) {
    case CF_LEAVE: ok = bridge_group_leave(g_ui.b, cf_id, cf_name); break;
    case CF_OWNER_LEAVE: confirm(CF_DISSOLVE, cf_id, cf_name); return;
    case CF_DISSOLVE: ok = bridge_group_dissolve(g_ui.b, cf_id, cf_name); break;
    case CF_TRANSFER: ok = bridge_group_transfer(g_ui.b, g_room, cf_id, cf_name); break;
    case CF_REMOVE: ok = bridge_group_remove(g_ui.b, g_room, cf_id, cf_name); break;
    case CF_BAN: ok = bridge_group_ban(g_ui.b, g_room, cf_id, cf_name); break;
    case CF_UNBAN: ok = bridge_group_unban(g_ui.b, g_room, cf_id, cf_name); break;
    case CF_ADMIN:
    case CF_UNADMIN: ok = bridge_group_admin(g_ui.b, g_room, cf_id, cf_kind == CF_ADMIN, cf_name); break;
    case CF_UNMUTE: ok = bridge_group_mute(g_ui.b, g_room, cf_id, CC_GROUP_UNMUTE, cf_name); break;
    case CF_ANN_CLEAR: ok = bridge_group_announce(g_ui.b, g_room, NULL); break;
    case CF_RULE_DEL: ok = bridge_group_rule_delete(g_ui.b, g_room, cf_id); break;
    case CF_LINK_RESET: ok = bridge_group_link_reset(g_ui.b, g_room, cf_id); break;
    case CF_LINK_DEL: ok = bridge_group_link_delete(g_ui.b, g_room, cf_id); break;
    case CF_APPROVE_ALL: {
        aa_clear();
        if (scr != GR_SCR_REQS || strcmp(sn_room, g_room) != 0) return;   /* 确认框期间换了群 / 离开了本页：快照作废 */
        aa_which = sn_which;
        for (int i = 0; i < sn_n && i < AA_MAX; i++) bridge_copy_utf8(aa_ids[aa_n++], sizeof aa_ids[0], sn_ids[i]);
        bridge_copy_utf8(aa_room, sizeof aa_room, sn_room);
        aa_active = aa_n > 0;
        return;
    }
    case CF_REJECT: ok = bridge_group_review(g_ui.b, rqtab ? BGR_L_APPROVALS : BGR_L_JOINREQS, g_room, cf_id, false, NULL); break;
    default: return;
    }
    if (!ok) overlay_toast(TR(groupFailureUnexpected), 0);
}

/* ------------------------------------------------------------------ 结果、离开群 */
static const char *current_chat_id(void) {
    const char *r = bridge_current_room(g_ui.b);
    return r ? r : "";
}
/* 等新群出现在会话列表里再打开（建群 / 接受邀请 / 加入） */
static void wait_open(const char *room) {
    if (!room || !room[0]) return;
    bridge_list_sync(g_ui.b);
    bridge_copy_utf8(open_room, sizeof open_room, room);
    bridge_copy_utf8(wait_chat, sizeof wait_chat, current_chat_id());
    wait_until = g_ui.now + 10;
}
static void take_results(void) {
    ov_result res;
    while (overlay_take_tag(TAG_GR_CONFIRM, &res))
        if (res.id == OV_DLG_OK && cf_id[0]) run_confirm();
    while (overlay_take_tag(TAG_GR_MEMBER, &res)) {
        if (res.id <= 0 || !mm_id[0]) continue;
        switch (res.id) {
        case MA_PROFILE:
            close_all();   /* 资料页是好友页的弹窗：先关群管理页 */
            page_friends_open_member(mm_id, mm_name, mm_user, mm_can_add, mm_can_msg);
            break;
        case MA_MESSAGE:
            close_all();   /* 同资料页：先关群管理页，再打开（或新建）私聊 */
            page_friends_message_user(mm_id);
            break;
        case MA_ADDFRIEND:
            if (!bridge_friend_request(g_ui.b, mm_id, "", mm_name)) overlay_toast(TR(contactsErrorUnexpected), 0);
            break;
        case MA_APPOINT: confirm(CF_ADMIN, mm_id, mm_name); break;
        case MA_DEMOTE: confirm(CF_UNADMIN, mm_id, mm_name); break;
        case MA_REMOVE: confirm(CF_REMOVE, mm_id, mm_name); break;
        case MA_BAN: confirm(CF_BAN, mm_id, mm_name); break;
        case MA_TRANSFER: confirm(CF_TRANSFER, mm_id, mm_name); break;
        case MA_UNMUTE: confirm(CF_UNMUTE, mm_id, mm_name); break;
        case MA_MUTE_1:
        case MA_MUTE_24:
        case MA_MUTE_168:
        case MA_MUTE_720:
        case MA_MUTE_0: {   /* 只认显式的禁言项；其他（含未知）值什么都不做，不能落成永久禁言 */
            int h = res.id == MA_MUTE_1 ? 1 : res.id == MA_MUTE_24 ? 24 : res.id == MA_MUTE_168 ? 168 : res.id == MA_MUTE_720 ? 720 : 0;
            if (!bridge_group_mute(g_ui.b, g_room, mm_id, h, mm_name)) overlay_toast(TR(groupFailureUnexpected), 0);
            break;
        }
        default: break;
        }
    }
    /* 本人已不在某群：关掉该群的弹窗，正在看的会话退出（同一群的重复事件 bridge 已去重；这里也不重复处理已不在的） */
    char room[257];
    int reason;
    while (bridge_group_take_removed(g_ui.b, room, sizeof room, &reason)) {
        bool here = !strcmp(current_chat_id(), room);
        bool mine = g_room[0] && !strcmp(g_room, room);
        if (mine && room_scoped(scr)) close_all();
        if (mine) g_room[0] = 0;
        if (!strcmp(open_room, room)) wait_clear();
        if (here) {
            bridge_close_room(g_ui.b);
            chat_room_gone(room);
        }
        overlay_toast(reason == BGR_GONE_DISSOLVED ? TR(groupExitDissolved) : reason == BGR_GONE_KICKED ? TR(groupExitRemoved) : TR(groupExitLeft), 0);
    }
    /* 管理弹窗只对当前会话：换了会话（或会话没了）就关掉 */
    if (room_scoped(scr) && strcmp(current_chat_id(), g_room) != 0) close_all();
    if (open_room[0] && wait_chat[0] && strcmp(wait_chat, current_chat_id()) != 0) wait_clear();   /* 等待期间用户换了会话：作废 */
    bridge_gr_result r;
    while (bridge_groups_take_result(g_ui.b, &r)) {
        bool ok = r.status == BRIDGE_RES_OK;
        if (ok && (r.op == BGR_OP_CREATE || r.op == BGR_OP_INV_ACCEPT || r.op == BGR_OP_JOIN || (r.op == BGR_OP_LINK_JOIN && !r.pending_review))) {
            if (r.op == BGR_OP_CREATE && scr == GR_SCR_CREATE) close_all();
            if (r.op != BGR_OP_INV_ACCEPT || scr == GR_SCR_NONE || scr == GR_SCR_DIR) wait_open(r.room);
            if (r.op == BGR_OP_JOIN || r.op == BGR_OP_LINK_JOIN) bridge_group_preview_clear(g_ui.b);
        }
        if (ok && r.op == BGR_OP_LINK_JOIN && r.pending_review && scr == GR_SCR_DIR) {
            const vm_gpreview *pv0 = bridge_group_preview_result(g_ui.b);
            bridge_group_preview(g_ui.b, pv0->code_text[0] ? pv0->code_text : jtext);
        }   /* 刷新为“等待审核” */
        if (ok && !strcmp(r.room, g_room)) {   /* 管理子页的保存类操作成功：回到上一层 */
            if ((r.op == BGR_OP_UPDATE && scr == GR_SCR_EDIT) || (r.op == BGR_OP_RULE_SAVE && scr == GR_SCR_RULE_EDIT) ||
                ((r.op == BGR_OP_ADD || r.op == BGR_OP_INVITE) && scr == GR_SCR_ADD) ||
                ((r.op == BGR_OP_ANNOUNCE || r.op == BGR_OP_ANN_DELETE) && scr == GR_SCR_ANN) || (r.op == BGR_OP_TRANSFER && scr == GR_SCR_TRANSFER))
                pop();
            if (r.op == BGR_OP_UPDATE) edit_for[0] = 0;
        }
        if (r.op == BGR_OP_REVIEW && aa_active && !strcmp(r.room, aa_room)) {   /* 批量同意：只在最后弹一次汇总 */
            if (ok) aa_ok++;
            else aa_fail++;
        } else toast_result(&r);
    }
    if (aa_active && aa_at >= aa_n && !bridge_gr_op_running(g_ui.b, BGR_OP_REVIEW)) {
        char t[200];
        if (aa_fail == 0) bridge_copy_utf8(t, sizeof t, TR(v4GrpDone));
        else TRF(t, v4GrpApproveAllResult, UI_ARG_INT("ok", aa_ok), UI_ARG_INT("fail", aa_fail));
        overlay_toast(t, 0);
        aa_clear();
    }
    if (open_room[0] && bridge_find_chat(g_ui.b, open_room)) {
        page_open_chat(open_room);
        wait_clear();
        close_all();
    } else if (open_room[0] && g_ui.now > wait_until) wait_clear();   /* 10 秒还没出现：不再等（提示已在结果里给过） */
}

static const char *title_of(int s) {
    switch (s) {
    case GR_SCR_DIR: return TR(groupdirTitle);
    case GR_SCR_CREATE: return TR(groupCreateTitle);
    case GR_SCR_MANAGE: return TR(v4GrpManage);
    case GR_SCR_EDIT: return TR(v4GrpEdit);
    case GR_SCR_ANN: return TR(groupAnnouncementTitle);
    case GR_SCR_RULES: return TR(v4GrpRulesRow);
    case GR_SCR_RULE_EDIT: return rid[0] ? TR(groupruleEditTitle) : TR(groupruleNew);
    case GR_SCR_MEMBERS: return TR(v4GrpMembersRow);
    case GR_SCR_ADD: return pol().can_manage ? TR(groupAddMembersTitle) : TR(groupdirInviteTitle);
    case GR_SCR_LINKS: return TR(v4GrpInviteLinks);
    case GR_SCR_REQS: return TR(groupreqManageTitle);
    case GR_SCR_LOGS: return TR(groupreqTabLogs);
    case GR_SCR_BANS: return TR(groupBansTitle);
    case GR_SCR_PERMS: return TR(v4GrpSecPermissions);
    case GR_SCR_TRANSFER: return TR(groupActionTransfer);
    default: return "";
    }
}

void page_groups(cui_ctx *ui) {
    ndbg = 0;
    if (!bridge_groups_supported(g_ui.b)) return;
    bridge_groups_ensure(g_ui.b);
    take_results();
    if (scr == GR_SCR_NONE) return;
    static const char *const IDS[] = { "", "gr-dir", "gr-create", "gr-manage", "gr-edit", "gr-ann", "gr-rules", "gr-rule-edit",
                                       "gr-members", "gr-add", "gr-links", "gr-reqs", "gr-logs", "gr-perms", "gr-transfer", "gr-bans" };
    bool open = true;
    int s = scr;
    float w = s == GR_SCR_DIR || s == GR_SCR_CREATE || s == GR_SCR_ADD || s == GR_SCR_REQS || s == GR_SCR_LINKS ? 480 : 440;
    if (!overlay_modal_begin(ui, IDS[s], title_of(s), w, &open, false)) return;
    cui_column(ui, .width = CUI_FILL) {
        switch (s) {
        case GR_SCR_DIR: build_dir(ui); break;
        case GR_SCR_CREATE: build_create(ui); break;
        case GR_SCR_MANAGE: build_manage(ui); break;
        case GR_SCR_EDIT: build_edit(ui); break;
        case GR_SCR_ANN: build_ann(ui); break;
        case GR_SCR_RULES: build_rules(ui); break;
        case GR_SCR_RULE_EDIT: build_rule_edit(ui); break;
        case GR_SCR_MEMBERS: build_members(ui, false); break;
        case GR_SCR_ADD: build_add(ui); break;
        case GR_SCR_LINKS: build_links(ui); break;
        case GR_SCR_REQS: build_reqs(ui); break;
        case GR_SCR_LOGS: build_logs(ui); break;
        case GR_SCR_PERMS: build_perms(ui); break;
        case GR_SCR_TRANSFER: build_members(ui, true); break;
        case GR_SCR_BANS: build_bans(ui); break;
        }
    }
    overlay_modal_end(ui);
    if (!open && scr == s) pop();
}
