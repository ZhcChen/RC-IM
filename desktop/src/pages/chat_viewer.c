/* 会话页：图片查看器（022 T033，设计稿 ui-v4/desktop .dkv）。
 *
 * 整窗自绘层（overlay_layer_*，不用系统窗口）：顶栏 60（头像、发送者、“第 k / n · 时间”；缩小、百分比、放大、分隔、
 * 另存为、复制、在文件夹中显示、关闭），舞台（左右 96 宽的切换区，圆 48），底部说明与缩略图条（52 × 40）。
 * 相册为当前会话时间线窗口里可查看的消息（图片附件，不含贴纸；视频附件在舞台里播放，022 T095），
 * 按时间顺序；←/→ 切换（首尾不循环），Esc 关闭。滚轮以指针为锚点缩放，双击适应 ↔ 2 倍，+/- 键与按钮按 0.25 步进，
 * 0 键回到适应窗口；放大后拖动平移（纯逻辑在 ui/viewer_logic.c）。
 *
 * 原图：附件管线 imgcache（cc_image_request，原 key、最长边 VW_ORIG_PX）；到达前先显示气泡用的缩略图并转圈（核心图片管线
 * 没有字节进度事件，缺口见证据文档）。上传中的待发行用本机文件。关闭、切换、换会话、换账号时作废还在加载的原图请求
 * （imgcache_drop；已就绪的纹理按缓存预算淘汰，本帧画用的不会被释放）。
 * 另存为、复制、在文件夹中显示复用气泡菜单的同一套动作（cp_att_menu_action）。只保存跨帧需要的 id 副本，vm 指针只在本帧用。
 *
 * 视频（022 T095）：本机没有文件时先下载到账号临时目录（cp_media_video_path，封面压暗 + 转圈 + 百分比），再用 ui/mediaplay
 * 自动播放（不开系统播放器窗口）；舞台底部控制条：播放 / 暂停、进度（点击或拖动跳转）、时间、音量图标（点了静音 ↔ 恢复）
 * 与音量条（拖动）。点视频画面或空格键 = 播放 / 暂停。关闭、切换、换会话 / 账号时停掉。 */
#include "chat_internal.h"
#include "ui/imgcache.h"
#include "ui/mediaplay.h"
#include "ui/viewer_logic.h"
#include "perf.h"
#include "ui/overlay_logic.h"

#include <math.h>

#define VW_ORIG_PX 2560
#define VW_TOP_H 60.0f
#define VW_NAV_W 96.0f
#define VW_THUMB_W 52.0f
#define VW_THUMB_H 40.0f
#define VW_THUMB_GAP 6.0f
#define VW_STRIP_H 64.0f
#define VW_CAP_H 30.0f
#define VW_BTN 40.0f

enum { VB_ZOOM_OUT, VB_ZOOM_PCT, VB_ZOOM_IN, VB_SAVE, VB_COPY, VB_REVEAL, VB_FORWARD, VB_LOCATE, VB_DELETE, VB_CLOSE, VB_COUNT };
#define VW_THUMBS_MAX 24

static struct {
    bool open;
    char room[257], self[257], id[257];
    int idx;         /* 相册消息（多图）里的第几张，0 开始（022 B4） */
    char lid[257];   /* 本地 ID（自己的待发行）：发送成功后 id 换成服务端 ID，按它认回（T033/T034 复核 3） */
    vw_view v;
    char orig_room[257], orig_ver[257];   /* 正在要的原图（作废用） */
    bool dragging, moved;
    cui_vec2 drag_last, press_at;
    double click_t;
    cui_vec2 click_pos;
    int click_n;
    int state;   /* VIEWER_* 上一帧 */
    int k, n;
    cui_rect btn[VB_COUNT], prev, next, stage, img, thumbs[VW_THUMBS_MAX];
    int thumb_k[VW_THUMBS_MAX], nthumb;
    /* 视频（022 T095） */
    bool vid_tried;          /* 本条已尝试打开（失败不反复重试） */
    int vid_err;             /* 打开失败的 PLAT_MEDIA_*，0 没失败 */
    int scrub;               /* 0 无、1 拖进度、2 拖音量 */
    float scrub_frac;
    float vol_before_mute;
    cui_rect vbar, vplay, vprog, vvolbtn, vvol;
    int redraw_settle;     /* 重绘闸门：可见状态变了之后还要补的帧数（见 overlay_logic.h ov_redraw_gate） */
    ov_sig sig;
    double busy_until;     /* 此刻之前逐帧重绘（暂停中拖进度后等新画面） */
} V;

enum { VS_NONE, VS_PROG, VS_VOL };

static void stop_video(void) {
    if (mediaplay_video()) mediaplay_close();
    V.vid_tried = false;
    V.vid_err = 0;
    V.scrub = VS_NONE;
}

static void drop_orig(void) {
    if (V.orig_ver[0]) {
        cc_image_ref ref = { .kind = CC_IMAGE_ATTACHMENT, .owner = V.orig_room, .version = V.orig_ver, .max_px = VW_ORIG_PX };
        imgcache_drop(&ref);
    }
    V.orig_ver[0] = V.orig_room[0] = 0;
}

void cp_viewer_close(void) {
    if (!V.open) return;
    drop_orig();
    stop_video();
    memset(&V, 0, sizeof V);
}

static bool viewable(const vm_msg *m) {
    if (!m || !m->id || m->deleted || m->natt < 1) return false;
    if (m->kind == VM_K_IMAGE) return !m->sticker && ((m->att_key && m->att_key[0]) || m->att_local);
    return m->kind == VM_K_FILE && m->att_video;
}

bool cp_viewer_can_open(const vm_msg *m) { return viewable(m); }
void cp_viewer_close_if(const char *id) {   /* 正在看的这条被删除时收起查看器 */
    if (V.open && id && strcmp(V.id, id) == 0) cp_viewer_close();
}

void cp_viewer_open(const vm_msg *m, int idx) {
    const char *room = bridge_current_room(g_ui.b), *self = bridge_self_id(g_ui.b);
    if (!viewable(m) || !room) return;
    cp_viewer_close();
    V.open = true;
    snprintf(V.room, sizeof V.room, "%s", room);
    snprintf(V.self, sizeof V.self, "%s", self ? self : "");
    snprintf(V.id, sizeof V.id, "%s", m->id);
    snprintf(V.lid, sizeof V.lid, "%s", m->local_id ? m->local_id : "");
    V.idx = m->nmedia >= 2 && idx > 0 && idx < m->nmedia ? idx : 0;
    V.redraw_settle = OV_SETTLE_FRAMES + 1;
    vw_reset(&V.v);
}

