/* 双账号互发验收探针（022 T029 / SC-002 的无窗口部分，命令行）：两个独立 cc_core（A、B）在同一个私聊里按编号互发 N 条，
 * 中途做两次故障注入，最后与服务端历史对账，输出一份 JSON 汇总。
 *   1. 断网：A 的 WebSocket 经本地 TCP 中继，关监听并断开现有连接（HTTP 请求不经中继，照常发）；期间两边继续互发，
 *      恢复后 A 经退避重连、时间线自动补拉；
 *   2. 睡眠唤醒：中继静默丢数据（连接还在、心跳收不到），一段时间后断开并调用 cc_ws_reconnect_now(CC_WS_NOW_RESUMED)；
 *   3. 对账：以 B 的旁路设备拉 GET /rooms/{id}/messages/sync 的全部历史作为服务端真值（按 room_seq 升序）；A、B 两边的核心
 *      时间线分别与它比：缺失、重复、顺序（时间线顺序的 room_seq 必须严格递增且与服务端同一条消息的序号一致）。
 * 用法：core_live_probe <API 基址> <数据目录> [选项]
 *   例：core_live_probe http://127.0.0.1:8010 /绝对路径/.claude/scratch/live-probe --count 100
 *   <数据目录> 须是 .claude/scratch/ 下的绝对路径（开头会清空）。
 * 选项：
 *   --count N            每个方向发 N 条（默认 100，1–1000）；断网与唤醒各占 10 条的窗口，N < 30 时不做故障注入
 *   --no-fault           不做故障注入
 *   --creds-file <路径>  用已有账号：JSON {"a":{"username":"…","password":"…"},"b":{…}}，文件权限必须是 0600
 *   --creds-stdin        同上，但从标准输入读（不落盘；密码不经命令行参数与环境变量）
 *   --allow-remote       允许 API 基址不是 http://127.0.0.1:<端口>（只留给以后用已有账号做真实环境验收；路径 0 不用）
 *   不带 --creds-*：注册两个一次性账号（livea / liveb + 随机数字），密码随机生成、不打印，互加好友。
 * 带 --creds-*：A、B 须已是好友（探针不加好友、不改昵称与头像）；只对 A↔B 私聊发 [SC2-…] 编号消息。结束时两个核心都退出登录
 * （撤销本次创建的登录设备），旁路设备也退出。全部通过时退出码 0。最后一行以 LIVE_SUMMARY_JSON 开头，其后是汇总 JSON。 */
#include <limits.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "../include/chatly_core.h"
#include "../include/chatly_model.h"
#include "../src/api.h"
#include "../src/auth.h"
#include "../src/crypto.h"
#include "../src/fileio.h"
#include "../src/json.h"
#include "../src/net.h"
#include "../src/thread.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
#define BAD_SOCK INVALID_SOCKET
#define close_sock closesocket
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int sock_t;
#define BAD_SOCK (-1)
#define close_sock close
#endif

static int g_fail;
static volatile sig_atomic_t g_intr; /* SIGINT：停止发送，跳到收尾退出登录 */
static void on_sigint(int sig) {
    (void)sig;
    g_intr = 1;
}

/* 不会被优化掉的清零（凭据用） */
static void secure_zero(void *p, size_t n) {
    volatile unsigned char *v = (volatile unsigned char *)p;
    while (n--) *v++ = 0;
}
#define EXPECT(cond, what)                                  \
    do {                                                    \
        bool ok_ = (cond);                                  \
        printf("%s %s\n", ok_ ? "[ok]  " : "[FAIL]", what); \
        fflush(stdout);                                     \
        if (!ok_) g_fail++;                                 \
    } while (0)

static int ld(int *p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
static void st(int *p, int v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }

/* ---- TCP 中继：127.0.0.1:随机端口 → API（只给 A 的 WebSocket 用） ---- */

#define RELAY_MAX 64
typedef struct {
    int up_port;
    int port;
    int stop;
    int listen_on; /* 1 监听，0 关掉监听（断网） */
    int hole;      /* 1：连接保持但数据丢弃（静默断网） */
    int kill_gen;  /* 加一：断开现有连接 */
    cc_thread acc;
    cc_thread th[RELAY_MAX];
    int slot[RELAY_MAX]; /* 0 空闲，1 运行中，2 已结束待回收 */
} relay;

typedef struct {
    relay *r;
    sock_t a, b;
    int gen;
    int idx;
} pipe_t;

static sock_t listen_loopback(int *port) {
    sock_t s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == BAD_SOCK) return BAD_SOCK;
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof one);
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = htons((unsigned short)*port);
    if (bind(s, (struct sockaddr *)&sa, sizeof sa) != 0 || listen(s, 16) != 0) {
        close_sock(s);
        return BAD_SOCK;
    }
    socklen_t sl = sizeof sa;
    getsockname(s, (struct sockaddr *)&sa, &sl);
    *port = ntohs(sa.sin_port);
    return s;
}

