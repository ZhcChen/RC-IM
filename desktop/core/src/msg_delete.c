/* 撤回、删除与对账（022 T084）。规则与线程约定见 msg_delete.h。 */
#include "msg_delete.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "db.h"
#include "json.h"
#include "log.h"
#include "policy.h"
#include "thread.h"
#include "timeline.h"
#include "utf8.h"

#define TAG "msgdel"
#define PEER_CACHE_MAX 64
#define CUT_MAX 4096

typedef struct {
    char *room;
    char *json;
} peer_entry;

typedef struct {
    char *room;
    int64_t cut;
} cut_entry;

struct cc_md {
    cc_md_host h;
    cc_mutex mu; /* 保护以下字段 */
    peer_entry peer[PEER_CACHE_MAX];
    size_t npeer;
    cut_entry *cuts;
    size_t ncut, capcut;
    uint64_t sess; /* 缓存属于哪个会话 */
};

/* ---------------------------------------------------------------- 小工具 */

static char *dups(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static const char *jstr(const cj_val *v, const char *k) {
    const cj_val *x = cj_obj_get(v, k);
    return cj_is_str(x) ? cj_get_str(x) : NULL;
}

static bool jbool(const cj_val *v, const char *k) {
    const cj_val *x = cj_obj_get(v, k);
    return cj_is_bool(x) && cj_get_bool(x);
}

/* 删除原因：整数或纯数字串；缺省 0 */
static int jreason(const cj_val *v, const char *k) {
    const cj_val *x = cj_obj_get(v, k);
    if (cj_is_int(x)) {
        int64_t r = cj_get_sint(x);
        return r >= 0 && r <= 1000 ? (int)r : CC_DEL_OTHER;
    }
    if (cj_is_str(x)) {
        const char *s = cj_get_str(x);
        if (*s && strspn(s, "0123456789") == strlen(s) && strlen(s) < 5) return atoi(s);
        return CC_DEL_OTHER;
    }
    return 0;
}

/* 服务端 ID（会拼进路径）：字母数字与 -_，不以 local- 开头 */
static bool id_ok(const char *s) {
    if (!s || !*s || strlen(s) > CC_DB_ID_MAX || !strncmp(s, CC_DB_LOCAL_PREFIX, strlen(CC_DB_LOCAL_PREFIX))) return false;
    for (const char *p = s; *p; p++)
        if (!(isalnum((unsigned char)*p) || *p == '-' || *p == '_')) return false;
    return true;
}

static bool sess_ok(cc_md *md, uint64_t sess, char *uid, size_t cap) {
    return sess && md->h.session(md->h.ctx, uid, cap) == sess;
}

/* ---------------------------------------------------------------- 纯函数 */

char *cc_md_mark_deleted(const char *json, int reason, const char *deleted_by, bool by_admin, const char *deleted_at,
                         uint32_t features, bool *server_keeps) {
    if (server_keeps) *server_keeps = false;
    if (!json) return NULL;
    cj_doc *d = cj_read(json, strlen(json), NULL);
    cj_val *root = cj_doc_get_root(d);
    if (!cj_is_obj(root)) {
        cj_doc_free(d);
        return NULL;
    }
    if (by_admin) reason = CC_DEL_RECALLED_BY_ADMIN;
    if (reason == CC_DEL_RECALLED_BY_ADMIN) by_admin = true;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    for (size_t i = 0; i < cj_obj_size(root); i++) {
        const char *k = cj_get_str(cj_obj_key_at(root, i));
        if (!k || !strcmp(k, "is_deleted") || !strcmp(k, "deleted_reason") || !strcmp(k, "recalled_by_admin") ||
            !strcmp(k, "is_pinned") || !strcmp(k, "pinned_at") || !strcmp(k, "pinned_by") ||
            (deleted_by && !strcmp(k, "deleted_by")) || (deleted_at && !strcmp(k, "deleted_at")))
            continue;
        cj_w_key(&w, k);
        cj_w_val(&w, cj_obj_val_at(root, i));
    }
    cj_w_key(&w, "is_deleted");
    cj_w_bool(&w, true);
    cj_w_key(&w, "deleted_reason");
    cj_w_int(&w, reason);
    if (by_admin) {
        cj_w_key(&w, "recalled_by_admin");
        cj_w_bool(&w, true);
    }
    if (deleted_by) {
        cj_w_key(&w, "deleted_by");
        cj_w_str(&w, deleted_by);
    }
    if (deleted_at) {
        cj_w_key(&w, "deleted_at");
        cj_w_str(&w, deleted_at);
    }
    cj_w_key(&w, "is_pinned"); /* 服务端撤回时移除置顶 */
    cj_w_bool(&w, false);
    cj_w_obj_end(&w);
    cj_doc_free(d);
    size_t len = 0;
    char *marked = cj_w_finish(&w, &len);
    if (!marked) return NULL;
    char *scrubbed = NULL;
    int rc = cc_policy_scrub_message(marked, len, features, &scrubbed, NULL);
    if (rc < 0) {
        free(marked);
        return NULL;
    }
    if (rc == 1) {
        free(marked);
        marked = scrubbed;
    }
    if (server_keeps) {
        bool vr = (features >> CC_FEAT_VIEW_RECALLED) & 1u;
        *server_keeps = by_admin ? vr : cc_policy_retains(features, reason);
    }
    return marked;
}

char *cc_md_mark_quote(const char *json, const char *const *ids, size_t n) {
    if (!json || !n) return NULL;
    cj_doc *d = cj_read(json, strlen(json), NULL);
    cj_val *root = cj_doc_get_root(d);
    cj_val *q = cj_is_obj(root) ? cj_obj_get(root, "quoted_message") : NULL;
    const char *qid = cj_is_obj(q) ? jstr(q, "id") : NULL;
    if (!qid && cj_is_obj(q)) qid = jstr(q, "message_id");
    bool hit = false;
    for (size_t i = 0; qid && i < n && !hit; i++) hit = ids[i] && strcmp(ids[i], qid) == 0;
    if (!hit) {
        cj_doc_free(d);
        return NULL;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    for (size_t i = 0; i < cj_obj_size(root); i++) {
        const char *k = cj_get_str(cj_obj_key_at(root, i));
        if (!k || !strcmp(k, "quoted_message")) continue;
        cj_w_key(&w, k);
        cj_w_val(&w, cj_obj_val_at(root, i));
    }
    cj_w_key(&w, "quoted_message");
    cj_w_obj_begin(&w);
    for (size_t i = 0; i < cj_obj_size(q); i++) {
        const char *k = cj_get_str(cj_obj_key_at(q, i));
        if (!k || !strcmp(k, "content") || !strcmp(k, "parts") || !strcmp(k, "is_deleted") || !strcmp(k, "attachments") ||
            !strcmp(k, "encrypted_content") || !strcmp(k, "encryption_metadata"))
            continue;
        cj_w_key(&w, k);
        cj_w_val(&w, cj_obj_val_at(q, i));
    }
    cj_w_key(&w, "content");
    cj_w_null(&w);
    cj_w_key(&w, "is_deleted");
    cj_w_bool(&w, true);
    cj_w_key(&w, "parts");
    cj_w_arr_begin(&w);
    cj_w_arr_end(&w);
    cj_w_obj_end(&w);
    cj_w_obj_end(&w);
    cj_doc_free(d);
    return cj_w_finish(&w, NULL);
}

char *cc_md_peer_normalize(const char *room, const void *payload_val) {
    const cj_val *p = (const cj_val *)payload_val;
    if (!cj_is_obj(p)) return NULL;
    const cj_val *ev = cj_obj_get(p, "events");
    if (ev && !cj_is_arr(ev)) return NULL;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room);
    cj_w_key(&w, "events");
    cj_w_arr_begin(&w);
    const char *last = NULL;
    int64_t last_us = INT64_MIN;
    for (size_t i = 0; i < cj_arr_size(ev); i++) {
        const cj_val *e = cj_arr_get(ev, i);
        const char *type = jstr(e, "type"), *at = jstr(e, "at");
        if (!type || !at) continue;
        int64_t us = cc_db_time_us(at);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "type");
        cj_w_str(&w, type);
        cj_w_key(&w, "at");
        cj_w_str(&w, at);
        cj_w_key(&w, "at_ms");
        cj_w_int(&w, us / 1000);
        cj_w_obj_end(&w);
        if (us >= last_us) { /* 服务端按时间升序；同一时刻取后出现的 */
            last_us = us;
            last = type;
        }
    }
    cj_w_arr_end(&w);
    bool removed = jbool(p, "removed_by_peer");
    cj_w_key(&w, "removed_by_peer");
    cj_w_bool(&w, removed);
    /* 顶部提示（同 iOS chatNoticeText）：对方删除了你优先；否则最近一条是删除聊天 / 清空时提示 */
    cj_w_key(&w, "notice");
    if (removed) cj_w_str(&w, "friend_removed");
    else if (last && (!strcmp(last, "chat_deleted") || !strcmp(last, "history_cleared"))) cj_w_str(&w, last);
    else cj_w_null(&w);
    cj_w_obj_end(&w);
    return cj_w_finish(&w, NULL);
}

