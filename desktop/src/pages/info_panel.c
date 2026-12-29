/* 右侧资料面板（022 T025 / T031）：用户 / 群资料只读展示。
 *
 * 数据：会话快照（bridge 的 vm_chat）打底，面板打开或换会话时外壳调 bridge_profile_load，核心资料到了以后优先用核心的——
 * 私聊 cc_user_profile_get（@用户名、手机号、简介）与 cc_presence_get（在线状态，副标题由 chat_status 给出）；
 * 群 cc_group_info_get（简介、公告、成员数）与 cc_group_members_get（成员列表，带群主 / 管理员标签）。
 * 快捷按钮：发消息（关闭面板回到聊天）、静音开关、复制用户名（私聊且有用户名）。通知行显示服务端通知档位，开关走 bridge。
 * 私聊在来源支持好友时多两行：举报（进举报页）、删除好友（只对好友，弹二次确认）；都交给 friends.c（022 T040）。
 * 共享媒体（cc_room_media_load，不缓存）：图片 / 文件 / 链接 / 语音四个页签（同 Android），has_more 时底部“加载更多”。
 * 图片格子用附件缩略图（CC_IMAGE_ATTACHMENT，走 imgcache，没到时是渐变占位），点格子打开查看器（消息不在已载入的窗口里时先跳到消息）；
 * 文件、语音点一条跳到消息所在位置，链接点一条用系统浏览器打开（群邀请链接进加群流程）。头像是首字母渐变。面板开关与窄屏布局沿用 shell_layout。 */
#include "pages.h"
#include "bridge_friends.h"
#include "bridge_groups.h"
#include "i18n/i18n.h"
#include "theme/palette.h"
#include "theme/typography.h"
#include "ui/editor_view.h"
#include "ui/geom.h"
#include "ui/icon.h"
#include "ui/overlay.h"
#include "ui/text.h"
#include "ui/widgets.h"
#include "ui/imgcache.h"
#include "ui/near_view.h"
#include "chat_internal.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

typedef struct { cui_vec2 mouse; bool hovered; } panel_data;

static const char *panel_title(const vm_chat *c) {
    return c->type == VM_ROOM_GROUP ? TR(v4GrpInfoTitle) : c->type == VM_ROOM_SAVED ? TR(chatFavoriteTitle) : TR(v4ContactsProfileTitle);
}

static void paint_info_head(cui_ctx *ui, cui_rect r, void *user) {
    panel_data *d = user;
    const vm_chat *c = bridge_current_chat(g_ui.b);
    cui_draw_rect(ui, r, CUI_CORNERS(0), P.bg);
    cui_draw_rect(ui, RECT(r.x, r.y + r.h - 1, r.w, 1), CUI_CORNERS(0), P.sep);
    cui_rect b = RECT(r.x + 8, r.y + 8, 40, 40);
    if (d->hovered && in_rect(d->mouse, RECT(8, 8, 40, 40))) cui_draw_rect(ui, b, CUI_CORNERS(20), P.bg_hover);
    icon_c(ui, "close", b, 24, P.icon);
    if (c) draw_str(ui, F_SEMI, 17, r.x + 56, r.y + 16, 24, P.text, panel_title(c), -1);
}

/* ---- 资料行 ---- */
enum { ROW_PLAIN, ROW_COPY, ROW_NOTIFY, ROW_REMARK, ROW_REPORT, ROW_DELETE, ROW_GMANAGE, ROW_GLEAVE, ROW_GDISSOLVE, ROW_GREPORT };
typedef struct { const char *icon, *title, *sub; int kind; const char *copy; } info_row;
#define INFO_ROWS_MAX 9

static const char *notify_sub(const vm_chat *c) {
    if (c->muted && c->muted_until_ms > 0) {   /* 定时静音：“静音至 11月3日 09:30” */
        static char buf[96];
        char d[48], tm[64];
        time_t t = (time_t)(c->muted_until_ms / 1000);
        struct tm tv;
#ifdef _WIN32
        localtime_s(&tv, &t);
#else
        localtime_r(&t, &tv);
#endif
        TRF(d, v4GrpDateMonthDay, UI_ARG_INT("month", tv.tm_mon + 1), UI_ARG_INT("day", tv.tm_mday));
        snprintf(tm, sizeof tm, "%s %02d:%02d", d, tv.tm_hour, tv.tm_min);
        TRF(buf, chatMutedUntil, UI_ARG_STR("time", tm));
        return buf;
    }
    if (!c->notify) return TR(v4GrpNotifyMuted);
    return c->notify_mode == CC_NOTIFY_MENTIONS ? TR(convNotifyMentions) : TR(convNotifyAll);
}

