/* 附件图片：与平台无关的部分（压缩规则、方向、透明判断）。见 imgcodec.h。 */
#include "imgcodec.h"
#include "chatly_core.h"

#include <stdlib.h>
#include <string.h>

#include "fileio.h"

void cc_imgc_px_free(cc_imgc_px *px) {
    if (!px) return;
    free(px->rgba);
    memset(px, 0, sizeof *px);
}

void cc_imgc_fit(int w, int h, int max_edge, int *ow, int *oh) {
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    int tw = w, th = h;
    int lw = w > h ? w : h;
    if (max_edge > 0 && lw > max_edge) {
        if (w >= h) {
            tw = max_edge;
            th = (int)(((int64_t)h * max_edge + w / 2) / w);
        } else {
            th = max_edge;
            tw = (int)(((int64_t)w * max_edge + h / 2) / h);
        }
    }
    *ow = tw < 1 ? 1 : tw;
    *oh = th < 1 ? 1 : th;
}

bool cc_imgc_has_alpha(const cc_imgc_px *px) {
    if (!px || !px->rgba) return false;
    size_t n = (size_t)px->w * (size_t)px->h;
    for (size_t i = 0; i < n; i++)
        if (px->rgba[i * 4 + 3] != 255) return true;
    return false;
}

bool cc_imgc_orient_swaps(int o) { return o >= 5 && o <= 8; }

uint8_t *cc_imgc_orient(const uint8_t *src, int w, int h, int o, int *ow, int *oh) {
    if (!src || w < 1 || h < 1) return NULL;
    if (o < 1 || o > 8) o = 1;
    bool swap = cc_imgc_orient_swaps(o);
    int nw = swap ? h : w, nh = swap ? w : h;
    uint8_t *dst = malloc((size_t)w * (size_t)h * 4);
    if (!dst) return NULL;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            int dx, dy; /* EXIF：存储的 (x, y) 在转正后的位置 */
            switch (o) {
            case 2: dx = w - 1 - x; dy = y; break;          /* 水平翻转 */
            case 3: dx = w - 1 - x; dy = h - 1 - y; break;  /* 旋转 180 */
            case 4: dx = x; dy = h - 1 - y; break;          /* 垂直翻转 */
            case 5: dx = y; dy = x; break;                  /* 转置 */
            case 6: dx = h - 1 - y; dy = x; break;          /* 顺时针 90 */
            case 7: dx = h - 1 - y; dy = w - 1 - x; break;  /* 反转置 */
            case 8: dx = y; dy = w - 1 - x; break;          /* 逆时针 90 */
            default: dx = x; dy = y; break;
            }
            memcpy(dst + ((size_t)dy * (size_t)nw + (size_t)dx) * 4, src + ((size_t)y * (size_t)w + (size_t)x) * 4, 4);
        }
    }
    *ow = nw;
    *oh = nh;
    return dst;
}

void cc_imgc_unpremultiply(uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; i++, p += 4) {
        unsigned a = p[3];
        if (a == 255) continue;
        if (a == 0) {
            p[0] = p[1] = p[2] = 0;
            continue;
        }
        for (int k = 0; k < 3; k++) {
            unsigned v = (p[k] * 255u + a / 2) / a;
            p[k] = (uint8_t)(v > 255 ? 255 : v);
        }
    }
}

static uint64_t file_len(const char *path) {
    cc_file *f = NULL;
    uint64_t n = 0;
    if (cc_file_open_read(path, &f) != 0) return 0;
    if (cc_file_size(f, &n) != 0) n = 0;
    cc_file_close(f);
    return n;
}

void cc_imgc_flatten_white(cc_imgc_px *px) {
    if (!px || !px->rgba) return;
    size_t n = (size_t)px->w * (size_t)px->h;
    for (size_t i = 0; i < n; i++) {
        uint8_t *p = px->rgba + i * 4;
        unsigned a = p[3];
        for (int k = 0; k < 3; k++) p[k] = (uint8_t)((p[k] * a + 255u * (255u - a) + 127u) / 255u);
        p[3] = 255;
    }
}

