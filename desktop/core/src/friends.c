/* 好友、好友申请、黑名单、举报、我的二维码（合同与缓存策略见 friends.h）。 */
#include "friends.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "attach.h"
#include "crypto.h"
#include "db.h"
#include "fileio.h"
#include "json.h"
#include "log.h"
#include "thread.h"
#include "transfer.h"
#include "utf8.h"

#define TAG "friends"
#define ID_MAX 128

/* ---------------------------------------------------------------- 结构 */

typedef struct {
    char *uid;
    char *json; /* 列表项（见 friend_item） */
    char *remark;
} friend_e;

typedef struct {
    char *id;
    char *uid; /* 对方 */
    char *json;
} req_e;

typedef struct {
    char *uid;
    char *json;
} blocked_e;

struct cc_fr {
    cc_fr_host h;
    cc_mutex mu;
    uint64_t sess;
    /* 好友 */
    friend_e *f;
    size_t nf;
    int f_src; /* 0 没有，1 本机缓存，2 服务端 */
    int64_t f_loaded_ms;
    bool f_trunc; /* 服务端多于 FRIENDS_MAX：只留了前面的 */
    bool f_reload_queued;
    /* 申请 */
    req_e *in, *out, *hist;
    size_t nin, nout, nhist;
    bool r_loaded;
    int64_t r_loaded_ms;
    bool r_trunc; /* 某个方向多于上限：只留了前面的，pending 以服务端条数为准 */
    int pending; /* 收到的待处理数；-1 不知道 */
    bool r_reload_queued;
    /* 黑名单 */
    blocked_e *b;
    size_t nb;
    bool b_loaded;
    int64_t b_loaded_ms;
    bool b_trunc; /* 取到上限时服务端还有：只留了前面的 */
    /* 我的二维码 */
    char *qr;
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

static bool jbool(const cj_val *o, const char *k) {
    const cj_val *v = cj_obj_get(o, k);
    return cj_is_bool(v) && cj_get_bool(v);
}

static bool id_ok(const char *s) {
    if (!s || !*s || strlen(s) > ID_MAX) return false;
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
    if (n >= cap || n > (size_t)INT32_MAX) {
        buf[0] = 0;
        return CC_ERR_TOO_BIG;
    }
    memcpy(buf, s, n + 1);
    return (int)n;
}

/* 去首尾空白后的副本（空为 NULL） */
static char *trimmed(const char *s) {
    if (!s) return NULL;
    size_t len = 0, off = cc_utf8_trim_space(s, strlen(s), &len);
    if (!len) return NULL;
    char *d = malloc(len + 1);
    if (!d) return NULL;
    memcpy(d, s + off, len);
    d[len] = 0;
    return d;
}

size_t cc_fr_cp_prefix(const char *s, size_t n, size_t max_cp) {
    size_t o = 0, cp = 0;
    while (o < n && cp < max_cp) {
        size_t k = cc_utf8_seq_len((const uint8_t *)s + o, n - o);
        o += k ? k : 1;
        cp++;
    }
    return o > n ? n : o;
}

bool cc_fr_deleted_placeholder(const char *username) {
    return username && !strncmp(username, "deleted_", 8) && username[8] != 0;
}

/* 举报上下文里有没有可看的内容：加密消息（带 encrypted_content / encryption_metadata）桌面端解不开，正文不是明文，
 * 不算；正文全空白且没有附件的也不算（服务端收到只是一条空记录） */
static bool ctx_has_content(const cj_val *m) {
    const cj_val *ec = cj_obj_get(m, "encrypted_content"), *em = cj_obj_get(m, "encryption_metadata");
    if ((cj_is_str(ec) && *cj_get_str(ec)) || (cj_is_arr(ec) && cj_arr_size(ec)) || cj_is_obj(em)) return false;
    const char *t = jstr(m, "content");
    for (; t && *t; t++)
        if (*t != ' ' && *t != '\t' && *t != '\n' && *t != '\r') return true;
    const cj_val *parts = cj_obj_get(m, "parts");
    for (size_t j = 0; j < cj_arr_size(parts); j++)
        if (cj_is_obj(cj_obj_get(cj_arr_get(parts, j), "attachment"))) return true;
    return false;
}

char *cc_fr_context_json(const char *const *msgs, size_t n) {
    /* 从最新往前挑够 FR_CONTEXT_MAX 条（已删除、系统消息、本地待发行、没有可看内容的不计），再按时间正序写 */
    size_t np = 0;
    cj_doc *docs[FR_CONTEXT_MAX];
    for (size_t i = n; i-- > 0 && np < FR_CONTEXT_MAX;) {
        if (!msgs[i]) continue;
        cj_doc *d = cj_read(msgs[i], strlen(msgs[i]), NULL);
        const cj_val *m = cj_doc_get_root(d);
        const char *id = jstr(m, "id"), *mt = jstr(m, "message_type");
        if (!cj_is_obj(m) || !id || !strncmp(id, "local-", 6) || jbool(m, "is_deleted") || (mt && !strcmp(mt, "system")) ||
            !ctx_has_content(m)) {
            cj_doc_free(d);
            continue;
        }
        docs[np++] = d;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_arr_begin(&w);
    for (size_t k = np; k-- > 0;) {
        const cj_val *m = cj_doc_get_root(docs[k]);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "message_id");
        cj_w_str(&w, jstr(m, "id"));
        cj_w_key(&w, "sender_id");
        cj_w_str(&w, jstr(m, "sender_id"));
        char *nick = trimmed(jstr(m, "sender_nickname"));
        cj_w_key(&w, "sender_name");
        cj_w_str(&w, nick ? nick : jstr(m, "sender_username"));
        free(nick);
        cj_w_key(&w, "message_type");
        cj_w_str(&w, jstr(m, "message_type") ? jstr(m, "message_type") : "text");
        const char *t = jstr(m, "content");
        cj_w_key(&w, "text"); /* 服务端按字符（Unicode 标量）限 FR_CONTEXT_TEXT_MAX，超过整次 400：按码点截 */
        if (t) cj_w_strn(&w, t, cc_fr_cp_prefix(t, strlen(t), FR_CONTEXT_TEXT_MAX));
        else cj_w_str(&w, "");
        cj_w_key(&w, "created_at");
        cj_w_str(&w, jstr(m, "created_at"));
        cj_w_key(&w, "attachments"); /* 只记类型与文件名，最多 10 个（服务端上限） */
        cj_w_arr_begin(&w);
        const cj_val *parts = cj_obj_get(m, "parts");
        size_t na = 0;
        for (size_t j = 0; j < cj_arr_size(parts) && na < 10; j++) {
            const cj_val *pt = cj_arr_get(parts, j), *att = cj_obj_get(pt, "attachment");
            if (!cj_is_obj(att)) continue;
            const char *ty = jstr(pt, "part_type") ? jstr(pt, "part_type") : jstr(pt, "type");
            cj_w_obj_begin(&w);
            cj_w_key(&w, "type");
            cj_w_str(&w, ty ? ty : "file");
            cj_w_key(&w, "name");
            cj_w_str(&w, jstr(att, "name"));
            cj_w_obj_end(&w);
            na++;
        }
        cj_w_arr_end(&w);
        cj_w_obj_end(&w);
    }
    cj_w_arr_end(&w);
    for (size_t k = 0; k < np; k++) cj_doc_free(docs[k]);
    return cj_w_finish(&w, NULL);
}

char *cc_fr_remark_norm(const char *s) {
    char *t = trimmed(s);
    if (!t) return NULL;
    size_t n = strlen(t), o = 0;
    int chars = 0;
    while (o < n && chars < FR_REMARK_MAX) {
        size_t k = cc_utf8_seq_len((const uint8_t *)t + o, n - o);
        o += k ? k : 1;
        chars++;
    }
    t[o] = 0;
    /* 截断后尾部可能又是空白 */
    char *r = trimmed(t);
    free(t);
    return r;
}

/* 显示名：备注 > 昵称（去空白）> 用户名 */
static void w_display(cj_writer *w, const char *remark, const char *nickname, const char *username) {
    char *n = trimmed(nickname);
    cj_w_key(w, "display_name");
    cj_w_str(w, remark && *remark ? remark : n ? n : username ? username : "");
    free(n);
}

/* UserInfo → 用户对象的键值（不含花括号外层；调用方 obj_begin / obj_end） */
static void w_user_fields(cj_writer *w, const cj_val *u, const char *remark) {
    cj_w_key(w, "user_id");
    cj_w_str(w, jstr(u, "id"));
    cj_w_key(w, "username");
    cj_w_str(w, jstr(u, "username") ? jstr(u, "username") : "");
    cj_w_key(w, "nickname");
    cj_w_str(w, jstr(u, "nickname"));
    w_display(w, remark, jstr(u, "nickname"), jstr(u, "username"));
    cj_w_key(w, "avatar_url");
    cj_w_str(w, jstr(u, "avatar_url"));
    cj_w_key(w, "avatar_object_key");
    cj_w_str(w, jstr(u, "avatar_object_key"));
    cj_w_key(w, "signature");
    cj_w_str(w, jstr(u, "signature"));
    cj_w_key(w, "account_deleted");
    cj_w_bool(w, jbool(u, "account_deleted"));
}

/* 好友列表项：{"user_id","username","nickname","display_name","remark","avatar_url","avatar_object_key","signature",
 * "status","account_deleted","since"} */
static char *friend_item(const cj_val *u, const char *remark, const char *status, const char *since) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    w_user_fields(&w, u, remark);
    cj_w_key(&w, "remark");
    cj_w_str(&w, remark);
    cj_w_key(&w, "status");
    cj_w_str(&w, status);
    cj_w_key(&w, "since");
    cj_w_str(&w, since);
    cj_w_obj_end(&w);
    return cj_w_finish(&w, NULL);
}

/* 把已有列表项（缓存或改过的）按新字段重写：fields 里给了的键覆盖（值为 NULL 表示该键置 null） */
typedef struct {
    const char *key;
    const char *val;
    bool set;
} ovr;

