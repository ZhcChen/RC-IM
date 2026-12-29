/* 服务端保存的用户设置（合同与规则见 usersettings.h）。 */
#include "usersettings.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "db.h"
#include "json.h"
#include "log.h"
#include "model_json.h"
#include "thread.h"

#define TAG "usersettings"

enum { F_ENUM, F_BOOL, F_LANG, F_LANGS };

static const struct {
    const char *k;
    int t;
} k_fields[] = {
    { "last_seen_visibility", F_ENUM },   { "phone_visibility", F_ENUM },        { "friend_request_policy", F_ENUM },
    { "group_invite_policy", F_ENUM },    { "discoverable_by_phone", F_BOOL },   { "read_receipts_enabled", F_BOOL },
    { "notify_private", F_BOOL },         { "notify_group", F_BOOL },            { "notify_show_preview", F_BOOL },
    { "link_preview_enabled", F_BOOL },   { "translate_receive_auto", F_BOOL },  { "translate_keep_original", F_BOOL },
    { "translate_target_lang", F_LANG },  { "translate_skip_langs", F_LANGS },
};
#define NF (sizeof k_fields / sizeof k_fields[0])

struct cc_us {
    cc_us_host h;
    cc_mutex mu;
    uint64_t sess;
    int src;       /* 0 没有，1 缓存，2 服务端 */
    int supported; /* -1 不知道，0 不支持（404 / 405），1 支持 */
    char *val[NF]; /* 界面看到的值（JSON 文本）；NULL 不知道 */
    char *base[NF]; /* 有修改在途时：服务端最近确认的值（回滚到它） */
    int pend[NF];   /* 在途修改的序号（0 没有） */
    int seq;
    char *updated_at;
    int64_t upd_ms;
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

static void set_str(char **slot, char *v) {
    free(*slot);
    *slot = v;
}

static int field_of(const char *k) {
    for (size_t i = 0; k && i < NF; i++)
        if (!strcmp(k_fields[i].k, k)) return (int)i;
    return -1;
}

static bool sp(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v'; }

/* 语言码 → "zh" / "en" / "es"；与服务端 Lang::parse（api/src/services/translation.rs）同一张白名单：去首尾空白、
 * 不分大小写，只认 zh / zh-cn / zh-hans、en / en-us / en-gb、es / es-mx / es-419，其余（zh-TW、es-ES、下划线写法）拒绝 */
const char *cc_us_lang_norm(const char *s) {
    if (!s) return NULL;
    static const struct {
        const char *in, *code;
    } ok[] = { { "zh", "zh" }, { "zh-cn", "zh" }, { "zh-hans", "zh" }, { "en", "en" },   { "en-us", "en" },
               { "en-gb", "en" }, { "es", "es" },    { "es-mx", "es" },   { "es-419", "es" } };
    while (sp(*s)) s++;
    size_t n = strlen(s);
    while (n && sp(s[n - 1])) n--;
    char lo[8];
    if (n == 0 || n >= sizeof lo) return NULL;
    for (size_t i = 0; i < n; i++) lo[i] = (char)(s[i] >= 'A' && s[i] <= 'Z' ? s[i] + 32 : s[i]);
    lo[n] = 0;
    for (size_t i = 0; i < sizeof ok / sizeof ok[0]; i++)
        if (!strcmp(lo, ok[i].in)) return ok[i].code;
    return NULL;
}

static void why_set(int *why, int v) {
    if (why && !*why) *why = v;
}

/* 一个字段的值 → 规范化 JSON 文本写进 w（不合法返回 false，w 不动） */
static bool w_field(cj_writer *w, int t, const cj_val *v, int *why) {
    switch (t) {
    case F_ENUM:
        if (!cj_is_int(v) || cj_get_sint(v) < 0 || cj_get_sint(v) > 2) return false;
        cj_w_int(w, cj_get_sint(v));
        return true;
    case F_BOOL:
        if (!cj_is_bool(v)) return false;
        cj_w_bool(w, cj_get_bool(v));
        return true;
    case F_LANG: {
        if (cj_is_null(v)) {
            cj_w_null(w);
            return true;
        }
        const char *l = cj_is_str(v) ? cc_us_lang_norm(cj_get_str(v)) : NULL;
        if (!l) return false;
        cj_w_str(w, l);
        return true;
    }
    case F_LANGS: {
        if (!cj_is_arr(v)) return false;
        if (cj_arr_size(v) > US_SKIP_LANGS_MAX) { /* 服务端按去重前的个数 */
            why_set(why, CC_US_CHECK_TOO_MANY);
            return false;
        }
        const char *seen[US_SKIP_LANGS_MAX];
        size_t n = 0;
        for (size_t i = 0; i < cj_arr_size(v); i++) {
            const cj_val *x = cj_arr_get(v, i);
            const char *l = cj_is_str(x) ? cc_us_lang_norm(cj_get_str(x)) : NULL;
            if (!l) return false;
            bool dup = false;
            for (size_t j = 0; j < n; j++) dup |= seen[j] == l;
            if (!dup) seen[n++] = l;
        }
        cj_w_arr_begin(w);
        for (size_t j = 0; j < n; j++) cj_w_str(w, seen[j]);
        cj_w_arr_end(w);
        return true;
    }
    default: return false;
    }
}

/* 单个值 → malloc 的 JSON 文本 */
static char *field_json(int t, const cj_val *v) {
    cj_writer w;
    cj_w_init(&w);
    if (!w_field(&w, t, v, NULL)) {
        cj_w_free(&w);
        return NULL;
    }
    return cj_w_finish(&w, NULL);
}

char *cc_us_patch_norm(const char *json, int *why) {
    if (why) *why = CC_US_CHECK_OK;
    cj_doc *d = json ? cj_read(json, strlen(json), NULL) : NULL;
    const cj_val *o = cj_doc_get_root(d);
    if (!cj_is_obj(o) || !cj_obj_size(o)) {
        cj_doc_free(d);
        why_set(why, CC_US_CHECK_INVALID);
        return NULL;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    bool ok = true;
    bool seen[NF] = { false };
    for (size_t i = 0; ok && i < cj_obj_size(o); i++) {
        int f = field_of(cj_get_str(cj_obj_key_at(o, i)));
        if (f < 0 || seen[f]) {
            ok = false; /* 未知键（服务端 400）或重复键 */
            break;
        }
        seen[f] = true;
        cj_w_key(&w, k_fields[f].k);
        ok = w_field(&w, k_fields[f].t, cj_obj_val_at(o, i), why);
    }
    cj_w_obj_end(&w);
    cj_doc_free(d);
    if (!ok) {
        cj_w_free(&w);
        why_set(why, CC_US_CHECK_INVALID);
        return NULL;
    }
    return cj_w_finish(&w, NULL);
}

static bool uuid_ok(const char *s) {
    if (!s || strlen(s) != 36) return false;
    for (int i = 0; i < 36; i++) {
        char c = s[i];
        bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        if (dash ? c != '-' : !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
    }
    return true;
}

char *cc_us_px_list_norm(const char *json, const char *self, int *why) {
    if (why) *why = CC_US_CHECK_OK;
    if (!json || !*json) return dups("[]");
    cj_doc *d = cj_read(json, strlen(json), NULL);
    const cj_val *a = cj_doc_get_root(d);
    if (!cj_is_arr(a)) {
        cj_doc_free(d);
        why_set(why, CC_US_CHECK_INVALID);
        return NULL;
    }
    char (*ids)[37] = calloc(cj_arr_size(a) + 1, sizeof *ids);
    size_t n = 0;
    bool ok = ids != NULL;
    for (size_t i = 0; ok && i < cj_arr_size(a); i++) {
        const cj_val *x = cj_arr_get(a, i);
        const char *s = cj_is_str(x) ? cj_get_str(x) : NULL;
        if (!uuid_ok(s)) {
            ok = false;
            why_set(why, CC_US_CHECK_BAD_ID);
            break;
        }
        char lo[37], me[37] = "";
        for (int k = 0; k < 37; k++) lo[k] = (char)(s[k] >= 'A' && s[k] <= 'F' ? s[k] + 32 : s[k]);
        for (int k = 0; self && uuid_ok(self) && k < 37; k++) me[k] = (char)(self[k] >= 'A' && self[k] <= 'F' ? self[k] + 32 : self[k]);
        if (me[0] && !strcmp(lo, me)) {
            ok = false; /* 服务端：不能包含自己 */
            why_set(why, CC_US_CHECK_SELF);
            break;
        }
        bool dup = false;
        for (size_t j = 0; j < n && !dup; j++) dup = !strcmp(ids[j], lo);
        if (!dup) memcpy(ids[n++], lo, 37);
    }
    cj_doc_free(d);
    if (ok && n > US_PX_MAX) why_set(why, CC_US_CHECK_TOO_MANY);
    if (!ok || n > US_PX_MAX) {
        free(ids);
        why_set(why, CC_US_CHECK_INVALID); /* 内存不足 */
        return NULL;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_arr_begin(&w);
    for (size_t j = 0; j < n; j++) cj_w_str(&w, ids[j]);
    cj_w_arr_end(&w);
    free(ids);
    return cj_w_finish(&w, NULL);
}

char *cc_us_px_body(const char *always, const char *never, const char *self, int *why) {
    int wa = 0, wn = 0;
    char *a = cc_us_px_list_norm(always, self, &wa), *n = cc_us_px_list_norm(never, self, &wn);
    if (why) *why = wa ? wa : wn;
    char *out = NULL;
    if (a && n) {
        cj_doc *da = cj_read(a, strlen(a), NULL), *dn = cj_read(n, strlen(n), NULL);
        const cj_val *va = cj_doc_get_root(da), *vn = cj_doc_get_root(dn);
        bool overlap = false;
        for (size_t i = 0; !overlap && i < cj_arr_size(va); i++)
            for (size_t j = 0; !overlap && j < cj_arr_size(vn); j++)
                overlap = !strcmp(cj_get_str(cj_arr_get(va, i)), cj_get_str(cj_arr_get(vn, j)));
        cj_doc_free(da);
        cj_doc_free(dn);
        if (!overlap) {
            size_t len = strlen(a) + strlen(n) + 40;
            out = malloc(len);
            if (out) snprintf(out, len, "{\"always_allow\":%s,\"never_allow\":%s}", a, n);
            else why_set(why, CC_US_CHECK_INVALID);
        } else {
            why_set(why, CC_US_CHECK_OVERLAP);
        }
    }
    free(a);
    free(n);
    return out;
}

/* ---------------------------------------------------------------- 状态 */

cc_us *cc_us_new(const cc_us_host *h) {
    cc_us *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->h = *h;
    s->supported = -1;
    cc_mutex_init(&s->mu);
    return s;
}

static void clear_locked(cc_us *s) {
    for (size_t i = 0; i < NF; i++) {
        set_str(&s->val[i], NULL);
        set_str(&s->base[i], NULL);
        s->pend[i] = 0;
    }
    set_str(&s->updated_at, NULL);
    s->upd_ms = 0;
    s->src = 0;
    s->supported = -1;
    s->reload_queued = false;
}

void cc_us_free(cc_us *s) {
    if (!s) return;
    clear_locked(s);
    cc_mutex_destroy(&s->mu);
    free(s);
}

void cc_us_reset(cc_us *s) {
    if (!s) return;
    cc_mutex_lock(&s->mu);
    clear_locked(s);
    s->sess = 0;
    cc_mutex_unlock(&s->mu);
}

static bool sess_ok(cc_us *s, uint64_t sess) { return sess && s->h.session(s->h.ctx, NULL, 0) == sess; }

/* 结果归 sess（持锁）：已归另一个会话返回 false；还没归属（刚 reset）就认领 */
static bool own_locked(cc_us *s, uint64_t sess) {
    if (s->sess && s->sess != sess) return false;
    if (s->sess != sess) {
        clear_locked(s);
        s->sess = sess;
    }
    return true;
}

bool cc_us_loaded(cc_us *s) {
    if (!s) return false;
    cc_mutex_lock(&s->mu);
    bool l = s->src != 0;
    cc_mutex_unlock(&s->mu);
    return l;
}

static void emit_changed(cc_us *s) {
    cc_mutex_lock(&s->mu);
    int pending = 0;
    for (size_t i = 0; i < NF; i++) pending += s->pend[i] != 0;
    char buf[128];
    snprintf(buf, sizeof buf, "{\"source\":\"%s\",\"pending\":%d}", s->src == 2 ? "server" : s->src == 1 ? "cache" : "none",
             pending);
    cc_mutex_unlock(&s->mu);
    s->h.emit(s->h.ctx, CC_EV_USER_SETTINGS, 0, 0, NULL, dups(buf));
}

static void done(cc_us *s, cc_req req, char *payload) {
    if (req) s->h.emit(s->h.ctx, CC_EV_DONE, req, 0, NULL, payload ? payload : dups("{}"));
    else free(payload);
}

/* 设置 JSON（持锁）：界面值，或确认值（缓存落盘用：在途字段写回滚基准，并带 updated_at） */
static char *settings_json_locked(cc_us *s, bool confirmed) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    for (size_t i = 0; i < NF; i++) {
        const char *v = confirmed && s->pend[i] ? s->base[i] : s->val[i];
        if (!v) continue;
        cj_w_key(&w, k_fields[i].k);
        cj_w_raw(&w, v, strlen(v));
    }
    if (confirmed && s->updated_at) {
        cj_w_key(&w, "updated_at");
        cj_w_str(&w, s->updated_at);
    }
    cj_w_obj_end(&w);
    return cj_w_finish(&w, NULL);
}

/* 合并一份服务端设置（v 为扁平对象）。按 updated_at：比当前服务端数据旧的整份忽略（相同或缺时间照常合并；当前只是缓存时以服务端为准）。
 * 在途字段只更新回滚基准。src 1 缓存 / 2 服务端（缓存只在还没有服务端结果时用）。返回是否合并了 */
static bool merge(cc_us *s, uint64_t sess, const cj_val *v, int src) {
    if (!cj_is_obj(v)) return false;
    const char *ua = cj_is_str(cj_obj_get(v, "updated_at")) ? cj_get_str(cj_obj_get(v, "updated_at")) : NULL;
    int64_t ms = ua ? cc_parse_time_ms(ua) : 0;
    char *nv[NF] = { NULL };
    size_t got = 0;
    for (size_t i = 0; i < NF; i++) {
        const cj_val *x = cj_obj_get(v, k_fields[i].k);
        if (!x) continue;
        nv[i] = field_json(k_fields[i].t, x); /* 类型不对的字段忽略（保留原值） */
        got += nv[i] != NULL;
    }
    bool merged = false;
    cc_mutex_lock(&s->mu);
    if (got && own_locked(s, sess) && (src == 2 || s->src == 0) && !(s->src == 2 && ms && s->upd_ms && ms < s->upd_ms)) {
        for (size_t i = 0; i < NF; i++) {
            if (!nv[i]) continue;
            if (s->pend[i]) set_str(&s->base[i], nv[i]);
            else set_str(&s->val[i], nv[i]);
            nv[i] = NULL;
        }
        if (ms) {
            s->upd_ms = ms;
            set_str(&s->updated_at, dups(ua));
        }
        if (src > s->src) s->src = src;
        if (src == 2) s->supported = 1;
        merged = true;
    }
    cc_mutex_unlock(&s->mu);
    for (size_t i = 0; i < NF; i++) free(nv[i]);
    return merged;
}

static void save(cc_us *s, uint64_t sess) {
    struct cc_db *db = s->h.db ? s->h.db(s->h.ctx) : NULL;
    if (!db) return;
    char *out = NULL;
    cc_mutex_lock(&s->mu);
    char *set = s->sess == sess && s->src == 2 ? settings_json_locked(s, true) : NULL;
    if (set) {
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "v");
        cj_w_int(&w, 1);
        cj_w_key(&w, "settings");
        cj_w_raw(&w, set, strlen(set));
        cj_w_obj_end(&w);
        out = cj_w_finish(&w, NULL);
        free(set);
    }
    cc_mutex_unlock(&s->mu);
    if (out && sess_ok(s, sess)) {
        int rc = cc_db_blob_put(db, CC_DB_USERSET_NAME, out);
        if (rc) cc_log(CC_LOG_WARN, TAG, "save rc=%d", rc);
    }
    free(out);
}

void cc_us_on_login(cc_us *s, uint64_t sess) {
    if (!s || !sess) return;
    struct cc_db *db = s->h.db ? s->h.db(s->h.ctx) : NULL;
    char *raw = NULL;
    if (!db || cc_db_blob_get(db, CC_DB_USERSET_NAME, &raw) != 0 || !raw) return;
    cj_doc *d = cj_read(raw, strlen(raw), NULL);
    free(raw);
    const cj_val *v = cj_doc_get_root(d);
    bool ok = cj_is_obj(v) && cj_get_sint(cj_obj_get(v, "v")) == 1 && cj_is_obj(cj_obj_get(v, "settings"));
    bool merged = ok && sess_ok(s, sess) && merge(s, sess, cj_obj_get(v, "settings"), 1);
    if (!ok) cc_log(CC_LOG_WARN, TAG, "cache unreadable, ignored");
    cj_doc_free(d);
    if (merged) emit_changed(s);
}

/* ---------------------------------------------------------------- 乐观更新 */

int cc_us_patch_begin(cc_us *s, const char *patch, uint64_t sess) {
    if (!s || !patch || !sess) return 0;
    cj_doc *d = cj_read(patch, strlen(patch), NULL);
    const cj_val *o = cj_doc_get_root(d);
    char *nv[NF] = { NULL };
    bool ok = cj_is_obj(o);
    for (size_t i = 0; ok && i < cj_obj_size(o); i++) {
        int f = field_of(cj_get_str(cj_obj_key_at(o, i)));
        ok = f >= 0 && (nv[f] = cj_val_write(cj_obj_val_at(o, i), NULL)) != NULL;
    }
    cj_doc_free(d);
    int seq = 0;
    cc_mutex_lock(&s->mu);
    if (ok && s->sess == sess && s->src != 0) {
        seq = ++s->seq;
        if (seq <= 0) seq = s->seq = 1;
        for (size_t i = 0; i < NF; i++) {
            if (!nv[i]) continue;
            if (!s->pend[i]) { /* 第一次在途：记下回滚基准 */
                s->base[i] = s->val[i];
                s->val[i] = NULL;
            }
            set_str(&s->val[i], nv[i]);
            nv[i] = NULL;
            s->pend[i] = seq;
        }
    }
    cc_mutex_unlock(&s->mu);
    for (size_t i = 0; i < NF; i++) free(nv[i]);
    if (seq) emit_changed(s);
    return seq;
}

/* 回滚序号 seq 写的、仍归它的字段（持锁） */
static bool rollback_locked(cc_us *s, int seq) {
    bool any = false;
    for (size_t i = 0; i < NF; i++) {
        if (s->pend[i] != seq) continue; /* 之后又被改过的字段归后来的那次 */
        set_str(&s->val[i], s->base[i]);
        s->base[i] = NULL;
        s->pend[i] = 0;
        any = true;
    }
    return any;
}

void cc_us_patch_abort(cc_us *s, int seq) {
    if (!s || !seq) return;
    cc_mutex_lock(&s->mu);
    bool any = rollback_locked(s, seq);
    cc_mutex_unlock(&s->mu);
    if (any) emit_changed(s);
}

/* 成功：序号 seq 的字段结束在途，先保留写入的值（随后合并服务端回的完整设置，以它为准） */
static void commit_locked(cc_us *s, int seq) {
    for (size_t i = 0; i < NF; i++) {
        if (s->pend[i] != seq) continue;
        set_str(&s->base[i], NULL);
        s->pend[i] = 0;
    }
}

/* ---------------------------------------------------------------- 命令 */

static int call(cc_us *s, const char *method, const char *path, const cc_api_kv *qv, size_t nq, const char *body,
                cc_net_cancel *cancel, cc_api_result *r) {
    cc_api_req q;
    memset(&q, 0, sizeof q);
    q.method = method;
    q.path = path;
    q.query = qv;
    q.nquery = nq;
    q.json = body;
    q.cancel = cancel;
    memset(r, 0, sizeof *r);
    return s->h.call(s->h.ctx, &q, r);
}

#define CANCELLED(s, req)                                                                                \
    do {                                                                                                 \
        if (req) (s)->h.fail_local((s)->h.ctx, (req), CC_FAIL_CANCELLED, CC_ERR_ABORTED, "会话已变化"); \
    } while (0)

/* DONE payload：{"settings":{界面值},"updated_at"[,ekey:ev]}；ekey 为 NULL 不带，is_bool 时按 bool 写 */
static char *result_json(cc_us *s, const char *ekey, bool is_bool, int64_t ev) {
    cc_mutex_lock(&s->mu);
    char *set = settings_json_locked(s, false);
    char *ua = s->updated_at ? dups(s->updated_at) : NULL;
    cc_mutex_unlock(&s->mu);
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "settings");
    if (set) cj_w_raw(&w, set, strlen(set));
    else cj_w_null(&w);
    cj_w_key(&w, "updated_at");
    cj_w_str(&w, ua);
    if (ekey) {
        cj_w_key(&w, ekey);
        if (is_bool) cj_w_bool(&w, ev != 0);
        else cj_w_int(&w, ev);
    }
    cj_w_obj_end(&w);
    free(set);
    free(ua);
    return cj_w_finish(&w, NULL);
}

static void run_load(cc_us *s, cc_req req, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(s, sess)) {
        CANCELLED(s, req);
        return;
    }
    if (!req) {
        cc_mutex_lock(&s->mu);
        if (s->sess == sess) s->reload_queued = false;
        cc_mutex_unlock(&s->mu);
    }
    cc_api_result r;
    int rc = call(s, NULL, "/users/me/settings", NULL, 0, NULL, cancel, &r);
    if (!sess_ok(s, sess)) {
        cc_api_result_free(&r);
        CANCELLED(s, req);
        return;
    }
    if (rc != 0 && (r.status == 404 || r.status == 405)) { /* 老服务端：不支持 */
        cc_api_result_free(&r);
        cc_mutex_lock(&s->mu);
        if (own_locked(s, sess)) s->supported = 0;
        cc_mutex_unlock(&s->mu);
        emit_changed(s);
        done(s, req, dups("{\"supported\":false}"));
        return;
    }
    if (rc != 0) {
        if (req) s->h.emit_fail(s->h.ctx, req, &r, NULL);
        else cc_log(CC_LOG_WARN, TAG, "reload failed status=%ld", r.status);
        cc_api_result_free(&r);
        return;
    }
    bool m = merge(s, sess, r.payload, 2);
    bool shaped = cj_is_obj(r.payload);
    cc_api_result_free(&r);
    if (!shaped) {
        if (req) s->h.fail_local(s->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "用户设置格式不对");
        return;
    }
    if (m) {
        save(s, sess);
        emit_changed(s);
    }
    if (req) done(s, req, result_json(s, "supported", true, 1));
}

static void run_patch(cc_us *s, cc_req req, const char *patch, int seq, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(s, sess) || !patch) {
        CANCELLED(s, req); /* reset 已丢掉乐观值 */
        return;
    }
    cc_api_result r;
    int rc = call(s, "PATCH", "/users/me/settings", NULL, 0, patch, cancel, &r);
    if (!sess_ok(s, sess)) {
        cc_api_result_free(&r);
        CANCELLED(s, req);
        return;
    }
    if (rc != 0) {
        cc_mutex_lock(&s->mu);
        bool any = s->sess == sess && rollback_locked(s, seq);
        cc_mutex_unlock(&s->mu);
        if (any) emit_changed(s);
        s->h.emit_fail(s->h.ctx, req, &r, NULL);
        cc_api_result_free(&r);
        return;
    }
    cc_mutex_lock(&s->mu);
    if (s->sess == sess) commit_locked(s, seq);
    cc_mutex_unlock(&s->mu);
    merge(s, sess, r.payload, 2); /* 完整设置：本次的字段以服务端为准；更晚的在途字段只更新基准 */
    cc_api_result_free(&r);
    save(s, sess);
    emit_changed(s);
    done(s, req, result_json(s, "supported", true, 1)); /* 同 load */
}

