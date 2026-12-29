/* 假核心：附件上传与下载（022 T032）。 */
#include "fake_core_internal.h"

/* ------------------------------------------------------------------ 附件上传与下载（022 T032） */

static const char *base_name(const char *p) {
    const char *b = p;
    for (const char *q = p; *q; q++)
        if (*q == '/' || *q == '\\') b = q + 1;
    return b;
}
static bool is_image_name(const char *name) {
    const char *dot = strrchr(name, '.');
    if (!dot) return false;
    static const char *const ext[] = { ".png", ".jpg", ".jpeg", ".gif", ".webp", ".heic", ".PNG", ".JPG", ".JPEG" };
    for (size_t i = 0; i < sizeof ext / sizeof ext[0]; i++)
        if (strcmp(dot, ext[i]) == 0) return true;
    return false;
}
/* 语音（.m4a / .aac）：同核心，单独一个且没有正文时按 audio 发 */
static bool is_audio_name(const char *name) {
    const char *dot = strrchr(name, '.');
    return dot && (!strcmp(dot, ".m4a") || !strcmp(dot, ".aac"));
}
static int64_t file_size(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    int64_t n = -1;
    if (fseek(f, 0, SEEK_END) == 0) n = (int64_t)ftell(f);
    fclose(f);
    return n;
}
/* 部件 JSON：上传中 key 为空串、带 local_path；传完 key 取文件名 */
static const char *att_parts(fake_core *fk, const fk_msg *m, bool uploaded) {
    sb b = { 0 };
    fki_sb_put(&b, "[");
    for (int i = 0; i < m->up_n; i++) {
        const char *path = m->up_paths[i], *name = base_name(path);
        bool img = is_image_name(name), audio = m->type_raw && !strcmp(m->type_raw, "audio");
        char num[32];
        fki_sb_put(&b, i ? ",{\"part_type\":" : "{\"part_type\":");
        fki_sb_qstr(&b, img ? "image" : audio ? "audio" : "file");
        fki_sb_put(&b, ",\"attachment\":{\"key\":");
        fki_sb_qstr(&b, uploaded ? name : "");
        fki_sb_put(&b, ",\"name\":");
        fki_sb_qstr(&b, name);
        snprintf(num, sizeof num, ",\"size\":%lld", (long long)file_size(path));
        fki_sb_put(&b, num);
        if (img) fki_sb_put(&b, ",\"mime\":\"image/png\"");
        if (audio) fki_sb_put(&b, ",\"mime\":\"audio/aac\"");
        if (!uploaded) {
            fki_sb_put(&b, ",\"local_path\":");
            fki_sb_qstr(&b, path);
        }
        fki_sb_put(&b, "}}");
    }
    fki_sb_put(&b, "]");
    const char *s = b.oom ? "[]" : fki_pool_strdup(fk, b.p);
    free(b.p);
    return s;
}

static int up_slot(fake_core *fk) {
    for (int i = 0; i < (int)(sizeof fk->ups / sizeof fk->ups[0]); i++)
        if (!fk->ups[i].on) return i;
    return -1;
}

static bool up_begin(fake_core *fk, fk_chat *c, fk_msg *m, cc_req req) {
    int k = up_slot(fk);
    if (k < 0) return false;
    memset(&fk->ups[k], 0, sizeof fk->ups[k]);
    fk->ups[k].on = true;
    fk->ups[k].req = req;
    snprintf(fk->ups[k].room, sizeof fk->ups[k].room, "%s", c->room_id);
    snprintf(fk->ups[k].lid, sizeof fk->ups[k].lid, "%s", m->id);
    for (int i = 0; i < m->up_n; i++) {
        int64_t n = file_size(m->up_paths[i]);
        fk->ups[k].total += n > 0 ? n : 0;
    }
    fk->ups[k].next_at = fk->now + 0.1;
    if (fk->reject[0]) {   /* 本地规则拒绝：下一次推进时失败 */
        snprintf(fk->ups[k].reject, sizeof fk->ups[k].reject, "%s", fk->reject);
        fk->ups[k].limit = fk->reject_limit;
        fk->ups[k].index = fk->reject_index;
        fk->reject[0] = 0;
    } else if (fk->fail_up > 0) {
        fk->fail_up--;
        fk->ups[k].fail = true;
    }
    m->delivery = CC_DELIVERY_SENDING;
    m->status_at = 0;
    m->send_req = 0;
    m->parts_raw = att_parts(fk, m, false);
    return true;
}

bool fki_up_restart(fake_core *fk, fk_chat *c, fk_msg *m, cc_req req) {
    if (strstr(m->parts_raw ? m->parts_raw : "", "\"key\":\"\"") == NULL) return false;   /* 已传完：照常重发 */
    return up_begin(fk, c, m, req);
}

