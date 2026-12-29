/* bridge：好友、申请、黑名单、我的二维码、举报（022 T040）。接口说明见 bridge_friends.h。 */
#include "bridge_friends.h"
#include "bridge_internal.h"

#define FR_OPS_MAX 24
#define FR_RESULTS_MAX 16
#define FR_SEARCH_LIMIT 20
enum { LD_FRIENDS, LD_REQS, LD_BLOCKED, LD_QR, LD_SEARCH, LD_N };

struct br_friends {
    bool ensured;                   /* 本账号已自动取过好友与申请 */
    struct { int state; cc_req req; bool dirty; bool after_done; bool truncated; jl_doc *doc; } ld[LD_N];
    vm_friends fv;
    vm_user *fitems;
    vm_freqs rv;
    vm_freq *rin, *rout, *rhist;
    vm_blocked bv;
    vm_user *bitems;
    int64_t *bms;
    vm_search sv;
    vm_user *sitems;
    signed char *sfr;
    vm_my_qr qv;
    struct { cc_req req; int op; char key[257]; char name[128]; } ops[FR_OPS_MAX];
    int nops;
    bridge_fr_result res[FR_RESULTS_MAX];
    int nres;
    signed char withdraw_cached;    /* -1 未缓存/需重读，0 禁止，1 允许 */
    bool withdraw_forced_off;       /* 收到服务端 403 拒绝撤回后立即在本地隐藏按钮，直到下次通用设置刷新 */
};

/* ------------------------------------------------------------------ 真实核心的回调表 */
static cc_req c_friends_load(void *c) { return cc_friends_load(c); }
static int c_friends_get(void *c, char *buf, size_t cap) { return cc_friends_get(c, buf, cap); }
static cc_req c_user_search(void *c, const char *kw, int limit) { return cc_user_search(c, kw, limit); }
static cc_req c_requests_load(void *c) { return cc_friend_requests_load(c); }
static int c_requests_get(void *c, char *buf, size_t cap) { return cc_friend_requests_get(c, buf, cap); }
static int c_requests_pending(void *c) { return cc_friend_requests_pending(c); }
static cc_req c_request_send(void *c, const char *uid, const char *msg) { return cc_friend_request_send(c, uid, msg); }
static cc_req c_request_respond(void *c, const char *rid, bool accept) { return cc_friend_request_respond(c, rid, accept); }
static cc_req c_request_withdraw(void *c, const char *rid) { return cc_friend_request_withdraw(c, rid); }
static cc_req c_remark_set(void *c, const char *uid, const char *remark) { return cc_friend_remark_set(c, uid, remark); }
static cc_req c_friend_delete(void *c, const char *uid) { return cc_friend_delete(c, uid); }
static cc_req c_friend_chat(void *c, const char *uid) { return cc_friend_chat(c, uid); }
static cc_req c_blocked_load(void *c) { return cc_blocked_load(c); }
static int c_blocked_get(void *c, char *buf, size_t cap) { return cc_blocked_get(c, buf, cap); }
static cc_req c_user_block(void *c, const char *uid, bool block) { return cc_user_block(c, uid, block); }
static cc_req c_my_qr_load(void *c, bool reset) { return cc_my_qr_load(c, reset); }
static int c_my_qr_get(void *c, char *buf, size_t cap) { return cc_my_qr_get(c, buf, cap); }
static cc_req c_report_submit(void *c, const cc_report_in *in) { return cc_report_submit(c, in); }
static cc_req c_qr_card_load(void *c, const char *token) { return cc_qr_card_load(c, token); }
/* 通用设置原文里的 friend_request_withdraw_enabled（核心只给原文） */
static int c_withdraw_enabled(void *c) {
    size_t cap = 64 * 1024;
    char *buf = malloc(cap);
    if (!buf) return -1;
    int len = cc_chat_general_settings(c, buf, cap);
    int r = -1;
    if (len > 0) {
        jl_doc *d = jl_parse(buf, (size_t)len, NULL, 0);
        const jl_val *root = d ? jl_root(d) : NULL;
        const jl_val *data = root ? jl_get(root, "data") : NULL;   /* 原文可能带信封 */
        const jl_val *v = root ? jl_get(root, "friend_request_withdraw_enabled") : NULL;
        if (!v && data) v = jl_get(data, "friend_request_withdraw_enabled");
        /* 仅显式确认允许（或旧版服务端有合法设置根对象但未下发该字段）时返回 1；未拉到设置返回 -1 */
        r = v && v->type == JL_BOOL ? (v->b ? 1 : 0) : root ? 1 : -1;
        jl_free(d);
    }
    free(buf);
    return r;
}
const bridge_friend_ops bridge_friend_core_ops = {
    c_friends_load, c_friends_get, c_user_search, c_requests_load, c_requests_get, c_requests_pending, c_request_send,
    c_request_respond, c_request_withdraw, c_remark_set, c_friend_delete, c_friend_chat, c_blocked_load, c_blocked_get,
    c_user_block, c_my_qr_load, c_my_qr_get, c_report_submit, c_qr_card_load, c_withdraw_enabled,
};

/* ------------------------------------------------------------------ 状态 */
static const bridge_friend_ops *ops_of(const bridge *b) { return b ? b->src.friends : NULL; }
static struct br_friends *fr_of(bridge *b) {
    if (!b->fr) {
        b->fr = calloc(1, sizeof *b->fr);
        if (b->fr) b->fr->withdraw_cached = -1;
    }
    return b->fr;
}

bool bridge_friends_supported(const bridge *b) {
    const bridge_friend_ops *o = ops_of(b);
    return o && o->friends_load && o->friends_get && o->requests_load && o->requests_get;
}