static void go_to(const vm_msg *m, int idx) {
    if (!m || !m->id || (strcmp(m->id, V.id) == 0 && idx == V.idx)) return;
    drop_orig();   /* 上一张还没到的原图不要了 */
    stop_video();  /* 视频：换一条就停（022 T095） */
    snprintf(V.id, sizeof V.id, "%s", m->id);
    snprintf(V.lid, sizeof V.lid, "%s", m->local_id ? m->local_id : "");
    V.idx = idx;
    vw_reset(&V.v);
    V.dragging = false;
}

/* ---- 绘制 ---- */
typedef struct {
    bool hovered;
    cui_vec2 mouse;
    cui_id wheel;
    int state;
    bool video;
    bool hidden;          /* 本帧构建中关闭了：不画 */
    cui_texture tex;
    cui_rect img, stage, prev, next;
    bool has_prev, has_next;
    cui_rect btn[VB_COUNT];
    bool btn_on[VB_COUNT];
    char pct[16];
    const char *name, *caption;
    int av;
    char meta[96];
    const char *notice;   /* 舞台中间的说明（不存在、不支持播放），NULL 没有 */
    const char *sub;      /* 说明下的第二行 */
    const char *foot;     /* 原图失败等的底部提示 */
    bool spin;
    float t;
    /* 视频控制条（022 T095） */
    bool live;            /* tex 是播放中的视频帧：不压暗 */
    bool vctl, vplaying, vmuted;
    cui_rect vbar, vplay, vprog, vvolbtn, vvol;
    float vfrac, vvolume, dl_frac;
    char vtime[40];
    int nthumb, cur_thumb;
    cui_rect thumbs[VW_THUMBS_MAX];
    cui_texture thumb_tex[VW_THUMBS_MAX];
    float thumb_ar[VW_THUMBS_MAX];
    bool thumb_video[VW_THUMBS_MAX];
} vw_paint;

static const char *const btn_icon[VB_COUNT] = { "zoomOut", NULL, "zoomIn", "download", "copy", "folder", "forward", "reply", "trash", "close" };

static void paint_btn(cui_ctx *ui, const vw_paint *d, int i) {
    cui_rect r = d->btn[i];
    if (r.w <= 0) return;
    bool hov = d->hovered && d->btn_on[i] && in_rect(d->mouse, r);
    cui_color fg = d->btn_on[i] ? CUI_RGB(0xffffff) : CUI_RGBA(0xffffff59);
    if (hov) cui_draw_circle(ui, V2(r.x + r.w / 2, r.y + r.h / 2), r.h / 2, CUI_RGBA(0xffffff26));
    if (i == VB_ZOOM_PCT) {
        if (hov) cui_draw_rect(ui, r, CUI_CORNERS(r.h / 2), CUI_RGBA(0xffffff26));
        float w = text_w(ui, F_SEMI, 13, d->pct, -1);
        draw_str(ui, F_SEMI, 13, r.x + (r.w - w) / 2, r.y + (r.h - 18) / 2, 18, fg, d->pct, -1);
        return;
    }
    icon_c(ui, btn_icon[i], r, 22, fg);
}

