/* 进程内环回假服务端：用原始套接字在 127.0.0.1 上模拟 HTTP 与 WebSocket 服务端，覆盖握手、分片、控制帧与失败路径。 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../src/crypto.h"
#include "../src/thread.h"
#include "wsframe.h"
#include "test.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
#define BAD_SOCK INVALID_SOCKET
#define close_sock closesocket
#else
#include <signal.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int sock_t;
#define BAD_SOCK (-1)
#define close_sock close
#endif

#define STOPPED(s) __atomic_load_n(&(s)->stop, __ATOMIC_ACQUIRE)

int testsrv_close_code = 1012;
int testsrv_script_status = 200;
const char *testsrv_script_ctype = "application/json";
const char *testsrv_script_body = "{}";
const char *testsrv_script_raw = NULL;
size_t testsrv_script_raw_len = 0;
testsrv_fn testsrv_handler = NULL;
void *testsrv_handler_user = NULL;

#define FN_MAX_CONNS 256

struct testsrv {
    int mode;
    sock_t listener;
    cc_thread thread;
    int stop; /* 原子读写（STOPPED / testsrv_stop） */
    testsrv_stats stats;
    /* SRV_HTTP_FN：每个连接一个线程（可并发），停止时统一 join；last_head 在 fn_mu 下写 */
    cc_mutex fn_mu;
    cc_thread fn_threads[FN_MAX_CONNS];
    int fn_count;
};

/* 最多等 ms 毫秒可读；返回 1 就绪，0 超时或停止。
 * 先看数据再看停止标志：客户端发完关闭帧立刻 stop 时，已到达的数据仍要读到（否则统计有竞态）。 */
static int wait_readable(testsrv *s, sock_t fd, int ms) {
    while (ms > 0) {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(fd, &set);
        struct timeval tv = { 0, STOPPED(s) ? 0 : 100 * 1000 };
        int r = select((int)fd + 1, &set, NULL, NULL, &tv);
        if (r > 0) return 1;
        if (r < 0 || STOPPED(s)) return 0;
        ms -= 100;
    }
    return 0;
}

static int read_exact(testsrv *s, sock_t fd, uint8_t *buf, size_t n) {
    size_t got = 0;
    while (got < n) {
        if (!wait_readable(s, fd, 5000)) return -1;
        int r = (int)recv(fd, (char *)buf + got, (int)(n - got), 0);
        if (r <= 0) return -1;
        got += (size_t)r;
    }
    return 0;
}

static int send_all(sock_t fd, const void *p, size_t n) {
    const char *c = (const char *)p;
    while (n > 0) {
        int r = (int)send(fd, c, (int)n, 0);
        if (r <= 0) return -1;
        c += r;
        n -= (size_t)r;
    }
    return 0;
}

/* 读请求头到空行（最多 8 KiB） */
static int read_head(testsrv *s, sock_t fd, char *buf, size_t cap) {
    size_t n = 0;
    while (n + 1 < cap) {
        if (!wait_readable(s, fd, 5000)) return -1;
        int r = (int)recv(fd, buf + n, 1, 0);
        if (r <= 0) return -1;
        n++;
        if (n >= 4 && memcmp(buf + n - 4, "\r\n\r\n", 4) == 0) {
            buf[n] = 0;
            return (int)n;
        }
    }
    return -1;
}

static void record_path(testsrv *s, const char *head) {
    const char *sp = strchr(head, ' ');
    if (!sp) return;
    const char *sp2 = strchr(sp + 1, ' ');
    if (!sp2) return;
    size_t n = (size_t)(sp2 - sp - 1);
    if (n >= sizeof s->stats.last_path) n = sizeof s->stats.last_path - 1;
    memcpy(s->stats.last_path, sp + 1, n);
    s->stats.last_path[n] = 0;
}

static int send_frame(sock_t fd, int opcode, bool fin, const void *data, size_t n) {
    uint8_t hdr[14];
    size_t hl = cc_ws_write_header(hdr, opcode, fin, n, NULL);
    if (send_all(fd, hdr, hl) != 0) return -1;
    return n ? send_all(fd, data, n) : 0;
}