/* 行内容（纯数据，绘制与点击共用）。字符串缓冲区在本帧内有效。核心资料优先，会话快照（夹具补充字段）兜底 */
static int info_rows(const vm_chat *c, const vm_profile *pf, info_row *out) {
    int n = 0;
    static char user_buf[192], members_buf[96];
    if (c->type == VM_ROOM_PRIVATE) {
        const char *uname = pf->username ? pf->username : c->username;
        const char *phone = pf->phone ? pf->phone : c->phone;
        const char *bio = pf->bio ? pf->bio : c->bio;
        /* 备注行：好友可点（进好友资料页的备注输入，没有备注时显示“添加备注”）；非好友 / 自己没有备注可改，有备注才只读显示 */
        bool can_remark = c->peer_id && c->peer_id[0] && bridge_friends_supported(g_ui.b) && bridge_friend_find(g_ui.b, c->peer_id);
        if (can_remark) out[n++] = (info_row){ "pencil", c->remark ? c->remark : TR(v4ContactsRemarkPlaceholder), TR(v4ContactsRemarkLabel), ROW_REMARK, NULL };
        else if (c->remark) out[n++] = (info_row){ "pencil", c->remark, TR(v4ContactsRemarkLabel), ROW_PLAIN, NULL };
        if (uname) {
            snprintf(user_buf, sizeof user_buf, "@%s", uname);
            out[n++] = (info_row){ "at", user_buf, TR(v4ContactsUsernameCopy), ROW_COPY, user_buf };
        }
        if (phone) out[n++] = (info_row){ "phone", phone, TR(v4ContactsPhoneLabel), ROW_PLAIN, NULL };
        if (bio) out[n++] = (info_row){ "info", bio, TR(v4ContactsBio), ROW_PLAIN, NULL };
    } else if (c->type == VM_ROOM_GROUP) {
        const char *desc = pf->description ? pf->description : c->description;
        int members = pf->member_count > 0 ? pf->member_count : c->members;
        if (desc) out[n++] = (info_row){ "info", desc, TR(v4GrpDescField), ROW_PLAIN, NULL };
        if (pf->announcement) out[n++] = (info_row){ "dpMega", pf->announcement, TR(groupAnnouncementTitle), ROW_PLAIN, NULL };
        if (members > 0) {
            TRF(members_buf, v4GrpMembersCount, UI_ARG_INT("count", members));
            out[n++] = (info_row){ "users", members_buf, TR(v4GrpMembersRow), ROW_PLAIN, NULL };
        }
        if (c->invite_link) out[n++] = (info_row){ "link", c->invite_link, TR(v4GrpInviteRowLabel), ROW_COPY, c->invite_link };
    }
    if (c->type != VM_ROOM_SAVED) out[n++] = (info_row){ "bell", TR(v4GrpNotify), notify_sub(c), ROW_NOTIFY, NULL };
    if (c->type == VM_ROOM_PRIVATE && c->peer_id && c->peer_id[0] && bridge_friends_supported(g_ui.b)) {
        out[n++] = (info_row){ "dpFlag", TR(v4ContactsReport), "", ROW_REPORT, NULL };
        if (bridge_friend_find(g_ui.b, c->peer_id)) out[n++] = (info_row){ "dpUserMinus", TR(contactsDeleteFriend), "", ROW_DELETE, NULL };
    }
    /* 群管理入口（022 T041）：群主给“解散群组”，其余给“退出群组”（角色还不知道时也给退出，确认时再按角色分流） */
    if (c->type == VM_ROOM_GROUP && bridge_friends_supported(g_ui.b)) out[n++] = (info_row){ "dpFlag", TR(v4GrpReport), "", ROW_GREPORT, NULL };
    if (c->type == VM_ROOM_GROUP && bridge_groups_supported(g_ui.b)) {
        out[n++] = (info_row){ "settings", TR(v4GrpManage), TR(v4GrpManageHint), ROW_GMANAGE, NULL };
        if (pf->my_role == BRIDGE_ROLE_OWNER) out[n++] = (info_row){ "trash", TR(v4GrpDissolve), "", ROW_GDISSOLVE, NULL };
        else out[n++] = (info_row){ "logout", TR(v4GrpLeave), "", ROW_GLEAVE, NULL };
    }
    return n;
}

/* ---- 快捷按钮：发消息、静音、复制用户名（私聊且有用户名） ---- */
enum { QB_MESSAGE, QB_MUTE, QB_COPY };
static const char *quick_username(const vm_chat *c, const vm_profile *pf) { return pf->username ? pf->username : c->username; }
static int quick_count(const vm_chat *c, const vm_profile *pf) {
    if (c->type == VM_ROOM_SAVED) return 1;
    return c->type == VM_ROOM_PRIVATE && quick_username(c, pf) ? 3 : 2;
}
static cui_rect quick_btn(const vm_chat *c, const vm_profile *pf, int i) {
    int n = quick_count(c, pf);
    float gap = 8, w = (323 - 16 - gap * (float)(n - 1)) / (float)n;
    return RECT(16 + i * (w + gap), 218, w, 63);
}
static cui_rect info_row_rect(int i) { return RECT(8, 291 + i * 57, 323, 57); }

