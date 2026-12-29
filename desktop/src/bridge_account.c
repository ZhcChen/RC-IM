/* bridge：账号页（022 T050）。接口说明见 bridge_account.h。 */
#include "bridge_account.h"
#include "bridge_internal.h"
#include "platform/platform_common.h"

#define AC_REQS_MAX 16
#define AC_TMP_MAX 1100   /* 临时文件路径上限（调用方缓冲同为 1100） */

/* ------------------------------------------------------------------ 真实核心的回调表 */
static cc_req c_me_load(void *c, const char *uid) { return cc_user_profile_load(c, uid); }
static int c_me_get(void *c, const char *uid, char *buf, size_t cap) { return cc_user_profile_get(c, uid, buf, cap); }
static cc_req c_profile_update(void *c, const char *n, const char *s) { return cc_me_profile_update(c, n, s); }
static cc_req c_avatar_set(void *c, const char *p) { return cc_me_avatar_set(c, p); }
static cc_req c_password_change(void *c, const char *o, const char *n) { return cc_me_password_change(c, o, n); }
static cc_req c_devices_load(void *c) { return cc_devices_load(c); }
static cc_req c_device_revoke(void *c, const char *id) { return cc_device_revoke(c, id); }
static cc_req c_devices_revoke_others(void *c) { return cc_devices_revoke_others(c); }
static cc_req c_history_load(void *c, int off, int lim) { return cc_login_history_load(c, off, lim); }
static cc_req c_account_delete(void *c) { return cc_account_delete(c); }
static cc_req c_feedback_submit(void *c, const cc_feedback *in) { return cc_feedback_submit(c, in); }
static cc_req c_agreement_load(void *c) { return cc_agreement_load(c); }
const bridge_acct_ops bridge_acct_core_ops = {
    c_me_load, c_me_get, c_profile_update, c_avatar_set, c_password_change, c_devices_load, c_device_revoke,
    c_devices_revoke_others, c_history_load, c_account_delete, c_feedback_submit, c_agreement_load,
};

/* ------------------------------------------------------------------ 状态 */
enum { L_ME, L_DEVICES, L_HISTORY, L_AGREEMENT, L_N };
struct br_acct {
    cc_req ld[L_N];
    vm_me me;
    vm_devices dv;
    vm_device *ditems;
    vm_history hv;
    vm_login *hitems;
    int hcap, next_offset;
    cc_req hist_req;
    bool hist_more;                     /* 在途的是加载更多 */
    vm_agreement av;
    char *atitle, *atext;
    struct { cc_req req; int op; char key[64]; char tmp[AC_TMP_MAX]; } ops[AC_REQS_MAX];   /* tmp：本操作用完即删的临时文件 */
    int nops;
    bridge_acct_result res[8];
    int nres;
};
static const bridge_acct_ops *ops_of(const bridge *b) { return b ? b->src.account : NULL; }
static struct br_acct *ac_of(bridge *b) {
    if (!b->ac) b->ac = calloc(1, sizeof *b->ac);
    return b->ac;
}
bool bridge_acct_supported(const bridge *b) { return ops_of(b) != NULL; }

const vm_me *bridge_acct_me(const bridge *b) {
    static const vm_me EMPTY;
    return b && b->ac ? &b->ac->me : &EMPTY;
}
const vm_devices *bridge_acct_devices(const bridge *b) {
    static const vm_devices EMPTY;
    return b && b->ac ? &b->ac->dv : &EMPTY;
}
const vm_history *bridge_acct_history(const bridge *b) {
    static const vm_history EMPTY;
    return b && b->ac ? &b->ac->hv : &EMPTY;
}
const vm_agreement *bridge_acct_agreement(const bridge *b) {
    static const vm_agreement EMPTY;
    return b && b->ac ? &b->ac->av : &EMPTY;
}

static void cp(char *dst, size_t cap, const char *s) { br_copy_utf8(dst, cap, s ? s : ""); }