static char *friend_rewrite(const char *json, const ovr *o, size_t no) {
    cj_doc *d = cj_read(json, strlen(json), NULL);
    const cj_val *v = cj_doc_get_root(d);
    if (!cj_is_obj(v)) {
        cj_doc_free(d);
        return NULL;
    }
    /* 合成 UserInfo 形状再走 friend_item，保证 display_name 一致 */
    const char *f_user = jstr(v, "username"), *f_nick = jstr(v, "nickname"), *f_av = jstr(v, "avatar_url"),
               *f_ak = jstr(v, "avatar_object_key"), *f_sig = jstr(v, "signature"), *f_rem = jstr(v, "remark"),
               *f_st = jstr(v, "status"), *f_since = jstr(v, "since");
    bool f_del = jbool(v, "account_deleted");
    for (size_t i = 0; i < no; i++) {
        if (!o[i].set) continue;
        if (!strcmp(o[i].key, "account_deleted")) f_del = true; /* 只会置上（注销不可逆） */
        if (!strcmp(o[i].key, "username")) f_user = o[i].val ? o[i].val : f_user;
        else if (!strcmp(o[i].key, "nickname")) f_nick = o[i].val;
        else if (!strcmp(o[i].key, "avatar_url")) f_av = o[i].val;
        else if (!strcmp(o[i].key, "avatar_object_key")) f_ak = o[i].val;
        else if (!strcmp(o[i].key, "remark")) f_rem = o[i].val;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "user_id");
    cj_w_str(&w, jstr(v, "user_id"));
    cj_w_key(&w, "username");
    cj_w_str(&w, f_user ? f_user : "");
    cj_w_key(&w, "nickname");
    cj_w_str(&w, f_nick);
    w_display(&w, f_rem, f_nick, f_user);
    cj_w_key(&w, "avatar_url");
    cj_w_str(&w, f_av);
    cj_w_key(&w, "avatar_object_key");
    cj_w_str(&w, f_ak);
    cj_w_key(&w, "signature");
    cj_w_str(&w, f_sig);
    cj_w_key(&w, "account_deleted");
    cj_w_bool(&w, f_del);
    cj_w_key(&w, "remark");
    cj_w_str(&w, f_rem);
    cj_w_key(&w, "status");
    cj_w_str(&w, f_st);
    cj_w_key(&w, "since");
    cj_w_str(&w, f_since);
    cj_w_obj_end(&w);
    cj_doc_free(d);
    return cj_w_finish(&w, NULL);
}

/* ---------------------------------------------------------------- 缓存（调用方持锁） */

static void friends_free(friend_e *f, size_t n) {
    for (size_t i = 0; i < n; i++) {
        free(f[i].uid);
        free(f[i].json);
        free(f[i].remark);
    }
    free(f);
}

static void reqs_free(req_e *r, size_t n) {
    for (size_t i = 0; i < n; i++) {
        free(r[i].id);
        free(r[i].uid);
        free(r[i].json);
    }
    free(r);
}

static void blocked_free(blocked_e *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        free(b[i].uid);
        free(b[i].json);
    }
    free(b);
}

static void reset_locked(cc_fr *fr) {
    friends_free(fr->f, fr->nf);
    fr->f = NULL;
    fr->nf = 0;
    fr->f_src = 0;
    fr->f_loaded_ms = 0;
    fr->f_trunc = false;
    fr->f_reload_queued = false;
    reqs_free(fr->in, fr->nin);
    reqs_free(fr->out, fr->nout);
    reqs_free(fr->hist, fr->nhist);
    fr->in = fr->out = fr->hist = NULL;
    fr->nin = fr->nout = fr->nhist = 0;
    fr->r_loaded = false;
    fr->r_loaded_ms = 0;
    fr->r_trunc = false;
    fr->pending = -1;
    fr->r_reload_queued = false;
    blocked_free(fr->b, fr->nb);
    fr->b = NULL;
    fr->nb = 0;
    fr->b_loaded = false;
    fr->b_loaded_ms = 0;
    fr->b_trunc = false;
    free(fr->qr);
    fr->qr = NULL;
    fr->sess = 0;
}

/* 缓存属于 sess：换了会话先清空 */
static void own_locked(cc_fr *fr, uint64_t sess) {
    if (fr->sess != sess) {
        reset_locked(fr);
        fr->sess = sess;
    }
}

static friend_e *friend_find(cc_fr *fr, const char *uid) {
    for (size_t i = 0; i < fr->nf; i++)
        if (!strcmp(fr->f[i].uid, uid)) return &fr->f[i];
    return NULL;
}

static void friend_remove_at(cc_fr *fr, size_t i) {
    free(fr->f[i].uid);
    free(fr->f[i].json);
    free(fr->f[i].remark);
    memmove(&fr->f[i], &fr->f[i + 1], (fr->nf - i - 1) * sizeof *fr->f);
    fr->nf--;
}

static void req_remove(req_e *r, size_t *n, const char *id) {
    for (size_t i = 0; i < *n; i++)
        if (!strcmp(r[i].id, id)) {
            free(r[i].id);
            free(r[i].uid);
            free(r[i].json);
            memmove(&r[i], &r[i + 1], (*n - i - 1) * sizeof *r);
            (*n)--;
            return;
        }
}

static void blocked_remove(cc_fr *fr, const char *uid) {
    for (size_t i = 0; i < fr->nb; i++)
        if (!strcmp(fr->b[i].uid, uid)) {
            free(fr->b[i].uid);
            free(fr->b[i].json);
            memmove(&fr->b[i], &fr->b[i + 1], (fr->nb - i - 1) * sizeof *fr->b);
            fr->nb--;
            return;
        }
}

/* 好友列表整体 JSON（持锁）：{"source","loaded_at_ms","truncated","items":[…]} */
static char *friends_json_locked(cc_fr *fr) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "source");
    cj_w_str(&w, fr->f_src == 2 ? "server" : "cache");
    cj_w_key(&w, "loaded_at_ms");
    cj_w_int(&w, fr->f_loaded_ms);
    cj_w_key(&w, "truncated");
    cj_w_bool(&w, fr->f_trunc);
    cj_w_key(&w, "items");
    cj_w_arr_begin(&w);
    for (size_t i = 0; i < fr->nf; i++) cj_w_raw(&w, fr->f[i].json, strlen(fr->f[i].json));
    cj_w_arr_end(&w);
    cj_w_obj_end(&w);
    return cj_w_finish(&w, NULL);
}

/* ---------------------------------------------------------------- 生命周期 */

cc_fr *cc_fr_new(const cc_fr_host *h) {
    cc_fr *fr = calloc(1, sizeof *fr);
    if (!fr) return NULL;
    fr->h = *h;
    fr->pending = -1;
    cc_mutex_init(&fr->mu);
    return fr;
}

void cc_fr_free(cc_fr *fr) {
    if (!fr) return;
    reset_locked(fr);
    cc_mutex_destroy(&fr->mu);
    free(fr);
}

void cc_fr_reset(cc_fr *fr) {
    if (!fr) return;
    cc_mutex_lock(&fr->mu);
    reset_locked(fr);
    cc_mutex_unlock(&fr->mu);
}

static bool sess_ok(cc_fr *fr, uint64_t sess) { return sess && fr->h.session(fr->h.ctx, NULL, 0) == sess; }

#define CANCELLED(fr, req)                                                                                 \
    do {                                                                                                   \
        if (req) (fr)->h.fail_local((fr)->h.ctx, (req), CC_FAIL_CANCELLED, CC_ERR_ABORTED, "会话已变化"); \
    } while (0)

static int call(cc_fr *fr, const char *method, const char *path, const cc_api_kv *qv, size_t nq, const char *body,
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
    return fr->h.call(fr->h.ctx, &q, r);
}

static void emit(cc_fr *fr, uint32_t kind, cc_req req, char *payload) { fr->h.emit(fr->h.ctx, kind, req, 0, NULL, payload); }

static void done(cc_fr *fr, cc_req req, char *payload) {
    if (req) emit(fr, CC_EV_DONE, req, payload ? payload : dups("{}"));
    else free(payload);
}

static void emit_friends(cc_fr *fr) {
    cc_mutex_lock(&fr->mu);
    char buf[96];
    snprintf(buf, sizeof buf, "{\"count\":%zu,\"source\":\"%s\",\"truncated\":%s}", fr->nf,
             fr->f_src == 2 ? "server" : "cache", fr->f_trunc ? "true" : "false");
    cc_mutex_unlock(&fr->mu);
    emit(fr, CC_EV_FRIENDS, 0, dups(buf));
}

static void emit_requests(cc_fr *fr) {
    cc_mutex_lock(&fr->mu);
    char buf[64];
    snprintf(buf, sizeof buf, "{\"pending_incoming\":%d}", fr->pending);
    cc_mutex_unlock(&fr->mu);
    emit(fr, CC_EV_FRIEND_REQUESTS, 0, dups(buf));
}

static void emit_blocked(cc_fr *fr, const char *uid, int blocked) {
    char buf[ID_MAX + 64];
    if (uid) snprintf(buf, sizeof buf, "{\"user_id\":\"%s\",\"blocked\":%s}", uid, blocked ? "true" : "false");
    else snprintf(buf, sizeof buf, "{\"user_id\":null}");
    emit(fr, CC_EV_BLOCKED, 0, dups(buf));
}

/* friends.dat：{"v":1,"loaded_at_ms":n,"truncated":bool,"items":[列表项]}（后台线程） */
static void save_friends(cc_fr *fr, uint64_t sess) {
    struct cc_db *db = fr->h.db ? fr->h.db(fr->h.ctx) : NULL;
    if (!db) return;
    cc_mutex_lock(&fr->mu);
    char *s = NULL;
    if (fr->sess == sess && fr->f_src) {
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "v");
        cj_w_int(&w, 1);
        cj_w_key(&w, "loaded_at_ms");
        cj_w_int(&w, fr->f_loaded_ms);
        cj_w_key(&w, "truncated");
        cj_w_bool(&w, fr->f_trunc);
        cj_w_key(&w, "items");
        cj_w_arr_begin(&w);
        for (size_t i = 0; i < fr->nf; i++) cj_w_raw(&w, fr->f[i].json, strlen(fr->f[i].json));
        cj_w_arr_end(&w);
        cj_w_obj_end(&w);
        s = cj_w_finish(&w, NULL);
    }
    cc_mutex_unlock(&fr->mu);
    if (!s) return;
    if (!sess_ok(fr, sess)) { /* 已换账号：不写进新账号的目录 */
        free(s);
        return;
    }
    int rc = cc_db_friends_put(db, s);
    if (rc) cc_log(CC_LOG_WARN, TAG, "save friends rc=%d", rc);
    free(s);
}

