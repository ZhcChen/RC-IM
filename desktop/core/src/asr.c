/* TinyASR 端侧离线语音转文字引擎实现。见 asr.h。 */
#include "asr.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "fileio.h"
#include "gunzip.h"
#include "log.h"
#include "thread.h"
#include "transfer.h"

#ifdef CHATLY_HAS_TINYASR
#include "tinyasr.h"
#include "tinylid.h"
#endif

#ifdef __APPLE__
#include <sys/sysctl.h>
#endif

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define SEP "\\"
#else
#define SEP "/"
#endif

#define ASR_CACHE_MAX_ENTRIES 1024
#define ASR_MANIFEST_TTL_S 300

typedef struct asr_job {
    struct asr_job *next;
    cc_req req;
    char *key;
    char *audio_path;
    char *ui_lang;
} asr_job;

typedef struct {
    char *key;
    char *text;
} asr_tr_entry;

struct cc_asr {
    cc_asr_host host;
    char *models_dir;
    char *transcripts_path;
    char *api_base;

    cc_mutex mu;
    cc_cond cv;
    cc_thread th;
    bool th_started;
    bool stop;
    asr_job *head, *tail;
    cc_net_cancel *cancel;

    cc_asr_pcm_fn pcm_fn;
    void *pcm_user;

    /* 已加载的模型（仅 worker 线程访问，清理时由 mu + model_mu 同步释放） */
    cc_mutex model_mu;
#ifdef CHATLY_HAS_TINYASR
    TinylidModel *lid;
    char lid_path[1024];
    char lid_vad_path[1024];
    tinyasr_models *asr;
    char asr_path[1024];
    char asr_vad_path[1024];
    char asr_para_path[1024];
#endif

    int64_t manifest_fetched_s;

    /* 本地转写缓存（受 cache_mu 保护） */
    cc_mutex cache_mu;
    bool cache_loaded;
    asr_tr_entry *entries;
    size_t nentries, capentries;
};

static char *dup_s(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *p = malloc(n + 1);
    if (p) memcpy(p, s, n + 1);
    return p;
}

