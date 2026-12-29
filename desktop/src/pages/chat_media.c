/* 会话页：语音消息与视频播放（022 T095）。
 *
 * 语音气泡（设计稿 render.js .voice）：播放 / 暂停圆按钮、34 根波形（按附件 key 的固定柱高，同 iOS V4VoiceWaveform；
 * 已播放部分为实色）、时长（播放中为“进度 / 总长”）；点波形跳到该位置。同一时间只放一条（ui/mediaplay.c），开新的、
 * 换会话、换账号都停掉旧的。收到的语音先下载到账号临时目录 attach-tmp/<账号>/media/<key 摘要>/（bridge_download，
 * BRIDGE_DL_THEN_PLAY 不提示），下载期间按钮转圈，完成后自动开始；自己刚录、还在上传的直接放本机文件。
 *
 * 录音（设计稿 chat.js recBar）：输入框为空时发送位是麦克风。按下开始录（AAC-LC 44.1 kHz 单声道 M4A，同移动端）：
 * 短按松开（< PLAT_VOICE_HOLD_MS）进入免按录音，显示录音条（删除、红点、计时 m:ss,d、实时波形、“Esc 取消 · Enter 发送”、
 * 发送）；按住超过它再松开即发送，松开时拖离按钮超过 PLAT_VOICE_CANCEL_PX 为取消。最长 60 秒到点自动发送，不足 1 秒丢弃
 * 并提示（同 iOS）。发送走 bridge_send_files（单个 m4a、没有正文：核心按 audio 发，时长由平台层 probe 给出）；录音时的
 * 引用回复一并带上。换会话、换账号、会话不能发附件时取消并删掉文件。
 *
 * 视频：查看器（chat_viewer.c）经 cp_media_video_path 取本机文件（没有就同样下载到临时目录），再用 mediaplay 播放。 */
#include "chat_internal.h"
#include "bridge_asr.h"
#include "ui/mediaplay.h"
#include "platform/media.h"

#include <math.h>

static const char *asr_ui_lang_tag(void) {
    switch (ui_i18n_lang()) {
    case UI_LANG_ZH: return "zh-Hans";
    case UI_LANG_ZH_HANT: return "zh-Hant";
    case UI_LANG_ES: return "es";
    case UI_LANG_JA: return "ja";
    case UI_LANG_DE: return "de";
    case UI_LANG_FR: return "fr";
    case UI_LANG_RU: return "ru";
    case UI_LANG_HI: return "hi";
    default: return "en";
    }
}

static const char *voice_asr_key(const vm_msg *m) {
    if (m->att_key && m->att_key[0]) return m->att_key;
    return m->local_id && m->local_id[0] ? m->local_id : m->id;
}

static unsigned hash32(const char *s) {
    unsigned h = 2166136261u;
    for (; s && *s; s++) h = (h ^ (unsigned char)*s) * 16777619u;
    return h;
}

/* ---- 取本机文件：已有直接用，没有就下载到临时目录 ---- */
static struct {
    bool on;
    char room[257], id[257];
    bool video;
} pend;
static struct {
    bool on;
    char room[257], id[257], key[257];
} pend_asr;

static bool msg_is(const vm_msg *m, const char *id) {
    return m && id && id[0] && ((m->id && strcmp(m->id, id) == 0) || (m->local_id && strcmp(m->local_id, id) == 0));
}
static const vm_msg *find_msg(const char *id) {
    const vm_timeline *tl = bridge_timeline(g_ui.b);
    for (int i = 0; tl && i < tl->count; i++)
        if (msg_is(&tl->msgs[i], id)) return &tl->msgs[i];
    return NULL;
}
/* 消息的稳定标识：自己的待发行发出去后 id 会换，用本地 ID */
static const char *msg_key(const vm_msg *m) { return m->local_id && m->local_id[0] ? m->local_id : m->id; }

