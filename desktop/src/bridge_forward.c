/* bridge：转发（022 T030）与转发目标搜索。 */
#include "bridge_internal.h"

/* 转发的结果（022 T030，文案同 iOS MessageActionsController）：全部成功“已转发 / 已转发给 n 个聊天”；有不确定的“已转发 n/m，
 * 其中一条结果不确定”；其余失败“已转发 n/m，其余失败：原因”（单个目标只给原因） */
bool br_forward_notice(const bridge_op_result *r, char *out, size_t cap) {
    char buf[512];
    if (r->status == BRIDGE_RES_OK || (r->status == BRIDGE_RES_PARTIAL && r->fail == CC_FAIL_CANCELLED && !r->uncertain)) {
        int n = r->status == BRIDGE_RES_OK ? r->total : r->done;   /* 部分被取消：只说成功的那部分（独立复核 低3） */
        if (n > 1) TRF(buf, v4FwdDoneMany, UI_ARG_INT("count", n));
        else snprintf(buf, sizeof buf, "%s", TR(msgactForwardDone));
    } else if (r->uncertain) {
        TRF(buf, msgactForwardUncertain, UI_ARG_INT("done", r->done), UI_ARG_INT("total", r->total));
    } else if (r->total > 1) {
        TRF(buf, msgactForwardPartial, UI_ARG_INT("done", r->done), UI_ARG_INT("total", r->total), UI_ARG_STR("reason", br_fail_reason(r)));
    } else snprintf(buf, sizeof buf, "%s", br_fail_reason(r));
    br_copy_utf8(out, cap, buf);
    return true;
}

bool bridge_can_forward(const bridge *b, const vm_msg *m) {
    /* E2EE 运行模式下服务端拒绝转发：入口整体隐藏（同 iOS canForward 的 isEndToEndEncrypted；独立复核 低2） */
    return b && b->room[0] && b->src.send_forward && br_server_msg(m) && br_fwd_kind(m->kind) && !m->encrypted && !bridge_e2ee_active(b) &&
           !bridge_msg_busy(b, m->id);
}

bool bridge_sel_can_forward(const bridge *b) {
    if (!b || !b->sel_on || b->nsel <= 0 || !b->src.send_forward || bridge_e2ee_active(b)) return false;
    for (int i = 0; i < b->nsel; i++) {
        const vm_msg *m = br_msg_by_id(b, b->sel[i]);
        if (m && !bridge_can_forward(b, m)) return false;   /* 窗口外的按 id 照常转发，由核心 / 服务端裁决 */
    }
    return true;
}

int bridge_sel_ids(const bridge *b, const char **out, int cap) {
    int k = 0;
    for (int i = 0; b && out && i < b->msgs.count && k < cap; i++)
        if (b->msgs.msgs[i].id && bridge_sel_has(b, b->msgs.msgs[i].id)) out[k++] = b->msgs.msgs[i].id;
    return k;
}

bool bridge_can_favorite_here(const bridge *b) {
    const vm_chat *c = b ? bridge_current_chat(b) : NULL;
    return c && c->type != VM_ROOM_SAVED && b->src.message_favorite;
}
static bool sel_copy_piece(const vm_msg *m) { return m->kind == VM_K_TEXT && m->text && m->text[0]; }
bool bridge_sel_can_copy(const bridge *b) {
    for (int i = 0; b && b->sel_on && i < b->msgs.count; i++)
        if (b->msgs.msgs[i].id && bridge_sel_has(b, b->msgs.msgs[i].id) && sel_copy_piece(&b->msgs.msgs[i])) return true;
    return false;
}
char *bridge_sel_copy_text(const bridge *b) {
    size_t need = 1;
    for (int i = 0; b && b->sel_on && i < b->msgs.count; i++)
        if (b->msgs.msgs[i].id && bridge_sel_has(b, b->msgs.msgs[i].id) && sel_copy_piece(&b->msgs.msgs[i])) need += strlen(b->msgs.msgs[i].text) + 2;
    if (need <= 1) return NULL;
    char *out = malloc(need);
    if (!out) return NULL;
    size_t n = 0;
    for (int i = 0; i < b->msgs.count; i++) {
        const vm_msg *m = &b->msgs.msgs[i];
        if (!m->id || !bridge_sel_has(b, m->id) || !sel_copy_piece(m)) continue;
        if (n) { out[n++] = '\n'; out[n++] = '\n'; }
        size_t l = strlen(m->text);
        memcpy(out + n, m->text, l);
        n += l;
    }
    out[n] = 0;
    return out;
}
bool bridge_sel_can_favorite(const bridge *b) {
    for (int i = 0; b && b->sel_on && i < b->msgs.count; i++) {
        const vm_msg *m = &b->msgs.msgs[i];
        if (m->id && bridge_sel_has(b, m->id) && bridge_can_favorite(b, m) && bridge_favorited(b, m->id) != 1) return true;
    }
    return false;
}
int bridge_sel_favorite(bridge *b) {
    int k = 0;
    for (int i = 0; b && b->sel_on && i < b->msgs.count; i++) {
        const vm_msg *m = &b->msgs.msgs[i];
        if (m->id && bridge_sel_has(b, m->id) && bridge_can_favorite(b, m) && bridge_favorited(b, m->id) != 1 && bridge_favorite(b, m->id, true)) k++;
    }
    return k;
}
int bridge_sel_total(const bridge *b) { return b && b->sel_on ? b->nsel : 0; }

