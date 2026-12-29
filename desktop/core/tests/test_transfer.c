/* 传输原语的网络层部分（022 T072）：响应体写文件（断点续传、Content-Range 校验、中断后续传、上限）、
 * 停顿超时、进度回调、上传进度与 ETag、响应头读取、取消。服务端用 testsrv 的 SRV_BLOB / SRV_PUT / SRV_HTTP_SCRIPT。 */
#include <stdint.h>
#include <stdlib.h>
#include "../include/chatly_core.h"
#include "../src/crypto.h"
#include "../src/fileio.h"
#include "../src/net.h"
#include "../src/netq.h"
#include "../src/thread.h"
#include "test.h"

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

static char g_dir[1024];

static void xfer_dir(void) {
    snprintf(g_dir, sizeof g_dir, "%s" SEP ".." SEP "transfer-test", t_fixtures_dir);
    cc_path_remove_tree(g_dir);
    CHECK_INT(cc_path_mkdirs(g_dir), 0);
}

static void xfer_path(char *out, size_t cap, const char *name) { snprintf(out, cap, "%s" SEP "%s", g_dir, name); }

static cc_net *xfer_net(void) {
    cc_net_config cfg = { CC_PROXY_DIRECT, NULL, 0, "chatly-transfer-tests" };
    char err[256];
    cc_net *n = cc_net_create(&cfg, err, sizeof err);
    CHECK(n != NULL);
    return n;
}

/* 伪随机内容（可复现） */
static uint8_t *make_blob(size_t n, uint32_t seed) {
    uint8_t *b = malloc(n);
    if (!b) return NULL;
    uint32_t x = seed ? seed : 1;
    for (size_t i = 0; i < n; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        b[i] = (uint8_t)x;
    }
    return b;
}

/* 文件内容是否等于 want */
/* testsrv_blob_cut_hold：截断的连接断开前，等客户端把已发的 testsrv_blob_cut 字节写进 ctx 指的文件 */
static bool cut_landed(void *ctx) {
    cc_file *f = NULL;
    uint64_t have = 0;
    if (cc_file_open_read((const char *)ctx, &f) != 0) return false;
    cc_file_size(f, &have);
    cc_file_close(f);
    return have >= testsrv_blob_cut;
}

static bool file_equals(const char *path, const uint8_t *want, size_t n) {
    char *data = NULL;
    size_t got = 0;
    if (cc_file_read_all(path, n + 16, &data, &got) != 0) return false;
    bool eq = got == n && memcmp(data, want, n) == 0;
    free(data);
    return eq;
}

static void write_file(const char *path, const uint8_t *data, size_t n) {
    cc_path_remove(path);
    cc_file *f = NULL;
    CHECK_INT(cc_file_open(path, &f), 0);
    if (!f) return;
    if (n) CHECK_INT(cc_file_write_at(f, 0, data, n), 0);
    cc_file_close(f);
}

typedef struct {
    cc_mutex mu;
    int calls;
    uint64_t last_sent, last_send_total, last_recv, last_recv_total;
    bool monotonic;
    cc_net_cancel *cancel_after; /* 收到第一次接收进度后 fire */
} prog;

static void on_prog(void *ctx, uint64_t sent, uint64_t send_total, uint64_t recv, uint64_t recv_total) {
    prog *p = ctx;
    cc_mutex_lock(&p->mu);
    if (p->calls && (sent < p->last_sent || recv < p->last_recv)) p->monotonic = false;
    p->calls++;
    p->last_sent = sent;
    p->last_send_total = send_total;
    p->last_recv = recv;
    p->last_recv_total = recv_total;
    cc_mutex_unlock(&p->mu);
    if (p->cancel_after && recv > 0) cc_net_cancel_fire(p->cancel_after);
}

static void prog_init(prog *p) {
    memset(p, 0, sizeof *p);
    cc_mutex_init(&p->mu);
    p->monotonic = true;
}

static int get_to_file(cc_net *n, int port, const char *path, uint64_t resume, const char *range, size_t max, int stall,
                       prog *p, cc_net_resp *r) {
    char url[96], rh[64];
    snprintf(url, sizeof url, "http://127.0.0.1:%d/blob", port);
    const char *hdrs[2] = { NULL, NULL };
    if (range) {
        snprintf(rh, sizeof rh, "Range: %s", range);
        hdrs[0] = rh;
    }
    cc_net_req q;
    memset(&q, 0, sizeof q);
    q.method = "GET";
    q.url = url;
    q.headers = hdrs;
    q.max_body = max;
    q.stall_ms = stall;
    q.timeout_ms = stall ? 0 : 10000;
    q.out_path = path;
    q.out_resume_from = resume;
    q.progress = p ? on_prog : NULL;
    q.progress_ctx = p;
    if (p) q.cancel = p->cancel_after;
    return cc_net_http(n, &q, r);
}

