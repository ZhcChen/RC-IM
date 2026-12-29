/* 假服务，说明见 fake_backend.h。 */
#include "fake_backend.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FB_MAX_ACCOUNTS 16
#define FB_MAX_QUEUE 64

enum { ACT_NONE, ACT_LOGIN, ACT_LOGOUT, ACT_QR_WAITING, ACT_QR_SIGNIN, ACT_QR_DONE, ACT_END, ACT_DIAG };

typedef struct {
    bool internal;          /* 只改状态，不对外推事件 */
    uint32_t kind;
    cc_req req;
    int32_t code;
    char message[256];
    char payload[1024];
    double due;
    int action;
    char arg[128];
} fb_ev;

typedef struct {
    char account[128], password[128], nickname[128], user_id[64];
} fb_account;

typedef struct {
    cc_remembered_account acc;
    char password[128];
} fb_rem;

struct fake_backend {
    double now, latency;
    bool hold, offline;
    cc_req next_req;
    fb_ev queue[FB_MAX_QUEUE];
    int nqueue;
    fb_ev out[FB_MAX_QUEUE];
    int nout;
    cc_event views[FB_MAX_QUEUE];
    fb_ev delivered[FB_MAX_QUEUE];
    fb_account accounts[FB_MAX_ACCOUNTS];
    int naccounts;
    /* 会话 */
    cc_session_info session;
    /* 下一次登录失败 */
    bool fail_set;
    int fail_kind, fail_status, fail_code;
    char fail_msg[256];
    /* 协议 */
    bool agr_configured, agr_accepted;
    /* 扫码 */
    cc_qr_login_status qr;
    int qr_serial;
    /* 记住 */
    fb_rem rem[CC_REMEMBERED_MAX];
    int nrem;
    int remember_pref;
    /* 偏好、更新、版本 */
    cc_app_prefs prefs;
    cc_update_status upd;
    char upd_notes[512];
    int edition;
    /* 观测 */
    int logins, registers, logouts, end_passives, ws_starts, qr_starts, qr_cancels;
    char last_login[128];
    cc_ws_status ws;
    /* 故障注入（T020/T021 复核） */
    bool refuse_logout, refuse_qr_start, qr_signin_wins;
    int prefs_set_rc;
    bool upd_check_fail;   /* 检查更新失败（022 T050 关于页） */
    int upd_cancels, upd_downloads;
};

static void copy(char *d, size_t cap, const char *s) { snprintf(d, cap, "%s", s ? s : ""); }

static void norm(const char *s, char *out, size_t cap) {
    while (*s && isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n && isspace((unsigned char)s[n - 1])) n--;
    if (n >= cap) n = cap - 1;
    for (size_t i = 0; i < n; i++) out[i] = (char)tolower((unsigned char)s[i]);
    out[n] = 0;
}

static fb_ev *push(fake_backend *fb, bool internal, uint32_t kind, cc_req req, int32_t code, double delay) {
    if (fb->nqueue >= FB_MAX_QUEUE) return NULL;
    fb_ev *e = &fb->queue[fb->nqueue++];
    memset(e, 0, sizeof *e);
    e->internal = internal;
    e->kind = kind;
    e->req = req;
    e->code = code;
    e->due = fb->now + delay;
    return e;
}

static fb_account *find_account(fake_backend *fb, const char *acct) {
    for (int i = 0; i < fb->naccounts; i++)
        if (strcmp(fb->accounts[i].account, acct) == 0) return &fb->accounts[i];
    return NULL;
}

static void fail_payload(char *out, size_t cap, int fail, int status, int code, const char *stage) {
    static const char *const KIND[] = { "none", "offline", "timeout", "cancelled", "unauthorized", "forbidden", "not_found",
                                        "server", "decoding", "invalid_response", "upgrade_required", "unknown" };
    const char *k = fail >= 0 && fail <= 11 ? KIND[fail] : "unknown";
    if (code) snprintf(out, cap, "{\"fail\":%d,\"kind\":\"%s\",\"status\":%d,\"code\":%d,\"stage\":\"%s\"}", fail, k, status, code, stage);
    else snprintf(out, cap, "{\"fail\":%d,\"kind\":\"%s\",\"status\":%d,\"code\":null,\"stage\":\"%s\"}", fail, k, status, stage);
}

/* ------------------------------------------------------------------ 动作 */

