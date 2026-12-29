/* 会话页：输入框（022 T091）、草稿与编辑消息（022 T030）、引用条、@ 提示、粘贴附件（022 T094）。 */
#include "chat_internal.h"
#include "perf.h"
#include "../bridge_friends.h"   /* bridge_copy_utf8 */

/* ======================================================================== */
/* 输入框（022 T091：多行编辑器，规则见 ui/editor.h）与发送                    */
/* ======================================================================== */


ed_view cp_composer;
bool cp_composer_ready;
char cp_editing_id[257];          /* 正在编辑的消息 id（↑ 或右键“编辑”载入）；空串表示没有在编辑 */
cc_req cp_edit_req;               /* 在途的编辑请求（0 没有）：结果按它对上，换会话后作废；在途时不重复提交 */
bool cp_want_focus;               /* 下一帧把焦点给输入框（右键“编辑”之后） */
char *cp_edit_src;                /* 编辑目标的原文（去掉片段标记）：与核心当前原文比，判断他端有没有改（复核 M2） */
static char *edit_base;               /* 载入后输入框里的正文（经输入过滤：CRLF、Tab、控制字符已转换）：输入框没动过时相等（二轮复核 2） */
static uint64_t edit_watch_gen;
char cp_ebprev[CC_VIEW_DRAFT_PREVIEW + 1];   /* 编辑条预览（原文首行），无头场景经 page_chat_edit_preview 读 */       /* 上次核对编辑目标时的时间线代号 */
int cp_mention_dismissed = -1;    /* Esc 关掉的 @ 位置 */
char cp_draft_room[257];
uint64_t cp_draft_epoch;
bool cp_composer_had_focus;
/* 引用回复（022 T030，同 iOS：换会话作废、发送后清掉；与编辑互斥） */
char cp_quote_id[257], cp_quote_room[257];
char cp_quote_title[192];                /* “回复 某人” */
char cp_quote_prev[256];                 /* 被引用消息的摘要（打开时的快照） */
void cp_quote_clear(void) { cp_quote_id[0] = cp_quote_room[0] = cp_quote_title[0] = cp_quote_prev[0] = 0; }
const char *page_chat_quote(void) { return cp_quote_id; }
const char *page_chat_quote_preview(void) { return cp_quote_id[0] ? cp_quote_prev : ""; }

const char *page_chat_draft(void) { return cp_composer_ready ? editor_text(&cp_composer.ed) : ""; }
const char *page_chat_editing(void) { return cp_editing_id; }
bool page_chat_edit_busy(void) { return cp_edit_req != 0; }
const char *page_chat_edit_preview(void) { return cp_editing_id[0] ? cp_ebprev : ""; }

/* 把会话的草稿载入输入框（没有就清空），记下代次 */
void cp_composer_load_draft(const char *room) {
    snprintf(cp_draft_room, sizeof cp_draft_room, "%s", room ? room : "");
    cp_draft_epoch = 0;
    char *d = room && room[0] ? bridge_draft_load(g_ui.b, room, &cp_draft_epoch) : NULL;
    editor_load_text(&cp_composer.ed, d);   /* 不进撤销历史：Ctrl+Z 不会退回上一个会话的正文（复核 M1） */
    free(d);
    cp_mention_dismissed = -1;
    ed_view_touch(&cp_composer);
}

/* 原文去掉片段标记（\x01 / \x02）后的副本（malloc；失败为 NULL） */
char *cp_plain_dup(const char *s) {
    int n = s ? (int)strlen(s) : 0;
    char *p = malloc((size_t)n + 1);
    if (!p) return NULL;
    ed_copy_plain(s ? s : "", 0, n, p, n + 1);
    return p;
}

static bool cp_edit_from_orig;    /* 编辑框里载的是译前原文（发送前翻译开着时，已翻译的消息按原文编辑、重新翻译）；不是内容里的译文 */
void cp_clear_editing(void) {
    cp_editing_id[0] = 0;
    cp_edit_from_orig = false;
    free(cp_edit_src);
    free(edit_base);
    cp_edit_src = edit_base = NULL;
}

/* 把原文载入输入框（不进撤销历史），记下原文与载入后的正文（take 接管 src） */
static void edit_load(char *src) {
    editor_load_text(&cp_composer.ed, src);
    const char *t = editor_text(&cp_composer.ed);
    size_t n = strlen(t);
    char *base = malloc(n + 1);
    if (base) memcpy(base, t, n + 1);
    free(cp_edit_src);
    free(edit_base);
    cp_edit_src = src;
    edit_base = base;
    ed_view_touch(&cp_composer);
}

/* 退出编辑：放下编辑正文，恢复这个会话的草稿（进入编辑前已写进核心） */
void cp_end_edit(void) {
    cp_clear_editing();
    if (cp_composer_ready) cp_composer_load_draft(cp_draft_room);
}

/* 取消编辑（Esc、编辑条的关闭）：在途的编辑一并取消（不提示，复核 L1），恢复草稿 */
void cp_cancel_edit(void) {
    if (cp_edit_req) bridge_cancel(g_ui.b, cp_edit_req);
    cp_edit_req = 0;
    cp_end_edit();
}

/* 进入编辑：载入核心原文（不是展示文本，复核 L3）。输入框里的草稿已在 bridge 的待写入里（到点照常写进核心，退出编辑时 load
 * 也以它为准）。载入不进撤销历史（复核 M1） */