static sock_t dial(int port) {
    sock_t s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == BAD_SOCK) return BAD_SOCK;
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = htons((unsigned short)port);
    if (connect(s, (struct sockaddr *)&sa, sizeof sa) != 0) {
        close_sock(s);
        return BAD_SOCK;
    }
    return s;
}

static void pump(void *p) {
    pipe_t *pp = (pipe_t *)p;
    relay *r = pp->r;
    char buf[16384];
    for (;;) {
        if (ld(&r->stop) || ld(&r->kill_gen) != pp->gen) break;
        fd_set set;
        FD_ZERO(&set);
        FD_SET(pp->a, &set);
        FD_SET(pp->b, &set);
        struct timeval tv = { 0, 50000 };
        int mx = (int)(pp->a > pp->b ? pp->a : pp->b);
        int n = select(mx + 1, &set, NULL, NULL, &tv);
        if (n < 0) break;
        if (n == 0) continue;
        bool done = false;
        for (int dir = 0; dir < 2 && !done; dir++) {
            sock_t from = dir == 0 ? pp->a : pp->b, to = dir == 0 ? pp->b : pp->a;
            if (!FD_ISSET(from, &set)) continue;
            int k = (int)recv(from, buf, sizeof buf, 0);
            if (k <= 0) {
                done = true;
                break;
            }
            if (ld(&r->hole)) continue; /* 静默断网：读走丢掉 */
            int off = 0;
            while (off < k) {
                int w = (int)send(to, buf + off, k - off, 0);
                if (w <= 0) {
                    done = true;
                    break;
                }
                off += w;
            }
        }
        if (done) break;
    }
    close_sock(pp->a);
    close_sock(pp->b);
    st(&r->slot[pp->idx], 2);
    free(pp);
}

static void acceptor(void *p) {
    relay *r = (relay *)p;
    sock_t lst = BAD_SOCK;
    while (!ld(&r->stop)) {
        if (ld(&r->listen_on) && lst == BAD_SOCK) {
            int port = r->port;
            lst = listen_loopback(&port);
#ifndef _WIN32
            if (lst != BAD_SOCK && lst >= FD_SETSIZE) {
                close_sock(lst);
                lst = BAD_SOCK;
            }
#endif
            if (lst == BAD_SOCK) {
                cc_sleep_ms(50);
                continue;
            }
        } else if (!ld(&r->listen_on) && lst != BAD_SOCK) {
            close_sock(lst);
            lst = BAD_SOCK;
        }
        if (lst == BAD_SOCK) {
            cc_sleep_ms(50);
            continue;
        }
        fd_set set;
        FD_ZERO(&set);
        FD_SET(lst, &set);
        struct timeval tv = { 0, 50000 };
        if (select((int)lst + 1, &set, NULL, NULL, &tv) <= 0) continue;
        sock_t a = accept(lst, NULL, NULL);
        if (a == BAD_SOCK) continue;
        int idx = -1;
        for (int k = 0; k < RELAY_MAX; k++) { /* 回收已结束的线程槽 */
            if (ld(&r->slot[k]) == 2) {
                cc_thread_join(&r->th[k]);
                st(&r->slot[k], 0);
            }
            if (idx < 0 && ld(&r->slot[k]) == 0) idx = k;
        }
        sock_t b = dial(r->up_port);
        pipe_t *pp = (pipe_t *)malloc(sizeof *pp);
#ifndef _WIN32
        bool fd_ok = a < FD_SETSIZE && (b == BAD_SOCK || b < FD_SETSIZE); /* select 的 fd_set 上限 */
#else
        bool fd_ok = true;
#endif
        if (b == BAD_SOCK || !pp || idx < 0 || !fd_ok) {
            close_sock(a);
            if (b != BAD_SOCK) close_sock(b);
            free(pp);
            continue;
        }
        pp->r = r;
        pp->a = a;
        pp->b = b;
        pp->gen = ld(&r->kill_gen);
        pp->idx = idx;
        st(&r->slot[idx], 1);
        if (cc_thread_start(&r->th[idx], pump, pp) != 0) {
            st(&r->slot[idx], 0);
            close_sock(a);
            close_sock(b);
            free(pp);
        }
    }
    if (lst != BAD_SOCK) close_sock(lst);
}

static bool relay_start(relay *r, int up_port) {
    memset(r, 0, sizeof *r);
    r->up_port = up_port;
    sock_t probe = listen_loopback(&r->port); /* 先拿一个空闲端口，再交给接收线程 */
    if (probe == BAD_SOCK) return false;
    close_sock(probe);
    r->listen_on = 1;
    return cc_thread_start(&r->acc, acceptor, r) == 0;
}

static void relay_stop(relay *r) {
    st(&r->stop, 1);
    cc_thread_join(&r->acc);
    for (int i = 0; i < RELAY_MAX; i++)
        if (ld(&r->slot[i]) != 0) cc_thread_join(&r->th[i]);
}

/* ---- 事件收集 ---- */

