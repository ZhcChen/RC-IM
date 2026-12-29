/* 会话列表同步（022 T080）：见 chat_sync.h。 */
#include "chat_sync.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "db.h"
#include "json.h"
#include "log.h"
#include "chatly_mention.h"
#include "thread.h"

#define TAG "chats"
#define FOLDERS_DEFAULT_MAX 20

/* ---------------------------------------------------------------- 结构 */

typedef struct {
    char *room_id;
    char *json;     /* 服务端基线（按事件与操作结果修补过） */
    bool archived;  /* 在已归档列表里 */
    int64_t spos;   /* 服务端顺序（排序的最后一级）；事件里新插入的为 -1 */
    /* 由 json 算出（row_set_json） */
    bool pinned;
    int64_t lm_us;  /* last_message.created_at 微秒（最近活动；没有为 0） */
    char *lm_id;
    char *lm_sender; /* last_message.sender_id（会话列表行“本人末条”的勾） */
    int32_t unread;
    bool marked;
} row;

typedef struct {
    char *id;
    char *json;
    int64_t position, created_us, updated_us;
} folder;

typedef struct op {
    struct op *next;
    uint64_t seq;
    int kind;
    char *id;
    int value;
    char *arg;
} op;

struct cc_cs {
    cc_cs_host h;
    cc_mutex mu; /* 保护以下模型字段 */
    cc_cond cv;
    bool loaded;
    /* 本次登录收到 user_settings_update 说本人关了已读回执：本人末条一律单勾（服务端此时不再投递 message_read、
     * 历史回 sent，但关闭前收到的水位与已读状态还在本地；T031 复核 4） */
    bool receipts_off;
    uint64_t sess;
    char uid[64];
    row *rows;
    size_t n, cap;
    folder *folders;
    size_t nf;
    char *since;
    int max_folders;
    bool folders_supported;
    bool archived_supported;
    char *settings;
    op *ops, *ops_tail;
    uint64_t next_seq;
    int source;
    uint32_t flags; /* CC_VIEW_LOADING / CC_VIEW_STALE */
    int32_t error;
    int64_t validated_at;
    /* 合并排队的同步（同一会话只排一条命令，执行时取走累计的内容位） */
    bool q_pending;
    uint64_t q_sess;
    uint32_t q_bits;
    /* 发布线程 */
    cc_mutex pub_mu; /* 串行化装配 + 发布（拿 pub_mu 后才拿 mu） */
    cc_thread th;
    bool started, stop;
    uint64_t dirty_seq, done_seq, publishes;
};

/* ---------------------------------------------------------------- 小工具 */

static char *dupn(const char *s, size_t n) {
    char *p = malloc(n + 1);
    if (!p) return NULL;
    if (n) memcpy(p, s, n);
    p[n] = 0;
    return p;
}
static char *dups(const char *s) { return s ? dupn(s, strlen(s)) : NULL; }

static const char *jstr(const cj_val *o, const char *k) {
    cj_val *v = cj_is_obj(o) ? cj_obj_get(o, k) : NULL;
    return cj_is_str(v) ? cj_get_str(v) : NULL;
}

static bool jbool(const cj_val *o, const char *k, bool def) {
    cj_val *v = cj_is_obj(o) ? cj_obj_get(o, k) : NULL;
    return cj_is_bool(v) ? cj_get_bool(v) : def;
}

static int64_t jint(const cj_val *o, const char *k, int64_t def) {
    cj_val *v = cj_is_obj(o) ? cj_obj_get(o, k) : NULL;
    return cj_is_int(v) ? cj_get_sint(v) : def;
}

static int64_t wall_ms(void) { return (int64_t)time(NULL) * 1000; }

/* 顶层合并：base 的键按原序输出（patch 里有的取 patch 的值，patch 值为 JSON null 时也写 null），再追加 patch 独有的键。
 * base 不是对象时返回 NULL。 */
static char *jmerge(const char *base, const char *patch) {
    cj_doc *bd = cj_read(base, strlen(base), NULL);
    cj_doc *pd = cj_read(patch, strlen(patch), NULL);
    cj_val *b = cj_doc_get_root(bd), *p = cj_doc_get_root(pd);
    char *out = NULL;
    if (cj_is_obj(b) && cj_is_obj(p)) {
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        for (size_t i = 0; i < cj_obj_size(b); i++) {
            const char *k = cj_get_str(cj_obj_key_at(b, i));
            cj_val *pv = cj_obj_get(p, k);
            cj_w_key(&w, k);
            cj_w_val(&w, pv ? pv : cj_obj_val_at(b, i));
        }
        for (size_t i = 0; i < cj_obj_size(p); i++) {
            const char *k = cj_get_str(cj_obj_key_at(p, i));
            if (cj_obj_get(b, k)) continue;
            cj_w_key(&w, k);
            cj_w_val(&w, cj_obj_val_at(p, i));
        }
        cj_w_obj_end(&w);
        out = cj_w_finish(&w, NULL);
    }
    cj_doc_free(bd);
    cj_doc_free(pd);
    return out;
}

/* 从会话 JSON 去掉一个顶层键（last_message 等） */
static char *jdrop(const char *base, const char *key) {
    cj_doc *bd = cj_read(base, strlen(base), NULL);
    cj_val *b = cj_doc_get_root(bd);
    char *out = NULL;
    if (cj_is_obj(b)) {
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        for (size_t i = 0; i < cj_obj_size(b); i++) {
            const char *k = cj_get_str(cj_obj_key_at(b, i));
            if (strcmp(k, key) == 0) continue;
            cj_w_key(&w, k);
            cj_w_val(&w, cj_obj_val_at(b, i));
        }
        cj_w_obj_end(&w);
        out = cj_w_finish(&w, NULL);
    }
    cj_doc_free(bd);
    return out;
}

/* 消息排序键 (us, id) 比较 */
static int key_cmp(int64_t a_us, const char *a_id, int64_t b_us, const char *b_id) {
    if (a_us != b_us) return a_us < b_us ? -1 : 1;
    return strcmp(a_id ? a_id : "", b_id ? b_id : "");
}

/* ---------------------------------------------------------------- 行 */

static void row_clear(row *r) {
    free(r->room_id);
    free(r->json);
    free(r->lm_id);
    free(r->lm_sender);
    memset(r, 0, sizeof *r);
}

/* 换 json（接管所有权）并重算排序与去重用的字段。json 不是对象时返回 false 且不改动。 */
static bool row_set_json(row *r, char *json) {
    cj_doc *d = json ? cj_read(json, strlen(json), NULL) : NULL;
    cj_val *v = cj_doc_get_root(d);
    if (!cj_is_obj(v)) {
        cj_doc_free(d);
        free(json);
        return false;
    }
    cj_val *lm = cj_obj_get(v, "last_message");
    const char *lid = jstr(lm, "id"), *lsd = jstr(lm, "sender_id");
    char *nid = lid ? dups(lid) : NULL, *nsd = lsd ? dups(lsd) : NULL;
    if ((lid && !nid) || (lsd && !nsd)) {
        free(nid);
        free(nsd);
        cj_doc_free(d);
        free(json);
        return false;
    }
    r->pinned = jbool(v, "is_pinned", false);
    const char *ca = jstr(lm, "created_at");
    if (!ca) ca = jstr(v, "last_activity_at");
    r->lm_us = ca ? cc_db_time_us(ca) : 0;
    free(r->lm_id);
    r->lm_id = nid;
    free(r->lm_sender);
    r->lm_sender = nsd;
    int64_t u = jint(v, "unread_count", 0);
    r->unread = u < 0 ? 0 : u > INT32_MAX ? INT32_MAX : (int32_t)u;
    r->marked = jbool(v, "marked_unread", false);
    cj_doc_free(d);
    free(r->json);
    r->json = json;
    return true;
}

/* 持 mu */
static row *row_find(cc_cs *cs, const char *room) {
    for (size_t i = 0; room && i < cs->n; i++)
        if (strcmp(cs->rows[i].room_id, room) == 0) return &cs->rows[i];
    return NULL;
}

/* 持 mu：追加一行（json 所有权转交；失败时释放）。返回新行或 NULL */
static row *row_add(cc_cs *cs, const char *room, char *json, bool archived, int64_t spos) {
    if (cs->n == cs->cap) {
        size_t nc = cs->cap ? cs->cap * 2 : 64;
        row *nv = realloc(cs->rows, nc * sizeof *nv);
        if (!nv) {
            free(json);
            return NULL;
        }
        cs->rows = nv;
        cs->cap = nc;
    }
    row *r = &cs->rows[cs->n];
    memset(r, 0, sizeof *r);
    r->room_id = dups(room);
    if (!r->room_id || !row_set_json(r, json)) {
        free(r->room_id);
        if (!r->room_id) free(json);
        memset(r, 0, sizeof *r);
        return NULL;
    }
    r->archived = archived;
    r->spos = spos;
    cs->n++;
    return r;
}

/* 持 mu */
static void row_remove(cc_cs *cs, row *r) {
    size_t i = (size_t)(r - cs->rows);
    row_clear(r);
    memmove(&cs->rows[i], &cs->rows[i + 1], (cs->n - i - 1) * sizeof *r);
    cs->n--;
}

/* 024：行上的 @ 计数与最早一条未读 @ 的消息 ID（没有为 0 / 空串） */
static int64_t row_mention(const row *r, char *first, size_t cap) {
    cj_doc *d = cj_read(r->json, strlen(r->json), NULL);
    cj_val *v = cj_doc_get_root(d);
    int64_t n = jint(v, "unread_mention_count", 0);
    const char *f = jstr(v, "first_unread_mention_message_id");
    if (first && cap) snprintf(first, cap, "%s", f ? f : "");
    cj_doc_free(d);
    return n < 0 ? 0 : n;
}

/* 持 mu：用补丁合并（失败只记日志）。@ 是未读的子集：合并后没有未读时 @ 计数与落点一并清掉（所有清零未读的路径共用） */
static bool row_patch(row *r, const char *patch) {
    char *nj = jmerge(r->json, patch);
    if (!nj || !row_set_json(r, nj)) {
        cc_log(CC_LOG_WARN, TAG, "patch failed room");
        return false;
    }
    if (r->unread == 0) {
        char first[CC_DB_ID_MAX + 1];
        if (row_mention(r, first, sizeof first) > 0 || first[0]) {
            char *cj = jmerge(r->json, "{\"unread_mention_count\":0,\"first_unread_mention_message_id\":null}");
            if (cj) row_set_json(r, cj);
        }
    }
    return true;
}

/* ---------------------------------------------------------------- 分组 */

static void folder_clear(folder *f) {
    free(f->id);
    free(f->json);
    memset(f, 0, sizeof *f);
}

static void folders_free(folder *v, size_t n) {
    for (size_t i = 0; v && i < n; i++) folder_clear(&v[i]);
    free(v);
}

/* 从分组对象取字段；不是对象或没有 id 返回 false */
static bool folder_from(const cj_val *v, folder *out) {
    memset(out, 0, sizeof *out);
    const char *id = jstr(v, "id");
    if (!id) return false;
    out->id = dups(id);
    out->json = cj_val_write(v, NULL);
    if (!out->id || !out->json) {
        folder_clear(out);
        return false;
    }
    out->position = jint(v, "position", 0);
    const char *ca = jstr(v, "created_at"), *ua = jstr(v, "updated_at");
    out->created_us = ca ? cc_db_time_us(ca) : 0;
    out->updated_us = ua ? cc_db_time_us(ua) : 0;
    return true;
}

static int folder_cmp(const void *a, const void *b) {
    const folder *x = (const folder *)a, *y = (const folder *)b;
    if (x->position != y->position) return x->position < y->position ? -1 : 1;
    if (x->created_us != y->created_us) return x->created_us < y->created_us ? -1 : 1;
    return strcmp(x->id, y->id);
}

/* 持 mu：按 id 合并一个分组（同 Flutter mergeChatFolders）：更旧的变化忽略，deleted_at 非空删除。返回是否有变化 */
static bool folder_merge(cc_cs *cs, const cj_val *v) {
    const char *id = jstr(v, "id");
    if (!id) return false;
    size_t i = 0;
    while (i < cs->nf && strcmp(cs->folders[i].id, id) != 0) i++;
    const char *ua = jstr(v, "updated_at");
    int64_t up = ua ? cc_db_time_us(ua) : 0;
    if (i < cs->nf && up && cs->folders[i].updated_us > up) return false; /* 迟到的旧变化 */
    cj_val *del = cj_obj_get(v, "deleted_at");
    if (del && !cj_is_null(del)) {
        if (i == cs->nf) return false;
        folder_clear(&cs->folders[i]);
        memmove(&cs->folders[i], &cs->folders[i + 1], (cs->nf - i - 1) * sizeof *cs->folders);
        cs->nf--;
        return true;
    }
    folder f;
    if (!folder_from(v, &f)) return false;
    if (i < cs->nf) {
        folder_clear(&cs->folders[i]);
        cs->folders[i] = f;
        return true;
    }
    folder *nv = realloc(cs->folders, (cs->nf + 1) * sizeof *nv);
    if (!nv) {
        folder_clear(&f);
        return false;
    }
    cs->folders = nv;
    cs->folders[cs->nf++] = f;
    return true;
}

