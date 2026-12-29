/* 会话页：表情面板（022 T034 静态部分，设计稿 ui-v4/desktop .dk-ep）。
 *
 * 输入栏表情按钮打开，贴着按钮、右对齐、在输入栏上方弹出（宽 372，--r-lg，--bg-elevated，--shadow-pop）；点外部或 Esc 关闭。
 * 页签“表情 / 贴纸”（30 高胶囊，选中 accent-soft / accent）；内容区 330 高可滚动。设计稿没有搜索，不做。
 * - 表情：最近使用（按账号存，见 bridge_recent_emoji）+ 设计稿三类（笑脸 / 人物 / 符号），8 列、格高 42、表情 30，
 *   只用仓库自绘素材（assets/emoji，big_emoji_tex）；没有预渲染图的不进面板。点击插到输入框光标处（替换选区），
 *   随后焦点回到输入框、草稿照常写回，记入最近使用（最多 16 个，新的在前）。
 * - 贴纸（022 T034）：“最近使用”（本账号最近发过的 + 当前会话里本人发过的，按 item 去重）接着是我的每个贴纸包（核心
 *   cc_sticker_packs_*，图走 CC_IMAGE_STICKER：owner = 包 id，version = image_object_key），4 列、格高 84、图 76，只构建 /
 *   请求可见的格子；点击直接发送（bridge_send_sticker：我已添加的包里的贴纸走 cc_send_sticker、任意会话都能发，其余最近使用的
 *   贴纸仍只能发回原会话）。底部包栏（最近使用 + 各包图标，点击滚到该包；滚轮横向滚动）与“＋”（打开贴纸包管理，见
 *   chat_stickers.c）。动画贴纸只显示静态帧（T096）。
 * 换会话、换账号、会话被删除时关闭。 */
#include <math.h>

#include "chat_internal.h"
#include "theme/v4_emoji.h"
#include "ui/emoji_anim.h"
#include "ui/imgcache.h"
#include "ui/ui_style.h"

#define EP_W 372.0f
#define EP_HEAD 46.0f
#define EP_BODY 330.0f
#define EP_FOOT 46.0f
#define EP_VIS 64          /* 一屏最多同时可见的贴纸格 */
#define EP_STRIP 14        /* 包栏同时可见的图标 */
#define EP_TITLES 10
#define EP_STRIP_ICON 32.0f
#define EP_STRIP_PITCH 38.0f
#define EP_COLS 8
#define EP_CELL_H 42.0f
#define EP_EMOJI 30.0f
#define EP_TITLE_H 30.0f
#define EP_SCOLS 4
#define EP_SCELL_H 84.0f
#define EP_SART 76.0f
#define EP_SECTIONS (1 + V4_EMOJI_CAT_COUNT)
#define EP_ITEMS (BRIDGE_RECENT_EMOJI_MAX + V4_EMOJI_COUNT)

cui_rect cp_emoji_anchor;   /* 输入栏表情按钮（chat.c 每帧写） */

static struct {
    bool open;
    int tab;   /* 0 表情 1 贴纸 */
    char room[257], self[257];
    float scroll[2];
    cui_rect panel, tabs[2], body;
    /* 本帧的格子（无头场景按它点） */
    struct { cui_rect r; char utf8[32]; } cells[EP_ITEMS];
    int ncell;
    int ncell_recent;
    cui_rect scells[EP_VIS];
    char sitem[EP_VIS][64], spack[EP_VIS][64];
    bool soff[EP_VIS];
    int nscell;
    float strip;            /* 包栏横向滚动偏移 */
    int jump;               /* 要滚到的分区（-1 没有）：0 最近使用（有时）、其后是各包 */
    cui_rect add_btn, retry, strip_r[EP_STRIP];
    int nstrip;
    bool packs_asked;
} E;

void cp_emoji_close(void) { memset(&E, 0, sizeof E); }
bool cp_emoji_open(void) { return E.open; }

void cp_emoji_toggle(void) {
    if (E.open) { cp_emoji_close(); return; }
    const char *room = bridge_current_room(g_ui.b), *self = bridge_self_id(g_ui.b);
    if (!room) return;
    memset(&E, 0, sizeof E);
    E.open = true;
    E.jump = -1;
    snprintf(E.room, sizeof E.room, "%s", room);
    snprintf(E.self, sizeof E.self, "%s", self ? self : "");
}

/* ---- 内容 ---- */
typedef struct { const char *title; int first, n; } ep_section;