bool cp_start_edit(const vm_msg *m) {
    if (!cp_composer_ready || !m || !m->id) return false;
    const char *raw = bridge_msg_content(g_ui.b, m->id);
    /* 发送前翻译带来的译前原文：翻译开着时载入原文，保存时按当前输入重新翻译（译文进 content、原文进 original_text，不把旧原文拼进去）；
     * 翻译关着时载入正文里的译文，保存会清掉原文 */
    const char *orig = m->me ? bridge_msg_original(g_ui.b, m->id) : NULL;
    bool use_orig = orig && cp_sendtr_effective(NULL);
    char *plain = cp_plain_dup(use_orig ? orig : raw ? raw : m->text);
    if (!plain) return false;
    edit_load(plain);
    cp_edit_from_orig = use_orig;
    snprintf(cp_editing_id, sizeof cp_editing_id, "%s", m->id);
    cp_mention_dismissed = -1;
    cp_quote_clear();   /* 编辑与引用互斥（设计稿 .dk-bar 同一位置） */
    return true;
}

/* 核对编辑目标（复核 M2；本人撤回 / 删除了它由提交处当场退出，edit_watch 每帧兜底）：
 * - 不在时间线窗口里：保留编辑态与正文（跳转、翻页裁剪、新消息裁剪都会让它离开窗口；核心没有按 id 查窗口外消息状态的接口，
 *   分不清“离开窗口”和“被别处仅自己删除”，保守不退出，提交由服务端裁决；二轮复核 1）；
 * - 在窗口里但被撤回 / 删除（含保留原文的占位）或不能再编辑 → 退出并提示一次（notify）；
 * - 他端改了原文 → 保留编辑态（同 iOS：编辑中不随远端变化退出），输入框没动过就换成新原文，动过就保留用户的改动。 */
void cp_edit_recheck(bool notify) {
    edit_watch_gen = bridge_timeline(g_ui.b)->generation;
    const vm_msg *m = cp_current_msg(cp_editing_id);
    if (!m) return;
    if (!bridge_can_edit(g_ui.b, m)) {
        cp_end_edit();
        if (notify) overlay_toast(TR(reasonCannotEdit), 0);
        return;
    }
    const char *cur = cp_edit_from_orig ? bridge_msg_original(g_ui.b, cp_editing_id) : NULL;
    if (cp_edit_from_orig && !cur) cp_edit_from_orig = false;   /* 别处又编辑过，原文已过期：改按正文比对 */
    char *now = cp_plain_dup(cur ? cur : bridge_msg_content(g_ui.b, cp_editing_id));
    if (!now) return;
    if (cp_edit_src && strcmp(now, cp_edit_src) != 0) {
        if (edit_base && strcmp(editor_text(&cp_composer.ed), edit_base) == 0) edit_load(now);   /* 没动过：跟着换 */
        else {
            free(cp_edit_src);
            cp_edit_src = now;
        }
    } else free(now);
}

/* 每帧：本人撤回 / 删除了它就退出；其余等时间线代号变了才核对；编辑在途时等结果（结果到了再核对） */
void cp_edit_watch(void) {
    if (!cp_editing_id[0] || cp_edit_req || !cp_composer_ready) return;
    if (bridge_msg_busy(g_ui.b, cp_editing_id)) { cp_end_edit(); return; }   /* 本人刚提交撤回 / 删除这条：立即静默退出 */
    const vm_timeline *tl = bridge_timeline(g_ui.b);
    if (tl->generation == edit_watch_gen) return;
    cp_edit_recheck(true);
}

/* 消息摘要（引用条、转发预览）：正文首行（去掉片段标记）；图片 / 语音 / 文件前加类型标签，文件用文件名 */
void cp_msg_brief(const vm_msg *m, char *out, size_t cap) {
    const char *t = m->kind == VM_K_FILE && m->fname ? m->fname : m->text;
    char *plain = cp_plain_dup(t ? t : "");
    char sum[CC_VIEW_DRAFT_PREVIEW + 1] = "";
    if (plain) bridge_draft_summary(plain, sum, sizeof sum);
    free(plain);
    const char *tag = m->kind == VM_K_IMAGE ? TR(convImage) : m->kind == VM_K_VOICE ? TR(convAudio) : m->kind == VM_K_FILE ? TR(convFile) : NULL;
    if (tag && sum[0]) snprintf(out, cap, "%s %s", tag, sum);
    else snprintf(out, cap, "%s", tag ? tag : sum);
}

/* 开始引用（右键“回复”、悬停按钮、⌘R / Ctrl+R）：编辑中先取消编辑（互斥），焦点给输入框 */
void cp_start_quote(const vm_msg *m) {
    if (m && m->id && bridge_can_quote(g_ui.b, m) && bridge_e2ee_active(g_ui.b)) { overlay_toast(TR(v4E2eeQuoteUnsupported), 0); return; }   /* 加密会话暂不支持引用：说明原因，不进入引用态 */
    if (!m || !m->id || !bridge_can_quote(g_ui.b, m)) return;
    if (cp_editing_id[0]) cp_cancel_edit();
    snprintf(cp_quote_id, sizeof cp_quote_id, "%s", m->id);
    cp_remember_room(cp_quote_room, sizeof cp_quote_room);
    const char *name = m->me ? bridge_self_name(g_ui.b) : m->sender ? m->sender : bridge_current_chat(g_ui.b) ? bridge_current_chat(g_ui.b)->name : "";
    TRF(cp_quote_title, msgactReplyingTo, UI_ARG_STR("name", name));
    cp_msg_brief(m, cp_quote_prev, sizeof cp_quote_prev);
    cp_want_focus = true;
}
void page_chat_start_quote(const char *id) { cp_start_quote(cp_current_msg(id)); }

