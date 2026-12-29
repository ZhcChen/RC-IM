/* 假核心：服务端用户设置、隐私例外名单、隐私政策、通知重置（022 T050）。只有夹具根上有 "user_settings" 时启用
 * （bridge_source.usersettings 非 NULL）。
 *
 * 夹具 "user_settings"：{"supported":true|false（默认 true）,"settings":{同核心 cc_user_settings_get 的 settings},
 * "exceptions":[{"rule":1,"always_allow":[…],"never_allow":[…]}],"policy":{"title","content","updated_at"}}。
 * 命令在 op_delay 秒后完成并推 CC_EV_USER_SETTINGS（req 0）与 DONE / FAILED；修改立即乐观生效并带 pending，失败时逐字段
 * 回滚，同真实核心的合同（chatly_core.h 用户设置一节）。没加载过时 get 返回 source none，patch 不受理。 */
#include "fake_core_internal.h"

#define US_SKIP_MAX 20
#define US_EXC_MAX 200
enum { K_LOAD, K_PATCH, K_RESET, K_EXC_LOAD, K_EXC_SET, K_POLICY };
typedef struct {
    int vis[4];                  /* last_seen, phone, friend_request, group_invite */
    bool b[8];                   /* discoverable, read_receipts, notify_private, notify_group, preview, link_preview, tr_receive, tr_keep */
    char target[8];
    char skip[US_SKIP_MAX][8];
    int nskip;
} us_set;
static const char *const VIS_KEYS[4] = { "last_seen_visibility", "phone_visibility", "friend_request_policy", "group_invite_policy" };
static const char *const B_KEYS[8] = { "discoverable_by_phone", "read_receipts_enabled", "notify_private", "notify_group",
                                       "notify_show_preview", "link_preview_enabled", "translate_receive_auto", "translate_keep_original" };
#define PEND_TARGET 12
#define PEND_SKIP 13   /* 位序：0..3 vis，4..11 bool */

typedef struct { char always[US_EXC_MAX][40], never[US_EXC_MAX][40]; int na, nn; } us_exc;
struct fk_us {
    bool supported, loaded;
    unsigned feat_off;             /* 权益里没开通的功能位（1u << CC_FEAT_*）；夹具 "features": {"auto_translate_settings":false,"translation_zh":false} */
    us_set cur;
    unsigned pend_count[14];       /* 每个字段在途的修改数 */
    us_exc exc[4];
    char ptitle[96], pcontent[1024], pupdated[40];
    struct { cc_req req; int kind; double at; us_set old; unsigned mask; us_set newv; char a[16]; int rule; us_exc ex; } ops[16];
    int nops;
    int fail_n, fail_status, fail_loads;
    int calls[8];
};
static struct fk_us *U(void *core) { return ((fake_core *)core)->us; }
static void copy(char *dst, size_t cap, const char *s) { snprintf(dst, cap, "%s", s ? s : ""); }