/* 0 已有（*path），1 下载中（已开始或在途），-1 失败 */
static int ensure_file(const vm_msg *m, bool video, const char **path) {
    *path = bridge_attachment_path(g_ui.b, m);
    if (*path && plat_file_kind(*path, NULL) == PLAT_FILE_REGULAR) return 0;
    *path = NULL;
    const bridge_dl *dl = bridge_download_state(g_ui.b, m);
    if (dl && dl->state == BRIDGE_DL_RUNNING) return 1;
    if (!m->att_key || !m->att_key[0]) return -1;
    char dir[1100], sub[1200], name[256], dest[1500];
    if (bridge_auto_download_dest(g_ui.b, m, true, dest, sizeof dest)) {
        if (!bridge_download(g_ui.b, m->id, dest, BRIDGE_DL_THEN_PLAY)) return -1;
        return 1;
    }
    if (!cp_att_tmp_dir("media", dir, sizeof dir)) return -1;
    snprintf(sub, sizeof sub, "%s/%08x", dir, hash32(m->att_key));
    bridge_safe_file_name(m->fname, video ? "video.mp4" : "voice.m4a", name, sizeof name);
    snprintf(dest, sizeof dest, "%s/%s", sub, name);
    if (!plat_mkdirs(sub) || !bridge_download(g_ui.b, m->id, dest, BRIDGE_DL_THEN_PLAY)) return -1;
    return 1;
}

int cp_media_video_path(const vm_msg *m, const char **path, float *frac) {
    if (frac) *frac = -1;
    int rc = ensure_file(m, true, path);
    if (rc == 1) {
        const bridge_dl *dl = bridge_download_state(g_ui.b, m);
        if (dl && frac && dl->total > 0) *frac = (float)((double)dl->done / (double)dl->total);
        if (dl && dl->state == BRIDGE_DL_FAILED) return -1;
    }
    return rc;
}

static void play_error_toast(int err) {
    /* Windows N 版缺媒体功能包（PLAT_MEDIA_UNAVAILABLE）：说明要装什么，其余按播放失败 */
    overlay_toast(err == PLAT_MEDIA_UNAVAILABLE ? TR(v4AttachMediaPackMissing) : TR(attachPlayFailed), 0);
}

static void start_voice(cui_ctx *ui, const vm_msg *m, float seek_frac) {
    const char *room = bridge_current_room(g_ui.b);
    const char *path = NULL;
    int rc = ensure_file(m, false, &path);
    if (rc < 0) {
        overlay_toast(TR(attachDownloadFailed), 0);
        return;
    }
    if (rc == 1) {   /* 下载完自动开始 */
        mediaplay_close();
        pend.on = true;
        pend.video = false;
        snprintf(pend.room, sizeof pend.room, "%s", room ? room : "");
        snprintf(pend.id, sizeof pend.id, "%s", msg_key(m));
        return;
    }
    pend.on = false;
    if (!mediaplay_open(ui, room, msg_key(m), path, false, true)) {
        play_error_toast(mediaplay_error());
        return;
    }
    if (seek_frac > 0) {
        int64_t d = mediaplay_duration();
        if (d > 0) mediaplay_seek((int64_t)(seek_frac * (float)d));
    }
}

void cp_voice_fill(mlay_t *L) {
    const vm_msg *m = L->m;
    if (m->kind != VM_K_VOICE) return;
    plat_voice_bars(m->att_key && m->att_key[0] ? m->att_key : msg_key(m), L->voice_bars);
    const char *room = bridge_current_room(g_ui.b);
    const char *k = msg_key(m);
    L->voice_st = VOICE_IDLE;
    L->voice_frac = 0;
    L->voice_label[0] = 0;
    if (pend.on && !pend.video && room && strcmp(pend.room, room) == 0 && strcmp(pend.id, k) == 0) L->voice_st = VOICE_LOADING;
    else if (mediaplay_is(room, k)) {
        int st = mediaplay_state();
        L->voice_st = st == PLAT_PLAYER_PLAYING ? VOICE_PLAYING : st == PLAT_PLAYER_LOADING ? VOICE_LOADING : VOICE_PAUSED;
        int64_t pos = mediaplay_position(), dur = mediaplay_duration();
        if (dur > 0) {
            L->voice_frac = (float)((double)pos / (double)dur);
            if (L->voice_frac > 1) L->voice_frac = 1;
            char a[16], b[16];
            plat_fmt_mmss(pos, a, sizeof a);
            plat_fmt_mmss(dur, b, sizeof b);
            snprintf(L->voice_label, sizeof L->voice_label, "%s / %s", a, b);
        }
    }
}

