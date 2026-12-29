/* 会话工具（合同与规则见 chat_tools.h）。 */
#include "chat_tools.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crypto.h"
#include "db.h"
#include "json.h"
#include "log.h"
#include "thread.h"
#include "usersettings.h"
#include "utf8.h"

#define TAG "chattools"
#define ID_MAX 128

/* 投票缓存：最近见过的投票结果（poll_json 的输出），按会话代次隔离；固定槽位轮换覆盖 */
typedef struct {
    char id[ID_MAX + 1];
    uint64_t sess;
    char *json;
} poll_slot;

struct cc_ct {
    cc_ct_host h;
    cc_mutex mu;
    poll_slot polls[CT_POLL_CACHE];
    size_t poll_next;
};

static char *dups(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *p = malloc(n + 1);
    if (p) memcpy(p, s, n + 1);
    return p;
}

static bool id_ok(const char *s) {
    if (!s || !*s || strlen(s) > ID_MAX) return false;
    for (const char *p = s; *p; p++) {
        char c = *p;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_'))
            return false;
    }
    return true;
}

static const char *jstr(const cj_val *o, const char *k) {
    const cj_val *v = cj_obj_get(o, k);
    return cj_is_str(v) ? cj_get_str(v) : NULL;
}

size_t cc_ct_chars(const char *s, size_t n) {
    size_t c = 0;
    for (size_t i = 0; i < n;) {
        size_t l = cc_utf8_seq_len((const uint8_t *)s + i, n - i);
        i += l ? l : 1;
        c++;
    }
    return c;
}

const char *cc_ct_lang(const char *s, bool allow_auto) {
    if (!s) return NULL;
    size_t len = 0, off = cc_utf8_trim_space(s, strlen(s), &len);
    if (allow_auto && len == 4) {
        char lo[5];
        for (int i = 0; i < 4; i++) lo[i] = (char)(s[off + i] >= 'A' && s[off + i] <= 'Z' ? s[off + i] + 32 : s[off + i]);
        lo[4] = 0;
        if (!strcmp(lo, "auto")) return "auto";
    }
    return cc_us_lang_norm(s);
}

/* 去首尾空白后的 [off, off+len)；字符数在 1..max 之间返回 true */
static bool trimmed(const char *s, size_t max_chars, size_t *off, size_t *len) {
    if (!s || !cc_utf8_valid((const uint8_t *)s, strlen(s))) return false;
    *off = cc_utf8_trim_space(s, strlen(s), len);
    return *len > 0 && cc_ct_chars(s + *off, *len) <= max_chars;
}

static void w_strn(cj_writer *w, const char *s, size_t n) {
    char *t = malloc(n + 1);
    if (!t) {
        cj_w_str(w, "");
        return;
    }
    memcpy(t, s, n);
    t[n] = 0;
    cj_w_str(w, t);
    free(t);
}

char *cc_ct_poll_body(const char *room_id, const char *question, const char *const *options, size_t n, bool multiple) {
    size_t off, len;
    if (!id_ok(room_id) || !trimmed(question, CT_POLL_Q_MAX, &off, &len) || !options || n < CT_POLL_OPTS_MIN ||
        n > CT_POLL_OPTS_MAX)
        return NULL;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room_id);
    cj_w_key(&w, "question");
    w_strn(&w, question + off, len);
    cj_w_key(&w, "multiple");
    cj_w_bool(&w, multiple);
    cj_w_key(&w, "options");
    cj_w_arr_begin(&w);
    bool ok = true;
    for (size_t i = 0; ok && i < n; i++) {
        size_t o2, l2;
        ok = trimmed(options[i], CT_POLL_OPT_MAX, &o2, &l2);
        if (ok) w_strn(&w, options[i] + o2, l2);
    }
    cj_w_arr_end(&w);
    cj_w_obj_end(&w);
    if (!ok) {
        cj_w_free(&w);
        return NULL;
    }
    return cj_w_finish(&w, NULL);
}

char *cc_ct_vote_body(const char *const *ids, size_t n) {
    if (!ids || n == 0 || n > CT_POLL_OPTS_MAX) return NULL;
    for (size_t i = 0; i < n; i++) {
        if (!id_ok(ids[i])) return NULL;
        for (size_t j = 0; j < i; j++)
            if (!strcmp(ids[i], ids[j])) return NULL; /* 服务端：不能重复 */
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "option_ids");
    cj_w_arr_begin(&w);
    for (size_t i = 0; i < n; i++) cj_w_str(&w, ids[i]);
    cj_w_arr_end(&w);
    cj_w_obj_end(&w);
    return cj_w_finish(&w, NULL);
}

