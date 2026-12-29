/* 基础组件的纯逻辑（022 T090）：头像色号与首字母、分段 / 单选的键盘移动。不依赖 CUI，ui_tests 直接覆盖。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>

/* 稳定色号 1..7：按 Unicode 码点求和取模（与 iOS / macOS 的 V4Avatar.colorIndex(for:) 一致，跨启动、跨端一致）。
 * key 为 NULL 或空串时为 1。非法 UTF-8 字节按单字节码点计。 */
int comp_avatar_color(const char *key);

/* 首字母（对齐 V4Avatar.initials）：按空白分词，去掉每个词开头的非字母数字（ASCII 标点、常用标点块、emoji，近似 Swift isLetter）；
 * 有两个以上词取前两个词的首字，否则取首字；ASCII 字母转大写。没有可用字符时为空串。 */
void comp_initials(const char *name, char *out, size_t cap);

/* 分段控件、单选组的键盘移动：从 cur 按 delta（±1）走到下一个可用项。
 * wrap 为 true 时首尾循环，否则停在两端；disabled 可为 NULL。没有可用项返回 cur。 */
int comp_index_step(const bool *disabled, int n, int cur, int delta, bool wrap);