bool cp_voice_click(cui_ctx *ui, const mlay_t *L, const cui_canvas_result *res) {
    const vm_msg *m = L->m;
    if (m->kind != VM_K_VOICE || m->deleted) return false;
    cui_rect vb = voice_btn_rect(L), wr = voice_wave_rect(L);
    cui_rect ar = voice_asr_rect(L), cr = voice_copy_rect(L);
    bool on_btn = vb.w > 0 && in_rect(res->mouse, vb);
    bool on_wave = wr.w > 0 && in_rect(res->mouse, wr);
    bool on_asr = ar.w > 0 && in_rect(res->mouse, ar);
    bool on_copy = cr.w > 0 && in_rect(res->mouse, cr);
    if (!on_btn && !on_wave && !on_asr && !on_copy) return false;
    if (res->hovered) {
        cui_set_cursor(ui, CUI_CURSOR_HAND);
        if (on_btn) {
            bool playing = L->voice_st == VOICE_PLAYING;
            overlay_tooltip(0x766f6900u ^ (unsigned)hash32(m->id), RECT(res->rect.x + vb.x, res->rect.y + vb.y, vb.w, vb.h),
                            playing ? TR(attachViewerPause) : TR(attachPlayStart));
        }
    }
    if (!res->clicked) return false;
    const char *room = bridge_current_room(g_ui.b);
    const char *k = msg_key(m);
    const char *akey = voice_asr_key(m);
    if (on_copy) {
        const bridge_asr_item *it = bridge_asr_get(g_ui.b, akey);
        if (it && it->state == BRIDGE_ASR_DONE && it->text[0]) {
            ed_clipboard clip = ui_clipboard(ui);
            if (clip.set_text) clip.set_text(clip.user, it->text);
            overlay_toast(TR(v4VoiceTranscriptCopied), 0);
            return true;
        }
        on_asr = true; /* 错误态点「重试」复用转文字入口 */
    }
    if (on_asr) {
        const bridge_asr_item *it = bridge_asr_get(g_ui.b, akey);
        if ((it && it->state == BRIDGE_ASR_DONE && it->text[0]) || bridge_asr_has_cached(g_ui.b, akey)) {
            bridge_asr_toggle_or_start(g_ui.b, akey, NULL, asr_ui_lang_tag());
            return true;
        }
        const char *path = NULL;
        int rc = ensure_file(m, false, &path);
        if (rc < 0) {
            bridge_asr_set_loading_audio(g_ui.b, akey, false, TR(attachDownloadFailed));
            return true;
        }
        if (rc == 1) {
            pend_asr.on = true;
            snprintf(pend_asr.room, sizeof pend_asr.room, "%s", room ? room : "");
            snprintf(pend_asr.id, sizeof pend_asr.id, "%s", k ? k : "");
            snprintf(pend_asr.key, sizeof pend_asr.key, "%s", akey ? akey : "");
            bridge_asr_set_loading_audio(g_ui.b, akey, true, NULL);
            return true;
        }
        bridge_asr_toggle_or_start(g_ui.b, akey, path, asr_ui_lang_tag());
        return true;
    }
    if (on_btn) {
        if (mediaplay_is(room, k)) mediaplay_toggle();
        else if (pend.on && strcmp(pend.id, k) == 0) pend.on = false;   /* 下载中再点：不等了（下载照常完成） */
        else start_voice(ui, m, 0);
        return true;
    }
    float f = (res->mouse.x - wr.x) / wr.w;
    f = f < 0 ? 0 : f > 1 ? 1 : f;
    if (mediaplay_is(room, k)) {
        int64_t d = mediaplay_duration();
        if (d > 0) mediaplay_seek((int64_t)(f * (float)d));
    } else start_voice(ui, m, f);
    return true;
}