/* ---- 面板下半部分的纵向排布（绘制与点击共用）：群成员段、媒体页签、页签内容、底部状态行 ---- */
#define MEMBERS_SHOWN_MAX 50   /* 面板里最多列这么多成员（核心一次取 500；完整列表等群管理页） */
#define MEMBER_ROW_H 52.0f
#define FILE_ROW_H 60.0f
#define STATE_ROW_H 44.0f
typedef struct {
    int nrows;
    int nmem;                   /* 列出的成员数 */
    float mem_y;                /* 成员段起点（分隔条）；没有成员段时为 -1 */
    float tabs_y;               /* 页签行起点；不显示页签为 -1 */
    float items_y;              /* 页签内容起点 */
    float cell;                 /* 图片格子边长 */
    float state_y;              /* 底部状态行（加载中 / 加载更多 / 重试）；没有为 -1 */
    int state;                  /* 0 无、1 加载中、2 加载更多、3 失败重试 */
    float h;                    /* 内容总高 */
} panel_lay;

static int dbg_thumb_reqs;   /* 上一帧向图片缓存要缩略图的格子数（无头场景核对只请求可见区域附近） */
int info_debug_thumb_reqs(void) { return dbg_thumb_reqs; }
static int media_tab(void) { return g_ui.info_tab >= 0 && g_ui.info_tab < VM_MEDIA_TABS ? g_ui.info_tab : VM_MEDIA_MEDIA; }
#define EMPTY_H 120.0f
static bool media_empty(const vm_media *md) { return md->state == VM_LOAD_READY && md->count == 0; }

static panel_lay panel_layout(const vm_chat *c, const vm_profile *pf, float w) {
    panel_lay L = { .mem_y = -1, .tabs_y = -1, .state_y = -1 };
    info_row rows[INFO_ROWS_MAX];
    L.nrows = info_rows(c, pf, rows);
    float y = 291 + L.nrows * 57 + 8;
    if (c->type == VM_ROOM_GROUP && pf->nmembers > 0) {
        L.mem_y = y;
        L.nmem = pf->nmembers < MEMBERS_SHOWN_MAX ? pf->nmembers : MEMBERS_SHOWN_MAX;
        y += 10 + 40 + L.nmem * MEMBER_ROW_H + 8;
    }
    if (c->type != VM_ROOM_SAVED) {
        const vm_media *md = bridge_media(g_ui.b, media_tab());
        L.tabs_y = y;
        y += 10 + 8 + 46 + 4;
        L.items_y = y;
        L.cell = (w - 4 - 4) / 3;
        if (media_tab() == VM_MEDIA_MEDIA) y += (float)((md->count + 2) / 3) * (L.cell + 2);
        else y += 6 + md->count * FILE_ROW_H;
        if (media_empty(md)) y += EMPTY_H;
        L.state = md->state == VM_LOAD_LOADING ? 1 : md->state == VM_LOAD_FAILED ? 3 : md->has_more ? 2 : 0;
        if (L.state) {
            L.state_y = y;
            y += STATE_ROW_H;
        }
        y += 8;
    }
    L.h = y;
    return L;
}

static const char *role_tag(int role) {
    return role == BRIDGE_ROLE_OWNER ? TR(groupRoleOwner) : role == BRIDGE_ROLE_ADMIN ? TR(groupRoleAdmin) : NULL;
}

