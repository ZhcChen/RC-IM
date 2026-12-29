/* 界面层接入平台系统集成（022 T051b），见 desktop_shell.h。 */
#include "desktop_shell.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "app.h"
#include "fake/jsonl.h"
#include "i18n/i18n.h"
#include "notify_rules.h"
#include "pages/pages.h"
#include "platform/platform.h"
#include "platform/platform_shell.h"
#include "ui/overlay.h"

enum { TRAY_SHOW = 1, TRAY_QUIT = 2 };

static struct {
    cc_core *core;
    bool inited;
    bool logged_in;            /* 上一帧的登录状态（变化时申请授权 / 清通知） */
    char self[64];
    nr_seen seen;
    nr_baseline missed;        /* 断线补通知基线（重连后、同步成功前有效） */
    int badge;                /* 上次设置的角标数（-1 未设置） */
    /* 托盘 */
    bool tray_ok, tray_tried;
    int tray_unread;           /* 上次托盘描述的未读数 */
    bool tray_dark;
    int tray_lang;
    int menu_lang;             /* 应用菜单（macOS）上次设置时的语言（-1 未设置） */
    bool resident;             /* 上次交给平台层的关窗驻留开关 */
    /* 会话列表缓存的代号（角标） */
    uint64_t list_gen;
    int64_t unread_total, unread_unmuted;
} D = { .badge = -1, .tray_unread = -1, .tray_lang = -1, .menu_lang = -1 };

static int64_t now_ms(void) { return (int64_t)time(NULL) * 1000; }   /* 墙钟（muted_until 是服务端墙钟时间） */

/* ---------------- 系统事件 / 托盘命令 / 通知点击 ---------------- */

static void on_sys(int ev, void *user) {
    (void)user;
    int why = plat_sys_event_ws_reason(ev);
    if (why && D.core) cc_ws_reconnect_now(D.core, why);
    if (D.core && ev == PLAT_EV_WINDOW_HIDDEN) cc_ws_set_foreground(D.core, false);
    if (D.core && ev == PLAT_EV_WINDOW_SHOWN) cc_ws_set_foreground(D.core, true);
}

static void on_tray(int id, void *user) {
    (void)user;
    if (id == TRAY_SHOW) plat_window_show();
    else if (id == TRAY_QUIT) plat_quit();
    else if (id == PLAT_MENU_ABOUT || id == PLAT_MENU_SETTINGS) {
        /* 应用菜单“关于 / 设置…”（macOS）：先把窗口拿出来；已登录在主界面时打开设置对应页，否则（登录页）关于给版本提示 */
        plat_window_show();
        if (router_in_main(app_router()) && D.logged_in) page_settings_open(id == PLAT_MENU_ABOUT ? SET_ABOUT : SET_HOME);
        else if (id == PLAT_MENU_ABOUT) ui_toast(cc_version());
    }
}

static void on_click(const char *id, const char *thread, void *user) {
    (void)id;
    (void)user;
    /* 平台已恢复并激活窗口；还在主界面（同一账号）才打开会话 / 群邀请页签 */
    if (!thread || !*thread || !router_in_main(app_router()) || !D.logged_in) return;
    if (strcmp(thread, DSH_THREAD_INVITATIONS) == 0) {
        page_groups_open(GR_SCR_DIR);   /* 群聊目录（进入时重新拉群邀请）→“群邀请”页签 */
        page_groups_set_tab(1, -1);
    } else {
        page_open_chat(thread);
    }
}

void dsh_init(cc_core *core) {
    nr_baseline_free(&D.missed);
    memset(&D, 0, sizeof D);
    D.badge = -1;
    D.tray_unread = -1;
    D.tray_lang = -1;
    D.menu_lang = -1;
    D.core = core;
    D.inited = true;
    plat_on_system_event(on_sys, NULL);
    plat_on_tray_command(on_tray, NULL);
    plat_on_notification_click(on_click, NULL);
}

