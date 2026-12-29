/* bridge：服务端保存的用户设置（022 T050）。接口说明见 bridge_usersettings.h。 */
#include "bridge_usersettings.h"
#include "bridge_internal.h"

#define US_RESULTS_MAX 8
#define US_REQS_MAX 24
#define US_RULES 3

/* ------------------------------------------------------------------ 真实核心的回调表 */
static cc_req c_load(void *c) { return cc_user_settings_load(c); }
static int c_get(void *c, char *buf, size_t cap) { return cc_user_settings_get(c, buf, cap); }
static cc_req c_patch(void *c, const char *j) { return cc_user_settings_patch(c, j); }
static cc_req c_notif_reset(void *c) { return cc_user_notifications_reset(c); }
static cc_req c_exc_load(void *c, int rule) { return cc_privacy_exceptions_load(c, rule); }
static cc_req c_exc_set(void *c, int rule, const char *a, const char *n) { return cc_privacy_exceptions_set(c, rule, a, n); }
static cc_req c_policy_load(void *c, const char *lang) { return cc_privacy_policy_load(c, lang); }
static bool c_feature(void *c, int f) { return cc_feature_enabled(c, f); }
const bridge_us_ops bridge_us_core_ops = { c_load, c_get, c_patch, c_notif_reset, c_exc_load, c_exc_set, c_policy_load, c_feature };

/* ------------------------------------------------------------------ 状态 */
enum { R_PATCH = 1, R_RESET, R_EXC_LOAD, R_EXC_SAVE, R_POLICY };
struct br_us {
    vm_usersettings v;
    bool ensured, dirty;
    cc_req load_req;
    struct { cc_req req; int kind; int rule; } reqs[US_REQS_MAX];
    int nreqs;
    vm_us_exc exc[US_RULES + 1];
    jl_doc *policy_doc;
    vm_us_policy policy;
    char policy_lang[8];
    cc_req policy_req;             /* 最新一次隐私政策请求；旧语言的迟到结果按请求号丢弃 */
    bridge_us_result res[US_RESULTS_MAX];
    int nres;
};

static const bridge_us_ops *ops_of(const bridge *b) { return b ? b->src.usersettings : NULL; }
static struct br_us *us_of(bridge *b) {
    if (!b->us) {
        b->us = calloc(1, sizeof *b->us);
        if (b->us) b->us->v.supported = -1;
    }
    return b->us;
}
bool bridge_us_supported(const bridge *b) { return ops_of(b) != NULL; }
bool bridge_us_feature(const bridge *b, int feature) {
    const bridge_us_ops *o = ops_of(b);
    return !o || !o->feature || o->feature(b->src.core, feature);
}

static const struct { const char *key; unsigned bit; } FIELDS[] = {
    { "last_seen_visibility", BUS_F_LAST_SEEN }, { "phone_visibility", BUS_F_PHONE }, { "friend_request_policy", BUS_F_FRIEND_REQ },
    { "group_invite_policy", BUS_F_GROUP_INVITE }, { "discoverable_by_phone", BUS_F_DISCOVERABLE },
    { "read_receipts_enabled", BUS_F_READ_RECEIPTS }, { "notify_private", BUS_F_NOTIFY_PRIVATE }, { "notify_group", BUS_F_NOTIFY_GROUP },
    { "notify_show_preview", BUS_F_NOTIFY_PREVIEW }, { "link_preview_enabled", BUS_F_LINK_PREVIEW },
    { "translate_receive_auto", BUS_F_TR_RECEIVE }, { "translate_keep_original", BUS_F_TR_KEEP },
    { "translate_target_lang", BUS_F_TR_TARGET }, { "translate_skip_langs", BUS_F_TR_SKIP },
};

static void exc_clear(bridge *b, vm_us_exc *e) {
    br_bury(b, GV_MEM, e->always);
    br_bury(b, GV_MEM, e->never);
    memset(e, 0, sizeof *e);
}
static void exc_fill(bridge *b, vm_us_exc *e, const jl_val *o) {
    for (int k = 0; k < 2; k++) {
        const jl_val *a = jl_get(o, k ? "never_allow" : "always_allow");
        size_t n = jl_count(a);
        if (n > BUS_EXC_MAX) n = BUS_EXC_MAX;
        char (*arr)[BUS_ID_LEN] = n ? calloc(n, BUS_ID_LEN) : NULL;
        int m = 0;
        for (size_t i = 0; arr && i < n; i++) {
            const jl_val *x = jl_at(a, i);
            const char *s = x && x->type == JL_STR ? x->str : NULL;
            if (br_nz(s)) snprintf(arr[m++], BUS_ID_LEN, "%s", s);
        }
        if (k) {
            br_bury(b, GV_MEM, e->never);
            e->never = arr;
            e->n_never = m;
        } else {
            br_bury(b, GV_MEM, e->always);
            e->always = arr;
            e->n_always = m;
        }
    }
    e->state = VM_LOAD_READY;
}

