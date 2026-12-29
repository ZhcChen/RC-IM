/* bridge：TinyASR 离线语音转文字实现。见 bridge_asr.h。 */
#include "bridge_asr.h"
#include "bridge_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ASR_ITEMS_MAX 64

typedef struct {
    bridge_asr_item item;
    cc_req req;
    uint64_t seq;
} asr_slot;

struct br_asr {
    signed char enabled_cached;   /* -1 未读，0 关，1 开 */
    uint64_t gen;
    uint64_t seq;
    asr_slot slots[ASR_ITEMS_MAX];

    bridge_asr_composer comp;
    cc_req comp_req;
    char comp_audio_path[1400];
    bool comp_has_res, comp_ok;
    char comp_res_text[4096];
};

static struct br_asr *ba(bridge *b) {
    if (!b->asr) {
        b->asr = calloc(1, sizeof *b->asr);
        if (b->asr) b->asr->enabled_cached = -1;
    }
    return b->asr;
}

void br_asr_reset(bridge *b) {
    if (!b || !b->asr) return;
    if (b->asr->comp_audio_path[0]) remove(b->asr->comp_audio_path);
    memset(b->asr, 0, sizeof *b->asr);
    b->asr->enabled_cached = -1;
}

void br_asr_free(bridge *b) {
    if (!b || !b->asr) return;
    if (b->asr->comp_audio_path[0]) remove(b->asr->comp_audio_path);
    free(b->asr);
    b->asr = NULL;
}

bool bridge_asr_supported(const bridge *b) {
    return b && b->src.asr_transcribe != NULL;
}

bool bridge_asr_enabled(bridge *b) {
    if (!b || !bridge_asr_supported(b)) return false;
    struct br_asr *a = ba(b);
    if (!a) return false;
    if (a->enabled_cached < 0) {
        int v = b->src.asr_enabled ? b->src.asr_enabled(b->src.core) : 1;
        a->enabled_cached = (v == 0) ? 0 : 1;
    }
    return a->enabled_cached == 1;
}

uint64_t bridge_asr_generation(const bridge *b) {
    return b && b->asr ? b->asr->gen : 0;
}

static asr_slot *find_slot(struct br_asr *a, const char *key, bool create) {
    if (!a || !key || !key[0]) return NULL;
    int empty = -1, oldest = 0;
    uint64_t min_seq = UINT64_MAX;
    for (int i = 0; i < ASR_ITEMS_MAX; i++) {
        if (a->slots[i].item.key[0] && strcmp(a->slots[i].item.key, key) == 0) {
            a->slots[i].seq = ++a->seq;
            return &a->slots[i];
        }
        if (!a->slots[i].item.key[0] && empty < 0) empty = i;
        if (a->slots[i].req == 0 && a->slots[i].seq < min_seq) {
            min_seq = a->slots[i].seq;
            oldest = i;
        }
    }
    if (!create) return NULL;
    int idx = empty >= 0 ? empty : oldest;
    memset(&a->slots[idx], 0, sizeof a->slots[idx]);
    snprintf(a->slots[idx].item.key, sizeof a->slots[idx].item.key, "%s", key);
    a->slots[idx].seq = ++a->seq;
    return &a->slots[idx];
}

const bridge_asr_item *bridge_asr_get(const bridge *b, const char *key) {
    if (!b || !b->asr || !key || !key[0]) return NULL;
    for (int i = 0; i < ASR_ITEMS_MAX; i++) {
        if (b->asr->slots[i].item.key[0] && strcmp(b->asr->slots[i].item.key, key) == 0)
            return &b->asr->slots[i].item;
    }
    return NULL;
}

bool bridge_asr_has_cached(bridge *b, const char *key) {
    if (!b || !key || !key[0]) return false;
    const bridge_asr_item *it = bridge_asr_get(b, key);
    if (it && it->state == BRIDGE_ASR_DONE && it->text[0]) return true;
    if (b->src.asr_cached_get) {
        char probe[16];
        return b->src.asr_cached_get(b->src.core, key, probe, sizeof probe);
    }
    return false;
}

