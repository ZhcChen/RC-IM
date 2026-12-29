/* 主界面外壳的列宽（022 T020）：分组栏 / 会话列 / 聊天区 / 资料面板随窗口宽度收放。纯函数，ui_tests 测试。
 *
 * 设计稿窗口 1280：分组栏 76 + 会话列 340 + 聊天区自适应 + 资料面板 340（打开时），宽度够时与设计稿逐像素一致。
 * 变窄时依次：会话列从 340 收到 260 → 资料面板打开且仍放不下时先收起会话列（只留分组栏）→ 再窄则资料面板盖住聊天区。
 * 聊天区至少 SHELL_CHAT_MIN（资料面板盖住聊天区的情况除外）。 */
#pragma once
#include <stdbool.h>

#define SHELL_RAIL_W 76.0f
#define SHELL_LIST_W 340.0f
#define SHELL_LIST_MIN 260.0f
#define SHELL_INFO_W 340.0f
#define SHELL_CHAT_MIN 400.0f
#define SHELL_CHAT_MIN_TIGHT 320.0f /* 收起会话列之后聊天区的下限，再小资料面板改为盖住聊天区 */

typedef struct {
    float rail, list, chat, info; /* 各列宽度；0 表示不显示 */
    bool info_over_chat;          /* 资料面板盖住聊天区（此时 chat 为 0） */
} shell_layout;

void shell_layout_calc(float width, bool info_open, shell_layout *out);