static void do_login(fake_backend *fb, const char *acct) {
    fb_account *a = find_account(fb, acct);
    memset(&fb->session, 0, sizeof fb->session);
    fb->session.logged_in = true;
    fb->session.generation++;
    copy(fb->session.user_id, sizeof fb->session.user_id, a && a->user_id[0] ? a->user_id : "u-fake");
    copy(fb->session.username, sizeof fb->session.username, acct);
    copy(fb->session.nickname, sizeof fb->session.nickname, a ? a->nickname : acct);
    copy(fb->session.device_id, sizeof fb->session.device_id, "dev-fake");
}

static void do_logout(fake_backend *fb) {
    uint64_t g = fb->session.generation;
    memset(&fb->session, 0, sizeof fb->session);
    fb->session.generation = g + 1;
    fb->ws.state = CC_WS_STATE_STOPPED;
}

static void apply(fake_backend *fb, fb_ev *e) {
    switch (e->action) {
    case ACT_LOGIN: do_login(fb, e->arg); break;
    case ACT_LOGOUT:
    case ACT_END: do_logout(fb); break;
    case ACT_QR_WAITING:
        if (fb->qr.phase != CC_QRL_CREATING) break;
        fb->qr.phase = CC_QRL_WAITING;
        fb->qr.gen++;
        snprintf(fb->qr.qr_id, sizeof fb->qr.qr_id, "1b4e28ba-2fa1-11d2-883f-0016d3cc%04d", fb->qr_serial % 10000);
        fb->qr.expires_in_ms = 120000;
        break;
    case ACT_QR_SIGNIN:
        if (fb->qr.phase != CC_QRL_WAITING) break;
        fb->qr.phase = CC_QRL_SIGNING_IN;
        fb->qr.gen++;
        fb->qr.qr_id[0] = 0;
        break;
    case ACT_QR_DONE:
        if (fb->qr.phase != CC_QRL_SIGNING_IN) break;
        fb->qr.phase = CC_QRL_DONE;
        fb->qr.gen++;
        do_login(fb, e->arg);
        break;
    default: break;
    }
}

/* ------------------------------------------------------------------ 接口实现 */

#define FB(core) ((fake_backend *)(core))

static double s_tick(void *core, double now) {
    fake_backend *fb = FB(core);
    if (now > fb->now) fb->now = now;
    double next = -1;
    int w = 0;
    for (int i = 0; i < fb->nqueue; i++) {
        fb_ev *e = &fb->queue[i];
        if (!fb->hold && e->due <= fb->now) {
            apply(fb, e);
            if (!e->internal && fb->nout < FB_MAX_QUEUE) fb->out[fb->nout++] = *e;
            continue;
        }
        if (!fb->hold && (next < 0 || e->due - fb->now < next)) next = e->due - fb->now;
        fb->queue[w++] = *e;
    }
    fb->nqueue = w;
    if (fb->nout && (next < 0 || next > 0)) next = 0; /* 有待取的事件：马上再来一帧 */
    return next;
}

static size_t s_poll(void *core, const cc_event **out) {
    fake_backend *fb = FB(core);
    int n = fb->nout;
    memcpy(fb->delivered, fb->out, sizeof(fb_ev) * (size_t)n);
    fb->nout = 0;
    for (int i = 0; i < n; i++) {
        fb_ev *e = &fb->delivered[i];
        fb->views[i] = (cc_event){ e->kind, e->req, e->code, e->message, e->payload };
    }
    *out = fb->views;
    return (size_t)n;
}

static void s_session(void *core, cc_session_info *out) { *out = FB(core)->session; }

