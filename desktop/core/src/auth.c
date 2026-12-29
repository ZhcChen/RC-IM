/* 认证与内存会话（022 T073），规则见 auth.h。 */
#include "auth.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "arena.h"
#include "chatly_core.h"
#include "log.h"
#include "model_json.h"
#include "thread.h"

#define DEF_TIMEOUT_MS 15000

enum { OUT_OK = 0, OUT_REJECTED = 1, OUT_TRANSIENT = 2 };

struct cc_auth {
    cc_api *api;
    char device_name[64];
    char platform[16];
    cc_auth_end_fn on_end;
    cc_auth_end_ex_fn on_end_ex; /* 设置后代替 on_end（T076 复核） */
    void *ctx;

    cc_mutex mu;
    cc_cond cv;
    char *token;     /* 访问令牌；NULL 表示未登录 */
    char *refresh;   /* 刷新令牌，可为 NULL */
    char *user_json; /* 当前用户对象 */
    cc_session_info info;
    uint64_t sess;      /* 会话代次：清除或新登录时加一 */
    uint64_t gen;       /* 令牌版本：会话变化或刷新换令牌时加一 */
    /* 手动退出：界面已提交、还没执行完的退出命令个数（cc_auth_mark_logout 计数）与正在执行的退出（cc_auth_do_logout）。
     * 两者任一不为零即“手动退出中”：刷新被拒只标记 dead、不报被动结束。计数而不是开关：排队的退出被取消或入队失败只
     * 撤掉自己那一次；登录 / 扫码兑换成功不清它（排在退出前面的登录不能提前撤掉后面那次退出的标记）。 */
    int logout_pending;
    bool logging_out;
    bool dead;          /* 本会话的刷新已被拒但没清掉（手动退出进行中）：后续请求不再刷新 */
    /* 手动退出期间被压下的被动结束（刷新被拒、服务端踢下线）：原因与说明。退出完成时随会话清掉；退出被取消、手动退出
     * 标记归零而会话还在时，按它补报被动结束（否则界面停在已登录、再也收不到 SESSION_ENDED） */
    int held_reason;
    char held_msg[512];
    bool held_server_msg;
    /* 单飞 */
    bool refreshing;
    uint64_t refresh_round; /* 每结束一轮刷新加一 */
    int last_out;           /* 上一轮的结果（OUT_*）与失败详情 */
    uint64_t last_sess, last_gen; /* 上一轮所属的会话代次与令牌版本 */
    bool last_capped;             /* 上一轮是因发起者自己的截止时刻而超时：等待者不采信 */
    bool last_cancelled;          /* 上一轮被发起者自己的取消令牌打断：等待者不采信，回到开头自己发起 */
    int last_fail, last_net_err;
    long last_status;
    bool last_has_code;
    int64_t last_code;
    char last_msg[512];
    int refreshes;
};

static char *dup_str(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *p = malloc(n + 1);
    if (p) memcpy(p, s, n + 1);
    return p;
}

static void copy_str(char *dst, size_t cap, const char *s) { snprintf(dst, cap, "%s", s ? s : ""); }

/* 清零后释放（volatile 写，避免被优化掉）。令牌、密码等敏感串用 */
static void wipe(void *p, size_t n) {
    volatile unsigned char *v = p;
    while (n--) *v++ = 0;
}

static void wipe_free(char *s) {
    if (!s) return;
    wipe(s, strlen(s));
    free(s);
}

cc_auth *cc_auth_create(cc_api *api, const char *device_name, const char *platform, cc_auth_end_fn on_end, void *ctx) {
    if (!api) return NULL;
    cc_auth *a = calloc(1, sizeof *a);
    if (!a) return NULL;
    a->api = api;
    copy_str(a->device_name, sizeof a->device_name, device_name);
    copy_str(a->platform, sizeof a->platform, platform);
    a->on_end = on_end;
    a->ctx = ctx;
    cc_mutex_init(&a->mu);
    cc_cond_init(&a->cv);
    return a;
}

/* 调用方持锁 */
/* 手动退出中（持 mu）：有排队的退出命令，或退出正在执行 */
static bool manual_locked(const cc_auth *a) { return a->logout_pending > 0 || a->logging_out; }

static void clear_locked(cc_auth *a) {
    wipe_free(a->token);
    wipe_free(a->refresh);
    free(a->user_json);
    a->token = a->refresh = a->user_json = NULL;
    uint64_t g = a->info.generation;
    memset(&a->info, 0, sizeof a->info);
    a->sess++;
    a->gen++;
    a->dead = false;
    a->held_reason = 0;
    a->held_msg[0] = 0;
    a->held_server_msg = false;
    a->info.generation = g + 1;
}

