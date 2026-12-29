/* 大表情动画纯逻辑（022 T096），说明见 emoji_anim_logic.h。 */
#include "emoji_anim_logic.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char EA_HEADER[] = "# chatly-emoji-anim 1";

int ea_parse_index(const char *text, ea_info *out, int cap) {
    if (!text || strncmp(text, EA_HEADER, sizeof EA_HEADER - 1) != 0) return -1;
    const char *p = text + sizeof EA_HEADER - 1;
    if (*p == '\r') p++;
    if (*p != '\n' && *p) return -1;
    int n = 0;
    while (*p && n < cap) {
        while (*p == '\n' || *p == '\r') p++;
        if (!*p) break;
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        char line[128];
        if (len < sizeof line) {
            memcpy(line, p, len);
            line[len] = 0;
            ea_info in;
            char key[64];
            char extra;
            memset(&in, 0, sizeof in);
            int got = sscanf(line, "%63s %d %d %d %d %d %c", key, &in.frames, &in.cols, &in.cell, &in.size, &in.fps, &extra);
            /* 合法：6 个字段、码点只含 [0-9a-f-]、数值在合理范围、帧在格内 */
            bool ok = got == 6 && strlen(key) < EA_KEY && in.frames > 0 && in.frames <= 1024 && in.cols > 0 && in.cols <= 64 &&
                      in.size > 0 && in.cell >= in.size && in.cell <= 512 && (in.cell - in.size) % 2 == 0 && in.fps > 0 && in.fps <= 60;
            for (const char *k = key; ok && *k; k++) ok = (*k >= '0' && *k <= '9') || (*k >= 'a' && *k <= 'f') || *k == '-';
            if (ok && ea_find(out, n, key) < 0) {
                snprintf(in.key, sizeof in.key, "%s", key);
                out[n++] = in;
            }
        }
        if (!eol) break;
        p = eol + 1;
    }
    return n;
}

int ea_find(const ea_info *list, int n, const char *key) {
    if (!key) return -1;
    for (int i = 0; i < n; i++)
        if (strcmp(list[i].key, key) == 0) return i;
    return -1;
}

void ea_atlas_size(const ea_info *in, int *w, int *h) {
    int cols = in->frames < in->cols ? in->frames : in->cols;
    int rows = (in->frames + in->cols - 1) / in->cols;
    *w = cols * in->cell;
    *h = rows * in->cell;
}

int ea_frame_at(const ea_info *in, double t) {
    if (!(t > 0) || in->frames <= 0) return 0;
    double f = floor(t * in->fps);
    return (int)fmod(f, (double)in->frames);
}

void ea_frame_uv(const ea_info *in, int frame, float uv[4]) {
    int w, h;
    ea_atlas_size(in, &w, &h);
    if (frame < 0 || frame >= in->frames) frame = 0;
    int pad = (in->cell - in->size) / 2;
    int x = (frame % in->cols) * in->cell + pad, y = (frame / in->cols) * in->cell + pad;
    uv[0] = (float)x / (float)w;
    uv[1] = (float)y / (float)h;
    uv[2] = (float)in->size / (float)w;
    uv[3] = (float)in->size / (float)h;
}

void ea_cache_init(ea_cache *c, size_t budget, void (*destroy)(void *user, uintptr_t tex), void *user) {
    memset(c, 0, sizeof *c);
    c->budget = budget;
    c->destroy = destroy;
    c->user = user;
}

static void drop(ea_cache *c, int i) {
    ea_slot *s = &c->s[i];
    if (s->tex && c->destroy) c->destroy(c->user, s->tex);
    c->bytes -= s->bytes;
    if (s->tex) c->evicted++;
    c->s[i] = c->s[--c->n];
}

void ea_cache_clear(ea_cache *c) {
    while (c->n) drop(c, c->n - 1);
}

bool ea_cache_begin(ea_cache *c, double now, bool active) {
    double dt = c->frame ? now - c->now : 0;
    if (dt < 0) dt = 0;
    if (dt > EA_MAX_DT) dt = EA_MAX_DT;
    c->drawn_prev = c->drawn;
    c->drawn = false;
    if (active && c->drawn_prev) c->clock += dt;
    c->frame++;
    c->now = now;
    c->loads = 0;
    for (int i = c->n - 1; i >= 0; i--)   /* 闲置释放（失败标记也一并忘掉，资源可能已修复） */
        if (now - c->s[i].last_time > EA_IDLE_S) drop(c, i);
    return active && c->drawn_prev;
}

ea_slot *ea_cache_get(ea_cache *c, int info) {
    for (int i = 0; i < c->n; i++)
        if (c->s[i].info == info) {
            c->s[i].last_frame = c->frame;
            c->s[i].last_time = c->now;
            return &c->s[i];
        }
    return NULL;
}

bool ea_cache_admit(ea_cache *c, size_t bytes) {
    if (c->loads >= EA_LOADS_PER_FRAME || c->n >= EA_MAX || bytes > c->budget) return false;
    while (c->bytes + bytes > c->budget) {
        int victim = -1;
        for (int i = 0; i < c->n; i++) {
            const ea_slot *s = &c->s[i];
            if (!s->tex || s->last_frame + 1 >= c->frame) continue;   /* 本帧或上一帧用过：不淘汰 */
            if (victim < 0 || s->last_frame < c->s[victim].last_frame) victim = i;
        }
        if (victim < 0) return false;
        drop(c, victim);
    }
    return true;
}

ea_slot *ea_cache_put(ea_cache *c, int info, uintptr_t tex, size_t bytes) {
    if (c->n >= EA_MAX) return NULL;
    ea_slot *s = &c->s[c->n++];
    s->info = info;
    s->tex = tex;
    s->bytes = tex ? bytes : 0;
    s->last_frame = c->frame;
    s->last_time = c->now;
    c->bytes += s->bytes;
    c->loads++;
    if (tex) c->loaded++;
    return s;
}

double ea_next_change(const ea_cache *c, int fps) {
    if (fps <= 0) return 1;
    double step = 1.0 / fps;
    double rem = step - fmod(c->clock, step);
    return rem < 0.002 ? step : rem;
}
