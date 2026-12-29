/* 会话列：搜索框 + 新建按钮 + 同步状态条 + 会话行（按分组与搜索过滤）+ 右键菜单（022 T022）。
 * 数据都来自核心快照（缓存先显，服务端确认后替换）：置顶在前、已归档只在“归档”分组；未读 / 静音徽标、
 * “标为未读”圆点、草稿前缀；右键菜单置顶、标为已读 / 未读、静音、归档（失败由核心回滚，app 提示一次）。 */
#include "pages.h"
#include "bridge_friends.h"
#include "bridge_groups.h"
#include "i18n/i18n.h"
#include "theme/palette.h"
#include "theme/typography.h"
#include "ui/geom.h"
#include "ui/icon.h"
#include "ui/text.h"
#include "ui/widgets.h"

#include <stdio.h>
#include <string.h>
#if defined(_MSC_VER)
#define strncasecmp _strnicmp
#else
#include <strings.h>
#endif

/* CUI 内部的输入框实现：style 1 为无边框（CUI 自己的 AI 输入框也这样用），外框由我们自绘。 */
int cui__text_field(cui_ctx *ui, cui_id id, char *buf, size_t cap, const cui_input_opts *o, bool multiline,
                    int style, const char *search_icon);

static const vm_folder *custom_folder(int f) {
    const vm_chat_list *l = bridge_chat_list(g_ui.b);
    if (f == F_CUSTOM) {
        for (int i = 0; i < l->nfolders; i++)
            if (strcmp(l->folders[i].id, g_ui.folder_id) == 0) return &l->folders[i];
        return NULL;
    }
    int k = f - F_CUSTOM0;
    return k >= 0 && k < l->nfolders ? &l->folders[k] : NULL;
}

void chat_list_select_folder(int f) {
    const vm_folder *cf = f >= F_CUSTOM0 ? custom_folder(f) : NULL;
    if (f >= F_CUSTOM0 && !cf) return;
    g_ui.folder = cf ? F_CUSTOM : f;
    snprintf(g_ui.folder_id, sizeof g_ui.folder_id, "%s", cf ? cf->id : "");
}

bool chat_list_folder_active(int f) {
    if (f < F_CUSTOM0) return g_ui.folder == f;
    const vm_folder *cf = custom_folder(f);
    return g_ui.folder == F_CUSTOM && cf && strcmp(cf->id, g_ui.folder_id) == 0;
}

bool chat_list_folder_match(int f, const vm_chat *c) {
    if (f == F_ARCHIVE) return c->archived;
    if (c->archived) return false;   /* 已归档的只在“归档”里（同 desktop-flutter：列表里没有已归档会话） */
    switch (f) {
    case F_ALL: return true;
    case F_PRIVATE: return c->type == VM_ROOM_PRIVATE;
    case F_GROUP: return c->type == VM_ROOM_GROUP;
    case F_UNREAD: return c->unread > 0 || c->marked_unread;
    case F_CUSTOMER: return c->customer;
    default: {
        const vm_folder *cf = custom_folder(f);
        return cf ? bridge_folder_match(cf, c) : false;
    }
    }
}

int chat_list_folder_badge(int f) {
    if (f == F_ARCHIVE) return 0;
    const vm_chat_list *l = bridge_chat_list(g_ui.b);
    int n = 0;
    for (int i = 0; i < l->count; i++)
        if ((l->rows[i].unread > 0 || l->rows[i].marked_unread) && chat_list_folder_match(f, &l->rows[i])) n++;
    return n;
}

const char *chat_list_folder_name(int f) {
    const vm_folder *cf = custom_folder(f);
    return cf ? cf->name : NULL;
}

typedef struct { const vm_chat *c; bool active, hover; } row_data;

