/* TinyASR Android JNI bridge -> libtinyasr_jni.so
 * Class: com.redcode.im.androidapp.feature.chat.TinyAsrNative
 * Licensed under GNU GPL v3.0 or later with Section 7 App Store permission.
 */
#define _GNU_SOURCE
#include <jni.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../include/tinyasr.h"
#include "../include/tinylid.h"

static pthread_mutex_t g_asr_mu = PTHREAD_MUTEX_INITIALIZER;

static TinylidModel *g_lid = NULL;
static char g_lid_path[1024] = {0};
static char g_lid_vad_path[1024] = {0};

static tinyasr_models *g_asr = NULL;
static char g_asr_path[1024] = {0};
static char g_asr_vad_path[1024] = {0};
static char g_asr_para_path[1024] = {0};

static int pin_to_big_cores(void) {
#if defined(__linux__) || defined(__ANDROID__)
    int cap[CPU_SETSIZE];
    int n = 0, max_cap = 0, big = 0;
    for (; n < CPU_SETSIZE; n++) {
        char path[64];
        snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpu_capacity", n);
        FILE *f = fopen(path, "r");
        if (!f) break;
        if (fscanf(f, "%d", &cap[n]) != 1) cap[n] = 0;
        fclose(f);
        if (cap[n] > max_cap) max_cap = cap[n];
    }
    cpu_set_t set;
    CPU_ZERO(&set);
    for (int i = 0; i < n; i++) {
        if (max_cap > 0 && cap[i] * 10 >= max_cap * 9) {
            CPU_SET(i, &set);
            big++;
        }
    }
    if (big > 0) sched_setaffinity(0, sizeof set, &set);
    if (big > 4) big = 4;
    return big > 0 ? big : 2;
#else
    return 2;
#endif
}

static uint8_t *read_entire_file(const char *path, size_t *out_len) {
    *out_len = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long sz = ftell(f);
    if (sz <= 0 || sz > 256L * 1024L * 1024L) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) {
        free(buf);
        return NULL;
    }
    *out_len = got;
    return buf;
}

static void throw_runtime(JNIEnv *env, const char *msg) {
    jclass cls = (*env)->FindClass(env, "java/lang/RuntimeException");
    if (cls) (*env)->ThrowNew(env, cls, msg ? msg : "TinyASR native error");
}

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} strbuf;

static int sb_reserve(strbuf *sb, size_t extra) {
    if (sb->len + extra + 1 <= sb->cap) return 1;
    size_t ncap = sb->cap ? sb->cap * 2 : 4096;
    while (ncap < sb->len + extra + 1) ncap *= 2;
    char *p = (char *)realloc(sb->data, ncap);
    if (!p) return 0;
    sb->data = p;
    sb->cap = ncap;
    return 1;
}

static int sb_append(strbuf *sb, const char *s, size_t n) {
    if (!sb_reserve(sb, n)) return 0;
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
    return 1;
}

static int sb_append_piece(strbuf *sb, const char *json, int *count) {
    if (!json || !json[0]) return 1;
    if (*count > 0 && !sb_append(sb, ",", 1)) return 0;
    if (!sb_append(sb, json, strlen(json))) return 0;
    (*count)++;
    return 1;
}

static int ensure_lid_locked(const char *lid_path, const char *vad_path, char *err, size_t err_len) {
    if (g_lid && strcmp(g_lid_path, lid_path) == 0 && strcmp(g_lid_vad_path, vad_path) == 0) {
        return 1;
    }
    if (g_lid) {
        tinylid_free(g_lid);
        g_lid = NULL;
        g_lid_path[0] = 0;
        g_lid_vad_path[0] = 0;
    }
    size_t lid_len = 0, vad_len = 0;
    uint8_t *lid_bytes = read_entire_file(lid_path, &lid_len);
    if (!lid_bytes) {
        snprintf(err, err_len, "failed to read tinylid file: %s", lid_path);
        return 0;
    }
    TinylidModel *m = tinylid_load(lid_bytes, lid_len);
    free(lid_bytes);
    if (!m) {
        snprintf(err, err_len, "invalid tinylid model file");
        return 0;
    }
    if (vad_path && vad_path[0]) {
        uint8_t *vad_bytes = read_entire_file(vad_path, &vad_len);
        if (!vad_bytes) {
            tinylid_free(m);
            snprintf(err, err_len, "failed to read vad file: %s", vad_path);
            return 0;
        }
        int rc = tinylid_set_vad(m, vad_bytes, vad_len);
        free(vad_bytes);
        if (rc != 0) {
            tinylid_free(m);
            snprintf(err, err_len, "invalid silero vad model file");
            return 0;
        }
    }
    int threads = pin_to_big_cores();
    tinylid_set_threads(m, (uint32_t)threads);
    g_lid = m;
    snprintf(g_lid_path, sizeof g_lid_path, "%s", lid_path);
    snprintf(g_lid_vad_path, sizeof g_lid_vad_path, "%s", vad_path ? vad_path : "");
    return 1;
}