typedef struct {
    bool hidden;
    cui_vec2 mouse;
    bool hovered;
    cui_id wheel;
    cui_rect panel, tabs[2], body;
    int tab;
    float scroll;
    /* 表情 */
    ep_section sec[EP_SECTIONS];
    int nsec;
    const char *emoji[EP_ITEMS];
    cui_rect cell[EP_ITEMS];
    cui_rect title_r[EP_SECTIONS];
    int ncell;
    /* 贴纸：本帧可见的格子、分区标题与包栏 */
    int nvis;
    cui_rect vcell[EP_VIS];
    cui_texture vtex[EP_VIS];
    int vw[EP_VIS], vh[EP_VIS];
    bool vbusy[EP_VIS], voff[EP_VIS];
    int ntitle;
    cui_rect trect[EP_TITLES];
    const char *ttext[EP_TITLES];
    bool can_send;
    int empty;                   /* 0 有内容 1 空 2 加载中 3 加载失败 */
    cui_rect retry;
    cui_rect add_btn;
    int nstrip;
    cui_rect strip_r[EP_STRIP];
    cui_texture strip_tex[EP_STRIP];
    int strip_w[EP_STRIP], strip_h[EP_STRIP];
    bool strip_cur[EP_STRIP], strip_recent[EP_STRIP];
    int strip_sec[EP_STRIP];
    cui_rect strip_clip;
    cui_id wheel2;
} ep_paint;