/* 持 mu：整体替换（不含已删除的） */
static void folders_replace(cc_cs *cs, const cj_val *arr) {
    folders_free(cs->folders, cs->nf);
    cs->folders = NULL;
    cs->nf = 0;
    for (size_t i = 0; cj_is_arr(arr) && i < cj_arr_size(arr); i++) folder_merge(cs, cj_arr_get(arr, i));
}

/* ---------------------------------------------------------------- 覆盖层 */

static void op_free(op *o) {
    if (!o) return;
    free(o->id);
    free(o->arg);
    free(o);
}

/* 持 mu：按序号找 */
static op *op_find(cc_cs *cs, uint64_t seq) {
    for (op *o = cs->ops; o; o = o->next)
        if (o->seq == seq) return o;
    return NULL;
}

/* 持 mu：摘下并释放 */
static void op_drop(cc_cs *cs, uint64_t seq) {
    op *prev = NULL;
    for (op *o = cs->ops; o; prev = o, o = o->next) {
        if (o->seq != seq) continue;
        if (prev) prev->next = o->next;
        else cs->ops = o->next;
        if (cs->ops_tail == o) cs->ops_tail = prev;
        op_free(o);
        return;
    }
}

static bool per_room_kind(int k) {
    return k == CC_CS_OP_PIN || k == CC_CS_OP_NOTIFY || k == CC_CS_OP_ARCHIVE || k == CC_CS_OP_UNREAD || k == CC_CS_OP_READ;
}

/* 持 mu：同一会话同一属性有更新的操作在排队 */
static bool op_superseded(cc_cs *cs, const op *x) {
    if (!per_room_kind(x->kind)) return false;
    for (op *o = cs->ops; o; o = o->next)
        if (o->seq > x->seq && o->kind == x->kind && o->id && x->id && strcmp(o->id, x->id) == 0) return true;
    return false;
}

static void ops_free_all(cc_cs *cs) {
    for (op *o = cs->ops; o;) {
        op *n = o->next;
        op_free(o);
        o = n;
    }
    cs->ops = cs->ops_tail = NULL;
}

/* ---------------------------------------------------------------- 发布 */

typedef struct {
    char *json;
    bool archived, pinned;
    int64_t lm_us, spos;
    const char *room; /* 指向 json 之外的副本（room_ids） */
    char *room_copy;
    char *lm_id, *lm_sender; /* 副本，可为 NULL */
} eff_row;

static int eff_cmp(const void *a, const void *b) {
    const eff_row *x = (const eff_row *)a, *y = (const eff_row *)b;
    if (x->archived != y->archived) return x->archived ? 1 : -1;
    if (x->pinned != y->pinned) return x->pinned ? -1 : 1;
    if (x->lm_us != y->lm_us) return x->lm_us > y->lm_us ? -1 : 1;
    if (x->spos != y->spos) return x->spos < y->spos ? -1 : 1;
    return strcmp(x->room, y->room);
}

/* 持 mu：一行叠加覆盖层后的 JSON（malloc）与排序字段 */
static bool eff_of(cc_cs *cs, const row *r, eff_row *e) {
    memset(e, 0, sizeof *e);
    e->archived = r->archived;
    e->pinned = r->pinned;
    e->lm_us = r->lm_us;
    e->spos = r->spos;
    int pin = -1, notify = -1, unread = -1;
    bool zero_unread = false;
    for (op *o = cs->ops; o; o = o->next) {
        if (o->kind == CC_CS_OP_READ_ALL) {
            zero_unread = true;
            unread = 0;
            continue;
        }
        if (!o->id || strcmp(o->id, r->room_id) != 0) continue;
        switch (o->kind) {
        case CC_CS_OP_PIN: pin = o->value; break;
        case CC_CS_OP_NOTIFY: notify = o->value; break;
        case CC_CS_OP_ARCHIVE: e->archived = o->value != 0; break;
        case CC_CS_OP_UNREAD: unread = o->value; break;
        case CC_CS_OP_READ: /* T083 标为已读：未读清零、取消标记 */
            zero_unread = true;
            unread = 0;
            break;
        default: break;
        }
    }
    e->room_copy = dups(r->room_id);
    if (!e->room_copy) return false;
    e->room = e->room_copy;
    e->lm_id = r->lm_id ? dups(r->lm_id) : NULL;
    e->lm_sender = r->lm_sender ? dups(r->lm_sender) : NULL;
    if ((r->lm_id && !e->lm_id) || (r->lm_sender && !e->lm_sender)) return false;
    if (pin < 0 && notify < 0 && unread < 0 && !zero_unread) {
        e->json = dups(r->json);
        return e->json != NULL;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    if (pin >= 0) {
        cj_w_key(&w, "is_pinned");
        cj_w_bool(&w, pin != 0);
        e->pinned = pin != 0;
    }
    if (notify >= 0) {
        cj_w_key(&w, "notification_settings");
        cj_w_int(&w, notify);
        cj_w_key(&w, "is_muted");
        cj_w_bool(&w, notify == CC_NOTIFY_MUTED);
    }
    if (zero_unread) {
        cj_w_key(&w, "unread_count");
        cj_w_int(&w, 0);
    }
    if (unread >= 0) {
        cj_w_key(&w, "marked_unread");
        cj_w_bool(&w, unread != 0);
    }
    cj_w_obj_end(&w);
    char *patch = cj_w_finish(&w, NULL);
    e->json = patch ? jmerge(r->json, patch) : NULL;
    free(patch);
    return e->json != NULL;
}

/* 持 mu：叠加覆盖层后的分组 JSON：{"supported":bool,"max_folders":n,"folders":[…]}（按 position、created_at、id） */
static char *folders_eff(cc_cs *cs) {
    size_t n = cs->nf;
    folder *v = n ? calloc(n, sizeof *v) : NULL;
    if (n && !v) return NULL;
    size_t k = 0;
    bool ok = true;
    for (size_t i = 0; i < n; i++) {
        v[k].id = dups(cs->folders[i].id);
        v[k].json = dups(cs->folders[i].json);
        v[k].position = cs->folders[i].position;
        v[k].created_us = cs->folders[i].created_us;
        v[k].updated_us = cs->folders[i].updated_us;
        if (!v[k].id || !v[k].json) ok = false;
        k++;
    }
    for (op *o = cs->ops; ok && o; o = o->next) {
        if (o->kind == CC_CS_OP_FOLDER_UPDATE && o->id && o->arg) {
            for (size_t i = 0; i < k; i++) {
                if (strcmp(v[i].id, o->id) != 0) continue;
                char *nj = jmerge(v[i].json, o->arg);
                if (!nj) break;
                free(v[i].json);
                v[i].json = nj;
                cj_doc *d = cj_read(o->arg, strlen(o->arg), NULL);
                cj_val *pos = cj_obj_get(cj_doc_get_root(d), "position");
                if (cj_is_int(pos)) v[i].position = cj_get_sint(pos);
                cj_doc_free(d);
            }
        } else if (o->kind == CC_CS_OP_FOLDER_DELETE && o->id) {
            for (size_t i = 0; i < k; i++) {
                if (strcmp(v[i].id, o->id) != 0) continue;
                folder_clear(&v[i]);
                memmove(&v[i], &v[i + 1], (k - i - 1) * sizeof *v);
                k--;
                break;
            }
        } else if (o->kind == CC_CS_OP_FOLDER_ORDER && o->arg) {
            cj_doc *d = cj_read(o->arg, strlen(o->arg), NULL);
            cj_val *ids = cj_obj_get(cj_doc_get_root(d), "folder_ids");
            for (size_t j = 0; cj_is_arr(ids) && j < cj_arr_size(ids); j++) {
                const char *id = cj_get_str(cj_arr_get(ids, j));
                for (size_t i = 0; id && i < k; i++)
                    if (strcmp(v[i].id, id) == 0) {
                        v[i].position = (int64_t)j;
                        v[i].created_us = 0;
                    }
            }
            cj_doc_free(d);
        }
    }
    char *out = NULL;
    if (ok) {
        if (k > 1) qsort(v, k, sizeof *v, folder_cmp);
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "supported");
        cj_w_bool(&w, cs->folders_supported);
        cj_w_key(&w, "max_folders");
        cj_w_int(&w, cs->max_folders);
        cj_w_key(&w, "folders");
        cj_w_arr_begin(&w);
        for (size_t i = 0; i < k; i++) cj_w_raw(&w, v[i].json, strlen(v[i].json));
        cj_w_arr_end(&w);
        cj_w_obj_end(&w);
        out = cj_w_finish(&w, NULL);
    }
    folders_free(v, k);
    return out;
}

/* 装配并发布一次（发布线程与后台线程共用，pub_mu 串行化）。返回新代号；没有模型、作废或失败返回 0 */
static uint64_t publish_now(cc_cs *cs, size_t *count) {
    if (count) *count = 0;
    cc_snap_hub *hub = cs->h.hub(cs->h.ctx);
    if (!hub) return 0;
    cc_mutex_lock(&cs->pub_mu);
    uint64_t base = cc_snap_hub_gen(hub); /* 先取 base 再读模型：之后被撤下（退出）则本次作废 */
    cc_mutex_lock(&cs->mu);
    if (!cs->loaded) {
        cc_mutex_unlock(&cs->mu);
        cc_mutex_unlock(&cs->pub_mu);
        return 0;
    }
    size_t n = cs->n;
    eff_row *e = n ? calloc(n, sizeof *e) : NULL;
    bool ok = !n || e;
    for (size_t i = 0; ok && i < n; i++) ok = eff_of(cs, &cs->rows[i], &e[i]);
    char *folders = ok ? folders_eff(cs) : NULL;
    cc_snap_chats_meta meta = { cs->source, cs->flags, cs->error, cs->validated_at, folders };
    bool receipts_off = cs->receipts_off;
    cc_mutex_unlock(&cs->mu);
    uint64_t g = 0;
    cc_snap_chat_in *in = n ? calloc(n, sizeof *in) : NULL;
    char **drafts = n ? calloc(n, sizeof *drafts) : NULL;
    char **pend = n ? calloc(n, sizeof *pend) : NULL;
    char uid[CC_DB_ID_MAX + 1] = "";
    if (cs->h.session) cs->h.session(cs->h.ctx, uid, sizeof uid);
    if (ok && folders && (!n || (in && drafts && pend))) {
        if (n > 1) qsort(e, n, sizeof *e, eff_cmp);
        for (size_t i = 0; i < n; i++) {
            in[i].json = e[i].json;
            in[i].pos = (int64_t)i;
            in[i].flags = (e[i].archived ? CC_CHAT_ROW_ARCHIVED : 0) |
                          (cs->h.typing && !e[i].archived && cs->h.typing(cs->h.ctx, e[i].room) ? CC_CHAT_ROW_TYPING : 0);
            drafts[i] = cs->h.draft_get ? cs->h.draft_get(cs->h.ctx, e[i].room) : NULL;
            in[i].draft = drafts[i];
            int ld = cs->h.last_delivery ? cs->h.last_delivery(cs->h.ctx, e[i].room, e[i].lm_us, &pend[i]) : -1;
            in[i].last_delivery = ld < 0 ? CC_DELIVERY_SENT : ld;
            in[i].pending_json = ld < 0 ? NULL : pend[i];
            /* 本人末条的勾：有待发行时按待发行（last_delivery），不给勾 */
            bool mine = uid[0] && e[i].lm_id && e[i].lm_sender && strcmp(e[i].lm_sender, uid) == 0;
            in[i].last_receipt = ld >= 0 || !mine ? CC_RECEIPT_NONE
                                 : !receipts_off && cs->h.peer_read &&
                                         cs->h.peer_read(cs->h.ctx, e[i].room, e[i].lm_id, e[i].lm_us)
                                     ? CC_RECEIPT_READ
                                     : CC_RECEIPT_SENT;
        }
        cc_chat_list_view *v = NULL;
        if (cc_snap_chats_build(in, n, &meta, &v) == 0) {
            if (count) *count = v->count;
            g = cc_snap_chats_publish(hub, v, base);
        }
    } else {
        cc_log(CC_LOG_ERROR, TAG, "publish: out of memory");
    }
    for (size_t i = 0; e && i < n; i++) {
        free(e[i].json);
        free(e[i].room_copy);
        free(e[i].lm_id);
        free(e[i].lm_sender);
        if (drafts) free(drafts[i]);
        if (pend) free(pend[i]);
    }
    free(e);
    free(in);
    free(drafts);
    free(pend);
    free(folders);
    cc_mutex_lock(&cs->mu);
    cs->publishes++;
    cc_mutex_unlock(&cs->mu);
    cc_mutex_unlock(&cs->pub_mu);
    return g;
}

/* 持 mu：登记一次变化，叫醒发布线程 */
static void dirty_locked(cc_cs *cs) {
    cs->dirty_seq++;
    cc_cond_broadcast(&cs->cv);
}

static void publisher(void *p) {
    cc_cs *cs = (cc_cs *)p;
    cc_mutex_lock(&cs->mu);
    while (!cs->stop) {
        if (cs->done_seq == cs->dirty_seq) {
            cc_cond_wait(&cs->cv, &cs->mu);
            continue;
        }
        uint64_t target = cs->dirty_seq;
        cc_mutex_unlock(&cs->mu);
        publish_now(cs, NULL);
        cc_mutex_lock(&cs->mu);
        cs->done_seq = target;
        cc_cond_broadcast(&cs->cv);
    }
    cc_mutex_unlock(&cs->mu);
}