static void paint_info_body(cui_ctx *ui, cui_rect r, void *user) {
    panel_data *d = user;
    const vm_chat *c = bridge_current_chat(g_ui.b);
    cui_draw_rect(ui, r, CUI_CORNERS(0), P.bg);
    if (!c) return;
    const vm_profile *pf = bridge_profile(g_ui.b);
    float cx = r.x + r.w / 2;
    draw_avatar_src(ui, cx - 55, r.y + 6, 110, c->name, c->av, c->type == VM_ROOM_SAVED, c->online, P.bg, &c->avs);
    const char *title = c->remark ? c->remark : c->name;
    draw_line_ell(ui, F_SEMI, 20, MAX(r.x + 16, cx - text_w(ui, F_SEMI, 20, title, -1) / 2), r.y + 130, 28, P.text, title, r.w - 32);
    /* 副标题：有备注时为对方昵称；收藏夹“仅自己可见” */
    const char *sub = c->type == VM_ROOM_SAVED ? TR(v4ChatSavedSubtitle) : c->remark && c->nickname ? c->nickname : "";
    if (sub[0]) draw_line_ell(ui, F_REG, 13, MAX(r.x + 16, cx - line_w(ui, F_REG, 13, sub) / 2), r.y + 162, 18, P.text2, sub, r.w - 32);
    bool acc;
    const char *st = chat_status(c, &acc);
    if (st[0]) draw_line_ell(ui, F_REG, 13, MAX(r.x + 16, cx - text_w(ui, F_REG, 13, st, -1) / 2), r.y + 184, 18, acc ? P.accent : P.text2, st, r.w - 32);

    int nq = quick_count(c, pf);
    for (int i = 0; i < nq; i++) {
        cui_rect q = quick_btn(c, pf, i);
        cui_rect qr = RECT(r.x + q.x, r.y + q.y, q.w, q.h);
        bool h = d->hovered && in_rect(d->mouse, q);
        cui_draw_rect(ui, qr, CUI_CORNERS(12), h ? cui_mix(P.accent_soft, P.accent, 0.08f) : P.accent_soft);
        const char *ic = i == QB_MESSAGE ? "chats" : i == QB_MUTE ? (c->muted ? "mute" : "bell") : "copy";
        const char *lb = i == QB_MESSAGE ? TR(contactsSendMessage) : i == QB_MUTE ? (c->muted ? TR(chatMutedLabel) : TR(v4GrpNotify)) : TR(msgactCopy);
        icon_at(ui, ic, qr.x + (q.w - 24) / 2, qr.y + 10, 24, P.accent);
        float lw = MIN(text_w(ui, F_MED, 12, lb, -1), q.w - 12);
        draw_line_ell(ui, F_MED, 12, qr.x + (q.w - lw) / 2, qr.y + 38, 17, P.accent, lb, q.w - 12);
    }
    info_row rows[INFO_ROWS_MAX];
    int n = info_rows(c, pf, rows);
    for (int i = 0; i < n; i++) {
        cui_rect q = info_row_rect(i);
        cui_rect qr = RECT(r.x + q.x, r.y + q.y, q.w, q.h);
        if (d->hovered && rows[i].kind != ROW_PLAIN && in_rect(d->mouse, q)) cui_draw_rect(ui, qr, CUI_CORNERS(12), P.bg_hover);
        icon_at(ui, rows[i].icon, qr.x + 18, qr.y + 16, 24, rows[i].kind >= ROW_REPORT ? P.danger : P.icon);
        bool toggle = rows[i].kind == ROW_NOTIFY;
        if (rows[i].kind == ROW_REPORT || rows[i].kind == ROW_DELETE || rows[i].kind == ROW_GREPORT) {   /* 危险操作：单行红字 */
            draw_line_ell(ui, F_REG, 15, qr.x + 60, qr.y + 18, 20, P.danger, rows[i].title, 245);
            continue;
        }
        draw_line_ell(ui, F_REG, 15, qr.x + 60, qr.y + 9, 20, rows[i].kind == ROW_COPY ? P.accent : P.text, rows[i].title, toggle ? 190 : 245);
        draw_line_ell(ui, F_REG, 13, qr.x + 60, qr.y + 29, 18, P.text2, rows[i].sub, toggle ? 190 : 245);
        if (toggle) {
            cui_rect t = RECT(qr.x + q.w - 18 - 36, qr.y + 19, 36, 20);
            cui_draw_rect(ui, t, CUI_CORNERS(10), c->notify ? P.accent : cui_alpha(P.text3, 0.5f));
            cui_draw_circle(ui, V2(c->notify ? t.x + 26 : t.x + 10, t.y + 10), 8, CUI_RGB(0xffffff));
        }
    }
    panel_lay L = panel_layout(c, pf, r.w);
    if (L.mem_y >= 0) {   /* 群成员：段标题 + 每人一行（头像、名字、@用户名、群主 / 管理员标签） */
        float y = r.y + L.mem_y;
        cui_draw_rect(ui, RECT(r.x, y, r.w, 10), CUI_CORNERS(0), P.bg2);
        char head[64];
        TRF(head, v4GrpMembersSec, UI_ARG_INT("count", pf->member_count > 0 ? pf->member_count : pf->nmembers));
        draw_str(ui, F_SEMI, 14, r.x + 20, y + 10 + 12, 20, P.accent, head, -1);
        y += 50;
        for (int i = 0; i < L.nmem; i++) {
            const vm_member *m = &pf->members[i];
            float iy = y + i * MEMBER_ROW_H;
            const char *name = m->name ? m->name : m->id ? m->id : "";
            if (d->hovered && in_rect(d->mouse, RECT(0, y - r.y + i * MEMBER_ROW_H, r.w, MEMBER_ROW_H)))
                cui_draw_rect(ui, RECT(r.x + 8, iy, r.w - 16, MEMBER_ROW_H), CUI_CORNERS(12), P.bg_hover);
            draw_avatar_src(ui, r.x + 20, iy + 6, 40, name, m->av, false, false, P.bg, &m->avs);
            const char *tag = role_tag(m->role);
            float tw = tag ? text_w(ui, F_REG, 12, tag, -1) : 0;
            float maxw = r.w - 72 - 20 - (tag ? tw + 12 : 0);
            if (m->username) {
                char at[160];
                snprintf(at, sizeof at, "@%s", m->username);
                draw_line_ell(ui, F_REG, 15, r.x + 72, iy + 5, 20, P.text, name, maxw);
                draw_line_ell(ui, F_REG, 13, r.x + 72, iy + 26, 18, P.text2, at, maxw);
            } else draw_line_ell(ui, F_REG, 15, r.x + 72, iy + 16, 20, P.text, name, maxw);
            if (tag) draw_str(ui, F_REG, 12, r.x + r.w - 20 - tw, iy + 17, 18, P.accent, tag, -1);
        }
    }
    if (L.tabs_y < 0) return;
    float y = r.y + L.tabs_y;
    cui_draw_rect(ui, RECT(r.x, y, r.w, 10), CUI_CORNERS(0), P.bg2);
    y += 10 + 8;
    /* 共享媒体页签：图片 / 文件 / 链接 / 语音（同 Android MediaTabs） */
    const char *TABS[VM_MEDIA_TABS] = { TR(searchTypeImage), TR(searchTypeFile), TR(v4InfoTabLinks), TR(v4InfoTabVoice) };
    float tabw = (r.w - 16) / VM_MEDIA_TABS;
    int tab = media_tab();
    for (int i = 0; i < VM_MEDIA_TABS; i++) {
        float lw = MIN(text_w(ui, F_MED, 15, TABS[i], -1), tabw - 14);
        float tx = r.x + 8 + i * tabw;
        draw_line_ell(ui, F_MED, 15, tx + (tabw - lw) / 2, y + 12, 21, tab == i ? P.accent : P.text2, TABS[i], lw + 1);
        if (tab == i) cui_draw_rect(ui, RECT(tx + (tabw - lw) / 2 - 6, y + 42, lw + 12, 3), (cui_corners){ 3, 3, 0, 0 }, P.accent);
    }
    cui_draw_rect(ui, RECT(r.x, y + 45, r.w, 1), CUI_CORNERS(0), P.sep);
    const vm_media *md = bridge_media(g_ui.b, tab);
    y = r.y + L.items_y;
    if (media_empty(md)) {   /* 没有内容：图标 + 说明（同 Android RoomMediaEmpty） */
        const char *icon = tab == VM_MEDIA_MEDIA ? "image" : tab == VM_MEDIA_FILE ? "file" : tab == VM_MEDIA_LINK ? "link" : "mic";
        const char *txt = tab == VM_MEDIA_MEDIA ? TR(v4InfoEmptyMedia) : tab == VM_MEDIA_FILE ? TR(v4InfoEmptyFiles)
                        : tab == VM_MEDIA_LINK ? TR(v4InfoEmptyLinks) : TR(v4InfoEmptyVoice);
        icon_c(ui, icon, RECT(r.x, y + 24, r.w, 32), 28, P.text3);
        float tw = MIN(text_w(ui, F_REG, 14, txt, -1), r.w - 32);
        draw_line_ell(ui, F_REG, 14, r.x + (r.w - tw) / 2, y + 66, 20, P.text2, txt, tw + 1);
    }
    const char *room = bridge_current_room(g_ui.b);
    if (tab == VM_MEDIA_MEDIA) {
        for (int i = 0; i < md->count; i++) {
            const vm_media_item *it = &md->items[i];
            int av = it->av >= 1 && it->av <= 7 ? it->av : 3;
            cui_rect cell = RECT(r.x + 2 + (i % 3) * (L.cell + 2), y + (i / 3) * (L.cell + 2), L.cell, L.cell);
            cui_texture tex = 0;
            int tw = 0, th = 0, st = 0;
            /* 只给可见区域附近的格子请求缩略图（上下各多半行）；滚出去很远的格子画占位，滚回来再请求 */
            bool near = near_view_y(cell.y, cell.h, 0, cui_viewport_size(ui).y, L.cell * 0.5f);
            if (near && room && imgcache_active() && it->att_key && it->att_key[0] && (it->att_thumb || (!it->video && (it->att_size < 0 || it->att_size <= 8 << 20)))) {
                /* 同 Android：有缩略图用缩略图；图片没有缩略图且不超过 8 MB 用原图（核心按 max_px 缩小）；视频没有缩略图不下载视频本身 */
                cc_image_ref ref = { .kind = CC_IMAGE_ATTACHMENT, .owner = room, .version = it->att_thumb ? it->att_thumb : it->att_key, .max_px = 400 };
                tex = imgcache_get(&ref, &st, &tw, &th);
                dbg_thumb_reqs++;
            }
            if (tex && tw > 0 && th > 0) {   /* cover 裁成正方形 */
                float as = (float)tw / (float)th;
                cui_rect uv = as > 1 ? RECT((1 - 1 / as) * 0.5f, 0, 1 / as, 1) : RECT(0, (1 - as) * 0.5f, 1, as);
                cui_draw_image(ui, tex, cell, uv, CUI_CORNERS(0), CUI_RGB(0xffffff));
            } else {
                cui_draw_rect_gradient(ui, cell, CUI_CORNERS(0), CUI_RGB(AV_TOP[av]), CUI_RGB(AV_BOT[av]));
                icon_c(ui, "image", cell, 28, cui_alpha(CUI_RGB(0xffffff), 0.8f));
            }
            if (it->video) {
                cui_draw_circle(ui, V2(cell.x + cell.w / 2, cell.y + cell.h / 2), 16, CUI_RGBA(0x00000099));
                icon_c(ui, "play", RECT(cell.x + cell.w / 2 - 10, cell.y + cell.h / 2 - 10, 20, 20), 20, CUI_RGB(0xffffff));
            }
        }
    } else {
        for (int i = 0; i < md->count; i++) {
            const vm_media_item *it = &md->items[i];
            float iy = y + 6 + i * FILE_ROW_H;
            bool voice = tab == VM_MEDIA_VOICE, link = tab == VM_MEDIA_LINK;
            if (link) {   /* 圆角方块徽标：站点首字母 */
                cui_draw_rect(ui, RECT(r.x + 16, iy + 2, 44, 44), CUI_CORNERS(10), P.accent_soft);
                float bw = text_w(ui, F_SEMI, 17, it->badge, -1);
                draw_str(ui, F_SEMI, 17, r.x + 16 + (44 - bw) / 2, iy + 13, 22, P.accent, it->badge, -1);
            } else {
                cui_draw_circle(ui, V2(r.x + 16 + 22, iy + 24), 22, P.accent_soft);
                icon_at(ui, voice ? "mic" : "file", r.x + 16 + 10, iy + 12, 24, P.accent);
            }
            draw_line_ell(ui, F_REG, 15, r.x + 72, iy + 4, 20, P.text, it->title ? it->title : "", r.w - 88);
            if (it->sub) draw_line_ell(ui, F_REG, 13, r.x + 72, iy + 26, 18, P.text2, it->sub, r.w - 88);
        }
    }
    if (L.state) {
        cui_rect sr = RECT(r.x, r.y + L.state_y, r.w, STATE_ROW_H);
        const char *t = L.state == 1 ? TR(meLoading) : L.state == 2 ? TR(searchLoadMore) : TR(msgReadsRetry);
        float tw = text_w(ui, F_MED, 14, t, -1);
        bool h = L.state != 1 && d->hovered && in_rect(d->mouse, RECT(0, L.state_y, r.w, STATE_ROW_H));
        if (h) cui_draw_rect(ui, RECT(sr.x + 8, sr.y + 2, sr.w - 16, sr.h - 4), CUI_CORNERS(10), P.bg_hover);
        draw_str(ui, F_MED, 14, sr.x + (sr.w - tw) / 2, sr.y + 12, 20, L.state == 1 ? P.text2 : P.accent, t, -1);
    }
}