typedef struct {
    uint32_t kind;
    cc_req req;
    int32_t code;
    char payload[320];
} evr;

#define EV_MAX 32768
typedef struct {
    cc_core *c;
    evr *ev;
    int n;
    int ws_resync; /* CC_EV_WS_RESYNC code 1（重连）次数 */
    int ws_ready;  /* 就绪后的 WS_RESYNC 总数（含首次） */
} side;

static side A, B;

static void ev_pump(side *s) {
    if (!s->c) return;
    const cc_event *v;
    size_t n = cc_events_poll(s->c, &v);
    for (size_t i = 0; i < n; i++) {
        if (v[i].kind == CC_EV_WS_RESYNC && v[i].req == CC_WS_SESSION) {
            s->ws_ready++;
            if (v[i].code == 1) s->ws_resync++;
        }
        if (v[i].kind != CC_EV_DONE && v[i].kind != CC_EV_FAILED) continue; /* 只留命令终态，推送事件不存 */
        if (s->n >= EV_MAX) continue;
        evr *e = &s->ev[s->n++];
        e->kind = v[i].kind;
        e->req = v[i].req;
        e->code = v[i].code;
        snprintf(e->payload, sizeof e->payload, "%s", v[i].payload_json ? v[i].payload_json : "");
    }
}

#define UNTIL(expr, ms)                               \
    do {                                              \
        uint64_t end_ = cc_now_ms() + (uint64_t)(ms); \
        for (;;) {                                    \
            ev_pump(&A);                              \
            ev_pump(&B);                              \
            if ((expr) || g_intr || cc_now_ms() >= end_) break; \
            cc_sleep_ms(10);                          \
        }                                             \
    } while (0)

static int find_req(side *s, cc_req r) {
    for (int i = s->n - 1; i >= 0; i--)
        if (s->ev[i].req == r) return i;
    return -1;
}

static int wait_req(side *s, cc_req r, int ms) {
    if (!r) return -1;
    UNTIL(find_req(s, r) >= 0, ms);
    return find_req(s, r);
}

static bool is_done(side *s, int i) { return i >= 0 && s->ev[i].kind == CC_EV_DONE; }

static bool json_str(const char *json, const char *key, char *out, size_t cap) {
    out[0] = 0;
    cj_doc *d = cj_read(json, strlen(json), NULL);
    const char *s = d ? cj_get_str(cj_obj_get(cj_doc_get_root(d), key)) : NULL;
    if (s) snprintf(out, cap, "%s", s);
    cj_doc_free(d);
    return s != NULL;
}

/* ---- 账号 ---- */

typedef struct {
    char user[96], pass[128];
} cred;

/* 读 {"a":{"username","password"},"b":{…}}；字段缺失返回 false。不回显内容 */
static bool parse_creds(const char *text, cred *a, cred *b) {
    cj_doc *d = cj_read(text, strlen(text), NULL);
    const cj_val *root = d ? cj_doc_get_root(d) : NULL;
    bool ok = true;
    const char *keys[2] = { "a", "b" };
    cred *out[2] = { a, b };
    for (int i = 0; i < 2; i++) {
        const cj_val *o = root ? cj_obj_get(root, keys[i]) : NULL;
        const char *u = o ? cj_get_str(cj_obj_get(o, "username")) : NULL;
        const char *p = o ? cj_get_str(cj_obj_get(o, "password")) : NULL;
        if (!u || !p || !*u || !*p || strlen(u) >= sizeof out[i]->user || strlen(p) >= sizeof out[i]->pass) {
            ok = false;
            continue;
        }
        snprintf(out[i]->user, sizeof out[i]->user, "%s", u);
        snprintf(out[i]->pass, sizeof out[i]->pass, "%s", p);
    }
    cj_doc_free(d);
    return ok;
}

static char *read_all(FILE *f) {
    size_t cap = 4096, n = 0;
    char *b = malloc(cap);
    if (!b) return NULL;
    for (;;) {
        size_t k = fread(b + n, 1, cap - n - 1, f);
        n += k;
        if (k == 0) break;
        if (n + 1 >= cap) {
            if (cap > (1u << 20)) break;
            char *nb = malloc(cap * 2);
            if (!nb) break;
            memcpy(nb, b, n);
            secure_zero(b, cap);
            free(b);
            b = nb;
            cap *= 2;
        }
    }
    b[n] = 0;
    return b;
}

static cc_core *make_core(const char *base, const char *ws_url, const char *dir) {
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = base;
    cfg.ws_url = ws_url;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cfg.ui_language = "zh-Hans";
    cfg.data_dir = dir;
    return cc_core_create(&cfg);
}

static void on_end(void *ctx, int reason, const char *msg) {
    (void)ctx;
    printf("        旁路会话结束 reason=%d %s\n", reason, msg ? msg : "");
}

