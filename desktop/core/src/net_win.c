/* 网络层 Windows 后端：WinHTTP 同步模式（HTTP 与 WinHttpWebSocket*）。
 *
 * - 代理：自动模式用 WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY（Windows 8.1+，跟随系统设置、WPAD 与 PAC）；手动为命名代理；直连不用代理。
 * - TLS 与证书信任由系统（Schannel + 系统证书库）负责。
 * - 放弃：进行中的连接与请求句柄都登记在 cc_net 里；cc_net_abort_all 在任意线程关闭它们，
 *   阻塞中的 WinHTTP 同步调用随即以 ERROR_WINHTTP_OPERATION_CANCELLED 返回（WinHTTP 文档允许跨线程关闭句柄来取消）。
 * - WebSocket：升级后起一个读线程，拼接分片、校验大小与 UTF-8，把完整消息放进 netq；收发并行（WinHTTP 允许各一个）。
 *   发送与关闭握手（WinHttpWebSocketShutdown）共用一把锁，避免两个线程同时发送。 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chatly_core.h"
#include "log.h"
#include "net.h"
#include "netq.h"
#include "thread.h"
#include "utf8.h"

const char *cc_net_backend(void) { return "WinHTTP"; }

/* ---------------------------------------------------------------- 句柄登记（供放弃） */

typedef struct href {
    struct href *next;
    HINTERNET h;
    bool closed;    /* 已被 abort_all 或截止定时器关闭 */
    bool timed_out; /* 由截止定时器关闭 */
} href;

typedef struct oldsess {
    struct oldsess *next;
    HINTERNET h;
} oldsess;

struct cc_net {
    HINTERNET session; /* 新连接都开在它上面；切换代理时在 mu 里替换 */
    oldsess *retired;  /* 切换代理前的旧会话：其下的连接可能还在用，销毁时才关 */
    wchar_t *ua;
    cc_mutex mu;
    bool aborted;
    href *active;
};

/* 登记一个刚打开的句柄；已放弃时立即关闭它并返回 false */
static bool track(cc_net *n, href *r, HINTERNET h) {
    r->h = h;
    r->closed = false;
    r->timed_out = false;
    cc_mutex_lock(&n->mu);
    bool ok = !n->aborted;
    if (ok) {
        r->next = n->active;
        n->active = r;
    }
    cc_mutex_unlock(&n->mu);
    if (!ok) {
        WinHttpCloseHandle(h);
        r->h = NULL;
    }
    return ok;
}

/* 注销并关闭（abort_all 已关闭的不再关闭） */
static void untrack(cc_net *n, href *r) {
    if (!r->h) return;
    cc_mutex_lock(&n->mu);
    for (href **p = &n->active; *p; p = &(*p)->next) {
        if (*p == r) {
            *p = r->next;
            break;
        }
    }
    if (!r->closed) WinHttpCloseHandle(r->h);
    r->h = NULL;
    cc_mutex_unlock(&n->mu);
}

/* 在 n->mu 下取仍可用的句柄值（已被 abort_all、截止定时器或 free 关闭则为 NULL），调用方用返回值而不是再读 r->h。
 * 只缩小“查过之后被别的线程关闭”的窗口，不能消除：不能持锁调用可能阻塞的 WinHTTP 函数，否则与 abort_all、free 死锁；
 * 窗口内被关闭时 WinHTTP 一般返回 ERROR_INVALID_HANDLE，按连接失效处理。 */
static HINTERNET href_get(cc_net *n, href *r) {
    cc_mutex_lock(&n->mu);
    HINTERNET h = r->closed ? NULL : r->h;
    cc_mutex_unlock(&n->mu);
    return h;
}

static bool is_aborted(cc_net *n) {
    cc_mutex_lock(&n->mu);
    bool a = n->aborted;
    cc_mutex_unlock(&n->mu);
    return a;
}

/* ---- 截止定时器：WinHTTP 的超时按步计算（连接、发送、接收各自计时），实测 500 ms 的设置总共要 4.7 s 才返回。
 * 用系统线程池定时器在截止时刻关闭请求句柄，得到与 macOS 一致的总时长语义。 */

typedef struct {
    cc_net *n;
    href *r;
} deadline_ctx;

/* 单个请求取消：与截止定时器一样关闭请求句柄，但不记超时（在令牌的锁内调用，不阻塞） */
static void cancel_fire(void *p) {
    deadline_ctx *d = (deadline_ctx *)p;
    cc_mutex_lock(&d->n->mu);
    if (d->r->h && !d->r->closed) {
        WinHttpCloseHandle(d->r->h);
        d->r->closed = true;
    }
    cc_mutex_unlock(&d->n->mu);
}

static VOID CALLBACK deadline_fire(PVOID p, BOOLEAN fired) {
    (void)fired;
    deadline_ctx *d = (deadline_ctx *)p;
    cc_mutex_lock(&d->n->mu);
    if (d->r->h && !d->r->closed) {
        WinHttpCloseHandle(d->r->h);
        d->r->closed = true;
        d->r->timed_out = true;
    }
    cc_mutex_unlock(&d->n->mu);
}

/* 启动定时器；失败返回 NULL（只剩 WinHTTP 自己的按步超时） */
static HANDLE deadline_start(deadline_ctx *d, cc_net *n, href *r, int ms) {
    d->n = n;
    d->r = r;
    HANDLE t = NULL;
    if (!CreateTimerQueueTimer(&t, NULL, deadline_fire, d, (DWORD)ms, 0, WT_EXECUTEONLYONCE)) {
        cc_log(CC_LOG_WARN, "net", "deadline CreateTimerQueueTimer failed err=%lu ms=%d", (unsigned long)GetLastError(), ms);
        return NULL;
    }
    return t;
}