/* 替换下来的视图：文档与数组延迟释放（本帧已拿到的指针在帧末绘制时仍有效） */
static void bury_view(bridge *b, int what) {
    struct br_friends *f = b->fr;
    br_bury(b, GV_DOC, f->ld[what].doc);
    f->ld[what].doc = NULL;
    switch (what) {
    case LD_FRIENDS:
        br_bury(b, GV_MEM, f->fitems);
        f->fitems = NULL;
        f->fv.items = NULL;
        f->fv.count = 0;
        break;
    case LD_REQS:
        br_bury(b, GV_MEM, f->rin);
        br_bury(b, GV_MEM, f->rout);
        br_bury(b, GV_MEM, f->rhist);
        f->rin = f->rout = f->rhist = NULL;
        f->rv.incoming = f->rv.outgoing = f->rv.history = NULL;
        f->rv.nin = f->rv.nout = f->rv.nhist = 0;
        break;
    case LD_BLOCKED:
        br_bury(b, GV_MEM, f->bitems);
        br_bury(b, GV_MEM, f->bms);
        f->bitems = NULL;
        f->bms = NULL;
        f->bv.items = NULL;
        f->bv.blocked_ms = NULL;
        f->bv.count = 0;
        break;
    case LD_QR:
        f->qv.content = f->qv.url = NULL;
        break;
    case LD_SEARCH:
        br_bury(b, GV_MEM, f->sitems);
        br_bury(b, GV_MEM, f->sfr);
        f->sitems = NULL;
        f->sfr = NULL;
        f->sv.items = NULL;
        f->sv.is_friend = NULL;
        f->sv.count = 0;
        break;
    }
}

/* 复制核心缓存 JSON：放不下时换大缓冲区再取（16 KB 起每次 ×8，最多 8 MB）；没有或失败为 NULL */
static jl_doc *get_doc(bridge *b, int what) {
    const bridge_friend_ops *o = ops_of(b);
    int (*get)(void *, char *, size_t) = what == LD_FRIENDS ? o->friends_get : what == LD_REQS ? o->requests_get
                                       : what == LD_BLOCKED ? o->blocked_get : what == LD_QR ? o->my_qr_get : NULL;
    if (!get) return NULL;
    size_t cap = 16384;
    for (int tries = 0; tries < 4; tries++, cap *= 8) {
        char *buf = malloc(cap);
        if (!buf) return NULL;
        buf[0] = 0;
        int rc = get(b->src.core, buf, cap);
        if (rc > 0) {
            jl_doc *d = jl_parse(buf, (size_t)rc, NULL, 0);
            free(buf);
            return d;
        }
        free(buf);
        if (rc != CC_ERR_TOO_BIG) return NULL;
    }
    return NULL;
}

static const char *nzs(const jl_val *o, const char *k) {
    const char *s = jl_str(o, k);
    return br_nz(s) ? s : NULL;
}
static void parse_user(const jl_val *o, vm_user *u) {
    memset(u, 0, sizeof *u);
    u->user_id = nzs(o, "user_id");
    u->username = nzs(o, "username");
    u->nickname = nzs(o, "nickname");
    u->remark = nzs(o, "remark");
    u->signature = nzs(o, "signature");
    u->display_name = br_first_nz(nzs(o, "display_name"), br_first_nz(u->remark, u->nickname, u->username), u->user_id);
    u->account_deleted = jl_bool(o, "account_deleted", false);
    u->av = br_av_from_id(u->user_id);
    /* 核心的好友、搜索、申请、黑名单项都是 snake_case（黑名单只有 avatar_url）；字符串指向文档，同其它字段 */
    u->avs = bridge_avsrc(CC_IMAGE_USER_AVATAR, u->user_id, jl_str(o, "avatar_object_key"), jl_str(o, "avatar_url"));
}

/* 显示名排序：按折叠后的码点比较（不分大小写），相同再按 user_id */
static int cmp_cp(const char *a, const char *b2) {
    const unsigned char *x = (const unsigned char *)(a ? a : ""), *y = (const unsigned char *)(b2 ? b2 : "");
    int nx = (int)strlen((const char *)x), ny = (int)strlen((const char *)y);
    int i = 0, j = 0;
    while (i < nx && j < ny) {
        int la, lb;
        uint32_t ca = bridge_fold_cp(br_utf8_next(x + i, nx - i, &la)), cb = bridge_fold_cp(br_utf8_next(y + j, ny - j, &lb));
        if (ca != cb) return ca < cb ? -1 : 1;
        i += la;
        j += lb;
    }
    return (i < nx) - (j < ny);
}
static int cmp_user(const void *pa, const void *pb) {
    const vm_user *a = pa, *b2 = pb;
    int c = cmp_cp(a->display_name, b2->display_name);
    return c ? c : cmp_cp(a->user_id, b2->user_id);
}

static int freq_status(const char *s) {
    if (!s || !strcmp(s, "pending")) return VM_FREQ_PENDING;
    if (!strcmp(s, "accepted")) return VM_FREQ_ACCEPTED;
    if (!strcmp(s, "declined") || !strcmp(s, "rejected")) return VM_FREQ_DECLINED;
    if (!strcmp(s, "withdrawn")) return VM_FREQ_WITHDRAWN;
    return VM_FREQ_OTHER;
}
static int parse_reqs(const jl_val *arr, vm_freq **out) {
    size_t n = jl_count(arr);
    *out = n ? calloc(n, sizeof(vm_freq)) : NULL;
    int k = 0;
    for (size_t i = 0; *out && i < n; i++) {
        const jl_val *o = jl_at(arr, i);
        const char *id = nzs(o, "id");
        const jl_val *u = jl_get(o, "user");
        if (!id || !u) continue;   /* 缺 id / 对方的跳过（没法处理） */
        vm_freq *r = &(*out)[k++];
        r->id = id;
        r->message = nzs(o, "message");
        r->status = freq_status(jl_str(o, "status"));
        r->created_ms = br_iso_to_ms(jl_str(o, "created_at"));
        r->responded_ms = br_iso_to_ms(jl_str(o, "responded_at"));
        r->is_incoming = jl_bool(o, "is_incoming", false);
        parse_user(u, &r->user);
    }
    return k;
}

