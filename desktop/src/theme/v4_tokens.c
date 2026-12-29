/* 由 desktop/tools/gen_design.mjs 从 ui-v4/shared/tokens.css、ui-v4/shared/accents.js 生成，勿手改。
 * 数据定义，结构见 v4_tokens.h。
 * 重新生成：node desktop/tools/gen_design.mjs（校验：加 --check）。 */
#include "v4_tokens.h"

#include <string.h>

const v4_theme_tokens v4_themes[V4_THEME_COUNT] = {
    [V4_THEME_LIGHT] = {
        .bg = 0xffffffffu,
        .bg_secondary = 0xf4f4f5ffu,
        .bg_elevated = 0xffffffffu,
        .bg_hover = 0xf4f4f5ffu,
        .separator = 0xe7e7e9ffu,
        .text = 0x000000ffu,
        .text_secondary = 0x707579ffu,
        .text_tertiary = 0x8b959effu,
        .icon = 0x707579ffu,
        .bubble_in = 0xffffffffu,
        .bubble_in_meta = 0x8b959effu,
        .wallpaper_a = 0xc5e1b2ffu,
        .wallpaper_b = 0xe0d9a7ffu,
        .wallpaper_c = 0x9ecbb7ffu,
        .wallpaper_pattern = 0x20482817u,
        .badge_muted = 0x939da6ffu,
        .danger = 0xe53935ffu,
        .online = 0x2fc46bffu,
        .success = 0x1e9a52ffu,
        .overlay = 0x00000059u,
        .system_pill = 0x4c634f6bu,
        .bubble_shadow = { 0.0f, 1.0f, 2.0f, 0.0f, 0x10232f26u },
        .shadow_pop = { 0.0f, 6.0f, 24.0f, 0.0f, 0x00000029u },
        .name_colors = { 0xe5524bffu, 0xe58a1fffu, 0x6c5ce7ffu, 0x3ba64fffu, 0x1fa69affu, 0x2a8ee0ffu, 0xc04fd6ffu },
    },
    [V4_THEME_DARK] = {
        .bg = 0x212121ffu,
        .bg_secondary = 0x181818ffu,
        .bg_elevated = 0x2b2b2bffu,
        .bg_hover = 0x2c2c2cffu,
        .separator = 0x0f0f0fffu,
        .text = 0xffffffffu,
        .text_secondary = 0xaaaaaaffu,
        .text_tertiary = 0x6d6d6dffu,
        .icon = 0xaaaaaaffu,
        .bubble_in = 0x212121ffu,
        .bubble_in_meta = 0x8a8a8affu,
        .wallpaper_a = 0x1f3a2bffu,
        .wallpaper_b = 0x2d3a1fffu,
        .wallpaper_c = 0x173436ffu,
        .wallpaper_pattern = 0xffffff0au,
        .badge_muted = 0x5f5f5fffu,
        .danger = 0xff595affu,
        .online = 0x2fc46bffu,
        .success = 0x4ade80ffu,
        .overlay = 0x0000008cu,
        .system_pill = 0x0000006bu,
        .bubble_shadow = { 0.0f, 1.0f, 2.0f, 0.0f, 0x00000059u },
        .shadow_pop = { 0.0f, 8.0f, 28.0f, 0.0f, 0x0000008cu },
        .name_colors = { 0xff8a80ffu, 0xffb74dffu, 0xb39ddbffu, 0x8bd38fffu, 0x64dccfffu, 0x7cc4ffffu, 0xe3a0f0ffu },
    },
};