static void paint_panel(cui_ctx *ui, cui_rect r, void *user) {
    (void)r;
    const ep_paint *d = *(ep_paint *const *)user;
    if (d->hidden) return;
    cui_rect p = d->panel;
    ui_pop_card(ui, p, V4_R_LG, ui_c(ui_tk()->bg_elevated));
    /* 页签 */
    const char *tl[2] = { TR(convEmoji), TR(v4StickerTab) };
    for (int i = 0; i < 2; i++) {
        cui_rect t = d->tabs[i];
        bool on = d->tab == i, hov = d->hovered && in_rect(d->mouse, t);
        if (on) cui_draw_rect(ui, t, CUI_CORNERS(t.h / 2), P.accent_soft);
        else if (hov) cui_draw_rect(ui, t, CUI_CORNERS(t.h / 2), P.bg_hover);
        float w = text_w(ui, F_SEMI, 14, tl[i], -1);
        draw_str(ui, F_SEMI, 14, t.x + (t.w - w) / 2, t.y + (t.h - 20) / 2, 20, on ? P.accent : P.text2, tl[i], -1);
    }
    cui_wheel_region(ui, d->wheel, d->body);
    cui_push_clip(ui, d->body);
    if (d->tab == 0) {
        for (int s = 0; s < d->nsec; s++) {
            cui_rect tr = d->title_r[s];
            draw_str(ui, F_SEMI, 12, tr.x + 6, tr.y + 10, 16, P.text2, d->sec[s].title, -1);
        }
        for (int i = 0; i < d->ncell; i++) {
            cui_rect c = d->cell[i];
            if (c.y + c.h < d->body.y || c.y > d->body.y + d->body.h) continue;
            bool hov = d->hovered && in_rect(d->mouse, c) && in_rect(d->mouse, d->body);
            if (hov) cui_draw_rect(ui, c, CUI_CORNERS(8), P.bg_hover);
            cui_rect er = RECT(c.x + (c.w - EP_EMOJI) / 2, c.y + (c.h - EP_EMOJI) / 2, EP_EMOJI, EP_EMOJI);
            /* 悬停的格子播放动画（022 T096；整面板同时播放纹理开销过大），其余与不可用时画静态图 */
            if (hov && emoji_anim_draw(ui, d->emoji[i], er, CUI_RGB(0xffffff))) continue;
            cui_texture t = big_emoji_tex(ui, d->emoji[i]);
            if (t) cui_draw_image(ui, t, er, RECT(0, 0, 1, 1), CUI_CORNERS(0), CUI_RGB(0xffffff));
        }
    } else if (d->empty) {
        const char *t = d->empty == 1 ? TR(v4StickerEmpty) : d->empty == 2 ? TR(v4StkpackLoading) : TR(v4StkpackLoadFailed);
        float w = text_w(ui, F_REG, 14, t, -1);
        cui_vec2 c = V2(d->body.x + d->body.w / 2, d->body.y + d->body.h / 2 - 30);
        cui_draw_circle(ui, c, 28, P.accent_soft);
        if (d->empty == 2) {
            float a0 = (float)g_ui.now * 6;
            cui_draw_arc(ui, c, 12, a0, a0 + 4.2f, 2.5f, P.accent);
        } else icon_c(ui, d->empty == 1 ? "sticker" : "alert", RECT(c.x - 14, c.y - 14, 28, 28), 28, P.accent);
        draw_str(ui, F_REG, 14, d->body.x + (d->body.w - w) / 2, c.y + 40, 20, P.text2, t, -1);
        if (d->empty == 1) {
            const char *h = TR(v4StickerEmptyHint);
            float hw = text_w(ui, F_REG, 12, h, -1);
            draw_str(ui, F_REG, 12, d->body.x + (d->body.w - hw) / 2, c.y + 64, 18, P.text3, h, -1);
        } else if (d->empty == 3) {
            cui_rect rb = d->retry;
            bool hov = d->hovered && in_rect(d->mouse, rb);
            cui_draw_rect(ui, rb, CUI_CORNERS(rb.h / 2), hov ? cui_mix(P.accent_soft, P.accent, 0.12f) : P.accent_soft);
            float rw = text_w(ui, F_SEMI, 13, TR(v4StkpackRetry), -1);
            draw_str(ui, F_SEMI, 13, rb.x + (rb.w - rw) / 2, rb.y + (rb.h - 18) / 2, 18, P.accent, TR(v4StkpackRetry), -1);
        }
    } else {
        for (int i = 0; i < d->ntitle; i++) {
            cui_rect tr = d->trect[i];
            draw_str(ui, F_SEMI, 12, tr.x + 6, tr.y + 10, 16, P.text2, d->ttext[i], -1);
        }
        for (int i = 0; i < d->nvis; i++) {
            cui_rect c = d->vcell[i];
            bool on = d->can_send && !d->voff[i];
            bool hov = on && d->hovered && in_rect(d->mouse, c) && in_rect(d->mouse, d->body);
            if (hov) cui_draw_rect(ui, c, CUI_CORNERS(10), P.bg_hover);
            cui_rect a = RECT(c.x + (c.w - EP_SART) / 2, c.y + (c.h - EP_SART) / 2, EP_SART, EP_SART);
            cui_color tint = on ? CUI_RGB(0xffffff) : CUI_RGBA(0xffffff59);
            if (d->vtex[i] && d->vw[i] > 0 && d->vh[i] > 0) {   /* contain */
                float s = MIN(EP_SART / (float)d->vw[i], EP_SART / (float)d->vh[i]);
                float w = d->vw[i] * s, h = d->vh[i] * s;
                cui_draw_image(ui, d->vtex[i], RECT(a.x + (a.w - w) / 2, a.y + (a.h - h) / 2, w, h), RECT(0, 0, 1, 1), CUI_CORNERS(0), tint);
            } else {
                cui_draw_rect(ui, a, CUI_CORNERS(12), cui_mix(P.bg2, P.text3, 0.12f));
                if (d->vbusy[i]) {
                    float t = (float)g_ui.now * 6;
                    cui_draw_arc(ui, V2(a.x + a.w / 2, a.y + a.h / 2), 12, t, t + 4.2f, 2.5f, P.text3);
                } else icon_c(ui, "sticker", a, 28, P.text3);
            }
        }
    }
    cui_pop_clip(ui);
    if (d->tab == 1) {   /* 包栏：最近使用 + 各包图标（点击滚到该包），右侧“＋”打开贴纸包管理 */
        float y = p.y + p.h - EP_FOOT;
        cui_draw_rect(ui, RECT(p.x, y, p.w, 1), CUI_CORNERS(0), ui_c(ui_tk()->separator));
        cui_wheel_region(ui, d->wheel2, RECT(p.x, y, p.w, EP_FOOT));
        cui_push_clip(ui, d->strip_clip);
        for (int i = 0; i < d->nstrip; i++) {
            cui_rect r = d->strip_r[i];
            bool hov = d->hovered && in_rect(d->mouse, r) && in_rect(d->mouse, d->strip_clip);
            if (d->strip_cur[i]) cui_draw_rect(ui, RECT(r.x - 3, r.y - 3, r.w + 6, r.h + 6), CUI_CORNERS(10), P.accent_soft);
            else if (hov) cui_draw_rect(ui, RECT(r.x - 3, r.y - 3, r.w + 6, r.h + 6), CUI_CORNERS(10), P.bg_hover);
            if (d->strip_recent[i]) icon_c(ui, "clock", r, 22, d->strip_cur[i] ? P.accent : P.text2);
            else if (d->strip_tex[i] && d->strip_w[i] > 0 && d->strip_h[i] > 0) {
                float s = MIN(r.w / (float)d->strip_w[i], r.h / (float)d->strip_h[i]);
                float w = d->strip_w[i] * s, h = d->strip_h[i] * s;
                cui_draw_image(ui, d->strip_tex[i], RECT(r.x + (r.w - w) / 2, r.y + (r.h - h) / 2, w, h), RECT(0, 0, 1, 1), CUI_CORNERS(0), CUI_RGB(0xffffff));
            } else {
                cui_draw_rect(ui, r, CUI_CORNERS(8), cui_mix(P.bg2, P.text3, 0.12f));
                icon_c(ui, "sticker", r, 18, P.text3);
            }
        }
        cui_pop_clip(ui);
        cui_rect ab = d->add_btn;
        bool ah = d->hovered && in_rect(d->mouse, ab);
        cui_draw_rect(ui, ab, CUI_CORNERS(ab.h / 2), ah ? cui_mix(P.accent_soft, P.accent, 0.12f) : P.accent_soft);
        icon_c(ui, "plus", ab, 20, P.accent);
    }
}