void cc_auth_destroy(cc_auth *a) {
    if (!a) return;
    cc_mutex_lock(&a->mu);
    clear_locked(a);
    cc_mutex_unlock(&a->mu);
    cc_cond_destroy(&a->cv);
    cc_mutex_destroy(&a->mu);
    free(a);
}

void cc_auth_clear(cc_auth *a) {
    if (!a) return;
    cc_mutex_lock(&a->mu);
    clear_locked(a);
    cc_mutex_unlock(&a->mu);
}

/* 调用方持锁。user 为 NULL 时不改用户信息 */
static bool set_user_locked(cc_auth *a, const cj_val *user) {
    cc_arena *ar = cc_arena_new();
    if (!ar) return false;
    cc_user u;
    bool ok = cc_json_user((cj_val *)user, ar, &u);
    char *json = ok ? cj_val_write(user, NULL) : NULL;
    if (json) {
        free(a->user_json);
        a->user_json = json;
        copy_str(a->info.user_id, sizeof a->info.user_id, u.id);
        copy_str(a->info.username, sizeof a->info.username, u.username);
        copy_str(a->info.nickname, sizeof a->info.nickname, u.nickname);
        copy_str(a->info.avatar_url, sizeof a->info.avatar_url, u.avatar_url);
        copy_str(a->info.avatar_object_key, sizeof a->info.avatar_object_key, u.avatar_object_key);
    }
    cc_arena_free(ar);
    return json != NULL;
}

/* 用登录或刷新的响应更新会话（调用方持锁）。keep_old：刷新时缺失的 refresh_token / device_id 保留原值 */
static int adopt_locked(cc_auth *a, const cj_val *v, bool keep_old) {
    cc_arena *ar = cc_arena_new();
    if (!ar) return CC_ERR_NOMEM;
    cc_login_result lr;
    bool ok;
    if (keep_old) { /* 刷新：只要令牌，user 可缺（缺时保留原用户） */
        memset(&lr, 0, sizeof lr);
        cj_val *t = cj_obj_get(v, "token"), *r = cj_obj_get(v, "refresh_token"), *d = cj_obj_get(v, "device_id");
        lr.token = cj_is_str(t) ? cj_get_str(t) : NULL;
        lr.refresh_token = cj_is_str(r) ? cj_get_str(r) : NULL;
        lr.device_id = cj_is_str(d) ? cj_get_str(d) : NULL;
        ok = cj_is_obj(v) && lr.token && *lr.token;
    } else {
        ok = cc_json_login((cj_val *)v, ar, &lr) && lr.token && *lr.token;
    }
    if (!ok) {
        cc_arena_free(ar);
        return CC_ERR_PROTOCOL;
    }
    char *tok = dup_str(lr.token);
    char *rt = lr.refresh_token && *lr.refresh_token ? dup_str(lr.refresh_token) : NULL;
    if (!tok || (lr.refresh_token && *lr.refresh_token && !rt)) {
        wipe_free(tok);
        wipe_free(rt);
        cc_arena_free(ar);
        return CC_ERR_NOMEM;
    }
    char devid[64];
    copy_str(devid, sizeof devid, lr.device_id);
    cc_arena_free(ar);
    if (!keep_old) { /* 新会话：先清掉旧的（generation 加一） */
        clear_locked(a);
    }
    const cj_val *user = cj_obj_get(v, "user");
    if ((user || !keep_old) && !set_user_locked(a, user)) { /* 刷新响应没带 user 时保留原用户 */
        wipe_free(tok);
        wipe_free(rt);
        return CC_ERR_NOMEM;
    }
    wipe_free(a->token);
    a->token = tok;
    if (rt || !keep_old) {
        wipe_free(a->refresh);
        a->refresh = rt;
    }
    if (devid[0] || !keep_old) copy_str(a->info.device_id, sizeof a->info.device_id, devid);
    a->info.logged_in = true;
    a->gen++;
    a->info.generation++;
    return 0;
}

int cc_auth_adopt(cc_auth *a, const cj_val *payload) {
    if (!a || !payload) return CC_ERR_INVALID;
    cc_mutex_lock(&a->mu);
    int rc = adopt_locked(a, payload, false);
    cc_mutex_unlock(&a->mu);
    return rc;
}