cc_req fki_s_send_files(void *core, const char *room, const char *text, const char *quoted_id, const char *const *paths, size_t n,
                           bool original, const char *original_text, char *lid, size_t cap) {
    fake_core *fk = core;
    fk->up_calls++;
    fk_chat *c = fki_find_chat(fk, room);
    if (!c || c->peer_deleted || !paths || n < 1 || n > CC_ATTACH_MAX || fk->send_ck != CC_SEND_OK) return 0;
    for (size_t i = 0; i < n; i++)
        if (!paths[i] || file_size(paths[i]) < 0) return 0;   /* 同核心：文件不存在、不是普通文件时不受理 */
    fk->last_att.n = (int)n;
    fk->last_att.original = original;
    snprintf(fk->last_att.text, sizeof fk->last_att.text, "%s", text ? text : "");
    snprintf(fk->last_att.quoted, sizeof fk->last_att.quoted, "%s", quoted_id ? quoted_id : "");
    if (up_slot(fk) < 0) return 0;
    fk_msg *m = fki_push_new_msg(fk, c);
    if (!m) return 0;
    const char **pp = fki_pool_alloc(fk, sizeof(char *) * n);
    if (!pp) return 0;
    bool all_img = true;
    for (size_t i = 0; i < n; i++) {
        pp[i] = fki_pool_strdup(fk, paths[i]);
        all_img &= is_image_name(base_name(paths[i]));
    }
    m->up_paths = pp;
    m->up_n = (int)n;
    m->up_original = original;
    m->type_raw = all_img ? "image" : n == 1 && !(text && text[0]) && is_audio_name(base_name(paths[0])) ? "audio" : "file";
    m->content = text ? fki_pool_strdup(fk, text) : "";
    if (original_text && original_text[0] && text && text[0]) m->orig = fki_pool_strdup(fk, original_text);
    m->sender_id = fk->self_id;
    if (quoted_id) m->q_id = fki_pool_strdup(fk, quoted_id);
    cc_req req = ++fk->next_req;
    up_begin(fk, c, m, req);
    fki_set_last(c, m, NULL);
    c->last_status_ui = VM_ST_NONE;
    if (lid && cap) snprintf(lid, cap, "%s", m->id);
    fki_touch_tl(fk, c);
    fki_touch_list(fk);
    return req;
}

cc_req fki_s_download(void *core, const char *room, const char *key, const char *name, uint64_t size, const char *dest) {
    fake_core *fk = core;
    fk->dl_calls++;
    if (!fki_find_chat(fk, room) || !key || !key[0]) return 0;
    snprintf(fk->last_att.key, sizeof fk->last_att.key, "%s", key);
    snprintf(fk->last_att.dest, sizeof fk->last_att.dest, "%s", dest ? dest : "");
    int k = -1;
    for (int i = 0; i < (int)(sizeof fk->dls / sizeof fk->dls[0]) && k < 0; i++)
        if (!fk->dls[i].on) k = i;
    if (k < 0) return 0;
    memset(&fk->dls[k], 0, sizeof fk->dls[k]);
    fk->dls[k].on = true;
    fk->dls[k].req = ++fk->next_req;
    snprintf(fk->dls[k].room, sizeof fk->dls[k].room, "%s", room);
    snprintf(fk->dls[k].key, sizeof fk->dls[k].key, "%s", key);
    fk->dls[k].total = size ? (int64_t)size : 400000;
    fk->dls[k].next_at = fk->now + 0.1;
    fk->dls[k].write = dest != NULL;
    if (dest) snprintf(fk->dls[k].path, sizeof fk->dls[k].path, "%s", dest);
    else snprintf(fk->dls[k].path, sizeof fk->dls[k].path, "%s/%s", fk->dl_dir[0] ? fk->dl_dir : "Descargas", name && name[0] ? name : key);
    if (fk->fail_dl > 0) {
        fk->fail_dl--;
        fk->dls[k].fail = true;
    }
    return fk->dls[k].req;
}

