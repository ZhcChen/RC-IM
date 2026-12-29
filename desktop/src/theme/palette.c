#include "palette.h"
#include "v4_tokens.h"

#include <string.h>

palette P;
static int g_accent = V4_ACCENT_TELEGRAM;

void palette_set_accent(int accent) { g_accent = accent >= 0 && accent < V4_ACCENT_COUNT ? accent : V4_ACCENT_TELEGRAM; }
int palette_accent(void) { return g_accent; }

/* 颜色取生成的设计令牌（theme/v4_tokens.h，来源 ui-v4/shared/tokens.css；主色由 palette_set_accent 选，默认 telegram 天空蓝）。
 * out_text、rail_hover、tr_border 是设计稿里没有对应变量的局部颜色，保留原值。 */
void palette_set(bool dark) {
    const v4_theme_tokens *t = &v4_themes[dark ? V4_THEME_DARK : V4_THEME_LIGHT];
    const v4_accent_tokens *a = &v4_accents[g_accent].theme[dark ? V4_THEME_DARK : V4_THEME_LIGHT];
    memset(&P, 0, sizeof P);
    P.dark = dark;
    P.bg = CUI_RGBA(t->bg); P.bg2 = CUI_RGBA(t->bg_secondary); P.bg_hover = CUI_RGBA(t->bg_hover);
    P.sep = CUI_RGBA(t->separator); P.text = CUI_RGBA(t->text); P.text2 = CUI_RGBA(t->text_secondary);
    P.text3 = CUI_RGBA(t->text_tertiary); P.icon = CUI_RGBA(t->icon);
    P.accent = CUI_RGBA(a->accent); P.accent_soft = CUI_RGBA(a->accent_soft);
    P.bubble_in = CUI_RGBA(t->bubble_in); P.bubble_out = CUI_RGBA(a->bubble_out);
    P.bubble_in_meta = CUI_RGBA(t->bubble_in_meta); P.bubble_out_meta = CUI_RGBA(a->bubble_out_meta);
    P.link = CUI_RGBA(a->link);
    P.wall_a = CUI_RGBA(t->wallpaper_a); P.wall_b = CUI_RGBA(t->wallpaper_b); P.wall_c = CUI_RGBA(t->wallpaper_c);
    P.wall_pattern = CUI_RGBA(t->wallpaper_pattern); P.badge_muted = CUI_RGBA(t->badge_muted);
    P.danger = CUI_RGBA(t->danger); P.online = CUI_RGBA(t->online); P.success = CUI_RGBA(t->success);
    P.system_pill = CUI_RGBA(t->system_pill); P.shadow = CUI_RGBA(t->bubble_shadow.color);
    P.out_text = dark ? CUI_RGB(0xffffff) : CUI_RGB(0x000000);
    P.rail_hover = dark ? CUI_RGBA(0xffffff0f) : CUI_RGBA(0x0000000d);
    P.tr_border = cui_alpha(P.text3, 0.55f);
}

void palette_apply_cui(cui_ctx *ui) {
    cui_set_theme(ui, P.dark ? CUI_THEME_DARK : CUI_THEME_LIGHT);
    cui_theme *t = cui_theme_get(ui);
    t->colors[CUI_TOKEN_FOREGROUND] = P.text;
    t->colors[CUI_TOKEN_TEXT_SECONDARY] = P.text2;
    t->colors[CUI_TOKEN_TEXT_MUTED] = P.text2;
    t->colors[CUI_TOKEN_ACCENT] = P.accent;
    t->text_body = 15;
}

const uint32_t AV_TOP[8] = { 0x3390ec, 0xff885e, 0xffcd6a, 0x82b1ff, 0xa0de7e, 0x53edd6, 0x72d5fd, 0xe0a2f3 };
const uint32_t AV_BOT[8] = { 0x3390ec, 0xff516a, 0xffa85c, 0x665fff, 0x54cb68, 0x28c9b7, 0x2a9ef1, 0xd669ed };
static const uint32_t NAME_L[8] = { 0x3390ec, 0xe5524b, 0xe58a1f, 0x6c5ce7, 0x3ba64f, 0x1fa69a, 0x2a8ee0, 0xc04fd6 };
static const uint32_t NAME_D[8] = { 0x5aa7f2, 0xff8a80, 0xffb74d, 0xb39ddb, 0x81c784, 0x4dd0c4, 0x64b5f6, 0xe1a1ef };

cui_color name_color(int av) {
    av = av < 1 || av > 7 ? 3 : av;
    return CUI_RGB(P.dark ? NAME_D[av] : NAME_L[av]);
}