static int ensure_asr_locked(const char *asr_path, const char *vad_path, const char *para_path,
                             char *err, size_t err_len) {
    const char *pp = para_path ? para_path : "";
    if (g_asr && strcmp(g_asr_path, asr_path) == 0 && strcmp(g_asr_vad_path, vad_path) == 0 &&
        strcmp(g_asr_para_path, pp) == 0) {
        return 1;
    }
    if (g_asr) {
        tinyasr_free(g_asr);
        g_asr = NULL;
        g_asr_path[0] = 0;
        g_asr_vad_path[0] = 0;
        g_asr_para_path[0] = 0;
    }
    tinyasr_models *m = tinyasr_load_file(asr_path, vad_path, err, err_len);
    if (!m) return 0;
    if (pp[0]) {
        if (tinyasr_set_para_file(m, pp, err, err_len) != 1) {
            /* 段落模型加载失败不阻断转文字，仅回退为无自动分段 */
            tinyasr_set_para(m, NULL, 0, NULL, 0);
        }
    }
    int threads = pin_to_big_cores();
    tinyasr_set_threads(m, (uint32_t)threads);
    g_asr = m;
    snprintf(g_asr_path, sizeof g_asr_path, "%s", asr_path);
    snprintf(g_asr_vad_path, sizeof g_asr_vad_path, "%s", vad_path);
    snprintf(g_asr_para_path, sizeof g_asr_para_path, "%s", pp);
    return 1;
}

JNIEXPORT jint JNICALL
Java_com_redcode_im_androidapp_feature_chat_TinyAsrNative_nativeVersion(JNIEnv *env, jclass cls) {
    (void)env;
    (void)cls;
    return (jint)tinyasr_version();
}

JNIEXPORT jstring JNICALL
Java_com_redcode_im_androidapp_feature_chat_TinyAsrNative_nativeDetectLanguage(
    JNIEnv *env, jclass cls, jstring jLidPath, jstring jVadPath, jfloatArray jPcm, jstring jCandidates) {
    (void)cls;
    if (!jLidPath || !jPcm) {
        throw_runtime(env, "lidPath and pcm must not be null");
        return NULL;
    }
    const char *lid_path = (*env)->GetStringUTFChars(env, jLidPath, NULL);
    const char *vad_path = jVadPath ? (*env)->GetStringUTFChars(env, jVadPath, NULL) : NULL;
    const char *candidates = jCandidates ? (*env)->GetStringUTFChars(env, jCandidates, NULL) : NULL;
    jsize n = (*env)->GetArrayLength(env, jPcm);
    jfloat *pcm = n > 0 ? (*env)->GetFloatArrayElements(env, jPcm, NULL) : NULL;

    char err[512] = {0};
    char lang[64] = {0};
    float prob = 0.0f;
    int detected = 0;
    int ok = 1;

    pthread_mutex_lock(&g_asr_mu);
    if (!ensure_lid_locked(lid_path, vad_path ? vad_path : "", err, sizeof err)) {
        ok = 0;
    } else if (pcm && n > 0) {
        int32_t rc = tinylid_detect(g_lid, pcm, (size_t)n, candidates, lang, sizeof lang, &prob);
        if (rc == 1 && lang[0]) {
            detected = 1;
        } else if (rc < 0) {
            snprintf(err, sizeof err, "tinylid_detect failed (%d)", (int)rc);
            ok = 0;
        }
    }
    pthread_mutex_unlock(&g_asr_mu);

    if (pcm) (*env)->ReleaseFloatArrayElements(env, jPcm, pcm, JNI_ABORT);
    if (candidates) (*env)->ReleaseStringUTFChars(env, jCandidates, candidates);
    if (vad_path) (*env)->ReleaseStringUTFChars(env, jVadPath, vad_path);
    (*env)->ReleaseStringUTFChars(env, jLidPath, lid_path);

    if (!ok) {
        throw_runtime(env, err);
        return NULL;
    }
    if (!detected) return NULL;
    char out[96];
    snprintf(out, sizeof out, "%s:%.4f", lang, prob);
    return (*env)->NewStringUTF(env, out);
}