void test_net_download_to_file(void) {
    xfer_dir();
    testsrv_blob_reset();
    size_t len = 3u << 20;
    uint8_t *blob = make_blob(len, 7);
    CHECK(blob != NULL);
    if (!blob) return;
    testsrv_blob = blob;
    testsrv_blob_len = len;
    int port = 0;
    testsrv *s = testsrv_start(SRV_BLOB, &port);
    cc_net *n = xfer_net();
    char path[1100];
    xfer_path(path, sizeof path, "full.bin");
    cc_net_resp r;
    prog p;

    /* 整体下载：内容一致，进度单调、最后等于总长，响应头可读，内存里不放正文 */
    prog_init(&p);
    CHECK_INT(get_to_file(n, port, path, 0, NULL, 0, 0, &p, &r), 0);
    CHECK_INT((int)r.status, 200);
    CHECK(r.file_size == len);
    CHECK(r.len == 0);
    CHECK(file_equals(path, blob, len));
    CHECK(p.calls > 0 && p.monotonic);
    CHECK(p.last_recv == len && p.last_recv_total == len);
    char v[64];
    CHECK(cc_net_resp_header(&r, "etag", v, sizeof v));
    CHECK_STR(v, "\"blob\"");
    CHECK(cc_net_resp_header(&r, "Content-Length", v, sizeof v));
    CHECK(!cc_net_resp_header(&r, "X-Missing", v, sizeof v));
    cc_net_resp_free(&r);
    CHECK(r.head == NULL);

    /* 断点续传：本地已有前 1 MiB（后面还有上次写到一半的垃圾），206 从 1 MiB 续写，结果完整 */
    xfer_path(path, sizeof path, "resume.bin");
    uint8_t *junk = make_blob((1u << 20) + 5000, 99);
    memcpy(junk, blob, 1u << 20);
    write_file(path, junk, (1u << 20) + 5000);
    prog_init(&p);
    CHECK_INT(get_to_file(n, port, path, 1u << 20, "bytes=1048576-", 0, 0, &p, &r), 0);
    CHECK_INT((int)r.status, 206);
    CHECK(r.file_size == len);
    CHECK(file_equals(path, blob, len));
    CHECK(p.last_recv == len && p.last_recv_total == len); /* 进度按整个文件算 */
    cc_net_resp_free(&r);

    /* 服务端忽略 Range（回 200 全量）：清空重写 */
    testsrv_stop(s, NULL);
    testsrv_blob_ignore_range = 1;
    s = testsrv_start(SRV_BLOB, &port);
    write_file(path, junk, 1u << 20);
    CHECK_INT(get_to_file(n, port, path, 1u << 20, "bytes=1048576-", 0, 0, NULL, &r), 0);
    CHECK_INT((int)r.status, 200);
    CHECK(file_equals(path, blob, len));
    cc_net_resp_free(&r);
    testsrv_stop(s, NULL);
    testsrv_blob_ignore_range = 0;
    s = testsrv_start(SRV_BLOB, &port);

    /* Content-Range 起点与请求的续传点不符：协议错误，不写（本地文件够长，排除“本地比起点短”那条检查的干扰） */
    write_file(path, blob, 3000);
    CHECK_INT(get_to_file(n, port, path, 1000, "bytes=2000-", 0, 0, NULL, &r), CC_ERR_PROTOCOL);
    CHECK(r.file_size == 0);
    cc_net_resp_free(&r);
    /* 本地文件比续传点短（被改过）：协议错误 */
    write_file(path, blob, 500);
    CHECK_INT(get_to_file(n, port, path, 1000, "bytes=1000-", 0, 0, NULL, &r), CC_ERR_PROTOCOL);
    cc_net_resp_free(&r);
    /* 续传点已到文件尾：416 不是 2xx，正文放内存，文件不动 */
    write_file(path, blob, len);
    CHECK_INT(get_to_file(n, port, path, len, "bytes=3145728-", 0, 0, NULL, &r), 0);
    CHECK_INT((int)r.status, 416);
    CHECK(file_equals(path, blob, len));
    cc_net_resp_free(&r);

    /* 文件上限：Content-Length 已超出时直接拒绝 */
    xfer_path(path, sizeof path, "big.bin");
    CHECK_INT(get_to_file(n, port, path, 0, NULL, 1u << 20, 0, NULL, &r), CC_ERR_TOO_BIG);
    cc_net_resp_free(&r);

    /* 中断：服务端发 1 MiB 后断开 → 失败；按本地已有长度续传 → 完整 */
    testsrv_stop(s, NULL);
    testsrv_blob_cut = 1u << 20;
    testsrv_blob_cut_times = 1;
    s = testsrv_start(SRV_BLOB, &port);
    xfer_path(path, sizeof path, "cut.bin");
    testsrv_blob_cut_hold = cut_landed; /* 断开前确认客户端已落盘：续传点一定大于 0 */
    testsrv_blob_cut_hold_ctx = path;
    cc_path_remove(path);
    int rc = get_to_file(n, port, path, 0, NULL, 0, 0, NULL, &r);
    CHECK(rc < 0);
    cc_net_resp_free(&r);
    cc_file *f = NULL;
    uint64_t have = 0;
    CHECK_INT(cc_file_open(path, &f), 0);
    if (f) {
        cc_file_size(f, &have);
        cc_file_close(f);
    }
    CHECK(have > 0 && have <= (1u << 20));
    char range[64];
    snprintf(range, sizeof range, "bytes=%llu-", (unsigned long long)have);
    CHECK_INT(get_to_file(n, port, path, have, range, 0, 0, NULL, &r), 0);
    CHECK_INT((int)r.status, 206);
    CHECK(file_equals(path, blob, len));
    testsrv_blob_cut_hold = NULL;
    cc_net_resp_free(&r);
    /* 放内存的请求同样不能把截断的正文当成功（Windows 上 WinHTTP 读到提前断开也可能正常返回） */
    testsrv_blob_cut_times = 1;
    char url[96];
    snprintf(url, sizeof url, "http://127.0.0.1:%d/blob", port);
    cc_net_req mq;
    memset(&mq, 0, sizeof mq);
    mq.url = url;
    mq.max_body = 8u << 20;
    rc = cc_net_http(n, &mq, &r);
    CHECK(rc < 0);
    CHECK(r.len == 0);
    cc_net_resp_free(&r);
    testsrv_stop(s, NULL);

    /* 停顿超时：服务端中途停 1.5 s；stall 300 ms 判超时，stall 5 s 不限总时长则成功 */
    testsrv_blob_cut = 0;
    testsrv_blob_stall_ms = 1500;
    s = testsrv_start(SRV_BLOB, &port);
    xfer_path(path, sizeof path, "stall.bin");
    uint64_t t0 = cc_now_ms();
    CHECK_INT(get_to_file(n, port, path, 0, NULL, 0, 300, NULL, &r), CC_ERR_TIMEOUT);
    CHECK(cc_now_ms() - t0 < 1400);
    cc_net_resp_free(&r);
    CHECK_INT(get_to_file(n, port, path, 0, NULL, 0, 5000, NULL, &r), 0);
    CHECK(file_equals(path, blob, len));
    cc_net_resp_free(&r);
    testsrv_stop(s, NULL);

    /* 取消：第一次收到数据就 fire，返回已取消 */
    testsrv_blob_stall_ms = 1000;
    s = testsrv_start(SRV_BLOB, &port);
    xfer_path(path, sizeof path, "cancel.bin");
    prog_init(&p);
    p.cancel_after = cc_net_cancel_new();
    t0 = cc_now_ms();
    CHECK_INT(get_to_file(n, port, path, 0, NULL, 0, 5000, &p, &r), CC_ERR_ABORTED);
    CHECK(cc_now_ms() - t0 < 900);
    CHECK(r.file_size == 0);
    cc_net_resp_free(&r);
    cc_net_cancel_free(p.cancel_after);
    testsrv_stop(s, NULL);

    /* 非 2xx：错误正文放内存（对象存储的 XML），不创建目标文件 */
    testsrv_script_status = 403;
    testsrv_script_ctype = "application/xml";
    testsrv_script_body = "<Error><Code>AccessDenied</Code></Error>";
    testsrv_script_raw = NULL;
    s = testsrv_start(SRV_HTTP_SCRIPT, &port);
    xfer_path(path, sizeof path, "denied.bin");
    CHECK_INT(get_to_file(n, port, path, 0, NULL, 0, 0, NULL, &r), 0);
    CHECK_INT((int)r.status, 403);
    CHECK(strstr(r.body, "AccessDenied") != NULL);
    CHECK(!cc_path_exists(path));
    cc_net_resp_free(&r);
    testsrv_stop(s, NULL);

    /* 写文件模式下回 204：不打开、不截断文件（续传数据不能丢） */
    testsrv_script_status = 204;
    testsrv_script_ctype = NULL;
    testsrv_script_body = NULL;
    s = testsrv_start(SRV_HTTP_SCRIPT, &port);
    write_file(path, blob, 1000);
    CHECK_INT(get_to_file(n, port, path, 1000, "bytes=1000-", 0, 0, NULL, &r), 0);
    CHECK_INT((int)r.status, 204);
    CHECK(file_equals(path, blob, 1000));
    cc_net_resp_free(&r);
    testsrv_stop(s, NULL);

    /* gzip 压缩的放内存响应（Content-Length 是压缩后的长度）：自动解压，不能被长度核对误判为截断（Windows） */
    {
        static const char plain[] = "hello gzip body, hello gzip body";
        uint8_t raw[256];
        int hn = snprintf((char *)raw, sizeof raw, "HTTP/1.1 200 OK\r\nContent-Encoding: gzip\r\nContent-Length: %zu\r\n"
                          "Connection: close\r\n\r\n", (size_t)(10 + 5 + (sizeof plain - 1) + 8));
        uint8_t *g = raw + hn;
        size_t pl = sizeof plain - 1, k = 0;
        const uint8_t hdr[10] = { 0x1f, 0x8b, 8, 0, 0, 0, 0, 0, 0, 0xff };
        memcpy(g, hdr, 10);
        k = 10;
        g[k++] = 1; /* 最后一个块，不压缩 */
        g[k++] = (uint8_t)pl;
        g[k++] = (uint8_t)(pl >> 8);
        g[k++] = (uint8_t)~pl;
        g[k++] = (uint8_t)(~pl >> 8);
        memcpy(g + k, plain, pl);
        k += pl;
        uint32_t crc = cc_crc32(0, plain, pl);
        for (int i = 0; i < 4; i++) g[k++] = (uint8_t)(crc >> (8 * i));
        for (int i = 0; i < 4; i++) g[k++] = (uint8_t)(pl >> (8 * i));
        testsrv_script_raw = (const char *)raw;
        testsrv_script_raw_len = (size_t)hn + k;
        s = testsrv_start(SRV_HTTP_SCRIPT, &port);
        char u[64];
        snprintf(u, sizeof u, "http://127.0.0.1:%d/gz", port);
        cc_net_req q;
        memset(&q, 0, sizeof q);
        q.method = "GET";
        q.url = u;
        q.timeout_ms = 5000;
        CHECK_INT(cc_net_http(n, &q, &r), 0);
        CHECK_INT((int)r.status, 200);
        CHECK(r.len == pl && r.body && memcmp(r.body, plain, pl) == 0);
        cc_net_resp_free(&r);
        testsrv_stop(s, NULL);
        /* 304 带 Content-Length 但没有正文：不是截断 */
        testsrv_script_raw = "HTTP/1.1 304 Not Modified\r\nContent-Length: 1234\r\nConnection: close\r\n\r\n";
        testsrv_script_raw_len = 0;
        s = testsrv_start(SRV_HTTP_SCRIPT, &port);
        snprintf(u, sizeof u, "http://127.0.0.1:%d/nm", port);
        CHECK_INT(cc_net_http(n, &q, &r), 0);
        CHECK_INT((int)r.status, 304);
        cc_net_resp_free(&r);
        testsrv_stop(s, NULL);
        testsrv_script_raw = NULL;
    }

    cc_net_destroy(n);
    free(junk);
    free(blob);
    testsrv_blob_reset();
    cc_path_remove_tree(g_dir);
}

