/* 表情回应、置顶、收藏、@所有人（022 T031）。规则与线程约定见 msg_extras.h。 */
#include "msg_extras.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "alnum_table.h"
#include "db.h"
#include "json.h"
#include "log.h"
#include "thread.h"
#include "timeline.h"

#define TAG "msgx"
#define RX_UIDS_MAX 500 /* 每个 key 记下的 user_ids 上限（只用于增量去重） */

static const char *const k_keys[] = { "\xF0\x9F\x91\x8D", "\xE2\x9D\xA4\xEF\xB8\x8F", "\xF0\x9F\x98\x82",
                                      "\xF0\x9F\x8E\x89", "\xF0\x9F\x98\xAE", "\xF0\x9F\x98\xA2" };
#define NKEYS (sizeof k_keys / sizeof k_keys[0])

typedef struct {
    char key[16];
    int64_t count;
    bool self;
    char **uids;
    size_t nu;
} rx_item;

typedef struct {
    char *room, *id;
    rx_item *v;
    size_t n;
    uint64_t used;
} rx_entry;

typedef struct {
    char *room;
    char *json; /* [MessageInfo…]，pinned_at 倒序 */
    int64_t loaded_ms;
    uint64_t used;
} pin_entry;

typedef struct {
    char *id;
    bool on;
    uint64_t used;
} fav_entry;

struct cc_mx {
    cc_mx_host h;
    cc_mutex mu; /* 保护以下字段 */
    uint64_t sess;
    uint64_t tick;
    rx_entry *rx; /* 按 (room, id) 升序 */
    size_t nrx, caprx;
    pin_entry pins[CC_MX_PIN_ROOMS];
    size_t npin;
    fav_entry *fav; /* 按 id 升序 */
    size_t nfav, capfav;
    char *fetch[CC_MX_FETCH_MAX]; /* "room\nid" */
    size_t nfetch;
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

static bool id_ok(const char *s) {
    if (!s || !*s || strlen(s) > CC_DB_ID_MAX || !strncmp(s, CC_DB_LOCAL_PREFIX, strlen(CC_DB_LOCAL_PREFIX))) return false;
    for (const char *p = s; *p; p++)
        if (!(isalnum((unsigned char)*p) || *p == '-' || *p == '_')) return false;
    return true;
}

static bool sess_ok(cc_mx *mx, uint64_t sess, char *uid, size_t cap) {
    return sess && mx->h.session(mx->h.ctx, uid, cap) == sess;
}

static struct cc_tl *cur_tl(cc_mx *mx) { return mx->h.tl ? mx->h.tl(mx->h.ctx) : NULL; }
static struct cc_db *cur_db(cc_mx *mx) { return mx->h.db ? mx->h.db(mx->h.ctx) : NULL; }

static void nomem(cc_mx *mx, cc_req req) { mx->h.fail_local(mx->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足"); }
static void cancelled(cc_mx *mx, cc_req req) {
    mx->h.fail_local(mx->h.ctx, req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "会话已变化");
}

/* CC_EV_REACTIONS：message 为 room_id，payload {"room_id","message_id"} */
static void emit_rx(cc_mx *mx, const char *room, const char *id) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room);
    cj_w_key(&w, "message_id");
    cj_w_str(&w, id);
    cj_w_obj_end(&w);
    mx->h.emit(mx->h.ctx, CC_EV_REACTIONS, 0, 0, dups(room), cj_w_finish(&w, NULL));
}

static void rx_item_clear(rx_item *it) {
    for (size_t i = 0; i < it->nu; i++) free(it->uids[i]);
    free(it->uids);
    memset(it, 0, sizeof *it);
}

static void rx_entry_clear(rx_entry *e) {
    for (size_t i = 0; i < e->n; i++) rx_item_clear(&e->v[i]);
    free(e->v);
    free(e->room);
    free(e->id);
    memset(e, 0, sizeof *e);
}

/* 持 mu：清空全部缓存 */
static void clear_locked(cc_mx *mx) {
    for (size_t i = 0; i < mx->nrx; i++) rx_entry_clear(&mx->rx[i]);
    mx->nrx = 0;
    for (size_t i = 0; i < mx->npin; i++) {
        free(mx->pins[i].room);
        free(mx->pins[i].json);
    }
    mx->npin = 0;
    for (size_t i = 0; i < mx->nfav; i++) free(mx->fav[i].id);
    mx->nfav = 0;
    for (size_t i = 0; i < mx->nfetch; i++) free(mx->fetch[i]);
    mx->nfetch = 0;
}

/* 持 mu：缓存属于 sess（换了会话先清空） */
static void adopt_locked(cc_mx *mx, uint64_t sess) {
    if (mx->sess == sess) return;
    clear_locked(mx);
    mx->sess = sess;
}

/* ---------------------------------------------------------------- 纯函数 */

bool cc_mx_reaction_key_ok(const char *key) {
    if (!key) return false;
    for (size_t i = 0; i < NKEYS; i++)
        if (!strcmp(key, k_keys[i])) return true;
    return false;
}

/* 服务端 push.rs 的 @ 记号（规整为小写后比较；中文不受大小写影响） */
static const char *const k_all[] = { "all", "everyone", "here", "全体", "全员", "所有人", "全体成员", "全体人员" };

/* 非 ASCII 码点是否字母数字：服务端 char::is_alphanumeric 的同款（区段表由 Rust 1.94 生成，见 alnum_table.h） */
static bool wide_alnum(uint32_t c) {
    size_t lo = 0, hi = sizeof k_alnum_ranges / sizeof k_alnum_ranges[0];
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (c < k_alnum_ranges[mid][0]) hi = mid;
        else if (c > k_alnum_ranges[mid][1]) lo = mid + 1;
        else return true;
    }
    return false;
}

/* 解一个 UTF-8 码点，返回字节数（不合法按 1 字节、码点 0xFFFD） */
static size_t utf8_next(const unsigned char *s, uint32_t *cp) {
    unsigned char b = s[0];
    size_t n = b < 0x80 ? 1 : (b & 0xE0) == 0xC0 ? 2 : (b & 0xF0) == 0xE0 ? 3 : (b & 0xF8) == 0xF0 ? 4 : 0;
    if (!n) {
        *cp = 0xFFFD;
        return 1;
    }
    uint32_t c = n == 1 ? b : n == 2 ? (b & 0x1Fu) : n == 3 ? (b & 0x0Fu) : (b & 0x07u);
    for (size_t i = 1; i < n; i++) {
        if ((s[i] & 0xC0) != 0x80) {
            *cp = 0xFFFD;
            return 1;
        }
        c = (c << 6) | (s[i] & 0x3Fu);
    }
    *cp = c;
    return n;
}

