/* bridge：附件上传与下载（022 T032）。 */
#include "bridge_internal.h"

static bool (*g_dl_mark)(const char *path);
void bridge_set_download_mark(bool (*fn)(const char *path)) { g_dl_mark = fn; }

/* ------------------------------------------------------------------ 附件上传与下载（022 T032） */

bool bridge_can_attach(const bridge *b) {
    const vm_chat *c = b ? bridge_current_chat(b) : NULL;
    return c && !b->blocked && !c->peer_account_deleted && b->src.send_files;
}

/* 上传记录：按本地 ID 找；没有时占一个空位，满了顶掉最旧的已结束的（req 为 0：失败、取消后留着文件名供重发时提示）；
 * 全在上传时返回 -1（T032 复核 L5：不挤掉还在上传的） */
static int up_find(const bridge *b, const char *lid) {
    for (int i = 0; lid && lid[0] && i < UPLOADS_MAX; i++)
        if (b->up[i].on && strcmp(b->up[i].lid, lid) == 0) return i;
    return -1;
}
static int up_find_req(const bridge *b, cc_req req) {
    for (int i = 0; req && i < UPLOADS_MAX; i++)
        if (b->up[i].on && b->up[i].req == req) return i;
    return -1;
}
static int up_take(bridge *b, const char *room, const char *lid) {
    int k = up_find(b, lid);
    if (k >= 0) return k;
    for (int i = 0; i < UPLOADS_MAX && k < 0; i++)
        if (!b->up[i].on) k = i;
    for (int i = 0; k < 0 && i < UPLOADS_MAX; i++) {
        int j = -1;
        for (int t = 0; t < UPLOADS_MAX; t++)
            if (!b->up[t].req && (j < 0 || b->up[t].seq < b->up[j].seq)) j = t;
        k = j;
    }
    if (k < 0) return -1;
    memset(&b->up[k], 0, sizeof b->up[k]);
    b->up[k].on = true;
    b->up[k].seq = ++b->att_seq;
    snprintf(b->up[k].room, sizeof b->up[k].room, "%s", room ? room : "");
    snprintf(b->up[k].lid, sizeof b->up[k].lid, "%s", lid ? lid : "");
    return k;
}

bool br_up_can_take(const bridge *b, const char *lid) {
    if (up_find(b, lid) >= 0) return true;
    for (int i = 0; i < UPLOADS_MAX; i++)
        if (!b->up[i].on || !b->up[i].req) return true;
    return false;
}
bool br_up_running(const bridge *b, const char *lid) {
    int k = up_find(b, lid);
    return k >= 0 && b->up[k].req != 0;
}
bool bridge_upload_busy(const bridge *b) { return b && !br_up_can_take(b, NULL); }
/* 重发附件待发行：登记新的请求号（结果事件按它对上；同一本地 ID 的记录保留提交时的文件名） */
void br_up_track(bridge *b, const char *room, const char *lid, cc_req req) {
    int k = up_take(b, room, lid);
    if (k >= 0) b->up[k].req = req;
}

bool bridge_send_files(bridge *b, const char *const *paths, int n, const char *text, const char *quoted_id, bool original) {
    return bridge_send_files_ex(b, paths, n, text, quoted_id, original, NULL);
}
bool bridge_send_files_ex(bridge *b, const char *const *paths, int n, const char *text, const char *quoted_id, bool original,
                          const char *original_text) {
    if (!bridge_can_attach(b) || !paths || n < 1 || n > BRIDGE_ATTACH_MAX) return false;
    for (int i = 0; i < n; i++)
        if (!br_nz(paths[i])) return false;
    if (!br_up_can_take(b, NULL)) return false;   /* 上传记录全在上传：不提交（调用方提示，托盘留着） */
    char lid[CC_SEND_LOCAL_ID_LEN] = "";
    cc_req r = b->src.send_files(b->src.core, b->room, br_nz(text) ? text : NULL, br_nz(quoted_id) ? quoted_id : NULL, paths, (size_t)n, original,
                                 br_nz(text) ? original_text : NULL, lid, sizeof lid);
    if (!r) return false;
    int k = up_take(b, b->room, lid[0] ? lid : NULL);
    if (k < 0) return true;   /* 提交前查过有位置，不会走到 */
    b->up[k].req = r;
    for (int i = 0; i < n; i++) {
        const char *base = paths[i];
        for (const char *s = paths[i]; *s; s++)
            if (*s == '/' || *s == '\\') base = s + 1;
        br_copy_utf8(b->up[k].names[i], sizeof b->up[k].names[i], base);
    }
    b->up[k].nnames = n;
    b->sent_pending = true;   /* 自己发的贴底（同 bridge_send_text） */
    return true;
}