int bridge_sel_ids_all(const bridge *b, const char **out, int cap) {
    int k = bridge_sel_ids(b, out, cap);
    for (int i = 0; b && out && i < b->nsel && k < cap; i++)
        if (!br_msg_by_id(b, b->sel[i])) out[k++] = b->sel[i];   /* 窗口外的排在后面（时间线顺序不可知） */
    return k;
}

bool bridge_forward_target_ok(const bridge *b, const vm_chat *c, const char *from_room) {
    if (!c || !c->id || c->peer_account_deleted) return false;
    if (from_room && strcmp(c->id, from_room) == 0) return false;
    return !bridge_chat_busy(b, c->id);
}

/* ---- 目标搜索：按码点比较，拉丁（含扩展 A）、希腊、西里尔字母做简单大小写折叠（独立复核 低4） ---- */
uint32_t br_utf8_next(const unsigned char *s, int n, int *len) {
    if (n <= 0) { *len = 0; return 0; }
    unsigned c = s[0];
    int k = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
    if (k > n) k = 1;
    uint32_t cp = k == 1 ? c : k == 2 ? (c & 0x1F) : k == 3 ? (c & 0x0F) : (c & 0x07);
    for (int i = 1; i < k; i++) {
        if ((s[i] & 0xC0) != 0x80) { *len = 1; return c; }
        cp = (cp << 6) | (s[i] & 0x3F);
    }
    *len = k;
    return cp;
}
uint32_t bridge_fold_cp(uint32_t c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return c + 32;                       /* À–Þ（× 除外） */
    if (c == 0x130) return 'i';                                                    /* İ（带点大写 I）折成 i（复核） */
    if (c >= 0x100 && c <= 0x137) return c | 1;                                    /* Ā–ķ：偶数大写、奇数小写 */
    if (c >= 0x139 && c <= 0x148) return (c & 1) ? c + 1 : c;                      /* Ĺ–ň：奇数大写 */
    if (c >= 0x14A && c <= 0x177) return c | 1;                                    /* Ŋ–ŷ */
    if (c == 0x178) return 0xFF;                                                   /* Ÿ */
    if (c >= 0x179 && c <= 0x17E) return (c & 1) ? c + 1 : c;                      /* Ź–ž */
    if (c == 0x386) return 0x3AC;                                                  /* Ά */
    if (c >= 0x388 && c <= 0x38A) return c + 37;                                   /* Έ Ή Ί */
    if (c == 0x38C) return 0x3CC;                                                  /* Ό */
    if (c == 0x38E || c == 0x38F) return c + 63;                                   /* Ύ Ώ */
    if (c >= 0x391 && c <= 0x3AB && c != 0x3A2) return c + 32;                     /* Α–Ϋ */
    if (c == 0x3C2) return 0x3C3;                                                  /* 词尾 ς 同 σ */
    if (c >= 0x400 && c <= 0x40F) return c + 80;                                   /* Ѐ–Џ */
    if (c >= 0x410 && c <= 0x42F) return c + 32;                                   /* А–Я */
    return c;
}
/* 折叠后的码点序列；超出 cap 的截断 */
int br_fold_str(const char *s, int n, uint32_t *out, int cap) {
    int k = 0, len;
    const unsigned char *u = (const unsigned char *)s;
    for (int i = 0; i < n && k < cap; i += len) out[k++] = bridge_fold_cp(br_utf8_next(u + i, n - i, &len));
    return k;
}
bool br_fold_contains(const char *hay, const uint32_t *q, int nq) {
    if (!hay) return false;
    enum { CAP = 1024 };
    uint32_t h[CAP];
    int nh = br_fold_str(hay, (int)strlen(hay), h, CAP);
    for (int i = 0; i + nq <= nh; i++) {
        int j = 0;
        while (j < nq && h[i + j] == q[j]) j++;
        if (j == nq) return true;
    }
    return false;
}

