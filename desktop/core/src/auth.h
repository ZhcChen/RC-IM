/* 认证与内存会话（022 T073）。核心内部使用；除注明外可在任意线程调用（内部加锁）。
 *
 * 协议（服务端 api/src/handlers/auth.rs、auth_device.rs；对照 iOS AuthController.swift 与 WPF ApiClient.cs）：
 *   POST /auth/login     {"username","password","device_name","platform"} → {"token","refresh_token","device_id","user"}
 *   POST /auth/register  {"username","password","nickname"} → UserInfo（不发令牌，之后再登录）
 *   POST /auth/refresh   {"refresh_token"} → 同 login。普通续签只发 refresh_token，服务端保留已登记的设备名；
 *                        返回的 refresh_token 与原值相同（滑动续期 30 天），仍按“新值 ?? 旧值”保存。
 *   GET  /auth/me → UserInfo；GET /auth/devices → [{deviceId,isCurrent,revokedAt,…}]（camelCase）；
 *   POST /auth/devices/{deviceId}/revoke。访问令牌 24 小时，响应里没有过期时间，按 401 被动刷新。
 *
 * 令牌只在内存（FR-011），进程退出即失效。
 *
 * 带令牌的请求（cc_auth_call）：
 *   - 401 且业务码缺失或为 40001/40002/40003 时刷新（40004 账号或密码错误不算）。
 *   - 单飞：同一时刻最多一个刷新在途，其余遇到 401 的请求等它的结果；被拒的令牌已不是当前令牌（别的请求刚刷新过）
 *     时直接用当前令牌，不再刷新。
 *   - 刷新成功后只自动重放 GET 一次（与 WPF 版一致）；非 GET 把原来的 401 交回调用方（令牌已经换好，调用方可重试）。
 *     重放后仍是 401 → 会话失效。
 *   - 刷新被拒（401 → 已撤销或过期，403 → 封禁，404 / 40410 → 账号已删除）→ 清空内存会话并回调 on_end 一次；
 *     网络、超时、5xx、426 等暂时失败保持登录，这次请求按刷新失败的类别返回。
 *   - 手动退出过程中刷新被拒不触发被动结束（退出流程自己会清会话）。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "api.h"
#include "chatly_core.h"
#include "json.h"
#include "utf8.h"

typedef struct cc_auth cc_auth;

/* 会话结束原因（与 chatly_core.h 的 CC_SESSION_* 同值） */
enum {
    CC_AUTH_END_REVOKED = 1,         /* 刷新令牌被撤销或过期 */
    CC_AUTH_END_BANNED = 2,          /* 账号被封禁 */
    CC_AUTH_END_ACCOUNT_DELETED = 3, /* 账号已删除 */
    CC_AUTH_END_LOGGED_OUT = 4,      /* 用户主动退出 */
};

/* on_end：会话被动结束（刷新被拒或重放仍 401）时调用一次，在发起请求的那个线程里、锁外调用。 */
typedef void (*cc_auth_end_fn)(void *ctx, int reason, const char *message);

/* device_name：本机设备名（"Mac" / "Windows"）；platform："macos" / "windows" / "linux"。api 须比 auth 活得久。 */
cc_auth *cc_auth_create(cc_api *api, const char *device_name, const char *platform, cc_auth_end_fn on_end, void *ctx);
void cc_auth_destroy(cc_auth *a);

/* 用登录或刷新接口的响应体（payload）建立会话；不合法返回 CC_ERR_PROTOCOL。 */
int cc_auth_adopt(cc_auth *a, const cj_val *login_payload);
/* 清空会话（令牌、用户）；generation 加一。 */
void cc_auth_clear(cc_auth *a);

/* 会话信息见 chatly_core.h 的 cc_session_info */
void cc_auth_get(cc_auth *a, cc_session_info *out);
/* 当前用户对象的 JSON（malloc，调用方 free）；未登录返回 NULL。 */
char *cc_auth_user_json(cc_auth *a);
/* /auth/me 的结果更新本地用户信息（不动令牌）。 */
void cc_auth_set_user(cc_auth *a, const cj_val *user);

/* 带令牌执行（规则见文件头）。deadline_ms 为 cc_now_ms() 的绝对时刻，0 表示不限：包括刷新在内的每个请求的超时都不超过它。
 * 返回值与结果同 cc_api_call；未登录时返回 -1，res->fail 为 CC_FAIL_UNAUTHORIZED、message 为“未登录”。 */
int cc_auth_call(cc_auth *a, const cc_api_req *req, cc_api_result *res, uint64_t deadline_ms);

/* 账号规范化：去掉首尾 Unicode 空白（cc_utf8_trim_space，同 Swift .whitespacesAndNewlines）并把 ASCII 字母转小写
 * （与服务端一致；记住账号用同一规则，T075）。out 至少 cap 字节。 */
void cc_auth_normalize_account(const char *in, char *out, size_t cap);

/* 登录：成功后建立会话。返回 0；失败 -1，详情在 res（调用方 cc_api_result_free）。 */
int cc_auth_do_login(cc_auth *a, const char *account, const char *password, cc_net_cancel *cancel, cc_api_result *res);
/* 注册（不登录）。nickname 为空时用账号。 */
int cc_auth_do_register(cc_auth *a, const char *account, const char *password, const char *nickname, cc_net_cancel *cancel,
                     cc_api_result *res);

