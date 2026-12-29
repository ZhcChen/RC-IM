/* 图片管线界面侧单测（022 T092）：平台解码器（macOS ImageIO / Windows WIC，同一套用例两端跑）、方向转正与预乘还原、
 * 核心解码回调的状态映射、多线程同时解码、纹理内存 LRU（imglru.c）。样本在 tests/fixtures/ui/images/（生成器
 * tools/gen_image_samples.m），构建时随 fixtures/ 复制到可执行文件旁。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../core/src/thread.h"
#include "paths.h"
#include "platform/image.h"
#include "ui/imglru.h"
#include "ui/qr_png.h"
#include "ui_check.h"

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

static void sample(const char *name, char *out, size_t cap) {
    char dir[1024] = ".";
    chatly_exe_dir(dir, sizeof dir);
    snprintf(out, cap, "%s" SEP "fixtures" SEP "images" SEP "%s", dir, name);
}

static int decode(const char *name, int max_px, plat_image *img) {
    char p[1200];
    sample(name, p, sizeof p);
    return plat_image_decode_file(p, max_px, img);
}

/* 像素 (x, y) 与期望颜色在容差内 */
static bool near_px(const plat_image *img, int x, int y, int r, int g, int b, int a, int tol) {
    if (!img->rgba || x < 0 || y < 0 || x >= img->w || y >= img->h) return false;
    const uint8_t *p = img->rgba + ((size_t)y * img->w + x) * 4;
    bool ok = abs(p[0] - r) <= tol && abs(p[1] - g) <= tol && abs(p[2] - b) <= tol && abs(p[3] - a) <= tol;
    if (!ok) fprintf(stderr, "    像素 (%d,%d) = %d,%d,%d,%d，期望 %d,%d,%d,%d ±%d\n", x, y, p[0], p[1], p[2], p[3], r, g, b, a, tol);
    return ok;
}

/* ---------------- 运行时生成的大图（不入库） ---------------- */

static uint32_t crc_tab[256];
static uint32_t crc32_of(uint32_t c, const uint8_t *p, size_t n) {
    if (!crc_tab[1])
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t v = i;
            for (int k = 0; k < 8; k++) v = v & 1 ? 0xEDB88320u ^ (v >> 1) : v >> 1;
            crc_tab[i] = v;
        }
    c = ~c;
    while (n--) c = crc_tab[(c ^ *p++) & 0xff] ^ (c >> 8);
    return ~c;
}
static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}
static bool chunk(FILE *f, const char *type, const uint8_t *data, size_t n) {
    uint8_t h[8];
    put32(h, (uint32_t)n);
    memcpy(h + 4, type, 4);
    uint32_t c = crc32_of(crc32_of(0, h + 4, 4), data, n);
    uint8_t t[4];
    put32(t, c);
    return fwrite(h, 1, 8, f) == 8 && (n == 0 || fwrite(data, 1, n, f) == n) && fwrite(t, 1, 4, f) == 4;
}

/* w×h 的 1 位灰度 PNG（上半黑、下半白），deflate 用不压缩块：8064×6048 约 6 MB */
static bool write_big_png(const char *path, int w, int h) {
    size_t row = 1 + (size_t)(w + 7) / 8, raw = row * (size_t)h;
    size_t nblk = (raw + 65534) / 65535, zn = 2 + raw + nblk * 5 + 4;
    uint8_t *z = malloc(zn);
    uint8_t *r = malloc(raw);
    if (!z || !r) {
        free(z);
        free(r);
        return false;
    }
    for (int y = 0; y < h; y++) {
        uint8_t *p = r + row * (size_t)y;
        p[0] = 0; /* 过滤：无 */
        memset(p + 1, y < h / 2 ? 0x00 : 0xff, row - 1);
    }
    size_t at = 0;
    z[at++] = 0x78;
    z[at++] = 0x01;
    uint32_t a = 1, b = 0;
    for (size_t off = 0; off < raw;) {
        size_t n = raw - off > 65535 ? 65535 : raw - off;
        z[at++] = off + n == raw ? 1 : 0;
        z[at++] = (uint8_t)n;
        z[at++] = (uint8_t)(n >> 8);
        z[at++] = (uint8_t)~n;
        z[at++] = (uint8_t)(~n >> 8);
        memcpy(z + at, r + off, n);
        for (size_t i = 0; i < n; i++) {
            a = (a + r[off + i]) % 65521;
            b = (b + a) % 65521;
        }
        at += n;
        off += n;
    }
    put32(z + at, (b << 16) | a);
    at += 4;
    free(r);
    FILE *f = fopen(path, "wb");
    bool ok = f != NULL;
    static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10 };
    uint8_t ihdr[13];
    put32(ihdr, (uint32_t)w);
    put32(ihdr + 4, (uint32_t)h);
    ihdr[8] = 1;  /* 位深 1 */
    ihdr[9] = 0;  /* 灰度 */
    ihdr[10] = ihdr[11] = ihdr[12] = 0;
    ok = ok && fwrite(sig, 1, 8, f) == 8 && chunk(f, "IHDR", ihdr, 13) && chunk(f, "IDAT", z, at) && chunk(f, "IEND", NULL, 0);
    if (f && fclose(f) != 0) ok = false;
    free(z);
    return ok;
}

