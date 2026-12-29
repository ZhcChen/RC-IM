/* 大表情动画（022 T096）纯逻辑：不依赖 CUI，ui_tests 直接测。emoji_anim.c 用它管理帧图集纹理。
 *
 * 资源（desktop/tools/render_emoji_anim.mjs 构建期预渲染，D31）：assets/emoji_anim/<码点>.png 为网格帧图集，
 * index.txt 每行 "<码点> <帧数> <列数> <格边长> <帧边长> <帧率>"。帧在格内居中，格间留白透明（双线性采样不串帧）。
 *
 * 播放：所有同一表情的实例共用一个时钟，帧号 = floor(t × 帧率) mod 帧数；时钟只在窗口激活、且上一帧确实画了动画时前进，
 * 离屏（没画）与失焦时停住。纹理按字节预算做 LRU：本帧或上一帧用过的不淘汰；装不下时不加载（调用方画静态图），
 * 闲置超过 EA_IDLE_S 秒的直接释放；每帧最多加载 EA_LOADS_PER_FRAME 个，避免滚动时一帧解码过多卡顿。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    EA_MAX = 96,               /* 资源条目上限（当前 73 个） */
    EA_KEY = 24,
    EA_LOADS_PER_FRAME = 2,
};
#define EA_BUDGET_DEFAULT ((size_t)40 << 20) /* 纹理字节预算（RGBA8，w×h×4） */
#define EA_IDLE_S 20.0                       /* 闲置多久释放 */
#define EA_MAX_DT 0.25                       /* 单帧时钟最多前进（休眠唤醒后不跳很多帧） */

typedef struct {
    char key[EA_KEY];
    int frames, cols, cell, size, fps;
} ea_info;

/* 解析 index.txt：首行须为 "# chatly-emoji-anim 1"；非法行跳过。返回条目数（≤ cap），首行不对返回 -1。 */
int ea_parse_index(const char *text, ea_info *out, int cap);
/* 按码点找条目，没有返回 -1 */
int ea_find(const ea_info *list, int n, const char *key);
/* 图集应有的像素尺寸 */
void ea_atlas_size(const ea_info *in, int *w, int *h);
/* 时刻 t（秒，≥0）的帧号 */
int ea_frame_at(const ea_info *in, double t);
/* 第 frame 帧在图集里的归一化 UV（x, y, w, h） */
void ea_frame_uv(const ea_info *in, int frame, float uv[4]);

/* ---- 纹理缓存 ---- */
typedef struct {
    int info;              /* 条目下标；-1 空槽 */
    uintptr_t tex;         /* 0：加载失败（不再重试） */
    size_t bytes;
    uint64_t last_frame;
    double last_time;
} ea_slot;

typedef struct {
    ea_slot s[EA_MAX];
    int n;
    size_t bytes, budget;
    uint64_t frame;
    double now;
    int loads;             /* 本帧已加载个数 */
    double clock;          /* 播放时钟（秒） */
    bool drawn_prev, drawn;/* 上一帧 / 本帧是否画了动画 */
    void (*destroy)(void *user, uintptr_t tex);
    void *user;
    size_t evicted, loaded; /* 统计 */
} ea_cache;

void ea_cache_init(ea_cache *c, size_t budget, void (*destroy)(void *user, uintptr_t tex), void *user);
/* 释放全部纹理 */
void ea_cache_clear(ea_cache *c);
/* 新的一帧：帧号加一；激活且上一帧画过动画时推进时钟；释放闲置条目。返回是否需要按帧率继续唤醒。 */
bool ea_cache_begin(ea_cache *c, double now, bool active);
/* 已加载的槽（含失败的），没有返回 NULL；找到即记为本帧用过 */
ea_slot *ea_cache_get(ea_cache *c, int info);
/* 能否再加载 bytes 字节：本帧加载数未满；超预算时先按 LRU 淘汰本帧与上一帧都没用的。 */
bool ea_cache_admit(ea_cache *c, size_t bytes);
/* 记录加载结果（tex 为 0 表示失败，之后不再重试）；槽满返回 NULL */
ea_slot *ea_cache_put(ea_cache *c, int info, uintptr_t tex, size_t bytes);
/* 下一次内容变化前的秒数（用于唤醒） */
double ea_next_change(const ea_cache *c, int fps);