static void insert_emoji(const char *utf8) {
    if (!cp_composer_ready || !utf8) return;
    int act = editor_insert_text(&cp_composer.ed, utf8);
    ed_view_touch(&cp_composer);
    cp_want_focus = true;
    if ((act & ED_ACT_CHANGED) && !cp_editing_id[0] && cp_draft_room[0]) {   /* 同打字：防抖写草稿（编辑旧消息的正文不算草稿） */
        bridge_draft_put(g_ui.b, cp_draft_epoch, cp_draft_room, editor_text(&cp_composer.ed), DRAFT_DEBOUNCE);
        bridge_typing_input(g_ui.b, cp_draft_room, editor_text(&cp_composer.ed));   /* D14 */
    }
    bridge_recent_emoji_push(g_ui.b, utf8);
}

static void send_sticker(const bridge_sticker *st) {
    if (!bridge_can_send_sticker(g_ui.b)) { overlay_toast(TR(attachUnavailable), 0); return; }
    if (!bridge_sticker_sendable(g_ui.b, st)) {   /* 别的会话的：已置灰，点了说明原因（022 T060 补文案键）；包里没有原图的：贴纸不可用 */
        overlay_toast(st->packed ? TR(v4StickerNotFound) : TR(v4StickerOriginChatOnly), 0);
        return;
    }
    if (bridge_sticker_busy_full(g_ui.b)) { overlay_toast(TR(v4StickerSendFailed), 0); return; }   /* 在途已满：不静默丢 */
    const char *qid = cp_quote_id[0] && cp_same_room(cp_quote_room) ? cp_quote_id : NULL;
    if (!bridge_send_sticker(g_ui.b, st, qid)) { overlay_toast(TR(v4StickerSendFailed), 0); return; }
    if (qid) cp_quote_clear();
    g_ui.scroll_req = 3;
    cp_emoji_close();
}

typedef struct { int pack; int n; float y; } stk_sec;   /* pack -1 为最近使用 */
typedef struct { int sec, idx; } stk_ref;

static float sec_h(int n) { return EP_TITLE_H + (float)((n + EP_SCOLS - 1) / EP_SCOLS) * EP_SCELL_H; }