/* 4800 万像素原图（max_px = 0，查看器原图）：等比缩到像素预算内解出，不报太大 */
void test_image_decode_huge(void) {
    char dir[1024] = ".", path[1200];
    chatly_exe_dir(dir, sizeof dir);
    snprintf(path, sizeof path, "%s" SEP "t092-huge-test.png", dir);
    CHECK(write_big_png(path, 8064, 6048));
    plat_image img;
    int rc = plat_image_decode_file(path, 0, &img);
    CHECK(rc == PLAT_IMG_OK);
    if (rc == PLAT_IMG_OK) {
        int w, h;
        plat_image_fit(8064, 6048, 0, &w, &h);
        printf("    8064×6048 → %d×%d（预期 %d×%d）\n", img.w, img.h, w, h);
        CHECK(abs(img.w - w) <= 1 && abs(img.h - h) <= 1);
        CHECK(plat_image_within_budget((size_t)img.w, (size_t)img.h));
        CHECK(near_px(&img, img.w / 2, img.h / 4, 0, 0, 0, 255, 8));
        CHECK(near_px(&img, img.w / 2, img.h * 3 / 4, 255, 255, 255, 255, 8));
    }
    plat_image_free(&img);
    /* 列表缩略图照常按 max_px */
    rc = plat_image_decode_file(path, 256, &img);
    CHECK(rc == PLAT_IMG_OK && img.w == 256 && img.h == 192);
    plat_image_free(&img);
    remove(path);
}

/* ---------------- 纯逻辑 ---------------- */

void test_image_fit(void) {
    int w, h;
    plat_image_fit(40, 20, 16, &w, &h);
    CHECK(w == 16 && h == 8);
    plat_image_fit(20, 40, 16, &w, &h);
    CHECK(w == 8 && h == 16);
    plat_image_fit(10, 5, 16, &w, &h); /* 只缩小不放大 */
    CHECK(w == 10 && h == 5);
    plat_image_fit(1000, 1, 10, &w, &h); /* 至少 1 像素 */
    CHECK(w == 10 && h == 1);
    plat_image_fit(20000, 10000, 0, &w, &h); /* 0 = 原尺寸，但受平台上限 */
    CHECK(w == PLAT_IMG_MAX_SIDE && h == PLAT_IMG_MAX_SIDE / 2);
    plat_image_fit(30, 20, 9, &w, &h); /* 四舍五入：20*9/30 = 6 */
    CHECK(w == 9 && h == 6);
    /* 边长没超但总像素超预算（4800 万像素手机照片）：等比缩到预算内，不报太大 */
    plat_image_fit(8064, 6048, 0, &w, &h);
    CHECK((size_t)w * h <= PLAT_IMG_MAX_PIXELS && (size_t)(w + 1) * (h + 1) > PLAT_IMG_MAX_PIXELS);
    CHECK(w > 7400 && w < 8064 && abs(w * 6048 - h * 8064) <= 8064);
    plat_image_fit(6048, 8064, 0, &w, &h); /* 竖图同样 */
    CHECK((size_t)w * h <= PLAT_IMG_MAX_PIXELS && h > 7400 && h < 8064);
    plat_image_fit(8064, 6048, 4000, &w, &h); /* 给了 max_px 时按它 */
    CHECK(w == 4000 && h == 3000);
    /* 解码器实际输出的验收：预算内通过；超出预算但不到一行一列（短边取整多 1）也通过；再多就不行 */
    CHECK(plat_image_within_budget(7477, 5608));
    CHECK((size_t)6476 * 6477 > PLAT_IMG_MAX_PIXELS && plat_image_within_budget(6476, 6477));
    CHECK(!plat_image_within_budget(8064, 6048));
    CHECK(!plat_image_within_budget(7000, 6000));
    plat_image_fit(8192, 8192, 0, &w, &h); /* 6700 万像素正方形：边长没超、总像素超 */
    CHECK(w == h && (size_t)w * h <= PLAT_IMG_MAX_PIXELS && w > 6400);
}