/* 列表项数组 → friend_e（不合法的项跳过）；返回个数，内存不足 (size_t)-1 */
static size_t parse_items(const cj_val *arr, friend_e **out) {
    *out = NULL;
    size_t n = cj_arr_size(arr), k = 0;
    if (!n) return 0;
    if (n > FR_FRIENDS_MAX) n = FR_FRIENDS_MAX;
    friend_e *f = calloc(n, sizeof *f);
    if (!f) return (size_t)-1;
    for (size_t i = 0; i < n; i++) {
        const cj_val *it = cj_arr_get(arr, i);
        const char *uid = jstr(it, "user_id");
        if (!cj_is_obj(it) || !id_ok(uid)) continue;
        bool dup = false;
        for (size_t j = 0; j < k && !dup; j++) dup = !strcmp(f[j].uid, uid);
        if (dup) continue;
        f[k].uid = dups(uid);
        f[k].json = cj_val_write(it, NULL);
        f[k].remark = dups(jstr(it, "remark"));
        if (!f[k].uid || !f[k].json || (jstr(it, "remark") && !f[k].remark)) {
            friends_free(f, k + 1);
            return (size_t)-1;
        }
        k++;
    }
    *out = f;
    return k;
}

void cc_fr_on_login(cc_fr *fr, uint64_t sess) {
    if (!fr || !sess) return;
    struct cc_db *db = fr->h.db ? fr->h.db(fr->h.ctx) : NULL;
    char *s = NULL;
    if (!db || cc_db_friends_get(db, &s) != 0 || !s) return;
    cj_doc *d = cj_read(s, strlen(s), NULL);
    free(s);
    const cj_val *v = cj_doc_get_root(d);
    friend_e *f = NULL;
    bool valid = cj_is_obj(v) && cj_get_sint(cj_obj_get(v, "v")) == 1 && cj_is_arr(cj_obj_get(v, "items"));
    size_t n = valid ? parse_items(cj_obj_get(v, "items"), &f) : 0;
    int64_t at = valid ? cj_get_sint(cj_obj_get(v, "loaded_at_ms")) : 0;
    bool trunc = valid && jbool(v, "truncated");
    cj_doc_free(d);
    if (!valid) { /* 坏的缓存当没有，不当成“没有好友” */
        cc_log(CC_LOG_WARN, TAG, "friends cache unreadable, ignored");
        return;
    }
    if (n == (size_t)-1) return;
    bool ch = false;
    bool live = sess_ok(fr, sess);
    cc_mutex_lock(&fr->mu);
    if (live) {
        own_locked(fr, sess);
        if (!fr->f_src) { /* 服务端已经先到了就不用旧的 */
            friends_free(fr->f, fr->nf);
            fr->f = f;
            fr->nf = n;
            f = NULL;
            fr->f_src = 1;
            fr->f_loaded_ms = at;
            fr->f_trunc = trunc;
            ch = true;
        }
    }
    cc_mutex_unlock(&fr->mu);
    friends_free(f, f ? n : 0);
    if (ch) emit_friends(fr);
}

/* ---------------------------------------------------------------- 好友列表 */

static void run_friends(cc_fr *fr, cc_req req, uint64_t sess, cc_net_cancel *cancel) {
    cc_mutex_lock(&fr->mu);
    if (fr->sess == sess) fr->f_reload_queued = false;
    cc_mutex_unlock(&fr->mu);
    if (!sess_ok(fr, sess)) {
        CANCELLED(fr, req);
        return;
    }
    cc_api_result r;
    int rc = call(fr, NULL, "/friends", NULL, 0, NULL, cancel, &r);
    if (!sess_ok(fr, sess)) {
        cc_api_result_free(&r);
        CANCELLED(fr, req);
        return;
    }
    if (rc != 0) {
        if (req) fr->h.emit_fail(fr->h.ctx, req, &r, NULL);
        else cc_log(CC_LOG_WARN, TAG, "friends reload failed status=%ld", r.status);
        cc_api_result_free(&r);
        return;
    }
    if (!cj_is_arr(r.payload)) {
        cc_api_result_free(&r);
        if (req) fr->h.fail_local(fr->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "好友列表响应格式不对");
        return;
    }
    size_t n = cj_arr_size(r.payload), k = 0;
    bool truncated = n > FR_FRIENDS_MAX; /* 超过上限：DONE 里标出，界面提示，不静默少显示 */
    if (truncated) {
        cc_log(CC_LOG_WARN, TAG, "friends %zu over limit %d, truncated", n, FR_FRIENDS_MAX);
        n = FR_FRIENDS_MAX;
    }
    friend_e *f = n ? calloc(n, sizeof *f) : NULL;
    bool oom = n && !f;
    for (size_t i = 0; i < n && !oom; i++) {
        const cj_val *it = cj_arr_get(r.payload, i);
        const cj_val *u = cj_obj_get(it, "user");
        const char *uid = jstr(u, "id");
        if (!cj_is_obj(u) || !id_ok(uid)) continue;
        bool dup = false;
        for (size_t j = 0; j < k && !dup; j++) dup = !strcmp(f[j].uid, uid);
        if (dup) continue;
        char *rem = cc_fr_remark_norm(jstr(it, "friend_remark"));
        f[k].uid = dups(uid);
        f[k].remark = rem;
        f[k].json = friend_item(u, rem, jstr(u, "status"), jstr(it, "created_at"));
        if (!f[k].uid || !f[k].json) oom = true;
        k++;
    }
    cc_api_result_free(&r);
    if (oom) {
        friends_free(f, k);
        if (req) fr->h.fail_local(fr->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
        return;
    }
    bool ok = sess_ok(fr, sess); /* 锁外查：会话代次只在后台线程上变（同本模块的命令串行），宿主取它要拿认证锁 */
    cc_mutex_lock(&fr->mu);
    if (ok) {
        own_locked(fr, sess);
        friends_free(fr->f, fr->nf);
        fr->f = f;
        fr->nf = k;
        f = NULL;
        fr->f_src = 2;
        fr->f_loaded_ms = wall_ms();
        fr->f_trunc = truncated;
    }
    cc_mutex_unlock(&fr->mu);
    if (!ok) {
        friends_free(f, k);
        CANCELLED(fr, req);
        return;
    }
    save_friends(fr, sess);
    emit_friends(fr);
    char buf[64];
    snprintf(buf, sizeof buf, "{\"count\":%zu,\"truncated\":%s}", k, truncated ? "true" : "false");
    done(fr, req, dups(buf));
}

/* ---------------------------------------------------------------- 搜索 */

static void run_search(cc_fr *fr, cc_req req, const char *kw, int limit, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(fr, sess)) {
        CANCELLED(fr, req);
        return;
    }
    char lim[16];
    snprintf(lim, sizeof lim, "%d", limit);
    cc_api_kv q[2] = { { "keyword", kw }, { "limit", lim } };
    cc_api_result r;
    int rc = call(fr, NULL, "/users/search", q, 2, NULL, cancel, &r);
    if (!sess_ok(fr, sess)) {
        cc_api_result_free(&r);
        CANCELLED(fr, req);
        return;
    }
    if (rc != 0) {
        fr->h.emit_fail(fr->h.ctx, req, &r, NULL);
        cc_api_result_free(&r);
        return;
    }
    if (!cj_is_arr(r.payload)) {
        cc_api_result_free(&r);
        fr->h.fail_local(fr->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "搜索响应格式不对");
        return;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "keyword");
    cj_w_str(&w, kw);
    cj_w_key(&w, "items");
    cj_w_arr_begin(&w);
    cc_mutex_lock(&fr->mu);
    bool known = fr->sess == sess && fr->f_src != 0;
    for (size_t i = 0; i < cj_arr_size(r.payload); i++) {
        const cj_val *u = cj_arr_get(r.payload, i);
        const char *uid = jstr(u, "id");
        if (!cj_is_obj(u) || !id_ok(uid)) continue;
        const friend_e *fe = known ? friend_find(fr, uid) : NULL;
        cj_w_obj_begin(&w);
        w_user_fields(&w, u, fe ? fe->remark : NULL);
        cj_w_key(&w, "is_friend"); /* 好友列表没加载过时 null */
        if (known) cj_w_bool(&w, fe != NULL);
        else cj_w_null(&w);
        cj_w_obj_end(&w);
    }
    cc_mutex_unlock(&fr->mu);
    cj_w_arr_end(&w);
    cj_w_obj_end(&w);
    cc_api_result_free(&r);
    char *p = cj_w_finish(&w, NULL);
    if (!p) {
        fr->h.fail_local(fr->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
        return;
    }
    done(fr, req, p);
}

/* ---------------------------------------------------------------- 申请 */

/* FriendRequestInfo → 列表项 {"id","status","message","created_at","responded_at","is_incoming","user":{对方}}；
 * 不合法返回 NULL。*uid 为对方 ID（指向 v 内部） */
static char *req_item(const cj_val *v, const char **uid) {
    const char *id = jstr(v, "id");
    bool in = jbool(v, "is_incoming");
    const cj_val *peer = cj_obj_get(v, in ? "requester" : "addressee");
    *uid = jstr(peer, "id");
    if (!cj_is_obj(v) || !id_ok(id) || !cj_is_obj(peer) || !id_ok(*uid)) return NULL;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "id");
    cj_w_str(&w, id);
    cj_w_key(&w, "status");
    cj_w_str(&w, jstr(v, "status"));
    cj_w_key(&w, "message");
    cj_w_str(&w, jstr(v, "message"));
    cj_w_key(&w, "created_at");
    cj_w_str(&w, jstr(v, "created_at"));
    cj_w_key(&w, "responded_at");
    cj_w_str(&w, jstr(v, "responded_at"));
    cj_w_key(&w, "is_incoming");
    cj_w_bool(&w, in);
    cj_w_key(&w, "user");
    cj_w_obj_begin(&w);
    w_user_fields(&w, peer, NULL);
    cj_w_obj_end(&w);
    cj_w_obj_end(&w);
    return cj_w_finish(&w, NULL);
}

static int push_req_e(req_e **arr, size_t *n, size_t *cap, const cj_val *v, const char *uid, char *j) {
    if (*n == *cap) {
        size_t nc = *cap ? *cap * 2 : 8;
        req_e *ne = realloc(*arr, nc * sizeof *ne);
        if (!ne) {
            free(j);
            return -3;
        }
        *arr = ne;
        *cap = nc;
    }
    req_e *e = &(*arr)[*n];
    e->id = dups(jstr(v, "id"));
    e->uid = dups(uid);
    e->json = j;
    if (!e->id || !e->uid) {
        free(e->id);
        free(e->uid);
        free(e->json);
        return -3;
    }
    (*n)++;
    return 0;
}

/* 取全部好友申请（含历史），按方向与状态分到 pending incoming / pending outgoing / history；
 * 0 成功，-1 网络或协议错误（r 留着给调用方报错），-2 格式不对，-3 内存不足 */