static cc_req s_login(void *core, const char *account, const char *password) {
    fake_backend *fb = FB(core);
    char acct[128];
    norm(account, acct, sizeof acct);
    fb->logins++;
    copy(fb->last_login, sizeof fb->last_login, acct);
    cc_req req = ++fb->next_req;
    fb_account *a = find_account(fb, acct);
    fb_ev *e;
    if (fb->offline) {
        e = push(fb, false, CC_EV_FAILED, req, CC_ERR_NETWORK, fb->latency);
        if (e) fail_payload(e->payload, sizeof e->payload, CC_FAIL_OFFLINE, 0, 0, "login");
    } else if (fb->fail_set) {
        fb->fail_set = false;
        e = push(fb, false, CC_EV_FAILED, req, fb->fail_code ? fb->fail_code : fb->fail_status, fb->latency);
        if (e) {
            fail_payload(e->payload, sizeof e->payload, fb->fail_kind, fb->fail_status, fb->fail_code, "login");
            copy(e->message, sizeof e->message, fb->fail_msg);
        }
    } else if (!a || strcmp(a->password, password) != 0) {
        e = push(fb, false, CC_EV_FAILED, req, 40004, fb->latency);
        if (e) {
            fail_payload(e->payload, sizeof e->payload, CC_FAIL_UNAUTHORIZED, 401, 40004, "login");
            copy(e->message, sizeof e->message, "账号或密码错误");
        }
    } else {
        e = push(fb, false, CC_EV_DONE, req, 200, fb->latency);
        if (e) {
            snprintf(e->payload, sizeof e->payload, "{\"user\":{\"id\":\"%s\",\"username\":\"%s\"},\"device_id\":\"dev-fake\"}", a->user_id, acct);
            e->action = ACT_LOGIN;
            copy(e->arg, sizeof e->arg, acct);
        }
    }
    return req;
}

static cc_req s_register(void *core, const char *account, const char *password, const char *nickname) {
    fake_backend *fb = FB(core);
    char acct[128];
    norm(account, acct, sizeof acct);
    fb->registers++;
    cc_req req = ++fb->next_req;
    fb_ev *e;
    if (fb->offline) {
        e = push(fb, false, CC_EV_FAILED, req, CC_ERR_NETWORK, fb->latency);
        if (e) fail_payload(e->payload, sizeof e->payload, CC_FAIL_OFFLINE, 0, 0, "register");
    } else if (fb->fail_set) {
        fb->fail_set = false;
        e = push(fb, false, CC_EV_FAILED, req, fb->fail_code ? fb->fail_code : fb->fail_status, fb->latency);
        if (e) {
            fail_payload(e->payload, sizeof e->payload, fb->fail_kind, fb->fail_status, fb->fail_code, "register");
            copy(e->message, sizeof e->message, fb->fail_msg);
        }
    } else if (find_account(fb, acct)) {
        e = push(fb, false, CC_EV_FAILED, req, 40901, fb->latency);
        if (e) {
            fail_payload(e->payload, sizeof e->payload, CC_FAIL_UNKNOWN, 409, 40901, "register");
            copy(e->message, sizeof e->message, "用户名已被使用");
        }
    } else {
        char uid[64];
        snprintf(uid, sizeof uid, "u-reg-%d", fb->naccounts + 1);
        fake_backend_add_account(fb, acct, password, nickname && *nickname ? nickname : acct, uid);
        e = push(fb, false, CC_EV_DONE, req, 200, fb->latency);
        if (e) {
            snprintf(e->payload, sizeof e->payload, "{\"user\":{\"id\":\"%s\",\"username\":\"%s\"},\"device_id\":\"dev-fake\"}", uid, acct);
            e->action = ACT_LOGIN;
            copy(e->arg, sizeof e->arg, acct);
        }
    }
    return req;
}

static cc_req s_logout(void *core) {
    fake_backend *fb = FB(core);
    fb->logouts++;
    if (fb->refuse_logout) return 0;
    cc_req req = ++fb->next_req;
    fb_ev *e = push(fb, false, CC_EV_DONE, req, 0, fb->latency);
    if (e) {
        copy(e->payload, sizeof e->payload, "{\"revoked\":true}");
        e->action = ACT_LOGOUT;
    }
    return req;
}

/* 被动结束（同核心 cc_auth_end_passive）：推会话结束（code 为 reason，没有服务端说明）后完成；不清缓存的差别在核心测 */
static cc_req s_end_passive(void *core, int reason) {
    fake_backend *fb = FB(core);
    fb->end_passives++;
    if (fb->refuse_logout || !fb->session.logged_in) return 0;
    cc_req req = ++fb->next_req;
    fb_ev *e = push(fb, false, CC_EV_SESSION_ENDED, 0, reason, fb->latency);
    if (e) {
        snprintf(e->payload, sizeof e->payload, "{\"reason\":%d,\"server_message\":null}", reason);
        e->action = ACT_END;
    }
    e = push(fb, false, CC_EV_DONE, req, 0, fb->latency);
    if (e) copy(e->payload, sizeof e->payload, "{\"ended\":true}");
    return req;
}