void cc_auth_get(cc_auth *a, cc_session_info *out) {
    memset(out, 0, sizeof *out);
    if (!a) return;
    cc_mutex_lock(&a->mu);
    *out = a->info;
    cc_mutex_unlock(&a->mu);
}

char *cc_auth_user_json(cc_auth *a) {
    if (!a) return NULL;
    cc_mutex_lock(&a->mu);
    char *s = a->token ? dup_str(a->user_json) : NULL;
    cc_mutex_unlock(&a->mu);
    return s;
}

void cc_auth_set_user(cc_auth *a, const cj_val *user) {
    if (!a || !user) return;
    cc_mutex_lock(&a->mu);
    if (a->token) {
        set_user_locked(a, user);
        a->info.generation++;
    }
    cc_mutex_unlock(&a->mu);
}

void cc_auth_debug_break_token(cc_auth *a) {
    cc_mutex_lock(&a->mu);
    if (a->token) {
        char *t = dup_str("invalid.token.value");
        if (t) {
            wipe_free(a->token);
            a->token = t;
        }
    }
    cc_mutex_unlock(&a->mu);
}

bool cc_auth_debug_refresh_token(cc_auth *a, char *out, size_t cap) {
    cc_mutex_lock(&a->mu);
    bool ok = a->refresh && strlen(a->refresh) < cap;
    if (ok) memcpy(out, a->refresh, strlen(a->refresh) + 1);
    cc_mutex_unlock(&a->mu);
    return ok;
}

int cc_auth_refresh_count(cc_auth *a) {
    cc_mutex_lock(&a->mu);
    int n = a->refreshes;
    cc_mutex_unlock(&a->mu);
    return n;
}

/* ---------------------------------------------------------------- 请求辅助 */

static bool is_get(const char *method) { return !method || strcmp(method, "GET") == 0; }

/* 按截止时刻收紧超时；已到截止时刻返回 false */
static bool cap_timeout(cc_api_req *q, int want, uint64_t deadline) {
    int t = want > 0 ? want : DEF_TIMEOUT_MS;
    if (deadline) {
        uint64_t now = cc_now_ms();
        if (now >= deadline) return false;
        if (deadline - now < (uint64_t)t) t = (int)(deadline - now);
        if (t < 1) t = 1;
    }
    q->timeout_ms = t;
    return true;
}

static void set_fail(cc_api_result *res, int fail, int net_err, const char *msg) {
    memset(res, 0, sizeof *res);
    res->fail = fail;
    res->net_err = net_err;
    copy_str(res->message, sizeof res->message, msg);
}

/* 刷新被拒的原因；暂时失败返回 0 */
static int refresh_rejection(const cc_api_result *r) {
    if (r->has_code && r->code == 40410) return CC_AUTH_END_ACCOUNT_DELETED;
    if (r->net_err) return 0;
    if (r->status == 401) return CC_AUTH_END_REVOKED;
    if (r->status == 403) return CC_AUTH_END_BANNED;
    if (r->status == 404) return CC_AUTH_END_ACCOUNT_DELETED;
    return 0;
}

/* 手动退出中压下一次被动结束（持 mu）：只记第一次的原因 */
static void hold_locked(cc_auth *a, int reason, const char *msg, bool server_msg) {
    if (a->held_reason || !reason) return;
    a->held_reason = reason;
    copy_str(a->held_msg, sizeof a->held_msg, msg);
    a->held_server_msg = server_msg && msg && *msg;
}

/* 锁外回调会话结束；ended 是清掉之后的会话代次 */
static void fire_end(cc_auth *a, int reason, const char *msg, const char *server_msg, uint64_t ended) {
    if (a->on_end_ex) a->on_end_ex(a->ctx, reason, msg ? msg : "", server_msg && *server_msg ? server_msg : NULL, ended);
    else if (a->on_end) a->on_end(a->ctx, reason, msg ? msg : "");
}

/* 会话被动结束（只结束 sess/g 这一代，且不在手动退出中；手动退出中只标记 dead）；锁外回调 */
static void end_session(cc_auth *a, uint64_t sess, uint64_t g, int reason, const char *msg, const char *server_msg) {
    cc_mutex_lock(&a->mu);
    bool mine = a->token && a->sess == sess && a->gen == g;
    bool fire = mine && !manual_locked(a);
    if (fire) clear_locked(a);
    else if (mine) {
        a->dead = true;
        hold_locked(a, reason, msg, server_msg && *server_msg);
    }
    uint64_t ended = a->sess;
    cc_mutex_unlock(&a->mu);
    if (fire) {
        cc_log(CC_LOG_WARN, "auth", "session ended reason=%d", reason);
        fire_end(a, reason, msg, server_msg, ended);
    }
}