/* ---- 录音 ---- */
static struct {
    bool on, holding;
    plat_recorder *r;
    char path[1400];
    char room[257], self[257], quote[257];
    cui_vec2 press_at;
    double press_t;
    plat_rec_wave wave;
    bool focus;   /* 录音条要焦点（输入框的编辑器有焦点时会收走回车） */
} R;
static cui_rect dbg_rec[3];   /* 删除、发送、录音条 */

bool cp_rec_active(void) { return R.on; }

static void rec_end(bool send) {
    if (!R.on) return;
    const media_backend *be = media_be();
    if (!send) {
        be->rec_cancel(R.r);
        remove(R.path);
    } else {
        int64_t d = 0;
        int rc = be->rec_stop(R.r, &d);
        const char *room = bridge_current_room(g_ui.b);
        if (rc != PLAT_MEDIA_OK) {
            overlay_toast(TR(voiceIssueFinishFailed), 0);
            remove(R.path);
        } else if (plat_vrec_finish(d) == PLAT_VREC_CANCEL) {
            overlay_toast(TR(voiceIssueTooShort), 0);
            remove(R.path);
        } else if (!room || strcmp(room, R.room) != 0) {
            remove(R.path);
        } else {
            const char *paths[1] = { R.path };
            bool quoted = R.quote[0] && cp_quote_id[0] && strcmp(cp_quote_id, R.quote) == 0;
            if (!bridge_send_files(g_ui.b, paths, 1, NULL, R.quote[0] ? R.quote : NULL, false)) {
                overlay_toast(TR(attachUnavailable), 0);
                remove(R.path);
            } else if (quoted) cp_quote_clear();
        }
    }
    bool was_locked = !R.holding;
    memset(&R, 0, sizeof R);
    if (was_locked) cp_want_focus = true;   /* 焦点还给输入框 */
}
void cp_rec_cancel(void) { rec_end(false); }

void cp_rec_press(cui_ctx *ui, cui_rect btn) {
    (void)ui;
    if (R.on) return;
    if (!bridge_can_attach(g_ui.b)) {
        overlay_toast(TR(attachUnavailable), 0);
        return;
    }
    const media_backend *be = media_be();
    int perm = be->mic_permission();
    if (perm == PLAT_MIC_UNKNOWN) {   /* 系统弹授权框；授权后再按一次 */
        be->mic_request();
        return;
    }
    if (perm == PLAT_MIC_DENIED) {
        overlay_toast(TR(voiceIssuePermissionDenied), 0);
        return;
    }
    char dir[1100];
    if (!cp_att_tmp_dir("voice", dir, sizeof dir) || !plat_mkdirs(dir)) {
        overlay_toast(TR(voiceIssueStartFailed), 0);
        return;
    }
    memset(&R, 0, sizeof R);
    snprintf(R.path, sizeof R.path, "%s/voice-%lld.m4a", dir, (long long)time(NULL) * 1000 + (long long)(fmod(g_ui.now, 1.0) * 1000.0));
    int err = PLAT_MEDIA_FAILED;
    plat_recorder *r = be->rec_start(R.path, &err);
    if (!r) {
        overlay_toast(err == PLAT_MEDIA_DENIED ? TR(voiceIssuePermissionDenied)
                      : err == PLAT_MEDIA_NO_DEVICE ? TR(voiceIssueNoInputDevice) : TR(voiceIssueStartFailed), 0);
        R.path[0] = 0;
        return;
    }
    mediaplay_close();   /* 录音时不放 */
    pend.on = false;
    const char *room = bridge_current_room(g_ui.b), *self = bridge_self_id(g_ui.b);
    R.on = R.holding = R.focus = true;
    R.r = r;
    snprintf(R.room, sizeof R.room, "%s", room ? room : "");
    snprintf(R.self, sizeof R.self, "%s", self ? self : "");
    if (cp_quote_id[0] && cp_same_room(cp_quote_room)) snprintf(R.quote, sizeof R.quote, "%s", cp_quote_id);
    R.press_at = V2(btn.x + btn.w / 2, btn.y + btn.h / 2);
    R.press_t = g_ui.now;
}