/* 旁路请求（B 的另一设备）：out 收整个响应 JSON */
static char *call_json(cc_auth *a, const char *method, const char *path, const cc_api_kv *q, size_t nq) {
    cc_api_req rq;
    memset(&rq, 0, sizeof rq);
    rq.method = method;
    rq.path = path;
    rq.query = q;
    rq.nquery = nq;
    cc_api_result r;
    char *s = NULL;
    if (cc_auth_call(a, &rq, &r, 0) == 0) s = cj_val_write(r.payload, NULL);
    else printf("        请求失败 %s：HTTP %ld %s\n", method, r.status, r.message);
    cc_api_result_free(&r);
    return s;
}

/* ---- 对账 ---- */

#define MARK_MAX 4096
typedef struct {
    char mark[40]; /* SC2-<tag>-A-0001 */
    int64_t seq;
} srv_row;
static srv_row g_srv[MARK_MAX];
static int g_nsrv;

/* 服务端真值：游标 after_seq 分页拉全部，只留带本次标记前缀的消息 */
static bool fetch_server(cc_auth *b_side, const char *room, const char *prefix) {
    g_nsrv = 0;
    int64_t after = 0;
    for (int page = 0; page < 200; page++) {
        char path[256], as[24];
        snprintf(path, sizeof path, "/rooms/%s/messages/sync", room);
        snprintf(as, sizeof as, "%lld", (long long)after);
        cc_api_kv q[2] = { { "after_seq", as }, { "limit", "200" } };
        char *js = call_json(b_side, NULL, path, q, 2);
        if (!js) return false;
        cj_doc *d = cj_read(js, strlen(js), NULL);
        const cj_val *root = d ? cj_doc_get_root(d) : NULL;
        const cj_val *data = root && cj_is_obj(cj_obj_get(root, "data")) ? cj_obj_get(root, "data") : root;
        const cj_val *arr = data ? cj_obj_get(data, "messages") : NULL;
        size_t i, n;
        const cj_val *m;
        if (arr) cj_arr_foreach(arr, i, n, m) {
            const char *c = cj_get_str(cj_obj_get(m, "content"));
            if (!c || strncmp(c, prefix, strlen(prefix)) != 0 || g_nsrv >= MARK_MAX) continue;
            srv_row *r = &g_srv[g_nsrv++];
            snprintf(r->mark, sizeof r->mark, "%s", c);
            r->seq = cj_get_sint(cj_obj_get(m, "room_seq"));
        }
        int64_t through = data ? cj_get_sint(cj_obj_get(data, "through_seq")) : 0;
        bool more = data && cj_get_bool(cj_obj_get(data, "has_more"));
        cj_doc_free(d);
        free(js);
        if (!more || through <= after) return true;
        after = through;
    }
    return false;
}

static int srv_find(const char *mark) {
    for (int i = 0; i < g_nsrv; i++)
        if (strcmp(g_srv[i].mark, mark) == 0) return i;
    return -1;
}

typedef struct {
    int seen, missing, dup, out_of_order, seq_mismatch, unsent, extra;
} recon;

/* 一边的核心时间线与服务端真值对账：prefix 为本次标记前缀，expected 为应有条数（= 服务端真值里的条数） */
static recon reconcile(cc_core *c, const char *room, const char *prefix) {
    recon r;
    memset(&r, 0, sizeof r);
    int *cnt = calloc((size_t)(g_nsrv > 0 ? g_nsrv : 1), sizeof *cnt);
    const cc_timeline_view *v = cc_timeline_acquire(c, room);
    int64_t last = -1;
    for (size_t i = 0; v && i < v->count; i++) {
        const cc_timeline_item *it = &v->items[i];
        const char *t = it->msg.content;
        if (!t || strncmp(t, prefix, strlen(prefix)) != 0) continue;
        if (it->delivery != CC_DELIVERY_SENT) r.unsent++;
        int k = srv_find(t);
        if (k < 0) {
            r.extra++;
            continue;
        }
        if (cnt && cnt[k]++ == 0) r.seen++;
        else if (cnt) r.dup++;
        if (it->msg.room_seq >= 0) {
            if (it->msg.room_seq != g_srv[k].seq) r.seq_mismatch++;
            if (it->msg.room_seq <= last) r.out_of_order++;
            last = it->msg.room_seq;
        }
    }
    cc_timeline_release(v);
    r.missing = g_nsrv - r.seen;
    free(cnt);
    return r;
}

static int count_marks(cc_core *c, const char *room, const char *prefix) {
    const cc_timeline_view *v = cc_timeline_acquire(c, room);
    int n = 0;
    for (size_t i = 0; v && i < v->count; i++) {
        const char *t = v->items[i].msg.content;
        if (t && strncmp(t, prefix, strlen(prefix)) == 0) n++;
    }
    cc_timeline_release(v);
    return n;
}

/* 往前翻页直到窗口里凑够 want 条标记或没有更早的 */
static void page_older(side *s, const char *room, const char *prefix, int want) {
    for (int k = 0; k < 40 && count_marks(s->c, room, prefix) < want; k++) {
        const cc_timeline_view *v = cc_timeline_acquire(s->c, room);
        bool more = v && v->has_more_before;
        cc_timeline_release(v);
        if (!more) break;
        wait_req(s, cc_timeline_load_older(s->c, room), 15000);
    }
}