void test_image_orient(void) {
    /* 3×2：像素值 = 编号 0..5（R 通道），按 EXIF 定义逐个核对转正后的排列 */
    uint8_t src[6 * 4];
    for (int i = 0; i < 6; i++) {
        src[i * 4] = (uint8_t)i;
        src[i * 4 + 1] = src[i * 4 + 2] = 0;
        src[i * 4 + 3] = 255;
    }
    /* 源：0 1 2 / 3 4 5 */
    static const struct {
        int o, w, h;
        uint8_t want[6];
    } T[] = {
        { 1, 3, 2, { 0, 1, 2, 3, 4, 5 } }, { 2, 3, 2, { 2, 1, 0, 5, 4, 3 } }, { 3, 3, 2, { 5, 4, 3, 2, 1, 0 } },
        { 4, 3, 2, { 3, 4, 5, 0, 1, 2 } }, { 5, 2, 3, { 0, 3, 1, 4, 2, 5 } }, { 6, 2, 3, { 3, 0, 4, 1, 5, 2 } },
        { 7, 2, 3, { 5, 2, 4, 1, 3, 0 } }, { 8, 2, 3, { 2, 5, 1, 4, 0, 3 } }, { 9, 3, 2, { 0, 1, 2, 3, 4, 5 } },
    };
    for (size_t t = 0; t < sizeof T / sizeof T[0]; t++) {
        int w = 0, h = 0;
        uint8_t *d = plat_image_orient(src, 3, 2, T[t].o, &w, &h);
        CHECK(d != NULL);
        if (!d) continue;
        CHECK(w == T[t].w && h == T[t].h);
        bool ok = true;
        for (int i = 0; i < 6; i++) ok = ok && d[i * 4] == T[t].want[i] && d[i * 4 + 3] == 255;
        if (!ok) fprintf(stderr, "    方向 %d 排列不对\n", T[t].o);
        CHECK(ok);
        free(d);
    }
    CHECK(plat_image_orient_swaps(6) && plat_image_orient_swaps(8) && !plat_image_orient_swaps(3) && !plat_image_orient_swaps(1));
    int w, h;
    CHECK(plat_image_orient(NULL, 3, 2, 6, &w, &h) == NULL);
}

void test_image_unpremultiply(void) {
    uint8_t p[] = { 128, 0, 64, 128, 10, 20, 30, 0, 200, 100, 50, 255, 255, 255, 255, 1 };
    plat_image_unpremultiply(p, 4);
    CHECK(p[0] == 255 && p[1] == 0 && p[2] == 128 && p[3] == 128); /* 128/128 → 255，64/128 → 128 */
    CHECK(p[4] == 0 && p[5] == 0 && p[6] == 0 && p[7] == 0);       /* 全透明：颜色清零 */
    CHECK(p[8] == 200 && p[9] == 100 && p[10] == 50);              /* 不透明不动 */
    CHECK(p[12] == 255 && p[13] == 255);                           /* 溢出截到 255 */
}

/* ---------------- 平台解码器 ---------------- */

void test_image_decode_jpeg_orientation(void) {
    plat_image img;
    /* 存储 32×16（左上红、右上绿、左下蓝、右下白），EXIF 方向 6：显示为 16×32，左上蓝、右上红、左下白、右下绿 */
    CHECK(decode("orient6.jpg", 0, &img) == PLAT_IMG_OK);
    CHECK(img.w == 16 && img.h == 32);
    CHECK(near_px(&img, 3, 4, 0, 0, 255, 255, 48));
    CHECK(near_px(&img, 12, 4, 255, 0, 0, 255, 48));
    CHECK(near_px(&img, 3, 27, 255, 255, 255, 255, 48));
    CHECK(near_px(&img, 12, 27, 0, 255, 0, 255, 48));
    plat_image_free(&img);
    CHECK(img.rgba == NULL && img.w == 0);
    /* 缩到最长边 8：4×8，象限仍在原处 */
    CHECK(decode("orient6.jpg", 8, &img) == PLAT_IMG_OK);
    CHECK(img.w == 4 && img.h == 8);
    CHECK(near_px(&img, 0, 1, 0, 0, 255, 255, 64));
    CHECK(near_px(&img, 3, 1, 255, 0, 0, 255, 64));
    CHECK(near_px(&img, 0, 6, 255, 255, 255, 255, 64));
    CHECK(near_px(&img, 3, 6, 0, 255, 0, 255, 64));
    plat_image_free(&img);
}