static bool blank(const char *s) {
    for (; s && *s; s++)
        if (!isspace((unsigned char)*s)) return false;
    return true;
}

int cc_md_deleted_kind(uint32_t features, const cc_message *m) {
    if (!m || !m->is_deleted) return CC_MSG_DEL_NONE;
    if (m->recalled_by_admin || m->deleted_reason == CC_DEL_RECALLED_BY_ADMIN) return CC_MSG_DEL_ADMIN;
    bool has = !blank(m->content) || m->part_count > 0 || (m->encrypted_content && *m->encrypted_content);
    int reason = (int)m->deleted_reason;
    if (has && cc_policy_retains(features, reason)) {
        if (reason == CC_DEL_DELETED_FOR_BOTH) return CC_MSG_DEL_RETAINED_PEER_DELETED;
        if (reason == CC_DEL_HISTORY_CLEARED) return CC_MSG_DEL_RETAINED_PEER_CLEARED;
        return CC_MSG_DEL_RETAINED_RECALLED;
    }
    return reason == CC_DEL_NONE || reason == CC_DEL_RECALLED ? CC_MSG_DEL_RECALLED : CC_MSG_DEL_PURGED;
}

/* ---------------------------------------------------------------- 生命周期 */

cc_md *cc_md_new(const cc_md_host *h) {
    if (!h || !h->call || !h->session) return NULL;
    cc_md *md = calloc(1, sizeof *md);
    if (!md) return NULL;
    md->h = *h;
    cc_mutex_init(&md->mu);
    return md;
}

static void clear_locked(cc_md *md) {
    for (size_t i = 0; i < md->npeer; i++) {
        free(md->peer[i].room);
        free(md->peer[i].json);
    }
    md->npeer = 0;
    for (size_t i = 0; i < md->ncut; i++) free(md->cuts[i].room);
    md->ncut = 0;
}

void cc_md_free(cc_md *md) {
    if (!md) return;
    clear_locked(md);
    free(md->cuts);
    cc_mutex_destroy(&md->mu);
    free(md);
}

void cc_md_reset(cc_md *md) {
    if (!md) return;
    cc_mutex_lock(&md->mu);
    clear_locked(md);
    md->sess = 0;
    cc_mutex_unlock(&md->mu);
}

/* 缓存属于 sess（不是就清空）；持锁调用 */
static void own_locked(cc_md *md, uint64_t sess) {
    if (md->sess == sess) return;
    clear_locked(md);
    md->sess = sess;
}

size_t cc_md_test_cutoffs(cc_md *md) {
    if (!md) return 0;
    cc_mutex_lock(&md->mu);
    size_t n = md->ncut;
    cc_mutex_unlock(&md->mu);
    return n;
}

/* ---------------------------------------------------------------- 本地应用（后台线程） */

static struct cc_tl *cur_tl(cc_md *md) { return md->h.tl ? md->h.tl(md->h.ctx) : NULL; }
static struct cc_db *cur_db(cc_md *md) { return md->h.db ? md->h.db(md->h.ctx) : NULL; }
static uint32_t feats(cc_md *md) { return md->h.features ? md->h.features(md->h.ctx) : 0; }

typedef struct {
    const char *const *ids;
    size_t n;
    int reason;
    const char *by, *at;
    bool admin;
    uint32_t features;
    int64_t cut_us; /* 清空标记：<= cut 的未删除行（0 = 按 ids） */
} mark_ctx;

static bool in_ids(const mark_ctx *k, const char *id) {
    for (size_t i = 0; i < k->n; i++)
        if (k->ids[i] && strcmp(k->ids[i], id) == 0) return true;
    return false;
}

/* 清空标记的对象：未删除、不是系统消息 */
static bool clear_target(const char *json) {
    cj_doc *d = cj_read(json, strlen(json), NULL);
    cj_val *root = cj_doc_get_root(d);
    const char *t = jstr(root, "message_type");
    bool ok = cj_is_obj(root) && !jbool(root, "is_deleted") && !(t && !strcmp(t, "system"));
    cj_doc_free(d);
    return ok;
}

/* 窗口改写：命中的行标为已删除；引用了它们的行改引用占位 */
static char *rewrite_fn(void *u, const char *id, int64_t sort_us, bool local, const char *json) {
    const mark_ctx *k = (const mark_ctx *)u;
    if (local) return NULL;
    if (k->cut_us > 0) {
        if (sort_us > k->cut_us || !clear_target(json)) return NULL;
        return cc_md_mark_deleted(json, k->reason, k->by, false, k->at, k->features, NULL);
    }
    if (in_ids(k, id)) return cc_md_mark_deleted(json, k->reason, k->by, k->admin, k->at, k->features, NULL);
    return cc_md_mark_quote(json, k->ids, k->n);
}