/* 贴纸页签：分区排版（只构建可见的格子）、滚动、点击。返回内容高度（含上下留白） */
static float build_stickers(cui_ctx *ui, ep_paint *pd, const cui_canvas_result *res) {
    bridge *b = g_ui.b;
    cui_rect body = pd->body, p = pd->panel;
    if (!E.packs_asked) { E.packs_asked = true; bridge_packs_ensure(b); }
    bridge_sticker *rec = cui_frame_alloc(ui, sizeof(bridge_sticker) * BRIDGE_STICKERS_MAX);
    int nrec = rec ? bridge_stickers(b, rec, BRIDGE_STICKERS_MAX) : 0;
    const bridge_pack *packs = NULL;
    int np = bridge_my_packs(b, &packs);
    stk_sec *secs = cui_frame_alloc(ui, sizeof(stk_sec) * (size_t)(np + 1));
    int ns = 0;
    float y = 4;
    if (secs && nrec > 0) { secs[ns++] = (stk_sec){ -1, nrec, y }; y += sec_h(nrec); }
    for (int i = 0; secs && i < np; i++) {
        if (packs[i].count <= 0) continue;
        secs[ns++] = (stk_sec){ i, packs[i].count, y };
        y += sec_h(packs[i].count);
    }
    float content = y + 8;
    int st = bridge_packs_state(b);
    pd->can_send = bridge_can_send_sticker(b);
    pd->empty = ns > 0 ? 0 : st == BRIDGE_PK_LOADING ? 2 : st == BRIDGE_PK_FAILED ? 3 : 1;
    if (pd->empty == 3) pd->retry = RECT(body.x + body.w / 2 - 40, body.y + body.h / 2 + 40, 80, 30);
    E.retry = pd->empty == 3 ? pd->retry : RECT(0, 0, 0, 0);
    if (pd->empty == 2) cui_request_wakeup(ui, 1.0f / 30);

    /* 滚动：滚轮、包栏点击的跳转 */
    float mx = MAX(0.0f, content - EP_BODY), sc = MAX(0.0f, MIN(mx, E.scroll[1]));
    if (E.jump >= 0 && E.jump < ns) sc = MAX(0.0f, MIN(mx, secs[E.jump].y - 4));
    E.jump = -1;
    cui_vec2 wd;
    if (cui_wheel_take(ui, pd->wheel, &wd) && wd.y != 0) sc = MAX(0.0f, MIN(mx, sc - wd.y * 40));
    E.scroll[1] = sc;

    /* 可见的格子与分区标题 */
    static stk_ref vref[EP_VIS];
    float cw = (EP_W - 16) / EP_SCOLS;
    for (int j = 0; j < ns; j++) {
        float ty = secs[j].y - sc;
        if (ty + EP_TITLE_H < 0 || ty > EP_BODY) continue;
        if (pd->ntitle < EP_TITLES) {
            pd->trect[pd->ntitle] = RECT(body.x + 8, body.y + ty, EP_W - 16, EP_TITLE_H);
            pd->ttext[pd->ntitle++] = secs[j].pack < 0 ? TR(v4EmojiRecent) : packs[secs[j].pack].name;
        }
        float cy = secs[j].y + EP_TITLE_H;
        int rows = (secs[j].n + EP_SCOLS - 1) / EP_SCOLS;
        int r0 = (int)MAX(0.0f, (sc - cy) / EP_SCELL_H), r1 = (int)MIN((float)(rows - 1), (sc + EP_BODY - cy) / EP_SCELL_H);
        const bridge_pack_item *items = secs[j].pack >= 0 ? bridge_pack_items(b, secs[j].pack) : NULL;
        for (int r = r0; r <= r1; r++)
            for (int c = 0; c < EP_SCOLS && pd->nvis < EP_VIS; c++) {
                int idx = r * EP_SCOLS + c, v = pd->nvis;
                if (idx >= secs[j].n) break;
                pd->vcell[v] = RECT(body.x + 8 + (float)c * cw, body.y + cy - sc + (float)r * EP_SCELL_H, cw, EP_SCELL_H);
                vref[v] = (stk_ref){ j, idx };
                cc_image_ref ref;
                memset(&ref, 0, sizeof ref);
                ref.max_px = 160;
                const char *item, *pack;
                if (secs[j].pack < 0) {
                    const bridge_sticker *s = &rec[idx];
                    if (s->packed) { ref.kind = CC_IMAGE_STICKER; ref.owner = s->pack; ref.version = s->key; }
                    else { ref.kind = CC_IMAGE_ATTACHMENT; ref.owner = s->room; ref.version = s->thumb[0] ? s->thumb : s->key; }
                    pd->voff[v] = !bridge_sticker_sendable(b, s);
                    item = s->item;
                    pack = s->pack;
                } else {
                    ref.kind = CC_IMAGE_STICKER;
                    ref.owner = packs[secs[j].pack].id;
                    ref.version = items[idx].key;
                    pd->voff[v] = !items[idx].key[0];
                    item = items[idx].id;
                    pack = packs[secs[j].pack].id;
                }
                int stt = 0;
                /* 动画贴纸（GIF / WebP 动图）由平台解码器给出第一帧，只显示静态帧（Lottie 见 T096） */
                pd->vtex[v] = ref.version && ref.version[0] && imgcache_active() ? imgcache_get(&ref, &stt, &pd->vw[v], &pd->vh[v]) : 0;
                pd->vbusy[v] = stt == IMGCACHE_LOADING;
                if (pd->vbusy[v]) cui_request_wakeup(ui, 1.0f / 30);
                snprintf(E.sitem[v], sizeof E.sitem[v], "%s", item);
                snprintf(E.spack[v], sizeof E.spack[v], "%s", pack);
                E.soff[v] = pd->voff[v];
                pd->nvis++;
            }
    }

    /* 包栏 */
    float fy = p.y + p.h - EP_FOOT;
    pd->add_btn = E.add_btn = RECT(p.x + EP_W - 8 - 32, fy + (EP_FOOT - 32) / 2, 32, 32);
    pd->strip_clip = RECT(p.x + 8, fy, EP_W - 16 - 32 - 8, EP_FOOT);
    float total = (float)ns * EP_STRIP_PITCH;
    float smx = MAX(0.0f, total - pd->strip_clip.w);
    cui_vec2 wd2;
    if (cui_wheel_take(ui, pd->wheel2, &wd2)) E.strip -= (wd2.x != 0 ? wd2.x : wd2.y) * 40;
    E.strip = MAX(0.0f, MIN(smx, E.strip));
    int cur = 0;
    for (int j = 0; j < ns; j++)
        if (secs[j].y - 4 <= sc + 1) cur = j;
    for (int j = 0; j < ns && pd->nstrip < EP_STRIP; j++) {
        float x = pd->strip_clip.x + (float)j * EP_STRIP_PITCH - E.strip;
        if (x + EP_STRIP_ICON < pd->strip_clip.x || x > pd->strip_clip.x + pd->strip_clip.w) continue;
        int k = pd->nstrip++;
        pd->strip_r[k] = RECT(x + 3, fy + (EP_FOOT - EP_STRIP_ICON) / 2, EP_STRIP_ICON, EP_STRIP_ICON);
        pd->strip_cur[k] = j == cur;
        pd->strip_sec[k] = j;
        pd->strip_recent[k] = secs[j].pack < 0;
        if (secs[j].pack >= 0 && imgcache_active()) {
            const bridge_pack *bp = &packs[secs[j].pack];
            const char *key = bp->icon[0] ? bp->icon : bridge_pack_items(b, secs[j].pack)[0].key;
            int stt = 0;
            cc_image_ref ref = { .kind = CC_IMAGE_STICKER, .owner = bp->id, .version = key, .max_px = 96 };
            pd->strip_tex[k] = key && key[0] ? imgcache_get(&ref, &stt, &pd->strip_w[k], &pd->strip_h[k]) : 0;
        }
    }
    E.nstrip = pd->nstrip;
    memcpy(E.strip_r, pd->strip_r, sizeof(cui_rect) * (size_t)pd->nstrip);

    /* 交互 */
    bool in_body = in_rect(pd->mouse, body);
    if (res->hovered && in_body && pd->can_send && !overlay_host_busy())   /* 悬停在置灰的（别的会话的）最近使用上：提示只能在原会话发送 */
        for (int i = 0; i < pd->nvis; i++)
            if (pd->voff[i] && vref[i].sec >= 0 && secs[vref[i].sec].pack < 0 && in_rect(pd->mouse, pd->vcell[i])) {
                overlay_tooltip(0x57c0ff00u + (unsigned)i, pd->vcell[i], TR(v4StickerOriginChatOnly));   /* vcell 与 mouse 同为窗口坐标 */
                break;
            }
    if (res->hovered && !overlay_host_busy() && in_rect(pd->mouse, pd->add_btn)) overlay_tooltip(0x57c0fe00u, pd->add_btn, TR(v4StkpackManage));
    if (res->clicked && !overlay_host_busy()) {
        if (in_rect(pd->mouse, pd->add_btn)) {   /* 贴纸包管理：关面板、开弹窗 */
            pd->hidden = true;
            cp_emoji_close();
            cp_stkmgr_show();
            return content;
        }
        if (pd->empty == 3 && in_rect(pd->mouse, pd->retry)) bridge_packs_ensure(b);
        if (in_rect(pd->mouse, pd->strip_clip))
            for (int i = 0; i < pd->nstrip; i++)
                if (in_rect(pd->mouse, pd->strip_r[i])) {
                    E.jump = pd->strip_sec[i];
                    break;
                }
        if (in_body)
            for (int i = 0; i < pd->nvis; i++)
                if (in_rect(pd->mouse, pd->vcell[i])) {
                    bridge_sticker st;
                    memset(&st, 0, sizeof st);
                    const stk_sec *sc2 = &secs[vref[i].sec];
                    if (sc2->pack < 0) st = rec[vref[i].idx];
                    else {
                        const bridge_pack_item *it = &bridge_pack_items(b, sc2->pack)[vref[i].idx];
                        snprintf(st.room, sizeof st.room, "%s", E.room);
                        snprintf(st.key, sizeof st.key, "%s", it->key);
                        snprintf(st.name, sizeof st.name, "%s", it->name);
                        snprintf(st.pack, sizeof st.pack, "%s", packs[sc2->pack].id);
                        snprintf(st.item, sizeof st.item, "%s", it->id);
                        st.packed = true;
                    }
                    pd->hidden = true;
                    send_sticker(&st);
                    if (E.open) pd->hidden = false;
                    break;
                }
    }
    return content;
}

