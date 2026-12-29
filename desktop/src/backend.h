/* 应用后端接口（022 T020 / T021）：登录、注册、扫码、会话、记住账号与密码、偏好、更新、诊断与事件队列。
 *
 * 与 bridge.h（只读快照 + 会话内命令）分开：bridge 管“聊什么”，这里管“谁在登录、App 处于哪个阶段”。
 * 数据来源可替换：真实核心（backend_core.c，逐个转调 chatly_core.h）或假服务（fake/fake_backend.c，
 * 内存里模拟登录 / 注册 / 扫码 / 会话结束 / 强制升级，供 ui_tests 与 cui_shot 使用）。
 * 签名与 chatly_core.h 对应函数一致，只把 cc_core * 换成 void *。只在界面线程调用。 */
#pragma once
#include "chatly_core.h"

typedef struct {
    void *core;
    /* ---- 事件与时钟 ---- */
    size_t (*poll_events)(void *core, const cc_event **out);
    /* 推进模拟时钟（假服务的延迟回复）；返回距下一个定时点的秒数，没有为负数。可为 NULL */
    double (*tick)(void *core, double now);
    /* ---- 会话 ---- */
    void (*session)(void *core, cc_session_info *out);
    cc_req (*login)(void *core, const char *account, const char *password);
    cc_req (*register_account)(void *core, const char *account, const char *password, const char *nickname);
    cc_req (*logout)(void *core);
    /* 被动结束（被踢）：只清草稿与令牌，保留缓存与待发（cc_auth_end_passive）；可为 NULL（回落 logout） */
    cc_req (*end_passive)(void *core, int reason);
    int (*ws_start)(void *core);
    void (*ws_status)(void *core, int channel, cc_ws_status *out);
    /* ---- 用户协议 ---- */
    cc_req (*agreement_load)(void *core);
    int (*agreement_set)(void *core, const char *fingerprint, bool agreed);
    /* ---- 扫码登录 ---- */
    int (*qr_start)(void *core);
    void (*qr_cancel)(void *core);
    int (*qr_retry)(void *core);
    void (*qr_status)(void *core, cc_qr_login_status *out);
    /* ---- 记住账号与密码（文件规则见 chatly_core.h T075，界面不碰文件） ---- */
    size_t (*remembered_list)(void *core, cc_remembered_account *out, size_t cap);
    int (*remembered_record)(void *core, const char *account, const char *display_name, const char *avatar_url);
    int (*remembered_forget)(void *core, const char *account);
    int (*remember_pref)(void *core);
    int (*remember_set_pref)(void *core, bool remember);
    bool (*password_has)(void *core, const char *account);
    bool (*password_get)(void *core, const char *account, char *out, size_t cap);
    int (*password_save)(void *core, const char *account, const char *password);
    int (*password_clear)(void *core, const char *account);
    /* ---- 应用级偏好（主题、主色、语言、代理） ---- */
    void (*prefs_get)(void *core, cc_app_prefs *out);
    int (*prefs_set)(void *core, const cc_app_prefs *in);
    /* ---- 更新（强制升级页） ---- */
    void (*update_status)(void *core, cc_update_status *out);
    cc_req (*update_check)(void *core);
    cc_req (*update_download)(void *core);
    bool (*update_cancel)(void *core);   /* 可为 NULL（设置页不显示取消） */
    /* ---- 诊断：经请求框架 GET 一个 API 路径（网络诊断页） ---- */
    cc_req (*diag_api)(void *core, const char *path);
    /* 编译版本（CC_EDITION_*）：决定是否提供语言切换 */
    int (*edition)(void *core);
} app_backend;

/* 真实核心（backend_core.c） */
void backend_from_core(app_backend *out, cc_core *core);
