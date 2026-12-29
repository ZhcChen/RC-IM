/* 群管理（合同与缓存策略见 groups.h）。 */
#include "groups.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "attach.h"
#include "crypto.h"
#include "fileio.h"
#include "imgcodec.h"
#include "json.h"
#include "log.h"
#include "thread.h"
#include "transfer.h"
#include "utf8.h"

#define TAG "groups"
#ifdef _WIN32
#define PATH_SEP "\\"
#else
#define PATH_SEP "/"
#endif
#define ID_MAX 128
#define GONE_SET_MAX 16
#define GONE_DEDUP_MS 10000u

/* ---------------------------------------------------------------- 结构 */

typedef struct {
    char *id;
    char *json; /* 列表项（见 group_item） */
} group_e;

struct cc_gp {
    cc_gp_host h;
    cc_mutex mu;
    uint64_t sess;
    uint64_t floor; /* 复位时的会话代次：比它小的会话一律已过期（复位后 sess 为 0，不能靠它挡旧会话认主） */
    /* 我的群 */
    group_e *g;
    size_t ng;
    bool g_loaded;
    int64_t g_loaded_ms;
    bool g_trunc;
    bool g_reload_queued;
    /* 收到的群邀请（待处理） */
    group_e *inv;
    size_t ni;
    bool i_loaded;
    bool i_trunc;
    bool i_reload_queued;
    /* 最近推过 CC_EV_GROUP_REMOVED 的群（本机退群 / 解散后服务端事件还会再来一次）：同一群在 GONE_DEDUP_MS 内、
     * 期间没重新出现在我的群里或收到本人入群，就不再重复推 */
    struct {
        char id[ID_MAX + 1];
        uint64_t at;
    } gone_set[GONE_SET_MAX];
    size_t gone_next;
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

/* id 比较不分大小写（服务端 UUID 有大写也有小写） */
static bool id_eq(const char *a, const char *b) {
    for (; *a && *b; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x = (char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = (char)(y - 'A' + 'a');
        if (x != y) return false;
    }
    return *a == *b;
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

char *cc_gp_text_norm(const char *s, size_t max_cp, bool *too_long) {
    if (too_long) *too_long = false;
    if (!s) return NULL;
    size_t len = 0, off = cc_utf8_trim_space(s, strlen(s), &len);
    if (!len) return NULL;
    size_t o = 0, cp = 0;
    while (o < len) {
        size_t k = cc_utf8_seq_len((const uint8_t *)s + off + o, len - o);
        o += k ? k : 1;
        cp++;
    }
    if (cp > max_cp) { /* 超长不截：调用方按参数不合法处理（不静默少存） */
        if (too_long) *too_long = true;
        return NULL;
    }
    char *d = malloc(len + 1);
    if (!d) return NULL;
    memcpy(d, s + off, len);
    d[len] = 0;
    return d;
}

static void groups_free(group_e *g, size_t n) {
    for (size_t i = 0; i < n; i++) {
        free(g[i].id);
        free(g[i].json);
    }
    free(g);
}

static void reset_locked(cc_gp *gp) {
    groups_free(gp->g, gp->ng);
    gp->g = NULL;
    gp->ng = 0;
    gp->g_loaded = false;
    gp->g_loaded_ms = 0;
    gp->g_trunc = false;
    gp->g_reload_queued = false;
    groups_free(gp->inv, gp->ni);
    gp->inv = NULL;
    gp->ni = 0;
    gp->i_loaded = false;
    gp->i_trunc = false;
    gp->i_reload_queued = false;
    memset(gp->gone_set, 0, sizeof gp->gone_set);
    gp->gone_next = 0;
    gp->sess = 0;
}

/* 本模块已归另一个会话（锁外的 sess_ok 之后会话又换了，新会话已经用过本模块）：sess 这一代的结果不能再写进来 */
static bool stale_locked(const cc_gp *gp, uint64_t sess) { return sess < gp->floor || (gp->sess != 0 && gp->sess != sess); }

static void own_locked(cc_gp *gp, uint64_t sess) {
    if (gp->sess != sess) {
        reset_locked(gp);
        gp->sess = sess;
    }
}

/* 群 ID 不分大小写比（目录、WS、本机操作的大小写可能不一致） */
static group_e *group_find(cc_gp *gp, const char *id) {
    for (size_t i = 0; i < gp->ng; i++)
        if (id_eq(gp->g[i].id, id)) return &gp->g[i];
    return NULL;
}

static bool group_remove(cc_gp *gp, const char *id) {
    for (size_t i = 0; i < gp->ng; i++)
        if (id_eq(gp->g[i].id, id)) {
            free(gp->g[i].id);
            free(gp->g[i].json);
            memmove(&gp->g[i], &gp->g[i + 1], (gp->ng - i - 1) * sizeof *gp->g);
            gp->ng--;
            return true;
        }
    return false;
}

/* ---------------------------------------------------------------- 生命周期 */

cc_gp *cc_gp_new(const cc_gp_host *h) {
    cc_gp *gp = calloc(1, sizeof *gp);
    if (!gp) return NULL;
    gp->h = *h;
    cc_mutex_init(&gp->mu);
    return gp;
}

void cc_gp_free(cc_gp *gp) {
    if (!gp) return;
    reset_locked(gp);
    cc_mutex_destroy(&gp->mu);
    free(gp);
}

void cc_gp_reset(cc_gp *gp, uint64_t floor) {
    if (!gp) return;
    cc_mutex_lock(&gp->mu);
    reset_locked(gp);
    if (floor > gp->floor) gp->floor = floor;
    cc_mutex_unlock(&gp->mu);
}

static bool sess_ok(cc_gp *gp, uint64_t sess) { return sess && gp->h.session(gp->h.ctx, NULL, 0) == sess; }

#define CANCELLED(gp, req)                                                                                 \
    do {                                                                                                   \
        if (req) (gp)->h.fail_local((gp)->h.ctx, (req), CC_FAIL_CANCELLED, CC_ERR_ABORTED, "会话已变化"); \
    } while (0)

static int call(cc_gp *gp, const char *method, const char *path, const cc_api_kv *qv, size_t nq, const char *body,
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
    return gp->h.call(gp->h.ctx, &q, r);
}

static void emit(cc_gp *gp, uint32_t kind, char *payload) { gp->h.emit(gp->h.ctx, kind, 0, 0, NULL, payload); }

static void done(cc_gp *gp, cc_req req, char *payload) {
    if (req) gp->h.emit(gp->h.ctx, CC_EV_DONE, req, 0, NULL, payload ? payload : dups("{}"));
    else free(payload);
}

static void fail_nomem(cc_gp *gp, cc_req req) {
    if (req) gp->h.fail_local(gp->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
}

static void fail_decoding(cc_gp *gp, cc_req req, const char *msg) {
    if (req) gp->h.fail_local(gp->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, msg);
}

/* 请求后的统一收尾：会话变了 → 取消；失败 → 报错（内部命令只记日志）。返回 true 表示继续处理成功结果 */
static bool after(cc_gp *gp, cc_req req, uint64_t sess, int rc, cc_api_result *r) {
    if (!sess_ok(gp, sess)) {
        cc_api_result_free(r);
        CANCELLED(gp, req);
        return false;
    }
    if (rc != 0) {
        if (req) gp->h.emit_fail(gp->h.ctx, req, r, NULL);
        else cc_log(CC_LOG_WARN, TAG, "internal request failed status=%ld", r->status);
        cc_api_result_free(r);
        return false;
    }
    return true;
}

/* 带正文的请求：正文内存不足时报错并返回 false（r 未用） */
static bool call_body(cc_gp *gp, cc_req req, const char *method, const char *path, char *body, cc_net_cancel *cancel,
                      cc_api_result *r, int *rc) {
    if (!body) {
        fail_nomem(gp, req);
        return false;
    }
    *rc = call(gp, method, path, NULL, 0, body, cancel, r);
    free(body);
    return true;
}

static void emit_groups(cc_gp *gp) {
    cc_mutex_lock(&gp->mu);
    char buf[96];
    snprintf(buf, sizeof buf, "{\"count\":%zu,\"truncated\":%s}", gp->ng, gp->g_trunc ? "true" : "false");
    cc_mutex_unlock(&gp->mu);
    emit(gp, CC_EV_MY_GROUPS, dups(buf));
}

/* 记一次“已移除”；同一群 GONE_DEDUP_MS 内已记过返回 false（不再推）。调用方持锁 */
static bool gone_mark_locked(cc_gp *gp, const char *room) {
    uint64_t now = cc_now_ms();
    for (size_t i = 0; i < GONE_SET_MAX; i++)
        if (gp->gone_set[i].id[0] && id_eq(gp->gone_set[i].id, room)) {
            if (now - gp->gone_set[i].at < GONE_DEDUP_MS) return false;
            gp->gone_set[i].at = now;
            return true;
        }
    snprintf(gp->gone_set[gp->gone_next].id, sizeof gp->gone_set[0].id, "%s", room);
    gp->gone_set[gp->gone_next].at = now;
    gp->gone_next = (gp->gone_next + 1) % GONE_SET_MAX;
    return true;
}

/* 群重新出现（我的群重拉里有它、本人入群事件）：清掉去重记录，之后再被移出照常推。调用方持锁 */
static void gone_clear_locked(cc_gp *gp, const char *room) {
    for (size_t i = 0; i < GONE_SET_MAX; i++)
        if (gp->gone_set[i].id[0] && id_eq(gp->gone_set[i].id, room)) gp->gone_set[i].id[0] = 0;
}

static void emit_removed(cc_gp *gp, const char *room, const char *reason) {
    char buf[ID_MAX + 64];
    snprintf(buf, sizeof buf, "{\"room_id\":\"%s\",\"reason\":\"%s\"}", room, reason);
    emit(gp, CC_EV_GROUP_REMOVED, dups(buf));
}

static void queue_groups_reload(cc_gp *gp, uint64_t sess) {
    cc_mutex_lock(&gp->mu);
    bool q = gp->sess == sess && gp->g_loaded && !gp->g_reload_queued;
    if (q) gp->g_reload_queued = true;
    cc_mutex_unlock(&gp->mu);
    if (q && !gp->h.enqueue(gp->h.ctx, CC_GP_CMD_MY, NULL, 0, sess)) {
        cc_mutex_lock(&gp->mu);
        gp->g_reload_queued = false;
        cc_mutex_unlock(&gp->mu);
    }
}

static void sync(cc_gp *gp, const char *room, int what, uint64_t sess) {
    if (gp->h.sync) gp->h.sync(gp->h.ctx, room, what, sess);
}

/* 本人已不在群里（退群、解散、被移出）：我的群删掉，推 CC_EV_GROUP_REMOVED。本机操作（local）时 profile / 会话列表
 * 经宿主联动（他端或服务端推送的事件，profile 与会话列表自己也收到，不再重复） */
static void gone(cc_gp *gp, const char *room, const char *reason, bool local, uint64_t sess) {
    if (!sess_ok(gp, sess)) return; /* 锁外查（宿主取会话要拿认证锁）；会话已换：旧会话的移除不推给新会话 */
    cc_mutex_lock(&gp->mu);
    if (stale_locked(gp, sess)) { /* 锁外查过之后会话又换了、新会话已占用本模块：不 reset，免得清掉新会话的数据 */
        cc_mutex_unlock(&gp->mu);
        return;
    }
    own_locked(gp, sess); /* 没加载过任何表时也要换主，去重记录才归本会话 */
    bool ch = group_remove(gp, room);
    bool first = gone_mark_locked(gp, room);
    cc_mutex_unlock(&gp->mu);
    if (ch) emit_groups(gp);
    if (first) emit_removed(gp, room, reason);
    if (local) sync(gp, room, !strcmp(reason, "dissolved") ? CC_GP_SYNC_DISSOLVED : CC_GP_SYNC_LEFT, sess);
}

/* ---------------------------------------------------------------- 我的群 */

/* 列表项：{"room_id","name","description"|null,"avatar_url"|null,"avatar_object_key"|null,"member_count","is_favorited",
 * "favorited_at"|null} */
static char *group_item(const char *id, const char *name, const char *desc, const char *av, const char *ak, int64_t members,
                        bool fav, const char *fav_at) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, id);
    cj_w_key(&w, "name");
    cj_w_str(&w, name ? name : "");
    cj_w_key(&w, "description");
    cj_w_str(&w, desc);
    cj_w_key(&w, "avatar_url");
    cj_w_str(&w, av);
    cj_w_key(&w, "avatar_object_key");
    cj_w_str(&w, ak);
    cj_w_key(&w, "member_count");
    cj_w_int(&w, members);
    cj_w_key(&w, "is_favorited");
    cj_w_bool(&w, fav);
    cj_w_key(&w, "favorited_at");
    cj_w_str(&w, fav_at);
    cj_w_obj_end(&w);
    return cj_w_finish(&w, NULL);
}

static char *dir_item(const cj_val *v) {
    return group_item(jstr(v, "room_id"), jstr(v, "name"), jstr(v, "description"), jstr(v, "avatar_url"),
                      jstr(v, "avatar_object_key"), cj_get_sint(cj_obj_get(v, "member_count")), jbool(v, "is_favorited"),
                      jstr(v, "favorited_at"));
}

/* 改列表项的若干字段（key 为 NULL 结尾；值 NULL 写 null）；set[i] 为 false 的不改 */
typedef struct {
    const char *key;
    const char *val;
    bool set;
} ovr;

static char *item_rewrite(const char *json, const ovr *o, size_t no, int64_t members) {
    cj_doc *d = cj_read(json, strlen(json), NULL);
    const cj_val *v = cj_doc_get_root(d);
    if (!cj_is_obj(v)) {
        cj_doc_free(d);
        return NULL;
    }
    const char *name = jstr(v, "name"), *desc = jstr(v, "description"), *av = jstr(v, "avatar_url"),
               *ak = jstr(v, "avatar_object_key");
    for (size_t i = 0; i < no; i++) {
        if (!o[i].set) continue;
        if (!strcmp(o[i].key, "name")) name = o[i].val ? o[i].val : name;
        else if (!strcmp(o[i].key, "description")) desc = o[i].val;
        else if (!strcmp(o[i].key, "avatar_url")) av = o[i].val;
        else if (!strcmp(o[i].key, "avatar_object_key")) ak = o[i].val;
    }
    char *r = group_item(jstr(v, "room_id"), name, desc, av, ak, members >= 0 ? members : cj_get_sint(cj_obj_get(v, "member_count")),
                         jbool(v, "is_favorited"), jstr(v, "favorited_at"));
    cj_doc_free(d);
    return r;
}

/* 改某个群的列表项（没加载或不在表里不改）；有变化推 CC_EV_MY_GROUPS */
static void group_patch(cc_gp *gp, uint64_t sess, const char *room, const ovr *o, size_t no, int64_t members) {
    bool ch = false;
    cc_mutex_lock(&gp->mu);
    group_e *e = gp->sess == sess ? group_find(gp, room) : NULL;
    if (e) {
        char *nj = item_rewrite(e->json, o, no, members);
        if (nj && strcmp(nj, e->json) != 0) {
            free(e->json);
            e->json = nj;
            nj = NULL;
            ch = true;
        }
        free(nj);
    }
    cc_mutex_unlock(&gp->mu);
    if (ch) emit_groups(gp);
}

static void run_my(cc_gp *gp, cc_req req, uint64_t sess, cc_net_cancel *cancel) {
    cc_mutex_lock(&gp->mu);
    if (gp->sess == sess) gp->g_reload_queued = false;
    cc_mutex_unlock(&gp->mu);
    if (!sess_ok(gp, sess)) {
        CANCELLED(gp, req);
        return;
    }
    cc_api_result r;
    int rc = call(gp, NULL, "/groups/directory", NULL, 0, NULL, cancel, &r);
    if (!after(gp, req, sess, rc, &r)) return;
    if (!cj_is_arr(r.payload)) {
        cc_api_result_free(&r);
        fail_decoding(gp, req, "我的群响应格式不对");
        return;
    }
    size_t n = cj_arr_size(r.payload), k = 0;
    bool trunc = n > GP_GROUPS_MAX; /* 超过上限：DONE、事件与列表里标出，不静默少显示 */
    if (trunc) {
        cc_log(CC_LOG_WARN, TAG, "groups %zu over limit %d, truncated", n, GP_GROUPS_MAX);
        n = GP_GROUPS_MAX;
    }
    group_e *g = n ? calloc(n, sizeof *g) : NULL;
    bool oom = n && !g;
    for (size_t i = 0; i < n && !oom; i++) {
        const cj_val *v = cj_arr_get(r.payload, i);
        const char *id = jstr(v, "room_id");
        if (!cj_is_obj(v) || !id_ok(id)) continue;
        bool dup = false;
        for (size_t j = 0; j < k && !dup; j++) dup = !strcmp(g[j].id, id);
        if (dup) continue;
        g[k].id = dups(id);
        g[k].json = dir_item(v);
        if (!g[k].id || !g[k].json) oom = true;
        k++;
    }
    cc_api_result_free(&r);
    if (oom) {
        groups_free(g, k);
        fail_nomem(gp, req);
        return;
    }
    bool ok = sess_ok(gp, sess); /* 锁外查：宿主取会话要拿认证锁 */
    cc_mutex_lock(&gp->mu);
    if (ok) {
        own_locked(gp, sess);
        groups_free(gp->g, gp->ng);
        gp->g = g;
        gp->ng = k;
        g = NULL;
        for (size_t i = 0; i < gp->ng; i++) gone_clear_locked(gp, gp->g[i].id); /* 又在群里了 */
        gp->g_loaded = true;
        gp->g_loaded_ms = wall_ms();
        gp->g_trunc = trunc;
    }
    cc_mutex_unlock(&gp->mu);
    if (!ok) {
        groups_free(g, k);
        CANCELLED(gp, req);
        return;
    }
    emit_groups(gp);
    char buf[96];
    snprintf(buf, sizeof buf, "{\"count\":%zu,\"truncated\":%s}", k, trunc ? "true" : "false");
    done(gp, req, dups(buf));
}

/* ---------------------------------------------------------------- 群头像 */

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

/* 头像失败的说明（不是服务端结果时 status 为 0） */
typedef struct {
    cc_api_result r; /* 服务端失败（has r.status 或 net_err）；本地失败 fail / net_err / message */
    char stage[16];  /* prepare | sign | upload | commit */
    bool cancelled;
} av_err;

static void av_local(av_err *e, const char *stage, int fail, int code, const char *msg) {
    memset(&e->r, 0, sizeof e->r);
    e->r.fail = fail;
    e->r.net_err = code;
    snprintf(e->r.message, sizeof e->r.message, "%s", msg);
    snprintf(e->stage, sizeof e->stage, "%s", stage);
}

/* 上传并提交群头像：0 成功（*url malloc，可能为 NULL），-1 失败（*e） */
static int avatar_upload(cc_gp *gp, uint64_t sess, const char *room, const char *path, cc_req tag, cc_net_cancel *cancel,
                         char **url, av_err *e) {
    *url = NULL;
    memset(e, 0, sizeof *e);
    const char *mime = cc_at_mime_of(path);
    uint64_t size = 0;
    int64_t mt = 0;
    if (cc_path_stat(path, &size, &mt) != 0) {
        av_local(e, "prepare", CC_FAIL_UNKNOWN, CC_ERR_IO, "头像文件不存在");
        return -1;
    }
    if (!mime || strncmp(mime, "image/", 6) != 0) {
        av_local(e, "prepare", CC_FAIL_UNKNOWN, CC_ERR_INVALID, "群头像只支持图片");
        return -1;
    }
    /* 压缩：长边 1024、JPEG 0.85（同 iOS）；压不了（平台不支持、格式不认识）照原图 */
    char tmpd[1024], dst[1200];
    dst[0] = 0;
    const char *up = path, *up_mime = mime;
    if (gp->h.tmp_dir && gp->h.tmp_dir(gp->h.ctx, tmpd, sizeof tmpd) && cc_path_mkdirs(tmpd) == 0) {
        snprintf(dst, sizeof dst, "%s" PATH_SEP "gp-avatar-%llu.img", tmpd, (unsigned long long)tag);
        cc_imgc_result res;
        memset(&res, 0, sizeof res);
        if (cc_imgc_compress_file(path, dst, GP_AVATAR_EDGE, GP_AVATAR_QUALITY, &res) == 0 && res.compressed) {
            up = dst;
            up_mime = res.png ? "image/png" : "image/jpeg";
        } else {
            cc_path_remove(dst);
            dst[0] = 0;
        }
    }
    int rc = -1;
    char *data = NULL;
    size_t len = 0;
    if (cc_path_stat(up, &size, &mt) != 0 || !size || size > GP_AVATAR_MAX_BYTES) {
        av_local(e, "prepare", CC_FAIL_UNKNOWN, size > GP_AVATAR_MAX_BYTES ? CC_ERR_TOO_BIG : CC_ERR_IO,
                 size > GP_AVATAR_MAX_BYTES ? "头像太大（最大 5 MB）" : "头像读取失败");
        goto out;
    }
    if (cc_file_read_all(up, GP_AVATAR_MAX_BYTES, &data, &len) != 0 || len != size) {
        av_local(e, "prepare", CC_FAIL_UNKNOWN, CC_ERR_IO, "头像读取失败");
        goto out;
    }
    char sha[65];
    sha_hex(data, len, sha);
    const char *fname = !strcmp(up_mime, "image/png") ? "group-avatar.png" : !strcmp(up_mime, "image/jpeg") ? "group-avatar.jpg" : NULL;
    if (!fname) {
        const char *slash = strrchr(path, '/');
#ifdef _WIN32
        const char *bs = strrchr(path, '\\');
        if (bs && (!slash || bs > slash)) slash = bs;
#endif
        fname = slash ? slash + 1 : path;
    }
    char p1[ID_MAX + 64], p2[ID_MAX + 64];
    snprintf(p1, sizeof p1, "/rooms/%s/avatar/direct-upload", room);
    snprintf(p2, sizeof p2, "/rooms/%s/avatar/commit", room);
    char *key = NULL;
    for (int attempt = 0; attempt < 2 && !key; attempt++) {
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "filename");
        cj_w_str(&w, fname);
        cj_w_key(&w, "content_type");
        cj_w_str(&w, up_mime);
        cj_w_key(&w, "file_size");
        cj_w_int(&w, (int64_t)len);
        cj_w_key(&w, "hash_value");
        cj_w_str(&w, sha);
        cj_w_key(&w, "hash_alg");
        cj_w_int(&w, 2);
        cj_w_obj_end(&w);
        char *body = cj_w_finish(&w, NULL);
        if (!body) {
            av_local(e, "sign", CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
            goto out;
        }
        cc_api_result r;
        int src = call(gp, "POST", p1, NULL, 0, body, cancel, &r);
        free(body);
        if (!sess_ok(gp, sess)) {
            cc_api_result_free(&r);
            e->cancelled = true;
            goto out;
        }
        if (src != 0) {
            e->r = r; /* 交给调用方报错后释放 */
            snprintf(e->stage, sizeof e->stage, "sign");
            goto out;
        }
        const char *k = jstr(r.payload, "key");
        if (!jbool(r.payload, "success") || !k || !*k) { /* 类型 / 大小不对时服务端 200 + success false */
            const char *m = jstr(r.payload, "message");
            av_local(e, "sign", cj_is_obj(r.payload) ? CC_FAIL_UNKNOWN : CC_FAIL_DECODING, CC_ERR_INVALID,
                     m && *m ? m : "头像签名响应格式不对");
            cc_api_result_free(&r);
            goto out;
        }
        const cj_val *sv = cj_obj_get(r.payload, "signature");
        if (!sv || cj_is_null(sv)) { /* 同内容传过：直接提交 */
            key = dups(k);
            cc_api_result_free(&r);
            if (!key) {
                av_local(e, "sign", CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
                goto out;
            }
            break;
        }
        cc_xfer_sig sig;
        memset(&sig, 0, sizeof sig);
        if (cc_xfer_sig_parse(sv, &sig) != 0) {
            cc_xfer_sig_free(&sig);
            cc_api_result_free(&r);
            av_local(e, "sign", CC_FAIL_DECODING, CC_ERR_PROTOCOL, "头像签名响应格式不对");
            goto out;
        }
        char *kk = dups(k);
        cc_api_result_free(&r);
        if (!kk) {
            cc_xfer_sig_free(&sig);
            av_local(e, "sign", CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
            goto out;
        }
        cc_xfer_put_job job;
        memset(&job, 0, sizeof job);
        job.sig = &sig;
        job.content_type = up_mime;
        job.data = data;
        job.len = len;
        job.cancel = cancel;
        cc_xfer_result xr;
        memset(&xr, 0, sizeof xr);
        int prc = cc_xfer_put(gp->h.net(gp->h.ctx), &job, &xr);
        cc_xfer_sig_free(&sig);
        if (prc == CC_ERR_EXPIRED && attempt == 0) { /* 签名过期：重签一次 */
            free(kk);
            continue;
        }
        if (prc != 0) {
            free(kk);
            if (cc_net_cancel_fired(cancel) || prc == CC_ERR_ABORTED) {
                av_local(e, "upload", CC_FAIL_CANCELLED, CC_ERR_ABORTED, "已取消");
            } else {
                av_local(e, "upload", xr.net_err ? CC_FAIL_OFFLINE : CC_FAIL_SERVER, xr.net_err,
                         xr.error[0] ? xr.error : "头像上传失败");
                e->r.status = xr.status;
            }
            goto out;
        }
        key = kk;
    }
    if (!key) {
        av_local(e, "upload", CC_FAIL_SERVER, CC_ERR_EXPIRED, "头像上传地址已过期");
        goto out;
    }
    {
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "key");
        cj_w_str(&w, key);
        cj_w_obj_end(&w);
        char *body = cj_w_finish(&w, NULL);
        free(key);
        if (!body) {
            av_local(e, "commit", CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
            goto out;
        }
        cc_api_result r;
        int crc = call(gp, "POST", p2, NULL, 0, body, cancel, &r);
        free(body);
        if (!sess_ok(gp, sess)) {
            cc_api_result_free(&r);
            e->cancelled = true;
            goto out;
        }
        if (crc != 0) {
            e->r = r;
            snprintf(e->stage, sizeof e->stage, "commit");
            goto out;
        }
        if (!jbool(r.payload, "success")) {
            const char *m = jstr(r.payload, "message");
            av_local(e, "commit", cj_is_obj(r.payload) ? CC_FAIL_UNKNOWN : CC_FAIL_DECODING, CC_ERR_INVALID,
                     m && *m ? m : "头像提交响应格式不对");
            cc_api_result_free(&r);
            goto out;
        }
        *url = dups(jstr(r.payload, "avatar_url"));
        cc_api_result_free(&r);
        rc = 0;
    }
out:
    free(data);
    if (dst[0]) cc_path_remove(dst);
    return rc;
}

static void av_report(cc_gp *gp, cc_req req, av_err *e) {
    if (e->cancelled) {
        CANCELLED(gp, req);
        return;
    }
    char ext[48];
    snprintf(ext, sizeof ext, "\"stage\":\"%s\"", e->stage);
    gp->h.emit_fail(gp->h.ctx, req, &e->r, ext);
    cc_api_result_free(&e->r);
}

static void run_avatar(cc_gp *gp, cc_req req, const char *room, const char *path, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(gp, sess)) {
        CANCELLED(gp, req);
        return;
    }
    char *url = NULL;
    av_err e;
    if (avatar_upload(gp, sess, room, path, req, cancel, &url, &e) != 0) {
        av_report(gp, req, &e);
        return;
    }
    ovr o[2] = { { "avatar_url", url, true }, { "avatar_object_key", NULL, false } };
    group_patch(gp, sess, room, o, 2, -1);
    sync(gp, room, CC_GP_SYNC_GROUP, sess);
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room);
    cj_w_key(&w, "avatar_url");
    cj_w_str(&w, url);
    cj_w_obj_end(&w);
    free(url);
    done(gp, req, cj_w_finish(&w, NULL));
}

/* ---------------------------------------------------------------- 建群、改资料 */

static void run_create(cc_gp *gp, cc_req req, const char *in, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(gp, sess)) {
        CANCELLED(gp, req);
        return;
    }
    cj_doc *d = in ? cj_read(in, strlen(in), NULL) : NULL;
    const cj_val *v = cj_doc_get_root(d);
    const cj_val *ids = cj_obj_get(v, "member_ids");
    if (!cj_is_obj(v) || !jstr(v, "name") || !cj_is_arr(ids)) {
        cj_doc_free(d);
        if (req) gp->h.fail_local(gp->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "建群参数不对");
        return;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "name");
    cj_w_str(&w, jstr(v, "name"));
    if (jstr(v, "description")) {
        cj_w_key(&w, "description");
        cj_w_str(&w, jstr(v, "description"));
    }
    cj_w_key(&w, "room_type");
    cj_w_str(&w, "group");
    cj_w_key(&w, "member_ids");
    cj_w_val(&w, ids);
    cj_w_obj_end(&w);
    char *avatar = dups(jstr(v, "avatar"));
    bool av_oom = jstr(v, "avatar") && !avatar;
    cj_doc_free(d);
    if (av_oom) {
        cj_w_free(&w);
        fail_nomem(gp, req);
        return;
    }
    cc_api_result r;
    int rc = 0;
    if (!call_body(gp, req, "POST", "/rooms", cj_w_finish(&w, NULL), cancel, &r, &rc)) {
        free(avatar);
        return;
    }
    if (!after(gp, req, sess, rc, &r)) {
        free(avatar);
        return;
    }
    const cj_val *room = cj_obj_get(r.payload, "room");
    const char *rid = jstr(room, "id");
    if (!cj_is_obj(room) || !id_ok(rid)) {
        cc_api_result_free(&r);
        free(avatar);
        fail_decoding(gp, req, "建群响应格式不对");
        return;
    }
    char room_id[ID_MAX + 1];
    snprintf(room_id, sizeof room_id, "%s", rid);
    /* 我的群（加载过的）先插一项，随后重拉补人数 */
    int64_t added = (int64_t)cj_arr_size(cj_obj_get(r.payload, "added_user_ids"));
    char *item = group_item(room_id, jstr(room, "name"), jstr(room, "description"), jstr(room, "avatar_url"),
                            jstr(room, "avatar_object_key"), 1 + added, false, NULL);
    bool ins = false;
    cc_mutex_lock(&gp->mu);
    if (item && gp->sess == sess && gp->g_loaded && !group_find(gp, room_id)) {
        group_e *ng = realloc(gp->g, (gp->ng + 1) * sizeof *gp->g);
        char *id = ng ? dups(room_id) : NULL;
        if (ng) gp->g = ng;
        if (id) {
            memmove(&gp->g[1], &gp->g[0], gp->ng * sizeof *gp->g);
            gp->g[0].id = id;
            gp->g[0].json = item;
            item = NULL;
            gp->ng++;
            ins = true;
        }
    }
    cc_mutex_unlock(&gp->mu);
    free(item);
    if (ins) emit_groups(gp);
    sync(gp, room_id, CC_GP_SYNC_CHATS, sess);
    /* 头像：建群不能带，建好后再传；失败不影响建群结果（DONE 里 avatar 标出） */
    char *url = NULL;
    av_err e;
    memset(&e, 0, sizeof e);
    bool want_av = avatar != NULL;
    int arc = want_av ? avatar_upload(gp, sess, room_id, avatar, req, cancel, &url, &e) : 0;
    free(avatar);
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    static const char *const keys[] = { "room", "added_user_ids", "invited_user_ids", "rejected_user_ids", "rejected" };
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        const cj_val *x = cj_obj_get(r.payload, keys[i]);
        cj_w_key(&w, keys[i]);
        if (x) cj_w_val(&w, x);
        else if (i == 0) cj_w_null(&w);
        else {
            cj_w_arr_begin(&w);
            cj_w_arr_end(&w);
        }
    }
    cj_w_key(&w, "avatar");
    if (!want_av) {
        cj_w_null(&w); /* 没带头像 */
    } else {
        cj_w_obj_begin(&w);
        cj_w_key(&w, "ok");
        cj_w_bool(&w, arc == 0);
        if (arc == 0) {
            cj_w_key(&w, "avatar_url");
            cj_w_str(&w, url);
        } else {
            cj_w_key(&w, "stage");
            cj_w_str(&w, e.cancelled ? "cancelled" : e.stage);
            cj_w_key(&w, "message");
            cj_w_str(&w, e.cancelled ? "会话已变化" : e.r.message);
            cj_w_key(&w, "status");
            cj_w_int(&w, e.r.status);
        }
        cj_w_obj_end(&w);
    }
    cj_w_obj_end(&w);
    cc_api_result_free(&e.r);
    cc_api_result_free(&r);
    if (arc == 0 && url) {
        ovr o[1] = { { "avatar_url", url, true } };
        group_patch(gp, sess, room_id, o, 1, -1);
    }
    free(url);
    queue_groups_reload(gp, sess);
    char *p = cj_w_finish(&w, NULL);
    if (!p) {
        fail_nomem(gp, req);
        return;
    }
    done(gp, req, p);
}

