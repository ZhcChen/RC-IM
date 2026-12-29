/* 用户资料、在线状态、群资料与成员、共享媒体（合同与缓存策略见 profile.h）。 */
#include "profile.h"
#include "db.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "json.h"
#include "log.h"
#include "model_json.h"
#include "thread.h"

#define TAG "profile"
#define ID_MAX 128
#define MEMBERS_PAGE_MAX 500

/* ---------------------------------------------------------------- 结构 */

typedef struct {
    char *id;
    char *inner;   /* 资料对象去掉外层花括号后的内容（见 user_json），不含 loaded_at_ms 与 presence */
    int64_t loaded_ms;
    uint64_t used;
    bool restricted; /* 群成员资料受限（40305）：不给在线状态 */
} user_e;

typedef struct {
    char *id;
    bool online;
    int64_t last_ms;
    char *last_iso;
    int bucket;
    int64_t fetched_ms;
    uint64_t seq; /* 最近一次写入的 tick（满了丢最旧的） */
} pres_e;

typedef struct {
    char *uid, *username, *nickname, *remark, *avatar_url, *avatar_key, *joined_at;
    int role;
} member;

typedef struct {
    char *room, *name, *desc, *avatar_url, *avatar_key, *room_type, *owner;
    member *m;     /* 显示顺序：群主、管理员、成员，同角色按入群先后 */
    size_t n;
    size_t *by_id; /* m 的下标，按 uid 排序（二分查找角色） */
    bool has_ann;
    char *ann_content, *ann_by, *ann_at;
    cc_group_policy set; /* 群设置（GET /rooms/{id}/settings）；set.settings_known 为 false 时没取到 */
    int64_t loaded_ms;
    uint64_t used;
    bool reload_queued; /* 已排了整表重拉（run_group 开始时清除）：WS 连串事件只排一次 */
} group_e;

struct cc_pf {
    cc_pf_host h;
    cc_mutex mu; /* 保护以下字段 */
    uint64_t sess;
    char me[ID_MAX + 1];
    user_e users[PF_USERS_MAX];
    size_t nusers;
    pres_e *pres; /* 按 id 排序 */
    size_t npres, cappres;
    group_e groups[PF_GROUPS_MAX];
    size_t ngroups;
    uint64_t tick;
    bool presence_unsupported;
};

/* ---------------------------------------------------------------- 小工具 */

/* RFC 3339 → 毫秒（null / 不合法为 0） */
static int64_t iso_ms(const char *s) {
    int64_t us = s ? cc_db_time_us(s) : 0;
    return us > 0 ? us / 1000 : 0;
}

int cc_pf_test_dup_fail;

static char *dups(const char *s) {
    if (!s) return NULL;
    if (cc_pf_test_dup_fail > 0 && --cc_pf_test_dup_fail == 0) return NULL; /* 测试：模拟内存不足 */
    size_t n = strlen(s);
    char *d = malloc(n + 1);
    if (d) memcpy(d, s, n + 1);
    return d;
}

