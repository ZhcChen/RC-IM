/* 界面字体角色：苹方 SC（TTC 内按索引取字重），找不到时用冬青黑体；Windows 见 fonts.c。 */
#pragma once
#include <cui/cui.h>
#include <stdbool.h>

extern cui_font F_REG, F_MED, F_SEMI;
extern bool F_SEMI_SYNTH; /* F_SEMI 的拉丁字母是否用合成加粗 */
extern bool F_REG_SF;     /* F_REG 是否为 SF（需要光学尺寸字距补偿） */

/* 加载系统字体并设置 CUI 自带组件（输入框）的字体角色。每个 ctx 调一次。 */
void typography_load(cui_ctx *ui);