void bridge_asr_set_loading_audio(bridge *b, const char *key, bool loading, const char *err) {
    if (!b || !key || !key[0]) return;
    struct br_asr *a = ba(b);
    asr_slot *s = find_slot(a, key, true);
    if (!s) return;
    if (loading) {
        s->item.state = BRIDGE_ASR_LOADING_AUDIO;
        s->item.expanded = true;
        s->item.progress = 0;
        s->item.error[0] = '\0';
    } else if (err && err[0]) {
        s->item.state = BRIDGE_ASR_ERROR;
        s->item.expanded = true;
        snprintf(s->item.error, sizeof s->item.error, "%s", err);
    } else if (s->item.state == BRIDGE_ASR_LOADING_AUDIO) {
        s->item.state = BRIDGE_ASR_IDLE;
        s->item.expanded = false;
    }
    a->gen++;
}

bool bridge_asr_toggle_or_start(bridge *b, const char *key, const char *audio_path, const char *ui_lang) {
    if (!b || !key || !key[0]) return false;
    struct br_asr *a = ba(b);
    if (!a) return false;
    asr_slot *s = find_slot(a, key, true);
    if (!s) return false;

    if (s->item.state == BRIDGE_ASR_DONE && s->item.text[0]) {
        s->item.expanded = !s->item.expanded;
        a->gen++;
        return true;
    }
    if (s->req != 0) return true; /* 已在转写中 */

    if (b->src.asr_cached_get) {
        char buf[4096];
        if (b->src.asr_cached_get(b->src.core, key, buf, sizeof buf) && buf[0]) {
            s->item.state = BRIDGE_ASR_DONE;
            s->item.expanded = true;
            s->item.progress = 1.0f;
            snprintf(s->item.text, sizeof s->item.text, "%s", buf);
            s->item.error[0] = '\0';
            a->gen++;
            return true;
        }
    }
    if (!b->src.asr_transcribe || !audio_path || !audio_path[0]) return false;
    cc_req req = b->src.asr_transcribe(b->src.core, key, audio_path, ui_lang);
    if (!req) {
        s->item.state = BRIDGE_ASR_ERROR;
        s->item.expanded = true;
        snprintf(s->item.error, sizeof s->item.error, "无法启动语音转文字");
        a->gen++;
        return false;
    }
    s->req = req;
    s->item.state = BRIDGE_ASR_TRANSCRIBING;
    s->item.expanded = true;
    s->item.progress = 0.0f;
    s->item.pack_label[0] = '\0';
    s->item.error[0] = '\0';
    a->gen++;
    return true;
}

bool bridge_asr_composer_start(bridge *b, const char *audio_path, const char *ui_lang) {
    if (!b || !b->src.asr_transcribe || !audio_path || !audio_path[0]) return false;
    struct br_asr *a = ba(b);
    if (!a || a->comp.busy) return false;
    cc_req req = b->src.asr_transcribe(b->src.core, "", audio_path, ui_lang);
    if (!req) return false;
    if (a->comp_audio_path[0]) remove(a->comp_audio_path);
    a->comp_req = req;
    a->comp.busy = true;
    a->comp.stage = BRIDGE_ASR_TRANSCRIBING;
    a->comp.progress = 0.0f;
    a->comp.pack_label[0] = '\0';
    snprintf(a->comp_audio_path, sizeof a->comp_audio_path, "%s", audio_path);
    a->comp_has_res = false;
    a->gen++;
    return true;
}

const bridge_asr_composer *bridge_asr_composer_state(const bridge *b) {
    return b && b->asr ? &b->asr->comp : NULL;
}

bool bridge_asr_composer_take_result(bridge *b, bool *ok, char *text, size_t cap) {
    struct br_asr *a = b ? b->asr : NULL;
    if (!a || !a->comp_has_res) return false;
    a->comp_has_res = false;
    if (ok) *ok = a->comp_ok;
    if (text && cap) snprintf(text, cap, "%s", a->comp_res_text);
    return true;
}

static int parse_stage(const char *s) {
    if (!s) return BRIDGE_ASR_TRANSCRIBING;
    if (strcmp(s, "runtime") == 0) return BRIDGE_ASR_DOWNLOADING_RUNTIME;
    if (strcmp(s, "pack") == 0) return BRIDGE_ASR_DOWNLOADING_PACK;
    return BRIDGE_ASR_TRANSCRIBING;
}

