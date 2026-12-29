/* 消息：排版（构建阶段算尺寸，不依赖上一帧布局）+ 绘制。 */
#include "message.h"
#include "bridge_asr.h"
#include "bridge_tools.h"
#include "bridge_settings.h"
#include "i18n/i18n.h"
#include "theme/palette.h"
#include "theme/typography.h"
#include "ui/assets.h"
#include "ui/emoji_anim.h"
#include "ui/geom.h"
#include "ui/icon.h"
#include "ui/selectable.h"
#include "ui/text.h"
#include "ui/widgets.h"
#include "ui/imgcache.h"
#include "ui/lthumb.h"
#include "platform/image.h"
#include "platform/media.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* 引用里的发送者名：自己 → 当前用户名，对方 → 发送者昵称，缺省用会话名 */
static const char *quote_name(const vm_msg *m, const vm_chat *c) {
    return m->quote_me ? bridge_self_name(g_ui.b) : (m->quote_sender ? m->quote_sender : c->name);
}


const char *msg_deleted_label(const vm_msg *m) {
    switch (m->del_kind) {
    case CC_MSG_DEL_ADMIN: return TR(convRecalledByAdmin);
    case CC_MSG_DEL_RECALLED: return m->me ? TR(convRecalledBySelf) : TR(convRecalledByPeer);
    default: return TR(convDeleted);   /* 清空、删号、权益收窄擦除后等 */
    }
}

/* 保留原文的标注（同移动端）：对方删除聊天、对方清空聊天记录分开写，其余为已撤回 */
const char *msg_retained_tag(const vm_msg *m) {
    return m->del_kind == CC_MSG_DEL_RETAINED_PEER_DELETED ? TR(v4PeerDeletedHistory)
           : m->del_kind == CC_MSG_DEL_RETAINED_PEER_CLEARED ? TR(peerHistoryCleared) : TR(convRecalledTag);
}

static bool bubble_kind(int k) { return k != VM_K_DATE && k != VM_K_SYSTEM && k != VM_K_UNREAD; }
static bool same_sender(const vm_msg *a, const vm_msg *b) {
    if (!bubble_kind(a->kind) || !bubble_kind(b->kind)) return false;
    if (a->me != b->me) return false;
    if (a->me) return true;
    if (!a->sender_id && !b->sender_id) return true;
    return a->sender_id && b->sender_id && strcmp(a->sender_id, b->sender_id) == 0;
}

float g_msg_font = 15, g_msg_lh = 20.7f;
void msg_set_font_scale(int font_scale) {
    g_msg_font = bset_font_px(font_scale);
    g_msg_lh = bset_font_line_h(font_scale);
}

static const char *meta_text(cui_ctx *ui, const vm_msg *m) {
    if (!m->time) return "";
    if (!m->edited) return m->time;
    char buf[64];
    snprintf(buf, sizeof buf, "%s %s", TR(convEdited), m->time);
    return cui_frame_strdup(ui, buf);
}
static bool meta_has_tick(const vm_msg *m) { return m->me && (m->status == VM_ST_SENT || m->status == VM_ST_READ || m->status == VM_ST_PENDING); }

/* 文本 + 时间（浮在末行右侧，放不下时另起一行） */
/* 相册排版（022 B4，同 Android MediaAttachmentBlocks / MediaCollection）：宽 300、格间 3，一律两列（4:3）。
 * 2 张 = 一行两格；3 张 = 上面一张 16:9 通栏、下面两格；4 张及以上 = 每行两格，最后一行只剩一张时它仍是半宽、右边留空。
 * r 非 NULL 时填各格位置（相对图片区左上角）；返回图片区高度 */
#define ALB_W 300.0f
#define ALB_GAP 3.0f
static float album_layout(int n, cui_rect *r) {
    if (n < 2) return 200;
    float y = 0;
    int i = 0;
    if (n == 3) {
        float h = floorf(ALB_W * 9.0f / 16.0f);
        if (r) r[0] = RECT(0, 0, ALB_W, h);
        y = h + ALB_GAP;
        i = 1;
    }
    float w = (ALB_W - ALB_GAP) / 2.0f, th = floorf(w * 0.75f);
    while (i < n) {
        for (int j = 0; j < 2 && i + j < n; j++)
            if (r) r[i + j] = RECT((float)j * (w + ALB_GAP), y, w, th);
        i += 2;
        y += th + ALB_GAP;
    }
    return y - ALB_GAP;
}

static float layout_text_meta(cui_ctx *ui, mlay_t *L, const char *text, float inner, float *content_w) {
    L->mtext = text_mark_links(ui, text);
    L->nhl = 0;
    L->nat = 0;
    if (L->m && text == L->m->text) {   /* 只高亮正文（不含撤回提示等） */
        const vm_chat *hc = bridge_current_chat(g_ui.b);
        L->nhl = text_find_highlights(L->mtext, cp_search_highlight(), hc && hc->type == VM_ROOM_GROUP, L->hl, 16);
        if (hc && hc->type == VM_ROOM_GROUP && strchr(L->mtext, '@')) {   /* @ 到自己（用户名 / 昵称，D13）：与搜索词、@所有人 区间重叠的不重复标 */
            const char *names[2];
            int nn = bridge_mention_self_names(g_ui.b, names, 2);
            hl_range mine[8];
            int nm = nn ? text_find_mentions(L->mtext, false, names, nn, mine, 8) : 0;
            for (int q = 0; q < nm && L->nhl < 16; q++) {
                bool clash = false;
                for (int k = 0; k < L->nhl; k++) if (!(mine[q].b <= L->hl[k].a || mine[q].a >= L->hl[k].b)) clash = true;
                if (clash) continue;
                int at = L->nhl++;
                while (at > 0 && L->hl[at - 1].a > mine[q].a) { L->hl[at] = L->hl[at - 1]; at--; }
                L->hl[at] = mine[q];
            }
        }
    }
    if (L->m && text == L->m->text && L->m->nmention_ids > 0 && L->mtext && strchr(L->mtext, '@')) {   /* 024：@名字 可点 */
        const vm_chat *hc = bridge_current_chat(g_ui.b);
        if (hc && hc->type == VM_ROOM_GROUP) {
            hl_range tk[8];
            int nt = text_find_at_tokens(L->mtext, tk, 8);
            const char *self = bridge_self_id(g_ui.b);
            for (int q = 0; q < nt && L->nat < 6; q++) {
                vm_mention_who w;
                if (!bridge_mention_resolve(g_ui.b, L->m, L->mtext + tk[q].a + 1, tk[q].b - tk[q].a - 1, &w)) continue;
                if (self && !strcmp(self, w.id)) continue;   /* 点自己没有意义（@ 我 另有底色） */
                L->at[L->nat].a = tk[q].a;
                L->at[L->nat].b = tk[q].b;
                L->at[L->nat].who = w;
                L->nat++;
            }
        }
    }
    L->text = para_layout(ui, L->mtext, F_REG, MSG_FS, TEXT_LH, inner, 0);
    L->meta = meta_text(ui, L->m);
    L->meta_w = text_w(ui, F_REG, 11.5f, L->meta, -1) + (meta_has_tick(L->m) ? 18 : 0);
    float same_line = L->text.last_w + 10 + L->meta_w;
    L->meta_newline = same_line > inner + 0.01f;
    float w = MAX(L->text.w, L->meta_newline ? L->meta_w : same_line);
    *content_w = MAX(*content_w, w);
    return L->text.h + (L->meta_newline ? 13.5f : 0);
}

static const char *tr_label(bool is_orig) { return is_orig ? TR(sendTranslationOriginalLabel) : TR(v4ChatTranslationLabel); }
static float tr_label_w(cui_ctx *ui, bool is_orig) { return 13 + 2 + text_w(ui, F_REG, 11, tr_label(is_orig), -1); }

/* 回应条（022 T031）：胶囊按内容宽度换行；y 为气泡内的起点（相对气泡顶），返回回应条之后的 y */
static float layout_reacts(cui_ctx *ui, mlay_t *L, float y, float inner, float *cw) {
    const vm_msg *m = L->m;
    L->nreact_r = 0;
    if (!m->nreact) return y;
    L->react_y = y + 5;
    float x = 0, row = 0;
    for (int i = 0; i < m->nreact && i < VM_REACT_MAX; i++) {
        char n[16];
        snprintf(n, sizeof n, "%d", m->reacts[i].n);
        float w = 6 + 19 + 4 + text_w(ui, F_SEMI, 13, n, -1) + 9;
        if (x > 0 && x + w > inner) { x = 0; row += 30; }
        L->react_r[L->nreact_r++] = RECT(x, row, w, 26);
        x += w + 6;
        *cw = MAX(*cw, MIN(x - 6, inner));
    }
    return L->react_y + row + 26;
}

/* 转发来源与引用块（022 T030）：普通气泡、贴纸与大表情共用；y 为相对内容区的起点，返回时已越过这两块 */
static void layout_fwd_quote(cui_ctx *ui, mlay_t *Lp, const vm_chat *c, float *py, float inner, float *pcw, bool allow_fwd) {
    mlay_t L = *Lp;
    const vm_msg *m = L.m;
    float y = *py, cw = *pcw;
    if (m->forwarded && allow_fwd) {   /* 转发来源（022 T030）：图标 + “转发自 某人”；来源名不知道时只写“已转发” */
        L.fwd = true;
        L.fwd_y = y;
        char fb[256];
        if (m->fwd_from) TRF(fb, v4ChatForwardedFrom, UI_ARG_STR("name", m->fwd_from));
        else snprintf(fb, sizeof fb, "%s", TR(msgactForwardDone));
        L.fwd_label = cui_frame_strdup(ui, fb);
        cw = MAX(cw, MIN(18 + text_w(ui, F_SEMI, 13, L.fwd_label, -1), inner));
        y += 19;
    }
    if (m->has_quote) {
        L.quote = true;
        L.quote_y = y + 2;
        char qbuf[600];
        snprintf(qbuf, sizeof qbuf, "%s%s", m->quote_kind == VM_K_IMAGE ? "🖼 " : "", m->quote_text);
        const char *qs = cui_frame_strdup(ui, qbuf);
        L.quote_txt = para_layout(ui, qs, F_REG, 13, 18, 1e9f, 0);
        const char *qn = quote_name(L.m, c);
        float qw = MAX(L.quote_txt.w, text_w(ui, F_SEMI, 13, qn, -1)) + 19;
        cw = MAX(cw, MIN(qw, inner));
        y += 2 + 42 + 4;
    }
    *Lp = L;
    *py = y;
    *pcw = cw;
}

