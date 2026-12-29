/* bridge：我的贴纸包与可添加的贴纸包（022 T034）。规则见 bridge.h “贴纸包”一节。 */
#include "bridge_internal.h"

#define SP_CMDS_MAX 8
#define SP_BUF_START ((size_t)64 << 10)
#define SP_BUF_MAX ((size_t)16 << 20)
#define SP_KW_MAX 256

typedef struct { char id[64], name[96], desc[200], icon[257]; } cat_row;

struct br_stkpk {
    /* 我的贴纸包：JSON 文档持有全部字符串，包与贴纸数组指向文档里 */
    jl_doc *doc;
    bridge_pack *packs;
    bridge_pack_item *items;
    int npacks;
    int *first;          /* 每个包的第一个贴纸在 items 里的下标 */
    bool dirty;          /* 需要重取（初始、事件） */
    bool server;         /* 缓存来源是服务端 */
    int state;           /* BRIDGE_PK_* */
    cc_req load_req;
    /* 目录 */
    cat_row *cat;
    bridge_pack *catp;
    int ncat;
    int cstate;
    cc_req cat_req;
    char kw[SP_KW_MAX + 1];
    bool cat_asked;
    /* 添加 / 移除 */
    struct { cc_req req; char pack[64]; bool add; } cmds[SP_CMDS_MAX];
    int ncmds;
};

static struct br_stkpk *sp(bridge *b) {
    if (!b->stkpk) {
        b->stkpk = calloc(1, sizeof *b->stkpk);
        if (b->stkpk) b->stkpk->dirty = true;
    }
    return b->stkpk;
}

static void drop_my(struct br_stkpk *s) {
    jl_free(s->doc);
    free(s->packs);
    free(s->items);
    free(s->first);
    s->doc = NULL;
    s->packs = NULL;
    s->items = NULL;
    s->first = NULL;
    s->npacks = 0;
}

static void drop_cat(struct br_stkpk *s) {
    free(s->cat);
    free(s->catp);
    s->cat = NULL;
    s->catp = NULL;
    s->ncat = 0;
}

void br_stkpk_reset(bridge *b) {
    struct br_stkpk *s = b ? b->stkpk : NULL;
    if (!s) return;
    drop_my(s);
    drop_cat(s);
    memset(s, 0, sizeof *s);
    s->dirty = true;
}

void br_stkpk_free(bridge *b) {
    if (!b || !b->stkpk) return;
    drop_my(b->stkpk);
    drop_cat(b->stkpk);
    free(b->stkpk);
    b->stkpk = NULL;
}

bool bridge_packs_supported(const bridge *b) { return b && b->src.sticker_packs_get && b->src.sticker_packs_load; }

