/* WebSocket 接收队列（见 netq.h）。 */
#include "netq.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chatly_core.h"
#include "utf8.h"

struct netq_node {
    netq_node *next;
    int type;
    size_t len;
    uint8_t data[]; /* len + 1 字节，末尾补 0 */
};

void netq_init(netq *q) {
    memset(q, 0, sizeof *q);
    cc_mutex_init(&q->mu);
    cc_cond_init(&q->cv);
}

static void free_list(netq_node *n) {
    while (n) {
        netq_node *next = n->next;
        free(n);
        n = next;
    }
}

void netq_destroy(netq *q) {
    free_list(q->head);
    free(q->cur);
    free(q->peer_reason);
    cc_cond_destroy(&q->cv);
    cc_mutex_destroy(&q->mu);
}

int netq_push(netq *q, int type, const void *data, size_t len) {
    if (type == CC_NET_WS_TEXT && !cc_utf8_valid((const uint8_t *)data, len)) return CC_ERR_PROTOCOL;
    netq_node *n = malloc(sizeof *n + len + 1);
    if (!n) return CC_ERR_NOMEM;
    n->next = NULL;
    n->type = type;
    n->len = len;
    if (len) memcpy(n->data, data, len);
    n->data[len] = 0;
    cc_mutex_lock(&q->mu);
    if (q->ended) {
        cc_mutex_unlock(&q->mu);
        free(n);
        return CC_ERR_CLOSED;
    }
    if (q->tail) q->tail->next = n;
    else q->head = n;
    q->tail = n;
    cc_cond_broadcast(&q->cv);
    cc_mutex_unlock(&q->mu);
    return 0;
}

void netq_peer_close(netq *q, uint16_t code, const void *reason, size_t len) {
    uint8_t *r = malloc(len + 1);
    if (r) {
        if (len) memcpy(r, reason, len);
        r[len] = 0;
    }
    cc_mutex_lock(&q->mu);
    if (!q->ended) {
        q->peer_closed = true;
        q->peer_code = code ? code : 1005;
        q->peer_reason = r;
        q->peer_reason_len = r ? len : 0;
        r = NULL;
        q->ended = true;
    }
    cc_cond_broadcast(&q->cv);
    cc_mutex_unlock(&q->mu);
    free(r);
}

void netq_fail(netq *q, int err) {
    cc_mutex_lock(&q->mu);
    if (!q->ended) {
        q->err = err ? err : CC_ERR_CLOSED;
        q->ended = true;
    }
    cc_cond_broadcast(&q->cv);
    cc_mutex_unlock(&q->mu);
}

bool netq_ended(netq *q) {
    cc_mutex_lock(&q->mu);
    bool e = q->ended;
    cc_mutex_unlock(&q->mu);
    return e;
}

int netq_error(netq *q) {
    cc_mutex_lock(&q->mu);
    int e = q->err;
    cc_mutex_unlock(&q->mu);
    return e;
}

/* 已加锁：有可返回的结果时写 *rc 并返回 true */
static bool take(netq *q, cc_net_ws_msg *msg, int *rc) {
    if (q->head) {
        netq_node *n = q->head;
        q->head = n->next;
        if (!q->head) q->tail = NULL;
        free(q->cur);
        q->cur = n;
        msg->type = n->type;
        msg->data = n->data;
        msg->len = n->len;
        msg->close_code = 0;
        *rc = 0;
        return true;
    }
    if (q->peer_closed) {
        if (q->close_reported) {
            *rc = CC_ERR_CLOSED;
        } else {
            q->close_reported = true;
            msg->type = CC_NET_WS_CLOSE;
            msg->data = q->peer_reason ? q->peer_reason : (const uint8_t *)"";
            msg->len = q->peer_reason_len;
            msg->close_code = q->peer_code;
            *rc = 0;
        }
        return true;
    }
    if (q->ended) {
        if (q->err_reported || !q->err) {
            *rc = CC_ERR_CLOSED;
        } else {
            q->err_reported = true;
            *rc = q->err;
        }
        return true;
    }
    return false;
}