/* 本地缓存：按同样规则改写该会话缓存里的已确认行（最多 CC_DB_MAX_MSGS 条，即缓存上限）；服务端不再返回给本人的删除 */
static void apply_db(cc_md *md, const char *room, const mark_ctx *k) {
    struct cc_db *db = cur_db(md);
    if (!db) return;
    cc_db_msg *rows = NULL;
    size_t n = 0;
    cc_db_room_info info;
    memset(&info, 0, sizeof info);
    if (cc_db_msgs_latest(db, room, CC_DB_MAX_MSGS, &rows, &n, &info) != 0) return;
    char **ups = n ? calloc(n, sizeof *ups) : NULL;
    const char **dels = n ? calloc(n, sizeof *dels) : NULL;
    size_t nu = 0, nd = 0;
    for (size_t i = 0; ups && dels && i < n; i++) {
        if (rows[i].state != CC_DB_SENT || !strncmp(rows[i].id, CC_DB_LOCAL_PREFIX, strlen(CC_DB_LOCAL_PREFIX))) continue;
        bool target = k->cut_us > 0 ? rows[i].sort_us <= k->cut_us && clear_target(rows[i].json) : in_ids(k, rows[i].id);
        if (target) {
            bool keeps = false;
            char *nj = cc_md_mark_deleted(rows[i].json, k->reason, k->by, k->admin && !k->cut_us, k->at, k->features, &keeps);
            if (nj && keeps) ups[nu++] = nj;
            else {
                free(nj);
                dels[nd++] = rows[i].id;
            }
        } else if (!k->cut_us) {
            char *nj = cc_md_mark_quote(rows[i].json, k->ids, k->n);
            if (nj) ups[nu++] = nj;
        }
    }
    if (nu || nd) {
        int rc = cc_db_msgs_apply(db, room, (const char *const *)ups, nu, dels, nd, -1);
        if (rc != 0) cc_log(CC_LOG_WARN, TAG, "cache apply rc=%d", rc);
    }
    for (size_t i = 0; i < nu; i++) free(ups[i]);
    free(ups);
    free(dels);
    cc_db_msgs_free(rows, n);
}

/* 撤回（一批同一原因）：窗口与缓存 */
static void apply_recalled(cc_md *md, const char *room, const char *const *ids, size_t n, int reason, const char *by,
                           bool admin, const char *at) {
    if (!n) return;
    mark_ctx k = { ids, n, reason ? reason : (admin ? CC_DEL_RECALLED_BY_ADMIN : CC_DEL_RECALLED), by, at, admin, feats(md), 0 };
    cc_tl_hook_rewrite(cur_tl(md), room, rewrite_fn, &k);
    apply_db(md, room, &k);
}

/* 对方清空 / 为对方删除且本人保留：cut_us 及之前的未删除行标为 reason */
static void apply_retained_clear(cc_md *md, const char *room, int64_t cut_us, int reason, const char *by, const char *at) {
    if (cut_us <= 0) return;
    mark_ctx k = { NULL, 0, reason, by, at, false, feats(md), cut_us };
    cc_tl_hook_rewrite(cur_tl(md), room, rewrite_fn, &k);
    apply_db(md, room, &k);
}

/* 仅自己删除：窗口与缓存删除 */
static void apply_removed(cc_md *md, const char *room, const char *const *ids, size_t n) {
    if (!n) return;
    cc_tl_hook_remove(cur_tl(md), room, ids, n);
    struct cc_db *db = cur_db(md);
    if (db) {
        int rc = cc_db_msgs_apply(db, room, NULL, 0, ids, n, -1);
        if (rc != 0) cc_log(CC_LOG_WARN, TAG, "cache delete rc=%d", rc);
    }
}

/* 截断：只在截断点前进时做（同一会话重复同步不反复扫缓存）；force 时照做（实时事件）。
 * 截断点只在本地缓存截断成功后才记下：db 为 NULL（账号数据没打开）或截断失败时不记，下次同步再做（T084 复核 A5）。 */
static bool cut_known(cc_md *md, uint64_t sess, const char *room, int64_t cut_us) {
    cc_mutex_lock(&md->mu);
    own_locked(md, sess);
    bool known = false;
    for (size_t i = 0; i < md->ncut && !known; i++) known = !strcmp(md->cuts[i].room, room) && md->cuts[i].cut >= cut_us;
    cc_mutex_unlock(&md->mu);
    return known;
}

static void cut_remember(cc_md *md, uint64_t sess, const char *room, int64_t cut_us) {
    cc_mutex_lock(&md->mu);
    own_locked(md, sess);
    size_t i = 0;
    while (i < md->ncut && strcmp(md->cuts[i].room, room) != 0) i++;
    if (i < md->ncut) {
        if (cut_us > md->cuts[i].cut) md->cuts[i].cut = cut_us;
    } else if (md->ncut < CUT_MAX) {
        if (md->ncut == md->capcut) {
            size_t nc = md->capcut ? md->capcut * 2 : 32;
            cut_entry *nv = realloc(md->cuts, nc * sizeof *nv);
            if (nv) {
                md->cuts = nv;
                md->capcut = nc;
            }
        }
        char *r = md->ncut < md->capcut ? dups(room) : NULL;
        if (r) {
            md->cuts[md->ncut].room = r;
            md->cuts[md->ncut++].cut = cut_us;
        }
    }
    cc_mutex_unlock(&md->mu);
}

static void apply_cutoff(cc_md *md, uint64_t sess, const char *room, int64_t cut_us, bool force) {
    if (cut_us <= 0 || !room) return;
    if (!force && cut_known(md, sess, room, cut_us)) return;
    struct cc_db *db = cur_db(md);
    bool done = false;
    if (db) {
        size_t removed = 0;
        int rc = cc_db_msgs_truncate(db, room, cut_us, &removed);
        if (rc != 0) cc_log(CC_LOG_WARN, TAG, "truncate rc=%d", rc);
        done = rc == 0;
    }
    if (done) cut_remember(md, sess, room, cut_us);
    cc_tl_apply_cutoff(cur_tl(md), room, cut_us);
}

void cc_md_cutoffs(cc_md *md, uint64_t sess, const char *const *rooms, const int64_t *cut_us, size_t n) {
    if (!md || !sess || md->h.session(md->h.ctx, NULL, 0) != sess) return;
    for (size_t i = 0; i < n; i++) apply_cutoff(md, sess, rooms[i], cut_us[i], false);
}

/* ---------------------------------------------------------------- peer-events 缓存 */

/* 写入缓存；内容变了返回 true */
static bool peer_put(cc_md *md, uint64_t sess, const char *room, const char *json) {
    cc_mutex_lock(&md->mu);
    own_locked(md, sess);
    size_t i = 0;
    while (i < md->npeer && strcmp(md->peer[i].room, room) != 0) i++;
    bool changed;
    if (i < md->npeer) {
        changed = strcmp(md->peer[i].json, json) != 0;
        char *nj = changed ? dups(json) : NULL;
        if (nj) {
            free(md->peer[i].json);
            md->peer[i].json = nj;
        }
    } else {
        changed = true;
        if (md->npeer == PEER_CACHE_MAX) { /* 满了挤掉最早的一个 */
            free(md->peer[0].room);
            free(md->peer[0].json);
            memmove(&md->peer[0], &md->peer[1], (PEER_CACHE_MAX - 1) * sizeof md->peer[0]);
            md->npeer--;
        }
        char *r = dups(room), *j = dups(json);
        if (r && j) {
            md->peer[md->npeer].room = r;
            md->peer[md->npeer++].json = j;
        } else {
            free(r);
            free(j);
        }
    }
    cc_mutex_unlock(&md->mu);
    return changed;
}

int cc_md_peer_get(cc_md *md, const char *room, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    if (!md || !room) return 0;
    int rc = 0;
    cc_mutex_lock(&md->mu);
    for (size_t i = 0; i < md->npeer; i++) {
        if (strcmp(md->peer[i].room, room) != 0) continue;
        size_t n = strlen(md->peer[i].json);
        if (!buf || n + 1 > cap) rc = CC_ERR_TOO_BIG;
        else {
            memcpy(buf, md->peer[i].json, n + 1);
            rc = (int)n;
        }
        break;
    }
    cc_mutex_unlock(&md->mu);
    return rc;
}