void test_net_upload_put(void) {
    testsrv_blob_reset();
    size_t len = 8u << 20;
    uint8_t *body = make_blob(len, 3);
    CHECK(body != NULL);
    if (!body) return;
    int port = 0;
    testsrv_put_slow_ms = 2; /* 背压：客户端分多次报告上传进度 */
    testsrv *s = testsrv_start(SRV_PUT, &port);
    cc_net *n = xfer_net();
    char url[128];
    snprintf(url, sizeof url, "http://127.0.0.1:%d/bucket/a.bin?X-Amz-Signature=abc%%2Fdef", port);
    const char *hdrs[] = { "content-type: application/octet-stream", NULL };
    cc_net_req q;
    memset(&q, 0, sizeof q);
    q.method = "PUT";
    q.url = url;
    q.headers = hdrs;
    q.body = body;
    q.body_len = len;
    q.stall_ms = 5000;
    prog p;
    prog_init(&p);
    q.progress = on_prog;
    q.progress_ctx = &p;
    cc_net_resp r;
    CHECK_INT(cc_net_http(n, &q, &r), 0);
    CHECK_INT((int)r.status, 200);
    char etag[64], want[64];
    snprintf(want, sizeof want, "\"%08x\"", (unsigned)cc_crc32(0, body, len));
    CHECK(cc_net_resp_header(&r, "ETag", etag, sizeof etag));
    CHECK_STR(etag, want);
    CHECK(p.calls > 1 && p.monotonic);
    CHECK(p.last_sent == len && p.last_send_total == len);
    cc_net_resp_free(&r);
    testsrv_stats st;
    testsrv_stop(s, &st);
    CHECK(st.put_len == len);
    CHECK(st.put_crc == cc_crc32(0, body, len));
    CHECK(strstr(st.last_head, "PUT /bucket/a.bin?X-Amz-Signature=abc%2Fdef ") != NULL); /* 签名地址原样发出 */
    CHECK(strstr(st.last_head, "Authorization") == NULL && strstr(st.last_head, "authorization") == NULL);
    CHECK(strstr(st.last_head, "Content-Length: 8388608") != NULL || strstr(st.last_head, "content-length: 8388608") != NULL);

    /* 签名过期：对象存储回 403 + XML，返回 0 与状态码，正文可读 */
    testsrv_put_status = 403;
    testsrv_put_slow_ms = 0;
    s = testsrv_start(SRV_PUT, &port);
    snprintf(url, sizeof url, "http://127.0.0.1:%d/bucket/a.bin", port);
    q.progress = NULL;
    CHECK_INT(cc_net_http(n, &q, &r), 0);
    CHECK_INT((int)r.status, 403);
    CHECK(strstr(r.body, "<Code>AccessDenied</Code>") != NULL);
    cc_net_resp_free(&r);
    testsrv_stop(s, NULL);
    cc_net_destroy(n);
    free(body);
    testsrv_blob_reset();
}

void test_net_header_parsing(void) {
    uint64_t a, b, t;
    CHECK(cc_net_parse_content_range("bytes 100-199/1000", &a, &b, &t) && a == 100 && b == 199 && t == 1000);
    CHECK(cc_net_parse_content_range("bytes 0-0/1", &a, &b, &t) && a == 0 && b == 0 && t == 1);
    CHECK(cc_net_parse_content_range("bytes 5-9/*", &a, &b, &t) && a == 5 && t == 0);
    CHECK(cc_net_parse_content_range(" bytes=5-9/10", &a, &b, &t) && a == 5 && b == 9);
    CHECK(!cc_net_parse_content_range("bytes 9-5/10", &a, &b, &t));   /* 终点小于起点 */
    CHECK(!cc_net_parse_content_range("bytes 5-10/10", &a, &b, &t));  /* 终点越过总长 */
    CHECK(!cc_net_parse_content_range("bytes */10", &a, &b, &t));     /* 416 的形式 */
    CHECK(!cc_net_parse_content_range("items 1-2/3", &a, &b, &t));
    CHECK(!cc_net_parse_content_range("bytes 1-2/3x", &a, &b, &t));
    CHECK(!cc_net_parse_content_range("bytes 99999999999999999999-1/2", &a, &b, &t)); /* 溢出 */
    CHECK(!cc_net_parse_content_range(NULL, &a, &b, &t));
    char v[16];
    const char *head = "Content-Type: text/plain\r\nETag:   \"x\"  \r\nX-Long: 0123456789abcdef\r\netag: second\r\n";
    CHECK(cc_net_head_get(head, "ETAG", v, sizeof v));
    CHECK_STR(v, "\"x\"");
    CHECK(!cc_net_head_get(head, "X-Long", v, sizeof v)); /* 放不下 */
    CHECK(!cc_net_head_get(head, "Content", v, sizeof v)); /* 名称要完整匹配 */
    CHECK(!cc_net_head_get(NULL, "ETag", v, sizeof v));
}