static void run_update(cc_gp *gp, cc_req req, const char *room, const char *body, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(gp, sess)) {
        CANCELLED(gp, req);
        return;
    }
    char path[ID_MAX + 16];
    snprintf(path, sizeof path, "/rooms/%s", room);
    cc_api_result r;
    int rc = 0;
    if (!call_body(gp, req, "PATCH", path, dups(body), cancel, &r, &rc)) return;
    if (!after(gp, req, sess, rc, &r)) return;
    const cj_val *rm = cj_obj_get(r.payload, "room");
    if (!cj_is_obj(rm)) {
        cc_api_result_free(&r);
        fail_decoding(gp, req, "改群资料响应格式不对");
        return;
    }
    ovr o[4] = { { "name", jstr(rm, "name"), jstr(rm, "name") != NULL },
                 { "description", jstr(rm, "description"), cj_obj_get(rm, "description") != NULL },
                 { "avatar_url", jstr(rm, "avatar_url"), cj_obj_get(rm, "avatar_url") != NULL },
                 { "avatar_object_key", jstr(rm, "avatar_object_key"), cj_obj_get(rm, "avatar_object_key") != NULL } };
    group_patch(gp, sess, room, o, 4, -1);
    char *p = cj_val_write(rm, NULL);
    cc_api_result_free(&r);
    sync(gp, room, CC_GP_SYNC_GROUP, sess);
    if (!p) {
        fail_nomem(gp, req);
        return;
    }
    done(gp, req, p);
}

