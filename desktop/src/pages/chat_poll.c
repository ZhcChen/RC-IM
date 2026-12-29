/* 会话页：投票（022 T035）——创建弹窗、气泡里点选项投票 / 改票 / 撤票、菜单里的撤销与结束。
 * 交互参照 iOS（PollCreateView / PollMessageView）与 Android：单选点选项即投、再点自己的选项撤票；多选点一下切换该项并整体提交；
 * 结束投票仅创建者、先确认；结束后选项不可点。投票数据在 bridge 缓存（气泡出现时加载一次、操作后刷新）。 */
#include "chat_internal.h"

#define TAG_TL_POLLCLOSE 142
#define POLL_FORM_MAX BRIDGE_POLL_OPTS_MAX

static bool poll_open;
static char poll_room[257];
static char poll_q[BRIDGE_POLL_Q_MAX * 4 + 1];
static char poll_o[POLL_FORM_MAX][BRIDGE_POLL_OPT_MAX * 4 + 1];
static int poll_uid[POLL_FORM_MAX], poll_n, poll_uid_next;
static int poll_mode;   /* 0 单选 1 多选 */
static bool poll_submitting;
static cui_rect dbg_poll[8];   /* 0 问题 1 添加选项 2 提交 3 第 0 个选项框 4 第 0 个删除 5 多选段 6 单选段 */
static char close_poll[96], close_room[257];

static void poll_reset(void) {
    poll_q[0] = 0;
    poll_n = 2;
    for (int i = 0; i < POLL_FORM_MAX; i++) {
        poll_o[i][0] = 0;
        poll_uid[i] = ++poll_uid_next;
    }
    poll_mode = 0;
    poll_submitting = false;
}
/* 退出登录 / 换账号：创建弹窗、草稿和待确认的结束投票属于原账号，全部清掉 */
void cp_poll_reset(void) {
    poll_reset();
    poll_open = false;
    poll_room[0] = 0;
    close_poll[0] = close_room[0] = 0;
}
void cp_poll_open(void) {
    if (!bridge_poll_can_create(g_ui.b)) { overlay_toast(TR(pollCreateForbidden), 0); return; }
    poll_reset();
    cp_remember_room(poll_room, sizeof poll_room);
    poll_open = true;
}
bool cp_poll_is_open(void) { return poll_open; }
/* 无头场景 / 单测：表单位置与直接填内容 */
bool chat_debug_poll_rect(const char *what, cui_rect *out) {
    static const char *const N[] = { "question", "add", "submit", "opt0", "del0", "multi", "single" };
    cui_rect r = RECT(0, 0, 0, 0);
    for (int i = 0; i < 7; i++)
        if (!strcmp(what, N[i])) r = dbg_poll[i];
    if (out) *out = r;
    return r.w > 0;
}
void page_chat_poll_set(const char *question, const char *const *options, int n, int mode) {
    if (question) snprintf(poll_q, sizeof poll_q, "%s", question);
    for (int i = 0; options && i < n && i < POLL_FORM_MAX; i++) snprintf(poll_o[i], sizeof poll_o[i], "%s", options[i]);
    if (n >= 2 && n <= POLL_FORM_MAX) poll_n = n;
    if (mode >= 0) poll_mode = mode ? 1 : 0;
}
int page_chat_poll_options(void) { return poll_n; }

static void poll_submit(void) {
    const char *opts[POLL_FORM_MAX];
    for (int i = 0; i < poll_n; i++) opts[i] = poll_o[i];
    if (!bridge_poll_form_ok(poll_q, opts, poll_n, NULL)) { overlay_toast(TR(pollInvalid), 0); return; }
    if (!bridge_poll_create(g_ui.b, poll_q, opts, poll_n, poll_mode == 1)) { overlay_toast(TR(pollCreateFailed), 0); return; }
    poll_submitting = true;
}

