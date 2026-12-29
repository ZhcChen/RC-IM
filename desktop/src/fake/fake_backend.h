/* 假服务（022 T020 / T021）：在内存里模拟应用后端（backend.h）——账号表、登录 / 注册 / 退出、扫码登录状态机、
 * 记住账号与密码、偏好、更新与强制升级、网络诊断、会话被动结束。回复按 tick 传入的时间延迟 latency 秒送达
 * （确定性，便于无头截图与单测）；hold 时一直不送达（截“登录中”这类中间态）。
 * 用途：ui_tests 的登录流程与路由状态机、cui_shot 的登录 / 注册 / 扫码 / 升级 / 会话结束场景。只在界面线程使用。 */
#pragma once
#include <stdbool.h>

#include "backend.h"

typedef struct fake_backend fake_backend;

fake_backend *fake_backend_create(void);
void fake_backend_destroy(fake_backend *fb);
void fake_backend_get(fake_backend *fb, app_backend *out);

/* ---- 剧本 ---- */
void fake_backend_add_account(fake_backend *fb, const char *account, const char *password, const char *nickname,
                              const char *user_id);
/* 直接处于已登录状态（不发事件） */
void fake_backend_sign_in(fake_backend *fb, const char *account);
void fake_backend_set_latency(fake_backend *fb, double seconds);
void fake_backend_hold(fake_backend *fb, bool hold);
/* 下一次登录 / 注册以该失败结束：fail 为 CC_FAIL_*，status 为 HTTP 状态，code 为业务码（0 没有），message 为服务端说明 */
void fake_backend_fail_next(fake_backend *fb, int fail, int status, int code, const char *message);
/* 网络不通：登录、注册、诊断都以 offline 失败 */
void fake_backend_set_offline(fake_backend *fb, bool offline);
/* 会话被动结束（推 CC_EV_SESSION_ENDED）；实时连接被服务端终止（推 CC_EV_WS_STATE stopped） */
void fake_backend_end_session(fake_backend *fb, int reason, const char *message);
/* 同上，payload 带服务端说明（server_message；NULL 为 null），同核心 CC_EV_SESSION_ENDED */
void fake_backend_end_session_server(fake_backend *fb, int reason, const char *message, const char *server_message);
void fake_backend_ws_stop(fake_backend *fb, int stop_reason, const char *message);
/* 用户协议：configured 为 false 时没有指纹（服务端未配置） */
void fake_backend_set_agreement(fake_backend *fb, bool configured, bool accepted);
/* 扫码：手机确认（下一次 tick 起兑换并登录为 account）、二维码过期（换码次数用完） */
void fake_backend_qr_confirm(fake_backend *fb, const char *account);
void fake_backend_qr_expire(fake_backend *fb);
/* 更新：已知的新版本；mandatory 时下一次 tick 推一次强制升级检查结果 */
void fake_backend_set_update(fake_backend *fb, const char *version, int build, bool mandatory, const char *notes);
/* 更新下载进度（phase 为 CC_UPDATE_*，done/total 字节） */
void fake_backend_set_update_phase(fake_backend *fb, int phase, unsigned long long done, unsigned long long total);
/* 设置 → 关于（022 T050）：手动检查失败（结果 CC_UPDATE_RESULT_FAILED）；下载失败（phase FAILED + CC_UPDATE_FAIL_*）；
 * 取消 / 下载调用次数；当前保存的偏好 */
void fake_backend_set_update_check_fail(fake_backend *fb, bool fail);
void fake_backend_set_update_fail(fake_backend *fb, int fail);
void fake_backend_set_update_path(fake_backend *fb, const char *path);   /* READY 时的安装包路径（默认 .dmg） */
int fake_backend_update_cancels(const fake_backend *fb);
int fake_backend_update_downloads(const fake_backend *fb);
const cc_app_prefs *fake_backend_prefs(const fake_backend *fb);
/* 本机偏好预置（启动前调用） */
void fake_backend_set_prefs(fake_backend *fb, const cc_app_prefs *p);
/* 记住账号预置：登录过的历史账号（has_password 时一并保存密码），remember 为“记住密码”的选择（-1/0/1） */
void fake_backend_remember(fake_backend *fb, const char *account, const char *display_name, const char *password, int remember);
void fake_backend_set_edition(fake_backend *fb, int edition);
/* 故障注入：退出命令发不出去（返回 0）；扫码开始失败（CC_ERR_NOMEM）；手机已确认后取消不生效（兑换成功优先于取消）；
 * 偏好写入返回 rc（CC_ERR_INVALID 不改动，CC_ERR_IO 新值已生效但没落盘，0 正常） */
void fake_backend_refuse_logout(fake_backend *fb, bool refuse);
void fake_backend_refuse_qr_start(fake_backend *fb, bool refuse);
void fake_backend_qr_signin_wins(fake_backend *fb, bool wins);
void fake_backend_set_prefs_rc(fake_backend *fb, int rc);

/* ---- 观测 ---- */
int fake_backend_logins(const fake_backend *fb);         /* 收到的登录请求数 */
int fake_backend_registers(const fake_backend *fb);
int fake_backend_logouts(const fake_backend *fb);
/* 被动结束（被踢）调用次数 */
int fake_backend_end_passives(const fake_backend *fb);
int fake_backend_ws_starts(const fake_backend *fb);
int fake_backend_qr_starts(const fake_backend *fb);
int fake_backend_qr_cancels(const fake_backend *fb);
/* 某账号保存的密码（没有为 NULL） */
const char *fake_backend_saved_password(const fake_backend *fb, const char *account);
bool fake_backend_logged_in(const fake_backend *fb);
const char *fake_backend_last_login_account(const fake_backend *fb);