/* 停止定时器并等待正在执行的回调结束（之后才能注销句柄、释放 d） */
static void deadline_stop(HANDLE t) {
    if (t) DeleteTimerQueueTimer(NULL, t, INVALID_HANDLE_VALUE);
}

/* ---- 停顿看门狗（传输用，stall_ms > 0）：WinHTTP 的单步接收超时实测不触发（服务端中途停 1.5 s、设 300 ms 仍等到了数据），
 * 改为周期定时器检查最近一次收发的时刻，超过 stall_ms 就关闭请求句柄并记为超时。 */
typedef struct {
    cc_net *n;
    href *r;
    int stall_ms;
    volatile LONG64 last; /* 最近一次收发的 cc_now_ms() */
} stall_ctx;

static VOID CALLBACK stall_check(PVOID p, BOOLEAN fired) {
    (void)fired;
    stall_ctx *d = (stall_ctx *)p;
    uint64_t last = (uint64_t)InterlockedCompareExchange64(&d->last, 0, 0);
    if (cc_now_ms() - last < (uint64_t)d->stall_ms) return;
    cc_mutex_lock(&d->n->mu);
    if (d->r->h && !d->r->closed) {
        WinHttpCloseHandle(d->r->h);
        d->r->closed = true;
        d->r->timed_out = true;
    }
    cc_mutex_unlock(&d->n->mu);
}

static void stall_touch(stall_ctx *d) {
    if (d) InterlockedExchange64(&d->last, (LONG64)cc_now_ms());
}

static HANDLE stall_start(stall_ctx *d, cc_net *n, href *r, int ms) {
    d->n = n;
    d->r = r;
    d->stall_ms = ms;
    stall_touch(d);
    DWORD period = (DWORD)(ms / 4 < 20 ? 20 : ms / 4 > 250 ? 250 : ms / 4);
    HANDLE t = NULL;
    if (!CreateTimerQueueTimer(&t, NULL, stall_check, d, period, period, 0)) {
        cc_log(CC_LOG_WARN, "net", "stall CreateTimerQueueTimer failed err=%lu ms=%d", (unsigned long)GetLastError(), ms);
        return NULL;
    }
    return t;
}

/* ---------------------------------------------------------------- 工具 */

static void set_err(char *err, size_t cap, const char *msg) {
    if (err && cap) snprintf(err, cap, "%s", msg);
}

/* UTF-8 → UTF-16（n 为 -1 时到 0 结尾）。malloc 分配，失败返回 NULL。 */
static wchar_t *widen(const char *s, int n) {
    int wn = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, n, NULL, 0);
    if (wn <= 0 && !(n == 0)) return NULL;
    wchar_t *w = malloc(((size_t)wn + 1) * sizeof *w);
    if (!w) return NULL;
    if (wn > 0) MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, n, w, wn);
    w[wn] = 0;
    return w;
}

static int map_error(DWORD e) {
    switch (e) {
    case ERROR_WINHTTP_TIMEOUT: return CC_ERR_TIMEOUT;
    case ERROR_WINHTTP_OPERATION_CANCELLED: return CC_ERR_ABORTED;
    case ERROR_WINHTTP_INVALID_URL:
    case ERROR_WINHTTP_UNRECOGNIZED_SCHEME: return CC_ERR_INVALID;
    case ERROR_NOT_ENOUGH_MEMORY:
    case ERROR_OUTOFMEMORY: return CC_ERR_NOMEM;
    case ERROR_WINHTTP_SECURE_FAILURE:
    case ERROR_WINHTTP_SECURE_CHANNEL_ERROR:
    case ERROR_WINHTTP_SECURE_INVALID_CERT:
    case ERROR_WINHTTP_SECURE_CERT_DATE_INVALID:
    case ERROR_WINHTTP_SECURE_CERT_CN_INVALID:
    case ERROR_WINHTTP_SECURE_INVALID_CA:
    case ERROR_WINHTTP_SECURE_CERT_REV_FAILED:
    case ERROR_WINHTTP_SECURE_CERT_REVOKED:
    case ERROR_WINHTTP_SECURE_CERT_WRONG_USAGE:
    case ERROR_WINHTTP_CLIENT_AUTH_CERT_NEEDED: return CC_ERR_TLS;
    case ERROR_WINHTTP_INVALID_SERVER_RESPONSE:
    case ERROR_WINHTTP_INVALID_HEADER:
    case ERROR_WINHTTP_HEADER_NOT_FOUND: return CC_ERR_PROTOCOL;
    default: return CC_ERR_NETWORK;
    }
}

static const char *error_name(DWORD e) {
    switch (e) {
    case ERROR_WINHTTP_TIMEOUT: return "超时";
    case ERROR_WINHTTP_OPERATION_CANCELLED: return "已取消";
    case ERROR_WINHTTP_NAME_NOT_RESOLVED: return "域名解析失败";
    case ERROR_WINHTTP_CANNOT_CONNECT: return "无法连接";
    case ERROR_WINHTTP_CONNECTION_ERROR: return "连接中断";
    case ERROR_WINHTTP_SECURE_FAILURE: return "TLS 证书校验失败";
    case ERROR_WINHTTP_INVALID_SERVER_RESPONSE: return "服务端响应无效";
    default: return "网络错误";
    }
}

static void describe(DWORD e, char *out, size_t cap) {
    if (out && cap) snprintf(out, cap, "%s（WinHTTP %lu）", error_name(e), (unsigned long)e);
}

/* 失败时的返回码：已放弃一律 ABORTED（被关闭的句柄可能报各种错误） */
static int fail_code(cc_net *n, DWORD e) { return is_aborted(n) ? CC_ERR_ABORTED : map_error(e); }