static void set_str(char **dst, const char *s) {
    char *d = s ? dups(s) : NULL;
    if (s && !d) return; /* 内存不足：保留旧值 */
    free(*dst);
    *dst = d;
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

/* id 比较不分大小写（服务端 UUID 有大写也有小写；同 groups.c） */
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

int cc_pf_role_from(const char *s) {
    if (s && !strcmp(s, "owner")) return CC_GROUP_ROLE_OWNER;
    if (s && !strcmp(s, "admin")) return CC_GROUP_ROLE_ADMIN;
    return CC_GROUP_ROLE_MEMBER;
}

static const char *role_name(int r) {
    return r == CC_GROUP_ROLE_OWNER ? "owner" : r == CC_GROUP_ROLE_ADMIN ? "admin" : "member";
}

static int bucket_from(const char *s) {
    if (!s) return CC_LAST_SEEN_NONE;
    if (!strcmp(s, "recently")) return CC_LAST_SEEN_RECENTLY;
    if (!strcmp(s, "within_week")) return CC_LAST_SEEN_WITHIN_WEEK;
    if (!strcmp(s, "within_month")) return CC_LAST_SEEN_WITHIN_MONTH;
    if (!strcmp(s, "long_ago")) return CC_LAST_SEEN_LONG_AGO;
    return CC_LAST_SEEN_NONE;
}

static const char *bucket_name(int b) {
    switch (b) {
    case CC_LAST_SEEN_RECENTLY: return "recently";
    case CC_LAST_SEEN_WITHIN_WEEK: return "within_week";
    case CC_LAST_SEEN_WITHIN_MONTH: return "within_month";
    case CC_LAST_SEEN_LONG_AGO: return "long_ago";
    default: return NULL;
    }
}

/* 复制进 buf：返回字节数，放不下 CC_ERR_TOO_BIG（buf 为空串） */
static int copy_out(const char *s, char *buf, size_t cap) {
    size_t n = strlen(s);
    if (n >= cap || n > (size_t)INT32_MAX) {
        buf[0] = 0;
        return CC_ERR_TOO_BIG;
    }
    memcpy(buf, s, n + 1);
    return (int)n;
}

/* ---------------------------------------------------------------- 缓存（调用方持锁） */

static void user_clear(user_e *u) {
    free(u->id);
    free(u->inner);
    memset(u, 0, sizeof *u);
}

static void member_clear(member *m) {
    free(m->uid);
    free(m->username);
    free(m->nickname);
    free(m->remark);
    free(m->avatar_url);
    free(m->avatar_key);
    free(m->joined_at);
    memset(m, 0, sizeof *m);
}

static void members_free(member *m, size_t n, size_t *by_id) {
    for (size_t i = 0; i < n; i++) member_clear(&m[i]);
    free(m);
    free(by_id);
}

static void group_clear(group_e *g) {
    free(g->room);
    free(g->name);
    free(g->desc);
    free(g->avatar_url);
    free(g->avatar_key);
    free(g->room_type);
    free(g->owner);
    members_free(g->m, g->n, g->by_id);
    free(g->ann_content);
    free(g->ann_by);
    free(g->ann_at);
    memset(g, 0, sizeof *g);
}

static void pres_clear_all(cc_pf *pf) {
    for (size_t i = 0; i < pf->npres; i++) {
        free(pf->pres[i].id);
        free(pf->pres[i].last_iso);
    }
    free(pf->pres);
    pf->pres = NULL;
    pf->npres = pf->cappres = 0;
}

static void reset_locked(cc_pf *pf) {
    for (size_t i = 0; i < pf->nusers; i++) user_clear(&pf->users[i]);
    pf->nusers = 0;
    for (size_t i = 0; i < pf->ngroups; i++) group_clear(&pf->groups[i]);
    pf->ngroups = 0;
    pres_clear_all(pf);
    pf->presence_unsupported = false;
    pf->sess = 0;
    pf->me[0] = 0;
}

/* 缓存属于 sess：换了会话先清空。返回 false 表示 sess 为 0。 */
static bool own_locked(cc_pf *pf, uint64_t sess, const char *uid) {
    if (!sess) return false;
    if (pf->sess != sess) {
        reset_locked(pf);
        pf->sess = sess;
        snprintf(pf->me, sizeof pf->me, "%s", uid ? uid : "");
    }
    return true;
}

static user_e *user_find(cc_pf *pf, const char *id) {
    for (size_t i = 0; i < pf->nusers; i++)
        if (!strcmp(pf->users[i].id, id)) return &pf->users[i];
    return NULL;
}

static void user_remove(cc_pf *pf, user_e *u) {
    size_t i = (size_t)(u - pf->users);
    user_clear(u);
    pf->users[i] = pf->users[--pf->nusers];
    memset(&pf->users[pf->nusers], 0, sizeof pf->users[0]);
}

/* 新位置（满了丢最久没用的）；id 已分配好，交给槽位 */
static user_e *user_slot(cc_pf *pf, char *id) {
    user_e *u;
    if (pf->nusers < PF_USERS_MAX) {
        u = &pf->users[pf->nusers++];
    } else {
        size_t old = 0;
        for (size_t i = 1; i < pf->nusers; i++)
            if (pf->users[i].used < pf->users[old].used) old = i;
        u = &pf->users[old];
        user_clear(u);
    }
    u->id = id;
    return u;
}

static group_e *group_find(cc_pf *pf, const char *room) {
    for (size_t i = 0; i < pf->ngroups; i++)
        if (!strcmp(pf->groups[i].room, room)) return &pf->groups[i];
    return NULL;
}

static void group_remove(cc_pf *pf, group_e *g) {
    size_t i = (size_t)(g - pf->groups);
    group_clear(g);
    pf->groups[i] = pf->groups[--pf->ngroups];
    memset(&pf->groups[pf->ngroups], 0, sizeof pf->groups[0]);
}

/* 新位置（满了丢最久没用的，*evicted 交回被丢的 room_id，调用方放锁后推事件并释放）；room 已分配好，交给槽位 */
static group_e *group_slot(cc_pf *pf, char *room, char **evicted) {
    group_e *g;
    *evicted = NULL;
    if (pf->ngroups < PF_GROUPS_MAX) {
        g = &pf->groups[pf->ngroups++];
    } else {
        size_t old = 0;
        for (size_t i = 1; i < pf->ngroups; i++)
            if (pf->groups[i].used < pf->groups[old].used) old = i;
        g = &pf->groups[old];
        *evicted = g->room;
        g->room = NULL;
        group_clear(g);
    }
    g->room = room;
    return g;
}

static size_t pres_lower(const cc_pf *pf, const char *id) {
    size_t lo = 0, hi = pf->npres;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (strcmp(pf->pres[mid].id, id) < 0) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

static pres_e *pres_find(cc_pf *pf, const char *id) {
    size_t i = pres_lower(pf, id);
    return i < pf->npres && !strcmp(pf->pres[i].id, id) ? &pf->pres[i] : NULL;
}

static void pres_remove(cc_pf *pf, const char *id) {
    size_t i = pres_lower(pf, id);
    if (i >= pf->npres || strcmp(pf->pres[i].id, id) != 0) return;
    free(pf->pres[i].id);
    free(pf->pres[i].last_iso);
    memmove(&pf->pres[i], &pf->pres[i + 1], (pf->npres - i - 1) * sizeof *pf->pres);
    pf->npres--;
}

/* 写入一条；返回是否有变化 */
static bool pres_put(cc_pf *pf, const char *id, bool online, const char *iso, int bucket, int64_t now) {
    pres_e *p = pres_find(pf, id);
    int64_t last = iso ? cc_parse_time_ms(iso) : 0;
    if (p) {
        bool ch = p->online != online || p->last_ms != last || p->bucket != bucket;
        p->online = online;
        p->last_ms = last;
        p->bucket = bucket;
        p->fetched_ms = now;
        p->seq = ++pf->tick;
        set_str(&p->last_iso, iso);
        return ch;
    }
    if (pf->npres >= PF_PRESENCE_MAX) { /* 满了丢最久没写过的 */
        size_t old = 0;
        for (size_t i = 1; i < pf->npres; i++)
            if (pf->pres[i].seq < pf->pres[old].seq) old = i;
        char key[ID_MAX + 1];
        snprintf(key, sizeof key, "%s", pf->pres[old].id);
        pres_remove(pf, key);
    }
    if (pf->npres == pf->cappres) {
        size_t nc = pf->cappres ? pf->cappres * 2 : 64;
        pres_e *nv = realloc(pf->pres, nc * sizeof *nv);
        if (!nv) return false;
        pf->pres = nv;
        pf->cappres = nc;
    }
    char *d = dups(id);
    if (!d) return false;
    size_t i = pres_lower(pf, id);
    memmove(&pf->pres[i + 1], &pf->pres[i], (pf->npres - i) * sizeof *pf->pres);
    pres_e *n = &pf->pres[i];
    memset(n, 0, sizeof *n);
    n->id = d;
    n->online = online;
    n->last_ms = last;
    n->bucket = bucket;
    n->fetched_ms = now;
    n->seq = ++pf->tick;
    n->last_iso = dups(iso);
    pf->npres++;
    return true;
}

/* ---------------------------------------------------------------- 成员索引 */

static int role_rank(int r) { return r == CC_GROUP_ROLE_OWNER ? 0 : r == CC_GROUP_ROLE_ADMIN ? 1 : 2; }

/* 显示顺序：角色，再按原顺序（入群先后）——插入排序保持稳定 */
static void order_members(member *m, size_t n) {
    for (size_t i = 1; i < n; i++) {
        member x = m[i];
        size_t j = i;
        while (j > 0 && role_rank(m[j - 1].role) > role_rank(x.role)) {
            m[j] = m[j - 1];
            j--;
        }
        m[j] = x;
    }
}

/* m 的下标按 uid 稳定排序（归并，O(n log n)；同 uid 保持原先后）。返回 malloc 的下标数组，内存不足 NULL。 */
static size_t *sort_by_uid(const member *m, size_t n) {
    size_t *a = malloc((n ? n : 1) * sizeof *a), *t = malloc((n ? n : 1) * sizeof *t);
    if (!a || !t) {
        free(a);
        free(t);
        return NULL;
    }
    for (size_t i = 0; i < n; i++) a[i] = i;
    for (size_t w = 1; w < n; w *= 2) {
        for (size_t lo = 0; lo < n; lo += 2 * w) {
            size_t mid = lo + w < n ? lo + w : n, hi = lo + 2 * w < n ? lo + 2 * w : n;
            size_t i = lo, j = mid, k = lo;
            while (i < mid && j < hi) t[k++] = strcmp(m[a[j]].uid, m[a[i]].uid) < 0 ? a[j++] : a[i++];
            while (i < mid) t[k++] = a[i++];
            while (j < hi) t[k++] = a[j++];
        }
        size_t *x = a;
        a = t;
        t = x;
    }
    free(t);
    return a;
}

/* 重建按 uid 的索引；内存不足返回 false（索引置空，查角色退回线性） */
static bool reindex(group_e *g) {
    free(g->by_id);
    g->by_id = NULL;
    if (!g->n) return true;
    g->by_id = sort_by_uid(g->m, g->n);
    return g->by_id != NULL;
}

static member *member_find(group_e *g, const char *uid) {
    if (!g->by_id) {
        for (size_t i = 0; i < g->n; i++)
            if (!strcmp(g->m[i].uid, uid)) return &g->m[i];
        return NULL;
    }
    size_t lo = 0, hi = g->n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int c = strcmp(g->m[g->by_id[mid]].uid, uid);
        if (c == 0) return &g->m[g->by_id[mid]];
        if (c < 0) lo = mid + 1;
        else hi = mid;
    }
    return NULL;
}

static void member_remove(group_e *g, member *x) {
    size_t i = (size_t)(x - g->m);
    member_clear(x);
    memmove(&g->m[i], &g->m[i + 1], (g->n - i - 1) * sizeof *g->m);
    g->n--;
    reindex(g);
}

static bool member_add(group_e *g, const char *uid, int role) {
    member *nv = realloc(g->m, (g->n + 1) * sizeof *nv);
    if (!nv) return false;
    g->m = nv;
    member *x = &g->m[g->n];
    memset(x, 0, sizeof *x);
    x->uid = dups(uid);
    if (!x->uid) return false;
    x->role = role;
    g->n++;
    order_members(g->m, g->n);
    reindex(g);
    return true;
}

static void member_set_role(group_e *g, member *x, int role) {
    if (x->role == role) return;
    x->role = role;
    order_members(g->m, g->n);
    reindex(g);
}

/* ---------------------------------------------------------------- 生命周期 */

cc_pf *cc_pf_new(const cc_pf_host *h) {
    cc_pf *pf = calloc(1, sizeof *pf);
    if (!pf) return NULL;
    pf->h = *h;
    cc_mutex_init(&pf->mu);
    return pf;
}

void cc_pf_free(cc_pf *pf) {
    if (!pf) return;
    reset_locked(pf);
    cc_mutex_destroy(&pf->mu);
    free(pf);
}

void cc_pf_reset(cc_pf *pf) {
    if (!pf) return;
    cc_mutex_lock(&pf->mu);
    reset_locked(pf);
    cc_mutex_unlock(&pf->mu);
}

static bool sess_ok(cc_pf *pf, uint64_t sess, char *uid, size_t cap) {
    return sess && pf->h.session(pf->h.ctx, uid, cap) == sess;
}

#define CANCELLED(pf, req)                                                                                   \
    do {                                                                                                     \
        if (req) (pf)->h.fail_local((pf)->h.ctx, (req), CC_FAIL_CANCELLED, CC_ERR_ABORTED, "会话已变化");   \
    } while (0)

static int call(cc_pf *pf, const char *method, const char *path, const cc_api_kv *qv, size_t nq, const char *body,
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
    return pf->h.call(pf->h.ctx, &q, r);
}

/* ---------------------------------------------------------------- 在线状态 */

/* 解析 {"presence":[…]}：asked 中服务端没返回的从缓存删除。返回是否有变化；*ok 为响应格式是否正确。 */
static bool presence_apply(cc_pf *pf, uint64_t sess, const char *uid, const cj_val *payload, const char *const *asked,
                           size_t nasked, bool *ok) {
    const cj_val *arr = cj_obj_get(payload, "presence");
    *ok = cj_is_arr(arr);
    if (!*ok) return false;
    int64_t now = wall_ms();
    bool ch = false;
    cc_mutex_lock(&pf->mu);
    if (own_locked(pf, sess, uid)) {
        size_t n = cj_arr_size(arr);
        for (size_t i = 0; i < n; i++) {
            const cj_val *e = cj_arr_get(arr, i);
            const char *id = jstr(e, "user_id");
            if (!id || !id_ok(id)) continue;
            ch |= pres_put(pf, id, jbool(e, "online"), jstr(e, "last_seen_at"), bucket_from(jstr(e, "last_seen_bucket")), now);
        }
        for (size_t k = 0; k < nasked; k++) {
            bool seen = false;
            for (size_t i = 0; i < n && !seen; i++) {
                const char *id = jstr(cj_arr_get(arr, i), "user_id");
                seen = id && !strcmp(id, asked[k]);
            }
            if (!seen && pres_find(pf, asked[k])) {
                pres_remove(pf, asked[k]);
                ch = true;
            }
        }
    }
    cc_mutex_unlock(&pf->mu);
    return ch;
}

static void emit_presence(cc_pf *pf, const char *const *ids, size_t n) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "user_ids");
    cj_w_arr_begin(&w);
    for (size_t i = 0; i < n; i++) cj_w_str(&w, ids[i]);
    cj_w_arr_end(&w);
    cj_w_obj_end(&w);
    char *p = cj_w_finish(&w, NULL);
    if (p) pf->h.emit(pf->h.ctx, CC_EV_PRESENCE, 0, 0, NULL, p);
}