/* 缩小不改变上下左右（Windows 上 WIC 的 Fant 等缩放器实测会上下颠倒，见 image_win32.c） */
void test_image_decode_scaled_upright(void) {
    plat_image img;
    /* face.png 64×64：上方渐变底 (40+2y, 120+x, 200)，下方中间浅色身体 (255,236,210) */
    CHECK(decode("face.png", 16, &img) == PLAT_IMG_OK);
    CHECK(img.w == 16 && img.h == 16);
    CHECK(near_px(&img, 8, 0, 44, 154, 200, 255, 40));
    CHECK(near_px(&img, 8, 15, 255, 236, 210, 255, 40));
    plat_image_free(&img);
    CHECK(decode("photo.heic", 8, &img) == PLAT_IMG_OK || img.rgba == NULL);
    if (img.rgba) {
        CHECK(img.w == 8 && img.h == 4);
        CHECK(near_px(&img, 1, 2, 255, 0, 0, 255, 64) && near_px(&img, 6, 2, 0, 0, 255, 255, 64));
    }
    plat_image_free(&img);
}

void test_image_decode_png_alpha(void) {
    plat_image img;
    CHECK(decode("alpha.png", 0, &img) == PLAT_IMG_OK);
    CHECK(img.w == 8 && img.h == 8);
    CHECK(near_px(&img, 1, 4, 0, 0, 0, 0, 0));        /* 全透明 */
    CHECK(near_px(&img, 6, 4, 255, 0, 0, 128, 3));    /* 直通 alpha：红色保持 255，不是预乘后的 128 */
    plat_image_free(&img);
}

void test_image_decode_formats(void) {
    plat_image img;
    /* GIF 两帧（红、蓝）：第一阶段只解第一帧 */
    CHECK(decode("anim.gif", 0, &img) == PLAT_IMG_OK);
    CHECK(img.w == 8 && img.h == 8);
    CHECK(near_px(&img, 4, 4, 255, 0, 0, 255, 8));
    plat_image_free(&img);
    /* HEIC、WebP：macOS 一定能解；Windows 依赖系统扩展，没装时必须明确返回“不支持”（界面显示占位） */
    static const struct { const char *name; int r1, g1, b1, r2, g2, b2; } F[] = {
        { "photo.heic", 255, 0, 0, 0, 0, 255 },
        { "photo.webp", 0, 255, 0, 0, 0, 255 },
    };
    for (size_t i = 0; i < sizeof F / sizeof F[0]; i++) {
        int rc = decode(F[i].name, 0, &img);
#ifdef _WIN32
        printf("    %s：%s\n", F[i].name, rc == PLAT_IMG_OK ? "已解码" : rc == PLAT_IMG_UNSUPPORTED ? "系统缺解码扩展（不支持）" : "其他错误");
        CHECK(rc == PLAT_IMG_OK || rc == PLAT_IMG_UNSUPPORTED);
#else
        CHECK(rc == PLAT_IMG_OK);
#endif
        if (rc == PLAT_IMG_OK) {
            CHECK(img.w == 16 && img.h == 8);
            CHECK(near_px(&img, 2, 4, F[i].r1, F[i].g1, F[i].b1, 255, 48));
            CHECK(near_px(&img, 13, 4, F[i].r2, F[i].g2, F[i].b2, 255, 48));
        } else {
            CHECK(img.rgba == NULL);
        }
        plat_image_free(&img);
    }
}