static void paint_viewer(cui_ctx *ui, cui_rect r, void *user) {
    const vw_paint *d = *(vw_paint *const *)user;   /* 指向静态数据：构建阶段提交画布之后才填（含本帧的输入结果） */
    if (d->hidden) return;
    cui_draw_rect(ui, r, CUI_CORNERS(0), CUI_RGBA(0x000000e6));
    cui_rect st = d->stage;
    cui_wheel_region(ui, d->wheel, st);
    /* 舞台 */
    cui_push_clip(ui, st);
    if (d->tex && d->img.w > 0) {
        cui_draw_image(ui, d->tex, d->img, RECT(0, 0, 1, 1), CUI_CORNERS(0), d->video && !d->live ? CUI_RGB(0x808080) : CUI_RGB(0xffffff));
    }
    float cx = st.x + st.w / 2, cy = st.y + st.h / 2;
    if (d->notice) {
        const char *ic = d->video ? "play" : "image";
        cui_draw_circle(ui, V2(cx, cy - 34), 32, CUI_RGBA(0xffffff1f));
        icon_c(ui, ic, RECT(cx - 16, cy - 50, 32, 32), 32, CUI_RGBA(0xffffffcc));
        float w = text_w(ui, F_SEMI, 16, d->notice, -1);
        float mw = MIN(w, st.w - 48);
        draw_line_ell(ui, F_SEMI, 16, cx - mw / 2, cy + 10, 22, CUI_RGB(0xffffff), d->notice, st.w - 48);
        if (d->sub) {
            float sw = MIN(text_w(ui, F_REG, 13, d->sub, -1), st.w - 48);
            draw_line_ell(ui, F_REG, 13, cx - sw / 2, cy + 36, 18, CUI_RGBA(0xffffff99), d->sub, st.w - 48);
        }
    }
    if (d->spin) {   /* 原图加载中：不定进度的圈（核心没有字节进度） */
        float a = d->t * 6.0f;
        cui_draw_circle(ui, V2(cx, cy), 26, CUI_RGBA(0x00000080));
        if (d->dl_frac >= 0) {   /* 视频下载：确定进度的圈 + 百分比 */
            cui_draw_arc(ui, V2(cx, cy), 16, -1.5708f, -1.5708f + 6.2832f * d->dl_frac, 3, CUI_RGB(0xffffff));
            char pc[8];
            snprintf(pc, sizeof pc, "%d%%", (int)(d->dl_frac * 100 + 0.5f));
            float pw = text_w(ui, F_SEMI, 12, pc, -1);
            draw_str(ui, F_SEMI, 12, cx - pw / 2, cy + 32, 16, CUI_RGB(0xffffff), pc, -1);
        } else cui_draw_arc(ui, V2(cx, cy), 16, a, a + 4.2f, 3, CUI_RGB(0xffffff));
    }
    if (d->vctl) {   /* 视频控制条 */
        cui_rect b = d->vbar;
        cui_draw_rect(ui, b, CUI_CORNERS(b.h / 2), CUI_RGBA(0x000000a6));
        bool hp = d->hovered && in_rect(d->mouse, d->vplay);
        if (hp) cui_draw_circle(ui, V2(d->vplay.x + d->vplay.w / 2, d->vplay.y + d->vplay.h / 2), d->vplay.h / 2, CUI_RGBA(0xffffff26));
        icon_c(ui, d->vplaying ? "pause" : "play", d->vplay, 22, CUI_RGB(0xffffff));
        draw_str(ui, F_MED, 13, d->vplay.x + d->vplay.w + 8, b.y + (b.h - 18) / 2, 18, CUI_RGB(0xffffff), d->vtime, -1);
        cui_rect pg = d->vprog;
        float py = pg.y + pg.h / 2;
        cui_draw_rect(ui, RECT(pg.x, py - 2, pg.w, 4), CUI_CORNERS(2), CUI_RGBA(0xffffff4d));
        cui_draw_rect(ui, RECT(pg.x, py - 2, pg.w * d->vfrac, 4), CUI_CORNERS(2), CUI_RGB(0xffffff));
        cui_draw_circle(ui, V2(pg.x + pg.w * d->vfrac, py), d->hovered && in_rect(d->mouse, pg) ? 7 : 5, CUI_RGB(0xffffff));
        bool hv = d->hovered && in_rect(d->mouse, d->vvolbtn);
        if (hv) cui_draw_circle(ui, V2(d->vvolbtn.x + d->vvolbtn.w / 2, d->vvolbtn.y + d->vvolbtn.h / 2), d->vvolbtn.h / 2, CUI_RGBA(0xffffff26));
        icon_c(ui, d->vmuted ? "mute" : "dpVolume", d->vvolbtn, 20, CUI_RGB(0xffffff));
        cui_rect vv = d->vvol;
        float vy = vv.y + vv.h / 2;
        cui_draw_rect(ui, RECT(vv.x, vy - 2, vv.w, 4), CUI_CORNERS(2), CUI_RGBA(0xffffff4d));
        cui_draw_rect(ui, RECT(vv.x, vy - 2, vv.w * d->vvolume, 4), CUI_CORNERS(2), CUI_RGB(0xffffff));
        cui_draw_circle(ui, V2(vv.x + vv.w * d->vvolume, vy), 5, CUI_RGB(0xffffff));
    }
    if (d->foot) {
        float w = text_w(ui, F_REG, 13, d->foot, -1) + 24;
        cui_rect pr = RECT(cx - w / 2, st.y + st.h - 44, w, 28);
        cui_draw_rect(ui, pr, CUI_CORNERS(14), CUI_RGBA(0x000000b0));
        draw_str(ui, F_REG, 13, pr.x + 12, pr.y + 5, 18, CUI_RGB(0xffffff), d->foot, -1);
    }
    cui_pop_clip(ui);
    /* 切换区 */
    for (int s = 0; s < 2; s++) {
        bool has = s ? d->has_next : d->has_prev;
        cui_rect z = s ? d->next : d->prev;
        if (!has || z.w <= 0) continue;
        bool hov = d->hovered && in_rect(d->mouse, z);
        cui_vec2 c = V2(z.x + z.w / 2, z.y + z.h / 2);
        cui_draw_circle(ui, c, 24, hov ? CUI_RGBA(0xffffff40) : CUI_RGBA(0xffffff1f));
        icon_c(ui, s ? "next" : "back", RECT(c.x - 12, c.y - 12, 24, 24), 24, CUI_RGB(0xffffff));
    }
    /* 顶栏 */
    cui_rect top = RECT(r.x, r.y, r.w, VW_TOP_H);
    cui_draw_rect(ui, top, CUI_CORNERS(0), CUI_RGBA(0x00000059));
    draw_avatar(ui, r.x + 16, r.y + 12, 36, d->name ? d->name : "", d->av, false, false, CUI_RGBA(0x00000000));
    float tx = r.x + 62, tw = MAX(40.0f, d->btn[VB_ZOOM_OUT].x - tx - 12);
    if (d->btn[VB_ZOOM_OUT].w <= 0) tw = MAX(40.0f, d->btn[VB_SAVE].x - tx - 12);
    draw_line_ell(ui, F_SEMI, 15, tx, r.y + 10, 20, CUI_RGB(0xffffff), d->name ? d->name : "", tw);
    draw_line_ell(ui, F_REG, 13, tx, r.y + 31, 18, CUI_RGBA(0xffffff99), d->meta, tw);
    for (int i = 0; i < VB_COUNT; i++) paint_btn(ui, d, i);
    if (d->btn[VB_ZOOM_IN].w > 0) {   /* 缩放组与文件动作之间的分隔线 */
        cui_rect a = d->btn[VB_ZOOM_IN];
        cui_draw_rect(ui, RECT(a.x + a.w + 7, a.y + 10, 1, 20), CUI_CORNERS(0), CUI_RGBA(0xffffff33));
    }
    /* 说明与缩略图条 */
    if (d->caption && d->caption[0]) {
        float y = d->nthumb > 1 ? r.y + r.h - VW_STRIP_H - VW_CAP_H : r.y + r.h - VW_CAP_H - 8;
        float cw = MIN(text_w(ui, F_REG, 14, d->caption, -1), r.w - 64);
        draw_line_ell(ui, F_REG, 14, r.x + (r.w - cw) / 2, y + 5, 20, CUI_RGB(0xffffff), d->caption, r.w - 64);
    }
    for (int i = 0; d->nthumb > 1 && i < d->nthumb; i++) {
        cui_rect t = d->thumbs[i];
        bool cur = i == d->cur_thumb, hov = d->hovered && in_rect(d->mouse, t);
        cui_draw_rect(ui, t, CUI_CORNERS(6), CUI_RGBA(0xffffff1f));
        if (d->thumb_tex[i]) {   /* cover 裁切 */
            float ar = d->thumb_ar[i], dst = t.w / t.h;
            cui_rect uv = ar > dst ? RECT((1 - dst / ar) * 0.5f, 0, dst / ar, 1) : RECT(0, (1 - ar / dst) * 0.5f, 1, ar / dst);
            cui_draw_image(ui, d->thumb_tex[i], t, uv, CUI_CORNERS(6), cur || hov ? CUI_RGB(0xffffff) : CUI_RGBA(0xffffff8c));
        } else icon_c(ui, d->thumb_video[i] ? "video" : "image", t, 20, CUI_RGBA(0xffffff8c));
        if (d->thumb_video[i] && d->thumb_tex[i]) icon_c(ui, "play", t, 18, CUI_RGB(0xffffff));
        if (cur) {
            cui_draw_rect(ui, RECT(t.x - 2, t.y - 2, t.w + 4, 2), CUI_CORNERS(1), CUI_RGB(0xffffff));
            cui_draw_rect(ui, RECT(t.x - 2, t.y + t.h, t.w + 4, 2), CUI_CORNERS(1), CUI_RGB(0xffffff));
            cui_draw_rect(ui, RECT(t.x - 2, t.y, 2, t.h), CUI_CORNERS(0), CUI_RGB(0xffffff));
            cui_draw_rect(ui, RECT(t.x + t.w, t.y, 2, t.h), CUI_CORNERS(0), CUI_RGB(0xffffff));
        }
    }
}

/* ---- 构建 ---- */
static const char *sender_name(const vm_msg *m, const vm_chat *c, int *av) {
    *av = c ? c->av : 1;
    if (m->me) return bridge_self_name(g_ui.b);
    if (c && c->type == VM_ROOM_GROUP && m->sender) {
        *av = m->sender_av;
        return m->sender;
    }
    return c ? c->name : "";
}