/* ------------------------------------------------------------------ 取设置 */
static int cmp_enum(const jl_val *s, const char *k) { int v = (int)jl_num(s, k, 0); return v < 0 || v > 2 ? 0 : v; }
static void rebuild(bridge *b) {
    struct br_us *u = b->us;
    const bridge_us_ops *o = ops_of(b);
    u->dirty = false;
    if (!o || !o->get) return;
    /* 放不下（CC_ERR_TOO_BIG）时换大缓冲区重取：8 KB 起每次 ×8，最多 4 MB；仍失败就不更新，不会解析截断的 JSON */
    char *buf = NULL;
    int rc = CC_ERR_TOO_BIG;
    for (size_t cap = 8192; rc == CC_ERR_TOO_BIG && cap <= (size_t)4 << 20; cap *= 8) {
        char *nb = realloc(buf, cap);
        if (!nb) break;
        buf = nb;
        buf[0] = 0;
        rc = o->get(b->src.core, buf, cap);
    }
    if (rc <= 0 || !buf || !buf[0]) {
        free(buf);
        return;
    }
    jl_doc *d = jl_parse(buf, strlen(buf), NULL, 0);
    free(buf);
    const jl_val *root = jl_root(d);
    if (!root) {
        jl_free(d);
        return;
    }
    vm_usersettings *v = &u->v;
    const jl_val *sup = jl_get(root, "supported");
    if (sup && sup->type == JL_BOOL) v->supported = jl_bool(root, "supported", false) ? 1 : 0;
    const jl_val *s = jl_get(root, "settings");
    if (s) {
        v->last_seen = cmp_enum(s, "last_seen_visibility");
        v->phone = cmp_enum(s, "phone_visibility");
        v->friend_req = cmp_enum(s, "friend_request_policy");
        v->group_invite = cmp_enum(s, "group_invite_policy");
        v->discoverable = jl_bool(s, "discoverable_by_phone", true);
        v->read_receipts = jl_bool(s, "read_receipts_enabled", true);
        v->notify_private = jl_bool(s, "notify_private", true);
        v->notify_group = jl_bool(s, "notify_group", true);
        v->notify_preview = jl_bool(s, "notify_show_preview", true);
        v->link_preview = jl_bool(s, "link_preview_enabled", true);
        v->tr_receive = jl_bool(s, "translate_receive_auto", false);
        v->tr_keep = jl_bool(s, "translate_keep_original", true);
        snprintf(v->tr_target, sizeof v->tr_target, "%s", br_nz(jl_str(s, "translate_target_lang")) ? jl_str(s, "translate_target_lang") : "");
        const jl_val *sk = jl_get(s, "translate_skip_langs");
        v->n_skip = 0;
        for (size_t i = 0; i < jl_count(sk) && v->n_skip < BUS_SKIP_MAX; i++) {
            const jl_val *x = jl_at(sk, i);
            if (x && x->type == JL_STR && br_nz(x->str)) snprintf(v->tr_skip[v->n_skip++], sizeof v->tr_skip[0], "%s", x->str);
        }
    }
    unsigned pend = 0;
    const jl_val *pa = jl_get(root, "pending");
    for (size_t i = 0; i < jl_count(pa); i++) {
        const jl_val *x = jl_at(pa, i);
        if (!x || x->type != JL_STR) continue;
        for (size_t k = 0; k < sizeof FIELDS / sizeof FIELDS[0]; k++)
            if (!strcmp(x->str, FIELDS[k].key)) pend |= FIELDS[k].bit;
    }
    v->pending = pend;
    jl_free(d);
}
void br_us_sync(bridge *b) {
    if (b->us && b->us->dirty) rebuild(b);
}

const vm_usersettings *bridge_us(const bridge *b) {
    static const vm_usersettings EMPTY = { .supported = -1 };
    return b && b->us ? &b->us->v : &EMPTY;
}

static bool track(struct br_us *u, cc_req r, int kind, int rule) {
    if (!r || u->nreqs >= US_REQS_MAX) return false;
    u->reqs[u->nreqs].req = r;
    u->reqs[u->nreqs].kind = kind;
    u->reqs[u->nreqs].rule = rule;
    u->nreqs++;
    return true;
}

