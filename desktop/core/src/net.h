/* 网络层：系统网络栈的薄封装（零依赖，022 T098）。核心内部使用，只在核心后台线程调用（cc_net_abort_all 除外）。
 *
 * 后端：macOS NSURLSession（net_apple.m），Windows WinHTTP（net_win.c），其他平台空实现（net_stub.c，只保证可编译）。
 * TLS、证书信任（系统信任库）、代理与 PAC（自动模式跟随系统设置）、HTTP/1.1 与 WebSocket 协议细节都由系统负责。
 *
 * 所有函数返回 0 或负的 CC_ERR_*（见 chatly_core.h）；err 写可读原因（UTF-8）。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    CC_PROXY_AUTO = 0,   /* 跟随系统（macOS 系统代理与 PAC；Windows IE/WinINET 设置、WPAD、PAC） */
    CC_PROXY_MANUAL = 1, /* HTTP 代理 host:port（HTTPS 与 WSS 经 CONNECT 隧道）；地址无效时按直连 */
    CC_PROXY_DIRECT = 2, /* 不使用任何代理 */
} cc_proxy_mode;

typedef struct {
    cc_proxy_mode proxy_mode;
    const char *proxy_host;
    int proxy_port;
    const char *user_agent; /* 可为 NULL */
} cc_net_config;

typedef struct cc_net cc_net;

/* 后端名称（"NSURLSession" / "WinHTTP" / "无"），用于版本串与诊断。 */
const char *cc_net_backend(void);

/* 响应体与单条消息上限的封顶值：传入更大的值按它处理。 */
#define CC_NET_MAX_LIMIT ((size_t)1 << 30)

/* 失败返回 NULL 并写 err。 */
cc_net *cc_net_create(const cc_net_config *cfg, char *err, size_t errcap);
/* 任意线程可调：取消全部进行中的请求与 WebSocket，之后的新操作立即返回 CC_ERR_ABORTED。用于核心退出。 */
void cc_net_abort_all(cc_net *n);
/* 调用前须保证没有线程还在使用 n（先 abort_all，再等后台线程结束），并且它创建的 cc_net_ws 都已 free
 * （Windows 的读线程与 free 都要访问 n）。 */
void cc_net_destroy(cc_net *n);

/* 运行中切换代理（022 T071）：之后新建的请求与 WebSocket 按新设置走；已在进行中的照常跑完（不中断、不改道），
 * 需要立即改道的长连接由调用方断开重连。cc_net_abort_all 同样取消旧设置下仍在进行的操作。
 * 旧会话留到 cc_net_destroy 才释放（切换是用户操作，次数有限）。macOS 上 abort_all 对旧会话的取消是异步的，
 * 等待中的调用可能稍晚才返回。
 * 参数含义同 cc_net_config（user_agent 不变）。已放弃返回 CC_ERR_ABORTED；失败时原设置不变。只在核心后台线程调用。 */
int cc_net_set_proxy(cc_net *n, cc_proxy_mode mode, const char *host, int port, char *err, size_t errcap);

/* ---- 单个请求的取消（022 T070） ----
 * 一个令牌对应一个请求：任意线程 fire 后，正在进行的 cc_net_http 尽快返回 CC_ERR_ABORTED（"已取消"），
 * 还没开始的直接返回 CC_ERR_ABORTED。fire 可重复调用。令牌须活到请求返回之后才能 free。 */
typedef struct cc_net_cancel cc_net_cancel;
cc_net_cancel *cc_net_cancel_new(void);
void cc_net_cancel_free(cc_net_cancel *c);
void cc_net_cancel_fire(cc_net_cancel *c);
bool cc_net_cancel_fired(cc_net_cancel *c);
/* 后端内部用：登记取消回调（fire 时在令牌的锁内调用，必须不阻塞）；已 fire 过返回 false、不登记。c 为 NULL 时返回 true。 */
bool cc_net_cancel_bind(cc_net_cancel *c, void (*fn)(void *ctx), void *ctx);
void cc_net_cancel_unbind(cc_net_cancel *c);

/* ---- HTTP ---- */

typedef struct {
    const char *method;          /* "GET"、"POST"…；NULL 视为 GET */
    const char *url;             /* http(s)://… */
    const char *const *headers;  /* "Name: value"，以 NULL 结尾，可为 NULL */
    const void *body;            /* 可为 NULL */
    size_t body_len;
    int timeout_ms;              /* 总时长上限，0 = 15000 */
    size_t max_body;             /* 响应体上限，0 = 8 MiB；超出返回 CC_ERR_TOO_BIG */
    cc_net_cancel *cancel;       /* 可为 NULL */
    /* ---- 传输用（022 T072），不用时保持 0 ---- */
    int stall_ms;                /* >0：收发停顿超过这么久按超时（大文件传输用）；此时 timeout_ms 为 0 表示不限总时长 */
    const char *out_path;        /* 非 NULL：2xx 响应体写入该文件（UTF-8 路径），不放内存；非 2xx 的正文仍放内存，
                                  * 便于读对象存储的错误说明。max_body 此时是文件总长上限（0 = 不限） */
    uint64_t out_resume_from;    /* 断点续传：调用方已在 headers 里带 Range: bytes=<它>-。206 时校验 Content-Range 起点
                                  * 等于它并从此处续写（不等返回 CC_ERR_PROTOCOL）；200 时服务端忽略了 Range，清空重写 */
    /* 进度回调：sent/send_total 为请求体，recv 为响应体（写文件时是文件当前总长），recv_total 不知道时为 0。
     * 可能在任意线程调用（macOS 网络回调队列、Windows 调用线程），不能阻塞，不能再调 cc_net_*。 */
    void (*progress)(void *ctx, uint64_t sent, uint64_t send_total, uint64_t recv, uint64_t recv_total);
    void *progress_ctx;
} cc_net_req;

