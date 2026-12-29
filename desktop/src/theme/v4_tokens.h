/* 由 desktop/tools/gen_design.mjs 从 ui-v4/shared/tokens.css、ui-v4/shared/accents.js 生成，勿手改。
 * UI v4 设计令牌：颜色为 0xRRGGBBAA（直接传给 CUI_RGBA），尺寸为 CSS px（逻辑像素）。
 * 重新生成：node desktop/tools/gen_design.mjs（校验：加 --check）。 */
#pragma once
#include <stdint.h>

/* 字号 --fs-* */
#define V4_FS_XS 12
#define V4_FS_SM 13
#define V4_FS_MD 15
#define V4_FS_LG 17
#define V4_FS_XL 20
#define V4_FS_XXL 24
/* 圆角 --r-* */
#define V4_R_SM 8
#define V4_R_MD 12
#define V4_R_LG 18
#define V4_R_BUBBLE 18
#define V4_R_FULL 999
/* 动效 --dur / --ease（cubic-bezier x1 y1 x2 y2） */
#define V4_DUR_MS 180
#define V4_EASE_X1 0.2f
#define V4_EASE_Y1 0.8f
#define V4_EASE_X2 0.2f
#define V4_EASE_Y2 1.0f
/* 图标：尺寸只有 4 档（xs/sm/md 与特例），线宽固定为屏幕 1.7px，不随图标缩放 */
#define V4_ICON_XS 16
#define V4_ICON_SM 20
#define V4_ICON_MD 24
#define V4_ICON_STROKE 1.7f
/* 未读角标 .badge */
#define V4_BADGE_SIZE 22
#define V4_BADGE_PAD_H 7

typedef struct { float x, y, blur, spread; uint32_t color; } v4_shadow;
/* 线性渐变（两色，angle 为 CSS 角度：180 = 上 → 下） */
typedef struct { float angle; uint32_t from, to; } v4_gradient2;

typedef enum { V4_THEME_LIGHT, V4_THEME_DARK, V4_THEME_COUNT } v4_theme_id;

/* 随浅/深主题变化、与主色无关的令牌 */
typedef struct {
    uint32_t bg;                    /* --bg */
    uint32_t bg_secondary;          /* --bg-secondary */
    uint32_t bg_elevated;           /* --bg-elevated */
    uint32_t bg_hover;              /* --bg-hover */
    uint32_t separator;             /* --separator */
    uint32_t text;                  /* --text */
    uint32_t text_secondary;        /* --text-secondary */
    uint32_t text_tertiary;         /* --text-tertiary */
    uint32_t icon;                  /* --icon */
    uint32_t bubble_in;             /* --bubble-in */
    uint32_t bubble_in_meta;        /* --bubble-in-meta */
    uint32_t wallpaper_a;           /* --wallpaper-a */
    uint32_t wallpaper_b;           /* --wallpaper-b */
    uint32_t wallpaper_c;           /* --wallpaper-c */
    uint32_t wallpaper_pattern;     /* --wallpaper-pattern */
    uint32_t badge_muted;           /* --badge-muted */
    uint32_t danger;                /* --danger */
    uint32_t online;                /* --online */
    uint32_t success;               /* --success */
    uint32_t overlay;               /* --overlay */
    uint32_t system_pill;           /* --system-pill */
    v4_shadow bubble_shadow;        /* --bubble-shadow */
    v4_shadow shadow_pop;           /* --shadow-pop */
    uint32_t name_colors[7];          /* --name-1 … --name-7：群聊发送者名字色 */
} v4_theme_tokens;

/* 主色派生令牌（每个主色各有浅/深两套） */
typedef struct {
    uint32_t accent;                /* --accent */
    uint32_t accent_strong;         /* --accent-strong */
    uint32_t accent_soft;           /* --accent-soft */
    uint32_t accent_text;           /* --accent-text */
    uint32_t bubble_out;            /* --bubble-out */
    uint32_t bubble_out_meta;       /* --bubble-out-meta */
    uint32_t link;                  /* --link */
    uint32_t bg_active;             /* --bg-active */
} v4_accent_tokens;

typedef enum {
    V4_ACCENT_TELEGRAM,
    V4_ACCENT_CHATLY,
    V4_ACCENT_VIOLET,
    V4_ACCENT_PINK,
    V4_ACCENT_ORANGE,
    V4_ACCENT_GREEN,
    V4_ACCENT_INDIGO,
    V4_ACCENT_ROSE,
    V4_ACCENT_GRAPHITE,
    V4_ACCENT_COUNT
} v4_accent_id;

typedef struct {
    const char *id;    /* accents.js 的 id，偏好里存这个 */
    const char *name;  /* 设计稿里的中文名（界面显示走 i18n） */
    v4_accent_tokens theme[V4_THEME_COUNT];
} v4_accent_def;

#define V4_AVATAR_GRADIENT_COUNT 7
#define V4_NAME_COLOR_COUNT 7

/* 聊天壁纸：三色线性渐变（颜色取 v4_theme_tokens.wallpaper_a/b/c）+ 平铺圆点纹样（wallpaper_pattern） */
typedef struct { float x, y, radius, fade; } v4_pattern_dot;
typedef struct { float angle; float stops[3]; float tile; int dot_count; v4_pattern_dot dots[8]; } v4_wallpaper_def;

extern const v4_theme_tokens v4_themes[V4_THEME_COUNT];
extern const v4_accent_def v4_accents[V4_ACCENT_COUNT];
extern const v4_gradient2 v4_avatar_gradients[V4_AVATAR_GRADIENT_COUNT];  /* --av-1 … */
extern const v4_wallpaper_def v4_wallpaper;

/* 按 id 查主色（如 "telegram"），找不到返回 -1。 */
int v4_accent_find(const char *id);