static int ascii_icmp(const char *a, const char *b) {
    if (!a || !b) return a == b ? 0 : (a ? 1 : -1);
    while (*a && *b) {
        int ca = tolower((unsigned char)*a++);
        int cb = tolower((unsigned char)*b++);
        if (ca != cb) return ca - cb;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static bool is_trad_zh(const char *ui_lang) {
    if (!ui_lang) return false;
    return strstr(ui_lang, "Hant") != NULL || strstr(ui_lang, "TW") != NULL ||
           strstr(ui_lang, "HK") != NULL || strstr(ui_lang, "MO") != NULL ||
           strstr(ui_lang, "hant") != NULL || strstr(ui_lang, "tw") != NULL;
}

/* ---------------------------------------------------------------- 纯函数：JSON 片段组装与选包 */

typedef struct {
    char *data;
    size_t len, cap;
} sb_t;

static bool sb_grow(sb_t *sb, size_t extra) {
    if (sb->len + extra + 1 <= sb->cap) return true;
    size_t nc = sb->cap ? sb->cap * 2 : 512;
    while (nc < sb->len + extra + 1) nc *= 2;
    char *p = realloc(sb->data, nc);
    if (!p) return false;
    sb->data = p;
    sb->cap = nc;
    return true;
}

static bool sb_put(sb_t *sb, const char *s, size_t n) {
    if (!sb_grow(sb, n)) return false;
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
    return true;
}

static void assemble_walk(const cj_val *v, sb_t *sb) {
    if (!v) return;
    if (cj_is_arr(v)) {
        size_t i, n;
        cj_val *el;
        cj_arr_foreach(v, i, n, el) assemble_walk(el, sb);
        return;
    }
    if (cj_is_obj(v)) {
        const cj_val *tv = cj_obj_get(v, "text");
        if (!cj_is_str(tv)) return;
        const char *text = cj_get_str(tv);
        size_t tlen = cj_get_len(tv);
        if (!text || tlen == 0) return;
        const cj_val *jv = cj_obj_get(v, "join");
        bool join = cj_is_bool(jv) && cj_get_bool(jv);
        if (!join && sb->len > 0) {
            char last = sb->data[sb->len - 1];
            if (last != ' ' && last != '\n' && last != '\r' && last != '\t') sb_put(sb, " ", 1);
        }
        sb_put(sb, text, tlen);
    }
}

char *cc_asr_assemble_pieces(const char *raw_json) {
    if (!raw_json || !raw_json[0]) return dup_s("");
    cj_doc *doc = cj_read(raw_json, strlen(raw_json), NULL);
    if (!doc) return dup_s("");
    sb_t sb = { 0 };
    assemble_walk(cj_doc_get_root(doc), &sb);
    cj_doc_free(doc);
    if (!sb.data) return dup_s("");
    /* 去掉首尾空白 */
    size_t start = 0, end = sb.len;
    while (start < end && (sb.data[start] == ' ' || sb.data[start] == '\t' || sb.data[start] == '\r' || sb.data[start] == '\n'))
        start++;
    while (end > start && (sb.data[end - 1] == ' ' || sb.data[end - 1] == '\t' || sb.data[end - 1] == '\r' || sb.data[end - 1] == '\n'))
        end--;
    char *out = malloc(end - start + 1);
    if (out) {
        memcpy(out, sb.data + start, end - start);
        out[end - start] = '\0';
    }
    free(sb.data);
    return out;
}

bool cc_asr_build_candidates(const cj_val *packs, const char *ui_lang, char *out, size_t cap) {
    if (!out || cap == 0) return false;
    out[0] = '\0';
    if (!cj_is_arr(packs)) return false;

    bool trad = is_trad_zh(ui_lang);
    bool has_hans = false, has_hant = false;
    size_t pi, pn;
    cj_val *p;
    cj_arr_foreach(packs, pi, pn, p) {
        if (!cj_is_obj(p)) continue;
        const cj_val *en = cj_obj_get(p, "enabled");
        if (cj_is_bool(en) && !cj_get_bool(en)) continue;
        const cj_val *langs = cj_obj_get(p, "languages");
        if (!cj_is_arr(langs)) continue;
        size_t li, ln;
        cj_val *lv;
        cj_arr_foreach(langs, li, ln, lv) {
            const char *s = cj_is_str(lv) ? cj_get_str(lv) : NULL;
            if (!s) continue;
            if (ascii_icmp(s, "zh-Hans") == 0) has_hans = true;
            if (ascii_icmp(s, "zh-Hant") == 0) has_hant = true;
        }
    }

    size_t pos = 0;
    if (has_hans && has_hant) {
        const char *first = trad ? "zh-Hant,zh-Hans" : "zh-Hans,zh-Hant";
        pos = (size_t)snprintf(out, cap, "%s", first);
    }

    cj_arr_foreach(packs, pi, pn, p) {
        if (!cj_is_obj(p)) continue;
        const cj_val *en = cj_obj_get(p, "enabled");
        if (cj_is_bool(en) && !cj_get_bool(en)) continue;
        const cj_val *langs = cj_obj_get(p, "languages");
        if (!cj_is_arr(langs)) continue;
        size_t li, ln;
        cj_val *lv;
        cj_arr_foreach(langs, li, ln, lv) {
            const char *s = cj_is_str(lv) ? cj_get_str(lv) : NULL;
            if (!s || !s[0]) continue;
            if (has_hans && has_hant && (ascii_icmp(s, "zh-Hans") == 0 || ascii_icmp(s, "zh-Hant") == 0)) continue;
            /* 去重 */
            size_t slen = strlen(s);
            bool dup = false;
            const char *q = out;
            while (*q) {
                const char *comma = strchr(q, ',');
                size_t seg = comma ? (size_t)(comma - q) : strlen(q);
                if (seg == slen && strncmp(q, s, slen) == 0) {
                    dup = true;
                    break;
                }
                q = comma ? comma + 1 : q + seg;
            }
            if (dup) continue;
            if (pos + (pos ? 1 : 0) + slen + 1 >= cap) break;
            if (pos > 0) out[pos++] = ',';
            memcpy(out + pos, s, slen);
            pos += slen;
            out[pos] = '\0';
        }
    }
    return pos > 0;
}

static bool fill_pack(const cj_val *p, const char *matched_lang,
                      char *pack_file, size_t file_cap, char *pack_label, size_t label_cap,
                      uint64_t *size_bytes, char *sha256, size_t sha_cap,
                      char *out_lang, size_t lang_cap) {
    const cj_val *fv = cj_obj_get(p, "file");
    if (!cj_is_str(fv) || !cj_get_str(fv)[0]) return false;
    const cj_val *lv = cj_obj_get(p, "name");
    if (!cj_is_str(lv)) lv = cj_obj_get(p, "label");
    const cj_val *sv = cj_obj_get(p, "size");
    if (!cj_is_num(sv)) sv = cj_obj_get(p, "size_bytes");
    const cj_val *hv = cj_obj_get(p, "sha256");
    if (pack_file && file_cap) snprintf(pack_file, file_cap, "%s", cj_get_str(fv));
    if (pack_label && label_cap) snprintf(pack_label, label_cap, "%s", cj_is_str(lv) ? cj_get_str(lv) : "");
    if (size_bytes) *size_bytes = cj_is_num(sv) ? (uint64_t)cj_get_sint(sv) : 0;
    if (sha256 && sha_cap) snprintf(sha256, sha_cap, "%s", cj_is_str(hv) ? cj_get_str(hv) : "");
    if (out_lang && lang_cap) snprintf(out_lang, lang_cap, "%s", matched_lang ? matched_lang : "");
    return true;
}

static bool match_code_in_packs(const cj_val *packs, const char *code, bool trad,
                                char *pack_file, size_t file_cap, char *pack_label, size_t label_cap,
                                uint64_t *size_bytes, char *sha256, size_t sha_cap,
                                char *out_lang, size_t lang_cap) {
    if (!code || !code[0] || !cj_is_arr(packs)) return false;
    size_t pi, pn, li, ln;
    cj_val *p, *lv;

    /* 1. 精确匹配 */
    cj_arr_foreach(packs, pi, pn, p) {
        if (!cj_is_obj(p)) continue;
        const cj_val *en = cj_obj_get(p, "enabled");
        if (cj_is_bool(en) && !cj_get_bool(en)) continue;
        const cj_val *langs = cj_obj_get(p, "languages");
        if (!cj_is_arr(langs)) continue;
        cj_arr_foreach(langs, li, ln, lv) {
            if (cj_is_str(lv) && ascii_icmp(cj_get_str(lv), code) == 0)
                return fill_pack(p, cj_get_str(lv), pack_file, file_cap, pack_label, label_cap, size_bytes, sha256, sha_cap, out_lang, lang_cap);
        }
    }

    /* 2. 基础语言匹配（含 zh -> zh-Hant / zh-Hans） */
    char base[32];
    const char *dash = strchr(code, '-');
    size_t blen = dash ? (size_t)(dash - code) : strlen(code);
    if (blen >= sizeof base) blen = sizeof base - 1;
    memcpy(base, code, blen);
    base[blen] = '\0';

    if (ascii_icmp(base, "zh") == 0) {
        const char *pref = trad ? "zh-Hant" : "zh-Hans";
        if (match_code_in_packs(packs, pref, trad, pack_file, file_cap, pack_label, label_cap, size_bytes, sha256, sha_cap, out_lang, lang_cap))
            return true;
    }

    cj_arr_foreach(packs, pi, pn, p) {
        if (!cj_is_obj(p)) continue;
        const cj_val *en = cj_obj_get(p, "enabled");
        if (cj_is_bool(en) && !cj_get_bool(en)) continue;
        const cj_val *langs = cj_obj_get(p, "languages");
        if (!cj_is_arr(langs)) continue;
        cj_arr_foreach(langs, li, ln, lv) {
            if (!cj_is_str(lv)) continue;
            const char *s = cj_get_str(lv);
            const char *d = strchr(s, '-');
            size_t sl = d ? (size_t)(d - s) : strlen(s);
            if (sl == blen && blen > 0) {
                char sb[32];
                memcpy(sb, s, sl);
                sb[sl] = '\0';
                if (ascii_icmp(sb, base) == 0)
                    return fill_pack(p, s, pack_file, file_cap, pack_label, label_cap, size_bytes, sha256, sha_cap, out_lang, lang_cap);
            }
        }
    }
    return false;
}

bool cc_asr_select_pack(const cj_val *packs, const char *detected_lang, const char *ui_lang,
                        char *pack_file, size_t file_cap, char *pack_label, size_t label_cap,
                        uint64_t *size_bytes, char *sha256, size_t sha_cap,
                        char *out_lang, size_t lang_cap) {
    if (!cj_is_arr(packs)) return false;
    bool trad = is_trad_zh(ui_lang);
    if (detected_lang && detected_lang[0]) {
        if (match_code_in_packs(packs, detected_lang, trad, pack_file, file_cap, pack_label, label_cap,
                                size_bytes, sha256, sha_cap, out_lang, lang_cap))
            return true;
    }
    /* 回落顺序：当前 UI 语言 -> en -> 第一个已启用的包 */
    if (ui_lang && ui_lang[0]) {
        if (match_code_in_packs(packs, ui_lang, trad, pack_file, file_cap, pack_label, label_cap,
                                size_bytes, sha256, sha_cap, out_lang, lang_cap))
            return true;
    }
    if (match_code_in_packs(packs, "en", trad, pack_file, file_cap, pack_label, label_cap,
                            size_bytes, sha256, sha_cap, out_lang, lang_cap))
        return true;

    size_t pi, pn;
    cj_val *p;
    cj_arr_foreach(packs, pi, pn, p) {
        if (!cj_is_obj(p)) continue;
        const cj_val *en = cj_obj_get(p, "enabled");
        if (cj_is_bool(en) && !cj_get_bool(en)) continue;
        const cj_val *langs = cj_obj_get(p, "languages");
        const cj_val *l0 = cj_is_arr(langs) ? cj_arr_get(langs, 0) : NULL;
        if (cj_is_str(l0) && cj_get_str(l0)[0])
            return fill_pack(p, cj_get_str(l0), pack_file, file_cap, pack_label, label_cap,
                             size_bytes, sha256, sha_cap, out_lang, lang_cap);
    }
    return false;
}

/* ---------------------------------------------------------------- 本地转写结果缓存 */

static void cache_load_locked(cc_asr *a) {
    if (a->cache_loaded) return;
    a->cache_loaded = true;
    if (!a->transcripts_path) return;
    char *raw = NULL;
    size_t len = 0;
    if (cc_file_read_all(a->transcripts_path, 8u << 20, &raw, &len) != 0 || !raw) return;
    cj_doc *doc = cj_read(raw, len, NULL);
    free(raw);
    if (!doc) return;
    const cj_val *root = cj_doc_get_root(doc);
    if (cj_is_obj(root)) {
        size_t n = cj_obj_size(root);
        for (size_t i = 0; i < n && a->nentries < ASR_CACHE_MAX_ENTRIES; i++) {
            const cj_val *k = cj_obj_key_at(root, i);
            const cj_val *v = cj_obj_val_at(root, i);
            if (!cj_is_str(k) || !cj_is_str(v)) continue;
            if (a->nentries == a->capentries) {
                size_t nc = a->capentries ? a->capentries * 2 : 64;
                asr_tr_entry *ne = realloc(a->entries, nc * sizeof *ne);
                if (!ne) break;
                a->entries = ne;
                a->capentries = nc;
            }
            a->entries[a->nentries].key = dup_s(cj_get_str(k));
            a->entries[a->nentries].text = dup_s(cj_get_str(v));
            a->nentries++;
        }
    }
    cj_doc_free(doc);
}

static void cache_save_locked(cc_asr *a) {
    if (!a->transcripts_path) return;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    for (size_t i = 0; i < a->nentries; i++) {
        if (a->entries[i].key && a->entries[i].text) {
            cj_w_key(&w, a->entries[i].key);
            cj_w_str(&w, a->entries[i].text);
        }
    }
    cj_w_obj_end(&w);
    size_t len = 0;
    char *json = cj_w_finish(&w, &len);
    if (json) {
        cc_file_write_atomic(a->transcripts_path, json, len);
        free(json);
    }
}

bool cc_asr_eng_cached_get(cc_asr *a, const char *key, char *buf, size_t cap) {
    if (!a || !key || !key[0]) return false;
    cc_mutex_lock(&a->cache_mu);
    cache_load_locked(a);
    bool found = false;
    for (size_t i = 0; i < a->nentries; i++) {
        if (a->entries[i].key && strcmp(a->entries[i].key, key) == 0 && a->entries[i].text) {
            if (buf && cap) snprintf(buf, cap, "%s", a->entries[i].text);
            found = true;
            break;
        }
    }
    cc_mutex_unlock(&a->cache_mu);
    return found;
}

static void cache_put(cc_asr *a, const char *key, const char *text) {
    if (!a || !key || !key[0] || !text || !text[0]) return;
    cc_mutex_lock(&a->cache_mu);
    cache_load_locked(a);
    for (size_t i = 0; i < a->nentries; i++) {
        if (a->entries[i].key && strcmp(a->entries[i].key, key) == 0) {
            free(a->entries[i].text);
            a->entries[i].text = dup_s(text);
            cache_save_locked(a);
            cc_mutex_unlock(&a->cache_mu);
            return;
        }
    }
    if (a->nentries >= ASR_CACHE_MAX_ENTRIES) {
        free(a->entries[0].key);
        free(a->entries[0].text);
        memmove(a->entries, a->entries + 1, (a->nentries - 1) * sizeof *a->entries);
        a->nentries--;
    }
    if (a->nentries == a->capentries) {
        size_t nc = a->capentries ? a->capentries * 2 : 64;
        asr_tr_entry *ne = realloc(a->entries, nc * sizeof *ne);
        if (ne) {
            a->entries = ne;
            a->capentries = nc;
        }
    }
    if (a->nentries < a->capentries) {
        a->entries[a->nentries].key = dup_s(key);
        a->entries[a->nentries].text = dup_s(text);
        a->nentries++;
        cache_save_locked(a);
    }
    cc_mutex_unlock(&a->cache_mu);
}

/* ---------------------------------------------------------------- 模型文件与磁盘缓存管理 */

static void emit_progress(cc_asr *a, cc_req req, const char *key, const char *stage, float progress, const char *pack_label) {
    if (!a->host.emit) return;
    if (progress < 0.0f) progress = 0.0f;
    if (progress > 1.0f) progress = 1.0f;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "key");
    cj_w_str(&w, key ? key : "");
    cj_w_key(&w, "stage");
    cj_w_str(&w, stage);
    cj_w_key(&w, "progress");
    cj_w_real(&w, (double)progress);
    if (pack_label && pack_label[0]) {
        cj_w_key(&w, "pack_label");
        cj_w_str(&w, pack_label);
    }
    cj_w_obj_end(&w);
    char *json = cj_w_finish(&w, NULL);
    a->host.emit(a->host.ctx, CC_EV_ASR_PROGRESS, req, 0, NULL, json);
    free(json);
}

static void emit_done(cc_asr *a, cc_req req, const char *key, const char *text, const char *lang) {
    if (!a->host.emit) return;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "key");
    cj_w_str(&w, key ? key : "");
    cj_w_key(&w, "text");
    cj_w_str(&w, text ? text : "");
    cj_w_key(&w, "lang");
    cj_w_str(&w, lang ? lang : "");
    cj_w_obj_end(&w);
    char *json = cj_w_finish(&w, NULL);
    a->host.emit(a->host.ctx, CC_EV_DONE, req, 0, NULL, json);
    free(json);
}