void dsh_shutdown(void) {
    if (!D.inited) return;
    plat_on_system_event(NULL, NULL);
    plat_on_tray_command(NULL, NULL);
    plat_on_notification_click(NULL, NULL);
    plat_tray_remove();
    nr_baseline_free(&D.missed);
    D.inited = false;
}

bool dsh_tray_ready(void) { return D.tray_ok && plat_tray_shown(); }

bool dsh_resident_available(void) {
#if defined(__APPLE__)
    return true;
#elif defined(_WIN32)
    return dsh_tray_ready();
#else
    return false;
#endif
}

/* ---------------- 新消息 → 通知 ---------------- */

static bool arr_has(const jl_val *arr, const char *s) {
    if (!s || !*s) return false;
    for (size_t i = 0; i < jl_count(arr); i++) {
        const jl_val *v = jl_at(arr, i);
        if (v && v->type == JL_STR && strcmp(v->str, s) == 0) return true;
    }
    return false;
}

static int setting_flag(const jl_val *settings, const char *key) {
    const jl_val *v = jl_get(settings, key);
    return v && v->type == JL_BOOL ? (v->b ? 1 : 0) : -1;
}

/* 服务端用户设置里的三个推送开关；没加载 / 老服务端为 -1（按开） */
static void server_flags(int *priv, int *group, int *preview) {
    *priv = *group = *preview = -1;
    /* 放不下（CC_ERR_TOO_BIG）时换大缓冲区重取：8 KB 起每次 ×8，最多 4 MB；仍失败按开 */
    char *buf = NULL;
    int n = CC_ERR_TOO_BIG;
    for (size_t cap = 8192; n == CC_ERR_TOO_BIG && cap <= (size_t)4 << 20; cap *= 8) {
        char *nb = realloc(buf, cap);
        if (!nb) break;
        buf = nb;
        n = cc_user_settings_get(D.core, buf, cap);
    }
    if (n <= 0) {
        free(buf);
        return;
    }
    jl_doc *d = jl_parse(buf, (size_t)n, NULL, 0);
    free(buf);
    if (!d) return;
    const jl_val *s = jl_get(jl_root(d), "settings");
    if (s) {
        *priv = setting_flag(s, "notify_private");
        *group = setting_flag(s, "notify_group");
        *preview = setting_flag(s, "notify_show_preview");
    }
    jl_free(d);
}

typedef struct {
    nr_chat c;
    char name[256];
} chat_copy;

static void find_chat(const char *room, chat_copy *out) {
    memset(out, 0, sizeof *out);
    const cc_chat_list_view *v = cc_chat_list_acquire(D.core);
    if (!v) return;
    for (size_t i = 0; i < v->count; i++) {
        const cc_chat *c = &v->rows[i].chat;
        if (!c->room_id || strcmp(c->room_id, room) != 0) continue;
        out->c.found = true;
        out->c.is_group = c->room_type == CC_ROOM_GROUP;
        out->c.mode = c->notification_settings;
        out->c.is_muted = c->is_muted;
        out->c.muted_until_ms = c->muted_until_ms;
        snprintf(out->name, sizeof out->name, "%s", c->display_name ? c->display_name : "");
        break;
    }
    cc_chat_list_release(v);
    out->c.display_name = out->name;
}

/* 用户此刻是否在看这个会话：窗口在前台且是键盘焦点、选中该会话、没被弹层盖住 */
static bool viewing(const char *room) {
    const char *cur = bridge_current_room(g_ui.b);
    return plat_app_active() && cur && strcmp(cur, room) == 0 && !overlay_is_open();
}

/* 本机偏好 + 服务端开关（每次现取：设置随时会改） */
static void base_ctx(nr_context *x) {
    const cc_app_prefs *p = &app_router()->prefs;
    memset(x, 0, sizeof *x);
    x->self_id = D.self;
    x->enabled = p->notify;
    x->preview = p->notify_preview;
    x->group_mentions_only = p->group_mentions_only;
    server_flags(&x->server_private, &x->server_group, &x->server_preview);
    x->now_ms = now_ms();
}

