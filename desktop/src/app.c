/* Chatly v4 桌面端（CUI 实现）组合根。
 *
 * 视觉以 redcode-im ui-v4/desktop（设计稿 HTML）为准，尺寸、颜色、字号逐项取自设计稿的计算样式：
 *   分组栏 76 · 会话列 340 · 聊天区自适应 · 右侧面板 340；Telegram 浅色 / 深色两套主题，9 种主色。
 * 实现方式：外层布局、滚动和输入框用 CUI 组件；会话行、气泡、头部等像素级部分用 cui_canvas 自绘，
 * 其尺寸在构建阶段算好（不依赖上一帧布局），所以截图结果稳定。
 * 数据：只读 bridge 的视图模型（核心快照转换而来），改动经 bridge 发命令（022 T087）；
 * 登录阶段与页面切换由 router（022 T020/T021）决定，偏好（主题、主色、语言）改了就重新套用。 */
#include "app.h"
#include "fake/jsonl.h"
#include "i18n/i18n.h"
#include "pages/pages.h"
#include "pages/message.h"
#include "theme/palette.h"
#include "theme/typography.h"
#include "theme/v4_tokens.h"
#include "ui/assets.h"
#include "ui/editor_view.h"
#include "ui/emoji_anim.h"
#include "ui/geom.h"
#include "ui/imgcache.h"
#include "ui/overlay.h"
#include "ui/text.h"
#include "chatly_core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static router g_router;
static bool g_was_main;
static bool g_sys_dark;
static char g_sys_langs[8][32];
static int g_nsys;
static char g_version[32] = "0.0.0";

/* 上次套用的偏好（变了才重新套用：演示场景里 app_set_dark 直接改的深浅色不会被每帧覆盖） */
static struct {
    bool valid;
    int theme;
    bool sys_dark;
    char accent[16];
    char lang[16];
    int nsys;
} g_applied;

router *app_router(void) { return &g_router; }
bool app_quit_requested(void) { return g_router.quit; }
bool app_effective_dark(void) { return P.dark; }
void app_set_version(const char *v) { snprintf(g_version, sizeof g_version, "%s", v && *v ? v : "0.0.0"); }

void app_set_system_languages(const char *const *tags, int n) {
    g_nsys = 0;
    for (int i = 0; i < n && g_nsys < 8; i++)
        if (tags[i]) snprintf(g_sys_langs[g_nsys++], 32, "%s", tags[i]);
}

static int edition(void) { return g_router.be.edition ? g_router.be.edition(g_router.be.core) : CC_EDITION_NORMAL; }

bool app_lang_switchable(void) {
    cc_edition_policy pol;
    cc_edition_policy_for(edition(), &pol);
    return pol.language_switch;
}

static ui_lang resolve_lang(void) {
    const char *tags[8];
    for (int i = 0; i < g_nsys; i++) tags[i] = g_sys_langs[i];
    return router_resolve_lang(edition(), g_router.prefs.language, tags, g_nsys);
}

static void apply_prefs(cui_ctx *ui, bool force) {
    const cc_app_prefs *p = &g_router.prefs;
    bool theme_changed = !g_applied.valid || g_applied.theme != p->theme || strcmp(g_applied.accent, p->accent) != 0 ||
                         (p->theme == CC_THEME_SYSTEM && g_applied.sys_dark != g_sys_dark);
    bool lang_changed = !g_applied.valid || strcmp(g_applied.lang, p->language) != 0 || (!p->language[0] && g_applied.nsys != g_nsys);
    if (force || theme_changed) {
        int acc = v4_accent_find(p->accent);
        palette_set_accent(acc < 0 ? V4_ACCENT_TELEGRAM : acc);
        bool dark = p->theme == CC_THEME_DARK || (p->theme == CC_THEME_SYSTEM && g_sys_dark);
        pages_set_dark(ui, dark);
    }
    if (force || lang_changed) {
        ui_lang before = ui_i18n_lang();
        ui_i18n_set_lang(resolve_lang());
        if (ui_i18n_lang() != before) bridge_relabel(g_ui.b);   /* 视图模型里的文案按新语言重建（复核 L5） */
    }
    g_applied.valid = true;
    g_applied.theme = p->theme;
    g_applied.sys_dark = g_sys_dark;
    g_applied.nsys = g_nsys;
    snprintf(g_applied.accent, sizeof g_applied.accent, "%s", p->accent);
    snprintf(g_applied.lang, sizeof g_applied.lang, "%s", p->language);
}