static int s_ws_start(void *core) {
    fake_backend *fb = FB(core);
    if (!fb->session.logged_in) return CC_ERR_INVALID;
    fb->ws_starts++;
    fb->ws.state = CC_WS_STATE_READY;
    fb->ws.connects++;
    return 0;
}

static void s_ws_status(void *core, int ch, cc_ws_status *out) {
    fake_backend *fb = FB(core);
    memset(out, 0, sizeof *out);
    if (ch == CC_WS_SESSION) *out = fb->ws;
}

static cc_req s_agreement_load(void *core) {
    fake_backend *fb = FB(core);
    cc_req req = ++fb->next_req;
    fb_ev *e = push(fb, false, CC_EV_DONE, req, 200, fb->latency);
    if (e) {
        if (fb->agr_configured)
            snprintf(e->payload, sizeof e->payload,
                     "{\"title\":\"用户协议\",\"content\":\"<p>…</p>\",\"configured\":true,\"fingerprint\":\"%064d\",\"accepted\":%s,\"updated\":false}",
                     7, fb->agr_accepted ? "true" : "false");
        else
            copy(e->payload, sizeof e->payload, "{\"title\":\"用户协议\",\"content\":\"\",\"configured\":false,\"fingerprint\":null,\"accepted\":false,\"updated\":false}");
    }
    return req;
}

static int s_agreement_set(void *core, const char *fp, bool agreed) {
    fake_backend *fb = FB(core);
    if (agreed && (!fp || !*fp)) return CC_ERR_INVALID;
    fb->agr_accepted = agreed;
    return 0;
}

static int s_qr_start(void *core) {
    fake_backend *fb = FB(core);
    if (fb->session.logged_in) return CC_ERR_BUSY;
    fb->qr_starts++;
    if (fb->refuse_qr_start) return CC_ERR_NOMEM;
    fb->qr_serial++;
    memset(&fb->qr, 0, sizeof fb->qr);
    fb->qr.phase = CC_QRL_CREATING;
    fb->qr.gen = (uint64_t)fb->qr_serial * 10;
    fb_ev *e = push(fb, true, 0, 0, 0, fb->latency);
    if (e) e->action = ACT_QR_WAITING;
    return 0;
}

static void s_qr_cancel(void *core) {
    fake_backend *fb = FB(core);
    fb->qr_cancels++;
    if (fb->qr_signin_wins && fb->qr.phase == CC_QRL_SIGNING_IN) return; /* 兑换成功优先于并发的取消（同核心） */
    if (fb->qr.phase != CC_QRL_DONE) {
        fb->qr.phase = CC_QRL_CANCELLED;
        fb->qr.qr_id[0] = 0;
    }
}

static int s_qr_retry(void *core) {
    fake_backend *fb = FB(core);
    if (fb->qr.phase != CC_QRL_FAILED || !fb->qr.retryable) return CC_ERR_INVALID;
    fb->qr.phase = CC_QRL_SIGNING_IN;
    return 0;
}

static void s_qr_status(void *core, cc_qr_login_status *out) { *out = FB(core)->qr; }

static fb_rem *find_rem(fake_backend *fb, const char *acct) {
    for (int i = 0; i < fb->nrem; i++)
        if (strcmp(fb->rem[i].acc.username, acct) == 0) return &fb->rem[i];
    return NULL;
}

static size_t s_rem_list(void *core, cc_remembered_account *out, size_t cap) {
    fake_backend *fb = FB(core);
    for (int i = 0; i < fb->nrem && out && (size_t)i < cap; i++) {
        out[i] = fb->rem[i].acc;
        out[i].has_password = fb->rem[i].password[0] != 0;
    }
    return (size_t)fb->nrem;
}