void test_image_decode_errors(void) {
    plat_image img;
    /* IDAT 数据与 CRC 都坏的 PNG：ImageIO 报错；WIC 的 PNG 解码器不校验、照样给出（全透明）像素——
     * Windows CI 实测（2026-12-07），界面上是一张透明图而不是占位，作为已知限制记在证据里 */
    int rc = decode("corrupt.png", 0, &img);
#ifdef _WIN32
    printf("    corrupt.png：%s\n", rc == PLAT_IMG_OK ? "WIC 宽松解码成功" : rc == PLAT_IMG_CORRUPT ? "损坏" : "其他");
    CHECK(rc == PLAT_IMG_CORRUPT || rc == PLAT_IMG_OK);
#else
    CHECK(rc == PLAT_IMG_CORRUPT);
    CHECK(img.rgba == NULL && img.w == 0);
#endif
    plat_image_free(&img);
    /* 截断在 IHDR 里的 PNG：两端都不能当成功（ImageIO 损坏，WIC 认不出格式 → 不支持），界面都是占位 */
    rc = decode("truncated.png", 0, &img);
#ifdef _WIN32
    CHECK(rc == PLAT_IMG_UNSUPPORTED || rc == PLAT_IMG_CORRUPT);
#else
    CHECK(rc == PLAT_IMG_CORRUPT);
#endif
    CHECK(img.rgba == NULL);
    CHECK(decode("garbage.bin", 0, &img) == PLAT_IMG_UNSUPPORTED);
    CHECK(decode("no-such-file.png", 0, &img) == PLAT_IMG_IO);
    CHECK(plat_image_decode_file(NULL, 0, &img) == PLAT_IMG_IO);
    CHECK(plat_image_decode_file("", 0, &img) == PLAT_IMG_IO);
    printf("    解码后端：%s\n", plat_image_backend());
}

void test_image_core_decoder(void) {
    char p[1200];
    cc_image_pixels px;
    sample("orient6.jpg", p, sizeof p);
    CHECK(plat_image_core_decoder(NULL, p, 16, &px) == CC_IMAGE_OK);
    CHECK(px.w == 8 && px.h == 16 && px.rgba);
    free(px.rgba);
    sample("truncated.png", p, sizeof p);
    int rc = plat_image_core_decoder(NULL, p, 0, &px);
    CHECK((rc == CC_IMAGE_CORRUPT || rc == CC_IMAGE_UNSUPPORTED) && !px.rgba);
#ifndef _WIN32
    sample("corrupt.png", p, sizeof p);
    CHECK(plat_image_core_decoder(NULL, p, 0, &px) == CC_IMAGE_CORRUPT && !px.rgba);
#endif
    sample("garbage.bin", p, sizeof p);
    CHECK(plat_image_core_decoder(NULL, p, 0, &px) == CC_IMAGE_UNSUPPORTED);
    sample("missing.png", p, sizeof p);
    CHECK(plat_image_core_decoder(NULL, p, 0, &px) == CC_IMAGE_FAILED);
}

/* 多线程同时解码（核心有 3 个图片线程；Windows 每次调用各自初始化 COM） */
typedef struct {
    int ok, bad;
} dec_ctx;

static void dec_thread(void *p) {
    dec_ctx *c = (dec_ctx *)p;
    for (int i = 0; i < 15; i++) {
        plat_image img;
        const char *name = i % 3 == 0 ? "orient6.jpg" : i % 3 == 1 ? "alpha.png" : "anim.gif";
        int rc = decode(name, i % 2 ? 8 : 0, &img);
        bool good = rc == PLAT_IMG_OK && img.rgba && img.w > 0;
        if (good && i % 3 == 0) good = i % 2 ? (img.w == 4 && img.h == 8) : (img.w == 16 && img.h == 32);
        if (good) c->ok++;
        else c->bad++;
        plat_image_free(&img);
    }
}

void test_image_decode_threads(void) {
    cc_thread th[4];
    dec_ctx ctx[4];
    memset(ctx, 0, sizeof ctx);
    int started = 0;
    for (int i = 0; i < 4; i++)
        if (cc_thread_start(&th[i], dec_thread, &ctx[i]) == 0) started++;
        else break;
    CHECK(started == 4);
    for (int i = 0; i < started; i++) cc_thread_join(&th[i]);
    int ok = 0, bad = 0;
    for (int i = 0; i < started; i++) {
        ok += ctx[i].ok;
        bad += ctx[i].bad;
    }
    CHECK(ok == started * 15 && bad == 0);
}

/* ---------------- 纹理 LRU ---------------- */