/* ---------------------------------------------------------------- 公告、群规、设置、日志 */

static void run_announce(cc_gp *gp, cc_req req, const char *room, const char *content, uint64_t sess,
                         cc_net_cancel *cancel) {
    if (!sess_ok(gp, sess)) {
        CANCELLED(gp, req);
        return;
    }
    char path[ID_MAX + 32];
    snprintf(path, sizeof path, "/rooms/%s/announcement", room);
    cc_api_result r;
    int rc = 0;
    if (content) {
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "content");
        cj_w_str(&w, content);
        cj_w_obj_end(&w);
        if (!call_body(gp, req, "PUT", path, cj_w_finish(&w, NULL), cancel, &r, &rc)) return;
    } else {
        rc = call(gp, "DELETE", path, NULL, 0, NULL, cancel, &r);
    }
    if (!after(gp, req, sess, rc, &r)) return;
    cc_api_result_free(&r);
    sync(gp, room, CC_GP_SYNC_GROUP, sess); /* 公告缓存在 profile：WS 也会推，重拉兜底（本机没 join 时收不到） */
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room);
    cj_w_key(&w, "content");
    cj_w_str(&w, content);
    cj_w_obj_end(&w);
    done(gp, req, cj_w_finish(&w, NULL));
}

static void run_rules(cc_gp *gp, cc_req req, const char *room, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(gp, sess)) {
        CANCELLED(gp, req);
        return;
    }
    char path[ID_MAX + 16];
    snprintf(path, sizeof path, "/rooms/%s/rules", room);
    cc_api_result r;
    int rc = call(gp, NULL, path, NULL, 0, NULL, cancel, &r);
    if (!after(gp, req, sess, rc, &r)) return;
    const cj_val *rules = cj_obj_get(r.payload, "rules");
    if (!cj_is_arr(rules)) {
        cc_api_result_free(&r);
        fail_decoding(gp, req, "群规响应格式不对");
        return;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room);
    cj_w_key(&w, "rules");
    cj_w_val(&w, rules);
    cj_w_obj_end(&w);
    cc_api_result_free(&r);
    char *p = cj_w_finish(&w, NULL);
    if (!p) {
        fail_nomem(gp, req);
        return;
    }
    done(gp, req, p);
}