bool bridge_upload_progress(const bridge *b, const char *local_id, int64_t *done, int64_t *total) {
    int k = b ? up_find(b, local_id) : -1;
    if (k < 0) return false;
    if (done) *done = b->up[k].done;
    if (total) *total = b->up[k].total;
    return true;
}

bool bridge_upload_cancel(bridge *b, const char *local_id) {
    int k = b ? up_find(b, local_id) : -1;
    if (k < 0 || !b->up[k].req || !b->src.cancel) return false;
    return b->src.cancel(b->src.core, b->up[k].req);
}

/* 下载记录：按会话 + key */
static int dl_find(const bridge *b, const char *room, const char *key) {
    for (int i = 0; room && key && i < BRIDGE_DL_MAX; i++)
        if (b->dl[i].on && strcmp(b->dl[i].room, room) == 0 && strcmp(b->dl[i].key, key) == 0) return i;
    return -1;
}
static int dl_find_req(const bridge *b, cc_req req) {
    for (int i = 0; req && i < BRIDGE_DL_MAX; i++)
        if (b->dl[i].on && b->dl[i].req == req) return i;
    return -1;
}
static bool is_image_att(const vm_msg *m) {
    return m->kind == VM_K_IMAGE || (m->att_mime && strncmp(m->att_mime, "image/", 6) == 0);
}

const bridge_dl *bridge_download_state(const bridge *b, const vm_msg *m) {
    if (!b || !m || !b->room[0] || !br_nz(m->att_key)) return NULL;
    int k = dl_find(b, b->room, m->att_key);
    return k >= 0 ? &b->dl[k].st : NULL;
}

const vm_msg *bridge_media_view(const vm_msg *m, int idx, vm_msg *out) {
    if (!m || m->nmedia < 2 || idx <= 0 || idx >= m->nmedia || !out) return m;
    const vm_album_item *x = &m->media[idx];
    *out = *m;
    out->att_idx = idx;
    out->img = x->key;
    out->att_key = x->key ? x->key : "";
    out->att_thumb = x->thumb;
    out->att_mime = x->mime;
    out->att_local = x->local;
    out->att_size = x->size;
    out->att_w = x->w;
    out->att_h = x->h;
    if (x->name) out->fname = x->name;
    bridge_format_size(x->size, out->fsize, sizeof out->fsize);
    out->uploading = m->uploading && !br_nz(x->key);
    return out;
}

bool bridge_download(bridge *b, const char *msg_id, const char *dest_path, int then) { return bridge_download_att(b, msg_id, 0, dest_path, then); }