int cc_imgc_thumbnail_file(const char *src, const char *dst, uint64_t *size) {
    if (size) *size = 0;
    if (!src || !dst) return CC_IMGC_IO;
    cc_imgc_info info;
    memset(&info, 0, sizeof info);
    if (cc_imgc_probe(src, &info) != CC_IMGC_OK) return CC_IMGC_UNSUPPORTED;
    if (!info.width || !info.height || (uint64_t)info.width * (uint64_t)info.height > CC_IMGC_MAX_PIXELS)
        return CC_IMGC_UNSUPPORTED;
    cc_imgc_px px;
    memset(&px, 0, sizeof px);
    int rc = cc_imgc_decode(src, CC_IMGC_THUMB_EDGE, &px);
    if (rc == CC_IMGC_NOMEM) return rc;
    if (rc != CC_IMGC_OK) return CC_IMGC_UNSUPPORTED;
    if (cc_imgc_has_alpha(&px)) cc_imgc_flatten_white(&px);
    rc = cc_imgc_encode(&px, false, CC_IMGC_THUMB_QUALITY, dst);
    cc_imgc_px_free(&px);
    if (rc != CC_IMGC_OK) {
        cc_path_remove(dst);
        return rc == CC_IMGC_NOMEM ? rc : CC_IMGC_IO;
    }
    uint64_t n = file_len(dst);
    if (!n || n > CC_IMGC_THUMB_MAX_BYTES) {
        cc_path_remove(dst);
        return CC_IMGC_UNSUPPORTED;
    }
    if (size) *size = n;
    return 0;
}

int cc_imgc_compress_file(const char *src, const char *dst, int max_edge, int quality, cc_imgc_result *res) {
    memset(res, 0, sizeof *res);
    if (!src || !dst) return CC_IMGC_IO;
    cc_imgc_info info;
    memset(&info, 0, sizeof info);
    if (cc_imgc_probe(src, &info) != CC_IMGC_OK) return 0; /* 不认识 / 本平台没有：照原样 */
    res->src = info;
    res->width = info.width;
    res->height = info.height;
    bool heic = !strcmp(info.type, "heic");
    if (!strcmp(info.type, "gif") || (info.frames > 1 && !heic)) return 0; /* 动图不压缩 */
    if ((uint64_t)info.width * (uint64_t)info.height > CC_IMGC_MAX_PIXELS) return 0;
    cc_imgc_px px;
    memset(&px, 0, sizeof px);
    int rc = cc_imgc_decode(src, max_edge, &px);
    if (rc == CC_IMGC_NOMEM) return rc;
    if (rc != CC_IMGC_OK) return 0;
    bool png = cc_imgc_has_alpha(&px);
    bool resized = px.w != info.width || px.h != info.height;
    rc = cc_imgc_encode(&px, png, quality, dst);
    int w = px.w, h = px.h;
    cc_imgc_px_free(&px);
    if (rc != CC_IMGC_OK) {
        cc_path_remove(dst);
        return rc == CC_IMGC_NOMEM ? rc : CC_IMGC_IO;
    }
    uint64_t ns = file_len(dst), os = file_len(src);
    if (!ns || (!resized && !heic && ns >= os)) { /* 没缩小、不是 HEIC、也没变小：保留原文件 */
        cc_path_remove(dst);
        return 0;
    }
    res->compressed = true;
    res->png = png;
    res->width = w;
    res->height = h;
    return 0;
}