/* 读一个客户端帧（必须带掩码）；负载解掩码后放进 buf，返回操作码，失败 -1 */
static int read_frame(testsrv *s, sock_t fd, uint8_t *buf, size_t cap, size_t *len) {
    uint8_t h[14];
    if (read_exact(s, fd, h, 2) != 0) return -1;
    size_t need = 2;
    uint8_t l7 = h[1] & 0x7F;
    if (l7 == 126) need += 2;
    else if (l7 == 127) need += 8;
    if (h[1] & 0x80) need += 4;
    if (need > 2 && read_exact(s, fd, h + 2, need - 2) != 0) return -1;
    cc_ws_frame f;
    if (cc_ws_parse_header(h, need, &f) <= 0) return -1;
    if (!f.masked) s->stats.client_masked = 0;
    if (f.len > cap) return -1;
    if (f.len && read_exact(s, fd, buf, (size_t)f.len) != 0) return -1;
    if (f.masked) cc_ws_apply_mask(buf, (size_t)f.len, f.mask, 0);
    *len = (size_t)f.len;
    return f.opcode;
}

static const char *find_header(const char *head, const char *name, char *out, size_t cap) {
    size_t nl = strlen(name);
    for (const char *p = head; (p = strstr(p, "\r\n")) != NULL; p += 2) {
        const char *line = p + 2;
        bool match = true;
        for (size_t i = 0; i < nl; i++) {
            char a = line[i], b = name[i];
            if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
            if (a != b) { match = false; break; }
        }
        if (!match || line[nl] != ':') continue;
        const char *v = line + nl + 1;
        while (*v == ' ') v++;
        const char *e = strstr(v, "\r\n");
        size_t n = e ? (size_t)(e - v) : strlen(v);
        if (n >= cap) n = cap - 1;
        memcpy(out, v, n);
        out[n] = 0;
        return out;
    }
    return NULL;
}

/* 逐字节发送，每字节间隔 1 ms（测试客户端跨多次读取拼接握手与帧） */
static int send_trickle(testsrv *s, sock_t fd, const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n && !STOPPED(s); i++) {
        if (send_all(fd, p + i, 1) != 0) return -1;
        cc_sleep_ms(1);
    }
    return 0;
}

/* 读客户端帧直到关闭帧或断开，记录关闭码；reply 为真时回 1000 关闭帧 */
static void drain_until_close(testsrv *s, sock_t fd, bool reply) {
    static uint8_t buf[1 << 16];
    for (;;) {
        size_t len = 0;
        int op = read_frame(s, fd, buf, sizeof buf, &len);
        if (op < 0) return;
        if (op == CC_WS_CLOSE) {
            __atomic_store_n(&s->stats.close_code, len >= 2 ? (buf[0] << 8 | buf[1]) : 1005, __ATOMIC_RELEASE);
            if (reply) {
                uint8_t code[2] = { 0x03, 0xE8 };
                send_frame(fd, CC_WS_CLOSE, true, code, 2);
            }
            return;
        }
    }
}

/* 回显方法、路径、X-Chatly 头与请求体 */
static void http_echo(testsrv *s, sock_t fd, const char *head) {
    char method[16] = { 0 }, hv[256] = "", cl[32] = "";
    sscanf(head, "%15s", method);
    find_header(head, "X-Chatly", hv, sizeof hv);
    find_header(head, "Content-Length", cl, sizeof cl);
    size_t n = (size_t)atoi(cl);
    static uint8_t body[1 << 16];
    if (n > sizeof body || (n && read_exact(s, fd, body, n) != 0)) return;
    static char out[(1 << 16) + 1024];
    int m = snprintf(out, 1024, "%s %s\n%s\n", method, s->stats.last_path, hv);
    memcpy(out + m, body, n);
    char resp[256];
    int rn = snprintf(resp, sizeof resp, "HTTP/1.1 200 OK\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n", (size_t)m + n);
    send_all(fd, resp, (size_t)rn);
    send_all(fd, out, (size_t)m + n);
}