bool cc_mx_text_mentions_all(const char *text) {
    if (!text) return false;
    for (const char *p = strchr(text, '@'); p; p = strchr(p + 1, '@')) {
        if (p > text) {
            unsigned char b = (unsigned char)p[-1];
            if (isalnum(b) || b == '_' || b == '.' || b == '+' || b == '-') continue;
        }
        const unsigned char *t = (const unsigned char *)p + 1;
        /* token：服务端 is_mention_char —— ASCII 字母数字、_ -，以及非 ASCII 的字母数字（「@所有人们」整体是一个 token，不算） */
        size_t n = 0;
        while (t[n]) {
            uint32_t cp = 0;
            size_t k = utf8_next(t + n, &cp);
            bool ok = cp < 0x80 ? (isalnum((int)cp) || cp == '_' || cp == '-') : wide_alnum(cp);
            if (!ok) break;
            n += k;
        }
        if (!n || n > 32) continue;
        char low[40];
        for (size_t i = 0; i < n; i++) low[i] = (char)tolower((unsigned char)t[i]);
        low[n] = 0;
        for (size_t i = 0; i < sizeof k_all / sizeof k_all[0]; i++)
            if (!strcmp(low, k_all[i])) return true;
    }
    return false;
}

/* 改写对象：去掉 drop 里的键，再在末尾写 add（已是 "键":值 片段，可为空） */
static char *obj_rewrite(const char *json, const char *const *drop, size_t nd, const char *add) {
    cj_doc *d = json ? cj_read(json, strlen(json), NULL) : NULL;
    const cj_val *root = cj_doc_get_root(d);
    if (!cj_is_obj(root)) {
        cj_doc_free(d);
        return NULL;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    for (size_t i = 0; i < cj_obj_size(root); i++) {
        const char *k = cj_get_str(cj_obj_key_at(root, i));
        bool skip = false;
        for (size_t j = 0; j < nd && !skip; j++) skip = k && !strcmp(k, drop[j]);
        if (skip || !k) continue;
        cj_w_key(&w, k);
        cj_w_val(&w, cj_obj_val_at(root, i));
    }
    cj_w_obj_end(&w);
    char *base = cj_w_finish(&w, NULL);
    cj_doc_free(d);
    if (!base || !add || !*add) return base;
    size_t bl = strlen(base), al = strlen(add);
    char *out = malloc(bl + al + 2);
    if (!out) {
        free(base);
        return NULL;
    }
    memcpy(out, base, bl - 1); /* 去掉 } */
    size_t k = bl - 1;
    if (bl > 2) out[k++] = ',';
    memcpy(out + k, add, al);
    k += al;
    out[k++] = '}';
    out[k] = 0;
    free(base);
    return out;
}

char *cc_mx_pin_patch(const char *json, bool pinned, const char *at, const char *by) {
    static const char *const drop[] = { "is_pinned", "pinned_at", "pinned_by" };
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "is_pinned");
    cj_w_bool(&w, pinned);
    if (pinned && at) {
        cj_w_key(&w, "pinned_at");
        cj_w_str(&w, at);
    }
    if (pinned && by) {
        cj_w_key(&w, "pinned_by");
        cj_w_str(&w, by);
    }
    cj_w_obj_end(&w);
    char *frag = cj_w_finish(&w, NULL);
    if (!frag) return NULL;
    size_t fl = strlen(frag);
    frag[fl - 1] = 0; /* 只要 {…} 里面的部分 */
    char *out = obj_rewrite(json, drop, 3, frag + 1);
    free(frag);
    return out;
}

char *cc_mx_with_reactions(const char *json, const char *rx) {
    if (!json || !rx) return NULL;
    static const char *const drop[] = { "reactions" };
    size_t rl = strlen(rx);
    char *add = malloc(rl + 16);
    if (!add) return NULL;
    snprintf(add, rl + 16, "\"reactions\":%s", rx);
    char *out = NULL;
    if (strstr(json, "\"reactions\"")) {
        out = obj_rewrite(json, drop, 1, add);
    } else {
        /* 快路径：服务端消息 JSON 不带 reactions，直接接在末尾 */
        size_t jl = strlen(json);
        while (jl && isspace((unsigned char)json[jl - 1])) jl--;
        if (jl >= 2 && json[0] == '{' && json[jl - 1] == '}') {
            size_t al = strlen(add);
            out = malloc(jl + al + 2);
            if (out) {
                memcpy(out, json, jl - 1);
                size_t k = jl - 1;
                bool empty = true;
                for (size_t i = 1; i < jl - 1 && empty; i++) empty = isspace((unsigned char)json[i]) != 0;
                if (!empty) out[k++] = ',';
                memcpy(out + k, add, al);
                k += al;
                out[k++] = '}';
                out[k] = 0;
            }
        }
    }
    free(add);
    return out;
}

/* ---------------------------------------------------------------- 回应缓存 */

static int rx_cmp(const char *ra, const char *ia, const char *rb, const char *ib) {
    int c = strcmp(ra, rb);
    return c ? c : strcmp(ia, ib);
}

/* 持 mu：查找；没找到返回 -1，*at 为插入位置 */
static ptrdiff_t rx_find(cc_mx *mx, const char *room, const char *id, size_t *at) {
    size_t lo = 0, hi = mx->nrx;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int c = rx_cmp(mx->rx[mid].room, mx->rx[mid].id, room, id);
        if (c == 0) return (ptrdiff_t)mid;
        if (c < 0) lo = mid + 1;
        else hi = mid;
    }
    if (at) *at = lo;
    return -1;
}

/* 排序：count 降序，key 升序（同服务端） */
static int item_cmp(const void *a, const void *b) {
    const rx_item *x = (const rx_item *)a, *y = (const rx_item *)b;
    if (x->count != y->count) return x->count > y->count ? -1 : 1;
    return strcmp(x->key, y->key);
}

/* 服务端 summaries → 条目数组（跳过不认识的 key 与 count <= 0）。内存不足返回 false。 */
static bool parse_summaries(const cj_val *arr, const char *uid, rx_item **out, size_t *n) {
    *out = NULL;
    *n = 0;
    size_t m = cj_arr_size(arr);
    if (!m) return true;
    rx_item *v = calloc(m, sizeof *v);
    if (!v) return false;
    size_t k = 0;
    for (size_t i = 0; i < m; i++) {
        const cj_val *s = cj_arr_get(arr, i);
        const char *key = jstr(s, "reaction_key");
        const cj_val *cv = cj_obj_get(s, "count");
        int64_t cnt = cj_is_num(cv) ? cj_get_sint(cv) : 0;
        if (!cc_mx_reaction_key_ok(key) || cnt <= 0) continue;
        rx_item *it = &v[k];
        snprintf(it->key, sizeof it->key, "%s", key);
        it->count = cnt;
        const cj_val *hs = cj_obj_get(s, "has_self");
        it->self = cj_is_bool(hs) && cj_get_bool(hs);
        const cj_val *us = cj_obj_get(s, "user_ids");
        size_t nu = cj_arr_size(us);
        if (nu > RX_UIDS_MAX) nu = RX_UIDS_MAX;
        if (nu) {
            it->uids = calloc(nu, sizeof *it->uids);
            if (!it->uids) goto oom;
            for (size_t j = 0; j < nu; j++) {
                const char *u = cj_get_str(cj_arr_get(us, j));
                if (!u) continue;
                it->uids[it->nu] = dups(u);
                if (!it->uids[it->nu]) goto oom;
                if (uid && !strcmp(u, uid)) it->self = true;
                it->nu++;
            }
        }
        k++;
    }
    if (k > 1) qsort(v, k, sizeof *v, item_cmp);
    *out = v;
    *n = k;
    return true;
oom:
    for (size_t i = 0; i <= k && i < m; i++) rx_item_clear(&v[i]);
    free(v);
    return false;
}