/* ---- 发送前翻译（014 msg.send_translation）：可选档的开关留在本次运行里，锁定档恒为开 ---- */
static bool sendtr_opt_on;
static char *cp_sendtr_snap;      /* 提交翻译时的正文（去掉片段标记）：结果到了仍相同才清输入框 */
cui_rect cp_dbg_sendtr;
/* 当前是否先翻译再发；tier 非 NULL 时写入档位 */
bool cp_sendtr_effective(int *tier) {
    int t = bridge_send_tr_tier(g_ui.b, NULL, NULL);
    if (tier) *tier = t;
    return t == CC_SEND_TR_FORCED || (t == CC_SEND_TR_OPTIONAL && sendtr_opt_on);
}
void cp_sendtr_set(bool on) { sendtr_opt_on = on; }
/* “译到输入框”（发送翻译条上的按钮）：译文填回输入框供修改后再发，译前原文暂存在内存里（发送时 content = 输入框正文，original_text = 暂存原文）。
 * 输入框清空、会话切换、大改（与填入的译文差一半以上）或发送后丢弃暂存 */
static char *cp_fill_orig;   /* 暂存的原文（去掉片段标记） */
static char *cp_fill_tr;     /* 填进输入框的译文 */
void cp_fill_drop(void) {
    free(cp_fill_orig);
    free(cp_fill_tr);
    cp_fill_orig = cp_fill_tr = NULL;
}

/* 提交翻译时的正文（snap）与输入框现在的正文是否相同（去首尾空白后） */
static bool snap_same(void) {
    char *now = cp_composer_ready ? cp_plain_dup(editor_text(&cp_composer.ed)) : NULL;
    const char *a = now ? now : "", *b = cp_sendtr_snap ? cp_sendtr_snap : "";
    int na = 0, ne = 0, nb = 0, ng = 0;
    bridge_utf8_trim(a, (int)strlen(a), &na, &ne);
    bridge_utf8_trim(b, (int)strlen(b), &nb, &ng);
    bool same = ne - na == ng - nb && memcmp(a + na, b + nb, (size_t)(ne - na)) == 0;
    free(now);
    return same;
}