/* ---------------------------------------------------------------- 创建与销毁 */

cc_cs *cc_cs_new(const cc_cs_host *host) {
    if (!host) return NULL;
    cc_cs *cs = calloc(1, sizeof *cs);
    if (!cs) return NULL;
    cs->h = *host;
    cs->max_folders = FOLDERS_DEFAULT_MAX;
    cs->folders_supported = true;
    cs->archived_supported = true;
    cc_mutex_init(&cs->mu);
    cc_mutex_init(&cs->pub_mu);
    cc_cond_init(&cs->cv);
    if (cc_thread_start(&cs->th, publisher, cs) != 0) {
        cc_cond_destroy(&cs->cv);
        cc_mutex_destroy(&cs->pub_mu);
        cc_mutex_destroy(&cs->mu);
        free(cs);
        return NULL;
    }
    cs->started = true;
    return cs;
}

static void model_clear_locked(cc_cs *cs) {
    for (size_t i = 0; i < cs->n; i++) row_clear(&cs->rows[i]);
    free(cs->rows);
    cs->rows = NULL;
    cs->n = cs->cap = 0;
    folders_free(cs->folders, cs->nf);
    cs->folders = NULL;
    cs->nf = 0;
    free(cs->since);
    cs->since = NULL;
    free(cs->settings);
    cs->settings = NULL;
    ops_free_all(cs);
    cs->loaded = false;
    cs->receipts_off = false;
    cs->sess = 0;
    cs->uid[0] = 0;
    cs->source = CC_VIEW_SRC_NONE;
    cs->flags = 0;
    cs->error = 0;
    cs->validated_at = 0;
    cs->max_folders = FOLDERS_DEFAULT_MAX;
    cs->folders_supported = true;
    cs->archived_supported = true;
}

void cc_cs_shutdown(cc_cs *cs) {
    if (!cs) return;
    cc_mutex_lock(&cs->mu);
    cs->stop = true;
    cc_cond_broadcast(&cs->cv);
    bool join = cs->started;
    cs->started = false;
    cc_mutex_unlock(&cs->mu);
    if (join) cc_thread_join(&cs->th);
}

void cc_cs_free(cc_cs *cs) {
    if (!cs) return;
    cc_cs_shutdown(cs);
    model_clear_locked(cs);
    cc_cond_destroy(&cs->cv);
    cc_mutex_destroy(&cs->pub_mu);
    cc_mutex_destroy(&cs->mu);
    free(cs);
}

void cc_cs_reset(cc_cs *cs) {
    if (!cs) return;
    cc_mutex_lock(&cs->mu);
    bool had = cs->loaded;
    model_clear_locked(cs);
    cs->q_pending = false;
    cs->q_bits = 0;
    dirty_locked(cs);
    cc_mutex_unlock(&cs->mu);
    if (had && cs->h.set_rooms) cs->h.set_rooms(cs->h.ctx, NULL, 0);
}

/* ---------------------------------------------------------------- 本地数据 */

/* chatlist.dat：{"v":1,"folders":[…],"since":…,"max_folders":n,"folders_supported":bool,"settings":{…}|null} */
static void save_chatlist(cc_cs *cs) {
    struct cc_db *db = cs->h.db(cs->h.ctx);
    if (!db) return;
    cc_mutex_lock(&cs->mu);
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "v");
    cj_w_int(&w, 1);
    cj_w_key(&w, "folders");
    cj_w_arr_begin(&w);
    for (size_t i = 0; i < cs->nf; i++) cj_w_raw(&w, cs->folders[i].json, strlen(cs->folders[i].json));
    cj_w_arr_end(&w);
    cj_w_key(&w, "since");
    cj_w_str(&w, cs->since);
    cj_w_key(&w, "max_folders");
    cj_w_int(&w, cs->max_folders);
    cj_w_key(&w, "folders_supported");
    cj_w_bool(&w, cs->folders_supported);
    cj_w_key(&w, "settings");
    if (cs->settings) cj_w_raw(&w, cs->settings, strlen(cs->settings));
    else cj_w_null(&w);
    cj_w_obj_end(&w);
    cc_mutex_unlock(&cs->mu);
    char *s = cj_w_finish(&w, NULL);
    int rc = s ? cc_db_chatlist_put(db, s) : CC_ERR_NOMEM;
    if (rc) cc_log(CC_LOG_WARN, TAG, "save chatlist rc=%d", rc);
    free(s);
}

/* 后台线程：把一行基线写进会话表（已归档的从会话表删掉：会话表只放未归档） */
static void persist_row(cc_cs *cs, const char *room) {
    struct cc_db *db = cs->h.db(cs->h.ctx);
    if (!db || !room) return;
    cc_mutex_lock(&cs->mu);
    row *r = row_find(cs, room);
    char *json = r && !r->archived ? dups(r->json) : NULL;
    int64_t pos = r ? r->spos : 0;
    cc_mutex_unlock(&cs->mu);
    int rc = json ? cc_db_chat_put(db, room, pos, json) : cc_db_chat_remove(db, room);
    if (rc) cc_log(CC_LOG_WARN, TAG, "persist row rc=%d", rc);
    free(json);
}

/* 后台线程：未归档的全部行按服务端顺序整体写回会话表 */
static void persist_all(cc_cs *cs) {
    struct cc_db *db = cs->h.db(cs->h.ctx);
    if (!db) return;
    cc_mutex_lock(&cs->mu);
    int64_t validated = cs->validated_at; /* 会话表的“上次整表确认”时间：只由整表同步改 */
    size_t n = 0, alloc = cs->n;
    cc_db_chat_in *in = cs->n ? calloc(cs->n, sizeof *in) : NULL;
    char **keep = cs->n ? calloc(cs->n * 2, sizeof *keep) : NULL;
    bool ok = !cs->n || (in && keep);
    eff_row *order = ok && cs->n ? calloc(cs->n, sizeof *order) : NULL;
    if (cs->n && !order) ok = false;
    for (size_t i = 0; ok && i < cs->n; i++) {
        if (cs->rows[i].archived) continue;
        order[n].spos = cs->rows[i].spos;
        order[n].room = cs->rows[i].room_id;
        order[n].json = cs->rows[i].json; /* 借用 */
        n++;
    }
    for (size_t i = 0; ok && i < n; i++) {
        keep[2 * i] = dups(order[i].room);
        keep[2 * i + 1] = dups(order[i].json);
        if (!keep[2 * i] || !keep[2 * i + 1]) ok = false;
    }
    cc_mutex_unlock(&cs->mu);
    if (ok) {
        /* 服务端顺序（spos）写成会话表位置 */
        for (size_t i = 1; i < n; i++) { /* 插入排序：通常已有序 */
            for (size_t j = i; j > 0 && order[j - 1].spos > order[j].spos; j--) {
                eff_row t = order[j];
                order[j] = order[j - 1];
                order[j - 1] = t;
                char *a = keep[2 * j], *b = keep[2 * j + 1];
                keep[2 * j] = keep[2 * j - 2];
                keep[2 * j + 1] = keep[2 * j - 1];
                keep[2 * j - 2] = a;
                keep[2 * j - 1] = b;
            }
        }
        for (size_t i = 0; i < n; i++) {
            in[i].room_id = keep[2 * i];
            in[i].json = keep[2 * i + 1];
        }
        int rc = cc_db_chats_replace(db, in, n, validated, NULL);
        if (rc) cc_log(CC_LOG_WARN, TAG, "persist chats rc=%d", rc);
    } else {
        cc_log(CC_LOG_ERROR, TAG, "persist chats: out of memory");
    }
    for (size_t i = 0; keep && i < 2 * alloc; i++) free(keep[i]);
    free(keep);
    free(order);
    free(in);
}

/* 后台线程：WS 订阅集合 = 全部会话 */
static void push_rooms(cc_cs *cs) {
    if (!cs->h.set_rooms) return;
    cc_mutex_lock(&cs->mu);
    size_t n = cs->n;
    char **ids = n ? calloc(n, sizeof *ids) : NULL;
    size_t k = 0;
    for (size_t i = 0; ids && i < n; i++)
        if ((ids[k] = dups(cs->rows[i].room_id))) k++;
    cc_mutex_unlock(&cs->mu);
    cs->h.set_rooms(cs->h.ctx, (const char *const *)ids, k);
    for (size_t i = 0; i < k; i++) free(ids[i]);
    free(ids);
}

/* 后台线程：模型属于 sess（不是就从本地缓存重新加载并发布：缓存先显） */
static void ensure_loaded(cc_cs *cs, uint64_t sess, const char *uid) {
    cc_mutex_lock(&cs->mu);
    bool ok = cs->loaded && cs->sess == sess;
    cc_mutex_unlock(&cs->mu);
    if (ok) return;
    struct cc_db *db = cs->h.db(cs->h.ctx);
    cc_db_chat *rows = NULL;
    size_t n = 0;
    int64_t validated = 0;
    if (db && cc_db_chats_load(db, &rows, &n, &validated) != 0) {
        rows = NULL;
        n = 0;
    }
    char *blob = NULL;
    if (db && cc_db_chatlist_get(db, &blob) != 0) blob = NULL;
    cc_mutex_lock(&cs->mu);
    model_clear_locked(cs);
    cs->loaded = true;
    cs->sess = sess;
    snprintf(cs->uid, sizeof cs->uid, "%s", uid ? uid : "");
    cs->source = CC_VIEW_SRC_CACHE;
    cs->flags = CC_VIEW_STALE;
    cs->validated_at = validated;
    for (size_t i = 0; i < n; i++) {
        char *j = rows[i].json;
        rows[i].json = NULL;
        if (!row_find(cs, rows[i].room_id)) row_add(cs, rows[i].room_id, j, false, rows[i].pos);
        else free(j);
    }
    cj_doc *d = blob ? cj_read(blob, strlen(blob), NULL) : NULL;
    cj_val *b = cj_doc_get_root(d);
    if (cj_is_obj(b)) {
        folders_replace(cs, cj_obj_get(b, "folders"));
        const char *since = jstr(b, "since");
        cs->since = since ? dups(since) : NULL;
        int64_t mx = jint(b, "max_folders", FOLDERS_DEFAULT_MAX);
        cs->max_folders = mx > 0 && mx < 1000 ? (int)mx : FOLDERS_DEFAULT_MAX;
        cs->folders_supported = jbool(b, "folders_supported", true);
        cj_val *st = cj_obj_get(b, "settings");
        if (cj_is_obj(st)) cs->settings = cj_val_write(st, NULL);
    }
    cj_doc_free(d);
    dirty_locked(cs);
    cc_mutex_unlock(&cs->mu);
    free(blob);
    cc_db_chats_free(rows, n);
    push_rooms(cs);
}

/* ---------------------------------------------------------------- 同步排队 */

static void request_sync(cc_cs *cs, uint32_t bits, uint64_t sess) {
    if (!bits || !sess) return;
    cc_mutex_lock(&cs->mu);
    if (cs->q_pending && cs->q_sess == sess) {
        cs->q_bits |= bits;
        cc_mutex_unlock(&cs->mu);
        return;
    }
    cs->q_pending = true;
    cs->q_sess = sess;
    cs->q_bits = bits;
    cc_mutex_unlock(&cs->mu);
    if (!cs->h.enqueue(cs->h.ctx, CC_CS_CMD_SYNC, NULL, NULL, NULL, sess)) {
        cc_mutex_lock(&cs->mu);
        if (cs->q_sess == sess) {
            cs->q_pending = false;
            cs->q_bits = 0;
        }
        cc_mutex_unlock(&cs->mu);
        cc_log(CC_LOG_ERROR, TAG, "sync enqueue: out of memory");
    }
}

void cc_cs_on_login(cc_cs *cs, uint64_t sess) {
    if (!cs || !sess) return;
    char uid[64] = "";
    if (cs->h.session(cs->h.ctx, uid, sizeof uid) != sess) return;
    ensure_loaded(cs, sess, uid);
    request_sync(cs, CC_CS_SYNC_ALL, sess);
}

void cc_cs_ws_ready(cc_cs *cs, bool reconnect, uint64_t sess) {
    if (!cs) return;
    /* 首次就绪也重拉：登录时的那次列表与 join 之间的事件可能漏收；重连还要重拉设置与已归档 */
    request_sync(cs, reconnect ? CC_CS_SYNC_ALL : (CC_CS_SYNC_CHATS | CC_CS_SYNC_FOLDERS), sess);
}

void cc_cs_joined(cc_cs *cs, uint64_t sess) {
    if (cs) request_sync(cs, CC_CS_SYNC_CHATS, sess);
}

void cc_cs_ws_down(cc_cs *cs) {
    if (!cs) return;
    cc_mutex_lock(&cs->mu);
    if (cs->loaded && !(cs->flags & CC_VIEW_STALE)) {
        cs->flags |= CC_VIEW_STALE;
        dirty_locked(cs);
    }
    cc_mutex_unlock(&cs->mu);
}

