/* 系统首选界面语言（022 T021 语言“跟随系统”）：只用系统 API——macOS CFLocaleCopyPreferredLanguages，
 * Windows GetUserPreferredUILanguages，其他平台读 LC_ALL / LC_MESSAGES / LANG。
 * 平台最小层（src/platform/）还没有这一项，暂放这里；平台层补上后迁过去。只在界面线程调用。 */
#pragma once

/* 写入最多 max 个 BCP 47 标签（每个 < 32 字节），返回个数；取不到为 0。 */
int sys_preferred_languages(char tags[][32], int max);