static int *state_of(struct br_friends *f, int w) {
    return w == LD_FRIENDS ? &f->fv.state : w == LD_REQS ? &f->rv.state : w == LD_BLOCKED ? &f->bv.state
         : w == LD_QR ? &f->qv.state : &f->sv.state;
}
static void rebuild(bridge *b, int what, bool after_done) {
    struct br_friends *f = b->fr;
    jl_doc *d = get_doc(b, what);
    const jl_val *root = jl_root(d);
    if (!root) {   /* 没有数据（核心清空、没加载过）：不当成空表，保留状态 */
        jl_free(d);
        int *st = state_of(f, what);
        if (after_done && *st != VM_LOAD_READY) *st = VM_LOAD_FAILED;   /* 加载成功了却读不出缓存：给失败态与重试，不一直转圈 */
        return;
    }
    bury_view(b, what);
    f->ld[what].doc = d;
    if (what != LD_QR) f->ld[what].truncated = jl_bool(root, "truncated", false);   /* 缓存里的标记（登录载入、WS 推来的也算） */
    if (what == LD_FRIENDS) {
        const jl_val *items = jl_get(root, "items");
        size_t n = jl_count(items);
        f->fitems = n ? calloc(n, sizeof(vm_user)) : NULL;
        int k = 0;
        for (size_t i = 0; f->fitems && i < n; i++) {
            vm_user u;
            parse_user(jl_at(items, i), &u);
            if (u.user_id) f->fitems[k++] = u;
        }
        if (k > 1) qsort(f->fitems, (size_t)k, sizeof(vm_user), cmp_user);
        f->fv.items = f->fitems;
        f->fv.count = k;
        f->fv.state = VM_LOAD_READY;
    } else if (what == LD_REQS) {
        f->rv.nin = parse_reqs(jl_get(root, "incoming"), &f->rin);
        f->rv.nout = parse_reqs(jl_get(root, "outgoing"), &f->rout);
        f->rv.nhist = parse_reqs(jl_get(root, "history"), &f->rhist);
        /* 历史按处理时间（缺失回退申请时间）倒序，稳定保留原相对顺序（缺失时间的排在最后） */
        for (int i = 1; i < f->rv.nhist; i++) {
            vm_freq cur = f->rhist[i];
            int64_t ck = cur.responded_ms > 0 ? cur.responded_ms : cur.created_ms;
            int j = i - 1;
            while (j >= 0 && (f->rhist[j].responded_ms > 0 ? f->rhist[j].responded_ms : f->rhist[j].created_ms) < ck) {
                f->rhist[j + 1] = f->rhist[j];
                j--;
            }
            f->rhist[j + 1] = cur;
        }
        f->rv.incoming = f->rin;
        f->rv.outgoing = f->rout;
        f->rv.history = f->rhist;
        f->rv.state = VM_LOAD_READY;
    } else if (what == LD_BLOCKED) {
        const jl_val *items = jl_get(root, "items");
        size_t n = jl_count(items);
        f->bitems = n ? calloc(n, sizeof(vm_user)) : NULL;
        f->bms = n ? calloc(n, sizeof(int64_t)) : NULL;
        int k = 0;
        for (size_t i = 0; f->bitems && f->bms && i < n; i++) {
            const jl_val *o = jl_at(items, i);
            vm_user u;
            parse_user(o, &u);
            if (!u.user_id) continue;
            f->bms[k] = br_iso_to_ms(jl_str(o, "blocked_at"));
            f->bitems[k++] = u;
        }
        f->bv.items = f->bitems;
        f->bv.blocked_ms = f->bms;
        f->bv.count = k;
        f->bv.state = VM_LOAD_READY;
    } else if (what == LD_QR) {
        f->qv.content = nzs(root, "qr_content");
        f->qv.url = nzs(root, "url");
        f->qv.state = f->qv.content ? VM_LOAD_READY : VM_LOAD_FAILED;
    }
}

void br_friends_sync(bridge *b) {
    struct br_friends *f = b->fr;
    if (!f || !ops_of(b)) return;
    for (int w = LD_FRIENDS; w <= LD_QR; w++)
        if (f->ld[w].dirty) {
            bool after = f->ld[w].after_done;
            f->ld[w].dirty = f->ld[w].after_done = false;
            rebuild(b, w, after);
            if (w == LD_FRIENDS) b->stale_text = true;   /* 备注 / 昵称变了：会话行标题、群里发送者名与成员名下一次同步重建 */
        }
    f->fv.truncated = f->ld[LD_FRIENDS].truncated;
    f->rv.truncated = f->ld[LD_REQS].truncated;
    f->bv.truncated = f->ld[LD_BLOCKED].truncated;
}