static void run_rule_save(cc_gp *gp, cc_req req, const char *room, const char *in, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(gp, sess)) {
        CANCELLED(gp, req);
        return;
    }
    cj_doc *d = in ? cj_read(in, strlen(in), NULL) : NULL;
    const cj_val *v = cj_doc_get_root(d);
    const char *rid = jstr(v, "rule_id");
    if (!cj_is_obj(v)) {
        cj_doc_free(d);
        if (req) gp->h.fail_local(gp->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "群规参数不对");
        return;
    }
    char path[2 * ID_MAX + 32];
    if (rid) snprintf(path, sizeof path, "/rooms/%s/rules/%s", room, rid);
    else snprintf(path, sizeof path, "/rooms/%s/rules", room);
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    static const char *const keys[] = { "title", "content", "order_index", "is_active" };
    for (size_t i = 0; i < 4; i++) {
        const cj_val *x = cj_obj_get(v, keys[i]);
        if (!x) continue;
        cj_w_key(&w, keys[i]);
        cj_w_val(&w, x);
    }
    cj_w_obj_end(&w);
    cj_doc_free(d);
    cc_api_result r;
    int rc = 0;
    if (!call_body(gp, req, rid ? "PATCH" : "POST", path, cj_w_finish(&w, NULL), cancel, &r, &rc)) return;
    if (!after(gp, req, sess, rc, &r)) return;
    const cj_val *rule = cj_obj_get(r.payload, "rule");
    char *p = cj_is_obj(rule) && jstr(rule, "id") ? cj_val_write(rule, NULL) : NULL;
    bool bad = !cj_is_obj(rule) || !jstr(rule, "id");
    cc_api_result_free(&r);
    if (bad) {
        fail_decoding(gp, req, "群规响应格式不对");
        return;
    }
    if (!p) {
        fail_nomem(gp, req);
        return;
    }
    done(gp, req, p);
}

static void run_rule_delete(cc_gp *gp, cc_req req, const char *room, const char *rid, uint64_t sess,
                            cc_net_cancel *cancel) {
    if (!sess_ok(gp, sess)) {
        CANCELLED(gp, req);
        return;
    }
    char path[2 * ID_MAX + 32];
    snprintf(path, sizeof path, "/rooms/%s/rules/%s", room, rid);
    cc_api_result r;
    int rc = call(gp, "DELETE", path, NULL, 0, NULL, cancel, &r);
    if (!after(gp, req, sess, rc, &r)) return;
    cc_api_result_free(&r);
    char buf[2 * ID_MAX + 48];
    snprintf(buf, sizeof buf, "{\"room_id\":\"%s\",\"rule_id\":\"%s\"}", room, rid);
    done(gp, req, dups(buf));
}

/* PATCH /settings 与全员禁言：成功后 profile 重拉（群设置缓存在那里） */
static void run_settings(cc_gp *gp, cc_req req, int kind, const char *room, const char *in, int code, uint64_t sess,
                         cc_net_cancel *cancel) {
    if (!sess_ok(gp, sess)) {
        CANCELLED(gp, req);
        return;
    }
    char path[ID_MAX + 32];
    char *body = NULL;
    if (kind == CC_GP_CMD_SETTINGS) {
        snprintf(path, sizeof path, "/rooms/%s/settings", room);
        body = dups(in);
    } else {
        snprintf(path, sizeof path, "/rooms/%s/mutes/global", room);
        cj_doc *d = in ? cj_read(in, strlen(in), NULL) : NULL;
        const cj_val *dm = cj_obj_get(cj_doc_get_root(d), "duration_minutes");
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "enabled");
        cj_w_bool(&w, code != 0);
        cj_w_key(&w, "reason");
        cj_w_null(&w);
        cj_w_key(&w, "duration_minutes");
        if (code && cj_is_int(dm) && cj_get_sint(dm) > 0) cj_w_int(&w, cj_get_sint(dm));
        else cj_w_null(&w); /* 不限时（同 iOS / Android） */
        cj_w_obj_end(&w);
        cj_doc_free(d);
        body = cj_w_finish(&w, NULL);
    }
    cc_api_result r;
    int rc = 0;
    if (!call_body(gp, req, kind == CC_GP_CMD_SETTINGS ? "PATCH" : "POST", path, body, cancel, &r, &rc)) return;
    if (!after(gp, req, sess, rc, &r)) return;
    const cj_val *s = cj_obj_get(r.payload, "settings");
    char *p = NULL;
    if (cj_is_obj(s)) {
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "room_id");
        cj_w_str(&w, room);
        cj_w_key(&w, "settings");
        cj_w_val(&w, s);
        cj_w_obj_end(&w);
        p = cj_w_finish(&w, NULL);
    }
    bool bad = !cj_is_obj(s);
    cc_api_result_free(&r);
    sync(gp, room, CC_GP_SYNC_GROUP, sess);
    if (bad) {
        fail_decoding(gp, req, "群设置响应格式不对");
        return;
    }
    if (!p) {
        fail_nomem(gp, req);
        return;
    }
    done(gp, req, p);
}

static bool cursor_ok(const char *s) {
    if (!s || !*s || strlen(s) > 1024) return false;
    for (; *s; s++)
        if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || *s == '-' || *s == '_'))
            return false;
    return true;
}

/* 群日志与封禁名单共用的游标分页：GET /rooms/{room}/{suffix}?limit&cursor，响应里 key 为列表。
 * DONE {"room_id","<key>":[…],"total","has_more","next_cursor"|null}；limit 不在 1–100 用 def_limit */
static void run_paged(cc_gp *gp, cc_req req, const char *room, const char *in, uint64_t sess, cc_net_cancel *cancel,
                      const char *suffix, const char *key, int def_limit, const char *bad_msg) {
    if (!sess_ok(gp, sess)) {
        CANCELLED(gp, req);
        return;
    }
    cj_doc *d = in ? cj_read(in, strlen(in), NULL) : NULL;
    const cj_val *v = cj_doc_get_root(d);
    char lim[16], cur[1040];
    int64_t l = cj_get_sint(cj_obj_get(v, "limit"));
    snprintf(lim, sizeof lim, "%lld", (long long)(l >= 1 && l <= 100 ? l : def_limit));
    cur[0] = 0;
    if (jstr(v, "cursor")) snprintf(cur, sizeof cur, "%s", jstr(v, "cursor"));
    cj_doc_free(d);
    cc_api_kv q[2] = { { "limit", lim }, { "cursor", cur } };
    char path[ID_MAX + 48];
    snprintf(path, sizeof path, "/rooms/%s/%s", room, suffix);
    cc_api_result r;
    int rc = call(gp, NULL, path, q, cur[0] ? 2 : 1, NULL, cancel, &r);
    if (!after(gp, req, sess, rc, &r)) return;
    const cj_val *logs = cj_obj_get(r.payload, key), *hm = cj_obj_get(r.payload, "has_more");
    const char *next = jstr(r.payload, "next_cursor");
    bool more = cj_is_bool(hm) && cj_get_bool(hm);
    /* has_more 为真却没有新的游标：翻不了下一页，按格式错误报（同 Android） */
    if (!cj_is_arr(logs) || !cj_is_bool(hm) || (more && (!cursor_ok(next) || (cur[0] && !strcmp(next, cur))))) {
        cc_api_result_free(&r);
        fail_decoding(gp, req, bad_msg);
        return;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room);
    cj_w_key(&w, key);
    cj_w_val(&w, logs);
    cj_w_key(&w, "total");
    cj_w_int(&w, cj_get_sint(cj_obj_get(r.payload, "total")));
    cj_w_key(&w, "has_more");
    cj_w_bool(&w, more);
    cj_w_key(&w, "next_cursor");
    cj_w_str(&w, more ? next : NULL);
    cj_w_obj_end(&w);
    cc_api_result_free(&r);
    char *p = cj_w_finish(&w, NULL);
    if (!p) {
        fail_nomem(gp, req);
        return;
    }
    done(gp, req, p);
}