bool bridge_download_att(bridge *b, const char *msg_id, int idx, const char *dest_path, int then) {
    if (!b || b->blocked || !b->room[0] || !b->src.download) return false;
    vm_msg view;
    const vm_msg *m = bridge_media_view(br_msg_by_id(b, msg_id), idx, &view);
    if (!m || m->natt <= 0 || !br_nz(m->att_key) || m->kind == VM_K_DELETED) return false;
    int k = dl_find(b, b->room, m->att_key);
    if (k >= 0 && b->dl[k].st.state == BRIDGE_DL_RUNNING) {   /* 已在下载：不重复提交；要复制的等它完成再复制 */
        if (then == BRIDGE_DL_THEN_COPY) b->dl[k].then = then;
        return true;
    }
    if (k < 0) {   /* 空位，否则顶掉最旧的已结束的；都在下载时不受理（调用方提示） */
        int oldest = -1;
        for (int i = 0; i < BRIDGE_DL_MAX && k < 0; i++) {
            if (!b->dl[i].on) k = i;
            else if (b->dl[i].st.state != BRIDGE_DL_RUNNING && (oldest < 0 || b->dl[i].seq < b->dl[oldest].seq)) oldest = i;
        }
        if (k < 0) k = oldest;
        if (k < 0) return false;
    }
    uint64_t size = m->att_size > 0 ? (uint64_t)m->att_size : 0;
    cc_req r = b->src.download(b->src.core, b->room, m->att_key, m->fname, size, br_nz(dest_path) ? dest_path : NULL);
    if (!r) return false;
    memset(&b->dl[k], 0, sizeof b->dl[k]);
    b->dl[k].on = true;
    b->dl[k].seq = ++b->att_seq;
    b->dl[k].req = r;
    b->dl[k].then = then;
    b->dl[k].is_image = is_image_att(m);
    snprintf(b->dl[k].room, sizeof b->dl[k].room, "%s", b->room);
    snprintf(b->dl[k].key, sizeof b->dl[k].key, "%s", m->att_key);
    b->dl[k].st.state = BRIDGE_DL_RUNNING;
    b->dl[k].st.total = (int64_t)size;
    return true;
}

bool bridge_download_cancel(bridge *b, const char *msg_id) { return bridge_download_cancel_att(b, msg_id, 0); }

bool bridge_download_cancel_att(bridge *b, const char *msg_id, int idx) {
    vm_msg view;
    const vm_msg *m = b ? bridge_media_view(br_msg_by_id(b, msg_id), idx, &view) : NULL;
    int k = m && br_nz(m->att_key) ? dl_find(b, b->room, m->att_key) : -1;
    if (k < 0 || b->dl[k].st.state != BRIDGE_DL_RUNNING || !b->src.cancel) return false;
    return b->src.cancel(b->src.core, b->dl[k].req);
}

/* 核心自动下载的缓存路径（带查询缓存：每帧每条消息都会问，不能每次都去查文件系统） */
static const char *auto_path(const bridge *cb, const vm_msg *m) {
    bridge *b = (bridge *)cb;   /* 只改查询缓存 */
    if (!b->src.auto_download_path || !b->room[0] || !br_nz(m->att_key)) return NULL;
    time_t now = time(NULL);
    int k = -1, oldest = 0;
    for (int i = 0; i < (int)(sizeof b->adl / sizeof b->adl[0]); i++) {
        if (b->adl[i].on && !strcmp(b->adl[i].room, b->room) && !strcmp(b->adl[i].key, m->att_key)) { k = i; break; }
        if (!b->adl[i].on) oldest = i;
        else if (b->adl[oldest].on && b->adl[i].seq < b->adl[oldest].seq) oldest = i;
    }
    if (k >= 0 && now - b->adl[k].at < (b->adl[k].found ? 30 : 1)) return b->adl[k].found ? b->adl[k].path : NULL;
    if (k < 0) {
        k = oldest;
        memset(&b->adl[k], 0, sizeof b->adl[k]);
        b->adl[k].on = true;
        snprintf(b->adl[k].room, sizeof b->adl[k].room, "%s", b->room);
        snprintf(b->adl[k].key, sizeof b->adl[k].key, "%s", m->att_key);
        b->adl[k].seq = ++b->adl_seq;
    }
    b->adl[k].at = now;
    b->adl[k].found = b->src.auto_download_path(b->src.core, b->room, m->att_key, m->fname, b->adl[k].path, sizeof b->adl[k].path) &&
                      b->adl[k].path[0];
    return b->adl[k].found ? b->adl[k].path : NULL;
}

void bridge_attachment_cache_reset(bridge *b) {
    if (b) memset(b->adl, 0, sizeof b->adl);
}