static int fetch_all_reqs(cc_fr *fr, cc_net_cancel *cancel, cc_api_result *r,
                          req_e **in_out, size_t *nin_out, size_t *raw_in_out,
                          req_e **out_out, size_t *nout_out, size_t *raw_out_out,
                          req_e **hist_out, size_t *nhist_out, size_t *raw_hist_out) {
    *in_out = *out_out = *hist_out = NULL;
    *nin_out = *nout_out = *nhist_out = 0;
    *raw_in_out = *raw_out_out = *raw_hist_out = 0;
    int rc = call(fr, NULL, "/friends/requests", NULL, 0, NULL, cancel, r);
    if (rc != 0) return -1;
    if (!cj_is_arr(r->payload)) {
        r->fail = CC_FAIL_DECODING;
        return -2;
    }
    size_t cap_in = 0, cap_out = 0, cap_hist = 0;
    size_t n = cj_arr_size(r->payload);
    for (size_t i = 0; i < n; i++) {
        const cj_val *v = cj_arr_get(r->payload, i);
        const char *uid = NULL;
        char *j = req_item(v, &uid);
        if (!j) continue;
        const char *st = jstr(v, "status");
        bool is_pending = !st || !strcmp(st, "pending");
        bool incoming = jbool(v, "is_incoming");
        int prc = 0;
        if (is_pending && incoming) {
            (*raw_in_out)++;
            if (*nin_out < FR_FRIENDS_MAX) prc = push_req_e(in_out, nin_out, &cap_in, v, uid, j);
            else free(j);
        } else if (is_pending) {
            (*raw_out_out)++;
            if (*nout_out < FR_FRIENDS_MAX) prc = push_req_e(out_out, nout_out, &cap_out, v, uid, j);
            else free(j);
        } else {
            (*raw_hist_out)++;
            if (*nhist_out < FR_FRIENDS_MAX) prc = push_req_e(hist_out, nhist_out, &cap_hist, v, uid, j);
            else free(j);
        }
        if (prc != 0) {
            reqs_free(*in_out, *nin_out);
            reqs_free(*out_out, *nout_out);
            reqs_free(*hist_out, *nhist_out);
            *in_out = *out_out = *hist_out = NULL;
            *nin_out = *nout_out = *nhist_out = 0;
            return prc;
        }
    }
    if (*raw_in_out > FR_FRIENDS_MAX) cc_log(CC_LOG_WARN, TAG, "incoming requests %zu over limit %d, truncated", *raw_in_out, FR_FRIENDS_MAX);
    if (*raw_out_out > FR_FRIENDS_MAX) cc_log(CC_LOG_WARN, TAG, "outgoing requests %zu over limit %d, truncated", *raw_out_out, FR_FRIENDS_MAX);
    if (*raw_hist_out > FR_FRIENDS_MAX) cc_log(CC_LOG_WARN, TAG, "history requests %zu over limit %d, truncated", *raw_hist_out, FR_FRIENDS_MAX);
    return 0;
}

static void run_requests(cc_fr *fr, cc_req req, uint64_t sess, cc_net_cancel *cancel) {
    cc_mutex_lock(&fr->mu);
    if (fr->sess == sess) fr->r_reload_queued = false;
    cc_mutex_unlock(&fr->mu);
    if (!sess_ok(fr, sess)) {
        CANCELLED(fr, req);
        return;
    }
    cc_api_result r1;
    memset(&r1, 0, sizeof r1);
    req_e *in = NULL, *out = NULL, *hist = NULL;
    size_t nin = 0, nout = 0, nhist = 0, raw_in = 0, raw_out = 0, raw_hist = 0;
    int rc = fetch_all_reqs(fr, cancel, &r1, &in, &nin, &raw_in, &out, &nout, &raw_out, &hist, &nhist, &raw_hist);
    if (!sess_ok(fr, sess)) {
        rc = 1;
        CANCELLED(fr, req);
    } else if (rc == -1) {
        if (req) fr->h.emit_fail(fr->h.ctx, req, &r1, NULL);
    } else if (rc == -2) {
        if (req) fr->h.fail_local(fr->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "好友申请响应格式不对");
    } else if (rc == -3) {
        if (req) fr->h.fail_local(fr->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
    }
    cc_api_result_free(&r1);
    if (rc != 0) {
        reqs_free(in, nin);
        reqs_free(out, nout);
        reqs_free(hist, nhist);
        return;
    }
    size_t cin = nin, cout = nout;
    bool trunc = raw_in > FR_FRIENDS_MAX || raw_out > FR_FRIENDS_MAX || raw_hist > FR_FRIENDS_MAX; /* 超过上限：DONE 与 get 里标出，不静默少显示 */
    bool ok = sess_ok(fr, sess); /* 锁外查：会话代次只在后台线程上变（同本模块的命令串行），宿主取它要拿认证锁 */
    cc_mutex_lock(&fr->mu);
    if (ok) {
        own_locked(fr, sess);
        reqs_free(fr->in, fr->nin);
        reqs_free(fr->out, fr->nout);
        reqs_free(fr->hist, fr->nhist);
        fr->in = in;
        fr->nin = nin;
        fr->out = out;
        fr->nout = nout;
        fr->hist = hist;
        fr->nhist = nhist;
        in = out = hist = NULL;
        nin = nout = nhist = 0; /* 已交给缓存 */
        fr->r_loaded = true;
        fr->r_loaded_ms = wall_ms();
        fr->r_trunc = trunc;
        fr->pending = raw_in > FR_FRIENDS_MAX ? (int)(raw_in > 1000000 ? 1000000 : raw_in) : (int)fr->nin;
    }
    cc_mutex_unlock(&fr->mu);
    reqs_free(in, nin);
    reqs_free(out, nout);
    reqs_free(hist, nhist);
    if (!ok) {
        CANCELLED(fr, req);
        return;
    }
    emit_requests(fr);
    char buf[96];
    snprintf(buf, sizeof buf, "{\"incoming\":%zu,\"outgoing\":%zu,\"truncated\":%s}", cin, cout, trunc ? "true" : "false");
    done(fr, req, dups(buf));
}

/* 请求后的统一收尾：会话变了 → 取消；失败 → 报错。返回 true 表示继续处理成功结果 */
static bool after(cc_fr *fr, cc_req req, uint64_t sess, int rc, cc_api_result *r) {
    if (!sess_ok(fr, sess)) {
        cc_api_result_free(r);
        CANCELLED(fr, req);
        return false;
    }
    if (rc != 0) {
        if (req) fr->h.emit_fail(fr->h.ctx, req, r, NULL);
        else cc_log(CC_LOG_WARN, TAG, "internal request failed status=%ld", r->status);
        cc_api_result_free(r);
        return false;
    }
    return true;
}

static void queue_friends_reload(cc_fr *fr, uint64_t sess) {
    cc_mutex_lock(&fr->mu);
    bool q = fr->sess == sess && fr->f_src && !fr->f_reload_queued;
    if (q) fr->f_reload_queued = true;
    cc_mutex_unlock(&fr->mu);
    if (q && !fr->h.enqueue(fr->h.ctx, CC_FR_CMD_FRIENDS, NULL, 0, sess)) {
        cc_mutex_lock(&fr->mu);
        fr->f_reload_queued = false;
        cc_mutex_unlock(&fr->mu);
    }
}

static void queue_requests_reload(cc_fr *fr, uint64_t sess) {
    cc_mutex_lock(&fr->mu);
    bool q = fr->sess == sess && fr->r_loaded && !fr->r_reload_queued;
    if (q) fr->r_reload_queued = true;
    cc_mutex_unlock(&fr->mu);
    if (q && !fr->h.enqueue(fr->h.ctx, CC_FR_CMD_REQUESTS, NULL, 0, sess)) {
        cc_mutex_lock(&fr->mu);
        fr->r_reload_queued = false;
        cc_mutex_unlock(&fr->mu);
    }
}

static void run_req_send(cc_fr *fr, cc_req req, const char *uid, const char *msg, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(fr, sess)) {
        CANCELLED(fr, req);
        return;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "target_user_id");
    cj_w_str(&w, uid);
    if (msg) {
        cj_w_key(&w, "message");
        cj_w_str(&w, msg);
    }
    cj_w_obj_end(&w);
    char *body = cj_w_finish(&w, NULL);
    if (!body) {
        fr->h.fail_local(fr->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
        return;
    }
    cc_api_result r;
    int rc = call(fr, "POST", "/friends/requests", NULL, 0, body, cancel, &r);
    free(body);
    if (!after(fr, req, sess, rc, &r)) return;
    const char *peer = NULL;
    char *item = req_item(r.payload, &peer);
    if (!item) {
        cc_api_result_free(&r);
        fr->h.fail_local(fr->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "好友申请响应格式不对");
        return;
    }
    bool ch = false;
    cc_mutex_lock(&fr->mu);
    if (fr->sess == sess && fr->r_loaded && !jbool(r.payload, "is_incoming")) {
        req_remove(fr->out, &fr->nout, jstr(r.payload, "id"));
        req_e *ne = realloc(fr->out, (fr->nout + 1) * sizeof *ne);
        if (ne) {
            fr->out = ne;
            memmove(&ne[1], &ne[0], fr->nout * sizeof *ne); /* 新的在前（同 iOS） */
            ne[0].id = dups(jstr(r.payload, "id"));
            ne[0].uid = dups(peer);
            ne[0].json = dups(item);
            if (ne[0].id && ne[0].uid && ne[0].json) {
                fr->nout++;
                ch = true;
            } else {
                free(ne[0].id);
                free(ne[0].uid);
                free(ne[0].json);
                memmove(&ne[0], &ne[1], fr->nout * sizeof *ne);
            }
        }
    }
    cc_mutex_unlock(&fr->mu);
    cc_api_result_free(&r);
    if (ch) emit_requests(fr);
    done(fr, req, item);
}

/* 处理 / 撤回：成功后从缓存里去掉；接受后好友列表重拉 */
static void run_req_act(cc_fr *fr, cc_req req, int kind, const char *id, int accept, uint64_t sess,
                        cc_net_cancel *cancel) {
    if (!sess_ok(fr, sess)) {
        CANCELLED(fr, req);
        return;
    }
    char path[ID_MAX + 48];
    const char *body = NULL;
    if (kind == CC_FR_CMD_REQ_RESPOND) {
        snprintf(path, sizeof path, "/friends/requests/%s/respond", id);
        body = accept ? "{\"action\":\"accept\"}" : "{\"action\":\"decline\"}";
    } else {
        snprintf(path, sizeof path, "/friends/requests/%s/withdraw", id);
    }
    cc_api_result r;
    int rc = call(fr, "POST", path, NULL, 0, body, cancel, &r);
    if (!after(fr, req, sess, rc, &r)) return;
    const char *peer = NULL;
    char *item = req_item(r.payload, &peer);
    if (!item) {
        cc_api_result_free(&r);
        fr->h.fail_local(fr->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "好友申请响应格式不对");
        return;
    }
    cc_api_result_free(&r);
    bool ch = false;
    cc_mutex_lock(&fr->mu);
    if (fr->sess == sess && fr->r_loaded) {
        size_t before = fr->nin + fr->nout, nin0 = fr->nin;
        req_remove(fr->in, &fr->nin, id);
        req_remove(fr->out, &fr->nout, id);
        ch = fr->nin + fr->nout != before;
        if (!fr->r_trunc) fr->pending = (int)fr->nin;
        else if (fr->nin < nin0 && fr->pending > 0) fr->pending--; /* 截断时表里不全：按服务端条数减 */
        req_remove(fr->hist, &fr->nhist, id);
        if (fr->nhist < FR_FRIENDS_MAX) {
            req_e *nh = realloc(fr->hist, (fr->nhist + 1) * sizeof *nh);
            if (nh) {
                fr->hist = nh;
                memmove(&nh[1], &nh[0], fr->nhist * sizeof *nh);
                nh[0].id = dups(id);
                nh[0].uid = dups(peer);
                nh[0].json = dups(item);
                if (nh[0].id && nh[0].uid && nh[0].json) {
                    fr->nhist++;
                    ch = true;
                } else {
                    free(nh[0].id);
                    free(nh[0].uid);
                    free(nh[0].json);
                    memmove(&nh[0], &nh[1], fr->nhist * sizeof *nh);
                }
            }
        }
    }
    cc_mutex_unlock(&fr->mu);
    if (ch) emit_requests(fr);
    if (kind == CC_FR_CMD_REQ_RESPOND && accept) queue_friends_reload(fr, sess);
    done(fr, req, item);
}

/* ---------------------------------------------------------------- 备注、删除、私聊 */

static void run_remark(cc_fr *fr, cc_req req, const char *uid, const char *remark, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(fr, sess)) {
        CANCELLED(fr, req);
        return;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "remark");
    cj_w_str(&w, remark);
    cj_w_obj_end(&w);
    char *body = cj_w_finish(&w, NULL);
    char path[ID_MAX + 32];
    snprintf(path, sizeof path, "/friends/%s/remark", uid);
    cc_api_result r;
    bool nobody = !body;
    int rc = body ? call(fr, "PATCH", path, NULL, 0, body, cancel, &r) : -1;
    free(body);
    if (nobody) {
        fr->h.fail_local(fr->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
        return;
    }
    if (!after(fr, req, sess, rc, &r)) return;
    if (!cj_is_obj(r.payload)) {
        cc_api_result_free(&r);
        fr->h.fail_local(fr->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "备注响应格式不对");
        return;
    }
    char *saved = cc_fr_remark_norm(jstr(r.payload, "remark"));
    cc_api_result_free(&r);
    bool ch = false;
    cc_mutex_lock(&fr->mu);
    friend_e *fe = fr->sess == sess ? friend_find(fr, uid) : NULL;
    if (fe) {
        ovr o[1] = { { "remark", saved, true } };
        char *nj = friend_rewrite(fe->json, o, 1);
        char *nr = saved ? dups(saved) : NULL;
        if (nj && (!saved || nr)) {
            free(fe->json);
            fe->json = nj;
            free(fe->remark);
            fe->remark = nr;
            ch = true;
        } else {
            free(nj);
            free(nr);
        }
    }
    cc_mutex_unlock(&fr->mu);
    if (ch) {
        save_friends(fr, sess);
        emit_friends(fr);
    }
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "user_id");
    cj_w_str(&w, uid);
    cj_w_key(&w, "remark");
    cj_w_str(&w, saved);
    cj_w_obj_end(&w);
    free(saved);
    done(fr, req, cj_w_finish(&w, NULL));
}