bool cc_cs_ws_event(cc_cs *cs, int kind, const char *text, size_t len, uint64_t sess) {
    if (!cs || !text || !sess) return false;
    switch (kind) {
    case CC_WSE_MESSAGE:
    case CC_WSE_MESSAGE_READ:
    case CC_WSE_MESSAGE_UPDATE:
    case CC_WSE_ROOM_HISTORY_CLEARED:
    case CC_WSE_ROOM_CREATED:
    case CC_WSE_ROOM_UPDATED:
    case CC_WSE_GROUP_DISSOLVED:
    case CC_WSE_GROUP_MEMBER_CHANGED:
    case CC_WSE_FRIENDSHIP_DELETED:
    case CC_WSE_FRIEND_PROFILE_UPDATED:
    case CC_WSE_USER_SETTINGS_UPDATE:
    case CC_WSE_CHAT_FOLDERS_UPDATE:
    case CC_WSE_ROOM_MARKED_UNREAD_UPDATE:
    case CC_WSE_CHAT_DELETED:
    case CC_WSE_MESSAGES_HIDDEN: break;
    default: return false;
    }
    char *copy = dupn(text, len);
    if (!copy) return false;
    bool ok = cs->h.enqueue(cs->h.ctx, CC_CS_CMD_EVENT, copy, NULL, NULL, sess);
    free(copy);
    return ok;
}

/* ---------------------------------------------------------------- 同步执行 */

static void emit_synced(cc_cs *cs, cc_req req, const char *trigger, uint32_t bits, uint32_t failed, int32_t err,
                        size_t count, size_t archived) {
    static const char *const names[] = { "chats", "archived", "settings", "folders" };
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "ok");
    cj_w_bool(&w, failed == 0);
    cj_w_key(&w, "trigger");
    cj_w_str(&w, trigger);
    cj_w_key(&w, "synced");
    cj_w_arr_begin(&w);
    for (int i = 0; i < 4; i++)
        if ((bits & (1u << i) || (i == 3 && (bits & CC_CS_SYNC_FOLDERS_FULL))) && !(failed & (1u << i)))
            cj_w_str(&w, names[i]);
    cj_w_arr_end(&w);
    cj_w_key(&w, "failed");
    cj_w_arr_begin(&w);
    for (int i = 0; i < 4; i++)
        if (failed & (1u << i)) cj_w_str(&w, names[i]);
    cj_w_arr_end(&w);
    cj_w_key(&w, "count");
    cj_w_int(&w, (int64_t)count);
    cj_w_key(&w, "archived");
    cj_w_int(&w, (int64_t)archived);
    cj_w_key(&w, "error");
    cj_w_int(&w, err);
    cj_w_obj_end(&w);
    char *p = cj_w_finish(&w, NULL);
    cs->h.emit(cs->h.ctx, CC_EV_CHATS_SYNCED, req, failed ? err : 0, NULL, p);
}

static int32_t err_code(const cc_api_result *r) {
    if (r->has_code && r->code != 0 && r->code >= INT32_MIN && r->code <= INT32_MAX) return (int32_t)r->code;
    if (r->net_err) return r->net_err;
    return r->status ? (int32_t)r->status : CC_ERR_PROTOCOL;
}

/* 请求一次；期间会话变了返回 -2（结果作废） */
static int do_call(cc_cs *cs, uint64_t sess, const char *method, const char *path, const cc_api_kv *q, size_t nq,
                   const char *body, cc_net_cancel *cancel, cc_api_result *r) {
    cc_api_req rq;
    memset(&rq, 0, sizeof rq);
    rq.method = method;
    rq.path = path;
    rq.query = q;
    rq.nquery = nq;
    rq.json = body;
    rq.cancel = cancel;
    int rc = cs->h.call(cs->h.ctx, &rq, r);
    if (cs->h.session(cs->h.ctx, NULL, 0) != sess) return -2;
    return rc;
}

static bool sess_ok(cc_cs *cs, uint64_t sess) {
    cc_mutex_lock(&cs->mu);
    bool ok = cs->loaded && cs->sess == sess;
    cc_mutex_unlock(&cs->mu);
    return ok;
}

/* GET /chats：未归档的行整体替换（已归档的不动；在新列表里出现的已归档行转回未归档） */
static int sync_chats(cc_cs *cs, uint64_t sess, cc_net_cancel *cancel, int32_t *err) {
    cc_api_result r;
    int rc = do_call(cs, sess, NULL, "/chats", NULL, 0, NULL, cancel, &r);
    if (rc == -2 || !sess_ok(cs, sess)) {
        cc_api_result_free(&r);
        return -2;
    }
    if (rc != 0 || !cj_is_arr(r.payload)) {
        *err = rc != 0 ? err_code(&r) : CC_ERR_PROTOCOL;
        cc_log(CC_LOG_WARN, TAG, "GET /chats failed err=%d", *err);
        cc_api_result_free(&r);
        return -1;
    }
    cj_val *arr = r.payload;
    size_t m = cj_arr_size(arr);
    cc_mutex_lock(&cs->mu);
    /* 新的未归档集合：先把旧的未归档行摘掉（已归档行保留），再按新列表插入 */
    row *old = cs->rows;
    size_t on = cs->n;
    row *nv = calloc(on + m + 1, sizeof *nv);
    if (!nv) {
        cc_mutex_unlock(&cs->mu);
        cc_api_result_free(&r);
        *err = CC_ERR_NOMEM;
        return -1;
    }
    cs->rows = nv;
    cs->cap = on + m + 1;
    cs->n = 0;
    size_t skipped = 0;
    for (size_t i = 0; i < m; i++) {
        cj_val *it = cj_arr_get(arr, i);
        const char *room = jstr(it, "room_id");
        if (!room || !*room || strlen(room) > CC_DB_ID_MAX || row_find(cs, room)) {
            skipped++;
            continue;
        }
        char *j = cj_val_write(it, NULL);
        if (!j || !row_add(cs, room, j, false, (int64_t)i)) skipped++;
    }
    for (size_t i = 0; i < on; i++) { /* 已归档且没在新列表里出现的保留 */
        if (old[i].archived && !row_find(cs, old[i].room_id)) {
            cs->rows[cs->n++] = old[i];
            memset(&old[i], 0, sizeof old[i]);
        } else {
            row_clear(&old[i]);
        }
    }
    free(old);
    cs->source = CC_VIEW_SRC_SERVER;
    cs->flags &= ~(uint32_t)CC_VIEW_STALE;
    cs->error = 0;
    cs->validated_at = wall_ms();
    int64_t validated = cs->validated_at;
    dirty_locked(cs);
    cc_mutex_unlock(&cs->mu);
    if (skipped) cc_log(CC_LOG_WARN, TAG, "GET /chats skipped=%zu", skipped);
    cc_api_result_free(&r);
    (void)validated;
    persist_all(cs);
    return 0;
}

static int sync_archived(cc_cs *cs, uint64_t sess, cc_net_cancel *cancel, int32_t *err) {
    cc_api_result r;
    int rc = do_call(cs, sess, NULL, "/chats/archived", NULL, 0, NULL, cancel, &r);
    if (rc == -2 || !sess_ok(cs, sess)) {
        cc_api_result_free(&r);
        return -2;
    }
    bool unsupported = rc != 0 && r.fail == CC_FAIL_NOT_FOUND && !r.has_code;
    if ((rc != 0 && !unsupported) || (rc == 0 && !cj_is_arr(r.payload))) {
        *err = rc != 0 ? err_code(&r) : CC_ERR_PROTOCOL;
        cc_api_result_free(&r);
        return -1;
    }
    cc_mutex_lock(&cs->mu);
    for (size_t i = cs->n; i-- > 0;)
        if (cs->rows[i].archived) row_remove(cs, &cs->rows[i]);
    cs->archived_supported = !unsupported;
    size_t m = unsupported ? 0 : cj_arr_size(r.payload);
    for (size_t i = 0; i < m; i++) {
        cj_val *it = cj_arr_get(r.payload, i);
        const char *room = jstr(it, "room_id");
        if (!room || !*room || strlen(room) > CC_DB_ID_MAX || row_find(cs, room)) continue; /* 同时在未归档里：以未归档为准 */
        char *j = cj_val_write(it, NULL);
        if (j) row_add(cs, room, j, true, (int64_t)i);
    }
    dirty_locked(cs);
    cc_mutex_unlock(&cs->mu);
    cc_api_result_free(&r);
    return 0;
}

/* 通用设置：存原文，有变化推 CC_EV_CHAT_SETTINGS；按消息运行模式决定本地是否落盘消息 */
static int sync_settings(cc_cs *cs, uint64_t sess, cc_net_cancel *cancel, int32_t *err) {
    cc_api_result r;
    int rc = do_call(cs, sess, NULL, "/settings/general", NULL, 0, NULL, cancel, &r);
    if (rc == -2 || !sess_ok(cs, sess)) {
        cc_api_result_free(&r);
        return -2;
    }
    if (rc != 0 || !cj_is_obj(r.payload)) {
        *err = rc != 0 ? err_code(&r) : CC_ERR_PROTOCOL;
        cc_api_result_free(&r);
        return -1;
    }
    char *s = cj_val_write(r.payload, NULL);
    cj_val *mr = cj_obj_get(r.payload, "message_runtime");
    const char *storage = jstr(mr, "server_storage_mode"), *audit = jstr(mr, "content_audit_mode");
    int persist = -1; /* 认识的取值才改：不认识的不动本地缓存 */
    if (storage && audit) {
        bool st_p = strcmp(storage, "persist") == 0, st_r = strcmp(storage, "relay_only") == 0;
        bool au_p = strcmp(audit, "plaintext") == 0, au_e = strcmp(audit, "e2ee") == 0;
        if ((st_p || st_r) && (au_p || au_e)) persist = st_p && au_p;
    }
    cc_api_result_free(&r);
    if (!s) {
        *err = CC_ERR_NOMEM;
        return -1;
    }
    cc_mutex_lock(&cs->mu);
    bool changed = !cs->settings || strcmp(cs->settings, s) != 0;
    if (changed) {
        free(cs->settings);
        cs->settings = s;
        s = NULL;
    }
    char *ev = changed ? dups(cs->settings) : NULL;
    cc_mutex_unlock(&cs->mu);
    free(s);
    if (persist >= 0) {
        struct cc_db *db = cs->h.db(cs->h.ctx);
        if (db && cc_db_persist(db) != (persist != 0)) {
            int prc = cc_db_set_persist(db, persist != 0);
            cc_log(CC_LOG_INFO, TAG, "message runtime persist=%d rc=%d", persist, prc);
        }
    }
    if (changed) {
        save_chatlist(cs);
        cs->h.emit(cs->h.ctx, CC_EV_CHAT_SETTINGS, 0, 0, NULL, ev);
    } else {
        free(ev);
    }
    return 0;
}

static int sync_folders(cc_cs *cs, uint64_t sess, bool full, cc_net_cancel *cancel, int32_t *err) {
    cc_mutex_lock(&cs->mu);
    char *since = !full && cs->since && cs->folders_supported ? dups(cs->since) : NULL;
    cc_mutex_unlock(&cs->mu);
    cc_api_kv q[1] = { { "since", since } };
    cc_api_result r;
    int rc = do_call(cs, sess, NULL, "/chat-folders", q, since ? 1 : 0, NULL, cancel, &r);
    if (rc == -2 || !sess_ok(cs, sess)) {
        free(since);
        cc_api_result_free(&r);
        return -2;
    }
    bool unsupported = rc != 0 && r.fail == CC_FAIL_NOT_FOUND && !r.has_code;
    cj_val *arr = rc == 0 ? cj_obj_get(r.payload, "folders") : NULL;
    if ((rc != 0 && !unsupported) || (rc == 0 && !cj_is_arr(arr))) {
        *err = rc != 0 ? err_code(&r) : CC_ERR_PROTOCOL;
        free(since);
        cc_api_result_free(&r);
        return -1;
    }
    cc_mutex_lock(&cs->mu);
    if (unsupported) {
        folders_free(cs->folders, cs->nf);
        cs->folders = NULL;
        cs->nf = 0;
        cs->folders_supported = false;
        free(cs->since);
        cs->since = NULL;
    } else {
        cs->folders_supported = true;
        if (since) {
            for (size_t i = 0; i < cj_arr_size(arr); i++) folder_merge(cs, cj_arr_get(arr, i));
        } else {
            folders_replace(cs, arr);
        }
        const char *st = jstr(r.payload, "server_time");
        if (st) {
            char *ns = dups(st);
            if (ns) {
                free(cs->since);
                cs->since = ns;
            }
        }
        int64_t mx = jint(r.payload, "max_folders", 0);
        if (mx > 0 && mx < 1000) cs->max_folders = (int)mx;
    }
    dirty_locked(cs);
    cc_mutex_unlock(&cs->mu);
    free(since);
    cc_api_result_free(&r);
    save_chatlist(cs);
    return 0;
}

