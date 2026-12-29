/* 基础组件（022 T090）共用的设计令牌取值：palette.h 之外、组件需要的令牌（--bg-elevated、--overlay、--shadow-pop、
 * --accent-strong 等）直接从生成的 v4_tokens 按当前深浅色读取。只在界面线程使用。 */
#pragma once
#include <cui/cui.h>

#include "theme/palette.h"
#include "theme/v4_tokens.h"

static inline const v4_theme_tokens *ui_tk(void) { return &v4_themes[P.dark ? V4_THEME_DARK : V4_THEME_LIGHT]; }
static inline const v4_accent_tokens *ui_ac(void) { return &v4_accents[V4_ACCENT_TELEGRAM].theme[P.dark ? V4_THEME_DARK : V4_THEME_LIGHT]; }
static inline cui_color ui_c(uint32_t rgba) { return CUI_RGBA(rgba); }

/* --shadow-pop 的卡片阴影 + 底色（浮层卡片：菜单、弹窗、悬浮提示） */
static inline void ui_pop_card(cui_ctx *ui, cui_rect r, float radius, cui_color fill) {
    const v4_shadow *s = &ui_tk()->shadow_pop;
    cui_draw_shadow(ui, r, CUI_CORNERS(radius), s->blur, s->spread, (cui_vec2){ s->x, s->y }, CUI_RGBA(s->color));
    cui_draw_rect(ui, r, CUI_CORNERS(radius), fill);
}