/* ---------------------------------------------------------------- 会话 */

/* 按代理模式打开会话并限定 TLS 版本；失败返回 NULL（GetLastError 可读） */
static HINTERNET open_session(const wchar_t *ua, cc_proxy_mode mode, const char *host, int port) {
    HINTERNET h = NULL;
    if (mode == CC_PROXY_MANUAL && host && *host && port > 0 && port < 65536) {
        char hp[300];
        snprintf(hp, sizeof hp, "%s:%d", host, port);
        wchar_t *whp = widen(hp, -1);
        if (whp) h = WinHttpOpen(ua, WINHTTP_ACCESS_TYPE_NAMED_PROXY, whp, L"<local>", 0);
        free(whp);
    } else if (mode == CC_PROXY_AUTO) {
        h = WinHttpOpen(ua, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!h) /* 早于 8.1 的系统没有自动模式：退回系统默认代理设置 */
            h = WinHttpOpen(ua, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    } else {
        /* 手动但地址无效时按直连（与 net.h 约定一致） */
        h = WinHttpOpen(ua, WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    }
    if (!h) return NULL;
    /* 只用 TLS 1.2/1.3（不支持 1.3 的系统设置会失败，退回只用 1.2） */
    DWORD protos = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protos, sizeof protos)) {
        protos = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protos, sizeof protos);
    }
    return h;
}

cc_net *cc_net_create(const cc_net_config *cfg, char *err, size_t errcap) {
    cc_net *n = calloc(1, sizeof *n);
    if (n) n->ua = widen(cfg && cfg->user_agent ? cfg->user_agent : "Chatly", -1);
    if (!n || !n->ua) {
        free(n);
        set_err(err, errcap, "内存不足");
        return NULL;
    }
    n->session = open_session(n->ua, cfg ? cfg->proxy_mode : CC_PROXY_AUTO, cfg ? cfg->proxy_host : NULL,
                              cfg ? cfg->proxy_port : 0);
    if (!n->session) {
        if (err && errcap) snprintf(err, errcap, "WinHttpOpen 失败（%lu）", (unsigned long)GetLastError());
        free(n->ua);
        free(n);
        return NULL;
    }
    cc_mutex_init(&n->mu);
    return n;
}

int cc_net_set_proxy(cc_net *n, cc_proxy_mode mode, const char *host, int port, char *err, size_t errcap) {
    if (!n) return CC_ERR_INVALID;
    oldsess *o = malloc(sizeof *o);
    HINTERNET h = o ? open_session(n->ua, mode, host, port) : NULL;
    if (!h) {
        bool nomem = !o;
        if (nomem) set_err(err, errcap, "内存不足");
        else if (err && errcap) snprintf(err, errcap, "WinHttpOpen 失败（%lu）", (unsigned long)GetLastError());
        free(o);
        return nomem ? CC_ERR_NOMEM : CC_ERR_NETWORK;
    }
    cc_mutex_lock(&n->mu);
    bool aborted = n->aborted;
    if (!aborted) {
        /* 旧会话不立即关：其下进行中的连接（含 WebSocket）照常跑完；它们都登记在 active 里，放弃时照样能关 */
        o->h = n->session;
        o->next = n->retired;
        n->retired = o;
        n->session = h;
    }
    cc_mutex_unlock(&n->mu);
    if (aborted) {
        WinHttpCloseHandle(h);
        free(o);
        set_err(err, errcap, "已放弃");
        return CC_ERR_ABORTED;
    }
    return 0;
}

void cc_net_abort_all(cc_net *n) {
    if (!n) return;
    cc_mutex_lock(&n->mu);
    n->aborted = true;
    for (href *r = n->active; r; r = r->next) {
        if (!r->closed) {
            WinHttpCloseHandle(r->h);
            r->closed = true;
        }
    }
    cc_mutex_unlock(&n->mu);
}

void cc_net_destroy(cc_net *n) {
    if (!n) return;
    cc_net_abort_all(n);
    WinHttpCloseHandle(n->session);
    for (oldsess *o = n->retired; o;) {
        oldsess *next = o->next;
        WinHttpCloseHandle(o->h);
        free(o);
        o = next;
    }
    cc_mutex_destroy(&n->mu);
    free(n->ua);
    free(n);
}

/* ---------------------------------------------------------------- 请求 */

typedef struct {
    href conn, req;
    bool secure;
} winreq;

