/* 应用路由与登录状态机，说明见 router.h。 */
#include "router.h"
#include "fake/jsonl.h"
#include "i18n/i18n.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

/* ------------------------------------------------------------------ 小工具 */

static void wipe(char *s, size_t cap) {
    volatile char *p = s;
    for (size_t i = 0; i < cap; i++) p[i] = 0;
}

static void copy(char *dst, size_t cap, const char *src) { snprintf(dst, cap, "%s", src ? src : ""); }

/* 按 UTF-8 字符边界截断复制（服务端说明可能长于缓冲，不能截在多字节字符中间） */
static void copy_utf8(char *dst, size_t cap, const char *src) {
    if (!cap) return;
    size_t n = src ? strlen(src) : 0;
    if (n >= cap) {
        n = cap - 1;
        while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) n--; /* 退到字符起始字节 */
    }
    if (n) memcpy(dst, src, n);
    dst[n] = 0;
}

/* UTF-8 字符数（不校验） */
static int u8_count(const char *s) {
    int n = 0;
    for (; *s; s++)
        if (((unsigned char)*s & 0xC0) != 0x80) n++;
    return n;
}

/* 去首尾 ASCII 空白，写入 out */
static void trim_to(const char *s, char *out, size_t cap) {
    while (*s && isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) n--;
    if (n >= cap) n = cap - 1;
    memcpy(out, s, n);
    out[n] = 0;
}

/* 同核心：去首尾空白、ASCII 字母转小写（只用于本地比较与预填） */
static void norm_account(const char *s, char *out, size_t cap) {
    trim_to(s, out, cap);
    for (char *p = out; *p; p++) *p = (char)tolower((unsigned char)*p);
}

static void clear_errors(router *r) {
    for (int i = 0; i < RT_FIELD_COUNT; i++) r->field_err[i] = -1;
    r->fail = RF_NONE;
    r->fail_msg[0] = 0;
}

static void set_route(router *r, rt_route to) {
    if (r->route != to) r->route_gen++;
    r->route = to;
}

/* ------------------------------------------------------------------ 历史账号与预填 */

static void reload_remembered(router *r) {
    r->remembered_n = 0;
    if (r->be.remembered_list) r->remembered_n = (int)r->be.remembered_list(r->be.core, r->remembered, CC_REMEMBERED_MAX);
    if (r->remembered_n > CC_REMEMBERED_MAX) r->remembered_n = CC_REMEMBERED_MAX;
}

/* 规则同 Swift applyRemembered：上次明确取消“记住密码”时不带出密码；从未选择过时，有保存的密码就勾选 */
static void apply_remembered(router *r, const char *account) {
    int pref = r->be.remember_pref ? r->be.remember_pref(r->be.core) : -1;
    copy(r->account, sizeof r->account, account);
    wipe(r->password, sizeof r->password);
    bool saved = false;
    if (pref != 0 && r->be.password_has && r->be.password_has(r->be.core, account) && r->be.password_get)
        saved = r->be.password_get(r->be.core, account, r->password, sizeof r->password);
    r->remember = pref < 0 ? saved : pref == 1;
    clear_errors(r);
}

/* 进入登录阶段（启动或会话结束）：载入历史账号并预填最近一个；有密码时停在账号密码页，否则扫码页 */
static void enter_auth(router *r) {
    reload_remembered(r);
    r->account[0] = 0;
    wipe(r->password, sizeof r->password);
    wipe(r->confirm, sizeof r->confirm);
    r->nickname[0] = 0;
    int pref = r->be.remember_pref ? r->be.remember_pref(r->be.core) : -1;
    r->remember = pref == 1;
    if (r->remembered_n > 0) apply_remembered(r, r->remembered[0].username);
    clear_errors(r);
    r->submitting = false;
    r->pending = 0;
    r->terms_prompt = false;
    set_route(r, r->password[0] ? RT_LOGIN : r->account[0] && r->ended ? RT_LOGIN : RT_QR);
}

static void load_agreement(router *r) {
    if (!r->be.agreement_load || r->agreement == RT_AGR_LOADING || r->agreement == RT_AGR_READY) return;
    r->agreement_req = r->be.agreement_load(r->be.core);
    r->agreement = r->agreement_req ? RT_AGR_LOADING : RT_AGR_FAILED;
}