static void post(const char *id, const char *title, const char *body, const char *thread, const char *kind) {
    const cc_app_prefs *p = &app_router()->prefs;
    int res = plat_notify_post(&(plat_notification){ .id = id, .title = title, .body = body, .thread = thread, .silent = !p->notify_sound });
    cc_log(CC_LOG_INFO, "notify", "post kind=%s result=%d auth=%s", kind, res, plat_notify_auth_name(plat_notify_auth()));
}

/* Dock 弹跳 / 任务栏闪烁（设置“Dock 图标弹跳”打开时；用户正在看本程序时平台层不做） */
static void attention(void) {
    if (app_router()->prefs.dock_bounce) plat_request_attention(false);
}

/* 去掉首尾 ASCII 空白后复制（NULL 为空串） */
static void trimmed(const char *s, char *out, size_t cap) {
    out[0] = 0;
    if (!s) return;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) n--;
    if (n >= cap) n = cap - 1;
    while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;   /* 截断时不留半个 UTF-8 字符 */
    memcpy(out, s, n);
    out[n] = 0;
}

static void on_message(const char *json) {
    jl_doc *d = jl_parse(json, strlen(json), NULL, 0);
    if (!d) return;
    const jl_val *r = jl_root(d);
    nr_message m;
    memset(&m, 0, sizeof m);
    m.id = jl_str(r, "id");
    if (!m.id) m.id = jl_str(r, "message_id");
    m.room_id = jl_str(r, "room_id");
    m.sender_id = jl_str(r, "sender_id");
    m.sender_name = jl_str(r, "sender_nickname");
    if (!m.sender_name || !*m.sender_name) m.sender_name = jl_str(r, "sender_username");
    m.message_type = jl_str(r, "message_type");
    m.content = jl_str(r, "content");
    const jl_val *em = jl_get(r, "encryption_metadata"), *ec = jl_get(r, "encrypted_content");
    m.encrypted = (em && em->type != JL_NULL) || (ec && ec->type == JL_STR && *ec->str);
    m.mentions_self = arr_has(jl_get(r, "mentions"), D.self) || arr_has(jl_get(r, "mentioned_user_ids"), D.self);

    /* 补通知基线期间：别人发来的实时消息记一笔（逐条通知已判断过，补通知时扣掉） */
    if (D.missed.active && m.room_id && !(m.sender_id && strcmp(m.sender_id, D.self) == 0)) nr_baseline_arrived(&D.missed, m.room_id);

    chat_copy cc;
    if (m.room_id) find_chat(m.room_id, &cc);
    else memset(&cc, 0, sizeof cc);
    nr_context x;
    base_ctx(&x);
    x.already_seen = nr_seen_has(&D.seen, m.id);
    x.viewing_room = m.room_id && viewing(m.room_id);
    x.now_ms = now_ms();
    int r0 = nr_decide(&m, &cc.c, &x);
    if (r0 != NR_SHOW) {
        cc_log(CC_LOG_INFO, "notify", "skip reason=%s type=%s", nr_reason_name(r0), m.message_type ? m.message_type : "-");
        jl_free(d);
        return;
    }
    nr_seen_add(&D.seen, m.id);
    const char *title = cc.name[0] ? cc.name : (m.sender_name && *m.sender_name ? m.sender_name : TR(notifFallbackTitle));
    char body[512];
    switch (nr_body_kind(&m, nr_show_preview(&x))) {
    case NR_BODY_ENCRYPTED: snprintf(body, sizeof body, "%s", TR(convEncryptedMessage)); break;
    case NR_BODY_IMAGE: snprintf(body, sizeof body, "%s", TR(notifImageBody)); break;
    case NR_BODY_FILE: snprintf(body, sizeof body, "%s", TR(notifFileBody)); break;
    case NR_BODY_AUDIO: snprintf(body, sizeof body, "%s", TR(notifVoiceBody)); break;
    case NR_BODY_VIDEO: snprintf(body, sizeof body, "%s", TR(convVideo)); break;
    case NR_BODY_STICKER: snprintf(body, sizeof body, "%s", TR(convSticker)); break;
    case NR_BODY_TEXT: {
        char loc[1024];
        bridge_localize_placeholders(m.content, loc, sizeof loc);
        if (nr_preview(loc, NR_PREVIEW_LIMIT, body, sizeof body) == 0) snprintf(body, sizeof body, "%s", TR(notifHiddenBody));
        break;
    }
    default: snprintf(body, sizeof body, "%s", TR(notifHiddenBody)); break;
    }
    post(m.id, title, body, m.room_id, "message");
    attention();
    jl_free(d);
}

