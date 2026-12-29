/* 假核心：账号页（022 T050）——本人资料与头像、改密码、登录设备、登录记录、删除账号、反馈、用户协议。只有夹具根上有 "account" 时
 * 启用（bridge_source.account 非 NULL）。
 *
 * 夹具 "account"：{"me":{"nickname","signature","username"},"password":"当前密码","devices":[{"device_id","device_name","platform",
 * "last_seen_at","current"}],"history":[{"id","ip_address","login_method","login_at","success","failure_reason","device_info":{"device_name",
 * "platform"}}],"agreement":{"title","content"（HTML）,"configured"}}。命令在 op_delay 秒后完成并推 DONE / FAILED，合同同真实核心
 * （chatly_core.h 账号页一节）：改密码旧密码错 FAILED status 400 / code 42201；登录记录按 offset / limit 分页并给 has_more。 */
#include "fake_core_internal.h"

#define AC_DEV_MAX 32
#define AC_HIST_MAX 120
enum { K_ME, K_PROFILE, K_AVATAR, K_PASSWORD, K_DEVICES, K_REVOKE, K_REVOKE_OTHERS, K_HISTORY, K_DELETE, K_FEEDBACK, K_AGREEMENT, K_KINDS };
typedef struct { char id[48], name[96], platform[24], seen[32]; bool current; } ac_dev;
typedef struct { char id[32], ip[48], method[24], at[32], reason[64], dname[64], dplat[24]; bool success; } ac_hist;

struct fk_acct {
    char nickname[96], signature[160], username[64], password[64];
    ac_dev dev[AC_DEV_MAX];
    int ndev;
    ac_hist hist[AC_HIST_MAX];
    int nhist;
    char atitle[96], acontent[2048];
    bool aconfigured;
    struct { cc_req req; int kind; double at; char a[128], b[256]; int off, lim; } ops[16];
    int nops;
    int fail_n, fail_status, fail_code, fail_loads;
    int calls[K_KINDS];
    char last_feedback[256], last_category[24], last_log[64];
    int last_shots;
    char last_avatar[128];
    bool deleted;
};
static struct fk_acct *A(void *core) { return ((fake_core *)core)->ac; }
static void copy(char *dst, size_t cap, const char *s) { snprintf(dst, cap, "%s", s ? s : ""); }

void fki_acct_parse(fake_core *fk, const jl_val *root) {
    const jl_val *o = jl_get(root, "account");
    if (!o || o->type != JL_OBJ) return;
    struct fk_acct *a = calloc(1, sizeof *a);
    if (!a) return;
    fk->ac = a;
    const jl_val *me = jl_get(o, "me");
    copy(a->nickname, sizeof a->nickname, jl_str(me, "nickname"));
    copy(a->signature, sizeof a->signature, jl_str(me, "signature"));
    copy(a->username, sizeof a->username, jl_str(me, "username"));
    copy(a->password, sizeof a->password, jl_str(o, "password") ? jl_str(o, "password") : "secreto1");
    const jl_val *ds = jl_get(o, "devices");
    for (size_t i = 0; i < jl_count(ds) && a->ndev < AC_DEV_MAX; i++) {
        const jl_val *d = jl_at(ds, i);
        ac_dev *v = &a->dev[a->ndev++];
        copy(v->id, sizeof v->id, jl_str(d, "device_id"));
        copy(v->name, sizeof v->name, jl_str(d, "device_name"));
        copy(v->platform, sizeof v->platform, jl_str(d, "platform"));
        copy(v->seen, sizeof v->seen, jl_str(d, "last_seen_at"));
        v->current = jl_bool(d, "current", false);
    }
    const jl_val *hs = jl_get(o, "history");
    for (size_t i = 0; i < jl_count(hs) && a->nhist < AC_HIST_MAX; i++) {
        const jl_val *d = jl_at(hs, i);
        ac_hist *v = &a->hist[a->nhist++];
        copy(v->id, sizeof v->id, jl_str(d, "id"));
        copy(v->ip, sizeof v->ip, jl_str(d, "ip_address"));
        copy(v->method, sizeof v->method, jl_str(d, "login_method"));
        copy(v->at, sizeof v->at, jl_str(d, "login_at"));
        copy(v->reason, sizeof v->reason, jl_str(d, "failure_reason"));
        copy(v->dname, sizeof v->dname, jl_str(jl_get(d, "device_info"), "device_name"));
        copy(v->dplat, sizeof v->dplat, jl_str(jl_get(d, "device_info"), "platform"));
        v->success = jl_bool(d, "success", true);
    }
    const jl_val *ag = jl_get(o, "agreement");
    copy(a->atitle, sizeof a->atitle, jl_str(ag, "title") ? jl_str(ag, "title") : "Terms of Service");
    copy(a->acontent, sizeof a->acontent, jl_str(ag, "content") ? jl_str(ag, "content") : "<p>Sample terms.</p>");
    a->aconfigured = jl_bool(ag, "configured", true);
}
void fki_acct_free(fake_core *fk) {
    free(fk->ac);
    fk->ac = NULL;
}