static void emit_fail(cc_asr *a, cc_req req, int code, const char *err) {
    if (!a->host.emit) return;
    a->host.emit(a->host.ctx, CC_EV_FAILED, req, code, err ? err : "ASR failed", NULL);
}

static void local_model_path(const cc_asr *a, const char *gz_name, char *out, size_t cap) {
    const char *base = strrchr(gz_name, '/');
    base = base ? base + 1 : gz_name;
    size_t len = strlen(base);
    if (len > 3 && strcmp(base + len - 3, ".gz") == 0) len -= 3;
    snprintf(out, cap, "%s" SEP "%.*s", a->models_dir, (int)len, base);
}

static bool is_model_cached(const cc_asr *a, const char *gz_name, const char *expected_sha) {
    char path[1024], marker[1040];
    local_model_path(a, gz_name, path, sizeof path);
    uint64_t sz = 0;
    if (cc_path_stat(path, &sz, NULL) != 0 || sz == 0) return false;
    if (!expected_sha || !expected_sha[0]) return true;
    snprintf(marker, sizeof marker, "%s.sha256", path);
    char *raw = NULL;
    size_t len = 0;
    if (cc_file_read_all(marker, 256, &raw, &len) != 0 || !raw) return false;
    while (len > 0 && (raw[len - 1] == '\n' || raw[len - 1] == '\r' || raw[len - 1] == ' ')) raw[--len] = '\0';
    bool ok = ascii_icmp(raw, expected_sha) == 0;
    free(raw);
    return ok;
}