/* 查询并写缓存；返回 0 成功（*changed），1 服务端不支持，-1 失败（r 留给调用方） */
static int presence_fetch(cc_pf *pf, uint64_t sess, const char *const *ids, size_t n, cc_net_cancel *cancel,
                          cc_api_result *r, bool *changed) {
    *changed = false;
    memset(r, 0, sizeof *r);
    cc_mutex_lock(&pf->mu);
    bool unsup = pf->sess == sess && pf->presence_unsupported;
    cc_mutex_unlock(&pf->mu);
    if (unsup) return 1;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "user_ids");
    cj_w_arr_begin(&w);
    for (size_t i = 0; i < n; i++) cj_w_str(&w, ids[i]);
    cj_w_arr_end(&w);
    cj_w_obj_end(&w);
    char *body = cj_w_finish(&w, NULL);
    if (!body) return -1;
    int rc = call(pf, "POST", "/users/presence", NULL, 0, body, cancel, r);
    free(body);
    char uid[ID_MAX + 1] = "";
    if (!sess_ok(pf, sess, uid, sizeof uid)) return -2;
    if (rc != 0) {
        if (r->status == 404 && !r->has_code) { /* 旧服务端没有这个接口：本会话不再请求（同 iOS / Android） */
            cc_mutex_lock(&pf->mu);
            if (own_locked(pf, sess, uid)) pf->presence_unsupported = true;
            cc_mutex_unlock(&pf->mu);
            return 1;
        }
        return -1;
    }
    bool ok = false;
    *changed = presence_apply(pf, sess, uid, r->payload, ids, n, &ok);
    if (!ok) {
        r->fail = CC_FAIL_DECODING;
        return -3;
    }
    return 0;
}

static void run_presence(cc_pf *pf, cc_req req, const char *arg, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(pf, sess, NULL, 0)) {
        CANCELLED(pf, req);
        return;
    }
    cj_doc *d = arg ? cj_read(arg, strlen(arg), NULL) : NULL;
    const cj_val *arr = cj_doc_get_root(d);
    size_t n = cj_arr_size(arr);
    const char **ids = n && n <= CC_PRESENCE_QUERY_MAX ? calloc(n, sizeof *ids) : NULL;
    bool valid = cj_is_arr(arr) && ids;
    for (size_t i = 0; valid && i < n; i++) {
        ids[i] = cj_get_str(cj_arr_get(arr, i));
        valid = ids[i] && id_ok(ids[i]);
    }
    if (!valid) {
        free(ids);
        cj_doc_free(d);
        pf->h.fail_local(pf->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "参数无效");
        return;
    }
    cc_api_result r;
    bool changed = false;
    int rc = presence_fetch(pf, sess, ids, n, cancel, &r, &changed);
    if (rc == -2) {
        CANCELLED(pf, req);
    } else if (rc == 1) {
        pf->h.emit(pf->h.ctx, CC_EV_DONE, req, 0, NULL, dups("{\"supported\":false}"));
    } else if (rc == -3) {
        pf->h.fail_local(pf->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "在线状态响应格式不对");
    } else if (rc != 0) {
        if (r.fail) pf->h.emit_fail(pf->h.ctx, req, &r, NULL);
        else pf->h.fail_local(pf->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
    } else {
        if (changed) emit_presence(pf, ids, n);
        char p[64];
        snprintf(p, sizeof p, "{\"supported\":true,\"count\":%zu}", n);
        pf->h.emit(pf->h.ctx, CC_EV_DONE, req, 0, NULL, dups(p));
    }
    cc_api_result_free(&r);
    free(ids);
    cj_doc_free(d);
}

/* ---------------------------------------------------------------- 用户资料 */

typedef struct {
    const char *user_id, *username, *nickname, *remark, *signature, *phone, *avatar_url, *avatar_key, *pending;
    bool is_friend, is_self, has_pending, deleted, restricted;
} user_fields;

static const char *nonblank(const char *s) {
    if (!s) return NULL;
    for (const char *p = s; *p; p++)
        if (*p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') return s;
    return NULL;
}

/* 资料对象去掉外层花括号的内容（malloc） */
static char *user_inner(const user_fields *f) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "user_id");
    cj_w_str(&w, f->user_id);
    cj_w_key(&w, "username");
    cj_w_str(&w, f->username ? f->username : "");
    cj_w_key(&w, "nickname");
    cj_w_str(&w, nonblank(f->nickname));
    const char *dn = nonblank(f->remark) ? f->remark : nonblank(f->nickname) ? f->nickname : f->username ? f->username : "";
    cj_w_key(&w, "display_name");
    cj_w_str(&w, dn);
    cj_w_key(&w, "remark");
    cj_w_str(&w, nonblank(f->remark));
    cj_w_key(&w, "signature");
    cj_w_str(&w, nonblank(f->signature));
    cj_w_key(&w, "phone");
    cj_w_str(&w, nonblank(f->phone));
    cj_w_key(&w, "avatar_url");
    cj_w_str(&w, nonblank(f->avatar_url));
    cj_w_key(&w, "avatar_object_key");
    cj_w_str(&w, nonblank(f->avatar_key));
    cj_w_key(&w, "is_friend");
    cj_w_bool(&w, f->is_friend);
    cj_w_key(&w, "is_self");
    cj_w_bool(&w, f->is_self);
    cj_w_key(&w, "has_pending_request");
    cj_w_bool(&w, f->has_pending);
    cj_w_key(&w, "pending_direction");
    cj_w_str(&w, f->pending);
    cj_w_key(&w, "account_deleted");
    cj_w_bool(&w, f->deleted);
    cj_w_key(&w, "restricted");
    cj_w_bool(&w, f->restricted);
    cj_w_obj_end(&w);
    size_t len = 0;
    char *s = cj_w_finish(&w, &len);
    if (!s || len < 2) {
        free(s);
        return NULL;
    }
    memmove(s, s + 1, len - 2);
    s[len - 2] = 0;
    return s;
}

static char *user_full_locked(cc_pf *pf, const char *id);

/* 写缓存；返回是否变化。*full 为写入后的完整 JSON（同一把锁里生成；内存不足为 NULL）。 */
static bool user_put(cc_pf *pf, uint64_t sess, const char *uid, const char *id, char *inner, bool restricted, char **full) {
    bool ch = false;
    *full = NULL;
    char *idc = dups(id);
    cc_mutex_lock(&pf->mu);
    if (own_locked(pf, sess, uid)) {
        user_e *u = user_find(pf, id);
        if (!u && idc) {
            u = user_slot(pf, idc);
            idc = NULL;
        }
        if (u) {
            ch = !u->inner || strcmp(u->inner, inner) != 0 || u->restricted != restricted;
            free(u->inner);
            u->inner = inner;
            inner = NULL;
            u->restricted = restricted;
            u->loaded_ms = wall_ms();
            u->used = ++pf->tick;
            *full = user_full_locked(pf, id);
        }
    }
    cc_mutex_unlock(&pf->mu);
    free(idc);
    free(inner);
    return ch;
}