int netq_recv(netq *q, int timeout_ms, cc_net_ws_msg *msg) {
    memset(msg, 0, sizeof *msg);
    uint64_t deadline = timeout_ms > 0 ? cc_now_ms() + (uint64_t)timeout_ms : 0;
    int rc = CC_ERR_TIMEOUT;
    cc_mutex_lock(&q->mu);
    for (;;) {
        if (take(q, msg, &rc)) break;
        if (timeout_ms == 0) {
            rc = CC_ERR_TIMEOUT;
            break;
        }
        if (timeout_ms < 0) {
            cc_cond_wait(&q->cv, &q->mu);
            continue;
        }
        uint64_t now = cc_now_ms();
        if (now >= deadline) {
            rc = CC_ERR_TIMEOUT;
            break;
        }
        cc_cond_timedwait(&q->cv, &q->mu, (uint32_t)(deadline - now));
    }
    cc_mutex_unlock(&q->mu);
    return rc;
}

int netq_wait_closed(netq *q, int wait_ms, uint16_t *code) {
    uint64_t deadline = cc_now_ms() + (uint64_t)(wait_ms > 0 ? wait_ms : 0);
    int rc;
    cc_mutex_lock(&q->mu);
    for (;;) {
        if (q->peer_closed) {
            if (code) *code = q->peer_code;
            rc = 0;
            break;
        }
        if (q->ended) {
            rc = CC_ERR_CLOSED;
            break;
        }
        uint64_t now = cc_now_ms();
        if (now >= deadline) {
            rc = CC_ERR_TIMEOUT;
            break;
        }
        cc_cond_timedwait(&q->cv, &q->mu, (uint32_t)(deadline - now));
    }
    cc_mutex_unlock(&q->mu);
    return rc;
}

bool netq_close_code_ok(uint16_t c) {
    return (c >= 1000 && c <= 1003) || (c >= 1007 && c <= 1014) || (c >= 3000 && c <= 4999);
}

static bool is_tchar(unsigned char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c && strchr("!#$%&'*+-.^_`|~", c));
}

bool cc_net_header_ok(const char *h) {
    if (!h) return false;
    const char *p = h;
    while (is_tchar((unsigned char)*p)) p++;
    if (p == h || *p != ':') return false;
    for (p++; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (!(c == '\t' || (c >= 0x20 && c <= 0x7E))) return false;
    }
    return true;
}

/* ---------------------------------------------------------------- 响应头与写文件（022 T072） */