static cc_req queue(void *core, int kind, const char *a, const char *b2) {
    fake_core *fk = core;
    struct fk_acct *s = fk->ac;
    if (s->nops >= (int)(sizeof s->ops / sizeof s->ops[0])) return 0;
    s->calls[kind]++;
    cc_req req = ++fk->next_req;
    memset(&s->ops[s->nops], 0, sizeof s->ops[0]);
    s->ops[s->nops].req = req;
    s->ops[s->nops].kind = kind;
    s->ops[s->nops].at = fk->now + fk->op_delay;
    copy(s->ops[s->nops].a, sizeof s->ops[0].a, a);
    copy(s->ops[s->nops].b, sizeof s->ops[0].b, b2);
    s->nops++;
    return req;
}
static cc_req s_me_load(void *core, const char *uid) { (void)uid; return queue(core, K_ME, NULL, NULL); }
static int s_me_get(void *core, const char *uid, char *buf, size_t cap) {
    struct fk_acct *a = A(core);
    sb b = { 0 };
    bool any = false;
    if (cap) buf[0] = 0;
    fki_sb_put(&b, "{");
    fki_kv_str(&b, &any, "user_id", uid);
    fki_kv_str(&b, &any, "username", a->username);
    fki_kv_str(&b, &any, "nickname", a->nickname);
    fki_kv_str(&b, &any, "signature", a->signature);
    fki_sb_put(&b, "}");
    return fki_copy_out(&b, buf, cap);
}
static int chars(const char *s) {
    int n = 0, a, e;
    bridge_utf8_trim(s ? s : "", (int)strlen(s ? s : ""), &a, &e);
    for (int i = a; i < e; i++) if (((unsigned char)s[i] & 0xC0) != 0x80) n++;
    return n;
}
static cc_req s_profile_update(void *core, const char *nick, const char *sig) {
    if ((!nick && !sig) || (nick && (chars(nick) < 1 || chars(nick) > 50)) || (sig && chars(sig) > 70)) return 0;
    return queue(core, K_PROFILE, nick, sig);
}
static cc_req s_avatar_set(void *core, const char *path) { return path && *path ? queue(core, K_AVATAR, path, NULL) : 0; }
static cc_req s_password_change(void *core, const char *o, const char *n) {
    if (!o || !*o || !n || strlen(n) < 6 || strlen(n) > 128 || !strcmp(o, n)) return 0;
    return queue(core, K_PASSWORD, o, n);
}
static cc_req s_devices_load(void *core) { return queue(core, K_DEVICES, NULL, NULL); }
static cc_req s_device_revoke(void *core, const char *id) {
    struct fk_acct *a = A(core);
    for (int i = 0; id && i < a->ndev; i++)
        if (!strcmp(a->dev[i].id, id) && a->dev[i].current) return 0;   /* 本机不能这样下线 */
    return id ? queue(core, K_REVOKE, id, NULL) : 0;
}
static cc_req s_devices_revoke_others(void *core) { return queue(core, K_REVOKE_OTHERS, NULL, NULL); }
static cc_req s_history_load(void *core, int off, int lim) {
    cc_req r = queue(core, K_HISTORY, NULL, NULL);
    if (r) {
        struct fk_acct *a = A(core);
        a->ops[a->nops - 1].off = off < 0 ? 0 : off;
        a->ops[a->nops - 1].lim = lim <= 0 ? 20 : lim > 100 ? 100 : lim;
    }
    return r;
}
static cc_req s_account_delete(void *core) { return queue(core, K_DELETE, NULL, NULL); }
static cc_req s_feedback_submit(void *core, const cc_feedback *in) {
    if (!in || chars(in->content) < 1 || chars(in->content) > 2000 || in->n_screenshots > 4) return 0;
    struct fk_acct *a = A(core);
    copy(a->last_feedback, sizeof a->last_feedback, in->content);
    copy(a->last_category, sizeof a->last_category, in->category);
    copy(a->last_log, sizeof a->last_log, in->log_path);
    a->last_shots = (int)in->n_screenshots;
    return queue(core, K_FEEDBACK, NULL, NULL);
}
static cc_req s_agreement_load(void *core) { return queue(core, K_AGREEMENT, NULL, NULL); }