/* 打开连接与请求句柄并完成通用设置。ws 为真时接受 ws/wss（换成 http/https），并请求升级。 */
static int open_request(cc_net *n, winreq *w, const char *url, const char *method, bool ws, bool decompress,
                        int timeout, const char *const *headers, char *err, size_t errcap) {
    memset(w, 0, sizeof *w);
    if (!url || !*url) {
        set_err(err, errcap, "地址无效");
        return CC_ERR_INVALID;
    }
    /* 协议名大小写不敏感；ws/wss 只在 WebSocket 时接受 */
    const char *rest = NULL;
    if (_strnicmp(url, "https://", 8) == 0) { w->secure = true; rest = url + 8; }
    else if (_strnicmp(url, "http://", 7) == 0) rest = url + 7;
    else if (ws && _strnicmp(url, "wss://", 6) == 0) { w->secure = true; rest = url + 6; }
    else if (ws && _strnicmp(url, "ws://", 5) == 0) rest = url + 5;
    if (!rest) {
        set_err(err, errcap, ws ? "地址无效（只支持 ws/wss/http/https）" : "地址无效（只支持 http/https）");
        return CC_ERR_INVALID;
    }
    for (const char *const *h = headers; h && *h; h++) {
        if (!cc_net_header_ok(*h)) {
            set_err(err, errcap, "请求头格式无效");
            return CC_ERR_INVALID;
        }
    }
    size_t rl = strlen(rest);
    char *norm = malloc(rl + 9);
    if (!norm) {
        set_err(err, errcap, "内存不足");
        return CC_ERR_NOMEM;
    }
    snprintf(norm, rl + 9, "%s%s", w->secure ? "https://" : "http://", rest);
    wchar_t *wurl = widen(norm, -1);
    free(norm);
    if (!wurl) {
        set_err(err, errcap, "地址无效（不是合法 UTF-8）");
        return CC_ERR_INVALID;
    }
    URL_COMPONENTS uc;
    memset(&uc, 0, sizeof uc);
    uc.dwStructSize = sizeof uc;
    uc.dwHostNameLength = (DWORD)-1;
    uc.dwUrlPathLength = (DWORD)-1;
    uc.dwExtraInfoLength = (DWORD)-1;
    if (!WinHttpCrackUrl(wurl, 0, 0, &uc) || !uc.dwHostNameLength) {
        free(wurl);
        set_err(err, errcap, "地址无效");
        return CC_ERR_INVALID;
    }
    wchar_t host[256];
    if (uc.dwHostNameLength >= 256) {
        free(wurl);
        set_err(err, errcap, "主机名过长");
        return CC_ERR_INVALID;
    }
    memcpy(host, uc.lpszHostName, uc.dwHostNameLength * sizeof(wchar_t));
    host[uc.dwHostNameLength] = 0;
    /* 路径 + 查询串；空路径为 "/" */
    size_t pl = uc.dwUrlPathLength + uc.dwExtraInfoLength;
    wchar_t *path = malloc((pl + 2) * sizeof(wchar_t));
    if (!path) {
        free(wurl);
        set_err(err, errcap, "内存不足");
        return CC_ERR_NOMEM;
    }
    size_t o = 0;
    if (!uc.dwUrlPathLength) path[o++] = L'/';
    memcpy(path + o, uc.lpszUrlPath, uc.dwUrlPathLength * sizeof(wchar_t));
    o += uc.dwUrlPathLength;
    memcpy(path + o, uc.lpszExtraInfo, uc.dwExtraInfoLength * sizeof(wchar_t));
    o += uc.dwExtraInfoLength;
    path[o] = 0;
    INTERNET_PORT port = uc.nPort;
    free(wurl);

    int rc = 0;
    wchar_t *wmethod = widen(method ? method : "GET", -1);
    cc_mutex_lock(&n->mu);
    HINTERNET sess = n->session; /* 切换代理会在锁里替换；旧会话销毁前不关，取到后可放心在锁外用 */
    cc_mutex_unlock(&n->mu);
    HINTERNET c = wmethod ? WinHttpConnect(sess, host, port, 0) : NULL;
    if (!c) {
        DWORD e = GetLastError();
        free(path);
        free(wmethod);
        describe(e, err, errcap);
        return wmethod ? fail_code(n, e) : CC_ERR_NOMEM;
    }
    if (!track(n, &w->conn, c)) {
        free(path);
        free(wmethod);
        set_err(err, errcap, "已放弃");
        return CC_ERR_ABORTED;
    }
    HINTERNET r = WinHttpOpenRequest(c, wmethod, path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                     w->secure ? WINHTTP_FLAG_SECURE : 0);
    DWORD oe = GetLastError();
    free(path);
    free(wmethod);
    if (!r) {
        describe(oe, err, errcap);
        return fail_code(n, oe);
    }
    if (!track(n, &w->req, r)) {
        set_err(err, errcap, "已放弃");
        return CC_ERR_ABORTED;
    }
    WinHttpSetTimeouts(r, timeout, timeout, timeout, timeout);
    DWORD feat = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES; /* 与 macOS 一致：不跟随重定向、不存 cookie */
    WinHttpSetOption(r, WINHTTP_OPTION_DISABLE_FEATURE, &feat, sizeof feat);
    if (ws) {
        if (!WinHttpSetOption(r, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, NULL, 0)) {
            DWORD e = GetLastError();
            describe(e, err, errcap);
            return fail_code(n, e);
        }
    } else if (decompress) { /* 写文件的下载不解压：落盘的必须是原始字节，长度与哈希才对得上 */
        DWORD dec = WINHTTP_DECOMPRESSION_FLAG_ALL; /* 自动解压 gzip/deflate（8.1+；失败就不解压，不影响） */
        WinHttpSetOption(r, WINHTTP_OPTION_DECOMPRESSION, &dec, sizeof dec);
    }
    if (headers && *headers) {
        size_t total = 0;
        for (const char *const *h = headers; *h; h++) total += strlen(*h) + 2;
        char *joined = malloc(total + 1);
        if (!joined) {
            set_err(err, errcap, "内存不足");
            return CC_ERR_NOMEM;
        }
        size_t jo = 0;
        for (const char *const *h = headers; *h; h++) {
            size_t hl = strlen(*h);
            memcpy(joined + jo, *h, hl);
            jo += hl;
            joined[jo++] = '\r';
            joined[jo++] = '\n';
        }
        joined[jo] = 0;
        wchar_t *wh = widen(joined, -1);
        free(joined);
        if (!wh || !WinHttpAddRequestHeaders(r, wh, (DWORD)-1L, WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE)) {
            free(wh);
            set_err(err, errcap, "请求头无效");
            return CC_ERR_INVALID;
        }
        free(wh);
    }
    return rc;
}

static void close_request(cc_net *n, winreq *w) {
    untrack(n, &w->req);
    untrack(n, &w->conn);
}

