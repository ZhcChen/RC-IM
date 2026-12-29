/* 贴纸包（合同与缓存策略见 stickers.h）。 */
#include "stickers.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "db.h"
#include "json.h"
#include "log.h"
#include "thread.h"
#include "utf8.h"

#define TAG "stickers"

typedef struct {
    char pack[STK_ID_MAX + 1], item[STK_ID_MAX + 1];
    char *key; /* 没有对象键为 NULL */
} stk_item;

struct cc_stk {
    cc_stk_host h;
    cc_mutex mu;
    uint64_t sess;
    int src;           /* 0 没有，1 本机缓存，2 服务端 */
    char *packs;       /* 规范化后的包数组 JSON（"[…]"） */
    size_t npacks;
    stk_item *items;
    size_t nitems;
    bool trunc;
    int64_t loaded_ms;
    bool reload_queued;
};

/* ---------------------------------------------------------------- 小工具 */

static char *dups(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *d = malloc(n + 1);
    if (d) memcpy(d, s, n + 1);
    return d;
}

static const char *jstr(const cj_val *o, const char *k) {
    const cj_val *v = cj_obj_get(o, k);
    return cj_is_str(v) ? cj_get_str(v) : NULL;
}

static bool id_ok(const char *s) {
    if (!s || !*s || strlen(s) > STK_ID_MAX) return false;
    for (; *s; s++) {
        char ch = *s;
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_'))
            return false;
    }
    return true;
}

static int64_t wall_ms(void) { return (int64_t)time(NULL) * 1000; }

static int copy_out(const char *s, char *buf, size_t cap) {
    size_t n = strlen(s);
    if (!buf || n >= cap || n > (size_t)INT32_MAX) {
        if (buf && cap) buf[0] = 0;
        return CC_ERR_TOO_BIG;
    }
    memcpy(buf, s, n + 1);
    return (int)n;
}

static void items_free(stk_item *v, size_t n) {
    for (size_t i = 0; i < n; i++) free(v[i].key);
    free(v);
}

/* 去首尾空白（含 Unicode 空白）后写进 out；空或放不下返回 false */
static bool trim_into(const char *s, char *out, size_t cap) {
    if (!s) return false;
    size_t len = 0, off = cc_utf8_trim_space(s, strlen(s), &len);
    if (!len || len >= cap) return false;
    memcpy(out, s + off, len);
    out[len] = 0;
    return true;
}

/* 去首尾空白后放不下（不是空）：对象键这种不能截的，调用方据此丢掉整项并标 truncated */
static bool too_long(const char *s, size_t cap) {
    if (!s) return false;
    size_t len = 0;
    cc_utf8_trim_space(s, strlen(s), &len);
    return len >= cap;
}

static int hexv(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* 百分号解码（同 Foundation removingPercentEncoding：有不合法的 %XX 或解出非法 UTF-8 时整串不解码） */
static void pct_decode(char *s) {
    size_t n = strlen(s);
    char *t = malloc(n + 1);
    if (!t) return;
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] != '%') {
            t[k++] = s[i];
            continue;
        }
        if (i + 2 >= n) {
            free(t);
            return;
        }
        int hi = hexv(s[i + 1]), lo = hexv(s[i + 2]);
        if (hi < 0 || lo < 0) {
            free(t);
            return;
        }
        t[k++] = (char)(hi * 16 + lo);
        i += 2;
    }
    t[k] = 0;
    if (cc_utf8_valid((const uint8_t *)t, k) && !memchr(t, 0, k)) memcpy(s, t, k + 1);
    free(t);
}

static const char *const k_prefixes[] = { "emoji-items/", "emoji-packs/" };