static void write_presence(cj_writer *w, const pres_e *p) {
    if (!p) {
        cj_w_null(w);
        return;
    }
    cj_w_obj_begin(w);
    cj_w_key(w, "online");
    cj_w_bool(w, p->online);
    cj_w_key(w, "last_seen_at");
    cj_w_str(w, p->last_iso);
    cj_w_key(w, "last_seen_ms");
    cj_w_int(w, p->last_ms);
    cj_w_key(w, "bucket");
    cj_w_str(w, bucket_name(p->bucket));
    cj_w_obj_end(w);
}

/* 资料完整 JSON（malloc），没有为 NULL；调用方持锁 */
static char *user_full_locked(cc_pf *pf, const char *id) {
    user_e *u = user_find(pf, id);
    if (!u || !u->inner) return NULL;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "loaded_at_ms");
    cj_w_int(&w, u->loaded_ms);
    cj_w_key(&w, "presence");
    write_presence(&w, u->restricted ? NULL : pres_find(pf, id)); /* 受限资料不给在线状态 */
    cj_w_obj_end(&w);
    size_t tl = 0;
    char *tail = cj_w_finish(&w, &tl);
    if (!tail) return NULL;
    size_t il = strlen(u->inner);
    char *out = malloc(il + tl + 2);
    if (out) { /* "{" + inner + "," + tail 去掉开头的 "{" */
        out[0] = '{';
        memcpy(out + 1, u->inner, il);
        out[1 + il] = ',';
        memcpy(out + 2 + il, tail + 1, tl); /* 含结尾 0 */
    }
    free(tail);
    return out;
}

static void emit_user(cc_pf *pf, const char *id) { pf->h.emit(pf->h.ctx, CC_EV_USER_PROFILE, 0, 0, dups(id), NULL); }

static void run_user(cc_pf *pf, cc_req req, const char *id, uint64_t sess, cc_net_cancel *cancel) {
    char uid[ID_MAX + 1] = "";
    if (!sess_ok(pf, sess, uid, sizeof uid)) {
        CANCELLED(pf, req);
        return;
    }
    if (!id_ok(id)) {
        pf->h.fail_local(pf->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "参数无效");
        return;
    }
    char path[ID_MAX + 32];
    snprintf(path, sizeof path, "/users/%s/card", id);
    cc_api_result cr, ur;
    memset(&ur, 0, sizeof ur);
    int rc = call(pf, NULL, path, NULL, 0, NULL, cancel, &cr);
    if (!sess_ok(pf, sess, NULL, 0)) {
        cc_api_result_free(&cr);
        CANCELLED(pf, req);
        return;
    }
    user_fields f;
    memset(&f, 0, sizeof f);
    f.user_id = id;
    if (rc != 0) {
        if (cr.status == 403 && cr.has_code && cr.code == 40305) { /* 群成员资料受限：只剩 ID */
            f.restricted = true;
        } else {
            if (cr.status == 404 && cr.has_code && cr.code == 40401) { /* 不存在 / 注销 / 封禁：缓存删掉 */
                bool had = false;
                cc_mutex_lock(&pf->mu);
                user_e *u = pf->sess == sess ? user_find(pf, id) : NULL;
                if (u) {
                    user_remove(pf, u);
                    had = true;
                }
                cc_mutex_unlock(&pf->mu);
                if (had) emit_user(pf, id);
            }
            pf->h.emit_fail(pf->h.ctx, req, &cr, NULL);
            cc_api_result_free(&cr);
            return;
        }
    }
    const cj_val *card = cr.payload;
    if (!f.restricted) {
        const char *cid = jstr(card, "id");
        if (!cj_is_obj(card) || !cid || strcmp(cid, id) != 0) {
            cc_api_result_free(&cr);
            pf->h.fail_local(pf->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "资料卡响应格式不对");
            return;
        }
        f.username = jstr(card, "username");
        f.nickname = jstr(card, "nickname");
        f.avatar_url = jstr(card, "avatar_url");
        f.signature = jstr(card, "signature");
        f.is_friend = jbool(card, "is_friend");
        f.is_self = jbool(card, "is_self") || !strcmp(id, uid);
        f.has_pending = jbool(card, "has_pending_request");
        f.pending = jstr(card, "pending_direction");
    }
    char *remark = NULL;
    if (f.is_friend || f.is_self) { /* 简介、手机号、头像 key 只对本人与好友（同 iOS UserCardController） */
        snprintf(path, sizeof path, "/users/%s", id);
        int urc = call(pf, NULL, path, NULL, 0, NULL, cancel, &ur);
        if (!sess_ok(pf, sess, NULL, 0)) {
            cc_api_result_free(&cr);
            cc_api_result_free(&ur);
            CANCELLED(pf, req);
            return;
        }
        const cj_val *u = ur.payload;
        const char *uidv = urc == 0 ? jstr(u, "id") : NULL;
        if (uidv && !strcmp(uidv, id)) {
            if (jstr(u, "username")) f.username = jstr(u, "username");
            if (jstr(u, "nickname")) f.nickname = jstr(u, "nickname");
            if (jstr(u, "signature")) f.signature = jstr(u, "signature");
            f.phone = jstr(u, "phone");
            if (jstr(u, "avatar_url")) f.avatar_url = jstr(u, "avatar_url");
            f.avatar_key = jstr(u, "avatar_object_key");
            f.deleted = jbool(u, "account_deleted");
        } else if (urc != 0) {
            cc_log(CC_LOG_WARN, TAG, "user detail failed status=%ld (card kept)", ur.status);
        }
        if (f.is_friend && pf->h.friend_remark) remark = pf->h.friend_remark(pf->h.ctx, id);
        f.remark = remark;
    }
    char *inner = user_inner(&f);
    cc_api_result_free(&cr);
    cc_api_result_free(&ur);
    free(remark);
    if (!inner) {
        pf->h.fail_local(pf->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
        return;
    }
    /* 在线状态（失败不影响资料） */
    bool pch = false;
    if (!f.restricted) {
        cc_api_result pr;
        const char *one[1] = { id };
        int prc = presence_fetch(pf, sess, one, 1, cancel, &pr, &pch);
        cc_api_result_free(&pr);
        if (prc == -2) {
            free(inner);
            CANCELLED(pf, req);
            return;
        }
        if (pch) emit_presence(pf, one, 1);
    }
    if (!sess_ok(pf, sess, NULL, 0)) {
        free(inner);
        CANCELLED(pf, req);
        return;
    }
    char *full = NULL;
    bool ch = user_put(pf, sess, uid, id, inner, f.restricted, &full);
    if (ch) emit_user(pf, id);
    if (full) pf->h.emit(pf->h.ctx, CC_EV_DONE, req, 0, NULL, full);
    else pf->h.fail_local(pf->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
}

/* ---------------------------------------------------------------- 群资料与成员 */

static void emit_group(cc_pf *pf, const char *room, bool members) {
    pf->h.emit(pf->h.ctx, CC_EV_GROUP_INFO, 0, members ? 1 : 0, dups(room), NULL);
}

/* 解析成员数组；格式不对返回 false */
static bool parse_members(const cj_val *arr, member **out, size_t *n) {
    *out = NULL;
    *n = 0;
    if (!cj_is_arr(arr)) return false;
    size_t k = cj_arr_size(arr);
    member *m = k ? calloc(k, sizeof *m) : NULL;
    if (k && !m) return false;
    size_t j = 0;
    for (size_t i = 0; i < k; i++) {
        const cj_val *e = cj_arr_get(arr, i);
        const char *uid = jstr(e, "user_id");
        if (!uid || !id_ok(uid)) continue;
        member *x = &m[j];
        x->uid = dups(uid);
        x->username = dups(jstr(e, "username"));
        x->nickname = dups(jstr(e, "nickname"));
        x->remark = dups(jstr(e, "friend_remark")); /* 查看者对该成员的备注（服务端 291307d15），缺省无 */
        x->avatar_url = dups(jstr(e, "avatar_url"));
        x->avatar_key = dups(jstr(e, "avatar_object_key"));
        x->joined_at = dups(jstr(e, "joined_at"));
        x->role = cc_pf_role_from(jstr(e, "role"));
        if (!x->uid) {
            members_free(m, j + 1, NULL);
            return false;
        }
        j++;
    }
    /* 重复的 user_id 只留第一个：按 uid 稳定排序后比相邻项，O(n log n) */
    if (j > 1) {
        size_t *a = sort_by_uid(m, j);
        bool *drop = a ? calloc(j, sizeof *drop) : NULL;
        if (!drop) {
            free(a);
            members_free(m, j, NULL);
            return false;
        }
        for (size_t i = 1; i < j; i++)
            if (!strcmp(m[a[i]].uid, m[a[i - 1]].uid)) drop[a[i]] = true;
        size_t w = 0;
        for (size_t i = 0; i < j; i++) {
            if (drop[i]) member_clear(&m[i]);
            else m[w++] = m[i];
        }
        j = w;
        free(a);
        free(drop);
    }
    order_members(m, j);
    *out = m;
    *n = j;
    return true;
}

static int my_role_locked(cc_pf *pf, group_e *g) {
    member *x = member_find(g, pf->me);
    if (x) return x->role;
    return CC_GROUP_ROLE_NONE;
}

/* 群资料 JSON（malloc）；调用方持锁 */
static char *group_json_locked(cc_pf *pf, group_e *g) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, g->room);
    cj_w_key(&w, "name");
    cj_w_str(&w, g->name ? g->name : "");
    cj_w_key(&w, "description");
    cj_w_str(&w, g->desc);
    cj_w_key(&w, "avatar_url");
    cj_w_str(&w, g->avatar_url);
    cj_w_key(&w, "avatar_object_key");
    cj_w_str(&w, g->avatar_key);
    cj_w_key(&w, "room_type");
    cj_w_str(&w, g->room_type ? g->room_type : "");
    cj_w_key(&w, "owner_id");
    cj_w_str(&w, g->owner);
    cj_w_key(&w, "member_count");
    cj_w_uint(&w, g->n);
    cj_w_key(&w, "my_role");
    cj_w_int(&w, my_role_locked(pf, g));
    cj_w_key(&w, "announcement");
    if (g->has_ann) {
        cj_w_obj_begin(&w);
        cj_w_key(&w, "content");
        cj_w_str(&w, g->ann_content ? g->ann_content : "");
        cj_w_key(&w, "updated_by");
        cj_w_str(&w, g->ann_by);
        cj_w_key(&w, "updated_at");
        cj_w_str(&w, g->ann_at);
        cj_w_obj_end(&w);
    } else {
        cj_w_null(&w);
    }
    cj_w_key(&w, "settings");
    if (g->set.settings_known) {
        const cc_group_policy *s = &g->set;
        cj_w_obj_begin(&w);
#define WB(key, field)  \
    cj_w_key(&w, key);  \
    cj_w_bool(&w, s->field)
        WB("member_can_invite", member_can_invite);
        WB("member_can_pin_messages", member_can_pin_messages);
        WB("member_can_create_polls", member_can_create_polls);
        WB("member_can_contact_admins", member_can_contact_admins);
        WB("member_can_add_friends", member_can_add_friends);
        WB("require_admin_to_add_friends", require_admin_to_add_friends);
        WB("join_approval_required", join_approval_required);
        WB("invite_requires_approval", invite_requires_approval);
        WB("global_mute_enabled", global_mute_enabled);
        WB("my_muted", my_muted);
#undef WB
        cj_w_key(&w, "global_mute_until_ms");
        cj_w_int(&w, s->global_mute_until_ms);
        cj_w_key(&w, "my_mute_until_ms");
        cj_w_int(&w, s->my_mute_until_ms);
        cj_w_obj_end(&w);
    } else {
        cj_w_null(&w);
    }
    cj_w_key(&w, "loaded_at_ms");
    cj_w_int(&w, g->loaded_ms);
    cj_w_obj_end(&w);
    return cj_w_finish(&w, NULL);
}