/* 记下请求头与请求体，再按 testsrv_script_* 回应 */
static void http_script(testsrv *s, sock_t fd, const char *head) {
    snprintf(s->stats.last_head, sizeof s->stats.last_head, "%s", head);
    char cl[32] = "";
    find_header(head, "Content-Length", cl, sizeof cl);
    size_t n = (size_t)atoi(cl);
    static uint8_t body[1 << 20];
    if (n > sizeof body || (n && read_exact(s, fd, body, n) != 0)) return;
    size_t keep = n < sizeof s->stats.last_body ? n : sizeof s->stats.last_body - 1;
    memcpy(s->stats.last_body, body, keep);
    s->stats.last_body[keep] = 0;
    s->stats.last_body_len = n;
    if (testsrv_script_raw) {
        send_all(fd, testsrv_script_raw, testsrv_script_raw_len ? testsrv_script_raw_len : strlen(testsrv_script_raw));
        return;
    }
    const char *b = testsrv_script_body ? testsrv_script_body : "";
    char resp[512];
    int rn = snprintf(resp, sizeof resp, "HTTP/1.1 %d X\r\n%s%s%sContent-Length: %zu\r\nConnection: close\r\n\r\n",
                      testsrv_script_status, testsrv_script_ctype ? "Content-Type: " : "",
                      testsrv_script_ctype ? testsrv_script_ctype : "", testsrv_script_ctype ? "\r\n" : "", strlen(b));
    send_all(fd, resp, (size_t)rn);
    send_all(fd, b, strlen(b));
}

/* 交给 testsrv_handler 回应（在每个连接自己的线程里） */
typedef struct {
    testsrv *s;
    sock_t fd;
    char head[8192];
} fn_job;

static void http_fn(void *p) {
    fn_job *j = (fn_job *)p;
    testsrv *s = j->s;
    sock_t fd = j->fd;
    const char *head = j->head;
    cc_mutex_lock(&s->fn_mu);
    snprintf(s->stats.last_head, sizeof s->stats.last_head, "%s", head);
    cc_mutex_unlock(&s->fn_mu);
    char method[16] = { 0 }, path[512] = { 0 }, cl[32] = "";
    sscanf(head, "%15s %511s", method, path);
    find_header(head, "Content-Length", cl, sizeof cl);
    size_t n = (size_t)atoi(cl);
    char *body = malloc(n + 1);
    testsrv_reply *out = calloc(1, sizeof *out);
    if (body && out && (n == 0 || read_exact(s, fd, (uint8_t *)body, n) == 0)) {
        body[n] = 0;
        out->status = 404;
        if (testsrv_handler) testsrv_handler(testsrv_handler_user, method, path, head, body, out);
        for (int waited = 0; waited < out->delay_ms && !STOPPED(s); waited += 10) cc_sleep_ms(10);
        size_t bl = strlen(out->body);
        char resp[1024];
        int rn = snprintf(resp, sizeof resp, "HTTP/1.1 %d X\r\n%s%sContent-Length: %zu\r\nConnection: close\r\n\r\n",
                          out->status, bl ? "Content-Type: application/json\r\n" : "", out->headers, bl);
        send_all(fd, resp, (size_t)rn);
        send_all(fd, out->body, bl);
    }
    free(body);
    free(out);
    close_sock(fd);
    free(j);
}