/* 读核心的缓存并解析；成功返回 true。失败（没登录等）保留旧的 */
static bool refresh(bridge *b, struct br_stkpk *s) {
    if (!b->src.sticker_packs_get) return false;
    size_t cap = SP_BUF_START;
    char *buf = NULL;
    int n = 0;
    for (;;) {
        char *nb = realloc(buf, cap);
        if (!nb) { free(buf); return false; }
        buf = nb;
        n = b->src.sticker_packs_get(b->src.core, buf, cap);
        if (n >= 0 || cap >= SP_BUF_MAX) break;
        cap *= 4;
    }
    if (n <= 0) { free(buf); return false; }
    jl_doc *d = jl_parse(buf, (size_t)n, NULL, 0);
    free(buf);
    const jl_val *root = jl_root(d);
    if (!root || root->type != JL_OBJ) { jl_free(d); return false; }
    const jl_val *pa = jl_get(root, "packs");
    int np = (int)jl_count(pa);
    if (np > BRIDGE_PACKS_MAX) np = BRIDGE_PACKS_MAX;
    int ni = 0;
    for (int i = 0; i < np; i++) ni += (int)jl_count(jl_get(jl_at(pa, (size_t)i), "items"));
    bridge_pack *packs = calloc((size_t)np + 1, sizeof *packs);
    bridge_pack_item *items = calloc((size_t)ni + 1, sizeof *items);
    int *first = calloc((size_t)np + 1, sizeof *first);
    if (!packs || !items || !first) { free(packs); free(items); free(first); jl_free(d); return false; }
    int k = 0;
    for (int i = 0; i < np; i++) {
        const jl_val *p = jl_at(pa, (size_t)i), *ia = jl_get(p, "items");
        const char *id = jl_str(p, "id");
        packs[i].id = br_nz(id) ? id : "";
        packs[i].name = br_nz(jl_str(p, "name")) ? jl_str(p, "name") : packs[i].id;
        packs[i].desc = br_nz(jl_str(p, "description")) ? jl_str(p, "description") : "";
        packs[i].icon = br_nz(jl_str(p, "icon_object_key")) ? jl_str(p, "icon_object_key") : "";
        packs[i].added = true;
        first[i] = k;
        for (size_t j = 0; j < jl_count(ia); j++) {
            const jl_val *it = jl_at(ia, j);
            items[k].id = br_nz(jl_str(it, "id")) ? jl_str(it, "id") : "";
            items[k].name = br_nz(jl_str(it, "name")) ? jl_str(it, "name") : "";
            items[k].key = br_nz(jl_str(it, "image_object_key")) ? jl_str(it, "image_object_key") : "";
            k++;
        }
        packs[i].count = k - first[i];
    }
    const char *src = jl_str(root, "source");
    bool server = src && strcmp(src, "server") == 0;
    drop_my(s);
    s->doc = d;
    s->packs = packs;
    s->items = items;
    s->first = first;
    s->npacks = np;
    s->server = server;
    return true;
}

static void sync_my(bridge *b, struct br_stkpk *s) {
    if (!s->dirty) return;
    s->dirty = false;
    refresh(b, s);
    if (s->server && s->state != BRIDGE_PK_LOADING) s->state = BRIDGE_PK_READY;
}

void bridge_packs_ensure(bridge *b) {
    struct br_stkpk *s = b ? sp(b) : NULL;
    if (!s || !bridge_packs_supported(b)) return;
    sync_my(b, s);
    if (s->load_req || (s->server && s->state == BRIDGE_PK_READY)) return;
    cc_req r = b->src.sticker_packs_load(b->src.core);
    if (r) {
        s->load_req = r;
        s->state = BRIDGE_PK_LOADING;
    } else s->state = BRIDGE_PK_FAILED;
}

int bridge_packs_state(const bridge *b) { return b && b->stkpk ? b->stkpk->state : BRIDGE_PK_IDLE; }

int bridge_my_packs(bridge *b, const bridge_pack **out) {
    struct br_stkpk *s = b ? sp(b) : NULL;
    if (!s) return 0;
    sync_my(b, s);
    if (out) *out = s->packs;
    return s->npacks;
}

const bridge_pack_item *bridge_pack_items(bridge *b, int i) {
    struct br_stkpk *s = b ? sp(b) : NULL;
    if (!s) return NULL;
    sync_my(b, s);
    return i >= 0 && i < s->npacks ? s->items + s->first[i] : NULL;
}

bool bridge_pack_has_item(bridge *b, const char *pack_id, const char *item_id, const bridge_pack_item **it) {
    struct br_stkpk *s = b && br_nz(pack_id) && br_nz(item_id) ? sp(b) : NULL;
    if (!s) return false;
    sync_my(b, s);
    for (int i = 0; i < s->npacks; i++) {
        if (strcmp(s->packs[i].id, pack_id) != 0) continue;
        for (int j = 0; j < s->packs[i].count; j++) {
            const bridge_pack_item *c = &s->items[s->first[i] + j];
            if (strcmp(c->id, item_id) != 0) continue;
            if (!c->key[0]) return false;   /* 没有原图不能发 */
            if (it) *it = c;
            return true;
        }
    }
    return false;
}

/* ---------------------------------------------------------------- 目录 */