/* ================================================================ 传输层（transfer.c） */
#include "../src/json.h"
#include "../src/transfer.h"

void test_xfer_basics(void) {
    /* 节流：间隔内不报；只增不减；到 100% 一定报且只报一次 */
    cc_xfer_throttle t;
    uint64_t out = 0;
    cc_xfer_throttle_init(&t, 80);
    CHECK(cc_xfer_throttle_next(&t, 10, 100, 1000, &out) && out == 10);
    CHECK(!cc_xfer_throttle_next(&t, 20, 100, 1050, &out));
    CHECK(cc_xfer_throttle_next(&t, 30, 100, 1080, &out) && out == 30);
    CHECK(!cc_xfer_throttle_next(&t, 5, 100, 2000, &out));             /* 回落：按已报告值，值没变不报 */
    CHECK(cc_xfer_throttle_next(&t, 100, 100, 2001, &out) && out == 100); /* 完成：不受间隔限制 */
    CHECK(!cc_xfer_throttle_next(&t, 100, 100, 3000, &out));
    cc_xfer_throttle_init(&t, 0);
    CHECK(t.interval_ms == 80);

    /* 退避：0.6 s 起翻倍，封顶 8 s */
    CHECK_INT(cc_xfer_backoff_ms(1), 600);
    CHECK_INT(cc_xfer_backoff_ms(2), 1200);
    CHECK_INT(cc_xfer_backoff_ms(4), 4800);
    CHECK_INT(cc_xfer_backoff_ms(5), 8000);
    CHECK_INT(cc_xfer_backoff_ms(30), 8000);
    CHECK_INT(cc_xfer_backoff_ms(0), 600);
    /* 可重试 */
    CHECK(cc_xfer_retryable(CC_ERR_NETWORK, 0) && cc_xfer_retryable(CC_ERR_TIMEOUT, 0));
    CHECK(!cc_xfer_retryable(CC_ERR_ABORTED, 0) && !cc_xfer_retryable(CC_ERR_TLS, 0));
    CHECK(cc_xfer_retryable(0, 500) && cc_xfer_retryable(0, 503) && cc_xfer_retryable(0, 408));
    CHECK(cc_xfer_retryable(0, 425) && cc_xfer_retryable(0, 429));
    CHECK(!cc_xfer_retryable(0, 400) && !cc_xfer_retryable(0, 403) && !cc_xfer_retryable(0, 404));

    /* 签名解析：url 必须 http(s)；method 可缺；headers 原样（Host、Authorization、Cookie 去掉）；非法头整体失败 */
    const char *js = "{\"url\":\"https://b.example/k?X-Amz-Signature=a%2Fb\",\"method\":\"PUT\","
                     "\"headers\":{\"content-type\":\"image/jpeg\",\"host\":\"b.example\",\"Authorization\":\"x\","
                     "\"x-amz-acl\":\"private\",\"Cookie\":\"c\"},\"key\":\"k\"}";
    cj_err e;
    cj_doc *d = cj_read(js, strlen(js), &e);
    CHECK(d != NULL);
    cc_xfer_sig sig;
    CHECK_INT(cc_xfer_sig_parse(cj_doc_get_root(d), &sig), 0);
    CHECK_STR(sig.url, "https://b.example/k?X-Amz-Signature=a%2Fb");
    CHECK_STR(sig.method, "PUT");
    CHECK_INT(sig.nheaders, 2);
    CHECK_STR(sig.headers[0], "content-type: image/jpeg");
    CHECK_STR(sig.headers[1], "x-amz-acl: private");
    CHECK(sig.headers[2] == NULL);
    cc_xfer_sig_free(&sig);
    cj_doc_free(d);
    const char *bad[] = { "{\"url\":\"ftp://x/y\"}", "{\"method\":\"PUT\"}", "{\"url\":\"https://x\",\"headers\":{\"a\":\"b\\nc\"}}",
                          "{\"url\":\"https://x\",\"headers\":{\"a b\":\"c\"}}" };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        d = cj_read(bad[i], strlen(bad[i]), &e);
        CHECK(d != NULL);
        CHECK_INT(cc_xfer_sig_parse(cj_doc_get_root(d), &sig), CC_ERR_PROTOCOL);
        CHECK(sig.url == NULL && sig.nheaders == 0);
        cj_doc_free(d);
    }
    d = cj_read("{\"url\":\"http://x/y\"}", 20, &e);
    CHECK_INT(cc_xfer_sig_parse(cj_doc_get_root(d), &sig), 0);
    CHECK(sig.method == NULL && sig.nheaders == 0);
    cc_xfer_sig_free(&sig);
    cj_doc_free(d);
}

static void sig_for(cc_xfer_sig *s, int port, const char *path) {
    memset(s, 0, sizeof *s);
    char url[160];
    snprintf(url, sizeof url, "http://127.0.0.1:%d%s", port, path);
    s->url = malloc(strlen(url) + 1);
    strcpy(s->url, url);
}

static int count_ci(const char *head, const char *name) {
    int n = 0;
    size_t nl = strlen(name);
    for (const char *p = head; *p; p++) {
        if ((p == head || p[-1] == '\n')) {
            size_t i = 0;
            while (i < nl && p[i] && (p[i] | 32) == (name[i] | 32)) i++;
            if (i == nl && p[i] == ':') n++;
        }
    }
    return n;
}

typedef struct {
    cc_mutex mu;
    uint64_t last;
    int calls;
    bool monotonic;
    cc_net_cancel *cancel_at_half; /* 进度达到 cancel_from（0 = 总长的 1/4）时 fire */
    uint64_t cancel_from;
    uint64_t total;
} xprog;

static void on_xprog(void *ctx, uint64_t done, uint64_t total) {
    xprog *p = ctx;
    cc_mutex_lock(&p->mu);
    if (done < p->last) p->monotonic = false;
    p->last = done;
    p->total = total;
    p->calls++;
    cc_mutex_unlock(&p->mu);
    if (p->cancel_at_half && total && done >= (p->cancel_from ? p->cancel_from : total / 4)) cc_net_cancel_fire(p->cancel_at_half);
}

static void xprog_init(xprog *p) {
    memset(p, 0, sizeof *p);
    cc_mutex_init(&p->mu);
    p->monotonic = true;
}