char *cc_ct_url_norm(const char *url) {
    if (!url) return NULL;
    size_t len = 0, off = cc_utf8_trim_space(url, strlen(url), &len);
    if (!len || len > CT_URL_MAX) return NULL;
    const char *u = url + off;
    size_t pl;
    if (len > 7 && !strncmp(u, "http://", 7)) pl = 7;
    else if (len > 8 && !strncmp(u, "https://", 8)) pl = 8;
    else if (len > 7 && (u[0] | 0x20) == 'h' && (u[1] | 0x20) == 't' && (u[2] | 0x20) == 't' && (u[3] | 0x20) == 'p' &&
             u[4] == ':')
        pl = 7; /* HTTP://（大写协议名） */
    else if (len > 8 && (u[0] | 0x20) == 'h' && (u[1] | 0x20) == 't' && (u[2] | 0x20) == 't' && (u[3] | 0x20) == 'p' &&
             (u[4] | 0x20) == 's' && u[5] == ':')
        pl = 8;
    else
        return NULL;
    if (u[pl - 2] != '/' || u[pl - 1] != '/') return NULL;
    size_t host_end = pl;
    while (host_end < len && u[host_end] != '/' && u[host_end] != '?' && u[host_end] != '#') host_end++;
    if (host_end == pl) return NULL; /* 没有主机 */
    for (size_t i = pl; i < host_end; i++)
        if (u[i] == '@') return NULL; /* 不带用户名密码（服务端拒绝） */
    for (size_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)u[i];
        if (ch <= 0x20 || ch == 0x7f) return NULL;
    }
    char *out = malloc(len + 1);
    if (!out) return NULL;
    memcpy(out, u, len);
    out[len] = 0;
    return out;
}

/* ---------------------------------------------------------------- 状态与宿主 */

cc_ct *cc_ct_new(const cc_ct_host *h) {
    cc_ct *t = calloc(1, sizeof *t);
    if (t) {
        t->h = *h;
        cc_mutex_init(&t->mu);
    }
    return t;
}

void cc_ct_free(cc_ct *t) {
    if (!t) return;
    for (size_t i = 0; i < CT_POLL_CACHE; i++) free(t->polls[i].json);
    cc_mutex_destroy(&t->mu);
    free(t);
}

static void poll_cache_put(cc_ct *t, uint64_t sess, const char *id, const char *json) {
    char *copy = dups(json);
    if (!copy || !id_ok(id)) {
        free(copy);
        return;
    }
    cc_mutex_lock(&t->mu);
    size_t at = CT_POLL_CACHE;
    for (size_t i = 0; i < CT_POLL_CACHE; i++)
        if (t->polls[i].json && !strcmp(t->polls[i].id, id)) at = i;
    if (at == CT_POLL_CACHE) {
        at = t->poll_next;
        t->poll_next = (t->poll_next + 1) % CT_POLL_CACHE;
    }
    free(t->polls[at].json);
    snprintf(t->polls[at].id, sizeof t->polls[at].id, "%s", id);
    t->polls[at].sess = sess;
    t->polls[at].json = copy;
    cc_mutex_unlock(&t->mu);
}

static void poll_cache_drop(cc_ct *t, const char *id) {
    cc_mutex_lock(&t->mu);
    for (size_t i = 0; i < CT_POLL_CACHE; i++)
        if (t->polls[i].json && !strcmp(t->polls[i].id, id)) {
            free(t->polls[i].json);
            t->polls[i].json = NULL;
        }
    cc_mutex_unlock(&t->mu);
}

int cc_ct_poll_cached(cc_ct *t, const char *poll_id, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    if (!t || !buf || !cap || !id_ok(poll_id)) return CC_ERR_INVALID;
    uint64_t sess = t->h.session(t->h.ctx, NULL, 0);
    int rc = 0;
    cc_mutex_lock(&t->mu);
    for (size_t i = 0; sess && i < CT_POLL_CACHE; i++) {
        poll_slot *p = &t->polls[i];
        if (!p->json || p->sess != sess || strcmp(p->id, poll_id) != 0) continue;
        size_t n = strlen(p->json);
        if (n + 1 > cap) rc = CC_ERR_TOO_BIG;
        else {
            memcpy(buf, p->json, n + 1);
            rc = (int)n;
        }
        break;
    }
    cc_mutex_unlock(&t->mu);
    return rc;
}

static bool sess_ok(cc_ct *t, uint64_t sess) { return sess && t->h.session(t->h.ctx, NULL, 0) == sess; }

static void cancelled(cc_ct *t, cc_req req) {
    if (req) t->h.fail_local(t->h.ctx, req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "会话已变化");
}