/* ------------------------------------------------------------------ 加载 */
void bridge_acct_me_load(bridge *b) {
    const bridge_acct_ops *o = ops_of(b);
    const char *self = bridge_self_id(b);
    if (!o || !o->me_load || !self || b->blocked) return;
    struct br_acct *a = ac_of(b);
    if (!a || a->ld[L_ME] || a->me.state == VM_LOAD_READY) return;
    a->ld[L_ME] = o->me_load(b->src.core, self);
    if (a->ld[L_ME]) a->me.state = VM_LOAD_LOADING;
    else a->me.state = VM_LOAD_FAILED;
}
void bridge_acct_devices_load(bridge *b) {
    const bridge_acct_ops *o = ops_of(b);
    struct br_acct *a = o && !b->blocked ? ac_of(b) : NULL;
    if (!a || a->ld[L_DEVICES]) return;
    a->ld[L_DEVICES] = o->devices_load(b->src.core);
    if (a->ld[L_DEVICES]) {
        if (a->dv.state != VM_LOAD_READY) a->dv.state = VM_LOAD_LOADING;
    } else if (a->dv.state != VM_LOAD_READY) a->dv.state = VM_LOAD_FAILED;
}
void bridge_acct_history_load(bridge *b, bool more) {
    const bridge_acct_ops *o = ops_of(b);
    struct br_acct *a = o && !b->blocked ? ac_of(b) : NULL;
    if (!a || a->hist_req || (more && !a->hv.has_more)) return;
    int off = more ? a->next_offset : 0;
    a->hist_req = o->history_load(b->src.core, off, BACCT_HISTORY_PAGE);
    a->hist_more = more;
    if (!a->hist_req) {
        if (more) a->hv.more_failed = true;
        else if (a->hv.state != VM_LOAD_READY) a->hv.state = VM_LOAD_FAILED;
        return;
    }
    if (more) {
        a->hv.more_loading = true;
        a->hv.more_failed = false;
    } else if (a->hv.state != VM_LOAD_READY) a->hv.state = VM_LOAD_LOADING;
}
void bridge_acct_agreement_load(bridge *b) {
    const bridge_acct_ops *o = ops_of(b);
    struct br_acct *a = o && !b->blocked ? ac_of(b) : NULL;
    if (!a || a->ld[L_AGREEMENT] || a->av.state == VM_LOAD_READY || a->av.state == VM_LOAD_FAILED) return;
    a->ld[L_AGREEMENT] = o->agreement_load(b->src.core);
    a->av.state = a->ld[L_AGREEMENT] ? VM_LOAD_LOADING : VM_LOAD_FAILED;
}

void bridge_acct_agreement_retry(bridge *b) {
    if (b && b->ac && b->ac->av.state == VM_LOAD_FAILED) b->ac->av.state = VM_LOAD_NONE;
    bridge_acct_agreement_load(b);
}