void test_xfer_put(void) {
    testsrv_blob_reset();
    size_t len = 3u << 20;
    uint8_t *body = make_blob(len, 11);
    int port = 0;
    testsrv *s = testsrv_start(SRV_PUT, &port);
    cc_net *n = xfer_net();
    cc_xfer_sig sig;
    sig_for(&sig, port, "/bucket/a.jpg?X-Amz-Signature=s");
    cc_xfer_sig_add_header(&sig, "content-type", "image/jpeg");
    CHECK(cc_xfer_sig_add_header(&sig, "Authorization", "Bearer leak")); /* 忽略 */
    CHECK_INT(sig.nheaders, 1);
    xprog p;
    xprog_init(&p);
    cc_xfer_put_job job = { &sig, "application/octet-stream", body, len, 5000, 0, NULL, on_xprog, &p, 0 };
    cc_xfer_result res;
    CHECK_INT(cc_xfer_put(n, &job, &res), 0);
    char want[32];
    snprintf(want, sizeof want, "\"%08x\"", (unsigned)cc_crc32(0, body, len));
    CHECK_STR(res.etag, want);
    CHECK_INT(res.attempts, 1);
    CHECK(p.monotonic && p.last == len && p.total == len);
    testsrv_stats st;
    testsrv_stop(s, &st);
    CHECK(st.put_len == len && st.put_crc == cc_crc32(0, body, len));
    /* 签名头里有 Content-Type：只发它一个，不发调用方的；不带 Authorization */
    CHECK_INT(count_ci(st.last_head, "content-type"), 1);
    CHECK(strstr(st.last_head, "image/jpeg") != NULL);
    CHECK_INT(count_ci(st.last_head, "authorization"), 0);
    cc_xfer_sig_free(&sig);

    /* 签名头没有 Content-Type：用调用方的 */
    s = testsrv_start(SRV_PUT, &port);
    sig_for(&sig, port, "/bucket/b.bin");
    job.progress = NULL;
    CHECK_INT(cc_xfer_put(n, &job, &res), 0);
    testsrv_stop(s, &st);
    CHECK(strstr(st.last_head, "application/octet-stream") != NULL);
    cc_xfer_sig_free(&sig);
    /* 两边都没有 Content-Type：一个都不发（网络层不得自行补默认类型，否则与签名不符） */
    s = testsrv_start(SRV_PUT, &port);
    sig_for(&sig, port, "/bucket/b2.bin");
    job.content_type = NULL;
    CHECK_INT(cc_xfer_put(n, &job, &res), 0);
    testsrv_stop(s, &st);
    CHECK_INT(count_ci(st.last_head, "content-type"), 0);
    job.content_type = "application/octet-stream";
    cc_xfer_sig_free(&sig);

    /* 连接中断一次：自动重试成功（退避 0.6 s） */
    testsrv_put_drop_times = 1;
    s = testsrv_start(SRV_PUT, &port);
    sig_for(&sig, port, "/bucket/c.bin");
    CHECK_INT(cc_xfer_put(n, &job, &res), 0);
    CHECK_INT(res.attempts, 2);
    testsrv_stop(s, &st);
    CHECK(st.put_len == len);
    cc_xfer_sig_free(&sig);

    /* 签名过期：不重试，返回 EXPIRED，原因带对象存储的错误码 */
    s = testsrv_start(SRV_PUT, &port);
    sig_for(&sig, port, "/bucket/expired.bin");
    CHECK_INT(cc_xfer_put(n, &job, &res), CC_ERR_EXPIRED);
    CHECK_INT(res.attempts, 1);
    CHECK_INT((int)res.status, 403);
    CHECK(strstr(res.error, "AccessDenied") != NULL);
    cc_xfer_sig_free(&sig);
    /* 400：不可重试 */
    sig_for(&sig, port, "/bucket/bad.bin");
    CHECK_INT(cc_xfer_put(n, &job, &res), CC_ERR_REJECTED);
    CHECK_INT(res.attempts, 1);
    cc_xfer_sig_free(&sig);
    testsrv_stop(s, NULL);
    /* 503：重试用尽（max_retries 1 → 共 2 次） */
    testsrv_put_status = 503;
    s = testsrv_start(SRV_PUT, &port);
    sig_for(&sig, port, "/bucket/d.bin");
    job.max_retries = 1;
    CHECK_INT(cc_xfer_put(n, &job, &res), CC_ERR_REJECTED);
    CHECK_INT(res.attempts, 2);
    CHECK_INT((int)res.status, 503);
    testsrv_stop(s, NULL);
    /* 已取消：不发请求 */
    cc_net_cancel *c = cc_net_cancel_new();
    cc_net_cancel_fire(c);
    job.cancel = c;
    CHECK_INT(cc_xfer_put(n, &job, &res), CC_ERR_ABORTED);
    CHECK_INT(res.attempts, 0);
    cc_net_cancel_free(c);
    cc_xfer_sig_free(&sig);
    job.sig = NULL;
    CHECK_INT(cc_xfer_put(n, &job, &res), CC_ERR_INVALID);
    cc_net_destroy(n);
    free(body);
    testsrv_blob_reset();
}

/* ---- 分片：假业务接口 ---- */
typedef struct {
    cc_mutex mu;
    int port;
    const uint8_t *data;
    uint64_t size, part_size;
    int total;
    int expired_part;      /* 该片第一次签名给过期地址；负数 = 每次都给过期地址 */
    int expired_given;
    int bad_part;          /* 该片给 400 地址 */
    int signs, commits, completes;
    int complete_fail;     /* 合并先失败这么多次（返回 complete_status） */
    int complete_status;
    bool session_done;     /* 查询会话时报告已完成 */
    int session_queries;
    bool etags_ok;         /* 合并时 ETag 与各片内容对得上 */
    int no_cancel;         /* 回调拿到的取消令牌为 NULL 的次数 */
    int sign_wait_part;    /* 该片签名时一直等到令牌被 fire（最多 5 秒），模拟慢业务接口 */
} fake_mp;

static int fake_sign(void *ctx, int part, cc_net_cancel *cancel, cc_xfer_sig *out) {
    fake_mp *f = ctx;
    char path[96];
    if (part == f->sign_wait_part) {
        for (int i = 0; i < 500 && !cc_net_cancel_fired(cancel); i++) cc_sleep_ms(10);
        if (cc_net_cancel_fired(cancel)) return CC_ERR_ABORTED;
    }
    cc_mutex_lock(&f->mu);
    f->signs++;
    if (!cancel) f->no_cancel++;
    bool expired = f->expired_part < 0 && -f->expired_part == part;
    if (f->expired_part == part && !f->expired_given) {
        f->expired_given = 1;
        expired = true;
    }
    cc_mutex_unlock(&f->mu);
    snprintf(path, sizeof path, "/up/%s/%d?uploadId=u&partNumber=%d", expired ? "expired" : part == f->bad_part ? "bad" : "ok",
             part, part);
    sig_for(out, f->port, path);
    return 0;
}

static int fake_commit(void *ctx, int part, const char *etag) {
    (void)part;
    (void)etag;
    fake_mp *f = ctx;
    cc_mutex_lock(&f->mu);
    f->commits++;
    cc_mutex_unlock(&f->mu);
    return 500; /* 记录失败不影响整体 */
}