void app_set_system_dark(cui_ctx *ui, bool dark) {
    g_sys_dark = dark;
    if (ui) apply_prefs(ui, false);
}

/* 核心事件由路由统一取走；取完后逐条转给 bridge（列表操作失败提示、翻页失败，022 T022 / T023）。
 * 路由复制的是这里包了一层的函数表，事件数组的生命周期不变（下一次取之前有效）。 */
static app_backend g_be;
static size_t (*g_real_poll)(void *core, const cc_event **out);
static void (*g_event_hook)(const cc_event *ev);
static cc_req (*g_diag_respond)(const char *request_id, bool accept, int days);
void app_set_event_hook(void (*fn)(const cc_event *ev)) { g_event_hook = fn; }
void app_set_diag_log_responder(cc_req (*fn)(const char *request_id, bool accept, int days)) { g_diag_respond = fn; }

enum { TAG_DIAG_LOG_REQ = 760, DIAG_PROMPT_MAX = 16 };
typedef struct {
    char id[129];
    int days;
    char reason[301];
} diag_prompt_item;
static diag_prompt_item g_diag_q[DIAG_PROMPT_MAX];
static int g_diag_n;
static struct {
    bool valid;
    char id[129];
    int days;
} g_diag_active;

static void diag_prompt_enqueue(const char *payload) {
    if (!payload || !payload[0] || g_diag_n >= DIAG_PROMPT_MAX) return;
    jl_doc *d = jl_parse(payload, strlen(payload), NULL, 0);
    const jl_val *root = d ? jl_root(d) : NULL;
    const char *id = root ? jl_str(root, "id") : NULL;
    if (id && id[0] && strlen(id) < sizeof g_diag_q[0].id) {
        bool dup = g_diag_active.valid && strcmp(g_diag_active.id, id) == 0;
        for (int i = 0; !dup && i < g_diag_n; i++) dup = strcmp(g_diag_q[i].id, id) == 0;
        if (!dup) {
            diag_prompt_item *it = &g_diag_q[g_diag_n++];
            snprintf(it->id, sizeof it->id, "%s", id);
            int days = (int)jl_num(root, "days", 3);
            it->days = days < 1 ? 3 : days > 7 ? 7 : days;
            const char *reason = jl_str(root, "reason");
            snprintf(it->reason, sizeof it->reason, "%s", reason ? reason : "");
        }
    }
    if (d) jl_free(d);
}

static size_t poll_and_forward(void *core, const cc_event **out) {
    size_t n = g_real_poll ? g_real_poll(core, out) : 0;
    for (size_t i = 0; i < n; i++) {
        if ((*out)[i].kind == CC_EV_DIAG_LOG_PROMPT) diag_prompt_enqueue((*out)[i].payload_json);
        bridge_on_event(g_ui.b, &(*out)[i]);
        if (g_event_hook) g_event_hook(&(*out)[i]);   /* 系统集成（新消息通知，022 T051b） */
    }
    return n;
}

