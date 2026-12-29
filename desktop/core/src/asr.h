/* TinyASR 端侧离线语音转文字引擎（核心内部，独立低优先级后台线程）。
 * - 模型目录：<data_dir>/asr-models/（manifest.json、tinylid.bin、silero_vad.onnx、tinypar.tpar、<pack>.tzf 及 .sha256 标记）；
 * - 转写结果缓存：<data_dir>/asr-transcripts.json（按 key 索引，点击已转写语音气泡秒开）；
 * - 支持音频解码回调（由平台层注入 AVFoundation / Media Foundation 16 kHz 单声道 float32 PCM 解码器）。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "api.h"
#include "chatly_core.h"
#include "json.h"
#include "net.h"

typedef struct cc_asr cc_asr;

typedef struct {
    void *ctx;
    cc_net *net;
    cc_api *api; /* 可为 NULL（未配置 API 时仅用本地缓存） */
    const char *data_dir;
    const char *api_base_url;
    cc_req (*next_req)(void *ctx);
    void (*emit)(void *ctx, uint32_t kind, cc_req req, int32_t code, const char *err, const char *payload);
} cc_asr_host;

cc_asr *cc_asr_eng_new(const cc_asr_host *host);
void cc_asr_eng_free(cc_asr *a);

void cc_asr_eng_set_pcm_decoder(cc_asr *a, cc_asr_pcm_fn fn, void *user);

/* 异步转文字：提交后由独立 ASR 后台线程执行。
 * 过程事件：CC_EV_ASR_PROGRESS payload = {"key","stage":"runtime"|"pack"|"transcribing","progress":0..1,"pack_label":""}；
 * 完成事件：CC_EV_DONE payload = {"key","text","lang"}；失败：CC_EV_FAILED。 */
cc_req cc_asr_eng_submit(cc_asr *a, const char *key, const char *audio_path, const char *ui_lang);

/* 同步查本地转写缓存：命中返回 true 并写入 buf。 */
bool cc_asr_eng_cached_get(cc_asr *a, const char *key, char *buf, size_t cap);

/* 统计与清理（供 cachemgmt.c 调用，CC_CACHE_ASR）。 */
uint64_t cc_asr_eng_cache_bytes(cc_asr *a);
uint64_t cc_asr_eng_cache_clear(cc_asr *a);

/* ---- 纯函数（供单测直接调用） ---- */
char *cc_asr_assemble_pieces(const char *raw_json);
bool cc_asr_build_candidates(const cj_val *packs, const char *ui_lang, char *out, size_t cap);
bool cc_asr_select_pack(const cj_val *packs, const char *detected_lang, const char *ui_lang,
                        char *pack_file, size_t file_cap, char *pack_label, size_t label_cap,
                        uint64_t *size_bytes, char *sha256, size_t sha_cap,
                        char *out_lang, size_t lang_cap);