/* 024：会话行右下角的“@”圆标（有 @ 本人的未读消息）：在未读数气泡（或“标为未读”圆点）左侧并列；没有时 w 为 0。r 为行矩形 */
static cui_rect row_mention_rect(cui_ctx *ui, const vm_chat *c, cui_rect r) {
    if (!c->mention) return RECT(0, 0, 0, 0);
    float bx = r.x + r.w - 9;
    if (c->unread <= 0 && c->marked_unread) bx -= 22 + 4;
    else if (c->unread > 0) {
        char t[16];
        snprintf(t, sizeof t, "%d", c->unread);
        bx -= badge_w(ui, t) + 4;
    }
    return RECT(bx - 22, r.y + 39, 22, 22);
}

static void paint_row(cui_ctx *ui, cui_rect r, void *user) {
    row_data *d = user;
    const vm_chat *c = d->c;
    bool a = d->active;
    if (a) cui_draw_rect(ui, r, CUI_CORNERS(12), P.accent);
    else if (d->hover) cui_draw_rect(ui, r, CUI_CORNERS(12), P.bg_hover);
    cui_color white = CUI_RGB(0xffffff);
    cui_color c_name = a ? white : P.text;
    cui_color c_sub = a ? cui_alpha(white, 0.85f) : P.text2;
    cui_color ring = a ? P.accent : (d->hover ? P.bg_hover : P.bg);
    draw_avatar_src(ui, r.x + 9, r.y + 8, 54, c->name, c->av, c->type == VM_ROOM_SAVED, c->online, ring, &c->avs);

    float x0 = r.x + 75, right = r.x + r.w - 9;
    /* 第一行：名字（+静音图标） …… 状态勾 + 时间 */
    float time_w = text_w(ui, F_REG, 12, c->last_time, -1);
    bool tick = c->last_out && c->last_status != VM_ST_NONE;
    float tx = right - time_w;
    draw_str(ui, F_REG, 12, tx, r.y + 15, 16, c_sub, c->last_time, -1);
    if (tick) {
        /* 失败红色叹号；不确定（可能已发出）灰色叹号，同气泡旁的状态按钮（022 T030 last_delivery） */
        cui_color tc = a ? white : c->last_status == VM_ST_FAILED ? P.danger : c->last_status == VM_ST_UNCERTAIN ? P.text3 : P.success;
        draw_status_tick(ui, tx - 18, r.y + 15, c->last_status, tc);
        tx -= 18;
    }
    float name_max = tx - 8 - x0 - (c->muted ? 20 : 0);
    draw_line_ell(ui, F_SEMI, 15, x0, r.y + 13, 21, c_name, c->name, name_max);
    if (c->muted) {
        float nw = MIN(line_w(ui, F_SEMI, 15, c->name), name_max);
        icon_at(ui, "mute", x0 + nw + 4, r.y + 16, 16, a ? cui_alpha(white, 0.85f) : P.text3);
    }
    /* 第二行：预览 …… 角标 / 置顶 */
    float bx = right;
    if (c->unread <= 0 && c->marked_unread) {   /* 被“标为未读”：没有数字的圆点 */
        bx -= 22;
        cui_draw_circle(ui, V2(bx + 11, r.y + 50), 11, a ? white : (c->muted ? P.badge_muted : P.accent));
        bx -= 4;
    } else if (c->unread > 0) {
        char t[16];
        snprintf(t, sizeof t, "%d", c->unread);
        float w = badge_w(ui, t);
        bx -= w;
        cui_color bg = a ? white : (c->muted ? P.badge_muted : P.accent);
        draw_badge(ui, bx, r.y + 39, t, bg, a ? P.accent : white);
        bx -= 4;
    }
    if (c->mention) {   /* 024：@ 标记保持强调色（静音时未读数灰色、@ 不变灰），与未读数 / 圆点并列在其左侧 */
        cui_rect ar = row_mention_rect(ui, c, r);
        cui_draw_rect(ui, ar, CUI_CORNERS(11), a ? white : P.accent);
        icon_at(ui, "at", ar.x + 3.5f, ar.y + 3.5f, 15, a ? P.accent : white);
        bx = ar.x - 4;
    }
    if (c->pinned && bx == right) {
        icon_at(ui, "pin", right - 16, r.y + 41, 16, a ? cui_alpha(white, 0.85f) : P.text3);
        bx = right - 16 - 8;
    }
    float px = x0, pmax = bx - 8 - x0;
    if (c->peer_account_deleted) {   /* 对方已注销：没有“已注销”短文案键（缺口），只画锁形标记 */
        cui_draw_rect(ui, RECT(px, r.y + 40, 22, 16), CUI_CORNERS(4), a ? cui_alpha(white, 0.2f) : cui_alpha(P.danger, 0.12f));
        icon_at(ui, "lock", px + 4, r.y + 41, 14, a ? white : P.danger);
        px += 22 + 6;
    }
    if (c->typing) {   /* 正在输入（D14）：代替最后一条消息，强调色（选中行用白色，同设计稿 dk-typing-txt） */
        draw_line_ell(ui, F_REG, 15, px, r.y + 37, 19.5f, a ? white : P.accent, chat_typing_text(c), MAX(0.0f, x0 + pmax - px));
        return;
    }
    if (c->draft && !a) {   /* 草稿：“[草稿] 首行”代替最后一条消息（正在看的会话不显示，草稿就在输入框里） */
        const char *tag = TR(chatDraftPrefix);
        draw_str(ui, F_REG, 15, px, r.y + 37, 19.5f, P.danger, tag, -1);
        px += text_w(ui, F_REG, 15, tag, -1) + 5;
        draw_line_ell(ui, F_REG, 15, px, r.y + 37, 19.5f, c_sub, c->draft, MAX(0.0f, x0 + pmax - px));
        return;
    }
    if (c->last_sender) {
        char sbuf[64];
        snprintf(sbuf, sizeof sbuf, "%s: ", c->last_sender);
        draw_str(ui, F_REG, 15, px, r.y + 37, 19.5f, a ? white : P.text, sbuf, -1);
        px += text_w(ui, F_REG, 15, sbuf, -1);
    }
    if (c->last_attach == VM_AT_IMAGE) {
        cui_draw_rect_gradient(ui, RECT(px, r.y + 38, 18, 18), CUI_CORNERS(4), CUI_RGB(0xdfe7ef), CUI_RGB(0x9fb6c9));
        px += 18 + 6;
    } else if (c->last_attach == VM_AT_VOICE || c->last_attach == VM_AT_FILE) {
        icon_at(ui, c->last_attach == VM_AT_VOICE ? "mic" : "file", px, r.y + 39, 16, a ? white : P.accent);
        px += 16 + 4;
    }
    draw_line_ell(ui, F_REG, 15, px, r.y + 37, 19.5f, c_sub, c->last_text, x0 + pmax - px + (px - x0) * 0);
}

