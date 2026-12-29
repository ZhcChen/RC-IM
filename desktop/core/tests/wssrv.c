/* 可编排的环回 WebSocket 假服务端，见 wssrv.h。 */
#include "wssrv.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/thread.h"
#include "wsframe.h"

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

#define MAX_CONNS 128

struct wsconn {
    wssrv *s;
    sock_t fd;
    int idx;
    int peer_close;
    char head[8192];
};

struct wssrv {
    wssrv_fn fn;
    void *user;
    sock_t listener;
    cc_thread thread;
    int stop;
    int conns;
    cc_thread threads[MAX_CONNS];
    wsconn *cs[MAX_CONNS];
};

static bool stopped(wssrv *s) { return __atomic_load_n(&s->stop, __ATOMIC_ACQUIRE) != 0; }

/* 最多等 ms 可读：1 可读，0 超时，-1 停止 */
static int readable(wssrv *s, sock_t fd, int ms) {
    for (;;) {
        if (stopped(s)) return -1;
        int slice = ms > 50 ? 50 : ms;
        fd_set set;
        FD_ZERO(&set);
        FD_SET(fd, &set);
        struct timeval tv = { 0, slice * 1000 };
        int r = select((int)fd + 1, &set, NULL, NULL, &tv);
        if (r > 0) return 1;
        if (r < 0) return -1;
        ms -= slice;
        if (ms <= 0) return 0;
    }
}