typedef struct {
    cc_asr *a;
    cc_req req;
    const char *key;
    const char *stage;
    const char *pack_label;
    double base_frac;
    double span_frac;
} dl_prog_ctx;

static void dl_progress_cb(void *ctx, uint64_t done, uint64_t total) {
    dl_prog_ctx *p = (dl_prog_ctx *)ctx;
    double f = total > 0 ? (double)done / (double)total : 0.0;
    if (f > 1.0) f = 1.0;
    float mapped = (float)(p->base_frac + p->span_frac * f);
    emit_progress(p->a, p->req, p->key, p->stage, mapped, p->pack_label);
}

static int ensure_model_file(cc_asr *a, cc_req req, const char *key, const char *stage, const char *pack_label,
                             double base_frac, double span_frac,
                             const char *custom_base_url, const char *gz_name, uint64_t expected_size, const char *expected_sha,
                             char *out_path, size_t out_cap, char *err, size_t errcap) {
    local_model_path(a, gz_name, out_path, out_cap);
    if (is_model_cached(a, gz_name, expected_sha)) return 0;
    if (!a->host.net) {
        snprintf(err, errcap, "网络未初始化，无法下载语音模型");
        return CC_ERR_NETWORK;
    }
    if (cc_path_mkdirs(a->models_dir) != 0) {
        snprintf(err, errcap, "无法创建语音模型缓存目录");
        return CC_ERR_IO;
    }

    char dl_url[2048] = { 0 };
    if (custom_base_url && custom_base_url[0]) {
        size_t blen = strlen(custom_base_url);
        while (blen > 0 && custom_base_url[blen - 1] == '/') blen--;
        snprintf(dl_url, sizeof dl_url, "%.*s/%s", (int)blen, custom_base_url, gz_name);
    } else if (a->host.api) {
        cc_api_kv q = { "file", gz_name };
        cc_api_req areq = { 0 };
        areq.method = "GET";
        areq.path = "/settings/asr-models/download-url";
        areq.query = &q;
        areq.nquery = 1;
        areq.cancel = a->cancel;
        cc_api_result ares = { 0 };
        if (cc_api_call(a->host.api, &areq, &ares) == 0 && ares.payload) {
            const cj_val *uv = cj_obj_get(ares.payload, "url");
            if (cj_is_str(uv) && cj_get_str(uv)[0]) snprintf(dl_url, sizeof dl_url, "%s", cj_get_str(uv));
        }
        cc_api_result_free(&ares);
        if (!dl_url[0] && a->api_base && a->api_base[0]) {
            size_t blen = strlen(a->api_base);
            while (blen > 0 && a->api_base[blen - 1] == '/') blen--;
            snprintf(dl_url, sizeof dl_url, "%.*s/settings/asr-models/download/%s", (int)blen, a->api_base, gz_name);
        }
    }
    if (!dl_url[0]) {
        snprintf(err, errcap, "无法获取模型下载地址：%s", gz_name);
        return CC_ERR_NETWORK;
    }

    char gz_path[1080], tmp_out[1080], marker[1080];
    snprintf(gz_path, sizeof gz_path, "%s.gz.dl", out_path);
    snprintf(tmp_out, sizeof tmp_out, "%s.tmp", out_path);
    snprintf(marker, sizeof marker, "%s.sha256", out_path);
    cc_path_remove(gz_path);
    cc_path_remove(tmp_out);

    dl_prog_ctx pctx = { a, req, key, stage, pack_label, base_frac, span_frac * 0.9 };
    cc_xfer_dl_job job = { 0 };
    job.url = dl_url;
    job.dest_path = gz_path;
    job.part_suffix = ".part";
    job.expected_size = expected_size;
    job.expected_sha256 = (expected_sha && expected_sha[0]) ? expected_sha : NULL;
    job.stall_ms = 90000;
    job.max_retries = 3;
    job.cancel = a->cancel;
    job.progress = dl_progress_cb;
    job.progress_ctx = &pctx;
    job.progress_interval_ms = 120;

    cc_xfer_result xres = { 0 };
    int rc = cc_xfer_download(a->host.net, &job, &xres);
    if (rc != 0) {
        cc_path_remove(gz_path);
        snprintf(err, errcap, "模型下载失败（%s）：%s", gz_name, xres.error[0] ? xres.error : "网络异常");
        return rc;
    }

    size_t gnamelen = strlen(gz_name);
    if (gnamelen > 3 && strcmp(gz_name + gnamelen - 3, ".gz") == 0) {
        rc = cc_gunzip_file(gz_path, tmp_out, err, errcap);
        cc_path_remove(gz_path);
        if (rc != 0) {
            cc_path_remove(tmp_out);
            return rc;
        }
    } else {
        rc = cc_path_replace(gz_path, tmp_out);
        if (rc != 0) {
            cc_path_remove(gz_path);
            snprintf(err, errcap, "模型写入失败");
            return rc;
        }
    }

    rc = cc_path_replace(tmp_out, out_path);
    if (rc != 0) {
        cc_path_remove(tmp_out);
        snprintf(err, errcap, "模型落盘失败");
        return rc;
    }
    if (expected_sha && expected_sha[0]) cc_file_write_atomic(marker, expected_sha, strlen(expected_sha));
    emit_progress(a, req, key, stage, (float)(base_frac + span_frac), pack_label);
    return 0;
}

