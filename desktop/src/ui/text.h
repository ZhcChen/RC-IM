/* 文本：测量（含 SF 光学尺寸字距补偿）、行内 emoji、贪心换行、单行省略。 */
#pragma once
#include <cui/cui.h>
#include <stdbool.h>
#include <stdint.h>

#define EMOJI_W 1.25f   /* 行内 emoji 的宽度（字号倍数），对齐 Chrome 中 Apple Color Emoji 的前进宽度 */

/* UTF-8 */
int u8len(unsigned char c);
uint32_t u8cp(const char *s, int *len);
bool is_emoji(uint32_t c);
bool is_emoji_ext(uint32_t c);
bool is_cjk(uint32_t c);
/* emoji 簇（含变体选择符、肤色、ZWJ 组合）的字节长度 */
int emoji_cluster(const char *s, int n);

/* 文本宽度（n < 0 表示到结尾） */
float text_w(cui_ctx *ui, cui_font f, float size, const char *s, int n);
/* y 为行盒顶部，lh 为行高：字形在行盒内垂直居中（CUI 文本以 1.2 倍字号为行盒）。 */
void draw_str(cui_ctx *ui, cui_font f, float size, float x, float y, float lh, cui_color c, const char *s, int n);

/* 一个绘制片段：普通文本或 emoji，坐标相对段落左上角 */
typedef struct { const char *s; int len; float x, y, w; uint8_t emoji, ent; } run_t;
typedef struct {
    run_t *runs; int n, cap;
    float w, h, last_w;   /* 最宽行、总高、最后一行宽 */
    int lines;
    cui_font font; float size, lh;
} para_t;

/* 段落排版：贪心换行；英文按词、中日韩按字、emoji 按簇断行。\x01..\x02 包起来的是可点击片段（链接色）。
 * first_indent：首行起始缩进。片段数组在帧内存里，只在本帧有效。 */
para_t para_layout(cui_ctx *ui, const char *s, cui_font font, float size, float lh, float maxw, float first_indent);
void para_draw(cui_ctx *ui, const para_t *p, float ox, float oy, cui_color col, cui_color ent_col, bool ent_underline);
/* 单行（不换行）文本宽度，含 emoji */
float line_w(cui_ctx *ui, cui_font f, float size, const char *s);
/* 单行文本，超出 maxw 截断并加省略号（含 emoji） */
void draw_line_ell(cui_ctx *ui, cui_font f, float size, float x, float y, float lh, cui_color col, const char *s, float maxw);

/* 链接识别（规则同移动端）：把正文里的 http / https / www. 链接用 \x01..\x02 包起来（帧内存；已有标记或没有链接时原样返回）。
 * 用返回的串排版（para_layout）与选中（sel_*）；点击用 text_link_at 取回链接原文（x, y 相对段落左上角）。 */
/* 从字节偏移 from 起找下一个链接，写字节区间 [*a, *b)；找不到返回 false（无需 ui，测试用） */
bool text_link_find(const char *s, int from, int *a, int *b);
const char *text_mark_links(cui_ctx *ui, const char *s);
/* 命中的片段：返回类型（1 链接 2 邮箱 3 银行卡 4 电话，0 没有）并写出原文 */
int text_link_at(const para_t *p, float x, float y, char *out, size_t cap);
/* 全部片段（规则同移动端 text-entities.json）：类型 1 url 2 email 3 card 4 phone，字节区间 [start, end)；返回个数 */
int text_entities(const char *s, int *types, int *starts, int *ends, int max);
/* 高亮区间：搜索词（trim 后不分大小写，ASCII 折叠，其余按字节）与群聊 @所有人 记号（规则同 Android MentionAll /
 * 服务端 push.rs：@ 后整段 token 小写后等于 all / everyone / here / 全体 / 全员 / 所有人 / 全体成员 / 全体人员，@ 前不是
 * ASCII 字母数字或 _ . + -）。字节区间 [a, b)，按起点排序；kind 0 搜索词、1 @所有人、2 @ 我（text_find_mentions，D13）；返回个数。匹配不跨 \x01..\x02 标记 */
typedef struct { int a, b, kind; } hl_range;
int text_find_highlights(const char *s, const char *query, bool mention_all, hl_range *out, int max);
/* 正文里的 @token 区间（D13）：all 为真时 @所有人 类记号 kind 1；token 与 names 里任一项相同（不分大小写，按码点折叠，
 * 名字里有空格等非 token 字符的不会命中，同服务端）标 kind 2（@ 我）。按起点升序，返回个数 */
int text_find_mentions(const char *s, bool all, const char *const *names, int nnames, hl_range *out, int max);
/* 正文里全部 @token 区间（024，规则同上；区间含 @，不含后面的空格）：kind 恒为 3。调用方用 bridge_mention_resolve 判断哪些是成员 */
int text_find_at_tokens(const char *s, hl_range *out, int max);