/* 退出：标记手动退出 → 在 budget_ms 内尽力撤销本机设备（GET /auth/devices 找 isCurrent 且未撤销的 → revoke）→
 * 无论结果如何清空会话。返回 true 表示撤销成功。 */
bool cc_auth_do_logout(cc_auth *a, int budget_ms, cc_net_cancel *cancel);
/* 界面发起退出的那一刻（退出命令入队前）就标记手动退出：之后别的线程或排在退出前面的命令遇到刷新被拒，只标记会话失效，
 * 不再报被动结束（这次退出取代它）。按次计数：pending 为 true 加一，false 减一（命令没排上、排队中被取消、或退出命令
 * 执行完时各撤一次，不会撤掉别的退出的标记）。登录、刷新、扫码兑换成功都不清它；cc_auth_do_logout 执行期间另有
 * 自己的标记（不依赖计数）。手动退出期间被压下的被动结束（刷新被拒、cc_auth_end_local）先记下：退出完成时丢弃；
 * 撤标记后已不在手动退出中而会话还在（退出排队中被取消），清会话并在调用线程上回调 on_end 补报。 */
void cc_auth_mark_logout(cc_auth *a, bool pending);

/* 联调探针用：把当前访问令牌换成无效值（模拟过期，generation 不变）；取当前刷新令牌（不在日志里打印）。 */
void cc_auth_debug_break_token(cc_auth *a);
bool cc_auth_debug_refresh_token(cc_auth *a, char *out, size_t cap);

/* 统计（测试用）：已发出的刷新请求数。 */
int cc_auth_refresh_count(cc_auth *a);

/* ---- WebSocket 会话用（022 T076） ---- */

/* 取当前访问令牌的副本（malloc，调用方清零后 free）、会话代次、令牌版本与用户 ID（user_id 至少 64 字节，可为 NULL）。
 * 未登录或内存不足返回 false（*token 为 NULL）。 */
bool cc_auth_token_snapshot(cc_auth *a, char **token, uint64_t *sess, uint64_t *gen, char *user_id);

/* refreshed（可为 NULL）：这次调用真的为 gen 这一版令牌刷新过（自己发起，或等到了别人为它发起的那一轮）；
 * 进来时令牌已经换过（gen 已变）为 false。cancel 同时打断自己发起的刷新请求（等待者不采信被取消的那一轮）。 */
/* 访问令牌在 WebSocket 上被拒（握手 401 或 auth 事件回 unauthorized）：沿用 cc_auth_call 的单飞刷新，
 * sess/gen 是取令牌时的会话代次与令牌版本；同一会话里别的请求已换好令牌时不再刷新、直接返回 0。
 * 返回 0：令牌已换（同一会话），可以重连；1：会话已结束、已换或刷新被拒（被拒时会话已清空并已回调 on_end）；
 * 2：刷新暂时失败（网络、超时、5xx 等）、被取消或到截止时刻，保持登录、稍后再试。deadline_ms 含义同 cc_auth_call。 */
int cc_auth_recover_token(cc_auth *a, uint64_t sess, uint64_t gen, uint64_t deadline_ms, cc_net_cancel *cancel,
                          bool *refreshed);
/* 被动结束（界面判定本设备登录已在服务端失效，例如实时连接被 1008 / 403 终止）：只清内存会话（令牌、用户），不撤销
 * 设备、不回调 on_end（调用方自己收尾）。只结束 sess 这一代且不在手动退出中；返回清掉之后的会话代次，没清（已结束、
 * 已换会话、退出进行中）返回 0。退出进行中时记下 reason：退出被取消时由 cc_auth_mark_logout 补报。 */
uint64_t cc_auth_end_local(cc_auth *a, uint64_t sess, int reason);
/* 当前会话代次（登录、退出、会话结束时变化；刷新换令牌不变）。 */
uint64_t cc_auth_session_id(cc_auth *a);

/* 是否已登录（不复制令牌）；sess 写当前会话代次（可为 NULL）。 */
bool cc_auth_logged_in(cc_auth *a, uint64_t *sess);

/* 会话结束回调的扩展形式：ended_sess 是清掉会话之后的会话代次（cc_auth_session_id 在那一刻的值），
 * 回调方据此判断这次结束是否已经过期（之后又登录了）。设置后代替 cc_auth_create 的 on_end。创建后、使用前调用。 */
/* server_message：服务端给的说明（刷新被拒或重放仍 401 的错误信封里的 message），没有为 NULL；message 可能是内部诊断。 */
typedef void (*cc_auth_end_ex_fn)(void *ctx, int reason, const char *message, const char *server_message,
                                  uint64_t ended_sess);
void cc_auth_set_end_ex(cc_auth *a, cc_auth_end_ex_fn fn);

/* ---- 扫码登录（022 T074） ---- */

/* 用扫码确认得到的 login_code 兑换登录会话：POST /auth/refresh {"refresh_token":code,"device_name","platform"}
 * （带本机设备名与平台，服务端据此登记这台桌面的设备记录），响应同密码登录，成功后建立新会话（与 cc_auth_do_login 相同）。
 * 返回 0；失败 -1，详情在 res（响应里有令牌，调用方用 cc_api_result_free_secret 释放）。 */
int cc_auth_do_qr_redeem(cc_auth *a, const char *login_code, cc_net_cancel *cancel, cc_api_result *res);