/* 从好友缓存里删掉；有变化返回 true */
static bool drop_friend(cc_fr *fr, uint64_t sess, const char *uid) {
    bool ch = false;
    cc_mutex_lock(&fr->mu);
    for (size_t i = 0; fr->sess == sess && i < fr->nf; i++)
        if (!strcmp(fr->f[i].uid, uid)) {
            friend_remove_at(fr, i);
            ch = true;
            break;
        }
    cc_mutex_unlock(&fr->mu);
    if (ch) {
        save_friends(fr, sess);
        emit_friends(fr);
    }
    return ch;
}

static void run_delete(cc_fr *fr, cc_req req, const char *uid, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(fr, sess)) {
        CANCELLED(fr, req);
        return;
    }
    char path[ID_MAX + 16];
    snprintf(path, sizeof path, "/friends/%s", uid);
    cc_api_result r;
    int rc = call(fr, "DELETE", path, NULL, 0, NULL, cancel, &r);
    if (rc != 0 && sess_ok(fr, sess) && r.status == 404) drop_friend(fr, sess, uid); /* 已经不是好友：缓存跟上 */
    if (!after(fr, req, sess, rc, &r)) return;
    cc_api_result_free(&r);
    drop_friend(fr, sess, uid);
    char buf[ID_MAX + 32];
    snprintf(buf, sizeof buf, "{\"user_id\":\"%s\"}", uid);
    done(fr, req, dups(buf));
}

static void run_chat(cc_fr *fr, cc_req req, const char *uid, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(fr, sess)) {
        CANCELLED(fr, req);
        return;
    }
    char path[ID_MAX + 16];
    snprintf(path, sizeof path, "/friends/%s/chat", uid);
    cc_api_result r;
    int rc = call(fr, "POST", path, NULL, 0, NULL, cancel, &r);
    if (!after(fr, req, sess, rc, &r)) return;
    const char *room = jstr(r.payload, "room_id");
    if (!cj_is_obj(r.payload) || !id_ok(room)) {
        cc_api_result_free(&r);
        fr->h.fail_local(fr->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "私聊响应格式不对");
        return;
    }
    char *p = cj_val_write(r.payload, NULL);
    cc_api_result_free(&r);
    if (!p) {
        fr->h.fail_local(fr->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
        return;
    }
    done(fr, req, p);
}

/* ---------------------------------------------------------------- 黑名单 */

static char *blocked_item(const char *uid, const char *username, const char *nickname, const char *avatar,
                          const char *sig, const char *at) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "user_id");
    cj_w_str(&w, uid);
    cj_w_key(&w, "username");
    cj_w_str(&w, username ? username : "");
    cj_w_key(&w, "nickname");
    cj_w_str(&w, nickname);
    w_display(&w, NULL, nickname, username ? username : "");
    cj_w_key(&w, "avatar_url");
    cj_w_str(&w, avatar);
    cj_w_key(&w, "signature");
    cj_w_str(&w, sig);
    cj_w_key(&w, "blocked_at");
    cj_w_str(&w, at);
    cj_w_obj_end(&w);
    return cj_w_finish(&w, NULL);
}

static void run_blocked(cc_fr *fr, cc_req req, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(fr, sess)) {
        CANCELLED(fr, req);
        return;
    }
    blocked_e *b = NULL;
    size_t nb = 0;
    int64_t total = -1;
    bool cut = false;
    for (int64_t off = 0; nb < FR_BLOCKED_MAX;) {
        char so[24];
        snprintf(so, sizeof so, "%lld", (long long)off);
        cc_api_kv q[2] = { { "limit", "100" }, { "offset", so } };
        cc_api_result r;
        int rc = call(fr, NULL, "/users/blocked", q, 2, NULL, cancel, &r);
        if (!sess_ok(fr, sess) || rc != 0) {
            blocked_free(b, nb);
            if (!sess_ok(fr, sess)) {
                cc_api_result_free(&r);
                CANCELLED(fr, req);
            } else {
                if (req) fr->h.emit_fail(fr->h.ctx, req, &r, NULL);
                else cc_log(CC_LOG_WARN, TAG, "blocked reload failed status=%ld", r.status);
                cc_api_result_free(&r);
            }
            return;
        }
        const cj_val *items = cj_obj_get(r.payload, "items");
        if (!cj_is_arr(items)) {
            cc_api_result_free(&r);
            blocked_free(b, nb);
            if (req) fr->h.fail_local(fr->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "黑名单响应格式不对");
            return;
        }
        total = cj_get_sint(cj_obj_get(r.payload, "total"));
        size_t n = cj_arr_size(items);
        blocked_e *nbp = n ? realloc(b, (nb + n) * sizeof *b) : b;
        if (n && !nbp) {
            cc_api_result_free(&r);
            blocked_free(b, nb);
            if (req) fr->h.fail_local(fr->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
            return;
        }
        b = nbp;
        size_t i = 0;
        for (; i < n && nb < FR_BLOCKED_MAX; i++) {
            const cj_val *it = cj_arr_get(items, i);
            const char *uid = jstr(it, "userId");
            if (!id_ok(uid)) continue;
            bool dup = false;
            for (size_t j = 0; j < nb && !dup; j++) dup = !strcmp(b[j].uid, uid);
            if (dup) continue;
            b[nb].uid = dups(uid);
            b[nb].json = blocked_item(uid, jstr(it, "username"), jstr(it, "nickname"), jstr(it, "avatarUrl"),
                                      jstr(it, "signature"), jstr(it, "blockedAt"));
            if (!b[nb].uid || !b[nb].json) {
                cc_api_result_free(&r);
                blocked_free(b, nb + 1);
                if (req) fr->h.fail_local(fr->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
                return;
            }
            nb++;
        }
        cc_api_result_free(&r);
        off += (int64_t)n;
        bool last = n < 100 || (total >= 0 && off >= total);
        if (nb >= FR_BLOCKED_MAX && (i < n || !last)) cut = true; /* 到上限时这一页没读完或还有下一页 */
        if (last) break;
    }
    bool ok = sess_ok(fr, sess); /* 锁外查：会话代次只在后台线程上变（同本模块的命令串行），宿主取它要拿认证锁 */
    cc_mutex_lock(&fr->mu);
    if (ok) {
        own_locked(fr, sess);
        blocked_free(fr->b, fr->nb);
        fr->b = b;
        fr->nb = nb;
        b = NULL;
        fr->b_loaded = true;
        fr->b_loaded_ms = wall_ms();
        fr->b_trunc = cut;
    }
    cc_mutex_unlock(&fr->mu);
    if (!ok) {
        blocked_free(b, nb);
        CANCELLED(fr, req);
        return;
    }
    emit_blocked(fr, NULL, 0);
    char buf[96];
    snprintf(buf, sizeof buf, "{\"count\":%zu,\"total\":%lld,\"truncated\":%s}", nb, (long long)total,
             cut ? "true" : "false");
    done(fr, req, dups(buf));
}

static void run_block(cc_fr *fr, cc_req req, const char *uid, int block, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(fr, sess)) {
        CANCELLED(fr, req);
        return;
    }
    cc_api_result r;
    int rc;
    if (block) {
        char body[ID_MAX + 24];
        snprintf(body, sizeof body, "{\"user_id\":\"%s\"}", uid);
        rc = call(fr, "POST", "/users/blocked", NULL, 0, body, cancel, &r);
    } else {
        char path[ID_MAX + 24];
        snprintf(path, sizeof path, "/users/blocked/%s", uid);
        rc = call(fr, "DELETE", path, NULL, 0, NULL, cancel, &r);
        if (rc != 0 && r.status == 404 && sess_ok(fr, sess)) { /* 本来就没拉黑：缓存跟上 */
            cc_mutex_lock(&fr->mu);
            size_t before = fr->nb;
            if (fr->sess == sess) blocked_remove(fr, uid);
            bool ch = fr->nb != before;
            cc_mutex_unlock(&fr->mu);
            if (ch) emit_blocked(fr, uid, 0);
        }
    }
    if (!after(fr, req, sess, rc, &r)) return;
    cc_api_result_free(&r);
    bool reload = false;
    cc_mutex_lock(&fr->mu);
    if (fr->sess == sess && fr->b_loaded) {
        blocked_remove(fr, uid);
        if (block) {
            const friend_e *fe = friend_find(fr, uid);
            reload = fe == NULL; /* 不是好友：本地没有名字与头像，先占位再整表重取 */
            cj_doc *d = fe ? cj_read(fe->json, strlen(fe->json), NULL) : NULL;
            const cj_val *v = cj_doc_get_root(d);
            char at[32];
            time_t t = time(NULL);
            struct tm tmv;
#ifdef _WIN32
            gmtime_s(&tmv, &t);
#else
            gmtime_r(&t, &tmv);
#endif
            strftime(at, sizeof at, "%Y-%m-%dT%H:%M:%SZ", &tmv);
            char *j = blocked_item(uid, jstr(v, "username"), jstr(v, "nickname"), jstr(v, "avatar_url"),
                                   jstr(v, "signature"), at);
            cj_doc_free(d);
            blocked_e *nbp = j ? realloc(fr->b, (fr->nb + 1) * sizeof *fr->b) : NULL;
            char *u = nbp ? dups(uid) : NULL;
            if (nbp) fr->b = nbp;
            if (nbp && u) {
                memmove(&fr->b[1], &fr->b[0], fr->nb * sizeof *fr->b); /* 最新的在前（服务端按拉黑时间倒序） */
                fr->b[0].uid = u;
                fr->b[0].json = j;
                fr->nb++;
            } else {
                free(u);
                free(j);
            }
        }
    }
    cc_mutex_unlock(&fr->mu);
    emit_blocked(fr, uid, block);
    if (reload && !fr->h.enqueue(fr->h.ctx, CC_FR_CMD_BLOCKED, NULL, 0, sess))
        cc_log(CC_LOG_WARN, TAG, "blocked reload: out of memory");
    char buf[ID_MAX + 48];
    snprintf(buf, sizeof buf, "{\"user_id\":\"%s\",\"blocked\":%s}", uid, block ? "true" : "false");
    done(fr, req, dups(buf));
}

