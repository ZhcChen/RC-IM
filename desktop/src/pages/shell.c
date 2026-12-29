/* 主界面 shell：分组栏 + 会话列 + 聊天区 + 资料面板（列宽随窗口宽度收放，见 shell_layout.h）；提示条与定时唤醒。 */
#include "pages.h"
#include "theme/palette.h"
#include "ui/assets.h"
#include "ui/geom.h"

#include <stdio.h>
#include <string.h>

ui_state g_ui;

void ui_toast(const char *t) {
    snprintf(g_ui.toast, sizeof g_ui.toast, "%s", t);
    g_ui.toast_until = g_ui.now + 1.8;
}

void pages_set_dark(cui_ctx *ui, bool dark) {
    palette_set(dark);
    palette_apply_cui(ui);
    assets_make_wallpaper(ui);
}

void page_open_chat(const char *room_id) {
    const vm_chat *c = bridge_find_chat(g_ui.b, room_id);
    if (!c) return;
    int unread = c->unread;   /* 进入前的未读数（进入后核心按已读上报清零） */
    /* 024：有未读 @ 且知道最早一条时落在它（定位失败回落到第一条未读，见 page_land_fallback） */
    cc_landing landing = cc_mention_landing(c->mention_first, c->mention_n, unread, false);
    char from[257];
    const char *cur = bridge_current_room(g_ui.b);
    snprintf(from, sizeof from, "%s", cur ? cur : "");
    if (!bridge_open_room(g_ui.b, room_id)) return;
    if (strcmp(from, room_id) != 0) page_chat_switch(from[0] ? from : NULL, room_id);
    g_ui.unseen = 0;
    g_ui.visible_id[0] = 0;
    g_ui.unread_id[0] = 0;
    g_ui.unread_from = -1;
    g_ui.scroll_unread = false;
    g_ui.pending_unread = unread;
    g_ui.land_unread = unread;
    g_ui.land_id[0] = 0;
    g_ui.mention_after[0] = 0;
    g_ui.hl_id[0] = 0;
    g_ui.jump_hl = false;
    if (unread > 0 && landing.kind == CC_LAND_MENTION) snprintf(g_ui.land_id, sizeof g_ui.land_id, "%s", landing.message_id);
    g_ui.await_latest = false;
    /* 真实核心先给本地缓存（没有离线期间的新消息）：按它定首条未读会落在已读的旧消息上，等服务端页到了再定
     * （T022/T023 复核 H1）；期间先显示缓存的底部 */
    g_ui.anchor_wait = unread > 0 && !bridge_timeline_ready(g_ui.b);
    /* 等服务端页期间消息区先转圈（不先闪缓存底部再跳到分隔线），最长 ANCHOR_WAIT_MAX_S 秒；
     * 超时先显示缓存底部（缓存只到上次看过的地方，底部就是未读起点），页到了再定分隔线（同 Android 首屏门禁） */
    g_ui.anchor_reveal_at = g_ui.anchor_wait ? g_ui.now + ANCHOR_WAIT_MAX_S : 0;
    g_ui.anchor_shown = false;
    g_ui.anchor_user_scrolled = false;
    g_ui.need_initial_jump = true;
    if (bridge_timeline_ready(g_ui.b)) page_timeline_arrived();
    else g_ui.scroll_req = 3; /* 时间线还没装配或只有缓存：到了再定（T087 复核 M-2） */
}