/* ------------------------------------------------------------------ 加载 */
static void set_loading(struct br_friends *f, int what) {
    int *st = what == LD_FRIENDS ? &f->fv.state : what == LD_REQS ? &f->rv.state : what == LD_BLOCKED ? &f->bv.state
            : what == LD_QR ? &f->qv.state : &f->sv.state;
    if (*st != VM_LOAD_READY) *st = VM_LOAD_LOADING;   /* 已有数据时照常显示，结果到了再替换 */
}
static void load(bridge *b, int what) {
    const bridge_friend_ops *o = ops_of(b);
    if (!o || b->blocked) return;
    struct br_friends *f = fr_of(b);
    if (!f || f->ld[what].req) return;
    cc_req (*fn)(void *) = what == LD_FRIENDS ? o->friends_load : what == LD_REQS ? o->requests_load
                         : what == LD_BLOCKED ? o->blocked_load : NULL;
    cc_req r = 0;
    if (fn) r = fn(b->src.core);
    else if (what == LD_QR && o->my_qr_load) r = o->my_qr_load(b->src.core, false);
    if (!r) return;
    f->ld[what].req = r;
    set_loading(f, what);
}
void bridge_friends_ensure(bridge *b) {
    if (!bridge_friends_supported(b) || b->blocked || !bridge_self_id(b)) return;
    struct br_friends *f = fr_of(b);
    if (!f || f->ensured) return;
    f->ensured = true;
    f->ld[LD_FRIENDS].dirty = f->ld[LD_REQS].dirty = true;   /* 本机缓存（登录时核心载入）先显示 */
    load(b, LD_FRIENDS);
    load(b, LD_REQS);
}
void bridge_friends_reload(bridge *b) { if (bridge_friends_supported(b)) load(b, LD_FRIENDS); }
void bridge_friend_requests_reload(bridge *b) { if (bridge_friends_supported(b)) load(b, LD_REQS); }
void bridge_blocked_reload(bridge *b) {
    const bridge_friend_ops *o = ops_of(b);
    if (o && o->blocked_load && o->blocked_get) load(b, LD_BLOCKED);
}
void bridge_my_qr_load(bridge *b) {
    const bridge_friend_ops *o = ops_of(b);
    if (!o || !o->my_qr_load || !o->my_qr_get) return;
    struct br_friends *f = fr_of(b);
    if (!f) return;
    if (f->qv.state == VM_LOAD_NONE) f->ld[LD_QR].dirty = true;   /* 核心已有的先显示 */
    if (f->qv.state != VM_LOAD_READY) load(b, LD_QR);
}

static const vm_friends empty_friends;
static const vm_freqs empty_reqs;
static const vm_blocked empty_blocked;
static const vm_search empty_search;
static const vm_my_qr empty_qr;
const vm_friends *bridge_friends(const bridge *b) { return b && b->fr ? &b->fr->fv : &empty_friends; }
const vm_freqs *bridge_friend_requests(const bridge *b) { return b && b->fr ? &b->fr->rv : &empty_reqs; }
const vm_blocked *bridge_blocked_users(const bridge *b) { return b && b->fr ? &b->fr->bv : &empty_blocked; }
const vm_search *bridge_user_search_result(const bridge *b) { return b && b->fr ? &b->fr->sv : &empty_search; }
const vm_my_qr *bridge_my_qr(const bridge *b) { return b && b->fr ? &b->fr->qv : &empty_qr; }

int bridge_friend_requests_pending(const bridge *b) {
    const bridge_friend_ops *o = ops_of(b);
    if (!o) return 0;
    int n = o->requests_pending ? o->requests_pending(b->src.core) : -1;
    if (n >= 0) return n;
    const vm_freqs *r = bridge_friend_requests(b);
    int k = 0;
    for (int i = 0; r->state == VM_LOAD_READY && i < r->nin; i++)
        if (r->incoming[i].status == VM_FREQ_PENDING) k++;
    return k;
}

const vm_user *bridge_friend_find(const bridge *b, const char *user_id) {
    const vm_friends *f = bridge_friends(b);
    for (int i = 0; user_id && i < f->count; i++)
        if (br_same_str(f->items[i].user_id, user_id)) return &f->items[i];
    return NULL;
}
int bridge_user_blocked(const bridge *b, const char *user_id) {
    const vm_blocked *bl = bridge_blocked_users(b);
    if (bl->state != VM_LOAD_READY) return -1;
    for (int i = 0; user_id && i < bl->count; i++)
        if (br_same_str(bl->items[i].user_id, user_id)) return 1;
    return 0;
}
bool bridge_user_match(const vm_user *u, const char *q) {
    if (!u) return false;
    if (!q) return true;
    int a, e;
    bridge_utf8_trim(q, (int)strlen(q), &a, &e);
    if (e <= a) return true;
    uint32_t fq[256];
    int nq = br_fold_str(q + a, e - a, fq, 256);
    return br_fold_contains(u->display_name, fq, nq) || br_fold_contains(u->remark, fq, nq) || br_fold_contains(u->nickname, fq, nq) ||
           br_fold_contains(u->username, fq, nq);
}

/* ------------------------------------------------------------------ 搜索 */
bool bridge_user_search(bridge *b, const char *keyword) {
    const bridge_friend_ops *o = ops_of(b);
    if (!o || !o->user_search || !keyword || b->blocked) return false;
    int a, e;
    bridge_utf8_trim(keyword, (int)strlen(keyword), &a, &e);
    if (e <= a) return false;
    struct br_friends *f = fr_of(b);
    if (!f) return false;
    if (e - a > BRIDGE_SEARCH_MAX) return false;   /* 过长：不截断后去搜（界面提示） */
    char kw[BRIDGE_SEARCH_MAX + 1];
    memcpy(kw, keyword + a, (size_t)(e - a));
    kw[e - a] = 0;
    cc_req r = o->user_search(b->src.core, kw, FR_SEARCH_LIMIT);
    if (!r) return false;
    f->ld[LD_SEARCH].req = r;   /* 旧的搜索结果到了也不再认 */
    bury_view(b, LD_SEARCH);
    snprintf(f->sv.keyword, sizeof f->sv.keyword, "%s", kw);
    f->sv.state = VM_LOAD_LOADING;
    return true;
}
/* 名片链接 → 令牌：取去掉查询与片段后最后一段路径，必须带“/”（裸词按用户名搜索），只收 [A-Za-z0-9_-]、最长 128。
 * 去首尾空白后的链接超过 BRIDGE_CARD_LINK_MAX 字节直接判无效（界面输入框与重试用的原文缓冲只有 2×BRIDGE_SEARCH_MAX，
 * 超长的会被截断，截断后最后一段路径可能变成另一个令牌） */