void app_init(cui_ctx *ui, const char *assets_dir, bridge *b, const app_backend *be) {
    memset(&g_ui, 0, sizeof g_ui);
    if (be) {
        g_be = *be;
        g_real_poll = be->poll_events;
        if (g_real_poll) g_be.poll_events = poll_and_forward;
        be = &g_be;
    }
    g_ui.b = b;
    g_ui.unread_from = -1;
    g_ui.rt = &g_router;
    g_ui.app_version = g_version;
    overlay_reset();
    page_chat_reset();
    page_friends_reset();
    page_settings_reset();
    page_groups_reset();
    page_folders_reset();
    page_qrcode_reset();
    gsearch_close();   /* 全局搜索面板也是页面级静态状态：新上下文从关闭开始 */
    page_chat_prune_temp();   /* 附件临时目录里超过 24 小时的（022 T032 复核 M2） */
    msg_thumbs_forget();   /* 本机缩略图缓存的纹理属于旧上下文（022 T032） */
    ed_view_install_hook(ui);   /* 编辑器的输入采集（T091） */
    router_init(&g_router, be);
    g_was_main = router_in_main(&g_router);
    palette_set_accent(V4_ACCENT_TELEGRAM);
    palette_set(false);
    typography_load(ui);
    cui_emoji_font_load_system(ui);
    palette_apply_cui(ui);
    assets_init(ui, assets_dir);
    memset(&g_applied, 0, sizeof g_applied);
    if (be) apply_prefs(ui, true);
    else {
        /* 演示模式：保持浅色天空蓝与当前界面语言，只在菜单改了偏好后才套用 */
        g_applied.valid = true;
        g_applied.theme = g_router.prefs.theme;
        g_applied.sys_dark = g_sys_dark;
        g_applied.nsys = g_nsys;
        snprintf(g_applied.accent, sizeof g_applied.accent, "%s", g_router.prefs.accent);
        snprintf(g_applied.lang, sizeof g_applied.lang, "%s", g_router.prefs.language);
    }
    bridge_sync(b, 0);
}

void app_open_chat(const char *room_id) { page_open_chat(room_id); }
void app_set_info_open(bool open) { g_ui.info_open = open; }
void app_set_dark(cui_ctx *ui, bool dark) { pages_set_dark(ui, dark); }

/* 离开主界面（退出、会话结束、强制升级）：放下当前会话与界面状态，下一个账号从干净的主界面开始 */
static void leave_main(void) {
    bridge_close_room(g_ui.b);
    bridge_account_reset(g_ui.b);   /* 收藏列表、在线状态轮询、群资料加载状态不带到下一个账号（T031 独立复核 L3 / M2） */
    /* 防抖中的草稿：退出登录 / 会话结束时不再写（核心已清空该账号草稿，代次也变了）；账号还在（强制升级盖住主界面）时照常落下
     * （复核 L5） */
    if (g_router.logged_in && !g_router.signing_out && !g_router.ended) bridge_draft_flush(g_ui.b);
    else bridge_draft_drop(g_ui.b);
    page_chat_reset();
    page_friends_reset();
    page_settings_reset();
    page_groups_reset();
    page_folders_reset();
    page_qrcode_reset();
    gsearch_close();       /* 全局搜索弹窗（含查询词）属于原账号 */
    msg_thumbs_forget();   /* 本机缩略图缓存按文件路径，换账号后不沿用 */
    overlay_close();
    g_ui.info_open = false;
    g_ui.folder = 0;
    g_ui.folder_id[0] = 0;
    g_ui.anchor_wait = false;
    g_ui.anchor_shown = false;
    g_ui.anchor_user_scrolled = false;
    g_ui.need_initial_jump = false;
    g_ui.await_latest = false;
    g_ui.search[0] = 0;
    g_ui.unread_from = -1;
    g_ui.unread_id[0] = 0;
    g_ui.pending_unread = 0;
    g_ui.land_id[0] = g_ui.mention_after[0] = g_ui.hl_id[0] = 0;   /* 024 */
    g_ui.jump_hl = false;
    g_ui.scroll_req = 0;
    g_ui.scroll_unread = false;
    g_ui.unseen = 0;
    g_ui.visible_id[0] = 0;
    g_ui.at_latest = false;
    g_diag_n = 0;
    g_diag_active.valid = false;
}