/* 头像裁剪（chatly_core.h cc_image_crop_square）：框内区域按面积平均缩小（不放大），避免大图缩小的锯齿 */
int cc_image_crop_square(const char *src, double cx, double cy, double side, int out_px, const char *dst) {
    /* 写成“不在范围内就拒绝”，NaN 的任何比较都为假，也被拦住 */
    if (!src || !dst || !(side > 0.0 && side <= 1.0) || !(cx >= 0.0 && cx <= 1.0) || !(cy >= 0.0 && cy <= 1.0)) return 5;
    cc_imgc_info info;
    memset(&info, 0, sizeof info);
    int rc = cc_imgc_probe(src, &info);
    if (rc != CC_IMGC_OK) return rc;
    /* 与缩略图、压缩一样先看像素数：超大图全尺寸解码会吃掉几个 GB 内存 */
    if (!info.width || !info.height || (uint64_t)info.width * (uint64_t)info.height > CC_IMGC_MAX_PIXELS) return CC_IMGC_UNSUPPORTED;
    cc_imgc_px px;
    rc = cc_imgc_decode(src, 0, &px);
    if (rc != CC_IMGC_OK) return rc;
    int m = px.w < px.h ? px.w : px.h;
    int sw = (int)(side * m + 0.5);
    if (sw < 1) sw = 1;
    if (sw > m) sw = m;
    int x0 = (int)(cx * px.w - sw / 2.0 + 0.5), y0 = (int)(cy * px.h - sw / 2.0 + 0.5);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x0 + sw > px.w) x0 = px.w - sw;
    if (y0 + sw > px.h) y0 = px.h - sw;
    int ow = out_px <= 0 ? 1024 : out_px;
    if (ow > sw) ow = sw;
    cc_imgc_px out = { ow, ow, malloc((size_t)ow * (size_t)ow * 4) };
    if (!out.rgba) {
        cc_imgc_px_free(&px);
        return CC_IMGC_NOMEM;
    }
    for (int y = 0; y < ow; y++) {
        int ya = y0 + (int)((int64_t)y * sw / ow), yb = y0 + (int)((int64_t)(y + 1) * sw / ow);
        if (yb <= ya) yb = ya + 1;
        for (int x = 0; x < ow; x++) {
            int xa = x0 + (int)((int64_t)x * sw / ow), xb = x0 + (int)((int64_t)(x + 1) * sw / ow);
            if (xb <= xa) xb = xa + 1;
            uint64_t acc[4] = { 0, 0, 0, 0 };
            for (int yy = ya; yy < yb; yy++)
                for (int xx = xa; xx < xb; xx++) {
                    const uint8_t *p = px.rgba + ((size_t)yy * (size_t)px.w + (size_t)xx) * 4;
                    acc[0] += (uint64_t)p[0] * p[3];   /* 按 alpha 加权，透明像素不拖黑边缘 */
                    acc[1] += (uint64_t)p[1] * p[3];
                    acc[2] += (uint64_t)p[2] * p[3];
                    acc[3] += p[3];
                }
            uint64_t n = (uint64_t)(yb - ya) * (uint64_t)(xb - xa);
            uint8_t *d = out.rgba + ((size_t)y * (size_t)ow + (size_t)x) * 4;
            if (acc[3] == 0) d[0] = d[1] = d[2] = d[3] = 0;
            else {
                d[0] = (uint8_t)(acc[0] / acc[3]);
                d[1] = (uint8_t)(acc[1] / acc[3]);
                d[2] = (uint8_t)(acc[2] / acc[3]);
                d[3] = (uint8_t)((acc[3] + n / 2) / n);
            }
        }
    }
    cc_imgc_px_free(&px);
    size_t dl = strlen(dst);
    bool png = dl >= 4 && (dst[dl - 4] == '.') && (dst[dl - 3] | 0x20) == 'p' && (dst[dl - 2] | 0x20) == 'n' && (dst[dl - 1] | 0x20) == 'g';
    if (!png && cc_imgc_has_alpha(&out))   /* JPEG 没有透明：铺白底 */
        for (size_t i = 0; i < (size_t)ow * (size_t)ow; i++) {
            uint8_t *d = out.rgba + i * 4;
            for (int k = 0; k < 3; k++) d[k] = (uint8_t)((d[k] * d[3] + 255 * (255 - d[3]) + 127) / 255);
            d[3] = 255;
        }
    rc = cc_imgc_encode(&out, png, 85, dst);
    free(out.rgba);
    if (rc != CC_IMGC_OK) cc_path_remove(dst); /* 编码失败不留半截文件 */
    return rc;
}