static cj_doc *fetch_or_load_manifest(cc_asr *a, char *err, size_t errcap) {
    char mpath[1080];
    snprintf(mpath, sizeof mpath, "%s" SEP "manifest.json", a->models_dir);
    int64_t now = (int64_t)time(NULL);

    if (a->manifest_fetched_s > 0 && now - a->manifest_fetched_s < ASR_MANIFEST_TTL_S) {
        cj_doc *cached = cj_read_file(mpath, NULL);
        if (cached) return cached;
    }

    if (a->host.api) {
        cc_api_req areq = { 0 };
        areq.method = "GET";
        areq.path = "/settings/asr-models";
        areq.cancel = a->cancel;
        cc_api_result ares = { 0 };
        if (cc_api_call(a->host.api, &areq, &ares) == 0 && ares.body && ares.len > 0) {
            cj_doc *doc = cj_read(ares.body, ares.len, NULL);
            if (doc) {
                cc_path_mkdirs(a->models_dir);
                cc_file_write_atomic(mpath, ares.body, ares.len);
                a->manifest_fetched_s = now;
                cc_api_result_free(&ares);
                return doc;
            }
        }
        cc_api_result_free(&ares);
    }

    cj_doc *fallback = cj_read_file(mpath, NULL);
    if (fallback) return fallback;
    snprintf(err, errcap, "无法获取语音识别模型清单，请检查网络");
    return NULL;
}

#ifdef CHATLY_HAS_TINYASR
static uint32_t ideal_threads(void) {
#ifdef __APPLE__
    int n = 0;
    size_t sz = sizeof n;
    if (sysctlbyname("hw.perflevel0.physicalcpu", &n, &sz, NULL, 0) == 0 && n > 0) {
        return (uint32_t)(n > 4 ? 4 : n);
    }
    if (sysctlbyname("hw.ncpu", &n, &sz, NULL, 0) == 0 && n > 0) {
        return (uint32_t)(n > 4 ? 4 : n);
    }
    return 4;
#elif defined(_WIN32)
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    uint32_t n = (uint32_t)si.dwNumberOfProcessors;
    if (n == 0) return 2;
    return n > 4 ? 4 : n;
#else
    return 2;
#endif
}

static bool ensure_lid_loaded(cc_asr *a, const char *lid_path, const char *vad_path, char *err, size_t errcap) {
    if (a->lid && strcmp(a->lid_path, lid_path) == 0 && strcmp(a->lid_vad_path, vad_path) == 0) return true;
    if (a->lid) {
        tinylid_free(a->lid);
        a->lid = NULL;
        a->lid_path[0] = a->lid_vad_path[0] = '\0';
    }
    char *lid_bytes = NULL, *vad_bytes = NULL;
    size_t lid_len = 0, vad_len = 0;
    if (cc_file_read_all(lid_path, 32u << 20, &lid_bytes, &lid_len) != 0 || !lid_bytes) {
        snprintf(err, errcap, "无法读取语种识别模型");
        return false;
    }
    TinylidModel *m = tinylid_load((const uint8_t *)lid_bytes, lid_len);
    free(lid_bytes);
    if (!m) {
        snprintf(err, errcap, "语种识别模型已损坏");
        return false;
    }
    if (vad_path && vad_path[0]) {
        if (cc_file_read_all(vad_path, 16u << 20, &vad_bytes, &vad_len) != 0 || !vad_bytes) {
            tinylid_free(m);
            snprintf(err, errcap, "无法读取 VAD 模型");
            return false;
        }
        int vrc = tinylid_set_vad(m, (const uint8_t *)vad_bytes, vad_len);
        free(vad_bytes);
        if (vrc != 0) {
            tinylid_free(m);
            snprintf(err, errcap, "VAD 模型无效");
            return false;
        }
    }
    tinylid_set_threads(m, ideal_threads());
    a->lid = m;
    snprintf(a->lid_path, sizeof a->lid_path, "%s", lid_path);
    snprintf(a->lid_vad_path, sizeof a->lid_vad_path, "%s", vad_path ? vad_path : "");
    return true;
}