static void parse_set(us_set *s, const jl_val *o) {
    for (int i = 0; i < 4; i++) s->vis[i] = (int)jl_num(o, VIS_KEYS[i], s->vis[i]);
    for (int i = 0; i < 8; i++) s->b[i] = jl_bool(o, B_KEYS[i], s->b[i]);
    const jl_val *t = jl_get(o, "translate_target_lang");
    if (t && t->type == JL_STR) copy(s->target, sizeof s->target, t->str);
    const jl_val *sk = jl_get(o, "translate_skip_langs");
    if (sk) {
        s->nskip = 0;
        for (size_t i = 0; i < jl_count(sk) && s->nskip < US_SKIP_MAX; i++) {
            const jl_val *x = jl_at(sk, i);
            if (x && x->type == JL_STR) copy(s->skip[s->nskip++], sizeof s->skip[0], x->str);
        }
    }
}
void fki_us_parse(fake_core *fk, const jl_val *root) {
    const jl_val *o = jl_get(root, "user_settings");
    if (!o || o->type != JL_OBJ) return;
    struct fk_us *u = calloc(1, sizeof *u);
    if (!u) return;
    fk->us = u;
    u->supported = jl_bool(o, "supported", true);
    const jl_val *ft = jl_get(o, "features");
    if (!jl_bool(ft, "auto_translate_settings", true)) u->feat_off |= 1u << CC_FEAT_AUTO_TRANSLATE_SETTINGS;
    if (!jl_bool(ft, "translation_zh", true)) u->feat_off |= 1u << CC_FEAT_TRANSLATION_ZH;
    for (int i = 0; i < 4; i++) u->cur.vis[i] = 0;
    for (int i = 0; i < 8; i++) u->cur.b[i] = i != 6;   /* 默认：只有自动翻译关 */
    parse_set(&u->cur, jl_get(o, "settings"));
    const jl_val *ex = jl_get(o, "exceptions");
    for (size_t i = 0; i < jl_count(ex); i++) {
        const jl_val *e = jl_at(ex, i);
        int r = (int)jl_num(e, "rule", 0);
        if (r < 1 || r > 3) continue;
        for (int k = 0; k < 2; k++) {
            const jl_val *a = jl_get(e, k ? "never_allow" : "always_allow");
            for (size_t j = 0; j < jl_count(a) && (k ? u->exc[r].nn : u->exc[r].na) < US_EXC_MAX; j++) {
                const jl_val *x = jl_at(a, j);
                if (x && x->type == JL_STR) copy(k ? u->exc[r].never[u->exc[r].nn++] : u->exc[r].always[u->exc[r].na++], 40, x->str);
            }
        }
    }
    const jl_val *p = jl_get(o, "policy");
    copy(u->ptitle, sizeof u->ptitle, p && jl_str(p, "title") ? jl_str(p, "title") : "Privacy policy");
    copy(u->pcontent, sizeof u->pcontent, p && jl_str(p, "content") ? jl_str(p, "content") : "Your privacy matters.\n\nThis is a sample policy text.");
    copy(u->pupdated, sizeof u->pupdated, p && jl_str(p, "updated_at") ? jl_str(p, "updated_at") : "2026-11-01T00:00:00Z");
}
void fki_us_free(fake_core *fk) {
    free(fk->us);
    fk->us = NULL;
}

/* ------------------------------------------------------------------ JSON */
static void w_set(sb *b, const us_set *s) {
    bool any = false;
    fki_sb_put(b, "{");
    for (int i = 0; i < 4; i++) fki_kv_int(b, &any, VIS_KEYS[i], s->vis[i]);
    for (int i = 0; i < 8; i++) fki_kv_bool(b, &any, B_KEYS[i], s->b[i]);
    fki_sb_key(b, &any, "translate_target_lang");
    if (s->target[0]) fki_sb_qstr(b, s->target);
    else fki_sb_put(b, "null");
    fki_sb_key(b, &any, "translate_skip_langs");
    fki_sb_put(b, "[");
    for (int i = 0; i < s->nskip; i++) {
        if (i) fki_sb_put(b, ",");
        fki_sb_qstr(b, s->skip[i]);
    }
    fki_sb_put(b, "]}");
}
static void w_exc(sb *b, int rule, const us_exc *e) {
    char t[32];
    snprintf(t, sizeof t, "{\"rule\":%d,\"always_allow\":[", rule);
    fki_sb_put(b, t);
    for (int i = 0; i < e->na; i++) {
        if (i) fki_sb_put(b, ",");
        fki_sb_qstr(b, e->always[i]);
    }
    fki_sb_put(b, "],\"never_allow\":[");
    for (int i = 0; i < e->nn; i++) {
        if (i) fki_sb_put(b, ",");
        fki_sb_qstr(b, e->never[i]);
    }
    fki_sb_put(b, "]}");
}
static int s_get(void *core, char *buf, size_t cap) {
    struct fk_us *u = U(core);
    sb b = { 0 };
    if (cap) buf[0] = 0;
    if (!u->loaded) {
        fki_sb_put(&b, "{\"source\":\"none\",\"supported\":null,\"updated_at\":null,\"pending\":[],\"settings\":{}}");
        return fki_copy_out(&b, buf, cap);
    }
    fki_sb_put(&b, u->supported ? "{\"source\":\"server\",\"supported\":true,\"updated_at\":\"2026-12-01T00:00:00Z\",\"pending\":["
                                : "{\"source\":\"server\",\"supported\":false,\"updated_at\":null,\"pending\":[");
    bool first = true;
    for (int i = 0; i < 14; i++) {
        if (!u->pend_count[i]) continue;
        const char *k = i < 4 ? VIS_KEYS[i] : i < 12 ? B_KEYS[i - 4] : i == 12 ? "translate_target_lang" : "translate_skip_langs";
        if (!first) fki_sb_put(&b, ",");
        first = false;
        fki_sb_qstr(&b, k);
    }
    fki_sb_put(&b, "],\"settings\":");
    w_set(&b, &u->cur);
    fki_sb_put(&b, "}");
    return fki_copy_out(&b, buf, cap);
}