static void run_notify_reset(cc_us *s, cc_req req, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(s, sess)) {
        CANCELLED(s, req);
        return;
    }
    cc_api_result r;
    int rc = call(s, "POST", "/users/me/settings/notifications/reset", NULL, 0, "{}", cancel, &r);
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
    int64_t n = cj_get_sint(cj_obj_get(r.payload, "rooms_reset"));
    bool m = merge(s, sess, r.payload, 2);
    cc_api_result_free(&r);
    if (m) {
        save(s, sess);
        emit_changed(s);
    }
    if (n > 0 && s->h.resync) s->h.resync(s->h.ctx, sess); /* 会话免打扰被清：会话列表重同步 */
    done(s, req, result_json(s, "rooms_reset", false, n > 0 ? n : 0));
}

static void run_ws(cc_us *s, const char *text, uint64_t sess) {
    if (!text || !sess_ok(s, sess)) return;
    cj_doc *d = cj_read(text, strlen(text), NULL);
    const cj_val *v = cj_doc_get_root(d);
    const cj_val *data = cj_obj_get(v, "data"); /* 包在 data 里或扁平都认 */
    bool m = merge(s, sess, cj_is_obj(data) ? data : v, 2);
    cj_doc_free(d);
    if (m) {
        save(s, sess);
        emit_changed(s);
    }
}