static void done(cc_ct *t, cc_req req, char *payload) {
    if (req) t->h.emit(t->h.ctx, CC_EV_DONE, req, 0, NULL, payload ? payload : dups("{}"));
    else free(payload);
}

static void bad(cc_ct *t, cc_req req, const char *msg) {
    t->h.fail_local(t->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, msg);
}

static int call(cc_ct *t, const char *method, const char *path, const cc_api_kv *qv, size_t nq, const char *body,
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
    return t->h.call(t->h.ctx, &q, r);
}

/* 发请求并做公共收尾：会话变了以取消结束、失败推 FAILED。返回 true 时 r 有效（调用方释放） */
static bool request(cc_ct *t, cc_req req, uint64_t sess, const char *method, const char *path, const cc_api_kv *qv,
                    size_t nq, const char *body, cc_net_cancel *cancel, cc_api_result *r) {
    if (!sess_ok(t, sess)) {
        cancelled(t, req);
        return false;
    }
    int rc = call(t, method, path, qv, nq, body, cancel, r);
    if (!sess_ok(t, sess)) {
        cc_api_result_free(r);
        cancelled(t, req);
        return false;
    }
    if (rc != 0) {
        t->h.emit_fail(t->h.ctx, req, r, NULL);
        cc_api_result_free(r);
        return false;
    }
    return true;
}

static void w_opt(cj_writer *w, const char *k, const cj_val *o) {
    cj_w_key(w, k);
    const cj_val *v = cj_obj_get(o, k);
    if (cj_is_str(v)) cj_w_str(w, cj_get_str(v));
    else cj_w_null(w);
}

static void w_int(cj_writer *w, const char *k, const cj_val *o) {
    cj_w_key(w, k);
    const cj_val *v = cj_obj_get(o, k);
    if (cj_is_int(v)) cj_w_int(w, cj_get_sint(v));
    else cj_w_null(w);
}

/* ---------------------------------------------------------------- 投票 */

/* {"message_id"?,"poll":{…,"closed"},"options":[…],"my_option_ids":[…],"total_votes"}；形状不对返回 NULL */
static char *poll_json(const cj_val *v) {
    const cj_val *p = cj_obj_get(v, "poll"), *opts = cj_obj_get(v, "options"), *mine = cj_obj_get(v, "my_option_ids");
    if (!cj_is_obj(p) || !id_ok(jstr(p, "id")) || !cj_is_arr(opts)) return NULL;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    if (jstr(v, "message_id")) {
        cj_w_key(&w, "message_id");
        cj_w_str(&w, jstr(v, "message_id"));
    }
    cj_w_key(&w, "poll");
    cj_w_obj_begin(&w);
    static const char *const ks[] = { "id", "room_id", "message_id", "creator_id", "question", "closed_at", "created_at" };
    for (size_t i = 0; i < sizeof ks / sizeof ks[0]; i++) w_opt(&w, ks[i], p);
    cj_w_key(&w, "multiple");
    cj_w_bool(&w, cj_is_bool(cj_obj_get(p, "multiple")) && cj_get_bool(cj_obj_get(p, "multiple")));
    cj_w_key(&w, "closed");
    cj_w_bool(&w, cj_is_str(cj_obj_get(p, "closed_at")));
    cj_w_obj_end(&w);
    int64_t total = 0;
    cj_w_key(&w, "options");
    cj_w_arr_begin(&w);
    for (size_t i = 0; i < cj_arr_size(opts) && i < CT_POLL_OPTS_MAX * 4; i++) {
        const cj_val *o = cj_arr_get(opts, i);
        if (!cj_is_obj(o) || !id_ok(jstr(o, "id"))) continue;
        int64_t n = cj_get_sint(cj_obj_get(o, "vote_count"));
        if (n > 0) total += n;
        cj_w_obj_begin(&w);
        w_opt(&w, "id", o);
        w_opt(&w, "label", o);
        w_int(&w, "position", o);
        cj_w_key(&w, "vote_count");
        cj_w_int(&w, n > 0 ? n : 0);
        cj_w_obj_end(&w);
    }
    cj_w_arr_end(&w);
    cj_w_key(&w, "my_option_ids");
    cj_w_arr_begin(&w);
    for (size_t i = 0; cj_is_arr(mine) && i < cj_arr_size(mine); i++) {
        const char *id = cj_get_str(cj_arr_get(mine, i));
        if (id_ok(id)) cj_w_str(&w, id);
    }
    cj_w_arr_end(&w);
    cj_w_key(&w, "total_votes"); /* 各选项票数之和：多选时是人次，不是人数（同 iOS） */
    cj_w_int(&w, total);
    cj_w_obj_end(&w);
    return cj_w_finish(&w, NULL);
}