static int destroyed[64], ndestroyed;
static void rec_destroy(void *user, uintptr_t tex) {
    (void)user;
    if (ndestroyed < 64) destroyed[ndestroyed++] = (int)tex;
}
static bool was_destroyed(int tex) {
    for (int i = 0; i < ndestroyed; i++)
        if (destroyed[i] == tex) return true;
    return false;
}

void test_imglru_budget(void) {
    ndestroyed = 0;
    imglru l;
    imglru_init(&l, 3 * 400, rec_destroy, NULL); /* 10×10 RGBA = 400 字节：预算放得下 3 张 */
    const char *keys[] = { "a", "b", "c", "d" };
    for (int i = 0; i < 3; i++) {
        imglru_next_frame(&l);
        imglru_ent *e = imglru_add(&l, keys[i], (uint64_t)(i + 1));
        CHECK(e && e->state == IMGLRU_LOADING && e->req == (uint64_t)(i + 1));
        imglru_set_ready(&l, e, (uintptr_t)(100 + i), 10, 10);
        CHECK(imglru_evict(&l) == 0);
    }
    CHECK(l.bytes == 1200 && l.uploaded == 3);
    CHECK(imglru_add(&l, "a", 99) == imglru_find(&l, "a")); /* 已存在：不重复建 */
    imglru_next_frame(&l);
    imglru_touch(&l, imglru_find(&l, "a")); /* 用 a：b 变成最久没用 */
    imglru_next_frame(&l);
    imglru_ent *d = imglru_add(&l, "d", 4);
    imglru_set_ready(&l, d, 103, 10, 10);
    CHECK(imglru_evict(&l) == 1);
    CHECK(was_destroyed(101) && !was_destroyed(100) && !was_destroyed(102) && !was_destroyed(103));
    CHECK(imglru_find(&l, "b") == NULL && l.bytes == 1200 && l.evicted == 1);
    /* 本帧用到的不淘汰：全部在用时允许暂时超出预算 */
    imglru_next_frame(&l);
    imglru_touch(&l, imglru_find(&l, "a"));
    imglru_touch(&l, imglru_find(&l, "c"));
    imglru_touch(&l, imglru_find(&l, "d"));
    imglru_ent *e = imglru_add(&l, "e", 5);
    imglru_set_ready(&l, e, 104, 10, 10);
    CHECK(imglru_evict(&l) == 0 && l.bytes == 1600);
    imglru_next_frame(&l); /* 下一帧只用 e：其余按最近使用淘汰到预算内 */
    imglru_touch(&l, imglru_find(&l, "e"));
    CHECK(imglru_evict(&l) == 1);
    CHECK(l.bytes == 1200);
    /* 加载中与失败的不占预算、不被预算淘汰 */
    imglru_ent *f = imglru_add(&l, "f", 6);
    CHECK(f->state == IMGLRU_LOADING);
    imglru_ent *g = imglru_add(&l, "g", 7);
    imglru_set_failed(&l, g, 4, true, 10.0);
    CHECK(l.bytes == 1200);
    /* 清空：销毁全部纹理 */
    int before = ndestroyed;
    imglru_clear(&l);
    CHECK(l.n == 0 && l.bytes == 0 && ndestroyed == before + 3);
    imglru_free(&l);
}