static void handle_evil(testsrv *s, sock_t fd) {
    switch (s->mode) {
    case SRV_WS_FLOOD:
    {
        /* 未结束的分片消息之后持续发 ping（约每毫秒一个），顺手读掉客户端回的 pong。
         * 不用零间隔洪泛：NSURLSession 在零间隔 ping 洪泛下会连之前已到达的完整消息都交不上来（2026-12-06 实测），
         * 而客户端协议由系统栈负责，这里只测“持续控制帧流量下 recv 仍按时返回”。 */
        uint8_t ping[3];
        size_t pl = cc_ws_write_header(ping, CC_WS_PING, true, 1, NULL);
        ping[pl++] = 'f';
        send_frame(fd, CC_WS_TEXT, false, "x", 1);
        static uint8_t sink[1 << 16];
        while (!STOPPED(s)) {
            if (send_all(fd, ping, pl) != 0) return;
            for (;;) {
                fd_set set;
                FD_ZERO(&set);
                FD_SET(fd, &set);
                struct timeval tv = { 0, 0 };
                if (select((int)fd + 1, &set, NULL, NULL, &tv) <= 0) break;
                if (recv(fd, (char *)sink, (int)sizeof sink, 0) <= 0) return;
            }
            cc_sleep_ms(1);
        }
        return;
    }
    case SRV_WS_BAD_UTF8:
        send_frame(fd, CC_WS_TEXT, true, "ok\xC0\xAF", 4); /* 过长编码的 '/' */
        break;
    case SRV_WS_MASKED: {
        uint8_t frame[16];
        uint8_t mask[4] = { 1, 2, 3, 4 };
        size_t hl = cc_ws_write_header(frame, CC_WS_TEXT, true, 2, mask);
        memcpy(frame + hl, "hi", 2);
        cc_ws_apply_mask(frame + hl, 2, mask, 0);
        send_all(fd, frame, hl + 2);
        break;
    }
    case SRV_WS_ORPHAN_CONT:
        send_frame(fd, CC_WS_CONT, true, "zz", 2);
        break;
    case SRV_WS_BAD_CLOSE: {
        uint8_t code[2] = { 0x03, 0xED }; /* 1005 */
        send_frame(fd, CC_WS_CLOSE, true, code, 2);
        break;
    }
    case SRV_WS_CONT_FLOOD: {
        static uint8_t burst[2 * 4096];
        size_t bl = 0;
        while (bl + 2 <= sizeof burst) bl += cc_ws_write_header(burst + bl, CC_WS_CONT, false, 0, NULL);
        send_frame(fd, CC_WS_TEXT, false, "x", 1);
        /* 起始帧 + 65536 个续帧 = 65537 个分片，恰好在最后一帧超限。不多发：客户端出错后关闭套接字时
         * 若还有未读数据，Windows 会发 RST，服务端可能读不到已到达的关闭帧（2026-12-06 Windows CI 实测偶发） */
        for (int i = 0; i < 16 && !STOPPED(s); i++)
            if (send_all(fd, burst, bl) != 0) return;
        break;
    }
    case SRV_WS_BAD_REASON: {
        uint8_t p[4] = { 0x03, 0xE8, 0xC0, 0xAF };
        send_frame(fd, CC_WS_CLOSE, true, p, 4);
        break;
    }
    case SRV_WS_CLOSE_1012: {
        uint8_t p[9] = { (uint8_t)(testsrv_close_code >> 8), (uint8_t)testsrv_close_code, 'r', 'e', 's', 't', 'a', 'r', 't' };
        send_frame(fd, CC_WS_CLOSE, true, p, 9);
        break;
    }
    case SRV_WS_DROP:
        drain_until_close(s, fd, false);
        return;
    case SRV_WS_BIG: {
        static uint8_t big[2 << 20];
        memset(big, 'z', sizeof big);
        send_frame(fd, CC_WS_BINARY, true, big, sizeof big);
        break;
    }
    default:
        return;
    }
    drain_until_close(s, fd, false);
}