/* GET /rooms/{id}/settings → {"settings":{…},"my_mute"?:{is_muted,mute_until}}；不合法返回 false */
static bool parse_settings(const cj_val *v, cc_group_policy *out) {
    const cj_val *st = cj_obj_get(v, "settings");
    if (!cj_is_obj(st)) return false;
    memset(out, 0, sizeof *out);
    out->settings_known = true;
    /* 缺键按 iOS GroupSettingsInfo 的解码默认值 */
    const cj_val *x;
#define SB(field, key, dflt) out->field = cj_is_bool(x = cj_obj_get(st, key)) ? cj_get_bool(x) : (dflt)
    SB(member_can_invite, "member_can_invite", true);
    SB(member_can_pin_messages, "member_can_pin_messages", false);
    SB(member_can_create_polls, "member_can_create_polls", false);
    SB(member_can_contact_admins, "member_can_contact_admins", false);
    SB(member_can_add_friends, "member_can_add_friends", true);
    SB(require_admin_to_add_friends, "require_admin_to_add_friends", false);
    SB(join_approval_required, "join_approval_required", false);
    SB(invite_requires_approval, "invite_requires_approval", false);
    SB(global_mute_enabled, "global_mute_enabled", false);
#undef SB
    out->global_mute_until_ms = iso_ms(jstr(st, "global_mute_until"));
    const cj_val *mm = cj_obj_get(v, "my_mute");
    if (cj_is_obj(mm)) {
        out->my_muted = jbool(mm, "is_muted");
        out->my_mute_until_ms = iso_ms(jstr(mm, "mute_until"));
    }
    return true;
}