#define STICKER_SIZE 150.0f
#define FWD_HDR_H 29.0f   /* 图片 / 视频 / 相册气泡的转发来源头：上内边距 6 + 一行 18 + 间距 5 */

/* 无气泡的贴纸 / 大表情（022 T034）：转发来源与引用放在上方一个小气泡里，回应条放在时间胶囊下方（与普通消息一致）。
 * top 为名字胶囊占的高度；返回大图顶部相对消息顶的位置，并把气泡宽度撑到够放下它们 */
static float layout_free_extras(cui_ctx *ui, mlay_t *L, const vm_chat *c, float top, float *cw) {
    const vm_msg *m = L->m;
    L->hdr_top = top;
    L->hdr_h = 0;
    float y = top, w = 0;
    layout_fwd_quote(ui, L, c, &y, 260, &w, true);
    if (y == top) return top;
    L->hdr_h = y - top + 12 - 4;   /* 与普通气泡同高：上下内边距 6，引用后的 4 间距并入内边距 */
    L->bw = MAX(L->bw, MIN(w, 260.0f) + 20);
    (void)m;
    (void)cw;
    return top + L->hdr_h + 4;
}
static float layout_free_reacts(cui_ctx *ui, mlay_t *L, float y) {
    if (!L->m->nreact) return y;
    float rcw = 0;
    y = layout_reacts(ui, L, y, 280, &rcw);
    L->bw = MAX(L->bw, MIN(rcw, 280.0f) + 20);
    return y;
}

static mlay_t layout_msg_ex(cui_ctx *ui, const vm_chat *c, const vm_timeline *tl, int unread_from, int idx, float row_w, bool req_tex) {
    mlay_t L;
    memset(&L, 0, sizeof L);
    const vm_msg *m = &tl->msgs[idx];
    L.m = m; L.c = c; L.idx = idx; L.row_w = row_w;
    const vm_msg *prev = idx > 0 ? &tl->msgs[idx - 1] : NULL;
    const vm_msg *next = idx + 1 < tl->count ? &tl->msgs[idx + 1] : NULL;
    bool unread_div_next = unread_from == idx + 1;
    L.cont = prev && same_sender(prev, m) && unread_from != idx;
    L.tail = !(next && same_sender(m, next) && !unread_div_next);
    L.group_in = c->type == VM_ROOM_GROUP && !m->me && bubble_kind(m->kind);
    L.show_avatar = L.group_in && L.tail;
    L.show_name = L.group_in && !L.cont;
    float lead = L.group_in ? 40 : 0;   /* 34 头像 + 6 间距 */

    if (m->kind == VM_K_DATE || m->kind == VM_K_SYSTEM) { L.mt = 8; L.bh = 24; L.h = 8 + 24 + 8; return L; }
    if (m->kind == VM_K_UNREAD) { L.mt = 8; L.bh = 26; L.h = 8 + 26 + 8; return L; }
    L.mt = L.cont ? 0 : 6;

    float maxb = MIN(row_w * 0.78f, 480.0f);
    float inner = maxb - 20;
    L.video_media = m->kind == VM_K_FILE && m->att_video && !m->deleted;   /* 022 T095：视频按媒体气泡显示 */
    float cw = 0, y = 0;

    /* 贴纸（022 T034）：无气泡大图 + 时间胶囊（引用、转发标注与回应不在贴纸上显示，缺口见证据） */
    if (m->kind == VM_K_IMAGE && m->sticker && !m->deleted) {
        L.stk = true;
        if (req_tex) L.img_tex = msg_image_tex(ui, c->id, m, &L.img_w, &L.img_h);
        L.big_size = STICKER_SIZE;
        L.meta = meta_text(ui, m);
        L.meta_w = text_w(ui, F_REG, 11.5f, L.meta, -1) + 16 + (meta_has_tick(m) ? 18 : 0);
        float top = L.show_name ? 24 : 0;
        L.bw = MAX(STICKER_SIZE, L.meta_w);
        float bottom = layout_free_extras(ui, &L, c, top, &cw);
        L.bh = bottom + STICKER_SIZE + 2 + 18;
        L.bh = layout_free_reacts(ui, &L, L.bh);
        L.bx = m->me ? row_w - L.bw : lead;
        L.h = L.mt + L.bh;
        return L;
    }

    /* 纯表情：大号自绘表情，无气泡 */
    if (m->kind == VM_K_TEXT && (L.nbig = emoji_only(ui, m->text, L.big, L.big_len)) > 0) {
        L.big_size = L.nbig == 1 ? 120 : L.nbig == 2 ? 88 : 64;
        float w = L.nbig * L.big_size + (L.nbig - 1) * 2;
        L.meta = meta_text(ui, m);
        L.meta_w = text_w(ui, F_REG, 11.5f, L.meta, -1) + 16 + (meta_has_tick(m) ? 18 : 0);
        L.name_y = 0;
        float top = L.show_name ? 24 : 0;
        L.bw = MAX(w, L.meta_w);
        float bottom = layout_free_extras(ui, &L, c, top, &cw);
        L.bh = bottom + L.big_size + 2 + 18;
        L.bh = layout_free_reacts(ui, &L, L.bh);
        L.bx = m->me ? row_w - L.bw : lead;
        L.h = L.mt + L.bh;
        return L;
    }

    if (L.show_name) {
        L.name_y = y;
        float nw = text_w(ui, F_SEMI, 13, m->sender, -1) + (m->admin ? 12 + text_w(ui, F_REG, 11, TR(groupRoleAdmin), -1) : 0);
        cw = MAX(cw, nw);
        y += 19;
    }
    layout_fwd_quote(ui, &L, c, &y, inner, &cw, true);

    if (m->kind == VM_K_IMAGE || L.video_media) {
        if (req_tex && !(m->kind == VM_K_IMAGE && m->nmedia >= 2))
            L.img_tex = msg_image_tex(ui, c->id, m, &L.img_w, &L.img_h);   /* 022 T032；视频为首帧缩略图（T095） */
        L.media_h = 200;
        L.media_top = L.fwd ? FWD_HDR_H : 0;
        if (L.fwd) L.fwd_y = 0;   /* 转发来源头（022 T030）：在图片区上方占一行，图片区整体下移 */
        if (m->kind == VM_K_IMAGE && m->nmedia >= 2) {   /* 相册（022 B4）：按张数排版，每格各取缩略图 */
            L.nalb = m->nmedia;
            L.media_h = album_layout(L.nalb, NULL);
            if (req_tex) {
                for (int k = 0; k < L.nalb; k++) {
                    vm_msg view;
                    const vm_msg *vk = bridge_media_view(m, k, &view);
                    L.atex[k] = msg_image_tex(ui, c->id, vk, &L.aw[k], &L.ah[k]);
                }
            }
        }
        L.bw = 300;
        inner = 280;
        cw = 280;
        L.text_y = L.media_top + L.media_h + 6;
        float th = layout_text_meta(ui, &L, m->text ? m->text : "", inner, &cw);
        y = L.text_y + th;
        if (m->tr) {
            L.label_w = tr_label_w(ui, m->tr_is_orig);
            L.tr = para_layout(ui, m->tr, F_REG, 13, TR_LH, inner, L.label_w + 5);
            y += 5;
            L.tr_y = y + 6;
            y += 6 + L.tr.h;
        }
        float rcw = 0;
        y = layout_reacts(ui, &L, y, inner, &rcw);   /* 图片气泡的 y 已是相对气泡顶 */
        L.bh = y + 10;
        L.bx = m->me ? row_w - L.bw : lead;
        L.h = L.mt + L.bh;
        return L;
    }

    if (m->kind == VM_K_RECALLED) {
        L.recall_y = y + 1;
        y += 20;
        cw = MAX(cw, MIN(17 + text_w(ui, F_SEMI, 11.5f, msg_retained_tag(m), -1), inner));
    }

    if (m->kind == VM_K_VOICE) {
        L.text_y = y;
        L.meta = meta_text(ui, m);
        L.meta_w = text_w(ui, F_REG, 11.5f, L.meta, -1) + (meta_has_tick(m) ? 18 : 0);
        float base_w = 44 + 10 + VOICE_BARS * VOICE_BAR_PITCH + 10 + L.meta_w;
        cw = MAX(cw, base_w);
        const char *akey = (m->att_key && m->att_key[0]) ? m->att_key : (m->local_id && m->local_id[0] ? m->local_id : m->id);
        if (g_ui.b && !m->deleted && akey && akey[0] && bridge_asr_enabled(g_ui.b)) {
            L.voice_asr_on = true;
            const bridge_asr_item *it = bridge_asr_get(g_ui.b, akey);
            L.voice_asr_cached = bridge_asr_has_cached(g_ui.b, akey);
            L.voice_asr_st = it ? it->state : BRIDGE_ASR_IDLE;
            L.voice_asr_exp = it && it->expanded;
            L.voice_asr_prog = it ? it->progress : 0.0f;
            bool busy = L.voice_asr_st == BRIDGE_ASR_LOADING_AUDIO ||
                        L.voice_asr_st == BRIDGE_ASR_DOWNLOADING_RUNTIME ||
                        L.voice_asr_st == BRIDGE_ASR_DOWNLOADING_PACK ||
                        L.voice_asr_st == BRIDGE_ASR_TRANSCRIBING;
            const char *blbl = busy ? TR(v4VoiceTranscribing)
                             : (L.voice_asr_exp && L.voice_asr_st == BRIDGE_ASR_DONE) ? TR(v4VoiceTranscriptHide)
                             : L.voice_asr_cached ? TR(v4VoiceTranscriptShow)
                             : TR(v4VoiceTranscribe);
            snprintf(L.voice_asr_btn, sizeof L.voice_asr_btn, "%s", blbl);
            float pw = text_w(ui, F_MED, 11, L.voice_asr_btn, -1) + 14;
            float dur_w = text_w(ui, F_REG, 12, m->duration && m->duration[0] ? m->duration : "0:00", -1);
            float need_w = 54 + dur_w + 10 + pw + 10 + L.meta_w;
            if (need_w > cw) cw = MIN(need_w, inner);
            L.voice_asr_r = RECT(54 + dur_w + 8, y + 26, pw, 18);

            if (L.voice_asr_exp && L.voice_asr_st != BRIDGE_ASR_IDLE) {
                float tr_w = MAX(cw, MIN(inner, 260.0f));
                cw = MAX(cw, tr_w);
                L.voice_tr_y = y + 44 + 12;
                if (L.voice_asr_st == BRIDGE_ASR_DONE && it && it->text[0]) {
                    L.voice_tr = para_layout(ui, it->text, F_REG, 13.5f, 18.5f, tr_w, 0);
                    float copy_w = text_w(ui, F_MED, 11.5f, TR(v4VoiceTranscriptCopy), -1) + 8;
                    L.voice_copy_r = RECT(tr_w - copy_w, L.voice_tr_y + L.voice_tr.h + 2, copy_w, 18);
                    y = L.voice_tr_y + L.voice_tr.h + 20;
                } else if (L.voice_asr_st == BRIDGE_ASR_ERROR) {
                    snprintf(L.voice_asr_status, sizeof L.voice_asr_status, "%s",
                             it && it->error[0] ? it->error : TR(voiceIssueFinishFailed));
                    float retry_w = text_w(ui, F_MED, 11.5f, TR(meRetry), -1) + 8;
                    L.voice_copy_r = RECT(tr_w - retry_w, L.voice_tr_y, retry_w, 18);
                    y = L.voice_tr_y + 20;
                } else if (L.voice_asr_st == BRIDGE_ASR_DOWNLOADING_RUNTIME) {
                    int pct = (int)(L.voice_asr_prog * 100.0f + 0.5f);
                    if (pct < 0) pct = 0;
                    if (pct > 100) pct = 100;
                    TRF(L.voice_asr_status, v4VoiceDownloadingRuntime, UI_ARG_INT("pct", pct));
                    y = L.voice_tr_y + 26;
                } else if (L.voice_asr_st == BRIDGE_ASR_DOWNLOADING_PACK) {
                    int pct = (int)(L.voice_asr_prog * 100.0f + 0.5f);
                    if (pct < 0) pct = 0;
                    if (pct > 100) pct = 100;
                    TRF(L.voice_asr_status, v4VoiceDownloadingPack,
                        UI_ARG_STR("pack", it && it->pack_label[0] ? it->pack_label : ""),
                        UI_ARG_INT("pct", pct));
                    y = L.voice_tr_y + 26;
                } else if (L.voice_asr_st == BRIDGE_ASR_LOADING_AUDIO) {
                    snprintf(L.voice_asr_status, sizeof L.voice_asr_status, "%s", TR(v4VoiceLoadingAudio));
                    y = L.voice_tr_y + 18;
                } else {
                    snprintf(L.voice_asr_status, sizeof L.voice_asr_status, "%s", TR(v4VoiceTranscribing));
                    y = L.voice_tr_y + 18;
                }
            } else {
                y += 44;
            }
        } else {
            y += 44;
        }
    } else if (m->kind == VM_K_FILE) {
        L.text_y = y;
        L.meta = meta_text(ui, m);
        L.meta_w = text_w(ui, F_REG, 11.5f, L.meta, -1) + (meta_has_tick(m) ? 18 : 0);
        float nw = MAX(text_w(ui, F_SEMI, 15, m->fname ? m->fname : "", -1), text_w(ui, F_REG, 13, m->fsize, -1));
        cw = MAX(cw, MIN(44 + 12 + nw, inner));
        y += 44 + 14;
    } else if (m->kind == VM_K_POLL) {
        L.text_y = y;
        L.text = para_layout(ui, m->text, F_SEMI, 15, TEXT_LH, 260, 0);
        cw = MAX(cw, 270);
        int nopt = 0;
        float opt_h = 26, extra = 0;
        L.poll = m->poll_id ? bridge_poll(g_ui.b, m->poll_id) : NULL;   /* 022 T035：缓存里的投票（没取过时请求加载） */
        if (L.poll) {
            opt_h = POLL_OPT_H;
            nopt = L.poll->state == VM_LOAD_READY ? L.poll->nopt : 0;
            if (L.poll->state != VM_LOAD_READY) extra = 30;   /* 加载中 / 失败的一行提示 */
        } else while (nopt < 4 && m->poll_opts[nopt]) nopt++;
        L.meta = meta_text(ui, m);
        L.meta_w = text_w(ui, F_REG, 11.5f, L.meta, -1) + (meta_has_tick(m) ? 18 : 0);
        y += L.text.h + 18 + 6 + nopt * opt_h + extra + 6 + 22;
    } else if (m->kind == VM_K_DELETED) {   /* 占位：图标 + 灰色文案（无原文） */
        L.text_y = y;
        float c2 = 0;
        y += layout_text_meta(ui, &L, msg_deleted_label(m), inner - 18, &c2);
        cw = MAX(cw, c2 + 18);
    } else {
        L.text_y = y;
        y += layout_text_meta(ui, &L, m->text ? m->text : "", inner, &cw);
        if (m->kind == VM_K_TEXT && m->has_lp) {   /* 链接预览卡片（022 T035）：正文下方 */
            L.lp = true;
            L.lp_y = y + 4;
            if (m->lp_image[0] && imgcache_active()) {   /* 封面：取不到（失败 / 没有）就只显示文字卡片 */
                cc_image_ref ref = { .kind = CC_IMAGE_LINK_PREVIEW, .owner = c->id, .version = m->lp_image, .max_px = 600 };
                int st = 0;
                if (req_tex) {
                    L.lp_tex = imgcache_get(&ref, &st, &L.lp_tw, &L.lp_th);
                    if (st == IMGCACHE_LOADING || L.lp_tex) L.lp_ih = LP_IMG_H;
                } else {
                    st = imgcache_debug_state(&ref, NULL, NULL);
                    if (st != IMGCACHE_FAILED) L.lp_ih = LP_IMG_H;
                }
            }
            cw = MAX(cw, MIN(inner, 260.0f));
            y += 4 + LP_H + L.lp_ih;
        }
    }

    if (m->tr && m->kind != VM_K_RECALLED) {
        L.label_w = tr_label_w(ui, m->tr_is_orig);
        L.tr = para_layout(ui, m->tr, F_REG, 13, TR_LH, inner, L.label_w + 5);
        cw = MAX(cw, L.tr.w);
        y += 5;
        L.tr_y = y + 6;
        y += 6 + L.tr.h;
    }
    y = layout_reacts(ui, &L, y + 6, inner, &cw) - 6;   /* 文字类的 y 相对内容区（气泡顶 + 6） */
    L.bw = MIN(cw, inner) + 20;
    L.bh = y + 12;
    L.bx = m->me ? row_w - L.bw : lead;
    L.h = L.mt + L.bh;
    return L;
}