static bool str_icase_has(const char *hay, const char *needle) {
    if (!needle[0]) return true;
    size_t n = strlen(needle);
    for (const char *p = hay; *p; p++)
        if (strncasecmp(p, needle, n) == 0) return true;
    return false;
}

typedef struct { bool focus; bool hover_pen; cui_vec2 mouse; } search_data;

static void paint_list_top(cui_ctx *ui, cui_rect r, void *user) {
    search_data *d = user;
    cui_rect pill = RECT(r.x + 8, r.y + 8, 275, 40);
    if (d->focus) cui_draw_rect_border(ui, pill, CUI_CORNERS(20), P.bg, P.accent, 2);
    else cui_draw_rect(ui, pill, CUI_CORNERS(20), P.bg2);
    icon_at(ui, "search", pill.x + 16, pill.y + 10, 20, d->focus ? P.accent : P.icon);
    cui_rect pen = RECT(r.x + 289, r.y + 8, 40, 40);
    if (d->hover_pen) cui_draw_rect(ui, pen, CUI_CORNERS(20), P.bg_hover);
    icon_c(ui, "pencil", pen, 24, P.icon);
}

#define MAX_ROWS 256

/* ---- 右键菜单（022 T022） ---- */
#define TAG_LIST_MENU 160   /* 列表顶部（新建按钮）菜单 */
enum { CM_PIN = 1, CM_READ, CM_UNREAD, CM_MUTE, CM_ARCHIVE, CM_DELETE, CM_LEAVE, CM_MENTIONS, CM_READ_ALL, CM_ADD_FRIEND, CM_NEW_GROUP, CM_MUTE_FIRST = 20 };
/* 静音时长档位（与 Android 一致：1 小时 / 8 小时 / 1 天 / 7 天 / 永久；永久 = 0 秒）。id = CM_MUTE_FIRST + 下标 */
static const int64_t k_mute_secs[] = { 3600, 8 * 3600, 86400, 7 * 86400, 0 };
#define N_MUTE ((int)(sizeof k_mute_secs / sizeof k_mute_secs[0]))
static void mute_items(ov_item *out) {
    const char *labels[N_MUTE] = { TR(chatMute1h), TR(chatMute8h), TR(chatMute1d), TR(chatMute7d), TR(chatMuteForever) };
    for (int i = 0; i < N_MUTE; i++)
        out[i] = (ov_item){ .label = labels[i], .icon = k_mute_secs[i] ? "clock" : "mute", .id = CM_MUTE_FIRST + i };
}
static char menu_room[257];   /* 菜单针对的会话 */
static char archive_room[257]; /* 等归档确认的会话 */
#define TAG_ARCHIVE_CONFIRM 112
/* 删除聊天（022 T030，cc_chat_delete）：只删自己这边 / 群里退出并删除；私聊可勾选“同时为对方删除”（for_both，文案取自移动端） */
#define TAG_DELETE_CONFIRM 113
#define TAG_LEAVE_CONFIRM 114
static char delete_room[257];

