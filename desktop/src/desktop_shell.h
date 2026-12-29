/* 界面层接入平台系统集成（022 T051b）：单实例之外的部分都在这里，main.c 只调几个入口。
 *
 * - 系统事件：睡眠唤醒 / 网络变化 → cc_ws_reconnect_now；窗口隐藏 / 显示 → cc_ws_set_foreground。
 * - 托盘（Windows 通知区域、macOS 菜单栏图标；Linux 平台层返回不可用）：菜单“显示窗口 / 退出”（trayShow / trayQuit），悬停提示有未读时
 *   trayUnreadTooltip，否则显示名；未读红点；语言、深浅色、未读变化时更新。托盘确实进了通知区域才允许关窗驻留。
 * - 关窗驻留：macOS 直接按偏好；Windows 只在托盘就绪时按偏好（否则关窗就找不回窗口）；Linux 不开。
 * - 角标：Dock / 任务栏叠加图标（托盘红点另算）= nr_badge_count（偏好“角标数字”“含静音会话”）；未登录为 0。
 * - 通知：登录后申请一次授权；新消息（WS message）按 notify_rules 判断后投递，提示音按偏好，投递后请求注意（Dock 弹跳 /
 *   任务栏闪烁，偏好 dock_bounce）；退出 / 换号清除已投递的通知与去重记录。点通知：平台已恢复窗口，这里打开对应会话。
 * - 断线补通知：重连（CC_EV_WS_RESYNC code 1）记各会话未读作基线，之后第一次成功同步（CC_EV_CHATS_SYNCED）按差值补，
 *   每个会话一条“{n} 条新消息”，超过 3 个会话合并成一条（点击只回到窗口）。
 * - 群邀请（WS group_invitation）：“收到群邀请”+ 邀请人与群名，同一邀请只提醒一次；点击打开群聊目录的“群邀请”页签
 *   （通知 thread 为 DSH_THREAD_INVITATIONS，会话 ID 是 UUID，不会撞上）。
 * - 应用菜单（macOS）：按当前语言设置，语言变了重设；“关于 / 设置…”打开设置对应页（未登录时关于给版本提示）。
 * 核心为 NULL（演示模式）时只接系统事件、托盘与应用菜单，不发通知。 */
#pragma once
#include <stdbool.h>

#include "chatly_core.h"

#define DSH_THREAD_INVITATIONS "chatly:group-invitations"   /* 群邀请通知的 thread：点击打开“群邀请”页签 */

void dsh_init(cc_core *core);
void dsh_shutdown(void);
/* 核心事件（app 的事件钩子转来，界面线程） */
void dsh_on_event(const cc_event *ev);
/* 每帧（app_frame 之后）：登录状态、角标、托盘、关窗驻留 */
void dsh_frame(void);
/* 托盘图标确实在通知区域（设置页据此在 Windows 显示“关窗驻留”） */
bool dsh_tray_ready(void);
/* 关窗驻留开关在本平台是否可用（macOS 恒可用；Windows 托盘就绪时） */
bool dsh_resident_available(void);
/* 用户响应管理后台诊断日志上报确认弹窗（界面线程） */
cc_req dsh_diag_log_respond(const char *request_id, bool accept, int days);