void app_frame(cui_ctx *ui) {
    g_ui.now = cui_time(ui);
    router_frame(&g_router, g_ui.now);
    apply_prefs(ui, false);
    msg_set_font_scale(g_router.prefs.font_scale);   /* 设置 → 外观 → 字号（022 T050） */
    {   /* 设置 → 聊天设置 → 大表情动画（022 T096）：偏好变化（含首帧）时同步给动画模块；环境变量 CHATLY_EMOJI_ANIM=0 仍强制关闭 */
        static int last = -1;
        static int env_off = -1;
        if (env_off < 0) { const char *e = getenv("CHATLY_EMOJI_ANIM"); env_off = e && e[0] == '0' && !e[1]; }
        int want = g_router.prefs.emoji_anim && !env_off;
        if (want != last) { emoji_anim_set_enabled(want != 0); last = want; }
    }
    if (g_router.prefs_save_failed) {   /* 偏好写回失败（已撤回）：提示一次（复核 L8） */
        g_router.prefs_save_failed = false;
        overlay_toast(TR(v4SetSaveFailed), 0);
    }
    bridge_set_blocked(g_ui.b, g_router.signing_out);   /* 正在退出：不再发送（复核 M4） */
    bool in_main = router_in_main(&g_router);
    if (g_was_main && !in_main) leave_main();
    g_was_main = in_main;
    imgcache_set_account(in_main ? bridge_self_id(g_ui.b) : NULL); /* 换账号 / 退出：丢掉上一个账号的纹理与请求（T092） */
    imgcache_begin(ui, g_ui.now);   /* 图片管线（T092）：取解码结果、上传纹理；没有 imgcache_init 时什么都不做 */
    msg_thumbs_frame();             /* 本机缩略图缓存的帧号：本帧用到的不淘汰（022 T032） */
    emoji_anim_begin(ui, g_ui.now, cui_window_focused(ui));   /* 大表情动画：时钟、闲置释放、按帧唤醒（022 T096） */
    if (in_main) {
        bridge_sync(g_ui.b, g_ui.now);
        if (bridge_timeline_tail_changed(g_ui.b) && !g_ui.anchor_wait) {
            /* 来了新消息：在最新处或是自己发的才贴底；正在往上看历史时不打断，计入“回到最新”的数字（022 T023）。
             * 等服务端页定首条未读期间不动（合并进来的就是那些未读，复核 H1） */
            if (g_ui.at_latest || bridge_timeline_tail_mine(g_ui.b)) g_ui.scroll_req = 3;
            else g_ui.unseen += bridge_timeline_appended(g_ui.b);
        }
        if (g_ui.anchor_wait && bridge_timeline_became_ready(g_ui.b)) page_timeline_arrived();   /* 服务端页到了：定首条未读 */
        else if (bridge_timeline_arrived(g_ui.b)) {
            if (!g_ui.anchor_wait) g_ui.need_initial_jump = true;
            g_ui.scroll_req = 3;   /* 打开时还没加载的时间线（或缓存）到了：先贴底 */
        }
        g_ui.unseen += bridge_take_incoming(g_ui.b);   /* 定位窗口外的新消息（复核 M4） */
        if (g_ui.await_latest && !bridge_timeline(g_ui.b)->has_more_after) {
            /* 点了“回到最新”、最新窗口到了：这时再滚到底（固定几帧会在窗口到达前用完；复核 M4） */
            g_ui.await_latest = false;
            g_ui.scroll_req = 3;
            g_ui.unseen = 0;
        }
        if (bridge_take_notice(g_ui.b) == BRIDGE_NOTICE_OP_FAILED) overlay_toast(TR(convSettingsFailed), 0);
    }
    pages_schedule_wakeup(ui);
    bool blocked = overlay_is_open();   /* 浮层打开时 Esc 等全局键归浮层（T090） */
    if (!blocked && cui_key_pressed(ui, CUI_KEY_F1)) ui_toast(cc_version());   /* 关于：核心与依赖版本（022 T010） */
    /* 设置：Cmd-,（macOS 习惯，菜单“设置…”同；Windows 为 Ctrl-,）。CUI 视图先收 Cmd 组合键，菜单快捷键到不了，这里处理 */
    if (!blocked && in_main && cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_COMMA)) page_settings_open(SET_HOME);
    if (in_main) {
        /* 一次 Esc 只做一件事（复核 L12）：先退出多选；否则交给会话页（关 @ 提示、取消编辑）；都没用上再关资料面板 */
        g_ui.esc_used = false;
        bool esc = !blocked && cui_key_pressed(ui, CUI_KEY_ESCAPE);
        if (esc && bridge_sel_active(g_ui.b)) {
            bridge_sel_end(g_ui.b);   /* 022 T030 */
            g_ui.esc_used = true;
        }
        page_shell(ui);
        if (esc && !g_ui.esc_used && g_ui.info_open) {
            g_ui.info_open = false;
            g_ui.esc_used = true;
        }
        /* 已读上报条件（T083 / 015）：窗口激活、会话区可见（没被浮层盖住）、视口含最新一条、视口内最新一条消息 */
        /* 等服务端页定首条未读期间不上报（视口里还是旧缓存；复核 H1） */
        bridge_read_update(g_ui.b, cui_window_focused(ui), !overlay_is_open() && g_ui.lay.chat > 0 && !g_ui.anchor_wait, g_ui.at_latest,
                           g_ui.visible_id[0] ? g_ui.visible_id : NULL);
    } else if (g_router.upgrade) {
        page_upgrade(ui);
    } else {
        page_auth(ui);
    }
    rail_take_results(ui);
    chat_list_take_results();
    chat_take_results();
    if (in_main) page_chat_modals(ui);   /* 回应选择 / 置顶列表 / 已读详情 / 收藏（022 T031） */
    if (in_main) page_friends(ui);       /* 联系人 / 好友申请 / 黑名单 / 二维码 / 举报（022 T040） */
    if (in_main) page_settings(ui);      /* 设置（022 T050 本机部分、T053） */
    if (in_main) page_groups(ui);        /* 群聊目录 / 建群 / 群管理（022 T041） */
    if (in_main) page_folders(ui);       /* 自定义分组管理 */
    if (in_main) page_qrcode(ui);            /* 群二维码 */
    if (in_main) {
        ov_result dres;
        while (overlay_take_tag(TAG_DIAG_LOG_REQ, &dres)) {
            if (g_diag_active.valid) {
                if (g_diag_respond) g_diag_respond(g_diag_active.id, dres.id == OV_DLG_OK, g_diag_active.days);
                g_diag_active.valid = false;
            }
        }
        if (!overlay_is_open() && !g_diag_active.valid && g_diag_n > 0) {
            diag_prompt_item it = g_diag_q[0];
            if (--g_diag_n > 0) memmove(&g_diag_q[0], &g_diag_q[1], (size_t)g_diag_n * sizeof g_diag_q[0]);
            g_diag_active.valid = true;
            snprintf(g_diag_active.id, sizeof g_diag_active.id, "%s", it.id);
            g_diag_active.days = it.days;
            char b1[512], b2[512], body[1088];
            TRF(b1, diagReqBody, UI_ARG_INT("days", it.days));
            if (it.reason[0]) {
                TRF(b2, diagReqReason, UI_ARG_STR("reason", it.reason));
                snprintf(body, sizeof body, "%s\n%s", b1, b2);
            } else {
                snprintf(body, sizeof body, "%s", b1);
            }
            overlay_dialog(TAG_DIAG_LOG_REQ, &(ov_dialog){
                .title = TR(diagReqTitle),
                .body = body,
                .ok = TR(diagReqConfirm),
                .cancel = TR(diagReqDecline),
                .icon = "dpInfo",
            });
        }
    }
    page_netdiag(ui);
    page_signing_out(ui);
    overlay_frame(ui);   /* 浮层宿主：在页面之上（什么都没打开时不构建节点） */
    imgcache_end();      /* 按预算淘汰本帧没用到的纹理 */
}

void app_debug_measure(cui_ctx *ui) {
    static const char *T[3] = { "Ya quedó mi registro de hoy también", "Gracias por la información", "Claro. Sigue tu pedido en" };
    for (int i = 0; i < 3; i++)
        printf("reg15 %.1f  semi15 %.1f  reg13 %.1f  | %s\n", text_w(ui, F_REG, 15, T[i], -1), text_w(ui, F_SEMI, 15, T[i], -1),
               text_w(ui, F_REG, 13, T[i], -1), T[i]);
}