/* 响应头原文（UTF-8，去掉状态行）；拿不到返回 NULL */
static char *query_head(HINTERNET r) {
    DWORD bytes = 0;
    WinHttpQueryHeaders(r, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, NULL, &bytes, WINHTTP_NO_HEADER_INDEX);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || bytes == 0) return NULL;
    wchar_t *w = malloc(bytes + sizeof(wchar_t));
    if (!w) return NULL;
    if (!WinHttpQueryHeaders(r, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, w, &bytes,
                             WINHTTP_NO_HEADER_INDEX)) {
        free(w);
        return NULL;
    }
    int wn = (int)(bytes / sizeof(wchar_t));
    w[wn] = 0;
    const wchar_t *start = w;
    const wchar_t *eol = wcsstr(w, L"\r\n"); /* 第一行是状态行 */
    if (eol) start = eol + 2;
    int n = WideCharToMultiByte(CP_UTF8, 0, start, -1, NULL, 0, NULL, NULL);
    char *out = n > 0 ? malloc((size_t)n) : NULL;
    if (out) WideCharToMultiByte(CP_UTF8, 0, start, -1, out, n, NULL, NULL);
    free(w);
    return out;
}

static void report_progress(const cc_net_req *q, uint64_t sent, uint64_t stotal, uint64_t recv, uint64_t rtotal) {
    if (q->progress) q->progress(q->progress_ctx, sent, stotal, recv, rtotal);
}

static long query_status(HINTERNET r) {
    DWORD status = 0, len = sizeof status;
    if (!WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                             &status, &len, WINHTTP_NO_HEADER_INDEX))
        return 0;
    return (long)status;
}

/* ---------------------------------------------------------------- HTTP */