/* ------------------------------------------------------------------ 初始化 */

void router_init(router *r, const app_backend *be) {
    memset(r, 0, sizeof *r);
    for (int i = 0; i < RT_FIELD_COUNT; i++) r->field_err[i] = -1;
    r->upd_last_result = -1;
    r->next_deadline = -1;
    cc_prefs_defaults(&r->prefs);
    if (!be) {
        r->demo = true;
        r->logged_in = true;
        r->route = RT_MAIN;
        return;
    }
    r->be = *be;
    if (r->be.prefs_get) r->be.prefs_get(r->be.core, &r->prefs);
    cc_session_info s;
    memset(&s, 0, sizeof s);
    if (r->be.session) r->be.session(r->be.core, &s);
    if (s.logged_in) {
        /* 已登录（假服务预置会话）：直接进主界面 */
        r->logged_in = true;
        r->session_gen = s.generation;
        copy(r->user_id, sizeof r->user_id, s.user_id);
        set_route(r, RT_MAIN);
        if (r->be.ws_start) r->be.ws_start(r->be.core);
    } else {
        enter_auth(r);
    }
    load_agreement(r); /* 预取：进注册页前通常已加载完 */
}

/* ------------------------------------------------------------------ 失败分类 */

/* 旧核心（payload 没有 server_message）时的兜底判断（T020/T021 复核 H1）：只在 payload 带业务码时才认为 message
 * 来自服务端，且排除核心补的“HTTP <状态>”。核心现在在 payload 里单独给 server_message，有这个键时只用它。 */
static bool is_server_text(bool has_code, const char *message) {
    if (!has_code || !message || !*message) return false;
    if (strncmp(message, "HTTP ", 5) == 0) {
        const char *p = message + 5;
        while (*p >= '0' && *p <= '9') p++;
        if (*p == 0 && p > message + 5) return false;
    }
    return true;
}

rt_fail router_classify(const char *payload, int32_t code, bool registering, char *msg, size_t cap, const char *message) {
    int fail = 0, status = 0;
    bool has_code = false;
    long long bizcode = code;
    jl_doc *d = payload && *payload ? jl_parse(payload, strlen(payload), NULL, 0) : NULL;
    const jl_val *root = d ? jl_root(d) : NULL;
    const jl_val *sm = root ? jl_get(root, "server_message") : NULL;
    if (root) {
        fail = (int)jl_num(root, "fail", 0);
        status = (int)jl_num(root, "status", 0);
        const jl_val *c = jl_get(root, "code");
        if (c && c->type == JL_NUM) bizcode = (long long)c->num, has_code = true;
        else if (c && c->type == JL_STR) bizcode = 0, sscanf(c->str, "%lld", &bizcode), has_code = true;
    }
    if (msg && cap) {
        if (sm) copy(msg, cap, sm->type == JL_STR ? sm->str : ""); /* 核心区分了来源：只显示服务端说明 */
        else copy(msg, cap, is_server_text(has_code, message) ? message : "");
    }
    jl_free(d);
    if (bizcode == 40410) return RF_DELETED;
    if (registering && (bizcode == 40901 || status == 409)) return RF_ALREADY;
    if (fail == CC_FAIL_UPGRADE_REQUIRED || bizcode == 42601 || status == 426) return RF_UPGRADE;
    if (!registering && (bizcode == 40301 || fail == CC_FAIL_FORBIDDEN)) return RF_BANNED;
    if (fail == CC_FAIL_OFFLINE || fail == CC_FAIL_TIMEOUT) return registering ? RF_REG_UNCERTAIN : RF_NETWORK;
    if (!registering && (fail == CC_FAIL_UNAUTHORIZED || bizcode == 40004)) return RF_CREDENTIALS;
    return RF_OTHER;
}

/* ------------------------------------------------------------------ 事件 */

static void enter_upgrade(router *r) {
    if (r->demo) return;
    r->upgrade = true;
    r->route_gen++;
}

static bool payload_is_upgrade(const char *payload) {
    if (!payload || !*payload) return false;
    jl_doc *d = jl_parse(payload, strlen(payload), NULL, 0);
    bool up = d && (int)jl_num(jl_root(d), "fail", 0) == CC_FAIL_UPGRADE_REQUIRED;
    jl_free(d);
    return up;
}