static void load_now(bridge *b) {
    const bridge_us_ops *o = ops_of(b);
    struct br_us *u = o && !b->blocked ? us_of(b) : NULL;
    if (!u || u->load_req || !o->load) return;
    cc_req r = o->load(b->src.core);
    if (!r) return;
    u->load_req = r;
    if (u->v.state != VM_LOAD_READY) u->v.state = VM_LOAD_LOADING;
}
void bridge_us_ensure(bridge *b) {
    if (!ops_of(b) || b->blocked || !bridge_self_id(b)) return;
    struct br_us *u = us_of(b);
    if (!u || u->ensured) return;
    u->ensured = true;
    u->dirty = true;   /* 本机缓存先显示 */
    rebuild(b);
    load_now(b);
}
void bridge_us_reload(bridge *b) { load_now(b); }

/* ------------------------------------------------------------------ 命令 */
bool bridge_us_patch(bridge *b, const char *json) {
    const bridge_us_ops *o = ops_of(b);
    if (!o || !o->patch || b->blocked || !json) return false;
    struct br_us *u = us_of(b);
    if (!u || u->nreqs >= US_REQS_MAX) return false;
    cc_req r = o->patch(b->src.core, json);
    if (!r) return false;
    track(u, r, R_PATCH, 0);
    return true;
}
bool bridge_us_patch_int(bridge *b, const char *key, int v) {
    char j[96];
    snprintf(j, sizeof j, "{\"%s\":%d}", key, v);
    return bridge_us_patch(b, j);
}
bool bridge_us_patch_bool(bridge *b, const char *key, bool v) {
    char j[96];
    snprintf(j, sizeof j, "{\"%s\":%s}", key, v ? "true" : "false");
    return bridge_us_patch(b, j);
}
bool bridge_us_patch_text(bridge *b, const char *key, const char *v) {
    char j[96];
    if (v && !*v) v = NULL;
    for (const char *p = v; p && *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || *p == '-' || *p == '_')) return false;
    if (v) snprintf(j, sizeof j, "{\"%s\":\"%s\"}", key, v);
    else snprintf(j, sizeof j, "{\"%s\":null}", key);
    return bridge_us_patch(b, j);
}
bool bridge_us_patch_skip(bridge *b, const char (*langs)[8], int n) {
    char j[256];
    int k = snprintf(j, sizeof j, "{\"translate_skip_langs\":[");
    for (int i = 0; i < n; i++) {
        for (const char *p = langs[i]; *p; p++)
            if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || *p == '-' || *p == '_')) return false;
        k += snprintf(j + k, sizeof j - (size_t)k, "%s\"%s\"", i ? "," : "", langs[i]);
        if (k >= (int)sizeof j - 16) return false;
    }
    snprintf(j + k, sizeof j - (size_t)k, "]}");
    return bridge_us_patch(b, j);
}
bool bridge_us_notif_reset(bridge *b) {
    const bridge_us_ops *o = ops_of(b);
    if (!o || !o->notif_reset || b->blocked || bridge_us_notif_reset_busy(b)) return false;
    struct br_us *u = us_of(b);
    if (!u) return false;
    return track(u, o->notif_reset(b->src.core), R_RESET, 0);
}
bool bridge_us_notif_reset_busy(const bridge *b) {
    if (!b || !b->us) return false;
    for (int i = 0; i < b->us->nreqs; i++)
        if (b->us->reqs[i].kind == R_RESET) return true;
    return false;
}