/* 发一次刷新请求（锁外）。绑定发起者自己的取消令牌（可为 NULL）：发起者被停止或销毁时不必等满超时；
 * 被取消的这一轮等待者不采信（last_cancelled），各自回到开头重新判断。
 * 真正发出时才计入刷新次数；*capped 表示超时被发起者自己的截止时刻收紧过 */
static void do_refresh(cc_auth *a, const char *rt, uint64_t deadline, cc_net_cancel *cancel, cc_api_result *res,
                       bool *capped) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "refresh_token");
    cj_w_str(&w, rt);
    cj_w_obj_end(&w);
    char *body = cj_w_finish(&w, NULL);
    if (!body) {
        set_fail(res, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
        return;
    }
    cc_api_req q = { 0 };
    q.method = "POST";
    q.path = "/auth/refresh";
    q.json = body;
    q.cancel = cancel;
    if (!cap_timeout(&q, 0, deadline)) {
        wipe_free(body);
        set_fail(res, CC_FAIL_TIMEOUT, CC_ERR_TIMEOUT, "请求超时");
        *capped = true;
        return;
    }
    *capped = q.timeout_ms < DEF_TIMEOUT_MS;
    if (cancel && cc_net_cancel_fired(cancel)) { /* 已取消：不发请求，也不计入刷新次数 */
        wipe_free(body);
        set_fail(res, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "已取消");
        return;
    }
    cc_mutex_lock(&a->mu);
    a->refreshes++;
    cc_mutex_unlock(&a->mu);
    cc_api_call(a->api, &q, res);
    wipe_free(body);
}

/* 调用方的结果换成本地失败（原结果释放） */
static void replace_fail(cc_api_result *res, int fail, int net_err, const char *msg) {
    cc_api_result_free(res);
    set_fail(res, fail, net_err, msg);
}

/* 访问令牌被拒后恢复。sess0/g 是发出原请求时的会话代次与令牌版本。
 * 返回 OUT_OK：令牌已换（同一会话），可重放；OUT_REJECTED：原 401 维持（会话已结束、已换会话或刷新被拒）；
 * OUT_TRANSIENT：刷新暂时失败、本请求被取消或到截止时刻，res 已换成相应失败。
 * 等别人那一轮时按自己的截止时刻与取消令牌限时等待；醒来后重新判断，只采信属于本会话本令牌版本的那一轮结果。 */