/* 一条规则 → 规范化写进 w：{"rule","always_allow":[…],"never_allow":[…]}；不合法返回 false */
static bool w_px_rule(cj_writer *w, const cj_val *it) {
    int64_t rule = cj_get_sint(cj_obj_get(it, "rule"));
    if (!cj_is_obj(it) || rule < 1 || rule > 3) return false;
    cj_w_obj_begin(w);
    cj_w_key(w, "rule");
    cj_w_int(w, rule);
    static const char *const ks[] = { "always_allow", "never_allow" };
    for (int k = 0; k < 2; k++) {
        const cj_val *a = cj_obj_get(it, ks[k]);
        cj_w_key(w, ks[k]);
        cj_w_arr_begin(w);
        for (size_t i = 0; cj_is_arr(a) && i < cj_arr_size(a) && i < US_PX_MAX; i++) {
            const cj_val *x = cj_arr_get(a, i);
            if (cj_is_str(x) && uuid_ok(cj_get_str(x))) cj_w_str(w, cj_get_str(x));
        }
        cj_w_arr_end(w);
    }
    cj_w_obj_end(w);
    return true;
}

static void run_px(cc_us *s, cc_req req, int kind, const char *body, int rule, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(s, sess)) {
        CANCELLED(s, req);
        return;
    }
    char path[64], rs[8];
    snprintf(rs, sizeof rs, "%d", rule);
    cc_api_kv q[1] = { { "rule", rs } };
    cc_api_result r;
    int rc;
    if (kind == CC_US_CMD_PX_SET) {
        snprintf(path, sizeof path, "/users/me/privacy-exceptions/%d", rule);
        rc = call(s, "PUT", path, NULL, 0, body, cancel, &r);
    } else {
        rc = call(s, NULL, "/users/me/privacy-exceptions", q, rule ? 1 : 0, NULL, cancel, &r);
    }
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
    cj_writer w;
    cj_w_init(&w);
    bool ok;
    if (kind == CC_US_CMD_PX_SET) {
        ok = w_px_rule(&w, r.payload);
    } else {
        const cj_val *rules = cj_obj_get(r.payload, "rules");
        ok = cj_is_arr(rules);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "rules");
        cj_w_arr_begin(&w);
        for (size_t i = 0; ok && i < cj_arr_size(rules); i++) {
            w_px_rule(&w, cj_arr_get(rules, i)); /* 服务端新增的规则不认识：w_px_rule 不写、跳过 */
        }
        cj_w_arr_end(&w);
        cj_w_obj_end(&w);
    }
    cc_api_result_free(&r);
    char *out = ok ? cj_w_finish(&w, NULL) : (cj_w_free(&w), NULL);
    if (out) done(s, req, out);
    else s->h.fail_local(s->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "隐私例外名单格式不对");
}