static void rec_tick(cui_ctx *ui) {
    if (!R.on) return;
    const char *room = bridge_current_room(g_ui.b), *self = bridge_self_id(g_ui.b);
    if (!room || strcmp(room, R.room) != 0 || strcmp(self ? self : "", R.self) != 0 || !bridge_can_attach(g_ui.b)) {
        rec_end(false);   /* 换会话 / 换账号 / 不能再发：丢弃 */
        return;
    }
    const media_backend *be = media_be();
    if (R.holding && !cui_mouse_down(ui, CUI_MOUSE_LEFT)) {
        cui_vec2 mp = cui_mouse_pos(ui);
        float dx = mp.x - R.press_at.x, dy = mp.y - R.press_at.y;
        int act = plat_vrec_release((int64_t)((g_ui.now - R.press_t) * 1000.0), sqrtf(dx * dx + dy * dy));
        if (act == PLAT_VREC_LOCK) R.holding = false;
        else {
            rec_end(act == PLAT_VREC_SEND);
            return;
        }
    }
    int64_t el = be->rec_elapsed(R.r);
    plat_rec_wave_push(&R.wave, el, be->rec_level(R.r));
    if (el >= PLAT_VOICE_MAX_MS) {   /* 到 60 秒自动发送（同移动端） */
        rec_end(true);
        return;
    }
    cui_request_wakeup(ui, 1.0f / 30);
}

typedef struct { cui_vec2 mouse; bool hovered; char time[24]; plat_rec_wave wave; bool blink; } recbar_data;
static void paint_recbar(cui_ctx *ui, cui_rect r, void *user) {
    const recbar_data *d = user;
    cui_draw_shadow(ui, r, CUI_CORNERS(18), 2, 0, V2(0, 1), P.shadow);
    cui_draw_rect(ui, r, CUI_CORNERS(18), P.bubble_in);
    cui_rect x = RECT(r.x + 5, r.y + 5, 40, 40);
    bool hx = d->hovered && in_rect(d->mouse, RECT(5, 5, 40, 40));
    if (hx) cui_draw_circle(ui, V2(x.x + 20, x.y + 20), 20, cui_alpha(P.danger, 0.1f));
    icon_c(ui, "trash", x, 22, P.danger);
    float cx = r.x + 55;
    if (d->blink) cui_draw_circle(ui, V2(cx + 5, r.y + 25), 5, P.danger);
    draw_str(ui, F_MED, 15, cx + 20, r.y + 15, 20, P.text, d->time, -1);
    const char *hint = TR(v4VoiceHint);
    float hw = text_w(ui, F_REG, 12, hint, -1);
    draw_str(ui, F_REG, 12, r.x + r.w - 14 - hw, r.y + 17, 16, P.text3, hint, -1);
    /* 波形：右对齐，最新在右；高 3 + 音量 × 20 */
    float wx1 = r.x + r.w - 14 - hw - 12, wx0 = cx + 20 + 62;
    int n = d->wave.n;
    for (int i = 0; i < n; i++) {
        float bx = wx1 - (float)(n - i) * 5;
        if (bx < wx0) continue;
        float h = 3 + d->wave.v[i] * 20;
        cui_draw_rect(ui, RECT(bx, r.y + 25 - h / 2, 3, h), CUI_CORNERS(1.5f), P.accent);
    }
}
static void rec_transcribe(void) {
    if (!R.on) return;
    const media_backend *be = media_be();
    int64_t d = 0;
    int rc = be->rec_stop(R.r, &d);
    const char *room = bridge_current_room(g_ui.b);
    if (rc != PLAT_MEDIA_OK) {
        overlay_toast(TR(voiceIssueFinishFailed), 0);
        remove(R.path);
    } else if (plat_vrec_finish(d) == PLAT_VREC_CANCEL) {
        overlay_toast(TR(voiceIssueTooShort), 0);
        remove(R.path);
    } else if (!room || strcmp(room, R.room) != 0) {
        remove(R.path);
    } else if (!bridge_asr_composer_start(g_ui.b, R.path, asr_ui_lang_tag())) {
        overlay_toast(TR(voiceIssueFinishFailed), 0);
        remove(R.path);
    }
    bool was_locked = !R.holding;
    memset(&R, 0, sizeof R);
    if (was_locked) cp_want_focus = true;
}