mlay_t layout_msg(cui_ctx *ui, const vm_chat *c, const vm_timeline *tl, int unread_from, int idx, float row_w) {
    return layout_msg_ex(ui, c, tl, unread_from, idx, row_w, true);
}

mlay_t layout_msg_measure(cui_ctx *ui, const vm_chat *c, const vm_timeline *tl, int unread_from, int idx, float row_w) {
    return layout_msg_ex(ui, c, tl, unread_from, idx, row_w, false);
}

static void draw_meta(cui_ctx *ui, float right, float y, const mlay_t *L, cui_color col) {
    float x = right - L->meta_w;
    draw_str(ui, F_REG, 11.5f, x, y, 16, col, L->meta, -1);
    if (meta_has_tick(L->m)) draw_status_tick(ui, right - 16, y, L->m->status, col);
}

static void draw_tr(cui_ctx *ui, const mlay_t *L, float x, float y, float w, cui_color col) {
    /* 1px 虚线分隔 */
    for (float dx = 0; dx < w; dx += 4) cui_draw_rect(ui, RECT(x + dx, y - 6, MIN(2.0f, w - dx), 1), CUI_CORNERS(0), P.tr_border);
    cui_color lc = (L->m->me && P.dark) ? cui_alpha(P.out_text, 0.8f) : P.accent;
    icon_at(ui, "translate", x, y + 2.5f, 13, lc);
    draw_str(ui, F_REG, 11, x + 15, y, TR_LH, lc, tr_label(L->m->tr_is_orig), -1);
    para_draw(ui, &L->tr, x, y, col, col, false);
}

cui_rect react_rect(const mlay_t *L, int i) {
    if (i < 0 || i >= L->nreact_r) return RECT(0, 0, 0, 0);
    cui_rect r = L->react_r[i];
    return RECT(L->bx + 10 + r.x, L->mt + L->react_y + r.y, r.w, r.h);
}
int react_hit(const mlay_t *L, cui_vec2 p) {
    for (int i = 0; i < L->nreact_r; i++)
        if (in_rect(p, react_rect(L, i))) return i;
    return -1;
}
/* 对方的消息在气泡右侧，自己的在左侧（与失败重发按钮同位，待发行不能回应，不会同时出现） */
cui_rect react_add_rect(const mlay_t *L) {
    float x = L->m->me ? L->bx - 6 - 28 : L->bx + L->bw + 6;
    return RECT(x, L->mt + L->bh - 30, 28, 28);
}
bool react_add_shown(const mlay_t *L) { return L->can_react && !L->sel_mode && L->hovered; }

/* 回应胶囊（本人回应过的用主色实底）；回应在途时整条变淡（不做乐观更新，等结果） */
static void paint_reacts(cui_ctx *ui, const mlay_t *L, cui_rect r) {
    const vm_msg *m = L->m;
    for (int i = 0; i < L->nreact_r; i++) {
        cui_rect rr = react_rect(L, i);
        bool hov = L->hovered && in_rect(L->mouse, rr);
        rr.x += r.x;
        rr.y += r.y;
        bool mine = m->reacts[i].mine;
        cui_color bg = mine ? P.accent : P.accent_soft;
        if (hov && !L->react_busy) bg = cui_mix(bg, mine ? CUI_RGB(0x000000) : P.accent, 0.12f);
        if (L->react_busy) bg = cui_alpha(bg, 0.55f);
        cui_draw_rect(ui, rr, CUI_CORNERS(13), bg);
        cui_draw_emoji(ui, m->reacts[i].key, -1, RECT(rr.x + 6, rr.y + 4, 18, 18));
        char n[16];
        snprintf(n, sizeof n, "%d", m->reacts[i].n);
        draw_str(ui, F_SEMI, 13, rr.x + 6 + 19 + 4, rr.y, 26, mine ? CUI_RGB(0xffffff) : P.accent, n, -1);
    }
}

/* 悬停时的“添加回应”圆按钮 */
static void paint_react_add(cui_ctx *ui, const mlay_t *L, cui_rect r) {
    if (!react_add_shown(L)) return;
    cui_rect a = react_add_rect(L);
    bool hov = in_rect(L->mouse, a);
    a.x += r.x;
    a.y += r.y;
    cui_draw_shadow(ui, a, CUI_CORNERS(14), 6, 0, V2(0, 1), P.shadow);
    cui_draw_circle(ui, V2(a.x + 14, a.y + 14), 14, hov ? P.bg_hover : P.bg);
    icon_c(ui, "smile", a, 18, hov ? P.accent : P.icon);
}
cui_rect retry_rect(const mlay_t *L) { return RECT(L->bx - 6 - 28, L->mt + L->bh - 30, 28, 28); }