bool bridge_qr_token_parse(const char *text, char *tok, size_t cap) {
    if (!text || !tok || cap < 2) return false;
    int a, e;
    bridge_utf8_trim(text, (int)strlen(text), &a, &e);
    if (e - a > BRIDGE_CARD_LINK_MAX) return false;
    int end = e;
    for (int i = a; i < e; i++)
        if (text[i] == '?' || text[i] == '#') { end = i; break; }
    while (end > a && text[end - 1] == '/') end--;
    int st = end;
    while (st > a && text[st - 1] != '/') st--;
    if (st <= a || end - st < 1 || end - st > 128 || (size_t)(end - st) >= cap) return false;
    for (int i = st; i < end; i++) {
        char c = text[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '-')) return false;
    }
    memcpy(tok, text + st, (size_t)(end - st));
    tok[end - st] = 0;
    return true;
}
/* 按名片链接取名片：结果当作只有一项的搜索结果显示（同一套加好友界面） */
bool bridge_user_search_card(bridge *b, const char *text) {
    const bridge_friend_ops *o = ops_of(b);
    char tok[132];
    if (!o || !o->qr_card_load || b->blocked || !bridge_qr_token_parse(text, tok, sizeof tok)) return false;
    struct br_friends *f = fr_of(b);
    if (!f) return false;
    cc_req r = o->qr_card_load(b->src.core, tok);
    if (!r) return false;
    f->ld[LD_SEARCH].req = r;
    bury_view(b, LD_SEARCH);
    snprintf(f->sv.keyword, sizeof f->sv.keyword, "%s", tok);
    f->sv.state = VM_LOAD_LOADING;
    return true;
}
void bridge_user_search_clear(bridge *b) {
    if (!b || !b->fr) return;
    bury_view(b, LD_SEARCH);
    b->fr->ld[LD_SEARCH].req = 0;
    memset(&b->fr->sv, 0, sizeof b->fr->sv);
}
static void search_done(bridge *b, const cc_event *ev) {
    struct br_friends *f = b->fr;
    jl_doc *d = ev->payload_json ? jl_parse(ev->payload_json, strlen(ev->payload_json), NULL, 0) : NULL;
    const jl_val *items = jl_get(jl_root(d), "items");
    if (d && !items && br_nz(jl_str(jl_root(d), "user_id"))) {   /* 名片：只有一项 */
        const jl_val *o = jl_root(d);
        f->ld[LD_SEARCH].doc = d;
        f->sitems = calloc(1, sizeof(vm_user));
        f->sfr = calloc(1, 1);
        if (!f->sitems || !f->sfr) {
            f->sv.state = VM_LOAD_FAILED;
            return;
        }
        parse_user(o, &f->sitems[0]);
        const jl_val *fv = jl_get(o, "is_friend");
        f->sfr[0] = !fv || fv->type != JL_BOOL ? -1 : fv->b ? 1 : 0;
        f->sv.items = f->sitems;
        f->sv.is_friend = f->sfr;
        f->sv.count = 1;
        f->sv.state = VM_LOAD_READY;
        return;
    }
    if (!d || !items) {
        jl_free(d);
        f->sv.state = VM_LOAD_FAILED;
        return;
    }
    size_t n = jl_count(items);
    f->ld[LD_SEARCH].doc = d;
    f->sitems = n ? calloc(n, sizeof(vm_user)) : NULL;
    f->sfr = n ? calloc(n, 1) : NULL;
    int k = 0;
    for (size_t i = 0; f->sitems && f->sfr && i < n; i++) {
        const jl_val *o = jl_at(items, i);
        vm_user u;
        parse_user(o, &u);
        if (!u.user_id) continue;
        const jl_val *fv = jl_get(o, "is_friend");
        f->sfr[k] = !fv || fv->type != JL_BOOL ? -1 : fv->b ? 1 : 0;
        f->sitems[k++] = u;
    }
    f->sv.items = f->sitems;
    f->sv.is_friend = f->sfr;
    f->sv.count = k;
    f->sv.state = VM_LOAD_READY;
}

/* ------------------------------------------------------------------ 命令 */
int bridge_user_av(const char *user_id) { return br_av_from_id(user_id); }
void bridge_copy_utf8(char *out, size_t cap, const char *s) { br_copy_utf8(out, cap, s); }
bool bridge_report_shot_ok(const char *path) {
    static const char *const EXT[] = { "jpg", "jpeg", "png", "gif", "webp", "heic", "heif", "bmp", "tif", "tiff", "svg" };
    const char *dot = path ? strrchr(path, '.') : NULL;
    if (!dot || strpbrk(dot, "/\\") || !dot[1] || strlen(dot + 1) > 8) return false;
    char ext[10];
    size_t i = 0;
    for (const char *p = dot + 1; *p && i < sizeof ext - 1; p++) ext[i++] = (char)((*p >= 'A' && *p <= 'Z') ? *p + 32 : *p);
    ext[i] = 0;
    for (size_t k = 0; k < sizeof EXT / sizeof EXT[0]; k++)
        if (!strcmp(ext, EXT[k])) return true;
    return false;
}
int bridge_remark_chars(const char *remark) {
    if (!remark) return 0;
    int a, e;
    bridge_utf8_trim(remark, (int)strlen(remark), &a, &e);
    int n = 0, len;
    for (int i = a; i < e; i += len) {
        br_utf8_next((const unsigned char *)remark + i, e - i, &len);
        n++;
    }
    return n;
}

bool bridge_friend_busy(const bridge *b, const char *key) {
    for (int i = 0; b && b->fr && key && i < b->fr->nops; i++)
        if (!strcmp(b->fr->ops[i].key, key)) return true;
    return false;
}
static bool op_running(const bridge *b, int op) {
    for (int i = 0; b && b->fr && i < b->fr->nops; i++)
        if (b->fr->ops[i].op == op) return true;
    return false;
}
bool bridge_report_busy(const bridge *b) { return op_running(b, BFR_OP_REPORT); }
bool bridge_my_qr_busy(const bridge *b) { return op_running(b, BFR_OP_QR_RESET) || (b && b->fr && b->fr->ld[LD_QR].req); }