/* 翻译并发送 / 编辑 / 填入输入框的结果：成功（消息已交给核心）时清输入框、引用与草稿；失败 / 取消保留正文（提示由通用结果处理） */
bool cp_sendtr_result(const bridge_tool_result *r) {
    if (r->stx_kind == BRIDGE_STX_FILES) return cp_tray_sendtr_result(r);
    if (r->stx_kind == BRIDGE_STX_FORWARD) return cp_fwd_sendtr_result(r);
    bool ok = r->status == BRIDGE_RES_OK && cp_same_room(r->key) && cp_composer_ready;
    if (ok && r->stx_kind == BRIDGE_STX_EDIT) {   /* 编辑已交给核心：之后按编辑请求号收结果（退出编辑态、失败提示） */
        if (cp_editing_id[0] && r->submit_req) cp_edit_req = r->submit_req;
    } else if (ok && r->stx_kind == BRIDGE_STX_FILL) {
        char *filled = bridge_send_tr_take_filled(g_ui.b);
        if (!filled) {
            if (snap_same()) overlay_toast(TR(sendTranslationNotNeeded), 0);   /* 不需要翻译（与原文相同）：输入框不动 */
        } else if (snap_same()) {   /* 等待期间没再改过正文 */
            cp_fill_drop();
            editor_replace(&cp_composer.ed, 0, editor_len(&cp_composer.ed), filled);
            if (bridge_send_tr_keep(g_ui.b)) {
                cp_fill_orig = cp_sendtr_snap;   /* 接管 */
                cp_sendtr_snap = NULL;
                cp_fill_tr = cp_plain_dup(editor_text(&cp_composer.ed));
            }
            ed_view_touch(&cp_composer);
            cp_composer.ver++;
            cp_composer.follow = true;
            cp_want_focus = true;
        }
        free(filled);
    } else if (ok && snap_same()) {   /* 等待期间没再改过正文 */
        cp_quote_clear();
        cp_link_sent();
        cp_fill_drop();
        bridge_draft_put(g_ui.b, cp_draft_epoch, cp_draft_room, NULL, 0);
        bridge_typing_stop(g_ui.b, NULL);   /* D14 */
        editor_clear(&cp_composer.ed);
        ed_view_touch(&cp_composer);
        g_ui.scroll_req = 3;
    }
    free(cp_sendtr_snap);
    cp_sendtr_snap = NULL;
    return r->status != BRIDGE_RES_FAILED;
}
static const char *lang_name(const char *code) {
    return !strcmp(code, "zh") ? TR(sendTranslationChinese) : !strcmp(code, "en") ? TR(sendTranslationEnglish)
         : !strcmp(code, "es") ? TR(sendTranslationSpanish) : code;
}
typedef struct { const char *label; bool on, locked, busy, hovered, fill_hovered; } sendtr_data;
cui_rect cp_dbg_sendtr_fill;
#define SENDTR_FILL_GAP 8
static float fill_btn_w(cui_ctx *ui) { return 12 + text_w(ui, F_MED, 13, TR(sendTranslationToInput), -1) + 12; }
static void paint_sendtr(cui_ctx *ui, cui_rect r, void *user) {
    const sendtr_data *d = user;
    float tw = text_w(ui, F_MED, 13, d->label, -1);
    float w = MIN(r.w, 12 + 18 + 6 + tw + 10 + 34 + 12);
    cui_rect pill = RECT(r.x + 14, r.y + 2, w, 30);
    cui_draw_shadow(ui, pill, CUI_CORNERS(15), 2, 0, V2(0, 1), P.shadow);
    cui_draw_rect(ui, pill, CUI_CORNERS(15), d->hovered && !d->locked ? P.bg_hover : P.bubble_in);
    icon_at(ui, "translate", pill.x + 10, pill.y + 6, 18, d->on ? P.accent : P.icon);
    draw_str(ui, F_MED, 13, pill.x + 34, pill.y, 30, d->on ? P.accent : P.text2, d->label, -1);
    cui_rect tk = RECT(pill.x + pill.w - 12 - 34, pill.y + 6, 34, 18);
    if (d->locked) icon_at(ui, "lock", tk.x + 8, tk.y, 18, P.text3);
    else {
        cui_draw_rect(ui, tk, CUI_CORNERS(9), d->on ? P.accent : P.bg_hover);
        cui_draw_circle(ui, V2(d->on ? tk.x + tk.w - 9 : tk.x + 9, tk.y + 9), 7, CUI_RGB(0xffffff));
    }
    /* “翻译到输入框”：译文填回输入框，修改后再发（译前原文暂存） */
    float fw = fill_btn_w(ui);
    if (pill.x + pill.w + SENDTR_FILL_GAP + fw <= r.x + r.w) {
        cui_rect fb = RECT(pill.x + pill.w + SENDTR_FILL_GAP, pill.y, fw, 30);
        cui_draw_shadow(ui, fb, CUI_CORNERS(15), 2, 0, V2(0, 1), P.shadow);
        cui_draw_rect(ui, fb, CUI_CORNERS(15), d->fill_hovered && !d->busy ? P.bg_hover : P.bubble_in);
        draw_str(ui, F_MED, 13, fb.x + 12, fb.y, 30, d->busy ? P.text3 : P.accent, TR(sendTranslationToInput), -1);
    }
}
/* 输入栏上方的“发送自动翻译”条：可选档可点开关；锁定档（forced）显示锁，翻译失败不发原文 */
void cp_build_sendtr(cui_ctx *ui, float wrap_w, const vm_chat *c) {
    static sendtr_data d;
    static char label[200];
    cp_dbg_sendtr = cp_dbg_sendtr_fill = RECT(0, 0, 0, 0);
    if (cp_fill_orig && (!cp_composer_ready || editor_len(&cp_composer.ed) == 0)) cp_fill_drop();   /* 清空输入框：丢弃暂存原文 */
    char src[4], tgt[4];
    int tier = bridge_send_tr_tier(g_ui.b, src, tgt);
    if (tier == CC_SEND_TR_OFF || !cp_composer_ready || cp_editing_id[0] || c->peer_account_deleted || cp_send_block_text()) return;
    d.locked = tier == CC_SEND_TR_FORCED;
    d.on = d.locked || sendtr_opt_on;
    d.busy = bridge_send_tr_busy(g_ui.b);
    snprintf(label, sizeof label, "%s · %s → %s", d.busy ? TR(msgactTranslating) : TR(convSendAutoTranslate), lang_name(src), lang_name(tgt));
    d.label = label;
    cui_canvas_result r = cui_canvas(ui, "sendtr", CUI_FILL, CUI_PX(34), paint_sendtr, &d, sizeof d);
    (void)wrap_w;
    d.hovered = r.hovered;
    float tw = text_w(ui, F_MED, 13, label, -1);
    float w = MIN(r.rect.w, 12 + 18 + 6 + tw + 10 + 34 + 12);
    cp_dbg_sendtr = RECT(r.rect.x + 14, r.rect.y + 2, w, 30);
    float fw = fill_btn_w(ui);
    cui_rect fl = RECT(14 + w + SENDTR_FILL_GAP, 2, fw, 30);   /* 画布内坐标 */
    bool fill_ok = fl.x + fl.w <= r.rect.w;
    if (fill_ok) cp_dbg_sendtr_fill = RECT(r.rect.x + fl.x, r.rect.y + fl.y, fl.w, fl.h);
    d.fill_hovered = fill_ok && r.hovered && in_rect(r.mouse, fl);
    if (r.clicked && in_rect(r.mouse, RECT(14, 2, w, 30)) && !d.locked && !d.busy) sendtr_opt_on = !sendtr_opt_on;
    else if (r.clicked && fill_ok && in_rect(r.mouse, fl) && !d.busy) cp_translate_to_input();
}

