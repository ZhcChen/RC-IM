/* 022 T096 单测：大表情动画纯逻辑（清单解析、帧号与 UV、播放时钟暂停、纹理预算 LRU、每帧加载上限、闲置释放），
 * 以及仓库里随包的帧图集与清单一致（每个面板表情都有动画、图集尺寸与清单相符）。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "paths.h"
#include "platform/image.h"
#include "theme/v4_emoji.h"
#include "ui/emoji_anim_logic.h"
#include "ui_check.h"

static const char *IDX =
    "# chatly-emoji-anim 1\n"
    "1f600 149 16 102 96 24\n"
    "1f602 22 16 102 96 24\r\n"
    "bad line\n"
    "1F600 1 1 10 10 24\n"            /* 大写：非法 */
    "1f44d 0 16 102 96 24\n"          /* 帧数 0 */
    "1f44e 10 16 90 96 24\n"          /* 格比帧小 */
    "1f44f 10 16 101 96 24\n"         /* 留白不对称 */
    "1f600 3 3 12 10 24\n"            /* 重复：保留第一条 */
    "2764 1 16 102 96 24 extra\n"     /* 多余字段 */
    "1f525 3 2 12 10 30";             /* 末行无换行 */

void test_emoji_anim_index(void) {
    ea_info in[8];
    int n = ea_parse_index(IDX, in, 8);
    CHECK(n == 3);
    CHECK_STR(in[0].key, "1f600");
    CHECK(in[0].frames == 149 && in[0].cols == 16 && in[0].cell == 102 && in[0].size == 96 && in[0].fps == 24);
    CHECK_STR(in[1].key, "1f602");
    CHECK_STR(in[2].key, "1f525");
    CHECK(in[2].fps == 30);
    CHECK(ea_find(in, n, "1f602") == 1 && ea_find(in, n, "2764") == -1 && ea_find(in, n, NULL) == -1);
    CHECK(ea_parse_index("# chatly-emoji-anim 2\n1f600 1 1 10 10 24\n", in, 8) == -1);
    CHECK(ea_parse_index("1f600 1 1 10 10 24\n", in, 8) == -1);
    CHECK(ea_parse_index(NULL, in, 8) == -1);
    CHECK(ea_parse_index("# chatly-emoji-anim 1", in, 8) == 0);
    CHECK(ea_parse_index(IDX, in, 1) == 1);   /* 容量上限 */
}

void test_emoji_anim_frames(void) {
    ea_info in = { "1f600", 149, 16, 102, 96, 24 };
    int w, h;
    ea_atlas_size(&in, &w, &h);
    CHECK(w == 16 * 102 && h == 10 * 102);
    ea_info one = { "x", 5, 16, 12, 10, 24 };
    ea_atlas_size(&one, &w, &h);
    CHECK(w == 5 * 12 && h == 12);   /* 不满一行：只占实际列数 */
    CHECK(ea_frame_at(&in, 0) == 0 && ea_frame_at(&in, -1) == 0);
    CHECK(ea_frame_at(&in, 1.0 / 24 - 1e-6) == 0 && ea_frame_at(&in, 1.0 / 24 + 1e-6) == 1);
    CHECK(ea_frame_at(&in, 149.0 / 24 + 1e-6) == 0);   /* 循环 */
    CHECK(ea_frame_at(&in, 150.5 / 24) == 1);
    float uv[4];
    ea_frame_uv(&in, 17, uv);   /* 第 2 行第 2 列，格内留白 3 */
    CHECK(uv[0] == 105.0f / (float)(16 * 102) && uv[1] == 105.0f / (float)(10 * 102));
    CHECK(uv[2] == 96.0f / (float)(16 * 102) && uv[3] == 96.0f / (float)(10 * 102));
    ea_frame_uv(&in, 999, uv);   /* 越界按第 0 帧 */
    CHECK(uv[0] == 3.0f / (float)(16 * 102) && uv[1] == 3.0f / (float)(10 * 102));
}

static int g_destroyed[16], g_ndestroyed;
static void on_destroy(void *user, uintptr_t tex) {
    (void)user;
    if (g_ndestroyed < 16) g_destroyed[g_ndestroyed++] = (int)tex;
}

void test_emoji_anim_clock(void) {
    ea_cache c;
    ea_cache_init(&c, 1000, on_destroy, NULL);
    CHECK(!ea_cache_begin(&c, 10.0, true));   /* 上一帧没画：不推进、不唤醒 */
    CHECK(c.clock == 0);
    c.drawn = true;
    CHECK(ea_cache_begin(&c, 10.1, true));    /* 画过且激活：推进并要下一帧 */
    CHECK(c.clock > 0.099 && c.clock < 0.101);
    c.drawn = true;
    CHECK(!ea_cache_begin(&c, 10.2, false));  /* 失焦：停住 */
    CHECK(c.clock > 0.099 && c.clock < 0.101);
    CHECK(!ea_cache_begin(&c, 10.3, true));   /* 上一帧没画（离屏）：停住 */
    CHECK(c.clock > 0.099 && c.clock < 0.101);
    c.drawn = true;
    ea_cache_begin(&c, 20.0, true);            /* 长时间休眠：最多前进 EA_MAX_DT */
    CHECK(c.clock > 0.349 && c.clock < 0.351);
    c.drawn = true;
    ea_cache_begin(&c, 19.0, true);            /* 时间倒退：不前进 */
    CHECK(c.clock > 0.349 && c.clock < 0.351);
    c.clock = 0.01;
    CHECK(ea_next_change(&c, 24) > 1.0 / 24 - 0.0101 && ea_next_change(&c, 24) < 1.0 / 24 - 0.0099);
    c.clock = 1.0 / 24;
    CHECK(ea_next_change(&c, 24) > 0.04);
    CHECK(ea_next_change(&c, 0) == 1);
}