/* ---------------------------------------------------------------- 二维码 */

/* {"token","created_at","url","qr_content"}（malloc）；缺令牌或内容返回 NULL，*bad 为 true */
static char *qr_json(const cj_val *v, bool *bad) {
    const char *tok = jstr(v, "token"), *content = jstr(v, "qr_content");
    *bad = !tok || !*tok || !content || !*content;
    if (*bad) return NULL;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "token");
    cj_w_str(&w, tok);
    cj_w_key(&w, "created_at");
    cj_w_str(&w, jstr(v, "created_at"));
    cj_w_key(&w, "url");
    cj_w_str(&w, jstr(v, "url"));
    cj_w_key(&w, "qr_content");
    cj_w_str(&w, content);
    cj_w_obj_end(&w);
    return cj_w_finish(&w, NULL);
}

/* 换上新的二维码（p 复制）并推 CC_EV_MY_QR；会话不符不动 */
static void qr_store(cc_fr *fr, uint64_t sess, const char *p) {
    char *keep = dups(p);
    bool live = sess_ok(fr, sess), ch = false;
    cc_mutex_lock(&fr->mu);
    if (live && keep) {
        own_locked(fr, sess);
        ch = !fr->qr || strcmp(fr->qr, keep) != 0;
        free(fr->qr);
        fr->qr = keep;
        keep = NULL;
    }
    cc_mutex_unlock(&fr->mu);
    free(keep);
    if (ch) emit(fr, CC_EV_MY_QR, 0, dups(p));
}

static void run_qr(cc_fr *fr, cc_req req, int reset, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(fr, sess)) {
        CANCELLED(fr, req);
        return;
    }
    cc_api_result r;
    int rc = reset ? call(fr, "POST", "/users/me/qr-token/reset", NULL, 0, NULL, cancel, &r)
                   : call(fr, NULL, "/users/me/qr-token", NULL, 0, NULL, cancel, &r);
    if (!after(fr, req, sess, rc, &r)) return;
    bool bad = false;
    char *p = qr_json(r.payload, &bad);
    cc_api_result_free(&r);
    if (bad || !p) { /* 内部重取（req 0，WS 重连后）失败不报终态 */
        if (req && bad) fr->h.fail_local(fr->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "二维码响应格式不对");
        else if (req) fr->h.fail_local(fr->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
        free(p);
        return;
    }
    qr_store(fr, sess, p);
    done(fr, req, p);
}

static void run_qr_card(cc_fr *fr, cc_req req, const char *token, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(fr, sess)) {
        CANCELLED(fr, req);
        return;
    }
    char path[ID_MAX + 32];
    snprintf(path, sizeof path, "/users/qr/%s/card", token);
    cc_api_result r;
    int rc = call(fr, NULL, path, NULL, 0, NULL, cancel, &r);
    if (!after(fr, req, sess, rc, &r)) return;
    const char *id = jstr(r.payload, "id");
    if (!cj_is_obj(r.payload) || !id_ok(id)) {
        cc_api_result_free(&r);
        fr->h.fail_local(fr->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "名片响应格式不对");
        return;
    }
    const cj_val *c = r.payload;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "user_id");
    cj_w_str(&w, id);
    cj_w_key(&w, "username");
    cj_w_str(&w, jstr(c, "username") ? jstr(c, "username") : id);
    cj_w_key(&w, "nickname");
    cj_w_str(&w, jstr(c, "nickname"));
    w_display(&w, NULL, jstr(c, "nickname"), jstr(c, "username") ? jstr(c, "username") : id);
    cj_w_key(&w, "avatar_url");
    cj_w_str(&w, jstr(c, "avatar_url"));
    cj_w_key(&w, "is_friend");
    cj_w_bool(&w, jbool(c, "is_friend"));
    cj_w_key(&w, "is_self");
    cj_w_bool(&w, jbool(c, "is_self"));
    bool pend = jbool(c, "has_pending_request");
    const char *dir = jstr(c, "pending_direction");
    cj_w_key(&w, "pending_direction"); /* 同 iOS UserCard：没有待处理申请为 null，其余非 incoming 都按 outgoing */
    cj_w_str(&w, !pend ? NULL : dir && !strcmp(dir, "incoming") ? "incoming" : "outgoing");
    cj_w_key(&w, "account_deleted");
    cj_w_bool(&w, jbool(c, "account_deleted"));
    cj_w_obj_end(&w);
    cc_api_result_free(&r);
    char *p = cj_w_finish(&w, NULL);
    if (!p) {
        fr->h.fail_local(fr->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
        return;
    }
    done(fr, req, p);
}

/* ---------------------------------------------------------------- 举报 */

static void sha_hex(const void *data, size_t n, char out[65]) {
    static const char hx[] = "0123456789abcdef";
    uint8_t d[32];
    cc_sha256(data, n, d);
    for (int i = 0; i < 32; i++) {
        out[i * 2] = hx[d[i] >> 4];
        out[i * 2 + 1] = hx[d[i] & 15];
    }
    out[64] = 0;
}

/* 截图阶段的本地失败：同服务端失败一样带 stage 与 index（事件 code 为 CC_ERR_*） */
static void fail_stage(cc_fr *fr, cc_req req, int fail, int code, const char *msg, const char *ext) {
    cc_api_result x;
    memset(&x, 0, sizeof x);
    x.fail = fail;
    x.net_err = code;
    snprintf(x.message, sizeof x.message, "%s", msg);
    fr->h.emit_fail(fr->h.ctx, req, &x, ext);
}