static void build_poll_modal(cui_ctx *ui) {
    memset(dbg_poll, 0, sizeof dbg_poll);
    if (poll_open && !cp_same_room(poll_room)) poll_open = false;
    if (!poll_open) return;
    poll_submitting = poll_submitting && bridge_poll_create_busy(g_ui.b);   /* 失败结果到达后可再提交 */
    if (!overlay_modal_begin(ui, "pollcreate", TR(pollCreate), 480, &poll_open, poll_submitting)) return;
    const char *opts[POLL_FORM_MAX];
    for (int i = 0; i < poll_n; i++) opts[i] = poll_o[i];
    int valid = 0;
    bool ok = bridge_poll_form_ok(poll_q, opts, poll_n, &valid);
    cui_column(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 16, .gap = 10) {
        ui_input(ui, "poll-q", poll_q, sizeof poll_q, &(ui_input_opts){ .label = TR(pollQuestion), .placeholder = TR(pollQuestion), .autofocus = true,
                                                                       .disabled = poll_submitting });
        dbg_poll[0] = cui_last_rect(ui);
        for (int i = 0; i < poll_n; i++) {
            char id[24], ph[96];
            snprintf(id, sizeof id, "poll-o%d", poll_uid[i]);
            TRF(ph, pollOption, UI_ARG_INT("number", i + 1));
            int del = -1;
            cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
                ui_input(ui, id, poll_o[i], sizeof poll_o[i], &(ui_input_opts){ .placeholder = ph, .disabled = poll_submitting });
                if (i == 0) dbg_poll[3] = cui_last_rect(ui);
                if (poll_n > 2) {
                    snprintf(id, sizeof id, "poll-d%d", poll_uid[i]);
                    if (ui_icon_button(ui, id, "close", TR(pollRemoveOption), poll_submitting)) del = i;
                    if (i == 0) dbg_poll[4] = cui_last_rect(ui);
                }
            }
            if (del >= 0) {   /* 删除一项：后面的前移 */
                int u = poll_uid[del];
                for (int k = del; k + 1 < poll_n; k++) {
                    memcpy(poll_o[k], poll_o[k + 1], sizeof poll_o[k]);
                    poll_uid[k] = poll_uid[k + 1];
                }
                poll_o[poll_n - 1][0] = 0;
                poll_uid[poll_n - 1] = u;
                poll_n--;
                break;
            }
        }
        if (poll_n < POLL_FORM_MAX) {
            if (ui_button(ui, "poll-add", TR(pollAddOption), "plus", UI_BTN_TEXT, CUI_FIT, poll_submitting)) poll_n++;
            dbg_poll[1] = cui_last_rect(ui);
        }
        static const char *seg[2];
        seg[0] = TR(pollModeSingle);
        seg[1] = TR(pollModeMultiple);
        ui_segmented(ui, "poll-mode", seg, 2, &poll_mode, NULL, CUI_FILL);
        dbg_poll[5] = dbg_poll[6] = cui_last_rect(ui);
        dbg_poll[5].x += dbg_poll[5].w / 2;
        dbg_poll[5].w /= 2;
        dbg_poll[6].w /= 2;
        cui_text_ex(ui, poll_mode == 1 ? TR(pollModeMultipleHint) : TR(pollModeSingleHint), &(cui_text_opts){ .font = F_REG, .size = 13, .color = P.text2, .width = CUI_FILL });
        if (!ok && (poll_q[0] || valid > 0))
            cui_text_ex(ui, TR(pollInvalid), &(cui_text_opts){ .font = F_REG, .size = 12, .color = P.danger, .width = CUI_FILL });
        cui_row(ui, .width = CUI_FILL, .gap = 10, .justify = CUI_JUSTIFY_END) {
            if (ui_button(ui, "poll-cancel", TR(pollCancel), NULL, UI_BTN_TEXT, CUI_FIT, poll_submitting)) poll_open = false;
            if (ui_button(ui, "poll-submit", poll_submitting ? TR(pollSubmitting) : TR(pollCreate), "poll", UI_BTN_ACCENT, CUI_FIT, !ok || poll_submitting)) poll_submit();
            dbg_poll[2] = cui_last_rect(ui);
        }
    }
    overlay_modal_end(ui);
}
void cp_build_poll(cui_ctx *ui) { build_poll_modal(ui); }