void cp_build_emoji(cui_ctx *ui) {
    E.ncell = E.nscell = E.nstrip = 0;
    E.add_btn = RECT(0, 0, 0, 0);
    if (!E.open) return;
    const char *room = bridge_current_room(g_ui.b), *self = bridge_self_id(g_ui.b);
    const vm_chat *c = bridge_current_chat(g_ui.b);
    if (!room || strcmp(room, E.room) != 0 || strcmp(self ? self : "", E.self) != 0 || !c || c->peer_account_deleted || cp_emoji_anchor.w <= 0) {
        cp_emoji_close();
        return;
    }
    overlay_layer_begin(ui, "emoji");
    static ep_paint pd;
    static ep_paint *const pdp = &pd;
    cui_canvas_result res = cui_canvas(ui, "ep", CUI_FILL, CUI_FILL, paint_panel, &pdp, sizeof pdp);
    cui_id cid = cui_last_id(ui);
    overlay_layer_end(ui);

    memset(&pd, 0, sizeof pd);
    cui_vec2 vp = cui_viewport_size(ui);
    pd.mouse = V2(res.rect.x + res.mouse.x, res.rect.y + res.mouse.y);
    pd.hovered = res.hovered;
    pd.wheel = cid ^ 0x65707770u;
    pd.wheel2 = cid ^ 0x65707771u;
    pd.tab = E.tab;
    float h = EP_HEAD + EP_BODY + (E.tab == 1 ? EP_FOOT : 0);
    float x = cp_emoji_anchor.x + cp_emoji_anchor.w - EP_W, y = cp_emoji_anchor.y - 8 - h;
    x = MAX(8.0f, MIN(x, vp.x - EP_W - 8));
    y = MAX(8.0f, y);
    cui_rect p = pd.panel = E.panel = RECT(x, y, EP_W, h);
    float tw = (EP_W - 16 - 8) / 2;
    for (int i = 0; i < 2; i++) pd.tabs[i] = E.tabs[i] = RECT(p.x + 8 + i * (tw + 8), p.y + 8, tw, 30);
    cui_rect body = pd.body = E.body = RECT(p.x, p.y + EP_HEAD, EP_W, EP_BODY);

    /* 内容排版（相对内容顶，再减滚动） */
    float content = 0;
    float sc = E.scroll[E.tab];
    if (E.tab == 0) {
        const char *rec[BRIDGE_RECENT_EMOJI_MAX];
        int nrec = bridge_recent_emoji(g_ui.b, rec, BRIDGE_RECENT_EMOJI_MAX);
        int n = 0;
        static const ui_msg_id cat_title[V4_EMOJI_CAT_COUNT] = { I18N_v4EmojiCategorySmileys, I18N_v4EmojiCategoryPeople, I18N_v4EmojiCategorySymbols };
        for (int s = -1; s < V4_EMOJI_CAT_COUNT; s++) {
            int first = n;
            if (s < 0) {
                for (int i = 0; i < nrec; i++) pd.emoji[n++] = rec[i];
            } else {
                for (int i = 0; i < V4_EMOJI_COUNT; i++)
                    if (v4_emojis[i].panel && v4_emojis[i].has_image && v4_emojis[i].category == s) pd.emoji[n++] = v4_emojis[i].utf8;
            }
            if (n == first) continue;
            pd.sec[pd.nsec] = (ep_section){ s < 0 ? TR(v4EmojiRecent) : ui_tr(cat_title[s]), first, n - first };
            pd.title_r[pd.nsec++] = RECT(body.x + 8, body.y + content - sc, EP_W - 16, EP_TITLE_H);
            content += EP_TITLE_H;
            float cw = (EP_W - 16) / EP_COLS;
            for (int i = first; i < n; i++) {
                int k = i - first;
                pd.cell[i] = RECT(body.x + 8 + (k % EP_COLS) * cw, body.y + content - sc + (float)(k / EP_COLS) * EP_CELL_H, cw, EP_CELL_H);
            }
            content += (float)((n - first + EP_COLS - 1) / EP_COLS) * EP_CELL_H;
            if (s < 0) E.ncell_recent = n;
        }
        if (nrec == 0) E.ncell_recent = 0;
        pd.ncell = n;
        content += 8;
        /* 滚动 */
        cui_vec2 wd;
        if (cui_wheel_take(ui, pd.wheel, &wd) && wd.y != 0) {
            float mx = MAX(0.0f, content - EP_BODY);
            float ns = MAX(0.0f, MIN(mx, sc - wd.y * 40));
            float dy = ns - sc;
            E.scroll[E.tab] = ns;
            for (int i = 0; i < pd.ncell; i++) pd.cell[i].y -= dy;
            for (int s = 0; s < pd.nsec; s++) pd.title_r[s].y -= dy;
        }
    } else {
        build_stickers(ui, &pd, &res);
    }
    pd.scroll = E.scroll[E.tab];
    if (!E.open) { pd.hidden = true; return; }

    /* 无头场景用的格子位置 */
    E.ncell = pd.ncell;
    for (int i = 0; i < pd.ncell; i++) {
        E.cells[i].r = pd.cell[i];
        snprintf(E.cells[i].utf8, sizeof E.cells[i].utf8, "%s", pd.emoji[i]);
    }
    E.nscell = pd.nvis;
    memcpy(E.scells, pd.vcell, sizeof(cui_rect) * (size_t)pd.nvis);

    bool esc = overlay_layer_esc(ui);
    if (esc) {
        g_ui.esc_used = true;
        pd.hidden = true;
        cp_emoji_close();
        cp_want_focus = true;
        return;
    }
    if (res.hovered) {
        for (int i = 0; i < 2; i++)
            if (in_rect(pd.mouse, pd.tabs[i])) cui_set_cursor(ui, CUI_CURSOR_HAND);
        if (in_rect(pd.mouse, body)) {
            int n = E.tab == 0 ? pd.ncell : pd.nvis;
            for (int i = 0; i < n; i++)
                if (in_rect(pd.mouse, E.tab == 0 ? pd.cell[i] : pd.vcell[i])) cui_set_cursor(ui, CUI_CURSOR_HAND);
        }
        if (E.tab == 1) {
            if (in_rect(pd.mouse, pd.add_btn) || (pd.empty == 3 && in_rect(pd.mouse, pd.retry))) cui_set_cursor(ui, CUI_CURSOR_HAND);
            if (in_rect(pd.mouse, pd.strip_clip))
                for (int i = 0; i < pd.nstrip; i++)
                    if (in_rect(pd.mouse, pd.strip_r[i])) cui_set_cursor(ui, CUI_CURSOR_HAND);
        }
    }
    if (!res.clicked || overlay_host_busy()) return;
    if (!in_rect(pd.mouse, p)) {   /* 点外部：关闭（这次点击不落到下层） */
        pd.hidden = true;
        cp_emoji_close();
        return;
    }
    for (int i = 0; i < 2; i++)
        if (in_rect(pd.mouse, pd.tabs[i])) E.tab = i;
    if (E.tab == 0 && pd.tab == 0 && in_rect(pd.mouse, body))
        for (int i = 0; i < pd.ncell; i++)
            if (in_rect(pd.mouse, pd.cell[i])) {
                char u[32];
                snprintf(u, sizeof u, "%s", pd.emoji[i]);   /* push 会改最近使用数组：先复制 */
                insert_emoji(u);
                break;
            }
}