static void run_poll(cc_ct *t, int kind, cc_req req, const char *a, const char *c, uint64_t sess, cc_net_cancel *cancel) {
    char path[ID_MAX + 32];
    const char *method = NULL, *body = NULL;
    switch (kind) {
    case CC_CT_CMD_POLL_CREATE:
        method = "POST";
        snprintf(path, sizeof path, "/polls");
        body = a;
        break;
    case CC_CT_CMD_POLL_GET:
        snprintf(path, sizeof path, "/polls/%s", a ? a : "");
        break;
    case CC_CT_CMD_POLL_VOTE:
        method = "POST";
        snprintf(path, sizeof path, "/polls/%s/vote", a ? a : "");
        body = c;
        break;
    case CC_CT_CMD_POLL_UNVOTE:
        method = "DELETE";
        snprintf(path, sizeof path, "/polls/%s/vote", a ? a : "");
        break;
    default:
        method = "DELETE";
        snprintf(path, sizeof path, "/polls/%s", a ? a : "");
        break;
    }
    if (kind != CC_CT_CMD_POLL_CREATE && !id_ok(a)) {
        t->h.fail_local(t->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "投票参数不对");
        return;
    }
    cc_api_result r;
    if (!request(t, req, sess, method, path, NULL, 0, body, cancel, &r)) return;
    char *out = NULL;
    if (kind == CC_CT_CMD_POLL_CREATE || kind == CC_CT_CMD_POLL_GET) {
        out = poll_json(r.payload);
        char pid[ID_MAX + 1] = "";
        snprintf(pid, sizeof pid, "%s", jstr(cj_obj_get(r.payload, "poll"), "id") ? jstr(cj_obj_get(r.payload, "poll"), "id") : "");
        cc_api_result_free(&r);
        if (!out) {
            bad(t, req, "投票数据格式不对");
            return;
        }
        poll_cache_put(t, sess, pid, out);
    } else {
        cc_api_result_free(&r);
        poll_cache_drop(t, a); /* 票数已变：旧结果作废，等 poll_update 或界面 load 刷新 */
        char buf[ID_MAX + 32];
        snprintf(buf, sizeof buf, "{\"poll_id\":\"%s\"}", a);
        out = dups(buf);
    }
    done(t, req, out);
}

/* WS poll_update {room_id,poll_id} 只是通知：拉最新结果、更新缓存，再推 CC_EV_POLL_UPDATE（req 0，message 为 room_id）。
 * payload {"poll_id","room_id","result":<与 cc_poll_load 的 DONE 同形>|null}；拉取失败时缓存作废、result 为 null。 */
static void run_poll_push(cc_ct *t, const char *text, uint64_t sess, cc_net_cancel *cancel) {
    cj_doc *d = text ? cj_read(text, strlen(text), NULL) : NULL;
    const cj_val *root = d ? cj_doc_get_root(d) : NULL;
    char pid[ID_MAX + 1], room[ID_MAX + 1];
    const char *p = jstr(root, "poll_id"), *r0 = jstr(root, "room_id");
    bool ok = id_ok(p) && id_ok(r0);
    if (ok) {
        snprintf(pid, sizeof pid, "%s", p);
        snprintf(room, sizeof room, "%s", r0);
    }
    cj_doc_free(d);
    if (!ok) return;
    char path[ID_MAX + 32];
    snprintf(path, sizeof path, "/polls/%s", pid);
    cc_api_result r;
    char *res = NULL;
    if (!request(t, 0, sess, NULL, path, NULL, 0, NULL, cancel, &r)) {
        if (!sess_ok(t, sess)) return; /* 会话已变：不推过期事件 */
        poll_cache_drop(t, pid);
    } else {
        res = poll_json(r.payload);
        cc_api_result_free(&r);
        if (res) poll_cache_put(t, sess, pid, res);
        else poll_cache_drop(t, pid);
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "poll_id");
    cj_w_str(&w, pid);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room);
    cj_w_key(&w, "result");
    if (res) cj_w_raw(&w, res, strlen(res));
    else cj_w_null(&w);
    cj_w_obj_end(&w);
    free(res);
    t->h.emit(t->h.ctx, CC_EV_POLL_UPDATE, 0, 0, dups(room), cj_w_finish(&w, NULL));
}

/* ---------------------------------------------------------------- 搜索 */

