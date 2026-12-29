/* 会话页：消息右键菜单、撤回 / 删除确认、回应选择与跳转入口（022 T023 / T030 / T031）。 */
#include "chat_internal.h"

#define MSG_MENU_MAX 30
#ifdef __APPLE__
#define KBD_REPLY "⌘R"
#else
#define KBD_REPLY "Ctrl+R"
#endif
cui_rect cp_msgs_area;   /* 上一帧消息区（不含输入栏）的窗口坐标 */
bool cp_msgs_focus;      /* 上次点的是消息行（多选 Del 键；复核 M1） */
char cp_menu_msg[257], cp_menu_room[257];   /* 菜单打开时的消息与会话（结果到达时已换会话就作废；复核 L5） */
static char confirm_room[257];               /* 确认框打开时的会话（确认时已换会话就作废） */

/* 菜单条目（纯逻辑，无头场景与菜单共用）：返回条数 */
static int msg_menu_items(const vm_msg *m, ov_item *it) {
    int n = 0;
    bool undelivered = m->me && (m->status == VM_ST_FAILED || m->status == VM_ST_UNCERTAIN);
    if (undelivered) {
        it[n++] = (ov_item){ .label = TR(outgoingRetry), .icon = "dpRefresh", .id = MM_RETRY };
        it[n++] = (ov_item){ .label = TR(convDiscardAction), .icon = "trash", .id = MM_DISCARD, .flags = OV_ITEM_DANGER };
        return n;
    }
    /* 附件（022 T032）：上传中可取消；已发出的可下载（下载中可取消）、另存为、在文件夹中显示（本机有文件时）、复制 */
    bool att = m->natt > 0 && (m->kind == VM_K_IMAGE || m->kind == VM_K_FILE);
    if (att && m->uploading) it[n++] = (ov_item){ .label = TR(outgoingCancel), .icon = "close", .id = MM_UP_CANCEL };
    bool sent_att = att && !m->uploading && m->att_key && m->att_key[0];
    if (sent_att) {
        const bridge_dl *dl = bridge_download_state(g_ui.b, m);
        const char *have = bridge_attachment_path(g_ui.b, m);
        if (dl && dl->state == BRIDGE_DL_RUNNING) it[n++] = (ov_item){ .label = TR(msgactCancel), .icon = "close", .id = MM_DL_CANCEL };
        else if (!have) it[n++] = (ov_item){ .label = TR(attachDownload), .icon = "download", .id = MM_DOWNLOAD };
        if (!dl || dl->state != BRIDGE_DL_RUNNING)   /* 正在下载时选的路径会被丢掉：不显示（T032 复核 M1） */
            it[n++] = (ov_item){ .label = TR(v4AttachSaveAs), .icon = "dpDownload", .id = MM_SAVE_AS };
        if (have) it[n++] = (ov_item){ .label = TR(attachOpenFolder), .icon = "folder", .id = MM_REVEAL };
    }
    if (att && (sent_att || m->att_local)) {
        if (m->kind == VM_K_IMAGE) it[n++] = (ov_item){ .label = TR(msgactCopyImage), .icon = "copy", .id = MM_COPY_IMAGE };
        else it[n++] = (ov_item){ .label = TR(msgactCopyFile), .icon = "copy", .id = MM_COPY_FILE };
    }
    /* 复制文本：文字消息复制正文（不含链接标记） */
    if (m->kind == VM_K_TEXT && m->text && m->text[0]) it[n++] = (ov_item){ .label = TR(v4MsgCopyText), .icon = "copy", .id = MM_COPY_TEXT };
    /* 022 T031（设计稿顺序：回应、收藏、已读详情、置顶，再编辑、选择、撤回、删除）。删除 / 撤回在途的不给 */
    bool busy = bridge_msg_busy(g_ui.b, m->id);
    if (!busy && bridge_can_react(g_ui.b, m)) it[n++] = (ov_item){ .label = TR(msgreactAction), .icon = "smile", .id = MM_REACT };
    /* 022 T030（设计稿：回复带 Ctrl+R，转发在收藏之前） */
    if (bridge_can_quote(g_ui.b, m))
        it[n++] = (ov_item){ .label = TR(msgactReply), .icon = "reply", .kbd = KBD_REPLY, .key = CUI_KEY_R, .mods = CUI_MOD_PRIMARY, .id = MM_REPLY };
    if (bridge_can_forward(g_ui.b, m)) it[n++] = (ov_item){ .label = TR(msgactForward), .icon = "forward", .id = MM_FORWARD };
    if (!busy && bridge_can_favorite(g_ui.b, m)) {
        bool fav = bridge_favorited(g_ui.b, m->id) == 1;   /* 不知道（-1）按“收藏” */
        it[n++] = (ov_item){ .label = fav ? TR(msgfavRemove) : TR(msgfavAdd), .icon = "bookmark", .id = fav ? MM_UNFAV : MM_FAV };
    }
    if (!busy && bridge_can_read_details(g_ui.b, m)) it[n++] = (ov_item){ .label = TR(msgReadsTitle), .icon = "eye", .id = MM_READS };
    if (!busy && bridge_can_pin(g_ui.b, m))
        it[n++] = (ov_item){ .label = m->pinned ? TR(msgpinRemove) : TR(msgpinAdd), .icon = m->pinned ? "unpin" : "pin",
                             .id = m->pinned ? MM_UNPIN : MM_PIN };
    /* 编辑（022 T030）：可见性按核心 cc_msg_can_edit，撤回 / 删除在途的、编辑在途时不给（复核 L1）；设计稿顺序在“选择”之前 */
    if (!cp_edit_req && bridge_can_edit(g_ui.b, m) && !bridge_msg_busy(g_ui.b, m->id)) it[n++] = (ov_item){ .label = TR(msgactEdit), .icon = "edit", .id = MM_EDIT };
    n += cp_translate_menu_items(m, it + n);   /* 022 T035：翻译 */
    n += cp_poll_menu_items(m, it + n);   /* 022 T035：撤销投票、结束投票 */
    /* 多选模式下不再给“多选”（会清掉已有选择，复核 M3）；在途的不给（复核 L5） */
    if (!bridge_sel_active(g_ui.b) && bridge_can_select(g_ui.b, m))
        it[n++] = (ov_item){ .label = TR(msgactSelect), .icon = "select", .id = MM_SELECT };
    if (bridge_can_recall(g_ui.b, m)) it[n++] = (ov_item){ .label = TR(msgactRecall), .icon = "recall", .id = MM_RECALL, .flags = OV_ITEM_DANGER };
    if (bridge_can_hide(g_ui.b, m)) it[n++] = (ov_item){ .label = TR(v4MsgDelete), .icon = "trash", .id = MM_DELETE, .flags = OV_ITEM_DANGER };
    return n;
}