static void items_free(rx_item *v, size_t n) {
    for (size_t i = 0; i < n; i++) rx_item_clear(&v[i]);
    free(v);
}

/* 持 mu：换掉 (room, id) 的条目（接管 v）；需要时淘汰最久未用的。内存不足返回 false（v 已释放）。 */
static bool rx_put_locked(cc_mx *mx, const char *room, const char *id, rx_item *v, size_t n) {
    size_t at = 0;
    ptrdiff_t i = rx_find(mx, room, id, &at);
    if (i >= 0) {
        rx_entry *e = &mx->rx[i];
        items_free(e->v, e->n);
        e->v = v;
        e->n = n;
        e->used = ++mx->tick;
        return true;
    }
    if (mx->nrx >= CC_MX_RX_MAX) {
        size_t old = 0;
        for (size_t j = 1; j < mx->nrx; j++)
            if (mx->rx[j].used < mx->rx[old].used) old = j;
        rx_entry_clear(&mx->rx[old]);
        memmove(&mx->rx[old], &mx->rx[old + 1], (mx->nrx - old - 1) * sizeof *mx->rx);
        mx->nrx--;
        rx_find(mx, room, id, &at);
    }
    if (mx->nrx == mx->caprx) {
        size_t nc = mx->caprx ? mx->caprx * 2 : 64;
        rx_entry *nv = realloc(mx->rx, nc * sizeof *nv);
        if (!nv) {
            items_free(v, n);
            return false;
        }
        mx->rx = nv;
        mx->caprx = nc;
    }
    rx_entry e = { dups(room), dups(id), v, n, ++mx->tick };
    if (!e.room || !e.id) {
        free(e.room);
        free(e.id);
        items_free(v, n);
        return false;
    }
    memmove(&mx->rx[at + 1], &mx->rx[at], (mx->nrx - at) * sizeof *mx->rx);
    mx->rx[at] = e;
    mx->nrx++;
    return true;
}

/* 条目 → JSON 数组；with_uids 时带 user_ids（*_get 用），否则只带快照要的三个字段 */
static char *items_json(const rx_item *v, size_t n, bool with_uids) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_arr_begin(&w);
    for (size_t i = 0; i < n; i++) {
        cj_w_obj_begin(&w);
        cj_w_key(&w, "reaction_key");
        cj_w_str(&w, v[i].key);
        cj_w_key(&w, "count");
        cj_w_int(&w, v[i].count);
        cj_w_key(&w, "has_self");
        cj_w_bool(&w, v[i].self);
        if (with_uids) {
            cj_w_key(&w, "user_ids");
            cj_w_arr_begin(&w);
            for (size_t j = 0; j < v[i].nu; j++) cj_w_str(&w, v[i].uids[j]);
            cj_w_arr_end(&w);
        }
        cj_w_obj_end(&w);
    }
    cj_w_arr_end(&w);
    return cj_w_finish(&w, NULL);
}

/* 持 mu：WS 增量（同 Android RoomChatRepository.applyReactionUpdate）。没有这条缓存返回 false。 */
static bool rx_apply_locked(cc_mx *mx, const char *room, const char *id, const char *key, const char *user, bool add,
                            bool mine) {
    ptrdiff_t i = rx_find(mx, room, id, NULL);
    if (i < 0) return false;
    rx_entry *e = &mx->rx[i];
    e->used = ++mx->tick;
    rx_item *it = NULL;
    for (size_t j = 0; j < e->n && !it; j++)
        if (!strcmp(e->v[j].key, key)) it = &e->v[j];
    if (add) {
        if (!it) {
            rx_item *nv = realloc(e->v, (e->n + 1) * sizeof *nv);
            if (!nv) return true;
            e->v = nv;
            it = &e->v[e->n++];
            memset(it, 0, sizeof *it);
            snprintf(it->key, sizeof it->key, "%s", key);
        }
        bool known = false;
        for (size_t j = 0; j < it->nu && !known; j++) known = !strcmp(it->uids[j], user);
        if (!known && !(mine && it->self)) {
            it->count++;
            if (it->nu < RX_UIDS_MAX) {
                char **nu = realloc(it->uids, (it->nu + 1) * sizeof *nu);
                if (nu) {
                    it->uids = nu;
                    it->uids[it->nu] = dups(user);
                    if (it->uids[it->nu]) it->nu++;
                }
            }
        }
        if (mine) it->self = true;
    } else if (it) {
        ptrdiff_t pos = -1;
        for (size_t j = 0; j < it->nu && pos < 0; j++)
            if (!strcmp(it->uids[j], user)) pos = (ptrdiff_t)j;
        /* 名单完整（人数 = 计数）却不在里面、或本人本来就没回应：不减 */
        bool complete = (int64_t)it->nu == it->count;
        if (pos >= 0 || (!complete && !(mine && !it->self))) it->count--;
        if (pos >= 0) {
            free(it->uids[pos]);
            memmove(&it->uids[pos], &it->uids[pos + 1], (it->nu - (size_t)pos - 1) * sizeof *it->uids);
            it->nu--;
        }
        if (mine) it->self = false;
        if (it->count <= 0) {
            size_t k = (size_t)(it - e->v);
            rx_item_clear(it);
            memmove(&e->v[k], &e->v[k + 1], (e->n - k - 1) * sizeof *e->v);
            e->n--;
        }
    }
    if (e->n > 1) qsort(e->v, e->n, sizeof *e->v, item_cmp);
    return true;
}

char *cc_mx_decorate(cc_mx *mx, const char *room, const char *id, const char *json) {
    if (!mx || !room || !id || !json) return NULL;
    char *rx = NULL;
    cc_mutex_lock(&mx->mu);
    if (mx->nrx) {
        ptrdiff_t i = rx_find(mx, room, id, NULL);
        if (i >= 0) rx = items_json(mx->rx[i].v, mx->rx[i].n, false);
    }
    cc_mutex_unlock(&mx->mu);
    if (!rx) return NULL;
    char *out = cc_mx_with_reactions(json, rx);
    free(rx);
    return out;
}

int cc_mx_reactions_get(cc_mx *mx, const char *room, const char *id, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    if (!mx || !room || !id || !buf || !cap) return CC_ERR_INVALID;
    char *s = NULL;
    bool hit = false;
    cc_mutex_lock(&mx->mu);
    ptrdiff_t i = rx_find(mx, room, id, NULL);
    if (i >= 0) {
        hit = true;
        mx->rx[i].used = ++mx->tick;
        s = items_json(mx->rx[i].v, mx->rx[i].n, true);
    }
    cc_mutex_unlock(&mx->mu);
    if (!hit) return 0;
    if (!s) return CC_ERR_NOMEM;
    size_t n = strlen(s);
    int rc = n < cap ? (int)n : CC_ERR_TOO_BIG;
    if (n < cap) memcpy(buf, s, n + 1);
    free(s);
    return rc;
}