/* ------------------------------------------------------------------ 命令 */
static cc_req queue(void *core, int kind) {
    fake_core *fk = core;
    struct fk_us *u = fk->us;
    if (u->nops >= (int)(sizeof u->ops / sizeof u->ops[0])) return 0;
    u->calls[kind]++;
    cc_req req = ++fk->next_req;
    memset(&u->ops[u->nops], 0, sizeof u->ops[0]);
    u->ops[u->nops].req = req;
    u->ops[u->nops].kind = kind;
    u->ops[u->nops].at = fk->now + fk->op_delay;
    return (u->nops++, req);
}
static void changed(fake_core *fk) { fki_push_event(fk, 0, CC_EV_USER_SETTINGS, "{\"source\":\"server\",\"pending\":0}"); }
static cc_req s_load(void *core) { return queue(core, K_LOAD); }
static cc_req s_patch(void *core, const char *json) {
    struct fk_us *u = U(core);
    jl_doc *d = jl_parse(json ? json : "", json ? strlen(json) : 0, NULL, 0);
    const jl_val *o = jl_root(d);
    if (!u->loaded || !o || o->type != JL_OBJ || !o->len) {
        jl_free(d);
        return 0;
    }
    unsigned mask = 0;
    for (int i = 0; i < 4; i++) if (jl_get(o, VIS_KEYS[i])) mask |= 1u << i;
    for (int i = 0; i < 8; i++) if (jl_get(o, B_KEYS[i])) mask |= 1u << (i + 4);
    if (jl_get(o, "translate_target_lang")) mask |= 1u << PEND_TARGET;
    if (jl_get(o, "translate_skip_langs")) mask |= 1u << PEND_SKIP;
    if (!mask) {
        jl_free(d);
        return 0;
    }
    cc_req req = queue(core, K_PATCH);
    if (!req) {
        jl_free(d);
        return 0;
    }
    int k = u->nops - 1;
    u->ops[k].old = u->cur;
    u->ops[k].mask = mask;
    parse_set(&u->cur, o);
    u->ops[k].newv = u->cur;
    for (int i = 0; i < 14; i++) if (mask & (1u << i)) u->pend_count[i]++;
    jl_free(d);
    changed(core);
    return req;
}
static cc_req s_notif_reset(void *core) { return U(core)->loaded ? queue(core, K_RESET) : 0; }
static cc_req s_exc_load(void *core, int rule) {
    if (rule < 0 || rule > 3) return 0;
    cc_req r = queue(core, K_EXC_LOAD);
    if (r) U(core)->ops[U(core)->nops - 1].rule = rule;
    return r;
}
static cc_req s_exc_set(void *core, int rule, const char *a, const char *n) {
    struct fk_us *u = U(core);
    if (rule < 1 || rule > 3) return 0;
    us_exc ex = { 0 };
    for (int k = 0; k < 2; k++) {
        const char *j = k ? n : a;
        jl_doc *d = jl_parse(j && *j ? j : "[]", strlen(j && *j ? j : "[]"), NULL, 0);
        const jl_val *arr = jl_root(d);
        for (size_t i = 0; arr && i < jl_count(arr); i++) {
            const jl_val *x = jl_at(arr, i);
            if (!x || x->type != JL_STR) continue;
            int *cnt = k ? &ex.nn : &ex.na;
            if (*cnt >= US_EXC_MAX) { jl_free(d); return 0; }
            copy(k ? ex.never[(*cnt)++] : ex.always[(*cnt)++], 40, x->str);
        }
        jl_free(d);
    }
    for (int i = 0; i < ex.na; i++)
        for (int j = 0; j < ex.nn; j++) if (!strcmp(ex.always[i], ex.never[j])) return 0;   /* 两表不相交 */
    cc_req r = queue(core, K_EXC_SET);
    if (!r) return 0;
    u->ops[u->nops - 1].rule = rule;
    u->ops[u->nops - 1].ex = ex;
    return r;
}
static cc_req s_policy_load(void *core, const char *lang) {
    cc_req r = queue(core, K_POLICY);
    if (r) copy(U(core)->ops[U(core)->nops - 1].a, sizeof U(core)->ops[0].a, lang);
    return r;
}