typedef struct {
    long status;     /* HTTP 状态码；网络层失败为 0 */
    char *body;      /* 以 0 结尾（失败时也是空串），用 cc_net_resp_free 释放 */
    size_t len;
    double total_ms;
    char error[256];
    char *head;         /* 响应头原文（"Name: value\r\n" 逐行，以 0 结尾，不含状态行）；拿不到为 NULL。用 cc_net_resp_header 取 */
    uint64_t file_size; /* out_path 且 2xx：写完后的文件总长 */
} cc_net_resp;

/* 同步执行。返回 0 表示拿到了 HTTP 响应（任意状态码）；负数为网络层错误，原因在 resp->error。 */
int cc_net_http(cc_net *n, const cc_net_req *req, cc_net_resp *resp);
void cc_net_resp_free(cc_net_resp *resp);
/* 取响应头（名称不分大小写，取第一个；值去掉首尾空白）。没有或放不下返回 false。 */
bool cc_net_resp_header(const cc_net_resp *resp, const char *name, char *out, size_t cap);

/* ---- WebSocket ---- */

enum { CC_NET_WS_TEXT = 1, CC_NET_WS_BINARY = 2, CC_NET_WS_CLOSE = 8 };

typedef struct {
    int type;            /* CC_NET_WS_TEXT / BINARY / CLOSE */
    const uint8_t *data; /* 下一次 recv 或 free 前有效；文本以 0 结尾 */
    size_t len;
    uint16_t close_code; /* CLOSE 时：对方关闭帧里的码，没有为 1005 */
} cc_net_ws_msg;

typedef struct cc_net_ws cc_net_ws;

/* 连接 ws:// 或 wss://（http/https 也接受）。握手失败返回 CC_ERR_HANDSHAKE 并写 *http_status（拿不到为 0）。
 * max_message：单条消息上限，0 = 16 MiB，超出时以 1009 关闭并返回 CC_ERR_TOO_BIG。 */
int cc_net_ws_connect(cc_net *n, const char *url, const char *const *headers, int timeout_ms, size_t max_message,
                      cc_net_ws **out, int *http_status, char *err, size_t errcap);
/* 发送一条完整消息。文本须为合法 UTF-8，否则 CC_ERR_INVALID。连接已作废或已发起关闭返回 CC_ERR_CLOSED；
 * 发送失败返回 CC_ERR_NETWORK（已放弃为 CC_ERR_ABORTED），之后连接作废。
 * 平台差异：macOS 发送 15 秒未完成（对方不读、缓冲塞满）即作废连接并返回 CC_ERR_NETWORK；
 * Windows 由系统的发送超时决定。 */
int cc_net_ws_send(cc_net_ws *ws, bool binary, const void *data, size_t len);
/* 等待下一条消息，最多 timeout_ms（负数不限，0 只取已到达的）。超时返回 CC_ERR_TIMEOUT（连接仍可用）。
 * 平台差异：Windows WinHTTP 不认 1012–1014 关闭码（服务端停机 1012、请重连 1013 正在用），收到时报 CC_ERR_PROTOCOL、
 * 拿不到码；上层须把未知原因的断开按“退避重连 + 补拉”处理。macOS 能正确返回这些码。
 * 对方关闭时返回一次 CLOSE 消息，之后返回 CC_ERR_CLOSED；其他错误（网络、协议、超限）之后连接作废。
 * 收到的文本消息校验 UTF-8，不合法按 1007 关闭并返回 CC_ERR_PROTOCOL。 */
int cc_net_ws_recv(cc_net_ws *ws, int timeout_ms, cc_net_ws_msg *msg);
/* 发送关闭帧并在 wait_ms 内等待对方的关闭帧：收到（包括之前已收到）返回 0 并写 *peer_code；
 * 对方直接断开返回 CC_ERR_CLOSED；超时 CC_ERR_TIMEOUT。peer_code 可为 NULL。
 * 平台差异：macOS 的 NSURLSession 在我方发起关闭后立即报告“关闭完成”、给出的是我方自己的码，不等对方回应
 * （对方直接断开也一样，2026-12-06 实测）。所以 macOS 上我方先发起关闭时这里不阻塞、返回 CC_ERR_CLOSED
 * （分辨不了对方是否回应）；对方先关闭的情况两端一致，返回 0 与对方的码（macOS 上若对方的关闭帧
 * 与我方 close 几乎同时到达，可能按我方先关处理，拿不到对方的码）。
 * macOS 的关闭帧随后异步发出：关闭后立即 cc_net_destroy 或退出进程，对方可能收不到关闭帧，只看到断开。 */
int cc_net_ws_close(cc_net_ws *ws, uint16_t code, int wait_ms, uint16_t *peer_code);
void cc_net_ws_free(cc_net_ws *ws);
