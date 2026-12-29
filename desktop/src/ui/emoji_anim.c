/* 大表情动画播放（022 T096），说明见 emoji_anim.h / emoji_anim_logic.h。 */
#include "emoji_anim.h"

#include "assets.h"
#include "emoji_anim_logic.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct {
    char dir[1024];
    ea_info info[EA_MAX];
    int n;
    ea_cache cache;
    cui_ctx *ui;            /* 纹理所属 ctx */
    bool disabled;
    int fps_cap;
    cui_rect last_dst;
    uint64_t drawn_at;
    int drawn_frames;
} G;

static void destroy_tex(void *user, uintptr_t tex) {
    (void)user;
    if (G.ui && tex) cui_image_destroy(G.ui, (cui_texture)tex);
}

void emoji_anim_init(const char *assets_dir) {
    /* 新 ctx：旧 ctx 的纹理随旧 ctx 释放，这里只忘掉记录 */
    size_t budget = G.cache.budget ? G.cache.budget : EA_BUDGET_DEFAULT;
    bool disabled = G.disabled;
    int cap = G.fps_cap;
    memset(&G, 0, sizeof G);
    G.disabled = disabled;
    G.fps_cap = cap;
    const char *env = getenv("CHATLY_EMOJI_ANIM");
    if (env && strcmp(env, "0") == 0) G.disabled = true;
    ea_cache_init(&G.cache, budget, destroy_tex, NULL);
    snprintf(G.dir, sizeof G.dir, "%s", assets_dir ? assets_dir : "assets");
    char path[1200];
    snprintf(path, sizeof path, "%s/emoji_anim/index.txt", G.dir);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    char buf[16384];
    size_t len = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[len] = 0;
    int n = ea_parse_index(buf, G.info, EA_MAX);
    G.n = n > 0 ? n : 0;
}

void emoji_anim_set_fps_cap(int fps) { G.fps_cap = fps > 0 ? fps : 0; }

void emoji_anim_shutdown(cui_ctx *ui) {
    if (ui) G.ui = ui;
    ea_cache_clear(&G.cache);
}

void emoji_anim_begin(cui_ctx *ui, double now, bool window_active) {
    G.ui = ui;
    bool more = ea_cache_begin(&G.cache, now, window_active && !G.disabled);
    /* 上一帧画了动画、窗口激活：到下一帧画面变化时再要一帧（离屏、失焦时不唤醒，空闲不耗电） */
    if (more) {
        int fps = G.n ? G.info[0].fps : 24;
        if (G.fps_cap > 0 && fps > G.fps_cap) fps = G.fps_cap;   /* 软件渲染：降到上限，每秒光栅次数减半 */
        cui_request_wakeup(ui, (float)ea_next_change(&G.cache, fps));
    }
}

static int find(const char *utf8) {
    if (!utf8 || !G.n) return -1;
    char key[32];
    assets_emoji_key(utf8, key, sizeof key);
    return ea_find(G.info, G.n, key);
}

bool emoji_anim_has(const char *utf8) { return find(utf8) >= 0; }

bool emoji_anim_draw(cui_ctx *ui, const char *utf8, cui_rect dst, cui_color tint) {
    if (G.disabled) return false;
    int i = find(utf8);
    if (i < 0) return false;
    G.ui = ui;
    const ea_info *in = &G.info[i];
    ea_slot *s = ea_cache_get(&G.cache, i);
    if (!s) {
        int aw, ah;
        ea_atlas_size(in, &aw, &ah);
        size_t bytes = (size_t)aw * (size_t)ah * 4;
        if (!ea_cache_admit(&G.cache, bytes)) return false;
        char path[1200];
        snprintf(path, sizeof path, "%s/emoji_anim/%s.png", G.dir, in->key);
        int w = 0, h = 0;
        cui_texture t = cui_image_load(ui, path, &w, &h);
        if (t && (w != aw || h != ah)) {   /* 与清单不符：不用，避免取错帧 */
            cui_image_destroy(ui, t);
            t = 0;
        }
        s = ea_cache_put(&G.cache, i, (uintptr_t)t, bytes);
        if (!s) {
            if (t) cui_image_destroy(ui, t);
            return false;
        }
    }
    if (!s->tex) return false;
    float uv[4];
    ea_frame_uv(in, ea_frame_at(in, G.cache.clock), uv);
    cui_draw_image(ui, (cui_texture)s->tex, dst, (cui_rect){ uv[0], uv[1], uv[2], uv[3] }, CUI_CORNERS(0), tint);
    G.cache.drawn = true;
    G.last_dst = dst;
    if (G.drawn_at != G.cache.frame) {
        G.drawn_at = G.cache.frame;
        G.drawn_frames++;
    }
    return true;
}

void emoji_anim_set_enabled(bool on) { G.disabled = !on; }
bool emoji_anim_enabled(void) { return !G.disabled; }

void emoji_anim_get_stats(emoji_anim_stats *out) {
    memset(out, 0, sizeof *out);
    out->entries = G.n;
    for (int i = 0; i < G.cache.n; i++)
        if (G.cache.s[i].tex) out->loaded_slots++;
    out->bytes = G.cache.bytes;
    out->budget = G.cache.budget;
    out->evicted = G.cache.evicted;
    out->loaded = G.cache.loaded;
    out->clock = G.cache.clock;
    out->last_dst = G.last_dst;
    out->drawn_frames = G.drawn_frames;
}

void emoji_anim_set_budget(size_t bytes) { G.cache.budget = bytes; }