/* 该 key 本人是否已回应（缓存；不知道按没有） */
static bool rx_has_self(cc_mx *mx, const char *room, const char *id, const char *key) {
    bool self = false;
    cc_mutex_lock(&mx->mu);
    ptrdiff_t i = rx_find(mx, room, id, NULL);
    for (size_t j = 0; i >= 0 && j < mx->rx[i].n && !self; j++)
        if (!strcmp(mx->rx[i].v[j].key, key)) self = mx->rx[i].v[j].self;
    cc_mutex_unlock(&mx->mu);
    return self;
}

/* 响应 summaries 落进缓存、重新发布时间线、推 CC_EV_REACTIONS；返回规整后的数组 JSON（payload 用，malloc） */
static char *rx_store(cc_mx *mx, uint64_t sess, const char *uid, const char *room, const char *id, const cj_val *sum,
                      bool *ok) {
    rx_item *v = NULL;
    size_t n = 0;
    *ok = parse_summaries(sum, uid, &v, &n);
    if (!*ok) return NULL;
    char *out = items_json(v, n, true);
    cc_mutex_lock(&mx->mu);
    adopt_locked(mx, sess);
    bool put = rx_put_locked(mx, room, id, v, n);
    cc_mutex_unlock(&mx->mu);
    if (!put) cc_log(CC_LOG_WARN, TAG, "reaction cache: out of memory");
    cc_tl_hook_republish(cur_tl(mx), room);
    emit_rx(mx, room, id);
    return out;
}

static char *rx_payload(const char *room, const char *id, const char *key, int added, const char *arr) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room);
    cj_w_key(&w, "message_id");
    cj_w_str(&w, id);
    if (key) {
        cj_w_key(&w, "reaction_key");
        cj_w_str(&w, key);
        cj_w_key(&w, "added");
        cj_w_bool(&w, added != 0);
    }
    cj_w_key(&w, "reactions");
    cj_w_raw(&w, arr, strlen(arr));
    cj_w_obj_end(&w);
    return cj_w_finish(&w, NULL);
}

/* 解析 {"id", 其他键} 参数；id 不合法返回 NULL */
static cj_doc *arg_doc(const char *arg, const char **id) {
    cj_doc *d = arg ? cj_read(arg, strlen(arg), NULL) : NULL;
    *id = jstr(cj_doc_get_root(d), "id");
    if (!id_ok(*id)) {
        cj_doc_free(d);
        *id = NULL;
        return NULL;
    }
    return d;
}

/* 一次请求的公共收尾：会话变了按取消；失败推 FAILED。返回 true 表示请求成功、可以继续 */
static bool call_ok(cc_mx *mx, cc_req req, uint64_t sess, int rc, cc_api_result *r, char *uid, size_t cap) {
    if (!sess_ok(mx, sess, uid, cap)) {
        if (req) cancelled(mx, req);
        cc_api_result_free(r);
        return false;
    }
    if (rc != 0) {
        if (req) mx->h.emit_fail(mx->h.ctx, req, r, NULL);
        cc_api_result_free(r);
        return false;
    }
    return true;
}

static void fetch_done(cc_mx *mx, const char *room, const char *id) {
    cc_mutex_lock(&mx->mu);
    for (size_t i = 0; i < mx->nfetch; i++) {
        const char *f = mx->fetch[i];
        size_t rl = strlen(room);
        if (!strncmp(f, room, rl) && f[rl] == '\n' && !strcmp(f + rl + 1, id)) {
            free(mx->fetch[i]);
            mx->fetch[i] = mx->fetch[--mx->nfetch];
            break;
        }
    }
    cc_mutex_unlock(&mx->mu);
}

static void run_reactions(cc_mx *mx, cc_req req, const char *room, const char *arg, uint64_t sess,
                          cc_net_cancel *cancel) {
    const char *id = NULL;
    cj_doc *ad = arg_doc(arg, &id);
    if (id && !req) fetch_done(mx, room, id);
    if (!sess_ok(mx, sess, NULL, 0)) {
        cj_doc_free(ad);
        if (req) cancelled(mx, req);
        return;
    }
    if (!id || !id_ok(room)) {
        cj_doc_free(ad);
        if (req) mx->h.fail_local(mx->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "参数无效");
        return;
    }
    char path[CC_DB_ID_MAX * 2 + 48];
    snprintf(path, sizeof path, "/rooms/%s/messages/%s/reactions", room, id);
    cc_api_req q;
    memset(&q, 0, sizeof q);
    q.path = path;
    q.cancel = cancel;
    cc_api_result r;
    memset(&r, 0, sizeof r);
    int rc = mx->h.call(mx->h.ctx, &q, &r);
    char uid[CC_DB_ID_MAX + 1] = "";
    if (!call_ok(mx, req, sess, rc, &r, uid, sizeof uid)) {
        cj_doc_free(ad);
        return;
    }
    const cj_val *sum = cj_obj_get(r.payload, "summaries");
    if (!cj_is_arr(sum)) {
        cc_api_result_free(&r);
        cj_doc_free(ad);
        if (req) mx->h.fail_local(mx->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "回应响应格式不对");
        return;
    }
    bool ok = false;
    char *arr = rx_store(mx, sess, uid, room, id, sum, &ok);
    cc_api_result_free(&r);
    char *p = arr ? rx_payload(room, id, NULL, 0, arr) : NULL;
    free(arr);
    if (req) {
        if (p) mx->h.emit(mx->h.ctx, CC_EV_DONE, req, 0, NULL, p);
        else nomem(mx, req);
    } else {
        free(p);
    }
    cj_doc_free(ad);
}