/* ---- 气泡里点选项 ---- */
static void vote_toggle(const vm_poll *pl, int k) {
    if (pl->closed) { overlay_toast(TR(pollClosed), 0); return; }
    if (bridge_poll_busy(g_ui.b, pl->id)) return;
    const vm_poll_opt *o = &pl->opts[k];
    bool ok;
    if (!pl->multiple) {
        const char *id = o->id;
        ok = o->mine ? bridge_poll_unvote(g_ui.b, pl->id) : bridge_poll_vote(g_ui.b, pl->id, &id, 1);
    } else {
        const char *ids[BRIDGE_POLL_OPTS_MAX];
        int n = 0;
        for (int i = 0; i < pl->nopt; i++)
            if (pl->opts[i].mine != (i == k)) ids[n++] = pl->opts[i].id;   /* 异或：点的那项取反 */
        ok = n == 0 ? bridge_poll_unvote(g_ui.b, pl->id) : bridge_poll_vote(g_ui.b, pl->id, ids, n);
    }
    if (!ok) overlay_toast(TR(pollActionFailed), 0);
}
/* 消息行里点投票：选项投票 / 改票 / 撤票，加载失败点“重试”。返回是否处理了点击 */
bool cp_poll_row(const mlay_t *L, cui_ctx *ui, cui_vec2 mouse, bool hovered, bool clicked) {
    const vm_poll *pl = L->poll;
    if (!pl || L->m->kind != VM_K_POLL) return false;
    cui_rect rr = poll_retry_rect(L);
    if (rr.w > 0 && in_rect(mouse, rr)) {
        if (hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
        if (clicked) { bridge_poll_reload(g_ui.b, pl->id); return true; }
        return false;
    }
    for (int k = 0; k < pl->nopt; k++) {
        cui_rect r = poll_opt_rect(L, k);
        if (r.w <= 0 || !in_rect(mouse, r)) continue;
        if (hovered && !pl->closed) cui_set_cursor(ui, CUI_CURSOR_HAND);
        if (clicked) { vote_toggle(pl, k); return true; }
        return false;
    }
    return false;
}

/* ---- 菜单：撤销投票、结束投票 ---- */
int cp_poll_menu_items(const vm_msg *m, ov_item *it) {
    if (m->kind != VM_K_POLL || !m->poll_id) return 0;
    const vm_poll *pl = bridge_poll(g_ui.b, m->poll_id);
    if (pl->state != VM_LOAD_READY || pl->closed || bridge_poll_busy(g_ui.b, pl->id)) return 0;
    int n = 0;
    if (pl->nmine > 0) it[n++] = (ov_item){ .label = TR(pollRevoke), .icon = "dpRefresh", .id = MM_POLL_REVOKE };
    if (pl->creator_me) it[n++] = (ov_item){ .label = TR(pollClose), .icon = "poll", .id = MM_POLL_CLOSE, .flags = OV_ITEM_DANGER };
    return n;
}
void cp_poll_menu_action(const vm_msg *m, int id) {
    if (!m->poll_id) return;
    if (id == MM_POLL_REVOKE) {
        if (!bridge_poll_unvote(g_ui.b, m->poll_id)) overlay_toast(TR(pollActionFailed), 0);
    } else if (id == MM_POLL_CLOSE) {
        snprintf(close_poll, sizeof close_poll, "%s", m->poll_id);
        cp_remember_room(close_room, sizeof close_room);
        overlay_dialog(TAG_TL_POLLCLOSE, &(ov_dialog){ .title = TR(pollClose), .body = TR(pollCloseBody), .ok = TR(pollClose), .icon = "poll", .danger = true });
    }
}
void cp_poll_take_results(void) {
    ov_result res;
    while (overlay_take_tag(TAG_TL_POLLCLOSE, &res))
        if (res.id == OV_DLG_OK && cp_same_room(close_room) && !bridge_poll_close(g_ui.b, close_poll)) overlay_toast(TR(pollActionFailed), 0);
}

/* 创建投票的结果：成功关弹窗（新消息由时间线带来），失败留着表单让用户重试（提示走通用路径） */
bool cp_tools_result(const bridge_tool_result *r) {
    if (r->op == BTL_OP_SEND_TR) return cp_sendtr_result(r);   /* 发送前翻译：失败交给通用提示 */
    if (r->op != BTL_OP_POLL_CREATE) return false;
    poll_submitting = false;
    if (r->status == BRIDGE_RES_OK) {
        poll_open = false;
        return true;
    }
    return r->status == BRIDGE_RES_CANCELLED;
}