void test_emoji_anim_budget(void) {
    g_ndestroyed = 0;
    ea_cache c;
    ea_cache_init(&c, 1000, on_destroy, NULL);
    ea_cache_begin(&c, 1.0, true);
    CHECK(ea_cache_admit(&c, 400));
    ea_cache_put(&c, 0, 11, 400);
    CHECK(ea_cache_admit(&c, 400));
    ea_cache_put(&c, 1, 12, 400);
    CHECK(!ea_cache_admit(&c, 100));          /* 每帧最多加载 2 个 */
    CHECK(c.bytes == 800 && c.loaded == 2);
    ea_cache_begin(&c, 1.1, true);
    CHECK(ea_cache_get(&c, 0) && ea_cache_get(&c, 1));
    CHECK(!ea_cache_admit(&c, 400));          /* 超预算，且两个都是本帧用过的：不淘汰、不加载 */
    CHECK(g_ndestroyed == 0);
    CHECK(!ea_cache_admit(&c, 2000));         /* 单个就超预算 */
    ea_cache_begin(&c, 1.2, true);
    CHECK(ea_cache_get(&c, 1));
    CHECK(!ea_cache_admit(&c, 400));          /* 0 号上一帧用过：仍保留 */
    ea_cache_begin(&c, 1.3, true);
    CHECK(ea_cache_get(&c, 1));
    CHECK(ea_cache_admit(&c, 400));           /* 0 号两帧没用：淘汰 */
    CHECK(g_ndestroyed == 1 && g_destroyed[0] == 11 && c.evicted == 1);
    CHECK(!ea_cache_get(&c, 0) && c.bytes == 400);
    ea_cache_put(&c, 2, 0, 400);              /* 加载失败：记下，不占预算、不再加载 */
    ea_slot *s = ea_cache_get(&c, 2);
    CHECK(s && s->tex == 0 && c.bytes == 400);
    /* 闲置释放 */
    ea_cache_begin(&c, 1.3 + EA_IDLE_S + 0.5, true);
    CHECK(c.n == 0 && c.bytes == 0);
    CHECK(g_ndestroyed == 2 && g_destroyed[1] == 12);
    /* 清空 */
    ea_cache_put(&c, 3, 13, 10);
    ea_cache_clear(&c);
    CHECK(c.n == 0 && g_ndestroyed == 3 && g_destroyed[2] == 13);
}

/* 随包资源：清单与图集一致；每个面板表情都有动画 */
void test_emoji_anim_assets(void) {
    /* 资源目录：优先编译时的源码目录（本机构建），没有时用运行时的 assets/（交叉编译后在别的机器上跑，源码路径不存在）。
     * 两处都找不到算失败，不再静默跳过（Windows 上曾因此整个用例 0 个断言） */
    char root[1100] = "";
    char path[1200];
#ifdef CHATLY_TEST_ASSETS_DIR
    snprintf(root, sizeof root, "%s", CHATLY_TEST_ASSETS_DIR);
#endif
    FILE *f = NULL;
    if (root[0]) {
        snprintf(path, sizeof path, "%s/emoji_anim/index.txt", root);
        f = fopen(path, "rb");
    }
    if (!f) {
        chatly_assets_dir(root, sizeof root);
        snprintf(path, sizeof path, "%s/emoji_anim/index.txt", root);
        f = fopen(path, "rb");
    }
    CHECK(f != NULL);
    if (!f) return;
    static char buf[16384];
    size_t len = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[len] = 0;
    static ea_info in[EA_MAX];
    int n = ea_parse_index(buf, in, EA_MAX);
    CHECK(n == V4_EMOJI_COUNT);
    for (int i = 0; i < V4_EMOJI_COUNT; i++) {
        int k = ea_find(in, n, v4_emojis[i].asset);
        CHECK(k >= 0);
        if (k < 0) continue;
        snprintf(path, sizeof path, "%s/emoji_anim/%s.png", root, in[k].key);
        plat_image img;
        int st = plat_image_decode_file(path, 0, &img);
        CHECK(st == PLAT_IMG_OK);
        if (st != PLAT_IMG_OK) continue;
        int w, h;
        ea_atlas_size(&in[k], &w, &h);
        CHECK(img.w == w && img.h == h);
        /* 格间留白透明（左上角像素） */
        CHECK(img.rgba[3] == 0);
        plat_image_free(&img);
    }
}