void cp_open_msg_menu(const vm_msg *m, float x, float y) {
    /* 群角色还不知道时先加载（撤回他人 / 置顶权限，结果到了下次打开菜单才有）；历史消息不带回应：取一次（022 T031） */
    bridge_group_ensure(g_ui.b);
    if (bridge_can_react(g_ui.b, m)) bridge_reactions_load(g_ui.b, m->id);
    ov_item it[MSG_MENU_MAX];
    int n = msg_menu_items(m, it);
    if (!n) return;
    snprintf(cp_menu_msg, sizeof cp_menu_msg, "%s", m->id);
    const char *room = bridge_current_room(g_ui.b);
    snprintf(cp_menu_room, sizeof cp_menu_room, "%s", room ? room : "");
    overlay_menu_at(TAG_MSG_MENU, it, n, x, y, true);
}

/* 撤回 / 删除提交成功：是正在编辑的那条就当场退出编辑（静默；二轮复核 3，不等下一帧 edit_watch） */
void cp_leave_edit_of(const char *id) {
    if (cp_editing_id[0] && id && strcmp(cp_editing_id, id) == 0) cp_end_edit();
}

const vm_msg *cp_current_msg(const char *id) {
    const vm_timeline *tl = bridge_timeline(g_ui.b);
    for (int i = 0; id && id[0] && i < tl->count; i++)
        if (tl->msgs[i].id && strcmp(tl->msgs[i].id, id) == 0) return &tl->msgs[i];
    return NULL;
}

static void remember_confirm_room(void) {
    const char *room = bridge_current_room(g_ui.b);
    snprintf(confirm_room, sizeof confirm_room, "%s", room ? room : "");
}

/* 撤回确认：自己的消息与群主 / 管理员撤回他人的文案不同（后者对方看到“已被管理员撤回”） */
void cp_confirm_recall(int tag, bool others, int count) {
    remember_confirm_room();
    (void)count;
    overlay_dialog(tag, &(ov_dialog){ .title = others ? TR(msgactAdminRecall) : TR(msgactRecallTitle),
                                      .body = others ? TR(msgactAdminRecallBody) : TR(msgactRecallBody),
                                      .ok = TR(msgactRecallConfirm), .icon = "recall", .danger = true });
}
void cp_confirm_hide(int tag) {
    remember_confirm_room();
    overlay_dialog(tag, &(ov_dialog){ .title = TR(v4MsgDelete), .body = TR(groupruleDeleteBody), .ok = TR(v4MsgDelete),
                                      .icon = "trash", .danger = true });
}