int cc_net_http(cc_net *n, const cc_net_req *req, cc_net_resp *resp) {
    memset(resp, 0, sizeof *resp);
    resp->body = calloc(1, 1);
    if (!resp->body) {
        set_err(resp->error, sizeof resp->error, "内存不足");
        return CC_ERR_NOMEM;
    }
    if (!n || !req) {
        set_err(resp->error, sizeof resp->error, "参数无效");
        return CC_ERR_INVALID;
    }
    if (is_aborted(n)) {
        set_err(resp->error, sizeof resp->error, "已放弃");
        return CC_ERR_ABORTED;
    }
    if (cc_net_cancel_fired(req->cancel)) {
        set_err(resp->error, sizeof resp->error, "已取消");
        return CC_ERR_ABORTED;
    }
    uint64_t t0 = cc_now_ms();
    /* 传输（stall_ms > 0）：WinHTTP 的单次收发超时即“停顿多久算超时”；总时长 timeout_ms 为 0 时不限 */
    int timeout = req->timeout_ms > 0 ? req->timeout_ms : req->stall_ms > 0 ? 0 : 15000;
    int op_timeout = req->stall_ms > 0 ? req->stall_ms : timeout;
    /* 写文件时 max_body 管文件总长，内存里只放非 2xx 的错误正文 */
    size_t max = req->max_body && !req->out_path ? req->max_body : (size_t)8 << 20;
    if (max > CC_NET_MAX_LIMIT) max = CC_NET_MAX_LIMIT;
    winreq w;
    int rc = open_request(n, &w, req->url, req->method, false, !req->out_path, op_timeout, req->headers, resp->error, sizeof resp->error);
    if (rc != 0) {
        close_request(n, &w);
        return rc;
    }
    deadline_ctx dctx;
    HANDLE timer = timeout ? deadline_start(&dctx, n, &w.req, timeout) : NULL;
    stall_ctx sctx;
    HANDLE stall_timer = req->stall_ms > 0 ? stall_start(&sctx, n, &w.req, req->stall_ms) : NULL;
    stall_ctx *st = stall_timer ? &sctx : NULL;
    /* 取消：在令牌的锁内关闭请求句柄（与截止定时器同样的方式，只是不记超时） */
    deadline_ctx cctx = { n, &w.req };
    if (!cc_net_cancel_bind(req->cancel, cancel_fire, &cctx)) {
        /* 打开请求期间已被取消：不再用这个句柄发送，直接收尾 */
        deadline_stop(timer);
        deadline_stop(stall_timer);
        close_request(n, &w);
        set_err(resp->error, sizeof resp->error, "已取消");
        return CC_ERR_ABORTED;
    }
    DWORD bl = req->body ? (DWORD)req->body_len : 0;
    bool ok;
    HINTERNET rh = href_get(n, &w.req);
    if ((req->progress || st) && bl) { /* 要上传进度或停顿检测：先声明总长（Content-Length），再分块写 */
        ok = rh && WinHttpSendRequest(rh, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, bl, 0);
        for (DWORD off = 0; ok && off < bl;) {
            DWORD chunk = bl - off > 65536 ? 65536 : bl - off, wrote = 0;
            rh = href_get(n, &w.req);
            ok = rh && WinHttpWriteData(rh, (const char *)req->body + off, chunk, &wrote) && wrote > 0;
            if (ok) {
                off += wrote;
                stall_touch(st);
                report_progress(req, off, bl, 0, 0);
            }
        }
    } else {
        ok = rh && WinHttpSendRequest(rh, WINHTTP_NO_ADDITIONAL_HEADERS, 0, bl ? (LPVOID)req->body : WINHTTP_NO_REQUEST_DATA,
                                      bl, bl, 0);
    }
    if (ok) rh = href_get(n, &w.req);
    if (!ok || !rh || !WinHttpReceiveResponse(rh, NULL)) {
        DWORD e = GetLastError();
        deadline_stop(timer);
        deadline_stop(stall_timer);
        cc_net_cancel_unbind(req->cancel);
        if (w.req.timed_out) {
            rc = CC_ERR_TIMEOUT;
            set_err(resp->error, sizeof resp->error, "请求超时");
        } else if (cc_net_cancel_fired(req->cancel)) {
            rc = CC_ERR_ABORTED;
            set_err(resp->error, sizeof resp->error, "已取消");
        } else {
            rc = fail_code(n, e);
            describe(e, resp->error, sizeof resp->error);
        }
        close_request(n, &w);
        resp->total_ms = (double)(cc_now_ms() - t0);
        return rc;
    }
    rh = href_get(n, &w.req);
    resp->status = rh ? query_status(rh) : 0;
    resp->head = rh ? query_head(rh) : NULL;
    cc_net_sink sink;
    memset(&sink, 0, sizeof sink);
    bool sinking = false;
    uint64_t rtotal = 0;
    char hv[128];
    if (req->out_path && (resp->status == 200 || resp->status == 206)) { /* 其他 2xx 不碰文件（204 不能清空续传数据） */
        char cr[128];
        bool has_cr = cc_net_head_get(resp->head, "Content-Range", cr, sizeof cr);
        bool has_cl = cc_net_head_get(resp->head, "Content-Length", hv, sizeof hv);
        rc = cc_net_sink_begin(&sink, req, resp->status, has_cr ? cr : NULL, has_cl ? hv : NULL, resp->error,
                               sizeof resp->error);
        if (rc != 0) {
            deadline_stop(timer);
            deadline_stop(stall_timer);
            cc_net_cancel_unbind(req->cancel);
            close_request(n, &w);
            resp->status = 0;
            resp->total_ms = (double)(cc_now_ms() - t0);
            return rc;
        }
        sinking = true;
        rtotal = sink.total;
    } else if (cc_net_head_get(resp->head, "Content-Length", hv, sizeof hv)) {
        rtotal = strtoull(hv, NULL, 10);
    }
    /* 正文应有的长度：WinHTTP 在对方提前断开时 ReadData 也可能正常返回 0，要自己核对 */
    /* 例外：204/304 没有正文；有 Content-Encoding（非 identity）时自动解压后的长度与 Content-Length 不同 */
    bool has_clen = resp->status != 204 && resp->status != 304 &&
                    !(cc_net_head_get(resp->head, "Content-Encoding", hv, sizeof hv) && _stricmp(hv, "identity") != 0) &&
                    cc_net_head_get(resp->head, "Content-Length", hv, sizeof hv);
    uint64_t clen = has_clen ? strtoull(hv, NULL, 10) : 0, got_total = 0;
    char *buf = NULL;
    size_t len = 0, cap = 0;
    if (sinking) { /* 写文件：固定 64 KiB 缓冲反复用 */
        buf = malloc(65536);
        if (!buf) {
            rc = CC_ERR_NOMEM;
            set_err(resp->error, sizeof resp->error, "内存不足");
        }
        while (rc == 0) {
            DWORD got = 0;
            HINTERNET rrh = href_get(n, &w.req);
            if (!rrh || !WinHttpReadData(rrh, buf, 65536, &got)) {
                DWORD e = rrh ? GetLastError() : ERROR_WINHTTP_OPERATION_CANCELLED;
                rc = fail_code(n, e);
                describe(e, resp->error, sizeof resp->error);
                break;
            }
            if (got == 0) break;
            got_total += got;
            stall_touch(st);
            rc = cc_net_sink_write(&sink, buf, got, resp->error, sizeof resp->error);
            if (rc == 0) report_progress(req, bl, bl, sink.off, rtotal);
        }
        resp->file_size = sink.off;
        cc_net_sink_close(&sink);
        free(buf);
        buf = NULL;
    }
    for (; !sinking;) {
        if (cap - len < 65536) {
            size_t nc = cap ? cap * 2 : 65536;
            if (nc > max + 65536 + 1) nc = max + 65536 + 1;
            if (nc <= cap) nc = cap + 65536;
            char *q = realloc(buf, nc);
            if (!q) {
                rc = CC_ERR_NOMEM;
                set_err(resp->error, sizeof resp->error, "内存不足");
                break;
            }
            buf = q;
            cap = nc;
        }
        DWORD got = 0;
        HINTERNET rrh = href_get(n, &w.req);
        if (!rrh || !WinHttpReadData(rrh, buf + len, (DWORD)(cap - len - 1), &got)) {
            DWORD e = rrh ? GetLastError() : ERROR_WINHTTP_OPERATION_CANCELLED;
            rc = fail_code(n, e);
            describe(e, resp->error, sizeof resp->error);
            break;
        }
        if (got == 0) break;
        len += got;
        got_total += got;
        stall_touch(st);
        if (len > max) {
            rc = CC_ERR_TOO_BIG;
            set_err(resp->error, sizeof resp->error, "响应体超过上限");
            break;
        }
        report_progress(req, bl, bl, len, rtotal);
    }
    deadline_stop(timer);
    deadline_stop(stall_timer);
    cc_net_cancel_unbind(req->cancel);
    bool head_method = req->method && _stricmp(req->method, "HEAD") == 0; /* HEAD 的 Content-Length 不对应正文 */
    if (rc == 0 && has_clen && !head_method && got_total != clen) {
        rc = CC_ERR_NETWORK;
        set_err(resp->error, sizeof resp->error, "连接中断（正文不完整）");
    }
    /* 句柄被定时器、取消或 abort_all 关闭后 ReadData 也可能返回 TRUE、got=0，不能把截断的正文当成功 */
    if (rc != CC_ERR_TOO_BIG && rc != CC_ERR_NOMEM && rc != CC_ERR_IO && rc != CC_ERR_PROTOCOL && !href_get(n, &w.req)) {
        if (w.req.timed_out) {
            rc = CC_ERR_TIMEOUT;
            set_err(resp->error, sizeof resp->error, "请求超时");
        } else {
            rc = CC_ERR_ABORTED;
            set_err(resp->error, sizeof resp->error, "已取消");
        }
    }
    close_request(n, &w);
    resp->total_ms = (double)(cc_now_ms() - t0);
    if (rc != 0) {
        free(buf);
        resp->status = 0;
        resp->file_size = 0;
        return rc;
    }
    if (buf) {
        buf[len] = 0;
        free(resp->body);
        resp->body = buf;
        resp->len = len;
    }
    return 0;
}