const v4_accent_def v4_accents[V4_ACCENT_COUNT] = {
    [V4_ACCENT_TELEGRAM] = { "telegram", "天空蓝", {
        [V4_THEME_LIGHT] = { .accent = 0x3390ecffu, .accent_strong = 0x2481ccffu, .accent_soft = 0x3390ec1fu, .accent_text = 0xffffffffu, .bubble_out = 0xe3fdd5ffu, .bubble_out_meta = 0x459944ffu, .link = 0x3390ecffu, .bg_active = 0x3390ec1fu },
        [V4_THEME_DARK] = { .accent = 0x5aa7f2ffu, .accent_strong = 0x3d8fe0ffu, .accent_soft = 0x5aa7f22eu, .accent_text = 0xffffffffu, .bubble_out = 0x2b5278ffu, .bubble_out_meta = 0xffffff99u, .link = 0x7dbcf7ffu, .bg_active = 0x5aa7f22eu },
    } },
    [V4_ACCENT_CHATLY] = { "chatly", "湖水青", {
        [V4_THEME_LIGHT] = { .accent = 0x14b8a6ffu, .accent_strong = 0x0d9488ffu, .accent_soft = 0x14b8a621u, .accent_text = 0xffffffffu, .bubble_out = 0xd9f7f1ffu, .bubble_out_meta = 0x0e9586ffu, .link = 0x0d9488ffu, .bg_active = 0x14b8a621u },
        [V4_THEME_DARK] = { .accent = 0x2dd4bfffu, .accent_strong = 0x14b8a6ffu, .accent_soft = 0x2dd4bf29u, .accent_text = 0xffffffffu, .bubble_out = 0x0f766effu, .bubble_out_meta = 0xffffff9eu, .link = 0x5eead4ffu, .bg_active = 0x2dd4bf29u },
    } },
    [V4_ACCENT_VIOLET] = { "violet", "紫罗兰", {
        [V4_THEME_LIGHT] = { .accent = 0x8b5cf6ffu, .accent_strong = 0x7c3aedffu, .accent_soft = 0x8b5cf61fu, .accent_text = 0xffffffffu, .bubble_out = 0xefe7ffffu, .bubble_out_meta = 0x7c4ddbffu, .link = 0x7c3aedffu, .bg_active = 0x8b5cf61fu },
        [V4_THEME_DARK] = { .accent = 0xa78bfaffu, .accent_strong = 0x8b5cf6ffu, .accent_soft = 0xa78bfa2eu, .accent_text = 0xffffffffu, .bubble_out = 0x6d4bd1ffu, .bubble_out_meta = 0xffffff9eu, .link = 0xc4b5fdffu, .bg_active = 0xa78bfa2eu },
    } },
    [V4_ACCENT_PINK] = { "pink", "樱粉", {
        [V4_THEME_LIGHT] = { .accent = 0xec4899ffu, .accent_strong = 0xdb2777ffu, .accent_soft = 0xec48991fu, .accent_text = 0xffffffffu, .bubble_out = 0xffe3f0ffu, .bubble_out_meta = 0xd0367fffu, .link = 0xdb2777ffu, .bg_active = 0xec48991fu },
        [V4_THEME_DARK] = { .accent = 0xf472b6ffu, .accent_strong = 0xec4899ffu, .accent_soft = 0xf472b62eu, .accent_text = 0xffffffffu, .bubble_out = 0xa3346fffu, .bubble_out_meta = 0xffffff9eu, .link = 0xf9a8d4ffu, .bg_active = 0xf472b62eu },
    } },
    [V4_ACCENT_ORANGE] = { "orange", "暖橙", {
        [V4_THEME_LIGHT] = { .accent = 0xf2700cffu, .accent_strong = 0xdc5f05ffu, .accent_soft = 0xf2700c1fu, .accent_text = 0xffffffffu, .bubble_out = 0xffebd9ffu, .bubble_out_meta = 0xcb650effu, .link = 0xdc5f05ffu, .bg_active = 0xf2700c1fu },
        [V4_THEME_DARK] = { .accent = 0xfb923cffu, .accent_strong = 0xf97316ffu, .accent_soft = 0xfb923c2eu, .accent_text = 0xffffffffu, .bubble_out = 0x9a4a14ffu, .bubble_out_meta = 0xffffff9eu, .link = 0xfdba74ffu, .bg_active = 0xfb923c2eu },
    } },
    [V4_ACCENT_GREEN] = { "green", "翠绿", {
        [V4_THEME_LIGHT] = { .accent = 0x16a34affu, .accent_strong = 0x15803dffu, .accent_soft = 0x16a34a1fu, .accent_text = 0xffffffffu, .bubble_out = 0xe0f7d8ffu, .bubble_out_meta = 0x3a9538ffu, .link = 0x15803dffu, .bg_active = 0x16a34a1fu },
        [V4_THEME_DARK] = { .accent = 0x4ade80ffu, .accent_strong = 0x22c55effu, .accent_soft = 0x4ade802eu, .accent_text = 0xffffffffu, .bubble_out = 0x1f6b3affu, .bubble_out_meta = 0xffffff9eu, .link = 0x86efacffu, .bg_active = 0x4ade802eu },
    } },
    [V4_ACCENT_INDIGO] = { "indigo", "靛蓝", {
        [V4_THEME_LIGHT] = { .accent = 0x4f46e5ffu, .accent_strong = 0x4338caffu, .accent_soft = 0x4f46e51fu, .accent_text = 0xffffffffu, .bubble_out = 0xe5e6ffffu, .bubble_out_meta = 0x5a55d6ffu, .link = 0x4338caffu, .bg_active = 0x4f46e51fu },
        [V4_THEME_DARK] = { .accent = 0x818cf8ffu, .accent_strong = 0x6366f1ffu, .accent_soft = 0x818cf82eu, .accent_text = 0xffffffffu, .bubble_out = 0x4a46b8ffu, .bubble_out_meta = 0xffffff9eu, .link = 0xa5b4fcffu, .bg_active = 0x818cf82eu },
    } },
    [V4_ACCENT_ROSE] = { "rose", "胭红", {
        [V4_THEME_LIGHT] = { .accent = 0xe11d48ffu, .accent_strong = 0xbe123cffu, .accent_soft = 0xe11d481fu, .accent_text = 0xffffffffu, .bubble_out = 0xffe3e8ffu, .bubble_out_meta = 0xc43a55ffu, .link = 0xbe123cffu, .bg_active = 0xe11d481fu },
        [V4_THEME_DARK] = { .accent = 0xfb7185ffu, .accent_strong = 0xf43f5effu, .accent_soft = 0xfb71852eu, .accent_text = 0xffffffffu, .bubble_out = 0x9b2340ffu, .bubble_out_meta = 0xffffff9eu, .link = 0xfda4afffu, .bg_active = 0xfb71852eu },
    } },
    [V4_ACCENT_GRAPHITE] = { "graphite", "石墨", {
        [V4_THEME_LIGHT] = { .accent = 0x4b5563ffu, .accent_strong = 0x374151ffu, .accent_soft = 0x4b55631fu, .accent_text = 0xffffffffu, .bubble_out = 0xe9ebefffu, .bubble_out_meta = 0x6b7280ffu, .link = 0x374151ffu, .bg_active = 0x4b55631fu },
        [V4_THEME_DARK] = { .accent = 0x9ca3afffu, .accent_strong = 0x6b7280ffu, .accent_soft = 0x9ca3af2eu, .accent_text = 0xffffffffu, .bubble_out = 0x4b5563ffu, .bubble_out_meta = 0xffffff9eu, .link = 0xd1d5dbffu, .bg_active = 0x9ca3af2eu },
    } },
};

const v4_gradient2 v4_avatar_gradients[V4_AVATAR_GRADIENT_COUNT] = {
    { 180.0f, 0xff885effu, 0xff516affu },
    { 180.0f, 0xffcd6affu, 0xffa85cffu },
    { 180.0f, 0x82b1ffffu, 0x665fffffu },
    { 180.0f, 0xa0de7effu, 0x54cb68ffu },
    { 180.0f, 0x53edd6ffu, 0x28c9b7ffu },
    { 180.0f, 0x72d5fdffu, 0x2a9ef1ffu },
    { 180.0f, 0xe0a2f3ffu, 0xd669edffu },
};

const v4_wallpaper_def v4_wallpaper = { 135.0f, { 0.0f, 0.45f, 1.0f }, 120.0f, 4, {
    { 0.12f, 0.18f, 2.0f, 3.0f },
    { 0.62f, 0.42f, 2.5f, 3.5f },
    { 0.38f, 0.78f, 2.0f, 3.0f },
    { 0.86f, 0.88f, 3.0f, 4.0f },
} };

int v4_accent_find(const char *id) {
    for (int i = 0; i < V4_ACCENT_COUNT; i++)
        if (id && strcmp(v4_accents[i].id, id) == 0) return i;
    return -1;
}