static void trim_kw(const char *in, char *out) {
    out[0] = 0;
    if (!in) return;
    while (*in == ' ' || *in == '\t' || *in == '\n' || *in == '\r') in++;
    size_t n = strlen(in);
    while (n && (in[n - 1] == ' ' || in[n - 1] == '\t' || in[n - 1] == '\n' || in[n - 1] == '\r')) n--;
    if (n > SP_KW_MAX) {   /* 超长截到字符边界 */
        n = SP_KW_MAX;
        while (n && ((unsigned char)in[n] & 0xC0) == 0x80) n--;
    }
    memcpy(out, in, n);
    out[n] = 0;
}

void bridge_catalog_query(bridge *b, const char *keyword, bool force) {
    struct br_stkpk *s = b ? sp(b) : NULL;
    if (!s || !b->src.sticker_packs_available) return;
    char kw[SP_KW_MAX + 1];
    trim_kw(keyword, kw);
    if (!force && s->cat_asked && strcmp(kw, s->kw) == 0 && s->cstate != BRIDGE_PK_FAILED) return;
    cc_req r = kw[0] && b->src.sticker_packs_search ? b->src.sticker_packs_search(b->src.core, kw) : b->src.sticker_packs_available(b->src.core);
    s->cat_asked = true;
    snprintf(s->kw, sizeof s->kw, "%s", kw);   /* kw 只有前面部分初始化，整块 memcpy 会读未初始化字节 */
    if (s->cat_req && b->src.cancel) b->src.cancel(b->src.core, s->cat_req);
    s->cat_req = r;
    s->cstate = r ? BRIDGE_PK_LOADING : BRIDGE_PK_FAILED;
    if (!r) drop_cat(s);
}

int bridge_catalog_state(const bridge *b) { return b && b->stkpk ? b->stkpk->cstate : BRIDGE_PK_IDLE; }

int bridge_catalog(bridge *b, const bridge_pack **out) {
    struct br_stkpk *s = b ? sp(b) : NULL;
    if (!s) return 0;
    sync_my(b, s);
    for (int i = 0; i < s->ncat; i++) {   /* added 按我的贴纸包算 */
        s->catp[i].added = false;
        for (int j = 0; j < s->npacks && !s->catp[i].added; j++) s->catp[i].added = strcmp(s->packs[j].id, s->cat[i].id) == 0;
    }
    if (out) *out = s->catp;
    return s->ncat;
}

static void catalog_done(struct br_stkpk *s, const char *payload) {
    drop_cat(s);
    jl_doc *d = payload && payload[0] ? jl_parse(payload, strlen(payload), NULL, 0) : NULL;
    const jl_val *pa = jl_get(jl_root(d), "packs");
    int n = (int)jl_count(pa);
    if (n > BRIDGE_PACKS_MAX) n = BRIDGE_PACKS_MAX;
    s->cat = calloc((size_t)n + 1, sizeof *s->cat);
    s->catp = calloc((size_t)n + 1, sizeof *s->catp);
    if (!s->cat || !s->catp) {
        drop_cat(s);
        jl_free(d);
        s->cstate = BRIDGE_PK_FAILED;
        return;
    }
    for (int i = 0; i < n; i++) {
        const jl_val *p = jl_at(pa, (size_t)i);
        const char *id = jl_str(p, "id");
        if (!br_nz(id)) continue;
        cat_row *r = &s->cat[s->ncat];
        snprintf(r->id, sizeof r->id, "%s", id);
        br_copy_utf8(r->name, sizeof r->name, br_nz(jl_str(p, "name")) ? jl_str(p, "name") : id);
        br_copy_utf8(r->desc, sizeof r->desc, jl_str(p, "description"));
        snprintf(r->icon, sizeof r->icon, "%s", br_nz(jl_str(p, "icon_object_key")) ? jl_str(p, "icon_object_key") : "");
        bridge_pack *q = &s->catp[s->ncat];
        q->id = r->id;
        q->name = r->name;
        q->desc = r->desc;
        q->icon = r->icon;
        q->count = -1;
        s->ncat++;
    }
    jl_free(d);
    s->cstate = BRIDGE_PK_READY;
}