void cc_net_resp_free(cc_net_resp *resp) {
    if (!resp) return;
    free(resp->body);
    resp->body = NULL;
    resp->len = 0;
    free(resp->head);
    resp->head = NULL;
}

/* ---------------------------------------------------------------- WebSocket */

struct cc_net_ws {
    cc_net *net;
    winreq w;       /* 连接句柄保留到 free；请求句柄升级后即关闭 */
    href sock;      /* WebSocket 句柄 */
    netq q;
    cc_mutex send_mu;
    bool closing;   /* 已发出关闭帧（我方发起或回应对方） */
    size_t max;
    cc_thread reader;
    bool reader_started;
};

/* 已持有 send_mu：发关闭帧（只发一次） */
static void shutdown_locked(cc_net_ws *ws, uint16_t code) {
    if (ws->closing) return;
    ws->closing = true;
    HINTERNET h = is_aborted(ws->net) ? NULL : href_get(ws->net, &ws->sock);
    if (h) WinHttpWebSocketShutdown(h, code, NULL, 0);
}

static void send_close(cc_net_ws *ws, uint16_t code) {
    cc_mutex_lock(&ws->send_mu);
    shutdown_locked(ws, code);
    cc_mutex_unlock(&ws->send_mu);
}

static void reader_main(void *p) {
    cc_net_ws *ws = (cc_net_ws *)p;
    HINTERNET h = ws->sock.h; /* 启动前已设好；free 会把字段清空，这里用副本 */
    size_t cap = 65536, len = 0;
    uint8_t *buf = malloc(cap);
    if (!buf) {
        netq_fail(&ws->q, CC_ERR_NOMEM);
        return;
    }
    for (;;) {
        /* 多读 1 字节用来判断超限 */
        if (len == cap) {
            if (cap > ws->max) {
                send_close(ws, 1009);
                netq_fail(&ws->q, CC_ERR_TOO_BIG);
                break;
            }
            size_t nc = cap * 2 > ws->max + 1 ? ws->max + 1 : cap * 2;
            uint8_t *q = realloc(buf, nc);
            if (!q) {
                send_close(ws, 1011);
                netq_fail(&ws->q, CC_ERR_NOMEM);
                break;
            }
            buf = q;
            cap = nc;
        }
        if (is_aborted(ws->net)) {
            netq_fail(&ws->q, CC_ERR_ABORTED);
            break;
        }
        DWORD got = 0;
        WINHTTP_WEB_SOCKET_BUFFER_TYPE type;
        size_t room = cap - len;
        DWORD e = WinHttpWebSocketReceive(h, buf + len, (DWORD)(room > 0x7FFFFFFF ? 0x7FFFFFFF : room), &got, &type);
        if (e != NO_ERROR) {
            netq_fail(&ws->q, fail_code(ws->net, e));
            break;
        }
        if (type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) {
            USHORT code = 0;
            uint8_t reason[128];
            DWORD rl = 0;
            if (WinHttpWebSocketQueryCloseStatus(h, &code, reason, sizeof reason, &rl) != NO_ERROR) {
                code = 1005;
                rl = 0;
            }
            /* 回应关闭帧：码合法时原样回送，否则回空关闭帧 */
            send_close(ws, netq_close_code_ok(code) ? code : WINHTTP_WEB_SOCKET_EMPTY_CLOSE_STATUS);
            netq_peer_close(&ws->q, code, reason, rl);
            break;
        }
        len += got;
        if (len > ws->max) {
            send_close(ws, 1009);
            netq_fail(&ws->q, CC_ERR_TOO_BIG);
            break;
        }
        if (type == WINHTTP_WEB_SOCKET_UTF8_FRAGMENT_BUFFER_TYPE || type == WINHTTP_WEB_SOCKET_BINARY_FRAGMENT_BUFFER_TYPE)
            continue;
        bool text = type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE;
        int rc = netq_push(&ws->q, text ? CC_NET_WS_TEXT : CC_NET_WS_BINARY, buf, len);
        len = 0;
        if (rc == CC_ERR_PROTOCOL) {
            send_close(ws, 1007);
            netq_fail(&ws->q, CC_ERR_PROTOCOL);
            break;
        }
        if (rc != 0) {
            send_close(ws, 1011);
            netq_fail(&ws->q, rc);
            break;
        }
        /* 消息交出后缓冲回到初始大小，避免一条大消息之后长期占用 */
        if (cap > 65536) {
            uint8_t *q = realloc(buf, 65536);
            if (q) {
                buf = q;
                cap = 65536;
            }
        }
    }
    free(buf);
}