/* 输入栏上“翻译到输入框”：把输入框正文翻译后填回输入框，不发送 */
void cp_translate_to_input(void) {
    if (!cp_composer_ready || bridge_send_tr_busy(g_ui.b) || cp_editing_id[0]) return;
    const char *t = editor_text(&cp_composer.ed);
    int a = 0, b = 0;
    bridge_utf8_trim(t, editor_len(&cp_composer.ed), &a, &b);
    if (a == b) return;
    const char *block = cp_send_block_text();
    if (block) { overlay_toast(block, 0); return; }
    char *msg = cp_plain_dup(t + a);
    if (!msg) return;
    msg[b - a] = 0;
    if (!bridge_send_tr_needed(msg)) {   /* 只剩链接 / 提及 / 表情：没有要翻译的文字 */
        overlay_toast(TR(sendTranslationNotNeeded), 0);
        free(msg);
        return;
    }
    free(cp_sendtr_snap);
    cp_sendtr_snap = cp_plain_dup(msg);
    bridge_send_tr_job j = { .kind = BRIDGE_STX_FILL, .text = msg };
    if (!bridge_send_tr_begin(g_ui.b, &j)) overlay_toast(TR(sendTranslationFailed), 0);
    free(msg);
}

void cp_send_draft(cui_ctx *ui) {
    if (bridge_send_tr_busy(g_ui.b)) { overlay_toast(TR(reasonWaitPreviousSend), 0); return; }
    const char *t = editor_text(&cp_composer.ed);
    int a = 0, b = 0;
    bridge_utf8_trim(t, editor_len(&cp_composer.ed), &a, &b);   /* 与核心同一空白集合 */
    if (a == b) return;
    const vm_chat *c = bridge_current_chat(g_ui.b);
    if (!c || c->peer_account_deleted) return;
    const char *block = cp_send_block_text();   /* FR-027：E2EE / 运行模式未知时发送与编辑都不提交，说明原因，正文留在输入框 */
    if (block) {
        overlay_toast(block, 0);
        return;
    }
    char *msg = cui_frame_alloc(ui, (size_t)(b - a) + 1);
    if (!msg) return;
    memcpy(msg, t + a, (size_t)(b - a));
    msg[b - a] = 0;
    /* @所有人（022 T031）：正文含记号而本人不能 @所有人（普通成员；群资料没加载按不能，同时去加载）时提示、不发，正文留着 */
    if (bridge_text_mentions_all(msg) && bridge_mention_all_allowed(g_ui.b) != 1) {
        overlay_toast(TR(v4GrpAdminOnly), 0);
        return;
    }
    if (cp_editing_id[0]) {   /* 编辑已发消息（022 T030）：在途时不重复提交；不受理时提示并保留编辑态与正文 */
        if (cp_edit_req) { overlay_toast(TR(reasonWaitPreviousAction), 0); return; }   /* 复核 L1 */
        /* 超过服务端上限（去首尾空白后的字节数）：核心不受理，先提示（没有“编辑内容过长”的文案键，暂用 reasonCannotEdit；复核 L2） */
        if (b - a > CC_MSG_EDIT_MAX) { overlay_toast(TR(reasonCannotEdit), 0); return; }
        /* 发送前翻译：按当前输入重新翻译，译文进 content、原文进 original_text（编辑的结果经 cp_sendtr_result 接到 cp_edit_req） */
        bool tr_on = cp_sendtr_effective(NULL);
        if (cp_edit_from_orig && !tr_on) { overlay_toast(TR(sendTranslationFailed), 0); return; }   /* 载入的是原文，翻译已关：不把没译的原文发出去 */
        if (tr_on && bridge_send_tr_needed(msg)) {
            free(cp_sendtr_snap);
            cp_sendtr_snap = cp_plain_dup(msg);
            bridge_send_tr_job j = { .kind = BRIDGE_STX_EDIT, .text = msg, .edit_id = cp_editing_id };
            if (!bridge_send_tr_begin(g_ui.b, &j)) overlay_toast(TR(sendTranslationFailed), 0);
            return;
        }
        cp_edit_req = bridge_edit(g_ui.b, cp_editing_id, msg);
        if (!cp_edit_req) overlay_toast(TR(reasonCannotEdit), 0);
        return;
    }
    /* 发送前翻译（014 / 019 FR-030）：先译再发，结果到了再清输入框（cp_sendtr_result）；失败不发原文，正文留着 */
    /* “翻译到输入框”之后：输入框里已是（用户改过的）译文，直接发，原文用暂存的；大改 / 重写了就丢弃暂存，按普通翻译流程走 */
    const char *fill_orig = NULL;
    if (cp_fill_orig) {
        if (bridge_send_tr_keep(g_ui.b) && bridge_text_mostly_same(cp_fill_tr, msg)) fill_orig = cp_fill_orig;
        else cp_fill_drop();
    }
    /* 只剩链接 / 提及 / 数字 / 表情（没有要翻译的文字）时不请求翻译，直接发原文 */
    if (!fill_orig && cp_sendtr_effective(NULL) && bridge_send_tr_needed(msg)) {
        free(cp_sendtr_snap);
        cp_sendtr_snap = cp_plain_dup(msg);
        /* 链接预览令牌随翻译后的消息一起发（译文里仍包含该链接时；引用回复不带预览，同普通发送） */
        bridge_send_tr_job j = { .kind = BRIDGE_STX_TEXT, .text = msg, .quote_id = cp_quote_id[0] ? cp_quote_id : NULL,
                                 .link_url = cp_quote_id[0] ? NULL : cp_link_send_url(msg) };
        if (!bridge_send_tr_begin(g_ui.b, &j)) overlay_toast(TR(sendTranslationFailed), 0);
        return;
    }
    /* 引用回复（022 T030）：带 quoted_message_id；没发出去时正文与引用都留着 */
    /* 链接预览（022 T035）：预览条里的链接预览成功且没被关掉时，不带引用的文字带上预览令牌；令牌被拒时退回普通发送 */
    const char *lp_url = cp_quote_id[0] ? NULL : cp_link_send_url(msg);
    bool sent = fill_orig ? bridge_send_text_full(g_ui.b, msg, cp_quote_id[0] ? cp_quote_id : NULL, lp_url, fill_orig)
              : cp_quote_id[0] ? bridge_send_quoted(g_ui.b, msg, cp_quote_id)
                               : (lp_url && bridge_send_text_preview(g_ui.b, msg, lp_url)) || bridge_send_text(g_ui.b, msg);
    if (!sent) return;   /* 没发出去（正在退出登录等）：草稿留在输入框 */
    cp_fill_drop();
    cp_quote_clear();
    cp_link_sent();
    bridge_draft_put(g_ui.b, cp_draft_epoch, cp_draft_room, NULL, 0);   /* 发出去了：清草稿（核心约定由界面负责） */
    bridge_typing_stop(g_ui.b, NULL);   /* D14 */
    editor_clear(&cp_composer.ed);
    ed_view_touch(&cp_composer);
    g_ui.scroll_req = 3;
    CHATLY_REDRAW(ui, "composer");
}