void test_imglru_failures(void) {
    ndestroyed = 0;
    imglru l;
    imglru_init(&l, 1 << 20, rec_destroy, NULL);
    imglru_ent *e = imglru_add(&l, "net", 1);
    imglru_set_failed(&l, e, 4, true, 100.0);
    CHECK(e->state == IMGLRU_FAILED && e->req == 0);
    CHECK(!imglru_should_retry(&l, e, 110.0));
    CHECK(imglru_should_retry(&l, e, 130.0)); /* 30 秒后可重试 */
    imglru_ent *n = imglru_add(&l, "none", 2);
    imglru_set_failed(&l, n, 1, false, 100.0); /* 没有头像：不重试 */
    CHECK(!imglru_should_retry(&l, n, 1000.0));
    imglru_ent *z = imglru_add(&l, "zero", 3);
    imglru_set_ready(&l, z, 0, 10, 10); /* 上传失败（纹理 0）：失败、不重试 */
    CHECK(z->state == IMGLRU_FAILED && !z->retryable && l.bytes == 0);
    /* 就绪后又收到失败：纹理销毁 */
    imglru_ent *r = imglru_add(&l, "r", 4);
    imglru_set_ready(&l, r, 77, 2, 2);
    CHECK(l.bytes == 16);
    imglru_set_failed(&l, r, 4, true, 0);
    CHECK(was_destroyed(77) && l.bytes == 0);
    /* 条目上限：先丢最久没用的失败条目，加载中的不丢 */
    imglru_clear(&l);
    l.max_entries = 3;
    imglru_ent *a = imglru_add(&l, "a", 1);
    imglru_set_failed(&l, a, 1, false, 0);
    imglru_next_frame(&l);
    imglru_add(&l, "b", 2); /* 加载中 */
    imglru_next_frame(&l);
    imglru_ent *c = imglru_add(&l, "c", 3);
    imglru_set_ready(&l, c, 55, 1, 1);
    imglru_next_frame(&l);
    CHECK(imglru_add(&l, "d", 4) != NULL);
    CHECK(imglru_find(&l, "a") == NULL && imglru_find(&l, "b") && imglru_find(&l, "c") && imglru_find(&l, "d"));
    imglru_next_frame(&l);
    CHECK(imglru_add(&l, "e", 5) != NULL); /* 没有失败条目了：丢最久没用的就绪条目 c */
    CHECK(imglru_find(&l, "c") == NULL && was_destroyed(55) && imglru_find(&l, "b"));
    /* remove：就绪的先销毁纹理 */
    imglru_ent *e2 = imglru_find(&l, "e");
    imglru_set_ready(&l, e2, 66, 1, 1);
    imglru_remove(&l, e2);
    CHECK(was_destroyed(66) && imglru_find(&l, "e") == NULL && l.bytes == 0);
    /* 条目上限不动本帧在用的：都在用时允许暂时超出 */
    imglru_clear(&l);
    l.max_entries = 2;
    imglru_next_frame(&l);
    imglru_set_ready(&l, imglru_add(&l, "p", 1), 81, 1, 1);
    imglru_set_failed(&l, imglru_add(&l, "q", 2), 4, true, 0);
    CHECK(imglru_add(&l, "r", 3) != NULL);
    CHECK(l.n == 3 && imglru_find(&l, "p") && imglru_find(&l, "q") && !was_destroyed(81));
    imglru_free(&l);
}

/* 二维码保存为 PNG（1 位灰度、存储块 zlib）：系统解码器能读，且每个像素与模块矩阵一致（四周 4 模块静区、每模块 8 像素） */
void test_qr_png_save(void) {
    char dir[1024] = ".", path[1200];
    chatly_exe_dir(dir, sizeof dir);
    snprintf(path, sizeof path, "%s" SEP "qr_png_test.png", dir);
    const char *text = "https://chatly.example/g/AbCdEf0123456789?x=\xE4\xB8\xAD";
    CHECK(ui_qr_png_save(text, path));
    uint8_t mods[CC_QR_MATRIX_MAX];
    int n = 0;
    CHECK(cc_qr_matrix(text, mods, sizeof mods, &n) == 0 && n > 0);
    plat_image img = { 0 };
    CHECK(plat_image_decode_file(path, 4096, &img) == PLAT_IMG_OK);
    CHECK(img.w == (n + 8) * 8 && img.h == img.w);
    int bad = 0;
    for (int y = 0; y < img.h && !bad; y += 3)
        for (int x = 0; x < img.w; x += 3) {
            int mx = x / 8 - 4, my = y / 8 - 4;
            bool black = mx >= 0 && my >= 0 && mx < n && my < n && mods[my * n + mx];
            const uint8_t *p = img.rgba + ((size_t)y * img.w + x) * 4;
            if ((black ? p[0] > 40 : p[0] < 215) || p[3] != 255) { bad++; break; }
        }
    CHECK(bad == 0);
    plat_image_free(&img);
    remove(path);
    /* 过长内容编不进二维码：不写文件 */
    char *big = malloc(9000);
    if (big) {
        memset(big, 'a', 8999);
        big[8999] = 0;
        CHECK(!ui_qr_png_save(big, path));
        free(big);
    }
    CHECK(!ui_qr_png_save("x", ""));
    uint8_t *none = NULL;
    CHECK(ui_qr_png_encode(NULL, 5, 8, &none) == 0 && ui_qr_png_encode(mods, 0, 8, &none) == 0);
}
