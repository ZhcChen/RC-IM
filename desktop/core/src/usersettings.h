/* 服务端保存的用户设置（022 T050 核心部分）：隐私、通知、已读回执、链接预览、自动翻译等开关（/users/me/settings），
 * 通知一键重置，隐私例外名单，隐私政策文档。核心内部模块；公开接口见 chatly_core.h “用户设置”。纯本机的界面设置
 * （外观、字号、发送键、代理、语言等）不在这里（prefs.h）。
 *
 * 服务端（读 api/src 核对：handlers/user_settings.rs、services/user_settings.rs、handlers/privacy_exceptions.rs、
 * services/privacy_exceptions.rs、routes.rs；客户端对照 ios-app RedCodeNetworking/UserSettingsAPI.swift）：
 *   - GET /users/me/settings → 扁平对象（无信封）：last_seen_visibility / phone_visibility / friend_request_policy /
 *     group_invite_policy（0/1/2），discoverable_by_phone、read_receipts_enabled、notify_private、notify_group、
 *     notify_show_preview、link_preview_enabled、translate_receive_auto、translate_keep_original（bool），
 *     translate_target_lang（"zh"|"en"|"es"|null），translate_skip_langs（语言码数组，≤20），updated_at。
 *     语言码服务端兼容地区写法（zh-CN → zh），核心先规范成 zh / en / es 并去重。
 *     老服务端 404 / 405：不支持（界面隐藏这些开关）。
 *   - PATCH /users/me/settings：只带要改的键（未知键 400，枚举只收 0/1/2），回完整设置。
 *   - POST /users/me/settings/notifications/reset：notify_* 回 true、全部会话免打扰回 0；回完整设置 + rooms_reset。
 *   - WS user_settings_update：扁平设置 + room_notifications_reset（会话列表那边已按它重同步）。
 *   - GET /users/me/privacy-exceptions[?rule=1|2|3] → {"rules":[{"rule","always_allow":[uid],"never_allow":[uid]}]}；
 *     PUT /users/me/privacy-exceptions/{rule} {"always_allow","never_allow"}：两张表整体替换（缺的键按空表；各去重后
 *     ≤200、两表不相交、不含本人，否则 400），回单条规则；没有 WS 事件。rule：1 手机号可见、2 按手机号找到我、3 拉我进群。
 *   - GET /settings/privacy-policy?lang= → {"key","title","content","updated_at","updated_by"}。
 *
 * 规则（同 iOS）：
 *   - 乐观更新：cc_user_settings_patch 在调用线程上先改内存并推事件，请求失败时逐字段回滚（只回滚仍是本次写入的字段；
 *     之后又被改过的字段归后来的那次）。成功时以服务端回的完整设置为准。
 *   - 合并：服务端设置（GET、PATCH / 重置的响应、WS）按 updated_at 合并：比当前旧的整份忽略；有修改在途的字段只更新
 *     回滚基准，不动界面上的值。
 *   - 缓存：账号目录 usersettings.dat 存最近确认的一份（{"v":1,"updated_at","settings"}），登录后先载入（source cache）；
 *     退出、会话结束、换账号丢内存；手动退出的缓存清理一并删除。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../include/chatly_core.h"
#include "api.h"

typedef struct cc_us cc_us;
struct cc_db;

enum {
    CC_US_CMD_LOAD = 310,         /* 公开或内部（req 0） */
    CC_US_CMD_PATCH = 311,        /* 公开：a = 规范化后的修改，code = 乐观更新的序号 */
    CC_US_CMD_NOTIFY_RESET = 312, /* 公开 */
    CC_US_CMD_WS = 313,           /* 内部：a = user_settings_update 原文 */
    CC_US_CMD_PX_LOAD = 314,      /* 公开：code = 规则（0 全部） */
    CC_US_CMD_PX_SET = 315,       /* 公开：a = 请求体，code = 规则 */
    CC_US_CMD_DOC = 316,          /* 公开：a = 语言 */
    CC_US_CMD_RELOAD = 317,       /* 内部：实时连接重连后，加载过的重拉 */
    CC_US_CMD_LAST = 319,
};

#define US_SKIP_LANGS_MAX 20
#define US_PX_MAX 200

typedef struct {
    void *ctx;
    int (*call)(void *ctx, const cc_api_req *q, cc_api_result *r);
    uint64_t (*session)(void *ctx, char *uid, size_t cap);
    void (*emit)(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload);
    void (*emit_fail)(void *ctx, cc_req req, const cc_api_result *r, const char *extra);
    void (*fail_local)(void *ctx, cc_req req, int fail, int code, const char *msg);
    bool (*enqueue)(void *ctx, int kind, const char *a, int code, uint64_t sess);
    struct cc_db *(*db)(void *ctx);
    /* 会话免打扰被服务端整体重置：会话列表重同步（可为 NULL） */
    void (*resync)(void *ctx, uint64_t sess);
} cc_us_host;

cc_us *cc_us_new(const cc_us_host *h);
void cc_us_free(cc_us *s);

/* ---- 后台线程 ---- */
void cc_us_run(cc_us *s, int kind, cc_req req, const char *a, int code, uint64_t sess, cc_net_cancel *cancel);
void cc_us_on_login(cc_us *s, uint64_t sess);
void cc_us_reset(cc_us *s);

/* ---- 任意线程 ---- */
bool cc_us_loaded(cc_us *s);
/* {"source":"none"|"cache"|"server","supported":true|false|null,"updated_at":…|null,"pending":["键"…],"settings":{…}} */
int cc_us_get(cc_us *s, char *buf, size_t cap);
/* 乐观更新：patch 为 cc_us_patch_norm 的结果。设置没加载过（不知道回滚到什么）、会话不符返回 0；否则返回序号（> 0）
 * 并推 CC_EV_USER_SETTINGS。命令排队失败时调用方用 cc_us_patch_abort 回滚。 */
int cc_us_patch_begin(cc_us *s, const char *patch, uint64_t sess);
void cc_us_patch_abort(cc_us *s, int seq);

/* ---- 纯函数 ---- */
/* 语言码 → "zh" / "en" / "es"（同服务端 Lang::parse 白名单，去首尾空白、不分大小写）；不认识返回 NULL */
const char *cc_us_lang_norm(const char *s);
/* 以下 why 可为 NULL；返回 NULL 时写 CC_US_CHECK_*（chatly_core.h）原因，成功写 CC_US_CHECK_OK。 */
/* 界面给的修改 → 规范化 JSON（malloc）：非空对象、只含已知键、类型与取值合法（见文件头）。不合法返回 NULL。 */
char *cc_us_patch_norm(const char *json, int *why);
/* 隐私例外名单：JSON 字符串数组（用户 UUID，去重后 ≤200，不含 self）→ 规范化（malloc，小写）。NULL 或 "" 为空表。
 * 不合法返回 NULL。 */
char *cc_us_px_list_norm(const char *json, const char *self, int *why);
/* PUT 请求体 {"always_allow":[…],"never_allow":[…]}（两张表都发：服务端缺的键按空表）；任一表不合法或两表相交返回 NULL */
char *cc_us_px_body(const char *always, const char *never, const char *self, int *why);