/* 能否为 key 提交：来源与参数、没在退出、同一对象没在途、记录有空位 */
static struct br_friends *can_submit(bridge *b, const char *key) {
    if (!ops_of(b) || b->blocked || !br_nz(key) || strlen(key) > CC_DB_ID_MAX_UI) return NULL;
    struct br_friends *f = fr_of(b);
    if (!f || f->nops >= FR_OPS_MAX || bridge_friend_busy(b, key)) return NULL;
    return f;
}
static bool track(bridge *b, cc_req r, int op, const char *key, const char *name) {
    if (!r) return false;
    struct br_friends *f = b->fr;
    f->ops[f->nops].req = r;
    f->ops[f->nops].op = op;
    snprintf(f->ops[f->nops].key, sizeof f->ops[0].key, "%s", key);
    br_copy_utf8(f->ops[f->nops].name, sizeof f->ops[0].name, name ? name : "");
    f->nops++;
    return true;
}

bool bridge_friend_request(bridge *b, const char *user_id, const char *message, const char *name) {
    const bridge_friend_ops *o = ops_of(b);
    if (!o || !o->request_send || bridge_remark_chars(message) > BRIDGE_REQUEST_MSG_MAX || !can_submit(b, user_id)) return false;
    return track(b, o->request_send(b->src.core, user_id, br_nz(message) ? message : NULL), BFR_OP_REQUEST, user_id, name);
}
bool bridge_friend_respond(bridge *b, const char *request_id, bool accept, const char *name) {
    const bridge_friend_ops *o = ops_of(b);
    if (!o || !o->request_respond || !can_submit(b, request_id)) return false;
    return track(b, o->request_respond(b->src.core, request_id, accept), accept ? BFR_OP_ACCEPT : BFR_OP_DECLINE, request_id, name);
}
bool bridge_friend_withdraw_enabled(const bridge *cb) {
    const bridge_friend_ops *o = ops_of(cb);
    if (!o || !o->request_withdraw) return false;
    if (cb->fr && cb->fr->withdraw_forced_off) return false;
    if (!o->withdraw_enabled) return true;
    struct br_friends *f = fr_of((bridge *)cb);
    if (!f) return false;
    if (f->withdraw_cached < 0) {
        int v = o->withdraw_enabled(cb->src.core);
        if (v < 0) return false;
        f->withdraw_cached = (signed char)(v == 1 ? 1 : 0);
    }
    return f->withdraw_cached == 1;
}
bool bridge_friend_withdraw(bridge *b, const char *request_id, const char *name) {
    const bridge_friend_ops *o = ops_of(b);
    if (!o || !o->request_withdraw || !bridge_friend_withdraw_enabled(b) || !can_submit(b, request_id)) return false;
    return track(b, o->request_withdraw(b->src.core, request_id), BFR_OP_WITHDRAW, request_id, name);
}
bool bridge_friend_remark(bridge *b, const char *user_id, const char *remark, const char *name) {
    const bridge_friend_ops *o = ops_of(b);
    if (!o || !o->remark_set || bridge_remark_chars(remark) > BRIDGE_REMARK_MAX || !can_submit(b, user_id)) return false;
    return track(b, o->remark_set(b->src.core, user_id, remark ? remark : ""), BFR_OP_REMARK, user_id, name);
}
bool bridge_friend_delete(bridge *b, const char *user_id, const char *name) {
    const bridge_friend_ops *o = ops_of(b);
    if (!o || !o->friend_delete || !can_submit(b, user_id)) return false;
    return track(b, o->friend_delete(b->src.core, user_id), BFR_OP_DELETE, user_id, name);
}
bool bridge_friend_chat(bridge *b, const char *user_id) {
    const bridge_friend_ops *o = ops_of(b);
    if (!o || !o->friend_chat || !can_submit(b, user_id)) return false;
    return track(b, o->friend_chat(b->src.core, user_id), BFR_OP_CHAT, user_id, NULL);
}
bool bridge_user_block(bridge *b, const char *user_id, bool block, const char *name) {
    const bridge_friend_ops *o = ops_of(b);
    if (!o || !o->user_block || !can_submit(b, user_id)) return false;
    return track(b, o->user_block(b->src.core, user_id, block), block ? BFR_OP_BLOCK : BFR_OP_UNBLOCK, user_id, name);
}
bool bridge_my_qr_reset(bridge *b) {
    const bridge_friend_ops *o = ops_of(b);
    if (!o || !o->my_qr_load || bridge_my_qr_busy(b) || !can_submit(b, "\x01qr")) return false;
    return track(b, o->my_qr_load(b->src.core, true), BFR_OP_QR_RESET, "\x01qr", NULL);
}
static const char *const REPORT_REASONS[] = { "harassment", "fraud", "inappropriate_content", "spam", "illegal", "other" };
static bool report_target(bridge *b, int target_type, const char *user_id, const char *room_id, const char *reason, const char *detail,
                          const char *const *shots, int nshots, bool include_recent, const char *name) {
    const bridge_friend_ops *o = ops_of(b);
    if (!o || !o->report_submit || bridge_report_busy(b) || nshots < 0 || nshots > BRIDGE_REPORT_SHOTS_MAX) return false;
    if (nshots == 0 && !include_recent) return false;
    bool reason_ok = false;
    for (size_t i = 0; reason && i < sizeof REPORT_REASONS / sizeof REPORT_REASONS[0]; i++) reason_ok |= !strcmp(reason, REPORT_REASONS[i]);
    if (!reason_ok || !detail) return false;
    int a, e;
    bridge_utf8_trim(detail, (int)strlen(detail), &a, &e);
    if (e <= a || bridge_remark_chars(detail) > BRIDGE_REPORT_DETAIL_MAX) return false;
    for (int i = 0; i < nshots; i++)
        if (!br_nz(shots[i]) || !bridge_report_shot_ok(shots[i])) return false;
    char key[CC_DB_ID_MAX_UI + 8];
    snprintf(key, sizeof key, "\x01rp:%s", user_id ? user_id : "");
    if (!br_nz(user_id) || !can_submit(b, key)) return false;
    cc_report_in in = { .target_type = target_type, .target_id = user_id, .room_id = br_nz(room_id) ? room_id : NULL,
                        .reason = reason, .content = detail, .screenshots = shots, .screenshot_count = (size_t)nshots,
                        .include_recent_messages = include_recent };
    return track(b, o->report_submit(b->src.core, &in), BFR_OP_REPORT, key, name);
}
bool bridge_report_user(bridge *b, const char *user_id, const char *room_id, const char *reason, const char *detail,
                        const char *const *shots, int nshots, bool include_recent, const char *name) {
    return report_target(b, CC_REPORT_USER, user_id, room_id, reason, detail, shots, nshots, include_recent, name);
}
/* 举报群聊：target 与 room 都是该会话（带最近消息时核心取这个会话打开着的窗口） */
bool bridge_report_room(bridge *b, const char *room_id, const char *reason, const char *detail, const char *const *shots, int nshots,
                        bool include_recent, const char *name) {
    return report_target(b, CC_REPORT_ROOM, room_id, room_id, reason, detail, shots, nshots, include_recent, name);
}