/* 群邀请（WS group_invitation）：标题“收到群邀请”，正文带邀请人与群名（同 macOS / Flutter / iOS） */
static void on_invitation(const char *json) {
    jl_doc *d = jl_parse(json, strlen(json), NULL, 0);
    if (!d) return;
    const jl_val *r = jl_root(d);
    const char *inv = jl_str(r, "invitation_id");
    nr_context x;
    base_ctx(&x);
    x.already_seen = inv && nr_seen_has(&D.seen, inv);
    int r0 = nr_invitation_decide(inv, &x);
    if (r0 != NR_SHOW) {
        cc_log(CC_LOG_INFO, "notify", "skip group-invitation reason=%s", nr_reason_name(r0));
        jl_free(d);
        return;
    }
    nr_seen_add(&D.seen, inv);
    char room[256], inviter[256], body[768], id[96];
    trimmed(jl_str(r, "room_name"), room, sizeof room);
    trimmed(jl_str(r, "inviter_name"), inviter, sizeof inviter);
    if (inviter[0]) TRF(body, groupInvitationNotifyBody, UI_ARG_STR("inviter", inviter), UI_ARG_STR("group", room));
    else TRF(body, groupInvitationNotifyBodyAnonymous, UI_ARG_STR("group", room));
    snprintf(id, sizeof id, "invitation-%.80s", inv);
    post(id, TR(groupInvitationNotifyTitle), body, DSH_THREAD_INVITATIONS, "group-invitation");   /* 点击打开“群邀请”页签 */
    attention();
    jl_free(d);
}

/* 重连：记下各会话此刻的本地未读作基线 */
static void missed_begin(void) {
    nr_baseline_begin(&D.missed);
    const cc_chat_list_view *v = cc_chat_list_acquire(D.core);
    if (v) {
        for (size_t i = 0; i < v->count; i++) {
            const cc_chat *c = &v->rows[i].chat;
            if (c->room_id) nr_baseline_put(&D.missed, c->room_id, c->unread_count);
        }
    }
    cc_chat_list_release(v);
    cc_log(CC_LOG_INFO, "notify", "missed baseline rooms=%d active=%d", D.missed.n, D.missed.active);
}

typedef struct {
    char room[64];
    char title[256];
    int count;
} missed_item;