/* T084：整表同步成功后把各会话的可见起点交给宿主（离线期间错过 chat_deleted / room_history_cleared 时据此截断本地消息） */
static void report_cutoffs(cc_cs *cs, uint64_t sess) {
    if (!cs->h.cutoffs) return;
    cc_mutex_lock(&cs->mu);
    size_t n = 0, cap = cs->n;
    char **rooms = cap ? calloc(cap, sizeof *rooms) : NULL;
    int64_t *cuts = cap ? calloc(cap, sizeof *cuts) : NULL;
    for (size_t i = 0; rooms && cuts && i < cs->n; i++) {
        int64_t cut = cc_db_chat_cutoff_us(cs->rows[i].json);
        if (cut <= 0) continue;
        rooms[n] = dups(cs->rows[i].room_id);
        if (!rooms[n]) continue;
        cuts[n++] = cut;
    }
    cc_mutex_unlock(&cs->mu);
    if (n) cs->h.cutoffs(cs->h.ctx, sess, (const char *const *)rooms, cuts, n);
    for (size_t i = 0; i < n; i++) free(rooms[i]);
    free(rooms);
    free(cuts);
}

static void run_sync(cc_cs *cs, cc_req req, const char *bits_s, uint64_t sess, cc_net_cancel *cancel) {
    uint32_t bits;
    if (req) {
        bits = bits_s ? (uint32_t)strtoul(bits_s, NULL, 10) : CC_CS_SYNC_ALL;
        cc_mutex_lock(&cs->mu); /* 手动同步顺带满足排着的那条 */
        if (cs->q_pending && cs->q_sess == sess) bits |= cs->q_bits;
        cs->q_bits = 0;
        cc_mutex_unlock(&cs->mu);
    } else {
        cc_mutex_lock(&cs->mu);
        bits = 0;
        if (cs->q_pending && cs->q_sess == sess) {
            bits = cs->q_bits;
            cs->q_pending = false;
            cs->q_bits = 0;
        }
        cc_mutex_unlock(&cs->mu);
        if (!bits) return; /* 已被手动同步满足，或是上一个会话排的 */
    }
    cc_mutex_lock(&cs->mu);
    cs->flags |= CC_VIEW_LOADING;
    dirty_locked(cs);
    cc_mutex_unlock(&cs->mu);
    uint32_t failed = 0;
    int32_t err = 0;
    bool gone = false;
    if (bits & CC_CS_SYNC_SETTINGS) {
        int rc = sync_settings(cs, sess, cancel, &err);
        if (rc == -2) gone = true;
        else if (rc) failed |= CC_CS_SYNC_SETTINGS;
    }
    if (!gone && (bits & CC_CS_SYNC_CHATS)) {
        int32_t e = 0;
        int rc = sync_chats(cs, sess, cancel, &e);
        if (rc == -2) gone = true;
        else if (rc) {
            failed |= CC_CS_SYNC_CHATS;
            err = e;
            cc_mutex_lock(&cs->mu);
            cs->error = e;
            cc_mutex_unlock(&cs->mu);
        }
    }
    if (!gone && (bits & CC_CS_SYNC_ARCHIVED)) {
        int32_t e = 0;
        int rc = sync_archived(cs, sess, cancel, &e);
        if (rc == -2) gone = true;
        else if (rc) {
            failed |= CC_CS_SYNC_ARCHIVED;
            if (!err) err = e;
        }
    }
    if (!gone && (bits & (CC_CS_SYNC_FOLDERS | CC_CS_SYNC_FOLDERS_FULL))) {
        int32_t e = 0;
        int rc = sync_folders(cs, sess, (bits & CC_CS_SYNC_FOLDERS_FULL) != 0, cancel, &e);
        if (rc == -2) gone = true;
        else if (rc) {
            failed |= CC_CS_SYNC_FOLDERS;
            if (!err) err = e;
        }
    }
    if (gone) { /* 期间退出或换了账号：结果作废，模型已被重置 */
        if (req) cs->h.emit(cs->h.ctx, CC_EV_FAILED, req, CC_ERR_ABORTED, dups("会话已变化"), NULL);
        return;
    }
    size_t count = 0, archived = 0;
    cc_mutex_lock(&cs->mu);
    cs->flags &= ~(uint32_t)CC_VIEW_LOADING;
    for (size_t i = 0; i < cs->n; i++) {
        if (cs->rows[i].archived) archived++;
        else count++;
    }
    dirty_locked(cs);
    cc_mutex_unlock(&cs->mu);
    if (bits & (CC_CS_SYNC_CHATS | CC_CS_SYNC_ARCHIVED)) push_rooms(cs);
    if ((bits & CC_CS_SYNC_CHATS) && !(failed & CC_CS_SYNC_CHATS)) report_cutoffs(cs, sess); /* T084 */
    emit_synced(cs, req, req ? "manual" : "auto", bits, failed, err, count, archived);
    if (req) {
        if (failed) cs->h.emit(cs->h.ctx, CC_EV_FAILED, req, err, dups("会话列表同步失败"), NULL);
        else cs->h.emit(cs->h.ctx, CC_EV_DONE, req, 0, NULL, dups("{}"));
    }
}

/* ---------------------------------------------------------------- 操作 */

static const char *op_name(int k) {
    switch (k) {
    case CC_CS_OP_PIN: return "pin";
    case CC_CS_OP_NOTIFY: return "notify";
    case CC_CS_OP_ARCHIVE: return "archive";
    case CC_CS_OP_UNREAD: return "marked_unread";
    case CC_CS_OP_READ_ALL: return "read_all";
    case CC_CS_OP_FOLDER_CREATE: return "folder_create";
    case CC_CS_OP_FOLDER_UPDATE: return "folder_update";
    case CC_CS_OP_FOLDER_DELETE: return "folder_delete";
    case CC_CS_OP_FOLDER_ORDER: return "folder_order";
    case CC_CS_OP_READ: return "read";
    default: return "unknown";
    }
}

static bool is_folder_op(int k) { return k >= CC_CS_OP_FOLDER_CREATE && k <= CC_CS_OP_FOLDER_ORDER; }

/* 会话 / 分组 ID 会拼进路径：只收服务端 ID 的字符集（UUID、字母数字与 -_），点号、斜杠、问号、百分号之类可能指到别的接口 */
static bool id_ok(const char *id) {
    if (!id || !*id || strlen(id) > CC_DB_ID_MAX) return false;
    for (const char *s = id; *s; s++) {
        char ch = *s;
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_'))
            return false;
    }
    return true;
}

cc_req cc_cs_op(cc_cs *cs, int kind, const char *id, int value, const char *arg) {
    if (!cs || kind < CC_CS_OP_PIN || kind > CC_CS_OP_READ) return 0;
    if (kind == CC_CS_OP_READ && !id_ok(arg)) return 0; /* 末条消息 ID 写进请求体 */
    bool need_id = kind != CC_CS_OP_READ_ALL && kind != CC_CS_OP_FOLDER_CREATE && kind != CC_CS_OP_FOLDER_ORDER;
    if (need_id && !id_ok(id)) return 0;
    if ((kind == CC_CS_OP_FOLDER_CREATE || kind == CC_CS_OP_FOLDER_UPDATE || kind == CC_CS_OP_FOLDER_ORDER)) {
        cj_doc *d = arg ? cj_read(arg, strlen(arg), NULL) : NULL;
        bool ok = cj_is_obj(cj_doc_get_root(d)) && cj_obj_size(cj_doc_get_root(d)) > 0;
        cj_doc_free(d);
        if (!ok) return 0;
    }
    op *o = NULL;
    uint64_t seq;
    uint64_t osess = cs->h.session(cs->h.ctx, NULL, 0); /* 操作属于提交时的会话：之后换了账号就作废 */
    cc_mutex_lock(&cs->mu);
    seq = ++cs->next_seq;
    /* 新建分组没有可叠加的东西（服务端分配 ID）；其余登记覆盖层 */
    if (cs->loaded && cs->sess == osess && kind != CC_CS_OP_FOLDER_CREATE) {
        o = calloc(1, sizeof *o);
        if (o) {
            o->seq = seq;
            o->kind = kind;
            o->value = value;
            o->id = id ? dups(id) : NULL;
            o->arg = arg ? dups(arg) : NULL;
            if ((id && !o->id) || (arg && !o->arg)) {
                op_free(o);
                o = NULL;
            }
        }
        if (o) {
            if (cs->ops_tail) cs->ops_tail->next = o;
            else cs->ops = o;
            cs->ops_tail = o;
            dirty_locked(cs);
        }
    }
    cc_mutex_unlock(&cs->mu);
    char b[64];
    snprintf(b, sizeof b, "%d:%llu:%d:%llu", kind, (unsigned long long)seq, value, (unsigned long long)osess);
    cc_req req = cs->h.submit(cs->h.ctx, CC_CS_CMD_OP, id, b, arg);
    if (!req && o) {
        cc_mutex_lock(&cs->mu);
        op_drop(cs, seq);
        dirty_locked(cs);
        cc_mutex_unlock(&cs->mu);
    }
    return req;
}

/* 结果事件 payload：{"op","id","superseded"?,"result":<响应>} */
static char *op_payload(int kind, const char *id, bool superseded, const cj_val *result) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "op");
    cj_w_str(&w, op_name(kind));
    cj_w_key(&w, "id");
    cj_w_str(&w, id);
    cj_w_key(&w, "superseded");
    cj_w_bool(&w, superseded);
    cj_w_key(&w, "result");
    if (result) cj_w_val(&w, result);
    else cj_w_null(&w);
    cj_w_obj_end(&w);
    return cj_w_finish(&w, NULL);
}

/* 结果不确定（请求可能已生效）。run_op 里见到的 CANCELLED 只可能是执行中被 cc_cancel（排队中的被移出、不会到这里）：
 * 请求可能已经发出并生效，同样重拉确认 */
static bool uncertain(const cc_api_result *r) {
    return r->fail == CC_FAIL_OFFLINE || r->fail == CC_FAIL_TIMEOUT || r->fail == CC_FAIL_SERVER ||
           r->fail == CC_FAIL_INVALID_RESPONSE || r->fail == CC_FAIL_DECODING || r->fail == CC_FAIL_CANCELLED;
}

/* 成功：按响应修补基线（持 mu）。返回要落盘的内容：1 行、2 全部行、4 分组 */
static int op_apply_locked(cc_cs *cs, int kind, const char *id, int value, const char *arg, const cj_val *res) {
    row *r = id ? row_find(cs, id) : NULL;
    char patch[256];
    switch (kind) {
    case CC_CS_OP_PIN: {
        bool v = jbool(res, "is_pinned", value != 0);
        snprintf(patch, sizeof patch, "{\"is_pinned\":%s}", v ? "true" : "false");
        if (r) row_patch(r, patch);
        return 1;
    }
    case CC_CS_OP_NOTIFY: {
        int64_t v = jint(res, "notification_settings", value);
        const char *mu = jstr(res, "muted_until");
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "notification_settings");
        cj_w_int(&w, v);
        cj_w_key(&w, "is_muted");
        cj_w_bool(&w, v == CC_NOTIFY_MUTED);
        cj_w_key(&w, "muted_until");
        cj_w_str(&w, mu);
        cj_w_obj_end(&w);
        char *p = cj_w_finish(&w, NULL);
        if (r && p) row_patch(r, p);
        free(p);
        return 1;
    }
    case CC_CS_OP_ARCHIVE:
        if (r) r->archived = value != 0;
        return 1;
    case CC_CS_OP_UNREAD: {
        bool v = jbool(res, "marked_unread", value != 0);
        snprintf(patch, sizeof patch, "{\"marked_unread\":%s}", v ? "true" : "false");
        if (r) row_patch(r, patch);
        return 1;
    }
    case CC_CS_OP_READ: { /* 服务端已清标记；读到的仍是末条时未读清零（期间来了新消息则以推送为准） */
        bool to_end = r && r->lm_id && arg && strcmp(r->lm_id, arg) == 0;
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "marked_unread");
        cj_w_bool(&w, false);
        if (to_end) {
            cj_w_key(&w, "unread_count");
            cj_w_int(&w, 0);
            cj_w_key(&w, "last_read_message_id");
            cj_w_str(&w, arg);
        }
        cj_w_obj_end(&w);
        char *p = cj_w_finish(&w, NULL);
        if (r && p) row_patch(r, p);
        free(p);
        return 1;
    }
    case CC_CS_OP_READ_ALL:
        for (size_t i = 0; i < cs->n; i++)
            if (cs->rows[i].unread || cs->rows[i].marked) row_patch(&cs->rows[i], "{\"unread_count\":0,\"marked_unread\":false}");
        return 2;
    case CC_CS_OP_FOLDER_CREATE:
    case CC_CS_OP_FOLDER_UPDATE:
        if (cj_is_obj(res)) folder_merge(cs, res);
        return 4;
    case CC_CS_OP_FOLDER_DELETE:
        for (size_t i = 0; id && i < cs->nf; i++) {
            if (strcmp(cs->folders[i].id, id) != 0) continue;
            folder_clear(&cs->folders[i]);
            memmove(&cs->folders[i], &cs->folders[i + 1], (cs->nf - i - 1) * sizeof *cs->folders);
            cs->nf--;
            break;
        }
        return 4;
    case CC_CS_OP_FOLDER_ORDER: {
        cj_val *arr = cj_obj_get(res, "folders");
        if (cj_is_arr(arr)) folders_replace(cs, arr);
        (void)arg;
        return 4;
    }
    default: return 0;
    }
}