static int s_rem_record(void *core, const char *account, const char *name, const char *avatar) {
    fake_backend *fb = FB(core);
    char acct[128];
    norm(account, acct, sizeof acct);
    if (!acct[0]) return CC_ERR_INVALID;
    fb_rem keep;
    memset(&keep, 0, sizeof keep);
    fb_rem *old = find_rem(fb, acct);
    if (old) {
        keep = *old;
        int at = (int)(old - fb->rem);
        memmove(&fb->rem[at], &fb->rem[at + 1], sizeof(fb_rem) * (size_t)(fb->nrem - at - 1));
        fb->nrem--;
    }
    if (fb->nrem == CC_REMEMBERED_MAX) fb->nrem--; /* 挤掉最旧的 */
    memmove(&fb->rem[1], &fb->rem[0], sizeof(fb_rem) * (size_t)fb->nrem);
    fb->nrem++;
    fb_rem *r = &fb->rem[0];
    *r = keep;
    copy(r->acc.username, sizeof r->acc.username, acct);
    copy(r->acc.display_name, sizeof r->acc.display_name, name);
    copy(r->acc.avatar_url, sizeof r->acc.avatar_url, avatar);
    r->acc.last_login_ms = (int64_t)(fb->now * 1000) + 1;
    return 0;
}

static int s_rem_forget(void *core, const char *account) {
    fake_backend *fb = FB(core);
    char acct[128];
    norm(account, acct, sizeof acct);
    fb_rem *r = find_rem(fb, acct);
    if (r) {
        int at = (int)(r - fb->rem);
        memmove(&fb->rem[at], &fb->rem[at + 1], sizeof(fb_rem) * (size_t)(fb->nrem - at - 1));
        fb->nrem--;
    }
    return 0;
}

static int s_rem_pref(void *core) { return FB(core)->remember_pref; }
static int s_rem_set_pref(void *core, bool on) {
    FB(core)->remember_pref = on ? 1 : 0;
    return 0;
}

static bool s_pw_has(void *core, const char *account) {
    char acct[128];
    norm(account, acct, sizeof acct);
    fb_rem *r = find_rem(FB(core), acct);
    return r && r->password[0];
}

static bool s_pw_get(void *core, const char *account, char *out, size_t cap) {
    char acct[128];
    norm(account, acct, sizeof acct);
    fb_rem *r = find_rem(FB(core), acct);
    if (cap) out[0] = 0;
    if (!r || !r->password[0] || strlen(r->password) >= cap) return false;
    copy(out, cap, r->password);
    return true;
}

static int s_pw_save(void *core, const char *account, const char *password) {
    fake_backend *fb = FB(core);
    char acct[128];
    norm(account, acct, sizeof acct);
    if (!password || !*password || strlen(password) > 1024) return CC_ERR_INVALID;
    fb_rem *r = find_rem(fb, acct);
    if (!r) {
        s_rem_record(core, acct, NULL, NULL);
        r = find_rem(fb, acct);
    }
    copy(r->password, sizeof r->password, password);
    return 0;
}

static int s_pw_clear(void *core, const char *account) {
    char acct[128];
    norm(account, acct, sizeof acct);
    fb_rem *r = find_rem(FB(core), acct);
    if (r) memset(r->password, 0, sizeof r->password);
    return 0;
}

static void s_prefs_get(void *core, cc_app_prefs *out) { *out = FB(core)->prefs; }
/* 代理主机的粗略校验（真实规则在核心 prefs.c host_ok：主机名、IPv4 或 [IPv6]；L3 探针对真实核心验证）：
 * 手动模式必须有主机与 1–65535 端口，主机只收字母、数字、. - 与方括号里的十六进制和冒号 */
static bool fake_host_ok(const char *h) {
    size_t n = strlen(h);
    if (!n || n > 253) return false;
    bool br = h[0] == '[';
    if (br && (n < 4 || h[n - 1] != ']')) return false;
    for (size_t i = br ? 1 : 0; i < (br ? n - 1 : n); i++) {
        char c = h[i];
        bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '-' || (br && c == ':');
        if (!ok) return false;
    }
    return br || (h[0] != '-' && h[0] != '.' && h[n - 1] != '-' && h[n - 1] != '.');
}

static int s_prefs_set(void *core, const cc_app_prefs *in) {
    fake_backend *fb = FB(core);
    if (fb->prefs_set_rc == CC_ERR_INVALID) return CC_ERR_INVALID; /* 不改动 */
    if (in->proxy_mode == CC_PROXY_MODE_MANUAL && (!fake_host_ok(in->proxy_host) || in->proxy_port < 1 || in->proxy_port > 65535))
        return CC_ERR_INVALID;
    if (in->font_scale < CC_FONT_SMALL || in->font_scale > CC_FONT_XLARGE || in->send_key < CC_SEND_ENTER || in->send_key > CC_SEND_MOD_ENTER)
        return CC_ERR_INVALID;
    fb->prefs = *in;                                              /* CC_ERR_IO：同核心，新值已生效但没落盘 */
    return fb->prefs_set_rc;
}