static void on_login_done(router *r) {
    bool reg = r->pending_register;
    r->submitting = false;
    r->pending = 0;
    cc_session_info s;
    memset(&s, 0, sizeof s);
    if (r->be.session) r->be.session(r->be.core, &s);
    const char *acct = r->pending_account;
    if (r->be.remembered_record) r->be.remembered_record(r->be.core, acct, s.nickname[0] ? s.nickname : NULL, s.avatar_url[0] ? s.avatar_url : NULL);
    if (!reg) {
        /* 同 Flutter recordLogin：勾选时保存本次密码，未勾选则清掉该账号此前保存的密码 */
        if (r->remember && r->be.password_save) r->be.password_save(r->be.core, acct, r->password);
        else if (!r->remember && r->be.password_clear) r->be.password_clear(r->be.core, acct);
    }
    wipe(r->password, sizeof r->password);
    wipe(r->confirm, sizeof r->confirm);
}

static void on_login_failed(router *r, const cc_event *ev) {
    bool reg = r->pending_register;
    r->submitting = false;
    r->pending = 0;
    r->fail = router_classify(ev->payload_json, ev->code, reg, r->fail_msg, sizeof r->fail_msg, ev->message);
    if (r->fail == RF_CREDENTIALS) wipe(r->password, sizeof r->password);
    if (r->fail == RF_UPGRADE) enter_upgrade(r);
}

static void on_agreement(router *r, const cc_event *ev) {
    r->agreement_req = 0;
    if (ev->kind != CC_EV_DONE) {
        r->agreement = RT_AGR_FAILED;
        return;
    }
    jl_doc *d = jl_parse(ev->payload_json, strlen(ev->payload_json), NULL, 0);
    const jl_val *root = d ? jl_root(d) : NULL;
    r->agreement = RT_AGR_READY;
    r->agreement_configured = root && jl_bool(root, "configured", false);
    copy(r->agreement_fp, sizeof r->agreement_fp, root ? jl_str(root, "fingerprint") : NULL);
    bool accepted = root && jl_bool(root, "accepted", false);
    r->agreement_updated = root && jl_bool(root, "updated", false);
    jl_free(d);
    if (!r->agreement_fp[0]) r->agreement_configured = false;
    /* 协议加载前用户已勾选：把这次同意绑定到刚加载的指纹（同 Swift applyLoaded） */
    if (r->agree_touched && r->agreed && r->agreement_configured && !r->agreement_updated && r->be.agreement_set)
        r->be.agreement_set(r->be.core, r->agreement_fp, true);
    else if (r->agreement_updated) r->agreed = false;
    else if (!r->agree_touched && r->route != RT_REGISTER) r->agreed = accepted;
    if (r->agreement_configured && r->fail == RF_AGREEMENT) r->fail = RF_NONE;
}

static void on_update_checked(router *r, const cc_event *ev) {
    r->upd_last_result = ev->code;
    if (ev->req && ev->req == r->upd_check_req) r->upd_check_req = 0;
    jl_doc *d = jl_parse(ev->payload_json, strlen(ev->payload_json), NULL, 0);
    const jl_val *rel = d ? jl_get(jl_root(d), "release") : NULL;
    if (rel && rel->type == JL_OBJ) {
        copy(r->upd_version, sizeof r->upd_version, jl_str(rel, "version"));
        copy(r->upd_notes, sizeof r->upd_notes, jl_str(rel, "release_notes"));
    }
    jl_free(d);
    if (ev->code == CC_UPDATE_RESULT_MANDATORY) enter_upgrade(r);
}

/* 界面发起的退出：手动退出（reason 0）与界面判定的会话结束（实时连接被服务端终止，RT_END_KICKED）共用。
 * 被踢走核心的被动结束入口（cc_auth_end_passive：只清草稿与令牌，保留会话、消息与待发缓存，复核 M1）；
 * 手动退出走 cc_auth_logout（撤销设备并清本账号缓存）。 */