/* 上传失败：待发行变失败（SEND_STATE 带 upload），结果 FAILED（stage、本地规则的 reason / limit / file_index） */
static void up_fail(fake_core *fk, int k, int fail, int status, const char *reject) {
    fk_chat *c = fki_find_chat(fk, fk->ups[k].room);
    fk_msg *m = fki_find_msg(c, fk->ups[k].lid);
    if (m) {
        m->delivery = CC_DELIVERY_FAILED;
        m->status_at = 0;
        char sp[300];
        snprintf(sp, sizeof sp, "{\"room_id\":\"%s\",\"local_id\":\"%s\",\"state\":\"failed\",\"upload\":true}", c->room_id, m->id);
        fki_push_event_ex(fk, 0, CC_EV_SEND_STATE, CC_DELIVERY_FAILED, m->id, sp);
        fki_touch_tl(fk, c);
        fki_touch_list(fk);
    }
    static const char *kinds[] = { "none", "offline", "timeout", "cancelled", "unauthorized", "forbidden", "not_found",
                                   "server", "decoding", "invalid_response", "upgrade_required", "unknown" };
    char pl[600];
    if (reject)
        snprintf(pl, sizeof pl, "{\"fail\":%d,\"kind\":\"%s\",\"status\":0,\"code\":null,\"server_message\":null,\"stage\":\"prepare\","
                 "\"reason\":\"%s\",\"limit\":%lld,\"file_index\":%d}", fail, kinds[fail], reject, (long long)fk->ups[k].limit, fk->ups[k].index);
    else
        snprintf(pl, sizeof pl, "{\"fail\":%d,\"kind\":\"%s\",\"status\":%d,\"code\":null,\"server_message\":null,\"stage\":\"put\"}", fail,
                 kinds[fail], status);
    fki_push_event_ex(fk, fk->ups[k].req, CC_EV_FAILED, status, NULL, pl);
    fk->ups[k].on = false;
}

bool fki_att_cancel(fake_core *fk, cc_req req) {
    for (int k = 0; req && k < (int)(sizeof fk->ups / sizeof fk->ups[0]); k++)
        if (fk->ups[k].on && fk->ups[k].req == req) {
            up_fail(fk, k, CC_FAIL_CANCELLED, 0, NULL);
            return true;
        }
    for (int k = 0; req && k < (int)(sizeof fk->dls / sizeof fk->dls[0]); k++)
        if (fk->dls[k].on && fk->dls[k].req == req) {
            fk->dls[k].on = false;
            fki_push_event_ex(fk, req, CC_EV_FAILED, 0, NULL, "{\"fail\":3,\"kind\":\"cancelled\",\"status\":0,\"code\":null,\"server_message\":null,\"stage\":\"get\"}");
            return true;
        }
    return false;
}

double fki_tick_att(fake_core *fk, double now) {
    double next = -1;
    double secs = fk->att_secs > 0 ? fk->att_secs : 1.0;
    for (int k = 0; k < (int)(sizeof fk->ups / sizeof fk->ups[0]); k++) {
        if (!fk->ups[k].on) continue;
        if (now < fk->ups[k].next_at) {
            double d = fk->ups[k].next_at - now;
            if (next < 0 || d < next) next = d;
            continue;
        }
        if (fk->ups[k].reject[0]) {
            char rj[32];
            snprintf(rj, sizeof rj, "%s", fk->ups[k].reject);
            up_fail(fk, k, CC_FAIL_UNKNOWN, 0, rj);
            continue;
        }
        int64_t step = (int64_t)((double)fk->ups[k].total * 0.1 / secs) + 1;
        fk->ups[k].done = fk->ups[k].done + step > fk->ups[k].total ? fk->ups[k].total : fk->ups[k].done + step;
        if (fk->ups[k].fail && fk->ups[k].done * 2 >= fk->ups[k].total) {
            up_fail(fk, k, CC_FAIL_SERVER, 503, NULL);
            continue;
        }
        char pl[400];
        snprintf(pl, sizeof pl, "{\"room_id\":\"%s\",\"local_id\":\"%s\",\"done\":%lld,\"total\":%lld}", fk->ups[k].room, fk->ups[k].lid,
                 (long long)fk->ups[k].done, (long long)fk->ups[k].total);
        fki_push_event(fk, fk->ups[k].req, CC_EV_UPLOAD_PROGRESS, pl);
        if (fk->ups[k].done >= fk->ups[k].total) {   /* 传完：附件有了 key，交给发送（状态推进时以同一请求号推 DONE） */
            fk_chat *c = fki_find_chat(fk, fk->ups[k].room);
            fk_msg *m = fki_find_msg(c, fk->ups[k].lid);
            if (m) {
                m->parts_raw = att_parts(fk, m, true);
                m->send_req = fk->ups[k].req;
                m->status_at = now + fk->sent_after;
                fki_touch_tl(fk, c);
            }
            fk->ups[k].on = false;
            continue;
        }
        fk->ups[k].next_at = now + 0.1;
        if (next < 0 || 0.1 < next) next = 0.1;
    }
    for (int k = 0; k < (int)(sizeof fk->dls / sizeof fk->dls[0]); k++) {
        if (!fk->dls[k].on) continue;
        if (now < fk->dls[k].next_at) {
            double d = fk->dls[k].next_at - now;
            if (next < 0 || d < next) next = d;
            continue;
        }
        int64_t step = (int64_t)((double)fk->dls[k].total * 0.1 / secs) + 1;
        fk->dls[k].done = fk->dls[k].done + step > fk->dls[k].total ? fk->dls[k].total : fk->dls[k].done + step;
        if (fk->dls[k].fail && fk->dls[k].done * 2 >= fk->dls[k].total) {
            fk->dls[k].on = false;
            fki_push_event_ex(fk, fk->dls[k].req, CC_EV_FAILED, 0, NULL,
                          "{\"fail\":1,\"kind\":\"offline\",\"status\":0,\"code\":null,\"server_message\":null,\"stage\":\"get\"}");
            continue;
        }
        sb b = { 0 };
        char num[96];
        fki_sb_put(&b, "{\"room_id\":");
        fki_sb_qstr(&b, fk->dls[k].room);
        fki_sb_put(&b, ",\"key\":");
        fki_sb_qstr(&b, fk->dls[k].key);
        bool fin = fk->dls[k].done >= fk->dls[k].total;
        if (fin) {
            fki_sb_put(&b, ",\"path\":");
            fki_sb_qstr(&b, fk->dls[k].path);
            fki_sb_put(&b, "}");
        } else {
            snprintf(num, sizeof num, ",\"done\":%lld,\"total\":%lld}", (long long)fk->dls[k].done, (long long)fk->dls[k].total);
            fki_sb_put(&b, num);
        }
        fki_push_event(fk, fk->dls[k].req, fin ? CC_EV_DONE : CC_EV_DOWNLOAD_PROGRESS, b.oom ? "{}" : b.p);
        free(b.p);
        if (fin) {
            /* 调用方指定了目标路径（另存为、“复制”前的下载）：写一个小文件，界面据此判断文件还在不在（内容不是附件原文；
             * 目录不存在时写不了，照常推完成） */
            FILE *f = fk->dls[k].write ? fopen(fk->dls[k].path, "wb") : NULL;
            if (f) {
                fputs("fake", f);
                fclose(f);
            }
            fk->dls[k].on = false;
            continue;
        }
        fk->dls[k].next_at = now + 0.1;
        if (next < 0 || 0.1 < next) next = 0.1;
    }
    return next;
}