/* 失败：红色，点一下重发；不确定（可能已发出）：灰色，点开重发 / 丢弃（022 T023；附件气泡同样，022 T032） */
static void paint_retry(cui_ctx *ui, const mlay_t *L, cui_rect r) {
    const vm_msg *m = L->m;
    if (!m->me || (m->status != VM_ST_FAILED && m->status != VM_ST_UNCERTAIN)) return;
    cui_rect rr = retry_rect(L);
    rr.x += r.x;
    rr.y += r.y;
    bool hov = L->hovered && in_rect(L->mouse, retry_rect(L));
    cui_color base = m->status == VM_ST_FAILED ? P.danger : P.text3;
    cui_draw_circle(ui, V2(rr.x + 14, rr.y + 14), 14, hov ? cui_mix(base, CUI_RGB(0x000000), 0.1f) : base);
    icon_c(ui, "alert", rr, 22, CUI_RGB(0xffffff));
}

cui_rect album_tile_rect(const mlay_t *L, int k) {
    cui_rect r[VM_MEDIA_MAX];
    if (!L->nalb || k < 0 || k >= L->nalb) return RECT(0, 0, 0, 0);
    album_layout(L->nalb, r);
    return RECT(L->bx + r[k].x, L->mt + L->media_top + r[k].y, r[k].w, r[k].h);
}
int album_hit(const mlay_t *L, cui_vec2 pt) {
    for (int k = 0; k < L->nalb; k++) {
        cui_rect r = album_tile_rect(L, k);
        if (in_rect(pt, r)) return k;
    }
    return 0;   /* 缝隙里：当第 0 张 */
}

/* ---- 附件（022 T032） ---- */
cui_rect att_btn_rect(const mlay_t *L) {
    const vm_msg *m = L->m;
    if (L->nbig || L->stk) return RECT(0, 0, 0, 0);
    if (m->kind == VM_K_IMAGE || L->video_media) {
        if (L->att_state != ATT_UPLOADING && L->att_state != ATT_DOWNLOADING) return RECT(0, 0, 0, 0);
        return RECT(L->bx + 150 - 24, L->mt + L->media_top + (L->nalb ? L->media_h : 200.0f) * 0.5f - 24, 48, 48);
    }
    if (m->kind == VM_K_FILE) return RECT(L->bx + 10, L->mt + 6 + L->text_y, 44, 44);
    return RECT(0, 0, 0, 0);
}

cui_rect link_card_rect(const mlay_t *L) {
    if (!L->lp) return RECT(0, 0, 0, 0);
    return RECT(L->bx + 10, L->mt + 6 + L->lp_y, L->bw - 20, LP_H + L->lp_ih);
}
static float poll_top(const mlay_t *L) { return L->mt + 6 + L->text_y + L->text.h + 18 + 6; }   /* 第一个选项行（相对消息行） */
cui_rect poll_opt_rect(const mlay_t *L, int k) {
    if (L->m->kind != VM_K_POLL || !L->poll || L->poll->state != VM_LOAD_READY || k < 0 || k >= L->poll->nopt) return RECT(0, 0, 0, 0);
    return RECT(L->bx + 10, poll_top(L) + (float)k * POLL_OPT_H, L->bw - 20, POLL_OPT_H);
}
cui_rect poll_retry_rect(const mlay_t *L) {
    if (L->m->kind != VM_K_POLL || !L->poll || L->poll->state != VM_LOAD_FAILED) return RECT(0, 0, 0, 0);
    return RECT(L->bx + 10, poll_top(L), L->bw - 20, 30);
}

cui_rect media_rect(const mlay_t *L) {
    const vm_msg *m = L->m;
    if (L->nbig || L->stk || m->deleted) return RECT(0, 0, 0, 0);
    if (m->kind == VM_K_IMAGE) return RECT(L->bx, L->mt + L->media_top, 300, L->nalb ? L->media_h : 200);
    if (L->video_media) return RECT(L->bx, L->mt + L->media_top, 300, 200);
    if (m->kind == VM_K_FILE && m->att_video) return RECT(L->bx, L->mt, L->bw, L->bh);
    return RECT(0, 0, 0, 0);
}

/* 语音气泡（022 T095）：与 paint_msg 的语音分支一致（内边距 10、上边距 6） */
cui_rect voice_btn_rect(const mlay_t *L) {
    if (L->m->kind != VM_K_VOICE || L->nbig) return RECT(0, 0, 0, 0);
    return RECT(L->bx + 10, L->mt + 6 + L->text_y, 44, 44);
}
cui_rect voice_wave_rect(const mlay_t *L) {
    if (L->m->kind != VM_K_VOICE || L->nbig) return RECT(0, 0, 0, 0);
    return RECT(L->bx + 10 + 54, L->mt + 6 + L->text_y + 4, VOICE_BARS * VOICE_BAR_PITCH, 26);
}
cui_rect voice_asr_rect(const mlay_t *L) {
    if (L->m->kind != VM_K_VOICE || !L->voice_asr_on || L->voice_asr_r.w <= 0) return RECT(0, 0, 0, 0);
    return RECT(L->bx + 10 + L->voice_asr_r.x, L->mt + 6 + L->voice_asr_r.y, L->voice_asr_r.w, L->voice_asr_r.h);
}
cui_rect voice_copy_rect(const mlay_t *L) {
    if (L->m->kind != VM_K_VOICE || !L->voice_asr_exp || L->voice_copy_r.w <= 0) return RECT(0, 0, 0, 0);
    return RECT(L->bx + 10 + L->voice_copy_r.x, L->mt + 6 + L->voice_copy_r.y, L->voice_copy_r.w, L->voice_copy_r.h);
}

static void paint_progress(cui_ctx *ui, cui_rect r, float frac, bool me) {
    cui_color fg = me ? P.bubble_out_meta : P.accent;
    cui_draw_rect(ui, r, CUI_CORNERS(r.h / 2), cui_alpha(fg, 0.25f));
    if (frac > 0) cui_draw_rect(ui, RECT(r.x, r.y, r.w * MIN(frac, 1.0f), r.h), CUI_CORNERS(r.h / 2), fg);
}

/* 本机缩略图缓存：按路径 + 最长边，32 张 LRU；本帧用过的不淘汰（纹理在帧末才画）。
 * 解码在后台线程（ui/lthumb.c）：第一次要时提交任务、先返回 0 并请求稍后重画，解完的下一帧上传纹理；
 * 失败只记一次，不反复重试。
 * 32 = 查看器缩略图条最多 24 张（与气泡共用 600 px 的条目）+ 查看器原图 + 余量：条满时不再一帧挤掉又重来
 * （T033/T034 复核 4） */
#define LTHUMB_MAX 32
static struct { char path[1024]; int max_px; cui_texture tex; int w, h; bool failed; uint64_t used; lthumb_job *job; } lthumb[LTHUMB_MAX];
static uint64_t lthumb_frame = 1;
void msg_thumbs_frame(void) { lthumb_frame++; }
void msg_thumbs_forget(void) {
    for (int i = 0; i < LTHUMB_MAX; i++)
        if (lthumb[i].job) lthumb_cancel(lthumb[i].job);
    memset(lthumb, 0, sizeof lthumb);
}
cui_texture msg_local_thumb_ex(cui_ctx *ui, const char *path, int max_px, int *w, int *h, int *state) {
    if (w) *w = 0;
    if (h) *h = 0;
    if (state) *state = IMGCACHE_FAILED;
    if (!path || !path[0] || strlen(path) >= sizeof lthumb[0].path) return 0;
    int k = -1;
    for (int i = 0; i < LTHUMB_MAX; i++)
        if (lthumb[i].path[0] && lthumb[i].max_px == max_px && strcmp(lthumb[i].path, path) == 0) { k = i; break; }
    if (k < 0) {
        for (int i = 0; i < LTHUMB_MAX && k < 0; i++)
            if (!lthumb[i].path[0]) k = i;
        for (int i = 0; i < LTHUMB_MAX; i++)   /* 没有空位：本帧没用过的里最久没用的 */
            if (k < 0 ? lthumb[i].used != lthumb_frame : (lthumb[k].path[0] && lthumb[i].used < lthumb[k].used && lthumb[i].used != lthumb_frame)) k = i;
        if (k < 0 || lthumb[k].used == lthumb_frame) {
            if (state) *state = IMGCACHE_LOADING;   /* 本帧用的已把条目占满：下一帧再来，不算失败 */
            cui_request_wakeup(ui, 1.0f / 30);
            return 0;
        }
        if (lthumb[k].tex) cui_image_destroy(ui, lthumb[k].tex);
        if (lthumb[k].job) lthumb_cancel(lthumb[k].job);
        memset(&lthumb[k], 0, sizeof lthumb[k]);
        snprintf(lthumb[k].path, sizeof lthumb[k].path, "%s", path);
        lthumb[k].max_px = max_px;
        lthumb[k].job = lthumb_submit(path, max_px);
        lthumb[k].failed = !lthumb[k].job;
    }
    lthumb[k].used = lthumb_frame;
    if (lthumb[k].job) {
        bool ok = false;
        plat_image img;
        memset(&img, 0, sizeof img);
        if (lthumb_poll(lthumb[k].job, &ok, &img)) {
            lthumb[k].job = NULL;
            if (ok) {
                lthumb[k].tex = cui_image_create(ui, img.w, img.h, img.rgba);
                lthumb[k].w = img.w;
                lthumb[k].h = img.h;
            }
            plat_image_free(&img);
            lthumb[k].failed = !lthumb[k].tex;
        } else {
            cui_request_wakeup(ui, 1.0f / 30);
        }
    }
    if (w) *w = lthumb[k].w;
    if (h) *h = lthumb[k].h;
    if (state) *state = lthumb[k].tex ? IMGCACHE_READY : lthumb[k].failed ? IMGCACHE_FAILED : IMGCACHE_LOADING;
    return lthumb[k].tex;
}
cui_texture msg_local_thumb(cui_ctx *ui, const char *path, int max_px, int *w, int *h) {
    return msg_local_thumb_ex(ui, path, max_px, w, h, NULL);
}

cui_texture msg_image_tex(cui_ctx *ui, const char *room, const vm_msg *m, int *w, int *h) {
    if (m->att_local) return msg_local_thumb(ui, m->att_local, 600, w, h);
    if (!imgcache_active() || !room || !m->att_key || !m->att_key[0]) return 0;
    if (m->att_video && !m->att_thumb) return 0;   /* 视频没有缩略图：不把视频本身当图片下载（022 T095） */
    cc_image_ref ref = { .kind = CC_IMAGE_ATTACHMENT, .owner = room, .version = m->att_thumb ? m->att_thumb : m->att_key, .max_px = 600 };
    int st = 0;
    return imgcache_get(&ref, &st, w, h);
}