static void run_logs(cc_gp *gp, cc_req req, const char *room, const char *in, uint64_t sess, cc_net_cancel *cancel) {
    run_paged(gp, req, room, in, sess, cancel, "operation-logs", "logs", 20, "群日志响应格式不对");
}

static void run_bans(cc_gp *gp, cc_req req, const char *room, const char *in, uint64_t sess, cc_net_cancel *cancel) {
    run_paged(gp, req, room, in, sess, cancel, "bans", "bans", 50, "封禁名单响应格式不对");
}

/* ---------------------------------------------------------------- 转让、退群、解散 */

static void run_transfer(cc_gp *gp, cc_req req, const char *room, const char *uid, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(gp, sess)) {
        CANCELLED(gp, req);
        return;
    }
    char path[ID_MAX + 32];
    snprintf(path, sizeof path, "/rooms/%s/transfer", room);
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "new_owner_id");
    cj_w_str(&w, uid);
    cj_w_obj_end(&w);
    cc_api_result r;
    int rc = 0;
    if (!call_body(gp, req, "POST", path, cj_w_finish(&w, NULL), cancel, &r, &rc)) return;
    if (!after(gp, req, sess, rc, &r)) return;
    const char *owner = jstr(r.payload, "owner_id");
    char buf[2 * ID_MAX + 48];
    bool bad = !owner || !id_ok(owner);
    if (!bad) snprintf(buf, sizeof buf, "{\"room_id\":\"%s\",\"owner_id\":\"%s\"}", room, owner);
    cc_api_result_free(&r);
    sync(gp, room, CC_GP_SYNC_GROUP, sess); /* WS 也会推；本机先重拉，角色立即对 */
    if (bad) {
        fail_decoding(gp, req, "转让响应格式不对");
        return;
    }
    done(gp, req, dups(buf));
}

static void run_leave(cc_gp *gp, cc_req req, int kind, const char *room, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(gp, sess)) {
        CANCELLED(gp, req);
        return;
    }
    bool leave = kind == CC_GP_CMD_LEAVE;
    int role = gp->h.my_role ? gp->h.my_role(gp->h.ctx, room) : CC_GROUP_ROLE_UNKNOWN;
    if (leave && role == CC_GROUP_ROLE_OWNER) { /* 服务端同样拒绝（403）：本地先拦，提示先转让 */
        if (req) gp->h.fail_local(gp->h.ctx, req, CC_FAIL_FORBIDDEN, CC_ERR_INVALID, "群主不能退群，请先转让群主或解散群");
        return;
    }
    char path[ID_MAX + 32];
    if (leave) snprintf(path, sizeof path, "/rooms/%s/leave", room);
    else snprintf(path, sizeof path, "/rooms/%s", room);
    cc_api_result r;
    int rc = leave ? call(gp, "POST", path, NULL, 0, NULL, cancel, &r) : call(gp, "DELETE", path, NULL, 0, NULL, cancel, &r);
    if (!sess_ok(gp, sess)) {
        cc_api_result_free(&r);
        CANCELLED(gp, req);
        return;
    }
    if (rc != 0) {
        /* 退群时服务端说已不是成员（404）：本机也当已退（仍为 FAILED） */
        bool not_member = leave && r.status == 404;
        gp->h.emit_fail(gp->h.ctx, req, &r, NULL);
        cc_api_result_free(&r);
        if (not_member) gone(gp, room, "left", true, sess);
        return;
    }
    cc_api_result_free(&r);
    gone(gp, room, leave ? "left" : "dissolved", true, sess);
    char buf[ID_MAX + 32];
    snprintf(buf, sizeof buf, "{\"room_id\":\"%s\"}", room);
    done(gp, req, dups(buf));
}

/* ---------------------------------------------------------------- 成员管理、邀请、入群申请、邀请链接 */

/* 通用操作：发请求，成功后 DONE {"room_id","result":响应体|null}。need 非空时响应必须是带该键的对象。
 * body 接管（NULL 且 has_body 时按内存不足）。sync_what 非 0 时成功后联动 profile / 会话列表；reload 时重拉我的群。 */
typedef struct {
    const char *method;
    const char *path;
    const cc_api_kv *q;
    size_t nq;
    bool has_body;
    char *body;
    const char *room;
    const char *need;
    int sync_what;
    bool reload;
    const char *bad_msg;
} gp_op;

static bool op_send(cc_gp *gp, cc_req req, uint64_t sess, cc_net_cancel *cancel, gp_op *o, cc_api_result *r) {
    if (!sess_ok(gp, sess)) {
        free(o->body);
        CANCELLED(gp, req);
        return false;
    }
    int rc = 0;
    if (o->has_body) {
        if (!call_body(gp, req, o->method, o->path, o->body, cancel, r, &rc)) return false;
    } else {
        rc = call(gp, o->method, o->path, o->q, o->nq, NULL, cancel, r);
    }
    if (!after(gp, req, sess, rc, r)) return false;
    if (o->need && !cj_obj_get(r->payload, o->need)) {
        cc_api_result_free(r);
        fail_decoding(gp, req, o->bad_msg ? o->bad_msg : "响应格式不对");
        return false;
    }
    return true;
}

static void op_done(cc_gp *gp, cc_req req, uint64_t sess, gp_op *o, cc_api_result *r) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, o->room);
    cj_w_key(&w, "result");
    if (r->payload) cj_w_val(&w, r->payload);
    else cj_w_null(&w);
    cj_w_obj_end(&w);
    cc_api_result_free(r);
    if (o->sync_what && o->room) sync(gp, o->room, o->sync_what, sess);
    if (o->reload) queue_groups_reload(gp, sess);
    char *p = cj_w_finish(&w, NULL);
    if (!p) {
        fail_nomem(gp, req);
        return;
    }
    done(gp, req, p);
}

static void op_run(cc_gp *gp, cc_req req, uint64_t sess, cc_net_cancel *cancel, gp_op *o) {
    cc_api_result r;
    if (op_send(gp, req, sess, cancel, o, &r)) op_done(gp, req, sess, o, &r);
}

/* 小正文：{"k1":v1,...}；字符串值 NULL 写 null，跳过 skip 为 true 的项 */
static char *body_user(const char *key, const char *uid, const char *k2, const char *v2) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, key);
    cj_w_str(&w, uid);
    if (k2) {
        cj_w_key(&w, k2);
        cj_w_str(&w, v2);
    }
    cj_w_obj_end(&w);
    return cj_w_finish(&w, NULL);
}

static void run_admin(cc_gp *gp, cc_req req, const char *room, const char *uid, int on, uint64_t sess, cc_net_cancel *cancel) {
    char path[2 * ID_MAX + 32];
    gp_op o;
    memset(&o, 0, sizeof o);
    o.room = room;
    o.path = path;
    o.sync_what = CC_GP_SYNC_GROUP;
    if (on) {
        snprintf(path, sizeof path, "/rooms/%s/admins", room);
        o.method = "POST";
        o.has_body = true;
        o.body = body_user("user_id", uid, "role", "admin");
    } else {
        snprintf(path, sizeof path, "/rooms/%s/admins/%s", room, uid);
        o.method = "DELETE";
    }
    op_run(gp, req, sess, cancel, &o);
}

static void run_remove(cc_gp *gp, cc_req req, const char *room, const char *uid, uint64_t sess, cc_net_cancel *cancel) {
    char path[2 * ID_MAX + 32];
    snprintf(path, sizeof path, "/rooms/%s/members/%s", room, uid);
    gp_op o;
    memset(&o, 0, sizeof o);
    o.method = "DELETE";
    o.path = path;
    o.room = room;
    o.sync_what = CC_GP_SYNC_GROUP;
    o.reload = true; /* 人数 */
    op_run(gp, req, sess, cancel, &o);
}

/* 封禁：POST /rooms/{id}/bans（成功 204，服务端同时把对方移出群并广播）；c 为 core 拼好的正文 */
static void run_ban(cc_gp *gp, cc_req req, const char *room, const char *in, uint64_t sess, cc_net_cancel *cancel) {
    char path[ID_MAX + 32];
    snprintf(path, sizeof path, "/rooms/%s/bans", room);
    gp_op o;
    memset(&o, 0, sizeof o);
    o.method = "POST";
    o.path = path;
    o.room = room;
    o.has_body = true;
    o.body = dups(in);
    o.sync_what = CC_GP_SYNC_GROUP;
    o.reload = true; /* 人数 */
    op_run(gp, req, sess, cancel, &o);
}

static void run_unban(cc_gp *gp, cc_req req, const char *room, const char *uid, uint64_t sess, cc_net_cancel *cancel) {
    char path[2 * ID_MAX + 32];
    snprintf(path, sizeof path, "/rooms/%s/bans/%s", room, uid);
    gp_op o;
    memset(&o, 0, sizeof o);
    o.method = "DELETE";
    o.path = path;
    o.room = room;
    o.sync_what = CC_GP_SYNC_GROUP;
    op_run(gp, req, sess, cancel, &o);
}

/* code：≥0 禁言小时数（0 永久，同服务端 ≤0 永久）；CC_GROUP_UNMUTE 解禁 */
static void run_mute(cc_gp *gp, cc_req req, const char *room, const char *uid, int code, uint64_t sess, cc_net_cancel *cancel) {
    char path[2 * ID_MAX + 32];
    gp_op o;
    memset(&o, 0, sizeof o);
    o.room = room;
    o.path = path;
    o.sync_what = CC_GP_SYNC_GROUP;
    if (code >= 0) {
        snprintf(path, sizeof path, "/rooms/%s/mutes", room);
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "user_id");
        cj_w_str(&w, uid);
        cj_w_key(&w, "mute_duration_hours");
        cj_w_int(&w, code);
        cj_w_obj_end(&w);
        o.method = "POST";
        o.has_body = true;
        o.body = cj_w_finish(&w, NULL);
        o.need = "mute";
        o.bad_msg = "禁言响应格式不对";
    } else {
        snprintf(path, sizeof path, "/rooms/%s/mutes/%s", room, uid);
        o.method = "DELETE";
    }
    op_run(gp, req, sess, cancel, &o);
}