static bool ensure_asr_loaded(cc_asr *a, const char *asr_path, const char *vad_path, const char *para_path, char *err, size_t errcap) {
    const char *pp = para_path ? para_path : "";
    if (a->asr && strcmp(a->asr_path, asr_path) == 0 && strcmp(a->asr_vad_path, vad_path) == 0 && strcmp(a->asr_para_path, pp) == 0)
        return true;
    if (a->asr) {
        tinyasr_free(a->asr);
        a->asr = NULL;
        a->asr_path[0] = a->asr_vad_path[0] = a->asr_para_path[0] = '\0';
    }
    tinyasr_models *m = tinyasr_load_file(asr_path, vad_path, err, errcap);
    if (!m) return false;
    if (pp[0]) {
        char perr[256] = { 0 };
        if (tinyasr_set_para_file(m, pp, perr, sizeof perr) != 1) tinyasr_set_para(m, NULL, 0, NULL, 0);
    }
    tinyasr_set_threads(m, ideal_threads());
    a->asr = m;
    snprintf(a->asr_path, sizeof a->asr_path, "%s", asr_path);
    snprintf(a->asr_vad_path, sizeof a->asr_vad_path, "%s", vad_path);
    snprintf(a->asr_para_path, sizeof a->asr_para_path, "%s", pp);
    return true;
}
#endif