/* 图片气泡：缩略图按 cover 裁成 300×200（没有缩略图时用演示素材或占位）；多张时右上角“+n”；上传 / 下载中盖一层进度与取消 */
static void paint_album(cui_ctx *ui, const mlay_t *L, cui_rect b) {
    cui_rect r[VM_MEDIA_MAX];
    album_layout(L->nalb, r);
    for (int k = 0; k < L->nalb; k++) {
        cui_rect t = RECT(b.x + r[k].x, b.y + r[k].y, r[k].w, r[k].h);
        float rt = L->media_top > 0 ? 0.0f : 18.0f;
        cui_corners cr = { r[k].y <= 0 && r[k].x <= 0 ? rt : 0, r[k].y <= 0 && r[k].x + r[k].w >= 299.5f ? rt : 0, 0, 0 };
        float sw = (float)L->aw[k], sh = (float)L->ah[k];
        cui_texture tex = L->atex[k];
        bool hov = L->hovered && in_rect(L->mouse, RECT(r[k].x + L->bx, r[k].y + L->mt + L->media_top, r[k].w, r[k].h));
        if (tex && sw > 0 && sh > 0) {
            float ar_src = sw / sh, ar_dst = t.w / t.h;
            cui_rect uv = ar_src > ar_dst ? RECT((1 - ar_dst / ar_src) * 0.5f, 0, ar_dst / ar_src, 1) : RECT(0, (1 - ar_src / ar_dst) * 0.5f, 1, ar_src / ar_dst);
            cui_draw_image(ui, tex, t, uv, cr, CUI_RGB(0xffffff));
        } else {
            cui_draw_rect(ui, t, cr, cui_mix(P.bubble_in, P.text3, 0.18f));
            icon_c(ui, "image", t, 28, P.text3);
        }
        if (hov) cui_draw_rect(ui, t, cr, CUI_RGBA(0x00000022));
    }
    if (L->att_state == ATT_UPLOADING || L->att_state == ATT_DOWNLOADING) {   /* 整个相册盖一层进度与取消（按第一个附件的状态） */
        cui_rect box = RECT(b.x, b.y, 300, L->media_h);
        cui_corners cr = { L->media_top > 0 ? 0.0f : 18.0f, L->media_top > 0 ? 0.0f : 18.0f, 0, 0 };
        cui_draw_rect(ui, box, cr, CUI_RGBA(0x00000055));
        cui_rect ab = att_btn_rect(L);
        bool hov = L->hovered && in_rect(L->mouse, ab);
        cui_vec2 c = V2(box.x + 150, box.y + L->media_h * 0.5f);
        cui_draw_circle(ui, c, 24, hov ? CUI_RGBA(0x000000b0) : CUI_RGBA(0x00000080));
        icon_c(ui, "close", RECT(c.x - 12, c.y - 12, 24, 24), 22, CUI_RGB(0xffffff));
        cui_rect bar = RECT(box.x + 60, c.y + 40, 180, 4);
        cui_draw_rect(ui, bar, CUI_CORNERS(2), CUI_RGBA(0xffffff55));
        if (L->att_frac > 0) cui_draw_rect(ui, RECT(bar.x, bar.y, bar.w * MIN(L->att_frac, 1.0f), bar.h), CUI_CORNERS(2), CUI_RGB(0xffffff));
        if (L->att_sub[0]) {
            float w = text_w(ui, F_MED, 12, L->att_sub, -1);
            draw_str(ui, F_MED, 12, box.x + (300 - w) * 0.5f, bar.y + 8, 16, CUI_RGB(0xffffff), L->att_sub, -1);
        }
    }
}

static void paint_image_att(cui_ctx *ui, const mlay_t *L, cui_rect b) {
    const vm_msg *m = L->m;
    if (L->nalb) { paint_album(ui, L, b); return; }
    cui_rect box = RECT(b.x, b.y, 300, 200);
    cui_corners cr = { L->media_top > 0 ? 0.0f : 18.0f, L->media_top > 0 ? 0.0f : 18.0f, 0, 0 };
    cui_texture t = L->img_tex;
    float sw = (float)L->img_w, sh = (float)L->img_h;
    if (!t && m->img && m->img[0] && (!m->att_key || !m->att_key[0]) && !m->att_local) {
        t = assets_photo(m->img);   /* 演示素材（夹具 parcel / receipt）：600×375 */
        sw = 600;
        sh = 375;
    }
    if (t && sw > 0 && sh > 0) {
        float ar_src = sw / sh, ar_dst = 300.0f / 200.0f;
        cui_rect uv = ar_src > ar_dst ? RECT((1 - ar_dst / ar_src) * 0.5f, 0, ar_dst / ar_src, 1) : RECT(0, (1 - ar_src / ar_dst) * 0.5f, 1, ar_src / ar_dst);
        cui_draw_image(ui, t, box, uv, cr, CUI_RGB(0xffffff));
    } else {
        cui_draw_rect(ui, box, cr, cui_mix(P.bubble_in, P.text3, 0.18f));
        icon_c(ui, "image", box, 40, P.text3);
    }
    if (L->video_media && L->att_state != ATT_UPLOADING && L->att_state != ATT_DOWNLOADING) {   /* 022 T095：播放图标 + 时长 */
        cui_vec2 c = V2(box.x + 150, box.y + 100);
        cui_draw_circle(ui, c, 26, CUI_RGBA(0x00000080));
        icon_c(ui, "play", RECT(c.x - 14, c.y - 14, 28, 28), 28, CUI_RGB(0xffffff));
    }
    if (L->video_media) {
        const char *d = m->duration[0] ? m->duration : NULL;
        float w = 8 + 14 + (d ? 4 + text_w(ui, F_SEMI, 12, d, -1) : 0) + 8;
        cui_draw_rect(ui, RECT(box.x + 8, box.y + 8, w, 22), CUI_CORNERS(11), CUI_RGBA(0x00000099));
        icon_at(ui, "video", box.x + 16, box.y + 12, 14, CUI_RGB(0xffffff));
        if (d) draw_str(ui, F_SEMI, 12, box.x + 34, box.y + 8, 22, CUI_RGB(0xffffff), d, -1);
    }
    if (m->natt > 1) {   /* 还有几个附件 */
        char more[16];
        snprintf(more, sizeof more, "+%d", m->natt - 1);
        float w = text_w(ui, F_SEMI, 13, more, -1) + 16;
        cui_draw_rect(ui, RECT(box.x + box.w - w - 8, box.y + 8, w, 22), CUI_CORNERS(11), CUI_RGBA(0x00000099));
        draw_str(ui, F_SEMI, 13, box.x + box.w - w, box.y + 8, 22, CUI_RGB(0xffffff), more, -1);
    }
    if (L->att_state == ATT_UPLOADING || L->att_state == ATT_DOWNLOADING) {
        cui_draw_rect(ui, box, cr, CUI_RGBA(0x00000055));
        cui_rect ab = att_btn_rect(L);
        bool hov = L->hovered && in_rect(L->mouse, ab);
        cui_vec2 c = V2(box.x + 150, box.y + 100);
        cui_draw_circle(ui, c, 24, hov ? CUI_RGBA(0x000000b0) : CUI_RGBA(0x00000080));
        icon_c(ui, "close", RECT(c.x - 12, c.y - 12, 24, 24), 22, CUI_RGB(0xffffff));
        cui_rect bar = RECT(box.x + 60, box.y + 140, 180, 4);
        cui_draw_rect(ui, bar, CUI_CORNERS(2), CUI_RGBA(0xffffff55));
        if (L->att_frac > 0) cui_draw_rect(ui, RECT(bar.x, bar.y, bar.w * MIN(L->att_frac, 1.0f), bar.h), CUI_CORNERS(2), CUI_RGB(0xffffff));
        if (L->att_sub[0]) {
            float w = text_w(ui, F_MED, 12, L->att_sub, -1);
            draw_str(ui, F_MED, 12, box.x + (300 - w) * 0.5f, bar.y + 8, 16, CUI_RGB(0xffffff), L->att_sub, -1);
        }
    }
}

cui_rect quote_rect(const mlay_t *L) {
    if (!L->quote || (!L->stk && (L->nbig ? false : L->m->kind == VM_K_IMAGE)) || L->video_media) return RECT(0, 0, 0, 0);
    return RECT(L->bx + 10, L->mt + 6 + L->quote_y, L->bw - 20, 42);
}
/* 群聊里对方消息的发送者入口（行内相对坐标）：头像（34 见方，气泡左下）与名字（贴纸 / 大表情为名字胶囊）；没有时宽度为 0 */
cui_rect sender_avatar_rect(const mlay_t *L) {
    if (!L->show_avatar || !L->m->sender_id) return RECT(0, 0, 0, 0);
    return RECT(0, L->mt + L->bh - 34, 34, 34);
}
cui_rect sender_name_rect(cui_ctx *ui, const mlay_t *L) {
    if (!L->show_name || !L->m->sender_id || !L->m->sender) return RECT(0, 0, 0, 0);
    float w = text_w(ui, F_SEMI, L->stk || L->nbig ? 12 : 13, L->m->sender, -1);
    if (L->stk || L->nbig) return RECT(L->bx, L->mt, w + 16, 20);
    return RECT(L->bx + 10, L->mt + 6 + L->name_y, MIN(w, MAX(L->bw - 20, 0)), 18);
}
bool reply_btn_shown(const mlay_t *L) { return L->can_quote && !L->sel_mode && L->hovered; }
cui_rect reply_btn_rect(const mlay_t *L) {
    float off = react_add_shown(L) ? 34 : 0;   /* 两个按钮并排：回应在内侧、回复在外侧（设计稿 .dk-qa） */
    float x = L->m->me ? L->bx - 6 - 28 - off : L->bx + L->bw + 6 + off;
    return RECT(x, L->mt + L->bh - 30, 28, 28);
}
static void paint_reply_btn(cui_ctx *ui, const mlay_t *L, cui_rect r) {
    if (!reply_btn_shown(L)) return;
    cui_rect a = reply_btn_rect(L);
    bool hov = in_rect(L->mouse, a);
    a.x += r.x;
    a.y += r.y;
    cui_draw_shadow(ui, a, CUI_CORNERS(14), 6, 0, V2(0, 1), P.shadow);
    cui_draw_circle(ui, V2(a.x + 14, a.y + 14), 14, hov ? P.bg_hover : P.bg);
    icon_c(ui, "reply", a, 18, hov ? P.accent : P.icon);
}

