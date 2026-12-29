/* 假核心：缓存占用（022 T050）。同核心 cc_cache_stats / cc_cache_clear 的数据形状：DONE payload
 * {"images","downloads","media","stickers","other","total"[,"freed"]}。统计在下一次取事件时给出，清理在 op_delay 秒后完成
 * （期间界面显示“处理中”）。各类字节数由 fake_core_set_cache 设置，清理把对应类别清零。失败注入：fake_core_fail_cache。 */
#include "fake_core.h"
#include "fake_core_internal.h"

enum { CAT_N = 5 };

static void payload(const fake_core *fk, long long freed, char *out, size_t cap) {
    unsigned long long t = 0;
    for (int i = 0; i < CAT_N; i++) t += fk->cache[i];
    int n = snprintf(out, cap, "{\"images\":%llu,\"downloads\":%llu,\"media\":%llu,\"stickers\":%llu,\"other\":%llu,\"total\":%llu",
                     (unsigned long long)fk->cache[0], (unsigned long long)fk->cache[1], (unsigned long long)fk->cache[2],
                     (unsigned long long)fk->cache[3], (unsigned long long)fk->cache[4], t);
    if (freed >= 0 && n > 0 && (size_t)n < cap) snprintf(out + n, cap - (size_t)n, ",\"freed\":%lld}", freed);
    else if (n > 0 && (size_t)n < cap) snprintf(out + n, cap - (size_t)n, "}");
}

static const char FAIL_JSON[] = "{\"fail\":1,\"kind\":\"offline\",\"status\":0,\"code\":null,\"server_message\":null}";

cc_req fki_s_cache_stats(void *core) {
    fake_core *fk = core;
    fk->cm_calls[0]++;
    cc_req req = ++fk->next_req;
    if (fk->cm_fail > 0) {
        fk->cm_fail--;
        fki_push_event(fk, req, CC_EV_FAILED, FAIL_JSON);
        return req;
    }
    char p[300];
    payload(fk, -1, p, sizeof p);
    fki_push_event(fk, req, CC_EV_DONE, p);
    return req;
}

cc_req fki_s_cache_clear(void *core, unsigned mask) {
    fake_core *fk = core;
    if (!mask || fk->ncm >= (int)(sizeof fk->cm_ops / sizeof fk->cm_ops[0])) return 0;
    fk->cm_calls[1]++;
    cc_req req = ++fk->next_req;
    fk->cm_ops[fk->ncm].req = req;
    fk->cm_ops[fk->ncm].mask = mask;
    fk->cm_ops[fk->ncm].at = fk->now + fk->op_delay;
    fk->ncm++;
    return req;
}

double fki_tick_storage(fake_core *fk, double now) {
    for (int k = 0; k < fk->ncm;) {
        if (now < fk->cm_ops[k].at) {
            k++;
            continue;
        }
        cc_req req = fk->cm_ops[k].req;
        unsigned mask = fk->cm_ops[k].mask;
        memmove(&fk->cm_ops[k], &fk->cm_ops[k + 1], sizeof fk->cm_ops[0] * (size_t)(fk->ncm - k - 1));
        fk->ncm--;
        if (fk->cm_fail > 0) {
            fk->cm_fail--;
            fki_push_event(fk, req, CC_EV_FAILED, FAIL_JSON);
            continue;
        }
        if (mask & 6u) fk->nadl = 0;   /* 下载（2）与语音视频（4）类别：自动下载的文件没了 */
        long long freed = 0;
        for (int i = 0; i < CAT_N; i++)
            if (mask & (1u << i)) {
                freed += (long long)fk->cache[i];
                fk->cache[i] = 0;
            }
        char p[300];
        payload(fk, freed, p, sizeof p);
        fki_push_event(fk, req, CC_EV_DONE, p);
    }
    double next = -1;
    for (int k = 0; k < fk->ncm; k++)
        if (next < 0 || fk->cm_ops[k].at - now < next) next = fk->cm_ops[k].at - now;
    return next;
}

bool fki_s_adl_path(void *core, const char *room, const char *key, const char *name, char *out, size_t cap) {
    fake_core *fk = core;
    (void)name;
    fk->adl_calls++;
    for (int i = 0; i < fk->nadl; i++)
        if (!strcmp(fk->adl[i].room, room) && !strcmp(fk->adl[i].key, key) && fk->adl[i].path[0]) {
            snprintf(out, cap, "%s", fk->adl[i].path);
            return true;
        }
    if (cap) out[0] = 0;
    return false;
}
void fake_core_set_auto_download(fake_core *fk, const char *room, const char *key, const char *path) {
    for (int i = 0; fk && i < fk->nadl; i++)   /* 已有的记录改路径；path 为空串表示文件被删了 */
        if (!strcmp(fk->adl[i].room, room) && !strcmp(fk->adl[i].key, key)) {
            snprintf(fk->adl[i].path, sizeof fk->adl[0].path, "%s", path);
            return;
        }
    if (!fk || fk->nadl >= (int)(sizeof fk->adl / sizeof fk->adl[0])) return;
    snprintf(fk->adl[fk->nadl].room, sizeof fk->adl[0].room, "%s", room);
    snprintf(fk->adl[fk->nadl].key, sizeof fk->adl[0].key, "%s", key);
    snprintf(fk->adl[fk->nadl].path, sizeof fk->adl[0].path, "%s", path);
    fk->nadl++;
}
int fake_core_adl_calls(const fake_core *fk) { return fk ? fk->adl_calls : 0; }

void fake_core_set_cache(fake_core *fk, uint64_t images, uint64_t downloads, uint64_t media, uint64_t stickers, uint64_t other) {
    if (!fk) return;
    fk->cache[0] = images;
    fk->cache[1] = downloads;
    fk->cache[2] = media;
    fk->cache[3] = stickers;
    fk->cache[4] = other;
}
void fake_core_fail_cache(fake_core *fk, int n) { if (fk) fk->cm_fail = n; }
int fake_core_cache_calls(const fake_core *fk, int which) { return fk && which >= 0 && which < 2 ? fk->cm_calls[which] : 0; }
uint64_t fake_core_cache_bytes(const fake_core *fk, int which) { return fk && which >= 0 && which < CAT_N ? fk->cache[which] : 0; }