/* ------------------------------------------------------------------ 命令 */
/* 提交前先看有没有登记位：核心请求一旦提交就取消不回来，登记不下会丢结果（独立复核 2026-12-09） */
static bool op_room(const bridge *b) { return b && b->ac && b->ac->nops < AC_REQS_MAX; }
/* tmp：提交成功后由本操作持有，操作结束（完成、失败、取消、退出登录）时删除；提交没成功时当场删除 */
static bool track(bridge *b, cc_req r, int op, const char *key, const char *tmp) {
    struct br_acct *a = b->ac;
    if (!r || a->nops >= AC_REQS_MAX) {   /* 满了：调用方已用 op_room 在提交前挡住，这里只是兜底 */
        if (tmp && *tmp) plat_remove_file(tmp);
        return false;
    }
    a->ops[a->nops].req = r;
    a->ops[a->nops].op = op;
    cp(a->ops[a->nops].key, sizeof a->ops[0].key, key);
    cp(a->ops[a->nops].tmp, sizeof a->ops[0].tmp, tmp);
    a->nops++;
    return true;
}
bool bridge_acct_busy(const bridge *b, int op) {
    if (!b || !b->ac) return false;
    for (int i = 0; i < b->ac->nops; i++)
        if (b->ac->ops[i].op == op) return true;
    return false;
}
bool bridge_acct_device_busy(const bridge *b, const char *id) {
    if (!b || !b->ac || !id) return false;
    for (int i = 0; i < b->ac->nops; i++)
        if (b->ac->ops[i].op == BACCT_OP_REVOKE && !strcmp(b->ac->ops[i].key, id)) return true;
    return bridge_acct_busy(b, BACCT_OP_REVOKE_OTHERS);
}
static int chars_trimmed(const char *s) {   /* 去首尾空白后的字符数（码点） */
    int n = 0;
    if (!s) return 0;
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
    size_t len = strlen(s);
    while (len && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\n' || s[len - 1] == '\r')) len--;
    for (size_t i = 0; i < len; i++)
        if (((unsigned char)s[i] & 0xC0) != 0x80) n++;
    return n;
}
bool bridge_acct_profile_save(bridge *b, const char *nickname, const char *signature) {
    const bridge_acct_ops *o = ops_of(b);
    if (!o || b->blocked || !b->src.core || (!nickname && !signature)) return false;
    if (nickname && (chars_trimmed(nickname) < 1 || chars_trimmed(nickname) > BACCT_NICK_MAX)) return false;
    if (signature && chars_trimmed(signature) > BACCT_SIG_MAX) return false;
    struct br_acct *a = ac_of(b);
    if (!a || bridge_acct_busy(b, BACCT_OP_PROFILE)) return false;
    if (!op_room(b)) return false;
    return track(b, o->profile_update(b->src.core, nickname, signature), BACCT_OP_PROFILE, NULL, NULL);
}
/* 不受理时删调用方交出的临时文件；但同名文件正被在途操作使用（页面每次都用固定文件名）时不能删 */
static void reject_tmp(const struct br_acct *a, const char *path) {
    for (int i = 0; a && i < a->nops; i++)
        if (!strcmp(a->ops[i].tmp, path)) return;
    plat_remove_file(path);
}
bool bridge_acct_avatar_set(bridge *b, const char *path) {
    const bridge_acct_ops *o = ops_of(b);
    if (!path || !*path) return false;
    struct br_acct *a = ac_of(b);
    if (!o || b->blocked || !a || strlen(path) >= AC_TMP_MAX || bridge_acct_busy(b, BACCT_OP_AVATAR) || !op_room(b)) {
        reject_tmp(a, path);   /* 不受理也要删（path 是调用方交出的临时文件） */
        return false;
    }
    return track(b, o->avatar_set(b->src.core, path), BACCT_OP_AVATAR, NULL, path);
}
bool bridge_acct_password_change(bridge *b, const char *oldp, const char *newp) {
    const bridge_acct_ops *o = ops_of(b);
    if (!o || b->blocked || !oldp || !*oldp || !newp || strlen(newp) < BACCT_PASSWORD_MIN || strlen(newp) > 128 || !strcmp(oldp, newp)) return false;
    struct br_acct *a = ac_of(b);
    if (!a || bridge_acct_busy(b, BACCT_OP_PASSWORD)) return false;
    if (!op_room(b)) return false;
    return track(b, o->password_change(b->src.core, oldp, newp), BACCT_OP_PASSWORD, NULL, NULL);
}
bool bridge_acct_device_revoke(bridge *b, const char *id) {
    const bridge_acct_ops *o = ops_of(b);
    if (!o || b->blocked || !id || !*id) return false;
    struct br_acct *a = ac_of(b);
    if (!a || bridge_acct_device_busy(b, id)) return false;
    if (!op_room(b)) return false;
    return track(b, o->device_revoke(b->src.core, id), BACCT_OP_REVOKE, id, NULL);
}
bool bridge_acct_devices_revoke_others(bridge *b) {
    const bridge_acct_ops *o = ops_of(b);
    if (!o || b->blocked) return false;
    struct br_acct *a = ac_of(b);
    if (!a || bridge_acct_busy(b, BACCT_OP_REVOKE_OTHERS)) return false;
    if (!op_room(b)) return false;
    return track(b, o->devices_revoke_others(b->src.core), BACCT_OP_REVOKE_OTHERS, NULL, NULL);
}
bool bridge_acct_account_delete(bridge *b) {
    const bridge_acct_ops *o = ops_of(b);
    if (!o || b->blocked) return false;
    struct br_acct *a = ac_of(b);
    if (!a || bridge_acct_busy(b, BACCT_OP_DELETE)) return false;
    if (!op_room(b)) return false;
    return track(b, o->account_delete(b->src.core), BACCT_OP_DELETE, NULL, NULL);
}
bool bridge_acct_feedback(bridge *b, const char *content, const char *contact, const char *category, const char *const *shots, int nshots,
                          const char *log_path, const char *client_info_json) {
    const bridge_acct_ops *o = ops_of(b);
    bool has_log = log_path && *log_path;
    struct br_acct *a = o ? ac_of(b) : NULL;
    if (!o || b->blocked || chars_trimmed(content) < 1 || chars_trimmed(content) > BACCT_FEEDBACK_MAX || nshots < 0 ||
        nshots > BACCT_SHOTS_MAX || chars_trimmed(contact) > 200 || !a || (has_log && strlen(log_path) >= AC_TMP_MAX) ||
        bridge_acct_busy(b, BACCT_OP_FEEDBACK) || !op_room(b)) {
        if (has_log) reject_tmp(a, log_path);   /* 不受理也要删（log_path 是调用方交出的临时 zip） */
        return false;
    }
    cc_feedback in = { .content = content, .contact = contact && *contact ? contact : NULL, .category = category,
                       .screenshots = shots, .n_screenshots = (size_t)nshots, .log_path = log_path, .client_info_json = client_info_json };
    return track(b, o->feedback_submit(b->src.core, &in), BACCT_OP_FEEDBACK, NULL, has_log ? log_path : NULL);
}

/* ------------------------------------------------------------------ 事件 */
static void push_result(struct br_acct *a, const bridge_acct_result *r) {
    if (a->nres >= 8) {
        memmove(&a->res[0], &a->res[1], sizeof a->res[0] * 7);
        a->nres--;
    }
    a->res[a->nres++] = *r;
}
bool bridge_acct_take_result(bridge *b, bridge_acct_result *out) {
    if (!b || !b->ac || !b->ac->nres) return false;
    if (out) *out = b->ac->res[0];
    memmove(&b->ac->res[0], &b->ac->res[1], sizeof b->ac->res[0] * (size_t)(b->ac->nres - 1));
    b->ac->nres--;
    return true;
}

static void devices_done(bridge *b, const jl_val *o) {
    struct br_acct *a = b->ac;
    const jl_val *arr = jl_get(o, "devices");
    size_t n = jl_count(arr);
    if (n > BACCT_DEVICES_MAX) n = BACCT_DEVICES_MAX;
    vm_device *items = n ? calloc(n, sizeof *items) : NULL;
    int k = 0;
    for (int pass = 0; items && pass < 2; pass++)   /* 本机在前 */
        for (size_t i = 0; i < n; i++) {
            const jl_val *d = jl_at(arr, i);
            bool cur = jl_bool(d, "current", false);
            if ((pass == 0) != cur || (jl_get(d, "revoked_at") && jl_get(d, "revoked_at")->type == JL_STR)) continue;
            vm_device *v = &items[k++];
            cp(v->id, sizeof v->id, jl_str(d, "device_id"));
            cp(v->name, sizeof v->name, jl_str(d, "device_name"));
            cp(v->platform, sizeof v->platform, jl_str(d, "platform"));
            v->last_seen_ms = br_iso_to_ms(jl_str(d, "last_seen_at"));
            v->current = cur;
        }
    br_bury(b, GV_MEM, a->ditems);
    a->ditems = items;
    a->dv.items = items;
    a->dv.count = k;
    a->dv.state = VM_LOAD_READY;
}
static void history_done(bridge *b, const jl_val *o, bool more) {
    struct br_acct *a = b->ac;
    const jl_val *arr = jl_get(o, "items");
    size_t n = jl_count(arr);
    int base = more ? a->hv.count : 0;
    int need = base + (int)n;
    if (need > BACCT_HISTORY_MAX) need = BACCT_HISTORY_MAX;
    vm_login *items = need ? calloc((size_t)need, sizeof *items) : NULL;
    if (items && base) memcpy(items, a->hitems, sizeof *items * (size_t)base);
    int k = base;
    for (size_t i = 0; items && i < n && k < need; i++) {
        const jl_val *d = jl_at(arr, i);
        vm_login *v = &items[k++];
        cp(v->id, sizeof v->id, jl_str(d, "id"));
        cp(v->method, sizeof v->method, jl_str(d, "login_method"));
        cp(v->ip, sizeof v->ip, jl_str(d, "ip_address"));
        cp(v->failure, sizeof v->failure, jl_str(d, "failure_reason"));
        const jl_val *di = jl_get(d, "device_info");
        if (di && di->type == JL_OBJ) {
            const char *name = br_first_nz(jl_str(di, "device_name"), jl_str(di, "model"), jl_str(di, "name"));
            cp(v->device, sizeof v->device, name);
            cp(v->platform, sizeof v->platform, jl_str(di, "platform"));
        } else if (di && di->type == JL_STR) cp(v->device, sizeof v->device, di->str);
        if (!v->device[0]) cp(v->device, sizeof v->device, jl_str(d, "user_agent"));
        v->login_ms = br_iso_to_ms(jl_str(d, "login_at"));
        v->success = jl_bool(d, "success", true);
    }
    br_bury(b, GV_MEM, a->hitems);
    a->hitems = items;
    a->hv.items = items;
    a->hv.count = items ? k : 0;
    a->hv.has_more = jl_bool(o, "has_more", false) && a->hv.count < BACCT_HISTORY_MAX;
    a->next_offset = (int)jl_num(o, "next_offset", a->hv.count);
    int f = 0;
    for (int i = 0; i < a->hv.count; i++) if (!items[i].success) f++;
    a->hv.failures = f;
    a->hv.state = VM_LOAD_READY;
    a->hv.more_loading = a->hv.more_failed = false;
}
static void agreement_done(bridge *b, const jl_val *o) {
    struct br_acct *a = b->ac;
    br_bury(b, GV_MEM, a->atitle);
    br_bury(b, GV_MEM, a->atext);
    const char *html = jl_str(o, "content");
    size_t cap = (html ? strlen(html) : 0) + 8;
    a->atext = malloc(cap);
    if (a->atext) bridge_html_to_text(html, a->atext, cap);
    a->atitle = br_nz(jl_str(o, "title")) ? strdup(jl_str(o, "title")) : NULL;   /* strdup 失败得到 NULL，按没有标题（bridge_account.h 约定 title 可为 NULL） */
    a->av.title = a->atitle;
    a->av.text = a->atext;
    a->av.configured = jl_bool(o, "configured", true) && a->atext && a->atext[0];
    a->av.state = VM_LOAD_READY;
}
static void me_done(bridge *b) {
    struct br_acct *a = b->ac;
    const bridge_acct_ops *o = ops_of(b);
    const char *self = bridge_self_id(b);
    char *buf = NULL;
    if (o && o->me_get && self) {
        /* 放不下（CC_ERR_TOO_BIG）时换大缓冲区重取：8 KB 起每次 ×8，最多 4 MB；仍失败就不更新资料 */
        int rc = CC_ERR_TOO_BIG;
        for (size_t cap = 8192; rc == CC_ERR_TOO_BIG && cap <= (size_t)4 << 20; cap *= 8) {
            char *nb = realloc(buf, cap);
            if (!nb) break;
            buf = nb;
            buf[0] = 0;
            rc = o->me_get(b->src.core, self, buf, cap);
        }
        if (rc > 0 && buf && buf[0]) {
            jl_doc *d = jl_parse(buf, strlen(buf), NULL, 0);
            const jl_val *r = jl_root(d);
            cp(a->me.nickname, sizeof a->me.nickname, jl_str(r, "nickname"));
            cp(a->me.signature, sizeof a->me.signature, jl_str(r, "signature"));
            cp(a->me.username, sizeof a->me.username, jl_str(r, "username"));
            cp(a->me.avatar_url, sizeof a->me.avatar_url, jl_str(r, "avatar_url"));
            cp(a->me.avatar_key, sizeof a->me.avatar_key, jl_str(r, "avatar_object_key"));
            a->me.avs = bridge_avsrc(CC_IMAGE_USER_AVATAR, self, a->me.avatar_key, a->me.avatar_url);
            jl_free(d);
        }
    }
    free(buf);
    a->me.state = VM_LOAD_READY;
}

static void fill_fail(bridge_acct_result *r, const jl_val *o) {
    r->fail = (int)jl_num(o, "fail", CC_FAIL_UNKNOWN);
    r->http_status = (int)jl_num(o, "status", 0);
    r->code = (int)jl_num(o, "code", 0);
    br_copy_utf8(r->server_message, sizeof r->server_message, jl_str(o, "server_message"));
    br_copy_utf8(r->stage, sizeof r->stage, jl_str(o, "stage"));
}

bool br_acct_on_event(bridge *b, const cc_event *ev) {
    struct br_acct *a = b->ac;
    if (!a || !ops_of(b)) return false;
    if (!ev->req || (ev->kind != CC_EV_DONE && ev->kind != CC_EV_FAILED)) {
        if (!ev->req && ev->kind == CC_EV_USER_PROFILE && ev->message && bridge_self_id(b) && !strcmp(ev->message, bridge_self_id(b)) &&
            a->me.state == VM_LOAD_READY)
            me_done(b);   /* 资料缓存变了（别的设备改了昵称等） */
        return false;
    }
    bool done = ev->kind == CC_EV_DONE;
    jl_doc *d = ev->payload_json && ev->payload_json[0] ? jl_parse(ev->payload_json, strlen(ev->payload_json), NULL, 0) : NULL;
    const jl_val *o = jl_root(d);
    bool mine = false;
    int fail = (int)jl_num(o, "fail", 0);
    bool cancelled = !done && fail == CC_FAIL_CANCELLED;
    for (int w = 0; w < L_N && !mine; w++) {
        if (a->ld[w] != ev->req) continue;
        mine = true;
        a->ld[w] = 0;
        if (w == L_ME) {
            if (done) me_done(b);
            else a->me.state = cancelled ? VM_LOAD_NONE : VM_LOAD_FAILED;
        } else if (w == L_DEVICES) {
            if (done) devices_done(b, o);
            else if (a->dv.state != VM_LOAD_READY) a->dv.state = cancelled ? VM_LOAD_NONE : VM_LOAD_FAILED;
        } else if (w == L_AGREEMENT) {
            if (done) agreement_done(b, o);
            else a->av.state = cancelled ? VM_LOAD_NONE : VM_LOAD_FAILED;
        }
    }
    if (!mine && a->hist_req == ev->req) {
        mine = true;
        a->hist_req = 0;
        if (done) history_done(b, o, a->hist_more);
        else if (a->hist_more) a->hv.more_loading = false, a->hv.more_failed = !cancelled;
        else if (a->hv.state != VM_LOAD_READY) a->hv.state = cancelled ? VM_LOAD_NONE : VM_LOAD_FAILED;
    }
    for (int k = 0; k < a->nops && !mine; k++) {
        if (a->ops[k].req != ev->req) continue;
        mine = true;
        bridge_acct_result r = { .op = a->ops[k].op, .status = BRIDGE_RES_OK };
        snprintf(r.key, sizeof r.key, "%s", a->ops[k].key);
        if (a->ops[k].tmp[0]) plat_remove_file(a->ops[k].tmp);   /* 无论成功失败，核心已用完 */
        memmove(&a->ops[k], &a->ops[k + 1], sizeof a->ops[0] * (size_t)(a->nops - k - 1));
        a->nops--;
        if (done) {
            if (r.op == BACCT_OP_PROFILE) {
                cp(a->me.nickname, sizeof a->me.nickname, jl_str(o, "nickname"));
                cp(a->me.signature, sizeof a->me.signature, jl_str(o, "signature"));
            } else if (r.op == BACCT_OP_AVATAR) {
                const jl_val *u = jl_get(o, "user");
                const char *url = jl_str(u, "avatar_url");
                const char *key = jl_str(u, "avatar_object_key");
                if (!br_nz(url)) url = jl_str(o, "avatar_url");
                if (br_nz(url) || br_nz(key)) {
                    cp(a->me.avatar_url, sizeof a->me.avatar_url, url);
                    cp(a->me.avatar_key, sizeof a->me.avatar_key, key);
                    a->me.avs = bridge_avsrc(CC_IMAGE_USER_AVATAR, bridge_self_id(b), a->me.avatar_key, a->me.avatar_url);
                }
                if (a->me.state == VM_LOAD_READY) a->me.state = VM_LOAD_NONE;
                bridge_acct_me_load(b);   /* 同步刷新 cc_pf 缓存，确保资料页和头像地址一致 */
            } else if (r.op == BACCT_OP_REVOKE) {
                a->dv.state = a->dv.state;   /* 列表由界面随后重新加载 */
            } else if (r.op == BACCT_OP_REVOKE_OTHERS) {
                r.revoked = (int)jl_num(o, "revoked", 0);
                r.failed = (int)jl_num(o, "failed", 0);
            }
            if (r.op == BACCT_OP_REVOKE || r.op == BACCT_OP_REVOKE_OTHERS) bridge_acct_devices_load(b);
        } else if (cancelled) r.status = BRIDGE_RES_CANCELLED;
        else {
            r.status = BRIDGE_RES_FAILED;
            fill_fail(&r, o);
            if (r.op == BACCT_OP_REVOKE) bridge_acct_devices_load(b);   /* 失败也刷新（可能已被撤销） */
        }
        push_result(a, &r);
    }
    if (d) jl_free(d);
    return mine;
}

bool bridge_acct_notice(const bridge_acct_result *r, char *out, size_t cap) {
    if (!out || !cap) return false;
    out[0] = 0;
    if (!r || r->status == BRIDGE_RES_CANCELLED) return false;
    if (r->status == BRIDGE_RES_OK) {
        switch (r->op) {
        case BACCT_OP_PROFILE: snprintf(out, cap, "%s", TR(meProfileSaved)); return true;
        case BACCT_OP_AVATAR: snprintf(out, cap, "%s", TR(meProfileAvatarChanged)); return true;
        case BACCT_OP_REVOKE: snprintf(out, cap, "%s", TR(mineDevicesRevokedOk)); return true;
        case BACCT_OP_REVOKE_OTHERS:
            if (r->failed > 0) ui_trf(out, cap, I18N_usRevokeOthersPartial, (ui_arg[]){ UI_ARG_INT("failed", r->failed) }, 1);
            else ui_trf(out, cap, I18N_usRevokeOthersDone, (ui_arg[]){ UI_ARG_INT("count", r->revoked) }, 1);
            return true;
        default: return false;   /* 改密码、反馈由页面显示结果态 */
        }
    }
    const char *t;
    if (r->op == BACCT_OP_PASSWORD && r->code == 42201) t = TR(usPasswordWrongOld);
    else if (r->op == BACCT_OP_AVATAR && r->stage[0]) t = TR(meProfileAvatarFailed);
    else if (r->op == BACCT_OP_DELETE) t = TR(mineDeactivateFailed);
    else if (r->op == BACCT_OP_REVOKE) t = TR(mineDevicesRevokeFailed);
    else if (r->fail == CC_FAIL_OFFLINE) t = TR(meFailureNetwork);
    else if (r->fail == CC_FAIL_TIMEOUT) t = TR(meFailureTimeout);
    else if (r->fail == CC_FAIL_UNAUTHORIZED) t = TR(meFailureUnauthorized);
    else if (r->fail == CC_FAIL_FORBIDDEN) t = TR(meFailureForbidden);
    else if (r->fail == CC_FAIL_NOT_FOUND) t = TR(meFailureNotFound);
    else if (r->http_status == 429) t = TR(meFailureRateLimited);
    else if (r->fail == CC_FAIL_SERVER) t = TR(meFailureServer);
    else if (r->server_message[0]) {
        snprintf(out, cap, "%s", r->server_message);
        return true;
    } else if (r->http_status >= 400 && r->http_status < 500) t = TR(meFailureRejected);
    else t = TR(meFailureUnknown);
    snprintf(out, cap, "%s", t);
    return true;
}

/* ------------------------------------------------------------------ HTML → 纯文本 */
static int ci_prefix(const char *s, const char *p) {
    size_t n = strlen(p);
    for (size_t i = 0; i < n; i++)
        if (!s[i] || (s[i] | 32) != p[i]) return 0;
    return 1;
}
size_t bridge_html_to_text(const char *html, char *out, size_t cap) {
    if (!cap) return 0;
    out[0] = 0;
    if (!html) return 0;
    size_t n = 0;
    int nl = 2;   /* 行首状态：2 = 文首或空行之后（不再输出换行） */
    const char *p = html;
    #define PUT(c) do { if (n + 1 < cap) out[n++] = (c); } while (0)
    #define NEWLINE(k) do { while (nl < (k)) { PUT('\n'); nl++; } } while (0)
    while (*p) {
        if (*p == '<') {
            const char *e = strchr(p, '>');
            if (!e) break;
            const char *t = p + 1;
            bool closing = *t == '/';
            if (closing) t++;
            if (ci_prefix(t, "script") || ci_prefix(t, "style")) {
                const char *tag = ci_prefix(t, "script") ? "</script" : "</style";
                const char *q = e;
                while (*q && !ci_prefix(q, tag)) q++;
                const char *e2 = *q ? strchr(q, '>') : NULL;
                p = e2 ? e2 + 1 : q;
                continue;
            }
            bool block = ci_prefix(t, "p") && (t[1] == '>' || t[1] == ' ' || t[1] == '/') ? true : false;
            block = block || ci_prefix(t, "div") || ci_prefix(t, "br") || ci_prefix(t, "tr") || ci_prefix(t, "ul") || ci_prefix(t, "ol") ||
                    (ci_prefix(t, "h") && t[1] >= '1' && t[1] <= '6') || ci_prefix(t, "li") || ci_prefix(t, "blockquote");
            if (block) {
                bool para = closing && (ci_prefix(t, "p") || (ci_prefix(t, "h") && t[1] >= '1' && t[1] <= '6'));
                NEWLINE(para ? 2 : 1);
                if (!closing && ci_prefix(t, "li")) {
                    PUT((char)0xE2); PUT((char)0x80); PUT((char)0xA2); PUT(' ');   /* “• ” */
                    nl = 0;
                }
            }
            p = e + 1;
            continue;
        }
        if (*p == '&') {
            static const struct { const char *e; const char *r; } ENT[] = { { "&nbsp;", " " }, { "&amp;", "&" }, { "&lt;", "<" }, { "&gt;", ">" },
                                                                         { "&quot;", "\"" }, { "&#39;", "'" }, { "&apos;", "'" } };
            bool hit = false;
            for (size_t i = 0; i < sizeof ENT / sizeof ENT[0]; i++)
                if (!strncmp(p, ENT[i].e, strlen(ENT[i].e))) {
                    for (const char *r = ENT[i].r; *r; r++) PUT(*r);
                    p += strlen(ENT[i].e);
                    nl = 0;
                    hit = true;
                    break;
                }
            if (hit) continue;
        }
        if (*p == '\n' || *p == '\r' || *p == '\t') {   /* 源码里的换行当空格 */
            if (nl == 0 && n && out[n - 1] != ' ') PUT(' ');
            p++;
            continue;
        }
        if (*p == ' ' && (nl > 0 || (n && out[n - 1] == ' '))) {
            p++;
            continue;
        }
        PUT(*p);
        nl = 0;
        p++;
    }
    while (n && (out[n - 1] == '\n' || out[n - 1] == ' ')) n--;
    if (n >= cap) n = cap - 1;
    out[n] = 0;
    #undef PUT
    #undef NEWLINE
    return n;
}

/* ------------------------------------------------------------------ 生命周期 */
void br_acct_reset(bridge *b) {
    struct br_acct *a = b ? b->ac : NULL;
    if (!a) return;
    br_bury(b, GV_MEM, a->ditems);
    br_bury(b, GV_MEM, a->hitems);
    br_bury(b, GV_MEM, a->atitle);
    br_bury(b, GV_MEM, a->atext);
    for (int i = 0; i < a->nops; i++)
        if (a->ops[i].tmp[0]) plat_remove_file(a->ops[i].tmp);   /* 退出登录 / 退出程序：在途操作的临时文件也不留 */
    memset(a, 0, sizeof *a);
}
void br_acct_free(bridge *b) {
    if (!b || !b->ac) return;
    br_acct_reset(b);
    free(b->ac);
    b->ac = NULL;
}