static void run_react(cc_mx *mx, cc_req req, const char *room, const char *arg, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(mx, sess, NULL, 0)) {
        cancelled(mx, req);
        return;
    }
    const char *id = NULL;
    cj_doc *ad = arg_doc(arg, &id);
    const char *key = jstr(cj_doc_get_root(ad), "key");
    if (!id || !id_ok(room) || !cc_mx_reaction_key_ok(key)) {
        cj_doc_free(ad);
        mx->h.fail_local(mx->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "参数无效");
        return;
    }
    /* 同 iOS / Android：按该 key 当前的 has_self 决定加还是删 */
    bool remove = rx_has_self(mx, room, id, key);
    char path[CC_DB_ID_MAX * 2 + 48];
    snprintf(path, sizeof path, "/rooms/%s/messages/%s/reactions", room, id);
    cc_api_kv qv[1] = { { "reaction_key", key } };
    char *body = NULL;
    if (!remove) {
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "reaction_key");
        cj_w_str(&w, key);
        cj_w_obj_end(&w);
        body = cj_w_finish(&w, NULL);
        if (!body) {
            cj_doc_free(ad);
            nomem(mx, req);
            return;
        }
    }
    cc_api_req q;
    memset(&q, 0, sizeof q);
    q.method = remove ? "DELETE" : "POST";
    q.path = path;
    q.json = body;
    if (remove) {
        q.query = qv;
        q.nquery = 1;
    }
    q.cancel = cancel;
    cc_api_result r;
    memset(&r, 0, sizeof r);
    int rc = mx->h.call(mx->h.ctx, &q, &r);
    free(body);
    char uid[CC_DB_ID_MAX + 1] = "";
    if (rc != 0 && remove && r.status == 400 && sess_ok(mx, sess, NULL, 0)) {
        /* 缓存说有、服务端说没有：缓存过期，失败之后排一次 GET 校正 */
        mx->h.enqueue(mx->h.ctx, CC_MX_CMD_REACTIONS, room, arg, 0, sess);
    }
    if (!call_ok(mx, req, sess, rc, &r, uid, sizeof uid)) {
        cj_doc_free(ad);
        return;
    }
    const cj_val *sum = cj_obj_get(r.payload, "summaries");
    if (!cj_is_arr(sum)) {
        cc_api_result_free(&r);
        cj_doc_free(ad);
        mx->h.fail_local(mx->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "回应响应格式不对");
        return;
    }
    bool ok = false;
    char *arr = rx_store(mx, sess, uid, room, id, sum, &ok);
    cc_api_result_free(&r);
    char *p = arr ? rx_payload(room, id, key, !remove, arr) : NULL;
    free(arr);
    cj_doc_free(ad);
    if (p) mx->h.emit(mx->h.ctx, CC_EV_DONE, req, 0, NULL, p);
    else nomem(mx, req);
}

/* ---------------------------------------------------------------- 置顶 */

typedef struct {
    const char *id;
    bool pinned;
    const char *at, *by;
    size_t hits;
} pin_ctx;

static char *pin_rewrite(void *u, const char *id, int64_t sort_us, bool local, const char *json) {
    (void)sort_us;
    pin_ctx *k = (pin_ctx *)u;
    if (local || strcmp(id, k->id) != 0) return NULL;
    k->hits++;
    return cc_mx_pin_patch(json, k->pinned, k->at, k->by);
}

/* 窗口与本地缓存里这一行的置顶字段（缓存里没有就不建） */
static void apply_pin(cc_mx *mx, const char *room, const char *id, bool pinned, const char *at, const char *by) {
    pin_ctx k = { id, pinned, at, by, 0 };
    cc_tl_hook_rewrite(cur_tl(mx), room, pin_rewrite, &k);
    struct cc_db *db = cur_db(mx);
    cc_db_msg m;
    memset(&m, 0, sizeof m);
    if (db && cc_db_msg_get(db, room, id, &m) == 0) {
        char *nj = m.state == CC_DB_SENT ? cc_mx_pin_patch(m.json, pinned, at, by) : NULL;
        cc_db_msg_clear(&m);
        if (nj) {
            const char *one[1] = { nj };
            int rc = cc_db_msgs_apply(db, room, one, 1, NULL, 0, -1);
            if (rc != 0) cc_log(CC_LOG_WARN, TAG, "pin cache apply rc=%d", rc);
            free(nj);
        }
    }
}

/* 持 mu */
static ptrdiff_t pin_find(cc_mx *mx, const char *room) {
    for (size_t i = 0; i < mx->npin; i++)
        if (!strcmp(mx->pins[i].room, room)) return (ptrdiff_t)i;
    return -1;
}

/* 持 mu：换掉 room 的置顶列表（接管 json） */
static void pin_put_locked(cc_mx *mx, const char *room, char *json) {
    ptrdiff_t i = pin_find(mx, room);
    if (i < 0) {
        if (mx->npin == CC_MX_PIN_ROOMS) {
            size_t old = 0;
            for (size_t j = 1; j < mx->npin; j++)
                if (mx->pins[j].used < mx->pins[old].used) old = j;
            free(mx->pins[old].room);
            free(mx->pins[old].json);
            mx->pins[old] = mx->pins[--mx->npin];
        }
        char *r = dups(room);
        if (!r) {
            free(json);
            return;
        }
        i = (ptrdiff_t)mx->npin++;
        mx->pins[i].room = r;
        mx->pins[i].json = NULL;
    }
    free(mx->pins[i].json);
    mx->pins[i].json = json;
    mx->pins[i].loaded_ms = cc_now_ms();
    mx->pins[i].used = ++mx->tick;
}

/* 本机置顶 / 取消成功：已缓存的列表就地增删（message 为置顶后的 MessageInfo，可为 NULL） */
static void pin_list_local(cc_mx *mx, uint64_t sess, const char *room, const char *id, bool pinned,
                           const cj_val *message) {
    cc_mutex_lock(&mx->mu);
    adopt_locked(mx, sess);
    ptrdiff_t i = pin_find(mx, room);
    char *cur = i >= 0 && mx->pins[i].json ? dups(mx->pins[i].json) : NULL;
    cc_mutex_unlock(&mx->mu);
    if (!cur) return;
    cj_doc *d = cj_read(cur, strlen(cur), NULL);
    const cj_val *arr = cj_doc_get_root(d);
    cj_writer w;
    cj_w_init(&w);
    cj_w_arr_begin(&w);
    if (pinned && cj_is_obj(message)) cj_w_val(&w, message);
    for (size_t k = 0; k < cj_arr_size(arr); k++) {
        const cj_val *m = cj_arr_get(arr, k);
        const char *mid = jstr(m, "id");
        if (mid && !strcmp(mid, id)) continue;
        cj_w_val(&w, m);
    }
    cj_w_arr_end(&w);
    char *nj = cj_w_finish(&w, NULL);
    cj_doc_free(d);
    free(cur);
    if (!nj) return;
    cc_mutex_lock(&mx->mu);
    if (mx->sess == sess && pin_find(mx, room) >= 0) pin_put_locked(mx, room, nj);
    else free(nj);
    cc_mutex_unlock(&mx->mu);
}

static char *pins_payload(const char *room, const char *arr) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room);
    cj_w_key(&w, "messages");
    cj_w_raw(&w, arr, strlen(arr));
    cj_w_obj_end(&w);
    return cj_w_finish(&w, NULL);
}

static void emit_pins(cc_mx *mx, const char *room, const char *id, bool pinned) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room);
    cj_w_key(&w, "message_id");
    cj_w_str(&w, id);
    if (id) {
        cj_w_key(&w, "is_pinned");
        cj_w_bool(&w, pinned);
    }
    cj_w_obj_end(&w);
    mx->h.emit(mx->h.ctx, CC_EV_PINS, 0, 0, dups(room), cj_w_finish(&w, NULL));
}