static void paint_recasr(cui_ctx *ui, cui_rect r, void *user) {
    const hover_data *d = user;
    cui_color bg = d->hovered ? cui_alpha(P.accent, 0.22f) : cui_alpha(P.accent, 0.12f);
    cui_draw_circle(ui, V2(r.x + r.w / 2, r.y + r.h / 2), 23, bg);
    icon_c(ui, "translate", r, 21, P.accent);
}

static void paint_recsend(cui_ctx *ui, cui_rect r, void *user) {
    const hover_data *d = user;
    cui_draw_circle(ui, V2(r.x + r.w / 2, r.y + r.h / 2), 25, d->hovered ? cui_mix(P.accent, CUI_RGB(0x000000), 0.08f) : P.accent);
    icon_c(ui, "send", r, 24, CUI_RGB(0xffffff));
}

/* 录音条：替换输入框与发送按钮（同一行，高 50） */
void cp_build_rec_bar(cui_ctx *ui) {
    static recbar_data rd;
    plat_fmt_rec(media_be()->rec_elapsed(R.r), rd.time, sizeof rd.time);
    rd.wave = R.wave;
    rd.blink = fmod(g_ui.now, 1.0) < 0.6;
    cui_canvas_result res = cui_canvas_ex(ui, "recbar", CUI_FILL, CUI_PX(50), paint_recbar, &rd, sizeof rd,
                                          &(cui_canvas_opts){ .focusable = true, .component_input = true });
    if (R.focus) {   /* 从输入框拿走焦点：回车、Esc 归录音条 */
        cui_request_component_focus(ui, cui_last_id(ui));
        R.focus = false;
    }
    rd.mouse = res.mouse;
    rd.hovered = res.hovered;
    dbg_rec[0] = RECT(res.rect.x + 5, res.rect.y + 5, 40, 40);
    dbg_rec[2] = res.rect;
    bool on_x = in_rect(res.mouse, RECT(5, 5, 40, 40));
    if (res.hovered && on_x) {
        cui_set_cursor(ui, CUI_CURSOR_HAND);
        overlay_tooltip(0x72656301u, dbg_rec[0], TR(voiceCancel));
    }
    bool show_asr = !R.holding && bridge_asr_enabled(g_ui.b);
    cui_canvas_result ar = { 0 };
    if (show_asr) {
        static hover_data ad;
        ar = cui_canvas(ui, "recasr", CUI_PX(46), CUI_PX(50), paint_recasr, &ad, sizeof ad);
        ad.mouse = ar.mouse;
        ad.hovered = ar.hovered;
        if (ar.hovered) {
            cui_set_cursor(ui, CUI_CURSOR_HAND);
            overlay_tooltip(0x72656303u, ar.rect, TR(v4VoiceTranscribeTip));
        }
    }
    static hover_data sd;
    cui_canvas_result sr = cui_canvas(ui, "recsend", CUI_PX(50), CUI_PX(50), paint_recsend, &sd, sizeof sd);
    sd.mouse = sr.mouse;
    sd.hovered = sr.hovered;
    dbg_rec[1] = sr.rect;
    if (sr.hovered) overlay_tooltip(0x72656302u, sr.rect, TR(voiceStop));
    if (R.holding) return;   /* 按住录音：松开时由 rec_tick 决定 */
    bool act_ok = !overlay_host_busy();
    if (act_ok && res.clicked && on_x) rec_end(false);
    else if (act_ok && show_asr && ar.clicked) rec_transcribe();
    else if (act_ok && sr.clicked) rec_end(true);
    else if (act_ok && !g_ui.esc_used && cui_key_pressed(ui, CUI_KEY_ESCAPE)) {
        g_ui.esc_used = true;
        rec_end(false);
    } else if (act_ok && cui_key_pressed(ui, CUI_KEY_ENTER)) rec_end(true);
}