static void run_op(cc_cs *cs, cc_req req, const char *id, const char *b, const char *arg, cc_net_cancel *cancel) {
    int kind = 0, value = 0;
    unsigned long long seq = 0, osess = 0;
    if (!b || sscanf(b, "%d:%llu:%d:%llu", &kind, &seq, &value, &osess) != 4) {
        cs->h.emit(cs->h.ctx, CC_EV_FAILED, req, CC_ERR_INVALID, dups("参数无效"), NULL);
        return;
    }
    char uid[64];
    uint64_t sess = cs->h.session(cs->h.ctx, uid, sizeof uid);
    char extra[96];
    snprintf(extra, sizeof extra, "\"op\":\"%s\",\"rolled_back\":true", op_name(kind));
    if (!sess || sess != osess) { /* 未登录，或提交后退出 / 换了账号：不替新会话发请求 */
        cc_mutex_lock(&cs->mu);
        op_drop(cs, seq);
        dirty_locked(cs);
        cc_mutex_unlock(&cs->mu);
        cc_api_result r0;
        memset(&r0, 0, sizeof r0);
        r0.fail = osess ? CC_FAIL_CANCELLED : CC_FAIL_UNAUTHORIZED; /* 提交时就没登录才算“未登录” */
        r0.net_err = osess ? CC_ERR_ABORTED : 0;
        snprintf(r0.message, sizeof r0.message, "%s", osess ? "会话已变化" : "未登录");
        cs->h.emit_fail(cs->h.ctx, req, &r0, extra);
        return;
    }
    ensure_loaded(cs, sess, uid);
    cc_mutex_lock(&cs->mu);
    op *o = op_find(cs, seq);
    bool sup = o && op_superseded(cs, o);
    if (sup) {
        op_drop(cs, seq);
        dirty_locked(cs);
    }
    cc_mutex_unlock(&cs->mu);
    if (sup) { /* 同一属性有更新的操作在排队：不发请求，以最新的为准 */
        cs->h.emit(cs->h.ctx, CC_EV_DONE, req, 0, NULL, op_payload(kind, id, true, NULL));
        return;
    }
    char path[CC_DB_ID_MAX + 64];
    const char *method = "POST";
    char body[CC_DB_ID_MAX + 64];
    const char *bp = NULL;
    switch (kind) {
    case CC_CS_OP_PIN:
        snprintf(path, sizeof path, "/rooms/%s/pin", id);
        method = value ? "POST" : "DELETE";
        break;
    case CC_CS_OP_NOTIFY: {
        snprintf(path, sizeof path, "/rooms/%s/notification-settings", id);
        long long secs = arg ? strtoll(arg, NULL, 10) : 0;
        if (value == CC_NOTIFY_MUTED && secs > 0)
            snprintf(body, sizeof body, "{\"notification_settings\":%d,\"mute_duration_seconds\":%lld}", value, secs);
        else snprintf(body, sizeof body, "{\"notification_settings\":%d}", value);
        bp = body;
        break;
    }
    case CC_CS_OP_ARCHIVE:
        if (value) {
            snprintf(path, sizeof path, "/chats/%s", id);
            method = "DELETE";
        } else {
            snprintf(path, sizeof path, "/chats/%s/restore", id);
        }
        break;
    case CC_CS_OP_UNREAD:
        snprintf(path, sizeof path, "/rooms/%s/marked-unread", id);
        method = value ? "PUT" : "DELETE";
        break;
    case CC_CS_OP_READ_ALL: snprintf(path, sizeof path, "/rooms/read-all"); break;
    case CC_CS_OP_READ: /* arg 已在提交时校验为 ID 字符集 */
        snprintf(path, sizeof path, "/rooms/%s/messages/read_until", id);
        snprintf(body, sizeof body, "{\"message_id\":\"%s\"}", arg ? arg : "");
        bp = body;
        break;
    case CC_CS_OP_FOLDER_CREATE:
        snprintf(path, sizeof path, "/chat-folders");
        bp = arg;
        break;
    case CC_CS_OP_FOLDER_UPDATE:
        snprintf(path, sizeof path, "/chat-folders/%s", id);
        method = "PATCH";
        bp = arg;
        break;
    case CC_CS_OP_FOLDER_DELETE:
        snprintf(path, sizeof path, "/chat-folders/%s", id);
        method = "DELETE";
        break;
    case CC_CS_OP_FOLDER_ORDER:
        snprintf(path, sizeof path, "/chat-folders/order");
        method = "PUT";
        bp = arg;
        break;
    default: break;
    }
    cc_api_result r;
    int rc = do_call(cs, sess, method, path, NULL, 0, bp, cancel, &r);
    if (rc == -2) { /* 期间退出或换了账号：结果作废（模型与覆盖层已随会话清掉） */
        cc_api_result_free(&r);
        cs->h.emit(cs->h.ctx, CC_EV_FAILED, req, CC_ERR_ABORTED, dups("会话已变化"), NULL);
        return;
    }
    if (rc != 0) {
        cc_mutex_lock(&cs->mu);
        op_drop(cs, seq); /* 回滚：快照回到基线（或更新的操作） */
        dirty_locked(cs);
        cc_mutex_unlock(&cs->mu);
        cc_log(CC_LOG_INFO, TAG, "op %s failed fail=%d status=%ld", op_name(kind), r.fail, r.status);
        cs->h.emit_fail(cs->h.ctx, req, &r, extra);
        if (uncertain(&r)) /* 结果不确定（可能已生效）：重拉确认；归档 / 取消归档两边列表都可能变 */
            request_sync(cs, is_folder_op(kind)            ? CC_CS_SYNC_FOLDERS
                             : kind == CC_CS_OP_ARCHIVE ? (CC_CS_SYNC_CHATS | CC_CS_SYNC_ARCHIVED)
                                                        : CC_CS_SYNC_CHATS,
                         sess);
        else if (is_folder_op(kind) && r.has_code && r.code == 40401)
            request_sync(cs, CC_CS_SYNC_FOLDERS_FULL, sess);
        cc_api_result_free(&r);
        return;
    }
    cc_mutex_lock(&cs->mu);
    int what = op_apply_locked(cs, kind, id, value, arg, r.payload);
    op_drop(cs, seq);
    dirty_locked(cs);
    cc_mutex_unlock(&cs->mu);
    if (what & 1) persist_row(cs, id);
    if (what & 2) persist_all(cs);
    if (what & 4) save_chatlist(cs);
    if (kind == CC_CS_OP_READ_ALL) request_sync(cs, CC_CS_SYNC_CHATS, sess); /* 服务端逐会话剩余未读不一定为 0 */
    cs->h.emit(cs->h.ctx, CC_EV_DONE, req, (int32_t)r.status, NULL, op_payload(kind, id, false, r.payload));
    cc_api_result_free(&r);
}

/* ---------------------------------------------------------------- WS 事件 */

static bool in_list(const cj_val *arr, const char *s) {
    for (size_t i = 0; s && cj_is_arr(arr) && i < cj_arr_size(arr); i++) {
        const char *x = cj_get_str(cj_arr_get(arr, i));
        if (x && strcmp(x, s) == 0) return true;
    }
    return false;
}

/* 贴纸：某个部件的 extra.sticker 是对象（{pack_id, item_id}；api/src/services/sticker_message.rs parse_image_extra，
 * 会话列表的 is_sticker 同样按 mp.extra -> 'sticker' 判断，room_store.rs） */
static bool is_sticker(const cj_val *msg) {
    cj_val *parts = cj_obj_get(msg, "parts");
    for (size_t i = 0; cj_is_arr(parts) && i < cj_arr_size(parts); i++) {
        cj_val *ex = cj_obj_get(cj_arr_get(parts, i), "extra");
        if (cj_is_obj(cj_obj_get(ex, "sticker"))) return true;
    }
    return false;
}

/* 024：WS 消息事件是否 @ 了本人（mention_all 或 mentioned_user_ids 含本人，且发送者不是本人；字段缺省为没有） */
static bool event_mentions_me(const cj_val *v, const char *uid) {
    cj_val *arr = cj_obj_get(v, "mentioned_user_ids");
    size_t n = cj_is_arr(arr) ? cj_arr_size(arr) : 0;
    const char **ids = n ? calloc(n, sizeof *ids) : NULL;
    size_t k = 0;
    for (size_t i = 0; ids && i < n; i++) {
        cj_val *e = cj_arr_get(arr, i);
        if (cj_is_str(e)) ids[k++] = cj_get_str(e);
    }
    bool hit = cc_mention_hits(ids, k, jbool(v, "mention_all", false), jstr(v, "sender_id"), uid);
    free(ids);
    return hit;
}

/* message：更新末条预览、未读与位置。返回要落盘的会话（malloc）或 NULL；*need_sync 表示要重拉 */
static char *ev_message(cc_cs *cs, const cj_val *v, bool *need_sync, int *fresh, bool reading) {
    const char *room = jstr(v, "room_id");
    const char *id = jstr(v, "id");
    if (!id) id = jstr(v, "message_id");
    const char *ts = jstr(v, "timestamp");
    if (!ts) ts = jstr(v, "created_at");
    if (!room || !id || !ts) return NULL;
    int64_t us = cc_db_time_us(ts);
    row *r = row_find(cs, room);
    if (!r) { /* 不在列表里（新会话、刚恢复的归档）：重拉 */
        *need_sync = true;
        return NULL;
    }
    bool unarchive = r->archived; /* 归档后来了新消息：服务端把它放回未归档 */
    if (r->lm_id && (strcmp(r->lm_id, id) == 0 || key_cmp(us, id, r->lm_us, r->lm_id) <= 0))
        return NULL; /* 重复或更旧的（乱序）：不改预览、不计未读、不改归档 */
    (void)unarchive;
    const char *sender = jstr(v, "sender_id");
    const char *mt = jstr(v, "message_type");
    bool own = sender && cs->uid[0] && strcmp(sender, cs->uid) == 0;
    bool counts = !own && !(mt && strcmp(mt, "system") == 0);
    if (counts && cs->h.on_new_message) { /* 022 T050：交给自动下载（锁外调用）；0 私聊 / 1 群聊 */
        cj_doc *rd = cj_read(r->json, strlen(r->json), NULL);
        const char *rt = jstr(cj_doc_get_root(rd), "room_type");
        *fresh = rt && (!strcmp(rt, "group") || !strcmp(rt, "public")) ? 2 : 1;
        cj_doc_free(rd);
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "last_message");
    cj_w_obj_begin(&w);
    cj_w_key(&w, "id");
    cj_w_str(&w, id);
    cj_w_key(&w, "content");
    cj_w_str(&w, jstr(v, "content") ? jstr(v, "content") : "");
    cj_w_key(&w, "message_type");
    cj_w_str(&w, mt ? mt : "text");
    cj_w_key(&w, "created_at");
    cj_w_str(&w, ts);
    cj_w_key(&w, "sender_id");
    cj_w_str(&w, sender);
    cj_w_key(&w, "sender_username");
    cj_w_str(&w, jstr(v, "sender_username"));
    cj_w_key(&w, "sender_nickname");
    cj_w_str(&w, jstr(v, "sender_nickname"));
    cj_w_key(&w, "is_sticker");
    cj_w_bool(&w, is_sticker(v));
    cj_w_obj_end(&w);
    if (counts) {
        cj_w_key(&w, "unread_count");
        cj_w_int(&w, (int64_t)r->unread + 1);
        /* 024：@ 了本人的他人消息增量计入（正在读的会话不计）；这条一定是最新的（上面已排除重复与乱序），
         * 所以最早一条未读 @ 只在原来没有时才是它 */
        if (!reading && event_mentions_me(v, cs->uid)) {
            char first[CC_DB_ID_MAX + 1];
            int64_t cur = row_mention(r, first, sizeof first);
            cj_w_key(&w, "unread_mention_count");
            cj_w_int(&w, cur + 1);
            if (cur == 0) {
                cj_w_key(&w, "first_unread_mention_message_id");
                cj_w_str(&w, id);
            }
        }
    }
    cj_val *seq = cj_obj_get(v, "room_seq");
    if (cj_is_int(seq)) {
        cj_doc *d = cj_read(r->json, strlen(r->json), NULL);
        int64_t cur = jint(cj_doc_get_root(d), "latest_seq", -1);
        cj_doc_free(d);
        if (cj_get_sint(seq) > cur) {
            cj_w_key(&w, "latest_seq");
            cj_w_int(&w, cj_get_sint(seq));
        }
    }
    cj_w_obj_end(&w);
    char *p = cj_w_finish(&w, NULL);
    if (p) row_patch(r, p);
    free(p);
    r->archived = false;
    return dups(room);
}

/* 015 FR-024 R8：本人 message_read 带 unread_count 时，本地时间线能否精确数出 read_until 之后的他人消息。
 * 窗口须已与服务端确认连续（非 STALE：已校验、本连接已补齐、无缺口）、在最新端（!has_more_after），
 * 且覆盖到水位（最旧一条不晚于水位或之前没有更早的）。可以时把水位之后计入未读的条目时刻（升序）放进 us（malloc），
 * 口径同服务端：他人、非系统、未删除、已确认；last_us 为窗口里最新一条已确认消息（任何人，不含本机待发行）的时刻，
 * 用来判断时间线是否追上列表末条。 */
typedef struct {
    bool exact;
    int64_t *us;
    size_t n;
    int64_t last_us;
    cc_mention_item *items; /* 024：窗口里已确认消息（升序）及其是否 @ 本人；id 为拷贝（mention_free 释放） */
    size_t nitems;
} read_local;

