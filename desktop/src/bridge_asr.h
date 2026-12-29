/* bridge：TinyASR 离线语音转文字（语音气泡 + 录音转文字），只在界面线程调用。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bridge.h"

enum {
    BRIDGE_ASR_IDLE = 0,
    BRIDGE_ASR_LOADING_AUDIO = 1,
    BRIDGE_ASR_DOWNLOADING_RUNTIME = 2,
    BRIDGE_ASR_DOWNLOADING_PACK = 3,
    BRIDGE_ASR_TRANSCRIBING = 4,
    BRIDGE_ASR_DONE = 5,
    BRIDGE_ASR_ERROR = 6,
};

typedef struct {
    char key[257];
    int state;             /* BRIDGE_ASR_* */
    bool expanded;
    float progress;        /* 0..1 */
    char pack_label[96];
    char text[4096];
    char error[256];
} bridge_asr_item;

typedef struct {
    bool busy;
    int stage;             /* BRIDGE_ASR_DOWNLOADING_RUNTIME / DOWNLOADING_PACK / TRANSCRIBING */
    float progress;
    char pack_label[96];
} bridge_asr_composer;

/* 服务端全局 ASR 开关（/settings/general 的 asr_enabled；未配置/旧服务端默认 true）。 */
bool bridge_asr_enabled(bridge *b);
bool bridge_asr_supported(const bridge *b);

/* 每次 ASR 状态/展开/进度变化递增，用于界面失效高度缓存。 */
uint64_t bridge_asr_generation(const bridge *b);

/* 语音消息气泡：查询当前状态（没有在内存记录返回 NULL）；bridge_asr_has_cached 同步查磁盘缓存。 */
const bridge_asr_item *bridge_asr_get(const bridge *b, const char *key);
bool bridge_asr_has_cached(bridge *b, const char *key);

/* 语音消息气泡：正在下载语音附件时标记 LOADING_AUDIO 或失败。 */
void bridge_asr_set_loading_audio(bridge *b, const char *key, bool loading, const char *err);

/* 语音消息气泡：已转写则切换展开/收起；命中本地缓存则直接展开；否则提交异步转文字。 */
bool bridge_asr_toggle_or_start(bridge *b, const char *key, const char *audio_path, const char *ui_lang);

/* 录音转文字（填回输入框）：提交后由 bridge 管理临时文件（完成或失败后自动删除 audio_path）。 */
bool bridge_asr_composer_start(bridge *b, const char *audio_path, const char *ui_lang);
const bridge_asr_composer *bridge_asr_composer_state(const bridge *b);
bool bridge_asr_composer_take_result(bridge *b, bool *ok, char *text, size_t cap);