static void run_get(cc_gp *gp, cc_req req, const char *room, const char *suffix, const char *need, const char *qk,
                    const char *qv, uint64_t sess, cc_net_cancel *cancel) {
    char path[ID_MAX + 48];
    snprintf(path, sizeof path, "/rooms/%s/%s", room, suffix);
    cc_api_kv q[1] = { { qk, qv } };
    gp_op o;
    memset(&o, 0, sizeof o);
    o.path = path;
    o.q = q;
    o.nq = qk && qv ? 1 : 0;
    o.room = room;
    o.need = need;
    op_run(gp, req, sess, cancel, &o);
}

/* 拉人入群（群主 / 管理员）或邀请（成员，按群设置可能要审核）：c = {"user_ids":[…],"message"?} */
static void run_add(cc_gp *gp, cc_req req, int kind, const char *room, const char *in, uint64_t sess, cc_net_cancel *cancel) {
    char path[ID_MAX + 32];
    bool add = kind == CC_GP_CMD_ADD;
    snprintf(path, sizeof path, add ? "/rooms/%s/members/add" : "/rooms/%s/invitations", room);
    gp_op o;
    memset(&o, 0, sizeof o);
    o.method = "POST";
    o.path = path;
    o.room = room;
    o.has_body = true;
    o.body = dups(in);
    o.need = add ? "added_user_ids" : "invitations";
    o.bad_msg = add ? "拉人响应格式不对" : "邀请响应格式不对";
    o.sync_what = add ? CC_GP_SYNC_GROUP : 0;
    o.reload = add;
    op_run(gp, req, sess, cancel, &o);
}

/* 审核：kind APPROVAL_REVIEW（成员邀请审核）或 JOIN_REVIEW（入群申请）；c = {"id","reason"?}；code 1 同意 0 拒绝 */
static void run_review(cc_gp *gp, cc_req req, int kind, const char *room, const char *in, int code, uint64_t sess,
                       cc_net_cancel *cancel) {
    cj_doc *d = in ? cj_read(in, strlen(in), NULL) : NULL;
    const cj_val *v = cj_doc_get_root(d);
    const char *id = jstr(v, "id"), *reason = jstr(v, "reason");
    if (!id_ok(id)) {
        cj_doc_free(d);
        if (req) gp->h.fail_local(gp->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "审核参数不对");
        return;
    }
    char path[2 * ID_MAX + 64];
    gp_op o;
    memset(&o, 0, sizeof o);
    o.method = "POST";
    o.path = path;
    o.room = room;
    o.has_body = true;
    o.sync_what = CC_GP_SYNC_GROUP;
    if (kind == CC_GP_CMD_APPROVAL_REVIEW) {
        snprintf(path, sizeof path, "/rooms/%s/invite-approvals/%s/%s", room, id, code ? "approve" : "reject");
        o.body = body_user("reason", reason, NULL, NULL);
        o.need = "approval";
        o.bad_msg = "审核响应格式不对";
    } else {
        snprintf(path, sizeof path, "/rooms/%s/join-requests/%s/review", room, id);
        o.body = body_user("status", code ? "approved" : "rejected", "review_message", reason);
        o.need = "request";
        o.bad_msg = "审核响应格式不对";
    }
    cj_doc_free(d);
    op_run(gp, req, sess, cancel, &o);
}

/* ---- 收到的群邀请（缓存，待处理） ---- */

static void emit_invitations(cc_gp *gp) {
    cc_mutex_lock(&gp->mu);
    char buf[96];
    snprintf(buf, sizeof buf, "{\"count\":%zu,\"truncated\":%s}", gp->ni, gp->i_trunc ? "true" : "false");
    cc_mutex_unlock(&gp->mu);
    emit(gp, CC_EV_GROUP_INVITATIONS, dups(buf));
}

static void run_invitations(cc_gp *gp, cc_req req, uint64_t sess, cc_net_cancel *cancel) {
    cc_mutex_lock(&gp->mu);
    if (gp->sess == sess) gp->i_reload_queued = false;
    cc_mutex_unlock(&gp->mu);
    if (!sess_ok(gp, sess)) {
        CANCELLED(gp, req);
        return;
    }
    cc_api_kv q[1] = { { "status", "pending" } };
    cc_api_result r;
    int rc = call(gp, NULL, "/group-invitations", q, 1, NULL, cancel, &r);
    if (!after(gp, req, sess, rc, &r)) return;
    const cj_val *arr = cj_obj_get(r.payload, "invitations");
    if (!cj_is_arr(arr)) {
        cc_api_result_free(&r);
        fail_decoding(gp, req, "群邀请响应格式不对");
        return;
    }
    size_t n = cj_arr_size(arr), k = 0;
    bool trunc = n > GP_GROUPS_MAX;
    if (trunc) {
        cc_log(CC_LOG_WARN, TAG, "invitations %zu over limit %d, truncated", n, GP_GROUPS_MAX);
        n = GP_GROUPS_MAX;
    }
    group_e *g = n ? calloc(n, sizeof *g) : NULL;
    bool oom = n && !g;
    for (size_t i = 0; i < n && !oom; i++) {
        const cj_val *v = cj_arr_get(arr, i);
        const char *id = jstr(v, "id");
        if (!cj_is_obj(v) || !id_ok(id) || !id_ok(jstr(v, "room_id"))) continue;
        bool dup = false;
        for (size_t j = 0; j < k && !dup; j++) dup = !strcmp(g[j].id, id);
        if (dup) continue;
        g[k].id = dups(id);
        g[k].json = cj_val_write(v, NULL);
        if (!g[k].id || !g[k].json) oom = true;
        k++;
    }
    cc_api_result_free(&r);
    if (oom) {
        groups_free(g, k);
        fail_nomem(gp, req);
        return;
    }
    bool ok = sess_ok(gp, sess);
    cc_mutex_lock(&gp->mu);
    if (ok) {
        own_locked(gp, sess);
        groups_free(gp->inv, gp->ni);
        gp->inv = g;
        gp->ni = k;
        g = NULL;
        gp->i_loaded = true;
        gp->i_trunc = trunc;
    }
    cc_mutex_unlock(&gp->mu);
    if (!ok) {
        groups_free(g, k);
        CANCELLED(gp, req);
        return;
    }
    emit_invitations(gp);
    char buf[96];
    snprintf(buf, sizeof buf, "{\"count\":%zu,\"truncated\":%s}", k, trunc ? "true" : "false");
    done(gp, req, dups(buf));
}

static void queue_invitations_reload(cc_gp *gp, uint64_t sess, bool force) {
    cc_mutex_lock(&gp->mu);
    bool q = gp->sess == sess && (force || gp->i_loaded) && !gp->i_reload_queued;
    if (q) gp->i_reload_queued = true;
    cc_mutex_unlock(&gp->mu);
    if (q && !gp->h.enqueue(gp->h.ctx, CC_GP_CMD_INVITATIONS, NULL, 0, sess)) {
        cc_mutex_lock(&gp->mu);
        gp->i_reload_queued = false;
        cc_mutex_unlock(&gp->mu);
    }
}

/* a = 邀请 ID；房间从缓存里找（没加载或不在缓存：c 里带的 room_id） */
static void run_inv_respond(cc_gp *gp, cc_req req, const char *iid, const char *room_in, int accept, uint64_t sess,
                            cc_net_cancel *cancel) {
    char room[ID_MAX + 1];
    room[0] = 0;
    cc_mutex_lock(&gp->mu);
    for (size_t i = 0; gp->sess == sess && i < gp->ni && !room[0]; i++) {
        if (strcmp(gp->inv[i].id, iid) != 0) continue;
        cj_doc *d = cj_read(gp->inv[i].json, strlen(gp->inv[i].json), NULL);
        const char *r = jstr(cj_doc_get_root(d), "room_id");
        if (id_ok(r)) snprintf(room, sizeof room, "%s", r);
        cj_doc_free(d);
    }
    cc_mutex_unlock(&gp->mu);
    if (!room[0] && id_ok(room_in)) snprintf(room, sizeof room, "%s", room_in);
    if (!room[0]) {
        if (req) gp->h.fail_local(gp->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "找不到这条群邀请，请先刷新");
        return;
    }
    char path[2 * ID_MAX + 48];
    snprintf(path, sizeof path, "/rooms/%s/invitations/%s/respond", room, iid);
    gp_op o;
    memset(&o, 0, sizeof o);
    o.method = "PATCH";
    o.path = path;
    o.room = room;
    o.has_body = true;
    o.body = body_user("status", accept ? "accepted" : "declined", NULL, NULL);
    o.sync_what = accept ? CC_GP_SYNC_CHATS : 0;
    o.reload = accept != 0;
    cc_api_result r;
    if (!op_send(gp, req, sess, cancel, &o, &r)) {
        /* 邀请已失效（过期、被处理、群没了）：重拉列表，界面以服务端为准 */
        queue_invitations_reload(gp, sess, false);
        return;
    }
    cc_mutex_lock(&gp->mu);
    bool ch = gp->sess == sess && gp->i_loaded;
    for (size_t i = 0; ch && i < gp->ni; i++)
        if (!strcmp(gp->inv[i].id, iid)) {
            free(gp->inv[i].id);
            free(gp->inv[i].json);
            memmove(&gp->inv[i], &gp->inv[i + 1], (gp->ni - i - 1) * sizeof *gp->inv);
            gp->ni--;
            break;
        }
    cc_mutex_unlock(&gp->mu);
    if (ch) emit_invitations(gp);
    op_done(gp, req, sess, &o, &r);
}

/* ---- 邀请链接 ---- */

static void run_link_save(cc_gp *gp, cc_req req, const char *room, const char *in, uint64_t sess, cc_net_cancel *cancel) {
    cj_doc *d = in ? cj_read(in, strlen(in), NULL) : NULL;
    const cj_val *v = cj_doc_get_root(d);
    if (!cj_is_obj(v)) {
        cj_doc_free(d);
        if (req) gp->h.fail_local(gp->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "邀请链接参数不对");
        return;
    }
    const char *reset = jstr(v, "reset_link_id");
    char path[2 * ID_MAX + 48];
    gp_op o;
    memset(&o, 0, sizeof o);
    o.method = "POST";
    o.path = path;
    o.room = room;
    o.has_body = true;
    if (reset) {
        snprintf(path, sizeof path, "/rooms/%s/invite-links/%s/reset", room, reset);
        o.body = dups("{}");
    } else {
        snprintf(path, sizeof path, "/rooms/%s/invite-links", room);
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        static const char *const keys[] = { "expires_in_seconds", "max_uses", "require_review" };
        for (size_t i = 0; i < 3; i++) {
            const cj_val *x = cj_obj_get(v, keys[i]);
            if (!x) continue;
            cj_w_key(&w, keys[i]);
            cj_w_val(&w, x);
        }
        cj_w_obj_end(&w);
        o.body = cj_w_finish(&w, NULL);
    }
    cj_doc_free(d);
    o.need = reset ? "link" : "code";
    o.bad_msg = "邀请链接响应格式不对";
    op_run(gp, req, sess, cancel, &o);
}