static void s_upd_status(void *core, cc_update_status *out) { *out = FB(core)->upd; }

static void push_update_checked(fake_backend *fb, cc_req req, double delay) {
    int code = !fb->upd.has_release ? CC_UPDATE_RESULT_NONE : fb->upd.mandatory ? CC_UPDATE_RESULT_MANDATORY : CC_UPDATE_RESULT_OPTIONAL;
    if (fb->upd_check_fail && req) code = CC_UPDATE_RESULT_FAILED;
    fb_ev *e = push(fb, false, CC_EV_UPDATE_CHECKED, req, code, delay);
    if (!e) return;
    if (code == CC_UPDATE_RESULT_FAILED)
        snprintf(e->payload, sizeof e->payload, "{\"result\":\"failed\",\"manual\":true,\"release\":null,\"fail\":\"offline\"}");
    else if (fb->upd.has_release)
        snprintf(e->payload, sizeof e->payload,
                 "{\"result\":\"%s\",\"manual\":%s,\"release\":{\"id\":\"r1\",\"version\":\"%s\",\"build_number\":%d,\"mandatory\":%s,"
                 "\"release_notes\":\"%s\",\"package_ext\":\"dmg\"}}",
                 fb->upd.mandatory ? "mandatory" : "optional", req ? "true" : "false", fb->upd.version, fb->upd.build_number,
                 fb->upd.mandatory ? "true" : "false", fb->upd_notes);
    else snprintf(e->payload, sizeof e->payload, "{\"result\":\"none\",\"manual\":%s,\"release\":null}", req ? "true" : "false");
}

static cc_req s_upd_check(void *core) {
    fake_backend *fb = FB(core);
    cc_req req = ++fb->next_req;
    push_update_checked(fb, req, fb->latency);
    return req;
}

static cc_req s_upd_download(void *core) {
    fake_backend *fb = FB(core);
    if (!fb->upd.has_release) return 0;
    fb->upd_downloads++;
    fb->upd.phase = CC_UPDATE_DOWNLOADING;
    fb->upd.fail = CC_UPDATE_FAIL_NONE;
    fb->upd.total = fb->upd.file_size ? fb->upd.file_size : 90597376;
    return ++fb->next_req;
}

/* 同核心：下载中取消 → FAILED + CANCELLED（已下的部分保留）；没有在下载返回 false */
static bool s_upd_cancel(void *core) {
    fake_backend *fb = FB(core);
    if (fb->upd.phase != CC_UPDATE_DOWNLOADING) return false;
    fb->upd_cancels++;
    fb->upd.phase = CC_UPDATE_FAILED;
    fb->upd.fail = CC_UPDATE_FAIL_CANCELLED;
    return true;
}

static cc_req s_diag(void *core, const char *path) {
    fake_backend *fb = FB(core);
    (void)path;
    cc_req req = ++fb->next_req;
    fb_ev *e = push(fb, false, fb->offline ? CC_EV_FAILED : CC_EV_DONE, req, fb->offline ? CC_ERR_NETWORK : 200, fb->latency);
    if (e) {
        if (fb->offline) fail_payload(e->payload, sizeof e->payload, CC_FAIL_OFFLINE, 0, 0, "diag");
        else copy(e->payload, sizeof e->payload, "{\"status\":200,\"ms\":42.0,\"payload\":{}}");
    }
    return req;
}

static int s_edition(void *core) { return FB(core)->edition; }

/* ------------------------------------------------------------------ 公开 */

fake_backend *fake_backend_create(void) {
    fake_backend *fb = calloc(1, sizeof *fb);
    if (!fb) return NULL;
    fb->latency = 0.3;
    fb->remember_pref = -1;
    fb->agr_configured = true;
    cc_prefs_defaults(&fb->prefs);
    fb->upd.last_result = -1;
    fb->upd.next_check_ms = -1;
    return fb;
}

void fake_backend_destroy(fake_backend *fb) { free(fb); }