static char g_send_err[320];

static int send_text(side *s, const char *room, const char *text) {
    g_send_err[0] = 0;
    cc_send_in in;
    memset(&in, 0, sizeof in);
    in.text = text;
    cc_req r = cc_send_message(s->c, room, &in, NULL, 0);
    int i = wait_req(s, r, 30000);
    if (i < 0) {
        snprintf(g_send_err, sizeof g_send_err, "等待服务端确认超时或被中断");
        return -1;
    }
    if (s->ev[i].kind != CC_EV_DONE) {
        snprintf(g_send_err, sizeof g_send_err, "%s", s->ev[i].payload);
        return -1;
    }
    return 0;
}

static void json_escape(const char *s, char *out, size_t cap) {
    size_t n = 0;
    for (; *s && n + 2 < cap; s++) out[n++] = (*s == '"' || *s == '\\') ? '_' : *s;
    out[n] = 0;
}

/* 数据目录：绝对路径，含 /.claude/scratch/ 且其后至少还有一级子目录，不含 . 或 .. 段（开头会被整个清空） */
static bool scratch_dir_ok(const char *path) {
    static const char key[] = "/.claude/scratch/";
    if (path[0] != '/') return false;
    const char *k = strstr(path, key);
    if (!k || !k[sizeof key - 1]) return false;
    const char *rest = k + sizeof key - 1;
    if (*rest == '/') return false;
    for (const char *q = path; *q;) { /* 逐段检查 */
        while (*q == '/') q++;
        const char *e = q;
        while (*e && *e != '/') e++;
        size_t len = (size_t)(e - q);
        if ((len == 1 && q[0] == '.') || (len == 2 && q[0] == '.' && q[1] == '.')) return false;
        q = e;
    }
    return true;
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "用法：%s <API 基址> <数据目录（.claude/scratch/ 下的绝对路径）> [--count N] [--no-fault] [--creds-file 路径 | --creds-stdin] [--allow-remote]\n", argv[0]);
        return 2;
    }
    const char *base = argv[1];
    int count = 100;
    bool fault = true, from_stdin = false, allow_remote = false;
    const char *creds_file = NULL;
    for (int i = 3; i < argc; i++) {
        if (!strcmp(argv[i], "--count") && i + 1 < argc) count = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--no-fault")) fault = false;
        else if (!strcmp(argv[i], "--creds-file") && i + 1 < argc) creds_file = argv[++i];
        else if (!strcmp(argv[i], "--creds-stdin")) from_stdin = true;
        else if (!strcmp(argv[i], "--allow-remote")) allow_remote = true;
        else {
            fprintf(stderr, "未知参数：%s\n", argv[i]);
            return 2;
        }
    }
    if (count < 1 || count > 1000 || (creds_file && from_stdin)) {
        fprintf(stderr, "--count 须在 1–1000，且 --creds-file 与 --creds-stdin 只能二选一\n");
        return 2;
    }
    if (count < 30) fault = false;
    bool local = strncmp(base, "http://127.0.0.1:", 17) == 0;
    if (!local && !allow_remote) {
        fprintf(stderr, "只支持本机 API：http://127.0.0.1:<端口>（真实环境须显式加 --allow-remote）\n");
        return 2;
    }
    if (!strstr(base, "://") || (!local && strncmp(base, "https://", 8) != 0)) {
        fprintf(stderr, "非本机 API 必须是 https:// 地址\n");
        return 2;
    }
    if (!local && !creds_file && !from_stdin) {
        fprintf(stderr, "非本机 API 只能用已有账号（--creds-file / --creds-stdin），不注册一次性账号\n");
        return 2;
    }
    if (!scratch_dir_ok(argv[2])) {
        fprintf(stderr, "数据目录须是 .claude/scratch/<子目录> 下的绝对路径，且不含 . 或 .. 段\n");
        return 2;
    }
    if (fault && !local) {
        fprintf(stderr, "故障注入的中继只能指向本机 API；非本机请加 --no-fault\n");
        return 2;
    }

    cred ca, cb;
    memset(&ca, 0, sizeof ca);
    memset(&cb, 0, sizeof cb);
    bool have_creds = creds_file || from_stdin;
    if (have_creds) {
        char *text = NULL;
        if (creds_file) {
#ifndef _WIN32
            struct stat sbuf;
            if (stat(creds_file, &sbuf) != 0 || (sbuf.st_mode & 077) != 0) {
                fprintf(stderr, "凭据文件不存在或权限不是 0600\n");
                return 2;
            }
#endif
            FILE *f = fopen(creds_file, "rb");
            if (f) {
                text = read_all(f);
                fclose(f);
            }
        } else {
            text = read_all(stdin);
        }
        bool ok = text && parse_creds(text, &ca, &cb);
        if (text) {
            secure_zero(text, strlen(text));
            free(text);
        }
        if (!ok) {
            secure_zero(&ca, sizeof ca);
            secure_zero(&cb, sizeof cb);
            fprintf(stderr, "凭据格式不对（需要 a、b 两个账号的 username 与 password）\n");
            return 2;
        }
    }