/* 多选里有别人的消息（群主 / 管理员撤回）时用管理员撤回的文案 */
static bool selection_has_others(void) {
    const vm_timeline *tl = bridge_timeline(g_ui.b);
    for (int i = 0; i < tl->count; i++)
        if (tl->msgs[i].id && !tl->msgs[i].me && bridge_sel_has(g_ui.b, tl->msgs[i].id)) return true;
    return false;
}

bool cp_confirm_still_valid(void) {
    const char *room = bridge_current_room(g_ui.b);
    return room && confirm_room[0] && strcmp(room, confirm_room) == 0;
}

void chat_open_sel_confirm(bool recall) {
    bool can_r, can_h;
    bridge_sel_actions(g_ui.b, &can_r, &can_h);
    if (recall && can_r) cp_confirm_recall(TAG_SEL_RECALL_CONFIRM, selection_has_others(), bridge_sel_count(g_ui.b));
    else if (!recall && can_h) cp_confirm_hide(TAG_SEL_HIDE_CONFIRM);
}

bool cp_same_room(const char *room) {
    const char *cur = bridge_current_room(g_ui.b);
    return cur && room && room[0] && strcmp(cur, room) == 0;
}
void cp_remember_room(char *dst, size_t cap) {
    const char *room = bridge_current_room(g_ui.b);
    snprintf(dst, cap, "%s", room ? room : "");
}

/* 打开回应选择（右键“回应”或悬停按钮） */
void cp_open_react_picker(const vm_msg *m) {
    if (!m || !m->id || !bridge_can_react(g_ui.b, m)) return;
    snprintf(cp_react_msg, sizeof cp_react_msg, "%s", m->id);
    cp_remember_room(cp_react_room, sizeof cp_react_room);
    cp_react_open = true;
}
/* 点回应胶囊 / 选择表情：切换本人回应（不做乐观更新）；在途时提示等待 */
void cp_toggle_react(const char *msg_id, const char *key) {
    if (bridge_react_busy(g_ui.b, msg_id)) { overlay_toast(TR(reasonWaitPreviousAction), 0); return; }
    if (!bridge_react(g_ui.b, msg_id, key)) overlay_toast(TR(reasonCannotReact), 0);
}
/* 跳到当前会话的某条消息：在窗口里立即滚过去，不在时请求核心换窗口，到了再滚。hl：到位后短暂高亮那条 */
static void jump_to(const char *id, bool hl) {
    if (!id || !id[0]) return;
    g_ui.jump_hl = false;
    snprintf(cp_jump_id, sizeof cp_jump_id, "%s", id);
    cp_remember_room(cp_jump_room, sizeof cp_jump_room);
    if (!bridge_jump(g_ui.b, id)) {
        cp_jump_id[0] = 0;
        overlay_toast(TR(msgpinJumpFailed), 0);
        return;
    }
    g_ui.jump_hl = hl;
}
/* 引用、置顶、收藏、搜索结果、媒体“在聊天中显示”：落点放在视口上方 1/3，不高亮认不出是哪条（同 Android jumpToMessage） */
void cp_jump_to(const char *id) { jump_to(id, true); }
/* “回到最新”第一次点击跳到第一条未读：落在“未读消息”分隔处，不高亮 */
void cp_jump_to_plain(const char *id) { jump_to(id, false); }
const char *page_chat_jump_target(void) { return cp_jump_id; }
/* 024：跳到 @ 本人的消息并高亮（落点与会话内“@”按钮共用）；不提示失败，由调用方处理 */
bool page_chat_jump_mention(const char *id) {
    if (!id || !id[0]) return false;
    snprintf(cp_jump_id, sizeof cp_jump_id, "%s", id);
    cp_remember_room(cp_jump_room, sizeof cp_jump_room);
    if (!bridge_jump(g_ui.b, id)) {
        cp_jump_id[0] = 0;
        return false;
    }
    g_ui.jump_hl = true;
    snprintf(g_ui.mention_after, sizeof g_ui.mention_after, "%s", id);   /* 按钮从这一条往后找下一条 */
    return true;
}