int cc_net_ws_connect(cc_net *n, const char *url, const char *const *headers, int timeout_ms, size_t max_message,
                      cc_net_ws **out, int *http_status, char *err, size_t errcap) {
    *out = NULL;
    if (http_status) *http_status = 0;
    set_err(err, errcap, "");
    if (!n) {
        set_err(err, errcap, "参数无效");
        return CC_ERR_INVALID;
    }
    if (is_aborted(n)) {
        set_err(err, errcap, "已放弃");
        return CC_ERR_ABORTED;
    }
    int timeout = timeout_ms > 0 ? timeout_ms : 15000;
    cc_net_ws *ws = calloc(1, sizeof *ws);
    if (!ws) {
        set_err(err, errcap, "内存不足");
        return CC_ERR_NOMEM;
    }
    ws->net = n;
    ws->max = max_message ? max_message : (size_t)16 << 20;
    if (ws->max > CC_NET_MAX_LIMIT) ws->max = CC_NET_MAX_LIMIT;
    int rc = open_request(n, &ws->w, url, "GET", true, false, timeout, headers, err, errcap);
    deadline_ctx dctx;
    HANDLE timer = NULL;
    if (rc == 0) {
        timer = deadline_start(&dctx, n, &ws->w.req, timeout);
        if (!WinHttpSendRequest(ws->w.req.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
            !WinHttpReceiveResponse(ws->w.req.h, NULL)) {
            DWORD e = GetLastError();
            deadline_stop(timer);
            timer = NULL;
            rc = ws->w.req.timed_out ? CC_ERR_TIMEOUT : fail_code(n, e);
            if (ws->w.req.timed_out) set_err(err, errcap, "连接超时");
            else describe(e, err, errcap);
        }
    }
    deadline_stop(timer); /* 升级前停掉：之后请求句柄交给 CompleteUpgrade，不能再被定时器关闭 */
    if (rc == 0 && ws->w.req.timed_out) {
        rc = CC_ERR_TIMEOUT;
        set_err(err, errcap, "连接超时");
    }
    if (rc == 0) {
        long status = query_status(ws->w.req.h);
        if (http_status) *http_status = (int)status;
        if (status != 101) {
            if (err && errcap) snprintf(err, errcap, "WebSocket 握手被拒绝（HTTP %ld）", status);
            rc = CC_ERR_HANDSHAKE;
        } else {
            HINTERNET s = WinHttpWebSocketCompleteUpgrade(ws->w.req.h, 0);
            if (!s) {
                DWORD e = GetLastError();
                rc = is_aborted(n) ? CC_ERR_ABORTED : CC_ERR_HANDSHAKE; /* 101 但升级失败（如 Accept 不匹配） */
                if (err && errcap) snprintf(err, errcap, "WebSocket 握手被拒绝（HTTP 101，WinHTTP %lu）", (unsigned long)e);
            } else if (!track(n, &ws->sock, s)) {
                rc = CC_ERR_ABORTED;
                set_err(err, errcap, "已放弃");
            }
        }
    }
    untrack(n, &ws->w.req); /* 升级后请求句柄不再需要 */
    if (rc != 0) {
        untrack(n, &ws->sock);
        untrack(n, &ws->w.conn);
        free(ws);
        return rc;
    }
    netq_init(&ws->q);
    cc_mutex_init(&ws->send_mu);
    if (cc_thread_start(&ws->reader, reader_main, ws) != 0) {
        untrack(n, &ws->sock);
        untrack(n, &ws->w.conn);
        netq_destroy(&ws->q);
        cc_mutex_destroy(&ws->send_mu);
        free(ws);
        set_err(err, errcap, "无法启动读线程");
        return CC_ERR_NOMEM;
    }
    ws->reader_started = true;
    *out = ws;
    return 0;
}

int cc_net_ws_send(cc_net_ws *ws, bool binary, const void *data, size_t len) {
    if (!ws || (!data && len) || len > 0x7FFFFFFF) return CC_ERR_INVALID;
    if (!binary && !cc_utf8_valid((const uint8_t *)data, len)) return CC_ERR_INVALID;
    if (netq_ended(&ws->q)) return CC_ERR_CLOSED;
    static const uint8_t empty[1] = { 0 };
    cc_mutex_lock(&ws->send_mu);
    DWORD e = NO_ERROR;
    HINTERNET h = ws->closing ? NULL : href_get(ws->net, &ws->sock);
    if (h)
        e = WinHttpWebSocketSend(h, binary ? WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE : WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE,
                                 len ? (PVOID)data : (PVOID)empty, (DWORD)len);
    cc_mutex_unlock(&ws->send_mu);
    if (!h) return is_aborted(ws->net) ? CC_ERR_ABORTED : CC_ERR_CLOSED;
    if (e != NO_ERROR) {
        int rc = fail_code(ws->net, e);
        netq_fail(&ws->q, rc == CC_ERR_ABORTED ? CC_ERR_ABORTED : CC_ERR_NETWORK);
        return rc == CC_ERR_ABORTED ? rc : CC_ERR_NETWORK;
    }
    return 0;
}

int cc_net_ws_recv(cc_net_ws *ws, int timeout_ms, cc_net_ws_msg *msg) {
    if (!ws || !msg) return CC_ERR_INVALID;
    return netq_recv(&ws->q, timeout_ms, msg);
}

int cc_net_ws_close(cc_net_ws *ws, uint16_t code, int wait_ms, uint16_t *peer_code) {
    if (!ws) return CC_ERR_INVALID;
    if (!netq_close_code_ok(code)) return CC_ERR_INVALID;
    if (!netq_ended(&ws->q)) send_close(ws, code);
    return netq_wait_closed(&ws->q, wait_ms, peer_code);
}

void cc_net_ws_free(cc_net_ws *ws) {
    if (!ws) return;
    /* 先关句柄：读线程的 receive 立即返回，若它正持有 send_mu 卡在 Shutdown（对方不读、发送缓冲满）也随之返回；
     * 之后再拿 send_mu 就不会被它挡住 */
    untrack(ws->net, &ws->sock);
    cc_mutex_lock(&ws->send_mu);
    ws->closing = true;
    cc_mutex_unlock(&ws->send_mu);
    if (ws->reader_started) cc_thread_join(&ws->reader);
    untrack(ws->net, &ws->w.conn);
    netq_destroy(&ws->q);
    cc_mutex_destroy(&ws->send_mu);
    free(ws);
}