static char *empty_peer(const char *room) {
    cj_doc *d = cj_read("{}", 2, NULL);
    char *s = cc_md_peer_normalize(room, cj_doc_get_root(d));
    cj_doc_free(d);
    return s;
}

static void run_peer(cc_md *md, cc_req req, const char *room, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(md, sess, NULL, 0)) {
        if (req) md->h.fail_local(md->h.ctx, req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "会话已变化");
        return;
    }
    char *norm = NULL;
    if (!((feats(md) >> CC_FEAT_PEER_HISTORY_VIEW) & 1u)) { /* 未开通：不请求（服务端 403），显示为空 */
        norm = empty_peer(room);
    } else {
        char path[CC_DB_ID_MAX + 32];
        snprintf(path, sizeof path, "/rooms/%s/peer-events", room);
        cc_api_req q;
        memset(&q, 0, sizeof q);
        q.path = path;
        q.cancel = cancel;
        cc_api_result r;
        memset(&r, 0, sizeof r);
        int rc = md->h.call(md->h.ctx, &q, &r);
        if (!sess_ok(md, sess, NULL, 0)) {
            cc_api_result_free(&r);
            if (req) md->h.fail_local(md->h.ctx, req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "会话已变化");
            return;
        }
        if (rc != 0) {
            if (r.fail == CC_FAIL_FORBIDDEN) { /* 权益刚收窄：提示清掉 */
                char *e = empty_peer(room);
                if (e && peer_put(md, sess, room, e)) md->h.emit(md->h.ctx, CC_EV_PEER_EVENTS, 0, 0, dups(room), dups(e));
                free(e);
            }
            if (req) md->h.emit_fail(md->h.ctx, req, &r, NULL);
            cc_api_result_free(&r);
            return;
        }
        norm = cc_md_peer_normalize(room, r.payload);
        cc_api_result_free(&r);
        if (!norm) {
            if (req) md->h.fail_local(md->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "peer-events 格式不对");
            return;
        }
    }
    if (!norm) {
        if (req) md->h.fail_local(md->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
        return;
    }
    if (peer_put(md, sess, room, norm)) md->h.emit(md->h.ctx, CC_EV_PEER_EVENTS, 0, 0, dups(room), dups(norm));
    if (req) md->h.emit(md->h.ctx, CC_EV_DONE, req, 0, NULL, dups(norm));
    free(norm);
}

/* ---------------------------------------------------------------- 请求 */

typedef struct {
    char **v;
    size_t n, cap;
} strv;

static void sv_free(strv *s) {
    for (size_t i = 0; i < s->n; i++) free(s->v[i]);
    free(s->v);
    memset(s, 0, sizeof *s);
}

static bool sv_has(const strv *s, const char *x) {
    for (size_t i = 0; i < s->n; i++)
        if (!strcmp(s->v[i], x)) return true;
    return false;
}

static bool sv_push(strv *s, const char *x) {
    if (s->n == s->cap) {
        size_t nc = s->cap ? s->cap * 2 : 16;
        char **nv = realloc(s->v, nc * sizeof *nv);
        if (!nv) return false;
        s->v = nv;
        s->cap = nc;
    }
    char *d = dups(x);
    if (!d) return false;
    s->v[s->n++] = d;
    return true;
}

static void w_strv(cj_writer *w, const char *key, const strv *s) {
    cj_w_key(w, key);
    cj_w_arr_begin(w);
    for (size_t i = 0; i < s->n; i++) cj_w_str(w, s->v[i]);
    cj_w_arr_end(w);
}

/* 命令里的 ID 数组（已在提交时校验、去重） */
static bool parse_ids(const char *json, strv *out) {
    memset(out, 0, sizeof *out);
    cj_doc *d = json ? cj_read(json, strlen(json), NULL) : NULL;
    cj_val *arr = cj_doc_get_root(d);
    bool ok = cj_is_arr(arr) && cj_arr_size(arr) > 0;
    for (size_t i = 0; ok && i < cj_arr_size(arr); i++) {
        const char *id = cj_get_str(cj_arr_get(arr, i));
        ok = id_ok(id) && (sv_has(out, id) || sv_push(out, id));
    }
    cj_doc_free(d);
    if (!ok) sv_free(out);
    return ok;
}

static int post_ids(cc_md *md, const char *path, const strv *ids, size_t from, size_t to, cc_net_cancel *cancel,
                    cc_api_result *r) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "message_ids");
    cj_w_arr_begin(&w);
    for (size_t i = from; i < to; i++) cj_w_str(&w, ids->v[i]);
    cj_w_arr_end(&w);
    cj_w_obj_end(&w);
    char *body = cj_w_finish(&w, NULL);
    memset(r, 0, sizeof *r);
    if (!body) {
        r->fail = CC_FAIL_UNKNOWN;
        r->net_err = CC_ERR_NOMEM;
        snprintf(r->message, sizeof r->message, "内存不足");
        return -1;
    }
    cc_api_req q;
    memset(&q, 0, sizeof q);
    q.method = "POST";
    q.path = path;
    q.json = body;
    q.cancel = cancel;
    int rc = md->h.call(md->h.ctx, &q, r);
    free(body);
    return rc;
}

/* 网络类失败（结果不确定或暂时）：中止整批 */
static bool transient(const cc_api_result *r) {
    return r->fail == CC_FAIL_OFFLINE || r->fail == CC_FAIL_TIMEOUT || r->fail == CC_FAIL_CANCELLED ||
           r->fail == CC_FAIL_SERVER || r->fail == CC_FAIL_UNAUTHORIZED || r->fail == CC_FAIL_UPGRADE_REQUIRED ||
           r->fail == CC_FAIL_INVALID_RESPONSE || r->fail == CC_FAIL_DECODING;
}

static bool relay_conflict(const cc_api_result *r) { return r->has_code && r->code == 40902; }

/* 撤回的原因：别人的消息由本人撤回即管理员撤回；行不在本地时按本人撤回（宁可先保留原文，之后 message_update 纠正） */
static bool by_admin_guess(cc_md *md, const char *room, const char *id, const char *uid) {
    char *json = cc_tl_hook_get(cur_tl(md), room, id);
    if (!json) {
        struct cc_db *db = cur_db(md);
        cc_db_msg m;
        if (db && cc_db_msg_get(db, room, id, &m) == 0) {
            json = m.json;
            m.json = NULL;
            cc_db_msg_clear(&m);
        }
    }
    bool admin = false;
    if (json) {
        cj_doc *d = cj_read(json, strlen(json), NULL);
        const char *s = jstr(cj_doc_get_root(d), "sender_id");
        admin = s && uid && *uid && strcmp(s, uid) != 0;
        cj_doc_free(d);
        free(json);
    }
    return admin;
}