bool bridge_auto_download_dest(const bridge *b, const vm_msg *m, bool is_media, char *out, size_t cap) {
    if (out && cap) out[0] = 0;
    if (!b || !m || !b->src.auto_download_dest || !b->room[0] || !br_nz(m->att_key) || !out || !cap) return false;
    return b->src.auto_download_dest(b->src.core, b->room, m->att_key, m->fname, is_media, out, cap);
}

const char *bridge_attachment_path(const bridge *b, const vm_msg *m) {
    if (!b || !m || m->natt <= 0) return NULL;
    if (m->att_local) return m->att_local;
    const bridge_dl *d = bridge_download_state(b, m);
    if (d && d->state == BRIDGE_DL_DONE && d->path[0]) return d->path;
    return auto_path(b, m);
}

bool bridge_download_forget(bridge *b, const vm_msg *m) {
    /* 核心自动下载路径的查询缓存也失效：文件已不在时，不然最长 30 秒内 bridge_attachment_path 还报“本机有”，点击没反应 */
    for (int i = 0; b && m && b->room[0] && br_nz(m->att_key) && i < (int)(sizeof b->adl / sizeof b->adl[0]); i++)
        if (b->adl[i].on && !strcmp(b->adl[i].room, b->room) && !strcmp(b->adl[i].key, m->att_key)) b->adl[i].at = 0;
    int k = b && m && b->room[0] && br_nz(m->att_key) ? dl_find(b, b->room, m->att_key) : -1;
    if (k < 0 || b->dl[k].st.state == BRIDGE_DL_RUNNING) return false;
    b->dl[k].on = false;   /* 记录本身留在数组里：本帧已拿到的 path 指针仍有效 */
    return true;
}

/* Windows 保留设备名（同核心 attach.c reserved_name） */
static bool reserved_name(const char *s) {
    size_t n = 0;
    while (s[n] && s[n] != '.') n++;
    while (n && s[n - 1] == ' ') n--;
    if (!n || n > 7) return false;
    char up[8];
    for (size_t i = 0; i < n; i++) up[i] = (char)(s[i] >= 'a' && s[i] <= 'z' ? s[i] - 32 : s[i]);
    up[n] = 0;
    static const char *const names[] = { "CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$" };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        if (!strcmp(up, names[i])) return true;
    if (strncmp(up, "COM", 3) != 0 && strncmp(up, "LPT", 3) != 0) return false;
    if (n == 4) return up[3] >= '0' && up[3] <= '9';
    return n == 5 && (unsigned char)up[3] == 0xC2 &&   /* 上标 ¹ ² ³：C2 B9 / C2 B2 / C2 B3 */
           ((unsigned char)up[4] == 0xB9 || (unsigned char)up[4] == 0xB2 || (unsigned char)up[4] == 0xB3);
}
/* 不超过 max 字节、落在 UTF-8 字符边界上的前缀长度 */
/* 同核心 utf8.c seq_len：s[i] 起合法 UTF-8 字符的字节数，非法 0（过长编码、代理区、超出 U+10FFFF、截断都算非法） */
static size_t utf8_seq(const unsigned char *s, size_t n, size_t i) {
    unsigned char c = s[i];
    if (c < 0x80) return 1;
    size_t len;
    uint32_t cp, min;
    if ((c & 0xE0) == 0xC0) { len = 2; cp = c & 0x1F; min = 0x80; }
    else if ((c & 0xF0) == 0xE0) { len = 3; cp = c & 0x0F; min = 0x800; }
    else if ((c & 0xF8) == 0xF0) { len = 4; cp = c & 0x07; min = 0x10000; }
    else return 0;
    if (i + len > n) return 0;
    for (size_t k = 1; k < len; k++) {
        if ((s[i + k] & 0xC0) != 0x80) return 0;
        cp = cp << 6 | (s[i + k] & 0x3F);
    }
    if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return 0;
    return len;
}
/* 同核心 cc_utf8_safe_prefix：最多 max 字节、不切断字符，非法字节换成 '?'（T032 复核修复轮 L6）；out 至少 max + 1 */
static size_t utf8_safe_prefix(const char *str, size_t n, size_t max, char *out) {
    const unsigned char *s = (const unsigned char *)str;
    size_t o = 0;
    for (size_t i = 0; i < n && o < max;) {
        size_t l = utf8_seq(s, n, i);
        if (!l) {
            out[o++] = '?';
            i++;
            continue;
        }
        if (o + l > max) break;
        for (size_t k = 0; k < l; k++) out[o++] = (char)s[i + k];
        i += l;
    }
    out[o] = 0;
    return o;
}