bool br_asr_on_event(bridge *b, const cc_event *ev) {
    if (!b || !ev) return false;
    if (!ev->req && ev->kind == CC_EV_CHAT_SETTINGS) {
        if (b->asr) b->asr->enabled_cached = -1;
        return false; /* 仍让其他模块也处理 CC_EV_CHAT_SETTINGS */
    }
    struct br_asr *a = b->asr;
    if (!a || !ev->req) return false;
    if (ev->kind != CC_EV_ASR_PROGRESS && ev->kind != CC_EV_DONE && ev->kind != CC_EV_FAILED) return false;

    /* 1. 录音转文字任务 */
    if (a->comp_req && ev->req == a->comp_req) {
        if (ev->kind == CC_EV_ASR_PROGRESS) {
            jl_doc *d = ev->payload_json && ev->payload_json[0] ? jl_parse(ev->payload_json, strlen(ev->payload_json), NULL, 0) : NULL;
            const jl_val *o = jl_root(d);
            if (o) {
                a->comp.stage = parse_stage(jl_str(o, "stage"));
                a->comp.progress = (float)jl_num(o, "progress", 0.0);
                const char *pl = jl_str(o, "pack_label");
                snprintf(a->comp.pack_label, sizeof a->comp.pack_label, "%s", pl ? pl : "");
            }
            jl_free(d);
            a->gen++;
            return true;
        }
        a->comp_req = 0;
        a->comp.busy = false;
        if (a->comp_audio_path[0]) {
            remove(a->comp_audio_path);
            a->comp_audio_path[0] = '\0';
        }
        a->comp_has_res = true;
        if (ev->kind == CC_EV_DONE) {
            jl_doc *d = ev->payload_json && ev->payload_json[0] ? jl_parse(ev->payload_json, strlen(ev->payload_json), NULL, 0) : NULL;
            const char *txt = jl_str(jl_root(d), "text");
            a->comp_ok = txt && txt[0] != '\0';
            snprintf(a->comp_res_text, sizeof a->comp_res_text, "%s", txt ? txt : "");
            jl_free(d);
        } else {
            a->comp_ok = false;
            snprintf(a->comp_res_text, sizeof a->comp_res_text, "%s", ev->message && ev->message[0] ? ev->message : "");
        }
        a->gen++;
        return true;
    }

    /* 2. 语音气泡任务 */
    for (int i = 0; i < ASR_ITEMS_MAX; i++) {
        asr_slot *s = &a->slots[i];
        if (s->req != ev->req) continue;
        if (ev->kind == CC_EV_ASR_PROGRESS) {
            jl_doc *d = ev->payload_json && ev->payload_json[0] ? jl_parse(ev->payload_json, strlen(ev->payload_json), NULL, 0) : NULL;
            const jl_val *o = jl_root(d);
            if (o) {
                s->item.state = parse_stage(jl_str(o, "stage"));
                s->item.progress = (float)jl_num(o, "progress", 0.0);
                const char *pl = jl_str(o, "pack_label");
                snprintf(s->item.pack_label, sizeof s->item.pack_label, "%s", pl ? pl : "");
            }
            jl_free(d);
            a->gen++;
            return true;
        }
        s->req = 0;
        if (ev->kind == CC_EV_DONE) {
            jl_doc *d = ev->payload_json && ev->payload_json[0] ? jl_parse(ev->payload_json, strlen(ev->payload_json), NULL, 0) : NULL;
            const char *txt = jl_str(jl_root(d), "text");
            if (txt && txt[0]) {
                s->item.state = BRIDGE_ASR_DONE;
                s->item.expanded = true;
                s->item.progress = 1.0f;
                snprintf(s->item.text, sizeof s->item.text, "%s", txt);
                s->item.error[0] = '\0';
            } else {
                s->item.state = BRIDGE_ASR_ERROR;
                s->item.expanded = true;
                snprintf(s->item.error, sizeof s->item.error, "未识别到语音内容");
            }
            jl_free(d);
        } else {
            s->item.state = BRIDGE_ASR_ERROR;
            s->item.expanded = true;
            snprintf(s->item.error, sizeof s->item.error, "%s", ev->message && ev->message[0] ? ev->message : "语音转文字失败");
        }
        a->gen++;
        return true;
    }
    return false;
}