static void end_session_from_ui(router *r, int reason) {
    if (!r->logged_in || r->signing_out) return;
    r->ended = reason;
    r->ended_msg[0] = 0;
    r->signing_out = true;
    if (reason == RT_END_KICKED && r->be.end_passive) r->logout_req = r->be.end_passive(r->be.core, CC_SESSION_KICKED);
    else r->logout_req = r->be.logout ? r->be.logout(r->be.core) : 0;
    if (!r->logout_req) r->signing_out = false; /* 退出没发出去：不留在“正在退出”遮罩下（复核 L1） */
}

/* 实时连接停止的原因里，哪些表示本设备的登录在服务端已不可用（复核 M2）：1008（在别处下线、设备被撤销、封禁、
 * 注销）、握手 403、刷新令牌成功后握手仍 401、authed 的用户与当前会话不符。这几种核心都不会自动重连，界面若只提示
 * “实时连接已停止”给个重连按钮，重连也会再次被拒，所以统一按被踢退出到登录页。 */
static bool ws_stop_is_kick(int stop) {
    return stop == CC_WS_STOP_POLICY || stop == CC_WS_STOP_FORBIDDEN || stop == CC_WS_STOP_UNAUTHORIZED ||
           stop == CC_WS_STOP_USER_MISMATCH;
}

static void on_ws_state(router *r, const cc_event *ev) {
    if (ev->req != CC_WS_SESSION || ev->code != CC_WS_STATE_STOPPED) return;
    jl_doc *d = jl_parse(ev->payload_json, strlen(ev->payload_json), NULL, 0);
    int stop = d ? (int)jl_num(jl_root(d), "stop", 0) : 0;
    jl_free(d);
    /* ev->message 是核心的内部诊断（如“握手被拒（403）”“服务端终止了连接（1008）”），不显示给用户（复核 H1） */
    if (stop == CC_WS_STOP_UPGRADE) enter_upgrade(r);
    else if (ws_stop_is_kick(stop)) end_session_from_ui(r, RT_END_KICKED);
}

static void on_diag(router *r, const cc_event *ev) {
    r->diag_req = 0;
    jl_doc *d = jl_parse(ev->payload_json, strlen(ev->payload_json), NULL, 0);
    const jl_val *root = d ? jl_root(d) : NULL;
    r->diag_status = root ? (int)jl_num(root, "status", 0) : 0;
    r->diag_ms = root ? jl_num(root, "ms", 0) : 0;
    r->diag_fail = root ? (int)jl_num(root, "fail", 0) : 0;
    jl_free(d);
    r->diag_state = ev->kind == CC_EV_DONE ? RT_DIAG_OK : RT_DIAG_FAIL;
}

static void handle_event(router *r, const cc_event *ev) {
    switch (ev->kind) {
    case CC_EV_DONE:
    case CC_EV_FAILED:
        if (ev->req && ev->req == r->pending) {
            if (ev->kind == CC_EV_DONE) on_login_done(r);
            else on_login_failed(r, ev);
        } else if (ev->req && ev->req == r->agreement_req) {
            on_agreement(r, ev);
        } else if (ev->req && ev->req == r->diag_req) {
            on_diag(r, ev);
        } else if (ev->req && ev->req == r->logout_req) {
            r->logout_req = 0; /* 会话由核心清空，下面的会话同步换页 */
        } else if (ev->kind == CC_EV_FAILED && payload_is_upgrade(ev->payload_json)) {
            enter_upgrade(r); /* 任何请求都可能以“需要升级”失败 */
        }
        break;
    case CC_EV_SESSION_ENDED: {
        /* message 可能是核心的内部诊断（“HTTP 401”、中文“登录已过期…”），不显示；payload 的 server_message 是服务端说明 */
        r->ended = ev->code;
        r->ended_msg[0] = 0;
        jl_doc *d = ev->payload_json && *ev->payload_json ? jl_parse(ev->payload_json, strlen(ev->payload_json), NULL, 0) : NULL;
        const jl_val *sm = d ? jl_get(jl_root(d), "server_message") : NULL;
        if (sm && sm->type == JL_STR) copy_utf8(r->ended_msg, sizeof r->ended_msg, sm->str);
        jl_free(d);
        break;
    }
    case CC_EV_WS_STATE: on_ws_state(r, ev); break;
    case CC_EV_UPDATE_CHECKED: on_update_checked(r, ev); break;
    case CC_EV_PREFS_CHANGED:
        if (r->be.prefs_get) r->be.prefs_get(r->be.core, &r->prefs);
        break;
    default: break;
    }
}