/* ------------------------------------------------------------------ 事件 */
static void push_result(struct br_friends *f, const bridge_fr_result *r) {
    if (f->nres == FR_RESULTS_MAX) {   /* 界面每帧取，正常不会满；满了丢最旧的（只是提示） */
        memmove(&f->res[0], &f->res[1], sizeof f->res[0] * (FR_RESULTS_MAX - 1));
        f->nres--;
    }
    f->res[f->nres++] = *r;
}
bool bridge_friends_take_result(bridge *b, bridge_fr_result *out) {
    struct br_friends *f = b ? b->fr : NULL;
    if (!f || !f->nres) return false;
    *out = f->res[0];
    memmove(&f->res[0], &f->res[1], sizeof f->res[0] * (size_t)(f->nres - 1));
    f->nres--;
    return true;
}

/* 结果不确定（断线、超时）：重取受影响的列表（界面提示“已刷新最新状态”） */
static void refresh_after(bridge *b, int op) {
    struct br_friends *f = b->fr;
    if (op == BFR_OP_REQUEST || op == BFR_OP_ACCEPT || op == BFR_OP_DECLINE || op == BFR_OP_WITHDRAW) load(b, LD_REQS);
    if (op == BFR_OP_ACCEPT || op == BFR_OP_REMARK || op == BFR_OP_DELETE) load(b, LD_FRIENDS);
    if ((op == BFR_OP_BLOCK || op == BFR_OP_UNBLOCK) && f->bv.state != VM_LOAD_NONE) load(b, LD_BLOCKED);
    if (op == BFR_OP_QR_RESET) load(b, LD_QR);
}

static void fill_fail(bridge_fr_result *r, const jl_val *o) {
    r->fail = (int)jl_num(o, "fail", CC_FAIL_UNKNOWN);
    r->http_status = (int)jl_num(o, "status", 0);
    r->code = (int)jl_num(o, "code", 0);
    br_copy_utf8(r->server_message, sizeof r->server_message, jl_str(o, "server_message"));
    br_copy_utf8(r->stage, sizeof r->stage, jl_str(o, "stage"));
}

bool br_friends_on_event(bridge *b, const cc_event *ev) {
    struct br_friends *f = b->fr;
    if (!f || !ops_of(b)) return false;
    if (!ev->req) {
        if (ev->kind == CC_EV_CHAT_SETTINGS) {
            f->withdraw_cached = -1;
            f->withdraw_forced_off = false;
            return false;   /* 不吞通用设置变更，让其他监听方继续处理 */
        }
        if (ev->kind == CC_EV_FRIENDS) f->ld[LD_FRIENDS].dirty = true;
        else if (ev->kind == CC_EV_FRIEND_REQUESTS) f->ld[LD_REQS].dirty = true;
        else if (ev->kind == CC_EV_BLOCKED) f->ld[LD_BLOCKED].dirty = f->bv.state != VM_LOAD_NONE;   /* 没打开过黑名单不重建 */
        else if (ev->kind == CC_EV_MY_QR) f->ld[LD_QR].dirty = true;
        else return false;
        return true;
    }
    if (ev->kind != CC_EV_DONE && ev->kind != CC_EV_FAILED) return false;
    bool done = ev->kind == CC_EV_DONE;
    jl_doc *d = ev->payload_json && ev->payload_json[0] ? jl_parse(ev->payload_json, strlen(ev->payload_json), NULL, 0) : NULL;
    const jl_val *o = jl_root(d);
    bool mine = false;
    for (int w = 0; w < LD_N && !mine; w++) {
        if (f->ld[w].req != ev->req) continue;
        mine = true;
        f->ld[w].req = 0;
        int *st = state_of(f, w);
        if (w == LD_SEARCH) {
            if (done) search_done(b, ev);
            else f->sv.state = (int)jl_num(o, "fail", 0) == CC_FAIL_CANCELLED ? VM_LOAD_NONE : VM_LOAD_FAILED;
        } else if (done) {
            f->ld[w].dirty = f->ld[w].after_done = true;
        } else if (*st != VM_LOAD_READY) {
            *st = (int)jl_num(o, "fail", 0) == CC_FAIL_CANCELLED ? VM_LOAD_NONE : VM_LOAD_FAILED;
        }
    }
    for (int k = 0; k < f->nops && !mine; k++) {
        if (f->ops[k].req != ev->req) continue;
        mine = true;
        bridge_fr_result r = { .op = f->ops[k].op, .req = ev->req, .status = BRIDGE_RES_OK };
        snprintf(r.key, sizeof r.key, "%s", f->ops[k].key);
        snprintf(r.name, sizeof r.name, "%s", f->ops[k].name);
        memmove(&f->ops[k], &f->ops[k + 1], sizeof f->ops[0] * (size_t)(f->nops - k - 1));
        f->nops--;
        if (done) {
            if (r.op == BFR_OP_CHAT) br_copy_utf8(r.room, sizeof r.room, jl_str(o, "room_id"));
            if (r.op == BFR_OP_REMARK) r.remark_cleared = !br_nz(jl_str(o, "remark"));
            if (r.op == BFR_OP_QR_RESET) f->ld[LD_QR].dirty = true;
            if (r.op == BFR_OP_CHAT && !r.room[0]) {   /* 合同要求 room_id：没有按失败处理 */
                r.status = BRIDGE_RES_FAILED;
                r.fail = CC_FAIL_DECODING;
            }
        } else {
            fill_fail(&r, o);
            if (r.fail == CC_FAIL_CANCELLED) r.status = BRIDGE_RES_CANCELLED;
            else if (r.fail == CC_FAIL_NOT_FOUND && (r.op == BFR_OP_DELETE || r.op == BFR_OP_UNBLOCK))
                r.status = BRIDGE_RES_OK;   /* 已经不是好友 / 没拉黑：核心已从缓存去掉，结果等同成功 */
            else {
                r.status = BRIDGE_RES_FAILED;
                if (r.op == BFR_OP_WITHDRAW && (r.fail == CC_FAIL_FORBIDDEN || r.http_status == 403)) {
                    f->withdraw_forced_off = true;
                    f->withdraw_cached = 0;
                }
                r.uncertain = br_fail_uncertain(r.fail, r.http_status) && r.op != BFR_OP_REPORT;
                if (r.uncertain) refresh_after(b, r.op);
            }
        }
        if (r.op == BFR_OP_REPORT) memmove(r.key, r.key + 4, strlen(r.key + 4) + 1);   /* 去掉内部前缀，只留 user_id */
        push_result(f, &r);
    }
    jl_free(d);
    return mine;
}