static int fake_complete(void *ctx, const cc_xfer_part *parts, int n, cc_net_cancel *cancel) {
    (void)cancel; /* 用例里调用方不一定给令牌 */
    fake_mp *f = ctx;
    f->completes++;
    if (f->complete_fail > 0) {
        f->complete_fail--;
        return f->complete_status;
    }
    f->etags_ok = n == f->total;
    for (int i = 0; i < n && f->etags_ok; i++) {
        uint64_t off = (uint64_t)i * f->part_size, len = f->size - off < f->part_size ? f->size - off : f->part_size;
        char want[32];
        snprintf(want, sizeof want, "\"%08x\"", (unsigned)cc_crc32(0, f->data + off, (size_t)len));
        if (parts[i].part != i + 1 || strcmp(parts[i].etag, want) != 0) f->etags_ok = false;
    }
    return 0;
}

static int fake_session(void *ctx, cc_net_cancel *cancel, bool *done) {
    (void)cancel;
    fake_mp *f = ctx;
    f->session_queries++;
    *done = f->session_done;
    return 0;
}

static void fire_later(void *c) {
    cc_sleep_ms(300);
    cc_net_cancel_fire(c);
}

void test_xfer_multipart(void) {
    xfer_dir();
    testsrv_blob_reset();
    uint64_t size = (5u << 20) + 12345, psz = 1u << 20;
    int total = 6;
    uint8_t *data = make_blob((size_t)size, 21);
    char path[1100];
    xfer_path(path, sizeof path, "mp-src.bin");
    write_file(path, data, (size_t)size);
    int port = 0;
    testsrv *s = testsrv_start(SRV_PUT, &port);
    cc_net *n = xfer_net();
    fake_mp f;
    memset(&f, 0, sizeof f);
    cc_mutex_init(&f.mu);
    f.port = port;
    f.data = data;
    f.size = size;
    f.part_size = psz;
    f.total = total;
    f.expired_part = 3;
    cc_xfer_mp_ops ops = { &f, fake_sign, fake_commit, fake_complete, fake_session };
    xprog p;
    xprog_init(&p);
    cc_xfer_mp_job job;
    memset(&job, 0, sizeof job);
    job.path = path;
    job.file_size = size;
    job.part_size = psz;
    job.total_parts = total;
    job.stall_ms = 5000;
    job.progress = on_xprog;
    job.progress_ctx = &p;
    cc_xfer_result res;

    /* 全部成功：第 3 片先拿到过期签名，立即重签（多一次 PUT，不退避）；合并时 ETag 与各片内容一致 */
    uint64_t t0 = cc_now_ms();
    CHECK_INT(cc_xfer_multipart(n, &job, &ops, &res), 0);
    CHECK(cc_now_ms() - t0 < 3000);
    CHECK_INT(res.attempts, total + 1);
    CHECK_INT(f.signs, total + 1);
    CHECK_INT(f.commits, total);
    CHECK_INT(f.completes, 1);
    CHECK(f.etags_ok);
    CHECK(p.monotonic && p.last == size && p.total == size);
    CHECK_INT(f.no_cancel, 0); /* 签名回调总能拿到线程令牌 */

    /* 续传：第 1、2 片已传（ETag 来自会话查询），只传其余 4 片；进度从已传字节起算 */
    char e1[32], e2[32];
    snprintf(e1, sizeof e1, "\"%08x\"", (unsigned)cc_crc32(0, data, (size_t)psz));
    snprintf(e2, sizeof e2, "\"%08x\"", (unsigned)cc_crc32(0, data + psz, (size_t)psz));
    const char *done[6] = { e1, e2, NULL, NULL, NULL, NULL };
    job.done_etags = done;
    f.signs = f.commits = f.completes = 0;
    f.expired_part = 0;
    xprog_init(&p);
    CHECK_INT(cc_xfer_multipart(n, &job, &ops, &res), 0);
    CHECK_INT(res.attempts, 4);
    CHECK_INT(f.signs, 4);
    CHECK(f.etags_ok);
    CHECK(p.monotonic && p.last == size);
    job.done_etags = NULL;

    /* 中断一次：该片退避后重试成功 */
    testsrv_put_drop_times = 1;
    f.completes = 0;
    CHECK_INT(cc_xfer_multipart(n, &job, &ops, &res), 0);
    CHECK_INT(res.attempts, total + 1);
    CHECK(f.etags_ok);

    /* 重签后仍过期：EXPIRED，不合并 */
    f.expired_part = -4;
    f.completes = 0;
    CHECK_INT(cc_xfer_multipart(n, &job, &ops, &res), CC_ERR_EXPIRED);
    CHECK_INT(f.completes, 0);
    CHECK_INT((int)res.status, 403);
    f.expired_part = 0;

    /* 某片 400：不可重试，其余分片停下，不合并 */
    f.bad_part = 2;
    f.commits = 0;
    CHECK_INT(cc_xfer_multipart(n, &job, &ops, &res), CC_ERR_REJECTED);
    CHECK_INT((int)res.status, 400);
    CHECK_INT(f.completes, 0);
    CHECK(res.attempts <= total);
    CHECK(f.commits < total - 1); /* 不停的话其余 5 片都会传完；串行测试服务器下 400 之后不再有新片开始 */
    f.bad_part = 0;

    /* 合并：503 一次后重试成功 */
    f.complete_fail = 1;
    f.complete_status = 503;
    f.completes = 0;
    CHECK_INT(cc_xfer_multipart(n, &job, &ops, &res), 0);
    CHECK_INT(f.completes, 2);
    /* 合并 400（例如响应丢失后重发）：查会话已完成 → 成功 */
    f.complete_fail = 1;
    f.complete_status = 400;
    f.session_done = true;
    f.session_queries = 0;
    CHECK_INT(cc_xfer_multipart(n, &job, &ops, &res), 0);
    CHECK_INT(f.session_queries, 1);
    /* 合并 400 且会话未完成 → 拒绝 */
    f.complete_fail = 1;
    f.session_done = false;
    CHECK_INT(cc_xfer_multipart(n, &job, &ops, &res), CC_ERR_REJECTED);
    f.complete_fail = 0;

    /* 分片签名不含 Content-Type：分片 PUT 一个都不发 */
    testsrv_stats st;
    testsrv_stop(s, &st);
    CHECK(st.last_head[0] != 0);
    CHECK_INT(count_ci(st.last_head, "content-type"), 0);

    /* 取消：服务端极慢（每 64 KiB 停 200 ms，一片要 3 秒多），刚开始传就取消 → ABORTED，不合并；
     * 正在传的分片必须被打断（每个工作线程都有自己的取消令牌），所以远早于一片传完就返回 */
    testsrv_put_slow_ms = 200;
    s = testsrv_start(SRV_PUT, &port);
    f.port = port;
    f.completes = 0;
    xprog_init(&p);
    p.cancel_at_half = cc_net_cancel_new();
    job.cancel = p.cancel_at_half;
    cc_thread ct; /* 不靠进度回调触发：loopback 上发送进度要等对端读走才上报，时机不稳定 */
    CHECK_INT(cc_thread_start(&ct, fire_later, p.cancel_at_half), 0);
    t0 = cc_now_ms();
    CHECK_INT(cc_xfer_multipart(n, &job, &ops, &res), CC_ERR_ABORTED);
    CHECK(cc_now_ms() - t0 < 1500); /* 300 ms 时取消；一片要 3 秒多，没打断在传分片就会超时 */
    CHECK_INT(res.attempts, 3);     /* 只发出了并发的 3 片，都被打断 */
    cc_thread_join(&ct);
    cc_net_cancel_free(p.cancel_at_half);
    /* 卡在签名（慢业务接口）时取消：签名回调拿到的线程令牌被 fire，尽快返回 */
    f.sign_wait_part = 1;
    p.cancel_at_half = cc_net_cancel_new();
    job.cancel = p.cancel_at_half;
    CHECK_INT(cc_thread_start(&ct, fire_later, p.cancel_at_half), 0);
    t0 = cc_now_ms();
    CHECK_INT(cc_xfer_multipart(n, &job, &ops, &res), CC_ERR_ABORTED);
    CHECK(cc_now_ms() - t0 < 1500);
    cc_thread_join(&ct);
    f.sign_wait_part = 0;
    CHECK_INT(f.completes, 0);
    job.cancel = NULL;
    cc_net_cancel_free(p.cancel_at_half);
    testsrv_stop(s, NULL);
    testsrv_put_slow_ms = 0;

    /* 参数校验：分片数与大小对不上、分片过小 */
    job.total_parts = 5;
    CHECK_INT(cc_xfer_multipart(n, &job, &ops, &res), CC_ERR_INVALID);
    job.total_parts = total;
    job.part_size = 512u << 10;
    CHECK_INT(cc_xfer_multipart(n, &job, &ops, &res), CC_ERR_INVALID);
    job.part_size = psz;
    /* 源文件变短：读片失败 → CC_ERR_IO */
    s = testsrv_start(SRV_PUT, &port);
    f.port = port;
    write_file(path, data, (size_t)size - 20000);
    CHECK_INT(cc_xfer_multipart(n, &job, &ops, &res), CC_ERR_IO);
    testsrv_stop(s, NULL);

    cc_net_destroy(n);
    cc_mutex_destroy(&f.mu);
    free(data);
    testsrv_blob_reset();
    cc_path_remove_tree(g_dir);
}