void bridge_safe_file_name(const char *name, const char *fallback, char *out, size_t cap) {
    if (!out || !cap) return;
    out[0] = 0;
    const char *s = name ? name : "";
    for (const char *p = s; *p; p++)
        if (*p == '/' || *p == '\\') s = p + 1;   /* 只要最后一段 */
    char buf[1024];
    size_t k = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p && k < sizeof buf - 1; p++) {
        unsigned char ch = *p;
        if (ch < 0x20 || ch == 0x7F || strchr("<>:\"/\\|?*", ch)) ch = '_';
        buf[k++] = (char)ch;
    }
    buf[k] = 0;
    int a = 0, e = 0;
    bridge_utf8_trim(buf, (int)k, &a, &e);   /* 与输入栏、核心同一空白集合 */
    char *t = buf + a;
    size_t len = (size_t)(e - a);
    t[len] = 0;
    while (len && (t[len - 1] == '.' || t[len - 1] == ' ')) t[--len] = 0;
    if (!len || !strcmp(t, ".") || !strcmp(t, "..")) {
        snprintf(out, cap, "%s", fallback ? fallback : "file");
        return;
    }
    const char *dot = strrchr(t, '.');
    size_t stem = dot && dot != t ? (size_t)(dot - t) : len;
    size_t ext = len - stem;
    if (ext > 32) {   /* 扩展名过长：整体截 */
        ext = 0;
        stem = len;
    }
    const char *pre = reserved_name(t) ? "_" : "";
    size_t lim = BRIDGE_FILE_NAME_MAX - strlen(pre);
    if (stem + ext > lim) {   /* 截主名：同核心（非法字节换成 '?'） */
        char tmp[BRIDGE_FILE_NAME_MAX + 1];
        size_t n = utf8_safe_prefix(t, stem, lim - ext, tmp);
        snprintf(out, cap, "%s%.*s%s", pre, (int)n, tmp, ext ? t + (len - ext) : "");
        return;
    }
    snprintf(out, cap, "%s%s", pre, t);
}

void br_att_reset(bridge *b) {
    memset(b->up, 0, sizeof b->up);
    memset(b->dl, 0, sizeof b->dl);
    memset(b->adl, 0, sizeof b->adl);
}

static void result_fail_fields(bridge_op_result *r, const jl_val *o, bool parsed) {
    r->fail = parsed ? (int)jl_num(o, "fail", CC_FAIL_UNKNOWN) : CC_FAIL_UNKNOWN;
    r->http_status = (int)jl_num(o, "status", 0);
    r->code = (int)jl_num(o, "code", 0);
    br_copy_utf8(r->server_message, sizeof r->server_message, jl_str(o, "server_message"));
    br_copy_utf8(r->stage, sizeof r->stage, jl_str(o, "stage"));
}