void fake_backend_get(fake_backend *fb, app_backend *o) {
    memset(o, 0, sizeof *o);
    o->core = fb;
    o->poll_events = s_poll;
    o->tick = s_tick;
    o->session = s_session;
    o->login = s_login;
    o->register_account = s_register;
    o->logout = s_logout;
    o->end_passive = s_end_passive;
    o->ws_start = s_ws_start;
    o->ws_status = s_ws_status;
    o->agreement_load = s_agreement_load;
    o->agreement_set = s_agreement_set;
    o->qr_start = s_qr_start;
    o->qr_cancel = s_qr_cancel;
    o->qr_retry = s_qr_retry;
    o->qr_status = s_qr_status;
    o->remembered_list = s_rem_list;
    o->remembered_record = s_rem_record;
    o->remembered_forget = s_rem_forget;
    o->remember_pref = s_rem_pref;
    o->remember_set_pref = s_rem_set_pref;
    o->password_has = s_pw_has;
    o->password_get = s_pw_get;
    o->password_save = s_pw_save;
    o->password_clear = s_pw_clear;
    o->prefs_get = s_prefs_get;
    o->prefs_set = s_prefs_set;
    o->update_status = s_upd_status;
    o->update_check = s_upd_check;
    o->update_download = s_upd_download;
    o->update_cancel = s_upd_cancel;
    o->diag_api = s_diag;
    o->edition = s_edition;
}

void fake_backend_add_account(fake_backend *fb, const char *account, const char *password, const char *nickname, const char *user_id) {
    if (fb->naccounts >= FB_MAX_ACCOUNTS) return;
    fb_account *a = &fb->accounts[fb->naccounts++];
    norm(account, a->account, sizeof a->account);
    copy(a->password, sizeof a->password, password);
    copy(a->nickname, sizeof a->nickname, nickname);
    copy(a->user_id, sizeof a->user_id, user_id);
}

void fake_backend_sign_in(fake_backend *fb, const char *account) {
    char acct[128];
    norm(account, acct, sizeof acct);
    do_login(fb, acct);
}

void fake_backend_set_latency(fake_backend *fb, double s) { fb->latency = s; }
void fake_backend_hold(fake_backend *fb, bool hold) { fb->hold = hold; }
void fake_backend_set_offline(fake_backend *fb, bool offline) { fb->offline = offline; }
void fake_backend_set_edition(fake_backend *fb, int edition) { fb->edition = edition; }
void fake_backend_refuse_logout(fake_backend *fb, bool refuse) { fb->refuse_logout = refuse; }
void fake_backend_refuse_qr_start(fake_backend *fb, bool refuse) { fb->refuse_qr_start = refuse; }
void fake_backend_qr_signin_wins(fake_backend *fb, bool wins) { fb->qr_signin_wins = wins; }
void fake_backend_set_prefs_rc(fake_backend *fb, int rc) { fb->prefs_set_rc = rc; }

void fake_backend_fail_next(fake_backend *fb, int fail, int status, int code, const char *message) {
    fb->fail_set = true;
    fb->fail_kind = fail;
    fb->fail_status = status;
    fb->fail_code = code;
    copy(fb->fail_msg, sizeof fb->fail_msg, message);
}

void fake_backend_end_session(fake_backend *fb, int reason, const char *message) {
    fake_backend_end_session_server(fb, reason, message, NULL);
}

void fake_backend_end_session_server(fake_backend *fb, int reason, const char *message, const char *server_message) {
    fb_ev *e = push(fb, false, CC_EV_SESSION_ENDED, 0, reason, 0);
    if (!e) return;
    copy(e->message, sizeof e->message, message);
    if (server_message) snprintf(e->payload, sizeof e->payload, "{\"reason\":%d,\"server_message\":\"%s\"}", reason, server_message);
    else snprintf(e->payload, sizeof e->payload, "{\"reason\":%d,\"server_message\":null}", reason);
    e->action = ACT_END;
}

void fake_backend_ws_stop(fake_backend *fb, int stop, const char *message) {
    fb->ws.state = CC_WS_STATE_STOPPED;
    fb->ws.stop_reason = stop;
    fb_ev *e = push(fb, false, CC_EV_WS_STATE, CC_WS_SESSION, CC_WS_STATE_STOPPED, 0);
    if (!e) return;
    copy(e->message, sizeof e->message, message);
    snprintf(e->payload, sizeof e->payload, "{\"state\":\"stopped\",\"attempt\":0,\"delay_ms\":0,\"stop\":%d,\"close_code\":%d,\"error\":0}",
             stop, stop == CC_WS_STOP_POLICY ? 1008 : 0);
}

