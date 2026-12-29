/* Chatly v4 桌面端（CUI 实现）组合根：主题、字体、素材、路由（登录 / 主界面 / 强制升级）、页面与核心桥接。
 * 窗口程序（main.c）和无头截图（shot.c）共用。
 * 目录：theme/ 设计令牌与字体，ui/ 绘制件与组件，pages/ 页面，bridge.c 核心快照 → 视图模型与命令，
 * router.c 路由与登录状态机，backend*.c 应用后端（真实核心 / fake/ 假服务），fake/ 假核心。 */
#pragma once
#include <cui/cui.h>

#include "backend.h"
#include "bridge.h"
#include "router.h"

/* 加载字体、素材（assets_dir 下的 emoji/、photo_*.png），接上数据来源并取第一份快照。每个 ctx 调一次。
 * b 由调用方创建与销毁（先 bridge_destroy 再销毁数据来源）。
 * be 为应用后端（登录、会话、偏好、更新）；NULL 为演示模式：固定停在主界面（离线演示与既有截图场景）。
 * be 在 app 使用期间须保持有效（app 复制函数表，不复制 core）。 */
void app_init(cui_ctx *ui, const char *assets_dir, bridge *b, const app_backend *be);
/* 描述一帧界面（在 cui_begin_frame / cui_end_frame 之间，或 cui_app_frame 循环里调用）：
 * 先推进路由（取核心事件、按会话换页），再按代号同步快照并构建当前页。 */
void app_frame(cui_ctx *ui);

/* 入口注入的环境：系统深浅色（主题“跟随系统”时生效）、系统首选语言（语言“跟随系统”）、当前版本号（升级页显示） */
void app_set_system_dark(cui_ctx *ui, bool dark);
void app_set_system_languages(const char *const *tags, int n);
void app_set_version(const char *version);
/* 当前界面是否为深色（入口据此让原生标题栏跟随） */
bool app_effective_dark(void);
/* 用户在强制升级页点了“退出” */
bool app_quit_requested(void);
router *app_router(void);
/* 核心事件的旁路钩子（界面线程，bridge 处理之后逐条调用；NULL 取消）：系统通知等界面外集成用（022 T051b） */
void app_set_event_hook(void (*fn)(const cc_event *ev));
/* 管理后台非静默诊断日志上报弹窗响应钩子（界面线程；NULL 禁用） */
void app_set_diag_log_responder(cc_req (*fn)(const char *request_id, bool accept, int days));

/* 供截图脚本与入口使用的状态开关 */
void app_open_chat(const char *room_id);
void app_set_dark(cui_ctx *ui, bool dark);
void app_set_info_open(bool open);
/* 调试：打印几段样例文本在当前字体下的宽度（与 Chrome 中设计稿的测量值对比） */
void app_debug_measure(cui_ctx *ui);
