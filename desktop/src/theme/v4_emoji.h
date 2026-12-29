/* 由 desktop/tools/gen_design.mjs 从 ui-v4/export/emoji/manifest.json 生成，勿手改。
 * 自绘表情清单（顺序即表情面板顺序；消息内容仍存 Unicode 字符）。
 * 重新生成：node desktop/tools/gen_design.mjs（校验：加 --check）。 */
#pragma once

typedef enum {
    V4_EMOJI_CAT_SMILEYS,
    V4_EMOJI_CAT_PEOPLE,
    V4_EMOJI_CAT_SYMBOLS,
    V4_EMOJI_CAT_COUNT
} v4_emoji_category;

typedef struct {
    const char *utf8;       /* 表情字符（UTF-8，含 FE0F 等原样字符） */
    const char *asset;      /* 静态图文件名主干：码点十六进制以 - 连接、去掉 FE0F，对应 assets/emoji/<asset>.png */
    const char *name;       /* 设计稿里的中文名（检索/无障碍用，界面显示走 i18n） */
    unsigned char category; /* v4_emoji_category */
    unsigned char panel;    /* 1 = 出现在表情面板；0 = 只用于快捷回应 */
    unsigned char has_image;/* 1 = desktop/assets/emoji 里已有预渲染图（240px） */
} v4_emoji_def;

#define V4_EMOJI_COUNT 73

extern const v4_emoji_def v4_emojis[V4_EMOJI_COUNT];

/* 按字符查找（忽略 FE0F），找不到返回 NULL。 */
const v4_emoji_def *v4_emoji_find(const char *utf8, int len);