static void run_job(cc_asr *a, const asr_job *j) {
#ifndef CHATLY_HAS_TINYASR
    (void)j;
    emit_fail(a, j->req, CC_ERR_INVALID, "当前构建未包含 TinyASR 语音识别库");
    return;
#else
    char err[512] = { 0 };
    if (!a->models_dir) {
        emit_fail(a, j->req, CC_ERR_IO, "缺少本地数据目录");
        return;
    }

    cc_mutex_lock(&a->mu);
    cc_asr_pcm_fn pcm_fn = a->pcm_fn;
    void *pcm_user = a->pcm_user;
    cc_mutex_unlock(&a->mu);
    if (!pcm_fn) {
        emit_fail(a, j->req, CC_ERR_INVALID, "当前平台不支持音频解码");
        return;
    }

    cj_doc *mdoc = fetch_or_load_manifest(a, err, sizeof err);
    if (!mdoc) {
        emit_fail(a, j->req, CC_ERR_NETWORK, err);
        return;
    }
    const cj_val *root = cj_doc_get_root(mdoc);
    /* 支持信封 data 或直接根对象 */
    const cj_val *data = cj_obj_get(root, "data");
    const cj_val *m = cj_is_obj(data) ? data : root;
    const cj_val *env = cj_obj_get(m, "enabled");
    if (cj_is_bool(env) && !cj_get_bool(env)) {
        cj_doc_free(mdoc);
        emit_fail(a, j->req, CC_ERR_REJECTED, "当前未开启语音转文字功能");
        return;
    }
    const char *base_url = cj_is_str(cj_obj_get(m, "base_url")) ? cj_get_str(cj_obj_get(m, "base_url")) : "";
    const cj_val *rt = cj_obj_get(m, "runtime_files");
    if (!cj_is_obj(rt)) rt = cj_obj_get(m, "runtime");
    const cj_val *packs = cj_obj_get(m, "packs");
    const cj_val *lid_spec = cj_obj_get(rt, "lid");
    const cj_val *vad_spec = cj_obj_get(rt, "vad");
    const cj_val *para_spec = cj_obj_get(rt, "para");
    if (!cj_is_obj(lid_spec) || !cj_is_obj(vad_spec) || !cj_is_obj(para_spec) || !cj_is_arr(packs)) {
        cj_doc_free(mdoc);
        emit_fail(a, j->req, CC_ERR_PROTOCOL, "语音模型清单格式无效");
        return;
    }

    /* 1. 确保 6.2 MB 运行时文件（lid / vad / para）在本地 */
    char lid_path[1024], vad_path[1024], para_path[1024];
    const cj_val *rt_specs[3] = { lid_spec, vad_spec, para_spec };
    char *rt_outs[3] = { lid_path, vad_path, para_path };
    bool need_rt = false;
    for (int i = 0; i < 3; i++) {
        const char *fn = cj_get_str(cj_obj_get(rt_specs[i], "file"));
        const char *sh = cj_get_str(cj_obj_get(rt_specs[i], "sha256"));
        if (!is_model_cached(a, fn, sh)) need_rt = true;
    }
    if (need_rt) emit_progress(a, j->req, j->key, "runtime", 0.0f, NULL);
    for (int i = 0; i < 3; i++) {
        const char *fn = cj_get_str(cj_obj_get(rt_specs[i], "file"));
        const cj_val *sv = cj_obj_get(rt_specs[i], "size");
        if (!cj_is_num(sv)) sv = cj_obj_get(rt_specs[i], "size_bytes");
        uint64_t sz = cj_is_num(sv) ? (uint64_t)cj_get_sint(sv) : 0;
        const char *sh = cj_get_str(cj_obj_get(rt_specs[i], "sha256"));
        int rc = ensure_model_file(a, j->req, j->key, "runtime", NULL, (double)i / 3.0, 1.0 / 3.0,
                                   base_url, fn, sz, sh, rt_outs[i], 1024, err, sizeof err);
        if (rc != 0) {
            cj_doc_free(mdoc);
            emit_fail(a, j->req, rc, err);
            return;
        }
    }

    /* 2. 解码音频为 16 kHz 单声道 float32 PCM */
    emit_progress(a, j->req, j->key, "transcribing", 0.05f, NULL);
    float *pcm = NULL;
    size_t pcm_n = 0;
    if (pcm_fn(pcm_user, j->audio_path, &pcm, &pcm_n) != 0 || !pcm || pcm_n == 0) {
        free(pcm);
        cj_doc_free(mdoc);
        emit_fail(a, j->req, CC_ERR_IO, "音频文件解码失败");
        return;
    }

    /* 3. 用 tinylid 自动判定语种 */
    char candidates[2048] = { 0 };
    cc_asr_build_candidates(packs, j->ui_lang, candidates, sizeof candidates);
    char detected[64] = { 0 };
    float prob = 0.0f;
    cc_mutex_lock(&a->model_mu);
    if (ensure_lid_loaded(a, lid_path, vad_path, err, sizeof err)) {
        int32_t drc = tinylid_detect(a->lid, pcm, pcm_n, candidates[0] ? candidates : NULL, detected, sizeof detected, &prob);
        if (drc != 1) detected[0] = '\0';
    }
    cc_mutex_unlock(&a->model_mu);

    char pack_file[256] = { 0 }, pack_label[128] = { 0 }, pack_sha[128] = { 0 }, target_lang[64] = { 0 };
    uint64_t pack_size = 0;
    if (!cc_asr_select_pack(packs, detected, j->ui_lang, pack_file, sizeof pack_file, pack_label, sizeof pack_label,
                            &pack_size, pack_sha, sizeof pack_sha, target_lang, sizeof target_lang)) {
        free(pcm);
        cj_doc_free(mdoc);
        emit_fail(a, j->req, CC_ERR_REJECTED, "没有可用的语音识别语言包");
        return;
    }

    /* 4. 按需下载并解压目标语言包 */
    char asr_path[1024] = { 0 };
    if (!is_model_cached(a, pack_file, pack_sha)) emit_progress(a, j->req, j->key, "pack", 0.0f, pack_label);
    int prc = ensure_model_file(a, j->req, j->key, "pack", pack_label, 0.0, 1.0,
                                base_url, pack_file, pack_size, pack_sha, asr_path, sizeof asr_path, err, sizeof err);
    cj_doc_free(mdoc);
    if (prc != 0) {
        free(pcm);
        emit_fail(a, j->req, prc, err);
        return;
    }

    /* 5. 本地离线转写 */
    emit_progress(a, j->req, j->key, "transcribing", 0.1f, pack_label);
    sb_t raw = { 0 };
    int pieces = 0;
    bool ok = true;

    cc_mutex_lock(&a->model_mu);
    if (!ensure_asr_loaded(a, asr_path, vad_path, para_path, err, sizeof err)) {
        ok = false;
    } else if (!sb_put(&raw, "[", 1)) {
        snprintf(err, sizeof err, "内存不足");
        ok = false;
    } else {
        tinyasr_file *f = tinyasr_file_new(a->asr, target_lang, 0, err, sizeof err);
        if (!f) {
            ok = false;
        } else {
            const size_t chunk = 32000;
            size_t off = 0;
            while (off < pcm_n && ok) {
                if (cc_net_cancel_fired(a->cancel)) {
                    snprintf(err, sizeof err, "已取消");
                    ok = false;
                    break;
                }
                size_t n = pcm_n - off;
                if (n > chunk) n = chunk;
                tinyasr_file_push(f, pcm + off, n);
                off += n;
                const char *piece;
                while ((piece = tinyasr_file_next(f)) != NULL) {
                    if (pieces > 0 && !sb_put(&raw, ",", 1)) { ok = false; break; }
                    if (!sb_put(&raw, piece, strlen(piece))) { ok = false; break; }
                    pieces++;
                }
                if (ok) emit_progress(a, j->req, j->key, "transcribing", 0.1f + 0.85f * ((float)off / (float)pcm_n), pack_label);
            }
            if (ok) {
                tinyasr_file_finish(f);
                const char *piece;
                while ((piece = tinyasr_file_next(f)) != NULL) {
                    if (pieces > 0 && !sb_put(&raw, ",", 1)) { ok = false; break; }
                    if (!sb_put(&raw, piece, strlen(piece))) { ok = false; break; }
                    pieces++;
                }
            }
            tinyasr_file_free(f);
        }
    }
    if (ok && !sb_put(&raw, "]", 1)) ok = false;
    cc_mutex_unlock(&a->model_mu);
    free(pcm);

    if (!ok) {
        free(raw.data);
        emit_fail(a, j->req, CC_ERR_PROTOCOL, err[0] ? err : "语音转文字失败");
        return;
    }

    char *text = cc_asr_assemble_pieces(raw.data ? raw.data : "[]");
    free(raw.data);
    if (!text || !text[0]) {
        free(text);
        emit_fail(a, j->req, CC_ERR_PROTOCOL, "未识别到语音内容，请重试");
        return;
    }
    if (j->key && j->key[0]) cache_put(a, j->key, text);
    emit_done(a, j->req, j->key, text, target_lang);
    free(text);
#endif
}

static void asr_worker(void *arg) {
    cc_asr *a = (cc_asr *)arg;
    for (;;) {
        cc_mutex_lock(&a->mu);
        while (!a->stop && !a->head) cc_cond_wait(&a->cv, &a->mu);
        if (a->stop) {
            cc_mutex_unlock(&a->mu);
            break;
        }
        asr_job *j = a->head;
        a->head = j->next;
        if (!a->head) a->tail = NULL;
        cc_mutex_unlock(&a->mu);

        run_job(a, j);
        free(j->key);
        free(j->audio_path);
        free(j->ui_lang);
        free(j);
    }
}

/* ---------------------------------------------------------------- 生命周期与缓存统计清理 */

cc_asr *cc_asr_eng_new(const cc_asr_host *host) {
    if (!host) return NULL;
    cc_asr *a = calloc(1, sizeof *a);
    if (!a) return NULL;
    a->host = *host;
    cc_mutex_init(&a->mu);
    cc_cond_init(&a->cv);
    cc_mutex_init(&a->model_mu);
    cc_mutex_init(&a->cache_mu);
    a->cancel = cc_net_cancel_new();
    if (host->api_base_url) a->api_base = dup_s(host->api_base_url);
    if (host->data_dir && host->data_dir[0]) {
        size_t n = strlen(host->data_dir);
        a->models_dir = malloc(n + 32);
        a->transcripts_path = malloc(n + 40);
        if (a->models_dir) snprintf(a->models_dir, n + 32, "%s" SEP "asr-models", host->data_dir);
        if (a->transcripts_path) snprintf(a->transcripts_path, n + 40, "%s" SEP "asr-transcripts.json", host->data_dir);
    }
    return a;
}