/* 进度事件与上传 / 下载请求的结果；是附件的事件返回 true */
bool br_att_on_event(bridge *b, const cc_event *ev) {
    if (!ev->req) return false;
    bool prog_up = ev->kind == CC_EV_UPLOAD_PROGRESS, prog_dl = ev->kind == CC_EV_DOWNLOAD_PROGRESS;
    bool fin = ev->kind == CC_EV_DONE || ev->kind == CC_EV_FAILED;
    if (!prog_up && !prog_dl && !fin) return false;
    int ku = prog_dl ? -1 : up_find_req(b, ev->req);
    int kd = prog_up ? -1 : dl_find_req(b, ev->req);
    if (!prog_up && !prog_dl && ku < 0 && kd < 0) return false;
    jl_doc *d = ev->payload_json && ev->payload_json[0] ? jl_parse(ev->payload_json, strlen(ev->payload_json), NULL, 0) : NULL;
    const jl_val *o = jl_root(d);
    if (prog_up) {   /* 重发后的进度带新的请求号：按本地 ID 对上，记下新请求号（取消用） */
        const char *lid = jl_str(o, "local_id");
        if (ku < 0 && br_nz(lid)) ku = up_take(b, jl_str(o, "room_id"), lid);
        if (ku >= 0) {
            b->up[ku].req = ev->req;
            b->up[ku].done = (int64_t)jl_num(o, "done", 0);
            b->up[ku].total = (int64_t)jl_num(o, "total", 0);
        }
    } else if (prog_dl) {
        if (kd >= 0 && b->dl[kd].st.state == BRIDGE_DL_RUNNING) {
            b->dl[kd].st.done = (int64_t)jl_num(o, "done", 0);
            int64_t t = (int64_t)jl_num(o, "total", 0);
            if (t > 0) b->dl[kd].st.total = t;
        }
    } else if (ku >= 0) {   /* 上传请求结束：上传阶段失败给出原因（取消不提示）；交给发送管线后的失败同发送（确定失败才提示） */
        bridge_op_result r;
        memset(&r, 0, sizeof r);
        r.op = BRIDGE_OP_UPLOAD;
        r.req = ev->req;
        r.total = 1;
        snprintf(r.room, sizeof r.room, "%s", b->up[ku].room);
        snprintf(r.msg_id, sizeof r.msg_id, "%s", b->up[ku].lid);
        b->up[ku].req = 0;   /* 结束：失败 / 取消的留着文件名（可重发），完成的清掉 */
        if (ev->kind == CC_EV_DONE) b->up[ku].on = false;
        if (ev->kind == CC_EV_FAILED) {
            result_fail_fields(&r, o, d != NULL);
            br_copy_utf8(r.reason, sizeof r.reason, jl_str(o, "reason"));
            r.limit = (int64_t)jl_num(o, "limit", 0);
            r.file_index = (int)jl_num(o, "file_index", -1);
            if (r.file_index >= 0 && r.file_index < b->up[ku].nnames) br_copy_utf8(r.file_name, sizeof r.file_name, b->up[ku].names[r.file_index]);
            r.status = r.fail == CC_FAIL_CANCELLED ? BRIDGE_RES_CANCELLED : BRIDGE_RES_FAILED;
            r.uncertain = !r.stage[0] && !r.reason[0] && br_fail_uncertain(r.fail, r.http_status);
            if (r.status == BRIDGE_RES_FAILED) br_push_result(b, &r);
        }
    } else if (kd >= 0) {   /* 下载结束：完成记下最终路径；取消回到“没下载”；都推一条结果（提示、复制） */
        bridge_op_result r;
        memset(&r, 0, sizeof r);
        r.op = BRIDGE_OP_DOWNLOAD;
        r.req = ev->req;
        r.total = 1;
        r.then = b->dl[kd].then;
        r.is_image = b->dl[kd].is_image;
        snprintf(r.room, sizeof r.room, "%s", b->dl[kd].room);
        snprintf(r.key, sizeof r.key, "%s", b->dl[kd].key);
        if (ev->kind == CC_EV_DONE) {
            const char *path = jl_str(o, "path");
            b->dl[kd].st.state = br_nz(path) ? BRIDGE_DL_DONE : BRIDGE_DL_FAILED;
            br_copy_utf8(b->dl[kd].st.path, sizeof b->dl[kd].st.path, path);
            if (br_nz(path) && g_dl_mark && !g_dl_mark(b->dl[kd].st.path))   /* 来源标记（隔离属性 / Zone.Identifier）：写不了不影响下载本身 */
                fprintf(stderr, "下载文件打来源标记失败：%s\n", b->dl[kd].st.path);
            if (b->dl[kd].st.total > 0) b->dl[kd].st.done = b->dl[kd].st.total;
            snprintf(r.path, sizeof r.path, "%s", b->dl[kd].st.path);
            r.status = br_nz(path) ? BRIDGE_RES_OK : BRIDGE_RES_FAILED;
            r.done = r.status == BRIDGE_RES_OK;
        } else {
            result_fail_fields(&r, o, d != NULL);
            r.status = r.fail == CC_FAIL_CANCELLED ? BRIDGE_RES_CANCELLED : BRIDGE_RES_FAILED;
            if (r.status == BRIDGE_RES_CANCELLED) b->dl[kd].on = false;   /* 取消：.part 已删，回到“没下载” */
            else b->dl[kd].st.state = BRIDGE_DL_FAILED;
        }
        b->dl[kd].req = 0;
        br_push_result(b, &r);
    }
    jl_free(d);
    return true;
}