void test_xfer_download(void) {
    xfer_dir();
    testsrv_blob_reset();
    size_t len = (2u << 20) + 777;
    uint8_t *blob = make_blob(len, 5);
    testsrv_blob = blob;
    testsrv_blob_len = len;
    uint8_t d[32];
    char hex[65];
    cc_sha256(blob, len, d);
    cc_hex_lower(d, 32, hex);
    int port = 0;
    testsrv *s = testsrv_start(SRV_BLOB, &port);
    cc_net *n = xfer_net();
    char url[96], dest[1100], part[1200];
    snprintf(url, sizeof url, "http://127.0.0.1:%d/f", port);
    xfer_path(dest, sizeof dest, "dl.bin");
    snprintf(part, sizeof part, "%s.part", dest);
    xprog p;
    xprog_init(&p);
    cc_xfer_dl_job job;
    memset(&job, 0, sizeof job);
    job.url = url;
    job.dest_path = dest;
    job.expected_size = len;
    job.expected_sha256 = hex;
    job.stall_ms = 5000;
    job.progress = on_xprog;
    job.progress_ctx = &p;
    cc_xfer_result res;

    /* 完整下载：校验通过，改名为目标，.part 不留；进度到 100% */
    CHECK_INT(cc_xfer_download(n, &job, &res), 0);
    CHECK(file_equals(dest, blob, len));
    CHECK(!cc_path_exists(part));
    CHECK(p.monotonic && p.last == len && p.total == len);
    CHECK_INT(res.attempts, 1);

    /* 中断一次：自动退避后按 .part 长度续传 */
    testsrv_stop(s, NULL);
    testsrv_blob_cut = 700000;
    testsrv_blob_cut_times = 1;
    testsrv_blob_cut_hold = cut_landed; /* 断开前确认 .part 已落下这 700000 字节：第二次一定是续传 */
    testsrv_blob_cut_hold_ctx = part;
    s = testsrv_start(SRV_BLOB, &port);
    snprintf(url, sizeof url, "http://127.0.0.1:%d/f", port);
    cc_path_remove(dest);
    CHECK_INT(cc_xfer_download(n, &job, &res), 0);
    CHECK_INT(res.attempts, 2);
    CHECK(file_equals(dest, blob, len));
    testsrv_stats st;
    testsrv_stop(s, &st);
    CHECK(strstr(st.last_head, "Range: bytes=") != NULL); /* 第二次是续传 */
    testsrv_blob_cut = 0;
    testsrv_blob_cut_hold = NULL;

    /* 上次已下完（.part 满长）没来得及改名：不发请求，直接校验改名 */
    s = testsrv_start(SRV_BLOB, &port);
    snprintf(url, sizeof url, "http://127.0.0.1:%d/f", port);
    cc_path_remove(dest);
    write_file(part, blob, len);
    CHECK_INT(cc_xfer_download(n, &job, &res), 0);
    CHECK_INT(res.attempts, 0);
    CHECK_INT(testsrv_requests(s), 0);
    CHECK(file_equals(dest, blob, len));

    /* 内容不符：SHA-256 不对 → CORRUPT，不留目标与 .part */
    xfer_path(dest, sizeof dest, "bad.bin");
    snprintf(part, sizeof part, "%s.part", dest);
    job.expected_sha256 = "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff";
    CHECK_INT(cc_xfer_download(n, &job, &res), CC_ERR_CORRUPT);
    CHECK(!cc_path_exists(dest) && !cc_path_exists(part));
    /* 大小不符 */
    job.expected_sha256 = NULL;
    job.expected_size = len + 1;
    CHECK_INT(cc_xfer_download(n, &job, &res), CC_ERR_CORRUPT);
    CHECK_INT(res.attempts, 1); /* 200 已收满它声明的长度：不再反复要 */
    CHECK(!cc_path_exists(dest));
    /* 不知道大小：按响应声明的长度（Content-Length / Content-Range 总长）校验，通过。
     * 正文被截断时网络层先按 Content-Length 判为网络错误，这里是第二道，单测造不出只过第一道的情况 */
    job.expected_size = 0;
    CHECK_INT(cc_xfer_download(n, &job, &res), 0);
    CHECK(file_equals(dest, blob, len));
    /* 上限 */
    cc_path_remove(dest);
    job.max_size = 1u << 20;
    CHECK_INT(cc_xfer_download(n, &job, &res), CC_ERR_TOO_BIG);
    job.expected_size = len;
    int before = testsrv_requests(s);
    CHECK_INT(cc_xfer_download(n, &job, &res), CC_ERR_TOO_BIG); /* 预知大小时不发请求 */
    CHECK_INT(testsrv_requests(s), before);
    CHECK_INT(res.attempts, 0);
    job.max_size = 0;
    testsrv_stop(s, NULL);

    /* .part 比服务端内容还长（不知道大小时）：416 → 删掉重下 */
    s = testsrv_start(SRV_BLOB, &port);
    snprintf(url, sizeof url, "http://127.0.0.1:%d/f", port);
    job.expected_size = 0;
    uint8_t *longer = make_blob(len + 100, 8);
    write_file(part, longer, len + 100);
    CHECK_INT(cc_xfer_download(n, &job, &res), 0);
    CHECK(file_equals(dest, blob, len));
    free(longer);
    testsrv_stop(s, NULL);

    /* 地址过期：403 → EXPIRED，.part 保留以便换地址后续传 */
    testsrv_script_status = 403;
    testsrv_script_ctype = "application/xml";
    testsrv_script_body = "<Error><Code>AccessDenied</Code><Message>Request has expired</Message></Error>";
    testsrv_script_raw = NULL;
    s = testsrv_start(SRV_HTTP_SCRIPT, &port);
    snprintf(url, sizeof url, "http://127.0.0.1:%d/f", port);
    cc_path_remove(dest);
    write_file(part, blob, 1000);
    job.expected_sha256 = hex; /* 有哈希才续用上次的 .part */
    CHECK_INT(cc_xfer_download(n, &job, &res), CC_ERR_EXPIRED);
    CHECK(strstr(res.error, "AccessDenied") != NULL);
    CHECK(cc_path_exists(part));
    testsrv_stop(s, NULL);
    /* 404：不可重试 */
    testsrv_script_status = 404;
    s = testsrv_start(SRV_HTTP_SCRIPT, &port);
    snprintf(url, sizeof url, "http://127.0.0.1:%d/f", port);
    CHECK_INT(cc_xfer_download(n, &job, &res), CC_ERR_REJECTED);
    CHECK_INT(res.attempts, 1);
    testsrv_stop(s, NULL);

    /* 服务端每次只给一段 206（Content-Range 如实标终点）：接着续传，不删已下部分；知道/不知道大小都行 */
    for (int known = 1; known >= 0; known--) {
        testsrv_blob_reset();
        testsrv_blob = blob;
        testsrv_blob_len = len;
        testsrv_blob_max_chunk = 300000;
        s = testsrv_start(SRV_BLOB, &port);
        snprintf(url, sizeof url, "http://127.0.0.1:%d/f", port);
        cc_path_remove(dest);
        write_file(part, blob, 1000);
        job.expected_size = known ? len : 0;
        job.expected_sha256 = hex;
        CHECK_INT(cc_xfer_download(n, &job, &res), 0);
        CHECK(file_equals(dest, blob, len));
        CHECK_INT(res.attempts, (int)((len - 1000 + 299999) / 300000)); /* 一段一次，没有失败重试 */
        CHECK_INT(testsrv_requests(s), res.attempts);
        testsrv_stop(s, NULL);
    }

    /* 续传带 If-Range（本次首个响应的 ETag）与 Accept-Encoding: identity */
    testsrv_blob_reset();
    testsrv_blob = blob;
    testsrv_blob_len = len;
    testsrv_blob_cut = 700000;
    testsrv_blob_cut_times = 1;
    testsrv_blob_cut_hold = cut_landed;
    testsrv_blob_cut_hold_ctx = part;
    s = testsrv_start(SRV_BLOB, &port);
    snprintf(url, sizeof url, "http://127.0.0.1:%d/f", port);
    cc_path_remove(dest);
    cc_path_remove(part);
    job.expected_size = len;
    CHECK_INT(cc_xfer_download(n, &job, &res), 0);
    CHECK(file_equals(dest, blob, len));
    testsrv_stop(s, &st);
    CHECK(strstr(st.last_head, "If-Range: \"blob\"") != NULL);
    CHECK(strstr(st.last_head, "Accept-Encoding: identity") != NULL);

    /* 下到一半服务端内容被替换（ETag 变了）：If-Range 不符 → 服务端回 200 全量，结果是新内容而不是拼接 */
    uint8_t *blob2 = make_blob(len, 9);
    char hex2[65];
    cc_sha256(blob2, len, d);
    cc_hex_lower(d, 32, hex2);
    testsrv_blob_reset();
    testsrv_blob = blob;
    testsrv_blob_len = len;
    testsrv_blob_next = blob2;
    testsrv_blob_cut = 700000;
    testsrv_blob_cut_times = 1;
    testsrv_blob_cut_hold = cut_landed; /* 第二次一定带 If-Range（不符而回 200 全量） */
    testsrv_blob_cut_hold_ctx = part;
    s = testsrv_start(SRV_BLOB, &port);
    snprintf(url, sizeof url, "http://127.0.0.1:%d/f", port);
    cc_path_remove(dest);
    job.expected_sha256 = hex2;
    CHECK_INT(cc_xfer_download(n, &job, &res), 0);
    CHECK(file_equals(dest, blob2, len));
    CHECK_INT(res.attempts, 2);
    testsrv_stop(s, &st);
    CHECK(strstr(st.last_head, "If-Range: \"blob\"") != NULL);
    job.expected_sha256 = hex;
    free(blob2);
    testsrv_blob_reset();
    testsrv_blob = blob;
    testsrv_blob_len = len;

    /* 上次调用留下的 .part 而没给哈希：发现不了服务端文件被替换后的拼接，所以不续用，从头下 */
    s = testsrv_start(SRV_BLOB, &port);
    snprintf(url, sizeof url, "http://127.0.0.1:%d/f", port);
    cc_path_remove(dest);
    uint8_t *junk = make_blob(1000, 77);
    write_file(part, junk, 1000);
    free(junk);
    job.expected_sha256 = NULL;
    job.expected_size = len;
    CHECK_INT(cc_xfer_download(n, &job, &res), 0);
    CHECK(file_equals(dest, blob, len));
    CHECK_INT(res.attempts, 1);
    testsrv_stop(s, &st);
    CHECK(strstr(st.last_head, "Range:") == NULL);
    job.expected_sha256 = hex;

    /* 取消：服务端中途停顿，传到 1/4 时取消 */
    testsrv_blob_stall_ms = 2000;
    s = testsrv_start(SRV_BLOB, &port);
    snprintf(url, sizeof url, "http://127.0.0.1:%d/f", port);
    cc_path_remove(part);
    cc_path_remove(dest);
    job.expected_size = len;
    xprog_init(&p);
    p.cancel_at_half = cc_net_cancel_new();
    p.cancel_from = 1; /* 节流下数据成批到达，第一次报告就取消 */
    job.cancel = p.cancel_at_half;
    uint64_t t0 = cc_now_ms();
    CHECK_INT(cc_xfer_download(n, &job, &res), CC_ERR_ABORTED);
    CHECK(cc_now_ms() - t0 < 1500);
    CHECK(!cc_path_exists(dest));
    cc_net_cancel_free(p.cancel_at_half);
    testsrv_stop(s, NULL);

    cc_net_destroy(n);
    free(blob);
    testsrv_blob_reset();
    cc_path_remove_tree(g_dir);
}