const vm_us_exc *bridge_us_exc(const bridge *b, int rule) {
    static const vm_us_exc EMPTY;
    if (!b || !b->us || rule < 1 || rule > US_RULES) return &EMPTY;
    return &b->us->exc[rule];
}
void bridge_us_exc_load(bridge *b, int rule) {
    const bridge_us_ops *o = ops_of(b);
    if (!o || !o->exc_load || b->blocked || rule < 1 || rule > US_RULES) return;
    struct br_us *u = us_of(b);
    if (!u) return;
    for (int i = 0; i < u->nreqs; i++)
        if (u->reqs[i].kind == R_EXC_LOAD && u->reqs[i].rule == rule) return;
    if (track(u, o->exc_load(b->src.core, rule), R_EXC_LOAD, rule) && u->exc[rule].state != VM_LOAD_READY)
        u->exc[rule].state = VM_LOAD_LOADING;
}
static char *ids_json(const char (*a)[BUS_ID_LEN], int n) {
    char *s = malloc((size_t)n * (BUS_ID_LEN + 4) + 4);
    if (!s) return NULL;
    int k = sprintf(s, "[");
    for (int i = 0; i < n; i++) k += sprintf(s + k, "%s\"%s\"", i ? "," : "", a[i]);
    sprintf(s + k, "]");
    return s;
}
bool bridge_us_exc_save(bridge *b, int rule, const char (*always)[BUS_ID_LEN], int na, const char (*never)[BUS_ID_LEN], int nn) {
    const bridge_us_ops *o = ops_of(b);
    if (!o || !o->exc_set || b->blocked || rule < 1 || rule > US_RULES || na < 0 || nn < 0 || na > BUS_EXC_MAX || nn > BUS_EXC_MAX) return false;
    struct br_us *u = us_of(b);
    if (!u || u->exc[rule].saving) return false;
    char *a = ids_json(always, na), *n = ids_json(never, nn);
    cc_req r = a && n ? o->exc_set(b->src.core, rule, a, n) : 0;
    free(a);
    free(n);
    if (!track(u, r, R_EXC_SAVE, rule)) return false;
    u->exc[rule].saving = true;
    return true;
}

void bridge_us_policy_load(bridge *b, const char *lang) {
    const bridge_us_ops *o = ops_of(b);
    if (!o || !o->policy_load || b->blocked) return;
    struct br_us *u = us_of(b);
    if (!u) return;
    char l[8] = "";
    if (lang) snprintf(l, sizeof l, "%.2s", lang);
    bool same = !strcmp(u->policy_lang, l);
    if (same && u->policy.state != VM_LOAD_NONE) return;   /* 失败后不自动重试，等 bridge_us_policy_retry */
    cc_req r = o->policy_load(b->src.core, l[0] ? l : NULL);
    if (!track(u, r, R_POLICY, 0)) return;
    u->policy_req = r;
    snprintf(u->policy_lang, sizeof u->policy_lang, "%s", l);
    u->policy.state = VM_LOAD_LOADING;
}
void bridge_us_policy_retry(bridge *b, const char *lang) {
    if (b && b->us && b->us->policy.state == VM_LOAD_FAILED) b->us->policy.state = VM_LOAD_NONE;
    bridge_us_policy_load(b, lang);
}
const vm_us_policy *bridge_us_policy(const bridge *b) {
    static const vm_us_policy EMPTY;
    return b && b->us ? &b->us->policy : &EMPTY;
}

/* ------------------------------------------------------------------ 事件 */
static void push_result(struct br_us *u, const bridge_us_result *r) {
    if (u->nres >= US_RESULTS_MAX) {
        memmove(&u->res[0], &u->res[1], sizeof u->res[0] * (US_RESULTS_MAX - 1));
        u->nres--;
    }
    u->res[u->nres++] = *r;
}
bool bridge_us_take_result(bridge *b, bridge_us_result *out) {
    if (!b || !b->us || !b->us->nres) return false;
    if (out) *out = b->us->res[0];
    memmove(&b->us->res[0], &b->us->res[1], sizeof b->us->res[0] * (size_t)(b->us->nres - 1));
    b->us->nres--;
    return true;
}

static void apply_rule(bridge *b, struct br_us *u, const jl_val *o) {
    int rule = (int)jl_num(o, "rule", 0);
    if (rule >= 1 && rule <= US_RULES) exc_fill(b, &u->exc[rule], o);
}