static void copy_text(cui_ctx *ui, const char *text) {
    ed_clipboard cb = ui_clipboard(ui);
    if (cb.set_text) cb.set_text(cb.user, text);
    overlay_toast(TR(v4ContactsCopied), 0);
}

/* 共享媒体条目点击：窄屏面板盖住聊天区时先关面板，再跳到消息（不在窗口里时 cc_timeline_jump） */
static void open_media_item(const vm_media_item *it, int tab) {
    if (tab == VM_MEDIA_LINK) {   /* 链接：http / https 用系统浏览器，群邀请链接进加群流程（打不开复制并提示） */
        if (it->url) cp_open_link(it->url);
        return;
    }
    if (!it->message_id) return;
    char id[257];
    snprintf(id, sizeof id, "%s", it->message_id);
    if (g_ui.lay.info_over_chat) g_ui.info_open = false;
    if (tab == VM_MEDIA_MEDIA && page_chat_open_viewer(id)) return;   /* 消息在已载入的窗口里：直接开查看器 */
    page_chat_jump(id);   /* 不在窗口里：先跳到消息所在位置 */
}

/* 无头场景用：上一帧资料面板在窗口里的位置（没有显示时 w 为 0） */
static cui_rect dbg_body;
bool info_debug_body_rect(cui_rect *out) {
    if (!g_ui.info_open) dbg_body = RECT(0, 0, 0, 0);   /* 面板关了 page_info_panel 不再调用，清掉上次的位置 */
    if (out) *out = dbg_body;
    return dbg_body.w > 0;
}
cui_rect info_debug_quick_btn(int i) {
    const vm_chat *c = bridge_current_chat(g_ui.b);
    const vm_profile *pf = bridge_profile(g_ui.b);
    if (!c || i < 0 || i >= quick_count(c, pf)) return RECT(0, 0, 0, 0);
    cui_rect q = quick_btn(c, pf, i);
    return RECT(dbg_body.x + q.x, dbg_body.y + q.y, q.w, q.h);
}
int info_debug_rows(const char **titles, const char **subs, int cap) {
    const vm_chat *c = bridge_current_chat(g_ui.b);
    if (!c) return 0;
    info_row rows[INFO_ROWS_MAX];
    int n = info_rows(c, bridge_profile(g_ui.b), rows);
    for (int i = 0; i < n && i < cap; i++) {
        if (titles) titles[i] = rows[i].title;
        if (subs) subs[i] = rows[i].sub;
    }
    return n;
}
/* 成员行（第 i 个）在窗口里的位置：面板里没有成员段或 i 越界返回宽度 0 的矩形 */
static cui_rect member_row_rect(const panel_lay *L, int i) {
    if (L->mem_y < 0 || i < 0 || i >= L->nmem) return RECT(0, 0, 0, 0);
    return RECT(0, L->mem_y + 50 + i * MEMBER_ROW_H, SHELL_INFO_W - 1, MEMBER_ROW_H);
}
cui_rect info_debug_member_rect(int i) {
    const vm_chat *c = bridge_current_chat(g_ui.b);
    if (!c || dbg_body.w <= 0) return RECT(0, 0, 0, 0);
    panel_lay L = panel_layout(c, bridge_profile(g_ui.b), dbg_body.w);
    cui_rect q = member_row_rect(&L, i);
    return q.w > 0 ? RECT(dbg_body.x + q.x, dbg_body.y + q.y, q.w, q.h) : q;
}
cui_rect info_debug_row_rect(int i) {
    cui_rect q = info_row_rect(i);
    return RECT(dbg_body.x + q.x, dbg_body.y + q.y, q.w, q.h);
}
/* 面板下半部分的位置：0 成员段、1 页签行、2 页签内容起点、3 底部状态行（不显示时返回 false） */
bool info_debug_section(int which, cui_rect *out) {
    const vm_chat *c = bridge_current_chat(g_ui.b);
    if (!c || dbg_body.w <= 0) return false;
    panel_lay L = panel_layout(c, bridge_profile(g_ui.b), dbg_body.w);
    float y = which == 0 ? L.mem_y : which == 1 ? L.tabs_y + 18 : which == 2 ? L.items_y : L.state_y;
    if ((which == 0 && L.mem_y < 0) || (which == 1 && L.tabs_y < 0) || (which == 2 && L.tabs_y < 0) || (which == 3 && L.state_y < 0)) return false;
    float h = which == 0 ? 50 + L.nmem * MEMBER_ROW_H : which == 1 ? 46 : which == 2 ? (L.state_y >= 0 ? L.state_y : L.h - 8) - L.items_y : STATE_ROW_H;
    if (out) *out = RECT(dbg_body.x, dbg_body.y + y, dbg_body.w, h);
    return true;
}