static int recover(cc_auth *a, uint64_t sess0, uint64_t g, uint64_t deadline, cc_net_cancel *cancel, cc_api_result *res,
                   bool *did) {
    bool waited = false; /* 等过一轮刷新（为本令牌版本发出的） */
    if (did) *did = false;
    cc_mutex_lock(&a->mu);
    for (;;) {
        if (!a->token || a->sess != sess0) { /* 会话已结束或已换：旧请求的 401 原样返回，不重放 */
            cc_mutex_unlock(&a->mu);
            return OUT_REJECTED;
        }
        if (a->gen != g) { /* 同一会话里别的请求刚换好令牌 */
            if (did) *did = waited;
            cc_mutex_unlock(&a->mu);
            return OUT_OK;
        }
        if (a->dead) {
            cc_mutex_unlock(&a->mu);
            return OUT_REJECTED;
        }
        if (!a->refreshing) break; /* 自己发起这一轮 */
        uint64_t round = a->refresh_round;
        while (a->refreshing && a->refresh_round == round) {
            if (cancel && cc_net_cancel_fired(cancel)) {
                cc_mutex_unlock(&a->mu);
                replace_fail(res, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "已取消");
                return OUT_TRANSIENT;
            }
            uint32_t slice = 100;
            if (deadline) {
                uint64_t now = cc_now_ms();
                if (now >= deadline) {
                    cc_mutex_unlock(&a->mu);
                    replace_fail(res, CC_FAIL_TIMEOUT, CC_ERR_TIMEOUT, "请求超时");
                    return OUT_TRANSIENT;
                }
                if (deadline - now < slice) slice = (uint32_t)(deadline - now);
            }
            cc_cond_timedwait(&a->cv, &a->mu, slice);
        }
        waited = true;
        /* 那一轮结束了：属于本会话本版本且没换成令牌，才采信它的失败；否则回到开头重新判断 */
        if (a->token && a->sess == sess0 && a->gen == g && a->last_sess == sess0 && a->last_gen == g &&
            a->last_out == OUT_TRANSIENT && !a->last_capped && !a->last_cancelled) {
            cc_api_result_free(res);
            memset(res, 0, sizeof *res);
            res->fail = a->last_fail;
            res->net_err = a->last_net_err;
            res->status = a->last_status;
            res->has_code = a->last_has_code;
            res->code = a->last_code;
            copy_str(res->message, sizeof res->message, a->last_msg);
            res->server_message = false; /* 刷新接口的说明不是原操作的原因（318046a20 复核 L5）：界面只显示本地文案 */
            cc_mutex_unlock(&a->mu);
            return OUT_TRANSIENT;
        }
    }
    a->refreshing = true;
    char *rt = dup_str(a->refresh);
    cc_mutex_unlock(&a->mu);
    if (did) *did = true;

    cc_api_result rr;
    memset(&rr, 0, sizeof rr);
    bool capped = false;
    if (rt) do_refresh(a, rt, deadline, cancel, &rr, &capped);
    wipe_free(rt);

    int out, reason = 0;
    char msg[512] = "";
    bool server_msg = false;
    cc_mutex_lock(&a->mu);
    if (!a->token || a->sess != sess0) { /* 刷新期间会话被清掉或换了：丢弃结果，旧请求维持 401 */
        out = OUT_REJECTED;
    } else if (!rt) { /* 没有刷新令牌：只能重新登录 */
        out = OUT_REJECTED;
        reason = CC_AUTH_END_REVOKED;
        copy_str(msg, sizeof msg, "登录已过期，请重新登录");
    } else if (rr.fail == CC_FAIL_NONE && rr.payload && adopt_locked(a, rr.payload, true) == 0) {
        out = OUT_OK;
    } else if (rr.fail != CC_FAIL_NONE && (reason = refresh_rejection(&rr)) != 0) {
        out = OUT_REJECTED;
        copy_str(msg, sizeof msg, rr.message);
        server_msg = rr.server_message;
    } else {
        out = OUT_TRANSIENT;
        if (rr.fail == CC_FAIL_NONE) { /* 2xx 但内容不对 */
            rr.fail = CC_FAIL_DECODING;
            copy_str(rr.message, sizeof rr.message, "刷新响应缺少令牌");
        }
    }
    bool fire = false;
    uint64_t ended = 0;
    if (out == OUT_REJECTED && reason) { /* 这里会话一定还是 sess0 */
        if (manual_locked(a)) {
            a->dead = true;
            hold_locked(a, reason, msg, server_msg);
        } else {
            clear_locked(a);
            ended = a->sess;
            fire = true;
        }
    }
    a->last_out = out;
    a->last_capped = capped && rr.fail == CC_FAIL_TIMEOUT;
    a->last_cancelled = rr.fail == CC_FAIL_CANCELLED || rr.net_err == CC_ERR_ABORTED;
    a->last_sess = sess0;
    a->last_gen = g;
    a->last_fail = rr.fail;
    a->last_net_err = rr.net_err;
    a->last_status = rr.status;
    a->last_has_code = rr.has_code;
    a->last_code = rr.code;
    copy_str(a->last_msg, sizeof a->last_msg, rr.message);
    a->refreshing = false;
    a->refresh_round++;
    cc_cond_broadcast(&a->cv);
    cc_mutex_unlock(&a->mu);

    if (out == OUT_TRANSIENT) {
        cc_log(CC_LOG_WARN, "auth", "refresh failed kind=%s status=%ld", cc_api_fail_name(rr.fail), rr.status);
        cc_api_result_free(res);
        rr.server_message = false; /* 同上：刷新接口的说明不当作原请求失败的服务端说明 */
        *res = rr; /* 所有权转给调用方 */
        return out;
    }
    cc_api_result_free_secret(&rr); /* 成功的刷新响应里有新令牌 */
    if (fire) {
        cc_log(CC_LOG_WARN, "auth", "session ended reason=%d (refresh rejected)", reason);
        fire_end(a, reason, msg, server_msg ? msg : NULL, ended);
    }
    return out;
}