static void run_pins(cc_mx *mx, cc_req req, const char *room, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(mx, sess, NULL, 0)) {
        if (req) cancelled(mx, req);
        return;
    }
    if (!id_ok(room)) {
        if (req) mx->h.fail_local(mx->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "参数无效");
        return;
    }
    char path[CC_DB_ID_MAX + 40];
    snprintf(path, sizeof path, "/rooms/%s/pinned-messages", room);
    cc_api_req q;
    memset(&q, 0, sizeof q);
    q.path = path;
    q.cancel = cancel;
    cc_api_result r;
    memset(&r, 0, sizeof r);
    int rc = mx->h.call(mx->h.ctx, &q, &r);
    if (!call_ok(mx, req, sess, rc, &r, NULL, 0)) return;
    const cj_val *arr = r.payload;
    if (!cj_is_arr(arr)) {
        cc_api_result_free(&r);
        if (req) mx->h.fail_local(mx->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "置顶列表格式不对");
        return;
    }
    /* 只留对象且有 id、未删除的（同 iOS：已删除的不进置顶栏） */
    cj_writer w;
    cj_w_init(&w);
    cj_w_arr_begin(&w);
    for (size_t i = 0; i < cj_arr_size(arr); i++) {
        const cj_val *m = cj_arr_get(arr, i);
        const cj_val *del = cj_obj_get(m, "is_deleted");
        if (!cj_is_obj(m) || !id_ok(jstr(m, "id")) || (cj_is_bool(del) && cj_get_bool(del))) continue;
        cj_w_val(&w, m);
    }
    cj_w_arr_end(&w);
    char *list = cj_w_finish(&w, NULL);
    cc_api_result_free(&r);
    char *p = list ? pins_payload(room, list) : NULL;
    if (list) {
        cc_mutex_lock(&mx->mu);
        adopt_locked(mx, sess);
        pin_put_locked(mx, room, list);
        cc_mutex_unlock(&mx->mu);
        emit_pins(mx, room, NULL, false);
    }
    if (req) {
        if (p) mx->h.emit(mx->h.ctx, CC_EV_DONE, req, 0, NULL, p);
        else nomem(mx, req);
    } else {
        free(p);
    }
}

static void run_pin(cc_mx *mx, cc_req req, const char *room, const char *arg, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(mx, sess, NULL, 0)) {
        cancelled(mx, req);
        return;
    }
    const char *id = NULL;
    cj_doc *ad = arg_doc(arg, &id);
    const cj_val *pv = cj_obj_get(cj_doc_get_root(ad), "pin");
    if (!id || !id_ok(room) || !cj_is_bool(pv)) {
        cj_doc_free(ad);
        mx->h.fail_local(mx->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "参数无效");
        return;
    }
    bool pin = cj_get_bool(pv);
    char path[CC_DB_ID_MAX * 2 + 40];
    snprintf(path, sizeof path, "/rooms/%s/messages/%s/pin", room, id);
    cc_api_req q;
    memset(&q, 0, sizeof q);
    q.method = pin ? "POST" : "DELETE";
    q.path = path;
    q.cancel = cancel;
    cc_api_result r;
    memset(&r, 0, sizeof r);
    int rc = mx->h.call(mx->h.ctx, &q, &r);
    if (!call_ok(mx, req, sess, rc, &r, NULL, 0)) {
        cj_doc_free(ad);
        return;
    }
    const cj_val *p = r.payload;
    const cj_val *ip = cj_obj_get(p, "is_pinned");
    if (!cj_is_obj(p) || !cj_is_bool(ip)) {
        cc_api_result_free(&r);
        cj_doc_free(ad);
        mx->h.fail_local(mx->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "置顶响应格式不对");
        return;
    }
    bool now = cj_get_bool(ip);
    const char *at = jstr(p, "pinned_at"), *by = jstr(p, "pinned_by");
    apply_pin(mx, room, id, now, at, by);
    pin_list_local(mx, sess, room, id, now, cj_obj_get(p, "message"));
    emit_pins(mx, room, id, now);
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room);
    cj_w_key(&w, "message_id");
    cj_w_str(&w, id);
    cj_w_key(&w, "is_pinned");
    cj_w_bool(&w, now);
    cj_w_key(&w, "pinned_at");
    cj_w_str(&w, now ? at : NULL);
    cj_w_key(&w, "pinned_at_ms");
    cj_w_int(&w, now && at ? cc_db_time_us(at) / 1000 : 0);
    cj_w_key(&w, "pinned_by");
    cj_w_str(&w, now ? by : NULL);
    cj_w_obj_end(&w);
    char *out = cj_w_finish(&w, NULL);
    cc_api_result_free(&r);
    cj_doc_free(ad);
    if (out) mx->h.emit(mx->h.ctx, CC_EV_DONE, req, 0, NULL, out);
    else nomem(mx, req);
}

int cc_mx_pinned_get(cc_mx *mx, const char *room, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    if (!mx || !room || !buf || !cap) return CC_ERR_INVALID;
    char *s = NULL;
    bool hit = false;
    cc_mutex_lock(&mx->mu);
    ptrdiff_t i = pin_find(mx, room);
    if (i >= 0 && mx->pins[i].json) {
        hit = true;
        mx->pins[i].used = ++mx->tick;
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "room_id");
        cj_w_str(&w, room);
        cj_w_key(&w, "loaded_at_ms");
        cj_w_int(&w, mx->pins[i].loaded_ms);
        cj_w_key(&w, "messages");
        cj_w_raw(&w, mx->pins[i].json, strlen(mx->pins[i].json));
        cj_w_obj_end(&w);
        s = cj_w_finish(&w, NULL);
    }
    cc_mutex_unlock(&mx->mu);
    if (!hit) return 0;
    if (!s) return CC_ERR_NOMEM;
    size_t n = strlen(s);
    int rc = n < cap ? (int)n : CC_ERR_TOO_BIG;
    if (n < cap) memcpy(buf, s, n + 1);
    free(s);
    return rc;
}

/* ---------------------------------------------------------------- 收藏 */

/* 持 mu */
static ptrdiff_t fav_find(cc_mx *mx, const char *id, size_t *at) {
    size_t lo = 0, hi = mx->nfav;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int c = strcmp(mx->fav[mid].id, id);
        if (c == 0) return (ptrdiff_t)mid;
        if (c < 0) lo = mid + 1;
        else hi = mid;
    }
    if (at) *at = lo;
    return -1;
}

/* 持 mu */
static void fav_set_locked(cc_mx *mx, const char *id, bool on) {
    size_t at = 0;
    ptrdiff_t i = fav_find(mx, id, &at);
    if (i >= 0) {
        mx->fav[i].on = on;
        mx->fav[i].used = ++mx->tick;
        return;
    }
    if (mx->nfav >= CC_MX_FAV_MAX) {
        size_t old = 0;
        for (size_t j = 1; j < mx->nfav; j++)
            if (mx->fav[j].used < mx->fav[old].used) old = j;
        free(mx->fav[old].id);
        memmove(&mx->fav[old], &mx->fav[old + 1], (mx->nfav - old - 1) * sizeof *mx->fav);
        mx->nfav--;
        fav_find(mx, id, &at);
    }
    if (mx->nfav == mx->capfav) {
        size_t nc = mx->capfav ? mx->capfav * 2 : 64;
        fav_entry *nv = realloc(mx->fav, nc * sizeof *nv);
        if (!nv) return;
        mx->fav = nv;
        mx->capfav = nc;
    }
    char *d = dups(id);
    if (!d) return;
    memmove(&mx->fav[at + 1], &mx->fav[at], (mx->nfav - at) * sizeof *mx->fav);
    mx->fav[at] = (fav_entry){ d, on, ++mx->tick };
    mx->nfav++;
}