/* ---- 测试与截图用 ---- */
bool page_chat_emoji_open(void) { return E.open; }
int page_chat_emoji_tab(void) { return E.tab; }
bool chat_debug_emoji_rect(const char *what, cui_rect *out) {
    cui_rect r = RECT(0, 0, 0, 0);
    if (strcmp(what, "panel") == 0) r = E.panel;
    else if (strcmp(what, "tab0") == 0) r = E.tabs[0];
    else if (strcmp(what, "tab1") == 0) r = E.tabs[1];
    else if (strcmp(what, "body") == 0) r = E.body;
    else if (strcmp(what, "anchor") == 0) r = cp_emoji_anchor;
    if (out) *out = r;
    return E.open && r.w > 0;
}
/* 格子整个在内容区可见范围里（滚出去的点不到） */
static bool cell_visible(cui_rect r) { return r.y >= E.body.y - 0.5f && r.y + r.h <= E.body.y + E.body.h + 0.5f; }
/* 表情格：utf8 为 NULL 时按下标（i），否则找第一个该表情（recent 为 true 只在“最近使用”里找）；贴纸格按下标。
 * 只认当前可见的格子（滚出去的返回 false） */
bool chat_debug_emoji_cell(const char *utf8, int i, bool recent, cui_rect *out) {
    if (!E.open) return false;
    if (!utf8) {
        if (i < 0 || i >= E.ncell || !cell_visible(E.cells[i].r)) return false;
        *out = E.cells[i].r;
        return true;
    }
    for (int k = recent ? 0 : E.ncell_recent; k < (recent ? E.ncell_recent : E.ncell); k++)
        if (strcmp(E.cells[k].utf8, utf8) == 0) {
            if (!cell_visible(E.cells[k].r)) return false;
            *out = E.cells[k].r;
            return true;
        }
    return false;
}
bool chat_debug_sticker_cell(int i, cui_rect *out, const char **item) {
    if (!E.open || i < 0 || i >= E.nscell || !cell_visible(E.scells[i])) return false;
    *out = E.scells[i];
    if (item) *item = E.sitem[i];
    return true;
}
bool chat_debug_sticker_pack(int i, const char **pack) {
    if (!E.open || i < 0 || i >= E.nscell) return false;
    if (pack) *pack = E.spack[i];
    return true;
}
/* 022 T034 包栏：add（＋按钮）、strip<i>（第 i 个可见图标） */
bool chat_debug_sticker_footer(const char *what, cui_rect *out) {
    cui_rect r = RECT(0, 0, 0, 0);
    if (strcmp(what, "add") == 0) r = E.add_btn;
    else if (strcmp(what, "retry") == 0) r = E.retry;
    else if (strncmp(what, "strip", 5) == 0) {
        int k = atoi(what + 5);
        if (k >= 0 && k < E.nstrip) r = E.strip_r[k];
    }
    if (out) *out = r;
    return E.open && E.tab == 1 && r.w > 0;
}
float page_chat_sticker_scroll(void) { return E.open ? E.scroll[1] : 0; }
bool chat_debug_sticker_off(int i) { return E.open && i >= 0 && i < E.nscell && E.soff[i]; }
int page_chat_emoji_recent_cells(void) { return E.ncell_recent; }