static void run_link_delete(cc_gp *gp, cc_req req, const char *room, const char *lid, uint64_t sess, cc_net_cancel *cancel) {
    char path[2 * ID_MAX + 48];
    snprintf(path, sizeof path, "/rooms/%s/invite-links/%s", room, lid);
    gp_op o;
    memset(&o, 0, sizeof o);
    o.method = "DELETE";
    o.path = path;
    o.room = room;
    op_run(gp, req, sess, cancel, &o);
}

const char *cc_gp_link_state(const char *status, bool is_member, bool is_banned, bool pending, int join_status,
                             bool require_review) {
    if (is_member) return "member";
    if (is_banned) return "banned";
    /* 只按 status 判断（服务端只在 active / full 时带 room，失效链接 room 为 null，不能当成已解散）；
     * 未知状态同 iOS V4InviteJoinState.from 归为 revoked */
    if (status && !strcmp(status, "dissolved")) return "dissolved";
    if (status && !strcmp(status, "expired")) return "expired";
    if (status && !strcmp(status, "full")) return "full";
    if (!status || strcmp(status, "active") != 0) return "revoked";
    if (join_status == 1) return "approved"; /* 申请已通过：调 cc_group_join 进群 */
    if (pending || join_status == 0) return "pending";
    return require_review ? "require_review" : "joinable";
}

/* 预览：GET /invite-links/{code}；有待审申请或要审核时再查 join-status（申请通过后要本人再调加入） */
static void run_link_preview(cc_gp *gp, cc_req req, const char *code, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(gp, sess)) {
        CANCELLED(gp, req);
        return;
    }
    char path[ID_MAX + 32];
    snprintf(path, sizeof path, "/invite-links/%s", code);
    cc_api_result r;
    int rc = call(gp, NULL, path, NULL, 0, NULL, cancel, &r);
    if (!after(gp, req, sess, rc, &r)) return;
    const cj_val *pv = r.payload, *room = cj_obj_get(pv, "room");
    const char *st = jstr(pv, "status"), *rid = jstr(room, "id");
    if (!cj_is_obj(pv) || !st) {
        cc_api_result_free(&r);
        fail_decoding(gp, req, "邀请链接响应格式不对");
        return;
    }
    bool has_room = cj_is_obj(room) && id_ok(rid);
    bool member = jbool(pv, "is_member"), banned = jbool(pv, "is_banned"), pend = jbool(pv, "pending_review");
    bool review = jbool(pv, "require_review");
    int js = -1;
    cc_api_result jr;
    memset(&jr, 0, sizeof jr);
    bool have_jr = false;
    if (has_room && !member && !banned && !strcmp(st, "active") && (pend || review)) {
        char p2[ID_MAX + 32];
        snprintf(p2, sizeof p2, "/rooms/%s/join-status", rid);
        int rc2 = call(gp, NULL, p2, NULL, 0, NULL, cancel, &jr);
        if (!sess_ok(gp, sess)) {
            cc_api_result_free(&jr);
            cc_api_result_free(&r);
            CANCELLED(gp, req);
            return;
        }
        if (rc2 == 0) { /* 查不到只少一个“已通过”判断，不算预览失败 */
            have_jr = true;
            const cj_val *q = cj_obj_get(jr.payload, "request");
            if (cj_is_obj(q)) {
                const cj_val *s = cj_obj_get(q, "status");
                js = cj_is_int(s) ? (int)cj_get_sint(s) : -1;
            }
            if (jbool(jr.payload, "is_member")) member = true;
        } else {
            cc_log(CC_LOG_WARN, TAG, "join-status failed status=%ld", jr.status);
            cc_api_result_free(&jr);
        }
    }
    const char *state = cc_gp_link_state(st, member, banned, pend, js, review);
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "code");
    cj_w_str(&w, code);
    cj_w_key(&w, "state");
    cj_w_str(&w, state);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, has_room ? rid : NULL);
    cj_w_key(&w, "preview");
    cj_w_val(&w, pv);
    cj_w_key(&w, "join_request");
    const cj_val *q = have_jr ? cj_obj_get(jr.payload, "request") : NULL;
    if (cj_is_obj(q)) cj_w_val(&w, q);
    else cj_w_null(&w);
    cj_w_obj_end(&w);
    if (have_jr) cc_api_result_free(&jr);
    cc_api_result_free(&r);
    char *p = cj_w_finish(&w, NULL);
    if (!p) {
        fail_nomem(gp, req);
        return;
    }
    done(gp, req, p);
}

static void run_link_join(cc_gp *gp, cc_req req, const char *code, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(gp, sess)) {
        CANCELLED(gp, req);
        return;
    }
    char path[ID_MAX + 32];
    snprintf(path, sizeof path, "/invite-links/%s/join", code);
    cc_api_result r;
    int rc = call(gp, "POST", path, NULL, 0, "{}", cancel, &r);
    if (!after(gp, req, sess, rc, &r)) return;
    const char *res = jstr(r.payload, "result"), *rid = jstr(r.payload, "room_id");
    bool joined = res && !strcmp(res, "joined");
    if (!res || (!joined && strcmp(res, "pending_review") != 0) || !id_ok(rid)) {
        cc_api_result_free(&r);
        fail_decoding(gp, req, "加入响应格式不对");
        return;
    }
    char room[ID_MAX + 1];
    snprintf(room, sizeof room, "%s", rid);
    char *p = cj_val_write(r.payload, NULL);
    cc_api_result_free(&r);
    if (joined) {
        sync(gp, room, CC_GP_SYNC_CHATS, sess);
        queue_groups_reload(gp, sess);
    }
    if (!p) {
        fail_nomem(gp, req);
        return;
    }
    done(gp, req, p);
}

/* 申请通过后进群（POST /rooms/{id}/join）或直接申请（c = 留言，POST join-requests） */
static void run_join(cc_gp *gp, cc_req req, int kind, const char *room, const char *msg, uint64_t sess,
                     cc_net_cancel *cancel) {
    char path[ID_MAX + 32];
    gp_op o;
    memset(&o, 0, sizeof o);
    o.method = "POST";
    o.path = path;
    o.room = room;
    o.has_body = true;
    if (kind == CC_GP_CMD_JOIN) {
        snprintf(path, sizeof path, "/rooms/%s/join", room);
        o.body = dups("{}");
        o.sync_what = CC_GP_SYNC_CHATS;
        o.reload = true;
    } else {
        snprintf(path, sizeof path, "/rooms/%s/join-requests", room);
        o.body = body_user("message", msg, NULL, NULL);
        o.need = "request";
        o.bad_msg = "入群申请响应格式不对";
    }
    op_run(gp, req, sess, cancel, &o);
}

/* ---------------------------------------------------------------- 纯函数 */

unsigned cc_gp_member_actions(int my_role, int target_role, bool self) {
    /* 同 iOS memberActions：目标角色 UNKNOWN 按普通成员处理（群主可全做、管理员可移出 / 禁言），越权由服务端拒绝 */
    if (self || target_role == CC_GROUP_ROLE_OWNER || target_role == CC_GROUP_ROLE_NONE) return 0;
    bool plain = target_role == CC_GROUP_ROLE_MEMBER || target_role == CC_GROUP_ROLE_UNKNOWN;
    if (my_role == CC_GROUP_ROLE_OWNER) {
        unsigned a = CC_GROUP_ACT_REMOVE | CC_GROUP_ACT_TRANSFER;
        if (target_role == CC_GROUP_ROLE_ADMIN) return a | CC_GROUP_ACT_REVOKE_ADMIN;
        return a | CC_GROUP_ACT_APPOINT_ADMIN | CC_GROUP_ACT_MUTE | CC_GROUP_ACT_BAN;
    }
    if (my_role == CC_GROUP_ROLE_ADMIN && plain) return CC_GROUP_ACT_REMOVE | CC_GROUP_ACT_MUTE | CC_GROUP_ACT_BAN;
    return 0;
}

static bool code_char(char ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_';
}

static bool ieq_n(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x = (char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = (char)(y - 'A' + 'a');
        if (x != y || !x) return false;
    }
    return true;
}

bool cc_gp_invite_code(const char *in, char out[GP_CODE_LEN + 1]) {
    out[0] = 0;
    if (!in) return false;
    size_t len = 0, off = cc_utf8_trim_space(in, strlen(in), &len);
    const char *s = in + off, *e = s + len;
    if (len > 2048) return false;
    if (len != GP_CODE_LEN) { /* 链接：http(s)://www.imchatly.com/g/<code>（或 a.imchatly.com），可带 / ? # 尾巴 */
        static const char *const pre[] = { "https://", "http://" };
        size_t pl = 0;
        for (size_t i = 0; i < 2 && !pl; i++)
            if ((size_t)(e - s) >= strlen(pre[i]) && ieq_n(s, pre[i], strlen(pre[i]))) pl = strlen(pre[i]);
        if (!pl) return false;
        s += pl;
        static const char *const hosts[] = { "www.imchatly.com/g/", "a.imchatly.com/g/" };
        size_t hl = 0;
        for (size_t i = 0; i < 2 && !hl; i++)
            if ((size_t)(e - s) >= strlen(hosts[i]) && ieq_n(s, hosts[i], strlen(hosts[i]))) hl = strlen(hosts[i]);
        if (!hl) return false;
        s += hl;
        const char *t = s;
        while (t < e && code_char(*t)) t++;
        if (t < e && *t != '/' && *t != '?' && *t != '#') return false;
        if (t < e && *t == '/' && t + 1 < e && t[1] != '?' && t[1] != '#') return false; /* /g/<code>/别的路径 */
        e = t;
    }
    if ((size_t)(e - s) != GP_CODE_LEN) return false;
    for (const char *p = s; p < e; p++)
        if (!code_char(*p)) return false;
    memcpy(out, s, GP_CODE_LEN);
    out[GP_CODE_LEN] = 0;
    return true;
}

/* ---------------------------------------------------------------- WS */

bool cc_gp_wants(int kind) {
    return kind == CC_WSE_ROOM_CREATED || kind == CC_WSE_ROOM_UPDATED || kind == CC_WSE_GROUP_DISSOLVED ||
           kind == CC_WSE_GROUP_MEMBER_CHANGED || kind == CC_WSE_CHAT_DELETED || kind == CC_WSE_GROUP_INVITATION;
}