/* 一批撤回成功的落地：按是否管理员撤回分成两组，每组一次改写（窗口与缓存各扫一遍、发布一次；T084 复核 A3） */
static void apply_recall_list(cc_md *md, const char *room, const strv *ids, const char *uid) {
    if (!ids->n) return;
    const char **grp[2];
    size_t ng[2] = { 0, 0 };
    grp[0] = calloc(ids->n, sizeof *grp[0]);
    grp[1] = calloc(ids->n, sizeof *grp[1]);
    if (!grp[0] || !grp[1]) { /* 内存不足：逐条（慢但不丢） */
        free(grp[0]);
        free(grp[1]);
        for (size_t i = 0; i < ids->n; i++) {
            bool admin = by_admin_guess(md, room, ids->v[i], uid);
            const char *one[1] = { ids->v[i] };
            apply_recalled(md, room, one, 1, admin ? CC_DEL_RECALLED_BY_ADMIN : CC_DEL_RECALLED, uid, admin, NULL);
        }
        return;
    }
    for (size_t i = 0; i < ids->n; i++) {
        int k = by_admin_guess(md, room, ids->v[i], uid) ? 1 : 0;
        grp[k][ng[k]++] = ids->v[i];
    }
    apply_recalled(md, room, grp[0], ng[0], CC_DEL_RECALLED, uid, false, NULL);
    apply_recalled(md, room, grp[1], ng[1], CC_DEL_RECALLED_BY_ADMIN, uid, true, NULL);
    free(grp[0]);
    free(grp[1]);
}

static void w_skipped(cj_writer *w, const strv *skip_id, const strv *skip_reason) {
    cj_w_key(w, "skipped");
    cj_w_arr_begin(w);
    for (size_t i = 0; i < skip_id->n; i++) {
        cj_w_obj_begin(w);
        cj_w_key(w, "id");
        cj_w_str(w, skip_id->v[i]);
        cj_w_key(w, "reason");
        cj_w_str(w, skip_reason->v[i]);
        cj_w_obj_end(w);
    }
    cj_w_arr_end(w);
}

static char *recall_payload(const char *room, const strv *ok, const strv *skip_id, const strv *skip_reason) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room);
    w_strv(&w, "recalled_ids", ok);
    w_skipped(&w, skip_id, skip_reason);
    cj_w_obj_end(&w);
    return cj_w_finish(&w, NULL);
}

/* 去掉外层花括号："{…}" → "…"（失败事件的附加片段） */
static char *strip_braces(char *s, size_t len) {
    if (!s || len < 2) {
        free(s);
        return NULL;
    }
    memmove(s, s + 1, len - 2);
    s[len - 2] = 0;
    return s;
}

/* 撤回中途失败的附加片段："recalled_ids":[…],"skipped":[…]（已收到的跳过也带上，T084 复核 A6） */
static char *recall_extra(const strv *ok, const strv *skip_id, const strv *skip_reason) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    w_strv(&w, "recalled_ids", ok);
    w_skipped(&w, skip_id, skip_reason);
    cj_w_obj_end(&w);
    size_t len = 0;
    char *s = cj_w_finish(&w, &len);
    return strip_braces(s, len);
}

/* 失败事件的附加片段："<key>":[…已完成的 ID…] */
static char *done_extra(const char *key, const strv *ids) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    w_strv(&w, key, ids);
    cj_w_obj_end(&w);
    size_t len = 0;
    char *s = cj_w_finish(&w, &len);
    return strip_braces(s, len);
}

/* 单条撤回失败的跳过原因（旧服务端逐条回落时用） */
static const char *skip_reason_of(const cc_api_result *r) {
    if (r->fail == CC_FAIL_FORBIDDEN) return "forbidden";
    if (r->fail == CC_FAIL_NOT_FOUND) return "not_found";
    return "rejected";
}

static void run_recall(cc_md *md, cc_req req, const char *room, const char *ids_json, uint64_t sess, cc_net_cancel *cancel) {
    char uid[64];
    strv ids, ok, sk_id, sk_rs;
    memset(&ok, 0, sizeof ok);
    memset(&sk_id, 0, sizeof sk_id);
    memset(&sk_rs, 0, sizeof sk_rs);
    if (!sess_ok(md, sess, uid, sizeof uid)) {
        md->h.fail_local(md->h.ctx, req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "会话已变化");
        return;
    }
    if (!parse_ids(ids_json, &ids)) {
        md->h.fail_local(md->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "参数无效");
        return;
    }
    cc_api_result r;
    memset(&r, 0, sizeof r);
    bool failed = false, single = ids.n == 1;
    char path[CC_DB_ID_MAX * 2 + 48];
    for (size_t from = 0; !single && from < ids.n && !failed; from += CC_MD_CHUNK) {
        size_t to = from + CC_MD_CHUNK < ids.n ? from + CC_MD_CHUNK : ids.n;
        snprintf(path, sizeof path, "/rooms/%s/messages/recall-batch", room);
        int rc = post_ids(md, path, &ids, from, to, cancel, &r);
        if (!sess_ok(md, sess, uid, sizeof uid)) {
            cc_api_result_free(&r);
            sv_free(&ids);
            sv_free(&ok);
            sv_free(&sk_id);
            sv_free(&sk_rs);
            md->h.fail_local(md->h.ctx, req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "会话已变化");
            return;
        }
        /* 旧服务端没有批量接口：逐条。没有该路由时 404；019 前同一路径只挂了 DELETE / PATCH，POST 得到 405（同 Android
         * MessageDeletionApi）。都要求没有业务码（业务 404 不回落） */
        if (rc != 0 && from == 0 && (r.fail == CC_FAIL_NOT_FOUND || r.status == 405) && !r.has_code) {
            cc_api_result_free(&r);
            memset(&r, 0, sizeof r);
            single = true;
            break;
        }
        if (rc != 0) {
            failed = true;
            break;
        }
        const cj_val *rec = cj_obj_get(r.payload, "recalled_ids"), *skipped = cj_obj_get(r.payload, "skipped");
        if (!cj_is_arr(rec)) {
            r.fail = CC_FAIL_DECODING;
            snprintf(r.message, sizeof r.message, "批量撤回响应格式不对");
            failed = true;
            break;
        }
        strv got;
        memset(&got, 0, sizeof got);
        for (size_t i = 0; i < cj_arr_size(rec); i++) {
            const char *id = cj_get_str(cj_arr_get(rec, i));
            if (id && sv_has(&ids, id) && !sv_has(&ok, id)) {
                sv_push(&ok, id);
                sv_push(&got, id);
            }
        }
        for (size_t i = 0; cj_is_arr(skipped) && i < cj_arr_size(skipped); i++) {
            const cj_val *s = cj_arr_get(skipped, i);
            const char *id = jstr(s, "id"), *why = jstr(s, "reason");
            if (id && sv_has(&ids, id) && !sv_has(&sk_id, id)) {
                sv_push(&sk_id, id);
                sv_push(&sk_rs, why ? why : "rejected");
            }
        }
        cc_api_result_free(&r);
        memset(&r, 0, sizeof r);
        apply_recall_list(md, room, &got, uid); /* 每批成功即落地（不等 message_update） */
        sv_free(&got);
    }
    for (size_t i = 0; single && i < ids.n && !failed; i++) {
        if (sv_has(&ok, ids.v[i]) || sv_has(&sk_id, ids.v[i])) continue;
        snprintf(path, sizeof path, "/rooms/%s/messages/%s", room, ids.v[i]);
        cc_api_req q;
        memset(&q, 0, sizeof q);
        q.method = "DELETE";
        q.path = path;
        q.cancel = cancel;
        int rc = md->h.call(md->h.ctx, &q, &r);
        if (!sess_ok(md, sess, uid, sizeof uid)) {
            cc_api_result_free(&r);
            sv_free(&ids);
            sv_free(&ok);
            sv_free(&sk_id);
            sv_free(&sk_rs);
            md->h.fail_local(md->h.ctx, req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "会话已变化");
            return;
        }
        if (rc != 0) {
            if (ids.n == 1 || transient(&r) || relay_conflict(&r)) {
                failed = true;
                break;
            }
            sv_push(&sk_id, ids.v[i]);
            sv_push(&sk_rs, skip_reason_of(&r));
            cc_api_result_free(&r);
            memset(&r, 0, sizeof r);
            continue;
        }
        /* 响应里的删除原因与发送者（019 起不带原文） */
        const cj_val *p = r.payload;
        int reason = jreason(p, "deleted_reason");
        bool admin = reason == CC_DEL_RECALLED_BY_ADMIN || jbool(p, "recalled_by_admin");
        if (!reason) {
            const char *s = jstr(p, "sender_id");
            admin = s && strcmp(s, uid) != 0;
        }
        sv_push(&ok, ids.v[i]);
        const char *one[1] = { ids.v[i] };
        const char *at_s = jstr(p, "deleted_at"); /* 用响应里的删除时间（T084 复核 A8） */
        char *at = at_s && cc_db_time_us(at_s) ? dups(at_s) : NULL;
        cc_api_result_free(&r);
        memset(&r, 0, sizeof r);
        apply_recalled(md, room, one, 1, admin ? CC_DEL_RECALLED_BY_ADMIN : CC_DEL_RECALLED, uid, admin, at);
        free(at);
    }
    if (failed) {
        char *extra = ok.n || sk_id.n ? recall_extra(&ok, &sk_id, &sk_rs) : NULL;
        md->h.emit_fail(md->h.ctx, req, &r, extra);
        free(extra);
    } else {
        char *p = recall_payload(room, &ok, &sk_id, &sk_rs);
        if (p) md->h.emit(md->h.ctx, CC_EV_DONE, req, 0, NULL, p);
        else md->h.fail_local(md->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
    }
    cc_api_result_free(&r);
    sv_free(&ids);
    sv_free(&ok);
    sv_free(&sk_id);
    sv_free(&sk_rs);
}

static char *hide_payload(const char *room, const strv *hidden, const strv *skipped, bool local_only) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room);
    w_strv(&w, "hidden_ids", hidden);
    w_strv(&w, "skipped_ids", skipped);
    cj_w_key(&w, "local_only");
    cj_w_bool(&w, local_only);
    cj_w_obj_end(&w);
    return cj_w_finish(&w, NULL);
}