bool bridge_chat_match(const vm_chat *c, const char *q) {
    if (!c) return false;
    if (!q) return true;
    int a, e;
    bridge_utf8_trim(q, (int)strlen(q), &a, &e);   /* 首尾 Unicode 空白（与核心同一集合） */
    if (e <= a) return true;
    uint32_t fq[256];
    int nq = br_fold_str(q + a, e - a, fq, 256);
    /* 私聊标题是备注时，仍可按昵称搜到 */
    return br_fold_contains(c->name, fq, nq) || br_fold_contains(c->remark, fq, nq) || br_fold_contains(c->nickname, fq, nq);
}

int bridge_forward_pending(const bridge *b) {
    int n = 0;
    for (int i = 0; b && i < FWD_BATCHES_MAX; i++)
        if (b->fwd[i].on) n++;
    return n;
}

static void fwd_free(bridge *b, int i) {
    for (int k = 0; k < b->fwd[i].n; k++) free(b->fwd[i].ids[k]);
    free(b->fwd[i].ids);
    free(b->fwd[i].note);
    free(b->fwd[i].note_orig);
    free(b->fwd[i].note_plain);
    memset(&b->fwd[i], 0, sizeof b->fwd[i]);
}
void br_fwd_drop_all(bridge *b) {
    for (int i = 0; i < FWD_BATCHES_MAX; i++) fwd_free(b, i);
}

/* 记下第一个“真正的”失败原因（取消 / 丢弃不算） */
static void fwd_note_fail(bridge *b, int i, int fail, int status, int code, const char *msg) {
    if (b->fwd[i].fail) return;
    b->fwd[i].fail = fail;
    b->fwd[i].http_status = status;
    b->fwd[i].code = code;
    br_copy_utf8(b->fwd[i].server_message, sizeof b->fwd[i].server_message, msg);
}

static void fwd_finish(bridge *b, int i) {
    bridge_op_result r;
    memset(&r, 0, sizeof r);
    r.op = BRIDGE_OP_FORWARD;
    r.total = b->fwd[i].nt;
    bool any_hard = false, any_unc = false, any_cnc = false;
    for (int t = 0; t < b->fwd[i].nt; t++) {
        bool ok = !b->fwd[i].hard[t] && !b->fwd[i].unc[t] && !b->fwd[i].cnc[t];
        if (ok) r.done++;
        any_hard |= b->fwd[i].hard[t];
        any_unc |= b->fwd[i].unc[t];
        any_cnc |= b->fwd[i].cnc[t];
    }
    r.uncertain = any_unc;
    r.fail = b->fwd[i].fail ? b->fwd[i].fail : any_hard || any_unc ? CC_FAIL_UNKNOWN : CC_FAIL_CANCELLED;
    r.http_status = b->fwd[i].http_status;
    r.code = b->fwd[i].code;
    snprintf(r.server_message, sizeof r.server_message, "%s", b->fwd[i].server_message);
    snprintf(r.room, sizeof r.room, "%s", b->fwd[i].room0);
    /* 只有被取消 / 丢弃的：全没发出为 CANCELLED（用户自己的决定，不提示）；有成功的照样提示成功的那部分（独立复核 低3） */
    r.status = r.done == r.total ? BRIDGE_RES_OK
             : !any_hard && !any_unc ? (r.done > 0 ? BRIDGE_RES_PARTIAL : BRIDGE_RES_CANCELLED)
             : r.done > 0 ? BRIDGE_RES_PARTIAL : BRIDGE_RES_FAILED;
    (void)any_cnc;
    fwd_free(b, i);
    br_push_result(b, &r);   /* 不随换会话作废：转发到别的会话是常态 */
}

/* 发送结果的分类：超时、断线、响应异常、408 / 5xx（502 等）可能已发出 = 不确定（同核心 UNCERTAIN 三态） */
bool br_fail_uncertain(int fail, int status) {
    if (fail == CC_FAIL_TIMEOUT || fail == CC_FAIL_OFFLINE || fail == CC_FAIL_INVALID_RESPONSE || fail == CC_FAIL_DECODING) return true;
    return status == 408 || status == 500 || status == 502 || status == 503 || status == 504;
}

/* 目标 t 结束（成功走完或停下）：在途目标数减一，全部结束时给结果 */
static void fwd_target_done(bridge *b, int i, int t) {
    if (b->fwd[i].fin[t]) return;
    b->fwd[i].fin[t] = true;
    b->fwd[i].req[t] = 0;
    b->fwd[i].lid[t][0] = 0;
    if (--b->fwd[i].pending <= 0 && !b->fwd[i].starting) fwd_finish(b, i);
}