JNIEXPORT jstring JNICALL
Java_com_redcode_im_androidapp_feature_chat_TinyAsrNative_nativeTranscribeFile(
    JNIEnv *env, jclass cls, jstring jAsrPath, jstring jVadPath, jstring jParaPath,
    jstring jLang, jfloatArray jPcm, jobject jCallback) {
    (void)cls;
    if (!jAsrPath || !jVadPath || !jLang || !jPcm) {
        throw_runtime(env, "asrPath, vadPath, lang and pcm must not be null");
        return NULL;
    }
    const char *asr_path = (*env)->GetStringUTFChars(env, jAsrPath, NULL);
    const char *vad_path = (*env)->GetStringUTFChars(env, jVadPath, NULL);
    const char *para_path = jParaPath ? (*env)->GetStringUTFChars(env, jParaPath, NULL) : NULL;
    const char *lang = (*env)->GetStringUTFChars(env, jLang, NULL);
    jsize total_samples = (*env)->GetArrayLength(env, jPcm);
    jfloat *pcm = total_samples > 0 ? (*env)->GetFloatArrayElements(env, jPcm, NULL) : NULL;

    jmethodID cb_mid = NULL;
    if (jCallback) {
        jclass cb_cls = (*env)->GetObjectClass(env, jCallback);
        if (cb_cls) cb_mid = (*env)->GetMethodID(env, cb_cls, "onProgress", "(F)V");
    }

    char err[512] = {0};
    strbuf sb = {0};
    int piece_count = 0;
    int ok = 1;

    pthread_mutex_lock(&g_asr_mu);
    if (!ensure_asr_locked(asr_path, vad_path, para_path, err, sizeof err)) {
        ok = 0;
    } else if (!sb_append(&sb, "[", 1)) {
        snprintf(err, sizeof err, "out of memory");
        ok = 0;
    } else if (pcm && total_samples > 0) {
        tinyasr_file *f = tinyasr_file_new(g_asr, lang, 0, err, sizeof err);
        if (!f) {
            ok = 0;
        } else {
            const jsize chunk = 32000; /* 2 秒 @ 16 kHz */
            jsize offset = 0;
            while (offset < total_samples && ok) {
                jsize n = total_samples - offset;
                if (n > chunk) n = chunk;
                tinyasr_file_push(f, pcm + offset, (size_t)n);
                offset += n;
                const char *piece;
                while ((piece = tinyasr_file_next(f)) != NULL) {
                    if (!sb_append_piece(&sb, piece, &piece_count)) {
                        snprintf(err, sizeof err, "out of memory");
                        ok = 0;
                        break;
                    }
                }
                if (cb_mid && ok) {
                    float prog = (float)offset / (float)total_samples * 0.9f;
                    (*env)->CallVoidMethod(env, jCallback, cb_mid, prog);
                }
            }
            if (ok) {
                tinyasr_file_finish(f);
                const char *piece;
                while ((piece = tinyasr_file_next(f)) != NULL) {
                    if (!sb_append_piece(&sb, piece, &piece_count)) {
                        snprintf(err, sizeof err, "out of memory");
                        ok = 0;
                        break;
                    }
                }
                if (cb_mid && ok) (*env)->CallVoidMethod(env, jCallback, cb_mid, 1.0f);
            }
            tinyasr_file_free(f);
        }
    }
    if (ok && !sb_append(&sb, "]", 1)) {
        snprintf(err, sizeof err, "out of memory");
        ok = 0;
    }
    pthread_mutex_unlock(&g_asr_mu);

    if (pcm) (*env)->ReleaseFloatArrayElements(env, jPcm, pcm, JNI_ABORT);
    (*env)->ReleaseStringUTFChars(env, jLang, lang);
    if (para_path) (*env)->ReleaseStringUTFChars(env, jParaPath, para_path);
    (*env)->ReleaseStringUTFChars(env, jVadPath, vad_path);
    (*env)->ReleaseStringUTFChars(env, jAsrPath, asr_path);

    if (!ok) {
        free(sb.data);
        throw_runtime(env, err);
        return NULL;
    }
    jstring result = (*env)->NewStringUTF(env, sb.data ? sb.data : "[]");
    free(sb.data);
    return result;
}

JNIEXPORT void JNICALL
Java_com_redcode_im_androidapp_feature_chat_TinyAsrNative_nativeReleaseCache(JNIEnv *env, jclass cls) {
    (void)env;
    (void)cls;
    pthread_mutex_lock(&g_asr_mu);
    if (g_lid) {
        tinylid_free(g_lid);
        g_lid = NULL;
        g_lid_path[0] = 0;
        g_lid_vad_path[0] = 0;
    }
    if (g_asr) {
        tinyasr_free(g_asr);
        g_asr = NULL;
        g_asr_path[0] = 0;
        g_asr_vad_path[0] = 0;
        g_asr_para_path[0] = 0;
    }
    pthread_mutex_unlock(&g_asr_mu);
}