void fake_core_set_attach_secs(fake_core *fk, double secs) { if (fk) fk->att_secs = secs; }
void fake_core_set_download_dir(fake_core *fk, const char *dir) { if (fk) snprintf(fk->dl_dir, sizeof fk->dl_dir, "%s", dir ? dir : ""); }
void fake_core_reject_upload(fake_core *fk, const char *reason, int64_t limit, int file_index) {
    if (!fk) return;
    snprintf(fk->reject, sizeof fk->reject, "%s", reason ? reason : "");
    fk->reject_limit = limit;
    fk->reject_index = file_index;
}
void fake_core_fail_upload(fake_core *fk, int n) { if (fk) fk->fail_up = n; }
void fake_core_fail_download(fake_core *fk, int n) { if (fk) fk->fail_dl = n; }
int fake_core_upload_calls(const fake_core *fk) { return fk ? fk->up_calls : 0; }
int fake_core_download_calls(const fake_core *fk) { return fk ? fk->dl_calls : 0; }
void fake_core_last_upload(const fake_core *fk, int *n, bool *original, const char **text, const char **quoted) {
    if (n) *n = fk ? fk->last_att.n : 0;
    if (original) *original = fk && fk->last_att.original;
    if (text) *text = fk ? fk->last_att.text : "";
    if (quoted) *quoted = fk ? fk->last_att.quoted : "";
}
void fake_core_last_download(const fake_core *fk, const char **key, const char **dest) {
    if (key) *key = fk ? fk->last_att.key : "";
    if (dest) *dest = fk ? fk->last_att.dest : "";
}
int fake_core_msg_delivery(const fake_core *fk, const char *room, const char *id) {
    const fk_msg *m = fk ? fki_find_msg(fki_find_chat((fake_core *)fk, room), id) : NULL;
    return m ? m->delivery : -1;
}

int fake_core_window_start(const fake_core *fk, const char *room) {
    const fk_chat *c = fk ? fki_find_chat((fake_core *)fk, room) : NULL;
    return c ? c->start : -1;
}
bool fake_core_chat_flags(const fake_core *fk, const char *room, bool *pinned, bool *archived, bool *marked, bool *muted, int *unread) {
    const fk_chat *c = fk ? fki_find_chat((fake_core *)fk, room) : NULL;
    if (!c) return false;
    if (pinned) *pinned = c->pinned;
    if (archived) *archived = c->archived;
    if (marked) *marked = c->marked_unread;
    if (muted) *muted = c->muted;
    if (unread) *unread = c->unread;
    return true;
}