void chat_list_confirm_delete(const vm_chat *c, bool leave_group) {
    if (!c || c->type == VM_ROOM_SAVED) return;
    snprintf(delete_room, sizeof delete_room, "%s", c->id);
    if (leave_group) {
        char title[256];
        TRF(title, v4GrpLeaveTitle, UI_ARG_STR("name", c->name));
        overlay_dialog(TAG_LEAVE_CONFIRM, &(ov_dialog){ .title = title, .body = TR(v4GrpLeaveBody), .ok = TR(v4GrpLeave),
                                                        .icon = "logout", .danger = true });
    } else if (c->type == VM_ROOM_PRIVATE) {   /* 私聊：说明只清自己这边；对方没注销时可勾选“同时为对方删除”（与移动端一致） */
        char body[320], opt[192];
        TRF(body, v4ChatDeleteBody, UI_ARG_STR("name", c->name));
        TRF(opt, v4ChatDeleteForPeer, UI_ARG_STR("name", c->name));
        overlay_dialog(TAG_DELETE_CONFIRM, &(ov_dialog){ .title = TR(v4ChatDeleteTitle), .body = body, .ok = TR(v4MsgDelete),
                                                         .check = c->peer_account_deleted ? NULL : opt, .icon = "trash", .danger = true });
    } else {
        overlay_dialog(TAG_DELETE_CONFIRM, &(ov_dialog){ .title = TR(v4MsgDelete), .body = TR(groupruleDeleteBody),
                                                         .ok = TR(v4MsgDelete), .icon = "trash", .danger = true });
    }
}

/* 资料面板“静音”按钮：没静音时弹时长菜单（结果在 chat_list_take_results 里处理）；已静音由调用方直接取消 */
void chat_list_open_mute_menu(const vm_chat *c, float x, float y) {
    static ov_item it[N_MUTE];
    snprintf(menu_room, sizeof menu_room, "%s", c->id);
    mute_items(it);
    overlay_menu_at(TAG_CHAT_MENU, it, N_MUTE, x, y, false);
}