/* 与 paint_msg 的“普通文本”分支一致：气泡内边距 10、上边距 6 */
int msg_mention_at(cui_ctx *ui, const mlay_t *L, float x, float y) {
    if (!L || L->nat <= 0 || !L->mtext || L->text.n == 0 || x < -2 || y < 0 || x > L->text.w + 2 || y >= L->text.h) return -1;
    int pos = sel_hit(ui, &L->text, L->mtext, x, y);
    for (int k = 0; k < L->nat; k++)
        if (pos >= L->at[k].a && pos < L->at[k].b) return k;
    return -1;
}

bool msg_text_origin(const mlay_t *L, cui_vec2 *origin) {
    const vm_msg *m = L->m;
    switch (m->kind) {
    case VM_K_DATE: case VM_K_SYSTEM: case VM_K_UNREAD: case VM_K_IMAGE:
    case VM_K_RECALLED: case VM_K_VOICE: case VM_K_FILE: case VM_K_POLL: case VM_K_DELETED:
        return false;
    default: break;
    }
    if (L->nbig || !m->text || !m->id || L->text.n == 0) return false;
    *origin = V2(L->bx + 10, L->mt + 6 + L->text_y);
    return true;
}

/* 多选：选中的行整行浅色底，行左侧（列表左内边距里）勾选圈 */
#define SEL_INDENT 34.0f
static void paint_select(cui_ctx *ui, cui_rect r, const mlay_t *L) {
    /* 画布按行裁剪：高亮与勾选圈都画在行内（勾选圈占左侧 SEL_INDENT，对方的气泡相应右移，见 paint_msg） */
    if (L->selected) cui_draw_rect(ui, r, CUI_CORNERS(0), cui_alpha(P.accent, 0.12f));
    cui_vec2 c = V2(r.x + 12, r.y + L->mt + L->bh * 0.5f);
    if (L->selected) {
        cui_draw_circle(ui, c, 9, P.accent);
        icon_c(ui, "check", RECT(c.x - 8, c.y - 8, 16, 16), 14, CUI_RGB(0xffffff));
    } else {
        cui_draw_circle(ui, c, 9, P.text3);
        cui_draw_circle(ui, c, 7.5f, P.bg);
    }
}

/* 转发来源与引用块的绘制（普通气泡、贴纸、大表情共用）：cx / cy 为内容区左上角，cwid 为内容宽 */
static void paint_fwd_quote(cui_ctx *ui, const mlay_t *L, float cx, float cy, float cwid) {
    const vm_msg *m = L->m;
    bool me = m->me;
    if (L->fwd) {
        cui_color fc = me ? P.bubble_out_meta : P.accent;
        icon_at(ui, "forward", cx, cy + L->fwd_y + 2, 14, fc);
        draw_line_ell(ui, F_SEMI, 13, cx + 18, cy + L->fwd_y, 18, fc, L->fwd_label, cwid - 18);
    }
    if (L->quote) {
        cui_rect q = RECT(cx, cy + L->quote_y, cwid, 42);
        cui_rect ql = quote_rect(L);
        bool qhov = L->quote_link && L->hovered && !L->sel_mode && in_rect(L->mouse, ql);   /* 可点：悬停加深 */
        cui_color qbg = me ? cui_alpha(P.bubble_out_meta, qhov ? 0.24f : 0.14f) : qhov ? cui_mix(P.accent_soft, P.accent, 0.12f) : P.accent_soft;
        cui_draw_rect(ui, q, (cui_corners){ 4, 6, 6, 4 }, qbg);
        cui_draw_rect(ui, RECT(q.x, q.y, 3, q.h), (cui_corners){ 4, 0, 0, 4 }, me ? P.bubble_out_meta : P.accent);
        const char *qn = quote_name(m, L->c);
        draw_str(ui, F_SEMI, 13, q.x + 11, q.y + 3, 18, me ? P.bubble_out_meta : P.accent, qn, -1);
        para_t qp = L->quote_txt;
        if (qp.w > q.w - 19) {
            draw_line_ell(ui, F_REG, 13, q.x + 11, q.y + 21, 18, P.text2, qp.runs ? qp.runs[0].s : "", q.w - 19);
        } else para_draw(ui, &qp, q.x + 11, q.y + 21, P.text2, P.text2, false);
    }
}

/* 贴纸 / 大表情上方的转发、引用小气泡 */
static void paint_free_extras(cui_ctx *ui, const mlay_t *L, cui_rect b, float oy) {
    if (L->hdr_h <= 0) return;
    bool me = L->m->me;
    cui_rect hb = RECT(b.x, oy + L->hdr_top, b.w, L->hdr_h);
    draw_bubble_bg(ui, hb, me, false, me ? P.bubble_out : P.bubble_in, false);
    paint_fwd_quote(ui, L, hb.x + 10, oy + 6, hb.w - 20);
}