static void run_group(cc_pf *pf, cc_req req, const char *room, uint64_t sess, cc_net_cancel *cancel) {
    char uid[ID_MAX + 1] = "";
    if (!sess_ok(pf, sess, uid, sizeof uid)) {
        CANCELLED(pf, req);
        return;
    }
    if (!id_ok(room)) {
        if (req) pf->h.fail_local(pf->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "参数无效");
        return;
    }
    cc_mutex_lock(&pf->mu); /* 这次拉取之后到达的 WS 事件可以再排一次 */
    group_e *gq = pf->sess == sess ? group_find(pf, room) : NULL;
    if (gq) gq->reload_queued = false;
    cc_mutex_unlock(&pf->mu);
    char path[ID_MAX + 40];
    cc_api_result rr, mr, ar, sr;
    memset(&mr, 0, sizeof mr);
    memset(&ar, 0, sizeof ar);
    memset(&sr, 0, sizeof sr);
    snprintf(path, sizeof path, "/rooms/%s", room);
    int rc = call(pf, NULL, path, NULL, 0, NULL, cancel, &rr);
    const cj_val *rm = rc == 0 ? cj_obj_get(rr.payload, "room") : NULL;
    if (rc == 0 && !cj_is_obj(rm) && cj_is_obj(rr.payload) && jstr(rr.payload, "owner_id")) rm = rr.payload; /* 没有信封 */
    if (rc == 0) {
        snprintf(path, sizeof path, "/rooms/%s/members", room);
        rc = call(pf, NULL, path, NULL, 0, NULL, cancel, &mr);
    }
    int arc = -1, src = -1;
    if (rc == 0) {
        snprintf(path, sizeof path, "/rooms/%s/announcement", room);
        arc = call(pf, NULL, path, NULL, 0, NULL, cancel, &ar);
    }
    const char *rtype = rc == 0 ? jstr(rm, "room_type") : NULL;
    if (rc == 0 && (!rtype || !strcmp(rtype, "group"))) { /* 群设置：只有群有（私聊 / 收藏夹不请求） */
        snprintf(path, sizeof path, "/rooms/%s/settings", room);
        src = call(pf, NULL, path, NULL, 0, NULL, cancel, &sr);
    }
    if (!sess_ok(pf, sess, NULL, 0)) {
        cc_api_result_free(&rr);
        cc_api_result_free(&mr);
        cc_api_result_free(&ar);
        cc_api_result_free(&sr);
        CANCELLED(pf, req);
        return;
    }
    const cc_api_result *bad = rr.fail ? &rr : mr.fail ? &mr : NULL;
    if (bad) {
        if (bad->status == 403 || bad->status == 404) { /* 不在群里 / 群没了：缓存删掉 */
            bool had = false;
            cc_mutex_lock(&pf->mu);
            group_e *g = pf->sess == sess ? group_find(pf, room) : NULL;
            if (g) {
                group_remove(pf, g);
                had = true;
            }
            cc_mutex_unlock(&pf->mu);
            if (had) emit_group(pf, room, true);
        }
        if (req) pf->h.emit_fail(pf->h.ctx, req, bad, NULL);
        cc_api_result_free(&rr);
        cc_api_result_free(&mr);
        cc_api_result_free(&ar);
        cc_api_result_free(&sr);
        return;
    }
    member *m = NULL;
    size_t n = 0;
    const char *rid = jstr(rm, "id");
    bool ok = cj_is_obj(rm) && (!rid || !strcmp(rid, room)) && parse_members(mr.payload, &m, &n);
    if (!ok) {
        cc_api_result_free(&rr);
        cc_api_result_free(&mr);
        cc_api_result_free(&ar);
        cc_api_result_free(&sr);
        if (req) pf->h.fail_local(pf->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "群资料响应格式不对");
        return;
    }
    /* 群设置：失败或格式不对沿用上次（没取到过就是不知道） */
    cc_group_policy gs;
    bool have_set = src == 0 && parse_settings(sr.payload, &gs);
    if (src > 0 || (src == 0 && !have_set))
        cc_log(CC_LOG_WARN, TAG, "group settings failed status=%ld (kept)", sr.status);
    /* 公告：404 = 没有；其他失败沿用上次 */
    int ann = 0; /* 0 沿用，1 有，2 没有 */
    const char *ac = NULL, *ab = NULL, *aa = NULL;
    if (arc == 0 && cj_is_obj(ar.payload)) {
        ac = jstr(ar.payload, "content");
        ab = jstr(ar.payload, "updatedBy");
        aa = jstr(ar.payload, "updatedAt");
        ann = ac ? 1 : 2;
    } else if (arc != 0 && ar.status == 404) {
        ann = 2;
    } else if (arc != 0) {
        cc_log(CC_LOG_WARN, TAG, "announcement failed status=%ld (kept)", ar.status);
    }
    bool ch = false;
    char *roomc = dups(room), *evicted = NULL, *out = NULL;
    cc_mutex_lock(&pf->mu);
    if (own_locked(pf, sess, uid)) {
        group_e *g = group_find(pf, room);
        if (!g && roomc) {
            g = group_slot(pf, roomc, &evicted);
            roomc = NULL;
        }
        if (g) {
            set_str(&g->name, jstr(rm, "name"));
            set_str(&g->desc, jstr(rm, "description"));
            set_str(&g->avatar_url, jstr(rm, "avatar_url"));
            set_str(&g->avatar_key, jstr(rm, "avatar_object_key"));
            set_str(&g->room_type, jstr(rm, "room_type"));
            set_str(&g->owner, jstr(rm, "owner_id"));
            if (!g->owner)
                for (size_t i = 0; i < n; i++)
                    if (m[i].role == CC_GROUP_ROLE_OWNER) set_str(&g->owner, m[i].uid);
            members_free(g->m, g->n, g->by_id);
            g->m = m;
            g->n = n;
            g->by_id = NULL;
            m = NULL;
            n = 0;
            reindex(g);
            if (ann == 1) {
                g->has_ann = true;
                set_str(&g->ann_content, ac);
                set_str(&g->ann_by, ab);
                set_str(&g->ann_at, aa);
            } else if (ann == 2) {
                g->has_ann = false;
            }
            if (have_set) g->set = gs;
            g->loaded_ms = wall_ms();
            g->used = ++pf->tick;
            ch = true;
            if (req) out = group_json_locked(pf, g);
        }
    }
    cc_mutex_unlock(&pf->mu);
    free(roomc);
    members_free(m, n, NULL);
    cc_api_result_free(&rr);
    cc_api_result_free(&mr);
    cc_api_result_free(&ar);
    cc_api_result_free(&sr);
    if (evicted) { /* 被挤出缓存的群：界面按 UNKNOWN 重新 cc_group_load */
        emit_group(pf, evicted, true);
        free(evicted);
    }
    if (ch) emit_group(pf, room, true);
    if (!req) return;
    if (out) pf->h.emit(pf->h.ctx, CC_EV_DONE, req, 0, NULL, out);
    else pf->h.fail_local(pf->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
}

/* ---------------------------------------------------------------- WS 增量 */

bool cc_pf_wants(int kind) {
    return kind == CC_WSE_GROUP_MEMBER_CHANGED || kind == CC_WSE_GROUP_OWNER_TRANSFERRED || kind == CC_WSE_ROOM_UPDATED ||
           kind == CC_WSE_GROUP_ANNOUNCEMENT_UPDATED || kind == CC_WSE_GROUP_DISSOLVED ||
           kind == CC_WSE_FRIEND_PROFILE_UPDATED || kind == CC_WSE_FRIENDSHIP_DELETED || kind == CC_WSE_CHAT_DELETED ||
           kind == CC_WSE_GROUP_SETTINGS_UPDATED;
}

/* 排一次整表重拉：已排过（还没开始执行）就不再排。返回要排的 room_id（malloc）或 NULL；调用方持锁。 */
static char *want_reload(group_e *g) {
    if (!g || g->reload_queued) return NULL;
    char *r = dups(g->room);
    if (r) g->reload_queued = true;
    return r;
}

/* 资料缓存里改昵称 / 用户名 / 头像（重新组装 inner）；调用方持锁。返回是否变化。 */
static bool user_patch_locked(cc_pf *pf, const char *id, const cj_val *v) {
    user_e *u = user_find(pf, id);
    if (!u || !u->inner) return false;
    size_t il = strlen(u->inner);
    char *full = malloc(il + 3);
    if (!full) return false;
    full[0] = '{';
    memcpy(full + 1, u->inner, il);
    full[il + 1] = '}';
    full[il + 2] = 0;
    cj_doc *d = cj_read(full, il + 2, NULL);
    free(full);
    const cj_val *o = cj_doc_get_root(d);
    if (!cj_is_obj(o)) {
        cj_doc_free(d);
        return false;
    }
    user_fields f;
    memset(&f, 0, sizeof f);
    f.user_id = id;
    f.username = jstr(v, "username") ? jstr(v, "username") : jstr(o, "username");
    f.nickname = cj_obj_get(v, "nickname") ? jstr(v, "nickname") : jstr(o, "nickname");
    f.avatar_url = cj_obj_get(v, "avatar_url") ? jstr(v, "avatar_url") : jstr(o, "avatar_url");
    f.avatar_key = cj_obj_get(v, "avatar_object_key") ? jstr(v, "avatar_object_key") : jstr(o, "avatar_object_key");
    f.remark = jstr(o, "remark");
    f.signature = jstr(o, "signature");
    f.phone = jstr(o, "phone");
    f.pending = jstr(o, "pending_direction");
    f.is_friend = jbool(o, "is_friend");
    f.is_self = jbool(o, "is_self");
    f.has_pending = jbool(o, "has_pending_request");
    f.deleted = jbool(o, "account_deleted");
    f.restricted = jbool(o, "restricted");
    char *inner = user_inner(&f);
    cj_doc_free(d);
    if (!inner) return false;
    bool ch = strcmp(inner, u->inner) != 0;
    free(u->inner);
    u->inner = inner;
    return ch;
}

static void run_ws(cc_pf *pf, const char *text, int kind, uint64_t sess) {
    if (!text) return;
    char uid[ID_MAX + 1] = "";
    if (!sess_ok(pf, sess, uid, sizeof uid)) return;
    cj_doc *d = cj_read(text, strlen(text), NULL);
    const cj_val *v = cj_doc_get_root(d);
    const char *room = jstr(v, "room_id");
    char *ev_room = NULL, *ev_user = NULL, *reload = NULL;
    bool ev_members = false;
    char **groups_hit = NULL; /* friend_profile_updated 命中的群 */
    size_t nhit = 0;
    cc_mutex_lock(&pf->mu);
    if (pf->sess != sess) {
        cc_mutex_unlock(&pf->mu);
        cj_doc_free(d);
        return;
    }
    group_e *g = room ? group_find(pf, room) : NULL;
    switch (kind) {
    case CC_WSE_GROUP_MEMBER_CHANGED: {
        const char *mid = jstr(v, "member_id"), *ct = jstr(v, "change_type");
        if (!g || !mid || !ct || !id_ok(mid)) break;
        member *x = member_find(g, mid);
        if (!strcmp(ct, "role_changed")) {
            const char *nr = jstr(v, "new_role");
            if (x && nr) {
                int r = cc_pf_role_from(nr);
                if (x->role != r) {
                    member_set_role(g, x, r);
                    ev_members = true;
                }
            } else if (!x) {
                reload = want_reload(g); /* 本地没有这个人：以服务端为准 */
            }
        } else if (!strcmp(ct, "kicked") || !strcmp(ct, "left") || !strcmp(ct, "removed") || !strcmp(ct, "banned")) {
            if (id_eq(mid, uid)) { /* 本人被移出：成员清空（本人不在成员里，my_role = NONE） */
                members_free(g->m, g->n, g->by_id);
                g->m = NULL;
                g->n = 0;
                g->by_id = NULL;
                ev_members = true;
            } else if (x) {
                member_remove(g, x);
                ev_members = true;
            }
        } else if (!strcmp(ct, "joined")) {
            if (!x && member_add(g, mid, CC_GROUP_ROLE_MEMBER)) ev_members = true;
            reload = want_reload(g); /* 补昵称、头像；批量入群一人一条，只排一次 */
        } else if ((!strcmp(ct, "muted") || !strcmp(ct, "unmuted")) && id_eq(mid, uid)) {
            /* 本人被禁言 / 解禁（T041）：就地改本人禁言状态（until 为空即永久），界面的 can_send 立即对；
             * 已禁言再次禁言（改时长）也要更新截止时间 */
            bool on = !strcmp(ct, "muted");
            int64_t until = on ? iso_ms(jstr(v, "until")) : 0;
            if (g->set.my_muted != on || g->set.my_mute_until_ms != until) {
                g->set.my_muted = on;
                g->set.my_mute_until_ms = until;
                ev_room = dups(room);
            }
        }
        if (ev_members) ev_room = dups(room);
        break;
    }
    case CC_WSE_GROUP_OWNER_TRANSFERRED: {
        const char *oo = jstr(v, "old_owner_id"), *no = jstr(v, "new_owner_id");
        if (!g || !no) break;
        member *xo = oo ? member_find(g, oo) : NULL;
        if (xo) member_set_role(g, xo, CC_GROUP_ROLE_MEMBER); /* 服务端：旧群主降为普通成员 */
        member *xn = member_find(g, no);
        if (xn) member_set_role(g, xn, CC_GROUP_ROLE_OWNER);
        set_str(&g->owner, no);
        reload = want_reload(g); /* 以服务端为准（含注销账号触发的转让） */
        ev_members = true;
        ev_room = dups(room);
        break;
    }
    case CC_WSE_ROOM_UPDATED: {
        if (!g) break;
        if (jstr(v, "room_name")) set_str(&g->name, jstr(v, "room_name"));
        if (cj_obj_get(v, "description")) set_str(&g->desc, jstr(v, "description"));
        if (cj_obj_get(v, "avatar_url")) set_str(&g->avatar_url, jstr(v, "avatar_url"));
        if (cj_obj_get(v, "avatar_object_key")) set_str(&g->avatar_key, jstr(v, "avatar_object_key"));
        ev_room = dups(room);
        break;
    }
    case CC_WSE_GROUP_SETTINGS_UPDATED: { /* 只带全员禁言：就地改，再整表重拉取其余开关（同 iOS refreshGroupInfo） */
        if (!g) break;
        if (g->set.settings_known && cj_obj_get(v, "global_mute_enabled")) {
            g->set.global_mute_enabled = jbool(v, "global_mute_enabled");
            g->set.global_mute_until_ms = iso_ms(jstr(v, "global_mute_until"));
        }
        reload = want_reload(g);
        ev_room = dups(room);
        break;
    }
    case CC_WSE_GROUP_ANNOUNCEMENT_UPDATED: {
        if (!g) break;
        const char *c = jstr(v, "content");
        if (c) {
            g->has_ann = true;
            set_str(&g->ann_content, c);
            set_str(&g->ann_by, jstr(v, "updated_by"));
            set_str(&g->ann_at, jstr(v, "updated_at"));
        } else {
            g->has_ann = false;
        }
        ev_room = dups(room);
        break;
    }
    case CC_WSE_GROUP_DISSOLVED: {
        if (!g) break;
        group_remove(pf, g);
        ev_members = true;
        ev_room = dups(room);
        break;
    }
    case CC_WSE_FRIENDSHIP_DELETED: { /* 不再是好友：简介、手机号、备注不该留着，整条删掉，界面重新加载 */
        const char *id = jstr(v, "user_id");
        user_e *u = id ? user_find(pf, id) : NULL;
        if (u) {
            ev_user = dups(id);
            user_remove(pf, u);
        }
        break;
    }
    case CC_WSE_CHAT_DELETED: { /* 本人退群（本机或他端）：按被移出处理，缓存删掉 */
        if (!g || !jbool(v, "left_group")) break;
        group_remove(pf, g);
        ev_members = true;
        ev_room = dups(room);
        break;
    }
    case CC_WSE_FRIEND_PROFILE_UPDATED: {
        const char *id = jstr(v, "user_id");
        if (!id || !id_ok(id)) break;
        if (user_patch_locked(pf, id, v)) ev_user = dups(id);
        groups_hit = pf->ngroups ? calloc(pf->ngroups, sizeof *groups_hit) : NULL;
        for (size_t i = 0; i < pf->ngroups; i++) {
            group_e *gg = &pf->groups[i];
            member *x = member_find(gg, id);
            if (!x) continue;
            if (jstr(v, "username")) set_str(&x->username, jstr(v, "username"));
            if (cj_obj_get(v, "nickname")) set_str(&x->nickname, jstr(v, "nickname"));
            if (cj_obj_get(v, "avatar_url")) set_str(&x->avatar_url, jstr(v, "avatar_url"));
            if (cj_obj_get(v, "avatar_object_key")) set_str(&x->avatar_key, jstr(v, "avatar_object_key"));
            if (groups_hit) groups_hit[nhit++] = dups(gg->room);
        }
        break;
    }
    default: break;
    }
    cc_mutex_unlock(&pf->mu);
    cj_doc_free(d);
    if (ev_room) emit_group(pf, ev_room, ev_members);
    if (ev_user) emit_user(pf, ev_user);
    for (size_t i = 0; i < nhit; i++) {
        if (groups_hit[i]) emit_group(pf, groups_hit[i], true);
        free(groups_hit[i]);
    }
    free(groups_hit);
    if (reload && !pf->h.enqueue(pf->h.ctx, CC_PF_CMD_GROUP, reload, 0, sess)) {
        cc_mutex_lock(&pf->mu);
        group_e *gq = pf->sess == sess ? group_find(pf, reload) : NULL;
        if (gq) gq->reload_queued = false;
        cc_mutex_unlock(&pf->mu);
    }
    free(ev_room);
    free(ev_user);
    free(reload);
}

bool cc_pf_has_groups(cc_pf *pf) {
    if (!pf) return false;
    cc_mutex_lock(&pf->mu);
    bool h = pf->ngroups > 0;
    cc_mutex_unlock(&pf->mu);
    return h;
}

/* 重连：离线期间的成员变化（含不广播的主动退群）只能整表重拉 */
static void run_reload(cc_pf *pf, uint64_t sess) {
    if (!sess_ok(pf, sess, NULL, 0)) return;
    char *rooms[PF_GROUPS_MAX];
    size_t n = 0;
    cc_mutex_lock(&pf->mu);
    if (pf->sess == sess)
        for (size_t i = 0; i < pf->ngroups; i++) {
            char *r = want_reload(&pf->groups[i]);
            if (r) rooms[n++] = r;
        }
    cc_mutex_unlock(&pf->mu);
    for (size_t i = 0; i < n; i++) {
        if (!pf->h.enqueue(pf->h.ctx, CC_PF_CMD_GROUP, rooms[i], 0, sess)) {
            cc_mutex_lock(&pf->mu);
            group_e *gq = pf->sess == sess ? group_find(pf, rooms[i]) : NULL;
            if (gq) gq->reload_queued = false;
            cc_mutex_unlock(&pf->mu);
        }
        free(rooms[i]);
    }
}

/* ---------------------------------------------------------------- 共享媒体 */

static bool cursor_ok(const char *s) {
    if (!s || !*s || strlen(s) > CC_ROOM_MEDIA_CURSOR_MAX) return false;
    for (; *s; s++) {
        char ch = *s;
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_'))
            return false;
    }
    return true;
}

static bool media_kind_ok(const char *k) {
    return k && (!strcmp(k, "media") || !strcmp(k, "file") || !strcmp(k, "link") || !strcmp(k, "voice"));
}

static void run_media(cc_pf *pf, cc_req req, const char *room, const char *arg, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(pf, sess, NULL, 0)) {
        CANCELLED(pf, req);
        return;
    }
    cj_doc *d = arg ? cj_read(arg, strlen(arg), NULL) : NULL;
    const cj_val *a = cj_doc_get_root(d);
    const char *kind = jstr(a, "kind"), *before = jstr(a, "before");
    int64_t limit = cj_get_sint(cj_obj_get(a, "limit"));
    if (!id_ok(room) || !media_kind_ok(kind) || (before && !cursor_ok(before)) || limit < 1 || limit > 100) {
        cj_doc_free(d);
        pf->h.fail_local(pf->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "参数无效");
        return;
    }
    char path[ID_MAX + 32], lim[16];
    snprintf(path, sizeof path, "/rooms/%s/media", room);
    snprintf(lim, sizeof lim, "%lld", (long long)limit);
    cc_api_kv qv[3] = { { "kind", kind }, { "limit", lim }, { "before", before } };
    cc_api_result r;
    int rc = call(pf, NULL, path, qv, before ? 3 : 2, NULL, cancel, &r);
    cj_doc_free(d);
    if (!sess_ok(pf, sess, NULL, 0)) {
        cc_api_result_free(&r);
        CANCELLED(pf, req);
        return;
    }
    if (rc != 0) {
        pf->h.emit_fail(pf->h.ctx, req, &r, NULL);
        cc_api_result_free(&r);
        return;
    }
    const cj_val *p = r.payload;
    if (!cj_is_obj(p) || !cj_is_arr(cj_obj_get(p, "items"))) {
        cc_api_result_free(&r);
        pf->h.fail_local(pf->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "共享媒体响应格式不对");
        return;
    }
    char *out = cj_val_write(p, NULL);
    cc_api_result_free(&r);
    if (out) pf->h.emit(pf->h.ctx, CC_EV_DONE, req, 0, NULL, out);
    else pf->h.fail_local(pf->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
}

/* ---------------------------------------------------------------- 分发 */

void cc_pf_run(cc_pf *pf, int kind, cc_req req, const char *a, const char *c, int code, uint64_t sess,
               cc_net_cancel *cancel) {
    switch (kind) {
    case CC_PF_CMD_USER: run_user(pf, req, a, sess, cancel); break;
    case CC_PF_CMD_PRESENCE: run_presence(pf, req, c, sess, cancel); break;
    case CC_PF_CMD_GROUP: run_group(pf, req, a, sess, cancel); break;
    case CC_PF_CMD_WS: run_ws(pf, a, code, sess); break;
    case CC_PF_CMD_MEDIA: run_media(pf, req, a, c, sess, cancel); break;
    case CC_PF_CMD_RELOAD: run_reload(pf, sess); break;
    default:
        if (req) pf->h.fail_local(pf->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "未知命令");
        break;
    }
}

/* ---------------------------------------------------------------- 读接口（任意线程） */

int cc_pf_user_get(cc_pf *pf, const char *id, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    if (!pf || !id || !buf || !cap) return CC_ERR_INVALID;
    cc_mutex_lock(&pf->mu);
    user_e *u = user_find(pf, id);
    if (u) u->used = ++pf->tick;
    char *full = user_full_locked(pf, id);
    cc_mutex_unlock(&pf->mu);
    if (!full) return 0;
    int rc = copy_out(full, buf, cap);
    free(full);
    return rc;
}

int cc_pf_presence_get(cc_pf *pf, const char *id, cc_presence *out) {
    if (!pf || !id || !out) return CC_ERR_INVALID;
    memset(out, 0, sizeof *out);
    cc_mutex_lock(&pf->mu);
    pres_e *p = pres_find(pf, id);
    if (p) {
        out->online = p->online;
        out->last_seen_ms = p->last_ms;
        out->bucket = p->bucket;
        out->fetched_ms = p->fetched_ms;
    }
    cc_mutex_unlock(&pf->mu);
    return p ? 0 : 1;
}

int cc_pf_group_get(cc_pf *pf, const char *room, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    if (!pf || !room || !buf || !cap) return CC_ERR_INVALID;
    cc_mutex_lock(&pf->mu);
    group_e *g = group_find(pf, room);
    char *s = NULL;
    if (g) {
        g->used = ++pf->tick;
        s = group_json_locked(pf, g);
    }
    cc_mutex_unlock(&pf->mu);
    if (!g) return 0;
    if (!s) return CC_ERR_NOMEM;
    int rc = copy_out(s, buf, cap);
    free(s);
    return rc;
}

int cc_pf_member_role(cc_pf *pf, const char *room, const char *uid) {
    if (!pf || !room || !uid) return CC_GROUP_ROLE_UNKNOWN;
    cc_mutex_lock(&pf->mu);
    group_e *g = group_find(pf, room);
    int r = CC_GROUP_ROLE_UNKNOWN;
    if (g) {
        g->used = ++pf->tick; /* 角色查询也算用过：界面逐条消息在查的群不该先被淘汰 */
        member *x = member_find(g, uid);
        r = x ? x->role : CC_GROUP_ROLE_NONE;
    }
    cc_mutex_unlock(&pf->mu);
    return r;
}

int cc_pf_policy(cc_pf *pf, const char *room, cc_group_policy *out) {
    memset(out, 0, sizeof *out);
    if (!pf || !room) return 1;
    cc_mutex_lock(&pf->mu);
    group_e *g = group_find(pf, room);
    int rc = 1;
    if (g) {
        *out = g->set;
        out->role = my_role_locked(pf, g);
        g->used = ++pf->tick;
        rc = 0;
    }
    cc_mutex_unlock(&pf->mu);
    return rc;
}

int cc_pf_my_role(cc_pf *pf, const char *room, char *owner, size_t cap) {
    if (owner && cap) owner[0] = 0;
    if (!pf || !room) return CC_GROUP_ROLE_UNKNOWN;
    cc_mutex_lock(&pf->mu);
    group_e *g = group_find(pf, room);
    int r = CC_GROUP_ROLE_UNKNOWN;
    if (g) {
        g->used = ++pf->tick;
        r = my_role_locked(pf, g);
        if (owner && cap && g->owner) snprintf(owner, cap, "%s", g->owner);
    }
    cc_mutex_unlock(&pf->mu);
    return r;
}

int cc_pf_members_get(cc_pf *pf, const char *room, size_t offset, size_t limit, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    if (!pf || !room || !buf || !cap) return CC_ERR_INVALID;
    if (limit == 0) limit = 50;
    if (limit > MEMBERS_PAGE_MAX) limit = MEMBERS_PAGE_MAX;
    cc_mutex_lock(&pf->mu);
    group_e *g = group_find(pf, room);
    char *s = NULL;
    if (g) {
        g->used = ++pf->tick;
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "room_id");
        cj_w_str(&w, g->room);
        cj_w_key(&w, "total");
        cj_w_uint(&w, g->n);
        cj_w_key(&w, "offset");
        cj_w_uint(&w, offset);
        cj_w_key(&w, "items");
        cj_w_arr_begin(&w);
        for (size_t i = offset; i < g->n && i < offset + limit; i++) {
            const member *x = &g->m[i];
            cj_w_obj_begin(&w);
            cj_w_key(&w, "user_id");
            cj_w_str(&w, x->uid);
            cj_w_key(&w, "username");
            cj_w_str(&w, x->username ? x->username : "");
            cj_w_key(&w, "nickname");
            cj_w_str(&w, nonblank(x->nickname));
            if (nonblank(x->remark)) { /* 没有（或空白）就不出这个键，省得大群的 JSON 无谓变长 */
                cj_w_key(&w, "friend_remark");
                cj_w_str(&w, x->remark);
            }
            cj_w_key(&w, "display_name");
            cj_w_str(&w, nonblank(x->remark) ? x->remark : nonblank(x->nickname) ? x->nickname : nonblank(x->username) ? x->username : x->uid);
            cj_w_key(&w, "avatar_url");
            cj_w_str(&w, x->avatar_url);
            cj_w_key(&w, "avatar_object_key");
            cj_w_str(&w, x->avatar_key);
            cj_w_key(&w, "role");
            cj_w_str(&w, role_name(x->role));
            cj_w_key(&w, "joined_at");
            cj_w_str(&w, x->joined_at);
            cj_w_obj_end(&w);
        }
        cj_w_arr_end(&w);
        cj_w_obj_end(&w);
        s = cj_w_finish(&w, NULL);
    }
    cc_mutex_unlock(&pf->mu);
    if (!g) return 0;
    if (!s) return CC_ERR_NOMEM;
    int rc = copy_out(s, buf, cap);
    free(s);
    return rc;
}