/* 提交目标 t 的下一条（先依次转发，最后附言）；没有下一条时目标完成。核心不受理时该目标确定失败、停下（同 iOS
 * MessageForwardController.submit：一个目标里有一条失败，后面的转发与附言都不再发；独立复核 中1） */
static void fwd_submit_next(bridge *b, int i, int t) {
    const char *tg = b->fwd[i].tgt[t];
    int k = b->fwd[i].next[t];
    cc_req r = 0;
    b->fwd[i].unc_seen[t] = false;
    b->fwd[i].lid[t][0] = 0;
    if (k < b->fwd[i].n) {
        r = b->src.send_forward(b->src.core, tg, b->fwd[i].ids[k], b->fwd[i].from, b->fwd[i].lid[t], sizeof b->fwd[i].lid[t]);
    } else if (k == b->fwd[i].n && b->fwd[i].note) {
        /* 发送前翻译：收藏夹目标发原文（不翻译），其余目标发译文并带译前原文 */
        const vm_chat *tc = bridge_find_chat(b, tg);
        bool saved = tc && tc->type == VM_ROOM_SAVED;
        const char *note = saved && b->fwd[i].note_plain ? b->fwd[i].note_plain : b->fwd[i].note;
        const char *orig = saved ? NULL : b->fwd[i].note_orig;
        if (b->src.send_text_ex) r = b->src.send_text_ex(b->src.core, tg, note, NULL, NULL, orig, b->fwd[i].lid[t], sizeof b->fwd[i].lid[t]);
        else if (b->src.send_text_lid) r = b->src.send_text_lid(b->src.core, tg, note, b->fwd[i].lid[t], sizeof b->fwd[i].lid[t]);
        else if (b->src.send_text) r = b->src.send_text(b->src.core, tg, note);
    } else {
        fwd_target_done(b, i, t);   /* 都发完了 */
        return;
    }
    b->fwd[i].next[t] = k + 1;
    if (!r) {
        b->fwd[i].hard[t] = true;
        fwd_note_fail(b, i, CC_FAIL_UNKNOWN, 0, 0, NULL);
        fwd_target_done(b, i, t);
        return;
    }
    b->fwd[i].req[t] = r;
}

/* 待发行进入过 UNCERTAIN（CC_EV_SEND_STATE）：之后即使以取消结束也按不确定算（独立复核 低3：会话变化时的
 * OUT_SESSION_SENT 以 CC_FAIL_CANCELLED 上报，但请求已发出） */
void br_fwd_on_state(bridge *b, const cc_event *ev) {
    if (!ev->message || !ev->message[0]) return;
    for (int i = 0; i < FWD_BATCHES_MAX; i++) {
        if (!b->fwd[i].on) continue;
        for (int t = 0; t < b->fwd[i].nt; t++)
            if (b->fwd[i].req[t] && b->fwd[i].lid[t][0] && strcmp(b->fwd[i].lid[t], ev->message) == 0 && ev->code == CC_DELIVERY_UNCERTAIN)
                b->fwd[i].unc_seen[t] = true;
    }
}

bool br_fwd_on_event(bridge *b, const cc_event *ev) {
    for (int i = 0; i < FWD_BATCHES_MAX; i++) {
        if (!b->fwd[i].on) continue;
        for (int t = 0; t < b->fwd[i].nt; t++) {
            if (b->fwd[i].fin[t] || b->fwd[i].req[t] != ev->req) continue;
            b->fwd[i].req[t] = 0;
            jl_doc *d = ev->payload_json && ev->payload_json[0] ? jl_parse(ev->payload_json, strlen(ev->payload_json), NULL, 0) : NULL;
            const jl_val *o = jl_root(d);
            bool unc_seen = b->fwd[i].unc_seen[t];
            if (ev->kind == CC_EV_DONE) {
                const char *state = jl_str(o, "state");
                bool discarded = state && strcmp(state, "discarded") == 0;
                jl_free(d);
                if (discarded) {   /* 用户丢弃了这条待发行：这个目标停下 */
                    b->fwd[i].cnc[t] = true;
                    fwd_target_done(b, i, t);
                } else fwd_submit_next(b, i, t);   /* 上一条确认发出后才提交下一条 */
                return true;
            }
            int fail = d ? (int)jl_num(o, "fail", CC_FAIL_UNKNOWN) : CC_FAIL_UNKNOWN;
            int status = (int)jl_num(o, "status", 0);
            if (fail == CC_FAIL_CANCELLED && !unc_seen) b->fwd[i].cnc[t] = true;
            else {
                if (unc_seen || br_fail_uncertain(fail, status)) b->fwd[i].unc[t] = true;
                else b->fwd[i].hard[t] = true;
                fwd_note_fail(b, i, fail, status, (int)jl_num(o, "code", 0), jl_str(o, "server_message"));
            }
            jl_free(d);
            fwd_target_done(b, i, t);   /* 一条失败：这个目标剩下的转发与附言都不再发 */
            return true;
        }
    }
    return false;
}

