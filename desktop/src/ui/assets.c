/* 随包素材的纹理：壁纸渐变、插图照片、设计稿自绘的大号表情（assets/emoji/<码点>.png）。
 * 只解随包素材；网络图片走图片管线（T092）。 */
#include "assets.h"
#include "emoji_anim.h"
#include "text.h"
#include "theme/palette.h"

#include <stdio.h>
#include <string.h>

static struct {
    char dir[1024];
    cui_texture wall_tex;
    cui_texture photo_parcel, photo_receipt;
    cui_texture emoji_tex[80];
    char emoji_key[80][32];
    int emoji_n;
} A;

void assets_init(cui_ctx *ui, const char *assets_dir) {
    memset(&A, 0, sizeof A);
    snprintf(A.dir, sizeof A.dir, "%s", assets_dir ? assets_dir : "assets");
    assets_make_wallpaper(ui);
    char path[1200];
    int w, h;
    snprintf(path, sizeof path, "%s/photo_parcel.png", A.dir);
    A.photo_parcel = cui_image_load(ui, path, &w, &h);
    snprintf(path, sizeof path, "%s/photo_receipt.png", A.dir);
    A.photo_receipt = cui_image_load(ui, path, &w, &h);
    emoji_anim_init(A.dir);   /* 大表情动画帧图集（022 T096） */
}

cui_texture assets_wallpaper(void) { return A.wall_tex; }

cui_texture assets_photo(const char *key) {
    return key && strcmp(key, "receipt") == 0 ? A.photo_receipt : A.photo_parcel;
}

void assets_make_wallpaper(cui_ctx *ui) {
    /* 135° 线性渐变 a → b(45%) → c，生成 64×64 纹理拉伸使用（双线性过滤下足够平滑） */
    enum { N = 64 };
    static unsigned char px[N * N * 4];
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            float t = ((float)x / (N - 1) + (float)y / (N - 1)) * 0.5f;
            cui_color c = t < 0.45f ? cui_mix(P.wall_a, P.wall_b, t / 0.45f) : cui_mix(P.wall_b, P.wall_c, (t - 0.45f) / 0.55f);
            unsigned char *p = &px[(y * N + x) * 4];
            p[0] = c.r; p[1] = c.g; p[2] = c.b; p[3] = 255;
        }
    if (A.wall_tex) cui_image_update(ui, A.wall_tex, 0, 0, N, N, px, N * 4);
    else A.wall_tex = cui_image_create(ui, N, N, px);
}

void assets_emoji_key(const char *e, char *out, size_t cap) {
    /* 码点十六进制，用 - 连接，去掉 FE0F：与 assets/emoji/<key>.png 对应 */
    out[0] = 0;
    int n = (int)strlen(e), i = 0;
    size_t o = 0;
    while (i < n) {
        int l;
        uint32_t c = u8cp(e + i, &l);
        i += l;
        if (c == 0xFE0F) continue;
        o += (size_t)snprintf(out + o, cap - o, o ? "-%x" : "%x", c);
        if (o >= cap) break;
    }
}
cui_texture big_emoji_tex(cui_ctx *ui, const char *e) {
    char key[32];
    assets_emoji_key(e, key, sizeof key);
    for (int i = 0; i < A.emoji_n; i++) if (strcmp(A.emoji_key[i], key) == 0) return A.emoji_tex[i];
    if (A.emoji_n >= 80) return 0;
    char path[1200];
    snprintf(path, sizeof path, "%s/emoji/%s.png", A.dir, key);
    int w, h;
    cui_texture t = cui_image_load(ui, path, &w, &h);
    snprintf(A.emoji_key[A.emoji_n], 32, "%s", key);
    A.emoji_tex[A.emoji_n++] = t;
    return t;
}

/* 纯表情消息（≤3 个、且都有设计稿自绘版本）：返回个数，否则 0 */
int emoji_only(cui_ctx *ui, const char *s, const char *out[3], int lens[3]) {
    int n = (int)strlen(s), i = 0, k = 0;
    while (i < n) {
        if (s[i] == ' ') { i++; continue; }
        int l;
        uint32_t c = u8cp(s + i, &l);
        if (!is_emoji(c) || k >= 3) return 0;
        int cl = emoji_cluster(s + i, n - i);
        char tmp[32];
        snprintf(tmp, sizeof tmp, "%.*s", cl, s + i);
        if (!big_emoji_tex(ui, tmp)) return 0;
        out[k] = s + i; lens[k] = cl; k++;
        i += cl;
    }
    return k;
}