/* 输入框为空时按 ↑：载入窗口里最新一条可编辑的本人消息（核心 cc_timeline_last_editable）；已在编辑、编辑在途时不换 */
bool cp_edit_last(void) {
    if (cp_editing_id[0] || cp_edit_req) return false;
    return cp_start_edit(bridge_last_editable(g_ui.b));
}
cui_rect cp_editbar_close(float w, float wrap_w) {
    float x = (w - wrap_w) * 0.5f + 14, bw = wrap_w - 28;
    return RECT(x + bw - 38, 2 + 5, 32, 32);
}
void cp_paint_editbar(cui_ctx *ui, cui_rect r, void *user) {
    const editbar_data *d = user;
    cui_rect bar = RECT(r.x + (r.w - d->wrap_w) * 0.5f + 14, r.y + 2, d->wrap_w - 28, 42);
    cui_draw_shadow(ui, bar, CUI_CORNERS(12), 2, 0, V2(0, 1), P.shadow);
    cui_draw_rect(ui, bar, CUI_CORNERS(12), P.bubble_in);
    icon_at(ui, d->icon, bar.x + 12, bar.y + 11, 20, P.accent);
    cui_draw_rect(ui, RECT(bar.x + 42, bar.y + 6, 2, 30), CUI_CORNERS(1), P.accent);
    float tx = bar.x + 52, tw = MAX(0.0f, bar.w - 52 - 44);
    draw_line_ell(ui, F_SEMI, 13, tx, bar.y + 4, 17, P.accent, d->title, tw);
    draw_line_ell(ui, F_REG, 13, tx, bar.y + 21, 17, P.text2, d->preview, tw);
    cui_rect xl = cp_editbar_close(r.w, d->wrap_w);
    cui_rect xr = RECT(r.x + xl.x, r.y + xl.y, xl.w, xl.h);
    if (d->hovered && in_rect(d->mouse, xl)) cui_draw_rect(ui, xr, CUI_CORNERS(16), P.bg_hover);
    icon_c(ui, "close", xr, 20, P.icon);
}

/* 粘贴附件（022 T094）：剪贴板里有文件时进托盘；只有图片时先存成 PNG（数据目录 attach-paste/）再进托盘 */
bool cp_paste_has_attach(void *user) {
    (void)user;
    char **p = NULL;
    int n = cp_fops->clip_files(&p);
    if (n > 0) cp_fops->paths_free(p, n);
    return n > 0 || cp_fops->clip_has_image();
}
void cp_paste_image(void) {
    char **p = NULL;
    int n = cp_fops->clip_files(&p);
    if (n > 0) {
        cp_tray_add((const char *const *)p, n, false);
        cp_fops->paths_free(p, n);
        return;
    }
    if (!cp_fops->clip_has_image()) return;
    if (!bridge_can_attach(g_ui.b)) { overlay_toast(TR(attachDeferredUnavailable), 0); return; }
    char sub[1200], path[1300];
    if (!cp_att_tmp_dir("paste", sub, sizeof sub)) { overlay_toast(TR(mediaFailureFileUnreadable), 0); return; }
    static unsigned seq;
    snprintf(path, sizeof path, "%s/paste-%lld-%u.png", sub, (long long)time(NULL), ++seq);
    if (!plat_mkdirs(sub) || !cp_fops->clip_save_image(path)) { overlay_toast(TR(mediaFailureFileUnreadable), 0); return; }
    const char *one = path;
    cp_tray_add(&one, 1, false);
}