static void run_search(cc_ct *t, cc_req req, const char *a, uint64_t sess, cc_net_cancel *cancel) {
    cj_doc *d = a ? cj_read(a, strlen(a), NULL) : NULL;
    const cj_val *in = cj_doc_get_root(d);
    if (!cj_is_obj(in)) {
        cj_doc_free(d);
        t->h.fail_local(t->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "搜索参数不对");
        return;
    }
    int rt = t->h.runtime ? t->h.runtime(t->h.ctx) : 0;
    if (rt == 1 || rt == 2) { /* 服务端此时只回空结果：直接告诉界面不可用 */
        cj_doc_free(d);
        done(t, req, dups(rt == 2 ? "{\"unavailable\":\"e2ee\",\"results\":[],\"has_more\":false}"
                                  : "{\"unavailable\":\"relay_only\",\"results\":[],\"has_more\":false}"));
        return;
    }
    char lim[16], ofs[24];
    snprintf(lim, sizeof lim, "%lld", (long long)cj_get_sint(cj_obj_get(in, "limit")));
    snprintf(ofs, sizeof ofs, "%lld", (long long)cj_get_sint(cj_obj_get(in, "offset")));
    cc_api_kv q[5] = { { "query", jstr(in, "query") },
                       { "room_id", jstr(in, "room_id") },
                       { "message_type", jstr(in, "message_type") },
                       { "limit", lim },
                       { "offset", ofs } };
    int64_t offset = cj_get_sint(cj_obj_get(in, "offset"));
    cc_api_result r;
    bool ok = request(t, req, sess, NULL, "/messages/search", q, 5, NULL, cancel, &r);
    cj_doc_free(d);
    if (!ok) return;
    const cj_val *res = cj_obj_get(r.payload, "results");
    if (!cj_is_arr(res)) {
        cc_api_result_free(&r);
        bad(t, req, "搜索结果格式不对");
        return;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "results");
    cj_w_arr_begin(&w);
    size_t n = 0;
    for (size_t i = 0; i < cj_arr_size(res) && i < CT_SEARCH_LIMIT_MAX; i++) {
        const cj_val *it = cj_arr_get(res, i);
        if (!cj_is_obj(it) || !id_ok(jstr(it, "id")) || !id_ok(jstr(it, "room_id"))) continue;
        cj_w_obj_begin(&w);
        static const char *const ks[] = { "id", "room_id", "room_name", "sender_id", "sender_name", "content", "message_type",
                                          "timestamp" };
        for (size_t k = 0; k < sizeof ks / sizeof ks[0]; k++) w_opt(&w, ks[k], it);
        cj_w_obj_end(&w);
        n++;
    }
    cj_w_arr_end(&w);
    cj_w_key(&w, "has_more");
    cj_w_bool(&w, cj_is_bool(cj_obj_get(r.payload, "has_more")) && cj_get_bool(cj_obj_get(r.payload, "has_more")));
    cj_w_key(&w, "next_offset"); /* 服务端按 offset 翻页：下一页从这里开始 */
    cj_w_int(&w, offset + (int64_t)cj_arr_size(res));
    const cj_val *st = cj_obj_get(r.payload, "stats");
    cj_w_key(&w, "total");
    if (cj_is_int(cj_obj_get(st, "total_results"))) cj_w_int(&w, cj_get_sint(cj_obj_get(st, "total_results")));
    else cj_w_null(&w);
    cj_w_obj_end(&w);
    cc_api_result_free(&r);
    (void)n;
    done(t, req, cj_w_finish(&w, NULL));
}

/* ---------------------------------------------------------------- 翻译 */

static void run_tr_status(cc_ct *t, cc_req req, uint64_t sess, cc_net_cancel *cancel) {
    if (t->h.runtime && t->h.runtime(t->h.ctx) == 2) { /* 加密：服务端也是不可用，不必问 */
        done(t, req, dups("{\"available\":false,\"reason\":\"e2ee\"}"));
        return;
    }
    cc_api_result r;
    if (!request(t, req, sess, NULL, "/translate/status", NULL, 0, NULL, cancel, &r)) return;
    const cj_val *av = cj_obj_get(r.payload, "available");
    if (!cj_is_bool(av)) {
        cc_api_result_free(&r);
        bad(t, req, "翻译状态格式不对");
        return;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "available");
    cj_w_bool(&w, cj_get_bool(av));
    w_opt(&w, "provider", r.payload);
    cj_w_obj_end(&w);
    cc_api_result_free(&r);
    done(t, req, cj_w_finish(&w, NULL));
}