/* ------------------------------------------------------------------ 每帧 */

static void sync_session(router *r) {
    cc_session_info s;
    memset(&s, 0, sizeof s);
    if (r->be.session) r->be.session(r->be.core, &s);
    copy(r->self_name, sizeof r->self_name, s.nickname[0] ? s.nickname : s.username);
    if (s.logged_in && (!r->logged_in || strcmp(s.user_id, r->user_id) != 0)) {
        /* 扫码登录：仍在扫码页，或手机已确认（兑换中）时切走了页面——兑换成功优先于取消，会话照样建立（复核 L2） */
        bool via_qr = !r->pending && (r->route == RT_QR || r->qr.phase == CC_QRL_SIGNING_IN || r->qr.phase == CC_QRL_DONE);
        r->logged_in = true;
        r->session_gen = s.generation;
        copy(r->user_id, sizeof r->user_id, s.user_id);
        r->ended = 0;
        r->signing_out = false;
        if (r->qr_active && r->be.qr_cancel) r->be.qr_cancel(r->be.core);
        r->qr_active = false;
        r->qr_start_failed = false;
        r->qr_size = 0;
        /* 扫码登录成功：记录历史账号（同 Swift recordQRLogin） */
        if (via_qr && s.username[0] && r->be.remembered_record)
            r->be.remembered_record(r->be.core, s.username, s.nickname[0] ? s.nickname : NULL, s.avatar_url[0] ? s.avatar_url : NULL);
        memset(&r->qr, 0, sizeof r->qr);
        if (r->be.ws_start) r->be.ws_start(r->be.core); /* 登录后的实时连接由界面开启 */
        set_route(r, RT_MAIN);
    } else if (!s.logged_in && r->logged_in) {
        r->logged_in = false;
        r->user_id[0] = 0;
        r->signing_out = false;
        r->logout_req = 0;
        enter_auth(r);
        if (r->ended) set_route(r, RT_LOGIN); /* 被动结束：停在账号密码页显示原因 */
    } else if (s.logged_in) {
        r->session_gen = s.generation;
    }
}

/* 开始扫码；失败时停在“失败”状态等用户点重试（不每帧重试，复核 L3） */
static void qr_begin(router *r) {
    r->qr_size = 0;
    r->qr_text[0] = 0;
    r->qr_active = r->be.qr_start(r->be.core) == 0;
    r->qr_start_failed = !r->qr_active;
    if (r->qr_start_failed) {
        memset(&r->qr, 0, sizeof r->qr);
        r->qr.phase = CC_QRL_FAILED;
        r->qr.fail = CC_FAIL_UNKNOWN;
    }
}

static void sync_qr(router *r) {
    bool want = !r->demo && !r->upgrade && !r->logged_in && r->route == RT_QR && r->be.qr_start;
    if (want && !r->qr_active && !r->qr_start_failed) {
        qr_begin(r);
    } else if (!want && r->qr_active) {
        if (r->be.qr_cancel && !r->logged_in) r->be.qr_cancel(r->be.core);
        r->qr_active = false;
        r->qr_size = 0;
        r->qr_text[0] = 0;
    }
    if (!want) r->qr_start_failed = false; /* 下次进扫码页重新开始 */
    if (!r->qr_active || !r->be.qr_status) return;
    r->be.qr_status(r->be.core, &r->qr);
    const char *txt = r->qr.phase == CC_QRL_WAITING ? r->qr.qr_id : "";
    if (strcmp(txt, r->qr_text) != 0) {
        copy(r->qr_text, sizeof r->qr_text, txt);
        r->qr_size = 0;
        if (txt[0] && cc_qr_matrix(txt, r->qr_modules, sizeof r->qr_modules, &r->qr_size) != 0) r->qr_size = 0;
    }
}

void router_frame(router *r, double now) {
    r->now = now;
    if (r->demo) return;
    r->next_deadline = r->be.tick ? r->be.tick(r->be.core, now) : -1;
    if (r->be.poll_events) {
        const cc_event *ev = NULL;
        size_t n = r->be.poll_events(r->be.core, &ev);
        for (size_t i = 0; i < n; i++) handle_event(r, &ev[i]);
    }
    sync_session(r);
    sync_qr(r);
}