static void run_hide(cc_md *md, cc_req req, const char *room, const char *ids_json, uint64_t sess, cc_net_cancel *cancel) {
    strv ids, hidden, skipped;
    memset(&hidden, 0, sizeof hidden);
    memset(&skipped, 0, sizeof skipped);
    if (!sess_ok(md, sess, NULL, 0)) {
        md->h.fail_local(md->h.ctx, req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "会话已变化");
        return;
    }
    if (!parse_ids(ids_json, &ids)) {
        md->h.fail_local(md->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "参数无效");
        return;
    }
    bool local_only = md->h.relay_only && md->h.relay_only(md->h.ctx) == 1;
    bool failed = false;
    cc_api_result r;
    memset(&r, 0, sizeof r);
    char path[CC_DB_ID_MAX + 48];
    snprintf(path, sizeof path, "/rooms/%s/messages/hide", room);
    size_t from = 0;
    for (; !local_only && from < ids.n; from += CC_MD_CHUNK) {
        size_t to = from + CC_MD_CHUNK < ids.n ? from + CC_MD_CHUNK : ids.n;
        int rc = post_ids(md, path, &ids, from, to, cancel, &r);
        if (!sess_ok(md, sess, NULL, 0)) {
            cc_api_result_free(&r);
            sv_free(&ids);
            sv_free(&hidden);
            sv_free(&skipped);
            md->h.fail_local(md->h.ctx, req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "会话已变化");
            return;
        }
        if (rc != 0 && relay_conflict(&r)) { /* relay_only：服务端没有消息，剩下的只在本地删 */
            cc_api_result_free(&r);
            memset(&r, 0, sizeof r);
            local_only = true;
            break;
        }
        if (rc != 0) {
            failed = true;
            break;
        }
        const cj_val *h = cj_obj_get(r.payload, "hidden_ids"), *s = cj_obj_get(r.payload, "skipped_ids");
        if (!cj_is_arr(h)) {
            r.fail = CC_FAIL_DECODING;
            snprintf(r.message, sizeof r.message, "隐藏响应格式不对");
            failed = true;
            break;
        }
        strv got;
        memset(&got, 0, sizeof got);
        for (int pass = 0; pass < 2; pass++) {
            const cj_val *arr = pass ? s : h;
            for (size_t i = 0; cj_is_arr(arr) && i < cj_arr_size(arr); i++) {
                const char *id = cj_get_str(cj_arr_get(arr, i));
                if (!id || !sv_has(&ids, id) || sv_has(&hidden, id) || sv_has(&skipped, id)) continue;
                sv_push(pass ? &skipped : &hidden, id);
                sv_push(&got, id); /* 服务端不认得的（skipped）本地也删：它们不会再出现 */
            }
        }
        cc_api_result_free(&r);
        memset(&r, 0, sizeof r);
        apply_removed(md, room, (const char *const *)got.v, got.n);
        sv_free(&got);
    }
    if (local_only && !failed) {
        strv rest;
        memset(&rest, 0, sizeof rest);
        for (size_t i = from; i < ids.n; i++)
            if (!sv_has(&hidden, ids.v[i]) && !sv_has(&skipped, ids.v[i])) {
                sv_push(&hidden, ids.v[i]);
                sv_push(&rest, ids.v[i]);
            }
        apply_removed(md, room, (const char *const *)rest.v, rest.n);
        sv_free(&rest);
    }
    if (failed) {
        char *extra = hidden.n ? done_extra("hidden_ids", &hidden) : NULL;
        md->h.emit_fail(md->h.ctx, req, &r, extra);
        free(extra);
    } else {
        char *p = hide_payload(room, &hidden, &skipped, local_only);
        if (p) md->h.emit(md->h.ctx, CC_EV_DONE, req, 0, NULL, p);
        else md->h.fail_local(md->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
    }
    cc_api_result_free(&r);
    sv_free(&ids);
    sv_free(&hidden);
    sv_free(&skipped);
}

static void run_chat_delete(cc_md *md, cc_req req, const char *room, int flags, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(md, sess, NULL, 0)) {
        md->h.fail_local(md->h.ctx, req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "会话已变化");
        return;
    }
    char path[CC_DB_ID_MAX + 32];
    snprintf(path, sizeof path, "/chats/%s/delete", room);
    char body[64];
    snprintf(body, sizeof body, "{\"for_both\":%s,\"leave_group\":%s}", (flags & CC_MD_FOR_BOTH) ? "true" : "false",
             (flags & CC_MD_LEAVE_GROUP) ? "true" : "false");
    cc_api_req q;
    memset(&q, 0, sizeof q);
    q.method = "POST";
    q.path = path;
    q.json = body;
    q.cancel = cancel;
    cc_api_result r;
    memset(&r, 0, sizeof r);
    int rc = md->h.call(md->h.ctx, &q, &r);
    if (!sess_ok(md, sess, NULL, 0)) {
        cc_api_result_free(&r);
        md->h.fail_local(md->h.ctx, req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "会话已变化");
        return;
    }
    if (rc != 0) {
        md->h.emit_fail(md->h.ctx, req, &r, NULL);
        cc_api_result_free(&r);
        return;
    }
    const char *at = jstr(r.payload, "deleted_at");
    int64_t cut = at ? cc_db_time_us(at) : 0;
    if (!cut) {
        cc_api_result_free(&r);
        md->h.fail_local(md->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "删除聊天响应格式不对");
        return;
    }
    apply_cutoff(md, sess, room, cut, true);
    if (md->h.chat_removed)
        md->h.chat_removed(md->h.ctx, sess, room, at, jbool(r.payload, "for_both"), jbool(r.payload, "left_group"));
    char *p = cj_val_write(r.payload, NULL);
    cc_api_result_free(&r);
    md->h.emit(md->h.ctx, CC_EV_DONE, req, 0, NULL, p);
}