/* 一张截图：签名 → PUT → 提交。0 成功（*key malloc），-1 失败（已报错） */
static int upload_shot(cc_fr *fr, cc_req req, uint64_t sess, size_t idx, const char *path, cc_net_cancel *cancel,
                       char **key) {
    *key = NULL;
    char ext[160];
    const char *mime = cc_at_mime_of(path);
    uint64_t size = 0;
    int64_t mt = 0;
    snprintf(ext, sizeof ext, "\"stage\":\"prepare\",\"index\":%zu", idx);
    if (cc_path_stat(path, &size, &mt) != 0) {
        fail_stage(fr, req, CC_FAIL_UNKNOWN, CC_ERR_IO, "截图不存在", ext);
        return -1;
    }
    if (!mime || strncmp(mime, "image/", 6) != 0) {
        fail_stage(fr, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "举报截图只支持图片", ext);
        return -1;
    }
    if (!size || size > FR_REPORT_SHOT_MAX_BYTES) {
        fail_stage(fr, req, CC_FAIL_UNKNOWN, CC_ERR_TOO_BIG, "截图太大（最大 10 MB）", ext);
        return -1;
    }
    char *data = NULL;
    size_t len = 0;
    char sha[65];
    if (cc_file_read_all(path, FR_REPORT_SHOT_MAX_BYTES, &data, &len) != 0 || len != size) {
        free(data);
        fail_stage(fr, req, CC_FAIL_UNKNOWN, CC_ERR_IO, "截图读取失败", ext);
        return -1;
    }
    sha_hex(data, len, sha);
    const char *slash = strrchr(path, '/');
#ifdef _WIN32
    const char *bs = strrchr(path, '\\');
    if (bs && (!slash || bs > slash)) slash = bs;
#endif
    const char *name = slash ? slash + 1 : path;
    int rc = -1;
    for (int attempt = 0; attempt < 2; attempt++) {
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "filename");
        cj_w_str(&w, name);
        cj_w_key(&w, "content_type");
        cj_w_str(&w, mime);
        cj_w_key(&w, "file_size");
        cj_w_int(&w, (int64_t)len);
        cj_w_key(&w, "hash_value");
        cj_w_str(&w, sha);
        cj_w_key(&w, "hash_alg");
        cj_w_int(&w, 2);
        cj_w_obj_end(&w);
        char *body = cj_w_finish(&w, NULL);
        cc_api_result r;
        bool nobody = !body;
        int src = body ? call(fr, "POST", "/reports/attachments/signature", NULL, 0, body, cancel, &r) : -1;
        free(body);
        if (nobody) {
            fr->h.fail_local(fr->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
            break;
        }
        if (!sess_ok(fr, sess)) {
            cc_api_result_free(&r);
            CANCELLED(fr, req);
            break;
        }
        snprintf(ext, sizeof ext, "\"stage\":\"sign\",\"index\":%zu", idx);
        if (src != 0) {
            fr->h.emit_fail(fr->h.ctx, req, &r, ext);
            cc_api_result_free(&r);
            break;
        }
        const char *k = jstr(r.payload, "key");
        cc_xfer_sig sig;
        memset(&sig, 0, sizeof sig);
        if (!k || !*k || cc_xfer_sig_parse(cj_obj_get(r.payload, "signature"), &sig) != 0) {
            cc_xfer_sig_free(&sig);
            cc_api_result_free(&r);
            fail_stage(fr, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "截图签名响应格式不对", ext);
            break;
        }
        char *kk = dups(k);
        cc_api_result_free(&r);
        if (!kk) {
            cc_xfer_sig_free(&sig);
            fail_stage(fr, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足", ext);
            break;
        }
        cc_xfer_put_job job;
        memset(&job, 0, sizeof job);
        job.sig = &sig;
        job.content_type = mime;
        job.data = data;
        job.len = len;
        job.cancel = cancel;
        cc_xfer_result xr;
        memset(&xr, 0, sizeof xr);
        int prc = cc_xfer_put(fr->h.net(fr->h.ctx), &job, &xr);
        cc_xfer_sig_free(&sig);
        if (prc == CC_ERR_EXPIRED && attempt == 0) { /* 签名过期：重签一次 */
            free(kk);
            continue;
        }
        if (prc != 0) {
            free(kk);
            if (cc_net_cancel_fired(cancel) || prc == CC_ERR_ABORTED) {
                fr->h.fail_local(fr->h.ctx, req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "已取消");
            } else {
                cc_api_result x;
                memset(&x, 0, sizeof x);
                x.fail = xr.net_err ? CC_FAIL_OFFLINE : CC_FAIL_SERVER;
                x.status = xr.status;
                x.net_err = xr.net_err;
                snprintf(x.message, sizeof x.message, "%s", xr.error[0] ? xr.error : "截图上传失败");
                snprintf(ext, sizeof ext, "\"stage\":\"upload\",\"index\":%zu", idx);
                fr->h.emit_fail(fr->h.ctx, req, &x, ext);
            }
            break;
        }
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "key");
        cj_w_str(&w, kk);
        cj_w_key(&w, "hash_value");
        cj_w_str(&w, sha);
        cj_w_key(&w, "hash_alg");
        cj_w_int(&w, 2);
        cj_w_key(&w, "file_size");
        cj_w_int(&w, (int64_t)len);
        cj_w_obj_end(&w);
        body = cj_w_finish(&w, NULL);
        nobody = !body;
        int crc = body ? call(fr, "POST", "/reports/attachments/commit", NULL, 0, body, cancel, &r) : -1;
        free(body);
        if (nobody) {
            free(kk);
            fr->h.fail_local(fr->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
            break;
        }
        if (!sess_ok(fr, sess)) {
            free(kk);
            cc_api_result_free(&r);
            CANCELLED(fr, req);
            break;
        }
        if (crc != 0) {
            free(kk);
            snprintf(ext, sizeof ext, "\"stage\":\"commit\",\"index\":%zu", idx);
            fr->h.emit_fail(fr->h.ctx, req, &r, ext);
            cc_api_result_free(&r);
            break;
        }
        cc_api_result_free(&r);
        *key = kk;
        rc = 0;
        break;
    }
    free(data);
    return rc;
}

/* c = {"target_type","target_id","room_id"?,"reason"?,"content","shots":[路径],"include_recent_messages",
 *      "snapshot"?:{"text","message_type"}}（core.c 已校验） */
static void run_report(cc_fr *fr, cc_req req, const char *in, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(fr, sess)) {
        CANCELLED(fr, req);
        return;
    }
    cj_doc *d = in ? cj_read(in, strlen(in), NULL) : NULL;
    const cj_val *v = cj_doc_get_root(d);
    const char *tt = jstr(v, "target_type");
    if (!cj_is_obj(v) || !tt) {
        cj_doc_free(d);
        fr->h.fail_local(fr->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "举报参数不对");
        return;
    }
    const cj_val *shots = cj_obj_get(v, "shots");
    size_t ns = cj_arr_size(shots);
    bool inc = jbool(v, "include_recent_messages"), is_msg = !strcmp(tt, "message");
    /* 最近消息：E2EE / relay_only 时服务端没有明文，要客户端提交 context_messages（同 iOS ReportContextBuilder）；
     * 会话举报取该会话，其他取 room_id（用户举报没给时服务端用双方私聊，本机取不到） */
    int mode = 0;
    char *ctx = NULL;
    if (inc && fr->h.report_context)
        ctx = fr->h.report_context(fr->h.ctx, !strcmp(tt, "room") ? jstr(v, "target_id") : jstr(v, "room_id"), &mode);
    bool ctx_empty = !ctx || !strcmp(ctx, "[]");
    if (mode == 1 && !ns && !is_msg && ctx_empty) { /* 服务端会以“至少 1 张截图”拒绝：本地先拦下 */
        free(ctx);
        cj_doc_free(d);
        fr->h.fail_local(fr->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "加密或仅中转模式下没有可附带的最近消息：请至少附一张截图");
        return;
    }
    char **keys = ns ? calloc(ns, sizeof *keys) : NULL;
    if (ns && !keys) {
        free(ctx);
        cj_doc_free(d);
        fr->h.fail_local(fr->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
        return;
    }
    bool ok = true;
    for (size_t i = 0; i < ns && ok; i++) {
        if (cc_net_cancel_fired(cancel)) {
            fr->h.fail_local(fr->h.ctx, req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "已取消");
            ok = false;
            break;
        }
        ok = upload_shot(fr, req, sess, i, cj_get_str(cj_arr_get(shots, i)), cancel, &keys[i]) == 0;
    }
    char *body = NULL;
    if (ok) {
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "target_type");
        cj_w_str(&w, jstr(v, "target_type"));
        cj_w_key(&w, "target_id");
        cj_w_str(&w, jstr(v, "target_id"));
        cj_w_key(&w, "content");
        cj_w_str(&w, jstr(v, "content") ? jstr(v, "content") : "");
        cj_w_key(&w, "attachment_keys");
        cj_w_arr_begin(&w);
        for (size_t i = 0; i < ns; i++) cj_w_str(&w, keys[i]);
        cj_w_arr_end(&w);
        if (jstr(v, "room_id")) {
            cj_w_key(&w, "room_id");
            cj_w_str(&w, jstr(v, "room_id"));
        }
        if (jstr(v, "reason")) {
            cj_w_key(&w, "reason");
            cj_w_str(&w, jstr(v, "reason"));
        }
        const cj_val *snap = cj_obj_get(v, "snapshot");
        if (cj_is_obj(snap)) {
            cj_w_key(&w, "message_snapshot");
            cj_w_val(&w, snap);
        }
        cj_w_key(&w, "include_recent_messages");
        cj_w_bool(&w, inc);
        if (mode != 0 && !ctx_empty) { /* 非 E2EE 时服务端自取、忽略它，不必送 */
            cj_w_key(&w, "context_messages");
            cj_w_raw(&w, ctx, strlen(ctx));
        }
        cj_w_obj_end(&w);
        body = cj_w_finish(&w, NULL);
        if (!body) {
            fr->h.fail_local(fr->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
            ok = false;
        }
    }
    for (size_t i = 0; i < ns; i++) free(keys[i]);
    free(keys);
    free(ctx);
    cj_doc_free(d);
    if (!ok) {
        free(body);
        return;
    }
    cc_api_result r;
    int rc = call(fr, "POST", "/reports", NULL, 0, body, cancel, &r);
    free(body);
    if (!after(fr, req, sess, rc, &r)) return;
    const char *rid = jstr(r.payload, "report_id");
    char *p = NULL;
    if (cj_is_obj(r.payload)) {
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "report_id");
        cj_w_str(&w, rid);
        cj_w_key(&w, "message");
        cj_w_str(&w, jstr(r.payload, "message"));
        cj_w_key(&w, "screenshots");
        cj_w_int(&w, (int64_t)ns);
        cj_w_obj_end(&w);
        p = cj_w_finish(&w, NULL);
    }
    cc_api_result_free(&r);
    if (!p) {
        fr->h.fail_local(fr->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "举报响应格式不对");
        return;
    }
    done(fr, req, p);
}

/* ---------------------------------------------------------------- WS */

bool cc_fr_wants(int kind) {
    return kind == CC_WSE_FRIEND_REQUEST_UPDATE || kind == CC_WSE_FRIENDSHIP_DELETED || kind == CC_WSE_FRIEND_PROFILE_UPDATED ||
           kind == CC_WSE_USER_QR_TOKEN_UPDATE;
}