static void stage_size(const vm_msg *m, cui_texture otex, int ow, int oh, int tw, int th, float *iw, float *ih) {
    if (otex && ow > 0 && oh > 0) { *iw = (float)ow; *ih = (float)oh; }
    else if (m->att_w > 0 && m->att_h > 0) {
        int w, h;
        vw_meta_size(m->att_w, m->att_h, tw, th, &w, &h);   /* EXIF 转正前的宽高：按缩略图方向对调（复核 4） */
        *iw = (float)w;
        *ih = (float)h;
    }
    else if (tw > 0 && th > 0) { *iw = (float)tw; *ih = (float)th; }
    else { *iw = 800; *ih = 600; }
}

void cp_build_viewer(cui_ctx *ui) {
    memset(V.btn, 0, sizeof V.btn);
    V.nthumb = 0;
    V.prev = V.next = V.stage = V.img = RECT(0, 0, 0, 0);
    if (!V.open) return;
    /* 换会话 / 换账号（含退出登录）：关闭并作废原图请求 */
    const char *room = bridge_current_room(g_ui.b), *self = bridge_self_id(g_ui.b);
    if (!room || strcmp(room, V.room) != 0 || strcmp(self ? self : "", V.self) != 0) { cp_viewer_close(); return; }
    const vm_timeline *tl = bridge_timeline(g_ui.b);
    const vm_chat *c = bridge_current_chat(g_ui.b);
    int count = tl ? tl->count : 0;
    /* 相册条目：每条可查看的消息一项，多图消息（nmedia ≥ 2）每张图一项（022 B4）；gal 是消息下标，gidx 是消息内第几张 */
    int cap_n = 0;
    for (int i = 0; i < count; i++) cap_n += tl->msgs[i].nmedia >= 2 ? tl->msgs[i].nmedia : 1;
    int *gal = cap_n > 0 ? cui_frame_alloc(ui, sizeof(int) * (size_t)cap_n * 2) : NULL;
    int *gidx = gal ? gal + cap_n : NULL;
    int n = 0, k = -1;
    for (int i = 0; gal && i < count; i++)
        if (viewable(&tl->msgs[i])) {
            const vm_msg *x = &tl->msgs[i];
            bool same = strcmp(x->id, V.id) == 0 || (V.lid[0] && x->local_id && strcmp(x->local_id, V.lid) == 0);
            int cnt_i = x->nmedia >= 2 ? x->nmedia : 1;
            for (int j = 0; j < cnt_i; j++) {
                if (k < 0 && same && j == (cnt_i > 1 ? V.idx : 0)) k = n;
                gal[n] = i;
                gidx[n++] = j;
            }
        }
    vm_msg mview;
    const vm_msg *m = k >= 0 ? bridge_media_view(&tl->msgs[gal[k]], gidx[k], &mview) : NULL;
    if (m && strcmp(m->id, V.id) != 0) snprintf(V.id, sizeof V.id, "%s", m->id);   /* 待发行发出去了：跟上服务端 ID */
    if (!m) drop_orig();   /* 当前这张撤回了 / 滑出窗口：还没到的原图不要了（复核 4） */
    /* 相册只覆盖已加载的窗口：在窗口第一张、更早还有时，“上一张”向前翻页（复核 4） */
    bool older = k == 0 && tl && tl->has_more_before;
    bool newer = k >= 0 && k == n - 1 && tl && tl->has_more_after;   /* 定位窗口：最新一张之后还有，“下一张”向后翻页 */
    V.k = k;
    V.n = n;

    bool opened = overlay_layer_begin(ui, "viewer");
    static vw_paint pd;
    static vw_paint *const pdp = &pd;
    cui_canvas_result res = cui_canvas_ex(ui, "vw", CUI_FILL, CUI_FILL, paint_viewer, &pdp, sizeof pdp,
                                          &(cui_canvas_opts){ .focusable = true, .component_input = true });
    cui_id cid = cui_last_id(ui);
    if (opened) cui_request_component_focus(ui, cid);
    overlay_layer_end(ui);

    cui_rect R = res.rect;
    if (R.w <= 0) R = RECT(0, 0, cui_viewport_size(ui).x, cui_viewport_size(ui).y);
    memset(&pd, 0, sizeof pd);
    pd.mouse = V2(res.rect.x + res.mouse.x, res.rect.y + res.mouse.y);
    pd.hovered = res.hovered;
    pd.wheel = cid ^ 0x76777765u;
    pd.t = (float)g_ui.now;
    bool video = m && m->kind == VM_K_FILE;
    pd.video = video;

    /* 布局 */
    bool strip = n > 1;
    const char *caption = m && m->text && m->text[0] && !video ? m->text : NULL;
    float bottom = (strip ? VW_STRIP_H : 0) + (caption ? VW_CAP_H + (strip ? 0 : 8) : 0);
    cui_rect stage = RECT(R.x, R.y + VW_TOP_H, R.w, MAX(80.0f, R.h - VW_TOP_H - bottom));
    pd.stage = V.stage = stage;
    float x = R.x + R.w - 12 - VW_BTN;
    pd.btn[VB_CLOSE] = RECT(x, R.y + 10, VW_BTN, VW_BTN);
    if (m) {   /* 转发、定位到消息、删除（删除只给单媒体消息）：复用气泡菜单的同一套流程 */
        bool can_del = m->natt == 1 && bridge_can_hide(g_ui.b, m) && !bridge_msg_busy(g_ui.b, m->id);
        if (can_del) {
            x -= VW_BTN + 4;
            pd.btn[VB_DELETE] = RECT(x, R.y + 10, VW_BTN, VW_BTN);
        }
        x -= VW_BTN + 4;
        pd.btn[VB_LOCATE] = RECT(x, R.y + 10, VW_BTN, VW_BTN);
        x -= VW_BTN + 4;
        pd.btn[VB_FORWARD] = RECT(x, R.y + 10, VW_BTN, VW_BTN);
    }
    x -= VW_BTN + 4;
    pd.btn[VB_REVEAL] = RECT(x, R.y + 10, VW_BTN, VW_BTN);
    if (m && !video) {
        x -= VW_BTN + 4;
        pd.btn[VB_COPY] = RECT(x, R.y + 10, VW_BTN, VW_BTN);
    }
    x -= VW_BTN + 4;
    pd.btn[VB_SAVE] = RECT(x, R.y + 10, VW_BTN, VW_BTN);
    if (m && !video) {
        x -= 16 + VW_BTN;
        pd.btn[VB_ZOOM_IN] = RECT(x, R.y + 10, VW_BTN, VW_BTN);
        x -= 56;
        pd.btn[VB_ZOOM_PCT] = RECT(x, R.y + 10, 54, VW_BTN);
        x -= VW_BTN + 2;
        pd.btn[VB_ZOOM_OUT] = RECT(x, R.y + 10, VW_BTN, VW_BTN);
    }
    if (!m) pd.btn[VB_SAVE] = pd.btn[VB_REVEAL] = pd.btn[VB_FORWARD] = pd.btn[VB_LOCATE] = pd.btn[VB_DELETE] = RECT(0, 0, 0, 0);
    pd.has_prev = k > 0 || older;
    pd.has_next = k >= 0 && (k < n - 1 || newer);
    pd.prev = V.prev = pd.has_prev ? RECT(stage.x, stage.y, VW_NAV_W, stage.h) : RECT(0, 0, 0, 0);
    pd.next = V.next = pd.has_next ? RECT(stage.x + stage.w - VW_NAV_W, stage.y, VW_NAV_W, stage.h) : RECT(0, 0, 0, 0);

    /* 图片：原图优先，没到时缩略图 + 转圈 */
    int state = VIEWER_MISSING;
    float iw = 0, ih = 0;
    float sw = MAX(1.0f, stage.w - 48), sh = MAX(1.0f, stage.h - 48);   /* 四周留 24 */
    if (m && !video) {
        int tw = 0, th = 0, ow = 0, oh = 0, ost = IMGCACHE_NONE;
        cui_texture thumb = msg_image_tex(ui, V.room, m, &tw, &th);
        cui_texture orig = 0;
        if (m->att_local) {
            /* 自己发的图：按舞台能显示出的物理像素解码（不是一律 2560），放大后再换成原尺寸解码；都在后台线程，
             * 解码期间沿用已有的（缩略图 / 显示尺寸）画面 */
            int px = vw_local_px(stage.w - 48, stage.h - 48, cui_dpi_scale(ui));
            int ost2 = IMGCACHE_NONE;
            orig = msg_local_thumb_ex(ui, m->att_local, px, &ow, &oh, &ost);
            if (V.v.zoom > 1.0f && px < VW_ORIG_PX) {
                int bw = 0, bh = 0;
                cui_texture big = msg_local_thumb_ex(ui, m->att_local, VW_ORIG_PX, &bw, &bh, &ost2);
                if (big) { orig = big; ow = bw; oh = bh; ost = IMGCACHE_READY; }
            }
        } else if (imgcache_active() && m->att_key && m->att_key[0]) {
            if (strcmp(V.orig_ver, m->att_key) != 0) {
                drop_orig();
                snprintf(V.orig_room, sizeof V.orig_room, "%s", V.room);
                snprintf(V.orig_ver, sizeof V.orig_ver, "%s", m->att_key);
            }
            cc_image_ref ref = { .kind = CC_IMAGE_ATTACHMENT, .owner = V.orig_room, .version = V.orig_ver, .max_px = VW_ORIG_PX };
            orig = imgcache_get(&ref, &ost, &ow, &oh);
            if (ost == IMGCACHE_LOADING) cui_request_wakeup(ui, 1.0f / 30);
        }
        stage_size(m, orig, ow, oh, tw, th, &iw, &ih);
        pd.tex = orig ? orig : thumb;
        state = orig ? VIEWER_ORIGINAL : ost == IMGCACHE_FAILED ? VIEWER_FAILED : VIEWER_LOADING;
        pd.spin = state == VIEWER_LOADING;
        if (state == VIEWER_FAILED) pd.foot = TR(attachDownloadFailed);
        else if (older && tl->loading_older) pd.foot = TR(convLoadingOlder);
        else if (newer && tl->loading_newer) pd.foot = TR(convLoadingNewer);
        if (!pd.tex && state == VIEWER_FAILED) {
            pd.notice = TR(attachViewerUnavailable);
            pd.foot = NULL;
        }
    } else if (m && video) {
        state = VIEWER_VIDEO;
        int tw = 0, th = 0;
        cui_texture thumb = m->att_thumb || m->att_local ? msg_image_tex(ui, V.room, m, &tw, &th) : 0;
        pd.tex = thumb;
        pd.dl_frac = -1;
        /* 本机文件：有就开播，没有先下载（022 T095） */
        const char *vpath = NULL;
        float frac = -1;
        int rc = V.vid_err ? -2 : cp_media_video_path(m, &vpath, &frac);
        if (rc == 0 && !V.vid_tried) {
            V.vid_tried = true;
            if (!mediaplay_open(ui, V.room, m->id, vpath, true, true)) V.vid_err = mediaplay_error() ? mediaplay_error() : PLAT_MEDIA_FAILED;
        }
        bool playing_this = mediaplay_video() && mediaplay_is(V.room, m->id);
        int vw = 0, vh = 0;
        cui_texture vt = playing_this ? mediaplay_texture(&vw, &vh) : 0;
        if (vt && vw > 0 && vh > 0) {
            pd.tex = vt;
            pd.live = true;
            tw = vw;
            th = vh;
        }
        iw = tw > 0 ? (float)tw : m->att_w > 0 ? (float)m->att_w : 16;
        ih = th > 0 ? (float)th : m->att_h > 0 ? (float)m->att_h : 9;
        if (V.vid_err) {
            pd.notice = V.vid_err == PLAT_MEDIA_UNAVAILABLE ? TR(v4AttachMediaPackMissing) : TR(attachPlayFailed);   /* Windows N 版缺媒体功能包 */
            pd.sub = m->fname;
        } else if (rc < 0) {
            pd.notice = TR(attachDownloadFailed);
            pd.sub = m->fname;
        } else if (rc == 1) {
            pd.spin = true;
            pd.dl_frac = frac;
            cui_request_wakeup(ui, 1.0f / 15);
        } else if (playing_this) {
            int ps = mediaplay_state();
            pd.spin = ps == PLAT_PLAYER_LOADING && !pd.live;
            pd.vctl = true;
            pd.vplaying = ps == PLAT_PLAYER_PLAYING;
            int64_t pos = mediaplay_position(), dur = mediaplay_duration();
            if (dur < 0) dur = 0;
            float f = dur > 0 ? (float)((double)pos / (double)dur) : 0;
            if (V.scrub == VS_PROG) {
                f = V.scrub_frac;
                pos = (int64_t)(f * (float)dur);
            }
            pd.vfrac = f < 0 ? 0 : f > 1 ? 1 : f;
            char a[16], b2[16];
            plat_fmt_mmss(pos, a, sizeof a);
            plat_fmt_mmss(dur, b2, sizeof b2);
            snprintf(pd.vtime, sizeof pd.vtime, "%s / %s", a, b2);
            pd.vvolume = mediaplay_volume();
            pd.vmuted = pd.vvolume <= 0.001f;
        }
    } else {
        pd.notice = TR(attachViewerUnavailable);
    }
    V.state = state;
    V.vbar = V.vplay = V.vprog = V.vvolbtn = V.vvol = RECT(0, 0, 0, 0);
    if (pd.vctl) {   /* 视频控制条：舞台底部居中，宽 ≤ 560、高 44 */
        float bw = MIN(560.0f, stage.w - 48), bh = 44;
        cui_rect b = RECT(stage.x + (stage.w - bw) / 2, stage.y + stage.h - 16 - bh, bw, bh);
        pd.vbar = V.vbar = b;
        pd.vplay = V.vplay = RECT(b.x + 4, b.y + 2, 40, 40);
        pd.vvol = V.vvol = RECT(b.x + b.w - 16 - 72, b.y + 12, 72, 20);
        pd.vvolbtn = V.vvolbtn = RECT(pd.vvol.x - 8 - 36, b.y + 4, 36, 36);
        float px0 = pd.vplay.x + pd.vplay.w + 8 + text_w(ui, F_MED, 13, pd.vtime, -1) + 14;
        pd.vprog = V.vprog = RECT(px0, b.y + 12, MAX(20.0f, pd.vvolbtn.x - 10 - px0), 20);
    }

    /* 输入（上一帧的位置）：鼠标坐标是窗口坐标，舞台坐标 = 鼠标 - 舞台左上 - 24 */
    cui_vec2 mp = pd.mouse;
    float ax = mp.x - stage.x - 24, ay = mp.y - stage.y - 24;
    bool zoomable = state == VIEWER_ORIGINAL || state == VIEWER_LOADING || state == VIEWER_FAILED;
    zoomable = zoomable && pd.tex;
    bool act_ok = !overlay_host_busy();
    int hit_btn = -1;
    for (int i = 0; i < VB_COUNT; i++)
        if (pd.btn[i].w > 0 && in_rect(mp, pd.btn[i])) hit_btn = i;
    bool on_vbar = pd.vctl && in_rect(mp, pd.vbar);
    bool in_stage = in_rect(mp, stage) && hit_btn < 0 && !on_vbar;
    bool on_prev = pd.has_prev && in_rect(mp, pd.prev), on_next = pd.has_next && in_rect(mp, pd.next);
    int hit_thumb = -1;

    /* 缩略图条：以当前为中心的一段 */
    if (strip) {
        int cap = (int)((R.w - 32 + VW_THUMB_GAP) / (VW_THUMB_W + VW_THUMB_GAP));
        cap = MAX(1, MIN(cap, VW_THUMBS_MAX));
        int cnt = MIN(cap, n);
        int first = (k >= 0 ? k : 0) - cnt / 2;
        first = MAX(0, MIN(first, n - cnt));
        float total = cnt * VW_THUMB_W + (cnt - 1) * VW_THUMB_GAP;
        float tx0 = R.x + (R.w - total) / 2, ty0 = R.y + R.h - VW_STRIP_H + (VW_STRIP_H - VW_THUMB_H) / 2 - 4;
        pd.cur_thumb = -1;
        for (int i = 0; i < cnt; i++) {
            vm_msg tview;
            const vm_msg *tm = bridge_media_view(&tl->msgs[gal[first + i]], gidx[first + i], &tview);
            cui_rect t = RECT(tx0 + i * (VW_THUMB_W + VW_THUMB_GAP), ty0, VW_THUMB_W, VW_THUMB_H);
            int tw = 0, th = 0;
            cui_texture tt = tm->kind == VM_K_IMAGE || tm->att_thumb ? msg_image_tex(ui, V.room, tm, &tw, &th) : 0;
            pd.thumbs[i] = V.thumbs[i] = t;
            pd.thumb_tex[i] = tw > 0 && th > 0 ? tt : 0;
            pd.thumb_ar[i] = th > 0 ? (float)tw / (float)th : 1;
            pd.thumb_video[i] = tm->kind == VM_K_FILE;
            V.thumb_k[i] = first + i;
            if (first + i == k) pd.cur_thumb = i;
            if (in_rect(mp, t)) hit_thumb = first + i;
        }
        pd.nthumb = V.nthumb = cnt;
    }

    /* 键盘与滚轮 */
    bool esc = overlay_layer_esc(ui);
    if (esc) g_ui.esc_used = true;
    int nav = 0;
    if (act_ok && cui_key_pressed(ui, CUI_KEY_LEFT)) nav = -1;
    if (act_ok && cui_key_pressed(ui, CUI_KEY_RIGHT)) nav = 1;
    if (zoomable && act_ok) {
        if (cui_key_pressed(ui, CUI_KEY_EQUAL)) vw_step(&V.v, 1, iw, ih, sw, sh);
        if (cui_key_pressed(ui, CUI_KEY_MINUS)) vw_step(&V.v, -1, iw, ih, sw, sh);
        if (cui_key_pressed(ui, CUI_KEY_0)) vw_reset(&V.v);
    }
    cui_vec2 wd;
    if (cui_wheel_take(ui, pd.wheel, &wd) && zoomable && act_ok && wd.y != 0) vw_wheel(&V.v, wd.y, ax, ay, iw, ih, sw, sh);

    /* 拖动平移（放大后） */
    bool down = cui_mouse_down(ui, CUI_MOUSE_LEFT);
    if (V.dragging && !down) V.dragging = false;
    if (res.pressed && !V.dragging && down && in_stage && !on_prev && !on_next && act_ok) {
        V.dragging = true;
        V.moved = false;
        V.drag_last = V.press_at = mp;
    }
    if (V.dragging && down) {
        float dx = mp.x - V.drag_last.x, dy = mp.y - V.drag_last.y;
        if (fabsf(mp.x - V.press_at.x) + fabsf(mp.y - V.press_at.y) > 4) V.moved = true;
        if (zoomable && (dx != 0 || dy != 0)) vw_pan(&V.v, dx, dy, iw, ih, sw, sh);
        V.drag_last = mp;
    }
    if (V.dragging && zoomable && V.v.zoom > 1.01f) cui_set_cursor(ui, CUI_CURSOR_MOVE);
    else if (res.hovered && (hit_btn >= 0 || on_prev || on_next || hit_thumb >= 0)) cui_set_cursor(ui, CUI_CURSOR_HAND);

    if (zoomable) vw_clamp(&V.v, iw, ih, sw, sh);
    vw_rect ir = zoomable || state == VIEWER_VIDEO ? vw_image_rect(&V.v, iw, ih, sw, sh) : (vw_rect){ 0, 0, 0, 0 };
    if (state == VIEWER_VIDEO && pd.tex) {   /* 视频封面：只作背景（压暗），不缩放 */
        vw_view z = { 1, 0, 0 };
        ir = vw_image_rect(&z, iw, ih, sw, sh);
    }
    pd.img = V.img = (pd.tex && ir.w > 0) ? RECT(stage.x + 24 + ir.x, stage.y + 24 + ir.y, ir.w, ir.h) : RECT(0, 0, 0, 0);

    /* 按钮 */
    bool have_local = m && bridge_attachment_path(g_ui.b, m);
    pd.btn_on[VB_ZOOM_OUT] = zoomable && vw_percent(&V.v) > (int)(VW_ZOOM_MIN * 100 + 0.5f);
    pd.btn_on[VB_ZOOM_IN] = zoomable && vw_percent(&V.v) < (int)(VW_ZOOM_MAX * 100 + 0.5f);
    pd.btn_on[VB_ZOOM_PCT] = zoomable;
    pd.btn_on[VB_SAVE] = m && m->att_key && m->att_key[0];
    pd.btn_on[VB_COPY] = m && ((m->att_key && m->att_key[0]) || have_local);
    pd.btn_on[VB_REVEAL] = have_local;
    pd.btn_on[VB_FORWARD] = m && bridge_can_forward(g_ui.b, m);
    pd.btn_on[VB_LOCATE] = m != NULL;
    pd.btn_on[VB_DELETE] = m && pd.btn[VB_DELETE].w > 0;
    pd.btn_on[VB_CLOSE] = true;
    memcpy(V.btn, pd.btn, sizeof V.btn);
    snprintf(pd.pct, sizeof pd.pct, "%d%%", vw_percent(&V.v));
    static const ui_msg_id tips[VB_COUNT] = { I18N_v4ViewerZoomOut, I18N_attachViewerZoomFit, I18N_attachViewerZoomIn, I18N_meSave,
                                              I18N_msgactCopyImage, I18N_attachOpenFolder, I18N_msgactForward, I18N_v4ViewerLocate, I18N_v4MsgDelete, I18N_attachPreviewClose };
    if (res.hovered && hit_btn >= 0 && !V.dragging) overlay_tooltip(0x76770000u + (unsigned)hit_btn, pd.btn[hit_btn], ui_tr(tips[hit_btn]));
    if (res.hovered && (on_prev || on_next) && !V.dragging)
        overlay_tooltip(on_prev ? 0x76770100u : 0x76770101u, on_prev ? pd.prev : pd.next, on_prev ? TR(attachViewerPrev) : TR(attachViewerNext));

    /* 文字 */
    if (m) {
        pd.name = sender_name(m, c, &pd.av);
        char line[96];
        TRF(line, attachViewerMeta, UI_ARG_INT("index", k + 1), UI_ARG_INT("total", n), UI_ARG_STR("date", m->time ? m->time : ""),
            UI_ARG_STR("time", ""));
        size_t L = strlen(line);
        while (L > 0 && line[L - 1] == ' ') line[--L] = 0;   /* 只有时间标签（没有单独的日期）：去掉末尾空格 */
        snprintf(pd.meta, sizeof pd.meta, "%s", line);
        pd.caption = caption;
    } else {
        pd.name = c ? c->name : "";
        pd.av = c ? c->av : 1;
        pd.sub = NULL;
    }

    /* 视频控制条：按下进度 / 音量开始拖动，松开时跳转；播放键、音量图标、空格（022 T095） */
    bool scrub_was = V.scrub != VS_NONE;   /* 拖动在本帧松开：这次松开不算点击（松在音量图标上不切静音） */
    if (pd.vctl) {
        bool down_now = cui_mouse_down(ui, CUI_MOUSE_LEFT);
        if (V.scrub == VS_NONE && !V.dragging && res.pressed && down_now && act_ok) {
            if (in_rect(mp, pd.vprog)) V.scrub = VS_PROG;
            else if (in_rect(mp, pd.vvol)) V.scrub = VS_VOL;
        }
        if (V.scrub == VS_PROG) {
            float f = (mp.x - pd.vprog.x) / pd.vprog.w;
            V.scrub_frac = f < 0 ? 0 : f > 1 ? 1 : f;
            pd.vfrac = V.scrub_frac;
            if (!down_now) {
                int64_t d = mediaplay_duration();
                if (d > 0) mediaplay_seek((int64_t)(V.scrub_frac * (float)d));
                V.scrub = VS_NONE;
            }
        } else if (V.scrub == VS_VOL) {
            float f = (mp.x - pd.vvol.x) / pd.vvol.w;
            f = f < 0 ? 0 : f > 1 ? 1 : f;
            mediaplay_set_volume(f);
            pd.vvolume = f;
            pd.vmuted = f <= 0.001f;
            if (!down_now) V.scrub = VS_NONE;
        }
        if (res.hovered && V.scrub == VS_NONE) {
            if (in_rect(mp, pd.vplay)) overlay_tooltip(0x76770200u, pd.vplay, pd.vplaying ? TR(attachViewerPause) : TR(attachPlayStart));
            else if (in_rect(mp, pd.vvolbtn) || in_rect(mp, pd.vvol)) overlay_tooltip(0x76770201u, pd.vvolbtn, TR(attachVolume));
            if (in_rect(mp, pd.vplay) || in_rect(mp, pd.vvolbtn) || in_rect(mp, pd.vprog) || in_rect(mp, pd.vvol)) cui_set_cursor(ui, CUI_CURSOR_HAND);
        }
        if (act_ok && cui_key_pressed(ui, CUI_KEY_SPACE)) mediaplay_toggle();
    }

    /* 点击 */
    bool clicked = res.clicked && act_ok;
    if (clicked && hit_btn >= 0 && pd.btn_on[hit_btn]) {
        if (hit_btn == VB_CLOSE) { pd.hidden = true; cp_viewer_close(); return; }
        if (hit_btn == VB_ZOOM_OUT) vw_step(&V.v, -1, iw, ih, sw, sh);
        else if (hit_btn == VB_ZOOM_IN) vw_step(&V.v, 1, iw, ih, sw, sh);
        else if (hit_btn == VB_ZOOM_PCT) vw_reset(&V.v);
        else if (m && hit_btn == VB_SAVE) cp_att_menu_action(m, MM_SAVE_AS);
        else if (m && hit_btn == VB_COPY) cp_att_menu_action(m, MM_COPY_IMAGE);
        else if (m && hit_btn == VB_REVEAL) cp_att_menu_action(m, MM_REVEAL);
        else if (m && hit_btn == VB_FORWARD) {
            char fid[257];
            snprintf(fid, sizeof fid, "%s", m->id);
            const char *ids[1] = { fid };
            pd.hidden = true;
            cp_viewer_close();   /* 查看器是整窗覆盖层，转发弹窗会被盖住：先收起再打开 */
            cp_open_forward(ids, 1, false);
            return;
        } else if (m && hit_btn == VB_LOCATE) {
            char fid[257];
            snprintf(fid, sizeof fid, "%s", m->id);
            pd.hidden = true;
            cp_viewer_close();   /* 先关查看器再滚到原消息（跳转可能需要加载更早的消息） */
            cp_jump_to(fid);
            return;
        } else if (m && hit_btn == VB_DELETE) {   /* 走气泡菜单“删除”的同一套确认与提交（chat_take_results 按 cp_menu_msg 取） */
            snprintf(cp_menu_msg, sizeof cp_menu_msg, "%s", m->id);
            snprintf(cp_menu_room, sizeof cp_menu_room, "%s", V.room);
            cp_confirm_hide(TAG_HIDE_CONFIRM);
        }
    } else if (clicked && on_vbar && !scrub_was) {
        if (in_rect(mp, pd.vplay)) mediaplay_toggle();
        else if (in_rect(mp, pd.vvolbtn)) {   /* 静音 ↔ 恢复 */
            float v = mediaplay_volume();
            if (v > 0.001f) {
                V.vol_before_mute = v;
                mediaplay_set_volume(0);
            } else mediaplay_set_volume(V.vol_before_mute > 0.001f ? V.vol_before_mute : 1.0f);
        }
    } else if (clicked && hit_thumb >= 0 && hit_thumb != k) {
        go_to(&tl->msgs[gal[hit_thumb]], gidx[hit_thumb]);
    } else if (clicked && (on_prev || on_next)) {
        nav = on_prev ? -1 : 1;
    } else if (clicked && in_stage && !V.moved) {
        int cnt = ui_click_count(g_ui.now, mp, &V.click_t, &V.click_pos, &V.click_n);
        bool on_img = pd.img.w > 0 && in_rect(mp, pd.img);
        if (on_img && pd.vctl) mediaplay_toggle();   /* 点视频画面：播放 / 暂停 */
        else if (on_img && zoomable && cnt == 2) vw_double(&V.v, ax, ay, iw, ih, sw, sh);
        else if (!on_img && cnt == 1) { pd.hidden = true; cp_viewer_close(); return; }   /* 点图片外的空白处：关闭（设计稿点遮罩关闭） */
    }
    if (clicked) V.moved = false;
    if (nav && k >= 0) {
        int to = vw_nav(k, n, nav);
        if (to != k) go_to(&tl->msgs[gal[to]], gidx[to]);
        else if (nav < 0 && older && !tl->loading_older) bridge_load_older(g_ui.b);   /* 翻到后再按一次进到更早的那张 */
        else if (nav > 0 && newer && !tl->loading_newer) bridge_load_newer(g_ui.b);   /* 同理向后：到了再按一次进到更新的那张 */
    }
    if (esc) { pd.hidden = true; cp_viewer_close(); return; }
    if (V.open) {
        /* 查看器静止时不再每帧重绘（022 性能）：只在转圈 / 拖动 / 进度拖动 / 视频非暂停时逐帧；可见状态变了再补一帧（输入用上一帧布局）。
         * 缩略图还在解码、更早 / 更新的消息还在加载时按 1/15 秒轮询（完成没有别的唤醒）。 */
        bool vid_busy = pd.vctl && (mediaplay_state() != PLAT_PLAYER_PAUSED || V.scrub != VS_NONE);
        if (scrub_was && V.scrub == VS_NONE) V.busy_until = g_ui.now + 0.6;
        bool busy = pd.spin || V.dragging || vid_busy || g_ui.now < V.busy_until;
        ov_sig sg = { .kind = 1, .a = k, .b = V.idx, .c = state, .x = V.v.zoom, .y = V.v.px, .z = V.v.py, .u = mp.x, .v = mp.y,
                      .flags = (V.dragging ? 1u : 0u) | (V.scrub != VS_NONE ? 2u : 0u) | (res.hovered ? 4u : 0u) | (pd.vplaying ? 8u : 0u) };
        bool changed = !ov_sig_equal(&sg, &V.sig);
        V.sig = sg;
        bool thumbs_wait = false;
        for (int i = 0; i < pd.nthumb; i++) {
            const vm_msg *tm = &tl->msgs[gal[V.thumb_k[i]]];
            if (!pd.thumb_tex[i] && (tm->kind == VM_K_IMAGE || tm->att_thumb)) thumbs_wait = true;
        }
        if (thumbs_wait || (older && tl->loading_older) || (newer && tl->loading_newer)) cui_request_wakeup(ui, 1.0f / 15);
        if (ov_redraw_gate(busy, changed, &V.redraw_settle)) CHATLY_REDRAW(ui, "chat_viewer.open");
    }
}