static void fail_event(fake_core *fk, cc_req req, int status, int code) {
    sb b = { 0 };
    bool any = false;
    fki_sb_put(&b, "{");
    fki_kv_int(&b, &any, "fail", status >= 500 ? CC_FAIL_SERVER : status >= 400 ? CC_FAIL_FORBIDDEN : CC_FAIL_OFFLINE);
    fki_kv_int(&b, &any, "status", status);
    if (code) fki_kv_int(&b, &any, "code", code);
    fki_sb_put(&b, "}");
    fki_push_sb(fk, req, CC_EV_FAILED, &b);
}
static void w_user(sb *b, const struct fk_acct *a) {
    bool any = false;
    fki_sb_put(b, "{");
    fki_kv_str(b, &any, "username", a->username);
    fki_kv_str(b, &any, "nickname", a->nickname);
    fki_kv_str(b, &any, "signature", a->signature);
    fki_sb_put(b, "}");
}
static void complete(fake_core *fk, int k) {
    struct fk_acct *a = fk->ac;
    typeof(a->ops[0]) op = a->ops[k];
    memmove(&a->ops[k], &a->ops[k + 1], sizeof a->ops[0] * (size_t)(a->nops - k - 1));
    a->nops--;
    bool is_load = op.kind == K_ME || op.kind == K_DEVICES || op.kind == K_HISTORY || op.kind == K_AGREEMENT;
    if (is_load ? a->fail_loads > 0 : a->fail_n > 0) {
        if (is_load) a->fail_loads--;
        else a->fail_n--;
        fail_event(fk, op.req, a->fail_status ? a->fail_status : 500, a->fail_code);
        return;
    }
    sb b = { 0 };
    switch (op.kind) {
    case K_ME:
        fki_push_event(fk, op.req, CC_EV_DONE, "{}");
        return;
    case K_PROFILE:
        if (op.a[0]) copy(a->nickname, sizeof a->nickname, op.a);
        if (op.b[0] || op.a[0] == 0) copy(a->signature, sizeof a->signature, op.b);
        w_user(&b, a);
        fki_push_sb(fk, op.req, CC_EV_DONE, &b);
        return;
    case K_AVATAR:
        copy(a->last_avatar, sizeof a->last_avatar, op.a);
        fki_push_event(fk, op.req, CC_EV_DONE, "{\"avatar_url\":null,\"user\":null}");
        return;
    case K_PASSWORD:
        if (strcmp(op.a, a->password) != 0) {
            fail_event(fk, op.req, 400, 42201);
            return;
        }
        copy(a->password, sizeof a->password, op.b);
        fki_push_event(fk, op.req, CC_EV_DONE, "{\"changed\":true}");
        return;
    case K_DEVICES:
        fki_sb_put(&b, "{\"devices\":[");
        for (int i = 0; i < a->ndev; i++) {
            bool any = false;
            if (i) fki_sb_put(&b, ",");
            fki_sb_put(&b, "{");
            fki_kv_str(&b, &any, "device_id", a->dev[i].id);
            fki_kv_str(&b, &any, "device_name", a->dev[i].name);
            fki_kv_str(&b, &any, "platform", a->dev[i].platform);
            fki_kv_str(&b, &any, "last_seen_at", a->dev[i].seen);
            fki_kv_str(&b, &any, "created_at", a->dev[i].seen);
            fki_sb_key(&b, &any, "revoked_at");
            fki_sb_put(&b, "null");
            fki_kv_bool(&b, &any, "current", a->dev[i].current);
            fki_sb_put(&b, "}");
        }
        fki_sb_put(&b, "]}");
        fki_push_sb(fk, op.req, CC_EV_DONE, &b);
        return;
    case K_REVOKE:
        for (int i = 0; i < a->ndev; i++)
            if (!strcmp(a->dev[i].id, op.a)) {
                memmove(&a->dev[i], &a->dev[i + 1], sizeof a->dev[0] * (size_t)(a->ndev - i - 1));
                a->ndev--;
                break;
            }
        fki_push_event(fk, op.req, CC_EV_DONE, "{\"already\":false}");
        return;
    case K_REVOKE_OTHERS: {
        int n = 0;
        for (int i = 0; i < a->ndev;)
            if (!a->dev[i].current) {
                memmove(&a->dev[i], &a->dev[i + 1], sizeof a->dev[0] * (size_t)(a->ndev - i - 1));
                a->ndev--;
                n++;
            } else i++;
        char t[64];
        snprintf(t, sizeof t, "{\"revoked\":%d,\"failed\":0}", n);
        fki_push_event(fk, op.req, CC_EV_DONE, t);
        return;
    }
    case K_HISTORY: {
        fki_sb_put(&b, "{\"items\":[");
        int end = op.off + op.lim < a->nhist ? op.off + op.lim : a->nhist, n = 0;
        for (int i = op.off; i < end; i++, n++) {
            bool any = false;
            ac_hist *h = &a->hist[i];
            if (n) fki_sb_put(&b, ",");
            fki_sb_put(&b, "{");
            fki_kv_str(&b, &any, "id", h->id);
            fki_kv_str(&b, &any, "ip_address", h->ip);
            fki_kv_str(&b, &any, "login_method", h->method);
            fki_kv_str(&b, &any, "login_at", h->at);
            fki_kv_bool(&b, &any, "success", h->success);
            if (h->reason[0]) fki_kv_str(&b, &any, "failure_reason", h->reason);
            fki_sb_key(&b, &any, "device_info");
            if (h->dname[0]) {
                bool a2 = false;
                fki_sb_put(&b, "{");
                fki_kv_str(&b, &a2, "device_name", h->dname);
                fki_kv_str(&b, &a2, "platform", h->dplat);
                fki_sb_put(&b, "}");
            } else fki_sb_put(&b, "null");
            fki_sb_put(&b, "}");
        }
        char t[96];
        snprintf(t, sizeof t, "],\"has_more\":%s,\"next_offset\":%d}", end < a->nhist ? "true" : "false", end);
        fki_sb_put(&b, t);
        fki_push_sb(fk, op.req, CC_EV_DONE, &b);
        return;
    }
    case K_DELETE:
        a->deleted = true;
        fki_push_event(fk, op.req, CC_EV_DONE, "{\"deleted\":true}");
        return;
    case K_FEEDBACK:
        fki_push_event(fk, op.req, CC_EV_DONE, "{\"feedback_id\":\"fb-1\"}");
        return;
    case K_AGREEMENT: {
        bool any = false;
        fki_sb_put(&b, "{");
        fki_kv_str(&b, &any, "title", a->atitle);
        fki_kv_str(&b, &any, "content", a->acontent);
        fki_kv_bool(&b, &any, "configured", a->aconfigured);
        fki_sb_put(&b, "}");
        fki_push_sb(fk, op.req, CC_EV_DONE, &b);
        return;
    }
    }
}
double fki_tick_acct(fake_core *fk, double now) {
    struct fk_acct *a = fk->ac;
    if (!a) return -1;
    for (int k = 0; k < a->nops;) {
        if (now >= a->ops[k].at) complete(fk, k);
        else k++;
    }
    double next = -1;
    for (int k = 0; k < a->nops; k++)
        if (next < 0 || a->ops[k].at - now < next) next = a->ops[k].at - now;
    return next;
}

