/* WebSocket 接收队列：两个系统后端（net_apple.m、net_win.c）共用的收消息状态机。
 * 后端在自己的回调或读线程里 push 消息、报告对方关闭或错误；核心线程用 netq_recv / netq_wait_closed 按 net.h 的语义取。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "fileio.h"
#include "net.h"
#include "thread.h"

typedef struct netq_node netq_node;

typedef struct {
    cc_mutex mu;
    cc_cond cv;
    netq_node *head, *tail;
    netq_node *cur;        /* 最近一次交给调用方的消息，下一次 recv / destroy 时释放 */
    int err;               /* 首个错误（负数）；0 表示没有 */
    bool err_reported;     /* 错误已经返回过一次，之后一律 CLOSED */
    bool peer_closed;      /* 收到了对方的关闭帧 */
    bool close_reported;   /* CLOSE 消息已返回过一次 */
    bool ended;            /* 底层连接已结束（任何原因），不会再有新消息 */
    uint16_t peer_code;
    uint8_t *peer_reason;
    size_t peer_reason_len;
} netq;

void netq_init(netq *q);
void netq_destroy(netq *q);

/* 后端：收到一条完整消息（复制 data）。文本先校验 UTF-8：不合法返回 CC_ERR_PROTOCOL（不入队，后端应以 1007 关闭并 netq_fail）。
 * 内存不足返回 CC_ERR_NOMEM。 */
int netq_push(netq *q, int type, const void *data, size_t len);
/* 后端：收到对方关闭帧。code 为 0 时记为 1005。reason 可为 NULL。之后视为连接结束。 */
void netq_peer_close(netq *q, uint16_t code, const void *reason, size_t len);
/* 后端：连接出错或结束。只记录第一个错误；已收到对方关闭帧时忽略错误码，只标记结束。 */
void netq_fail(netq *q, int err);
/* 当前是否已结束（对方关闭或出错）。 */
bool netq_ended(netq *q);
/* 后端在发起关闭等操作前查看已记录的错误（0 表示没有）。 */
int netq_error(netq *q);

/* 核心线程：net.h 中 cc_net_ws_recv 的语义。 */
int netq_recv(netq *q, int timeout_ms, cc_net_ws_msg *msg);
/* 核心线程：等待对方关闭帧，最多 wait_ms。收到返回 0 并写 *code；连接出错或直接断开返回 CC_ERR_CLOSED；超时 CC_ERR_TIMEOUT。 */
int netq_wait_closed(netq *q, int wait_ms, uint16_t *code);

/* 校验关闭码是否可以由端点发出（RFC 6455 7.4）。 */
bool netq_close_code_ok(uint16_t code);

/* 请求头 "Name: value" 是否合法：名字是 RFC 9110 token 字符，值只含可见 ASCII、空格与制表符
 * （两个系统栈对非 ASCII 的处理不同，NSURLSession 会静默丢弃，这里统一拒绝）。 */
bool cc_net_header_ok(const char *h);

/* ---- 响应体写文件（022 T072，两个后端共用） ---- */
typedef struct {
    cc_file *f;
    uint64_t off;   /* 下一次写入位置（= 文件当前有效长度） */
    uint64_t limit; /* 文件总长上限，0 不限 */
    uint64_t total; /* 完整文件总长（206 取 Content-Range 的总长，200 取 Content-Length），不知道为 0 */
} cc_net_sink;
/* 2xx 响应到达时调用：打开 req->out_path。206 校验 Content-Range 起点等于 req->out_resume_from 并从那里续写，
 * 200 清空重写。content_range、content_length 为响应头原值（可为 NULL）。失败返回负错误码并写 err。 */
int cc_net_sink_begin(cc_net_sink *s, const cc_net_req *req, long status, const char *content_range,
                      const char *content_length, char *err, size_t errcap);
/* 写入一段；超过上限返回 CC_ERR_TOO_BIG，写盘失败返回 CC_ERR_IO（都写 err）。 */
int cc_net_sink_write(cc_net_sink *s, const void *data, size_t n, char *err, size_t errcap);
void cc_net_sink_close(cc_net_sink *s);
/* 解析 "bytes START-END/TOTAL"（TOTAL 可为 *，此时 *total = 0）；格式不对返回 false。 */
bool cc_net_parse_content_range(const char *v, uint64_t *start, uint64_t *end, uint64_t *total);
/* 在响应头原文里取一项（cc_net_resp_header 的实现）。 */
bool cc_net_head_get(const char *head, const char *name, char *out, size_t cap);
