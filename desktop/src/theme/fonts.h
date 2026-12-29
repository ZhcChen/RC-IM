/* 系统字体加载：按平台挑选正文 / 中等 / 半粗三种字重，中文与拉丁分别回落。不随应用分发字体文件。 */
#pragma once
#include <cui/cui.h>
#include <stdbool.h>

typedef struct {
    cui_font regular, medium, semibold;   /* 未找到时为 -1，调用方保留 CUI 默认字体 */
    bool regular_is_sf;                   /* 正文拉丁为 macOS SF（需要光学尺寸字距补偿） */
    bool semibold_synth;                  /* 半粗拉丁由 SF Regular 合成加粗 */
} chatly_fonts;

/* 读取 TTC 中第 index 个字体（stb_truetype 只读 TTC 的第 0 个：私有映射后把偏移表第 0 项改为目标偏移）。
 * 也可读普通 TTF/OTF（index 忽略）。映射常驻到进程结束。 */
cui_font chatly_font_load_face(cui_ctx *ui, const char *path, int index);

void chatly_fonts_load(cui_ctx *ui, chatly_fonts *out);