bool br_us_on_event(bridge *b, const cc_event *ev) {
    if (!ops_of(b)) return false;
    if (!ev->req) {
        if (ev->kind != CC_EV_USER_SETTINGS) return false;
        struct br_us *u = us_of(b);   /* 登录后缓存先到时也要创建 b->us，避免丢掉 CC_EV_USER_SETTINGS */
        if (!u) return false;
        u->dirty = true;
        return true;
    }
    struct br_us *u = b->us;
    if (!u) return false;
    if (ev->kind != CC_EV_DONE && ev->kind != CC_EV_FAILED) return false;
    bool done = ev->kind == CC_EV_DONE;
    jl_doc *d = ev->payload_json && ev->payload_json[0] ? jl_parse(ev->payload_json, strlen(ev->payload_json), NULL, 0) : NULL;
    const jl_val *o = jl_root(d);
    bool mine = false;
    if (u->load_req == ev->req) {
        mine = true;
        u->load_req = 0;
        if (done) {
            const jl_val *sup = jl_get(o, "supported");
            if (sup && sup->type == JL_BOOL) u->v.supported = jl_bool(o, "supported", true) ? 1 : 0;
            u->v.state = VM_LOAD_READY;
            u->dirty = true;
        } else if (u->v.state != VM_LOAD_READY) {
            u->v.state = (int)jl_num(o, "fail", 0) == CC_FAIL_CANCELLED ? VM_LOAD_NONE : VM_LOAD_FAILED;
            if (u->v.state == VM_LOAD_NONE) u->ensured = false;   /* 被取消（换号等）：下次再拉 */
        }
    }
    for (int k = 0; k < u->nreqs && !mine; k++) {
        if (u->reqs[k].req != ev->req) continue;
        mine = true;
        int kind = u->reqs[k].kind, rule = u->reqs[k].rule;
        memmove(&u->reqs[k], &u->reqs[k + 1], sizeof u->reqs[0] * (size_t)(u->nreqs - k - 1));
        u->nreqs--;
        int fail = (int)jl_num(o, "fail", 0);
        bool cancelled = !done && fail == CC_FAIL_CANCELLED;
        if (kind == R_POLICY && ev->req != u->policy_req) {   /* 切换语言后旧请求的迟到结果：丢弃，不覆盖新语言 */
            if (d) jl_free(d);
            return true;
        }
        if (kind == R_EXC_SAVE) u->exc[rule].saving = false;
        if (done) {
            u->dirty = true;
            if (kind == R_EXC_LOAD || kind == R_EXC_SAVE) {
                const jl_val *rs = jl_get(o, "rules");
                if (rs) for (size_t i = 0; i < jl_count(rs); i++) apply_rule(b, u, jl_at(rs, i));
                else if (jl_get(o, "rule")) apply_rule(b, u, o);
                else if (jl_get(o, "always_allow") || jl_get(o, "never_allow")) exc_fill(b, &u->exc[rule], o);
                else if (kind == R_EXC_LOAD) u->exc[rule].state = VM_LOAD_READY;
                if (kind == R_EXC_LOAD && u->exc[rule].state != VM_LOAD_READY) u->exc[rule].state = VM_LOAD_READY;
            } else if (kind == R_POLICY) {
                br_bury(b, GV_DOC, u->policy_doc);   /* 本帧界面可能还引用旧文档 */
                u->policy_doc = d;
                d = NULL;
                u->policy.title = br_nz(jl_str(o, "title")) ? jl_str(o, "title") : NULL;
                u->policy.content = jl_str(o, "content");
                u->policy.updated_at = br_nz(jl_str(o, "updated_at")) ? jl_str(o, "updated_at") : NULL;
                u->policy.state = VM_LOAD_READY;
            } else if (kind == R_RESET) {
                bridge_us_result r = { .op = BUS_OP_NOTIF_RESET, .status = BRIDGE_RES_OK, .rooms_reset = (int)jl_num(o, "rooms_reset", 0) };
                push_result(u, &r);
            }
        } else {
            if (kind == R_EXC_LOAD && u->exc[rule].state != VM_LOAD_READY) u->exc[rule].state = cancelled ? VM_LOAD_NONE : VM_LOAD_FAILED;
            if (kind == R_POLICY) u->policy.state = cancelled ? VM_LOAD_NONE : VM_LOAD_FAILED;
            if (!cancelled && (kind == R_PATCH || kind == R_RESET || kind == R_EXC_SAVE)) {
                bridge_us_result r = { .op = kind == R_PATCH ? BUS_OP_PATCH : kind == R_RESET ? BUS_OP_NOTIF_RESET : BUS_OP_EXC_SAVE,
                                       .status = BRIDGE_RES_FAILED, .fail = fail, .http_status = (int)jl_num(o, "status", 0),
                                       .code = (int)jl_num(o, "code", 0), .rule = rule };
                br_copy_utf8(r.server_message, sizeof r.server_message, jl_str(o, "server_message"));
                push_result(u, &r);
            }
            if (kind == R_PATCH) u->dirty = true;   /* 回滚后的值 */
        }
    }
    if (d) jl_free(d);
    return mine;
}

/* ------------------------------------------------------------------ 生命周期 */
void br_us_reset(bridge *b) {
    struct br_us *u = b ? b->us : NULL;
    if (!u) return;
    for (int r = 1; r <= US_RULES; r++) exc_clear(b, &u->exc[r]);
    br_bury(b, GV_DOC, u->policy_doc);   /* 界面可能还在本帧引用 */
    memset(u, 0, sizeof *u);
    u->v.supported = -1;
}
void br_us_free(bridge *b) {
    if (!b || !b->us) return;
    br_us_reset(b);
    free(b->us);
    b->us = NULL;
}