static char lower_ascii(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

bool cc_net_head_get(const char *head, const char *name, char *out, size_t cap) {
    if (!head || !name || !*name || !out || !cap) return false;
    size_t nl = strlen(name);
    for (const char *l = head; *l;) {
        const char *eol = strchr(l, '\n');
        size_t ll = eol ? (size_t)(eol - l) : strlen(l);
        if (ll > nl && l[nl] == ':') {
            size_t i = 0;
            while (i < nl && lower_ascii(l[i]) == lower_ascii(name[i])) i++;
            if (i == nl) {
                const char *v = l + nl + 1, *e = l + ll;
                while (v < e && (*v == ' ' || *v == '\t')) v++;
                while (e > v && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) e--;
                size_t vl = (size_t)(e - v);
                if (vl >= cap) return false;
                memcpy(out, v, vl);
                out[vl] = 0;
                return true;
            }
        }
        if (!eol) break;
        l = eol + 1;
    }
    return false;
}

bool cc_net_resp_header(const cc_net_resp *resp, const char *name, char *out, size_t cap) {
    return resp && cc_net_head_get(resp->head, name, out, cap);
}

/* 十进制无符号整数，至少一位、不溢出；*p 前进到数字之后 */
static bool parse_u64(const char **p, uint64_t *v) {
    const char *s = *p;
    uint64_t x = 0;
    if (*s < '0' || *s > '9') return false;
    for (; *s >= '0' && *s <= '9'; s++) {
        unsigned d = (unsigned)(*s - '0');
        if (x > (UINT64_MAX - d) / 10) return false;
        x = x * 10 + d;
    }
    *p = s;
    *v = x;
    return true;
}

bool cc_net_parse_content_range(const char *v, uint64_t *start, uint64_t *end, uint64_t *total) {
    if (!v) return false;
    while (*v == ' ') v++;
    if (strncmp(v, "bytes", 5) != 0) return false;
    v += 5;
    if (*v != ' ' && *v != '=') return false; /* 个别实现写成 bytes=… */
    while (*v == ' ' || *v == '=') v++;
    uint64_t s0, e0, t0 = 0;
    if (!parse_u64(&v, &s0) || *v++ != '-' || !parse_u64(&v, &e0) || *v++ != '/') return false;
    if (*v == '*') {
        v++;
    } else if (!parse_u64(&v, &t0)) {
        return false;
    }
    while (*v == ' ') v++;
    if (*v || e0 < s0 || (t0 && e0 >= t0)) return false;
    *start = s0;
    *end = e0;
    *total = t0;
    return true;
}

static void sink_err(char *err, size_t cap, const char *msg) {
    if (err && cap) snprintf(err, cap, "%s", msg);
}

int cc_net_sink_begin(cc_net_sink *s, const cc_net_req *req, long status, const char *content_range,
                      const char *content_length, char *err, size_t errcap) {
    memset(s, 0, sizeof *s);
    s->limit = req->max_body;
    uint64_t from = 0;
    if (status == 206) {
        uint64_t a, b, t;
        if (!cc_net_parse_content_range(content_range, &a, &b, &t) || a != req->out_resume_from) {
            sink_err(err, errcap, "续传响应的 Content-Range 与请求不符");
            return CC_ERR_PROTOCOL;
        }
        from = a;
        s->total = t;
    } else if (content_length) {
        const char *p = content_length;
        uint64_t len;
        if (parse_u64(&p, &len) && *p == 0) s->total = len;
    }
    if (s->limit && s->total > s->limit) {
        sink_err(err, errcap, "文件超过上限");
        return CC_ERR_TOO_BIG;
    }
    int rc = cc_file_open(req->out_path, &s->f);
    if (rc != 0) {
        sink_err(err, errcap, "无法打开目标文件");
        return rc;
    }
    uint64_t size = 0;
    rc = cc_file_size(s->f, &size);
    if (rc == 0 && from > size) rc = CC_ERR_PROTOCOL; /* 续传起点越过了本地已有长度：本地文件被改过 */
    if (rc == 0) rc = cc_file_truncate(s->f, from);   /* 续写处之后的旧内容（上次写到一半的）丢弃 */
    if (rc != 0) {
        sink_err(err, errcap, rc == CC_ERR_PROTOCOL ? "本地文件比续传起点短" : "无法截断目标文件");
        cc_net_sink_close(s);
        return rc;
    }
    s->off = from;
    return 0;
}

int cc_net_sink_write(cc_net_sink *s, const void *data, size_t n, char *err, size_t errcap) {
    if (!s->f) return CC_ERR_INVALID;
    if (s->limit && (s->off > s->limit || n > s->limit - s->off)) {
        sink_err(err, errcap, "文件超过上限");
        return CC_ERR_TOO_BIG;
    }
    int rc = cc_file_write_at(s->f, s->off, data, n);
    if (rc != 0) {
        sink_err(err, errcap, "写入目标文件失败");
        return rc;
    }
    s->off += n;
    return 0;
}

void cc_net_sink_close(cc_net_sink *s) {
    if (s->f) cc_file_close(s->f);
    s->f = NULL;
}