/* ------------------------------------------------------------------ 命令 */

void router_go(router *r, rt_route page) {
    if (r->demo || r->submitting || r->logged_in || page == r->route) return;
    if (page != RT_LOGIN && page != RT_QR && page != RT_REGISTER) return;
    bool was_reg = r->route == RT_REGISTER;
    clear_errors(r);
    r->terms_prompt = false;
    if (page == RT_REGISTER || (was_reg && page == RT_LOGIN)) {
        wipe(r->password, sizeof r->password);
        wipe(r->confirm, sizeof r->confirm);
        r->nickname[0] = 0;
    }
    /* 注册页不沿用登录页预填的历史账号；回到登录页时还原（同 Swift show） */
    if (page == RT_REGISTER && !was_reg) {
        copy(r->account_before_register, sizeof r->account_before_register, r->account);
        r->account[0] = 0;
        r->agreed = false; /* 注册页始终要重新勾选 */
        r->agree_touched = false;
        load_agreement(r);
    } else if (was_reg && page != RT_REGISTER) {
        if (!r->account[0]) copy(r->account, sizeof r->account, r->account_before_register);
        r->account_before_register[0] = 0;
    }
    if (page == RT_LOGIN) reload_remembered(r);
    set_route(r, page);
}

void router_edited(router *r, int field) {
    if (field >= 0 && field < RT_FIELD_COUNT) r->field_err[field] = -1;
    if (r->fail != RF_AGREEMENT) {
        r->fail = RF_NONE;
        r->fail_msg[0] = 0;
    }
}

static bool validate(router *r, bool reg) {
    for (int i = 0; i < RT_FIELD_COUNT; i++) r->field_err[i] = -1;
    char acct[128];
    trim_to(r->account, acct, sizeof acct);
    if (!acct[0]) r->field_err[RT_FIELD_ACCOUNT] = I18N_authAccountRequired;
    if (!r->password[0]) r->field_err[RT_FIELD_PASSWORD] = I18N_authPasswordRequired;
    if (reg) {
        char nick[256];
        trim_to(r->nickname, nick, sizeof nick);
        if (u8_count(nick) > RT_NICKNAME_MAX_CHARS) r->field_err[RT_FIELD_NICKNAME] = I18N_authNicknameHint;
        if (r->password[0] && u8_count(r->password) < RT_PASSWORD_MIN_CHARS) r->field_err[RT_FIELD_PASSWORD] = I18N_mePasswordTooShort;
        if (!r->confirm[0]) r->field_err[RT_FIELD_CONFIRM] = I18N_authConfirmPasswordRequired;
        else if (strcmp(r->confirm, r->password) != 0) r->field_err[RT_FIELD_CONFIRM] = I18N_authPasswordMismatch;
    }
    for (int i = 0; i < RT_FIELD_COUNT; i++)
        if (r->field_err[i] >= 0) return false;
    return true;
}

bool router_submit(router *r) {
    if (r->demo || r->submitting || r->logged_in || (r->route != RT_LOGIN && r->route != RT_REGISTER)) return false;
    bool reg = r->route == RT_REGISTER;
    r->fail = RF_NONE;
    r->fail_msg[0] = 0;
    if (!validate(r, reg)) return false;
    if (reg && !(r->agreement == RT_AGR_READY && r->agreement_configured)) {
        r->fail = RF_AGREEMENT;
        load_agreement(r);
        return false;
    }
    if (!r->agreed) {
        r->terms_prompt = true;
        return false;
    }
    norm_account(r->account, r->pending_account, sizeof r->pending_account);
    r->pending_register = reg;
    r->ended = 0;
    if (reg) {
        char nick[256];
        trim_to(r->nickname, nick, sizeof nick);
        r->pending = r->be.register_account ? r->be.register_account(r->be.core, r->pending_account, r->password, nick[0] ? nick : NULL) : 0;
    } else {
        r->pending = r->be.login ? r->be.login(r->be.core, r->pending_account, r->password) : 0;
    }
    if (!r->pending) {
        r->fail = RF_OTHER;
        return false;
    }
    r->submitting = true;
    return true;
}