static void run_ws(cc_gp *gp, const char *text, int kind, uint64_t sess) {
    if (!sess_ok(gp, sess) || !text) return;
    /* 本会话还没加载过任何表时 gp->sess 为 0（退出 / 换账号时已复位）：先换主，否则“没加载也拉”的群邀请排不上。
     * 已归另一个会话（锁外查过之后又换了）时丢弃这条，同 gone() */
    cc_mutex_lock(&gp->mu);
    bool stale = stale_locked(gp, sess);
    if (!stale) own_locked(gp, sess);
    cc_mutex_unlock(&gp->mu);
    if (stale) return;
    char me[ID_MAX + 1];
    me[0] = 0;
    gp->h.session(gp->h.ctx, me, sizeof me);
    cj_doc *d = cj_read(text, strlen(text), NULL);
    const cj_val *root = cj_doc_get_root(d);
    const cj_val *v = cj_is_obj(cj_obj_get(root, "data")) ? cj_obj_get(root, "data") : root;
    char room[ID_MAX + 1];
    room[0] = 0;
    if (id_ok(jstr(v, "room_id"))) {
        snprintf(room, sizeof room, "%s", jstr(v, "room_id"));
        for (char *p = room; *p; p++)
            if (*p >= 'A' && *p <= 'Z') *p = (char)(*p - 'A' + 'a');
    }
    switch (kind) {
    case CC_WSE_ROOM_CREATED: /* 推给本人（建群或被拉进群）：本人又在群里，清掉移除去重（被移出→重新入群→再被移出要再推） */
        if (room[0]) {
            cc_mutex_lock(&gp->mu);
            gone_clear_locked(gp, room);
            cc_mutex_unlock(&gp->mu);
        }
        queue_groups_reload(gp, sess);
        break;
    case CC_WSE_GROUP_INVITATION: queue_invitations_reload(gp, sess, true); break; /* 没加载过也拉：界面要角标 */
    case CC_WSE_ROOM_UPDATED:
        if (room[0]) {
            ovr o[4] = { { "name", jstr(v, "room_name"), jstr(v, "room_name") != NULL },
                         { "description", jstr(v, "description"), cj_obj_get(v, "description") != NULL },
                         { "avatar_url", jstr(v, "avatar_url"), cj_obj_get(v, "avatar_url") != NULL },
                         { "avatar_object_key", jstr(v, "avatar_object_key"), cj_obj_get(v, "avatar_object_key") != NULL } };
            group_patch(gp, sess, room, o, 4, -1);
        }
        break;
    case CC_WSE_GROUP_DISSOLVED:
        if (room[0]) gone(gp, room, "dissolved", false, sess);
        break;
    case CC_WSE_GROUP_MEMBER_CHANGED: {
        const char *mid = jstr(v, "member_id"), *ct = jstr(v, "change_type");
        if (!room[0] || !ct) break;
        bool self = mid && me[0] && id_eq(mid, me);
        bool out = !strcmp(ct, "kicked") || !strcmp(ct, "left") || !strcmp(ct, "removed") || !strcmp(ct, "banned");
        bool joined = !strcmp(ct, "joined");
        if (self && joined) { /* 本人（重新）入群：之后再被移出照常推 */
            cc_mutex_lock(&gp->mu);
            gone_clear_locked(gp, room);
            cc_mutex_unlock(&gp->mu);
        }
        if (self && out) gone(gp, room, "kicked", false, sess);
        else if (out || joined) queue_groups_reload(gp, sess); /* 人数变了 */
        break;
    }
    case CC_WSE_CHAT_DELETED: /* 本人别的设备删聊天顺带退群 */
        if (room[0] && jbool(v, "left_group")) gone(gp, room, "left", false, sess);
        break;
    default: break;
    }
    cj_doc_free(d);
}

bool cc_gp_loaded(cc_gp *gp) {
    if (!gp) return false;
    cc_mutex_lock(&gp->mu);
    bool l = gp->g_loaded || gp->i_loaded;
    cc_mutex_unlock(&gp->mu);
    return l;
}

void cc_gp_run(cc_gp *gp, int kind, cc_req req, const char *a, const char *c, int code, uint64_t sess,
               cc_net_cancel *cancel) {
    switch (kind) {
    case CC_GP_CMD_MY: run_my(gp, req, sess, cancel); break;
    case CC_GP_CMD_CREATE: run_create(gp, req, c, sess, cancel); break;
    case CC_GP_CMD_UPDATE: run_update(gp, req, a, c, sess, cancel); break;
    case CC_GP_CMD_AVATAR: run_avatar(gp, req, a, c, sess, cancel); break;
    case CC_GP_CMD_ANNOUNCE: run_announce(gp, req, a, c, sess, cancel); break;
    case CC_GP_CMD_RULES: run_rules(gp, req, a, sess, cancel); break;
    case CC_GP_CMD_RULE_SAVE: run_rule_save(gp, req, a, c, sess, cancel); break;
    case CC_GP_CMD_RULE_DELETE: run_rule_delete(gp, req, a, c, sess, cancel); break;
    case CC_GP_CMD_SETTINGS:
    case CC_GP_CMD_GLOBAL_MUTE: run_settings(gp, req, kind, a, c, code, sess, cancel); break;
    case CC_GP_CMD_LOGS: run_logs(gp, req, a, c, sess, cancel); break;
    case CC_GP_CMD_TRANSFER: run_transfer(gp, req, a, c, sess, cancel); break;
    case CC_GP_CMD_LEAVE:
    case CC_GP_CMD_DISSOLVE: run_leave(gp, req, kind, a, sess, cancel); break;
    case CC_GP_CMD_WS: run_ws(gp, a, code, sess); break;
    case CC_GP_CMD_RELOAD:
        queue_groups_reload(gp, sess);
        queue_invitations_reload(gp, sess, false);
        break;
    case CC_GP_CMD_ADMIN: run_admin(gp, req, a, c, code, sess, cancel); break;
    case CC_GP_CMD_REMOVE: run_remove(gp, req, a, c, sess, cancel); break;
    case CC_GP_CMD_BAN: run_ban(gp, req, a, c, sess, cancel); break;
    case CC_GP_CMD_UNBAN: run_unban(gp, req, a, c, sess, cancel); break;
    case CC_GP_CMD_BANS: run_bans(gp, req, a, c, sess, cancel); break;
    case CC_GP_CMD_MUTE: run_mute(gp, req, a, c, code, sess, cancel); break;
    case CC_GP_CMD_MUTES: run_get(gp, req, a, "mutes", "mutes", NULL, NULL, sess, cancel); break;
    case CC_GP_CMD_ADD:
    case CC_GP_CMD_INVITE: run_add(gp, req, kind, a, c, sess, cancel); break;
    case CC_GP_CMD_APPROVALS: run_get(gp, req, a, "invite-approvals", "approvals", "status", c, sess, cancel); break;
    case CC_GP_CMD_APPROVAL_REVIEW:
    case CC_GP_CMD_JOIN_REVIEW: run_review(gp, req, kind, a, c, code, sess, cancel); break;
    case CC_GP_CMD_INVITATIONS: run_invitations(gp, req, sess, cancel); break;
    case CC_GP_CMD_INVITATION_RESPOND: run_inv_respond(gp, req, a, c, code, sess, cancel); break;
    case CC_GP_CMD_JOIN_REQUESTS: run_get(gp, req, a, "join-requests", "requests", NULL, NULL, sess, cancel); break;
    case CC_GP_CMD_LINKS: run_get(gp, req, a, "invite-links", "links", NULL, NULL, sess, cancel); break;
    case CC_GP_CMD_LINK_SAVE: run_link_save(gp, req, a, c, sess, cancel); break;
    case CC_GP_CMD_LINK_DELETE: run_link_delete(gp, req, a, c, sess, cancel); break;
    case CC_GP_CMD_LINK_PREVIEW: run_link_preview(gp, req, a, sess, cancel); break;
    case CC_GP_CMD_LINK_JOIN: run_link_join(gp, req, a, sess, cancel); break;
    case CC_GP_CMD_JOIN:
    case CC_GP_CMD_JOIN_APPLY: run_join(gp, req, kind, a, c, sess, cancel); break;
    default:
        if (req) gp->h.fail_local(gp->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "未知命令");
        break;
    }
}

/* ---------------------------------------------------------------- 读接口（任意线程） */

int cc_gp_groups_get(cc_gp *gp, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    if (!gp || !buf || !cap) return CC_ERR_INVALID;
    /* 先在锁内复制，再在锁外查角色（profile 有自己的锁） */
    cc_mutex_lock(&gp->mu);
    bool have = gp->g_loaded;
    size_t n = have ? gp->ng : 0;
    group_e *cp = n ? calloc(n, sizeof *cp) : NULL;
    bool oom = n && !cp;
    for (size_t i = 0; i < n && !oom; i++) {
        cp[i].id = dups(gp->g[i].id);
        cp[i].json = dups(gp->g[i].json);
        if (!cp[i].id || !cp[i].json) oom = true;
    }
    int64_t at = gp->g_loaded_ms;
    bool trunc = gp->g_trunc;
    cc_mutex_unlock(&gp->mu);
    if (!have) return 0;
    if (oom) {
        groups_free(cp, n);
        return CC_ERR_NOMEM;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "loaded_at_ms");
    cj_w_int(&w, at);
    cj_w_key(&w, "truncated");
    cj_w_bool(&w, trunc);
    cj_w_key(&w, "items");
    cj_w_arr_begin(&w);
    for (size_t i = 0; i < n; i++) {
        size_t l = strlen(cp[i].json);
        int role = gp->h.my_role ? gp->h.my_role(gp->h.ctx, cp[i].id) : CC_GROUP_ROLE_UNKNOWN;
        char tail[32];
        int tl = snprintf(tail, sizeof tail, ",\"my_role\":%d}", role);
        /* 去掉末尾 '}' 再接 my_role；整项一次写入（cj_w_raw 每次都按一个值补逗号） */
        char *item = malloc(l + (size_t)tl + 1);
        if (!item) {
            oom = true;
            break;
        }
        memcpy(item, cp[i].json, l - 1);
        memcpy(item + l - 1, tail, (size_t)tl + 1);
        cj_w_raw(&w, item, l - 1 + (size_t)tl);
        free(item);
    }
    groups_free(cp, n);
    if (oom) {
        cj_w_free(&w);
        return CC_ERR_NOMEM;
    }
    cj_w_arr_end(&w);
    cj_w_obj_end(&w);
    char *s = cj_w_finish(&w, NULL);
    if (!s) return CC_ERR_NOMEM;
    int rc = copy_out(s, buf, cap);
    free(s);
    return rc;
}

int cc_gp_invitations_get(cc_gp *gp, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    if (!gp || !buf || !cap) return CC_ERR_INVALID;
    cc_mutex_lock(&gp->mu);
    if (!gp->i_loaded) {
        cc_mutex_unlock(&gp->mu);
        return 0;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "truncated");
    cj_w_bool(&w, gp->i_trunc);
    cj_w_key(&w, "items");
    cj_w_arr_begin(&w);
    for (size_t i = 0; i < gp->ni; i++) cj_w_raw(&w, gp->inv[i].json, strlen(gp->inv[i].json));
    cj_w_arr_end(&w);
    cj_w_obj_end(&w);
    cc_mutex_unlock(&gp->mu);
    char *s = cj_w_finish(&w, NULL);
    if (!s) return CC_ERR_NOMEM;
    int rc = copy_out(s, buf, cap);
    free(s);
    return rc;
}

int cc_gp_invitations_count(cc_gp *gp) {
    if (!gp) return -1;
    cc_mutex_lock(&gp->mu);
    int n = gp->i_loaded ? (int)gp->ni : -1;
    cc_mutex_unlock(&gp->mu);
    return n;
}