bool cc_stk_object_key(const char *image_object_key, const char *image_url, char *out, size_t cap) {
    if (!out || !cap) return false;
    out[0] = 0;
    if (image_object_key && trim_into(image_object_key, out, cap)) return true;
    char raw[STK_KEY_MAX * 2 + 1];
    if (!image_url || !trim_into(image_url, raw, sizeof raw)) return false;
    /* 有协议（scheme://）：取路径部分；否则去掉 ? 或 # 之后 */
    char *path = raw;
    char *sch = strstr(raw, "://");
    bool scheme = false;
    if (sch) {
        scheme = true;
        for (char *p = raw; p < sch; p++) {
            char ch = *p;
            if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '+' || ch == '-' ||
                  ch == '.') ||
                (p == raw && !((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z'))))
                scheme = false;
        }
    }
    if (scheme) {
        char *slash = strchr(sch + 3, '/');
        if (!slash) return false;
        path = slash;
    }
    char *q = strpbrk(path, "?#");
    if (q) *q = 0;
    pct_decode(path);
    for (size_t i = 0; i < sizeof k_prefixes / sizeof k_prefixes[0]; i++) {
        const char *pre = k_prefixes[i];
        size_t pl = strlen(pre);
        const char *hit = NULL;
        if (!strncmp(path, pre, pl)) hit = path;
        else {
            char seg[32];
            snprintf(seg, sizeof seg, "/%s", pre);
            const char *f = strstr(path, seg);
            if (f) hit = f + 1;
        }
        if (hit) {
            size_t hl = strlen(hit);
            if (hl >= cap) return false;
            memcpy(out, hit, hl + 1);
            return true;
        }
    }
    return false;
}

/* ---------------------------------------------------------------- 规范化 */

/* 可选文字（名称、简介）：去首尾空白；超过 STK_KEY_MAX 字节时在 UTF-8 字符边界截断并置 *trunc（可为 NULL），不变成 null */
static void w_opt_str(cj_writer *w, const char *k, const char *v, bool *trunc) {
    cj_w_key(w, k);
    char t[STK_KEY_MAX + 1];
    if (v && trim_into(v, t, sizeof t)) {
        cj_w_str(w, t);
        return;
    }
    if (!v || !too_long(v, sizeof t)) {
        cj_w_null(w);
        return;
    }
    size_t len = 0, off = cc_utf8_trim_space(v, strlen(v), &len);
    size_t n = sizeof t - 1;
    while (n > 0 && ((unsigned char)v[off + n] & 0xC0) == 0x80) n--; /* v[off+n] 是下一个字符的开头才停 */
    memcpy(t, v + off, n);
    t[n] = 0;
    if (trunc) *trunc = true;
    cj_w_str(w, t);
}

/* 包对象（不含 items）写进 w：{"id","name","description","icon_object_key","pack_type" */
static bool w_pack_head(cj_writer *w, const cj_val *p, bool *trunc) {
    const char *id = jstr(p, "id");
    if (!cj_is_obj(p) || !id_ok(id)) return false;
    cj_w_key(w, "id");
    cj_w_str(w, id);
    cj_w_key(w, "name");
    cj_w_str(w, jstr(p, "name") ? jstr(p, "name") : "");
    w_opt_str(w, "description", jstr(p, "description"), trunc);
    char key[STK_KEY_MAX + 1];
    cj_w_key(w, "icon_object_key");
    bool ik = cc_stk_object_key(jstr(p, "icon_object_key"), jstr(p, "icon_url"), key, sizeof key);
    if (!ik && trunc && too_long(jstr(p, "icon_object_key"), sizeof key)) *trunc = true; /* 图标只是装饰：占位 */
    cj_w_str(w, ik ? key : NULL);
    cj_w_key(w, "pack_type");
    cj_w_int(w, cj_get_sint(cj_obj_get(p, "pack_type")));
    return true;
}

char *cc_stk_norm_pack(const void *pv, size_t room_left, size_t *items, bool *trunc) {
    const cj_val *pw = (const cj_val *)pv;
    *items = 0;
    const cj_val *p = cj_obj_get(pw, "pack");
    const cj_val *arr = cj_obj_get(pw, "items");
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    if (!w_pack_head(&w, p, trunc)) {
        cj_w_free(&w);
        return NULL;
    }
    const char *pid = jstr(p, "id");
    cj_w_key(&w, "items");
    cj_w_arr_begin(&w);
    for (size_t i = 0; i < cj_arr_size(arr); i++) {
        const cj_val *it = cj_arr_get(arr, i);
        const char *iid = jstr(it, "id");
        if (!cj_is_obj(it) || !id_ok(iid)) continue;
        const char *ipk = jstr(it, "pack_id");
        if (ipk && strcmp(ipk, pid) != 0) continue; /* 不属于这个包的贴纸发出去服务端会 400：不列 */
        if (*items >= room_left) {
            *trunc = true;
            break;
        }
        char key[STK_KEY_MAX + 1];
        bool hk = cc_stk_object_key(jstr(it, "image_object_key"), jstr(it, "image_url"), key, sizeof key);
        if (!hk && too_long(jstr(it, "image_object_key"), sizeof key)) { /* 键放不下：不能写成 null（会当成没有图），整项不列 */
            *trunc = true;
            continue;
        }
        cj_w_obj_begin(&w);
        cj_w_key(&w, "id");
        cj_w_str(&w, iid);
        w_opt_str(&w, "name", jstr(it, "name"), trunc);
        cj_w_key(&w, "image_object_key");
        cj_w_str(&w, hk ? key : NULL);
        cj_w_key(&w, "sort_order");
        cj_w_int(&w, cj_get_sint(cj_obj_get(it, "sort_order")));
        cj_w_obj_end(&w);
        (*items)++;
    }
    cj_w_arr_end(&w);
    cj_w_obj_end(&w);
    return cj_w_finish(&w, NULL);
}

/* 规范化后的包数组 → 索引；返回贴纸数，内存不足 (size_t)-1 */
static size_t index_items(const cj_val *packs, stk_item **out) {
    *out = NULL;
    size_t total = 0;
    for (size_t i = 0; i < cj_arr_size(packs); i++) total += cj_arr_size(cj_obj_get(cj_arr_get(packs, i), "items"));
    if (!total) return 0;
    stk_item *v = calloc(total, sizeof *v);
    if (!v) return (size_t)-1;
    size_t k = 0;
    for (size_t i = 0; i < cj_arr_size(packs); i++) {
        const cj_val *p = cj_arr_get(packs, i);
        const char *pid = jstr(p, "id");
        const cj_val *arr = cj_obj_get(p, "items");
        for (size_t j = 0; pid && j < cj_arr_size(arr) && k < total; j++) {
            const cj_val *it = cj_arr_get(arr, j);
            const char *iid = jstr(it, "id"), *key = jstr(it, "image_object_key");
            if (!id_ok(pid) || !id_ok(iid)) continue;
            snprintf(v[k].pack, sizeof v[k].pack, "%s", pid);
            snprintf(v[k].item, sizeof v[k].item, "%s", iid);
            if (key && !(v[k].key = dups(key))) {
                items_free(v, k);
                return (size_t)-1;
            }
            k++;
        }
    }
    *out = v;
    return k;
}

/* ---------------------------------------------------------------- 状态 */

cc_stk *cc_stk_new(const cc_stk_host *h) {
    cc_stk *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->h = *h;
    cc_mutex_init(&s->mu);
    return s;
}

static void clear_locked(cc_stk *s) {
    free(s->packs);
    s->packs = NULL;
    items_free(s->items, s->nitems);
    s->items = NULL;
    s->nitems = s->npacks = 0;
    s->src = 0;
    s->trunc = false;
    s->loaded_ms = 0;
    s->reload_queued = false;
}

void cc_stk_free(cc_stk *s) {
    if (!s) return;
    clear_locked(s);
    cc_mutex_destroy(&s->mu);
    free(s);
}

void cc_stk_reset(cc_stk *s) {
    if (!s) return;
    cc_mutex_lock(&s->mu);
    clear_locked(s);
    s->sess = 0;
    cc_mutex_unlock(&s->mu);
}

static bool sess_ok(cc_stk *s, uint64_t sess) { return sess && s->h.session(s->h.ctx, NULL, 0) == sess; }

/* 已归另一个会话（锁外 sess_ok 之后又换了）：sess 这一代的结果不再写进来（持锁） */
static bool stale_locked(const cc_stk *s, uint64_t sess) { return s->sess != 0 && s->sess != sess; }

static void own_locked(cc_stk *s, uint64_t sess) {
    if (s->sess != sess) {
        clear_locked(s);
        s->sess = sess;
    }
}

bool cc_stk_loaded(cc_stk *s) {
    if (!s) return false;
    cc_mutex_lock(&s->mu);
    bool l = s->src != 0;
    cc_mutex_unlock(&s->mu);
    return l;
}

static void emit(cc_stk *s, uint32_t kind, cc_req req, char *payload) { s->h.emit(s->h.ctx, kind, req, 0, NULL, payload); }

static void done(cc_stk *s, cc_req req, char *payload) {
    if (req) emit(s, CC_EV_DONE, req, payload ? payload : dups("{}"));
    else free(payload);
}

static void emit_packs(cc_stk *s) {
    cc_mutex_lock(&s->mu);
    char buf[160];
    snprintf(buf, sizeof buf, "{\"count\":%zu,\"items\":%zu,\"source\":\"%s\",\"truncated\":%s}", s->npacks, s->nitems,
             s->src == 2 ? "server" : s->src == 1 ? "cache" : "none", s->trunc ? "true" : "false");
    cc_mutex_unlock(&s->mu);
    emit(s, CC_EV_STICKER_PACKS, 0, dups(buf));
}

static int call(cc_stk *s, const char *method, const char *path, const cc_api_kv *qv, size_t nq, cc_net_cancel *cancel,
                cc_api_result *r) {
    cc_api_req q;
    memset(&q, 0, sizeof q);
    q.method = method;
    q.path = path;
    q.query = qv;
    q.nquery = nq;
    q.cancel = cancel;
    memset(r, 0, sizeof *r);
    return s->h.call(s->h.ctx, &q, r);
}

#define CANCELLED(s, req)                                                                                \
    do {                                                                                                 \
        if (req) (s)->h.fail_local((s)->h.ctx, (req), CC_FAIL_CANCELLED, CC_ERR_ABORTED, "会话已变化"); \
    } while (0)

/* 换上一份包数组（packs_json 接管）；src 1 缓存 / 2 服务端。缓存只在还没有服务端结果时用。返回是否换了 */
static bool adopt(cc_stk *s, uint64_t sess, char *packs_json, size_t npacks, bool trunc, int64_t at, int src) {
    cj_doc *d = cj_read(packs_json, strlen(packs_json), NULL);
    stk_item *items = NULL;
    size_t n = index_items(cj_doc_get_root(d), &items);
    cj_doc_free(d);
    if (n == (size_t)-1) {
        free(packs_json);
        return false;
    }
    bool ch = false;
    cc_mutex_lock(&s->mu);
    if (!stale_locked(s, sess) && src >= s->src) { /* 服务端总能替换；缓存只替换缓存（移除后就地删）或空 */
        own_locked(s, sess);
        free(s->packs);
        items_free(s->items, s->nitems);
        s->packs = packs_json;
        s->npacks = npacks;
        s->items = items;
        s->nitems = n;
        s->trunc = trunc;
        s->loaded_ms = at;
        s->src = src;
        packs_json = NULL;
        items = NULL;
        ch = true;
    }
    cc_mutex_unlock(&s->mu);
    free(packs_json);
    items_free(items, items ? n : 0);
    return ch;
}

/* stickers.dat：{"v":1,"loaded_at_ms":n,"truncated":b,"packs":[…]}（后台线程） */
static void save(cc_stk *s, uint64_t sess) {
    struct cc_db *db = s->h.db ? s->h.db(s->h.ctx) : NULL;
    if (!db) return;
    char *out = NULL;
    cc_mutex_lock(&s->mu);
    if (s->sess == sess && s->src == 2 && s->packs) {
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "v");
        cj_w_int(&w, 1);
        cj_w_key(&w, "loaded_at_ms");
        cj_w_int(&w, s->loaded_ms);
        cj_w_key(&w, "truncated");
        cj_w_bool(&w, s->trunc);
        cj_w_key(&w, "packs");
        cj_w_raw(&w, s->packs, strlen(s->packs));
        cj_w_obj_end(&w);
        out = cj_w_finish(&w, NULL);
    }
    cc_mutex_unlock(&s->mu);
    if (!out) return;
    if (sess_ok(s, sess)) { /* 已换账号：不写进新账号的目录 */
        int rc = cc_db_blob_put(db, CC_DB_STICKERS_NAME, out);
        if (rc) cc_log(CC_LOG_WARN, TAG, "save packs rc=%d", rc);
    }
    free(out);
}

void cc_stk_on_login(cc_stk *s, uint64_t sess) {
    if (!s || !sess) return;
    struct cc_db *db = s->h.db ? s->h.db(s->h.ctx) : NULL;
    char *raw = NULL;
    if (!db || cc_db_blob_get(db, CC_DB_STICKERS_NAME, &raw) != 0 || !raw) return;
    cj_doc *d = cj_read(raw, strlen(raw), NULL);
    free(raw);
    const cj_val *v = cj_doc_get_root(d);
    const cj_val *packs = cj_obj_get(v, "packs");
    bool valid = cj_is_obj(v) && cj_get_sint(cj_obj_get(v, "v")) == 1 && cj_is_arr(packs);
    char *pj = valid ? cj_val_write(packs, NULL) : NULL;
    size_t np = valid ? cj_arr_size(packs) : 0;
    int64_t at = valid ? cj_get_sint(cj_obj_get(v, "loaded_at_ms")) : 0;
    const cj_val *tv = cj_obj_get(v, "truncated");
    bool trunc = valid && cj_is_bool(tv) && cj_get_bool(tv);
    cj_doc_free(d);
    if (!valid) {
        cc_log(CC_LOG_WARN, TAG, "packs cache unreadable, ignored");
        return;
    }
    if (!pj || !sess_ok(s, sess)) {
        free(pj);
        return;
    }
    if (adopt(s, sess, pj, np, trunc, at, 1)) emit_packs(s);
}

/* ---------------------------------------------------------------- 命令 */

/* 拉我的贴纸包；req 为 0 时是内部重拉（失败只记日志）。返回 true 表示成功换上了 */
static bool fetch_my(cc_stk *s, cc_req req, uint64_t sess, cc_net_cancel *cancel) {
    cc_api_result r;
    int rc = call(s, NULL, "/emoji-packs/my", NULL, 0, cancel, &r);
    if (!sess_ok(s, sess)) {
        cc_api_result_free(&r);
        CANCELLED(s, req);
        return false;
    }
    if (rc != 0) {
        if (req) s->h.emit_fail(s->h.ctx, req, &r, NULL);
        else cc_log(CC_LOG_WARN, TAG, "reload failed status=%ld", r.status);
        cc_api_result_free(&r);
        return false;
    }
    const cj_val *arr = r.payload;
    if (!cj_is_arr(arr)) {
        cc_api_result_free(&r);
        if (req) s->h.fail_local(s->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "贴纸包列表格式不对");
        return false;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_arr_begin(&w);
    size_t np = 0, ni = 0;
    bool trunc = false;
    for (size_t i = 0; i < cj_arr_size(arr); i++) {
        if (np >= STK_PACKS_MAX) {
            trunc = true;
            break;
        }
        size_t k = 0;
        char *pj = cc_stk_norm_pack(cj_arr_get(arr, i), STK_ITEMS_MAX - ni, &k, &trunc);
        if (!pj) continue;
        cj_w_raw(&w, pj, strlen(pj));
        free(pj);
        np++;
        ni += k;
    }
    cj_w_arr_end(&w);
    cc_api_result_free(&r);
    char *packs = cj_w_finish(&w, NULL);
    if (!packs) {
        if (req) s->h.fail_local(s->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
        return false;
    }
    if (!adopt(s, sess, packs, np, trunc, wall_ms(), 2)) {
        CANCELLED(s, req); /* 已归新会话（或内存不足） */
        return false;
    }
    save(s, sess);
    emit_packs(s);
    if (req) {
        char buf[128];
        snprintf(buf, sizeof buf, "{\"count\":%zu,\"items\":%zu,\"truncated\":%s}", np, ni, trunc ? "true" : "false");
        done(s, req, dups(buf));
    }
    return true;
}

static void run_my(cc_stk *s, cc_req req, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(s, sess)) {
        CANCELLED(s, req);
        return;
    }
    cc_mutex_lock(&s->mu);
    if (!stale_locked(s, sess)) {
        own_locked(s, sess);
        if (!req) s->reload_queued = false;
    }
    cc_mutex_unlock(&s->mu);
    fetch_my(s, req, sess, cancel);
}

/* 包是否在我的贴纸包里（持锁）：1 在，0 不在，-1 还不知道（没加载过） */
static int added_locked(cc_stk *s, const char *pid) {
    if (!s->src) return -1;
    for (size_t i = 0; i < s->nitems; i++)
        if (!strcmp(s->items[i].pack, pid)) return 1;
    /* 没有贴纸的包也算：查包数组 */
    if (s->packs) {
        char pat[STK_ID_MAX + 16];
        snprintf(pat, sizeof pat, "{\"id\":\"%s\",", pid);
        if (strstr(s->packs, pat)) return 1;
    }
    return 0;
}

/* 可添加 / 搜索：DONE {"packs":[{包头…,"added":true|false|null}]} */
static void run_list(cc_stk *s, cc_req req, const char *keyword, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(s, sess)) {
        CANCELLED(s, req);
        return;
    }
    cc_api_kv q[1] = { { "keyword", keyword } };
    cc_api_result r;
    int rc = keyword ? call(s, NULL, "/emoji-packs/search", q, 1, cancel, &r)
                     : call(s, NULL, "/emoji-packs/available", NULL, 0, cancel, &r);
    if (!sess_ok(s, sess)) {
        cc_api_result_free(&r);
        CANCELLED(s, req);
        return;
    }
    if (rc != 0) {
        s->h.emit_fail(s->h.ctx, req, &r, NULL);
        cc_api_result_free(&r);
        return;
    }
    if (!cj_is_arr(r.payload)) {
        cc_api_result_free(&r);
        s->h.fail_local(s->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "贴纸包列表格式不对");
        return;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "packs");
    cj_w_arr_begin(&w);
    size_t n = 0;
    bool trunc = false;
    for (size_t i = 0; i < cj_arr_size(r.payload); i++) {
        const cj_val *p = cj_arr_get(r.payload, i);
        const char *pid = jstr(p, "id");
        if (!cj_is_obj(p) || !id_ok(pid)) continue;
        if (n >= STK_PACKS_MAX) {
            trunc = true;
            break;
        }
        cj_w_obj_begin(&w);
        w_pack_head(&w, p, &trunc);
        cc_mutex_lock(&s->mu);
        int added = s->sess == sess ? added_locked(s, pid) : -1;
        cc_mutex_unlock(&s->mu);
        cj_w_key(&w, "added");
        if (added < 0) cj_w_null(&w);
        else cj_w_bool(&w, added == 1);
        cj_w_obj_end(&w);
        n++;
    }
    cj_w_arr_end(&w);
    cj_w_key(&w, "truncated");
    cj_w_bool(&w, trunc);
    cj_w_obj_end(&w);
    cc_api_result_free(&r);
    char *out = cj_w_finish(&w, NULL);
    if (out) done(s, req, out);
    else s->h.fail_local(s->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
}

/* 就地删掉一个包（移除成功后、重拉之前） */
static bool drop_pack(cc_stk *s, uint64_t sess, const char *pid) {
    char *packs = NULL;
    cc_mutex_lock(&s->mu);
    if (s->sess == sess && s->packs) packs = dups(s->packs);
    size_t np = s->npacks;
    bool trunc = s->trunc;
    int64_t at = s->loaded_ms;
    int src = s->src;
    cc_mutex_unlock(&s->mu);
    if (!packs) return false;
    cj_doc *d = cj_read(packs, strlen(packs), NULL);
    free(packs);
    const cj_val *arr = cj_doc_get_root(d);
    cj_writer w;
    cj_w_init(&w);
    cj_w_arr_begin(&w);
    bool hit = false;
    for (size_t i = 0; i < cj_arr_size(arr); i++) {
        const cj_val *p = cj_arr_get(arr, i);
        const char *id = jstr(p, "id");
        if (id && !strcmp(id, pid)) {
            hit = true;
            continue;
        }
        cj_w_val(&w, p);
    }
    cj_w_arr_end(&w);
    cj_doc_free(d);
    char *out = cj_w_finish(&w, NULL);
    if (!hit || !out) {
        free(out);
        return false;
    }
    return adopt(s, sess, out, np ? np - 1 : 0, trunc, at, src == 2 ? 2 : 1);
}

static void run_add_remove(cc_stk *s, cc_req req, int kind, const char *pid, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(s, sess)) {
        CANCELLED(s, req);
        return;
    }
    if (!id_ok(pid)) {
        s->h.fail_local(s->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "贴纸包参数不对");
        return;
    }
    bool add = kind == CC_STK_CMD_ADD;
    char path[STK_ID_MAX + 32];
    snprintf(path, sizeof path, add ? "/emoji-packs/%s/add" : "/emoji-packs/%s/remove", pid);
    cc_api_result r;
    int rc = call(s, add ? "POST" : "DELETE", path, NULL, 0, cancel, &r);
    if (!sess_ok(s, sess)) {
        cc_api_result_free(&r);
        CANCELLED(s, req);
        return;
    }
    if (rc != 0) {
        s->h.emit_fail(s->h.ctx, req, &r, NULL);
        cc_api_result_free(&r);
        return;
    }
    cc_api_result_free(&r);
    /* WS 没有贴纸包事件：本机自己更新。移除先就地删（界面立刻少一个），再整表重拉（加了什么、包内贴纸以服务端为准） */
    if (!add && drop_pack(s, sess, pid)) emit_packs(s);
    bool reloaded = fetch_my(s, 0, sess, cancel);
    if (!sess_ok(s, sess)) { /* 重拉期间换了会话：以取消结束，不给新会话推旧结果 */
        CANCELLED(s, req);
        return;
    }
    char buf[STK_ID_MAX + 96];
    snprintf(buf, sizeof buf, "{\"pack_id\":\"%s\",\"op\":\"%s\",\"reloaded\":%s}", pid, add ? "add" : "remove",
             reloaded ? "true" : "false");
    done(s, req, dups(buf));
}

void cc_stk_run(cc_stk *s, int kind, cc_req req, const char *a, uint64_t sess, cc_net_cancel *cancel) {
    if (!s) return;
    switch (kind) {
    case CC_STK_CMD_MY: run_my(s, req, sess, cancel); break;
    case CC_STK_CMD_AVAILABLE: run_list(s, req, NULL, sess, cancel); break;
    case CC_STK_CMD_SEARCH:
        if (!a || !*a) s->h.fail_local(s->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "关键字为空");
        else run_list(s, req, a, sess, cancel);
        break;
    case CC_STK_CMD_ADD:
    case CC_STK_CMD_REMOVE: run_add_remove(s, req, kind, a, sess, cancel); break;
    case CC_STK_CMD_RELOAD: {
        cc_mutex_lock(&s->mu);
        bool q = s->sess == sess && s->src != 0 && !s->reload_queued;
        if (q) s->reload_queued = true;
        cc_mutex_unlock(&s->mu);
        if (q && !s->h.enqueue(s->h.ctx, CC_STK_CMD_MY, NULL, 0, sess)) {
            cc_mutex_lock(&s->mu);
            s->reload_queued = false;
            cc_mutex_unlock(&s->mu);
        }
        break;
    }
    default:
        if (req) s->h.fail_local(s->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "未知命令");
        break;
    }
}

/* ---------------------------------------------------------------- 读接口 */

int cc_stk_packs_get(cc_stk *s, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    if (!s || !buf || !cap) return CC_ERR_INVALID;
    cc_mutex_lock(&s->mu);
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "source");
    cj_w_str(&w, s->src == 2 ? "server" : s->src == 1 ? "cache" : "none");
    cj_w_key(&w, "loaded_at_ms");
    cj_w_int(&w, s->loaded_ms);
    cj_w_key(&w, "truncated");
    cj_w_bool(&w, s->trunc);
    cj_w_key(&w, "packs");
    if (s->packs) cj_w_raw(&w, s->packs, strlen(s->packs));
    else {
        cj_w_arr_begin(&w);
        cj_w_arr_end(&w);
    }
    cj_w_obj_end(&w);
    cc_mutex_unlock(&s->mu);
    char *out = cj_w_finish(&w, NULL);
    if (!out) return CC_ERR_NOMEM;
    int rc = copy_out(out, buf, cap);
    free(out);
    return rc;
}

int cc_stk_item_key(cc_stk *s, const char *pack_id, const char *item_id, char *out, size_t cap) {
    if (out && cap) out[0] = 0;
    if (!s || !id_ok(pack_id) || !id_ok(item_id) || !out || !cap) return CC_ERR_INVALID;
    int rc = 1;
    cc_mutex_lock(&s->mu);
    for (size_t i = 0; i < s->nitems; i++) {
        const stk_item *it = &s->items[i];
        if (strcmp(it->item, item_id) != 0 || strcmp(it->pack, pack_id) != 0) continue;
        if (it->key && strlen(it->key) < cap) {
            memcpy(out, it->key, strlen(it->key) + 1);
            rc = 0;
        }
        break;
    }
    cc_mutex_unlock(&s->mu);
    return rc;
}