/* 重连后第一次成功的会话列表同步：算出断线期间漏掉的消息并补通知（超过 NR_MISSED_MERGE 个会话合并成一条） */
static void missed_finish(void) {
    if (!D.missed.active) return;
    nr_context x;
    base_ctx(&x);
    missed_item items[NR_MISSED_MERGE];
    int eligible = 0, rooms = 0, skipped = 0;
    const cc_chat_list_view *v = cc_chat_list_acquire(D.core);
    for (size_t i = 0; v && i < v->count; i++) {
        const cc_chat *c = &v->rows[i].chat;
        if (!c->room_id) continue;
        int n = nr_baseline_missed(&D.missed, c->room_id, c->unread_count);
        if (n <= 0) continue;
        rooms++;
        nr_chat nc = { .found = true, .is_group = c->room_type == CC_ROOM_GROUP, .mode = c->notification_settings,
                       .is_muted = c->is_muted, .muted_until_ms = c->muted_until_ms, .display_name = c->display_name };
        const cc_message_preview *lm = c->last_message;
        x.viewing_room = viewing(c->room_id);
        int r0 = nr_missed_decide(&nc, lm ? lm->sender_id : NULL, lm ? lm->content : NULL, false, &x);
        if (r0 != NR_SHOW) {
            skipped++;
            cc_log(CC_LOG_INFO, "notify", "skip missed reason=%s count=%d", nr_reason_name(r0), n);
            continue;
        }
        if (eligible < NR_MISSED_MERGE) {
            missed_item *it = &items[eligible];
            snprintf(it->room, sizeof it->room, "%s", c->room_id);
            trimmed(c->display_name, it->title, sizeof it->title);
            it->count = n;
        }
        eligible++;
    }
    cc_chat_list_release(v);
    D.missed.active = false;
    cc_log(CC_LOG_INFO, "notify", "missed rooms=%d eligible=%d skipped=%d", rooms, eligible, skipped);
    if (eligible == 0) return;
    char id[128], body[256];
    long long t = (long long)now_ms();
    if (eligible > NR_MISSED_MERGE) {
        snprintf(id, sizeof id, "missed-%lld", t);
        TRF(body, notifMissedRoomsBody, UI_ARG_INT("count", eligible));
        post(id, TR(notifFallbackTitle), body, NULL, "missed-merged");   /* 合并的：点击只回到窗口 */
    } else {
        for (int i = 0; i < eligible; i++) {
            snprintf(id, sizeof id, "missed-%s-%lld", items[i].room, t);
            TRF(body, notifMissedMessagesBody, UI_ARG_INT("count", items[i].count));
            post(id, items[i].title[0] ? items[i].title : TR(notifFallbackTitle), body, items[i].room, "missed");
        }
    }
    attention();
}

void dsh_on_event(const cc_event *ev) {
    if (!D.inited || !D.core || !ev || !D.logged_in) return;
    if (ev->kind == CC_EV_WS_EVENT && ev->req == CC_WS_SESSION && ev->payload_json) {
        if (ev->code == CC_WSE_MESSAGE) on_message(ev->payload_json);
        else if (ev->code == CC_WSE_GROUP_INVITATION) on_invitation(ev->payload_json);
    } else if (ev->kind == CC_EV_WS_RESYNC && ev->req == CC_WS_SESSION && ev->code == 1) {
        missed_begin();
    } else if (ev->kind == CC_EV_CHATS_SYNCED && ev->code == 0) {
        missed_finish();
    }
}

/* ---------------- 每帧 ---------------- */

static void update_unread(void) {
    uint64_t g = cc_chat_list_generation(D.core);
    if (g == D.list_gen) return;
    D.list_gen = g;
    const cc_chat_list_view *v = cc_chat_list_acquire(D.core);
    D.unread_total = v ? v->unread_total : 0;
    D.unread_unmuted = v ? v->unread_unmuted : 0;
    cc_chat_list_release(v);
}

static void update_tray(int unread) {
    bool dark = app_effective_dark();
    int lang = (int)ui_i18n_lang();
    if (D.tray_tried && unread == D.tray_unread && dark == D.tray_dark && lang == D.tray_lang) return;   /* 没变不重设 */
    D.tray_tried = true;
    D.tray_unread = unread;
    D.tray_dark = dark;
    D.tray_lang = lang;
    char tip[256], label[8];
    if (unread > 0) {
        plat_badge_text(unread, label, sizeof label);
        TRF(tip, trayUnreadTooltip, UI_ARG_STR("count", label));
    } else snprintf(tip, sizeof tip, "%s", plat_app_display_name());
    plat_tray_item items[3] = {
        { TRAY_SHOW, TR(trayShow), false, false },
        { 0, NULL, true, false },
        { TRAY_QUIT, TR(trayQuit), false, false },
    };
    plat_tray_desc d = { tip, unread > 0, dark, { 0 }, items, 3 };
    int r = plat_tray_set(&d);
    /* FAILED（例如资源管理器还没起来）时平台层会在 TaskbarCreated 时自己重试；UNAVAILABLE（macOS / Linux）不再调 */
    D.tray_ok = r == PLAT_TRAY_OK || r == PLAT_TRAY_FAILED;
}