static int read_exact(wssrv *s, sock_t fd, uint8_t *buf, size_t n) {
    size_t got = 0;
    while (got < n) {
        if (readable(s, fd, 5000) != 1) return -1;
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

int wsc_send_raw(wsconn *c, const void *data, size_t n) { return send_all(c->fd, data, n); }

int wsc_send_frame(wsconn *c, int opcode, bool fin, const void *data, size_t n, const unsigned char *mask) {
    uint8_t hdr[14];
    size_t hl = cc_ws_write_header(hdr, opcode, fin, n, mask);
    if (send_all(c->fd, hdr, hl) != 0) return -1;
    if (!n) return 0;
    if (!mask) return send_all(c->fd, data, n);
    uint8_t *tmp = malloc(n);
    if (!tmp) return -1;
    memcpy(tmp, data, n);
    cc_ws_apply_mask(tmp, n, mask, 0);
    int rc = send_all(c->fd, tmp, n);
    free(tmp);
    return rc;
}

int wsc_send_text(wsconn *c, const char *s) { return wsc_send_frame(c, CC_WS_TEXT, true, s, strlen(s), NULL); }

int wsc_close(wsconn *c, int code, const char *reason) {
    uint8_t p[128];
    size_t n = 0;
    p[n++] = (uint8_t)(code >> 8);
    p[n++] = (uint8_t)code;
    size_t rl = reason ? strlen(reason) : 0;
    if (rl > sizeof p - 2) rl = sizeof p - 2;
    memcpy(p + n, reason, rl);
    return wsc_send_frame(c, CC_WS_CLOSE, true, p, n + rl, NULL);
}

static const char *hdr(const char *head, const char *name, char *out, size_t cap) {
    size_t nl = strlen(name);
    for (const char *p = head; (p = strstr(p, "\r\n")) != NULL; p += 2) {
        const char *line = p + 2;
        bool match = true;
        for (size_t i = 0; i < nl && match; i++) {
            char a = line[i], b = name[i];
            if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
            match = a == b;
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

int wsc_reject(wsconn *c, int status) {
    char r[160];
    int n = snprintf(r, sizeof r, "HTTP/1.1 %d X\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", status);
    return send_all(c->fd, r, (size_t)n);
}

int wsc_accept(wsconn *c) {
    char key[64];
    if (!hdr(c->head, "Sec-WebSocket-Key", key, sizeof key)) return -1;
    char accept[29];
    cc_ws_accept_for_key(key, accept);
    char resp[256];
    int n = snprintf(resp, sizeof resp,
                     "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                     "Sec-WebSocket-Accept: %s\r\n\r\n", accept);
    return send_all(c->fd, resp, (size_t)n);
}

int wsc_peer_close(wsconn *c) { return c->peer_close; }
bool wsc_stopped(wsconn *c) { return stopped(c->s); }

int wsc_recv(wsconn *c, char *buf, size_t cap, int timeout_ms) {
    for (;;) {
        int r = readable(c->s, c->fd, timeout_ms);
        if (r <= 0) return r;
        uint8_t h[14];
        if (read_exact(c->s, c->fd, h, 2) != 0) return -1;
        size_t need = 2;
        uint8_t l7 = h[1] & 0x7F;
        if (l7 == 126) need += 2;
        else if (l7 == 127) need += 8;
        if (h[1] & 0x80) need += 4;
        if (need > 2 && read_exact(c->s, c->fd, h + 2, need - 2) != 0) return -1;
        cc_ws_frame f;
        if (cc_ws_parse_header(h, need, &f) <= 0 || f.len >= cap) return -1;
        if (f.len && read_exact(c->s, c->fd, (uint8_t *)buf, (size_t)f.len) != 0) return -1;
        if (f.masked) cc_ws_apply_mask((uint8_t *)buf, (size_t)f.len, f.mask, 0);
        buf[f.len] = 0;
        if (f.opcode == CC_WS_PING) {
            wsc_send_frame(c, CC_WS_PONG, true, buf, (size_t)f.len, NULL);
            continue;
        }
        if (f.opcode == CC_WS_PONG) continue;
        if (f.opcode == CC_WS_CLOSE) {
            c->peer_close = f.len >= 2 ? ((uint8_t)buf[0] << 8 | (uint8_t)buf[1]) : 1005;
            uint8_t code[2] = { 0x03, 0xE8 };
            wsc_send_frame(c, CC_WS_CLOSE, true, code, 2, NULL);
            return -1;
        }
        if (f.opcode == CC_WS_TEXT && f.fin) return 1;
        /* 客户端不分片；其余帧忽略 */
    }
}

int wsc_wait_text(wsconn *c, const char *needle, char *buf, size_t cap, int ms) {
    uint64_t end = cc_now_ms() + (uint64_t)ms;
    for (;;) {
        uint64_t now = cc_now_ms();
        if (now >= end) return 0;
        int r = wsc_recv(c, buf, cap, (int)(end - now));
        if (r <= 0) return r;
        if (strstr(buf, needle)) return 1;
    }
}

static int read_head(wssrv *s, sock_t fd, char *buf, size_t cap) {
    size_t n = 0;
    while (n + 1 < cap) {
        if (readable(s, fd, 5000) != 1) return -1;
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

static void conn_main(void *p) {
    wsconn *c = (wsconn *)p;
    if (read_head(c->s, c->fd, c->head, sizeof c->head) > 0) c->s->fn(c->s->user, c->idx, c->head, c);
    close_sock(c->fd);
}

static void serve(void *p) {
    wssrv *s = (wssrv *)p;
    while (!stopped(s)) {
        if (readable(s, s->listener, 200) != 1) continue;
        sock_t fd = accept(s->listener, NULL, NULL);
        if (fd == BAD_SOCK) continue;
        int i = __atomic_load_n(&s->conns, __ATOMIC_ACQUIRE);
        wsconn *c = i < MAX_CONNS ? calloc(1, sizeof *c) : NULL;
        if (!c) {
            fprintf(stderr, "wssrv: 连接数超过 %d\n", MAX_CONNS);
            close_sock(fd);
            continue;
        }
        c->s = s;
        c->fd = fd;
        c->idx = i;
        s->cs[i] = c;
        /* 先计数再起线程：连接线程可能很快处理完，客户端据此停止后用例立即读 wssrv_conns（TSan 下实测读到少 1） */
        __atomic_store_n(&s->conns, i + 1, __ATOMIC_RELEASE);
        if (cc_thread_start(&s->threads[i], conn_main, c) != 0) {
            __atomic_store_n(&s->conns, i, __ATOMIC_RELEASE);
            close_sock(fd);
            free(c);
            s->cs[i] = NULL;
            continue;
        }
    }
}

wssrv *wssrv_start(wssrv_fn fn, void *user, int *port) {
#ifdef _WIN32
    static int wsa_ready;
    if (!wsa_ready) {
        WSADATA w;
        WSAStartup(MAKEWORD(2, 2), &w);
        wsa_ready = 1;
    }
#else
    signal(SIGPIPE, SIG_IGN);
#endif
    wssrv *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->fn = fn;
    s->user = user;
    s->listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s->listener == BAD_SOCK) {
        free(s);
        return NULL;
    }
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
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

int wssrv_conns(wssrv *s) { return s ? __atomic_load_n(&s->conns, __ATOMIC_ACQUIRE) : 0; }

void wssrv_stop(wssrv *s) {
    if (!s) return;
    __atomic_store_n(&s->stop, 1, __ATOMIC_RELEASE);
    cc_thread_join(&s->thread);
    int n = s->conns;
    for (int i = 0; i < n; i++) {
        cc_thread_join(&s->threads[i]);
        free(s->cs[i]);
    }
    close_sock(s->listener);
    free(s);
}
