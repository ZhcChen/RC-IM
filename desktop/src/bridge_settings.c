/* 设置页纯逻辑（022 T050 本机部分、T053），规则见 bridge_settings.h。 */
#include "bridge_settings.h"

#include <stdio.h>
#include <string.h>

static bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

/* 十进制端口：全是数字、1–65535（最多 5 位，不溢出） */
static bool port_parse(const char *s, size_t n, int *out) {
    if (n == 0 || n > 5) return false;
    int v = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return false;
        v = v * 10 + (s[i] - '0');
    }
    if (v < 1 || v > 65535) return false;
    *out = v;
    return true;
}

bool bset_proxy_parse(const char *text, char *host, size_t host_cap, int *port) {
    if (!text || !host || host_cap == 0 || !port) return false;
    const char *a = text, *e = text + strlen(text);
    while (a < e && is_space(*a)) a++;
    while (e > a && is_space(e[-1])) e--;
    if (a == e) return false;
    const char *colon;
    if (*a == '[') {
        const char *rb = memchr(a, ']', (size_t)(e - a));
        if (!rb || rb + 1 >= e || rb[1] != ':') return false;
        colon = rb + 1;
    } else {
        colon = NULL;
        for (const char *p = a; p < e; p++)
            if (*p == ':') {
                if (colon) return false;   /* 不带方括号的 IPv6 或多余的冒号 */
                colon = p;
            }
        if (!colon) return false;
    }
    size_t hn = (size_t)(colon - a);
    if (hn == 0 || hn >= host_cap) return false;
    for (const char *p = a; p < colon; p++)
        if (is_space(*p)) return false;
    int pv;
    if (!port_parse(colon + 1, (size_t)(e - colon - 1), &pv)) return false;
    memcpy(host, a, hn);
    host[hn] = 0;
    *port = pv;
    return true;
}

void bset_proxy_format(const cc_app_prefs *p, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!p || !p->proxy_host[0]) return;
    if (p->proxy_port >= 1 && p->proxy_port <= 65535) snprintf(out, cap, "%s:%d", p->proxy_host, p->proxy_port);
    else snprintf(out, cap, "%s", p->proxy_host);
}

float bset_font_px(int font_scale) {
    switch (font_scale) {
    case CC_FONT_SMALL: return 13;
    case CC_FONT_LARGE: return 17;
    case CC_FONT_XLARGE: return 19;
    default: return 15;
    }
}

float bset_font_line_h(int font_scale) { return bset_font_px(font_scale) * 1.38f; }

bset_upd_view bset_update_view(const cc_update_status *st, bool checking, int last_result) {
    if (!st) return BSET_UPD_IDLE;
    switch (st->phase) {
    case CC_UPDATE_DOWNLOADING: return BSET_UPD_DOWNLOADING;
    case CC_UPDATE_READY: return BSET_UPD_READY;
    case CC_UPDATE_FAILED:
        if (!st->has_release) break;
        return st->fail == CC_UPDATE_FAIL_CANCELLED ? BSET_UPD_AVAILABLE : BSET_UPD_FAILED;
    case CC_UPDATE_AVAILABLE:
        if (st->has_release) return BSET_UPD_AVAILABLE;
        break;
    default: break;
    }
    if (checking || st->checking) return BSET_UPD_CHECKING;
    if (last_result == CC_UPDATE_RESULT_FAILED) return BSET_UPD_CHECK_FAILED;
    if (st->phase == CC_UPDATE_UP_TO_DATE || last_result == CC_UPDATE_RESULT_NONE) return BSET_UPD_LATEST;
    return BSET_UPD_IDLE;
}

ui_msg_id bset_update_fail_key(int fail) {
    switch (fail) {
    case CC_UPDATE_FAIL_NO_PACKAGE: return I18N_updateFailNoPackage;
    case CC_UPDATE_FAIL_MISSING_CHECKSUM: return I18N_updateFailMissingChecksum;
    case CC_UPDATE_FAIL_SIZE_MISMATCH:
    case CC_UPDATE_FAIL_CHECKSUM_MISMATCH: return I18N_updateFailIntegrity;
    case CC_UPDATE_FAIL_STORAGE: return I18N_updateFailStorage;
    default: return I18N_updateFailNetwork;   /* 网络、地址被拒、没有版本：都是“检查网络后重试” */
    }
}

float bset_update_frac(const cc_update_status *st) {
    if (!st || !st->total) return -1;
    double f = (double)st->done / (double)st->total;
    return (float)(f < 0 ? 0 : f > 1 ? 1 : f);
}

/* 扩展名（不区分大小写）是否为 ext（含点） */
static bool has_ext(const char *path, const char *ext) {
    size_t n = strlen(path), k = strlen(ext);
    if (n <= k) return false;
    for (size_t i = 0; i < k; i++) {
        char c = path[n - k + i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if (c != ext[i]) return false;
    }
    char before = path[n - k - 1];
    return before != '/' && before != '\\';   /* “.exe” 本身不是文件名 */
}

int bset_install_action(const char *platform, const char *path) {
    if (!platform || !path || !*path) return BSET_INSTALL_UNSUPPORTED;
    if (!strcmp(platform, "windows")) return has_ext(path, ".exe") ? BSET_INSTALL_RUN : BSET_INSTALL_UNSUPPORTED;
    if (!strcmp(platform, "macos") || !strcmp(platform, "linux")) return BSET_INSTALL_REVEAL;
    return BSET_INSTALL_UNSUPPORTED;
}

const char *bset_platform(void) {
#if defined(_WIN32)
    return "windows";
#elif defined(__APPLE__)
    return "macos";
#else
    return "linux";
#endif
}

bool bset_log_days_parse(const char *text, int *days) {
    if (!text || !days) return false;
    const char *a = text, *e = text + strlen(text);
    while (a < e && is_space(*a)) a++;
    while (e > a && is_space(e[-1])) e--;
    if (a == e || e - a > 2) return false;
    int v = 0;
    for (const char *p = a; p < e; p++) {
        if (*p < '0' || *p > '9') return false;
        v = v * 10 + (*p - '0');
    }
    if (v < 1 || v > BSET_LOG_DAYS_MAX) return false;
    *days = v;
    return true;
}

void bset_log_default_name(time_t now, char *out, size_t cap) {
    if (!out || cap == 0) return;
    struct tm tmv;
#if defined(_WIN32)
    bool tm_ok = localtime_s(&tmv, &now) == 0;
#else
    bool tm_ok = localtime_r(&now, &tmv) != NULL;
#endif
    if (!tm_ok) {   /* 转换失败：不带时间戳 */
        snprintf(out, cap, "chatly-logs.zip");
        return;
    }
    char ts[32];
    strftime(ts, sizeof ts, "%Y%m%d-%H%M%S", &tmv);
    snprintf(out, cap, "chatly-logs-%s.zip", ts);
}

void bset_format_bytes(uint64_t bytes, char *out, size_t cap) {
    if (!out || cap == 0) return;
    static const char *const U[] = { "KB", "MB", "GB", "TB" };
    if (bytes < 1024) {
        snprintf(out, cap, "%llu B", (unsigned long long)bytes);
        return;
    }
    double v = (double)bytes / 1024.0;
    int u = 0;
    while (v >= 1024.0 && u < 3) {
        v /= 1024.0;
        u++;
    }
    snprintf(out, cap, "%.1f %s", v, U[u]);
}