static void read_local_free(read_local *rl) {
    free(rl->us);
    for (size_t i = 0; i < rl->nitems; i++) free((char *)rl->items[i].id);
    free(rl->items);
    memset(rl, 0, sizeof *rl);
}

static read_local read_local_after(cc_cs *cs, const char *room, const char *uid, int64_t until_us) {
    read_local out = {0};
    cc_snap_hub *hub = cs->h.hub ? cs->h.hub(cs->h.ctx) : NULL;
    const cc_timeline_view *tv = hub && room ? cc_snap_timeline_acquire(hub, room) : NULL;
    if (!tv || (tv->flags & CC_VIEW_STALE) || tv->source != CC_VIEW_SRC_SERVER || tv->has_more_after ||
        (tv->has_more_before && (!tv->count || tv->items[0].sort_us > until_us))) {
        cc_timeline_release(tv);
        return out;
    }
    out.us = tv->count ? malloc(tv->count * sizeof *out.us) : NULL;
    if (tv->count && !out.us) {
        cc_timeline_release(tv);
        return out;
    }
    out.items = tv->count ? calloc(tv->count, sizeof *out.items) : NULL;
    out.exact = true;
    for (size_t i = 0; i < tv->count; i++) {
        const cc_timeline_item *it = &tv->items[i];
        bool confirmed = it->delivery == CC_DELIVERY_SENT && it->msg.id &&
                         strncmp(it->msg.id, CC_DB_LOCAL_PREFIX, strlen(CC_DB_LOCAL_PREFIX)) != 0;
        if (!confirmed) continue; /* 本机待发行：不计数，也不算“追上” */
        if (it->sort_us > out.last_us) out.last_us = it->sort_us;
        if (out.items) { /* 024：只记 @ 本人的（未删除、非系统）；其余对 @ 计数没有影响 */
            bool hit = !it->msg.is_deleted && it->msg.type != CC_MSG_SYSTEM && cc_message_mentions_me(&it->msg, uid);
            char *idc = hit ? strdup(it->msg.id) : NULL;
            if (hit && idc) out.items[out.nitems++] = (cc_mention_item){ idc, it->sort_us, true };
        }
        if (it->sort_us <= until_us || it->msg.is_deleted ||
            it->msg.type == CC_MSG_SYSTEM || !it->msg.sender_id || strcmp(it->msg.sender_id, uid) == 0)
            continue;
        out.us[out.n++] = it->sort_us;
    }
    cc_timeline_release(tv);
    return out;
}

static void run_event(cc_cs *cs, const char *text, uint64_t sess) {
    char uid[64];
    if (!text || cs->h.session(cs->h.ctx, uid, sizeof uid) != sess) return; /* 上一个会话的事件 */
    ensure_loaded(cs, sess, uid);
    cj_doc *d = cj_read(text, strlen(text), NULL);
    cj_val *v = cj_doc_get_root(d);
    const char *type = jstr(v, "type");
    if (!type) {
        cj_doc_free(d);
        return;
    }
    int kind = cc_ws_event_kind_from(type);
    const char *room = jstr(v, "room_id");
    bool need_sync = false, folders_changed = false, all_rows = false;
    uint32_t sync_bits = CC_CS_SYNC_CHATS;
    char *persist = NULL;   /* 要写回的一行 */
    char *removed = NULL;   /* 要从会话表删除的一行 */
    int fresh = 0;          /* 他人新消息：1 私聊、2 群聊（见 ev_message） */
    read_local rl = {0};    /* 本人已读回执：本地时间线里水位之后的他人消息（快照不在 cs->mu 内取） */
    if (kind == CC_WSE_MESSAGE_READ && cj_is_int(cj_obj_get(v, "unread_count")) && jstr(v, "read_until_at") &&
        jstr(v, "reader_id") && strcmp(jstr(v, "reader_id"), uid) == 0)
        rl = read_local_after(cs, room, uid, cc_db_time_us(jstr(v, "read_until_at")));
    /* 024：正在读（前台、会话区可见）的会话里来的 @ 不计入；在锁外问（上报状态有自己的锁） */
    bool reading = kind == CC_WSE_MESSAGE && room && cs->h.reading && cs->h.reading(cs->h.ctx, room);
    cc_mutex_lock(&cs->mu);
    row *r = row_find(cs, room);
    switch (kind) {
    case CC_WSE_MESSAGE: persist = ev_message(cs, v, &need_sync, &fresh, reading); break;
    case CC_WSE_MESSAGE_READ: {
        const char *reader = jstr(v, "reader_id");
        if (!r || !reader || strcmp(reader, cs->uid) != 0) break; /* 对方已读（双勾）不归列表管 */
        const char *mid = jstr(v, "message_id"), *until = jstr(v, "read_until_at");
        bool to_end = !r->lm_id || (mid && strcmp(mid, r->lm_id) == 0) ||
                      (until && cc_db_time_us(until) >= r->lm_us && r->lm_us);
        cj_val *uc = cj_obj_get(v, "unread_count");
        if (cj_is_int(uc)) { /* 015 FR-024：带 unread_count 时覆盖（列表末条可能已过时，不能按“读到末条”清零） */
            char p[96];
            int64_t u = cj_get_sint(uc);
            /* 计数下界：服务端按它保存的水位（只前进，即所有回执里最大的）数未读，迟到的旧回执也一样，
             * 所以取回执水位与本地已知水位（last_read_at）里较晚的那个 */
            int64_t bound = until ? cc_db_time_us(until) : 0;
            cj_doc *cd = cj_read(r->json, strlen(r->json), NULL);
            const char *cur_lr = jstr(cj_doc_get_root(cd), "last_read_at");
            int64_t cur_us = cur_lr ? cc_db_time_us(cur_lr) : 0;
            cj_doc_free(cd);
            if (cur_us > bound) bound = cur_us;
            /* R8：服务端提交后单独计数，计数之后、回执到达之前又到的新消息本地已 +1，直接覆盖会少计。
             * 本地时间线连续且已追上列表末条时，按它精确数下界之后的他人消息，只数到列表末条：时间线比列表新的那几条
             * 可能稍后由列表自己的 message 事件 +1，也可能是补拉来的、列表永远收不到推送，所以再整表同步一次
             * （同步后到达的 message 事件按末条去重，不会重复计）。数不准且列表末条晚于下界时，先用服务端值再整表同步 */
            if (rl.exact && rl.last_us >= r->lm_us) {
                u = 0;
                for (size_t i = 0; i < rl.n; i++)
                    if (rl.us[i] > bound && (!r->lm_us || rl.us[i] <= r->lm_us)) u++;
                if (rl.last_us > r->lm_us) need_sync = true;
            } else if (until && r->lm_us > bound) {
                need_sync = true;
            }
            snprintf(p, sizeof p, "{\"unread_count\":%lld,\"marked_unread\":false}", (long long)(u < 0 ? 0 : u));
            /* 024：水位推进后 @ 计数随之下降。本地时间线能精确数就按它重算；数不准时不超过未读数，
             * 并整表同步一次让服务端给准数（消息在本地缓存里才能重算） */
            char fm[CC_DB_ID_MAX + 1];
            int64_t mc = row_mention(r, fm, sizeof fm);
            if (mc > 0 && u > 0) {
                if (rl.exact && rl.last_us >= r->lm_us) {
                    int32_t nc = 0;
                    const char *nf = NULL;
                    cc_mention_recount(rl.items, rl.nitems, bound, r->lm_us, &nc, &nf);
                    cj_writer mw;
                    cj_w_init(&mw);
                    cj_w_obj_begin(&mw);
                    cj_w_key(&mw, "unread_mention_count");
                    cj_w_int(&mw, nc);
                    cj_w_key(&mw, "first_unread_mention_message_id");
                    if (nf) cj_w_str(&mw, nf);
                    else cj_w_null(&mw);
                    cj_w_obj_end(&mw);
                    char *mj = cj_w_finish(&mw, NULL);
                    if (mj) row_patch(r, mj);
                    free(mj);
                } else {
                    if (mc > u) {
                        char mp2[96];
                        snprintf(mp2, sizeof mp2, "{\"unread_mention_count\":%lld}", (long long)u);
                        row_patch(r, mp2);
                    }
                    need_sync = true;
                }
            }
            row_patch(r, p);
            persist = dups(room);
        } else if (to_end) { /* 旧服务端没有 unread_count：读到末条才清零 */
            row_patch(r, "{\"unread_count\":0,\"marked_unread\":false}");
            persist = dups(room);
        } else {
            need_sync = true;
        }
        if (persist && mid && until) { /* T083：记下服务端水位（只前进），会话页据此判断进入时是否还要上报 */
            cj_doc *rd = cj_read(r->json, strlen(r->json), NULL);
            const char *cur = jstr(cj_doc_get_root(rd), "last_read_at");
            bool newer = !cur || cc_db_time_us(until) > cc_db_time_us(cur);
            cj_doc_free(rd);
            cj_writer lw;
            cj_w_init(&lw);
            cj_w_obj_begin(&lw);
            cj_w_key(&lw, "last_read_message_id");
            cj_w_str(&lw, mid);
            cj_w_key(&lw, "last_read_at");
            cj_w_str(&lw, until);
            cj_w_obj_end(&lw);
            char *lp = cj_w_finish(&lw, NULL);
            if (newer && lp) row_patch(r, lp);
            free(lp);
        }
        break;
    }
    case CC_WSE_MESSAGE_UPDATE: {
        const char *mid = jstr(v, "message_id");
        if (!r || !mid || !r->lm_id || strcmp(mid, r->lm_id) != 0) break;
        const char *ut = jstr(v, "update_type");
        const char *content = jstr(v, "content");
        if (ut && strcmp(ut, "edited") == 0 && content && !jbool(v, "is_deleted", false)) {
            /* 编辑命中末条：改预览正文并记 is_edited / edited_at（其余字段保留）。末条已删除不改；
             * 行上已有更晚（或相同）的 edited_at 时是晚到的旧编辑，跳过（同时间线 cc_tl_edit_patch） */
            const char *ea = jstr(v, "edited_at");
            int64_t inc = ea ? cc_db_time_us(ea) : 0;
            cj_doc *rd = cj_read(r->json, strlen(r->json), NULL);
            cj_val *lm = cj_obj_get(cj_doc_get_root(rd), "last_message");
            bool stale = !cj_is_obj(lm) || jbool(lm, "is_deleted", false);
            if (!stale && inc > 0) {
                const char *cur = jstr(lm, "edited_at");
                int64_t cu = cur ? cc_db_time_us(cur) : 0;
                stale = cu > 0 && cu >= inc;
            }
            char *lj = !stale ? cj_val_write(lm, NULL) : NULL;
            cj_doc_free(rd);
            if (stale) break;
            cj_writer w;
            cj_w_init(&w);
            cj_w_obj_begin(&w);
            cj_w_key(&w, "content");
            cj_w_str(&w, content);
            cj_w_key(&w, "is_edited");
            cj_w_bool(&w, true);
            if (inc > 0) {
                cj_w_key(&w, "edited_at");
                cj_w_str(&w, ea);
            }
            cj_w_obj_end(&w);
            char *cp = cj_w_finish(&w, NULL);
            char *nl = lj && cp ? jmerge(lj, cp) : NULL;
            if (nl) {
                size_t pl = strlen(nl) + 32;
                char *p = malloc(pl);
                if (p) {
                    snprintf(p, pl, "{\"last_message\":%s}", nl);
                    row_patch(r, p);
                    persist = dups(room);
                }
                free(p);
            }
            free(lj);
            free(cp);
            free(nl);
        } else {
            need_sync = true; /* 删除、撤回：预览由服务端决定（占位、上一条或保留原文） */
        }
        break;
    }
    case CC_WSE_ROOM_HISTORY_CLEARED: {
        if (!r) break;
        if (jbool(v, "retained", false)) { /* 保留原文（特供权益）：以服务端为准 */
            need_sync = true;
            break;
        }
        char *nj = jdrop(r->json, "last_message");
        if (nj && row_set_json(r, nj)) {
            const char *ca = jstr(v, "cleared_at");
            cj_writer w;
            cj_w_init(&w);
            cj_w_obj_begin(&w);
            cj_w_key(&w, "unread_count");
            cj_w_int(&w, 0);
            if (ca) {
                cj_w_key(&w, "history_cleared_at");
                cj_w_str(&w, ca);
            }
            cj_w_obj_end(&w);
            char *p = cj_w_finish(&w, NULL);
            if (p) row_patch(r, p);
            free(p);
            persist = dups(room);
        }
        break;
    }
    case CC_WSE_ROOM_CREATED: need_sync = true; break;
    case CC_WSE_ROOM_UPDATED: {
        if (!r) {
            need_sync = true;
            break;
        }
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        if (jstr(v, "room_name")) {
            cj_w_key(&w, "name");
            cj_w_str(&w, jstr(v, "room_name"));
        }
        static const char *const same[] = { "avatar_url", "description" };
        for (int i = 0; i < 2; i++) {
            cj_val *x = cj_obj_get(v, same[i]);
            if (x && (cj_is_str(x) || cj_is_null(x))) {
                cj_w_key(&w, same[i]);
                cj_w_val(&w, x);
            }
        }
        cj_val *ak = cj_obj_get(v, "avatar_object_key");
        if (ak && (cj_is_str(ak) || cj_is_null(ak))) {
            cj_w_key(&w, "room_avatar_object_key");
            cj_w_val(&w, ak);
        }
        cj_w_obj_end(&w);
        char *p = cj_w_finish(&w, NULL);
        if (p) row_patch(r, p);
        free(p);
        persist = dups(room);
        break;
    }
    case CC_WSE_GROUP_DISSOLVED:
    case CC_WSE_CHAT_DELETED:
        if (r) {
            removed = dups(room);
            row_remove(cs, r);
        }
        break;
    case CC_WSE_GROUP_MEMBER_CHANGED: {
        const char *mid = jstr(v, "member_id"), *ct = jstr(v, "change_type");
        bool self = mid && strcmp(mid, cs->uid) == 0;
        bool self_out = self && ct && (strcmp(ct, "kicked") == 0 || strcmp(ct, "left") == 0);
        bool self_in = self && ct && strcmp(ct, "joined") == 0;
        if (self_out && r) {
            removed = dups(room);
            row_remove(cs, r);
        } else if (self_in || (!r && ct && strcmp(ct, "joined") == 0)) {
            need_sync = true;
        }
        break;
    }
    case CC_WSE_FRIENDSHIP_DELETED:
    case CC_WSE_FRIEND_PROFILE_UPDATED: need_sync = true; break;
    case CC_WSE_MESSAGES_HIDDEN:
        if (r && r->lm_id && in_list(cj_obj_get(v, "message_ids"), r->lm_id)) need_sync = true;
        break;
    case CC_WSE_USER_SETTINGS_UPDATE: {
        if (jbool(v, "room_notifications_reset", false)) need_sync = true;
        cj_val *rr = cj_obj_get(v, "read_receipts_enabled");
        if (cj_is_bool(rr)) cs->receipts_off = !cj_get_bool(rr);
        break;
    }
    case CC_WSE_CHAT_FOLDERS_UPDATE: {
        cj_val *arr = cj_obj_get(v, "folders");
        for (size_t i = 0; cj_is_arr(arr) && i < cj_arr_size(arr); i++)
            if (folder_merge(cs, cj_arr_get(arr, i))) folders_changed = true;
        break;
    }
    case CC_WSE_ROOM_MARKED_UNREAD_UPDATE: {
        cj_val *ids = cj_obj_get(v, "room_ids");
        if (jbool(v, "read_all", false)) {
            for (size_t i = 0; i < cs->n; i++)
                if (cs->rows[i].marked) row_patch(&cs->rows[i], "{\"marked_unread\":false}");
            all_rows = true;
            need_sync = true; /* 未读数以服务端为准 */
            break;
        }
        bool mv = jbool(v, "marked_unread", false);
        for (size_t i = 0; cj_is_arr(ids) && i < cj_arr_size(ids); i++) {
            row *x = row_find(cs, cj_get_str(cj_arr_get(ids, i)));
            if (x && x->marked != mv) row_patch(x, mv ? "{\"marked_unread\":true}" : "{\"marked_unread\":false}");
        }
        all_rows = true;
        break;
    }
    default: break;
    }
    dirty_locked(cs);
    cc_mutex_unlock(&cs->mu);
    cj_doc_free(d);
    if (fresh && cs->h.on_new_message) cs->h.on_new_message(cs->h.ctx, fresh == 2, text, sess);
    if (persist) persist_row(cs, persist);
    if (removed) {
        persist_row(cs, removed); /* 行已不在模型里：从会话表删除 */
        push_rooms(cs);           /* 订阅集合随之更新（不等下次整表同步） */
    }
    if (all_rows) persist_all(cs);
    if (folders_changed) save_chatlist(cs);
    if (need_sync) request_sync(cs, sync_bits, sess);
    free(persist);
    free(removed);
    read_local_free(&rl);
}