typedef struct { char label[160]; float progress; bool show_bar; } asr_bar_data;
static void paint_asr_bar(cui_ctx *ui, cui_rect r, void *user) {
    const asr_bar_data *d = user;
    cui_rect pill = RECT(r.x + 14, r.y + 2, MIN(r.w - 28, 320.0f), 28);
    cui_draw_shadow(ui, pill, CUI_CORNERS(14), 2, 0, V2(0, 1), P.shadow);
    cui_draw_rect(ui, pill, CUI_CORNERS(14), P.bubble_in);
    icon_at(ui, "translate", pill.x + 10, pill.y + 6, 16, P.accent);
    draw_line_ell(ui, F_MED, 12, pill.x + 30, pill.y + 6, 16, P.text2, d->label, pill.w - 42);
    if (d->show_bar) {
        cui_rect bar = RECT(pill.x + 12, pill.y + pill.h - 4, pill.w - 24, 2.5f);
        cui_draw_rect(ui, bar, CUI_CORNERS(1.25f), cui_alpha(P.accent, 0.2f));
        if (d->progress > 0) cui_draw_rect(ui, RECT(bar.x, bar.y, bar.w * MIN(d->progress, 1.0f), bar.h), CUI_CORNERS(1.25f), P.accent);
    }
}

void cp_build_asr_bar(cui_ctx *ui, float wrap_w) {
    const bridge_asr_composer *cs = bridge_asr_composer_state(g_ui.b);
    if (!cs || !cs->busy) return;
    static asr_bar_data bd;
    int pct = (int)(cs->progress * 100.0f + 0.5f);
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    if (cs->stage == BRIDGE_ASR_DOWNLOADING_RUNTIME) {
        TRF(bd.label, v4VoiceDownloadingRuntime, UI_ARG_INT("pct", pct));
        bd.show_bar = true;
    } else if (cs->stage == BRIDGE_ASR_DOWNLOADING_PACK) {
        TRF(bd.label, v4VoiceDownloadingPack, UI_ARG_STR("pack", cs->pack_label[0] ? cs->pack_label : ""), UI_ARG_INT("pct", pct));
        bd.show_bar = true;
    } else {
        snprintf(bd.label, sizeof bd.label, "%s", TR(v4VoiceTranscribing));
        bd.show_bar = false;
    }
    bd.progress = cs->progress;
    cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_CENTER) {
        cui_row(ui, .width = CUI_PX(wrap_w), .height = CUI_PX(34)) {
            cui_canvas(ui, "asrbar", CUI_FILL, CUI_PX(34), paint_asr_bar, &bd, sizeof bd);
        }
    }
}