/* ---------------------------------------------------------------- 编辑（T030） */

typedef struct {
    const char *id, *content, *edited_at;
    const char *orig; /* 本机编辑带的新原文（NULL = 清掉） */
    size_t hits;
    bool deleted; /* 本地这一行已撤回 / 删除 */
} edit_ctx;

static bool json_deleted(const char *json) {
    cj_doc *d = json ? cj_read(json, strlen(json), NULL) : NULL;
    const cj_val *root = cj_doc_get_root(d);
    const cj_val *dv = cj_obj_get(root, "is_deleted"), *rv = cj_obj_get(root, "deleted_reason");
    bool del = (cj_is_bool(dv) && cj_get_bool(dv)) || (cj_is_int(rv) && cj_get_sint(rv) != 0);
    cj_doc_free(d);
    return del;
}

static char *edit_rewrite(void *u, const char *id, int64_t sort_us, bool local, const char *json) {
    (void)sort_us;
    edit_ctx *k = (edit_ctx *)u;
    if (local || strcmp(id, k->id) != 0) return NULL;
    k->hits++;
    if (json_deleted(json)) {
        k->deleted = true;
        return NULL;
    }
    return cc_tl_edit_patch_ex(json, k->content, k->edited_at, CC_TL_ORIG_SET, k->orig);
}

/* 编辑结果写进窗口与缓存（缓存里没有这一行就不建）；末条预览交给会话列表 */
static void apply_edit(cc_md *md, uint64_t sess, const char *room, const char *id, const char *content,
                       const char *edited_at, const char *orig) {
    edit_ctx k = { id, content, edited_at, orig, 0, false };
    cc_tl_hook_rewrite(cur_tl(md), room, edit_rewrite, &k);
    struct cc_db *db = cur_db(md);
    cc_db_msg m;
    if (db && cc_db_msg_get(db, room, id, &m) == 0) {
        if (m.state == CC_DB_SENT && json_deleted(m.json)) k.deleted = true;
        char *nj = m.state == CC_DB_SENT ? cc_tl_edit_patch_ex(m.json, content, edited_at, CC_TL_ORIG_SET, orig) : NULL;
        cc_db_msg_clear(&m);
        if (nj) {
            const char *one[1] = { nj };
            int rc = cc_db_msgs_apply(db, room, one, 1, NULL, 0, -1);
            if (rc != 0) cc_log(CC_LOG_WARN, TAG, "edit cache apply rc=%d", rc);
            free(nj);
        }
    }
    /* 本地已撤回 / 删除：结果不落地，会话列表预览也不改（复核 4） */
    if (!k.deleted && md->h.edited) md->h.edited(md->h.ctx, sess, room, id, content, edited_at);
}

/* 本地这一行的正文（窗口优先，其次缓存），没有为 NULL；*deleted 为是否已删除 */
static char *local_content(cc_md *md, const char *room, const char *id, bool *deleted, char **orig) {
    *deleted = false;
    if (orig) *orig = NULL;
    char *json = cc_tl_hook_get(cur_tl(md), room, id);
    if (!json) {
        struct cc_db *db = cur_db(md);
        cc_db_msg m;
        if (db && cc_db_msg_get(db, room, id, &m) == 0) {
            json = m.json;
            m.json = NULL;
            cc_db_msg_clear(&m);
        }
    }
    if (!json) return NULL;
    cj_doc *d = cj_read(json, strlen(json), NULL);
    cj_val *root = cj_doc_get_root(d);
    const char *c = jstr(root, "content");
    *deleted = jbool(root, "is_deleted");
    char *out = c ? dups(c) : NULL;
    const char *o = jstr(root, "original_text");
    if (orig && o && *o) *orig = dups(o);
    cj_doc_free(d);
    free(json);
    return out;
}

static char *edit_payload(const char *room, const char *id, const char *content, const char *edited_at, bool unchanged,
                          const cj_val *message) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room);
    cj_w_key(&w, "message_id");
    cj_w_str(&w, id);
    cj_w_key(&w, "unchanged");
    cj_w_bool(&w, unchanged);
    cj_w_key(&w, "content");
    cj_w_str(&w, content);
    cj_w_key(&w, "edited_at");
    cj_w_str(&w, edited_at);
    if (message) {
        cj_w_key(&w, "message");
        cj_w_val(&w, message);
    }
    cj_w_obj_end(&w);
    return cj_w_finish(&w, NULL);
}