/* 附言去首尾空白（与核心同一 Unicode 空白集合；只有空白时为 NULL，独立复核 中2），否则 malloc 的副本 */
static char *note_dup(const char *note) {
    if (!note) return NULL;
    int a, e;
    bridge_utf8_trim(note, (int)strlen(note), &a, &e);
    if (e <= a) return NULL;
    char *s = malloc((size_t)(e - a) + 1);
    if (s) {
        memcpy(s, note + a, (size_t)(e - a));
        s[e - a] = 0;
    }
    return s;
}

bool bridge_forward(bridge *b, const char *const *ids, int n, const char *const *targets, int nt, const char *note) {
    return bridge_forward_ex(b, ids, n, targets, nt, note, NULL, NULL);
}

bool bridge_forward_ex(bridge *b, const char *const *ids, int n, const char *const *targets, int nt, const char *note,
                       const char *note_original, const char *note_plain) {
    if (!b || b->blocked || !b->room[0] || !b->src.send_forward || !ids || !targets || bridge_e2ee_active(b)) return false;
    if (n < 1 || n > BRIDGE_FWD_MSGS_MAX || nt < 1 || nt > BRIDGE_FWD_TARGETS_MAX) return false;
    for (int i = 0; i < n; i++)
        if (!ids[i] || !ids[i][0] || strncmp(ids[i], "local-", 6) == 0) return false;   /* 只转发服务端消息 */
    for (int t = 0; t < nt; t++) {
        if (!targets[t] || !bridge_forward_target_ok(b, bridge_find_chat(b, targets[t]), b->room)) return false;
        for (int u = 0; u < t; u++)
            if (strcmp(targets[u], targets[t]) == 0) return false;   /* 重复的目标 */
    }
    int slot = -1;
    for (int i = 0; i < FWD_BATCHES_MAX && slot < 0; i++)
        if (!b->fwd[i].on) slot = i;
    if (slot < 0) return false;
    b->fwd[slot].ids = calloc((size_t)n, sizeof(char *));
    if (!b->fwd[slot].ids) return false;
    for (int k = 0; k < n; k++) {
        size_t len = strlen(ids[k]);
        char *s = malloc(len + 1);
        if (!s) {
            fwd_free(b, slot);
            return false;
        }
        memcpy(s, ids[k], len + 1);
        b->fwd[slot].ids[b->fwd[slot].n++] = s;
    }
    b->fwd[slot].note = (b->src.send_text_ex || b->src.send_text_lid || b->src.send_text) ? note_dup(note) : NULL;
    if (b->fwd[slot].note && b->src.send_text_ex) {   /* 发送前翻译：译前原文随附言发给服务端；不翻译的目标（收藏夹）发原文 */
        b->fwd[slot].note_orig = note_dup(note_original);
        b->fwd[slot].note_plain = note_dup(note_plain);
    }
    b->fwd[slot].nt = nt;
    b->fwd[slot].pending = nt;
    snprintf(b->fwd[slot].from, sizeof b->fwd[slot].from, "%s", b->room);
    snprintf(b->fwd[slot].room0, sizeof b->fwd[slot].room0, "%s", targets[0]);
    for (int t = 0; t < nt; t++) snprintf(b->fwd[slot].tgt[t], sizeof b->fwd[slot].tgt[t], "%s", targets[t]);
    b->fwd[slot].on = true;
    b->fwd[slot].starting = true;   /* 提交期间不结算（全不受理时不推结果、返回 false） */
    /* 各目标并行、目标内串行：每个目标先提交第一条，其余等上一条的结果（同 iOS V4ForwardView：先转发，最后附言） */
    for (int t = 0; t < nt; t++) fwd_submit_next(b, slot, t);
    b->fwd[slot].starting = false;
    bool any = false;
    for (int t = 0; t < nt; t++) any |= b->fwd[slot].req[t] != 0;
    if (!any) {   /* 一个都没受理：不算提交（调用方提示），不推结果 */
        fwd_free(b, slot);
        return false;
    }
    return true;
}
