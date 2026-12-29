/* 极简断言框架（不引入测试库）。每个测试是一个无参函数，在 test_main.c 的表里登记。 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* 测试进程里 WS join 等 joined 的时限（见 test_main.c）：大多数假服务端不回 joined */
#define T_JOIN_WAIT_MS 3600000u

extern int t_checks, t_failures;
extern const char *t_fixtures_dir; /* api/proto 等夹具的复制目录（可执行文件旁 test-fixtures/） */

#define CHECK(cond)                                                                    \
    do {                                                                               \
        t_checks++;                                                                    \
        if (!(cond)) {                                                                 \
            t_failures++;                                                              \
            fprintf(stderr, "  %s:%d: 断言失败：%s\n", __FILE__, __LINE__, #cond);    \
        }                                                                              \
    } while (0)

#define CHECK_INT(a, b)                                                                                     \
    do {                                                                                                    \
        long long _a = (long long)(a), _b = (long long)(b);                                                 \
        t_checks++;                                                                                         \
        if (_a != _b) {                                                                                     \
            t_failures++;                                                                                   \
            fprintf(stderr, "  %s:%d: %s == %s 失败：%lld != %lld\n", __FILE__, __LINE__, #a, #b, _a, _b); \
        }                                                                                                   \
    } while (0)

#define CHECK_STR(a, b)                                                                                    \
    do {                                                                                                   \
        const char *_a = (a), *_b = (b);                                                                   \
        t_checks++;                                                                                        \
        if (!_a || !_b || strcmp(_a, _b) != 0) {                                                           \
            t_failures++;                                                                                  \
            fprintf(stderr, "  %s:%d: %s == %s 失败：\"%s\" != \"%s\"\n", __FILE__, __LINE__, #a, #b,     \
                    _a ? _a : "(null)", _b ? _b : "(null)");                                               \
        }                                                                                                  \
    } while (0)

/* ---- 进程内环回假服务端（tests/testsrv.c） ---- */

typedef struct testsrv testsrv;

enum {
    SRV_HTTP_OK = 1,       /* 任意请求回 200 "ok" */
    SRV_WS_ECHO = 2,       /* WebSocket：握手后先推一条 "hello"，回显文本（分两片、中间插 ping），收到关闭帧回 1000 */
    SRV_WS_REJECT = 3,     /* WebSocket 握手回 401 */
    SRV_WS_BAD_ACCEPT = 4, /* 101 但 Sec-WebSocket-Accept 错误 */
    SRV_SILENT = 5,        /* 接受连接后什么都不发（测超时与放弃） */
    /* 恶意 / 异常服务端：握手并推 "hello" 后按模式发送，再记录客户端回的关闭码 */
    SRV_WS_FLOOD = 6,      /* 未结束的分片消息后约每毫秒发一个 ping（客户端 recv 必须按时超时） */
    SRV_WS_CONT_FLOOD = 14,/* 未结束的分片消息后不间断发空续帧（系统栈各自处理：超时或超限，只要求失败且不卡死） */
    SRV_WS_BAD_REASON = 15,/* 关闭帧 1000 + 非法 UTF-8 原因（期望 1007） */
    SRV_WS_CLOSE_1012 = 16,/* 关闭帧 testsrv_close_code（默认 1012 服务重启）+ 原因 "restart" */
    SRV_WS_BAD_UTF8 = 7,   /* 文本帧含非法 UTF-8（期望客户端以 1007 关闭） */
    SRV_WS_MASKED = 8,     /* 服务端帧带掩码（期望 1002） */
    SRV_WS_ORPHAN_CONT = 9,/* 没有起始帧的续帧（期望 1002） */
    SRV_WS_BAD_CLOSE = 10, /* 关闭帧状态码 1005（不允许出现在线上，期望 1002） */
    SRV_WS_TRICKLE = 11,   /* 握手响应与帧逐字节慢发（含分片的多字节文本 "trickle 你好"），然后正常回显关闭 */
    SRV_WS_DROP = 12,      /* 收到客户端关闭帧后不回关闭帧，直接断开 TCP */
    SRV_HTTP_BAD_UTF8 = 13,/* 200，正文 "ok\xFF\xFEend"（非法 UTF-8） */
    SRV_HTTP_ECHO = 17,    /* 200，正文 = "方法 路径\nX-Chatly 头的值\n请求体"（按 Content-Length 读体） */
    SRV_HTTP_REDIRECT = 18,/* 302 Location: /elsewhere（客户端不应跟随） */
    SRV_WS_BIG = 19,       /* 握手并推 "hello" 后发一条 2 MiB 的二进制消息（测单条消息上限） */
    SRV_HTTP_BIG = 20,     /* 200，正文 2 MiB（测响应体上限） */
    SRV_HTTP_SCRIPT = 21,  /* 按 testsrv_script_* 回应；请求头与请求体记入统计（last_head / last_body） */
    SRV_BLOB = 23,         /* GET 回 testsrv_blob：带 Range: bytes=N- 时回 206 + Content-Range（testsrv_blob_ignore_range 时仍回 200 全量）；
                            * testsrv_blob_cut > 0 时前 testsrv_blob_cut_times 次连接只发这么多字节正文就断开；
                            * testsrv_blob_stall_ms > 0 时发完一半正文后停这么久再发；请求头记入 last_head；
                            * testsrv_blob_max_chunk > 0 时 206 每次最多给这么多字节（Content-Range 如实标出终点）；
                            * ETag 为 "blob"（换内容后为 "blob2"）；带 If-Range 且不等于当前 ETag 时忽略 Range 回 200 全量；
                            * testsrv_blob_next 非 NULL 时第一次响应发完后内容换成它（同长度，模拟服务端文件被替换） */
    SRV_PUT = 24,          /* 按 Content-Length 收任意大小的请求体，统计长度与 CRC32（put_len / put_crc）；
                            * 回 testsrv_put_status（默认 200，带 ETag: "<crc 十六进制>"；非 200 带 S3 风格错误 XML）；
                            * 路径含 "expired" 时回 403（模拟签名过期），含 "bad" 时回 400；请求头记入 last_head */
    SRV_HTTP_FN = 25,      /* 每个连接一个线程（可并发），请求交给 testsrv_handler（按 Content-Length 读体）：回 out->status 与
                            * out->body（非空时带 Content-Type: application/json），回应前停 out->delay_ms；请求头记入 last_head */
    SRV_PROXY = 22,        /* HTTP 代理：CONNECT host:port 与绝对形式 GET http://host:port/… 都转到 127.0.0.1:port（忽略主机名，
                            * 测试用不可解析的主机名区分“走了代理”与“直连”），之后双向转发到任一方断开；请求头记入 last_head */
};

typedef struct {
    int pong_ok;          /* 服务端插入的 ping 收到了正确的 pong */
    int client_masked;    /* 客户端发来的帧都带掩码 */
    int close_code;       /* 客户端关闭帧里的状态码 */
    int requests;         /* 处理过的连接数 */
    char last_path[256];  /* 最近一次请求行里的路径 */
    char last_head[8192]; /* SRV_HTTP_SCRIPT：最近一次完整请求头（含请求行） */
    char last_body[8192]; /* SRV_HTTP_SCRIPT：最近一次请求体（以 0 结尾，超长截断） */
    size_t last_body_len;
    uint64_t put_len;     /* SRV_PUT：最近一次请求体长度 */
    uint32_t put_crc;     /* SRV_PUT：最近一次请求体的 CRC32 */
} testsrv_stats;

/* SRV_WS_CLOSE_1012 模式实际发送的关闭码（默认 1012） */
extern int testsrv_close_code;
/* SRV_HTTP_SCRIPT：raw 非 NULL 时原样发送（完整响应，含状态行）；否则回 status + Content-Type（NULL 不发）+ body。
 * 在 testsrv_start 之前设置；用例结束后不必复原（每个用例自己设全）。 */
extern int testsrv_script_status;
extern const char *testsrv_script_ctype;
extern const char *testsrv_script_body;
extern const char *testsrv_script_raw;
extern size_t testsrv_script_raw_len; /* 0 = 按 strlen；原始响应含 0 字节时设置 */
/* SRV_BLOB / SRV_PUT 的参数（同样在 testsrv_start 之前设置；用例开头调 testsrv_blob_reset 复原） */
extern const uint8_t *testsrv_blob;
extern size_t testsrv_blob_len;
extern int testsrv_blob_ignore_range;
extern size_t testsrv_blob_cut;
extern int testsrv_blob_cut_times;
extern int testsrv_blob_stall_ms;
extern size_t testsrv_blob_max_chunk;
extern const uint8_t *testsrv_blob_next;
extern int testsrv_blob_gets; /* SRV_BLOB 收到的 GET 次数 */
/* 非 NULL 时，按 testsrv_blob_cut 截断的连接发完后先等它返回 true（最多 3 秒）再断开：用例据此确认客户端已把收到的
 * 字节落盘（否则断开时客户端可能丢掉还没交付的正文，续传断言就依赖时序） */
extern bool (*testsrv_blob_cut_hold)(void *ctx);
extern void *testsrv_blob_cut_hold_ctx;
extern int testsrv_put_status;
extern int testsrv_put_slow_ms;    /* SRV_PUT 每收 64 KiB 停这么久（制造背压，让客户端分多次报告上传进度） */
extern int testsrv_put_drop_times; /* SRV_PUT 前这么多次请求读完请求头就断开（模拟中断） */
void testsrv_blob_reset(void);

/* SRV_HTTP_FN 的处理函数（在 testsrv_start 之前设置；在各连接的线程里调用，可能并发，需自行加锁） */
typedef struct {
    int status;
    char body[8192];
    int delay_ms;
    char headers[512]; /* 额外响应头（"Name: value\r\n" 逐行；023 T006 的 Retry-After），空串不发 */
} testsrv_reply;
typedef void (*testsrv_fn)(void *user, const char *method, const char *path, const char *head, const char *body,
                           testsrv_reply *out);
extern testsrv_fn testsrv_handler;
extern void *testsrv_handler_user;

/* 在 127.0.0.1 随机端口启动；返回 NULL 表示失败。port 写入 *port。 */
testsrv *testsrv_start(int mode, int *port);
/* 同上，但监听指定端口（0 = 随机），用于需要固定端口的系统代理实测 */
testsrv *testsrv_start_at(int mode, int want_port, int *port);
/* 停止并等待线程结束，把统计写入 *stats（可为 NULL）。 */
void testsrv_stop(testsrv *s, testsrv_stats *stats);
/* 已接受的连接数（运行中可读） */
int testsrv_requests(testsrv *s);
/* 等服务端收到客户端关闭帧（最多 ms）：macOS 的关闭帧在 close 返回后才异步发出 */
void testsrv_wait_close(testsrv *s, int ms);