static void fail_event(fake_core *fk, cc_req req, int status) {
    sb b = { 0 };
    bool any = false;
    fki_sb_put(&b, "{");
    fki_kv_int(&b, &any, "fail", status >= 500 ? CC_FAIL_SERVER : CC_FAIL_OFFLINE);
    fki_kv_str(&b, &any, "kind", status >= 500 ? "server" : "offline");
    fki_kv_int(&b, &any, "status", status);
    fki_sb_put(&b, "}");
    fki_push_sb(fk, req, CC_EV_FAILED, &b);
}
static void complete(fake_core *fk, int k) {
    struct fk_us *u = fk->us;
    typeof(u->ops[0]) op = u->ops[k];
    memmove(&u->ops[k], &u->ops[k + 1], sizeof u->ops[0] * (size_t)(u->nops - k - 1));
    u->nops--;
    sb b = { 0 };
    if (op.kind == K_PATCH) {
        for (int i = 0; i < 14; i++) if (op.mask & (1u << i)) u->pend_count[i]--;
        if (u->fail_n > 0) {   /* 逐字段回滚（之后又被改过的字段不回滚：这里只在值仍等于本次修改的值时回滚） */
            u->fail_n--;
            for (int i = 0; i < 4; i++) if ((op.mask & (1u << i)) && u->cur.vis[i] == op.newv.vis[i]) u->cur.vis[i] = op.old.vis[i];
            for (int i = 0; i < 8; i++) if ((op.mask & (1u << (i + 4))) && u->cur.b[i] == op.newv.b[i]) u->cur.b[i] = op.old.b[i];
            if (op.mask & (1u << PEND_TARGET)) copy(u->cur.target, sizeof u->cur.target, op.old.target);
            if (op.mask & (1u << PEND_SKIP)) {
                memcpy(u->cur.skip, op.old.skip, sizeof u->cur.skip);
                u->cur.nskip = op.old.nskip;
            }
            changed(fk);
            fail_event(fk, op.req, u->fail_status ? u->fail_status : 500);
            return;
        }
        changed(fk);
    }
    if ((op.kind == K_LOAD || op.kind == K_RESET) && u->fail_loads > 0) {
        u->fail_loads--;
        fail_event(fk, op.req, 0);
        return;
    }
    switch (op.kind) {
    case K_LOAD:
    case K_PATCH:
    case K_RESET:
        if (op.kind == K_LOAD) u->loaded = true;
        if (op.kind == K_RESET) {
            u->cur.b[2] = u->cur.b[3] = u->cur.b[4] = true;
            changed(fk);
        }
        if (!u->supported && op.kind == K_LOAD) {
            fki_push_event(fk, op.req, CC_EV_DONE, "{\"supported\":false}");
            changed(fk);
            return;
        }
        fki_sb_put(&b, "{\"settings\":");
        w_set(&b, &u->cur);
        fki_sb_put(&b, op.kind == K_RESET ? ",\"updated_at\":\"2026-12-01T00:00:00Z\",\"supported\":true,\"rooms_reset\":3}"
                                          : ",\"updated_at\":\"2026-12-01T00:00:00Z\",\"supported\":true}");
        fki_push_sb(fk, op.req, CC_EV_DONE, &b);
        if (op.kind == K_LOAD) changed(fk);
        return;
    case K_EXC_LOAD:
        fki_sb_put(&b, "{\"rules\":[");
        for (int r = 1, n = 0; r <= 3; r++) {
            if (op.rule && op.rule != r) continue;
            if (n++) fki_sb_put(&b, ",");
            w_exc(&b, r, &u->exc[r]);
        }
        fki_sb_put(&b, "]}");
        fki_push_sb(fk, op.req, CC_EV_DONE, &b);
        return;
    case K_EXC_SET:
        if (u->fail_n > 0) {
            u->fail_n--;
            fail_event(fk, op.req, u->fail_status ? u->fail_status : 500);
            return;
        }
        u->exc[op.rule] = op.ex;
        w_exc(&b, op.rule, &u->exc[op.rule]);
        fki_push_sb(fk, op.req, CC_EV_DONE, &b);
        return;
    case K_POLICY:
        if (u->fail_loads > 0) {
            u->fail_loads--;
            fail_event(fk, op.req, 0);
            return;
        }
        fki_sb_put(&b, "{\"key\":\"privacy\",\"title\":");
        fki_sb_qstr(&b, u->ptitle);
        fki_sb_put(&b, ",\"content\":");
        fki_sb_qstr(&b, u->pcontent);
        fki_sb_put(&b, ",\"updated_at\":");
        fki_sb_qstr(&b, u->pupdated);
        fki_sb_put(&b, "}");
        fki_push_sb(fk, op.req, CC_EV_DONE, &b);
        return;
    }
}
double fki_tick_us(fake_core *fk, double now) {
    struct fk_us *u = fk->us;
    if (!u) return -1;
    for (int k = 0; k < u->nops;) {
        if (now >= u->ops[k].at) complete(fk, k);
        else k++;
    }
    double next = -1;
    for (int k = 0; k < u->nops; k++)
        if (next < 0 || u->ops[k].at - now < next) next = u->ops[k].at - now;
    return next;
}

static bool s_feature(void *core, int f) { return !(U(core)->feat_off & (1u << f)); }
static const bridge_us_ops FAKE_OPS = { s_load, s_get, s_patch, s_notif_reset, s_exc_load, s_exc_set, s_policy_load, s_feature };
const bridge_us_ops *fki_us_ops(const fake_core *fk) { return fk && fk->us ? &FAKE_OPS : NULL; }

/* ------------------------------------------------------------------ 测试开关与观察 */
void fake_core_us_set_feature(fake_core *fk, int feature, bool on) {
    if (!fk || !fk->us) return;
    if (on) fk->us->feat_off &= ~(1u << feature);
    else fk->us->feat_off |= 1u << feature;
}
void fake_core_us_fail(fake_core *fk, int n, int status) {
    if (!fk || !fk->us) return;
    fk->us->fail_n = n;
    fk->us->fail_status = status;
}
void fake_core_us_fail_loads(fake_core *fk, int n) {
    if (fk && fk->us) fk->us->fail_loads = n;
}
int fake_core_us_calls(const fake_core *fk, int kind) { return fk && fk->us && kind >= 0 && kind < 8 ? fk->us->calls[kind] : 0; }