static void handle_ws(testsrv *s, sock_t fd, const char *head) {
    char key[64];
    if (!find_header(head, "Sec-WebSocket-Key", key, sizeof key)) return;
    if (s->mode == SRV_WS_REJECT) {
        const char *r = "HTTP/1.1 401 Unauthorized\r\nContent-Length: 0\r\n\r\n";
        send_all(fd, r, strlen(r));
        return;
    }
    char accept[29];
    cc_ws_accept_for_key(key, accept);
    if (s->mode == SRV_WS_BAD_ACCEPT) accept[0] = accept[0] == 'A' ? 'B' : 'A';
    char resp[256];
    int n = snprintf(resp, sizeof resp,
                     "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                     "Sec-WebSocket-Accept: %s\r\n\r\n", accept);
    /* 握手响应与第一帧放在同一次发送里：客户端要把空行之后的字节当作帧处理 */
    uint8_t pkt[512];
    memcpy(pkt, resp, (size_t)n);
    size_t hl = cc_ws_write_header(pkt + n, CC_WS_TEXT, true, 5, NULL);
    memcpy(pkt + n + hl, "hello", 5);
    size_t total = (size_t)n + hl + 5;
    if (s->mode == SRV_WS_TRICKLE) {
        /* 再追加一条分两片的多字节文本，分片边界落在“你”的中间 */
        const char *t = "trickle 你好";
        size_t tl = strlen(t), cut = 9;
        total += cc_ws_write_header(pkt + total, CC_WS_TEXT, false, cut, NULL);
        memcpy(pkt + total, t, cut);
        total += cut;
        total += cc_ws_write_header(pkt + total, CC_WS_CONT, true, tl - cut, NULL);
        memcpy(pkt + total, t + cut, tl - cut);
        total += tl - cut;
        if (send_trickle(s, fd, pkt, total) != 0) return;
        s->stats.client_masked = 1;
        drain_until_close(s, fd, true);
        return;
    }
    if (send_all(fd, pkt, total) != 0) return;
    if (s->mode == SRV_WS_BAD_ACCEPT) return;
    if ((s->mode >= SRV_WS_FLOOD && s->mode <= SRV_WS_DROP) || (s->mode >= SRV_WS_CONT_FLOOD && s->mode <= SRV_WS_CLOSE_1012) ||
        s->mode == SRV_WS_BIG) {
        s->stats.client_masked = 1;
        handle_evil(s, fd);
        return;
    }

    s->stats.client_masked = 1;
    static uint8_t buf[1 << 20];
    for (;;) {
        size_t len = 0;
        int op = read_frame(s, fd, buf, sizeof buf, &len);
        if (op < 0) return;
        if (op == CC_WS_PING) {
            send_frame(fd, CC_WS_PONG, true, buf, len);
        } else if (op == CC_WS_PONG) {
            if (len == 8 && memcmp(buf, "srv-ping", 8) == 0) s->stats.pong_ok = 1;
        } else if (op == CC_WS_TEXT) {
            size_t half = len / 2;
            send_frame(fd, CC_WS_TEXT, false, buf, half);
            send_frame(fd, CC_WS_PING, true, "srv-ping", 8); /* 分片中间插入控制帧 */
            send_frame(fd, CC_WS_CONT, true, buf + half, len - half);
        } else if (op == CC_WS_CLOSE) {
            __atomic_store_n(&s->stats.close_code, len >= 2 ? (buf[0] << 8 | buf[1]) : 1005, __ATOMIC_RELEASE);
            uint8_t code[2] = { 0x03, 0xE8 };
            send_frame(fd, CC_WS_CLOSE, true, code, 2);
            return;
        }
    }
}

/* ---------------------------------------------------------------- 代理（SRV_PROXY） */

static sock_t connect_local(int port) {
    sock_t up = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (up == BAD_SOCK) return BAD_SOCK;
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons((uint16_t)port);
    if (connect(up, (struct sockaddr *)&a, sizeof a) != 0) {
        close_sock(up);
        return BAD_SOCK;
    }
    return up;
}

/* 双向转发，直到任一方断开或服务端停止 */
static void relay(testsrv *s, sock_t a, sock_t b) {
    char buf[16384];
    while (!STOPPED(s)) {
        fd_set rs;
        FD_ZERO(&rs);
        FD_SET(a, &rs);
        FD_SET(b, &rs);
        struct timeval tv = { 0, 200000 };
        int r = select((int)(a > b ? a : b) + 1, &rs, NULL, NULL, &tv);
        if (r < 0) return;
        if (r == 0) continue;
        sock_t from[2] = { a, b }, to[2] = { b, a };
        for (int i = 0; i < 2; i++) {
            if (!FD_ISSET(from[i], &rs)) continue;
            int n = (int)recv(from[i], buf, sizeof buf, 0);
            if (n <= 0 || send_all(to[i], buf, (size_t)n) != 0) return;
        }
    }
}

static void proxy_conn(testsrv *s, sock_t fd, const char *head) {
    snprintf(s->stats.last_head, sizeof s->stats.last_head, "%s", head);
    const char *sp = strchr(head, ' ');
    const char *eol = strstr(head, "\r\n");
    if (!sp || !eol) return;
    const char *target = sp + 1;
    const char *sp2 = strchr(target, ' ');
    if (!sp2 || sp2 > eol) return;
    bool connect_method = (size_t)(sp - head) == 7 && memcmp(head, "CONNECT", 7) == 0;
    const char *hp = target, *path = sp2; /* host:port 段与其后的路径 */
    if (!connect_method) {
        const char *scheme = strstr(target, "://");
        if (!scheme || scheme > sp2) return;
        hp = scheme + 3;
        path = hp;
        while (path < sp2 && *path != '/') path++;
    }
    const char *colon = NULL;
    for (const char *q = hp; q < path; q++)
        if (*q == ':') colon = q;
    int port = colon ? atoi(colon + 1) : 80;
    sock_t up = connect_local(port);
    if (up == BAD_SOCK) {
        const char *r = "HTTP/1.1 502 Bad Gateway\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        send_all(fd, r, strlen(r));
        return;
    }
    if (connect_method) {
        const char *r = "HTTP/1.1 200 Connection established\r\n\r\n";
        send_all(fd, r, strlen(r));
    } else {
        /* 请求行改回源站形式（方法 路径 版本），其余原样转发 */
        send_all(up, head, (size_t)(sp + 1 - head));
        if (path == sp2) send_all(up, "/", 1);
        send_all(up, path, strlen(path));
    }
    relay(s, fd, up);
    close_sock(up);
}

/* ---------------------------------------------------------------- 传输（SRV_BLOB / SRV_PUT） */

const uint8_t *testsrv_blob;
size_t testsrv_blob_len;
int testsrv_blob_ignore_range;
size_t testsrv_blob_cut;
int testsrv_blob_cut_times;
int testsrv_blob_stall_ms;
size_t testsrv_blob_max_chunk;
const uint8_t *testsrv_blob_next;
int testsrv_blob_gets;
bool (*testsrv_blob_cut_hold)(void *ctx);
void *testsrv_blob_cut_hold_ctx;
int testsrv_put_status = 200;
int testsrv_put_slow_ms;
int testsrv_put_drop_times;

void testsrv_blob_reset(void) {
    testsrv_blob = NULL;
    testsrv_blob_len = 0;
    testsrv_blob_ignore_range = 0;
    testsrv_blob_cut = 0;
    testsrv_blob_cut_times = 0;
    testsrv_blob_stall_ms = 0;
    testsrv_blob_max_chunk = 0;
    testsrv_blob_next = NULL;
    testsrv_blob_gets = 0;
    testsrv_blob_cut_hold = NULL;
    testsrv_blob_cut_hold_ctx = NULL;
    testsrv_put_status = 200;
    testsrv_put_slow_ms = 0;
    testsrv_put_drop_times = 0;
}

static void blob_get(testsrv *s, sock_t fd, const char *head) {
    snprintf(s->stats.last_head, sizeof s->stats.last_head, "%s", head);
    char rg[64] = "";
    size_t from = 0;
    int nth = __atomic_add_fetch(&testsrv_blob_gets, 1, __ATOMIC_ACQ_REL);
    const char *etag = nth > 1 && testsrv_blob_next ? "\"blob2\"" : "\"blob\"";
    const uint8_t *blob = nth > 1 && testsrv_blob_next ? testsrv_blob_next : testsrv_blob;
    char ir[128];
    bool ranged = find_header(head, "Range", rg, sizeof rg) && strncmp(rg, "bytes=", 6) == 0 && !testsrv_blob_ignore_range;
    if (ranged && find_header(head, "If-Range", ir, sizeof ir) && strcmp(ir, etag) != 0) ranged = false;
    if (ranged) from = (size_t)strtoull(rg + 6, NULL, 10);
    char resp[256];
    int rn;
    if (ranged && from >= testsrv_blob_len) {
        rn = snprintf(resp, sizeof resp, "HTTP/1.1 416 Range Not Satisfiable\r\nContent-Range: bytes */%zu\r\n"
                      "Content-Length: 0\r\nConnection: close\r\n\r\n", testsrv_blob_len);
        send_all(fd, resp, (size_t)rn);
        return;
    }
    size_t n = testsrv_blob_len - from;
    if (ranged && testsrv_blob_max_chunk && n > testsrv_blob_max_chunk) n = testsrv_blob_max_chunk;
    if (ranged)
        rn = snprintf(resp, sizeof resp, "HTTP/1.1 206 Partial Content\r\nContent-Range: bytes %zu-%zu/%zu\r\n"
                      "Content-Length: %zu\r\nETag: %s\r\nConnection: close\r\n\r\n", from, from + n - 1,
                      testsrv_blob_len, n, etag);
    else
        rn = snprintf(resp, sizeof resp, "HTTP/1.1 200 OK\r\nContent-Length: %zu\r\nETag: %s\r\n"
                      "Connection: close\r\n\r\n", n, etag);
    send_all(fd, resp, (size_t)rn);
    size_t limit = n;
    bool cut = false;
    if (testsrv_blob_cut && testsrv_blob_cut_times > 0 && testsrv_blob_cut < n) {
        testsrv_blob_cut_times--;
        limit = testsrv_blob_cut;
        cut = true;
    }
    const uint8_t *p = blob + from;
    size_t half = limit / 2;
    if (send_all(fd, p, half) != 0) return;
    if (testsrv_blob_stall_ms > 0) {
        for (int waited = 0; waited < testsrv_blob_stall_ms && !STOPPED(s); waited += 10) cc_sleep_ms(10);
    }
    if (send_all(fd, p + half, limit - half) != 0 || !cut || !testsrv_blob_cut_hold) return;
    /* 断开前等客户端把已发的字节落下来（最多 3 秒）：连接一断，NSURLSession 可能把还没交给应用的正文整段丢掉、
     * 只报 -1005（高负载下实测收到响应头、0 字节正文），续传用例就成了从头下载 */
    for (int waited = 0; waited < 3000 && !STOPPED(s) && !testsrv_blob_cut_hold(testsrv_blob_cut_hold_ctx); waited += 5)
        cc_sleep_ms(5);
}

static void put_recv(testsrv *s, sock_t fd, const char *head) {
    snprintf(s->stats.last_head, sizeof s->stats.last_head, "%s", head);
    if (__atomic_load_n(&testsrv_put_drop_times, __ATOMIC_ACQUIRE) > 0) {
        __atomic_sub_fetch(&testsrv_put_drop_times, 1, __ATOMIC_ACQ_REL);
        return; /* 不读正文、不回应，直接断开 */
    }
    char cl[32] = "";
    find_header(head, "Content-Length", cl, sizeof cl);
    uint64_t n = strtoull(cl, NULL, 10), got = 0;
    uint32_t crc = 0;
    static uint8_t buf[65536];
    while (got < n) {
        size_t want = n - got > sizeof buf ? sizeof buf : (size_t)(n - got);
        if (!wait_readable(s, fd, 5000)) return;
        int r = (int)recv(fd, (char *)buf, (int)want, 0);
        if (r <= 0) return;
        crc = cc_crc32(crc, buf, (size_t)r);
        got += (uint64_t)r;
        if (testsrv_put_slow_ms > 0) cc_sleep_ms(testsrv_put_slow_ms);
    }
    s->stats.put_len = got;
    s->stats.put_crc = crc;
    char resp[512];
    int rn;
    int status = strstr(s->stats.last_path, "expired") ? 403 : strstr(s->stats.last_path, "bad") ? 400 : testsrv_put_status;
    if (status == 200) {
        rn = snprintf(resp, sizeof resp, "HTTP/1.1 200 OK\r\nETag: \"%08x\"\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
                      (unsigned)crc);
    } else {
        const char *x = "<?xml version=\"1.0\"?><Error><Code>AccessDenied</Code><Message>Request has expired</Message></Error>";
        rn = snprintf(resp, sizeof resp, "HTTP/1.1 %d X\r\nContent-Type: application/xml\r\nContent-Length: %zu\r\n"
                      "Connection: close\r\n\r\n%s", status, strlen(x), x);
    }
    send_all(fd, resp, (size_t)rn);
}

static void serve(void *p) {
    testsrv *s = (testsrv *)p;
    while (!STOPPED(s)) {
        if (!wait_readable(s, s->listener, 200)) continue;
        sock_t fd = accept(s->listener, NULL, NULL);
        if (fd == BAD_SOCK) continue;
        __atomic_add_fetch(&s->stats.requests, 1, __ATOMIC_ACQ_REL);
        if (s->mode == SRV_SILENT) {
            while (!STOPPED(s)) cc_sleep_ms(20);
            close_sock(fd);
            continue;
        }
        char head[8192];
        if (read_head(s, fd, head, sizeof head) > 0) {
            record_path(s, head);
            if (s->mode == SRV_BLOB) {
                blob_get(s, fd, head);
            } else if (s->mode == SRV_PUT) {
                put_recv(s, fd, head);
            } else if (s->mode == SRV_PROXY) {
                proxy_conn(s, fd, head);
            } else if (s->mode == SRV_HTTP_OK) {
                const char *r = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok";
                send_all(fd, r, strlen(r));
            } else if (s->mode == SRV_HTTP_ECHO) {
                http_echo(s, fd, head);
            } else if (s->mode == SRV_HTTP_SCRIPT) {
                http_script(s, fd, head);
            } else if (s->mode == SRV_HTTP_FN) {
                fn_job *j = calloc(1, sizeof *j);
                if (j && s->fn_count < FN_MAX_CONNS) {
                    j->s = s;
                    j->fd = fd;
                    memcpy(j->head, head, sizeof j->head);
                    if (cc_thread_start(&s->fn_threads[s->fn_count], http_fn, j) == 0) {
                        s->fn_count++;
                        continue; /* 连接由线程关闭 */
                    }
                    fprintf(stderr, "testsrv: 处理线程启动失败，回 503\n");
                } else {
                    fprintf(stderr, "testsrv: 累计连接数超过 %d 或内存不足，回 503\n", FN_MAX_CONNS);
                }
                free(j);
                {
                    const char *r = "HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
                    send_all(fd, r, strlen(r));
                }
            } else if (s->mode == SRV_HTTP_REDIRECT) {
                const char *r = "HTTP/1.1 302 Found\r\nLocation: /elsewhere\r\nContent-Length: 5\r\nConnection: close\r\n\r\nmoved";
                send_all(fd, r, strlen(r));
            } else if (s->mode == SRV_HTTP_BIG) {
                static char big[(2 << 20) + 128];
                int hn = snprintf(big, 128, "HTTP/1.1 200 OK\r\nContent-Length: %d\r\nConnection: close\r\n\r\n", 2 << 20);
                memset(big + hn, 'b', (size_t)(2 << 20));
                send_all(fd, big, (size_t)hn + (2u << 20));
            } else if (s->mode == SRV_HTTP_BAD_UTF8) {
                const char *r = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 7\r\nConnection: close\r\n\r\nok\xFF\xFE" "end";
                send_all(fd, r, strlen(r));
            } else {
                handle_ws(s, fd, head);
            }
        }
        close_sock(fd);
    }
}

testsrv *testsrv_start(int mode, int *port) { return testsrv_start_at(mode, 0, port); }

testsrv *testsrv_start_at(int mode, int want_port, int *port) {
#ifdef _WIN32
    static int wsa_ready;
    if (!wsa_ready) {
        WSADATA w;
        WSAStartup(MAKEWORD(2, 2), &w);
        wsa_ready = 1;
    }
#endif
#ifndef _WIN32
    signal(SIGPIPE, SIG_IGN); /* 客户端先断开时 send 不能杀掉测试进程 */
#endif
    testsrv *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->mode = mode;
    cc_mutex_init(&s->fn_mu);
    s->listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s->listener == BAD_SOCK) {
        free(s);
        return NULL;
    }
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons((uint16_t)want_port);
    socklen_t al = sizeof a;
    if (bind(s->listener, (struct sockaddr *)&a, sizeof a) != 0 || listen(s->listener, 16) != 0 ||
        getsockname(s->listener, (struct sockaddr *)&a, &al) != 0) {
        close_sock(s->listener);
        free(s);
        return NULL;
    }
    *port = ntohs(a.sin_port);
    if (cc_thread_start(&s->thread, serve, s) != 0) {
        close_sock(s->listener);
        free(s);
        return NULL;
    }
    return s;
}

int testsrv_requests(testsrv *s) { return s ? __atomic_load_n(&s->stats.requests, __ATOMIC_ACQUIRE) : 0; }

void testsrv_wait_close(testsrv *s, int ms) {
    if (!s) return;
    uint64_t end = cc_now_ms() + (uint64_t)ms;
    while (__atomic_load_n(&s->stats.close_code, __ATOMIC_ACQUIRE) == 0 && cc_now_ms() < end) cc_sleep_ms(5);
}

void testsrv_stop(testsrv *s, testsrv_stats *stats) {
    if (!s) return;
    __atomic_store_n(&s->stop, 1, __ATOMIC_RELEASE);
    cc_thread_join(&s->thread);
    for (int i = 0; i < s->fn_count; i++) cc_thread_join(&s->fn_threads[i]);
    close_sock(s->listener);
    if (stats) *stats = s->stats;
    cc_mutex_destroy(&s->fn_mu);
    free(s);
}
