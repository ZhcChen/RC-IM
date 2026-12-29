/* 随包素材纹理（壁纸、插图、大号表情）。每个 ctx 调一次 assets_init；只在界面线程使用。 */
#pragma once
#include <cui/cui.h>
#include <stddef.h>

/* 读取 assets_dir 下的 photo_*.png，生成壁纸纹理（依当前调色板）。 */
void assets_init(cui_ctx *ui, const char *assets_dir);
/* 按当前调色板重建壁纸渐变纹理（切换深浅色后调用） */
void assets_make_wallpaper(cui_ctx *ui);
cui_texture assets_wallpaper(void);
/* 图片消息的插图：key 为附件键（receipt / parcel，其他按 parcel）。图片管线（T092）接入后替换。 */
cui_texture assets_photo(const char *key);
/* 表情的资源键：码点十六进制，- 连接，去掉 FE0F（assets/emoji/<键>.png、assets/emoji_anim/<键>.png） */
void assets_emoji_key(const char *e, char *out, size_t cap);
/* 设计稿自绘的大号表情纹理（assets/emoji/<码点>.png），没有为 0 */
cui_texture big_emoji_tex(cui_ctx *ui, const char *e);
/* 纯表情消息（≤3 个、且都有设计稿自绘版本）：返回个数，否则 0 */
int emoji_only(cui_ctx *ui, const char *s, const char *out[3], int lens[3]);