void paint_msg(cui_ctx *ui, cui_rect r, void *user) {
    mlay_t *L = user;
    const vm_msg *m = L->m;
    if (L->sel_mode && L->selectable) paint_select(ui, r, L);
    if (g_ui.hl_id[0] && m->id && g_ui.now < g_ui.hl_until && strcmp(m->id, g_ui.hl_id) == 0) {   /* 刚跳到的消息（@、引用、置顶、搜索等）：整行淡色底渐隐 */
        float k = (float)((g_ui.hl_until - g_ui.now) / 1.6);
        cui_draw_rect(ui, r, CUI_CORNERS(0), cui_alpha(P.accent, 0.24f * (k > 1 ? 1 : k)));
    }
    if (L->sel_mode && !m->me && m->kind != VM_K_DATE && m->kind != VM_K_SYSTEM && m->kind != VM_K_UNREAD) {
        r.x += SEL_INDENT;   /* 多选时对方的消息给勾选圈让位 */
        r.w -= SEL_INDENT;
    }
    if (m->kind == VM_K_DATE || m->kind == VM_K_SYSTEM) {
        paint_pill(ui, r, r.y + L->mt, m->text, m->danger ? cui_alpha(P.danger, 0.78f) : P.system_pill, 13, F_MED);
        return;
    }
    if (m->kind == VM_K_UNREAD) {
        cui_rect br = RECT(r.x - 20, r.y + L->mt, r.w + 40, 26);
        cui_draw_rect(ui, br, CUI_CORNERS(0), cui_alpha(P.bg, 0.72f));
        const char *t = TR(v4ChatUnreadDivider);
        float w = text_w(ui, F_REG, 13, t, -1);
        draw_str(ui, F_REG, 13, br.x + (br.w - w) * 0.5f, br.y, 26, P.text2, t, -1);
        return;
    }
    float ox = r.x, oy = r.y + L->mt;
    cui_rect b = RECT(ox + L->bx, oy, L->bw, L->bh);
    bool me = m->me;
    cui_color fill = me ? P.bubble_out : P.bubble_in;
    cui_color tcol = me ? P.out_text : P.text;
    cui_color meta_col = me ? P.bubble_out_meta : P.bubble_in_meta;
    cui_color tr_col = me ? cui_alpha(P.out_text, 0.72f) : P.text2;

    if (L->show_avatar) draw_avatar_src(ui, ox, oy + L->bh - 34, 34, m->sender, m->sender_av, false, false, P.bg, &m->sender_avs);

    if (L->stk) {   /* 贴纸（022 T034）：150 见方按比例放下；动画只显示静态帧（T096） */
        float y = oy;
        if (L->show_name) {
            float w = text_w(ui, F_SEMI, 12, m->sender, -1) + 16;
            cui_draw_rect(ui, RECT(b.x, y, w, 20), CUI_CORNERS(10), P.system_pill);
            draw_str(ui, F_SEMI, 12, b.x + 8, y, 20, CUI_RGB(0xffffff), m->sender, -1);
            y += 24;
        }
        paint_free_extras(ui, L, b, oy);
        if (L->hdr_h > 0) y = oy + L->hdr_top + L->hdr_h + 4;
        float sx = me ? b.x + b.w - L->big_size : b.x;
        cui_rect box = RECT(sx, y, L->big_size, L->big_size);
        if (L->img_tex && L->img_w > 0 && L->img_h > 0) {
            float s = MIN(box.w / (float)L->img_w, box.h / (float)L->img_h);
            float w = L->img_w * s, h = L->img_h * s;
            cui_draw_image(ui, L->img_tex, RECT(me ? box.x + box.w - w : box.x, box.y + box.h - h, w, h), RECT(0, 0, 1, 1), CUI_CORNERS(0),
                           CUI_RGB(0xffffff));
        } else {
            cui_draw_rect(ui, box, CUI_CORNERS(18), cui_mix(P.bubble_in, P.text3, 0.12f));
            icon_c(ui, "sticker", box, 40, P.text3);
        }
        y += L->big_size + 2;
        float mw = L->meta_w;
        float mx = me ? b.x + b.w - mw : b.x;
        cui_draw_rect(ui, RECT(mx, y, mw, 18), CUI_CORNERS(9), P.system_pill);
        draw_str(ui, F_REG, 11.5f, mx + 8, y + 1, 16, CUI_RGB(0xffffff), L->meta, -1);
        if (meta_has_tick(m)) draw_status_tick(ui, mx + mw - 8 - 16, y + 1, m->status, CUI_RGB(0xffffff));
        paint_reacts(ui, L, r);
        paint_react_add(ui, L, r);
        paint_reply_btn(ui, L, r);
        paint_retry(ui, L, r);
        return;
    }

    if (L->nbig) {   /* 大号表情 + 时间胶囊 */
        float y = oy;
        if (L->show_name) {
            float w = text_w(ui, F_SEMI, 12, m->sender, -1) + 16;
            cui_draw_rect(ui, RECT(b.x, y, w, 20), CUI_CORNERS(10), P.system_pill);
            draw_str(ui, F_SEMI, 12, b.x + 8, y, 20, CUI_RGB(0xffffff), m->sender, -1);
            y += 24;
        }
        paint_free_extras(ui, L, b, oy);
        if (L->hdr_h > 0) y = oy + L->hdr_top + L->hdr_h + 4;
        float x = me ? b.x + b.w - (L->nbig * L->big_size + (L->nbig - 1) * 2) : b.x;
        for (int k = 0; k < L->nbig; k++) {
            char tmp[32];
            snprintf(tmp, sizeof tmp, "%.*s", L->big_len[k], L->big[k]);
            cui_rect er = RECT(x + k * (L->big_size + 2), y, L->big_size, L->big_size);
            if (emoji_anim_draw(ui, tmp, er, CUI_RGB(0xffffff))) continue;   /* 动画帧（022 T096）；不可用时画静态图 */
            cui_texture t = big_emoji_tex(ui, tmp);
            if (t) cui_draw_image(ui, t, er, RECT(0, 0, 1, 1), CUI_CORNERS(0), CUI_RGB(0xffffff));
        }
        y += L->big_size + 2;
        float mw = L->meta_w;
        float mx = me ? b.x + b.w - mw : b.x;
        cui_draw_rect(ui, RECT(mx, y, mw, 18), CUI_CORNERS(9), P.system_pill);
        draw_str(ui, F_REG, 11.5f, mx + 8, y + 1, 16, CUI_RGB(0xffffff), L->meta, -1);
        if (meta_has_tick(m)) draw_status_tick(ui, mx + mw - 8 - 16, y + 1, m->status, CUI_RGB(0xffffff));
        paint_reacts(ui, L, r);
        paint_react_add(ui, L, r);
        paint_reply_btn(ui, L, r);
        paint_retry(ui, L, r);
        return;
    }

    draw_bubble_bg(ui, b, me, L->tail, fill, m->kind == VM_K_IMAGE || L->video_media);
    float cx = b.x + 10, cy = b.y + 6, cwid = b.w - 20;

    if (m->kind == VM_K_IMAGE || L->video_media) {
        if (L->fwd) {   /* 转发来源头：与普通气泡同款（图标 + “转发自 某人”） */
            cui_color fc = me ? P.bubble_out_meta : P.accent;
            icon_at(ui, "forward", cx, b.y + 8, 14, fc);
            draw_line_ell(ui, F_SEMI, 13, cx + 18, b.y + 6, 18, fc, L->fwd_label, cwid - 18);
        }
        paint_image_att(ui, L, RECT(b.x, b.y + L->media_top, b.w, b.h));
        cy = b.y + L->text_y;
        para_draw(ui, &L->text, cx, cy, tcol, tcol, false);
        float my = L->meta_newline ? cy + L->text.h + 5 - 2 : cy + L->text.h - TEXT_LH + 5 - 2;
        draw_meta(ui, cx + cwid, my, L, meta_col);
        if (m->tr) draw_tr(ui, L, cx, b.y + L->tr_y, cwid, tr_col);
        paint_reacts(ui, L, r);
        paint_react_add(ui, L, r);
        paint_reply_btn(ui, L, r);
        paint_retry(ui, L, r);
        return;
    }

    if (L->show_name) {
        draw_str(ui, F_SEMI, 13, cx, cy + L->name_y, 18, name_color(m->sender_av), m->sender, -1);
        if (m->admin) {
            const char *adm = TR(groupRoleAdmin);
            float w = text_w(ui, F_REG, 11, adm, -1);
            draw_str(ui, F_REG, 11, cx + cwid - w, cy + L->name_y, 18, P.text3, adm, -1);
        }
    }
    paint_fwd_quote(ui, L, cx, cy, cwid);
    if (m->kind == VM_K_RECALLED) {
        icon_at(ui, "recall", cx, cy + L->recall_y + 1, 14, P.danger);
        draw_str(ui, F_SEMI, 11.5f, cx + 17, cy + L->recall_y, 16, P.danger, msg_retained_tag(m), -1);
        para_t tp = para_layout(ui, m->text, F_REG, MSG_FS, TEXT_LH, cwid, 0);
        (void)tp;
        para_draw(ui, &L->text, cx, cy + L->text_y, P.text2, P.text2, false);
        float my = L->meta_newline ? cy + L->text_y + L->text.h + 5 - 2 : cy + L->text_y + L->text.h - TEXT_LH + 5 - 2;
        draw_meta(ui, cx + cwid, my, L, meta_col);
        return;
    }
    if (m->kind == VM_K_DELETED) {
        float ty = cy + L->text_y;
        icon_at(ui, m->del_kind == CC_MSG_DEL_PURGED ? "trash" : "recall", cx, ty + 3, 14, P.text3);
        para_draw(ui, &L->text, cx + 18, ty, P.text2, P.text2, false);
        float my = L->meta_newline ? ty + L->text.h + 5 - 2 : ty + L->text.h - TEXT_LH + 5 - 2;
        draw_meta(ui, cx + cwid, my, L, meta_col);
        return;
    }
    if (m->kind == VM_K_VOICE) {   /* 022 T095：播放 / 暂停、波形进度（按附件 key 的固定柱高）、时长 */
        float y = cy + L->text_y;
        cui_color vc = me ? P.bubble_out_meta : P.accent;
        cui_rect vb = voice_btn_rect(L);
        bool vhov = L->hovered && !L->sel_mode && in_rect(L->mouse, vb);
        cui_draw_circle(ui, V2(cx + 22, y + 22), 22, vhov ? cui_mix(vc, CUI_RGB(0x000000), 0.1f) : vc);
        if (L->voice_st == VOICE_LOADING) {   /* 下载中：不定进度的圈 */
            float a = (float)fmod(cui_time(ui) * 6.0, 6.2831853);
            cui_draw_arc(ui, V2(cx + 22, y + 22), 11, a, a + 4.2f, 2.5f, CUI_RGB(0xffffff));
        } else icon_at(ui, L->voice_st == VOICE_PLAYING ? "pause" : "play", cx + 11, y + 11, 22, CUI_RGB(0xffffff));
        int played = (int)(L->voice_frac * VOICE_BARS + 0.5f);
        for (int k = 0; k < VOICE_BARS; k++) {
            float h = L->voice_bars[k] > 0 ? L->voice_bars[k] : 4;
            cui_draw_rect(ui, RECT(cx + 54 + k * VOICE_BAR_PITCH, y + 17 - h / 2, 2.5f, h), CUI_CORNERS(1.25f),
                          k < played ? vc : cui_alpha(vc, 0.35f));
        }
        draw_str(ui, F_REG, 12, cx + 54, y + 28, 16, me ? P.bubble_out_meta : P.text2, L->voice_label[0] ? L->voice_label : m->duration, -1);
        if (L->voice_asr_on && L->voice_asr_r.w > 0) {
            cui_rect ar = voice_asr_rect(L);
            bool ahov = L->hovered && !L->sel_mode && in_rect(L->mouse, ar);
            cui_rect pill = RECT(cx + L->voice_asr_r.x, cy + L->voice_asr_r.y, L->voice_asr_r.w, L->voice_asr_r.h);
            cui_draw_rect(ui, pill, CUI_CORNERS(9), cui_alpha(vc, ahov ? 0.22f : 0.12f));
            draw_str(ui, F_MED, 11, pill.x + 7, pill.y + 1, 16, vc, L->voice_asr_btn, -1);
        }
        draw_meta(ui, cx + cwid, y + 28, L, meta_col);
        if (L->voice_asr_exp && L->voice_asr_st != BRIDGE_ASR_IDLE) {
            float ty = cy + L->voice_tr_y;
            cui_draw_rect(ui, RECT(cx, ty - 6, cwid, 1), CUI_CORNERS(0), cui_alpha(meta_col, 0.25f));
            if (L->voice_asr_st == BRIDGE_ASR_DONE) {
                para_draw(ui, &L->voice_tr, cx, ty, tcol, tcol, false);
                if (L->voice_copy_r.w > 0) {
                    cui_rect cr = voice_copy_rect(L);
                    bool chov = L->hovered && !L->sel_mode && in_rect(L->mouse, cr);
                    draw_str(ui, F_MED, 11.5f, cx + L->voice_copy_r.x + 4, cy + L->voice_copy_r.y, 16,
                             chov ? cui_mix(vc, CUI_RGB(0x000000), 0.15f) : vc, TR(v4VoiceTranscriptCopy), -1);
                }
            } else if (L->voice_asr_st == BRIDGE_ASR_ERROR) {
                float max_ew = MAX(40.0f, cwid - L->voice_copy_r.w - 8);
                draw_line_ell(ui, F_REG, 12, cx, ty, 16, P.danger, L->voice_asr_status, max_ew);
                if (L->voice_copy_r.w > 0) {
                    draw_str(ui, F_MED, 11.5f, cx + L->voice_copy_r.x + 4, cy + L->voice_copy_r.y, 16, vc, TR(meRetry), -1);
                }
            } else {
                draw_line_ell(ui, F_REG, 12, cx, ty, 16, me ? P.bubble_out_meta : P.text2, L->voice_asr_status, cwid);
                if (L->voice_asr_st == BRIDGE_ASR_DOWNLOADING_RUNTIME || L->voice_asr_st == BRIDGE_ASR_DOWNLOADING_PACK) {
                    paint_progress(ui, RECT(cx, ty + 20, cwid, 3), L->voice_asr_prog, me);
                }
            }
        }
        paint_reacts(ui, L, r);
        paint_react_add(ui, L, r);
    paint_reply_btn(ui, L, r);
        return;
    }
    if (m->kind == VM_K_FILE) {
        float y = cy + L->text_y;
        /* 图标圆：没下载为“下载”，上传 / 下载中为取消（外圈进度），已保存为“在文件夹中显示”（022 T032） */
        bool busy = L->att_state == ATT_UPLOADING || L->att_state == ATT_DOWNLOADING;
        cui_rect ab = att_btn_rect(L);
        bool hov = L->hovered && ab.w > 0 && in_rect(L->mouse, ab);
        cui_color ic = me ? CUI_RGB(0x4fae4e) : P.accent;
        if (hov) ic = cui_mix(ic, CUI_RGB(0x000000), 0.12f);
        cui_draw_circle(ui, V2(cx + 22, y + 22), 22, ic);
        const char *glyph = busy ? "close" : L->att_state == ATT_SAVED ? "folder" : (m->me && m->att_local) || !m->att_key || !m->att_key[0]
                          ? (m->att_video ? "video" : "file") : "download";
        icon_at(ui, glyph, cx + 10, y + 10, 24, CUI_RGB(0xffffff));
        draw_line_ell(ui, F_SEMI, 15, cx + 56, y + 2, 20, tcol, m->fname ? m->fname : "", cwid - 56);
        draw_line_ell(ui, F_REG, 13, cx + 56, y + 23, 17, me ? P.bubble_out_meta : P.text2, L->att_sub[0] ? L->att_sub : m->fsize, cwid - 56);
        if (busy) paint_progress(ui, RECT(cx + 56, y + 41, MAX(20.0f, cwid - 56 - 60), 3), L->att_frac, me);
        draw_meta(ui, cx + cwid, y + 44, L, meta_col);
        paint_reacts(ui, L, r);
        paint_react_add(ui, L, r);
        paint_reply_btn(ui, L, r);
        paint_retry(ui, L, r);
        return;
    }
    if (m->kind == VM_K_POLL) {
        float y = cy + L->text_y;
        para_draw(ui, &L->text, cx, y, tcol, tcol, false);
        y += L->text.h;
        cui_color sub = me ? P.bubble_out_meta : P.text2;
        const vm_poll *pl = L->poll;
        if (!pl) {   /* 没有 poll_id 的演示投票（夹具） */
            draw_str(ui, F_REG, 12, cx, y, 18, sub, TR(pollModeSingle), -1);
            y += 18 + 6;
            for (int k = 0; k < 4 && m->poll_opts[k]; k++) {
                cui_vec2 cc = V2(cx + 9, y + 13);
                cui_draw_circle(ui, cc, 8, me ? P.bubble_out_meta : P.accent);
                cui_draw_circle(ui, cc, 6.5f, fill);
                draw_str(ui, F_REG, 15, cx + 26, y, 26, tcol, m->poll_opts[k], -1);
                y += 26;
            }
            y += 6;
            char v[32];
            TRF(v, pollVotesCount, UI_ARG_INT("count", m->poll_votes));
            float vw = text_w(ui, F_REG, 13, v, -1);
            draw_str(ui, F_REG, 13, cx + (cwid - vw) * 0.5f, y, 18, sub, v, -1);
            draw_meta(ui, cx + cwid, y + 3, L, meta_col);
        } else {
            char head[160];
            if (pl->state == VM_LOAD_READY)
                snprintf(head, sizeof head, "%s%s%s", pl->multiple ? TR(pollModeMultiple) : TR(pollModeSingle), pl->closed ? " · " : "", pl->closed ? TR(pollClosed) : "");
            else head[0] = 0;
            draw_str(ui, F_REG, 12, cx, y, 18, sub, head, -1);
            y += 18 + 6;
            cui_color bar_bg = me ? cui_alpha(P.bubble_out_meta, 0.28f) : cui_alpha(P.text3, 0.22f);
            cui_color bar_fg = me ? P.bubble_out_meta : P.accent;
            if (pl->state == VM_LOAD_READY) {
                for (int k = 0; k < pl->nopt; k++) {
                    const vm_poll_opt *o = &pl->opts[k];
                    float oy2 = y + (float)k * POLL_OPT_H;
                    bool hov = L->hovered && !L->sel_mode && !pl->closed && in_rect(L->mouse, poll_opt_rect(L, k));
                    if (hov) cui_draw_rect(ui, RECT(cx - 4, oy2, cwid + 8, POLL_OPT_H - 2), CUI_CORNERS(8), cui_alpha(bar_fg, 0.10f));
                    cui_vec2 cc = V2(cx + 9, oy2 + 12);
                    if (pl->multiple) {
                        cui_draw_rect(ui, RECT(cx + 1, oy2 + 4, 16, 16), CUI_CORNERS(4), o->mine ? bar_fg : bar_bg);
                        if (o->mine) icon_c(ui, "check", RECT(cx + 1, oy2 + 4, 16, 16), 12, me ? P.bubble_out : CUI_RGB(0xffffff));
                    } else {
                        cui_draw_circle(ui, cc, 8, o->mine ? bar_fg : bar_bg);
                        cui_draw_circle(ui, cc, 6.5f, fill);
                        if (o->mine) cui_draw_circle(ui, cc, 4, bar_fg);
                    }
                    char cnt[24];
                    snprintf(cnt, sizeof cnt, "%d", o->votes);
                    float cw2 = text_w(ui, F_REG, 13, cnt, -1);
                    draw_line_ell(ui, F_REG, 15, cx + 26, oy2 + 1, 22, tcol, o->label, cwid - 26 - cw2 - 10);
                    draw_str(ui, F_REG, 13, cx + cwid - cw2, oy2 + 3, 18, sub, cnt, -1);
                    cui_draw_rect(ui, RECT(cx + 26, oy2 + 27, cwid - 26, 4), CUI_CORNERS(2), bar_bg);
                    if (pl->total > 0 && o->votes > 0)
                        cui_draw_rect(ui, RECT(cx + 26, oy2 + 27, MAX(4.0f, (cwid - 26) * (float)o->votes / (float)pl->total), 4), CUI_CORNERS(2), bar_fg);
                }
                y += (float)pl->nopt * POLL_OPT_H;
            } else if (pl->state == VM_LOAD_FAILED) {
                draw_line_ell(ui, F_REG, 14, cx, y + 4, 20, P.danger, TR(pollLoadFailed), cwid - 60);
                const char *rt = TR(pollRetry);
                float rw = text_w(ui, F_SEMI, 14, rt, -1);
                draw_str(ui, F_SEMI, 14, cx + cwid - rw, y + 4, 20, me ? tcol : P.accent, rt, -1);
                y += 30;
            } else {
                draw_str(ui, F_REG, 14, cx, y + 4, 20, sub, "…", -1);
                y += 30;
            }
            y += 6;
            char v[48] = "";
            if (pl->state == VM_LOAD_READY) TRF(v, pollVotesCount, UI_ARG_INT("count", pl->total));
            float vw = text_w(ui, F_REG, 13, v, -1);
            draw_str(ui, F_REG, 13, cx + (cwid - vw) * 0.5f, y, 18, sub, v, -1);
            draw_meta(ui, cx + cwid, y + 3, L, meta_col);
        }
        paint_reacts(ui, L, r);
        paint_react_add(ui, L, r);
        paint_reply_btn(ui, L, r);
        return;
    }

    /* 普通文本 */
    float ty = cy + L->text_y;
    cui_color ent = me ? tcol : P.link;
    int sa, sb;
    if (sel_range(m->id, &sa, &sb)) sel_paint(ui, &L->text, L->mtext ? L->mtext : m->text, cx, ty, sa, sb, cui_alpha(P.accent, 0.26f));   /* T091 选中的文字 */
    bool link_hot = false;   /* 鼠标在链接上：加下划线 */
    if (L->hovered && !L->sel_mode && L->mtext) {
        char u[2100];
        link_hot = 0 != text_link_at(&L->text, L->mouse.x - (L->bx + 10), L->mouse.y - (L->mt + 6 + L->text_y), u, sizeof u);
    }
    for (int k = 0; k < L->nhl; k++)   /* 搜索词与 @所有人 高亮（底色；自己的绿色气泡用暖黄，对方的用主色 / 危险色） */
        sel_paint(ui, &L->text, L->mtext, cx, ty, L->hl[k].a, L->hl[k].b,
                  L->hl[k].kind == 1 ? (me ? cui_alpha(CUI_RGB(0xFFD54F), 0.6f) : cui_alpha(P.danger, 0.2f))
                  : L->hl[k].kind == 2 ? (me ? cui_alpha(CUI_RGB(0xFFD54F), 0.6f) : cui_alpha(P.accent, 0.25f))   /* @ 到我 */
                                     : (me ? cui_alpha(CUI_RGB(0xFFD54F), 0.6f) : cui_alpha(CUI_RGB(0xFFC107), 0.45f)));
    if (L->nat > 0) {   /* 024：能对应到成员的 @名字：淡底色，悬停加深（点击弹成员菜单） */
        int hot = L->hovered && !L->sel_mode ? msg_mention_at(ui, L, L->mouse.x - (L->bx + 10), L->mouse.y - (L->mt + 6 + L->text_y)) : -1;
        for (int k = 0; k < L->nat; k++)
            sel_paint(ui, &L->text, L->mtext, cx, ty, L->at[k].a, L->at[k].b,
                      me ? cui_alpha(CUI_RGB(0xffffff), k == hot ? 0.32f : 0.16f) : cui_alpha(P.accent, k == hot ? 0.24f : 0.11f));
    }
    para_draw(ui, &L->text, cx, ty, tcol, ent, me || link_hot);
    if (L->lp) {   /* 链接预览卡片：竖线 + 站点 + 标题 + 描述 */
        cui_rect cr = RECT(cx, cy + L->lp_y, cwid, LP_H + L->lp_ih);
        bool lhov = L->hovered && !L->sel_mode && in_rect(L->mouse, link_card_rect(L));
        cui_draw_rect(ui, cr, (cui_corners){ 4, 8, 8, 4 }, me ? cui_alpha(P.bubble_out_meta, lhov ? 0.24f : 0.14f) : lhov ? cui_mix(P.accent_soft, P.accent, 0.12f) : P.accent_soft);
        cui_draw_rect(ui, RECT(cr.x, cr.y, 3, cr.h), (cui_corners){ 4, 0, 0, 4 }, me ? P.bubble_out_meta : P.accent);
        float lw = cr.w - 22;
        if (L->lp_ih > 0) {   /* 封面：cover 裁切铺满卡片顶部，加载中显示占位色 */
            cui_rect ir = RECT(cr.x + 3, cr.y, cr.w - 3, L->lp_ih);
            if (L->lp_tex && L->lp_tw > 0 && L->lp_th > 0) {
                float as = (float)L->lp_tw / L->lp_th, ad = ir.w / ir.h;
                cui_rect uv = as > ad ? RECT((1 - ad / as) * 0.5f, 0, ad / as, 1) : RECT(0, (1 - as / ad) * 0.5f, 1, as / ad);
                cui_draw_image(ui, L->lp_tex, ir, uv, (cui_corners){ 0, 8, 0, 0 }, CUI_RGB(0xffffff));
            } else cui_draw_rect(ui, ir, (cui_corners){ 0, 8, 0, 0 }, cui_alpha(P.text3, 0.18f));
            cr.y += L->lp_ih;
        }
        if (L->m->lp_site[0]) draw_line_ell(ui, F_SEMI, 12, cr.x + 12, cr.y + 4, 16, me ? P.bubble_out_meta : P.accent, L->m->lp_site, lw);
        if (L->m->lp_title[0]) draw_line_ell(ui, F_SEMI, 14, cr.x + 12, cr.y + 20, 20, tcol, L->m->lp_title, lw);
        if (L->m->lp_desc[0]) draw_line_ell(ui, F_REG, 13, cr.x + 12, cr.y + 40, 18, me ? P.bubble_out_meta : P.text2, L->m->lp_desc, lw);
    }
    float my = L->meta_newline ? ty + L->text.h + 5 - 2 : ty + L->text.h - TEXT_LH + 5 - 2;
    draw_meta(ui, cx + cwid, my, L, meta_col);
    if (m->tr) draw_tr(ui, L, cx, b.y + 6 + L->tr_y, cwid, tr_col);
    paint_reacts(ui, L, r);
    paint_react_add(ui, L, r);
    paint_reply_btn(ui, L, r);
    paint_retry(ui, L, r);
}