/* ---------------------------------------------------------------- 添加 / 移除 */

bool bridge_pack_busy(const bridge *b, const char *pack_id) {
    const struct br_stkpk *s = b ? b->stkpk : NULL;
    for (int i = 0; s && pack_id && i < s->ncmds; i++)
        if (strcmp(s->cmds[i].pack, pack_id) == 0) return true;
    return false;
}

bool bridge_pack_set(bridge *b, const char *pack_id, bool add) {
    struct br_stkpk *s = b && br_nz(pack_id) && strlen(pack_id) < sizeof s->cmds[0].pack ? sp(b) : NULL;
    if (!s || bridge_pack_busy(b, pack_id) || s->ncmds >= SP_CMDS_MAX) return false;
    cc_req r = add ? (b->src.sticker_pack_add ? b->src.sticker_pack_add(b->src.core, pack_id) : 0)
                   : (b->src.sticker_pack_remove ? b->src.sticker_pack_remove(b->src.core, pack_id) : 0);
    if (!r) return false;
    s->cmds[s->ncmds].req = r;
    s->cmds[s->ncmds].add = add;
    snprintf(s->cmds[s->ncmds++].pack, sizeof s->cmds[0].pack, "%s", pack_id);
    return true;
}

bool br_stkpk_on_event(bridge *b, const cc_event *ev) {
    struct br_stkpk *s = b->stkpk;
    if (!s) return false;
    if (!ev->req) {
        if (ev->kind == CC_EV_STICKER_PACKS) s->dirty = true;
        return false;
    }
    if (ev->kind != CC_EV_DONE && ev->kind != CC_EV_FAILED) return false;
    if (ev->req == s->load_req) {
        s->load_req = 0;
        s->dirty = true;
        if (ev->kind == CC_EV_DONE) s->state = BRIDGE_PK_READY;
        else {
            jl_doc *d = ev->payload_json && ev->payload_json[0] ? jl_parse(ev->payload_json, strlen(ev->payload_json), NULL, 0) : NULL;
            s->state = (int)jl_num(jl_root(d), "fail", 0) == CC_FAIL_CANCELLED ? BRIDGE_PK_IDLE : BRIDGE_PK_FAILED;
            jl_free(d);
        }
        return true;
    }
    if (ev->req == s->cat_req) {
        s->cat_req = 0;
        if (ev->kind == CC_EV_DONE) catalog_done(s, ev->payload_json);
        else {
            drop_cat(s);
            s->cstate = BRIDGE_PK_FAILED;
        }
        return true;
    }
    for (int i = 0; i < s->ncmds; i++) {
        if (s->cmds[i].req != ev->req) continue;
        bool add = s->cmds[i].add;
        memmove(&s->cmds[i], &s->cmds[i + 1], sizeof s->cmds[0] * (size_t)(s->ncmds - i - 1));
        s->ncmds--;
        s->dirty = true;
        if (ev->kind == CC_EV_FAILED) {
            jl_doc *d = ev->payload_json && ev->payload_json[0] ? jl_parse(ev->payload_json, strlen(ev->payload_json), NULL, 0) : NULL;
            const jl_val *o = jl_root(d);
            bridge_op_result r;
            memset(&r, 0, sizeof r);
            r.op = BRIDGE_OP_STKPACK;
            r.req = ev->req;
            r.total = 1;
            r.fail = d ? (int)jl_num(o, "fail", CC_FAIL_UNKNOWN) : CC_FAIL_UNKNOWN;
            r.http_status = (int)jl_num(o, "status", 0);
            r.code = (int)jl_num(o, "code", 0);
            snprintf(r.reason, sizeof r.reason, "%s", add ? "add" : "remove");
            r.status = r.fail == CC_FAIL_CANCELLED ? BRIDGE_RES_CANCELLED : BRIDGE_RES_FAILED;
            jl_free(d);
            if (r.status == BRIDGE_RES_FAILED) br_push_result(b, &r);
        }
        return true;
    }
    return false;
}