static void run_edit(cc_md *md, cc_req req, const char *room, const char *arg, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(md, sess, NULL, 0)) {
        md->h.fail_local(md->h.ctx, req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "会话已变化");
        return;
    }
    cj_doc *ad = arg ? cj_read(arg, strlen(arg), NULL) : NULL;
    cj_val *av = cj_doc_get_root(ad);
    const char *id = jstr(av, "id"), *content = jstr(av, "content");
    const char *want_orig = jstr(av, "original");
    if (want_orig && !*want_orig) want_orig = NULL;
    if (!id_ok(room) || !id_ok(id) || !content || !*content) {
        cj_doc_free(ad);
        md->h.fail_local(md->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "参数无效");
        return;
    }
    /* 正文没变（同 iOS saveEdit）：不发请求 */
    bool deleted = false;
    char *cur_orig = NULL;
    char *cur = local_content(md, room, id, &deleted, &cur_orig);
    if (cur && !deleted) {
        size_t cl = 0, off = cc_utf8_trim_space(cur, strlen(cur), &cl);
        bool same_orig = want_orig ? cur_orig && !strcmp(cur_orig, want_orig) : !cur_orig;
        if (cl == strlen(content) && memcmp(cur + off, content, cl) == 0 && same_orig) { /* 原文变了照常提交 */
            free(cur);
            free(cur_orig);
            char *p = edit_payload(room, id, content, NULL, true, NULL);
            cj_doc_free(ad);
            if (p) md->h.emit(md->h.ctx, CC_EV_DONE, req, 0, NULL, p);
            else md->h.fail_local(md->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
            return;
        }
    }
    free(cur);
    free(cur_orig);
    char path[CC_DB_ID_MAX * 2 + 32];
    snprintf(path, sizeof path, "/rooms/%s/messages/%s", room, id);
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "content");
    cj_w_str(&w, content);
    if (want_orig) { /* 没带就是清空（服务端语义），所以编辑已翻译的消息每次都要带上 */
        cj_w_key(&w, "original_text");
        cj_w_str(&w, want_orig);
    }
    cj_w_obj_end(&w);
    char *body = cj_w_finish(&w, NULL);
    if (!body) {
        cj_doc_free(ad);
        md->h.fail_local(md->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
        return;
    }
    cc_api_req q;
    memset(&q, 0, sizeof q);
    q.method = "PATCH";
    q.path = path;
    q.json = body;
    q.cancel = cancel;
    cc_api_result r;
    memset(&r, 0, sizeof r);
    int rc = md->h.call(md->h.ctx, &q, &r);
    free(body);
    if (!sess_ok(md, sess, NULL, 0)) {
        cc_api_result_free(&r);
        cj_doc_free(ad);
        md->h.fail_local(md->h.ctx, req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "会话已变化");
        return;
    }
    if (rc != 0) {
        md->h.emit_fail(md->h.ctx, req, &r, NULL);
        cc_api_result_free(&r);
        cj_doc_free(ad);
        return;
    }
    const cj_val *p = r.payload;
    const char *rid = jstr(p, "id"), *rcontent = jstr(p, "content"), *rroom = jstr(p, "room_id");
    if (!cj_is_obj(p) || !rid || strcmp(rid, id) != 0 || !rcontent || (rroom && strcmp(rroom, room) != 0)) {
        cc_api_result_free(&r);
        cj_doc_free(ad);
        md->h.fail_local(md->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "编辑响应格式不对");
        return;
    }
    const char *ea = jstr(p, "edited_at");
    if (ea && !cc_db_time_us(ea)) ea = NULL;
    apply_edit(md, sess, room, id, rcontent, ea, want_orig);
    char *out = edit_payload(room, id, rcontent, ea, false, p);
    cc_api_result_free(&r);
    cj_doc_free(ad);
    if (out) md->h.emit(md->h.ctx, CC_EV_DONE, req, 0, NULL, out);
    else md->h.fail_local(md->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
}

/* ---------------------------------------------------------------- 实时事件 */

bool cc_md_wants(int kind, const char *text, size_t len) {
    switch (kind) {
    case CC_WSE_MESSAGES_HIDDEN:
    case CC_WSE_ROOM_HISTORY_CLEARED:
    case CC_WSE_CHAT_DELETED:
    case CC_WSE_FRIENDSHIP_DELETED: return true;
    case CC_WSE_MESSAGE_UPDATE: {
        cj_doc *d = text ? cj_read(text, len, NULL) : NULL;
        cj_val *root = cj_doc_get_root(d);
        const char *ut = jstr(root, "update_type");
        bool del = ut ? strcmp(ut, "deleted") == 0 : jbool(root, "is_deleted");
        cj_doc_free(d);
        return del;
    }
    default: return false;
    }
}

static void run_ws(cc_md *md, int kind, const char *text, uint64_t sess) {
    char uid[64];
    if (!text || !sess_ok(md, sess, uid, sizeof uid)) return;
    cj_doc *d = cj_read(text, strlen(text), NULL);
    cj_val *v = cj_doc_get_root(d);
    const char *room = jstr(v, "room_id");
    if (!cj_is_obj(v) || (kind != CC_WSE_FRIENDSHIP_DELETED && !id_ok(room))) {
        cj_doc_free(d);
        return;
    }
    switch (kind) {
    case CC_WSE_MESSAGE_UPDATE: {
        const char *mid = jstr(v, "message_id");
        if (!mid) mid = jstr(v, "id");
        if (!id_ok(mid)) break;
        bool admin = jbool(v, "recalled_by_admin");
        int reason = jreason(v, "deleted_reason");
        if (reason == CC_DEL_RECALLED_BY_ADMIN) admin = true;
        const char *by = jstr(v, "deleted_by");
        if (!by) by = jstr(v, "recalled_by");
        const char *one[1] = { mid };
        apply_recalled(md, room, one, 1, reason ? reason : (admin ? CC_DEL_RECALLED_BY_ADMIN : CC_DEL_RECALLED), by, admin,
                       jstr(v, "deleted_at"));
        break;
    }
    case CC_WSE_MESSAGES_HIDDEN: {
        const cj_val *arr = cj_obj_get(v, "message_ids");
        size_t n = cj_is_arr(arr) ? cj_arr_size(arr) : 0;
        const char **ids = n ? calloc(n, sizeof *ids) : NULL;
        size_t k = 0;
        for (size_t i = 0; ids && i < n; i++) {
            const char *id = cj_get_str(cj_arr_get(arr, i));
            if (id_ok(id)) ids[k++] = id;
        }
        apply_removed(md, room, ids, k);
        free(ids);
        break;
    }
    case CC_WSE_ROOM_HISTORY_CLEARED: {
        const char *at = jstr(v, "cleared_at");
        int64_t cut = at ? cc_db_time_us(at) : 0;
        if (!cut) break;
        int reason = jreason(v, "deleted_reason");
        if (!reason) reason = CC_DEL_HISTORY_CLEARED;
        if (jbool(v, "retained")) {
            apply_retained_clear(md, room, cut, reason, jstr(v, "cleared_by"), at);
            if ((feats(md) >> CC_FEAT_PEER_HISTORY_VIEW) & 1u && md->h.enqueue)
                md->h.enqueue(md->h.ctx, CC_MD_CMD_PEER, room, 0, sess);
        } else {
            apply_cutoff(md, sess, room, cut, true);
        }
        break;
    }
    case CC_WSE_CHAT_DELETED: {
        const char *at = jstr(v, "deleted_at");
        int64_t cut = at ? cc_db_time_us(at) : 0;
        if (cut) apply_cutoff(md, sess, room, cut, true);
        break;
    }
    case CC_WSE_FRIENDSHIP_DELETED: {
        const char *user = jstr(v, "user_id");
        if (!user || !((feats(md) >> CC_FEAT_PEER_HISTORY_VIEW) & 1u) || !md->h.room_of_friend) break;
        char *r = md->h.room_of_friend(md->h.ctx, user);
        if (r && md->h.enqueue) md->h.enqueue(md->h.ctx, CC_MD_CMD_PEER, r, 0, sess);
        free(r);
        break;
    }
    default: break;
    }
    cj_doc_free(d);
}

void cc_md_run(cc_md *md, int kind, cc_req req, const char *a, const char *c, int code, uint64_t sess,
               cc_net_cancel *cancel) {
    if (!md) return;
    switch (kind) {
    case CC_MD_CMD_RECALL: run_recall(md, req, a, c, sess, cancel); break;
    case CC_MD_CMD_HIDE: run_hide(md, req, a, c, sess, cancel); break;
    case CC_MD_CMD_CHAT_DELETE: run_chat_delete(md, req, a, code, sess, cancel); break;
    case CC_MD_CMD_PEER: run_peer(md, req, a, sess, cancel); break;
    case CC_MD_CMD_WS: run_ws(md, code, a, sess); break;
    case CC_MD_CMD_EDIT: run_edit(md, req, a, c, sess, cancel); break;
    default: break;
    }
}