#ifdef _WIN32
    WSADATA wd;
    WSAStartup(MAKEWORD(2, 2), &wd);
#else
    signal(SIGPIPE, SIG_IGN);
#endif
    signal(SIGINT, on_sigint);

    const char *colon = strrchr(base, ':');
    int up_port = colon ? atoi(colon + 1) : 0;
    if (fault && (up_port <= 0 || up_port > 65535)) {
        fprintf(stderr, "API 基址里没有有效端口\n");
        return 2;
    }
    char dir_a[1024], dir_b[1024], ws_direct[160], ws_relay[160];
    snprintf(dir_a, sizeof dir_a, "%s/a", argv[2]);
    snprintf(dir_b, sizeof dir_b, "%s/b", argv[2]);
    const char *host = strstr(base, "://") + 3; /* 前面已校验含 :// */
    snprintf(ws_direct, sizeof ws_direct, "%s%s/ws", !strncmp(base, "https://", 8) ? "wss://" : "ws://", host);

    printf("%s\nAPI %s，每个方向 %d 条，故障注入 %s，账号 %s\n", cc_version(), base, count, fault ? "开" : "关",
           have_creds ? "已有账号" : "一次性账号");
    cc_path_remove_tree(argv[2]);
    if (cc_path_mkdirs(dir_a) != 0 || cc_path_mkdirs(dir_b) != 0) return 2;

    static relay rl;
    if (fault) {
        if (!relay_start(&rl, up_port)) {
            fprintf(stderr, "中继启动失败\n");
            return 2;
        }
        snprintf(ws_relay, sizeof ws_relay, "ws://127.0.0.1:%d/ws", rl.port);
    }
    A.ev = calloc(EV_MAX, sizeof(evr));
    B.ev = calloc(EV_MAX, sizeof(evr));
    A.c = make_core(base, fault ? ws_relay : ws_direct, dir_a);
    B.c = make_core(base, ws_direct, dir_b);
    cc_net_config nc = { CC_PROXY_DIRECT, NULL, 0, "Chatly-probe/0" };
    char err[256] = "";
    cc_net *n = cc_net_create(&nc, err, sizeof err);
    cc_api_config acfg = { base, "zh-Hans", "macos", "4.2.0", NULL };
    cc_api *api = n ? cc_api_create(n, &acfg) : NULL;
    cc_auth *bside = api ? cc_auth_create(api, "Mac", "macos", on_end, NULL) : NULL;
    if (!A.ev || !B.ev || !A.c || !B.c || !bside) {
        fprintf(stderr, "初始化失败：%s %s\n", cc_last_error(), err);
        return 2;
    }

    uint8_t rnd[32];
    if (cc_random_bytes(rnd, sizeof rnd) != 0) {
        fprintf(stderr, "随机数不可用\n");
        goto done;
    }
    unsigned tag = (unsigned)((rnd[0] << 16 | rnd[1] << 8 | rnd[2]) % 1000000);
    if (!have_creds) {
        snprintf(ca.user, sizeof ca.user, "livea%u", tag);
        snprintf(cb.user, sizeof cb.user, "liveb%u", tag);
        cc_hex_lower(rnd + 3, 8, ca.pass);
        strcat(ca.pass, "Aa1");
        cc_hex_lower(rnd + 11, 8, cb.pass);
        strcat(cb.pass, "Aa1");
        printf("账号 %s / %s\n", ca.user, cb.user);
    }
    int i;
    if (have_creds) {
        i = wait_req(&A, cc_auth_login(A.c, ca.user, ca.pass), 20000);
        EXPECT(is_done(&A, i), "核心 A 登录");
        i = wait_req(&B, cc_auth_login(B.c, cb.user, cb.pass), 20000);
        EXPECT(is_done(&B, i), "核心 B 登录");
    } else {
        i = wait_req(&A, cc_auth_register(A.c, ca.user, ca.pass, ca.user), 20000);
        EXPECT(is_done(&A, i), "核心 A 注册并登录");
        i = wait_req(&B, cc_auth_register(B.c, cb.user, cb.pass, cb.user), 20000);
        EXPECT(is_done(&B, i), "核心 B 注册并登录");
    }
    cc_api_result lr;
    EXPECT(cc_auth_do_login(bside, cb.user, cb.pass, NULL, &lr) == 0, "B 的旁路设备登录（只读服务端历史）");
    cc_api_result_free(&lr);
    secure_zero(&ca, sizeof ca);
    secure_zero(&cb, sizeof cb);
    if (g_fail) goto done;

    cc_session_info sa, sb;
    cc_session_get(A.c, &sa);
    cc_session_get(B.c, &sb);
    EXPECT(cc_ws_start(A.c) == 0 && cc_ws_start(B.c) == 0, "两个核心连 WebSocket");
    UNTIL(A.ws_ready >= 1 && B.ws_ready >= 1, 15000);
    EXPECT(A.ws_ready >= 1 && B.ws_ready >= 1, "两边 WebSocket 就绪");

    /* 好友：一次性账号互加；已有账号须已是好友 */
    if (!have_creds) {
        i = wait_req(&A, cc_friend_request_send(A.c, sb.user_id, "live probe"), 15000);
        EXPECT(is_done(&A, i), "A 向 B 发好友申请");
        UNTIL(cc_friend_requests_pending(B.c) >= 1, 10000);
        i = wait_req(&B, cc_friend_requests_load(B.c), 15000);
        char buf[8192], req_id[64] = "";
        if (is_done(&B, i) && cc_friend_requests_get(B.c, buf, sizeof buf) > 0) {
            cj_doc *d = cj_read(buf, strlen(buf), NULL);
            const cj_val *in0 = cj_arr_get(cj_obj_get(cj_doc_get_root(d), "incoming"), 0);
            const char *id = cj_get_str(cj_obj_get(in0, "id"));
            if (id) snprintf(req_id, sizeof req_id, "%s", id);
            cj_doc_free(d);
        }
        EXPECT(req_id[0] != 0, "B 收到来自 A 的申请");
        i = wait_req(&B, cc_friend_request_respond(B.c, req_id, true), 15000);
        EXPECT(is_done(&B, i), "B 接受");
    } else {
        i = wait_req(&A, cc_friends_load(A.c), 15000);
        EXPECT(is_done(&A, i) && cc_friend_is(A.c, sb.user_id) == 1, "A、B 已是好友");
    }
    UNTIL(cc_friend_is(A.c, sb.user_id) == 1, 10000);
    char room[64] = "";
    i = wait_req(&A, cc_friend_chat(A.c, sb.user_id), 15000);
    EXPECT(is_done(&A, i) && json_str(A.ev[i].payload, "room_id", room, sizeof room), "A 打开与 B 的私聊");
    i = wait_req(&B, cc_friend_chat(B.c, sa.user_id), 15000);
    EXPECT(is_done(&B, i), "B 打开与 A 的私聊");
    if (g_fail || !room[0]) goto done;
    EXPECT(cc_timeline_open(A.c, room) != 0 && cc_timeline_open(B.c, room) != 0, "两边打开私聊时间线");
    UNTIL(false, 1500);

    /* ---- 互发 ---- */
    char prefix[32];
    snprintf(prefix, sizeof prefix, "SC2-%06u-", tag);
    cc_ws_status wa0;
    cc_ws_status_get(A.c, CC_WS_SESSION, &wa0);
    int sent_a = 0, sent_b = 0, send_fail = 0;
    int cut_at = fault ? count / 3 : -1, wake_at = fault ? count * 2 / 3 : -1;
    int resync_before_cut = 0, resync_after_cut = 0, resync_after_wake = 0;
    uint64_t t0 = cc_now_ms();
    for (int k = 1; k <= count; k++) {
        if (fault && k == cut_at) {   /* 断网：关监听并断开现有连接 */
            resync_before_cut = A.ws_resync;
            st(&rl.listen_on, 0);
            st(&rl.kill_gen, ld(&rl.kill_gen) + 1);
            printf("        第 %d 条起断开 A 的 WebSocket\n", k);
        }
        if (fault && k == cut_at + 10) {
            st(&rl.listen_on, 1);
            printf("        第 %d 条起恢复网络\n", k);
            UNTIL(A.ws_resync > resync_before_cut, 30000);
            resync_after_cut = A.ws_resync;
        }
        if (fault && k == wake_at) {  /* 睡眠：连接还在但数据全丢 */
            st(&rl.hole, 1);
            printf("        第 %d 条起 A 的连接静默丢数据（模拟睡眠）\n", k);
        }
        if (fault && k == wake_at + 10) {   /* 唤醒：恢复转发、断开旧连接并立即重连 */
            st(&rl.hole, 0);
            st(&rl.kill_gen, ld(&rl.kill_gen) + 1);
            cc_ws_reconnect_now(A.c, CC_WS_NOW_RESUMED);
            printf("        第 %d 条起唤醒：cc_ws_reconnect_now(RESUMED)\n", k);
            int before = A.ws_resync;
            UNTIL(A.ws_resync > before, 30000);
            resync_after_wake = A.ws_resync;
        }
        char t[64];
        snprintf(t, sizeof t, "%sA-%04d", prefix, k);
        if (send_text(&A, room, t) == 0) sent_a++;
        else {
            send_fail++;
            printf("        A 第 %d 条发送失败：%s\n", k, g_send_err);
        }
        snprintf(t, sizeof t, "%sB-%04d", prefix, k);
        if (send_text(&B, room, t) == 0) sent_b++;
        else {
            send_fail++;
            printf("        B 第 %d 条发送失败：%s\n", k, g_send_err);
        }
        if (g_intr) break;
        UNTIL(false, 400); /* 服务端限流每人每 10 秒 30 条，每方向约 2.5 条/秒才稳妥 */
    }
    uint64_t send_ms = cc_now_ms() - t0;
    if (g_intr) {
        printf("        收到中断，跳过对账，直接退出登录\n");
        g_fail++;
        goto done;
    }
    printf("        发送完毕：A %d、B %d、失败 %d，用时 %llu ms\n", sent_a, sent_b, send_fail, (unsigned long long)send_ms);
    EXPECT(send_fail == 0 && sent_a == count && sent_b == count, "两边每条都收到服务端确认");
    if (fault) {
        EXPECT(resync_after_cut > resync_before_cut, "断网恢复后 A 重连并就绪");
        EXPECT(resync_after_wake > resync_after_cut, "唤醒后 A 重连并就绪");
    }

    /* 等两边时间线收齐（补拉），再与服务端对账 */
    int want = 2 * count;
    UNTIL(count_marks(A.c, room, prefix) >= want && count_marks(B.c, room, prefix) >= want, 30000);
    page_older(&A, room, prefix, want);
    page_older(&B, room, prefix, want);
    EXPECT(fetch_server(bside, room, prefix), "拉取服务端全部历史（按 room_seq 升序分页）");
    printf("        服务端真值：%d 条带本次标记的消息\n", g_nsrv);
    EXPECT(g_nsrv == want, "服务端真值条数 = 两方向发送总数");
    recon ra = reconcile(A.c, room, prefix), rb = reconcile(B.c, room, prefix);
    EXPECT(ra.missing == 0 && ra.dup == 0 && ra.extra == 0 && ra.unsent == 0, "A 时间线：缺失 0、重复 0、无多余、无未发出");
    EXPECT(ra.out_of_order == 0 && ra.seq_mismatch == 0, "A 时间线：顺序与服务端 room_seq 一致");
    EXPECT(rb.missing == 0 && rb.dup == 0 && rb.extra == 0 && rb.unsent == 0, "B 时间线：缺失 0、重复 0、无多余、无未发出");
    EXPECT(rb.out_of_order == 0 && rb.seq_mismatch == 0, "B 时间线：顺序与服务端 room_seq 一致");
    cc_ws_status wa1;
    cc_ws_status_get(A.c, CC_WS_SESSION, &wa1);

    {
        char acc[96];
        json_escape(sa.username, acc, sizeof acc);
        printf("LIVE_SUMMARY_JSON {\"api\":\"%s\",\"count_per_direction\":%d,\"fault\":%s,\"sent_a\":%d,\"sent_b\":%d,\"send_fail\":%d,"
               "\"send_ms\":%llu,\"server_total\":%d,\"a_ws_connects_before\":%llu,\"a_ws_connects_after\":%llu,"
               "\"a_ws_reconnects\":%d,\"a\":{\"seen\":%d,\"missing\":%d,\"dup\":%d,\"out_of_order\":%d,\"seq_mismatch\":%d,"
               "\"unsent\":%d,\"extra\":%d},\"b\":{\"seen\":%d,\"missing\":%d,\"dup\":%d,\"out_of_order\":%d,\"seq_mismatch\":%d,"
               "\"unsent\":%d,\"extra\":%d},\"failed_checks\":%d}\n",
               local ? "local-dev" : "remote", count, fault ? "true" : "false", sent_a, sent_b, send_fail,
               (unsigned long long)send_ms, g_nsrv, (unsigned long long)wa0.connects, (unsigned long long)wa1.connects,
               A.ws_resync, ra.seen, ra.missing, ra.dup, ra.out_of_order, ra.seq_mismatch, ra.unsent, ra.extra, rb.seen,
               rb.missing, rb.dup, rb.out_of_order, rb.seq_mismatch, rb.unsent, rb.extra, g_fail);
        (void)acc;
    }

done:
    /* 退出登录撤销本次创建的设备；旁路设备也退出 */
    g_intr = 0; /* 收尾阶段不再被中断打断 */
    secure_zero(&ca, sizeof ca);
    secure_zero(&cb, sizeof cb);
    if (A.c) {
        i = wait_req(&A, cc_auth_logout(A.c), 15000);
        EXPECT(is_done(&A, i), "A 退出登录（撤销本机设备）");
    }
    if (B.c) {
        i = wait_req(&B, cc_auth_logout(B.c), 15000);
        EXPECT(is_done(&B, i), "B 退出登录（撤销本机设备）");
    }
    EXPECT(cc_auth_do_logout(bside, 5000, NULL), "B 的旁路设备退出");
    if (A.c) cc_core_destroy(A.c);
    if (B.c) cc_core_destroy(B.c);
    if (fault) relay_stop(&rl);
    printf("%s\n", g_fail ? "存在失败项" : "全部通过");
    return g_fail ? 1 : 0;
}