/* ---- 测试与截图用 ---- */
bool page_chat_viewer_open(void) { return V.open; }
const char *page_chat_viewer_msg(void) { return V.open ? V.id : ""; }
int page_chat_viewer_state(void) { return V.open ? V.state : VIEWER_CLOSED; }
int page_chat_viewer_percent(void) { return vw_percent(&V.v); }
int page_chat_viewer_index(int *n) {
    if (n) *n = V.n;
    return V.open ? V.k : -1;
}
void page_chat_viewer_pan(float *px, float *py) {
    *px = V.v.px;
    *py = V.v.py;
}
const char *page_chat_viewer_pending(void) { return V.orig_ver; }
bool chat_debug_viewer_rect(const char *what, cui_rect *out) {
    static const char *const names[VB_COUNT] = { "zoom_out", "zoom_pct", "zoom_in", "save", "copy", "reveal", "forward", "locate", "delete", "close" };
    cui_rect r = RECT(0, 0, 0, 0);
    for (int i = 0; i < VB_COUNT; i++)
        if (strcmp(what, names[i]) == 0) r = V.btn[i];
    if (strcmp(what, "prev") == 0) r = V.prev;
    if (strcmp(what, "next") == 0) r = V.next;
    if (strcmp(what, "stage") == 0) r = V.stage;
    if (strcmp(what, "image") == 0) r = V.img;
    if (strcmp(what, "vbar") == 0) r = V.vbar;   /* 视频控制条（022 T095） */
    if (strcmp(what, "vplay") == 0) r = V.vplay;
    if (strcmp(what, "vprog") == 0) r = V.vprog;
    if (strcmp(what, "vvolbtn") == 0) r = V.vvolbtn;
    if (strcmp(what, "vvol") == 0) r = V.vvol;
    if (strncmp(what, "thumb", 5) == 0) {
        int i = atoi(what + 5);
        for (int j = 0; j < V.nthumb; j++)
            if (V.thumb_k[j] == i) r = V.thumbs[j];
    }
    if (out) *out = r;
    return V.open && r.w > 0;
}
/* 按消息 id 打开（无头场景用：消息不在可见区时也能开）；不可查看返回 false */
bool page_chat_open_viewer(const char *id) {
    const vm_timeline *tl = bridge_timeline(g_ui.b);
    for (int i = 0; tl && id && i < tl->count; i++)
        if (tl->msgs[i].id && strcmp(tl->msgs[i].id, id) == 0 && viewable(&tl->msgs[i])) {
            cp_viewer_open(&tl->msgs[i], 0);
            return V.open;
        }
    return false;
}