static void run_ws(cc_fr *fr, const char *text, int kind, uint64_t sess) {
    if (!sess_ok(fr, sess) || !text) return;
    cj_doc *d = cj_read(text, strlen(text), NULL);
    const cj_val *root = cj_doc_get_root(d);
    const cj_val *v = cj_obj_get(root, "data") && cj_is_obj(cj_obj_get(root, "data")) ? cj_obj_get(root, "data") : root;
    switch (kind) {
    case CC_WSE_FRIEND_REQUEST_UPDATE: {
        const cj_val *pc = cj_obj_get(v, "pending_count");
        cc_mutex_lock(&fr->mu);
        own_locked(fr, sess);
        if (cj_is_int(pc) && cj_get_sint(pc) >= 0) fr->pending = (int)(cj_get_sint(pc) > 1000000 ? 1000000 : cj_get_sint(pc));
        cc_mutex_unlock(&fr->mu);
        emit_requests(fr);
        queue_requests_reload(fr, sess); /* 打开过申请页：重读 */
        queue_friends_reload(fr, sess);  /* 对方接受后成为好友（同 iOS handleFriendRequestUpdate） */
        break;
    }
    case CC_WSE_FRIENDSHIP_DELETED: {
        const char *uid = jstr(v, "user_id");
        if (id_ok(uid)) drop_friend(fr, sess, uid);
        break;
    }
    case CC_WSE_FRIEND_PROFILE_UPDATED: {
        const char *uid = jstr(v, "user_id");
        if (!id_ok(uid)) break;
        bool ch = false;
        cc_mutex_lock(&fr->mu);
        friend_e *fe = fr->sess == sess ? friend_find(fr, uid) : NULL;
        if (fe) {
            /* 删号时服务端把用户名改成 deleted_<id> 占位推给好友（同 iOS isDeletedAccountPlaceholder） */
            bool del = jbool(v, "account_deleted") || cc_fr_deleted_placeholder(jstr(v, "username"));
            ovr o[5] = { { "username", jstr(v, "username"), jstr(v, "username") != NULL },
                         { "nickname", jstr(v, "nickname"), cj_obj_get(v, "nickname") != NULL },
                         { "avatar_url", jstr(v, "avatar_url"), cj_obj_get(v, "avatar_url") != NULL },
                         { "avatar_object_key", jstr(v, "avatar_object_key"), cj_obj_get(v, "avatar_object_key") != NULL },
                         { "account_deleted", NULL, del } };
            char *nj = friend_rewrite(fe->json, o, 5);
            if (nj && strcmp(nj, fe->json) != 0) {
                free(fe->json);
                fe->json = nj;
                nj = NULL;
                ch = true;
            }
            free(nj);
        }
        cc_mutex_unlock(&fr->mu);
        if (ch) {
            save_friends(fr, sess);
            emit_friends(fr);
        }
        break;
    }
    case CC_WSE_USER_QR_TOKEN_UPDATE: { /* 别的设备重置了二维码（同 iOS UserQRToken(event:)）：旧码已失效 */
        bool bad = false;
        char *p = qr_json(v, &bad);
        if (p) qr_store(fr, sess, p);
        free(p);
        break;
    }
    default: break;
    }
    cj_doc_free(d);
}

bool cc_fr_loaded(cc_fr *fr) {
    if (!fr) return false;
    cc_mutex_lock(&fr->mu);
    bool l = fr->f_src == 2 || fr->r_loaded || fr->b_loaded || fr->qr;
    cc_mutex_unlock(&fr->mu);
    return l;
}

static void run_reload(cc_fr *fr, uint64_t sess) {
    queue_friends_reload(fr, sess);
    queue_requests_reload(fr, sess);
    /* 拉黑不推送、二维码推送可能在断线期间丢了：加载过的也重取（内部命令，失败不报） */
    cc_mutex_lock(&fr->mu);
    bool b = fr->sess == sess && fr->b_loaded, q = fr->sess == sess && fr->qr;
    cc_mutex_unlock(&fr->mu);
    if (b && !fr->h.enqueue(fr->h.ctx, CC_FR_CMD_BLOCKED, NULL, 0, sess)) cc_log(CC_LOG_WARN, TAG, "blocked reload: out of memory");
    if (q && !fr->h.enqueue(fr->h.ctx, CC_FR_CMD_QR, NULL, 0, sess)) cc_log(CC_LOG_WARN, TAG, "qr reload: out of memory");
}

void cc_fr_run(cc_fr *fr, int kind, cc_req req, const char *a, const char *c, int code, uint64_t sess,
               cc_net_cancel *cancel) {
    switch (kind) {
    case CC_FR_CMD_FRIENDS: run_friends(fr, req, sess, cancel); break;
    case CC_FR_CMD_SEARCH: run_search(fr, req, a, code, sess, cancel); break;
    case CC_FR_CMD_REQUESTS: run_requests(fr, req, sess, cancel); break;
    case CC_FR_CMD_REQ_SEND: run_req_send(fr, req, a, c, sess, cancel); break;
    case CC_FR_CMD_REQ_RESPOND:
    case CC_FR_CMD_REQ_WITHDRAW: run_req_act(fr, req, kind, a, code, sess, cancel); break;
    case CC_FR_CMD_REMARK: run_remark(fr, req, a, c, sess, cancel); break;
    case CC_FR_CMD_DELETE: run_delete(fr, req, a, sess, cancel); break;
    case CC_FR_CMD_CHAT: run_chat(fr, req, a, sess, cancel); break;
    case CC_FR_CMD_BLOCKED: run_blocked(fr, req, sess, cancel); break;
    case CC_FR_CMD_BLOCK: run_block(fr, req, a, code, sess, cancel); break;
    case CC_FR_CMD_QR: run_qr(fr, req, code, sess, cancel); break;
    case CC_FR_CMD_QR_CARD: run_qr_card(fr, req, a, sess, cancel); break;
    case CC_FR_CMD_REPORT: run_report(fr, req, c, sess, cancel); break;
    case CC_FR_CMD_WS: run_ws(fr, a, code, sess); break;
    case CC_FR_CMD_RELOAD: run_reload(fr, sess); break;
    default:
        if (req) fr->h.fail_local(fr->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "未知命令");
        break;
    }
}

/* ---------------------------------------------------------------- 读接口（任意线程） */

int cc_fr_friends_get(cc_fr *fr, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    if (!fr || !buf || !cap) return CC_ERR_INVALID;
    cc_mutex_lock(&fr->mu);
    char *s = fr->f_src ? friends_json_locked(fr) : NULL;
    bool have = fr->f_src != 0;
    cc_mutex_unlock(&fr->mu);
    if (!have) return 0;
    if (!s) return CC_ERR_NOMEM;
    int rc = copy_out(s, buf, cap);
    free(s);
    return rc;
}

int cc_fr_friend_get(cc_fr *fr, const char *uid, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    if (!fr || !uid || !buf || !cap) return CC_ERR_INVALID;
    cc_mutex_lock(&fr->mu);
    const friend_e *fe = friend_find(fr, uid);
    int rc = fe ? copy_out(fe->json, buf, cap) : 0;
    cc_mutex_unlock(&fr->mu);
    return rc;
}

int cc_fr_is_friend(cc_fr *fr, const char *uid) {
    if (!fr || !uid) return -1;
    cc_mutex_lock(&fr->mu);
    int r = !fr->f_src ? -1 : friend_find(fr, uid) ? 1 : 0;
    cc_mutex_unlock(&fr->mu);
    return r;
}

char *cc_fr_remark(cc_fr *fr, const char *uid, bool *known) {
    if (known) *known = false;
    if (!fr || !uid) return NULL;
    cc_mutex_lock(&fr->mu);
    const friend_e *fe = friend_find(fr, uid);
    char *r = fe && fe->remark ? dups(fe->remark) : NULL;
    if (known) *known = fe != NULL;
    cc_mutex_unlock(&fr->mu);
    return r;
}

int cc_fr_requests_get(cc_fr *fr, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    if (!fr || !buf || !cap) return CC_ERR_INVALID;
    cc_mutex_lock(&fr->mu);
    char *s = NULL;
    bool have = fr->r_loaded;
    if (have) {
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "loaded_at_ms");
        cj_w_int(&w, fr->r_loaded_ms);
        cj_w_key(&w, "pending_incoming");
        cj_w_int(&w, fr->pending);
        cj_w_key(&w, "truncated");
        cj_w_bool(&w, fr->r_trunc);
        cj_w_key(&w, "incoming");
        cj_w_arr_begin(&w);
        for (size_t i = 0; i < fr->nin; i++) cj_w_raw(&w, fr->in[i].json, strlen(fr->in[i].json));
        cj_w_arr_end(&w);
        cj_w_key(&w, "outgoing");
        cj_w_arr_begin(&w);
        for (size_t i = 0; i < fr->nout; i++) cj_w_raw(&w, fr->out[i].json, strlen(fr->out[i].json));
        cj_w_arr_end(&w);
        cj_w_key(&w, "history");
        cj_w_arr_begin(&w);
        for (size_t i = 0; i < fr->nhist; i++) cj_w_raw(&w, fr->hist[i].json, strlen(fr->hist[i].json));
        cj_w_arr_end(&w);
        cj_w_obj_end(&w);
        s = cj_w_finish(&w, NULL);
    }
    cc_mutex_unlock(&fr->mu);
    if (!have) return 0;
    if (!s) return CC_ERR_NOMEM;
    int rc = copy_out(s, buf, cap);
    free(s);
    return rc;
}

int cc_fr_pending(cc_fr *fr) {
    if (!fr) return -1;
    cc_mutex_lock(&fr->mu);
    int p = fr->pending;
    cc_mutex_unlock(&fr->mu);
    return p;
}

int cc_fr_blocked_get(cc_fr *fr, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    if (!fr || !buf || !cap) return CC_ERR_INVALID;
    cc_mutex_lock(&fr->mu);
    char *s = NULL;
    bool have = fr->b_loaded;
    if (have) {
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "loaded_at_ms");
        cj_w_int(&w, fr->b_loaded_ms);
        cj_w_key(&w, "truncated");
        cj_w_bool(&w, fr->b_trunc);
        cj_w_key(&w, "items");
        cj_w_arr_begin(&w);
        for (size_t i = 0; i < fr->nb; i++) cj_w_raw(&w, fr->b[i].json, strlen(fr->b[i].json));
        cj_w_arr_end(&w);
        cj_w_obj_end(&w);
        s = cj_w_finish(&w, NULL);
    }
    cc_mutex_unlock(&fr->mu);
    if (!have) return 0;
    if (!s) return CC_ERR_NOMEM;
    int rc = copy_out(s, buf, cap);
    free(s);
    return rc;
}

int cc_fr_is_blocked(cc_fr *fr, const char *uid) {
    if (!fr || !uid) return -1;
    cc_mutex_lock(&fr->mu);
    int r = -1;
    if (fr->b_loaded) {
        r = 0;
        for (size_t i = 0; i < fr->nb && !r; i++) r = !strcmp(fr->b[i].uid, uid);
    }
    cc_mutex_unlock(&fr->mu);
    return r;
}

int cc_fr_qr_get(cc_fr *fr, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    if (!fr || !buf || !cap) return CC_ERR_INVALID;
    cc_mutex_lock(&fr->mu);
    int rc = fr->qr ? copy_out(fr->qr, buf, cap) : 0;
    cc_mutex_unlock(&fr->mu);
    return rc;
}