void cc_asr_eng_free(cc_asr *a) {
    if (!a) return;
    cc_mutex_lock(&a->mu);
    a->stop = true;
    if (a->cancel) cc_net_cancel_fire(a->cancel);
    cc_cond_signal(&a->cv);
    bool joined = a->th_started;
    cc_mutex_unlock(&a->mu);
    if (joined) cc_thread_join(&a->th);

    asr_job *j = a->head;
    while (j) {
        asr_job *nx = j->next;
        free(j->key);
        free(j->audio_path);
        free(j->ui_lang);
        free(j);
        j = nx;
    }

#ifdef CHATLY_HAS_TINYASR
    if (a->lid) tinylid_free(a->lid);
    if (a->asr) tinyasr_free(a->asr);
#endif
    for (size_t i = 0; i < a->nentries; i++) {
        free(a->entries[i].key);
        free(a->entries[i].text);
    }
    free(a->entries);
    if (a->cancel) cc_net_cancel_free(a->cancel);
    free(a->models_dir);
    free(a->transcripts_path);
    free(a->api_base);
    cc_mutex_destroy(&a->cache_mu);
    cc_mutex_destroy(&a->model_mu);
    cc_cond_destroy(&a->cv);
    cc_mutex_destroy(&a->mu);
    free(a);
}

void cc_asr_eng_set_pcm_decoder(cc_asr *a, cc_asr_pcm_fn fn, void *user) {
    if (!a) return;
    cc_mutex_lock(&a->mu);
    a->pcm_fn = fn;
    a->pcm_user = user;
    cc_mutex_unlock(&a->mu);
}

cc_req cc_asr_eng_submit(cc_asr *a, const char *key, const char *audio_path, const char *ui_lang) {
    if (!a || !audio_path || !audio_path[0] || !a->host.next_req) return 0;
    asr_job *j = calloc(1, sizeof *j);
    if (!j) return 0;
    j->req = a->host.next_req(a->host.ctx);
    j->key = dup_s(key ? key : "");
    j->audio_path = dup_s(audio_path);
    j->ui_lang = dup_s(ui_lang ? ui_lang : "");
    if (!j->req || !j->key || !j->audio_path || !j->ui_lang) {
        free(j->key);
        free(j->audio_path);
        free(j->ui_lang);
        free(j);
        return 0;
    }

    cc_mutex_lock(&a->mu);
    if (a->stop) {
        cc_mutex_unlock(&a->mu);
        free(j->key);
        free(j->audio_path);
        free(j->ui_lang);
        free(j);
        return 0;
    }
    if (!a->th_started) {
        if (cc_thread_start(&a->th, asr_worker, a) == 0) a->th_started = true;
    }
    if (!a->th_started) {
        cc_mutex_unlock(&a->mu);
        free(j->key);
        free(j->audio_path);
        free(j->ui_lang);
        free(j);
        return 0;
    }
    if (a->tail) a->tail->next = j;
    else a->head = j;
    a->tail = j;
    cc_cond_signal(&a->cv);
    cc_mutex_unlock(&a->mu);
    return j->req;
}

typedef struct {
    const char *dir;
    uint64_t bytes;
} asr_walk_t;

static int asr_walk_fn(void *user, const char *name, uint64_t size, bool is_dir) {
    asr_walk_t *w = (asr_walk_t *)user;
    if (!is_dir) {
        w->bytes += size;
        return 0;
    }
    size_t n = strlen(w->dir) + strlen(name) + 2;
    char *sub = malloc(n);
    if (!sub) return 0;
    snprintf(sub, n, "%s" SEP "%s", w->dir, name);
    asr_walk_t sw = { sub, 0 };
    cc_dir_list(sub, asr_walk_fn, &sw);
    w->bytes += sw.bytes;
    free(sub);
    return 0;
}

uint64_t cc_asr_eng_cache_bytes(cc_asr *a) {
    if (!a) return 0;
    uint64_t total = 0;
    if (a->models_dir) {
        asr_walk_t w = { a->models_dir, 0 };
        cc_dir_list(a->models_dir, asr_walk_fn, &w);
        total += w.bytes;
    }
    if (a->transcripts_path) {
        uint64_t sz = 0;
        if (cc_path_stat(a->transcripts_path, &sz, NULL) == 0) total += sz;
    }
    return total;
}

uint64_t cc_asr_eng_cache_clear(cc_asr *a) {
    if (!a) return 0;
    uint64_t before = cc_asr_eng_cache_bytes(a);
    cc_mutex_lock(&a->model_mu);
#ifdef CHATLY_HAS_TINYASR
    if (a->lid) {
        tinylid_free(a->lid);
        a->lid = NULL;
        a->lid_path[0] = a->lid_vad_path[0] = '\0';
    }
    if (a->asr) {
        tinyasr_free(a->asr);
        a->asr = NULL;
        a->asr_path[0] = a->asr_vad_path[0] = a->asr_para_path[0] = '\0';
    }
#endif
    a->manifest_fetched_s = 0;
    if (a->models_dir && cc_path_exists(a->models_dir)) cc_path_remove_tree(a->models_dir);
    cc_mutex_unlock(&a->model_mu);

    cc_mutex_lock(&a->cache_mu);
    for (size_t i = 0; i < a->nentries; i++) {
        free(a->entries[i].key);
        free(a->entries[i].text);
    }
    a->nentries = 0;
    a->cache_loaded = true;
    if (a->transcripts_path) cc_path_remove(a->transcripts_path);
    cc_mutex_unlock(&a->cache_mu);

    uint64_t after = cc_asr_eng_cache_bytes(a);
    return before > after ? before - after : 0;
}