void router_set_agreed(router *r, bool agreed) {
    r->agreed = agreed;
    r->agree_touched = true;
    r->terms_prompt = false;
    if (agreed) r->agreement_updated = false;
    if (r->be.agreement_set && (r->agreement_fp[0] || !agreed))
        r->be.agreement_set(r->be.core, agreed ? r->agreement_fp : NULL, agreed);
}

void router_accept_terms(router *r) {
    router_set_agreed(r, true);
    router_submit(r);
}

void router_set_remember(router *r, bool remember) {
    r->remember = remember;
    if (r->be.remember_set_pref) r->be.remember_set_pref(r->be.core, remember);
    if (!remember && r->be.password_clear) {
        /* 取消时立即删掉当前账号已保存的密码（不等到下次登录） */
        char acct[128];
        norm_account(r->account, acct, sizeof acct);
        if (acct[0]) r->be.password_clear(r->be.core, acct);
        reload_remembered(r);
    }
}

void router_select_remembered(router *r, int i) {
    if (i < 0 || i >= r->remembered_n || r->submitting) return;
    char acct[128];
    copy(acct, sizeof acct, r->remembered[i].username);
    apply_remembered(r, acct);
}

void router_forget_remembered(router *r, int i) {
    if (i < 0 || i >= r->remembered_n || r->submitting) return;
    char acct[128];
    copy(acct, sizeof acct, r->remembered[i].username);
    if (r->be.remembered_forget) r->be.remembered_forget(r->be.core, acct);
    if (r->be.password_clear) r->be.password_clear(r->be.core, acct);
    char cur[128];
    norm_account(r->account, cur, sizeof cur);
    if (strcmp(cur, acct) == 0) wipe(r->password, sizeof r->password);
    reload_remembered(r);
}

void router_logout(router *r) {
    if (r->demo) return;
    end_session_from_ui(r, 0);
}

void router_qr_refresh(router *r) {
    if (r->route != RT_QR || r->logged_in || !r->be.qr_start) return;
    qr_begin(r);
}

void router_qr_retry(router *r) {
    if (r->qr_active && r->qr.phase == CC_QRL_FAILED && r->qr.retryable && r->be.qr_retry && r->be.qr_retry(r->be.core) == 0) return;
    router_qr_refresh(r);
}

void router_update_download(router *r) {
    if (r->be.update_download) r->be.update_download(r->be.core);
}

void router_update_check(router *r) {
    if (!r->be.update_check) return;
    cc_req req = r->be.update_check(r->be.core);
    if (req) r->upd_check_req = req;   /* 没发出去（0）：不留在“正在检查” */
}

bool router_update_cancel(router *r) { return r->be.update_cancel && r->be.update_cancel(r->be.core); }

void router_diag_open(router *r, bool open) {
    bool was = r->diag_open;
    r->diag_open = open;
    if (open && !was) router_diag_run(r); /* 每次打开都重测，不显示上一次的旧结果（复核 L7） */
}

void router_diag_run(router *r) {
    if (r->diag_state == RT_DIAG_RUNNING || !r->be.diag_api) return;
    r->diag_req = r->be.diag_api(r->be.core, "/settings/general"); /* 不需要登录的 JSON 接口 */
    r->diag_state = r->diag_req ? RT_DIAG_RUNNING : RT_DIAG_FAIL;
}

/* 写回偏好；失败（参数不合法、落盘失败）时撤回这次改动并以后端的实际值为准，界面提示“保存失败，已恢复原设置”
 * （复核 L8）。落盘失败时核心内存里已是新值，写回旧值让内存与磁盘一致。 */
static int save_prefs_ex(router *r, const cc_app_prefs *old, bool quiet_invalid) {
    if (!r->be.prefs_set) return 0;
    int rc = r->be.prefs_set(r->be.core, &r->prefs);
    if (rc == 0) return 0;
    if (rc != CC_ERR_INVALID) r->be.prefs_set(r->be.core, old);
    if (r->be.prefs_get) r->be.prefs_get(r->be.core, &r->prefs);
    else r->prefs = *old;
    if (!(quiet_invalid && rc == CC_ERR_INVALID)) r->prefs_save_failed = true;
    return rc;
}
static void save_prefs(router *r, const cc_app_prefs *old) { (void)save_prefs_ex(r, old, false); }