const char *bridge_upload_reason_text(const char *reason, int64_t limit, char *buf, size_t cap) {
    if (!reason || !cap) return NULL;
    char lim[32], tmp[256];
    if (strcmp(reason, "too_many_attachments") == 0) {
        if (limit > 0) {
            TRF(tmp, mediaFailureTooManyLimit, UI_ARG_INT("limit", (int)limit));
            br_copy_utf8(buf, cap, tmp);
            return buf;
        }
        return TR(mediaFailureTooManyAttachments);
    }
    if (strcmp(reason, "file_too_large") == 0 || strcmp(reason, "total_too_large") == 0) {
        bool total = reason[0] == 't';
        if (limit <= 0) return total ? TR(mediaFailureTotalTooLarge) : TR(mediaFailureTooLarge);
        snprintf(lim, sizeof lim, "%lld MB", (long long)limit);
        if (total) TRF(tmp, mediaFailureTotalTooLargeLimit, UI_ARG_STR("limit", lim));
        else TRF(tmp, mediaFailureTooLargeLimit, UI_ARG_STR("limit", lim));
        br_copy_utf8(buf, cap, tmp);
        return buf;
    }
    if (strcmp(reason, "unreadable") == 0) return TR(mediaFailureFileUnreadable);
    if (strcmp(reason, "empty_file") == 0) return TR(mediaFailureEmpty);
    return NULL;
}

/* 上传失败：本地规则 → 对应的 mediaFailure* 文案；上传阶段 → “附件发送失败：原因”；交给发送管线后的确定失败 → “消息发送失败：原因”
 * （结果不确定的不提示，待发行上有标记） */
bool br_upload_notice(const bridge_op_result *r, char *out, size_t cap) {
    if (r->status != BRIDGE_RES_FAILED) return false;
    char buf[512], rb[256];
    const char *why = r->reason[0] ? bridge_upload_reason_text(r->reason, r->limit, rb, sizeof rb) : NULL;
    if (why && r->file_name[0]) snprintf(buf, sizeof buf, "%s (%s)", why, r->file_name);   /* 指出是哪个文件（file_index） */
    else if (why) snprintf(buf, sizeof buf, "%s", why);
    else if (r->stage[0]) TRF(buf, attachSendFailed, UI_ARG_STR("reason", br_fail_reason(r)));
    else if (r->uncertain) return false;
    else TRF(buf, outgoingPostFailed, UI_ARG_STR("reason", br_fail_reason(r)));
    br_copy_utf8(out, cap, buf);
    return true;
}

/* 下载：保存成功“已保存到 路径”（复制时由界面提示）；失败“下载失败”；取消“已取消保存” */
bool br_download_notice(const bridge_op_result *r, char *out, size_t cap) {
    char buf[1200];
    if (r->then == BRIDGE_DL_THEN_PLAY) return false;   /* 播放用的下载（022 T095）：结果由播放处提示 */
    if (r->status == BRIDGE_RES_OK) {
        if (r->then == BRIDGE_DL_THEN_COPY) return false;
        TRF(buf, attachSaved, UI_ARG_STR("path", r->path));
    } else if (r->status == BRIDGE_RES_CANCELLED) snprintf(buf, sizeof buf, "%s", TR(attachDownloadCancelled));
    else snprintf(buf, sizeof buf, "%s", TR(attachDownloadFailed));
    br_copy_utf8(out, cap, buf);
    return true;
}