static void run_doc(cc_us *s, cc_req req, const char *lang, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(s, sess)) {
        CANCELLED(s, req);
        return;
    }
    cc_api_kv q[1] = { { "lang", lang && *lang ? lang : "es" } };
    cc_api_result r;
    int rc = call(s, NULL, "/settings/privacy-policy", q, 1, NULL, cancel, &r);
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
    const cj_val *v = r.payload;
    bool ok = cj_is_obj(v) && cj_is_str(cj_obj_get(v, "content"));
    char *out = NULL;
    if (ok) {
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        static const char *const ks[] = { "key", "title", "content", "updated_at" };
        for (int k = 0; k < 4; k++) {
            const cj_val *x = cj_obj_get(v, ks[k]);
            cj_w_key(&w, ks[k]);
            cj_w_str(&w, cj_is_str(x) ? cj_get_str(x) : NULL);
        }
        cj_w_obj_end(&w);
        out = cj_w_finish(&w, NULL);
    }
    cc_api_result_free(&r);
    if (out) done(s, req, out);
    else s->h.fail_local(s->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "隐私政策格式不对");
}

void cc_us_run(cc_us *s, int kind, cc_req req, const char *a, int code, uint64_t sess, cc_net_cancel *cancel) {
    if (!s) return;
    switch (kind) {
    case CC_US_CMD_LOAD: run_load(s, req, sess, cancel); break;
    case CC_US_CMD_PATCH: run_patch(s, req, a, code, sess, cancel); break;
    case CC_US_CMD_NOTIFY_RESET: run_notify_reset(s, req, sess, cancel); break;
    case CC_US_CMD_WS: run_ws(s, a, sess); break;
    case CC_US_CMD_PX_LOAD:
    case CC_US_CMD_PX_SET: run_px(s, req, kind, a, code, sess, cancel); break;
    case CC_US_CMD_DOC: run_doc(s, req, a, sess, cancel); break;
    case CC_US_CMD_RELOAD: {
        cc_mutex_lock(&s->mu);
        bool q = s->sess == sess && s->src == 2 && !s->reload_queued;
        if (q) s->reload_queued = true;
        cc_mutex_unlock(&s->mu);
        if (q && !s->h.enqueue(s->h.ctx, CC_US_CMD_LOAD, NULL, 0, sess)) {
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

int cc_us_get(cc_us *s, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    if (!s || !buf || !cap) return CC_ERR_INVALID;
    cc_mutex_lock(&s->mu);
    char *set = settings_json_locked(s, false);
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "source");
    cj_w_str(&w, s->src == 2 ? "server" : s->src == 1 ? "cache" : "none");
    cj_w_key(&w, "supported");
    if (s->supported < 0) cj_w_null(&w);
    else cj_w_bool(&w, s->supported == 1);
    cj_w_key(&w, "updated_at");
    cj_w_str(&w, s->updated_at);
    cj_w_key(&w, "pending");
    cj_w_arr_begin(&w);
    for (size_t i = 0; i < NF; i++)
        if (s->pend[i]) cj_w_str(&w, k_fields[i].k);
    cj_w_arr_end(&w);
    cj_w_key(&w, "settings");
    if (set) cj_w_raw(&w, set, strlen(set));
    else cj_w_null(&w);
    cj_w_obj_end(&w);
    cc_mutex_unlock(&s->mu);
    free(set);
    char *out = cj_w_finish(&w, NULL);
    if (!out) return CC_ERR_NOMEM;
    size_t n = strlen(out);
    int rc;
    if (n >= cap) {
        buf[0] = 0;
        rc = CC_ERR_TOO_BIG;
    } else {
        memcpy(buf, out, n + 1);
        rc = (int)n;
    }
    free(out);
    return rc;
}