static char *tr_result(const char *text, const char *source, const char *target, const char *provider, bool cached,
                       bool local) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "text");
    cj_w_str(&w, text);
    cj_w_key(&w, "source");
    cj_w_str(&w, source);
    cj_w_key(&w, "target");
    cj_w_str(&w, target);
    cj_w_key(&w, "provider");
    cj_w_str(&w, provider);
    cj_w_key(&w, "cached");
    cj_w_bool(&w, cached);
    cj_w_key(&w, "local"); /* true：本机缓存命中或原文直接返回，没有请求服务端 */
    cj_w_bool(&w, local);
    cj_w_obj_end(&w);
    return cj_w_finish(&w, NULL);
}

static void run_translate(cc_ct *t, cc_req req, const char *a, uint64_t sess, cc_net_cancel *cancel) {
    cj_doc *d = a ? cj_read(a, strlen(a), NULL) : NULL;
    const cj_val *in = cj_doc_get_root(d);
    const char *text = jstr(in, "text"), *src = jstr(in, "source"), *dst = jstr(in, "target");
    const char *room = jstr(in, "room_id"), *mid = jstr(in, "message_id");
    bool refresh = cj_is_bool(cj_obj_get(in, "refresh")) && cj_get_bool(cj_obj_get(in, "refresh"));
    if (!text || !src || !dst) {
        cj_doc_free(d);
        t->h.fail_local(t->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "翻译参数不对");
        return;
    }
    if (!sess_ok(t, sess)) {
        cj_doc_free(d);
        cancelled(t, req);
        return;
    }
    if (!strcmp(src, dst)) { /* 同服务端：源与目标相同直接返回原文 */
        done(t, req, tr_result(text, src, dst, NULL, true, true));
        cj_doc_free(d);
        return;
    }
    int rt = t->h.runtime ? t->h.runtime(t->h.ctx) : 0;
    const cj_val *ctx = cj_obj_get(in, "context");
    bool has_ctx = cj_is_arr(ctx) && cj_arr_size(ctx) > 0;
    char engine_buf[40];
    cc_db_tr_key k;
    memset(&k, 0, sizeof k);
    k.room_id = room;
    k.message_id = mid;
    k.original = text;
    k.source = src;
    k.target = dst;
    if (has_ctx) {
        cc_sha256_ctx hc;
        cc_sha256_init(&hc);
        size_t idx, max;
        const cj_val *it;
        cj_arr_foreach(ctx, idx, max, it) {
            const char *rl = jstr(it, "role") ? jstr(it, "role") : "peer";
            const char *tx = jstr(it, "text") ? jstr(it, "text") : "";
            uint64_t ln = strlen(rl);
            uint8_t b[8];
            for (int j = 0; j < 8; j++) b[j] = (uint8_t)(ln >> (8 * j));
            cc_sha256_update(&hc, b, 8);
            cc_sha256_update(&hc, rl, (size_t)ln);
            ln = strlen(tx);
            for (int j = 0; j < 8; j++) b[j] = (uint8_t)(ln >> (8 * j));
            cc_sha256_update(&hc, b, 8);
            cc_sha256_update(&hc, tx, (size_t)ln);
        }
        uint8_t dig[32];
        cc_sha256_final(&hc, dig);
        char hex[65];
        cc_hex_lower(dig, 32, hex);
        hex[16] = 0;
        snprintf(engine_buf, sizeof engine_buf, "server:c1:%s", hex);
        k.engine = engine_buf;
    } else {
        k.engine = "server";
    }
    struct cc_db *db = room && mid && rt == 0
                             ? (t->h.db_pin ? t->h.db_pin(t->h.ctx) : t->h.db ? t->h.db(t->h.ctx) : NULL)
                             : NULL; /* 仅转发、加密不落盘 */
    char *hit = NULL;
    if (db && !refresh && cc_db_tr_get(db, &k, &hit) == 0 && hit) {
        if (t->h.db_unpin) t->h.db_unpin(t->h.ctx, db);
        db = NULL;
        cj_doc *hd = cj_read(hit, strlen(hit), NULL);
        const cj_val *hv = cj_doc_get_root(hd);
        char *out = jstr(hv, "text") ? tr_result(jstr(hv, "text"), jstr(hv, "source") ? jstr(hv, "source") : src, dst,
                                                 jstr(hv, "provider"), true, true)
                                     : NULL;
        cj_doc_free(hd);
        free(hit);
        if (out) {
            done(t, req, out);
            cj_doc_free(d);
            return;
        }
    }
    if (db && t->h.db_unpin) {
        t->h.db_unpin(t->h.ctx, db);
        db = NULL;
    }
    cj_writer bw;
    cj_w_init(&bw);
    cj_w_obj_begin(&bw);
    cj_w_key(&bw, "text");
    cj_w_str(&bw, text);
    cj_w_key(&bw, "source");
    cj_w_str(&bw, src);
    cj_w_key(&bw, "target");
    cj_w_str(&bw, dst);
    if (refresh) {
        cj_w_key(&bw, "refresh");
        cj_w_bool(&bw, true);
    }
    if (has_ctx) {
        cj_w_key(&bw, "context");
        cj_w_arr_begin(&bw);
        size_t idx, max;
        const cj_val *it;
        cj_arr_foreach(ctx, idx, max, it) {
            const char *rl = jstr(it, "role") ? jstr(it, "role") : "peer";
            const char *tx = jstr(it, "text") ? jstr(it, "text") : "";
            cj_w_obj_begin(&bw);
            cj_w_key(&bw, "role");
            cj_w_str(&bw, rl);
            cj_w_key(&bw, "text");
            cj_w_str(&bw, tx);
            cj_w_obj_end(&bw);
        }
        cj_w_arr_end(&bw);
    }
    cj_w_obj_end(&bw);
    char *body = cj_w_finish(&bw, NULL);
    cc_api_result r;
    bool ok = false;
    if (body) {
        if (!sess_ok(t, sess)) {
            cancelled(t, req);
            free(body);
            cj_doc_free(d);
            return;
        }
        cc_api_req q;
        memset(&q, 0, sizeof q);
        q.method = "POST";
        q.path = "/translate";
        q.json = body;
        q.timeout_ms = 30000;
        q.cancel = cancel;
        memset(&r, 0, sizeof r);
        int rc = t->h.call(t->h.ctx, &q, &r);
        if (!sess_ok(t, sess)) {
            cc_api_result_free(&r);
            cancelled(t, req);
        } else if (rc != 0) {
            t->h.emit_fail(t->h.ctx, req, &r, NULL);
            cc_api_result_free(&r);
        } else {
            ok = true;
        }
    }
    free(body);
    if (!ok) {
        if (!body) t->h.fail_local(t->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
        cj_doc_free(d);
        return;
    }
    const char *tt = jstr(r.payload, "text");
    if (!tt) {
        cc_api_result_free(&r);
        cj_doc_free(d);
        bad(t, req, "翻译结果格式不对");
        return;
    }
    const char *rs = jstr(r.payload, "source") ? jstr(r.payload, "source") : src;
    bool cached = cj_is_bool(cj_obj_get(r.payload, "cached")) && cj_get_bool(cj_obj_get(r.payload, "cached"));
    char *out = tr_result(tt, rs, dst, jstr(r.payload, "provider"), cached, false);
    db = room && mid && rt == 0 && sess_ok(t, sess)
             ? (t->h.db_pin ? t->h.db_pin(t->h.ctx) : t->h.db ? t->h.db(t->h.ctx) : NULL)
             : NULL;
    if (db && out) {
        cc_db_msg cm;
        if (cc_db_msg_get(db, room, mid, &cm) == 0) {
            if (cm.sort_us > 0) k.message_sort_us = cm.sort_us;
            cc_db_msg_clear(&cm);
        }
        int rc = cc_db_tr_put(db, &k, out);
        if (rc) cc_log(CC_LOG_WARN, TAG, "translation cache put rc=%d", rc);
    }
    if (db && t->h.db_unpin) t->h.db_unpin(t->h.ctx, db);
    cc_api_result_free(&r);
    cj_doc_free(d);
    done(t, req, out);
}

static void run_tr_pref(cc_ct *t, cc_req req, const char *room, const char *body, uint64_t sess, cc_net_cancel *cancel) {
    if (!id_ok(room) || !body) {
        t->h.fail_local(t->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "翻译设置参数不对");
        return;
    }
    char path[ID_MAX + 48];
    snprintf(path, sizeof path, "/rooms/%s/translation-preference", room);
    cc_api_result r;
    if (!request(t, req, sess, "PUT", path, NULL, 0, body, cancel, &r)) return;
    const cj_val *m = cj_obj_get(r.payload, "translate_mode");
    if (!cj_is_int(m)) {
        cc_api_result_free(&r);
        bad(t, req, "翻译设置格式不对");
        return;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room);
    cj_w_key(&w, "translate_mode");
    cj_w_int(&w, cj_get_sint(m));
    w_opt(&w, "translate_peer_lang", r.payload);
    cj_w_obj_end(&w);
    cc_api_result_free(&r);
    if (t->h.resync) t->h.resync(t->h.ctx, sess); /* 没有推送：会话列表摘要里的这两个字段靠重同步 */
    done(t, req, cj_w_finish(&w, NULL));
}

/* ---------------------------------------------------------------- 链接预览 */

static void run_link(cc_ct *t, cc_req req, const char *url, uint64_t sess, cc_net_cancel *cancel) {
    if (!url) {
        t->h.fail_local(t->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "链接不合法");
        return;
    }
    cj_writer bw;
    cj_w_init(&bw);
    cj_w_obj_begin(&bw);
    cj_w_key(&bw, "url");
    cj_w_str(&bw, url);
    cj_w_obj_end(&bw);
    char *body = cj_w_finish(&bw, NULL);
    if (!body) {
        t->h.fail_local(t->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
        return;
    }
    if (!sess_ok(t, sess)) {
        free(body);
        cancelled(t, req);
        return;
    }
    cc_api_result r;
    int rc = call(t, "POST", "/link-previews/resolve", NULL, 0, body, cancel, &r);
    free(body);
    if (!sess_ok(t, sess)) {
        cc_api_result_free(&r);
        cancelled(t, req);
        return;
    }
    if (rc != 0 && (r.status == 404 || r.status == 405) && !r.has_code) { /* 老服务端没有这个接口 */
        cc_api_result_free(&r);
        done(t, req, dups("{\"status\":\"unsupported\"}"));
        return;
    }
    if (rc != 0) {
        t->h.emit_fail(t->h.ctx, req, &r, NULL);
        cc_api_result_free(&r);
        return;
    }
    const char *st = jstr(r.payload, "status");
    if (!st) {
        cc_api_result_free(&r);
        bad(t, req, "链接预览格式不对");
        return;
    }
    bool okst = !strcmp(st, "ok");
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "status");
    cj_w_str(&w, okst || !strcmp(st, "no_preview") || !strcmp(st, "blocked") ? st : "failed");
    w_opt(&w, "url", r.payload);
    if (okst) {
        static const char *const ks[] = { "title", "description", "site_name", "image_url", "preview_token" };
        for (size_t i = 0; i < sizeof ks / sizeof ks[0]; i++) w_opt(&w, ks[i], r.payload);
        w_int(&w, "image_width", r.payload);
        w_int(&w, "image_height", r.payload);
    }
    cj_w_obj_end(&w);
    cc_api_result_free(&r);
    done(t, req, cj_w_finish(&w, NULL));
}

/* ---------------------------------------------------------------- 清空 */

static void run_clear(cc_ct *t, cc_req req, const char *room, uint64_t sess, cc_net_cancel *cancel) {
    if (!id_ok(room)) {
        t->h.fail_local(t->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "会话参数不对");
        return;
    }
    char path[ID_MAX + 32];
    snprintf(path, sizeof path, "/rooms/%s/messages", room);
    cc_api_result r;
    if (!request(t, req, sess, "DELETE", path, NULL, 0, NULL, cancel, &r)) return;
    int64_t n = cj_get_sint(cj_obj_get(r.payload, "deleted_count"));
    cc_api_result_free(&r);
    if (t->h.resync) t->h.resync(t->h.ctx, sess);
    char buf[ID_MAX + 64];
    snprintf(buf, sizeof buf, "{\"room_id\":\"%s\",\"deleted_count\":%lld}", room, (long long)(n > 0 ? n : 0));
    done(t, req, dups(buf));
}

void cc_ct_run(cc_ct *t, int kind, cc_req req, const char *a, const char *c, int code, uint64_t sess, cc_net_cancel *cancel) {
    (void)code;
    if (!t) return;
    switch (kind) {
    case CC_CT_CMD_POLL_CREATE:
    case CC_CT_CMD_POLL_GET:
    case CC_CT_CMD_POLL_VOTE:
    case CC_CT_CMD_POLL_UNVOTE:
    case CC_CT_CMD_POLL_CLOSE: run_poll(t, kind, req, a, c, sess, cancel); break;
    case CC_CT_CMD_SEARCH: run_search(t, req, a, sess, cancel); break;
    case CC_CT_CMD_TR_STATUS: run_tr_status(t, req, sess, cancel); break;
    case CC_CT_CMD_TRANSLATE: run_translate(t, req, a, sess, cancel); break;
    case CC_CT_CMD_TR_PREF: run_tr_pref(t, req, a, c, sess, cancel); break;
    case CC_CT_CMD_LINK: run_link(t, req, a, sess, cancel); break;
    case CC_CT_CMD_CLEAR: run_clear(t, req, a, sess, cancel); break;
    case CC_CT_CMD_POLL_PUSH: run_poll_push(t, a, sess, cancel); break;
    default:
        if (req) t->h.fail_local(t->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "未知命令");
        break;
    }
}