int cc_auth_call(cc_auth *a, const cc_api_req *req, cc_api_result *res, uint64_t deadline) {
    cc_mutex_lock(&a->mu);
    char *tok = dup_str(a->token);
    uint64_t sess0 = a->sess, g = a->gen;
    bool logged = a->token != NULL;
    cc_mutex_unlock(&a->mu);
    if (!logged) {
        set_fail(res, CC_FAIL_UNAUTHORIZED, 0, "未登录");
        return -1;
    }
    if (!tok) {
        set_fail(res, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
        return -1;
    }
    cc_api_req q = *req;
    q.bearer = tok;
    if (!cap_timeout(&q, req->timeout_ms, deadline)) {
        wipe_free(tok);
        set_fail(res, CC_FAIL_TIMEOUT, CC_ERR_TIMEOUT, "请求超时");
        return -1;
    }
    int rc = cc_api_call(a->api, &q, res);
    wipe_free(tok);
    if (rc == 0 || !cc_api_token_rejected(res)) return rc;

    int out = recover(a, sess0, g, deadline, req->cancel, res, NULL);
    if (out != OUT_OK) return -1; /* 被拒：原 401；暂时失败：res 已换成刷新失败、取消或超时 */
    if (!is_get(req->method)) return -1; /* 非 GET 不自动重放：令牌已换好，交给调用方 */

    cc_mutex_lock(&a->mu);
    char *tok2 = a->sess == sess0 ? dup_str(a->token) : NULL; /* 换了会话：不拿新账号的令牌重放旧请求 */
    uint64_t g2 = a->gen;
    cc_mutex_unlock(&a->mu);
    if (!tok2) return -1;
    cc_api_result_free(res);
    q.bearer = tok2;
    if (!cap_timeout(&q, req->timeout_ms, deadline)) {
        wipe_free(tok2);
        set_fail(res, CC_FAIL_TIMEOUT, CC_ERR_TIMEOUT, "请求超时");
        return -1;
    }
    rc = cc_api_call(a->api, &q, res);
    wipe_free(tok2);
    if (rc != 0 && cc_api_token_rejected(res))
        end_session(a, sess0, g2, CC_AUTH_END_REVOKED, res->message, res->server_message ? res->message : NULL);
    return rc;
}

/* ---------------------------------------------------------------- 登录、注册、退出 */

void cc_auth_normalize_account(const char *in, char *out, size_t cap) {
    if (!cap) return;
    out[0] = 0;
    if (!in) return;
    size_t len = 0;
    const char *b = in + cc_utf8_trim_space(in, strlen(in), &len), *e = b + len; /* Unicode 空白，同 Swift（T075） */
    size_t n = 0;
    for (const char *p = b; p < e && n + 1 < cap; p++) {
        char c = *p;
        out[n++] = c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
    }
    out[n] = 0;
}

static int post_json(cc_auth *a, const char *path, char *body, cc_net_cancel *cancel, cc_api_result *res) {
    if (!body) {
        set_fail(res, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
        return -1;
    }
    cc_api_req q = { 0 };
    q.method = "POST";
    q.path = path;
    q.json = body;
    q.cancel = cancel;
    int rc = cc_api_call(a->api, &q, res);
    wipe_free(body); /* 请求体里有密码：用完清掉（cj_writer 扩容时留下的旧缓冲区与系统网络层的拷贝不在此列） */
    return rc;
}

int cc_auth_do_login(cc_auth *a, const char *account, const char *password, cc_net_cancel *cancel, cc_api_result *res) {
    char acc[256];
    cc_auth_normalize_account(account, acc, sizeof acc);
    if (!acc[0] || !password || !*password) {
        set_fail(res, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "账号或密码为空");
        return -1;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "username");
    cj_w_str(&w, acc);
    cj_w_key(&w, "password");
    cj_w_str(&w, password);
    if (a->device_name[0]) {
        cj_w_key(&w, "device_name");
        cj_w_str(&w, a->device_name);
    }
    if (a->platform[0]) {
        cj_w_key(&w, "platform");
        cj_w_str(&w, a->platform);
    }
    cj_w_obj_end(&w);
    if (post_json(a, "/auth/login", cj_w_finish(&w, NULL), cancel, res) != 0) return -1;
    cc_mutex_lock(&a->mu);
    int rc = res->payload ? adopt_locked(a, res->payload, false) : CC_ERR_PROTOCOL;
    cc_mutex_unlock(&a->mu);
    if (rc != 0) {
        res->fail = rc == CC_ERR_NOMEM ? CC_FAIL_UNKNOWN : CC_FAIL_DECODING;
        res->net_err = rc == CC_ERR_NOMEM ? rc : 0;
        copy_str(res->message, sizeof res->message, rc == CC_ERR_NOMEM ? "内存不足" : "登录响应缺少令牌或用户");
        return -1;
    }
    cc_log(CC_LOG_INFO, "auth", "login ok");
    return 0;
}

int cc_auth_do_register(cc_auth *a, const char *account, const char *password, const char *nickname, cc_net_cancel *cancel,
                     cc_api_result *res) {
    char acc[256];
    cc_auth_normalize_account(account, acc, sizeof acc);
    if (!acc[0] || !password || !*password) {
        set_fail(res, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "账号或密码为空");
        return -1;
    }
    char nick[256];
    copy_str(nick, sizeof nick, nickname);
    char *b = nick, *e = nick + strlen(nick);
    while (b < e && (*b == ' ' || *b == '\t')) b++;
    while (e > b && (e[-1] == ' ' || e[-1] == '\t')) *--e = 0;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "username");
    cj_w_str(&w, acc);
    cj_w_key(&w, "password");
    cj_w_str(&w, password);
    cj_w_key(&w, "nickname");
    cj_w_str(&w, *b ? b : acc);
    cj_w_obj_end(&w);
    return post_json(a, "/auth/register", cj_w_finish(&w, NULL), cancel, res);
}

/* 设备 ID 只接受 [A-Za-z0-9_-]{1,99}，避免拼进路径时带出 / ? # 等 */
static bool safe_id(const char *s) {
    size_t n = 0;
    for (; s && s[n]; n++) {
        char c = s[n];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    }
    return n > 0 && n < 100;
}

void cc_auth_mark_logout(cc_auth *a, bool pending) {
    if (!a) return;
    cc_mutex_lock(&a->mu);
    if (pending) a->logout_pending++;
    else if (a->logout_pending > 0) a->logout_pending--;
    /* 最后一个退出没执行（排队中取消）而会话还在：补报期间被压下的被动结束 */
    int reason = 0;
    char msg[512];
    bool smsg = false;
    uint64_t ended = 0;
    if (!pending && !manual_locked(a) && a->token && a->held_reason) {
        reason = a->held_reason;
        copy_str(msg, sizeof msg, a->held_msg);
        smsg = a->held_server_msg;
        clear_locked(a);
        ended = a->sess;
    }
    cc_mutex_unlock(&a->mu);
    if (reason) {
        cc_log(CC_LOG_WARN, "auth", "session ended reason=%d (held during cancelled logout)", reason);
        fire_end(a, reason, msg, smsg ? msg : NULL, ended);
    }
}

bool cc_auth_do_logout(cc_auth *a, int budget_ms, cc_net_cancel *cancel) {
    cc_mutex_lock(&a->mu);
    bool logged = a->token != NULL;
    a->logging_out = true;
    cc_mutex_unlock(&a->mu);
    bool revoked = false;
    uint64_t deadline = cc_now_ms() + (uint64_t)(budget_ms > 0 ? budget_ms : 5000);
    if (logged) {
        cc_api_req q = { 0 };
        q.path = "/auth/devices";
        q.cancel = cancel;
        cc_api_result r;
        char path[160] = "";
        if (cc_auth_call(a, &q, &r, deadline) == 0 && cj_is_arr(r.payload)) {
            for (size_t i = 0; i < cj_arr_size(r.payload); i++) {
                cj_val *d = cj_arr_get(r.payload, i);
                cj_val *cur = cj_obj_get(d, "isCurrent"), *rev = cj_obj_get(d, "revokedAt"), *id = cj_obj_get(d, "deviceId");
                if (cj_is_bool(cur) && cj_get_bool(cur) && (!rev || cj_is_null(rev)) && cj_is_str(id) && safe_id(cj_get_str(id))) {
                    snprintf(path, sizeof path, "/auth/devices/%s/revoke", cj_get_str(id));
                    break;
                }
            }
            if (!path[0]) cc_log(CC_LOG_WARN, "auth", "logout: current device not found");
        } else {
            cc_log(CC_LOG_WARN, "auth", "logout: list devices failed kind=%s", cc_api_fail_name(r.fail));
        }
        cc_api_result_free(&r);
        if (path[0]) {
            cc_api_req rq = { 0 };
            rq.method = "POST";
            rq.path = path;
            rq.cancel = cancel;
            revoked = cc_auth_call(a, &rq, &r, deadline) == 0;
            if (!revoked) cc_log(CC_LOG_WARN, "auth", "logout: revoke failed kind=%s status=%ld", cc_api_fail_name(r.fail), r.status);
            cc_api_result_free(&r);
        }
    }
    cc_mutex_lock(&a->mu);
    if (a->token) clear_locked(a);
    a->logging_out = false;
    cc_mutex_unlock(&a->mu);
    cc_log(CC_LOG_INFO, "auth", "logout revoked=%d", revoked ? 1 : 0);
    return revoked;
}

/* ---------------------------------------------------------------- WebSocket 会话用（T076） */

bool cc_auth_token_snapshot(cc_auth *a, char **token, uint64_t *sess, uint64_t *gen, char *user_id) {
    *token = NULL;
    if (!a) return false;
    cc_mutex_lock(&a->mu);
    char *t = a->token ? dup_str(a->token) : NULL;
    *sess = a->sess;
    *gen = a->gen;
    if (user_id) copy_str(user_id, 64, a->info.user_id);
    cc_mutex_unlock(&a->mu);
    *token = t;
    return t != NULL;
}

int cc_auth_recover_token(cc_auth *a, uint64_t sess, uint64_t gen, uint64_t deadline, cc_net_cancel *cancel,
                          bool *refreshed) {
    if (refreshed) *refreshed = false;
    if (!a) return 1;
    cc_api_result res;
    memset(&res, 0, sizeof res);
    int out = recover(a, sess, gen, deadline, cancel, &res, refreshed);
    cc_api_result_free(&res);
    return out == OUT_OK ? 0 : out == OUT_REJECTED ? 1 : 2;
}

uint64_t cc_auth_end_local(cc_auth *a, uint64_t sess, int reason) {
    if (!a) return 0;
    cc_mutex_lock(&a->mu);
    bool mine = a->token && a->sess == sess && !manual_locked(a);
    if (mine) clear_locked(a);
    else if (a->token && a->sess == sess) hold_locked(a, reason, "", false); /* 退出中：退出被取消时补报 */
    uint64_t ended = mine ? a->sess : 0;
    cc_mutex_unlock(&a->mu);
    if (mine) cc_log(CC_LOG_WARN, "auth", "session ended locally");
    return ended;
}

uint64_t cc_auth_session_id(cc_auth *a) {
    if (!a) return 0;
    cc_mutex_lock(&a->mu);
    uint64_t s = a->sess;
    cc_mutex_unlock(&a->mu);
    return s;
}

bool cc_auth_logged_in(cc_auth *a, uint64_t *sess) {
    if (sess) *sess = 0;
    if (!a) return false;
    cc_mutex_lock(&a->mu);
    bool in = a->token != NULL;
    if (sess) *sess = a->sess;
    cc_mutex_unlock(&a->mu);
    return in;
}

void cc_auth_set_end_ex(cc_auth *a, cc_auth_end_ex_fn fn) {
    if (!a) return;
    cc_mutex_lock(&a->mu);
    a->on_end_ex = fn;
    cc_mutex_unlock(&a->mu);
}

/* ---- 扫码登录兑换（022 T074） ---- */

int cc_auth_do_qr_redeem(cc_auth *a, const char *login_code, cc_net_cancel *cancel, cc_api_result *res) {
    if (!login_code || !*login_code) {
        set_fail(res, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "登录码为空");
        return -1;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "refresh_token");
    cj_w_str(&w, login_code);
    if (a->device_name[0]) {
        cj_w_key(&w, "device_name");
        cj_w_str(&w, a->device_name);
    }
    if (a->platform[0]) {
        cj_w_key(&w, "platform");
        cj_w_str(&w, a->platform);
    }
    cj_w_obj_end(&w);
    if (post_json(a, "/auth/refresh", cj_w_finish(&w, NULL), cancel, res) != 0) return -1;
    cc_mutex_lock(&a->mu);
    int rc = res->payload ? adopt_locked(a, res->payload, false) : CC_ERR_PROTOCOL;
    cc_mutex_unlock(&a->mu);
    if (rc != 0) {
        res->fail = rc == CC_ERR_NOMEM ? CC_FAIL_UNKNOWN : CC_FAIL_DECODING;
        res->net_err = rc == CC_ERR_NOMEM ? rc : 0;
        copy_str(res->message, sizeof res->message, rc == CC_ERR_NOMEM ? "内存不足" : "兑换响应缺少令牌或用户");
        return -1;
    }
    cc_log(CC_LOG_INFO, "auth", "qr login ok");
    return 0;
}