/* ---------------------------------------------------------------- 入口 */

void cc_cs_run(cc_cs *cs, int sub, cc_req req, const char *a, const char *b, const char *c, uint64_t sess,
               cc_net_cancel *cancel) {
    if (!cs) return;
    switch (sub) {
    case CC_CS_CMD_SYNC: {
        char uid[64];
        uint64_t cur = cs->h.session(cs->h.ctx, uid, sizeof uid);
        if (!cur || (sess && sess != cur)) {
            if (req) {
                cc_api_result r0;
                memset(&r0, 0, sizeof r0);
                r0.fail = CC_FAIL_UNAUTHORIZED;
                snprintf(r0.message, sizeof r0.message, "未登录");
                cs->h.emit_fail(cs->h.ctx, req, &r0, NULL);
            }
            return;
        }
        ensure_loaded(cs, cur, uid);
        run_sync(cs, req, b, cur, cancel);
        break;
    }
    case CC_CS_CMD_OP: run_op(cs, req, a, b, c, cancel); break;
    case CC_CS_CMD_EVENT: run_event(cs, a, sess); break;
    default: break;
    }
}

int cc_cs_load_cached(cc_cs *cs, uint64_t sess, size_t *count, uint64_t *gen) {
    if (count) *count = 0;
    if (gen) *gen = 0;
    char uid[64];
    if (!cs || !sess || cs->h.session(cs->h.ctx, uid, sizeof uid) != sess) return CC_ERR_CLOSED;
    ensure_loaded(cs, sess, uid);
    uint64_t g = publish_now(cs, count);
    if (gen) *gen = g;
    return 0;
}

int cc_cs_settings(cc_cs *cs, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    if (!cs || !buf || !cap) return CC_ERR_INVALID;
    cc_mutex_lock(&cs->mu);
    int rc = 0;
    if (cs->settings) {
        size_t n = strlen(cs->settings);
        if (n < cap) {
            memcpy(buf, cs->settings, n + 1);
            rc = (int)n;
        } else {
            rc = CC_ERR_TOO_BIG;
        }
    }
    cc_mutex_unlock(&cs->mu);
    return rc;
}

void cc_cs_op_cancelled(cc_cs *cs, const char *b) {
    int kind = 0, value = 0;
    unsigned long long seq = 0, osess = 0;
    if (!cs || !b || sscanf(b, "%d:%llu:%d:%llu", &kind, &seq, &value, &osess) != 4) return;
    cc_mutex_lock(&cs->mu);
    op_drop(cs, seq);
    dirty_locked(cs);
    cc_mutex_unlock(&cs->mu);
}

/* ---------------------------------------------------------------- 测试用 */

bool cc_cs_test_idle(cc_cs *cs, int ms) {
    if (!cs) return true;
    uint64_t end = cc_now_ms() + (uint64_t)ms;
    cc_mutex_lock(&cs->mu);
    while (cs->done_seq != cs->dirty_seq && cc_now_ms() < end) cc_cond_timedwait(&cs->cv, &cs->mu, 20);
    bool idle = cs->done_seq == cs->dirty_seq;
    cc_mutex_unlock(&cs->mu);
    return idle;
}

size_t cc_cs_test_ops(cc_cs *cs) {
    size_t n = 0;
    if (!cs) return 0;
    cc_mutex_lock(&cs->mu);
    for (op *o = cs->ops; o; o = o->next) n++;
    cc_mutex_unlock(&cs->mu);
    return n;
}

uint64_t cc_cs_test_publishes(cc_cs *cs) {
    if (!cs) return 0;
    cc_mutex_lock(&cs->mu);
    uint64_t n = cs->publishes;
    cc_mutex_unlock(&cs->mu);
    return n;
}

/* ---------------------------------------------------------------- 消息运行模式（T081 用） */

/* message_runtime 里的一项：等于 yes 为 1，等于 no 为 0，其余（没拉到、不认识）-1 */
static int runtime_flag(cc_cs *cs, const char *key, const char *yes, const char *no) {
    if (!cs) return -1;
    cc_mutex_lock(&cs->mu);
    cj_doc *d = cs->loaded && cs->settings ? cj_read(cs->settings, strlen(cs->settings), NULL) : NULL;
    cc_mutex_unlock(&cs->mu);
    const char *mode = jstr(cj_obj_get(cj_doc_get_root(d), "message_runtime"), key);
    int v = !mode ? -1 : strcmp(mode, yes) == 0 ? 1 : strcmp(mode, no) == 0 ? 0 : -1;
    cj_doc_free(d);
    return v;
}

int cc_cs_relay_only(cc_cs *cs) { return runtime_flag(cs, "server_storage_mode", "relay_only", "persist"); }

int cc_cs_e2ee(cc_cs *cs) { return runtime_flag(cs, "content_audit_mode", "e2ee", "plaintext"); }

int64_t cc_cs_room_lm(cc_cs *cs, const char *room) {
    if (!cs || !room) return 0;
    cc_mutex_lock(&cs->mu);
    row *r = cs->loaded ? row_find(cs, room) : NULL;
    int64_t us = r ? r->lm_us : 0;
    cc_mutex_unlock(&cs->mu);
    return us;
}

void cc_cs_changed(cc_cs *cs) {
    if (!cs) return;
    cc_mutex_lock(&cs->mu);
    if (cs->loaded) dirty_locked(cs);
    cc_mutex_unlock(&cs->mu);
}

/* ---------------------------------------------------------------- T083 已读 */

/* 时间线快照里最新一条已确认（非本地 ID、已送达）、未删除的消息 ID（malloc）；没有为 NULL */
static char *latest_confirmed(cc_cs *cs, const char *room) {
    cc_snap_hub *hub = cs->h.hub ? cs->h.hub(cs->h.ctx) : NULL;
    const cc_timeline_view *tv = hub ? cc_snap_timeline_acquire(hub, room) : NULL;
    char *out = NULL;
    for (size_t i = tv ? tv->count : 0; i-- > 0 && !out;) {
        const cc_timeline_item *it = &tv->items[i];
        const char *id = it->msg.id;
        if (it->delivery != CC_DELIVERY_SENT || !id || !id_ok(id) || it->msg.is_deleted ||
            strncmp(id, CC_DB_LOCAL_PREFIX, strlen(CC_DB_LOCAL_PREFIX)) == 0)
            continue;
        out = dups(id);
    }
    cc_timeline_release(tv);
    return out;
}

cc_req cc_cs_mark_read(cc_cs *cs, const char *room) {
    if (!cs || !id_ok(room)) return 0;
    uint64_t sess = cs->h.session(cs->h.ctx, NULL, 0);
    cc_mutex_lock(&cs->mu);
    row *r = cs->loaded && cs->sess == sess ? row_find(cs, room) : NULL;
    if (!r) {
        cc_mutex_unlock(&cs->mu);
        return 0;
    }
    /* 界面看到的未读：基线叠加未完成的操作 */
    int32_t unread = r->unread;
    for (op *o = cs->ops; o; o = o->next)
        if (o->kind == CC_CS_OP_READ_ALL || (o->kind == CC_CS_OP_READ && o->id && strcmp(o->id, room) == 0)) unread = 0;
    char *lm = unread > 0 && r->lm_id && id_ok(r->lm_id) ? dups(r->lm_id) : NULL;
    cc_mutex_unlock(&cs->mu);
    if (lm && strncmp(lm, CC_DB_LOCAL_PREFIX, strlen(CC_DB_LOCAL_PREFIX)) == 0) {
        /* 末条是本机还没确认的待发消息（T082 本地 ID，服务端不认识）：改取时间线里最新一条已确认的；没打开或没有就不上报 */
        free(lm);
        lm = latest_confirmed(cs, room);
    }
    /* 有未读：读到末条（服务端顺带清标记）；否则取消标记（没标也无害，服务端幂等） */
    cc_req req = lm ? cc_cs_op(cs, CC_CS_OP_READ, room, 0, lm) : cc_cs_op(cs, CC_CS_OP_UNREAD, room, 0, NULL);
    free(lm);
    return req;
}

void cc_cs_read_applied(cc_cs *cs, uint64_t sess, const char *room, const char *msg_id, int64_t sort_us) {
    if (!cs || !room || !msg_id) return;
    char uid[64] = {0};
    read_local rl = {0};
    /* 锁外读本地时间线快照：若权威连续时间线覆盖到 sort_us 且之后已无他人/非系统/未删除消息，也算读到末尾 */
    if (cs->h.session && cs->h.session(cs->h.ctx, uid, sizeof uid) == sess && uid[0])
        rl = read_local_after(cs, room, uid, sort_us);
    bool changed = false;
    cc_mutex_lock(&cs->mu);
    row *r = cs->loaded && cs->sess == sess ? row_find(cs, room) : NULL;
    if (r) {
        bool to_end = !r->lm_id || strcmp(r->lm_id, msg_id) == 0 || (r->lm_us && sort_us >= r->lm_us) ||
                      (rl.exact && rl.last_us >= r->lm_us && rl.n == 0);
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "marked_unread");
        cj_w_bool(&w, false);
        if (to_end) {
            cj_w_key(&w, "unread_count");
            cj_w_int(&w, 0);
            cj_w_key(&w, "last_read_message_id");
            cj_w_str(&w, msg_id);
        }
        cj_w_obj_end(&w);
        char *p = cj_w_finish(&w, NULL);
        if (p && (r->marked || to_end)) changed = row_patch(r, p);
        free(p);
        if (changed) dirty_locked(cs);
    }
    cc_mutex_unlock(&cs->mu);
    read_local_free(&rl);
    if (changed) persist_row(cs, room);
}