int cc_mx_favorited(cc_mx *mx, const char *id) {
    if (!mx || !id) return -1;
    cc_mutex_lock(&mx->mu);
    ptrdiff_t i = fav_find(mx, id, NULL);
    int r = i < 0 ? -1 : mx->fav[i].on ? 1 : 0;
    cc_mutex_unlock(&mx->mu);
    return r;
}

static void run_fav(cc_mx *mx, cc_req req, const char *room, const char *arg, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(mx, sess, NULL, 0)) {
        cancelled(mx, req);
        return;
    }
    const char *id = NULL;
    cj_doc *ad = arg_doc(arg, &id);
    const cj_val *ov = cj_obj_get(cj_doc_get_root(ad), "on");
    if (!id || !id_ok(room) || !cj_is_bool(ov)) {
        cj_doc_free(ad);
        mx->h.fail_local(mx->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "参数无效");
        return;
    }
    bool on = cj_get_bool(ov);
    char path[CC_DB_ID_MAX * 2 + 40];
    snprintf(path, sizeof path, "/rooms/%s/messages/%s/favorite", room, id);
    cc_api_req q;
    memset(&q, 0, sizeof q);
    q.method = on ? "POST" : "DELETE";
    q.path = path;
    q.cancel = cancel;
    cc_api_result r;
    memset(&r, 0, sizeof r);
    int rc = mx->h.call(mx->h.ctx, &q, &r);
    /* 取消一条没收藏的：服务端 404/40401，目标状态已达成 */
    bool already = rc != 0 && !on && r.status == 404 && r.has_code && r.code == 40401;
    if (already) rc = 0;
    if (!call_ok(mx, req, sess, rc, &r, NULL, 0)) {
        cj_doc_free(ad);
        return;
    }
    cc_api_result_free(&r);
    cc_mutex_lock(&mx->mu);
    adopt_locked(mx, sess);
    fav_set_locked(mx, id, on);
    cc_mutex_unlock(&mx->mu);
    mx->h.emit(mx->h.ctx, CC_EV_FAVORITES, 0, 0, NULL, NULL);
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room);
    cj_w_key(&w, "message_id");
    cj_w_str(&w, id);
    cj_w_key(&w, "favorited");
    cj_w_bool(&w, on);
    cj_w_key(&w, "unchanged");
    cj_w_bool(&w, already);
    cj_w_obj_end(&w);
    char *out = cj_w_finish(&w, NULL);
    cj_doc_free(ad);
    if (out) mx->h.emit(mx->h.ctx, CC_EV_DONE, req, 0, NULL, out);
    else nomem(mx, req);
}

static void run_favs(cc_mx *mx, cc_req req, const char *arg, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess_ok(mx, sess, NULL, 0)) {
        cancelled(mx, req);
        return;
    }
    cj_doc *ad = arg ? cj_read(arg, strlen(arg), NULL) : NULL;
    const cj_val *av = cj_doc_get_root(ad);
    int64_t limit = cj_get_sint(cj_obj_get(av, "limit")), offset = cj_get_sint(cj_obj_get(av, "offset"));
    cj_doc_free(ad);
    if (limit <= 0) limit = 50;
    if (limit > 100) limit = 100;
    if (offset < 0) offset = 0;
    char ls[24], os[24];
    snprintf(ls, sizeof ls, "%lld", (long long)limit);
    snprintf(os, sizeof os, "%lld", (long long)offset);
    cc_api_kv qv[2] = { { "limit", ls }, { "offset", os } };
    cc_api_req q;
    memset(&q, 0, sizeof q);
    q.path = "/messages/favorites";
    q.query = qv;
    q.nquery = 2;
    q.cancel = cancel;
    cc_api_result r;
    memset(&r, 0, sizeof r);
    int rc = mx->h.call(mx->h.ctx, &q, &r);
    if (!call_ok(mx, req, sess, rc, &r, NULL, 0)) return;
    const cj_val *items = cj_obj_get(r.payload, "items");
    const cj_val *tv = cj_obj_get(r.payload, "total");
    if (!cj_is_arr(items)) {
        cc_api_result_free(&r);
        mx->h.fail_local(mx->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "收藏列表格式不对");
        return;
    }
    int64_t total = cj_is_num(tv) ? cj_get_sint(tv) : -1;
    size_t n = cj_arr_size(items), kept = 0;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "items");
    cj_w_arr_begin(&w);
    cc_mutex_lock(&mx->mu);
    adopt_locked(mx, sess);
    for (size_t i = 0; i < n; i++) {
        const cj_val *it = cj_arr_get(items, i);
        const char *mid = jstr(it, "messageId"), *rid = jstr(it, "roomId");
        if (!id_ok(mid) || !id_ok(rid)) continue;
        fav_set_locked(mx, mid, true);
        const char *mca = jstr(it, "messageCreatedAt"), *fa = jstr(it, "favoritedAt");
        cj_w_obj_begin(&w);
        cj_w_key(&w, "message_id");
        cj_w_str(&w, mid);
        cj_w_key(&w, "room_id");
        cj_w_str(&w, rid);
        cj_w_key(&w, "sender_id");
        cj_w_str(&w, jstr(it, "senderId"));
        cj_w_key(&w, "content");
        cj_w_str(&w, jstr(it, "content") ? jstr(it, "content") : "");
        cj_w_key(&w, "message_type");
        cj_w_str(&w, jstr(it, "messageType") ? jstr(it, "messageType") : "text");
        cj_w_key(&w, "message_created_at");
        cj_w_str(&w, mca);
        cj_w_key(&w, "message_created_at_ms");
        cj_w_int(&w, mca ? cc_db_time_us(mca) / 1000 : 0);
        cj_w_key(&w, "favorited_at");
        cj_w_str(&w, fa);
        cj_w_key(&w, "favorited_at_ms");
        cj_w_int(&w, fa ? cc_db_time_us(fa) / 1000 : 0);
        cj_w_obj_end(&w);
        kept++;
    }
    cc_mutex_unlock(&mx->mu);
    cj_w_arr_end(&w);
    cj_w_key(&w, "total");
    cj_w_int(&w, total);
    cj_w_key(&w, "limit");
    cj_w_int(&w, limit);
    cj_w_key(&w, "offset");
    cj_w_int(&w, offset);
    cj_w_key(&w, "next_offset");
    cj_w_int(&w, offset + (int64_t)n);
    cj_w_key(&w, "has_more");
    /* 一条都没回时不再有下一页（否则 next_offset 原地不动，界面自动翻页会打转；T031 复核 2） */
    cj_w_bool(&w, n > 0 && (total >= 0 ? offset + (int64_t)n < total : (int64_t)n == limit));
    cj_w_obj_end(&w);
    char *out = cj_w_finish(&w, NULL);
    cc_api_result_free(&r);
    (void)kept;
    if (n) mx->h.emit(mx->h.ctx, CC_EV_FAVORITES, 0, 0, NULL, NULL);
    if (out) mx->h.emit(mx->h.ctx, CC_EV_DONE, req, 0, NULL, out);
    else nomem(mx, req);
}

