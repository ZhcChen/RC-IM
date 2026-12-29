/* 图片纹理的内存 LRU（022 T092）纯逻辑：不依赖 CUI，ui_tests 直接测。imgcache.c 用它管理已上传的纹理。
 *
 * 条目按缓存键（cc_image_key）索引，状态：加载中（已向核心请求）/ 就绪（有纹理）/ 失败。
 * 预算按就绪纹理的字节数（w*h*4）计：超出时按最近使用淘汰就绪条目并经回调销毁纹理，本帧用过的不淘汰
 * （否则同一帧里互相挤掉会反复上传）；全部条目都在本帧用到时允许暂时超出预算。
 * 失败条目：网络类失败（可重试）在 retry_s 秒后再次 get 时重新请求；没有、不支持、损坏不再重试（直到 imglru_clear）。
 * 条目总数也有上限（加载中的不计），超过时先丢最久没用的失败条目。只在界面线程使用。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { IMGLRU_LOADING = 1, IMGLRU_READY = 2, IMGLRU_FAILED = 3 };

typedef struct {
    char *key;
    int state;
    uintptr_t tex;      /* 就绪时的纹理 */
    int w, h;
    size_t bytes;       /* 就绪时 w*h*4 */
    uint64_t last_use;  /* 最近一次被 get 的帧号 */
    uint64_t req;       /* 加载中：核心请求号 */
    int fail_status;    /* 失败：CC_IMAGE_* */
    bool retryable;     /* 失败：可以重试 */
    double failed_at;
} imglru_ent;

typedef struct {
    imglru_ent *e;
    size_t n, cap;
    size_t *ht;         /* 开放寻址散列表（存下标 + 1，0 为空） */
    size_t hcap;
    bool ht_dirty;
    size_t bytes;       /* 就绪纹理总字节 */
    size_t budget;
    size_t max_entries;
    double retry_s;
    uint64_t frame;
    void (*destroy)(void *user, uintptr_t tex);
    void *user;
    /* 统计（测试与诊断） */
    size_t evicted, uploaded;
} imglru;

void imglru_init(imglru *l, size_t budget, void (*destroy)(void *user, uintptr_t tex), void *user);
/* 销毁全部纹理并释放 */
void imglru_free(imglru *l);
/* 销毁全部纹理、清空条目（退出登录、切换账号） */
void imglru_clear(imglru *l);

/* 下一帧开始：帧号加一 */
void imglru_next_frame(imglru *l);
imglru_ent *imglru_find(imglru *l, const char *key);
/* 新建加载中条目（已存在时返回原条目）；内存不足返回 NULL。指针到下一次增删前有效。 */
imglru_ent *imglru_add(imglru *l, const char *key, uint64_t req);
/* 本帧用到 */
void imglru_touch(imglru *l, imglru_ent *e);
/* 加载完成：记录纹理（tex 为 0 视为失败、不可重试） */
void imglru_set_ready(imglru *l, imglru_ent *e, uintptr_t tex, int w, int h);
void imglru_set_failed(imglru *l, imglru_ent *e, int status, bool retryable, double now);
/* 失败条目是否该重新请求 */
bool imglru_should_retry(const imglru *l, const imglru_ent *e, double now);
/* 删除一个条目（就绪的先销毁纹理） */
void imglru_remove(imglru *l, imglru_ent *e);
/* 删除全部失败条目（含不可重试的）：下次 get 重新请求；返回删除个数。清理图片缓存后调用 */
size_t imglru_forget_failed(imglru *l);
/* 按预算淘汰；返回淘汰个数 */
size_t imglru_evict(imglru *l);