void page_info_panel(cui_ctx *ui) {
    const vm_chat *c = bridge_current_chat(g_ui.b);
    dbg_body = RECT(0, 0, 0, 0);
    dbg_thumb_reqs = 0;
    if (!c) return;
    cui_box(ui, .width = CUI_PX(1), .height = CUI_FILL, .bg = P.sep);
    cui_column(ui, .width = g_ui.lay.info_over_chat ? CUI_FILL : CUI_PX(g_ui.lay.info - 1), .height = CUI_FILL, .bg = P.bg) {
        static panel_data hd, bd;
        cui_canvas_result h = cui_canvas(ui, "info-head", CUI_FILL, CUI_PX(56), paint_info_head, &hd, sizeof hd);
        hd.mouse = h.mouse; hd.hovered = h.hovered;
        if (h.clicked && in_rect(h.mouse, RECT(8, 8, 40, 40))) g_ui.info_open = false;
        const vm_profile *pf = bridge_profile(g_ui.b);
        panel_lay L = panel_layout(c, pf, SHELL_INFO_W - 1);
        cui_scroll(ui, .id = "info-scroll", .width = CUI_FILL, .height = CUI_FILL) cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_CENTER) {
            /* 内容按设计稿固定宽度排（快捷按钮、资料行都是 323 宽）；盖住聊天区变宽时居中 */
            cui_canvas_result b = cui_canvas(ui, "info-body", CUI_PX(SHELL_INFO_W - 1), CUI_PX(L.h), paint_info_body, &bd, sizeof bd);
            bd.mouse = b.mouse; bd.hovered = b.hovered;
            dbg_body = b.rect;
            if (b.clicked) {
                int nq = quick_count(c, pf);
                const char *uname = quick_username(c, pf);
                for (int i = 0; i < nq; i++) {
                    if (!in_rect(b.mouse, quick_btn(c, pf, i))) continue;
                    if (i == QB_MESSAGE) g_ui.info_open = false;
                    else if (i == QB_MUTE) {
                        if (c->muted) {
                            bridge_set_muted(g_ui.b, c->id, false);
                            overlay_toast(TR(chatUnmuted), 0);
                        } else {
                            chat_list_open_mute_menu(c, b.rect.x + b.mouse.x, b.rect.y + b.mouse.y);
                        }
                    } else if (i == QB_COPY && uname) {
                        char at[192];
                        snprintf(at, sizeof at, "@%s", uname);
                        copy_text(ui, at);
                    }
                }
                info_row rows[INFO_ROWS_MAX];
                int n = info_rows(c, pf, rows);
                for (int i = 0; i < n; i++) {
                    if (!in_rect(b.mouse, info_row_rect(i))) continue;
                    if (rows[i].kind == ROW_NOTIFY) bridge_set_notify(g_ui.b, c->id, !c->notify);
                    else if (rows[i].kind == ROW_COPY && rows[i].copy) copy_text(ui, rows[i].copy);
                    else if (rows[i].kind == ROW_REMARK) {
                        if (g_ui.lay.info_over_chat) g_ui.info_open = false;
                        page_friends_profile_action(c->peer_id, c->name, FR_ACT_REMARK);
                    } else if (rows[i].kind == ROW_REPORT || rows[i].kind == ROW_DELETE) {
                        if (g_ui.lay.info_over_chat) g_ui.info_open = false;   /* 窄屏面板盖住聊天区：先关面板 */
                        page_friends_profile_action(c->peer_id, c->remark ? c->remark : c->name,
                                                    rows[i].kind == ROW_REPORT ? FR_ACT_REPORT : FR_ACT_DELETE);
                    } else if (rows[i].kind == ROW_GREPORT) {
                        if (g_ui.lay.info_over_chat) g_ui.info_open = false;
                        page_friends_report_room(c->id, c->name);
                    } else if (rows[i].kind == ROW_GMANAGE || rows[i].kind == ROW_GLEAVE || rows[i].kind == ROW_GDISSOLVE) {
                        if (g_ui.lay.info_over_chat) g_ui.info_open = false;
                        page_groups_info_action(c->id, rows[i].kind == ROW_GMANAGE ? GR_ACT_MANAGE
                                                       : rows[i].kind == ROW_GLEAVE ? GR_ACT_LEAVE : GR_ACT_DISSOLVE);
                    }
                }
                float my = b.mouse.y;
                for (int i = 0; i < L.nmem; i++) {   /* 群成员行：打开成员菜单（发消息 / 资料 / 管理） */
                    cui_rect q = member_row_rect(&L, i);
                    if (!in_rect(b.mouse, q)) continue;
                    const vm_member *mem = &pf->members[i];
                    if (mem->id)
                        page_groups_member_menu(c->id, mem->id, mem->name, mem->username, mem->role,
                                                RECT(b.rect.x + q.x, b.rect.y + q.y, q.w, q.h));
                    break;
                }
                if (L.tabs_y >= 0) {
                    float ty = L.tabs_y + 10 + 8;
                    int tab = media_tab();
                    const vm_media *md = bridge_media(g_ui.b, tab);
                    if (my >= ty && my < ty + 46) {
                        int nt = (int)((b.mouse.x - 8) / ((b.rect.w - 16) / VM_MEDIA_TABS));
                        g_ui.info_tab = nt < 0 ? 0 : nt >= VM_MEDIA_TABS ? VM_MEDIA_TABS - 1 : nt;
                    }
                    else if (L.state_y >= 0 && my >= L.state_y && my < L.state_y + STATE_ROW_H) {
                        if (L.state == 2) bridge_media_more(g_ui.b, tab);
                        else if (L.state == 3) bridge_profile_load(g_ui.b);   /* 失败的页签重取（成功过的不动） */
                    } else if (my >= L.items_y && (L.state_y < 0 || my < L.state_y)) {
                        int k = -1;
                        if (tab == VM_MEDIA_MEDIA) {
                            int col = (int)((b.mouse.x - 2) / (L.cell + 2)), row = (int)((my - L.items_y) / (L.cell + 2));
                            if (col >= 0 && col < 3) k = row * 3 + col;
                        } else if (my >= L.items_y + 6) k = (int)((my - L.items_y - 6) / FILE_ROW_H);
                        if (k >= 0 && k < md->count) open_media_item(&md->items[k], tab);
                    }
                }
            }
        }
    }
}