/* ---------------------------------------------------------------- 实时事件 */

bool cc_mx_wants(int kind) { return kind == CC_WSE_REACTION_UPDATE || kind == CC_WSE_PIN_UPDATE; }

static void ws_reaction(cc_mx *mx, const cj_val *v, uint64_t sess, const char *uid) {
    const char *room = jstr(v, "room_id"), *id = jstr(v, "message_id"), *key = jstr(v, "reaction_key");
    const char *user = jstr(v, "user_id"), *act = jstr(v, "action");
    if (!id_ok(room) || !id_ok(id) || !cc_mx_reaction_key_ok(key) || !user || !*user || !act) return;
    bool add = !strcmp(act, "add");
    if (!add && strcmp(act, "remove") != 0) return;
    bool mine = uid && !strcmp(user, uid);
    cc_mutex_lock(&mx->mu);
    adopt_locked(mx, sess);
    bool hit = rx_apply_locked(mx, room, id, key, user, add, mine);
    cc_mutex_unlock(&mx->mu);
    if (hit) {
        cc_tl_hook_republish(cur_tl(mx), room);
        emit_rx(mx, room, id);
        return;
    }
    /* 没缓存：消息在打开的窗口里才取一次（同一条合并） */
    char *json = cc_tl_hook_get(cur_tl(mx), room, id);
    if (!json) return;
    free(json);
    size_t rl = strlen(room), il = strlen(id);
    char *key2 = malloc(rl + il + 2);
    if (!key2) return;
    memcpy(key2, room, rl);
    key2[rl] = '\n';
    memcpy(key2 + rl + 1, id, il + 1);
    bool queue = true;
    cc_mutex_lock(&mx->mu);
    for (size_t i = 0; i < mx->nfetch && queue; i++) queue = strcmp(mx->fetch[i], key2) != 0;
    if (queue && mx->nfetch < CC_MX_FETCH_MAX) mx->fetch[mx->nfetch++] = key2;
    else {
        queue = false;
        free(key2);
    }
    cc_mutex_unlock(&mx->mu);
    if (!queue) return;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "id");
    cj_w_str(&w, id);
    cj_w_obj_end(&w);
    char *arg = cj_w_finish(&w, NULL);
    if (!arg || !mx->h.enqueue(mx->h.ctx, CC_MX_CMD_REACTIONS, room, arg, 0, sess)) fetch_done(mx, room, id);
    free(arg);
}

static void ws_pin(cc_mx *mx, const cj_val *v, uint64_t sess) {
    const char *room = jstr(v, "room_id"), *id = jstr(v, "message_id");
    const cj_val *ip = cj_obj_get(v, "is_pinned");
    if (!id_ok(room) || !id_ok(id) || !cj_is_bool(ip)) return;
    bool pinned = cj_get_bool(ip);
    apply_pin(mx, room, id, pinned, jstr(v, "pinned_at"), jstr(v, "pinned_by"));
    cc_mutex_lock(&mx->mu);
    adopt_locked(mx, sess);
    bool cached = pin_find(mx, room) >= 0;
    cc_mutex_unlock(&mx->mu);
    emit_pins(mx, room, id, pinned);
    /* 已缓存的置顶列表按服务端重拉（同 iOS / Android notifyPinnedMessagesChanged） */
    if (cached) mx->h.enqueue(mx->h.ctx, CC_MX_CMD_PINS, room, NULL, 0, sess);
}

static void run_ws(cc_mx *mx, int kind, const char *text, uint64_t sess) {
    char uid[CC_DB_ID_MAX + 1] = "";
    if (!text || !sess_ok(mx, sess, uid, sizeof uid)) return;
    cj_doc *d = cj_read(text, strlen(text), NULL);
    const cj_val *v = cj_doc_get_root(d);
    if (cj_is_obj(v)) {
        if (kind == CC_WSE_REACTION_UPDATE) ws_reaction(mx, v, sess, uid);
        else if (kind == CC_WSE_PIN_UPDATE) ws_pin(mx, v, sess);
    }
    cj_doc_free(d);
}

/* ---------------------------------------------------------------- 入口 */

cc_mx *cc_mx_new(const cc_mx_host *h) {
    if (!h || !h->call || !h->session || !h->emit || !h->emit_fail || !h->fail_local || !h->enqueue) return NULL;
    cc_mx *mx = calloc(1, sizeof *mx);
    if (!mx) return NULL;
    mx->h = *h;
    cc_mutex_init(&mx->mu);
    return mx;
}

void cc_mx_free(cc_mx *mx) {
    if (!mx) return;
    clear_locked(mx);
    free(mx->rx);
    free(mx->fav);
    cc_mutex_destroy(&mx->mu);
    free(mx);
}

void cc_mx_reset(cc_mx *mx) {
    if (!mx) return;
    cc_mutex_lock(&mx->mu);
    clear_locked(mx);
    mx->sess = 0;
    cc_mutex_unlock(&mx->mu);
}

void cc_mx_run(cc_mx *mx, int kind, cc_req req, const char *a, const char *c, int code, uint64_t sess,
               cc_net_cancel *cancel) {
    switch (kind) {
    case CC_MX_CMD_REACT: run_react(mx, req, a, c, sess, cancel); break;
    case CC_MX_CMD_REACTIONS: run_reactions(mx, req, a, c, sess, cancel); break;
    case CC_MX_CMD_PIN: run_pin(mx, req, a, c, sess, cancel); break;
    case CC_MX_CMD_PINS: run_pins(mx, req, a, sess, cancel); break;
    case CC_MX_CMD_FAV: run_fav(mx, req, a, c, sess, cancel); break;
    case CC_MX_CMD_FAVS: run_favs(mx, req, c, sess, cancel); break;
    case CC_MX_CMD_WS: run_ws(mx, code, a, sess); break;
    default:
        if (req) mx->h.fail_local(mx->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "未知命令");
        break;
    }
}

size_t cc_mx_test_rx_count(cc_mx *mx) {
    cc_mutex_lock(&mx->mu);
    size_t n = mx->nrx;
    cc_mutex_unlock(&mx->mu);
    return n;
}

size_t cc_mx_test_fetch_pending(cc_mx *mx) {
    cc_mutex_lock(&mx->mu);
    size_t n = mx->nfetch;
    cc_mutex_unlock(&mx->mu);
    return n;
}
