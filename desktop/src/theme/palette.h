/* 运行时调色板：由生成的 v4 设计令牌（v4_tokens.h，来源 ui-v4/shared/tokens.css）按浅色 / 深色装配。
 * 主色（022 T020）：palette_set_accent 选 v4_accents 下标，下一次 palette_set 生效。只在界面线程使用。 */
#pragma once
#include <cui/cui.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool dark;
    cui_color bg, bg2, bg_hover, sep, text, text2, text3, icon;
    cui_color accent, accent_soft, bubble_in, bubble_out, bubble_in_meta, bubble_out_meta, out_text, link;
    cui_color wall_a, wall_b, wall_c, wall_pattern, badge_muted, danger, online, success, system_pill;
    cui_color shadow, rail_hover, tr_border;
} palette;

extern palette P;

void palette_set(bool dark);
/* 主色（V4_ACCENT_*，越界按 telegram）；调用后需再 palette_set 才生效 */
void palette_set_accent(int accent);
int palette_accent(void);
/* 把调色板同步到 CUI 自带组件（输入框等）的主题 */
void palette_apply_cui(cui_ctx *ui);

/* 头像渐变 --av-1..7（上 → 下）；下标 1..7，0 未用 */
extern const uint32_t AV_TOP[8], AV_BOT[8];
/* 群聊发送者名字色 --name-1..7 */
cui_color name_color(int av);