void fake_backend_set_agreement(fake_backend *fb, bool configured, bool accepted) {
    fb->agr_configured = configured;
    fb->agr_accepted = accepted;
}

void fake_backend_qr_confirm(fake_backend *fb, const char *account) {
    if (fb->qr.phase != CC_QRL_WAITING) return;
    char acct[128];
    norm(account, acct, sizeof acct);
    fb_ev *e = push(fb, true, 0, 0, 0, 0);
    if (e) e->action = ACT_QR_SIGNIN;
    e = push(fb, true, 0, 0, 0, fb->latency);
    if (e) {
        e->action = ACT_QR_DONE;
        copy(e->arg, sizeof e->arg, acct);
    }
}

void fake_backend_qr_expire(fake_backend *fb) {
    fb->qr.phase = CC_QRL_EXPIRED;
    fb->qr.qr_id[0] = 0;
    fb->qr.renewal = 3;
    fb->qr.gen++;
}

void fake_backend_set_update(fake_backend *fb, const char *version, int build, bool mandatory, const char *notes) {
    fb->upd.has_release = true;
    fb->upd.phase = CC_UPDATE_AVAILABLE;
    copy(fb->upd.version, sizeof fb->upd.version, version);
    fb->upd.build_number = build;
    fb->upd.mandatory = mandatory;
    fb->upd.file_size = 90597376;
    copy(fb->upd_notes, sizeof fb->upd_notes, notes);
    if (mandatory) push_update_checked(fb, 0, 0);
}

void fake_backend_set_update_phase(fake_backend *fb, int phase, unsigned long long done, unsigned long long total) {
    fb->upd.phase = phase;
    fb->upd.done = done;
    fb->upd.total = total;
    if (phase == CC_UPDATE_READY) copy(fb->upd.path, sizeof fb->upd.path, "/Users/demo/Library/Application Support/Chatly/updates/package.dmg");
}

void fake_backend_set_prefs(fake_backend *fb, const cc_app_prefs *p) { fb->prefs = *p; }
void fake_backend_set_update_check_fail(fake_backend *fb, bool fail) { fb->upd_check_fail = fail; }
void fake_backend_set_update_fail(fake_backend *fb, int fail) {
    fb->upd.phase = CC_UPDATE_FAILED;
    fb->upd.fail = fail;
}
void fake_backend_set_update_path(fake_backend *fb, const char *path) { copy(fb->upd.path, sizeof fb->upd.path, path); }
int fake_backend_update_cancels(const fake_backend *fb) { return fb->upd_cancels; }
int fake_backend_update_downloads(const fake_backend *fb) { return fb->upd_downloads; }
const cc_app_prefs *fake_backend_prefs(const fake_backend *fb) { return &fb->prefs; }

void fake_backend_remember(fake_backend *fb, const char *account, const char *display_name, const char *password, int remember) {
    s_rem_record(fb, account, display_name, NULL);
    if (password && *password) s_pw_save(fb, account, password);
    fb->remember_pref = remember;
}

int fake_backend_logins(const fake_backend *fb) { return fb->logins; }
int fake_backend_registers(const fake_backend *fb) { return fb->registers; }
int fake_backend_logouts(const fake_backend *fb) { return fb->logouts; }
int fake_backend_end_passives(const fake_backend *fb) { return fb->end_passives; }
int fake_backend_ws_starts(const fake_backend *fb) { return fb->ws_starts; }
int fake_backend_qr_starts(const fake_backend *fb) { return fb->qr_starts; }
int fake_backend_qr_cancels(const fake_backend *fb) { return fb->qr_cancels; }
bool fake_backend_logged_in(const fake_backend *fb) { return fb->session.logged_in; }
const char *fake_backend_last_login_account(const fake_backend *fb) { return fb->last_login; }

const char *fake_backend_saved_password(const fake_backend *fb, const char *account) {
    char acct[128];
    norm(account, acct, sizeof acct);
    for (int i = 0; i < fb->nrem; i++)
        if (strcmp(fb->rem[i].acc.username, acct) == 0) return fb->rem[i].password[0] ? fb->rem[i].password : NULL;
    return NULL;
}