bool bridge_fr_notice(const bridge_fr_result *r, char *out, size_t cap) {
    if (!out || !cap) return false;
    out[0] = 0;
    if (!r || r->status == BRIDGE_RES_CANCELLED) return false;
    const char *nm = r->name[0] ? r->name : "";
    if (r->status == BRIDGE_RES_OK) {
        switch (r->op) {
        case BFR_OP_REQUEST: snprintf(out, cap, "%s", TR(contactsAddSent)); break;
        case BFR_OP_ACCEPT: snprintf(out, cap, "%s", TR(v4ContactsStatusAdded)); break;
        case BFR_OP_DECLINE: snprintf(out, cap, "%s", TR(contactsStatusDeclined)); break;
        case BFR_OP_WITHDRAW: snprintf(out, cap, "%s", TR(contactsStatusWithdrawn)); break;
        case BFR_OP_REMARK: snprintf(out, cap, "%s", r->remark_cleared ? TR(v4ContactsRemarkCleared) : TR(v4ContactsRemarkSaved)); break;
        case BFR_OP_DELETE: ui_trf(out, cap, I18N_v4ContactsDeleted, (ui_arg[]){ UI_ARG_STR("name", nm) }, 1); break;
        case BFR_OP_BLOCK: ui_trf(out, cap, I18N_v4ContactsBlockedToast, (ui_arg[]){ UI_ARG_STR("name", nm) }, 1); break;
        case BFR_OP_UNBLOCK: ui_trf(out, cap, I18N_v4ContactsUnblocked, (ui_arg[]){ UI_ARG_STR("name", nm) }, 1); break;
        case BFR_OP_REPORT: snprintf(out, cap, "%s", TR(reportSubmitted)); break;
        case BFR_OP_QR_RESET: snprintf(out, cap, "%s", TR(v4GrpResetDone)); break;   /* 缺“二维码已重置”文案，暂用“已生成新链接” */
        default: return false;   /* 私聊、搜索 */
        }
        return true;
    }
    const char *t;
    bool rp = r->op == BFR_OP_REPORT && r->http_status != 429 && r->fail != CC_FAIL_OFFLINE && r->fail != CC_FAIL_UNAUTHORIZED;
    if (rp && r->server_message[0]) {   /* 核心 / 服务端给了原因（如“请至少附一张截图”）：照原话显示 */
        ui_trf(out, cap, I18N_contactsErrorRejectedWithReason, (ui_arg[]){ UI_ARG_STR("reason", r->server_message) }, 1);
        return true;
    }
    if (rp) t = r->stage[0] ? TR(reportUploadFailed) : TR(reportSubmitFailed);
    else if (r->uncertain) t = TR(contactsErrorUncertain);
    else if (r->fail == CC_FAIL_OFFLINE || r->fail == CC_FAIL_TIMEOUT) t = TR(contactsErrorNetwork);
    else if (r->fail == CC_FAIL_UNAUTHORIZED) t = TR(contactsErrorSignedOut);
    else if (r->http_status == 429 || r->code == 42901) t = TR(contactsErrorRateLimited);
    else if (r->code == 40303) t = TR(v4ContactsPrivacyRejected);
    else if (r->fail == CC_FAIL_SERVER) t = TR(contactsErrorServer);
    else if (r->server_message[0]) {
        ui_trf(out, cap, I18N_contactsErrorRejectedWithReason, (ui_arg[]){ UI_ARG_STR("reason", r->server_message) }, 1);
        return true;
    } else if (r->fail == CC_FAIL_FORBIDDEN || r->fail == CC_FAIL_NOT_FOUND || (r->http_status >= 400 && r->http_status < 500))
        t = TR(contactsErrorRejected);
    else t = TR(contactsErrorUnexpected);
    snprintf(out, cap, "%s", t);
    return true;
}

/* ------------------------------------------------------------------ 生命周期 */
void br_friends_reset(bridge *b) {
    struct br_friends *f = b ? b->fr : NULL;
    if (!f) return;
    for (int w = 0; w < LD_N; w++) bury_view(b, w);
    memset(f, 0, sizeof *f);
    f->withdraw_cached = -1;
}
void br_friends_free(bridge *b) {
    br_friends_reset(b);
    if (b) {
        free(b->fr);
        b->fr = NULL;
    }
}