/* @ 候选（022 T031 的 @所有人 + D13 成员）：群聊里光标前是 “@前缀” 时弹出：先是 @所有人（群主 / 管理员，前缀能补全才有），
 * 再是前缀命中的成员（昵称或用户名，核心缓存，见 bridge_mention_candidates）。↑ ↓ 选择，Enter / Tab 接受，Esc 关闭（cp_mention_dismissed）。
 * 输入法组字期间（editor_mention_query 为假）不弹，回车与方向键照常归输入法。接受后插入 “@用户名 ”（用户名，不是昵称：
 * 昵称可能含空格，服务端认不出）。 */
typedef struct {
    bool all;
    char token[BRIDGE_MENTION_TOKEN_CAP];   /* 插入的记号（含 @ 与否见 insert）*/
    char name[130], sub[134];
    int av;
} mention_ent;
static mention_ent ment[CP_MENTION_ROWS];
static int ment_n, ment_loading;
static char ment_key[512];   /* room \n 前缀 \n 能 @所有人：变了才重取 */
int cp_mention_sel;
cui_rect cp_mention_last;
bool cp_mention_in(cui_rect r, cui_vec2 p) { return p.x >= r.x && p.x < r.x + r.w && p.y >= r.y && p.y < r.y + r.h; }

static bool ascii_prefix_fold(const char *q, int qn, const char *tk) {
    if (qn > (int)strlen(tk)) return false;
    for (int i = 0; i < qn; i++) {
        char x = q[i], y = tk[i];
        if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
        if (x != y) return false;
    }
    return true;
}

void cp_mention_reset(void) {
    ment_n = 0;
    ment_key[0] = 0;
    cp_mention_sel = 0;
}

int cp_mention_list(const vm_chat *c, int *at, int *end) {
    if (!c || c->type != VM_ROOM_GROUP || !editor_mention_query(&cp_composer.ed, at, end) || *at == cp_mention_dismissed) {
        ment_n = 0;
        ment_key[0] = 0;
        cp_mention_sel = 0;
        return 0;
    }
    const char *q = editor_text(&cp_composer.ed) + *at + 1;
    int qn = *end - *at - 1;
    int all_ok = bridge_mention_all_allowed(g_ui.b);   /* 只给群主 / 管理员（022 T031；不知道时按不能并加载群资料） */
    char key[512];
    snprintf(key, sizeof key, "%s\n%.*s\n%d\n%d", c->id ? c->id : "", qn > 200 ? 200 : qn, q, all_ok == 1, bridge_mention_members_rev(g_ui.b));
    if (strcmp(key, ment_key) != 0 || ment_loading) {
        bool first = strcmp(key, ment_key) != 0;
        snprintf(ment_key, sizeof ment_key, "%s", key);
        if (first) cp_mention_sel = 0;
        ment_n = 0;
        if (all_ok == 1) {
            const char *token = TR(composerMentionAllToken);
            const char *tk = token[0] == '@' ? token + 1 : token;
            if (ascii_prefix_fold(q, qn, tk)) {
                mention_ent *e = &ment[ment_n++];
                memset(e, 0, sizeof *e);
                e->all = true;
                bridge_copy_utf8(e->token, sizeof e->token, token);
                bridge_copy_utf8(e->name, sizeof e->name, token);
            }
        }
        char qs[260];
        snprintf(qs, sizeof qs, "%.*s", qn > 256 ? 256 : qn, q);
        vm_mention_cand cands[BRIDGE_MENTION_MAX];
        int room_left = CP_MENTION_ROWS - ment_n;
        int n = bridge_mention_candidates(g_ui.b, qs, cands, room_left < BRIDGE_MENTION_MAX ? room_left : BRIDGE_MENTION_MAX);
        ment_loading = n < 0;   /* 成员还没加载：下一帧再取 */
        for (int i = 0; i < n && ment_n < CP_MENTION_ROWS; i++) {
            mention_ent *e = &ment[ment_n++];
            memset(e, 0, sizeof *e);
            snprintf(e->token, sizeof e->token, "@%s", cands[i].token);
            bridge_copy_utf8(e->name, sizeof e->name, cands[i].name);
            if (cands[i].username[0] && strcmp(cands[i].username, cands[i].name) != 0) snprintf(e->sub, sizeof e->sub, "@%s", cands[i].username);
            e->av = cands[i].av;
        }
    }
    if (cp_mention_sel >= ment_n) cp_mention_sel = ment_n - 1;
    if (cp_mention_sel < 0) cp_mention_sel = 0;
    return ment_n;
}

int page_chat_mention_count(void) { return ment_n; }
int page_chat_mention_selected(void) { return cp_mention_sel; }
const char *page_chat_mention_token(int i) { return i >= 0 && i < ment_n ? ment[i].token : ""; }
bool page_chat_mention_row_rect(int i, cui_rect *out) {
    if (i < 0 || i >= ment_n || cp_mention_last.w <= 0) return false;
    *out = RECT(cp_mention_last.x + 4, cp_mention_last.y + 4 + (float)i * CP_MENTION_ROW_H, cp_mention_last.w - 8, CP_MENTION_ROW_H);
    return true;
}
float cp_mention_height(int n) { return n > 0 ? (float)n * CP_MENTION_ROW_H + 8 : 0; }

/* 接受第 i 项：用 “记号 + 空格” 替换 @前缀 */
static int mention_accept(ed_view *v, int i, int at, int end) {
    if (i < 0 || i >= ment_n) return 0;
    char ins[BRIDGE_MENTION_TOKEN_CAP + 4];
    snprintf(ins, sizeof ins, "%s ", ment[i].token);
    return editor_replace(&v->ed, at, end, ins) | ED_ACT_HANDLED;
}