static const bridge_acct_ops FAKE_OPS = { s_me_load, s_me_get, s_profile_update, s_avatar_set, s_password_change, s_devices_load, s_device_revoke,
                                          s_devices_revoke_others, s_history_load, s_account_delete, s_feedback_submit, s_agreement_load };
const bridge_acct_ops *fki_acct_ops(const fake_core *fk) { return fk && fk->ac ? &FAKE_OPS : NULL; }

void fake_core_acct_fail(fake_core *fk, int n, int status, int code) {
    if (!fk || !fk->ac) return;
    fk->ac->fail_n = n;
    fk->ac->fail_status = status;
    fk->ac->fail_code = code;
}
void fake_core_acct_fail_loads(fake_core *fk, int n) {
    if (fk && fk->ac) fk->ac->fail_loads = n;
}
int fake_core_acct_calls(const fake_core *fk, int kind) { return fk && fk->ac && kind >= 0 && kind < K_KINDS ? fk->ac->calls[kind] : 0; }
const char *fake_core_acct_text(const fake_core *fk, int what) {
    if (!fk || !fk->ac) return "";
    struct fk_acct *a = fk->ac;
    switch (what) {
    case 0: return a->nickname;
    case 1: return a->signature;
    case 2: return a->last_feedback;
    case 3: return a->last_category;
    case 4: return a->last_avatar;
    case 5: return a->last_log;
    case 6: return a->password;
    default: return "";
    }
}
int fake_core_acct_value(const fake_core *fk, int what) {
    if (!fk || !fk->ac) return 0;
    return what == 0 ? fk->ac->last_shots : what == 1 ? fk->ac->ndev : what == 2 ? fk->ac->deleted : 0;
}