/* ---- 每帧 ---- */
static char last_room[257], last_self[257];
void cp_media_frame(cui_ctx *ui) {
    const char *room = bridge_current_room(g_ui.b), *self = bridge_self_id(g_ui.b);
    if (strcmp(room ? room : "", last_room) != 0 || strcmp(self ? self : "", last_self) != 0) {   /* 换会话 / 换账号：停 */
        snprintf(last_room, sizeof last_room, "%s", room ? room : "");
        snprintf(last_self, sizeof last_self, "%s", self ? self : "");
        mediaplay_close();
        pend.on = false;
        pend_asr.on = false;
    }
    if (pend.on) {   /* 语音下载完：开始放 */
        const vm_msg *m = find_msg(pend.id);
        const bridge_dl *dl = m ? bridge_download_state(g_ui.b, m) : NULL;
        if (!m || !dl) pend.on = false;   /* 消息没了 / 下载被取消 */
        else if (dl->state == BRIDGE_DL_FAILED) {
            pend.on = false;
            overlay_toast(TR(attachDownloadFailed), 0);
        } else if (dl->state == BRIDGE_DL_DONE) {
            pend.on = false;
            start_voice(ui, m, 0);
        } else cui_request_wakeup(ui, 1.0f / 15);
    }
    if (pend_asr.on) {   /* 语音下载完：启动离线转文字（不自动播放） */
        const vm_msg *m = find_msg(pend_asr.id);
        const bridge_dl *dl = m ? bridge_download_state(g_ui.b, m) : NULL;
        if (!m || !dl) {
            bridge_asr_set_loading_audio(g_ui.b, pend_asr.key, false, NULL);
            pend_asr.on = false;
        } else if (dl->state == BRIDGE_DL_FAILED) {
            bridge_asr_set_loading_audio(g_ui.b, pend_asr.key, false, TR(attachDownloadFailed));
            pend_asr.on = false;
        } else if (dl->state == BRIDGE_DL_DONE) {
            const char *path = bridge_attachment_path(g_ui.b, m);
            char key_copy[257];
            snprintf(key_copy, sizeof key_copy, "%s", pend_asr.key);
            pend_asr.on = false;
            if (path && path[0]) bridge_asr_toggle_or_start(g_ui.b, key_copy, path, asr_ui_lang_tag());
            else bridge_asr_set_loading_audio(g_ui.b, key_copy, false, TR(attachDownloadFailed));
        } else cui_request_wakeup(ui, 1.0f / 15);
    }
    bool comp_ok = false;
    char comp_txt[4096];
    if (bridge_asr_composer_take_result(g_ui.b, &comp_ok, comp_txt, sizeof comp_txt)) {
        if (comp_ok && comp_txt[0] && cp_composer_ready) {
            int cur_len = editor_len(&cp_composer.ed);
            if (cur_len > 0) {
                char merged[4200];
                snprintf(merged, sizeof merged, "%s %s", editor_text(&cp_composer.ed), comp_txt);
                editor_replace(&cp_composer.ed, 0, cur_len, merged);
            } else {
                editor_replace(&cp_composer.ed, 0, 0, comp_txt);
            }
            ed_view_touch(&cp_composer);
            cp_composer.ver++;
            cp_composer.follow = true;
            cp_want_focus = true;
        } else {
            overlay_toast(comp_txt[0] ? comp_txt : TR(voiceIssueFinishFailed), 0);
        }
    }
    rec_tick(ui);
    mediaplay_frame(ui);
}

/* ---- 测试与截图用 ---- */
bool chat_debug_rec_rect(int which, cui_rect *out) {
    if (which < 0 || which > 2 || !R.on) return false;
    if (out) *out = dbg_rec[which];
    return dbg_rec[which].w > 0;
}
bool page_chat_rec_active(void) { return R.on; }
bool page_chat_rec_holding(void) { return R.on && R.holding; }
bool page_chat_voice_pending(const char *id) { return pend.on && id && strcmp(pend.id, id) == 0; }
void page_chat_media_reset(void) {
    if (R.on) rec_end(false);
    mediaplay_close();
    pend.on = false;
    pend_asr.on = false;
    last_room[0] = last_self[0] = 0;
}