void page_timeline_arrived(void) {
    /* 预览缓存期间用户确实主动滚轮 / 拖动滚动条离开底部：分隔线照常标出，视口不再拉走（“回到最新”第一次点击仍先到第一条未读） */
    bool moved = g_ui.anchor_wait && g_ui.anchor_shown && g_ui.anchor_user_scrolled;
    /* 首条未读按 id 记（之后向前翻页插入，下标会变）；有未读时落在它上面，否则贴底（022 T023） */
    const char *id = bridge_unread_anchor(bridge_timeline(g_ui.b), g_ui.pending_unread, NULL);
    snprintf(g_ui.unread_id, sizeof g_ui.unread_id, "%s", id ? id : "");
    g_ui.scroll_unread = id != NULL && !moved;
    g_ui.scroll_req = id || moved ? 0 : 3;
    g_ui.pending_unread = 0;
    g_ui.anchor_wait = false;
    g_ui.anchor_shown = false;
    g_ui.anchor_user_scrolled = false;
    if (moved) g_ui.land_id[0] = 0;   /* @ 落点同理不拉走（会话内“@”按钮可用） */
    /* 024：落点是最早一条未读 @：“未读消息”分隔照常（第一条未读之前），视口改为跳到那条 @ 并高亮；
     * 定位在窗口外时由核心换窗口（BRIDGE_OP_JUMP），失败回落到上面算好的第一条未读 */
    if (g_ui.land_id[0] && g_ui.land_unread > 0) {
        g_ui.scroll_unread = false;
        g_ui.scroll_req = 0;
        if (!page_chat_jump_mention(g_ui.land_id)) page_land_fallback();
    }
}

void page_land_fallback(void) {
    g_ui.land_id[0] = 0;
    g_ui.jump_hl = false;
    g_ui.pending_unread = 0;
    if (!g_ui.unread_id[0]) {   /* 第一条未读还没定（时间线还是缓存）：现在按打开前的未读数取 */
        const char *id = bridge_unread_anchor(bridge_timeline(g_ui.b), g_ui.land_unread, NULL);
        snprintf(g_ui.unread_id, sizeof g_ui.unread_id, "%s", id ? id : "");
    }
    g_ui.scroll_unread = g_ui.unread_id[0] != 0;
    g_ui.scroll_req = g_ui.unread_id[0] ? 0 : 3;
}

/* 下一次需要重绘的时间：数据来源的定时点（发送状态、自动回复）与提示条消失 */
void pages_schedule_wakeup(cui_ctx *ui) {
    double next = 1e9;
    double d = router_in_main(g_ui.rt) ? bridge_next_deadline(g_ui.b) : -1;
    if (d >= 0) next = MIN(next, d);
    double rd = g_ui.rt->next_deadline;   /* 假服务的延迟回复 */
    if (rd >= 0) next = MIN(next, rd);
    if (!router_in_main(g_ui.rt) && g_ui.rt->route == RT_QR) next = MIN(next, 1.0);   /* 扫码页：二维码剩余时间与状态 */
    if (g_ui.toast_until > g_ui.now) next = MIN(next, g_ui.toast_until - g_ui.now);
    if (g_ui.anchor_wait && g_ui.anchor_reveal_at > g_ui.now) next = MIN(next, g_ui.anchor_reveal_at - g_ui.now);   /* 等服务端页超时 */
    if (next < 1e8) cui_request_wakeup(ui, (float)MAX(0.016, next));
}

void page_shell(cui_ctx *ui) {
    bool info = g_ui.info_open && bridge_current_chat(g_ui.b) != NULL;
    shell_layout_calc(cui_viewport_size(ui).x, info, &g_ui.lay);
    /* 资料面板打开或打开时换了会话：取一次用户资料 / 在线状态 / 群资料与成员 / 共享媒体（022 T025 / T031） */
    static char prof_room[257];
    if (info) {
        const vm_chat *c = bridge_current_chat(g_ui.b);
        if (strcmp(prof_room, c->id) != 0) {
            snprintf(prof_room, sizeof prof_room, "%s", c->id);
            bridge_profile_load(g_ui.b);
        }
    } else prof_room[0] = 0;
    cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .bg = P.bg) {
        page_rail(ui);
        if (g_ui.lay.list > 0) page_chat_list(ui);
        if (g_ui.lay.chat > 0) page_chat(ui);
        else g_ui.at_latest = false;
        if (info) page_info_panel(ui);
    }
}