int router_set_prefs(router *r, const cc_app_prefs *p, bool quiet_invalid) {
    if (!p) return CC_ERR_INVALID;
    cc_app_prefs old = r->prefs;
    r->prefs = *p;
    return save_prefs_ex(r, &old, quiet_invalid);
}

void router_set_theme(router *r, int theme) {
    if (theme < CC_THEME_SYSTEM || theme > CC_THEME_DARK) return;
    cc_app_prefs old = r->prefs;
    r->prefs.theme = theme;
    save_prefs(r, &old);
}

void router_set_accent(router *r, const char *accent) {
    if (!accent || strlen(accent) >= sizeof r->prefs.accent) return;
    cc_app_prefs old = r->prefs;
    copy(r->prefs.accent, sizeof r->prefs.accent, accent);
    save_prefs(r, &old);
}

void router_set_language(router *r, const char *tag) {
    if (!tag || strlen(tag) >= sizeof r->prefs.language) return;
    cc_app_prefs old = r->prefs;
    copy(r->prefs.language, sizeof r->prefs.language, tag);
    save_prefs(r, &old);
}

bool router_apply_redeem_language(router *r, bool ok, const char *plan_code) {
    if (!r || !ok || !plan_code || strcmp(plan_code, "zh_customer") != 0) return false;
    cc_edition_policy pol;
    cc_edition_policy_for(r->be.edition ? r->be.edition(r->be.core) : CC_EDITION_NORMAL, &pol);
    if (pol.language_fixed_es) return false;
    if (!strcmp(r->prefs.language, "zh-Hans")) return false;
    router_set_language(r, "zh-Hans");
    return true;
}

ui_lang router_resolve_lang(int edition, const char *saved, const char *const *sys, int nsys) {
    cc_edition_policy pol;
    cc_edition_policy_for(edition, &pol);
    if (pol.language_fixed_es) return UI_LANG_ES;
    ui_lang fb = ui_lang_resolve(pol.fallback_language[0] ? pol.fallback_language : "es", UI_LANG_ES);
    if (saved && saved[0]) return ui_lang_resolve(saved, fb);
    return ui_lang_resolve_list(sys, nsys, fb);
}

/* ------------------------------------------------------------------ 文案 */

const char *router_fail_title(const router *r) {
    switch (r->fail) {
    case RF_NONE: return NULL;
    case RF_CREDENTIALS: return TR(v4SysAuthWrongCredentials);
    case RF_NETWORK: return TR(v4SysAuthNetworkTitle);
    case RF_UPGRADE: return TR(v4SysAuthUpgradeTitle);
    case RF_AGREEMENT: return r->agreement == RT_AGR_LOADING ? TR(authAgreementLoading) : TR(authAgreementRequired);
    case RF_REG_UNCERTAIN: return TR(meFailureUncertain);
    case RF_BANNED:
    case RF_DELETED:
    case RF_ALREADY:
    case RF_OTHER: return r->fail_msg[0] ? r->fail_msg : TR(authRequestFailed);
    }
    return NULL;
}

const char *router_fail_body(const router *r) {
    switch (r->fail) {
    case RF_CREDENTIALS: return TR(v4SysAuthWrongCredentialsBody);
    case RF_NETWORK: return TR(v4SysAuthNetworkBody);
    case RF_ALREADY: return TR(authHaveAccount);
    default: return NULL;
    }
}

const char *router_ended_text(const router *r) {
    if (!r->ended) return NULL;
    /* 服务端说明只在封禁、删号（原因对用户有意义）且界面语言是服务端会给出的语言时显示：
     * 服务端只按 X-App-Lang=es 翻译错误信封，其余语言返回中文原文；登录失效、被踢一律用本地文案。 */
    ui_lang lang = ui_i18n_lang();
    if (r->ended_msg[0] && (r->ended == CC_SESSION_BANNED || r->ended == CC_SESSION_ACCOUNT_DELETED) &&
        (lang == UI_LANG_ES || lang == UI_LANG_ZH))
        return r->ended_msg;
    /* 封禁、删除暂无专用文案键（arb 里没有），与被踢一样用“登录状态已失效” */
    return r->ended == CC_SESSION_REVOKED ? TR(sessionCredentialsRejected) : TR(meFailureUnauthorized);
}

bool router_in_main(const router *r) { return !r->upgrade && r->route == RT_MAIN && r->logged_in; }