static void open_row_menu(const vm_chat *c, float x, float y) {
    snprintf(menu_room, sizeof menu_room, "%s", c->id);
    static ov_item mute_sub[N_MUTE];
    mute_items(mute_sub);
    ov_item it[8];
    int n = 0;
    it[n++] = (ov_item){ .label = c->pinned ? TR(chatMenuUnpin) : TR(chatMenuPin), .icon = c->pinned ? "unpin" : "pin", .id = CM_PIN };
    if (c->unread > 0 || c->marked_unread) it[n++] = (ov_item){ .label = TR(v4ChatMarkRead), .icon = "checks", .id = CM_READ };
    else it[n++] = (ov_item){ .label = TR(v4ChatMarkUnread), .icon = "markUnread", .id = CM_UNREAD };
    if (c->type != VM_ROOM_SAVED)
        it[n++] = c->muted ? (ov_item){ .label = TR(convNotifyMuted), .icon = "mute", .id = CM_MUTE, .flags = OV_ITEM_CHECKED }
                           : (ov_item){ .label = TR(convNotifyMuted), .icon = "mute", .id = CM_MUTE, .flags = OV_ITEM_SUBMENU,
                                        .sub = mute_sub, .sub_n = N_MUTE };
    if (c->type != VM_ROOM_SAVED)
        it[n++] = (ov_item){ .label = TR(convNotifyMentions), .icon = "at", .id = CM_MENTIONS,
                             .flags = c->notify_mode == CC_NOTIFY_MENTIONS ? OV_ITEM_CHECKED : 0 };
    it[n++] = (ov_item){ .label = TR(chatMenuArchive), .icon = "archive", .id = CM_ARCHIVE, .flags = c->archived ? OV_ITEM_CHECKED : 0 };
    bool busy = bridge_chat_busy(g_ui.b, c->id);   /* 删除 / 退群在途：不再给（复核 L5） */
    if (c->type != VM_ROOM_SAVED && !busy) it[n++] = (ov_item){ .label = TR(v4MsgDelete), .icon = "trash", .id = CM_DELETE, .flags = OV_ITEM_DANGER };
    if (c->type == VM_ROOM_GROUP && !busy) it[n++] = (ov_item){ .label = TR(v4GrpLeave), .icon = "logout", .id = CM_LEAVE, .flags = OV_ITEM_DANGER };
    overlay_menu_at(TAG_CHAT_MENU, it, n, x, y, false);
}

void chat_list_take_results(void) {
    ov_result res;
    while (overlay_take_tag(TAG_LIST_MENU, &res)) {
        if (res.id == CM_READ_ALL) bridge_mark_all_read(g_ui.b);
        else if (res.id == CM_ADD_FRIEND) page_friends_open(FR_SCR_ADD);
        else if (res.id == CM_NEW_GROUP) page_groups_open(GR_SCR_CREATE);
    }
    while (overlay_take_tag(TAG_CHAT_MENU, &res)) {
        const vm_chat *c = bridge_find_chat(g_ui.b, menu_room);
        if (res.id == OV_DISMISSED || !c) continue;
        switch (res.id) {
        case CM_PIN: bridge_set_pinned(g_ui.b, c->id, !c->pinned); break;
        case CM_READ: bridge_mark_read(g_ui.b, c->id); break;
        case CM_UNREAD: bridge_mark_unread(g_ui.b, c->id); break;
        case CM_MUTE:
            if (c->muted) bridge_set_muted(g_ui.b, c->id, false);   /* 已静音：取消 */
            break;
        case CM_MENTIONS:   /* 仅 @我 与“全部通知”互相切换；静音中选它则改为仅 @我 */
            bridge_set_notify_mode(g_ui.b, c->id, c->notify_mode == CC_NOTIFY_MENTIONS ? CC_NOTIFY_ALL : CC_NOTIFY_MENTIONS);
            break;
        case CM_ARCHIVE:
            if (c->archived) bridge_set_archived(g_ui.b, c->id, false);   /* 取消归档不用确认 */
            else {
                snprintf(archive_room, sizeof archive_room, "%s", c->id);
                overlay_dialog(TAG_ARCHIVE_CONFIRM, &(ov_dialog){ .title = TR(chatMenuArchiveTitle), .body = TR(chatMenuArchiveBody),
                                                                 .ok = TR(chatMenuArchive), .icon = "archive" });
            }
            break;
        case CM_DELETE: chat_list_confirm_delete(c, false); break;
        case CM_LEAVE: chat_list_confirm_delete(c, true); break;
        default:
            if (res.id >= CM_MUTE_FIRST && res.id < CM_MUTE_FIRST + N_MUTE) {
                bridge_set_muted_for(g_ui.b, c->id, k_mute_secs[res.id - CM_MUTE_FIRST]);
                overlay_toast(TR(chatMutedLabel), 0);
            }
            break;
        }
    }
    while (overlay_take_tag(TAG_ARCHIVE_CONFIRM, &res))
        if (res.id == OV_DLG_OK && archive_room[0]) bridge_set_archived(g_ui.b, archive_room, true);
    while (overlay_take_tag(TAG_DELETE_CONFIRM, &res))
        if (res.id == OV_DLG_OK && delete_room[0]) bridge_chat_delete(g_ui.b, delete_room, res.checked, false);
    while (overlay_take_tag(TAG_LEAVE_CONFIRM, &res))
        if (res.id == OV_DLG_OK && delete_room[0]) bridge_chat_delete(g_ui.b, delete_room, false, true);
}