/* 应用菜单（macOS 屏幕顶部菜单栏）：按当前语言设置，语言变了重设；其他平台 plat_app_menu_set 返回 false */
static void update_app_menu(void) {
    int lang = (int)ui_i18n_lang();
    if (lang == D.menu_lang) return;
    D.menu_lang = lang;
    const char *app = plat_app_display_name();
    char about[256], hide[256], quit[256];
    TRF(about, v4MacMenuAbout, UI_ARG_STR("app", app));
    TRF(hide, v4MacMenuHide, UI_ARG_STR("app", app));
    TRF(quit, v4SysUpdateQuit, UI_ARG_STR("app", app));
    plat_app_menu_text t = {
        .about = about, .settings = TR(v4MacMenuSettings), .hide = hide, .hide_others = TR(v4MacMenuHideOthers),
        .show_all = TR(v4MacMenuShowAll), .quit = quit, .edit = TR(v4MacMenuEdit), .undo = TR(v4MacMenuUndo),
        .redo = TR(v4MacMenuRedo), .cut = TR(v4MacMenuCut), .copy = TR(v4MacMenuCopy), .paste = TR(v4MacMenuPaste),
        .select_all = TR(v4MacMenuSelectAll), .window = TR(v4MacMenuWindow), .minimize = TR(v4MacMenuMinimize),
        .zoom = TR(v4MacMenuZoom), .close = TR(v4MacMenuClose),
    };
    plat_app_menu_set(&t);
}

void dsh_frame(void) {
    if (!D.inited) return;
    router *rt = app_router();
    bool in = D.core && rt->logged_in && router_in_main(rt);
    if (in != D.logged_in) {
        D.logged_in = in;
        nr_seen_reset(&D.seen);
        nr_baseline_free(&D.missed);   /* 换号 / 退出：不拿上一个账号的基线补通知 */
        D.self[0] = 0;
        if (in) {
            cc_session_info si;
            cc_session_get(D.core, &si);
            snprintf(D.self, sizeof D.self, "%s", si.user_id);
            if (rt->prefs.notify) plat_notify_request_auth();   /* 只在“未决定”时弹一次系统授权（Windows 登记 AUMID） */
        } else {
            plat_notify_remove_all();   /* 退出 / 换号：不留上一个账号的通知 */
            D.unread_total = 0;
            D.unread_unmuted = 0;
        }
        D.list_gen = 0;
    }
    int unread = 0;
    if (in) {
        update_unread();
        unread = nr_badge_count(rt->prefs.badge_count, rt->prefs.badge_include_muted, D.unread_total, D.unread_unmuted);
    }
    if (unread != D.badge) {
        D.badge = unread;
        plat_badge_set_count(unread);
    }
    update_app_menu();
    /* 托盘：Windows 通知区域 / macOS 菜单栏图标；Linux 平台层返回 UNAVAILABLE，第一次之后不再调 */
    int tray_unread = in ? nr_badge_count(true, false, D.unread_total, D.unread_unmuted) : 0;
#if defined(__APPLE__)
    bool tray_on = rt->prefs.menu_bar_icon;   /* macOS 菜单栏图标可在通知设置里关掉 */
#else
    bool tray_on = true;
#endif
    if (!tray_on) {
        if (D.tray_tried) {
            plat_tray_remove();
            D.tray_tried = D.tray_ok = false;   /* 再打开时重新添加 */
        }
    } else if (!D.tray_tried || D.tray_ok) {
        update_tray(tray_unread);
    }
    bool want = dsh_resident_available() && rt->prefs.resident && D.core != NULL;
    if (want != D.resident) {
        D.resident = want;
        plat_set_close_keeps_running(want);
    }
}

cc_req dsh_diag_log_respond(const char *request_id, bool accept, int days) {
    if (!D.core) return 0;
    return cc_diag_log_respond(D.core, request_id, accept, days);
}