/* 回车钩子：有候选时，Enter 且没有 Shift / Ctrl 即接受选中项（与 desktop-flutter MessageComposer 一致，不论发送快捷键设置；
 * macOS 的 Cmd 不算 Ctrl）；按住的重复回车只吞掉。Shift+Enter 换行、Ctrl+Enter 照常交给编辑器。 */
int cp_mention_enter(ed_view *v, int mods, bool repeat, void *user) {
    const vm_chat *c = user;
    int at, end;
    int n = c ? cp_mention_list(c, &at, &end) : 0;
    if (!n || (mods & (ED_MOD_SHIFT | ED_MOD_CTRL))) return 0;
    if (repeat) return ED_ACT_HANDLED;
    return mention_accept(v, cp_mention_sel, at, end);
}
/* ↑ ↓ 在候选里移动（循环），Tab 接受；没有候选时不处理（↑ 仍是“编辑上一条”，Tab 仍切焦点） */
int cp_mention_nav(ed_view *v, int key, int mods, bool repeat, void *user) {
    const vm_chat *c = user;
    int at, end;
    int n = c ? cp_mention_list(c, &at, &end) : 0;
    if (!n) return 0;
    if (key == CUI_KEY_TAB) return repeat ? ED_ACT_HANDLED : mention_accept(v, cp_mention_sel, at, end);
    if (mods & (ED_MOD_SHIFT | ED_MOD_CTRL | ED_MOD_ALT | ED_MOD_SUPER)) return 0;
    cp_mention_sel = key == CUI_KEY_UP ? (cp_mention_sel + n - 1) % n : (cp_mention_sel + 1) % n;
    return ED_ACT_HANDLED;
}
/* 鼠标点击候选 i（chat.c 在候选画布上命中时调用）：接受并把焦点还给输入框 */
bool cp_mention_click(int i) {
    int at, end;
    const vm_chat *c = bridge_current_chat(g_ui.b);
    if (!c || cp_mention_list(c, &at, &end) <= i) return false;
    int a = mention_accept(&cp_composer, i, at, end);
    if (a & ED_ACT_CHANGED) { cp_composer.ver++; cp_composer.follow = true; }
    cp_want_focus = true;
    return true;
}
int cp_mention_hit(cui_rect r, float wrap_w, cui_vec2 mouse, int n) {
    cui_rect box = cp_mention_box(r, wrap_w, n);
    if (mouse.x < box.x || mouse.x >= box.x + box.w || mouse.y < box.y + 4 || mouse.y >= box.y + 4 + (float)n * CP_MENTION_ROW_H) return -1;
    return (int)((mouse.y - box.y - 4) / CP_MENTION_ROW_H);
}
cui_rect cp_mention_box(cui_rect r, float wrap_w, int n) {
    float w = MIN(300.0f, wrap_w - 28);
    return RECT(r.x + (r.w - wrap_w) * 0.5f + 14, r.y + 2, w, cp_mention_height(n) - 4);   /* 与输入框左边对齐 */
}
void cp_paint_mention(cui_ctx *ui, cui_rect r, void *user) {
    const mention_data *d = user;
    cui_rect box = cp_mention_box(r, d->wrap_w, d->n);
    cui_draw_shadow(ui, box, CUI_CORNERS(14), 2, 0, V2(0, 1), P.shadow);
    cui_draw_rect(ui, box, CUI_CORNERS(14), P.bubble_in);
    for (int i = 0; i < d->n; i++) {
        const mention_ent *e = &ment[i];
        cui_rect row = RECT(box.x + 4, box.y + 4 + (float)i * CP_MENTION_ROW_H, box.w - 8, CP_MENTION_ROW_H);
        if (i == cp_mention_sel) cui_draw_rect(ui, row, CUI_CORNERS(10), cui_alpha(P.accent, 0.14f));
        float ax = row.x + 8, ay = row.y + (CP_MENTION_ROW_H - 28) * 0.5f;
        if (e->all) {
            cui_draw_rect(ui, RECT(ax, ay, 28, 28), CUI_CORNERS(14), cui_alpha(P.accent, 0.18f));
            draw_str(ui, F_SEMI, 15, ax + (28 - text_w(ui, F_SEMI, 15, "@", -1)) * 0.5f, ay, 28, P.accent, "@", -1);
            draw_line_ell(ui, F_MED, 14, ax + 28 + 10, row.y, CP_MENTION_ROW_H, P.accent, e->name, row.w - 54);
        } else {
            draw_avatar(ui, ax, ay, 28, e->name, e->av ? e->av : 1, false, false, P.bubble_in);
            float tx = ax + 28 + 10, tw = row.x + row.w - 8 - tx;
            if (e->sub[0]) {
                float nw = MIN(text_w(ui, F_MED, 14, e->name, -1), tw * 0.65f);
                draw_line_ell(ui, F_MED, 14, tx, row.y, CP_MENTION_ROW_H, P.text, e->name, nw);
                draw_line_ell(ui, F_REG, 12.5f, tx + nw + 8, row.y, CP_MENTION_ROW_H, P.text3, e->sub, tw - nw - 8);
            } else draw_line_ell(ui, F_MED, 14, tx, row.y, CP_MENTION_ROW_H, P.text, e->name, tw);
        }
    }
}