/* ---- 同步状态条：缓存照常显示，失败时给出原因与“重新加载” ---- */
typedef struct { bool hover; } strip_data;
static void paint_strip(cui_ctx *ui, cui_rect r, void *user) {
    const strip_data *d = user;
    cui_draw_rect(ui, RECT(r.x + 8, r.y + 2, r.w - 16, r.h - 4), CUI_CORNERS(10), cui_alpha(P.danger, 0.08f));
    icon_at(ui, "alert", r.x + 18, r.y + 12, 18, P.danger);
    draw_line_ell(ui, F_REG, 13, r.x + 44, r.y + 9, 18, P.text, TR(chatListLoadFailed), r.w - 44 - 16);
    const char *btn = TR(chatListRetry);
    draw_str(ui, F_SEMI, 13, r.x + 44, r.y + 29, 18, d->hover ? cui_mix(P.accent, CUI_RGB(0x000000), 0.15f) : P.accent, btn, -1);
}

void page_chat_list(cui_ctx *ui) {
    const vm_chat_list *list = bridge_chat_list(g_ui.b);
    const char *current = bridge_current_room(g_ui.b);
    if (g_ui.folder == F_CUSTOM && !custom_folder(F_CUSTOM)) g_ui.folder = F_ALL;   /* 自定义分组被删了 */
    cui_column(ui, .width = CUI_PX(g_ui.lay.list - 1), .height = CUI_FILL, .bg = P.bg) {
        /* 顶部：搜索框（自绘外框 + 无边框输入）+ 新建按钮 */
        static search_data sd;
        cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_PX(56)) {
            cui_canvas_result res = cui_canvas(ui, "list-top", CUI_FILL, CUI_FILL, paint_list_top, &sd, sizeof sd);
            sd.hover_pen = res.hovered && in_rect(res.mouse, RECT(289, 8, 40, 40));
            if (res.clicked && in_rect(res.mouse, RECT(289, 8, 40, 40))) {
                ov_item top[3];
                int tn = 0;
                if (bridge_friends_supported(g_ui.b)) top[tn++] = (ov_item){ .label = TR(v4ContactsAddFriend), .icon = "userPlus", .id = CM_ADD_FRIEND };
                if (bridge_groups_supported(g_ui.b)) top[tn++] = (ov_item){ .label = TR(groupCreateTitle), .icon = "users", .id = CM_NEW_GROUP };
                top[tn++] = (ov_item){ .label = TR(v4ChatReadAll), .icon = "checks", .id = CM_READ_ALL };
                overlay_menu_at(TAG_LIST_MENU, top, tn, res.rect.x + 289, res.rect.y + 52, false);
            }
            cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .pad_left = 50, .pad_right = 66, .align = CUI_ALIGN_CENTER) {
                int f = cui__text_field(ui, cui_make_id(ui, "search"), g_ui.search, sizeof g_ui.search,
                                        &(cui_input_opts){ .placeholder = TR(chatListSearchHint), .width = CUI_FILL }, false, 1, NULL);
                if (f & CUI_FOCUSED) g_ui.search_focus = true;
                if (f & CUI_BLURRED) g_ui.search_focus = false;
                if (f & CUI_SUBMITTED) gsearch_open(g_ui.search);   /* 回车：全局搜索（T036） */
                sd.focus = g_ui.search_focus;
            }
        }
        if (list->error && !list->loading) {
            static strip_data st;
            cui_canvas_result r = cui_canvas(ui, "list-strip", CUI_FILL, CUI_PX(52), paint_strip, &st, sizeof st);
            st.hover = r.hovered;
            if (r.clicked) bridge_list_sync(g_ui.b);
        }
        bool right_click = cui_mouse_clicked(ui, CUI_MOUSE_RIGHT);
        cui_scroll(ui, .id = "chat-list", .width = CUI_FILL, .height = CUI_FILL) {
            cui_column(ui, .width = CUI_FILL, .pad_left = 8, .pad_right = 8, .pad_bottom = 8) {
                int shown = 0;
                for (int i = 0; i < list->count; i++) {
                    const vm_chat *c = &list->rows[i];
                    if (!chat_list_folder_match(g_ui.folder, c)) continue;
                    if (g_ui.search[0] && !str_icase_has(c->name, g_ui.search) && !str_icase_has(c->last_text, g_ui.search) &&
                        !(c->remark && str_icase_has(c->remark, g_ui.search)) && !(c->nickname && str_icase_has(c->nickname, g_ui.search))) continue;   /* 标题是备注时仍可按昵称搜到（967c5bfba 只改了转发选择器） */
                    shown++;
                    static bool hover[MAX_ROWS];
                    bool active = current && strcmp(c->id, current) == 0;
                    row_data d = { c, active, i < MAX_ROWS && hover[i] };
                    cui_push_id_int(ui, i);
                    cui_canvas_result res = cui_canvas(ui, "row", CUI_FILL, CUI_PX(70), paint_row, &d, sizeof d);
                    cui_pop_id(ui);
                    if (i < MAX_ROWS) hover[i] = res.hovered;
                    if (res.hovered && c->mention) {   /* 024：悬停“@”圆标：提示“有人 @ 你” */
                        cui_rect ar = row_mention_rect(ui, c, RECT(0, 0, res.rect.w, res.rect.h));
                        if (in_rect(res.mouse, ar)) overlay_tooltip(0x024a7e00u ^ (unsigned)i, RECT(res.rect.x + ar.x, res.rect.y + ar.y, ar.w, ar.h), TR(convMentionedYou));
                    }
                    if (res.clicked && !active) {
                        page_open_chat(c->id);
                        current = bridge_current_room(g_ui.b);
                    }
                    if (right_click && res.hovered) open_row_menu(c, res.rect.x + res.mouse.x, res.rect.y + res.mouse.y);
                }
                gsearch_list_footer(ui, g_ui.search);   /* “查看全部”（T036） */
                if (!shown) {
                    cui_gap(ui, 40);
                    const char *empty = g_ui.folder == F_ARCHIVE && !g_ui.search[0] ? TR(v4ArchiveEmptyTitle)
                                      : list->count == 0 && list->loading ? TR(chatListLoading) : TR(chatListNoMatchTitle);
                    cui_text(ui, empty, .size = 14, .color = P.text2, .align = CUI_TEXT_CENTER, .width = CUI_FILL);
                }
            }
        }
    }
    gsearch_build(ui);   /* 全局搜索弹窗（T036） */
    cui_box(ui, .width = CUI_PX(1), .height = CUI_FILL, .bg = P.sep);
}
