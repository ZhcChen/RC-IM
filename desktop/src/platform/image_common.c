/* 平台图片解码的共用纯逻辑（022 T092）：尺寸计算、EXIF 方向转正、预乘还原、核心解码回调。见 image.h。 */
#include "image.h"

#include <stdlib.h>
#include <string.h>

/* 按最长边 limit 等比缩放（只缩小） */
static void fit_side(int w, int h, int limit, int *ow, int *oh) {
    int big = w > h ? w : h;
    if (big <= limit) {
        *ow = w;
        *oh = h;
        return;
    }
    if (w >= h) {
        *ow = limit;
        *oh = (int)(((long long)h * limit + w / 2) / w);
    } else {
        *oh = limit;
        *ow = (int)(((long long)w * limit + h / 2) / h);
    }
    if (*ow < 1) *ow = 1;
    if (*oh < 1) *oh = 1;
}

void plat_image_fit(int w, int h, int max_px, int *ow, int *oh) {
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    int limit = max_px > 0 && max_px < PLAT_IMG_MAX_SIDE ? max_px : PLAT_IMG_MAX_SIDE;
    fit_side(w, h, limit, ow, oh);
    if ((size_t)*ow * (size_t)*oh <= PLAT_IMG_MAX_PIXELS) return;
    /* 边长满足但总像素超预算（例如 8064×6048 的 4800 万像素照片）：二分找总像素不超预算的最长边，继续等比缩小 */
    int lo = 1, hi = *ow > *oh ? *ow : *oh;
    while (lo < hi) {
        int mid = lo + (hi - lo + 1) / 2, tw, th;
        fit_side(w, h, mid, &tw, &th);
        if ((size_t)tw * (size_t)th <= PLAT_IMG_MAX_PIXELS) lo = mid;
        else hi = mid - 1;
    }
    fit_side(w, h, lo, ow, oh);
}

bool plat_image_within_budget(size_t w, size_t h) { return w * h <= PLAT_IMG_MAX_PIXELS + w + h; }

bool plat_image_orient_swaps(int orientation) { return orientation >= 5 && orientation <= 8; }

uint8_t *plat_image_orient(const uint8_t *src, int w, int h, int orientation, int *ow, int *oh) {
    if (!src || w < 1 || h < 1) return NULL;
    if (orientation < 1 || orientation > 8) orientation = 1;
    bool swap = plat_image_orient_swaps(orientation);
    int W = swap ? h : w, H = swap ? w : h; /* 输出尺寸 */
    uint8_t *dst = malloc((size_t)W * H * 4);
    if (!dst) return NULL;
    /* 输出 (x, y) 取自源 (sx, sy)：EXIF 方向的定义是“显示时要做的变换” */
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            int sx, sy;
            switch (orientation) {
            case 2: sx = w - 1 - x; sy = y; break;             /* 水平翻转 */
            case 3: sx = w - 1 - x; sy = h - 1 - y; break;     /* 转 180° */
            case 4: sx = x; sy = h - 1 - y; break;             /* 垂直翻转 */
            case 5: sx = y; sy = x; break;                     /* 转置 */
            case 6: sx = y; sy = h - 1 - x; break;             /* 顺时针 90° */
            case 7: sx = w - 1 - y; sy = h - 1 - x; break;     /* 反转置 */
            case 8: sx = w - 1 - y; sy = x; break;             /* 逆时针 90° */
            default: sx = x; sy = y; break;
            }
            memcpy(dst + ((size_t)y * W + x) * 4, src + ((size_t)sy * w + sx) * 4, 4);
        }
    }
    *ow = W;
    *oh = H;
    return dst;
}

void plat_image_unpremultiply(uint8_t *p, size_t pixels) {
    for (size_t i = 0; i < pixels; i++, p += 4) {
        unsigned a = p[3];
        if (a == 255) continue;
        if (a == 0) {
            p[0] = p[1] = p[2] = 0;
            continue;
        }
        for (int c = 0; c < 3; c++) {
            unsigned v = (p[c] * 255u + a / 2) / a;
            p[c] = (uint8_t)(v > 255 ? 255 : v);
        }
    }
}

void plat_image_free(plat_image *img) {
    if (!img) return;
    free(img->rgba);
    memset(img, 0, sizeof *img);
}

int plat_image_core_decoder(void *user, const char *path, int max_px, cc_image_pixels *out) {
    (void)user;
    memset(out, 0, sizeof *out);
    plat_image img;
    int rc = plat_image_decode_file(path, max_px, &img);
    switch (rc) {
    case PLAT_IMG_OK:
        out->w = img.w;
        out->h = img.h;
        out->rgba = img.rgba; /* malloc 分配：所有权交给核心 */
        return CC_IMAGE_OK;
    case PLAT_IMG_UNSUPPORTED: return CC_IMAGE_UNSUPPORTED;
    case PLAT_IMG_CORRUPT: return CC_IMAGE_CORRUPT;
    case PLAT_IMG_TOO_BIG: return CC_IMAGE_TOO_BIG;
    default: return CC_IMAGE_FAILED;
    }
}
