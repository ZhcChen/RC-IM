/* 核心句柄：后台线程、命令队列、事件队列与唤醒。 */
#include "chatly_core.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "api.h"
#include "asr.h"
#include "auth.h"
#include "crypto.h"
#include "json.h"
#include "fileio.h"
#include "net.h"
#include "prefs.h"
#include "model_json.h"
#include "remember.h"
#include "store.h"
#include "thread.h"
#include "utf8.h"
#include "db.h"
#include "ws_session.h"
#include "snapshot.h"
#include "qr_login.h"
#include "qr.h"
#include "update.h"
#include "chat_sync.h"
#include "typing.h"
#include "img.h"

/* ---------------------------------------------------------------- 版本 */

const char *cc_version(void) {
    static char buf[160];
    if (!buf[0])
        snprintf(buf, sizeof buf, "chatly_core %s · net %s · store %d", CC_CORE_VERSION, cc_net_backend(),
                 CC_STORE_FORMAT);
    return buf;
}

static const char *g_last_error = "";
const char *cc_last_error(void) { return g_last_error; }

#ifdef _WIN32
#define PATH_SEP "\\"
#else
#define PATH_SEP "/"
#endif

/* ---------------------------------------------------------------- 结构 */

enum { CMD_HTTP_GET = 1, CMD_WS_ECHO = 2, CMD_API_GET = 3, CMD_LOGIN = 4, CMD_REGISTER = 5, CMD_ME = 6, CMD_LOGOUT = 7,
       CMD_AGREEMENT = 8, CMD_END_PASSIVE = 9 };

typedef struct cmd {
    struct cmd *next;
    int kind;
    cc_req req;
    char *a, *b, *c; /* 登录与注册时 b 是密码：释放前清零 */
    cc_net_cancel *cancel; /* cc_cancel 用；命令执行完才释放 */
    int code;              /* 内部命令用（会话结束：原因） */
    uint64_t sess;         /* 内部命令用（会话结束：结束后的会话代次） */
} cmd;

/* 内部命令（req 为 0，cc_cancel 找不到）：会话被动结束的串行处理（T076 复核 M1） */
enum { CMD_SESSION_END = 100 };
enum { CMD_VIEW_LOAD = 101 }; /* T079：从本地缓存装配视图快照（a = room_id 或 NULL 表示会话列表，b = 条数） */
/* 扫码登录兑换（T074，req 为 0）：sess 为状态机代次 */
enum { CMD_QR_REDEEM = 110 }; /* T074 号段 110–119 */
static void run_qr_redeem(cc_core *c, cmd *m);

typedef struct ev_node {
    struct ev_node *next;
    cc_event ev;
} ev_node;

struct cc_core {
    cc_config cfg;
    char *api_base_url, *ws_url, *ui_language;
    char lang_set[16]; /* cc_core_set_language 设定的请求头语言（受 mu 保护；空串 = 没设过，按保存的偏好 / ui_language） */
    cc_net *net;
    cc_api *api; /* 没有 api_base_url 时为 NULL */
    cc_auth *auth; /* 同上 */
    char *agreement_path; /* <data_dir>/agreement.json；没有 data_dir 时为 NULL（只记在内存） */
    /* 用户协议按“环境 + 语言”记录（受 mu 保护）：agreed 是本机已同意的指纹，shown 是最近一次加载到的指纹 */
    struct {
        char lang[8];
        char agreed[65];
        char shown[65];
    } agr[16];
    int nagr;
    cc_mutex agr_io; /* 串行化 agreement.json 的读改写 */
    cc_prefs *prefs;
    cc_thread thread;
    cc_mutex mu;
    cc_cond cv;
    /* 独立翻译线程池：避免慢 POST /translate 堵死主 worker 线程（切会话、翻页、回应、资料） */
    #define TR_WORKERS 3
    cc_thread tr_threads[TR_WORKERS];
    int tr_nthreads;
    int tr_slot_next;
    cmd *tr_head, *tr_tail;
    cmd *tr_running[TR_WORKERS];
    cc_cond tr_cv;
    /* 独立本地时间线缓存读线程：对齐移动端，避免慢网络/上传堵死主 worker 时无法显示已落盘消息 */
    cc_thread cache_thread;
    bool cache_started;
    cmd *cache_head, *cache_tail;
    cmd *cache_running;
    cc_cond cache_cv;
    /* 独立静默诊断日志检查/上传线程：避免后台上传堵死主 worker */
    cc_thread diag_thread;
    bool diag_started;
    cmd *diag_head, *diag_tail;
    cmd *diag_running;
    cc_cond diag_cv;
    size_t tl_ws_queued;
    bool tl_ws_overflow_logged;
    volatile int stop; /* 原子读写（stop_get / stop_set） */
    cmd *head, *tail;
    cmd *end_spare; /* 预分配的会话结束命令：内存不足时也能把被动结束排进队列（受 mu 保护，用掉不补） */
    cmd *running;   /* 后台线程正在执行的命令（受 mu 保护；cc_cancel 据此 fire 令牌） */
    int cancelling; /* 正在锁外 fire 令牌的 cc_cancel 个数：后台线程等它归零才释放命令（受 mu 保护） */
    cc_cond cancel_cv;
    bool proxy_dirty; /* 代理偏好变了、后台线程还没应用（受 mu 保护；T071） */
    /* 网络会话当前实际使用的代理（只由后台线程读写；创建时写入）：手动以外的模式不看主机与端口 */
    int net_mode, net_port;
    char net_host[256];
    ev_node *ev_head, *ev_tail;
    cc_req next_req;
    /* cc_events_poll 返回给界面的数组及其所有者节点（下一次 poll 时释放） */
    cc_event *polled;
    ev_node *polled_nodes;
    cc_remember *remember; /* 记住账号与密码（T075）；内存不足时为 NULL，接口返回 CC_ERR_NOMEM */
    /* 账号本地数据（T078）：登录后由后台线程打开，退出或会话结束时关闭；db 指针受 db_mu 保护 */
    char *data_dir;
    cc_mutex db_mu;
    cc_cond db_cv;
    int db_users; /* 非 0 时有翻译线程正在使用 db：core_db_detach 等归零再 close */
    cc_db *db;
    cc_wss *ws, *ws_qr; /* WebSocket 会话（T076）：登录后的实时连接与扫码登录的匿名连接；没配 ws_url 时为 NULL */
    char *db_account; /* db 所属用户 ID；打开失败时也记下（手动退出时按目录清理用） */
    uint64_t db_epoch; /* 账号数据代次（db_mu）：每次打开 / 撤下都加一，界面写草稿时据此识别过期的写入 */
    cc_db *rd_db;      /* 上次比较已读镜像代号时的 db 与代号（db_mu；只做比较，不解引用） */
    uint64_t rd_gen;
    /* T076 复核：会话结束串行化与 WS 事件上限 */
    uint64_t ended_handled;   /* 已处理（或被手动退出取代）的会话结束代次；只由后台线程读写 */
    cc_thread_id worker_id;   /* 后台线程身份（受 mu 保护） */
    bool worker_id_set;
    size_t ws_queued;         /* 队列里还没被取走的 CC_EV_WS_EVENT 个数（受 mu 保护） */
    unsigned ws_overflow;     /* 按通道位：本批已因溢出丢弃并补了一条 RESYNC（受 mu 保护） */
    cc_snap_hub *snap;        /* 视图快照（T079）：第一次用到时创建（原子 CAS），销毁时释放 */
    struct core_ent *ent;     /* 编译版本与账号权益（T017，见文末）；内存不足时为 NULL（受控功能一律关闭） */
    struct cc_qrl *qrl;       /* 扫码登录状态机（T074）：第一次 cc_qr_login_start 时在界面线程创建 */
    struct cc_upd *upd;       /* 更新检查与下载（T018）；不可用时为 NULL */
    struct cc_typing *typing; /* 输入状态（D14，见文末）；内存不足时为 NULL（不上报、不显示） */
    struct cc_cs *cs;         /* 会话列表同步（T080，见文末）；内存不足时为 NULL（列表只从缓存显示） */
    struct cc_tl *tl;         /* 时间线同步（T081）：第一次打开会话时创建（原子 CAS），WS 会话销毁后释放 */
    uint64_t tl_due;          /* 时间线补拉定时重试的单调时刻（0 = 没有；受 mu 保护，后台线程空闲时按它定时等待） */
    struct cc_img *img;       /* 图片管线（T092，见文末）；内存不足时为 NULL（请求返回 0） */
    cc_mutex tlrooms_mu;      /* 串行化“打开的时间线 → WS 额外订阅”的推送（后到的一次读到的一定是最新的打开集合） */
    struct cc_rs *rs;         /* 已读与未读（T083）；内存不足时为 NULL（不上报已读） */
    struct cc_send *snd;      /* 发送管线（T082，见文末）；内存不足时为 NULL（发送接口返回 0） */
    struct cc_md *md;         /* 撤回、删除与对账（T084，见文末）；内存不足时为 NULL（命令返回 0） */
    struct cc_pf *pf;         /* 用户资料、在线状态、群成员、共享媒体（T025/T030，见文末）；内存不足时为 NULL（命令返回 0） */
    struct cc_mx *mx;         /* 表情回应、置顶、收藏（T031，见文末）；内存不足时为 NULL（命令返回 0） */
    struct cc_at *at;         /* 附件上传与下载（T032，见文末）；内存不足时为 NULL（接口返回 0） */
    struct cc_fr *fr;         /* 好友、申请、黑名单、举报、我的二维码（T040，见文末）；内存不足时为 NULL（命令返回 0） */
    struct cc_gp *gp;         /* 群管理（T041，见文末）；内存不足时为 NULL（命令返回 0） */
    struct cc_stk *stk;       /* 贴纸包（T034，见文末）；内存不足时为 NULL（命令返回 0） */
    struct cc_us *us;         /* 服务端用户设置（T050，见文末）；内存不足时为 NULL（命令返回 0） */
    struct cc_ct *ct;         /* 会话工具：投票、搜索、翻译、链接预览、清空（T035，见文末）；内存不足时为 NULL */
    struct cc_ac *ac;         /* 账号页：资料、头像、密码、设备、登录记录、删除账号、反馈（T050，见文末）；内存不足时为 NULL */
    struct cc_asr *asr;       /* TinyASR 离线语音转文字引擎（独立后台线程） */
};

static cc_req core_asr_next_req(void *ctx);
static void core_asr_emit(void *ctx, uint32_t kind, cc_req req, int32_t code, const char *err, const char *payload);

static void session_end_ex(void *ctx, int reason, const char *message, const char *server_message, uint64_t ended);
static void run_session_end(cc_core *c, cmd *m);

static void core_db_attach(cc_core *c, const char *user_id);
static void core_db_detach(cc_core *c, bool manual_logout);
static void run_view_load(cc_core *c, cmd *m);
static cc_snap_hub *core_snap(cc_core *c, bool create);

/* T017 权益：内部命令与钩子（实现在文末） */
#include "policy.h"
enum { CMD_ENT = 120 }; /* 号段 120–129 归 T017（协调分配） */
static void core_ent_create(cc_core *c, const cc_config *cfg);
static void core_ent_destroy(cc_core *c);
static void core_ent_run(cc_core *c, cmd *m);
static void core_ent_on_login(cc_core *c);
static void core_ent_reset(cc_core *c);
static void core_ent_ws_event(cc_core *c, const char *text, size_t len);
static void core_ent_ws_ready(cc_core *c);

/* T080 会话列表同步：内部与公开命令（号段 140–149），实现在文末 */
enum { CMD_CHATS = 140 };
static void core_cs_create(cc_core *c);
static void core_typing_create(cc_core *c, const cc_app_prefs *ap);
static bool cs_h_typing(void *ctx, const char *room_id);
static void core_cs_run(cc_core *c, cmd *m);
static void core_cs_on_login(cc_core *c);
static void core_cs_reset(cc_core *c);
static void core_cs_cancelled(cc_core *c, cmd *m);
static bool core_cs_ws_event(cc_core *c, int kind, const char *text, size_t len);
static void core_cs_ws_ready(cc_core *c, bool reconnect);
static void core_cs_ws_down(cc_core *c);
static bool core_cs_view_load(cc_core *c, cmd *m);

/* T081 时间线同步：命令号 150–159（实现在文末） */
#include "timeline.h"
static void core_tl_run(cc_core *c, cmd *m);
static void core_tl_reset(cc_core *c);
static void core_tl_free(cc_core *c);
static void core_tl_close(cc_core *c, const char *room_id);
static void core_tl_ws_event(cc_core *c, int channel, int kind, const char *text, size_t len, const cj_val *root);
static void core_tl_ws_ready(cc_core *c, int channel);
static void core_tl_cancelled(cc_core *c, cmd *m);
static cc_tl *core_tl(cc_core *c, bool create);
static void tl_enqueue_raw(cc_core *c, int kind, const char *a, size_t alen, int code, uint64_t epoch);

/* T092 图片管线：事件 80–87（实现在文末，逻辑在 img.c；自带图片线程，不占命令号 180–189） */
static void core_img_create(cc_core *c);
static void core_img_on_login(cc_core *c);
static void core_img_wipe_account(cc_core *c, const char *account);
static void core_img_detach(cc_core *c, bool wipe);
/* T083 已读与未读：命令号 170–179（实现在文末） */
#include "read_state.h"
static void core_rs_create(cc_core *c);
static void core_rs_run(cc_core *c, cmd *m);
static void core_rs_destroy(cc_core *c);
/* 发送管线（T082，文末） */
#include "send.h"
static void core_snd_create(cc_core *c);
static void core_snd_run(cc_core *c, cmd *m);
static void core_snd_ws_ready(cc_core *c, int channel);
static void snd_enqueue(cc_core *c, int kind, const char *a, size_t alen);
/* 兑换码（023 T006）：命令号 190–194，事件 88–89（实现在文末，逻辑在 redeem.c） */
#include "redeem.h"
static void core_rdm_run(cc_core *c, cmd *m);
static void core_rdm_cancelled(cc_core *c, cc_req req);
/* 撤回、删除与对账（T084）：命令号 200–209，事件 96（实现在文末，逻辑在 msg_delete.c） */
#include "msg_delete.h"
static void core_md_create(cc_core *c);
static void core_md_destroy(cc_core *c);
static void core_md_run(cc_core *c, cmd *m);
static void core_md_ws_event(cc_core *c, int kind, const char *text, size_t len);
static void core_md_reset(cc_core *c);
/* 用户资料、在线状态、群资料与成员、共享媒体（T025 / T030）：命令号 210–219，事件 104–106（实现在文末，逻辑在 profile.c） */
#include "profile.h"
static void core_pf_create(cc_core *c);
static void core_pf_run(cc_core *c, cmd *m);
static void core_pf_ws_event(cc_core *c, int kind, const char *text, size_t len);
static bool pf_h_enqueue(void *ctx, int kind, const char *a, int code, uint64_t sess);
/* 表情回应、置顶与置顶列表、收藏（T031）：命令号 220–229，事件 110–112（实现在文末，逻辑在 msg_extras.c） */
#include "msg_extras.h"
static void core_mx_create(cc_core *c);
static void core_mx_run(cc_core *c, cmd *m);
static void core_mx_ws_event(cc_core *c, int kind, const char *text, size_t len);
static char *tl_op_decorate(void *ctx, const char *room, const char *id, const char *json);
/* 附件上传与下载（T032）：命令号 230–239，事件 113–114（实现在文末，逻辑在 attach.c） */
#include "attach.h"
static void core_at_create(cc_core *c);
static void core_at_run(cc_core *c, cmd *m);
static void core_at_on_login(cc_core *c);
/* 好友、申请、黑名单、举报、我的二维码（T040）：命令号 240–259，事件 115–117（实现在文末，逻辑在 friends.c） */
#include "friends.h"
#include "groups.h"
/* 贴纸包（T034）：命令号 300–309，事件 122（实现在文末，逻辑在 stickers.c；发贴纸走 attach.c） */
#include "stickers.h"
static void core_stk_create(cc_core *c);
static void core_stk_run(cc_core *c, cmd *m);
#include "cachemgmt.h" /* 缓存统计与清理（T050）：命令号 360–369，逻辑在 cachemgmt.c */
static void core_cm_run(cc_core *c, cmd *m);
/* 服务端用户设置、隐私例外、隐私政策（T050）：命令号 310–319，事件 123（实现在文末，逻辑在 usersettings.c） */
#include "usersettings.h"
#include "chat_tools.h"
static void core_ct_create(cc_core *c);
static void core_ct_run(cc_core *c, cmd *m);
static void core_ct_ws_event(cc_core *c, int kind, const char *text, size_t len);
#include "account.h"
static void core_ac_create(cc_core *c, const cc_config *cfg);
static void core_ac_run(cc_core *c, cmd *m);
static void core_us_create(cc_core *c);
static void core_us_run(cc_core *c, cmd *m);
static void core_us_cancelled(cc_core *c, cmd *m);
static void core_us_ws_event(cc_core *c, int kind, const char *text, size_t len);
static void core_gp_create(cc_core *c);
static void core_gp_run(cc_core *c, cmd *m);
static void core_gp_ws_event(cc_core *c, int kind, const char *text, size_t len);
static void core_fr_create(cc_core *c);
static void core_fr_run(cc_core *c, cmd *m);
static void core_fr_ws_event(cc_core *c, int kind, const char *text, size_t len);
static uint64_t cs_h_session(void *ctx, char *uid, size_t cap);
static void cs_h_cutoffs(void *ctx, uint64_t sess, const char *const *rooms, const int64_t *cut_us, size_t n);
static void tl_op_pending(void *ctx, const char *room,
                          void (*fn)(void *u, const char *local_id, int delivery, int64_t sort_us, const char *json),
                          void *u);

static char *dup_str(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *p = malloc(n + 1);
    if (p) memcpy(p, s, n + 1);
    return p;
}

/* 内存不足时事件字段指向这个静态空串（契约：message / payload_json 永不为 NULL），释放时跳过 */
static const char k_empty[] = "";

static void free_field(const char *p) {
    if (p != k_empty) free((char *)p);
}

static void free_nodes(ev_node *n) {
    while (n) {
        ev_node *next = n->next;
        free_field(n->ev.message);
        free_field(n->ev.payload_json);
        free(n);
        n = next;
    }
}

/* 在后台线程推入事件并唤醒界面。message / payload 的所有权转给事件。 */
static void push_event(cc_core *c, uint32_t kind, cc_req req, int32_t code, char *message, char *payload) {
    ev_node *n = calloc(1, sizeof *n);
    if (!n) {
        free(message);
        free(payload);
        return;
    }
    n->ev.kind = kind;
    n->ev.req = req;
    n->ev.code = code;
    n->ev.message = message ? message : k_empty;
    n->ev.payload_json = payload ? payload : k_empty;
    cc_mutex_lock(&c->mu);
    /* 命令的终态事件推出后，cc_cancel 就不该再找到它（与后台线程清 running 之间没有窗口） */
    if (req && c->running && c->running->req == req && (kind == CC_EV_DONE || kind == CC_EV_FAILED || kind == CC_EV_REDEEM_RESULT))
        c->running = NULL;
    if (c->ev_tail) c->ev_tail->next = n;
    else c->ev_head = n;
    c->ev_tail = n;
    cc_mutex_unlock(&c->mu);
    if (c->cfg.wake) c->cfg.wake(c->cfg.wake_user);
}

/* ---------------------------------------------------------------- 命令执行（后台线程） */

static bool stop_get(cc_core *c) {
#if defined(__GNUC__) || defined(__clang__)
    return __atomic_load_n(&c->stop, __ATOMIC_ACQUIRE) != 0;
#else
    return c->stop != 0;
#endif
}

static void wipe_free(char *s) {
    if (!s) return;
    volatile char *p = s;
    while (*p) *p++ = 0;
    free(s);
}

static void free_cmd(cmd *m) {
    free(m->a);
    wipe_free(m->b);
    free(m->c);
    cc_net_cancel_free(m->cancel);
    free(m);
}

/* 服务端请求失败的事件：code 依次取业务码、网络层 CC_ERR_*、HTTP 状态；payload 见 chatly_core.h 的 CC_FAIL_* */
static void push_api_fail_stage(cc_core *c, cc_req req, int fail, long status, bool has_code, int64_t code,
                                int net_err, const char *message, const char *server_msg, const char *stage);
static void push_api_fail(cc_core *c, cc_req req, int fail, long status, bool has_code, int64_t code, int net_err,
                          const char *message) {
    push_api_fail_stage(c, req, fail, status, has_code, code, net_err, message, NULL, NULL);
}

/* server_msg：服务端错误信封里的说明（没有为 NULL）；写进 payload 的 "server_message"，界面只显示它，不显示 message
 * （message 可能是内部诊断，T020/T021 复核登记的核心缺口 1） */
static void push_api_fail_stage(cc_core *c, cc_req req, int fail, long status, bool has_code, int64_t code,
                                int net_err, const char *message, const char *server_msg, const char *stage) {
    if (fail == CC_FAIL_UPGRADE_REQUIRED) cc_upd_upgrade_required(c->upd); /* T018：426 → 强制更新 */
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "fail");
    cj_w_int(&w, fail);
    cj_w_key(&w, "kind");
    cj_w_str(&w, cc_api_fail_name(fail));
    cj_w_key(&w, "status");
    cj_w_int(&w, status);
    cj_w_key(&w, "code");
    if (has_code) cj_w_int(&w, code);
    else cj_w_null(&w);
    cj_w_key(&w, "server_message");
    cj_w_str(&w, server_msg && *server_msg ? server_msg : NULL);
    if (stage) {
        cj_w_key(&w, "stage");
        cj_w_str(&w, stage);
    }
    cj_w_obj_end(&w);
    /* 业务码为 0 或超出 int32 时不用作事件 code（0 像成功），完整值仍在 payload 里 */
    int32_t ec = has_code && code != 0 && code >= INT32_MIN && code <= INT32_MAX ? (int32_t)code
                 : net_err ? net_err : (int32_t)status;
    push_event(c, CC_EV_FAILED, req, ec, dup_str(message), cj_w_finish(&w, NULL));
}

static void push_cancelled(cc_core *c, cc_req req) {
    push_api_fail(c, req, CC_FAIL_CANCELLED, 0, false, 0, CC_ERR_ABORTED, "已取消");
}

/* 推送成功事件；序列化失败（内存不足）改推 FAILED，不推空负载的 DONE */
static void push_done(cc_core *c, cc_req req, int32_t code, cj_writer *w) {
    char *json = cj_w_finish(w, NULL);
    if (json) push_event(c, CC_EV_DONE, req, code, NULL, json);
    else push_event(c, CC_EV_FAILED, req, CC_ERR_NOMEM, dup_str("内存不足"), NULL);
}

static void run_http_get(cc_core *c, cmd *m) {
    cc_net_req q = { 0 };
    q.url = m->a;
    q.cancel = m->cancel;
    cc_net_resp r;
    int rc = cc_net_http(c->net, &q, &r);
    if (rc == CC_ERR_ABORTED && cc_net_cancel_fired(m->cancel)) {
        push_cancelled(c, m->req);
    } else if (rc != 0) {
        push_event(c, CC_EV_FAILED, m->req, rc, dup_str(r.error), NULL);
    } else {
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "status");
        cj_w_int(&w, r.status);
        cj_w_key(&w, "bytes");
        cj_w_uint(&w, r.len);
        cj_w_key(&w, "ms");
        cj_w_real(&w, r.total_ms);
        char prefix[201];
        /* 不截断多字节字符，非法字节替换为 '?'，保证输出是合法 JSON 字符串 */
        cc_utf8_safe_prefix((const uint8_t *)r.body, r.len, 200, prefix);
        cj_w_key(&w, "body_prefix");
        cj_w_str(&w, prefix);
        cj_w_obj_end(&w);
        push_done(c, m->req, (int32_t)r.status, &w);
    }
    cc_net_resp_free(&r);
}

/* 诊断：经请求框架 GET 一个 API 路径 */
static void run_api_get(cc_core *c, cmd *m) {
    if (!c->api) {
        push_api_fail(c, m->req, CC_FAIL_UNKNOWN, 0, false, 0, CC_ERR_INVALID, "未配置 API 地址");
        return;
    }
    cc_api_req q = { 0 };
    q.path = m->a;
    q.bearer = m->b;
    q.cancel = m->cancel;
    cc_api_result r;
    if (cc_api_call(c->api, &q, &r) != 0) {
        push_api_fail_stage(c, m->req, r.fail, r.status, r.has_code, r.code, r.net_err, r.message,
                            r.server_message ? r.message : NULL, NULL);
    } else {
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "status");
        cj_w_int(&w, r.status);
        cj_w_key(&w, "ms");
        cj_w_real(&w, r.ms);
        cj_w_key(&w, "payload");
        if (r.payload) cj_w_val(&w, r.payload);
        else cj_w_null(&w);
        cj_w_obj_end(&w);
        push_done(c, m->req, (int32_t)r.status, &w);
    }
    cc_api_result_free(&r);
}

static void run_ws_echo(cc_core *c, cmd *m) {
    char err[256] = { 0 };
    int status = 0;
    cc_net_ws *ws = NULL;
    uint64_t t0 = cc_now_ms();
    int rc = cc_net_ws_connect(c->net, m->a, NULL, 15000, 0, &ws, &status, err, sizeof err);
    if (rc != 0) {
        push_event(c, CC_EV_FAILED, m->req, rc == CC_ERR_HANDSHAKE && status ? status : rc, dup_str(err), NULL);
        return;
    }
    uint64_t connect_ms = cc_now_ms() - t0;
    uint64_t t1 = cc_now_ms();
    if (m->b) rc = cc_net_ws_send(ws, false, m->b, strlen(m->b));
    char *first_text = NULL;
    uint64_t first_ms = 0;
    uint16_t close_code = 0;
    uint64_t deadline = cc_now_ms() + 5000;
    while (rc == 0 && !first_text) {
        uint64_t now = cc_now_ms();
        if (now >= deadline) break;
        cc_net_ws_msg msg;
        int r = cc_net_ws_recv(ws, (int)(deadline - now), &msg);
        if (r == CC_ERR_TIMEOUT) break;
        if (r != 0) {
            rc = r;
            break;
        }
        if (msg.type == CC_NET_WS_TEXT) {
            first_text = dup_str((const char *)msg.data);
            first_ms = cc_now_ms() - t1;
        } else if (msg.type == CC_NET_WS_CLOSE) {
            close_code = msg.close_code;
            break;
        }
    }
    /* close_code 只记录对方关闭帧里的状态码（没收到为 0）；close_result 是我方发起关闭握手的结果：
     * 0 = 对方回了关闭帧，CC_ERR_CLOSED = 对方直接断开（生产 API 当前如此；macOS 我方先关时一律如此，见 net.h），
     * CC_ERR_TIMEOUT = 等待超时 */
    int close_result = 0;
    if (rc == 0 && !close_code) close_result = cc_net_ws_close(ws, 1000, 2000, &close_code);
    cc_net_ws_free(ws);
    if (rc != 0) {
        push_event(c, CC_EV_FAILED, m->req, rc, dup_str("WebSocket 收发失败"), NULL);
        free(first_text);
        return;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "connect_ms");
    cj_w_uint(&w, connect_ms);
    cj_w_key(&w, "first_text_ms");
    cj_w_uint(&w, first_ms);
    cj_w_key(&w, "first_text");
    cj_w_str(&w, first_text); /* NULL 写 null */
    cj_w_key(&w, "close_code");
    cj_w_uint(&w, close_code);
    cj_w_key(&w, "close_result");
    cj_w_int(&w, close_result);
    cj_w_obj_end(&w);
    free(first_text);
    push_done(c, m->req, 0, &w);
}

/* ---------------------------------------------------------------- 认证（T073） */

static void push_result_fail(cc_core *c, cc_req req, const cc_api_result *r, const char *stage) {
    push_api_fail_stage(c, req, r->fail, r->status, r->has_code, r->code, r->net_err, r->message,
                        r->server_message ? r->message : NULL, stage);
}

static bool need_auth(cc_core *c, cmd *m) {
    if (c->auth) return true;
    push_api_fail(c, m->req, CC_FAIL_UNKNOWN, 0, false, 0, CC_ERR_INVALID, "未配置 API 地址");
    return false;
}

/* 登录成功事件：{"user":{…},"device_id":"…"} */
/* 登录成功后挂上账号资源（密码登录 push_login_done 与扫码兑换 run_qr_redeem 共用，新增账号资源只加在这里） */
static void core_account_on_login(cc_core *c, const cc_session_info *si) {
    core_db_attach(c, si->user_id);
    core_img_on_login(c); /* T092：账号磁盘缓存目录（依赖账号数据已打开） */
    core_at_on_login(c);  /* T032：清掉上次没删完的上传临时文件 */
    core_ent_on_login(c); /* T017：按未开通起步并排队拉取权益 */
    core_cs_on_login(c);  /* T080：缓存先显，排队同步会话列表 */
    cc_diag_log_check_pending(c, true);
}

static void push_login_done(cc_core *c, cc_req req) {
    cc_session_info si;
    cc_auth_get(c->auth, &si);
    core_account_on_login(c, &si);
    char *user = cc_auth_user_json(c->auth);
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "user");
    if (user) cj_w_raw(&w, user, strlen(user));
    else cj_w_null(&w);
    cj_w_key(&w, "device_id");
    cj_w_str(&w, si.device_id[0] ? si.device_id : NULL);
    cj_w_obj_end(&w);
    free(user);
    push_done(c, req, 0, &w);
}

static void run_login(cc_core *c, cmd *m) {
    if (!need_auth(c, m)) return;
    cc_api_result r;
    if (cc_auth_do_login(c->auth, m->a, m->b, m->cancel, &r) != 0) push_result_fail(c, m->req, &r, "login");
    else push_login_done(c, m->req);
    cc_api_result_free_secret(&r); /* 登录响应里有令牌 */
}

static void run_register(cc_core *c, cmd *m) {
    if (!need_auth(c, m)) return;
    cc_api_result r;
    if (cc_auth_do_register(c->auth, m->a, m->b, m->c, m->cancel, &r) != 0) {
        push_result_fail(c, m->req, &r, "register");
        cc_api_result_free(&r);
        return;
    }
    cc_api_result_free(&r);
    run_login(c, m);
}

static void run_me(cc_core *c, cmd *m) {
    if (!need_auth(c, m)) return;
    cc_api_req q = { 0 };
    q.path = "/auth/me";
    q.cancel = m->cancel;
    cc_api_result r;
    if (cc_auth_call(c->auth, &q, &r, 0) != 0) {
        push_result_fail(c, m->req, &r, NULL);
    } else if (!cj_is_obj(r.payload)) {
        push_api_fail(c, m->req, CC_FAIL_DECODING, r.status, false, 0, 0, "用户信息格式不对");
    } else {
        cc_auth_set_user(c->auth, r.payload);
        cj_writer w;
        cj_w_init(&w);
        cj_w_val(&w, r.payload);
        push_done(c, m->req, (int32_t)r.status, &w);
    }
    cc_api_result_free(&r);
}

static void run_logout(cc_core *c, cmd *m) {
    if (!need_auth(c, m)) return; /* 没有认证模块（未配置 API）：入队时也没记标记 */
    cc_wss_stop(c->ws, CC_WS_STOP_LOGOUT); /* 先停实时连接：退出过程中不再用旧令牌重连或刷新 */
    bool revoked = cc_auth_do_logout(c->auth, 5000, m->cancel);
    cc_auth_mark_logout(c->auth, false); /* 会话已清空：撤掉这次退出入队时记的标记（其他排着的退出各自还在） */
    core_db_detach(c, true);
    core_ent_reset(c); /* T017 */
    c->ended_handled = cc_auth_session_id(c->auth); /* 退出期间别的线程报的会话结束已被这次退出取代 */
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "revoked");
    cj_w_bool(&w, revoked);
    cj_w_obj_end(&w);
    push_done(c, m->req, 0, &w);
}

static void session_end_apply(cc_core *c, int reason, const char *message, const char *server_msg, uint64_t ended);

/* 被动结束（界面判定本设备登录已在服务端失效）：停实时连接、只清内存会话；按被动结束收尾（删草稿、保留会话、消息与待发，
 * 不撤销设备），推 CC_EV_SESSION_ENDED。m->sess 是提交时的会话代次：之后换了会话或已退出就什么都不做 */
static void run_end_passive(cc_core *c, cmd *m) {
    if (!need_auth(c, m)) return;
    uint64_t ended = cc_auth_end_local(c->auth, m->sess, m->code);
    if (ended) {
        cc_wss_stop_before(c->ws, CC_WS_STOP_SESSION, ended);
        session_end_apply(c, m->code, "", NULL, ended);
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "ended");
    cj_w_bool(&w, ended != 0);
    cj_w_obj_end(&w);
    push_done(c, m->req, 0, &w);
}

static bool ws_char(char ch) { return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n'; }

/* 用户协议指纹：SHA-256(去首尾空白的标题 + 0x1F + 去首尾空白的正文 HTML)，小写十六进制 */
static void agreement_fingerprint(const char *title, const char *content, char out[65]) {
    const char *parts[2] = { title, content };
    cc_sha256_ctx h;
    cc_sha256_init(&h);
    for (int i = 0; i < 2; i++) {
        const char *b = parts[i], *e = b + strlen(b);
        while (b < e && ws_char(*b)) b++;
        while (e > b && ws_char(e[-1])) e--;
        if (i) cc_sha256_update(&h, "\x1f", 1);
        cc_sha256_update(&h, b, (size_t)(e - b));
    }
    uint8_t d[32];
    cc_sha256_final(&h, d);
    cc_hex_lower(d, 32, out);
}

static bool blank(const char *s) {
    for (; s && *s; s++)
        if (!ws_char(*s)) return false;
    return true;
}

/* 可中断的等待；被取消或核心退出返回 false */
static bool nap_cmd(cc_core *c, cmd *m, int ms) {
    for (int t = 0; t < ms; t += 20) {
        if (stop_get(c) || cc_net_cancel_fired(m->cancel)) return false;
        cc_sleep_ms(20);
    }
    return true;
}

/* 找某语言的记录（调用方持 mu）；create 时没有就新建：满了就挪用一个本次运行没加载过的槽位
 * （它的同意记录仍在文件里，写文件时保留），都加载过才返回 -1 */
static int agr_slot(cc_core *c, const char *lang, int create) { /* create：0 只查，1 只用空槽，2 满了可挪用 */
    for (int i = 0; i < c->nagr; i++)
        if (strcmp(c->agr[i].lang, lang) == 0) return i;
    if (!create) return -1;
    int i = -1;
    if (c->nagr < (int)(sizeof c->agr / sizeof c->agr[0])) i = c->nagr++;
    else if (create == 2)
        for (int k = 0; k < c->nagr && i < 0; k++)
            if (!c->agr[k].shown[0]) i = k;
    if (i < 0) return -1;
    memset(&c->agr[i], 0, sizeof c->agr[i]);
    snprintf(c->agr[i].lang, sizeof c->agr[i].lang, "%s", lang);
    return i;
}

static void agreement_file_lookup(cc_core *c, const char *lang, char out[65]);

static void run_agreement(cc_core *c, cmd *m) {
    if (!need_auth(c, m)) return;
    cc_app_prefs ap;
    cc_prefs_read(c->prefs, &ap);
    char set[16];
    cc_mutex_lock(&c->mu);
    memcpy(set, c->lang_set, sizeof set);
    cc_mutex_unlock(&c->mu);
    const char *ul = set[0] ? set : ap.language[0] ? ap.language : c->ui_language ? c->ui_language : "";
    char lang[8] = "";
    size_t n = 0;
    for (; ul[n] && ul[n] != '-' && ul[n] != '_' && n + 1 < sizeof lang; n++)
        lang[n] = (char)(ul[n] >= 'A' && ul[n] <= 'Z' ? ul[n] - 'A' + 'a' : ul[n]);
    lang[n] = 0;
    cc_api_kv qs[1] = { { "lang", lang[0] ? lang : "es" } };
    cc_api_req q = { 0 };
    q.path = "/settings/user-agreement";
    q.query = qs;
    q.nquery = 1;
    q.cancel = m->cancel;
    cc_api_result r;
    for (int attempt = 0;; attempt++) {
        int rc = cc_api_call(c->api, &q, &r);
        bool transient = rc != 0 && (r.fail == CC_FAIL_OFFLINE || r.fail == CC_FAIL_TIMEOUT || r.fail == CC_FAIL_SERVER);
        if (rc == 0 || !transient || attempt >= 2) break;
        cc_api_result_free(&r);
        if (!nap_cmd(c, m, 1000 * (attempt + 1))) {
            push_cancelled(c, m->req);
            return;
        }
    }
    if (r.fail != CC_FAIL_NONE) {
        push_result_fail(c, m->req, &r, NULL);
        cc_api_result_free(&r);
        return;
    }
    cj_val *title = cj_obj_get(r.payload, "title"), *content = cj_obj_get(r.payload, "content");
    const char *ts = cj_is_str(title) ? cj_get_str(title) : "", *cs = cj_is_str(content) ? cj_get_str(content) : "";
    /* 服务端未配置时会写入占位文档（handlers/settings.rs） */
    bool configured = !blank(ts) && !blank(cs) && !strstr(cs, "用户协议内容尚未配置");
    char fp[65] = "";
    if (configured) agreement_fingerprint(ts, cs, fp);
    const char *key = lang[0] ? lang : "es";
    char filefp[65] = "";
    cc_mutex_lock(&c->mu);
    bool known = agr_slot(c, key, 0) >= 0;
    cc_mutex_unlock(&c->mu);
    if (!known) agreement_file_lookup(c, key, filefp); /* 槽位满时被挪走的语言：记录仍在文件里 */
    cc_mutex_lock(&c->mu);
    int ix = agr_slot(c, key, 0);
    if (ix < 0 && (ix = agr_slot(c, key, 2)) >= 0) snprintf(c->agr[ix].agreed, sizeof c->agr[ix].agreed, "%s", filefp);
    const char *agreed = ix >= 0 ? c->agr[ix].agreed : "";
    bool accepted = configured && agreed[0] && strcmp(agreed, fp) == 0;
    bool updated = configured && agreed[0] && !accepted;
    if (ix >= 0) snprintf(c->agr[ix].shown, sizeof c->agr[ix].shown, "%s", fp);
    cc_mutex_unlock(&c->mu);
    cj_val *upd = cj_obj_get(r.payload, "updated_at");
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "title");
    cj_w_str(&w, ts);
    cj_w_key(&w, "content");
    cj_w_str(&w, cs);
    cj_w_key(&w, "updated_at");
    cj_w_str(&w, cj_is_str(upd) ? cj_get_str(upd) : NULL);
    cj_w_key(&w, "configured");
    cj_w_bool(&w, configured);
    cj_w_key(&w, "fingerprint");
    cj_w_str(&w, configured ? fp : NULL);
    cj_w_key(&w, "accepted");
    cj_w_bool(&w, accepted);
    cj_w_key(&w, "updated");
    cj_w_bool(&w, updated);
    cj_w_obj_end(&w);
    push_done(c, m->req, (int32_t)r.status, &w);
    cc_api_result_free(&r);
}

/* cc_auth 的基本回调（核心设置了 session_end_ex，正常不会走到这里） */
static void on_session_end(void *ctx, int reason, const char *message) {
    cc_core *c = (cc_core *)ctx;
    session_end_ex(ctx, reason, message, NULL, cc_auth_session_id(c->auth));
}

/* 后台线程：把当前代理偏好应用到网络会话。进行中的操作已经结束（命令串行执行），之后的请求按新设置走；
 * 失败（极少见：内存不足或系统拒绝创建会话）时保留原设置。WebSocket 会话（T076）接入后在这里断开重连。 */
static void apply_proxy(cc_core *c) {
    cc_app_prefs ap;
    cc_prefs_read(c->prefs, &ap);
    if (ap.proxy_mode != CC_PROXY_MODE_MANUAL) { /* 只改了没在用的主机或端口：不重建会话，保留连接池 */
        ap.proxy_host[0] = 0;
        ap.proxy_port = 0;
    }
    if (ap.proxy_mode == c->net_mode && ap.proxy_port == c->net_port && strcmp(ap.proxy_host, c->net_host) == 0) return;
    char err[256] = "";
    int rc = cc_net_set_proxy(c->net, (cc_proxy_mode)ap.proxy_mode, ap.proxy_host[0] ? ap.proxy_host : NULL,
                              ap.proxy_port, err, sizeof err);
    if (rc != 0) { /* 保留原设置；下次改代理时再试 */
        cc_log(CC_LOG_ERROR, "net", "proxy switch failed mode=%d rc=%d %s", ap.proxy_mode, rc, err);
        return;
    }
    c->net_mode = ap.proxy_mode;
    c->net_port = ap.proxy_port;
    snprintf(c->net_host, sizeof c->net_host, "%s", ap.proxy_host);
    cc_wss_reconnect_now(c->ws, CC_WS_NOW_RESUMED); /* 已建立的长连接仍走旧设置：断开重连（T076） */
    cc_wss_reconnect_now(c->ws_qr, CC_WS_NOW_RESUMED);
}

/* 本人末条已读的内存镜像（db 写入服务端行时顺带维护）变了：会话列表重新发布（发布时只查镜像，不碰磁盘；
 * 写入都在后台线程的命令里发生，所以每条命令后比一次代号就够） */
static void core_read_mirror_check(cc_core *c) {
    cc_mutex_lock(&c->db_mu);
    struct cc_db *db = c->db;
    uint64_t g = db ? cc_db_read_mirror_gen(db) : 0;
    bool changed = db && (db != c->rd_db || g != c->rd_gen);
    c->rd_db = db;
    c->rd_gen = g;
    cc_mutex_unlock(&c->db_mu);
    if (changed && c->cs) cc_cs_changed(c->cs);
}

static void tr_worker(void *p) {
    cc_core *c = (cc_core *)p;
    cc_mutex_lock(&c->mu);
    int slot = c->tr_slot_next++;
    cc_mutex_unlock(&c->mu);
    if (slot < 0 || slot >= TR_WORKERS) return;
    for (;;) {
        cc_mutex_lock(&c->mu);
        while (!stop_get(c) && !c->tr_head) cc_cond_wait(&c->tr_cv, &c->mu);
        if (stop_get(c)) {
            cc_mutex_unlock(&c->mu);
            break;
        }
        cmd *m = c->tr_head;
        c->tr_head = m->next;
        if (!c->tr_head) c->tr_tail = NULL;
        c->tr_running[slot] = m;
        cc_mutex_unlock(&c->mu);
        core_ct_run(c, m);
        cc_mutex_lock(&c->mu);
        c->tr_running[slot] = NULL;
        while (c->cancelling > 0) cc_cond_wait(&c->cancel_cv, &c->mu);
        cc_mutex_unlock(&c->mu);
        free_cmd(m);
    }
}

static void cache_worker(void *p) {
    cc_core *c = (cc_core *)p;
    for (;;) {
        cc_mutex_lock(&c->mu);
        while (!stop_get(c) && !c->cache_head) cc_cond_wait(&c->cache_cv, &c->mu);
        if (stop_get(c)) {
            cc_mutex_unlock(&c->mu);
            break;
        }
        cmd *m = c->cache_head;
        c->cache_head = m->next;
        if (!c->cache_head) c->cache_tail = NULL;
        c->cache_running = m;
        cc_mutex_unlock(&c->mu);
        run_view_load(c, m);
        cc_mutex_lock(&c->mu);
        c->cache_running = NULL;
        while (c->cancelling > 0) cc_cond_wait(&c->cancel_cv, &c->mu);
        cc_mutex_unlock(&c->mu);
        free_cmd(m);
    }
}

static void diag_worker(void *p) {
    cc_core *c = (cc_core *)p;
    for (;;) {
        cc_mutex_lock(&c->mu);
        while (!stop_get(c) && !c->diag_head) cc_cond_wait(&c->diag_cv, &c->mu);
        if (stop_get(c)) {
            cc_mutex_unlock(&c->mu);
            break;
        }
        cmd *m = c->diag_head;
        c->diag_head = m->next;
        if (!c->diag_head) c->diag_tail = NULL;
        c->diag_running = m;
        cc_mutex_unlock(&c->mu);
        core_ac_run(c, m);
        cc_mutex_lock(&c->mu);
        c->diag_running = NULL;
        while (c->cancelling > 0) cc_cond_wait(&c->cancel_cv, &c->mu);
        cc_mutex_unlock(&c->mu);
        free_cmd(m);
    }
}

/* 后台低优先级辅助命令：惰性拉回应、共享媒体、在线状态、资料、群资料重载、自动下载等。
 * 主 worker 每次出队优先执行高优先级命令（开房、实时 WS 推送、发消息、翻页、已读、会话同步等），
 * 防止频繁切会话或大量惰性请求堵死核心消息显示路径。 */
static bool is_low_prio_cmd(int kind) {
    switch (kind) {
    case CC_MX_CMD_REACTIONS:
    case CC_MX_CMD_PINS:
    case CC_MX_CMD_FAVS:
    case CC_PF_CMD_MEDIA:
    case CC_PF_CMD_PRESENCE:
    case CC_PF_CMD_USER:
    case CC_PF_CMD_GROUP:
    case CC_PF_CMD_RELOAD:
    case CC_MD_CMD_PEER:
    case CC_CM_CMD_AUTODL:
    case CC_CM_CMD_AUTODL_ROOM:
    case CC_CM_CMD_STATS:
        return true;
    default:
        return false;
    }
}

static void worker(void *p) {
    cc_core *c = (cc_core *)p;
    cc_mutex_lock(&c->mu);
    c->worker_id = cc_thread_self();
    c->worker_id_set = true;
    cc_mutex_unlock(&c->mu);
    for (;;) {
        cc_mutex_lock(&c->mu);
        bool tl_retry = false; /* T081：补拉定时重试到点 */
        for (;;) {
            if (stop_get(c) || c->proxy_dirty) break;
            uint64_t now = c->tl_due ? cc_now_ms() : 0;
            if (c->tl_due && now >= c->tl_due) {
                c->tl_due = 0;
                tl_retry = true;
                break;
            }
            if (c->head) break;
            if (c->tl_due) {
                uint64_t w = c->tl_due - now;
                cc_cond_timedwait(&c->cv, &c->mu, (uint32_t)(w > 60000 ? 60000 : w));
            } else {
                cc_cond_wait(&c->cv, &c->mu);
            }
        }
        if (stop_get(c)) {
            cc_mutex_unlock(&c->mu);
            break;
        }
        if (tl_retry) { /* 排到队尾（不插队），回到循环取命令 */
            cc_mutex_unlock(&c->mu);
            tl_enqueue_raw(c, CC_TL_CMD_CATCHUP, NULL, 0, CC_TL_WHY_RETRY, 0);
            continue;
        }
        if (c->proxy_dirty) { /* 先于之后的命令生效：改完代理再提交的请求一定按新设置走 */
            c->proxy_dirty = false;
            cc_mutex_unlock(&c->mu);
            apply_proxy(c);
            continue;
        }
        cmd *prev = NULL, *pick_prev = NULL, *m = NULL;
        for (cmd *it = c->head; it; prev = it, it = it->next) {
            if (!is_low_prio_cmd(it->kind)) {
                pick_prev = prev;
                m = it;
                break;
            }
        }
        if (!m) {
            pick_prev = NULL;
            m = c->head;
        }
        if (pick_prev) pick_prev->next = m->next;
        else c->head = m->next;
        if (c->tail == m) c->tail = pick_prev;
        m->next = NULL;
        if (m->kind == CC_TL_CMD_WS && c->tl_ws_queued > 0) {
            c->tl_ws_queued--;
            if (c->tl_ws_queued < 128) c->tl_ws_overflow_logged = false;
        }
        c->running = m;
        cc_mutex_unlock(&c->mu);
        uint64_t cmd_t0 = cc_now_ms();

        switch (m->kind) {
        case CMD_HTTP_GET: run_http_get(c, m); break;
        case CMD_WS_ECHO: run_ws_echo(c, m); break;
        case CMD_API_GET: run_api_get(c, m); break;
        case CMD_LOGIN: run_login(c, m); break;
        case CMD_REGISTER: run_register(c, m); break;
        case CMD_ME: run_me(c, m); break;
        case CMD_LOGOUT: run_logout(c, m); break;
        case CMD_END_PASSIVE: run_end_passive(c, m); break;
        case CMD_AGREEMENT: run_agreement(c, m); break;
        case CMD_SESSION_END: run_session_end(c, m); break;
        case CMD_VIEW_LOAD: run_view_load(c, m); break;
        case CMD_ENT: core_ent_run(c, m); break;
        case CMD_QR_REDEEM: run_qr_redeem(c, m); break;
        case CMD_CHATS: core_cs_run(c, m); break;
        default:
            if (m->kind >= CC_TL_CMD_OPEN && m->kind <= 159) core_tl_run(c, m); /* T081 */
            else if (m->kind >= CC_RS_CMD_REPORT && m->kind <= CC_RS_CMD_LAST) core_rs_run(c, m); /* T083 */
            else if (m->kind >= CC_SEND_CMD_FIRST && m->kind <= CC_SEND_CMD_LAST) core_snd_run(c, m); /* T082 */
            else if (m->kind >= CC_RDM_CMD_REDEEM && m->kind <= CC_RDM_CMD_LAST) core_rdm_run(c, m); /* 023 T006 */
            else if (m->kind >= CC_MD_CMD_RECALL && m->kind <= CC_MD_CMD_LAST) core_md_run(c, m); /* T084 */
            else if (m->kind >= CC_PF_CMD_USER && m->kind <= CC_PF_CMD_LAST) core_pf_run(c, m); /* T025/T030 */
            else if (m->kind >= CC_MX_CMD_REACT && m->kind <= CC_MX_CMD_LAST) core_mx_run(c, m); /* T031 */
            else if (m->kind >= CC_AT_CMD_FIRST && m->kind <= CC_AT_CMD_LAST) core_at_run(c, m); /* T032 */
            else if (m->kind >= CC_FR_CMD_FRIENDS && m->kind <= CC_FR_CMD_LAST) core_fr_run(c, m); /* T040 */
            else if (m->kind >= CC_GP_CMD_MY && m->kind <= CC_GP_CMD_LAST) core_gp_run(c, m); /* T041 */
            else if (m->kind >= CC_STK_CMD_MY && m->kind <= CC_STK_CMD_LAST) core_stk_run(c, m); /* T034 */
            else if (m->kind >= CC_US_CMD_LOAD && m->kind <= CC_US_CMD_LAST) core_us_run(c, m); /* T050 */
            else if (m->kind >= CC_CM_CMD_STATS && m->kind <= CC_CM_CMD_LAST) core_cm_run(c, m); /* T050 */
            else if (m->kind >= CC_CT_CMD_POLL_CREATE && m->kind <= CC_CT_CMD_LAST) core_ct_run(c, m); /* T035 */
            else if (m->kind >= CC_AC_CMD_PROFILE && m->kind <= CC_AC_CMD_LAST) core_ac_run(c, m); /* T050 */
            break;
        }
        core_read_mirror_check(c);
        uint64_t cmd_ms = cc_now_ms() - cmd_t0;
        if (cmd_ms >= 3000)
            cc_log(CC_LOG_WARN, "core", "slow worker cmd=%d req=%llu took=%llu ms", m->kind,
                   (unsigned long long)m->req, (unsigned long long)cmd_ms);
        cc_mutex_lock(&c->mu);
        c->running = NULL;
        while (c->cancelling > 0) cc_cond_wait(&c->cancel_cv, &c->mu); /* 令牌可能正被锁外 fire */
        cc_mutex_unlock(&c->mu);
        free_cmd(m);
    }
}

/* ---------------------------------------------------------------- 用户协议同意记录 */

/* <data_dir>/agreement.json：{"<api_base_url>#<语言>":"<指纹>", …}；读不了或格式不对时当作没同意过 */
static void agreement_load(cc_core *c, const char *env) {
    char *data = NULL;
    size_t n = 0;
    if (!c->agreement_path || !env || cc_file_read_all(c->agreement_path, 1 << 20, &data, &n) != 0) return;
    cj_doc *d = cj_read(data, n, NULL);
    cj_val *root = cj_doc_get_root(d);
    size_t el = strlen(env);
    for (size_t i = 0; cj_is_obj(root) && i < cj_obj_size(root); i++) {
        const char *k = cj_get_str(cj_obj_key_at(root, i));
        cj_val *v = cj_obj_val_at(root, i);
        if (!k || strncmp(k, env, el) != 0 || k[el] != '#' || !k[el + 1] || strlen(k + el + 1) >= 8) continue;
        if (!cj_is_str(v) || cj_get_len(v) != 64) continue;
        int ix = agr_slot(c, k + el + 1, 1); /* 启动时只装满为止，其余语言用到时再查文件 */
        if (ix >= 0) snprintf(c->agr[ix].agreed, sizeof c->agr[ix].agreed, "%s", cj_get_str(v));
    }
    cj_doc_free(d);
    free(data);
}

/* 只查文件里本环境某个语言的记录 */
static void agreement_file_lookup(cc_core *c, const char *lang, char out[65]) {
    out[0] = 0;
    char *data = NULL;
    size_t n = 0;
    if (!c->agreement_path || !c->api_base_url) return;
    cc_mutex_lock(&c->agr_io);
    int rc = cc_file_read_all(c->agreement_path, 1 << 20, &data, &n);
    cc_mutex_unlock(&c->agr_io);
    if (rc != 0) return;
    char key[1200];
    snprintf(key, sizeof key, "%s#%s", c->api_base_url, lang);
    cj_doc *d = cj_read(data, n, NULL);
    cj_val *v = cj_obj_get(cj_doc_get_root(d), key);
    if (cj_is_str(v) && cj_get_len(v) == 64) snprintf(out, 65, "%s", cj_get_str(v));
    cj_doc_free(d);
    free(data);
}

static bool is_fingerprint(const char *s) {
    size_t n = 0;
    for (; s[n]; n++)
        if (!((s[n] >= '0' && s[n] <= '9') || (s[n] >= 'a' && s[n] <= 'f'))) return false;
    return n == 64;
}

int cc_agreement_set(cc_core *c, const char *fingerprint, bool agreed) {
    if (!c || (agreed && (!fingerprint || !is_fingerprint(fingerprint)))) return CC_ERR_INVALID;
    cc_mutex_lock(&c->agr_io); /* 快照与写文件在同一把锁里，后写的一定是更新的快照 */
    cc_mutex_lock(&c->mu);
    bool hit = false;
    for (int i = 0; i < c->nagr; i++) {
        if (agreed) { /* 只能同意某个语言最近加载到的那一版 */
            if (strcmp(c->agr[i].shown, fingerprint) == 0) {
                snprintf(c->agr[i].agreed, sizeof c->agr[i].agreed, "%s", fingerprint);
                hit = true;
            }
        } else if (!fingerprint || strcmp(c->agr[i].agreed, fingerprint) == 0) {
            c->agr[i].agreed[0] = 0;
        }
    }
    int nagr = c->nagr;
    char langs[16][8], fps[16][65];
    for (int i = 0; i < nagr; i++) {
        memcpy(langs[i], c->agr[i].lang, sizeof langs[i]);
        memcpy(fps[i], c->agr[i].agreed, sizeof fps[i]);
    }
    cc_mutex_unlock(&c->mu);
    if ((agreed && !hit) || !c->agreement_path || !c->api_base_url) {
        cc_mutex_unlock(&c->agr_io);
        return agreed && !hit ? CC_ERR_INVALID : 0;
    }
    /* 保留其他环境的记录，以及本环境不在内存里的语言（撤回全部时除外）；本环境旧格式（不带语言）的键去掉 */
    const char *env = c->api_base_url;
    size_t el = strlen(env);
    char *data = NULL;
    size_t n = 0;
    cj_doc *d = cc_file_read_all(c->agreement_path, 1 << 20, &data, &n) == 0 ? cj_read(data, n, NULL) : NULL;
    cj_val *root = cj_doc_get_root(d);
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    for (size_t i = 0; cj_is_obj(root) && i < cj_obj_size(root); i++) {
        const char *k = cj_get_str(cj_obj_key_at(root, i));
        cj_val *v = cj_obj_val_at(root, i);
        if (!k || !cj_is_str(v)) continue;
        if (strncmp(k, env, el) == 0 && k[el] == 0) continue;
        if (strncmp(k, env, el) == 0 && k[el] == '#') {
            bool mem = !agreed && !fingerprint;
            for (int i = 0; i < nagr && !mem; i++) mem = strcmp(langs[i], k + el + 1) == 0;
            if (mem || (!agreed && fingerprint && strcmp(cj_get_str(v), fingerprint) == 0)) continue;
        }
        cj_w_key(&w, k);
        cj_w_val(&w, v);
    }
    for (int i = 0; i < nagr; i++) {
        if (!fps[i][0]) continue;
        char key[1200];
        snprintf(key, sizeof key, "%s#%s", env, langs[i]);
        cj_w_key(&w, key);
        cj_w_str(&w, fps[i]);
    }
    cj_w_obj_end(&w);
    cj_doc_free(d);
    free(data);
    size_t len = 0;
    char *json = cj_w_finish(&w, &len);
    int rc = json ? cc_file_write_atomic(c->agreement_path, json, len) : 0;
    cc_mutex_unlock(&c->agr_io);
    if (!json) return CC_ERR_NOMEM;
    free(json);
    return rc == 0 ? 0 : CC_ERR_IO;
}

/* ---------------------------------------------------------------- 公开接口（界面线程） */

static void ws_create(cc_core *c, const cc_config *cfg);
static void core_update_create(cc_core *c, const cc_config *cfg); /* T018，定义在文末 */
static void core_update_destroy(cc_core *c);

cc_core *cc_core_create(const cc_config *cfg) {
    if (!cfg) {
        g_last_error = "缺少配置";
        return NULL;
    }
    cc_core *c = calloc(1, sizeof *c);
    if (!c) {
        g_last_error = "内存不足";
        return NULL;
    }
    /* 本机偏好先读：网络会话按其中的代理设置创建 */
    char *prefs_path = NULL;
    if (cfg->data_dir && *cfg->data_dir) {
        cc_path_mkdirs(cfg->data_dir); /* 失败时偏好只在内存里，写入时返回 CC_ERR_IO */
        size_t dl = strlen(cfg->data_dir);
        bool sep = cfg->data_dir[dl - 1] == '/' || cfg->data_dir[dl - 1] == '\\';
        prefs_path = malloc(dl + 12);
        if (prefs_path) snprintf(prefs_path, dl + 12, "%s%s%s", cfg->data_dir, sep ? "" : PATH_SEP, "prefs.json");
    }
    c->prefs = (!cfg->data_dir || !*cfg->data_dir || prefs_path) ? cc_prefs_open(prefs_path) : NULL;
    free(prefs_path);
    if (!c->prefs) {
        g_last_error = "内存不足";
        free(c);
        return NULL;
    }
    cc_app_prefs ap;
    cc_prefs_read(c->prefs, &ap);
    /* UA：Chatly-macOS/<版本>、Chatly-Windows/<版本>（与 Swift/WPF 版一致；API 与 WebSocket 共用） */
    const char *plat = cfg->platform ? cfg->platform : "";
    const char *uap = strcmp(plat, "macos") == 0 ? "macOS" : strcmp(plat, "windows") == 0 ? "Windows" : "Linux";
    char ua[128];
    snprintf(ua, sizeof ua, "Chatly-%s/%s", uap, cfg->app_version && *cfg->app_version ? cfg->app_version : "0");
    cc_net_config nc = { (cc_proxy_mode)ap.proxy_mode, ap.proxy_host[0] ? ap.proxy_host : NULL, ap.proxy_port, ua };
    char nerr[256];
    c->net = cc_net_create(&nc, nerr, sizeof nerr);
    if (!c->net) {
        g_last_error = "无法创建网络会话";
        cc_prefs_close(c->prefs);
        free(c);
        return NULL;
    }
    if (cfg->api_base_url && *cfg->api_base_url) {
        char build[16] = "";
        if (cfg->build_number > 0) snprintf(build, sizeof build, "%d", cfg->build_number);
        cc_api_config acfg = { cfg->api_base_url, ap.language[0] ? ap.language : cfg->ui_language, cfg->platform,
                               cfg->app_version, build };
        c->api = cc_api_create(c->net, &acfg);
        /* 设备名与 Swift / WPF 版一致；服务端按它在“登录设备”里显示 */
        const char *dn = strcmp(plat, "macos") == 0 ? "Mac" : strcmp(plat, "windows") == 0 ? "Windows" : "Linux";
        c->auth = c->api ? cc_auth_create(c->api, dn, plat, on_session_end, c) : NULL;
        cc_auth_set_end_ex(c->auth, session_end_ex);
        if (!c->api || !c->auth) {
            cc_api_destroy(c->api);
            g_last_error = "内存不足";
            cc_net_destroy(c->net);
            cc_prefs_close(c->prefs);
            free(c);
            return NULL;
        }
    }
    c->net_mode = ap.proxy_mode;
    if (ap.proxy_mode == CC_PROXY_MODE_MANUAL) {
        c->net_port = ap.proxy_port;
        snprintf(c->net_host, sizeof c->net_host, "%s", ap.proxy_host);
    }
    if (cfg->data_dir && *cfg->data_dir && cfg->api_base_url && *cfg->api_base_url) {
        size_t dl = strlen(cfg->data_dir);
        bool sep = cfg->data_dir[dl - 1] == '/' || cfg->data_dir[dl - 1] == '\\';
        c->agreement_path = malloc(dl + 18);
        if (c->agreement_path)
            snprintf(c->agreement_path, dl + 18, "%s%s%s", cfg->data_dir, sep ? "" : PATH_SEP, "agreement.json");
        agreement_load(c, cfg->api_base_url);
    }
    c->remember = cc_remember_open(cfg->data_dir, cfg->api_base_url);
    c->ui_language = dup_str(cfg->ui_language);
    c->cfg = *cfg;
    /* 只保留后续要用的字符串副本；其余字段留到对应模块接入时再复制 */
    c->api_base_url = dup_str(cfg->api_base_url);
    c->ws_url = dup_str(cfg->ws_url);
    c->cfg.api_base_url = c->api_base_url;
    c->cfg.ws_url = c->ws_url;
    ws_create(c, cfg); /* 失败时 c->ws 为 NULL，cc_ws_start 返回 CC_ERR_NOMEM */
    c->cfg.data_dir = c->cfg.platform = c->cfg.app_version = c->cfg.edition = c->cfg.ui_language = NULL;
    cc_mutex_init(&c->mu);
    cc_mutex_init(&c->agr_io);
    cc_cond_init(&c->cv);
    cc_cond_init(&c->tr_cv);
    cc_cond_init(&c->cache_cv);
    cc_cond_init(&c->diag_cv);
    cc_cond_init(&c->cancel_cv);
    cc_mutex_init(&c->db_mu); /* 后台线程一启动就可能登录并 attach：先初始化 */
    cc_cond_init(&c->db_cv);
    cc_mutex_init(&c->tlrooms_mu);
    c->end_spare = calloc(1, sizeof *c->end_spare);
    c->data_dir = dup_str(cfg->data_dir && *cfg->data_dir ? cfg->data_dir : NULL);
    if (cc_thread_start(&c->thread, worker, c) != 0) {
        g_last_error = "无法启动后台线程";
        free(c->end_spare);
        cc_cond_destroy(&c->db_cv);
        cc_mutex_destroy(&c->db_mu);
        cc_mutex_destroy(&c->tlrooms_mu);
        free(c->data_dir);
        cc_cond_destroy(&c->cancel_cv);
        cc_cond_destroy(&c->diag_cv);
        cc_cond_destroy(&c->cache_cv);
        cc_cond_destroy(&c->tr_cv);
        cc_cond_destroy(&c->cv);
        cc_mutex_destroy(&c->mu);
        cc_mutex_destroy(&c->agr_io);
        free(c->api_base_url);
        free(c->ws_url);
        free(c->ui_language);
        free(c->agreement_path);
        cc_wss_destroy(c->ws);
        cc_wss_destroy(c->ws_qr);
        cc_auth_destroy(c->auth);
        cc_api_destroy(c->api);
        cc_net_destroy(c->net);
        cc_prefs_close(c->prefs);
        free(c);
        return NULL;
    }
    core_ent_create(c, cfg); /* T017：失败时 c->ent 为 NULL，受控功能一律关闭 */
    core_update_create(c, cfg);
    core_cs_create(c); /* T080 */
    {
        cc_asr_host ah = { 0 };
        ah.ctx = c;
        ah.net = c->net;
        ah.api = c->api;
        ah.data_dir = c->data_dir;
        ah.api_base_url = c->api_base_url;
        ah.next_req = core_asr_next_req;
        ah.emit = core_asr_emit;
        c->asr = cc_asr_eng_new(&ah);
    }
    core_typing_create(c, &ap); /* D14 */
    core_img_create(c); /* T092 */
    core_rs_create(c); /* T083 */
    core_snd_create(c); /* T082 */
    core_md_create(c); /* T084 */
    core_pf_create(c); /* T025/T030 */
    core_mx_create(c); /* T031 */
    core_at_create(c); /* T032 */
    core_fr_create(c); /* T040 */
    core_gp_create(c); /* T041 */
    core_stk_create(c); /* T034 */
    core_us_create(c);  /* T050 */
    core_ct_create(c);  /* T035 */
    core_ac_create(c, cfg); /* T050 */
    if (c->ct) {
        for (int i = 0; i < TR_WORKERS; i++) {
            if (cc_thread_start(&c->tr_threads[c->tr_nthreads], tr_worker, c) == 0) c->tr_nthreads++;
            else break;
        }
        if (c->tr_nthreads < TR_WORKERS)
            cc_log(CC_LOG_WARN, "core", "translation workers started=%d/%d", c->tr_nthreads, TR_WORKERS);
    }
    if (cc_thread_start(&c->cache_thread, cache_worker, c) == 0) c->cache_started = true;
    else cc_log(CC_LOG_WARN, "core", "cache worker start failed, falling back to main worker");
    if (c->ac) {
        if (cc_thread_start(&c->diag_thread, diag_worker, c) == 0) c->diag_started = true;
        else cc_log(CC_LOG_WARN, "core", "diag worker start failed, falling back to main worker");
    }
    return c;
}

void cc_core_destroy(cc_core *c) {
    if (!c) return;
    cc_mutex_lock(&c->mu);
#if defined(__GNUC__) || defined(__clang__)
    __atomic_store_n(&c->stop, 1, __ATOMIC_RELEASE);
#else
    c->stop = 1;
#endif
    cc_cond_broadcast(&c->cv);
    cc_cond_broadcast(&c->tr_cv);
    cc_cond_broadcast(&c->cache_cv);
    cc_cond_broadcast(&c->diag_cv);
    cc_mutex_unlock(&c->mu);
    cc_net_abort_all(c->net); /* 进行中的请求与连接立即结束，后台线程才能尽快退出 */
    cc_thread_join(&c->thread);
    for (int i = 0; i < c->tr_nthreads; i++) cc_thread_join(&c->tr_threads[i]);
    if (c->cache_started) cc_thread_join(&c->cache_thread);
    if (c->diag_started) cc_thread_join(&c->diag_thread);
    cc_send_stop(c->snd);      /* T082：发送线程用 net 与 auth，须在它们之前停（它排的 DONE 命令随队列释放） */
    core_img_detach(c, false); /* T092：图片线程用 net 与 auth，须在它们之前停 */
    cc_at_stop(c->at);         /* T032：附件线程同上（它排的命令随队列释放） */
    cc_img_free(c->img);
    c->img = NULL;
    cc_cs_shutdown(c->cs); /* T080：先停发布线程（它用 hub）；对象留到 WS 线程结束后再释放 */
    cc_snap_hub_free(c->snap); /* T079：界面仍持有的快照照常有效 */
    cc_qrl_destroy(c->qrl); /* 后台线程已结束（兑换不再进行）；须在 auth、api 与 net 之前（T074） */
    cc_wss_destroy(c->ws); /* 网络已放弃：会话线程很快结束；须在 auth 与 net 之前，也须在更新模块之前（WS 426 会调它） */
    cc_wss_destroy(c->ws_qr);
    cc_typing_free(c->typing); /* D14：定时线程会调 cc_cs_changed，须在 cs 释放之前；WS 线程已结束 */
    c->typing = NULL;
    cc_cs_free(c->cs); /* T080：WS 线程已结束，不会再排事件 */
    c->cs = NULL;
    core_tl_free(c); /* T081：后台线程与 WS 会话线程都已结束 */
    cc_send_free(c->snd); /* T082 */
    c->snd = NULL;
    core_update_destroy(c); /* 网络已放弃：更新线程很快结束；须在 api 与 net 之前 */
    core_ent_destroy(c); /* T017：WS 线程已结束；停定时线程（它排的命令在下面随队列释放） */
    core_rs_destroy(c); /* T083：同上 */
    core_md_destroy(c); /* T084：后台线程与 WS 线程都已结束 */
    cc_pf_free(c->pf); /* T025/T030：同上 */
    c->pf = NULL;
    cc_mx_free(c->mx); /* T031：同上 */
    c->mx = NULL;
    cc_at_free(c->at); /* T032：线程已停 */
    c->at = NULL;
    cc_fr_free(c->fr); /* T040：后台线程与 WS 线程都已结束 */
    c->fr = NULL;
    cc_gp_free(c->gp); /* T041：同上 */
    c->gp = NULL;
    cc_stk_free(c->stk); /* T034：同上 */
    c->stk = NULL;
    cc_us_free(c->us); /* T050：同上 */
    cc_ct_free(c->ct); /* T035：没有线程与状态 */
    cc_ac_free(c->ac); /* T050：同上 */
    cc_asr_eng_free(c->asr);
    c->asr = NULL;
    c->us = NULL;
    cc_db_close(c->db); /* 等账号数据的排队写入落盘 */
    c->db = NULL;
    cc_cond_destroy(&c->db_cv);
    cc_mutex_destroy(&c->db_mu);
    cc_mutex_destroy(&c->tlrooms_mu);
    free(c->data_dir);
    free(c->db_account);
    cc_auth_destroy(c->auth); /* 清空内存里的令牌 */
    cc_api_destroy(c->api);
    cc_net_destroy(c->net);
    cc_prefs_close(c->prefs);
    cc_remember_close(c->remember);
    for (cmd *m = c->head; m;) {
        cmd *next = m->next;
        free_cmd(m);
        m = next;
    }
    for (cmd *m = c->tr_head; m;) {
        cmd *next = m->next;
        free_cmd(m);
        m = next;
    }
    for (cmd *m = c->cache_head; m;) {
        cmd *next = m->next;
        free_cmd(m);
        m = next;
    }
    for (cmd *m = c->diag_head; m;) {
        cmd *next = m->next;
        free_cmd(m);
        m = next;
    }
    free(c->end_spare);
    free_nodes(c->ev_head);
    free_nodes(c->polled_nodes);
    free(c->polled);
    cc_cond_destroy(&c->cancel_cv);
    cc_cond_destroy(&c->diag_cv);
    cc_cond_destroy(&c->cache_cv);
    cc_cond_destroy(&c->tr_cv);
    cc_cond_destroy(&c->cv);
    cc_mutex_destroy(&c->mu);
    cc_mutex_destroy(&c->agr_io);
    free(c->api_base_url);
    free(c->ws_url);
    free(c->ui_language);
    free(c->agreement_path);
    free(c);
}

size_t cc_events_poll(cc_core *c, const cc_event **out) {
    free_nodes(c->polled_nodes);
    c->polled_nodes = NULL;
    free(c->polled);
    c->polled = NULL;
    *out = NULL;

    cc_mutex_lock(&c->mu);
    ev_node *list = c->ev_head;
    c->ev_head = c->ev_tail = NULL;
    c->ws_queued = 0;
    c->ws_overflow = 0;
    cc_mutex_unlock(&c->mu);
    if (!list) return 0;

    size_t n = 0;
    for (ev_node *e = list; e; e = e->next) n++;
    c->polled = malloc(n * sizeof *c->polled);
    if (!c->polled) {
        free_nodes(list);
        return 0;
    }
    size_t i = 0;
    for (ev_node *e = list; e; e = e->next) c->polled[i++] = e->ev;
    c->polled_nodes = list;
    *out = c->polled;
    return n;
}

static cc_req submit3(cc_core *c, int kind, const char *a, const char *b, const char *x) {
    cmd *m = calloc(1, sizeof *m);
    if (!m) return 0;
    m->kind = kind;
    m->a = dup_str(a);
    m->b = dup_str(b);
    m->c = dup_str(x);
    m->cancel = cc_net_cancel_new();
    if ((a && !m->a) || (b && !m->b) || (x && !m->c) || !m->cancel) {
        free_cmd(m);
        return 0;
    }
    cc_mutex_lock(&c->mu);
    cc_req req = m->req = ++c->next_req;
    if (kind == CMD_VIEW_LOAD && a != NULL && c->cache_started) {
        if (c->cache_tail) c->cache_tail->next = m;
        else c->cache_head = m;
        c->cache_tail = m;
        cc_cond_signal(&c->cache_cv);
    } else {
        if (c->tail) c->tail->next = m;
        else c->head = m;
        c->tail = m;
        cc_cond_signal(&c->cv);
    }
    cc_mutex_unlock(&c->mu);
    return req; /* 解锁后 m 可能已被后台线程执行并释放，不能再读 */
}

static cc_req submit(cc_core *c, int kind, const char *a, const char *b) { return submit3(c, kind, a, b, NULL); }

void cc_session_get(cc_core *c, cc_session_info *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (c) cc_auth_get(c->auth, out);
}

cc_req cc_auth_login(cc_core *c, const char *account, const char *password) {
    if (!c || !account || !password) return 0;
    return submit(c, CMD_LOGIN, account, password);
}

cc_req cc_auth_register(cc_core *c, const char *account, const char *password, const char *nickname) {
    if (!c || !account || !password) return 0;
    return submit3(c, CMD_REGISTER, account, password, nickname ? nickname : "");
}

cc_req cc_auth_me(cc_core *c) { return c ? submit(c, CMD_ME, NULL, NULL) : 0; }
cc_req cc_auth_logout(cc_core *c) {
    if (!c) return 0;
    /* 入队前就标记：排在退出前面的命令（后台线程上直接收尾）或别的线程这时遇到刷新被拒，都不再推 CC_EV_SESSION_ENDED */
    cc_typing_stop(c->typing, NULL); /* D14：退出登录前先收尾（连接随后关闭，尽力而为） */
    cc_auth_mark_logout(c->auth, true);
    cc_req r = submit(c, CMD_LOGOUT, NULL, NULL);
    if (!r) cc_auth_mark_logout(c->auth, false);
    return r;
}

cc_req cc_auth_end_passive(cc_core *c, int reason) {
    if (!c || !c->auth || reason < CC_SESSION_REVOKED || reason > CC_SESSION_KICKED) return 0;
    uint64_t sess = 0;
    if (!cc_auth_logged_in(c->auth, &sess)) return 0;
    cmd *m = calloc(1, sizeof *m);
    if (!m) return 0;
    m->kind = CMD_END_PASSIVE;
    m->code = reason;
    m->sess = sess;
    m->cancel = cc_net_cancel_new();
    if (!m->cancel) {
        free_cmd(m);
        return 0;
    }
    cc_mutex_lock(&c->mu);
    cc_req req = m->req = ++c->next_req;
    if (c->tail) c->tail->next = m;
    else c->head = m;
    c->tail = m;
    cc_cond_signal(&c->cv);
    cc_mutex_unlock(&c->mu);
    return req;
}
cc_req cc_agreement_load(cc_core *c) { return c ? submit(c, CMD_AGREEMENT, NULL, NULL) : 0; }

cc_req cc_diag_http_get(cc_core *c, const char *url) {
    if (!c || !url || !*url) return 0;
    return submit(c, CMD_HTTP_GET, url, NULL);
}

cc_req cc_diag_api_get(cc_core *c, const char *path, const char *bearer) {
    if (!c || !path || path[0] != '/') return 0;
    return submit(c, CMD_API_GET, path, bearer);
}

/* 排队中被 cc_cancel 摘下的命令：入队时就改了状态的（乐观结果、标记、合并槽）在这里按命令号段登记撤销函数，
 * 返回 true 表示它自己推了终态，否则由 cc_cancel 推 CANCELLED。新增“入队即改状态”的命令必须登记，不在 cc_cancel 里
 * 逐个加判断。逐条核对过（2026-12-08）：其余命令入队时不改状态（贴纸包增删、群与好友操作、通知重置、隐私例外都在
 * 执行时才改），不需要登记。 */
static bool qc_logout(cc_core *c, cmd *m) {
    (void)m;
    cc_auth_mark_logout(c->auth, false); /* 退出没执行：撤掉它入队时记的手动退出标记（期间压下的被动结束随之补报） */
    return false;
}
static bool qc_chats(cc_core *c, cmd *m) {
    core_cs_cancelled(c, m); /* T080：撤掉排队中操作的乐观结果 */
    return false;
}
static bool qc_tl(cc_core *c, cmd *m) {
    core_tl_cancelled(c, m); /* T081：清翻页合并槽 */
    return false;
}
static bool qc_rdm(cc_core *c, cmd *m) {
    core_rdm_cancelled(c, m->req); /* 023 T006：兑换模块自己推终态 */
    return true;
}
static bool qc_us(cc_core *c, cmd *m) {
    core_us_cancelled(c, m); /* T050：回滚这次修改的乐观值 */
    return false;
}

static const struct {
    int first, last;
    bool (*fn)(cc_core *c, cmd *m);
} k_queued_cancel[] = {
    { CMD_LOGOUT, CMD_LOGOUT, qc_logout },
    { CMD_CHATS, CMD_CHATS, qc_chats },
    { CC_TL_CMD_OPEN, 159, qc_tl },
    { CC_RDM_CMD_REDEEM, CC_RDM_CMD_LAST, qc_rdm },
    { CC_US_CMD_PATCH, CC_US_CMD_PATCH, qc_us },
};

static void queued_cancelled(cc_core *c, cmd *m) {
    bool pushed = false;
    for (size_t i = 0; i < sizeof k_queued_cancel / sizeof k_queued_cancel[0]; i++)
        if (m->kind >= k_queued_cancel[i].first && m->kind <= k_queued_cancel[i].last) pushed |= k_queued_cancel[i].fn(c, m);
    if (!pushed) push_cancelled(c, m->req);
}

bool cc_cancel(cc_core *c, cc_req req) {
    if (!c || !req) return false;
    cmd *hit = NULL;
    bool found = false;
    cc_mutex_lock(&c->mu);
    for (cmd **pp = &c->head, *prev = NULL; *pp; prev = *pp, pp = &(*pp)->next) {
        if ((*pp)->req != req) continue;
        hit = *pp;
        *pp = hit->next;
        if (c->tail == hit) c->tail = prev;
        break;
    }
    if (!hit) {
        for (cmd **pp = &c->tr_head, *prev = NULL; *pp; prev = *pp, pp = &(*pp)->next) {
            if ((*pp)->req != req) continue;
            hit = *pp;
            *pp = hit->next;
            if (c->tr_tail == hit) c->tr_tail = prev;
            break;
        }
    }
    if (!hit) {
        for (cmd **pp = &c->cache_head, *prev = NULL; *pp; prev = *pp, pp = &(*pp)->next) {
            if ((*pp)->req != req) continue;
            hit = *pp;
            *pp = hit->next;
            if (c->cache_tail == hit) c->cache_tail = prev;
            break;
        }
    }
    cc_net_cancel *tok = NULL;
    if (hit) {
        found = true;
    } else if (c->running && c->running->req == req && c->running->kind != CMD_WS_ECHO) {
        /* 正在执行：锁外 fire（Windows 关句柄可能稍慢，不能挡住核心锁）；命令在 cancelling 归零前不会被释放。
         * WS 诊断不支持中途取消，返回 false */
        tok = c->running->cancel;
        c->cancelling++;
        found = true;
    } else if (c->cache_running && c->cache_running->req == req) {
        tok = c->cache_running->cancel;
        c->cancelling++;
        found = true;
    } else {
        for (int i = 0; i < c->tr_nthreads; i++) {
            if (c->tr_running[i] && c->tr_running[i]->req == req) {
                tok = c->tr_running[i]->cancel;
                c->cancelling++;
                found = true;
                break;
            }
        }
    }
    cc_mutex_unlock(&c->mu);
    if (tok) {
        cc_net_cancel_fire(tok);
        cc_mutex_lock(&c->mu);
        if (--c->cancelling == 0) cc_cond_broadcast(&c->cancel_cv);
        cc_mutex_unlock(&c->mu);
    }
    if (hit) {
        queued_cancelled(c, hit);
        free_cmd(hit);
    }
    if (!hit && c->snd && cc_send_cancel(c->snd, req)) found = true; /* T082：已交给发送线程的发送 */
    if (!hit && !found && c->at && cc_at_cancel(c->at, req)) found = true; /* T032：上传与下载 */
    return found;
}

cc_req cc_diag_ws_echo(cc_core *c, const char *url, const char *text) {
    if (!c || !url || !*url) return 0;
    return submit(c, CMD_WS_ECHO, url, text);
}

/* ---------------------------------------------------------------- 本机偏好 */

void cc_prefs_get(cc_core *c, cc_app_prefs *out) {
    if (!out) return;
    if (!c) {
        cc_prefs_defaults(out);
        return;
    }
    cc_prefs_read(c->prefs, out);
}

int cc_prefs_set(cc_core *c, const cc_app_prefs *in) {
    if (!c) return CC_ERR_INVALID;
    uint32_t changed = 0;
    int rc = cc_prefs_write(c->prefs, in, &changed);
    if (changed & CC_PREF_LANGUAGE) {
        cc_mutex_lock(&c->mu);
        bool locked = c->lang_set[0] != 0; /* 界面用 cc_core_set_language 接管了请求头语言：由它决定 */
        cc_mutex_unlock(&c->mu);
        cc_app_prefs now;
        cc_prefs_read(c->prefs, &now);
        if (!locked) cc_api_set_language(c->api, now.language[0] ? now.language : c->ui_language);
    }
    if (changed & CC_PREF_PROXY) { /* 交给后台线程在下一条命令之前应用（T071） */
        cc_mutex_lock(&c->mu);
        c->proxy_dirty = true;
        cc_cond_broadcast(&c->cv);
        cc_mutex_unlock(&c->mu);
    }
    if (changed & CC_PREF_TYPING_STATUS) cc_typing_set_enabled(c->typing, in->typing_status); /* D14：关闭时补发 false */
    if (changed) push_event(c, CC_EV_PREFS_CHANGED, 0, (int32_t)changed, NULL, NULL);
    return rc;
}

int cc_core_set_language(cc_core *c, const char *tag) {
    if (!c || !tag || !*tag || strlen(tag) >= sizeof c->lang_set) return CC_ERR_INVALID;
    for (const char *p = tag; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '_'))
            return CC_ERR_INVALID;
    cc_mutex_lock(&c->mu);
    snprintf(c->lang_set, sizeof c->lang_set, "%s", tag);
    cc_mutex_unlock(&c->mu);
    cc_api_set_language(c->api, tag);
    return 0;
}

int cc_prefs_peek(const char *data_dir, cc_app_prefs *out) {
    if (!out) return CC_ERR_INVALID;
    cc_prefs_defaults(out);
    if (!data_dir || !*data_dir) return CC_ERR_INVALID;
    size_t dl = strlen(data_dir);
    bool sep = data_dir[dl - 1] == '/' || data_dir[dl - 1] == '\\';
    char *path = malloc(dl + 12);
    if (!path) return CC_ERR_NOMEM;
    snprintf(path, dl + 12, "%s%s%s", data_dir, sep ? "" : PATH_SEP, "prefs.json");
    int rc = cc_prefs_read_file(path, out);
    free(path);
    return rc;
}

/* ---------------------------------------------------------------- 记住账号与记住密码（T075） */

size_t cc_remembered_list(cc_core *c, cc_remembered_account *out, size_t cap) {
    return c ? cc_remember_accounts(c->remember, out, cap) : 0;
}

int cc_remembered_record(cc_core *c, const char *account, const char *display_name, const char *avatar_url) {
    if (!c) return CC_ERR_INVALID;
    return c->remember ? cc_remember_record(c->remember, account, display_name, avatar_url, 0) : CC_ERR_NOMEM;
}

int cc_remembered_forget(cc_core *c, const char *account) {
    if (!c) return CC_ERR_INVALID;
    return c->remember ? cc_remember_forget(c->remember, account) : CC_ERR_NOMEM;
}

int cc_remember_password_pref(cc_core *c) { return c ? cc_remember_pref(c->remember) : -1; }

int cc_remember_password_set_pref(cc_core *c, bool remember) {
    if (!c) return CC_ERR_INVALID;
    return c->remember ? cc_remember_set_pref(c->remember, remember) : CC_ERR_NOMEM;
}

bool cc_remembered_password_has(cc_core *c, const char *account) {
    return c && cc_remember_has_password(c->remember, account);
}

bool cc_remembered_password_get(cc_core *c, const char *account, char *out, size_t cap) {
    if (out && cap) out[0] = 0;
    return c && cc_remember_get_password(c->remember, account, out, cap);
}

int cc_remembered_password_save(cc_core *c, const char *account, const char *password) {
    if (!c) return CC_ERR_INVALID;
    return c->remember ? cc_remember_save_password(c->remember, account, password) : CC_ERR_NOMEM;
}

int cc_remembered_password_clear(cc_core *c, const char *account) {
    if (!c) return CC_ERR_INVALID;
    return c->remember ? cc_remember_clear_password(c->remember, account) : CC_ERR_NOMEM;
}

/* ---------------------------------------------------------------- 账号本地数据（T078） */

/* 登录成功后（后台线程）：打开该账号的数据。
 *   - 同一账号再次登录且已打开：沿用。
 *   - 已打开的是别的账号（A 没退出就登录了 B）或拿不到用户 ID：先按 A 的会话被动结束处理（core_db_detach(false)：
 *     删 A 的草稿、保留 A 的缓存），与 A 的令牌失效后被动结束一致——A 没有手动退出，不清它的缓存。
 * 打不开（另一个实例占用、更新版本的数据、磁盘错误）只记日志，登录照常，本地数据接口返回 CC_ERR_CLOSED；
 * 仍记下账号，手动退出时按目录尽力清理。 */
static void core_db_attach(cc_core *c, const char *user_id) {
    if (!c->data_dir) return;
    bool have = user_id && *user_id;
    cc_mutex_lock(&c->db_mu);
    bool same = have && c->db && c->db_account && strcmp(c->db_account, user_id) == 0;
    cc_mutex_unlock(&c->db_mu);
    if (same) return;
    core_db_detach(c, false);
    if (!have) {
        cc_log(CC_LOG_WARN, "db", "login without user id, account data closed");
        return;
    }
    char *acct = dup_str(user_id);
    cc_db *db = NULL;
    int rc = cc_db_open(c->data_dir, user_id, &db);
    if (rc != 0) cc_log(CC_LOG_ERROR, "db", "open account data failed rc=%d", rc);
    cc_mutex_lock(&c->db_mu);
    c->db = db;
    c->db_account = acct;
    c->db_epoch++;
    cc_mutex_unlock(&c->db_mu);
    cc_send_on_login(c->snd); /* T082：从待发索引恢复待发行（之后 core_cs_on_login 载入缓存列表时按它装配 last_delivery） */
    if (db && c->at) cc_at_restore(c->at, db, cs_h_session(c, NULL, 0)); /* 上次没传完的上传待发行恢复为 FAILED */
    if (db && c->fr) cc_fr_on_login(c->fr, cs_h_session(c, NULL, 0)); /* T040：先载入好友列表缓存 */
    if (db && c->stk) cc_stk_on_login(c->stk, cs_h_session(c, NULL, 0)); /* T034：先载入我的贴纸包缓存 */
    if (db && c->us) cc_us_on_login(c->us, cs_h_session(c, NULL, 0));   /* T050：先载入用户设置缓存 */
}

/* 退出（manual_logout）或会话被动结束：删草稿（与 iOS ChatDraftStore 一致）；手动退出还删会话、消息、待发与翻译缓存
 * （与 macOS clearLocalStateAfterLogout 一致）。偏好保留。账号数据没打开（打开失败）时，手动退出按账号目录尽力删缓存
 * 与草稿文件（cc_db_wipe_account_caches，不打开 db、不碰偏好）。
 *
 * 线程约束：attach / detach 只在核心后台线程上调用，c->db 只在这里替换；其他线程（公共接口）持 db_mu 使用 c->db，
 * 用完才放锁。cc_auth 的会话结束回调在发起刷新的线程上同步调用：后台线程（命令里的 cc_auth_call），也可能是
 * WebSocket 会话线程（ws_session.c 的 cc_auth_recover_token）。回调（session_end_ex）在后台线程上直接收尾，
 * 在其他线程上只停 WS，收尾（core_db_detach、推 CC_EV_SESSION_ENDED）投成内部命令排到后台线程队尾，执行时核对
 * 会话代次：之后又登录了或已被手动退出取代就丢弃，不摘新登录的 db、不删新会话的草稿、不推过期事件。
 * 后台线程上不要把 c->db 复制到局部变量后再调 cc_auth_call 等可能结束会话的调用：后台线程上的会话结束回调
 * 会同步走到这里关闭并释放该 db，局部指针随即悬空。需要时调用后重新持锁读取 c->db。 */
static void core_db_detach(cc_core *c, bool manual_logout) {
    /* 先取消旧账号排队与在途的翻译请求，避免 30s 慢请求占满 TR_WORKERS 阻塞新账号 */
    cc_net_cancel *tr_toks[TR_WORKERS];
    int tr_ntoks = 0;
    cc_mutex_lock(&c->mu);
    cmd *tr_drop = c->tr_head;
    c->tr_head = c->tr_tail = NULL;
    cmd *cache_drop = c->cache_head;
    c->cache_head = c->cache_tail = NULL;
    cmd *diag_drop = c->diag_head;
    c->diag_head = c->diag_tail = NULL;
    for (int i = 0; i < c->tr_nthreads && tr_ntoks < TR_WORKERS; i++) {
        if (c->tr_running[i] && c->tr_running[i]->cancel) {
            tr_toks[tr_ntoks++] = c->tr_running[i]->cancel;
            c->cancelling++;
        }
    }
    cc_net_cancel *diag_tok = NULL;
    if (c->diag_running && c->diag_running->cancel) {
        diag_tok = c->diag_running->cancel;
        c->cancelling++;
    }
    cc_mutex_unlock(&c->mu);
    if (tr_ntoks > 0 || diag_tok) {
        for (int i = 0; i < tr_ntoks; i++) cc_net_cancel_fire(tr_toks[i]);
        if (diag_tok) cc_net_cancel_fire(diag_tok);
        cc_mutex_lock(&c->mu);
        c->cancelling -= tr_ntoks + (diag_tok ? 1 : 0);
        if (c->cancelling == 0) cc_cond_broadcast(&c->cancel_cv);
        cc_mutex_unlock(&c->mu);
    }
    while (tr_drop) {
        cmd *nx = tr_drop->next;
        queued_cancelled(c, tr_drop);
        free_cmd(tr_drop);
        tr_drop = nx;
    }
    while (cache_drop) {
        cmd *nx = cache_drop->next;
        queued_cancelled(c, cache_drop);
        free_cmd(cache_drop);
        cache_drop = nx;
    }
    while (diag_drop) {
        cmd *nx = diag_drop->next;
        free_cmd(diag_drop);
        diag_drop = nx;
    }
    core_img_detach(c, manual_logout); /* T092：取消图片请求并等它们停下；手动退出删图片缓存 */
    cc_typing_reset(c->typing); /* D14：丢掉他人的输入状态与本人的上报状态（连接随会话结束） */
    core_cs_reset(c); /* T080：先丢会话列表模型（须在撤下快照之前：发布线程不会再把旧账号的列表放回去） */
    cc_snap_hub_reset(core_snap(c, false)); /* T079：撤下上一账号的视图快照 */
    core_tl_reset(c);                       /* T081：关闭全部时间线（进行中的请求结果作废） */
    cc_rs_reset(c->rs);                     /* T083：丢掉已读上报与对方水位 */
    cc_send_reset(c->snd);                  /* T082：丢掉内存里的待发行（进行中的发送结果作废，db 里的留给该账号下次登录） */
    core_md_reset(c);                       /* T084：丢掉 peer-events 与已应用的截断点 */
    cc_pf_reset(c->pf);                     /* T025/T030：丢掉资料、在线状态与群成员缓存 */
    cc_mx_reset(c->mx);                     /* T031：丢掉回应、置顶列表与收藏状态缓存 */
    cc_at_reset(c->at);                     /* T032：作废上传待发行与进行中的下载，删续传 .part */
    cc_fr_reset(c->fr);                     /* T040：丢掉好友、申请、黑名单与二维码缓存 */
    cc_gp_reset(c->gp, cc_auth_session_id(c->auth)); /* T041：丢掉我的群与收到的群邀请；旧会话不能再认主 */
    cc_stk_reset(c->stk);                   /* T034：丢掉我的贴纸包 */
    cc_us_reset(c->us);                     /* T050：丢掉用户设置与在途的乐观值 */
    cc_mutex_lock(&c->db_mu);
    cc_db *db = c->db;
    char *acct = c->db_account;
    c->db = NULL;
    c->db_account = NULL;
    c->db_epoch++;
    while (c->db_users > 0) cc_cond_wait(&c->db_cv, &c->db_mu);
    cc_mutex_unlock(&c->db_mu);
    if (!db) {
        if (manual_logout && acct) {
            int rc = cc_db_wipe_account_caches(c->data_dir, acct);
            if (rc != 0) cc_log(CC_LOG_WARN, "db", "wipe account caches without db rc=%d", rc);
            core_img_wipe_account(c, acct); /* T092：图片缓存不在 db 清单里，单独按目录删 */
        }
        free(acct);
        return;
    }
    free(acct);
    if (manual_logout) {
        /* 清不掉（例如 Windows 上文件被占用）时 db 已在账号目录留下标记：关闭时再试，下次打开该账号先清再用 */
        int crc = cc_db_clear_caches(db);
        if (crc != 0) cc_log(CC_LOG_WARN, "db", "clear caches on logout rc=%d, will retry", crc);
    }
    cc_db_drafts_clear(db);
    int rc = cc_db_flush(db);
    if (rc != 0) cc_log(CC_LOG_WARN, "db", "flush on detach rc=%d", rc);
    cc_db_close(db);
}


int cc_user_prefs_get(cc_core *c, cc_user_prefs *out) {
    if (!out) return CC_ERR_INVALID;
    memset(out, 0, sizeof *out);
    if (!c) return CC_ERR_INVALID;
    cc_mutex_lock(&c->db_mu);
    int rc = CC_ERR_CLOSED;
    if (c->db) {
        cc_db_user_prefs_get(c->db, &out->auto_translate, out->translate_lang);
        rc = 0;
    }
    cc_mutex_unlock(&c->db_mu);
    return rc;
}

int cc_user_prefs_set(cc_core *c, const cc_user_prefs *in) {
    if (!c || !in || !memchr(in->translate_lang, 0, sizeof in->translate_lang)) return CC_ERR_INVALID;
    bool changed = false;
    cc_mutex_lock(&c->db_mu);
    int rc = c->db ? cc_db_user_prefs_set(c->db, in->auto_translate, in->translate_lang, &changed) : CC_ERR_CLOSED;
    cc_mutex_unlock(&c->db_mu);
    if (changed) push_event(c, CC_EV_USER_PREFS_CHANGED, 0, (int32_t)CC_USER_PREF_TRANSLATE, NULL, NULL);
    return rc;
}

int cc_chat_state_get(cc_core *c, const char *room_id, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    if (!c || !room_id || !buf || !cap) return CC_ERR_INVALID;
    cc_mutex_lock(&c->db_mu);
    char *s = c->db ? cc_db_chat_state_get(c->db, room_id) : NULL;
    int rc = c->db ? 0 : CC_ERR_CLOSED;
    cc_mutex_unlock(&c->db_mu);
    if (s) {
        size_t n = strlen(s);
        if (n < cap) {
            memcpy(buf, s, n + 1);
            rc = (int)n;
        } else {
            rc = CC_ERR_TOO_BIG;
        }
        free(s);
    }
    return rc;
}

int cc_chat_state_set(cc_core *c, const char *room_id, const char *json) {
    if (!c || !room_id) return CC_ERR_INVALID;
    bool changed = false;
    cc_mutex_lock(&c->db_mu);
    int rc = c->db ? cc_db_chat_state_set(c->db, room_id, json, &changed) : CC_ERR_CLOSED;
    cc_mutex_unlock(&c->db_mu);
    if (changed) push_event(c, CC_EV_USER_PREFS_CHANGED, 0, (int32_t)CC_USER_PREF_CHAT_STATE, dup_str(room_id), NULL);
    return rc;
}

/* ---------------------------------------------------------------- WebSocket 会话（T076） */

/* 会话线程里调用：状态变化推成 CC_EV_WS_STATE（req 为通道号） */
static void ws_on_state(void *ctx, int channel, const cc_ws_status *st) {
    cc_core *c = (cc_core *)ctx;
    if (st->state == CC_WS_STATE_STOPPED && st->stop_reason == CC_WS_STOP_UPGRADE) cc_upd_upgrade_required(c->upd); /* T018 */
    if (channel == CC_WS_SESSION && st->state != CC_WS_STATE_READY) core_cs_ws_down(c); /* T080：列表标 STALE */
    static const char *const names[] = { "stopped", "connecting", "authenticating", "ready", "waiting" };
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "state");
    cj_w_str(&w, st->state >= 0 && st->state <= CC_WS_STATE_WAITING ? names[st->state] : "stopped");
    cj_w_key(&w, "attempt");
    cj_w_int(&w, st->attempt);
    cj_w_key(&w, "delay_ms");
    cj_w_uint(&w, st->delay_ms);
    cj_w_key(&w, "stop");
    cj_w_int(&w, st->stop_reason);
    cj_w_key(&w, "close_code");
    cj_w_int(&w, st->close_code);
    cj_w_key(&w, "error");
    cj_w_int(&w, st->error);
    cj_w_obj_end(&w);
    push_event(c, CC_EV_WS_STATE, (cc_req)channel, st->state, dup_str(st->message), cj_w_finish(&w, NULL));
}

/* 服务端推送按到达顺序推成 CC_EV_WS_EVENT（payload 为原文）。同步与时间线（T080/T081）接入后在这里先更新本地数据 */
static void ws_on_event(void *ctx, int channel, int kind, const char *text, size_t len, const cj_val *root) {
    (void)root;
    cc_core *c = (cc_core *)ctx;
    if (channel == CC_WS_SESSION && kind == CC_WSE_ENTITLEMENTS_UPDATE) core_ent_ws_event(c, text, len); /* T017；原文照常推给界面 */
    if (channel == CC_WS_SESSION && kind == CC_WSE_DIAGNOSTIC_LOG_REQUEST) cc_diag_log_check_pending(c, true);
    if (channel == CC_WS_SESSION) core_cs_ws_event(c, kind, text, len); /* T080：列表类事件；原文照常推给界面 */
    if (channel == CC_WS_SESSION && kind == CC_WSE_TYPING_UPDATE) cc_typing_on_event(c->typing, text, len, cc_now_ms()); /* D14 */
    if (channel == CC_WS_SESSION && kind == CC_WSE_MESSAGE_READ) cc_rs_ws_read(c->rs, text, len); /* T083：水位 */
    if (channel == CC_WS_SESSION) core_md_ws_event(c, kind, text, len); /* T084：撤回、隐藏、清空、删除聊天 */
    if (channel == CC_WS_SESSION) core_pf_ws_event(c, kind, text, len); /* T025/T030：群成员、群资料、好友资料增量 */
    if (channel == CC_WS_SESSION) core_fr_ws_event(c, kind, text, len); /* T040：好友申请、删除、好友资料 */
    if (channel == CC_WS_SESSION) core_gp_ws_event(c, kind, text, len); /* T041：我的群、群邀请、被移出 / 解散 */
    if (channel == CC_WS_SESSION) core_mx_ws_event(c, kind, text, len); /* T031：回应增量、置顶变化 */
    if (channel == CC_WS_SESSION) core_us_ws_event(c, kind, text, len); /* T050：别的设备改了用户设置 */
    if (channel == CC_WS_SESSION) core_ct_ws_event(c, kind, text, len); /* T035：投票结果有变化 */
    core_tl_ws_event(c, channel, kind, text, len, root); /* T081：打开的会话的消息推送交后台线程并入时间线 */
    ev_node *n = calloc(1, sizeof *n);
    char *copy = n ? malloc(len + 1) : NULL;
    if (copy) {
        memcpy(copy, text, len);
        copy[len] = 0;
    }
    if (n) {
        n->ev.kind = CC_EV_WS_EVENT;
        n->ev.req = (cc_req)channel;
        n->ev.code = kind;
        n->ev.message = k_empty;
        n->ev.payload_json = copy ? copy : k_empty;
    }
    unsigned bit = 1u << (channel & 7);
    bool queued = false;
    cc_mutex_lock(&c->mu);
    if (n && c->ws_queued < CC_WS_EVENT_QUEUE_MAX) { /* 界面一直不取：超过上限的丢掉，改为一条“需要补拉” */
        c->ws_queued++;
        queued = true;
    } else if (n && !(c->ws_overflow & bit)) {
        c->ws_overflow |= bit;
        free_field(n->ev.payload_json);
        n->ev.kind = CC_EV_WS_RESYNC;
        n->ev.code = 1;
        n->ev.payload_json = k_empty;
        n->ev.message = dup_str("实时事件积压过多已丢弃，需要补拉");
        if (!n->ev.message) n->ev.message = k_empty;
        queued = true;
    }
    if (queued) {
        if (c->ev_tail) c->ev_tail->next = n;
        else c->ev_head = n;
        c->ev_tail = n;
    }
    cc_mutex_unlock(&c->mu);
    if (!queued) {
        if (n) free_field(n->ev.payload_json);
        free(n);
        return;
    }
    if (c->cfg.wake) c->cfg.wake(c->cfg.wake_user);
}

/* 就绪：推 CC_EV_WS_RESYNC（code 1 = 重连，需要补拉；补拉本身由 T080/T081 实现） */
static void ws_on_ready(void *ctx, int channel, bool reconnect) {
    cc_core *c = (cc_core *)ctx;
    if (channel == CC_WS_SESSION) core_ent_ws_ready(c); /* T017：鉴权（含重连）后重拉权益 */
    if (channel == CC_WS_SESSION) cc_diag_log_check_pending(c, false); /* 走节流；服务端主动推送事件仍强制检查 */
    if (channel == CC_WS_SESSION) core_cs_ws_ready(c, reconnect); /* T080：重拉会话列表 */
    if (channel == CC_WS_SESSION && reconnect) cc_typing_reconnected(c->typing); /* D14：输入状态不补拉，本人的补发 false */
    core_tl_ws_ready(c, channel); /* T081：打开的会话补拉 */
    if (channel == CC_WS_SESSION && reconnect) cc_tl_reconcile(core_tl(c, false)); /* T084：补拉之后对账（离线期间的撤回、删除） */
    if (channel == CC_WS_SESSION) cc_rs_ws_ready(c->rs); /* T083：退避中的已读上报立即重试 */
    core_snd_ws_ready(c, channel); /* T082：不确定的待发行对账 */
    if (channel == CC_WS_SESSION && reconnect && cc_pf_has_groups(c->pf)) /* T025/T030：离线期间的成员变化（含不广播的退群） */
        pf_h_enqueue(c, CC_PF_CMD_RELOAD, NULL, 0, cs_h_session(c, NULL, 0));
    if (channel == CC_WS_SESSION && reconnect && c->fr && cc_fr_loaded(c->fr)) /* T040：离线期间的申请与好友变化 */
        pf_h_enqueue(c, CC_FR_CMD_RELOAD, NULL, 0, cs_h_session(c, NULL, 0));
    if (channel == CC_WS_SESSION && reconnect && c->gp && cc_gp_loaded(c->gp)) /* T041：离线期间入群、退群、邀请 */
        pf_h_enqueue(c, CC_GP_CMD_RELOAD, NULL, 0, cs_h_session(c, NULL, 0));
    if (channel == CC_WS_SESSION && reconnect && c->stk && cc_stk_loaded(c->stk)) /* T034：别的设备可能增删过（WS 没有事件） */
        pf_h_enqueue(c, CC_STK_CMD_RELOAD, NULL, 0, cs_h_session(c, NULL, 0));
    if (channel == CC_WS_SESSION && reconnect && c->us && cc_us_loaded(c->us)) /* T050：离线期间别的设备可能改过 */
        pf_h_enqueue(c, CC_US_CMD_RELOAD, NULL, 0, cs_h_session(c, NULL, 0));
    push_event(c, CC_EV_WS_RESYNC, (cc_req)channel, reconnect ? 1 : 0, NULL, NULL);
}

/* WS 会话线程：一批 join 已生效（服务端只把房间事件推给已 join 的连接，就绪时的列表同步与补拉可能早于它）：
 * 再同步一次会话列表（与排着的合并），并只补拉这一批里打开着的会话，补上 join 生效前发布的消息 */
static void ws_on_joined(void *ctx, int channel, uint64_t sess, const char *const *rooms, size_t n) {
    cc_core *c = (cc_core *)ctx;
    if (channel != CC_WS_SESSION || !c->auth || cc_auth_session_id(c->auth) != sess) return; /* 旧会话的批次 */
    if (c->cs) cc_cs_joined(c->cs, sess); /* T080：重拉会话列表（未读、末条） */
    cc_tl_joined(core_tl(c, false), rooms, n); /* T081 */
}

static void ws_create(cc_core *c, const cc_config *cfg) {
    if (!cfg->ws_url || !*cfg->ws_url) return;
    char build[16] = "";
    if (cfg->build_number > 0) snprintf(build, sizeof build, "%d", cfg->build_number);
    cc_wss_config wc;
    memset(&wc, 0, sizeof wc);
    wc.net = c->net;
    wc.ws_url = cfg->ws_url;
    wc.platform = cfg->platform;
    wc.version = cfg->app_version;
    wc.build = build;
    wc.hooks.on_state = ws_on_state;
    wc.hooks.on_event = ws_on_event;
    wc.hooks.on_ready = ws_on_ready;
    wc.hooks.on_joined = ws_on_joined;
    wc.hooks.ctx = c;
    if (c->auth) {
        wc.auth = c->auth;
        wc.channel = CC_WS_SESSION;
        c->ws = cc_wss_create(&wc);
    }
    wc.auth = NULL;
    wc.channel = CC_WS_QR;
    c->ws_qr = cc_wss_create(&wc);
}

int cc_ws_start(cc_core *c) {
    if (!c || !c->ws_url || !c->auth) return CC_ERR_INVALID;
    if (!c->ws) return CC_ERR_NOMEM;
    return cc_wss_start(c->ws);
}

void cc_ws_stop(cc_core *c) {
    if (c) cc_wss_stop(c->ws, CC_WS_STOP_REQUESTED);
}

void cc_ws_reconnect_now(cc_core *c, int why) {
    if (!c) return;
    cc_wss_reconnect_now(c->ws, why);
    cc_wss_reconnect_now(c->ws_qr, why);
}

void cc_ws_set_foreground(cc_core *c, bool foreground) {
    if (!c) return;
    cc_wss_set_foreground(c->ws, foreground);
    if (foreground) cc_diag_log_check_pending(c, false);
}

int cc_ws_qr_subscribe(cc_core *c, const char *qr_id) {
    if (!c || !c->ws_url) return CC_ERR_INVALID;
    if (!c->ws_qr) return CC_ERR_NOMEM;
    return cc_wss_set_qr(c->ws_qr, qr_id);
}

void cc_ws_qr_stop(cc_core *c) {
    if (c) cc_wss_stop(c->ws_qr, CC_WS_STOP_REQUESTED);
}

void cc_ws_status_get(cc_core *c, int channel, cc_ws_status *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (c) cc_wss_status(channel == CC_WS_QR ? c->ws_qr : channel == CC_WS_SESSION ? c->ws : NULL, out);
}

/* ---------------------------------------------------------------- 会话被动结束（T076 复核 M1） */

/* 后台线程：会话结束的收尾。ended 是结束后的会话代次；之后又登录了（代次变了）或已被手动退出取代时丢弃：
 * 不关新账号的库，也不推过期的 CC_EV_SESSION_ENDED */
static void session_end_apply_ex(cc_core *c, int reason, const char *message, const char *server_msg, uint64_t ended,
                                 bool wipe);

static void session_end_apply(cc_core *c, int reason, const char *message, const char *server_msg, uint64_t ended) {
    session_end_apply_ex(c, reason, message, server_msg, ended, false);
}

/* wipe：本机删除账号成功后结束——同手动退出清账号缓存（账号已不存在，不留会话、消息与图片缓存） */
static void session_end_apply_ex(cc_core *c, int reason, const char *message, const char *server_msg, uint64_t ended,
                                 bool wipe) {
    if (cc_auth_session_id(c->auth) != ended || ended <= c->ended_handled) {
        cc_log(CC_LOG_INFO, "auth", "stale session end dropped reason=%d", reason);
        return;
    }
    c->ended_handled = ended;
    core_db_detach(c, wipe);
    core_ent_reset(c); /* T017 */
    /* payload：{"reason":n,"server_message":"…"|null}——message 可能是内部诊断，界面只显示 server_message */
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "reason");
    cj_w_int(&w, reason);
    cj_w_key(&w, "server_message");
    cj_w_str(&w, server_msg && *server_msg ? server_msg : NULL);
    cj_w_obj_end(&w);
    push_event(c, CC_EV_SESSION_ENDED, 0, reason, dup_str(message), cj_w_finish(&w, NULL));
}

static void run_session_end(cc_core *c, cmd *m) { session_end_apply(c, m->code, m->a ? m->a : "", m->b, m->sess); }

/* cc_auth 的会话结束回调：可能在后台线程（命令里的请求），也可能在 WS 会话线程（WS 发起的刷新被拒）。
 * 先停绑定在旧会话上的 WS（界面收到会话结束时 WS 已停止；不停之后新登录的连接）；收尾（关库、推事件）一律在后台线程
 * 串行执行，与登录、退出不交错：不在后台线程时投成内部命令排到队尾——按发生顺序处理：已经排着的退出照常做手动退出的
 * 清理（之后这条被它取代而丢弃），已经排着的登录先换成新会话（之后这条因代次不符而丢弃） */
static void session_end_ex(void *ctx, int reason, const char *message, const char *server_message, uint64_t ended) {
    cc_core *c = (cc_core *)ctx;
    cc_wss_stop_before(c->ws, CC_WS_STOP_SESSION, ended);
    cc_mutex_lock(&c->mu);
    bool on_worker = c->worker_id_set && cc_thread_is_self(c->worker_id);
    cc_mutex_unlock(&c->mu);
    if (on_worker) {
        session_end_apply(c, reason, message, server_message, ended);
        return;
    }
    /* 内存不足时不能静默丢掉被动结束（界面会停在已登录、库一直挂着）：说明文字分配失败就不带说明，命令本身分配失败
     * 就用预分配的那一条 */
    cmd *m = calloc(1, sizeof *m);
    if (m) m->a = dup_str(message);
    if (m && server_message) m->b = dup_str(server_message); /* 分配失败只丢说明 */
    cc_mutex_lock(&c->mu);
    if (!m) {
        m = c->end_spare;
        c->end_spare = NULL;
    }
    if (!m) {
        cc_mutex_unlock(&c->mu);
        cc_log(CC_LOG_ERROR, "auth", "session end: out of memory, dropped");
        return;
    }
    if (message && !m->a) cc_log(CC_LOG_WARN, "auth", "session end: out of memory, message dropped");
    m->kind = CMD_SESSION_END;
    m->code = reason;
    m->sess = ended;
    if (c->tail) c->tail->next = m;
    else c->head = m;
    c->tail = m;
    cc_cond_signal(&c->cv);
    cc_mutex_unlock(&c->mu);
}

/* ---------------------------------------------------------------- 视图快照（T079） */

static void core_snap_wake(void *user) {
    cc_core *c = (cc_core *)user;
    if (c->cfg.wake) c->cfg.wake(c->cfg.wake_user);
}

/* 界面线程（acquire）与后台线程（加载）都可能第一个用到：原子 CAS 创建，输的一方释放自己建的 */
static cc_snap_hub *core_snap(cc_core *c, bool create) {
#if defined(__GNUC__) || defined(__clang__)
    cc_snap_hub *h = __atomic_load_n(&c->snap, __ATOMIC_ACQUIRE);
    if (h || !create) return h;
    cc_snap_hub *mine = cc_snap_hub_new(core_snap_wake, c);
    if (!mine) return NULL;
    cc_snap_hub *expected = NULL;
    if (__atomic_compare_exchange_n(&c->snap, &expected, mine, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return mine;
    cc_snap_hub_free(mine);
    return expected;
#elif defined(_MSC_VER)
    cc_snap_hub *h = (cc_snap_hub *)InterlockedCompareExchangePointer((void *volatile *)&c->snap, NULL, NULL);
    if (h || !create) return h;
    cc_snap_hub *mine = cc_snap_hub_new(core_snap_wake, c);
    if (!mine) return NULL;
    cc_snap_hub *prev = (cc_snap_hub *)InterlockedCompareExchangePointer((void *volatile *)&c->snap, mine, NULL);
    if (!prev) return mine;
    cc_snap_hub_free(mine);
    return prev;
#else
#error "core_snap 需要 GCC/Clang __atomic 或 MSVC Interlocked"
#endif
}

static void run_view_load(cc_core *c, cmd *m) {
    if (!m->a && core_cs_view_load(c, m)) return; /* T080：会话列表由同步模块按模型发布（不让旧缓存盖掉已同步的结果） */
    cc_snap_hub *h = core_snap(c, true);
    if (!h) {
        push_api_fail(c, m->req, CC_FAIL_UNKNOWN, 0, false, 0, CC_ERR_NOMEM, "内存不足");
        return;
    }
    /* 异步时间线缓存加载在提交时冻结 base 代号（m->code == 1），防止并发关闭/退出后复活旧房间；
     * 且走 precache 通道，绝不覆盖或使主 worker 的权威时间线发布判过期。 */
    uint64_t base = (m->a && m->code) ? m->sess : cc_snap_hub_gen(h);
    /* cache_thread 与主 worker 可能并发：持 db_users 引用防止 core_db_detach 在读盘期间关闭 db */
    cc_mutex_lock(&c->db_mu);
    cc_db *db = c->db;
    if (db) c->db_users++;
    cc_mutex_unlock(&c->db_mu);
    if (!db) {
        push_api_fail(c, m->req, CC_FAIL_UNKNOWN, 0, false, 0, CC_ERR_CLOSED, "账号数据未打开");
        return;
    }
    cc_snap_load_result res;
    int rc = m->a ? cc_snap_load_timeline_precache(h, db, m->a, m->b ? (size_t)strtoul(m->b, NULL, 10) : 0, base, &res)
                  : cc_snap_load_chats(h, db, base, &res);
    cc_mutex_lock(&c->db_mu);
    if (--c->db_users == 0) cc_cond_broadcast(&c->db_cv);
    cc_mutex_unlock(&c->db_mu);
    if (rc != 0) {
        push_api_fail(c, m->req, CC_FAIL_UNKNOWN, 0, false, 0, rc, "读取本地缓存失败");
        return;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "generation");
    cj_w_int(&w, (int64_t)res.gen);
    cj_w_key(&w, "count");
    cj_w_int(&w, (int64_t)res.count);
    cj_w_key(&w, "skipped");
    cj_w_int(&w, (int64_t)res.skipped);
    cj_w_obj_end(&w);
    push_done(c, m->req, 0, &w);
}

uint64_t cc_views_generation(cc_core *c) { return c ? cc_snap_hub_gen(core_snap(c, false)) : 0; }

const cc_chat_list_view *cc_chat_list_acquire(cc_core *c) { return c ? cc_snap_chats_acquire(core_snap(c, false)) : NULL; }

uint64_t cc_chat_list_generation(cc_core *c) { return c ? cc_snap_chats_gen(core_snap(c, false)) : 0; }

const cc_timeline_view *cc_timeline_acquire(cc_core *c, const char *room_id) {
    if (!c) return NULL;
    cc_tl_touch(core_tl(c, false), room_id); /* T081：界面在用的会话不被 LRU 关闭（与快照 hub 的“用过”一致） */
    return cc_snap_timeline_acquire(core_snap(c, false), room_id);
}

uint64_t cc_timeline_generation(cc_core *c, const char *room_id) {
    if (!c) return 0;
    cc_tl_touch(core_tl(c, false), room_id);
    return cc_snap_timeline_gen(core_snap(c, false), room_id);
}

/* 正在后台线程上执行的是这个会话的时间线命令（打开 / 翻页 / 跳转）或该会话的只读辅助查询
 * （回应、置顶、媒体、群资料、对方操作记录）时，立即发取消令牌：后台线程只有一条，不打断的话
 * 切走会话后新会话的拉取要干等旧会话的网络请求结束或超时。 */
static bool is_room_cancelable_running(int kind) {
    if (kind >= CC_TL_CMD_OPEN && kind <= CC_TL_CMD_AROUND) return true;
    switch (kind) {
    case CC_MX_CMD_REACTIONS:
    case CC_MX_CMD_PINS:
    case CC_PF_CMD_MEDIA:
    case CC_PF_CMD_GROUP:
    case CC_MD_CMD_PEER:
        return true;
    default:
        return false;
    }
}

static void core_tl_cancel_running(cc_core *c, const char *room_id) {
    cc_net_cancel *tok = NULL;
    cc_mutex_lock(&c->mu);
    cmd *r = c->running;
    if (r && is_room_cancelable_running(r->kind) && r->a && !strcmp(r->a, room_id) && r->cancel) {
        tok = r->cancel;
        c->cancelling++; /* 命令在 cancelling 归零前不会被释放（同 cc_cancel） */
    }
    cc_mutex_unlock(&c->mu);
    if (!tok) return;
    cc_net_cancel_fire(tok);
    cc_mutex_lock(&c->mu);
    if (--c->cancelling == 0) cc_cond_broadcast(&c->cancel_cv);
    cc_mutex_unlock(&c->mu);
}

void cc_timeline_close(cc_core *c, const char *room_id) {
    if (!c) return;
    core_tl_close(c, room_id); /* T081：先停同步（进行中的结果作废），再撤快照 */
    if (room_id) core_tl_cancel_running(c, room_id); /* 房间已埋：结果本来就作废，别让它占着后台线程等网络 */
    cc_snap_timeline_drop(core_snap(c, false), room_id);
}

cc_req cc_chat_list_load_cached(cc_core *c) { return c ? submit(c, CMD_VIEW_LOAD, NULL, NULL) : 0; }

cc_req cc_timeline_load_cached(cc_core *c, const char *room_id, size_t limit) {
    if (!c || !room_id || !*room_id || strlen(room_id) > CC_DB_ID_MAX) return 0;
    char lim[24];
    snprintf(lim, sizeof lim, "%zu", limit > CC_DB_MAX_MSGS ? (size_t)CC_DB_MAX_MSGS : limit);
    cmd *m = calloc(1, sizeof *m);
    if (!m) return 0;
    m->kind = CMD_VIEW_LOAD;
    m->a = dup_str(room_id);
    m->b = dup_str(lim);
    m->code = 1; /* 使用提交时刻冻结的快照基线 */
    cc_snap_hub *h = core_snap(c, true);
    m->sess = h ? cc_snap_hub_gen(h) : 0;
    m->cancel = cc_net_cancel_new();
    if (!m->a || !m->b || !m->cancel) {
        free_cmd(m);
        return 0;
    }
    cc_mutex_lock(&c->mu);
    cc_req req = m->req = ++c->next_req;
    if (c->cache_started) {
        if (c->cache_tail) c->cache_tail->next = m;
        else c->cache_head = m;
        c->cache_tail = m;
        cc_cond_signal(&c->cache_cv);
    } else {
        if (c->tail) c->tail->next = m;
        else c->head = m;
        c->tail = m;
        cc_cond_signal(&c->cv);
    }
    cc_mutex_unlock(&c->mu);
    return req;
}

#include <time.h>

/* ---------------------------------------------------------------- 编译版本与账号权益（T017） */

/* 规则见 chatly_core.h “编译版本与账号权益”与 policy.h。状态在 core_ent 里（mu 保护）：界面线程查询，后台线程更新
 * （登录、退出、会话结束、拉取、推送全部在后台线程串行处理，与登录 / 退出不交错），定时线程只负责到点投内部命令
 * （到期重拉、擦除重试）。锁顺序：ent->mu 是叶子锁，持有时不推事件、不排命令。 */

enum { ENT_OP_PUBLIC = 0, ENT_OP_REFRESH = 1, ENT_OP_EVENT = 2, ENT_OP_EXPIRE = 3, ENT_OP_RETRY = 4 };
static const uint32_t k_ent_retry_ms[] = { 2000, 15000, 60000 }; /* 擦除失败的重试间隔（同 Android EntitlementsRepository） */
#define ENT_RETAIN_BITS ((1u << CC_FEAT_VIEW_RECALLED) | (1u << CC_FEAT_PEER_HISTORY_VIEW))

typedef struct core_ent {
    cc_mutex mu;
    int edition;
    cc_ent cur;
    uint64_t sess;          /* 权益所属的会话代次（0 = 未登录） */
    uint64_t generation;
    int purged_combo;       /* 本次登录已按哪种保留组合做过幂等擦除（-1 没做过） */
    bool purge_due;         /* 上次擦除失败，待重试 */
    int purge_fails;
    uint64_t retry_at;      /* 擦除重试时刻（单调毫秒，0 = 没有） */
    bool expiry_fired;      /* 已为当前权益的到期投过命令（不重复投） */
    uint64_t subs_gen;      /* 我的订阅（023 T006）：套餐列表每变一次加一 */
    /* 定时线程 */
    cc_thread th;
    cc_cond cv;
    bool stop, started;
} core_ent;

static uint32_t ent_raw_features(const cc_ent *e) { return cc_policy_features(e, 0); } /* 不看到期：判断收窄用 */
static int ent_combo(uint32_t f) { return (int)(f & ENT_RETAIN_BITS); }

static void ent_enqueue(cc_core *c, int op, const char *text, size_t len, uint64_t sess) {
    cmd *m = calloc(1, sizeof *m);
    if (m && text) {
        m->a = malloc(len + 1);
        if (m->a) {
            memcpy(m->a, text, len);
            m->a[len] = 0;
        }
    }
    if (!m || (text && !m->a)) {
        free(m);
        cc_log(CC_LOG_ERROR, "entitlements", "enqueue op=%d: out of memory", op);
        return;
    }
    m->kind = CMD_ENT;
    m->code = op;
    m->sess = sess;
    cc_mutex_lock(&c->mu);
    if (c->tail) c->tail->next = m;
    else c->head = m;
    c->tail = m;
    cc_cond_signal(&c->cv);
    cc_mutex_unlock(&c->mu);
}

/* 定时线程：到期（重拉，拉不到按未开通）与擦除重试 */
static void ent_timer(void *p) {
    cc_core *c = (cc_core *)p;
    core_ent *e = c->ent;
    cc_mutex_lock(&e->mu);
    while (!e->stop) {
        uint64_t now = cc_now_ms(), due = 0;
        int op = 0;
        if (e->cur.known && e->cur.has_expiry && !e->expiry_fired) {
            due = e->cur.expires_mono_ms;
            op = ENT_OP_EXPIRE;
        }
        if (e->retry_at && (!op || e->retry_at < due)) {
            due = e->retry_at;
            op = ENT_OP_RETRY;
        }
        if (!op) { /* op 0：没有要等的 */
            cc_cond_wait(&e->cv, &e->mu);
            continue;
        }
        if (now < due) {
            uint64_t w = due - now;
            cc_cond_timedwait(&e->cv, &e->mu, (uint32_t)(w > 3600000 ? 3600000 : w));
            continue;
        }
        if (op == ENT_OP_EXPIRE) e->expiry_fired = true;
        else e->retry_at = 0;
        uint64_t sess = e->sess;
        cc_mutex_unlock(&e->mu);
        ent_enqueue(c, op, NULL, 0, sess);
        cc_mutex_lock(&e->mu);
    }
    cc_mutex_unlock(&e->mu);
}

static void core_ent_create(cc_core *c, const cc_config *cfg) {
    core_ent *e = calloc(1, sizeof *e);
    if (!e) {
        cc_log(CC_LOG_ERROR, "entitlements", "create: out of memory, all gated features stay off");
        return;
    }
    int ed = cc_policy_edition_parse(cfg->edition ? cfg->edition : cc_build_edition());
    if (ed < 0) {
        cc_log(CC_LOG_WARN, "entitlements", "unknown edition, fallback normal");
        ed = CC_EDITION_NORMAL;
    }
    e->edition = ed;
    cc_policy_ent_none(&e->cur);
    e->purged_combo = -1;
    cc_mutex_init(&e->mu);
    cc_cond_init(&e->cv);
    c->ent = e;
    e->started = cc_thread_start(&e->th, ent_timer, c) == 0;
    if (!e->started) cc_log(CC_LOG_WARN, "entitlements", "timer thread failed; expiry enforced at query time only");
}

static void core_ent_destroy(cc_core *c) {
    core_ent *e = c->ent;
    if (!e) return;
    cc_mutex_lock(&e->mu);
    e->stop = true;
    cc_cond_broadcast(&e->cv);
    cc_mutex_unlock(&e->mu);
    if (e->started) cc_thread_join(&e->th);
    cc_cond_destroy(&e->cv);
    cc_mutex_destroy(&e->mu);
    free(e);
    c->ent = NULL;
}

/* 事件与刷新结果的 payload */
static char *ent_summary(cc_core *c, const char *reason, uint32_t narrowed, long long purged, int err) {
    core_ent *e = c->ent;
    cc_mutex_lock(&e->mu);
    uint64_t now = cc_now_ms();
    uint32_t f = cc_policy_features(&e->cur, now);
    bool known = !cc_policy_ent_expired(&e->cur, now);
    char ver[40];
    snprintf(ver, sizeof ver, "%s", e->cur.version);
    cc_mutex_unlock(&e->mu);
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "known");
    cj_w_bool(&w, known);
    cj_w_key(&w, "features");
    cj_w_uint(&w, f);
    cj_w_key(&w, "narrowed");
    cj_w_uint(&w, narrowed);
    cj_w_key(&w, "reason");
    cj_w_str(&w, reason);
    cj_w_key(&w, "version");
    cj_w_str(&w, ver);
    if (purged >= 0) {
        cj_w_key(&w, "purged");
        cj_w_int(&w, purged);
    }
    if (err) {
        cj_w_key(&w, "error");
        cj_w_int(&w, err);
    }
    cj_w_obj_end(&w);
    return cj_w_finish(&w, NULL);
}

static int ent_msg_fn(void *user, const char *json, size_t len, char **out, size_t *out_len) {
    return cc_policy_scrub_message(json, len, *(const uint32_t *)user, out, out_len);
}

static int ent_chat_fn(void *user, const char *json, size_t len, char **out, size_t *out_len) {
    (void)user;
    return cc_policy_scrub_chat_preview(json, len, out, out_len);
}

/* 后台线程：按当前权益擦除本账号缓存里不再允许保留的原文 */
static void ent_purge(cc_core *c) {
    core_ent *e = c->ent;
    cc_mutex_lock(&e->mu);
    uint32_t f = cc_policy_features(&e->cur, cc_now_ms());
    cc_mutex_unlock(&e->mu);
    cc_db *db = c->db; /* 只有后台线程替换 c->db（见 core_db_detach 的线程约束） */
    size_t n = 0;
    int rc = db ? cc_db_msgs_rewrite_all(db, ent_msg_fn, ent_chat_fn, &f, &n) : 0;
    cc_mutex_lock(&e->mu);
    if (rc == 0) {
        e->purge_due = false;
        e->purge_fails = 0;
        e->retry_at = 0;
        e->purged_combo = ent_combo(f);
    } else {
        e->purge_due = true; /* 下次采用权益时也会再擦 */
        e->retry_at = e->purge_fails < 3 ? cc_now_ms() + k_ent_retry_ms[e->purge_fails] : 0;
        e->purge_fails++;
        cc_cond_broadcast(&e->cv);
    }
    cc_mutex_unlock(&e->mu);
    if (rc) cc_log(CC_LOG_WARN, "entitlements", "retention purge failed rc=%d purged=%zu", rc, n);
    else if (n) cc_log(CC_LOG_INFO, "entitlements", "retention purge purged=%zu", n);
    if (n || rc) push_event(c, CC_EV_ENTITLEMENTS_CHANGED, 0, 0, NULL, ent_summary(c, "purged", 0, (long long)n, rc));
}

/* 我的订阅变了（023 T006）：推 CC_EV_SUBSCRIPTIONS_CHANGED，code 为当前条数 */
static void ent_subs_changed(cc_core *c) {
    cc_subscriptions s;
    cc_subscriptions_get(c, &s);
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "known");
    cj_w_bool(&w, s.known);
    cj_w_key(&w, "count");
    cj_w_int(&w, s.count);
    cj_w_key(&w, "generation");
    cj_w_uint(&w, s.generation);
    cj_w_obj_end(&w);
    push_event(c, CC_EV_SUBSCRIPTIONS_CHANGED, 0, s.count, NULL, cj_w_finish(&w, NULL));
}

/* 权益来源：服务端明确结果（含 403 / 旧服务端 404 的“未开通”）、本机判定到期、看不懂的响应 */
enum { ENT_SRC_SERVER, ENT_SRC_EXPIRED, ENT_SRC_UNVERIFIED };

/* 后台线程：采用一份权益。看不懂的响应（ENT_SRC_UNVERIFIED）只关功能、不擦保留的原文：
 * 等服务端下次明确确认（拉取或推送）时再按确认的权益擦（复核 M3） */
static void ent_apply(cc_core *c, const cc_ent *next, const char *reason, int src) {
    bool confirmed = src == ENT_SRC_SERVER;
    core_ent *e = c->ent;
    uint64_t now = cc_now_ms();
    cc_mutex_lock(&e->mu);
    uint32_t before = cc_policy_features(&e->cur, now);
    uint32_t before_raw = e->cur.known ? ent_raw_features(&e->cur) : 0;
    bool same = cc_policy_ent_same(&e->cur, next);
    bool plans_changed = !cc_policy_plans_same(&e->cur, next); /* 023 T006 */
    if (plans_changed) e->subs_gen++;
    e->cur = *next;
    e->expiry_fired = false;
    uint32_t after = cc_policy_features(&e->cur, now);
    if (!same || before != after) e->generation++;
    uint32_t narrowed = (before_raw | before) & ENT_RETAIN_BITS & ~after;
    int combo = ent_combo(after);
    if (narrowed && src == ENT_SRC_UNVERIFIED) e->purged_combo = -1; /* 被抑制的收窄：下次服务端确认时一定重擦 */
    bool purge = (narrowed && src != ENT_SRC_UNVERIFIED) || e->purge_due || (confirmed && combo != (int)ENT_RETAIN_BITS && e->purged_combo != combo);
    cc_cond_broadcast(&e->cv); /* 重新排定到期 */
    cc_mutex_unlock(&e->mu);
    if (!same || before != after)
        push_event(c, CC_EV_ENTITLEMENTS_CHANGED, 0, (int32_t)(before ^ after), NULL, ent_summary(c, reason, narrowed, -1, 0));
    if (plans_changed) ent_subs_changed(c);
    if (narrowed) cc_log(CC_LOG_INFO, "entitlements", "narrowed bits=%u reason=%s", narrowed, reason);
    if (purge) ent_purge(c);
}

/* 后台线程：清空为未开通并归属到会话 sess（0 = 未登录）。不擦：手动退出另有缓存清理；被动结束保留缓存；
 * 换账号登录时新账号的缓存等服务端确认后再按它自己的权益擦 */
static void ent_reset_to(cc_core *c, uint64_t sess, const char *reason) {
    core_ent *e = c->ent;
    cc_mutex_lock(&e->mu);
    uint32_t before = cc_policy_features(&e->cur, cc_now_ms());
    bool had = e->cur.known;
    if (had) e->subs_gen++; /* 023 T006：known 变 false，我的订阅清空 */
    cc_policy_ent_none(&e->cur);
    e->sess = sess;
    e->purge_due = false;
    e->purge_fails = 0;
    e->retry_at = 0;
    e->expiry_fired = false;
    e->purged_combo = -1;
    if (had || before) e->generation++;
    cc_cond_broadcast(&e->cv);
    cc_mutex_unlock(&e->mu);
    if (had || before) push_event(c, CC_EV_ENTITLEMENTS_CHANGED, 0, (int32_t)before, NULL, ent_summary(c, reason, 0, -1, 0));
    if (had) ent_subs_changed(c);
}

/* 后台线程：登录成功（含换账号）——按未开通起步，再向服务端拉取 */
static void core_ent_on_login(cc_core *c) {
    if (!c->ent) return;
    uint64_t sess = cc_auth_session_id(c->auth);
    ent_reset_to(c, sess, "login");
    ent_enqueue(c, ENT_OP_REFRESH, NULL, 0, sess);
}

/* 后台线程：退出或会话结束 */
static void core_ent_reset(cc_core *c) {
    if (c->ent) ent_reset_to(c, 0, "reset");
}

/* WS 会话线程：entitlements_update 交给后台线程串行处理 */
static void core_ent_ws_event(cc_core *c, const char *text, size_t len) {
    if (c->ent && c->auth) ent_enqueue(c, ENT_OP_EVENT, text, len, cc_auth_session_id(c->auth));
}

/* WS 会话线程：就绪（含重连）后重拉 */
static void core_ent_ws_ready(cc_core *c) {
    if (c->ent && c->auth) ent_enqueue(c, ENT_OP_REFRESH, NULL, 0, cc_auth_session_id(c->auth));
}

static void ent_fetch(cc_core *c, cmd *m) {
    core_ent *e = c->ent;
    uint64_t sess = 0;
    if (!c->auth || !cc_auth_logged_in(c->auth, &sess) || (m->sess && m->sess != sess)) {
        if (m->req) push_api_fail(c, m->req, CC_FAIL_UNAUTHORIZED, 0, false, 0, 0, "未登录");
        return;
    }
    cc_api_req q = { 0 };
    q.path = "/users/me/entitlements";
    q.cancel = m->cancel;
    cc_api_result r;
    int rc = cc_auth_call(c->auth, &q, &r, 0);
    if (cc_auth_session_id(c->auth) != sess) { /* 期间会话结束或换了账号：结果不属于当前会话 */
        if (m->req) push_api_fail(c, m->req, CC_FAIL_CANCELLED, 0, false, 0, CC_ERR_ABORTED, "会话已变化");
        cc_api_result_free(&r);
        return;
    }
    cc_ent next;
    bool understood = true;
    if (rc == 0) {
        int64_t wall = (int64_t)time(NULL) * 1000;
        if (cc_policy_ent_parse(r.payload, cc_now_ms(), wall, &next) == 0) {
            if (next.unknown_keys || next.bad_values)
                cc_log(CC_LOG_WARN, "entitlements", "unknown keys=%d bad values=%d (treated as off)", next.unknown_keys,
                       next.bad_values);
            bool expired = cc_policy_ent_expired(&next, cc_now_ms());
            if (expired) cc_policy_ent_none(&next); /* 到期时刻已过：不再沿用 */
            ent_apply(c, &next, expired ? "expired" : "fetch", ENT_SRC_SERVER);
        } else {
            cc_log(CC_LOG_WARN, "entitlements", "response not understood, treated as not entitled");
            understood = false;
            cc_policy_ent_none(&next);
            ent_apply(c, &next, "invalid", ENT_SRC_UNVERIFIED);
        }
    } else if (r.fail == CC_FAIL_FORBIDDEN || (r.fail == CC_FAIL_NOT_FOUND && !r.has_code)) {
        cc_policy_ent_none(&next); /* 403；旧服务端没有权益接口（404 且无业务码，同 iOS） */
        ent_apply(c, &next, "fetch", ENT_SRC_SERVER);
    } else {
        /* 网络、超时、5xx 等：保留本次登录内上次的结果；但到期了（或这是到期重拉）就按未开通 */
        cc_mutex_lock(&e->mu);
        bool expired = e->cur.known && cc_policy_ent_expired(&e->cur, cc_now_ms());
        bool due = e->purge_due;
        cc_mutex_unlock(&e->mu);
        if (expired) {
            cc_policy_ent_none(&next);
            ent_apply(c, &next, "expired", ENT_SRC_EXPIRED);
        } else if (due) {
            ent_purge(c);
        }
    }
    if (m->req) {
        if (rc == 0 && !understood)
            push_api_fail(c, m->req, CC_FAIL_DECODING, (int32_t)r.status, false, 0, CC_ERR_FORMAT, "权益响应无法解析");
        else if (rc == 0) push_event(c, CC_EV_DONE, m->req, (int32_t)r.status, NULL, ent_summary(c, "fetch", 0, -1, 0));
        else push_result_fail(c, m->req, &r, NULL);
    }
    cc_api_result_free(&r);
}

static void ent_event(cc_core *c, cmd *m) {
    uint64_t sess = 0;
    if (!c->auth || !cc_auth_logged_in(c->auth, &sess) || m->sess != sess || !m->a) return;
    cj_doc *d = cj_read(m->a, strlen(m->a), NULL);
    cj_val *data = cj_obj_get(cj_doc_get_root(d), "data");
    cc_ent next;
    int64_t wall = (int64_t)time(NULL) * 1000;
    if (cj_is_obj(data) && cc_policy_ent_parse(data, cc_now_ms(), wall, &next) == 0) {
        if (cc_policy_ent_expired(&next, cc_now_ms())) cc_policy_ent_none(&next);
        ent_apply(c, &next, "event", ENT_SRC_SERVER);
    } else { /* 不带合法 data：按未开通，再向服务端拉取（同 Android applyEvent） */
        cc_log(CC_LOG_WARN, "entitlements", "entitlements_update without valid data, refetching");
        cc_policy_ent_none(&next);
        ent_apply(c, &next, "invalid", ENT_SRC_UNVERIFIED);
        ent_enqueue(c, ENT_OP_REFRESH, NULL, 0, sess);
    }
    cj_doc_free(d);
}

static void core_ent_run(cc_core *c, cmd *m) {
    if (!c->ent) {
        if (m->req) push_event(c, CC_EV_FAILED, m->req, CC_ERR_NOMEM, dup_str("内存不足"), NULL);
        return;
    }
    switch (m->code) {
    case ENT_OP_PUBLIC:
    case ENT_OP_REFRESH:
    case ENT_OP_EXPIRE: ent_fetch(c, m); break;
    case ENT_OP_EVENT: ent_event(c, m); break;
    case ENT_OP_RETRY: {
        uint64_t sess = 0;
        if (c->auth && cc_auth_logged_in(c->auth, &sess) && sess == m->sess) ent_purge(c);
        break;
    }
    default: break;
    }
}

int cc_app_edition(cc_core *c) {
    if (c && c->ent) return c->ent->edition;
    int ed = cc_policy_edition_parse(cc_build_edition());
    return ed < 0 ? CC_EDITION_NORMAL : ed;
}

bool cc_feature_enabled(cc_core *c, int feature) {
    if (!c || !c->ent || feature < 0 || feature >= CC_FEAT__COUNT) return false;
    cc_mutex_lock(&c->ent->mu);
    uint32_t f = cc_policy_features(&c->ent->cur, cc_now_ms());
    cc_mutex_unlock(&c->ent->mu);
    return (f >> feature) & 1u;
}

bool cc_feature_retains_deleted(cc_core *c, int deleted_reason, bool recalled_by_admin) {
    if (!c || !c->ent || recalled_by_admin || deleted_reason == CC_DEL_RECALLED_BY_ADMIN) return false;
    cc_mutex_lock(&c->ent->mu);
    uint32_t f = cc_policy_features(&c->ent->cur, cc_now_ms());
    cc_mutex_unlock(&c->ent->mu);
    return cc_policy_retains(f, deleted_reason);
}

void cc_entitlements_get(cc_core *c, cc_entitlements *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!c || !c->ent) return;
    core_ent *e = c->ent;
    cc_mutex_lock(&e->mu);
    uint64_t now = cc_now_ms();
    out->features = cc_policy_features(&e->cur, now);
    out->known = e->cur.known && !cc_policy_ent_expired(&e->cur, now);
    if (out->known) {
        out->send_translation = e->cur.send_translation;
        out->has_default_pair = e->cur.has_pair;
        snprintf(out->pair_source, sizeof out->pair_source, "%s", e->cur.pair_source);
        snprintf(out->pair_target, sizeof out->pair_target, "%s", e->cur.pair_target);
        out->next_change_at_ms = e->cur.next_change_at_ms;
        snprintf(out->version, sizeof out->version, "%s", e->cur.version);
    }
    out->generation = e->generation;
    cc_mutex_unlock(&e->mu);
}

cc_req cc_entitlements_refresh(cc_core *c) { return c ? submit(c, CMD_ENT, NULL, NULL) : 0; }

void cc_subscriptions_get(cc_core *c, cc_subscriptions *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!c || !c->ent) return;
    cc_mutex_lock(&c->ent->mu);
    cc_policy_subscriptions(&c->ent->cur, cc_now_ms(), out);
    out->generation = c->ent->subs_gen;
    cc_mutex_unlock(&c->ent->mu);
}

/* ---------------------------------------------------------------- 扫码登录（T074） */

static const char *const k_qrl_names[] = { "idle", "creating", "waiting", "signing_in", "done", "cancelled", "expired", "failed" };

/* 状态机持锁调用：推 CC_EV_QR_LOGIN（req 为代次） */
static void qrl_on_update(void *ctx, const cc_qrl_update *u) {
    cc_core *c = (cc_core *)ctx;
    if (u->fail == CC_FAIL_UPGRADE_REQUIRED) cc_upd_upgrade_required(c->upd); /* 扫码链路的 426 也触发强制更新（T018） */
    bool waiting = u->phase == CC_QRL_WAITING;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "phase");
    cj_w_str(&w, u->phase >= 0 && u->phase <= CC_QRL_FAILED ? k_qrl_names[u->phase] : "idle");
    cj_w_key(&w, "reason");
    cj_w_str(&w, u->reason);
    cj_w_key(&w, "gen");
    cj_w_uint(&w, u->gen);
    cj_w_key(&w, "renewal");
    cj_w_int(&w, u->renewal);
    cj_w_key(&w, "qr_content");
    cj_w_str(&w, waiting && u->qr_id[0] ? u->qr_id : NULL);
    cj_w_key(&w, "expires_at");
    cj_w_str(&w, waiting && u->expires_at[0] ? u->expires_at : NULL);
    cj_w_key(&w, "expires_in_ms");
    cj_w_int(&w, u->expires_in_ms);
    cj_w_key(&w, "retryable");
    cj_w_bool(&w, u->retryable);
    cj_w_key(&w, "fail");
    cj_w_int(&w, u->fail);
    cj_w_key(&w, "kind");
    cj_w_str(&w, u->fail ? cc_api_fail_name(u->fail) : NULL);
    cj_w_key(&w, "status");
    cj_w_int(&w, u->status);
    cj_w_key(&w, "code");
    if (u->has_code) cj_w_int(&w, u->code);
    else cj_w_null(&w);
    cj_doc *d = u->extra_json ? cj_read(u->extra_json, strlen(u->extra_json), NULL) : NULL;
    cj_val *root = cj_doc_get_root(d);
    for (size_t i = 0; cj_is_obj(root) && i < cj_obj_size(root); i++) {
        cj_w_key(&w, cj_get_str(cj_obj_key_at(root, i)));
        cj_w_val(&w, cj_obj_val_at(root, i));
    }
    cj_doc_free(d);
    cj_w_obj_end(&w);
    push_event(c, CC_EV_QR_LOGIN, (cc_req)u->gen, u->phase, u->message[0] ? dup_str(u->message) : NULL,
               cj_w_finish(&w, NULL));
}

/* 状态机持锁调用：把兑换排进后台线程（与登录、退出串行） */
static bool qrl_on_redeem(void *ctx, uint64_t gen) {
    cc_core *c = (cc_core *)ctx;
    cmd *m = calloc(1, sizeof *m);
    if (!m) return false;
    m->kind = CMD_QR_REDEEM;
    m->sess = gen;
    cc_mutex_lock(&c->mu);
    if (c->tail) c->tail->next = m;
    else c->head = m;
    c->tail = m;
    cc_cond_signal(&c->cv);
    cc_mutex_unlock(&c->mu);
    return true;
}

static void wipe_buf(char *p, size_t n) {
    volatile char *v = p;
    while (n--) *v++ = 0;
}

/* 后台线程：兑换登录码并建立会话（同密码登录：会话、账号本地数据） */
static void run_qr_redeem(cc_core *c, cmd *m) {
    char code[1024];
    cc_net_cancel *tok = NULL;
    if (!c->qrl || !cc_qrl_redeem_begin(c->qrl, m->sess, code, sizeof code, &tok)) return; /* 已取消或换代 */
    if (cc_auth_logged_in(c->auth, NULL)) { /* 期间已用其他方式登录：不兑换、不顶掉现有会话 */
        wipe_buf(code, sizeof code);
        cc_qrl_redeem_end(c->qrl, m->sess, CC_QRL_REDEEM_SUPERSEDED, NULL, NULL);
        return;
    }
    cc_api_result r;
    int rc = cc_auth_do_qr_redeem(c->auth, code, tok, &r);
    wipe_buf(code, sizeof code);
    if (rc == 0) {
        cc_session_info si;
        cc_auth_get(c->auth, &si);
        core_account_on_login(c, &si); /* 与密码登录相同（T092 复核：此前漏了图片缓存目录与会话列表同步） */
        char *user = cc_auth_user_json(c->auth);
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "user");
        if (user) cj_w_raw(&w, user, strlen(user));
        else cj_w_null(&w);
        cj_w_key(&w, "device_id");
        cj_w_str(&w, si.device_id[0] ? si.device_id : NULL);
        cj_w_obj_end(&w);
        free(user);
        char *extra = cj_w_finish(&w, NULL);
        cc_qrl_redeem_end(c->qrl, m->sess, CC_QRL_REDEEM_OK, NULL, extra);
        free(extra);
    } else {
        cc_qrl_redeem_end(c->qrl, m->sess, CC_QRL_REDEEM_FAILED, &r, NULL);
    }
    cc_api_result_free_secret(&r);
}

int cc_qr_login_start(cc_core *c) {
    if (!c || !c->api || !c->auth) return CC_ERR_INVALID;
    if (cc_auth_logged_in(c->auth, NULL)) return CC_ERR_BUSY;
    if (!c->qrl) {
        cc_qrl_config qc;
        memset(&qc, 0, sizeof qc);
        qc.api = c->api;
        qc.net = c->net;
        qc.ws_url = c->ws_url;
        cc_api_client_info(c->api, &qc.platform, &qc.version, &qc.build);
        qc.hooks.on_update = qrl_on_update;
        qc.hooks.on_redeem = qrl_on_redeem;
        qc.hooks.ctx = c;
        c->qrl = cc_qrl_create(&qc);
        if (!c->qrl) return CC_ERR_NOMEM;
    }
    return cc_qrl_start(c->qrl) ? 0 : CC_ERR_NOMEM;
}

void cc_qr_login_cancel(cc_core *c) {
    if (c) cc_qrl_cancel(c->qrl);
}

int cc_qr_login_retry(cc_core *c) { return c && c->qrl ? cc_qrl_retry(c->qrl) : CC_ERR_INVALID; }

void cc_qr_login_status_get(cc_core *c, cc_qr_login_status *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (c) cc_qrl_status(c->qrl, out);
}

int cc_qr_matrix(const char *text, uint8_t *modules, size_t cap, int *size) {
    if (size) *size = 0;
    if (!text || !modules || !size) return CC_ERR_INVALID;
    cc_qr *q = malloc(sizeof *q);
    if (!q) return CC_ERR_NOMEM;
    int rc = cc_qr_encode((const uint8_t *)text, strlen(text), CC_QR_ECC_M, -1, q);
    if (rc == 0) {
        size_t n = (size_t)q->size * (size_t)q->size;
        if (n > cap) {
            rc = CC_ERR_TOO_BIG;
        } else {
            memcpy(modules, q->modules, n);
            *size = q->size;
        }
    }
    free(q);
    return rc;
}

/* ---------------------------------------------------------------- 更新检查与下载（T018，见 update.h） */

static void core_update_emit(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload) {
    push_event((cc_core *)ctx, kind, req, code, message, payload);
}

static void core_update_create(cc_core *c, const cc_config *cfg) {
    char channel[48];
    if (!c->api || cc_upd_channel(cfg->edition ? cfg->edition : cc_build_edition(), cfg->platform, /* NULL 按编译版本（同 T017） */
                                     cc_upd_build_is_arm64(), channel, sizeof channel) != 0) {
        cc_log(CC_LOG_WARN, "update", "update check unavailable (no api or unknown edition)");
        return;
    }
    char *dir = NULL;
    if (c->data_dir) {
        size_t dl = strlen(c->data_dir);
        bool sep = c->data_dir[dl - 1] == '/' || c->data_dir[dl - 1] == '\\';
        dir = malloc(dl + 10);
        if (dir) snprintf(dir, dl + 10, "%s%s%s", c->data_dir, sep ? "" : PATH_SEP, "updates");
    }
    cc_upd_config uc;
    memset(&uc, 0, sizeof uc);
    uc.net = c->net;
    uc.api = c->api;
    uc.platform = cfg->platform ? cfg->platform : "";
    uc.channel = channel;
    uc.version = cfg->app_version;
    uc.build = cfg->build_number;
    uc.dir = dir;
    uc.emit = core_update_emit;
    uc.ctx = c;
    c->upd = cc_upd_create(&uc);
    free(dir);
}

static void core_update_destroy(cc_core *c) {
    cc_upd_destroy(c->upd);
    c->upd = NULL;
}

static cc_req core_update_req(cc_core *c) {
    cc_mutex_lock(&c->mu);
    cc_req req = ++c->next_req;
    cc_mutex_unlock(&c->mu);
    return req;
}

int cc_update_start(cc_core *c, const cc_update_opts *opts) {
    return c && c->upd ? cc_upd_start(c->upd, opts) : CC_ERR_INVALID;
}

void cc_update_stop(cc_core *c) {
    if (c) cc_upd_stop(c->upd);
}

void cc_update_set_auto_download(cc_core *c, bool on) {
    if (c) cc_upd_set_auto_download(c->upd, on);
}

cc_req cc_update_check(cc_core *c) {
    if (!c || !c->upd) return 0;
    cc_req req = core_update_req(c);
    return cc_upd_check(c->upd, req) == 0 ? req : 0;
}

cc_req cc_update_download(cc_core *c) {
    if (!c || !c->upd) return 0;
    cc_req req = core_update_req(c);
    return cc_upd_download(c->upd, req) == 0 ? req : 0;
}

bool cc_update_cancel(cc_core *c) { return c ? cc_upd_cancel(c->upd) : false; }

void cc_update_status_get(cc_core *c, cc_update_status *out) {
    if (!out) return;
    cc_upd_status(c ? c->upd : NULL, out);
}

/* ---------------------------------------------------------------- 会话列表同步（T080） */

/* 规则见 chatly_core.h “会话列表同步”与 chat_sync.h。命令（CMD_CHATS，code 为 CC_CS_CMD_*）都在后台线程串行执行。 */

static int cs_h_call(void *ctx, const cc_api_req *q, cc_api_result *r) {
    cc_core *c = (cc_core *)ctx;
    if (!c->auth) {
        memset(r, 0, sizeof *r);
        r->fail = CC_FAIL_UNKNOWN;
        r->net_err = CC_ERR_INVALID;
        snprintf(r->message, sizeof r->message, "未配置 API 地址");
        return -1;
    }
    return cc_auth_call(c->auth, q, r, 0);
}

static uint64_t cs_h_session(void *ctx, char *uid, size_t cap) {
    cc_core *c = (cc_core *)ctx;
    if (uid && cap) uid[0] = 0;
    uint64_t sess = 0;
    if (!c->auth || !cc_auth_logged_in(c->auth, &sess)) return 0;
    if (uid && cap) {
        cc_session_info si;
        cc_auth_get(c->auth, &si);
        snprintf(uid, cap, "%s", si.user_id);
    }
    return sess;
}

static cc_db *cs_h_db(void *ctx) {
    cc_core *c = (cc_core *)ctx;
    cc_mutex_lock(&c->db_mu);
    cc_db *db = c->db; /* 只有后台线程替换 c->db：本模块只在后台线程用它，且每次网络调用之后重新取 */
    cc_mutex_unlock(&c->db_mu);
    return db;
}

static cc_snap_hub *cs_h_hub(void *ctx) { return core_snap((cc_core *)ctx, true); }

static void cs_h_emit(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload) {
    cc_core *c = (cc_core *)ctx;
    if (kind == CC_EV_CHAT_SETTINGS && c->snd) snd_enqueue(c, CC_SEND_CMD_MODE, NULL, 0); /* T082：运行模式可能已知 */
    push_event(c, kind, req, code, message, payload);
}

static void cs_h_emit_fail(void *ctx, cc_req req, const cc_api_result *r, const char *extra) {
    cc_core *c = (cc_core *)ctx;
    if (r->fail == CC_FAIL_UPGRADE_REQUIRED) cc_upd_upgrade_required(c->upd); /* T018 */
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "fail");
    cj_w_int(&w, r->fail);
    cj_w_key(&w, "kind");
    cj_w_str(&w, cc_api_fail_name(r->fail));
    cj_w_key(&w, "status");
    cj_w_int(&w, r->status);
    cj_w_key(&w, "code");
    if (r->has_code) cj_w_int(&w, r->code);
    else cj_w_null(&w);
    cj_w_key(&w, "server_message");
    cj_w_str(&w, r->server_message && r->message[0] ? r->message : NULL);
    cj_w_obj_end(&w);
    char *base = cj_w_finish(&w, NULL);
    char *payload = base;
    if (base && extra && *extra) { /* 把 extra（"k":v,…）拼进对象末尾 */
        size_t bl = strlen(base), el = strlen(extra);
        payload = malloc(bl + el + 2);
        if (payload) {
            memcpy(payload, base, bl - 1);
            payload[bl - 1] = ',';
            memcpy(payload + bl, extra, el);
            payload[bl + el] = '}';
            payload[bl + el + 1] = 0;
        }
        free(base);
    }
    int32_t ec = r->has_code && r->code != 0 && r->code >= INT32_MIN && r->code <= INT32_MAX ? (int32_t)r->code
                 : r->net_err ? r->net_err : (int32_t)r->status;
    push_event(c, CC_EV_FAILED, req, ec, dup_str(r->message), payload);
}

/* 022 T050：他人新消息（后台线程、cs 锁外）：排一条自动下载命令，实际判断与下载在命令里做 */
static void cs_h_new_message(void *ctx, bool is_group, const char *event_json, uint64_t sess) {
    cc_core *c = (cc_core *)ctx;
    cmd *m = c && event_json ? calloc(1, sizeof *m) : NULL;
    if (!m) return;
    m->kind = CC_CM_CMD_AUTODL;
    m->code = is_group ? 1 : 0;
    m->sess = sess;
    m->a = dup_str(event_json);
    m->cancel = cc_net_cancel_new();
    if (!m->a || !m->cancel) {
        free_cmd(m);
        return;
    }
    cc_mutex_lock(&c->mu);
    if (c->tail) c->tail->next = m;
    else c->head = m;
    c->tail = m;
    cc_cond_signal(&c->cv);
    cc_mutex_unlock(&c->mu);
}

static cmd *cs_cmd_new(int sub, const char *a, const char *b, const char *x) {
    cmd *m = calloc(1, sizeof *m);
    if (!m) return NULL;
    m->kind = CMD_CHATS;
    m->code = sub;
    m->a = dup_str(a);
    m->b = dup_str(b);
    m->c = dup_str(x);
    m->cancel = cc_net_cancel_new();
    if ((a && !m->a) || (b && !m->b) || (x && !m->c) || !m->cancel) {
        free_cmd(m);
        return NULL;
    }
    return m;
}

static bool cs_h_enqueue(void *ctx, int sub, const char *a, const char *b, const char *x, uint64_t sess) {
    cc_core *c = (cc_core *)ctx;
    cmd *m = cs_cmd_new(sub, a, b, x);
    if (!m) return false;
    m->sess = sess;
    cc_mutex_lock(&c->mu);
    if (c->tail) c->tail->next = m;
    else c->head = m;
    c->tail = m;
    cc_cond_signal(&c->cv);
    cc_mutex_unlock(&c->mu);
    return true;
}

static cc_req cs_h_submit(void *ctx, int sub, const char *a, const char *b, const char *x) {
    cc_core *c = (cc_core *)ctx;
    cmd *m = cs_cmd_new(sub, a, b, x);
    if (!m) return 0;
    cc_mutex_lock(&c->mu);
    cc_req req = m->req = ++c->next_req;
    if (c->tail) c->tail->next = m;
    else c->head = m;
    c->tail = m;
    cc_cond_signal(&c->cv);
    cc_mutex_unlock(&c->mu);
    return req; /* 解锁后 m 可能已被执行并释放 */
}

static void cs_h_set_rooms(void *ctx, const char *const *ids, size_t n) {
    cc_core *c = (cc_core *)ctx;
    if (c->ws) cc_wss_set_rooms(c->ws, ids, n);
}

static char *cs_h_draft(void *ctx, const char *room_id) {
    cc_core *c = (cc_core *)ctx;
    cc_mutex_lock(&c->db_mu);
    char *s = c->db ? cc_db_draft_preview(c->db, room_id) : NULL; /* 只要摘要：发布时不复制全文 */
    cc_mutex_unlock(&c->db_mu);
    return s;
}

static int cs_h_last_delivery(void *ctx, const char *room_id, int64_t lm_us, char **pending_json) {
    cc_core *c = (cc_core *)ctx;
    /* 上传待发行（T032）与发送管线的待发行取更新的一条：先取上传的，再只要比它更新的发送待发行 */
    int64_t at_us = 0;
    char *at_json = NULL;
    int at = cc_at_room_latest(c->at, room_id, lm_us, &at_us, pending_json ? &at_json : NULL);
    int st = cc_send_room_latest(c->snd, room_id, at >= 0 ? at_us : lm_us, pending_json);
    if (st >= 0) {
        free(at_json);
        return st;
    }
    if (pending_json) *pending_json = at_json;
    return at;
}

/* 本人末条是否已被他人读到（同 Android lastMessageReadByOthers）：本次登录收到的他人水位不早于它，
 * 或本地缓存的这条消息 status 为 "read"（历史接口回的投递状态） */
static bool cs_h_peer_read(void *ctx, const char *room_id, const char *lm_id, int64_t lm_us) {
    cc_core *c = (cc_core *)ctx;
    if (lm_us > 0 && cc_rs_peer_until(c->rs, room_id, NULL) >= lm_us) return true;
    if (!lm_id) return false;
    /* 发布路径上不碰磁盘：只查 db 的内存镜像（写入服务端行时顺带记下的 status "read"；T031 复核 1） */
    cc_mutex_lock(&c->db_mu);
    bool read = c->db && cc_db_msg_read_known(c->db, room_id, lm_id);
    cc_mutex_unlock(&c->db_mu);
    return read;
}

static bool cs_h_reading(void *ctx, const char *room_id) { return cc_rs_reading(((cc_core *)ctx)->rs, room_id); }

static void core_cs_create(cc_core *c) {
    cc_cs_host h = { c, cs_h_call, cs_h_session, cs_h_db, cs_h_hub, cs_h_emit, cs_h_emit_fail,
                     cs_h_enqueue, cs_h_submit, cs_h_set_rooms, cs_h_draft, cs_h_cutoffs, cs_h_last_delivery,
                     cs_h_peer_read, cs_h_new_message, cs_h_typing, cs_h_reading };
    c->cs = cc_cs_new(&h);
    if (!c->cs) cc_log(CC_LOG_ERROR, "chats", "create: out of memory, chat list sync disabled");
}

static void core_cs_run(cc_core *c, cmd *m) {
    if (!c->cs) {
        if (m->req) push_event(c, CC_EV_FAILED, m->req, CC_ERR_NOMEM, dup_str("内存不足"), NULL);
        return;
    }
    cc_cs_run(c->cs, m->code, m->req, m->a, m->b, m->c, m->sess, m->cancel);
}

static void core_cs_on_login(cc_core *c) {
    if (c->cs && c->auth) cc_cs_on_login(c->cs, cc_auth_session_id(c->auth));
}

static void core_cs_reset(cc_core *c) { cc_cs_reset(c->cs); }

static void core_cs_cancelled(cc_core *c, cmd *m) {
    if (c->cs && m->code == CC_CS_CMD_OP) cc_cs_op_cancelled(c->cs, m->b);
}

static bool core_cs_ws_event(cc_core *c, int kind, const char *text, size_t len) {
    return c->cs && c->auth && cc_cs_ws_event(c->cs, kind, text, len, cc_auth_session_id(c->auth));
}

static void core_cs_ws_ready(cc_core *c, bool reconnect) {
    if (c->cs && c->auth) cc_cs_ws_ready(c->cs, reconnect, cc_auth_session_id(c->auth));
}

static void core_cs_ws_down(cc_core *c) { cc_cs_ws_down(c->cs); }

/* run_view_load 的会话列表分支：同步模块可用时由它按模型发布；返回 false 走原来的缓存装配 */
static bool core_cs_view_load(cc_core *c, cmd *m) {
    if (!c->cs || !c->auth) return false;
    uint64_t sess = 0;
    if (!cc_auth_logged_in(c->auth, &sess)) return false;
    cc_mutex_lock(&c->db_mu);
    bool open = c->db != NULL;
    cc_mutex_unlock(&c->db_mu);
    if (!open) return false; /* 账号数据没打开：按原来的规则以 CC_ERR_CLOSED 失败 */
    size_t count = 0;
    uint64_t gen = 0;
    int rc = cc_cs_load_cached(c->cs, sess, &count, &gen);
    if (rc != 0) {
        push_api_fail(c, m->req, CC_FAIL_UNKNOWN, 0, false, 0, rc, "读取本地缓存失败");
        return true;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "generation");
    cj_w_int(&w, (int64_t)gen);
    cj_w_key(&w, "count");
    cj_w_int(&w, (int64_t)count);
    cj_w_key(&w, "skipped");
    cj_w_int(&w, 0);
    cj_w_obj_end(&w);
    push_done(c, m->req, 0, &w);
    return true;
}

static bool room_arg_ok(const char *id) { return id && *id && strlen(id) <= CC_DB_ID_MAX; }

cc_req cc_chat_list_sync(cc_core *c) {
    if (!c || !c->cs) return 0;
    char bits[16];
    snprintf(bits, sizeof bits, "%u", (unsigned)CC_CS_SYNC_ALL);
    return cs_h_submit(c, CC_CS_CMD_SYNC, NULL, bits, NULL);
}

cc_req cc_chat_set_pinned(cc_core *c, const char *room_id, bool pinned) {
    return c && room_arg_ok(room_id) ? cc_cs_op(c->cs, CC_CS_OP_PIN, room_id, pinned ? 1 : 0, NULL) : 0;
}

cc_req cc_chat_set_notify(cc_core *c, const char *room_id, int mode, int64_t mute_seconds) {
    if (!c || !room_arg_ok(room_id) || mode < CC_NOTIFY_ALL || mode > CC_NOTIFY_MUTED || mute_seconds < 0) return 0;
    char arg[32];
    snprintf(arg, sizeof arg, "%lld", (long long)(mode == CC_NOTIFY_MUTED ? mute_seconds : 0));
    return cc_cs_op(c->cs, CC_CS_OP_NOTIFY, room_id, mode, arg);
}

cc_req cc_chat_set_archived(cc_core *c, const char *room_id, bool archived) {
    return c && room_arg_ok(room_id) ? cc_cs_op(c->cs, CC_CS_OP_ARCHIVE, room_id, archived ? 1 : 0, NULL) : 0;
}

cc_req cc_chat_set_marked_unread(cc_core *c, const char *room_id, bool marked) {
    return c && room_arg_ok(room_id) ? cc_cs_op(c->cs, CC_CS_OP_UNREAD, room_id, marked ? 1 : 0, NULL) : 0;
}

cc_req cc_chat_read_all(cc_core *c) { return c ? cc_cs_op(c->cs, CC_CS_OP_READ_ALL, NULL, 0, NULL) : 0; }

cc_req cc_chat_folder_create(cc_core *c, const char *folder_json) {
    return c ? cc_cs_op(c->cs, CC_CS_OP_FOLDER_CREATE, NULL, 0, folder_json) : 0;
}

cc_req cc_chat_folder_update(cc_core *c, const char *folder_id, const char *patch_json) {
    return c && room_arg_ok(folder_id) ? cc_cs_op(c->cs, CC_CS_OP_FOLDER_UPDATE, folder_id, 0, patch_json) : 0;
}

cc_req cc_chat_folder_delete(cc_core *c, const char *folder_id) {
    return c && room_arg_ok(folder_id) ? cc_cs_op(c->cs, CC_CS_OP_FOLDER_DELETE, folder_id, 0, NULL) : 0;
}

cc_req cc_chat_folders_reorder(cc_core *c, const char *const *folder_ids, size_t n) {
    if (!c || !n || !folder_ids) return 0;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "folder_ids");
    cj_w_arr_begin(&w);
    bool ok = true;
    for (size_t i = 0; i < n; i++) {
        if (!room_arg_ok(folder_ids[i])) ok = false;
        else cj_w_str(&w, folder_ids[i]);
    }
    cj_w_arr_end(&w);
    cj_w_obj_end(&w);
    char *arg = cj_w_finish(&w, NULL);
    cc_req r = ok && arg ? cc_cs_op(c->cs, CC_CS_OP_FOLDER_ORDER, NULL, 0, arg) : 0;
    free(arg);
    return r;
}

int cc_chat_general_settings(cc_core *c, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    if (!c) return CC_ERR_INVALID;
    return cc_cs_settings(c->cs, buf, cap);
}

/* ---------------------------------------------------------------- 时间线同步（T081） */

static int tl_op_call(void *ctx, const cc_api_req *q, cc_api_result *r) {
    cc_core *c = (cc_core *)ctx;
    uint64_t sess = 0;
    memset(r, 0, sizeof *r);
    if (!c->auth || !cc_auth_logged_in(c->auth, &sess)) {
        r->fail = CC_FAIL_UNAUTHORIZED;
        snprintf(r->message, sizeof r->message, "未登录");
        return -1;
    }
    int rc = cc_auth_call(c->auth, q, r, 0);
    if (cc_auth_session_id(c->auth) != sess) { /* 期间会话结束或换了账号：结果不属于当前会话 */
        cc_api_result_free(r);
        memset(r, 0, sizeof *r);
        r->fail = CC_FAIL_CANCELLED;
        r->net_err = CC_ERR_ABORTED;
        snprintf(r->message, sizeof r->message, "会话已变化");
        return -1;
    }
    return rc;
}

/* 后台线程：attach / detach 只在本线程上发生，读到的 db 到下一次可能结束会话的调用（请求）之前有效 */
static struct cc_db *tl_op_db(void *ctx) {
    cc_core *c = (cc_core *)ctx;
    cc_mutex_lock(&c->db_mu);
    cc_db *db = c->db;
    cc_mutex_unlock(&c->db_mu);
    return db;
}

static struct cc_snap_hub *tl_op_hub(void *ctx) { return core_snap((cc_core *)ctx, true); }

static void tl_op_emit(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload) {
    push_event((cc_core *)ctx, kind, req, code, message, payload);
}

static void tl_op_fail(void *ctx, cc_req req, const cc_api_result *r) { push_result_fail((cc_core *)ctx, req, r, NULL); }

static void tl_op_fail_local(void *ctx, cc_req req, int fail, int code, const char *msg) {
    push_api_fail((cc_core *)ctx, req, fail, 0, false, 0, code, msg);
}

/* 内部命令（req 为 0）：a 为 room_id 或推送原文 */
static void tl_enqueue_raw(cc_core *c, int kind, const char *a, size_t alen, int code, uint64_t epoch) {
    cmd *m = calloc(1, sizeof *m);
    if (m && a) {
        m->a = malloc(alen + 1);
        if (m->a) {
            memcpy(m->a, a, alen);
            m->a[alen] = 0;
        }
    }
    if (!m || (a && !m->a)) {
        free(m);
        cc_log(CC_LOG_ERROR, "timeline", "enqueue kind=%d: out of memory", kind);
        return;
    }
    m->kind = kind;
    m->code = code;
    m->sess = epoch;
    cc_mutex_lock(&c->mu);
    if (kind == CC_TL_CMD_WS && c->tl_ws_queued >= 512) {
        bool log_now = !c->tl_ws_overflow_logged;
        c->tl_ws_overflow_logged = true;
        cc_mutex_unlock(&c->mu);
        free_cmd(m);
        if (log_now) cc_log(CC_LOG_WARN, "timeline", "ws event queue capped at 512, scheduling catchup");
        cc_tl_ws_ready(core_tl(c, false));
        return;
    }
    if (kind == CC_TL_CMD_WS) c->tl_ws_queued++;
    if (c->tail) c->tail->next = m;
    else c->head = m;
    c->tail = m;
    cc_cond_signal(&c->cv);
    cc_mutex_unlock(&c->mu);
}

static void tl_op_enqueue(void *ctx, int kind, const char *room, int code, uint64_t epoch) {
    tl_enqueue_raw((cc_core *)ctx, kind, room, room ? strlen(room) : 0, code, epoch);
}

/* 消息运行模式（会话列表同步拉到的通用设置） */
static int tl_op_relay_only(void *ctx) {
    cc_core *c = (cc_core *)ctx;
    return c->cs ? cc_cs_relay_only(c->cs) : -1;
}

/* 补拉定时重试：记下最早的到点时刻，唤醒后台线程按它定时等待 */
static void tl_op_schedule(void *ctx, uint64_t due) {
    cc_core *c = (cc_core *)ctx;
    cc_mutex_lock(&c->mu);
    if (!c->tl_due || due < c->tl_due) c->tl_due = due ? due : 1;
    cc_cond_signal(&c->cv);
    cc_mutex_unlock(&c->mu);
}

/* 截断点：会话列表快照里的 max(history_cleared_at, chat_deleted_at)（毫秒精度向下取整：宁可少删，db 的截断按微秒） */
static int64_t tl_op_cutoff(void *ctx, const char *room) {
    const cc_chat_list_view *v = cc_snap_chats_acquire(core_snap((cc_core *)ctx, false));
    int64_t cut = 0;
    for (size_t i = 0; v && i < v->count; i++) {
        const cc_chat *ch = &v->rows[i].chat;
        if (ch->room_id && strcmp(ch->room_id, room) == 0) {
            int64_t ms = ch->history_cleared_at_ms > ch->chat_deleted_at_ms ? ch->history_cleared_at_ms : ch->chat_deleted_at_ms;
            cut = ms > 0 ? ms * 1000 : 0;
            break;
        }
    }
    cc_chat_list_release(v);
    return cut;
}

/* 未读数：会话列表快照里的 unread_count（打开时定首页大小用） */
static int tl_op_unread(void *ctx, const char *room) {
    const cc_chat_list_view *v = cc_snap_chats_acquire(core_snap((cc_core *)ctx, false));
    int n = 0;
    for (size_t i = 0; v && i < v->count; i++) {
        const cc_chat *ch = &v->rows[i].chat;
        if (ch->room_id && strcmp(ch->room_id, room) == 0) {
            n = ch->unread_count > 0 ? ch->unread_count : 0;
            break;
        }
    }
    cc_chat_list_release(v);
    return n;
}

static cc_tl *core_tl(cc_core *c, bool create) {
#if defined(__GNUC__) || defined(__clang__)
    cc_tl *t = __atomic_load_n(&c->tl, __ATOMIC_ACQUIRE);
#elif defined(_MSC_VER)
    cc_tl *t = (cc_tl *)InterlockedCompareExchangePointer((void *volatile *)&c->tl, NULL, NULL);
#else
#error "core_tl 需要 GCC/Clang __atomic 或 MSVC Interlocked"
#endif
    if (t || !create) return t;
    cc_tl_ops ops = { c, tl_op_call, tl_op_db, tl_op_hub, tl_op_emit, tl_op_fail, tl_op_fail_local, tl_op_enqueue,
                      tl_op_cutoff, tl_op_relay_only, tl_op_schedule, tl_op_pending, tl_op_decorate, tl_op_unread };
    cc_tl *mine = cc_tl_new(&ops);
    if (!mine) return NULL;
#if defined(__GNUC__) || defined(__clang__)
    cc_tl *expected = NULL;
    if (__atomic_compare_exchange_n(&c->tl, &expected, mine, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return mine;
    cc_tl_free(mine);
    return expected;
#else
    cc_tl *prev = (cc_tl *)InterlockedCompareExchangePointer((void *volatile *)&c->tl, mine, NULL);
    if (!prev) return mine;
    cc_tl_free(mine);
    return prev;
#endif
}

static void core_tl_run(cc_core *c, cmd *m) {
    cc_tl *tl = core_tl(c, false);
    if (!tl) {
        if (m->req) push_api_fail(c, m->req, CC_FAIL_CANCELLED, 0, false, 0, CC_ERR_ABORTED, "会话没有打开");
        return;
    }
    cc_tl_run(tl, m->kind, m->req, m->a, m->b, m->code, m->sess, m->cancel);
}

/* 打开的时间线房间 → WS 额外订阅（不在会话列表里的房间也要 join 才收得到实时消息；T080 复核中1） */
static void core_tl_push_rooms(cc_core *c) {
    if (!c->ws) return;
    cc_tl *tl = core_tl(c, false);
    cc_mutex_lock(&c->tlrooms_mu);
    size_t n = 0;
    char **v = tl ? cc_tl_open_rooms(tl, &n) : NULL;
    if (!tl || v) cc_wss_set_extra_rooms(c->ws, (const char *const *)v, n); /* 内存不足时保留原集合 */
    for (size_t i = 0; i < n; i++) free(v[i]);
    free(v);
    cc_mutex_unlock(&c->tlrooms_mu);
}

static void core_tl_reset(cc_core *c) {
    cc_tl_reset(core_tl(c, false));
    core_tl_push_rooms(c);
}

static void core_tl_cancelled(cc_core *c, cmd *m) { cc_tl_cancelled(core_tl(c, false), m->a, m->req); }

static void core_tl_free(cc_core *c) {
    cc_tl_free(c->tl);
    c->tl = NULL;
}

static void core_tl_close(cc_core *c, const char *room_id) {
    if (cc_tl_close(core_tl(c, false), room_id)) core_tl_push_rooms(c);
}

/* WS 会话线程：打开的会话的 message / message_update 交给后台线程（与其他命令串行） */
static void core_tl_ws_event(cc_core *c, int channel, int kind, const char *text, size_t len, const cj_val *root) {
    if (channel != CC_WS_SESSION || (kind != CC_WSE_MESSAGE && kind != CC_WSE_MESSAGE_UPDATE)) return;
    cc_tl *tl = core_tl(c, false);
    const char *room = cj_get_str(cj_obj_get(root, "room_id"));
    if (tl && room && cc_tl_is_open(tl, room)) tl_enqueue_raw(c, CC_TL_CMD_WS, text, len, kind, 0);
}

static void core_tl_ws_ready(cc_core *c, int channel) {
    if (channel == CC_WS_SESSION) cc_tl_ws_ready(core_tl(c, false));
}

/* 界面线程：带请求号与 epoch 的命令 */
static cc_req tl_submit(cc_core *c, int kind, const char *room, const char *b, uint64_t epoch) {
    cmd *m = calloc(1, sizeof *m);
    if (!m) return 0;
    m->kind = kind;
    m->a = dup_str(room);
    m->b = dup_str(b);
    m->sess = epoch;
    m->cancel = cc_net_cancel_new();
    if (!m->a || (b && !m->b) || !m->cancel) {
        free_cmd(m);
        return 0;
    }
    cc_mutex_lock(&c->mu);
    cc_req req = m->req = ++c->next_req;
    if (c->tail) c->tail->next = m;
    else c->head = m;
    c->tail = m;
    cc_cond_signal(&c->cv);
    cc_mutex_unlock(&c->mu);
    return req;
}

static cc_req tl_submit_cb(void *ctx, int kind, const char *room, uint64_t epoch) {
    return tl_submit((cc_core *)ctx, kind, room, NULL, epoch);
}

/* 服务端 ID 字符集（UUID、字母数字与 -_）：ID 会拼进路径，点号、斜杠、问号之类可能指到别的接口 */
static bool id_chars_ok(const char *s) {
    for (; *s; s++) {
        char ch = *s;
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_'))
            return false;
    }
    return true;
}

static bool tl_room_ok(cc_core *c, const char *room_id) {
    return c && c->auth && room_id && *room_id && strlen(room_id) <= CC_DB_ID_MAX && id_chars_ok(room_id) &&
           cc_auth_logged_in(c->auth, NULL);
}

cc_req cc_timeline_open(cc_core *c, const char *room_id) {
    if (!tl_room_ok(c, room_id)) return 0;
    cc_tl *tl = core_tl(c, true);
    uint64_t epoch = 0;
    if (!tl || cc_tl_register(tl, room_id, &epoch) != 0) return 0;
    core_tl_push_rooms(c); /* 不在会话列表里的房间也 join；被 LRU 关闭的移出 */
    return tl_submit(c, CC_TL_CMD_OPEN, room_id, NULL, epoch);
}

cc_req cc_timeline_load_older(cc_core *c, const char *room_id) {
    if (!tl_room_ok(c, room_id)) return 0;
    return cc_tl_coalesce(core_tl(c, false), room_id, true, tl_submit_cb, c);
}

cc_req cc_timeline_load_newer(cc_core *c, const char *room_id) {
    if (!tl_room_ok(c, room_id)) return 0;
    return cc_tl_coalesce(core_tl(c, false), room_id, false, tl_submit_cb, c);
}

cc_req cc_timeline_jump(cc_core *c, const char *room_id, const char *message_id) {
    if (!tl_room_ok(c, room_id) || !message_id || !*message_id || strlen(message_id) > CC_DB_ID_MAX) return 0;
    uint64_t epoch = 0;
    if (cc_tl_bump(core_tl(c, false), room_id, &epoch) != 0) return 0;
    return tl_submit(c, CC_TL_CMD_AROUND, room_id, message_id, epoch);
}

/* 测试用：房间在 WS 订阅集合里的情况（bit 0 会话列表，bit 1 额外订阅；没有 WS 为 0） */
int cc_core_test_ws_room(cc_core *c, const char *room);
int cc_core_test_ws_room(cc_core *c, const char *room) { return c ? cc_wss_test_room(c->ws, room) : 0; }

/* 测试用：时间线模块（没有打开过会话时为 NULL） */
struct cc_tl *cc_core_test_tl(cc_core *c);
struct cc_tl *cc_core_test_tl(cc_core *c) { return c ? core_tl(c, false) : NULL; }

/* ---------------------------------------------------------------- 图片管线（022 T092） */
/* 规则见 chatly_core.h “图片管线”与 img.h。磁盘缓存目录：<data_dir>/accounts/<账号>/media（与 store.c 账号目录同一编码），
 * 只在账号数据已打开（本实例持有账号目录锁）时启用。 */

static int img_h_call(void *ctx, const cc_api_req *q, cc_api_result *r) { return tl_op_call(ctx, q, r); }

static void img_h_ready(void *ctx, size_t pending) {
    push_event((cc_core *)ctx, CC_EV_IMAGE_READY, 0, (int32_t)(pending > INT32_MAX ? INT32_MAX : pending), NULL, NULL);
}

static cc_req img_h_new_req(void *ctx) {
    cc_core *c = (cc_core *)ctx;
    cc_mutex_lock(&c->mu);
    cc_req req = ++c->next_req;
    cc_mutex_unlock(&c->mu);
    return req;
}

static void core_img_create(cc_core *c) {
    cc_img_host h = { c, img_h_call, c->net, img_h_ready, img_h_new_req };
    c->img = cc_img_new(&h);
    if (!c->img) cc_log(CC_LOG_ERROR, "image", "create: out of memory, image pipeline disabled");
}

/* <数据目录>/accounts/<编码后的账号>/media（malloc） */
static char *core_media_dir(cc_core *c, const char *account) {
    if (!c->data_dir || !account || !*account) return NULL;
    char enc[66];
    cc_store_encode_name(account, enc);
    size_t n = strlen(c->data_dir) + strlen(enc) + 32;
    char *dir = malloc(n);
    if (dir) snprintf(dir, n, "%s" PATH_SEP "accounts" PATH_SEP "%s" PATH_SEP "media", c->data_dir, enc);
    return dir;
}

static char *core_acct_dir(cc_core *c);

static void core_img_on_login(cc_core *c) {
    if (!c->img) return;
    char *dir = NULL;
    cc_mutex_lock(&c->db_mu);
    if (c->db && c->db_account) dir = core_media_dir(c, c->db_account); /* 账号数据开着：持有该账号的存储锁 */
    cc_mutex_unlock(&c->db_mu);
    /* NULL：没有磁盘缓存，请求以 CC_IMAGE_FAILED 结束。上次手动退出没删完（留着 media-clear.dat）的只在这里、
     * 持有本账号存储锁时接着删；别的账号的标记留给它们自己下次登录（可能有另一个实例正在用那个目录）。 */
    cc_img_attach(c->img, dir);
    if (dir) {
        char *acct = core_acct_dir(c);
        if (acct) cc_cm_prune_dl(acct, CC_CM_DL_MAX_BYTES, CC_CM_DL_MAX_AGE_S);
        free(acct);
    }
    free(dir);
}

/* 账号数据没打开时的手动退出：与 cc_db_wipe_account_caches 一致，先取该账号的存储锁——拿到了（没有别的实例在用）
 * 按目录删图片缓存（删不掉留标记，该账号下次登录再删）；拿不到（另一个实例占用：CC_ERR_BUSY，或更新版本的数据等）
 * 只写 media-clear.dat、不删，绝不删别的实例正在用的目录，由之后打开该账号的实例在 attach 时删。 */
static void core_img_wipe_account(cc_core *c, const char *account) {
    char *dir = core_media_dir(c, account);
    if (!dir) return;
    if (!cc_path_exists(dir)) {
        free(dir);
        return;
    }
    cc_store *st = NULL;
    int lrc = cc_store_open(c->data_dir, account, &st);
    if (lrc == 0) {
        int rc = cc_img_wipe_dir(dir);
        cc_store_close(st);
        if (rc != 0) cc_log(CC_LOG_WARN, "image", "wipe media cache without db rc=%d (marked, retry on next login)", rc);
    } else {
        int rc = cc_img_mark_wipe(dir);
        cc_log(CC_LOG_WARN, "image", "account in use (rc=%d), media cache marked for wipe on next open (mark rc=%d)", lrc, rc);
    }
    free(dir);
}

static void core_img_detach(cc_core *c, bool wipe) { cc_img_detach(c->img, wipe); }

void cc_image_set_decoder(cc_core *c, cc_image_decode_fn fn, void *user) {
    if (c) cc_img_set_decoder(c->img, fn, user);
}

void cc_media_set_probe(cc_core *c, cc_media_probe_fn probe, cc_media_thumb_fn thumb, void *user) {
    if (c) cc_at_set_media(c->at, probe, thumb, user);
}

cc_req cc_image_request(cc_core *c, const cc_image_ref *ref) { return c ? cc_img_request(c->img, ref) : 0; }

bool cc_image_cancel(cc_core *c, cc_req req) { return c ? cc_img_cancel(c->img, req) : false; }

size_t cc_image_poll(cc_core *c, const cc_image_result **out) {
    if (out) *out = NULL;
    return c ? cc_img_poll(c->img, out) : 0;
}

int cc_image_key(const cc_image_ref *ref, char *out, size_t cap) { return cc_img_key(ref, out, cap, NULL); }

/* 测试用：图片模块 */
struct cc_img *cc_core_test_img(cc_core *c);
struct cc_img *cc_core_test_img(cc_core *c) { return c ? c->img : NULL; }
/* ---------------------------------------------------------------- 已读与未读（T083） */

static uint64_t rs_h_session(void *ctx, char *uid, size_t cap) { return cs_h_session(ctx, uid, cap); }

static cc_snap_hub *rs_h_hub(void *ctx) { return core_snap((cc_core *)ctx, false); }

static void rs_h_emit_fail(void *ctx, cc_req req, const cc_api_result *r) { push_result_fail((cc_core *)ctx, req, r, NULL); }

/* 他人水位前进（已落地后才推）：会话列表行“本人末条”的勾跟着重新发布 */
static void rs_h_emit(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload) {
    cc_core *c = (cc_core *)ctx;
    if (kind == CC_EV_READ_PEER) cc_cs_changed(c->cs);
    cs_h_emit(ctx, kind, req, code, message, payload);
}

static bool rs_h_enqueue(void *ctx, const char *room, const char *msg_id, const char *x, int code, uint64_t sess) {
    cc_core *c = (cc_core *)ctx;
    cmd *m = calloc(1, sizeof *m);
    if (!m) return false;
    m->kind = CC_RS_CMD_REPORT;
    m->a = dup_str(room);
    m->b = dup_str(msg_id);
    m->c = dup_str(x);
    m->cancel = cc_net_cancel_new();
    m->code = code;
    m->sess = sess;
    if (!m->a || !m->b || !m->c || !m->cancel) {
        free_cmd(m);
        return false;
    }
    cc_mutex_lock(&c->mu);
    if (c->tail) c->tail->next = m;
    else c->head = m;
    c->tail = m;
    cc_cond_signal(&c->cv);
    cc_mutex_unlock(&c->mu);
    return true;
}

static void rs_h_applied(void *ctx, uint64_t sess, const char *room, const char *msg_id, int64_t sort_us) {
    cc_cs_read_applied(((cc_core *)ctx)->cs, sess, room, msg_id, sort_us);
}

/* 换了激活代次：正在执行的旧代次上报立即取消（锁外 fire，同 cc_cancel；排队的到执行时自己丢弃） */
static void rs_h_cancel_stale(void *ctx, uint32_t keep_epoch) {
    cc_core *c = (cc_core *)ctx;
    cc_net_cancel *tok = NULL;
    cc_mutex_lock(&c->mu);
    cmd *m = c->running;
    if (m && m->kind == CC_RS_CMD_REPORT && (uint32_t)m->code != keep_epoch && m->cancel) {
        tok = m->cancel;
        c->cancelling++;
    }
    cc_mutex_unlock(&c->mu);
    if (!tok) return;
    cc_net_cancel_fire(tok);
    cc_mutex_lock(&c->mu);
    if (--c->cancelling == 0) cc_cond_broadcast(&c->cancel_cv);
    cc_mutex_unlock(&c->mu);
}

static void core_rs_create(cc_core *c) {
    cc_rs_host h = { c, tl_op_call, rs_h_session, rs_h_hub, rs_h_emit, rs_h_emit_fail, rs_h_enqueue, tl_op_relay_only,
                     rs_h_applied, rs_h_cancel_stale };
    c->rs = cc_rs_new(&h);
    if (!c->rs) cc_log(CC_LOG_ERROR, "read", "create: out of memory, read reports disabled");
}

static void core_rs_destroy(cc_core *c) {
    cc_rs_free(c->rs);
    c->rs = NULL;
}

static void core_rs_run(cc_core *c, cmd *m) {
    if (!c->rs) {
        if (m->req) push_event(c, CC_EV_FAILED, m->req, CC_ERR_NOMEM, dup_str("内存不足"), NULL);
        return;
    }
    cc_rs_run(c->rs, m->kind, m->req, m->a, m->b, m->c, m->code, m->sess, m->cancel);
}

int cc_read_update(cc_core *c, const char *room_id, const cc_read_cond *cond) {
    if (!c || !c->rs) return CC_ERR_INVALID;
    return cc_rs_update(c->rs, room_id, cond);
}

int64_t cc_read_peer_until_us(cc_core *c, const char *room_id, const char *reader_id) {
    return c ? cc_rs_peer_until(c->rs, room_id, reader_id) : 0;
}

int cc_read_peer_count(cc_core *c, const char *room_id, int64_t sort_us) {
    return c ? cc_rs_peer_count(c->rs, room_id, sort_us) : 0;
}

cc_req cc_read_details(cc_core *c, const char *room_id, const char *message_id) {
    if (!tl_room_ok(c, room_id) || !message_id || !*message_id || strlen(message_id) > CC_DB_ID_MAX ||
        !id_chars_ok(message_id))
        return 0;
    uint64_t sess = rs_h_session(c, NULL, 0);
    cmd *m = sess ? calloc(1, sizeof *m) : NULL;
    if (!m) return 0;
    m->kind = CC_RS_CMD_DETAILS;
    m->a = dup_str(room_id);
    m->b = dup_str(message_id);
    m->cancel = cc_net_cancel_new();
    m->sess = sess; /* 绑定提交时的会话：执行前退出或换了账号以 CANCELLED 结束 */
    if (!m->a || !m->b || !m->cancel) {
        free_cmd(m);
        return 0;
    }
    cc_mutex_lock(&c->mu);
    cc_req req = m->req = ++c->next_req;
    if (c->tail) c->tail->next = m;
    else c->head = m;
    c->tail = m;
    cc_cond_signal(&c->cv);
    cc_mutex_unlock(&c->mu);
    return req;
}

cc_req cc_chat_mark_read(cc_core *c, const char *room_id) { return c ? cc_cs_mark_read(c->cs, room_id) : 0; }

/* 测试用：已读模块 */
struct cc_rs *cc_core_test_rs(cc_core *c);
struct cc_rs *cc_core_test_rs(cc_core *c) { return c ? c->rs : NULL; }
struct cc_cs *cc_core_test_cs(cc_core *c);
struct cc_cs *cc_core_test_cs(cc_core *c) { return c ? c->cs : NULL; }
/* 测试用：当前账号的 db（不加锁，只在测试单线程等待期间读计数） */
struct cc_db *cc_core_test_db(cc_core *c);
struct cc_db *cc_core_test_db(cc_core *c) { return c ? c->db : NULL; }

/* ---------------------------------------------------------------- 发送管线（T082） */

static bool snd_op_session(void *ctx, uint64_t *sess, cc_session_info *me) {
    cc_core *c = (cc_core *)ctx;
    if (!c->auth || !cc_auth_logged_in(c->auth, sess)) return false;
    if (me) cc_auth_get(c->auth, me);
    return true;
}

static struct cc_tl *snd_op_tl(void *ctx) { return core_tl((cc_core *)ctx, false); }

/* 自动重试之间的等待：核心退出或命令被取消时提前返回 false */
static bool snd_op_nap(void *ctx, cc_net_cancel *cancel, int ms) {
    cc_core *c = (cc_core *)ctx;
    for (int t = 0; t < ms; t += 10) {
        if (stop_get(c) || (cancel && cc_net_cancel_fired(cancel))) return false;
        cc_sleep_ms(10);
    }
    return !stop_get(c) && !(cancel && cc_net_cancel_fired(cancel));
}

/* 发送线程发完一条：排一条落地命令 */
static void snd_op_wake(void *ctx) { snd_enqueue((cc_core *)ctx, CC_SEND_CMD_DONE, NULL, 0); }

/* 待发行状态变了（事件在状态落地之后才推）：会话列表行的 last_delivery 跟着重新发布（T030） */
static void snd_op_emit(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload) {
    cc_core *c = (cc_core *)ctx;
    if (kind == CC_EV_SEND_STATE) cc_cs_changed(c->cs);
    push_event(c, kind, req, code, message, payload);
}

static int64_t snd_op_room_lm(void *ctx, const char *room) { return cc_cs_room_lm(((cc_core *)ctx)->cs, room); }

/* 发送模块的“幂等可用”判定：加密运行模式当作不可用（1）——就绪对账与自动重试都不重提明文，不确定的停在 UNCERTAIN
 * 交给用户；加密与否还不知道时为 -1（等模式已知再对账）；明文时按 relay_only。 */
static int snd_op_relay_only(void *ctx) {
    cc_core *c = (cc_core *)ctx;
    int e2ee = c->cs ? cc_cs_e2ee(c->cs) : -1;
    if (e2ee == 1) return 1;
    if (e2ee != 0) return -1;
    return tl_op_relay_only(ctx);
}

static int snd_mode_check(cc_core *c, bool files);
static int snd_op_send_mode(void *ctx) { return snd_mode_check((cc_core *)ctx, false); }

static void core_snd_create(cc_core *c) {
    cc_send_ops ops = { c, tl_op_call, snd_op_session, tl_op_db, snd_op_tl, snd_op_relay_only, snd_op_emit, tl_op_fail,
                        tl_op_fail_local, snd_op_nap, snd_op_wake, snd_op_room_lm, snd_op_send_mode };
    c->snd = cc_send_new(&ops);
    if (!c->snd) cc_log(CC_LOG_ERROR, "send", "create failed, sending disabled");
}

static void core_snd_run(cc_core *c, cmd *m) {
    /* T032：还在上传（没交给发送管线）的待发行由附件模块重发 / 丢弃 */
    if (c->at && m->kind == CC_SEND_CMD_RETRY && cc_at_retry(c->at, m->req, m->a, m->b, m->sess)) return;
    if (c->at && m->kind == CC_SEND_CMD_DISCARD && cc_at_discard(c->at, m->req, m->a, m->b, m->sess)) return;
    if (!c->snd) {
        if (m->req) push_api_fail(c, m->req, CC_FAIL_UNKNOWN, 0, false, 0, CC_ERR_NOMEM, "内存不足");
        return;
    }
    cc_send_run(c->snd, m->kind, m->req, m->a, m->b, m->c, m->sess, m->cancel);
}

/* 时间线装配（后台线程）：内存里的待发行 */
static void tl_op_pending(void *ctx, const char *room,
                          void (*fn)(void *u, const char *local_id, int delivery, int64_t sort_us, const char *json),
                          void *u) {
    cc_send_each_pending(((cc_core *)ctx)->snd, room, fn, u);
    cc_at_each_pending(((cc_core *)ctx)->at, room, fn, u); /* T032：上传中的待发行 */
}

/* 内部命令（req 0）排到队尾 */
static void snd_enqueue(cc_core *c, int kind, const char *a, size_t alen) {
    cmd *m = calloc(1, sizeof *m);
    if (m && a) {
        m->a = malloc(alen + 1);
        if (m->a) {
            memcpy(m->a, a, alen);
            m->a[alen] = 0;
        }
    }
    if (!m || (a && !m->a)) {
        free(m);
        cc_log(CC_LOG_ERROR, "send", "enqueue kind=%d: out of memory", kind);
        return;
    }
    m->kind = kind;
    cc_mutex_lock(&c->mu);
    if (c->tail) c->tail->next = m;
    else c->head = m;
    c->tail = m;
    cc_cond_signal(&c->cv);
    cc_mutex_unlock(&c->mu);
}

static void core_snd_ws_ready(cc_core *c, int channel) {
    if (channel == CC_WS_SESSION && c->snd) snd_enqueue(c, CC_SEND_CMD_RECONCILE, NULL, 0);
}

/* 界面线程：带请求号与会话代次的命令（x 的所有权转给命令） */
static cc_req snd_submit(cc_core *c, int kind, const char *a, const char *b, char *x, uint64_t sess) {
    cmd *m = calloc(1, sizeof *m);
    if (!m) {
        free(x);
        return 0;
    }
    m->kind = kind;
    m->a = dup_str(a);
    m->b = dup_str(b);
    m->c = x;
    m->sess = sess;
    m->cancel = cc_net_cancel_new();
    if (!m->a || (b && !m->b) || !m->cancel) {
        free_cmd(m);
        return 0;
    }
    cc_mutex_lock(&c->mu);
    cc_req req = m->req = ++c->next_req;
    if (c->tail) c->tail->next = m;
    else c->head = m;
    c->tail = m;
    cc_cond_signal(&c->cv);
    cc_mutex_unlock(&c->mu);
    return req;
}

static bool snd_ready(cc_core *c, const char *room_id, uint64_t *sess) {
    return c && c->snd && c->auth && room_id && *room_id && strlen(room_id) <= CC_DB_ID_MAX && id_chars_ok(room_id) &&
           cc_auth_logged_in(c->auth, sess);
}

/* 运行模式能否发（FR-027：E2EE 与模式未知时阻断并说明；同 iOS：加密运行模式要走加密接口，桌面端没有实现，不降级明文）。
 * 文字与附件同一规则（files 只为调用方标明意图）。任意线程。 */
static int snd_mode_check(cc_core *c, bool files) {
    (void)files;
    int e2ee = c->cs ? cc_cs_e2ee(c->cs) : -1;
    if (e2ee == 1) return CC_SEND_DENY_E2EE;
    if (e2ee != 0) return CC_SEND_DENY_MODE_UNKNOWN;
    return CC_SEND_OK;
}

int cc_send_check(cc_core *c, const char *room_id, bool with_files) {
    uint64_t sess = 0;
    if (!snd_ready(c, room_id, &sess)) return CC_SEND_DENY_NO_SESSION;
    return snd_mode_check(c, with_files);
}

static cc_req snd_new(cc_core *c, int kind, const char *room_id, char *input, char *local_id, size_t cap) {
    uint64_t sess = 0;
    char lid[CC_SEND_LOCAL_ID_LEN];
    if (local_id && cap) local_id[0] = 0;
    if (!input || (local_id && cap < CC_SEND_LOCAL_ID_LEN) || !snd_ready(c, room_id, &sess) ||
        snd_mode_check(c, false) != CC_SEND_OK || !cc_send_new_local_id(lid, sizeof lid)) {
        free(input);
        return 0;
    }
    cc_req req = snd_submit(c, kind, room_id, lid, input, sess);
    if (req && local_id) snprintf(local_id, cap, "%s", lid);
    return req;
}

cc_req cc_send_message(cc_core *c, const char *room_id, const cc_send_in *in, char *local_id, size_t cap) {
    if (!c) return 0;
    return snd_new(c, CC_SEND_CMD_MESSAGE, room_id, cc_send_input_json(in), local_id, cap);
}

cc_req cc_send_forward(cc_core *c, const char *room_id, const char *message_id, const char *from_room_id, char *local_id,
                       size_t cap) {
    if (!c || !message_id || strlen(message_id) > CC_DB_ID_MAX || !*message_id || !id_chars_ok(message_id)) return 0;
    if (from_room_id && (!*from_room_id || strlen(from_room_id) > CC_DB_ID_MAX || !id_chars_ok(from_room_id))) return 0;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "message_id");
    cj_w_str(&w, message_id);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, from_room_id);
    cj_w_obj_end(&w);
    return snd_new(c, CC_SEND_CMD_FORWARD, room_id, cj_w_finish(&w, NULL), local_id, cap);
}

static cc_req snd_local(cc_core *c, int kind, const char *room_id, const char *local_id) {
    uint64_t sess = 0;
    if (!snd_ready(c, room_id, &sess) || !cc_send_local_id_ok(local_id)) return 0;
    return snd_submit(c, kind, room_id, local_id, NULL, sess);
}

cc_req cc_send_retry(cc_core *c, const char *room_id, const char *local_id) {
    if (!c || snd_mode_check(c, false) != CC_SEND_OK) return 0; /* 附件待发行的重传在上传前再按附件规则核对 */
    return snd_local(c, CC_SEND_CMD_RETRY, room_id, local_id);
}

cc_req cc_send_discard(cc_core *c, const char *room_id, const char *local_id) {
    return snd_local(c, CC_SEND_CMD_DISCARD, room_id, local_id);
}

/* 测试用：发送模块（内存里的待发行） */
struct cc_send *cc_core_test_send(cc_core *c);
struct cc_send *cc_core_test_send(cc_core *c) { return c ? c->snd : NULL; }

/* ---------------------------------------------------------------- 兑换码（023 T006） */

static uint64_t rdm_h_session(void *ctx) {
    cc_core *c = (cc_core *)ctx;
    uint64_t sess = 0;
    return c->auth && cc_auth_logged_in(c->auth, &sess) ? sess : 0;
}

static void rdm_h_emit(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload) {
    push_event((cc_core *)ctx, kind, req, code, message, payload);
}

/* 成功后重拉权益：走 T017 的拉取路径（ENT_OP_REFRESH 绑定会话，会话已变时 ent_fetch 丢弃） */
static void rdm_h_refresh(void *ctx, uint64_t sess) {
    cc_core *c = (cc_core *)ctx;
    if (c->ent) ent_enqueue(c, ENT_OP_REFRESH, NULL, 0, sess);
}

static void rdm_h_upgrade(void *ctx) { cc_upd_upgrade_required(((cc_core *)ctx)->upd); }

static void rdm_host(cc_core *c, cc_rdm_host *h) {
    memset(h, 0, sizeof *h);
    h->ctx = c;
    h->call = tl_op_call;
    h->session = rdm_h_session;
    h->emit = rdm_h_emit;
    h->refresh = rdm_h_refresh;
    h->upgrade_required = rdm_h_upgrade;
}

static void core_rdm_run(cc_core *c, cmd *m) {
    cc_rdm_host h;
    rdm_host(c, &h);
    cc_rdm_run(&h, m->req, m->a, m->sess, m->cancel);
}

static void core_rdm_cancelled(cc_core *c, cc_req req) {
    cc_rdm_host h;
    rdm_host(c, &h);
    cc_rdm_emit_cancelled(&h, req);
}

cc_req cc_redeem_code(cc_core *c, const char *code) {
    if (!c || !code) return 0;
    uint64_t sess = rdm_h_session(c);
    cmd *m = sess ? calloc(1, sizeof *m) : NULL;
    if (!m) return 0;
    m->kind = CC_RDM_CMD_REDEEM;
    m->a = dup_str(code);
    m->cancel = cc_net_cancel_new();
    m->sess = sess; /* 绑定提交时的会话：执行前退出或换了账号以 cancelled 结束，不替新账号兑换 */
    if (!m->a || !m->cancel) {
        free_cmd(m);
        return 0;
    }
    cc_mutex_lock(&c->mu);
    cc_req req = m->req = ++c->next_req;
    if (c->tail) c->tail->next = m;
    else c->head = m;
    c->tail = m;
    cc_cond_signal(&c->cv);
    cc_mutex_unlock(&c->mu);
    return req;
}

/* ---------------------------------------------------------------- 撤回、删除与对账（T084） */

static struct cc_tl *md_h_tl(void *ctx) { return core_tl((cc_core *)ctx, false); }

static uint32_t md_h_features(void *ctx) {
    cc_core *c = (cc_core *)ctx;
    if (!c->ent) return 0;
    cc_mutex_lock(&c->ent->mu);
    uint32_t f = cc_policy_features(&c->ent->cur, cc_now_ms());
    cc_mutex_unlock(&c->ent->mu);
    return f;
}

static bool md_h_enqueue(void *ctx, int kind, const char *a, int code, uint64_t sess) {
    cc_core *c = (cc_core *)ctx;
    cmd *m = calloc(1, sizeof *m);
    if (!m) return false;
    m->kind = kind;
    m->a = dup_str(a);
    m->code = code;
    m->sess = sess;
    m->cancel = cc_net_cancel_new();
    if ((a && !m->a) || !m->cancel) {
        free_cmd(m);
        return false;
    }
    cc_mutex_lock(&c->mu);
    if (c->tail) c->tail->next = m;
    else c->head = m;
    c->tail = m;
    cc_cond_signal(&c->cv);
    cc_mutex_unlock(&c->mu);
    return true;
}

/* 本机删除聊天成功：合成一条 chat_deleted 交给会话列表（与他端事件同一路径移除该会话） */
static void md_h_chat_removed(void *ctx, uint64_t sess, const char *room, const char *deleted_at, bool for_both,
                              bool left_group) {
    cc_core *c = (cc_core *)ctx;
    if (!c->cs) return;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "type");
    cj_w_str(&w, "chat_deleted");
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room);
    cj_w_key(&w, "deleted_at");
    cj_w_str(&w, deleted_at);
    cj_w_key(&w, "for_both");
    cj_w_bool(&w, for_both);
    cj_w_key(&w, "left_group");
    cj_w_bool(&w, left_group);
    cj_w_obj_end(&w);
    size_t len = 0;
    char *s = cj_w_finish(&w, &len);
    if (s) cc_cs_ws_event(c->cs, CC_WSE_CHAT_DELETED, s, len, sess);
    /* 本机退群：资料模块按他端退群同一路径删掉该群缓存（服务端只推给本人其他设备） */
    if (s && left_group && c->pf && !pf_h_enqueue(c, CC_PF_CMD_WS, s, CC_WSE_CHAT_DELETED, sess))
        cc_log(CC_LOG_ERROR, "profile", "left group: out of memory");
    free(s);
}

/* 与 user_id 的私聊（会话列表快照） */
static char *md_h_room_of_friend(void *ctx, const char *user_id) {
    const cc_chat_list_view *v = cc_snap_chats_acquire(core_snap((cc_core *)ctx, false));
    char *room = NULL;
    for (size_t i = 0; v && i < v->count && !room; i++) {
        const cc_chat *ch = &v->rows[i].chat;
        if (ch->room_type == CC_ROOM_PRIVATE && ch->friend_user_id && ch->room_id && strcmp(ch->friend_user_id, user_id) == 0)
            room = dup_str(ch->room_id);
    }
    cc_chat_list_release(v);
    return room;
}

static void cs_h_cutoffs(void *ctx, uint64_t sess, const char *const *rooms, const int64_t *cut_us, size_t n) {
    cc_md_cutoffs(((cc_core *)ctx)->md, sess, rooms, cut_us, n);
}

/* 本机编辑成功（T030）：合成一条 message_update edited 交给会话列表（与他端编辑同一路径改末条预览） */
static void md_h_edited(void *ctx, uint64_t sess, const char *room, const char *message_id, const char *content,
                        const char *edited_at) {
    cc_core *c = (cc_core *)ctx;
    if (!c->cs) return;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "type");
    cj_w_str(&w, "message_update");
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room);
    cj_w_key(&w, "message_id");
    cj_w_str(&w, message_id);
    cj_w_key(&w, "update_type");
    cj_w_str(&w, "edited");
    cj_w_key(&w, "is_deleted");
    cj_w_bool(&w, false);
    cj_w_key(&w, "content");
    cj_w_str(&w, content);
    cj_w_key(&w, "edited_at");
    cj_w_str(&w, edited_at);
    cj_w_obj_end(&w);
    size_t len = 0;
    char *s = cj_w_finish(&w, &len);
    if (s) cc_cs_ws_event(c->cs, CC_WSE_MESSAGE_UPDATE, s, len, sess);
    free(s);
}

static void core_md_create(cc_core *c) {
    cc_md_host h = { c,          tl_op_call,         cs_h_session,    cs_h_db,      md_h_tl,
                     md_h_features, tl_op_relay_only, cs_h_emit,      cs_h_emit_fail, tl_op_fail_local,
                     md_h_enqueue, md_h_chat_removed, md_h_room_of_friend, md_h_edited };
    c->md = cc_md_new(&h);
    if (!c->md) cc_log(CC_LOG_ERROR, "msgdel", "create: out of memory, recall/delete disabled");
}

static void core_md_destroy(cc_core *c) {
    cc_md_free(c->md);
    c->md = NULL;
}

static void core_md_run(cc_core *c, cmd *m) {
    if (!c->md) {
        if (m->req) push_event(c, CC_EV_FAILED, m->req, CC_ERR_NOMEM, dup_str("内存不足"), NULL);
        return;
    }
    cc_md_run(c->md, m->kind, m->req, m->a, m->c, m->code, m->sess, m->cancel);
}

/* WS 会话线程：删除类事件排进后台线程（带当前会话代次，执行时不符就丢弃） */
static void core_md_ws_event(cc_core *c, int kind, const char *text, size_t len) {
    if (!c->md || !c->auth || !cc_md_wants(kind, text, len)) return;
    uint64_t sess = cs_h_session(c, NULL, 0);
    if (!sess) return;
    cmd *m = calloc(1, sizeof *m);
    if (m) m->a = malloc(len + 1);
    if (!m || !m->a) {
        free(m);
        cc_log(CC_LOG_ERROR, "msgdel", "ws event: out of memory");
        return;
    }
    memcpy(m->a, text, len);
    m->a[len] = 0;
    m->kind = CC_MD_CMD_WS;
    m->code = kind;
    m->sess = sess;
    cc_mutex_lock(&c->mu);
    if (c->tail) c->tail->next = m;
    else c->head = m;
    c->tail = m;
    cc_cond_signal(&c->cv);
    cc_mutex_unlock(&c->mu);
}

static void core_md_reset(cc_core *c) { cc_md_reset(c->md); }

/* 公开命令：a = room，c = 参数，code，绑定提交时的会话 */
static cc_req md_submit(cc_core *c, int kind, const char *room, char *arg, int code) {
    uint64_t sess = cs_h_session(c, NULL, 0);
    cmd *m = sess && c->md ? calloc(1, sizeof *m) : NULL;
    if (!m) {
        free(arg);
        return 0;
    }
    m->kind = kind;
    m->a = dup_str(room);
    m->c = arg;
    m->code = code;
    m->sess = sess;
    m->cancel = cc_net_cancel_new();
    if (!m->a || !m->cancel) {
        free_cmd(m);
        return 0;
    }
    cc_mutex_lock(&c->mu);
    cc_req req = m->req = ++c->next_req;
    if (c->tail) c->tail->next = m;
    else c->head = m;
    c->tail = m;
    cc_cond_signal(&c->cv);
    cc_mutex_unlock(&c->mu);
    return req;
}

/* 消息 ID 数组 → 去重后的 JSON；不合法（空、超量、local-、字符集）返回 NULL */
static char *md_ids_json(const char *const *ids, size_t n) {
    if (!ids || !n || n > CC_MSG_DELETE_MAX) return NULL;
    cj_writer w;
    cj_w_init(&w);
    cj_w_arr_begin(&w);
    for (size_t i = 0; i < n; i++) {
        const char *id = ids[i];
        if (!id || !*id || strlen(id) > CC_DB_ID_MAX || !id_chars_ok(id) ||
            !strncmp(id, CC_DB_LOCAL_PREFIX, strlen(CC_DB_LOCAL_PREFIX))) {
            cj_w_free(&w);
            return NULL;
        }
        bool dup = false;
        for (size_t k = 0; k < i && !dup; k++) dup = ids[k] && strcmp(ids[k], id) == 0;
        if (!dup) cj_w_str(&w, id);
    }
    cj_w_arr_end(&w);
    return cj_w_finish(&w, NULL);
}

cc_req cc_msg_recall(cc_core *c, const char *room_id, const char *const *message_ids, size_t n) {
    if (!tl_room_ok(c, room_id)) return 0;
    char *ids = md_ids_json(message_ids, n);
    return ids ? md_submit(c, CC_MD_CMD_RECALL, room_id, ids, 0) : 0;
}

cc_req cc_msg_hide(cc_core *c, const char *room_id, const char *const *message_ids, size_t n) {
    if (!tl_room_ok(c, room_id)) return 0;
    char *ids = md_ids_json(message_ids, n);
    return ids ? md_submit(c, CC_MD_CMD_HIDE, room_id, ids, 0) : 0;
}

cc_req cc_chat_delete(cc_core *c, const char *room_id, bool for_both, bool leave_group) {
    if (!tl_room_ok(c, room_id) || (for_both && leave_group)) return 0;
    return md_submit(c, CC_MD_CMD_CHAT_DELETE, room_id, NULL,
                     (for_both ? CC_MD_FOR_BOTH : 0) | (leave_group ? CC_MD_LEAVE_GROUP : 0));
}

cc_req cc_peer_events_load(cc_core *c, const char *room_id) {
    if (!tl_room_ok(c, room_id)) return 0;
    return md_submit(c, CC_MD_CMD_PEER, room_id, NULL, 0);
}

int cc_peer_events_get(cc_core *c, const char *room_id, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    return c ? cc_md_peer_get(c->md, room_id, buf, cap) : 0;
}

int cc_msg_deleted_kind(cc_core *c, const cc_message *m) { return cc_md_deleted_kind(c ? md_h_features(c) : 0, m); }

/* ---------------------------------------------------------------- 编辑消息与草稿（T030） */

cc_req cc_msg_edit(cc_core *c, const char *room_id, const char *message_id, const char *text) {
    return cc_msg_edit_ex(c, room_id, message_id, text, NULL);
}

cc_req cc_msg_edit_ex(cc_core *c, const char *room_id, const char *message_id, const char *text, const char *original_text) {
    if (!tl_room_ok(c, room_id) || !message_id || !*message_id || strlen(message_id) > CC_DB_ID_MAX ||
        !id_chars_ok(message_id) || !strncmp(message_id, CC_DB_LOCAL_PREFIX, strlen(CC_DB_LOCAL_PREFIX)) || !text)
        return 0;
    size_t n = strlen(text);
    if (!cc_utf8_valid((const uint8_t *)text, n)) return 0;
    size_t tl = 0, off = cc_utf8_trim_space(text, n, &tl);
    if (!tl || tl > CC_MSG_EDIT_MAX) return 0;
    size_t ol = 0, ooff = 0;
    if (original_text) {
        size_t on = strlen(original_text);
        if (!cc_utf8_valid((const uint8_t *)original_text, on)) return 0;
        ooff = cc_utf8_trim_space(original_text, on, &ol);
        if (ol && cc_original_too_long(original_text + ooff, ol)) return 0;
    }
    if (snd_mode_check(c, false) != CC_SEND_OK) return 0; /* FR-027：E2EE 或模式未知时不提交（原因见 cc_msg_edit_check） */
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "id");
    cj_w_str(&w, message_id);
    cj_w_key(&w, "content");
    cj_w_strn(&w, text + off, tl);
    if (ol) {
        cj_w_key(&w, "original");
        cj_w_strn(&w, original_text + ooff, ol);
    }
    cj_w_obj_end(&w);
    char *arg = cj_w_finish(&w, NULL);
    return arg ? md_submit(c, CC_MD_CMD_EDIT, room_id, arg, 0) : 0;
}

/* 判定本体：uid 为当前用户，e2ee / relay 为运行模式（cc_cs_e2ee / cc_cs_relay_only 的结果，各解析一次设置） */
static int edit_check(const cc_timeline_item *it, const char *uid, int e2ee, int relay) {
    const cc_message *m = &it->msg;
    if (!m->sender_id || strcmp(m->sender_id, uid) != 0) return CC_EDIT_DENY_NOT_OWN;
    if (it->delivery != CC_DELIVERY_SENT || !m->id || !*m->id ||
        !strncmp(m->id, CC_DB_LOCAL_PREFIX, strlen(CC_DB_LOCAL_PREFIX)))
        return CC_EDIT_DENY_NOT_SENT;
    if (m->is_deleted || m->deleted_reason != CC_DEL_NONE) return CC_EDIT_DENY_DELETED;
    if (m->type != CC_MSG_TEXT) return CC_EDIT_DENY_TYPE;
    for (size_t i = 0; i < m->part_count; i++) {
        const cc_part *p = &m->parts[i];
        if (p->attachment || p->poll_id || p->sticker_item_id || (p->type != CC_MSG_TEXT && p->type != CC_MSG_UNKNOWN))
            return CC_EDIT_DENY_TYPE;
    }
    if ((m->encrypted_content && *m->encrypted_content) || m->encryption_metadata_json) return CC_EDIT_DENY_ENCRYPTED;
    if (e2ee == 1) return CC_EDIT_DENY_ENCRYPTED;
    if (e2ee != 0) return CC_EDIT_DENY_MODE_UNKNOWN; /* FR-027：模式未知同发送一样阻断 */
    if (relay == 1) return CC_EDIT_DENY_RELAY_ONLY;
    size_t tl = 0;
    if (!m->content) return CC_EDIT_DENY_EMPTY;
    cc_utf8_trim_space(m->content, strlen(m->content), &tl);
    return tl ? CC_EDIT_OK : CC_EDIT_DENY_EMPTY;
}

int cc_msg_edit_check(cc_core *c, const cc_timeline_item *it) {
    if (!c || !it) return CC_EDIT_DENY_NO_SESSION;
    char uid[64];
    if (!cs_h_session(c, uid, sizeof uid) || !uid[0]) return CC_EDIT_DENY_NO_SESSION;
    return edit_check(it, uid, cc_cs_e2ee(c->cs), cc_cs_relay_only(c->cs));
}

bool cc_msg_can_edit(cc_core *c, const cc_timeline_item *it) { return cc_msg_edit_check(c, it) == CC_EDIT_OK; }

const cc_timeline_item *cc_timeline_last_editable(cc_core *c, const cc_timeline_view *v) {
    if (!c || !v) return NULL;
    char uid[64];
    if (!cs_h_session(c, uid, sizeof uid) || !uid[0]) return NULL;
    /* 运行模式只解析一次（复核 9）；e2ee / relay_only 下没有可编辑的行 */
    int e2ee = cc_cs_e2ee(c->cs), relay = cc_cs_relay_only(c->cs);
    if (e2ee != 0 || relay == 1) return NULL;
    for (size_t i = v->count; i-- > 0;)
        if (edit_check(&v->items[i], uid, e2ee, relay) == CC_EDIT_OK) return &v->items[i];
    return NULL;
}

typedef char cc_draft_max_matches_db[(CC_DRAFT_MAX == CC_DB_DRAFT_MAX) ? 1 : -1];
typedef char cc_draft_preview_matches_db[(CC_VIEW_DRAFT_PREVIEW == CC_DB_DRAFT_PREVIEW) ? 1 : -1];

uint64_t cc_draft_epoch(cc_core *c) {
    if (!c) return 0;
    cc_mutex_lock(&c->db_mu);
    uint64_t e = c->db ? c->db_epoch : 0;
    cc_mutex_unlock(&c->db_mu);
    return e;
}

int cc_draft_set(cc_core *c, uint64_t epoch, const char *room_id, const char *text) {
    if (!c || !room_id || !*room_id || strlen(room_id) > CC_DB_ID_MAX || !id_chars_ok(room_id)) return CC_ERR_INVALID;
    bool shown = false;
    cc_mutex_lock(&c->db_mu);
    int rc = !c->db ? CC_ERR_CLOSED
             : epoch != c->db_epoch ? CC_ERR_ABORTED /* 换过账号（或退出后重登）：旧会话迟到的写入 */
                                    : cc_db_draft_put(c->db, room_id, text ? text : "", NULL, &shown);
    cc_mutex_unlock(&c->db_mu);
    if (shown) cc_cs_changed(c->cs); /* 只在有无草稿或摘要变了时重新装配会话列表 */
    return rc;
}

int cc_draft_get(cc_core *c, const char *room_id, char *buf, size_t cap, uint64_t *epoch) {
    if (buf && cap) buf[0] = 0;
    if (epoch) *epoch = 0;
    if (!c || !room_id || !buf || !cap) return CC_ERR_INVALID;
    cc_mutex_lock(&c->db_mu);
    int rc = c->db ? 0 : CC_ERR_CLOSED;
    char *s = c->db ? cc_db_draft_get(c->db, room_id) : NULL;
    if (c->db && epoch) *epoch = c->db_epoch;
    cc_mutex_unlock(&c->db_mu);
    if (s) {
        size_t n = strlen(s);
        if (n < cap && n <= (size_t)INT32_MAX) {
            memcpy(buf, s, n + 1);
            rc = (int)n;
        } else {
            rc = CC_ERR_TOO_BIG;
        }
        free(s);
    }
    return rc;
}

/* 测试用 */
struct cc_md *cc_core_test_md(cc_core *c);
struct cc_md *cc_core_test_md(cc_core *c) { return c ? c->md : NULL; }

/* ---------------------------------------------------------------- 用户资料、在线状态、群资料与成员、共享媒体（T025 / T030） */

static bool pf_h_enqueue(void *ctx, int kind, const char *a, int code, uint64_t sess) {
    return md_h_enqueue(ctx, kind, a, code, sess);
}

/* 好友备注：好友列表缓存（T040）有这个人就用它，否则私聊会话的 friend_remark（会话列表快照） */
static char *pf_h_friend_remark(void *ctx, const char *user_id) {
    cc_core *c = (cc_core *)ctx;
    if (c->fr) {
        bool known = false;
        char *r = cc_fr_remark(c->fr, user_id, &known);
        if (known) return r;
        free(r);
    }
    const cc_chat_list_view *v = cc_snap_chats_acquire(core_snap((cc_core *)ctx, false));
    char *remark = NULL;
    bool hit = false;
    for (size_t i = 0; v && i < v->count && !hit; i++) {
        const cc_chat *ch = &v->rows[i].chat;
        if (ch->room_type != CC_ROOM_PRIVATE || !ch->friend_user_id || strcmp(ch->friend_user_id, user_id) != 0) continue;
        hit = true;
        if (ch->friend_remark && *ch->friend_remark) remark = dup_str(ch->friend_remark);
    }
    cc_chat_list_release(v);
    return remark;
}

static void core_pf_create(cc_core *c) {
    cc_pf_host h;
    memset(&h, 0, sizeof h);
    h.ctx = c;
    h.call = tl_op_call;
    h.session = cs_h_session;
    h.emit = cs_h_emit;
    h.emit_fail = cs_h_emit_fail;
    h.fail_local = tl_op_fail_local;
    h.enqueue = pf_h_enqueue;
    h.friend_remark = pf_h_friend_remark;
    c->pf = cc_pf_new(&h);
    if (!c->pf) cc_log(CC_LOG_ERROR, "profile", "create: out of memory, profile disabled");
}

static void core_pf_run(cc_core *c, cmd *m) {
    if (!c->pf) {
        if (m->req) push_event(c, CC_EV_FAILED, m->req, CC_ERR_NOMEM, dup_str("内存不足"), NULL);
        return;
    }
    cc_pf_run(c->pf, m->kind, m->req, m->a, m->c, m->code, m->sess, m->cancel);
}

/* WS 会话线程：群成员 / 群资料 / 好友资料事件排进后台线程（带当前会话代次，执行时不符就丢弃） */
static void core_pf_ws_event(cc_core *c, int kind, const char *text, size_t len) {
    if (!c->pf || !c->auth || !cc_pf_wants(kind)) return;
    uint64_t sess = cs_h_session(c, NULL, 0);
    if (!sess) return;
    char *a = malloc(len + 1);
    if (!a) {
        cc_log(CC_LOG_ERROR, "profile", "ws event: out of memory");
        return;
    }
    memcpy(a, text, len);
    a[len] = 0;
    if (!pf_h_enqueue(c, CC_PF_CMD_WS, a, kind, sess)) cc_log(CC_LOG_ERROR, "profile", "ws event: out of memory");
    free(a);
}

/* 公开命令：a、c（接管），绑定提交时的会话 */
static cc_req pf_submit(cc_core *c, int kind, const char *a, char *arg) {
    uint64_t sess = c ? cs_h_session(c, NULL, 0) : 0;
    cmd *m = sess && c->pf ? calloc(1, sizeof *m) : NULL;
    if (!m) {
        free(arg);
        return 0;
    }
    m->kind = kind;
    m->a = dup_str(a);
    m->c = arg;
    m->sess = sess;
    m->cancel = cc_net_cancel_new();
    if ((a && !m->a) || !m->cancel) {
        free_cmd(m);
        return 0;
    }
    cc_mutex_lock(&c->mu);
    cc_req req = m->req = ++c->next_req;
    if (c->tail) c->tail->next = m;
    else c->head = m;
    c->tail = m;
    cc_cond_signal(&c->cv);
    cc_mutex_unlock(&c->mu);
    return req;
}

/* 入参 ID：校验字符集并转小写（服务端 ID 为小写 UUID；界面传来的大写不该查不到缓存）。不合法返回 NULL。 */
#define PF_ID_CAP 129
static const char *pf_id(const char *s, char out[PF_ID_CAP]) {
    if (!s || !*s || strlen(s) >= PF_ID_CAP || !id_chars_ok(s)) return NULL;
    size_t i = 0;
    for (; s[i]; i++) out[i] = (s[i] >= 'A' && s[i] <= 'Z') ? (char)(s[i] - 'A' + 'a') : s[i];
    out[i] = 0;
    return out;
}

cc_req cc_user_profile_load(cc_core *c, const char *user_id) {
    char id[PF_ID_CAP];
    if (!c || !pf_id(user_id, id)) return 0;
    return pf_submit(c, CC_PF_CMD_USER, id, NULL);
}

int cc_user_profile_get(cc_core *c, const char *user_id, char *buf, size_t cap) {
    char id[PF_ID_CAP];
    if (buf && cap) buf[0] = 0;
    if (!c || !c->pf || !pf_id(user_id, id) || !buf || !cap) return CC_ERR_INVALID;
    return cc_pf_user_get(c->pf, id, buf, cap);
}

cc_req cc_presence_query(cc_core *c, const char *const *user_ids, size_t n) {
    if (!c || !user_ids || !n) return 0;
    char(*ids)[PF_ID_CAP] = calloc(CC_PRESENCE_QUERY_MAX, sizeof *ids);
    if (!ids) return 0;
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        char id[PF_ID_CAP];
        if (!pf_id(user_ids[i], id)) {
            free(ids);
            return 0;
        }
        bool dup = false;
        for (size_t j = 0; j < k && !dup; j++) dup = strcmp(ids[j], id) == 0;
        if (dup) continue;
        if (k == CC_PRESENCE_QUERY_MAX) {
            free(ids);
            return 0;
        }
        memcpy(ids[k++], id, sizeof id);
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_arr_begin(&w);
    for (size_t i = 0; i < k; i++) cj_w_str(&w, ids[i]);
    cj_w_arr_end(&w);
    free(ids);
    char *arg = cj_w_finish(&w, NULL);
    return arg ? pf_submit(c, CC_PF_CMD_PRESENCE, NULL, arg) : 0;
}

int cc_presence_get(cc_core *c, const char *user_id, cc_presence *out) {
    char id[PF_ID_CAP];
    if (out) memset(out, 0, sizeof *out);
    if (!c || !c->pf || !pf_id(user_id, id) || !out) return CC_ERR_INVALID;
    return cc_pf_presence_get(c->pf, id, out);
}

cc_req cc_group_load(cc_core *c, const char *room_id) {
    char id[PF_ID_CAP];
    if (!c || !pf_id(room_id, id)) return 0;
    return pf_submit(c, CC_PF_CMD_GROUP, id, NULL);
}

int cc_group_info_get(cc_core *c, const char *room_id, char *buf, size_t cap) {
    char id[PF_ID_CAP];
    if (buf && cap) buf[0] = 0;
    if (!c || !c->pf || !pf_id(room_id, id) || !buf || !cap) return CC_ERR_INVALID;
    return cc_pf_group_get(c->pf, id, buf, cap);
}

int cc_group_member_role(cc_core *c, const char *room_id, const char *user_id) {
    char rid[PF_ID_CAP], uid[PF_ID_CAP];
    if (!c || !pf_id(room_id, rid) || !pf_id(user_id, uid)) return CC_GROUP_ROLE_UNKNOWN;
    return cc_pf_member_role(c->pf, rid, uid);
}

int cc_group_my_role(cc_core *c, const char *room_id, char *owner_id, size_t cap) {
    char rid[PF_ID_CAP];
    if (owner_id && cap) owner_id[0] = 0;
    if (!c || !pf_id(room_id, rid)) return CC_GROUP_ROLE_UNKNOWN;
    return cc_pf_my_role(c->pf, rid, owner_id, cap);
}

int cc_group_members_get(cc_core *c, const char *room_id, size_t offset, size_t limit, char *buf, size_t cap) {
    char id[PF_ID_CAP];
    if (buf && cap) buf[0] = 0;
    if (!c || !c->pf || !pf_id(room_id, id) || !buf || !cap) return CC_ERR_INVALID;
    return cc_pf_members_get(c->pf, id, offset, limit, buf, cap);
}

cc_req cc_room_media_load(cc_core *c, const char *room_id, const char *kind, const char *before, int limit) {
    char id[PF_ID_CAP];
    if (!c || !pf_id(room_id, id) || !kind || limit < 0) return 0;
    if (strcmp(kind, "media") && strcmp(kind, "file") && strcmp(kind, "link") && strcmp(kind, "voice")) return 0;
    if (limit == 0) limit = 50;
    if (limit > 100) limit = 100;
    /* 游标 base64url 无填充，原样回传（区分大小写，不转换） */
    if (before && (!*before || strlen(before) > CC_ROOM_MEDIA_CURSOR_MAX || !id_chars_ok(before))) return 0;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "kind");
    cj_w_str(&w, kind);
    if (before) {
        cj_w_key(&w, "before");
        cj_w_str(&w, before);
    }
    cj_w_key(&w, "limit");
    cj_w_int(&w, limit);
    cj_w_obj_end(&w);
    char *arg = cj_w_finish(&w, NULL);
    return arg ? pf_submit(c, CC_PF_CMD_MEDIA, id, arg) : 0;
}

/* 测试用 */
struct cc_pf *cc_core_test_pf(cc_core *c);
struct cc_pf *cc_core_test_pf(cc_core *c) { return c ? c->pf : NULL; }

/* ---------------------------------------------------------------- 表情回应、置顶、收藏、@所有人（T031） */

static char *tl_op_decorate(void *ctx, const char *room, const char *id, const char *json) {
    cc_core *c = (cc_core *)ctx;
    return c->mx ? cc_mx_decorate(c->mx, room, id, json) : NULL;
}

static bool mx_h_enqueue(void *ctx, int kind, const char *a, const char *arg, int code, uint64_t sess) {
    cc_core *c = (cc_core *)ctx;
    cmd *m = calloc(1, sizeof *m);
    if (!m) return false;
    m->kind = kind;
    m->a = dup_str(a);
    m->c = dup_str(arg);
    m->code = code;
    m->sess = sess;
    m->cancel = cc_net_cancel_new();
    if ((a && !m->a) || (arg && !m->c) || !m->cancel) {
        free_cmd(m);
        return false;
    }
    cc_mutex_lock(&c->mu);
    if (c->tail) c->tail->next = m;
    else c->head = m;
    c->tail = m;
    cc_cond_signal(&c->cv);
    cc_mutex_unlock(&c->mu);
    return true;
}

static void core_mx_create(cc_core *c) {
    cc_mx_host h;
    memset(&h, 0, sizeof h);
    h.ctx = c;
    h.call = tl_op_call;
    h.session = cs_h_session;
    h.db = cs_h_db;
    h.tl = md_h_tl;
    h.emit = cs_h_emit;
    h.emit_fail = cs_h_emit_fail;
    h.fail_local = tl_op_fail_local;
    h.enqueue = mx_h_enqueue;
    c->mx = cc_mx_new(&h);
    if (!c->mx) cc_log(CC_LOG_ERROR, "msgx", "create: out of memory, reactions/pins/favorites disabled");
}

static void core_mx_run(cc_core *c, cmd *m) {
    if (!c->mx) {
        if (m->req) push_event(c, CC_EV_FAILED, m->req, CC_ERR_NOMEM, dup_str("内存不足"), NULL);
        return;
    }
    cc_mx_run(c->mx, m->kind, m->req, m->a, m->c, m->code, m->sess, m->cancel);
}

/* WS 会话线程：回应、置顶事件排进后台线程（带当前会话代次，执行时不符就丢弃） */
static void core_mx_ws_event(cc_core *c, int kind, const char *text, size_t len) {
    if (!c->mx || !c->auth || !cc_mx_wants(kind)) return;
    uint64_t sess = cs_h_session(c, NULL, 0);
    if (!sess) return;
    char *a = malloc(len + 1);
    if (!a) {
        cc_log(CC_LOG_ERROR, "msgx", "ws event: out of memory");
        return;
    }
    memcpy(a, text, len);
    a[len] = 0;
    if (!mx_h_enqueue(c, CC_MX_CMD_WS, a, NULL, kind, sess)) cc_log(CC_LOG_ERROR, "msgx", "ws event: out of memory");
    free(a);
}

/* 公开命令：a = room_id（可为 NULL），arg 接管 */
static cc_req mx_submit(cc_core *c, int kind, const char *room, char *arg) {
    uint64_t sess = c && c->mx ? cs_h_session(c, NULL, 0) : 0;
    cmd *m = sess ? calloc(1, sizeof *m) : NULL;
    if (!m) {
        free(arg);
        return 0;
    }
    m->kind = kind;
    m->a = dup_str(room);
    m->c = arg;
    m->sess = sess;
    m->cancel = cc_net_cancel_new();
    if ((room && !m->a) || !m->cancel) {
        free_cmd(m);
        return 0;
    }
    cc_mutex_lock(&c->mu);
    cc_req req = m->req = ++c->next_req;
    if (c->tail) c->tail->next = m;
    else c->head = m;
    c->tail = m;
    cc_cond_signal(&c->cv);
    cc_mutex_unlock(&c->mu);
    return req;
}

/* {"id":…, 另一个键} 参数（key 为 NULL 时只有 id） */
static char *mx_arg(const char *id, const char *key, const char *sval, int bval) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "id");
    cj_w_str(&w, id);
    if (key) {
        cj_w_key(&w, key);
        if (sval) cj_w_str(&w, sval);
        else cj_w_bool(&w, bval != 0);
    }
    cj_w_obj_end(&w);
    return cj_w_finish(&w, NULL);
}

/* room 与消息 ID：校验字符集并转小写（同 pf_id） */
static bool mx_ids(const char *room, const char *mid, char r[PF_ID_CAP], char m[PF_ID_CAP]) {
    return pf_id(room, r) && (!mid || pf_id(mid, m)) && strncmp(r, CC_DB_LOCAL_PREFIX, 6) != 0 &&
           (!mid || strncmp(m, CC_DB_LOCAL_PREFIX, 6) != 0);
}

size_t cc_reaction_keys(const char *const **keys) {
    static const char *const k[] = { "\xF0\x9F\x91\x8D", "\xE2\x9D\xA4\xEF\xB8\x8F", "\xF0\x9F\x98\x82",
                                     "\xF0\x9F\x8E\x89", "\xF0\x9F\x98\xAE", "\xF0\x9F\x98\xA2" };
    if (keys) *keys = k;
    return sizeof k / sizeof k[0];
}

cc_req cc_reaction_toggle(cc_core *c, const char *room_id, const char *message_id, const char *reaction_key) {
    char r[PF_ID_CAP], m[PF_ID_CAP];
    if (!c || !message_id || !mx_ids(room_id, message_id, r, m) || !cc_mx_reaction_key_ok(reaction_key)) return 0;
    char *arg = mx_arg(m, "key", reaction_key, 0);
    return arg ? mx_submit(c, CC_MX_CMD_REACT, r, arg) : 0;
}

cc_req cc_reactions_load(cc_core *c, const char *room_id, const char *message_id) {
    char r[PF_ID_CAP], m[PF_ID_CAP];
    if (!c || !message_id || !mx_ids(room_id, message_id, r, m)) return 0;
    char *arg = mx_arg(m, NULL, NULL, 0);
    return arg ? mx_submit(c, CC_MX_CMD_REACTIONS, r, arg) : 0;
}

int cc_reactions_get(cc_core *c, const char *room_id, const char *message_id, char *buf, size_t cap) {
    char r[PF_ID_CAP], m[PF_ID_CAP];
    if (buf && cap) buf[0] = 0;
    if (!c || !c->mx || !buf || !cap || !message_id || !mx_ids(room_id, message_id, r, m)) return CC_ERR_INVALID;
    return cc_mx_reactions_get(c->mx, r, m, buf, cap);
}

cc_req cc_message_pin(cc_core *c, const char *room_id, const char *message_id, bool pinned) {
    char r[PF_ID_CAP], m[PF_ID_CAP];
    if (!c || !message_id || !mx_ids(room_id, message_id, r, m)) return 0;
    char *arg = mx_arg(m, "pin", NULL, pinned);
    return arg ? mx_submit(c, CC_MX_CMD_PIN, r, arg) : 0;
}

cc_req cc_pinned_load(cc_core *c, const char *room_id) {
    char r[PF_ID_CAP];
    if (!c || !mx_ids(room_id, NULL, r, NULL)) return 0;
    return mx_submit(c, CC_MX_CMD_PINS, r, NULL);
}

int cc_pinned_get(cc_core *c, const char *room_id, char *buf, size_t cap) {
    char r[PF_ID_CAP];
    if (buf && cap) buf[0] = 0;
    if (!c || !c->mx || !buf || !cap || !mx_ids(room_id, NULL, r, NULL)) return CC_ERR_INVALID;
    return cc_mx_pinned_get(c->mx, r, buf, cap);
}

cc_req cc_message_favorite(cc_core *c, const char *room_id, const char *message_id, bool on) {
    char r[PF_ID_CAP], m[PF_ID_CAP];
    if (!c || !message_id || !mx_ids(room_id, message_id, r, m)) return 0;
    char *arg = mx_arg(m, "on", NULL, on);
    return arg ? mx_submit(c, CC_MX_CMD_FAV, r, arg) : 0;
}

cc_req cc_favorites_load(cc_core *c, int limit, int offset) {
    if (!c || limit < 0 || limit > 100 || offset < 0) return 0;
    char arg[64];
    snprintf(arg, sizeof arg, "{\"limit\":%d,\"offset\":%d}", limit, offset);
    return mx_submit(c, CC_MX_CMD_FAVS, NULL, dup_str(arg));
}

int cc_message_favorited(cc_core *c, const char *message_id) {
    char m[PF_ID_CAP];
    if (!c || !c->mx || !pf_id(message_id, m)) return -1;
    return cc_mx_favorited(c->mx, m);
}

bool cc_text_mentions_all(const char *text) { return cc_mx_text_mentions_all(text); }

int cc_mention_all_allowed(cc_core *c, const char *room_id) {
    char r[PF_ID_CAP];
    if (!c || !mx_ids(room_id, NULL, r, NULL)) return -1;
    /* 会话列表里是私聊 / 收藏夹：不限 */
    const cc_chat_list_view *v = cc_snap_chats_acquire(core_snap(c, false));
    int type = -1;
    for (size_t i = 0; v && i < v->count && type < 0; i++)
        if (v->rows[i].chat.room_id && !strcmp(v->rows[i].chat.room_id, r)) type = (int)v->rows[i].chat.room_type;
    cc_chat_list_release(v);
    if (type == CC_ROOM_PRIVATE || type == CC_ROOM_FAVORITE) return 1;
    int role = cc_group_my_role(c, r, NULL, 0);
    if (role == CC_GROUP_ROLE_OWNER || role == CC_GROUP_ROLE_ADMIN) return 1;
    if (role == CC_GROUP_ROLE_MEMBER || role == CC_GROUP_ROLE_NONE) return 0;
    return -1;
}

static void policy_derive(cc_group_policy *p) {
    bool owner = p->role == CC_GROUP_ROLE_OWNER, admin = p->role == CC_GROUP_ROLE_ADMIN;
    bool known = p->role == CC_GROUP_ROLE_OWNER || p->role == CC_GROUP_ROLE_ADMIN || p->role == CC_GROUP_ROLE_MEMBER;
    p->can_manage = owner || admin;
    p->can_invite = p->can_manage || (known && p->member_can_invite);
    p->can_pin = p->can_manage || (known && p->member_can_pin_messages);
    p->can_create_polls = p->can_manage || (known && p->member_can_create_polls);
    p->can_mention_all = p->can_manage;
    p->can_edit_info = p->can_manage;
    p->can_transfer = owner;
    p->can_dissolve = owner;
    int64_t now = (int64_t)time(NULL) * 1000;
    bool gm = p->global_mute_enabled && (!p->global_mute_until_ms || p->global_mute_until_ms > now);
    bool mm = p->my_muted && (!p->my_mute_until_ms || p->my_mute_until_ms > now);
    p->can_send = known && (p->can_manage || (!gm && !mm));
}

int cc_group_policy_get(cc_core *c, const char *room_id, cc_group_policy *out) {
    char id[PF_ID_CAP];
    if (out) memset(out, 0, sizeof *out);
    if (!c || !out || !pf_id(room_id, id)) return CC_ERR_INVALID;
    if (!c->pf || cc_pf_policy(c->pf, id, out) != 0) {
        out->role = CC_GROUP_ROLE_UNKNOWN;
        return 1;
    }
    policy_derive(out);
    return 0;
}

int cc_message_pin_allowed(cc_core *c, const char *room_id) {
    char r[PF_ID_CAP];
    if (!c || !mx_ids(room_id, NULL, r, NULL)) return -1;
    const cc_chat_list_view *v = cc_snap_chats_acquire(core_snap(c, false));
    int type = -1;
    for (size_t i = 0; v && i < v->count && type < 0; i++)
        if (v->rows[i].chat.room_id && !strcmp(v->rows[i].chat.room_id, r)) type = (int)v->rows[i].chat.room_type;
    cc_chat_list_release(v);
    if (type == CC_ROOM_PRIVATE || type == CC_ROOM_FAVORITE) return 1;
    cc_group_policy p;
    if (cc_group_policy_get(c, r, &p) != 0) return -1;
    if (p.can_pin) return 1;
    if (p.role == CC_GROUP_ROLE_NONE) return 0;
    if (p.role == CC_GROUP_ROLE_MEMBER) return p.settings_known ? 0 : -1;
    return -1;
}

/* 测试用 */
struct cc_mx *cc_core_test_mx(cc_core *c);
struct cc_mx *cc_core_test_mx(cc_core *c) { return c ? c->mx : NULL; }

/* ---------------------------------------------------------------- 附件上传与下载（T032） */

static uint64_t at_h_session(void *ctx, cc_session_info *me) {
    cc_core *c = (cc_core *)ctx;
    uint64_t sess = 0;
    if (!c->auth || !cc_auth_logged_in(c->auth, &sess)) return 0;
    if (me) cc_auth_get(c->auth, me);
    return sess;
}

static void at_h_emit(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload) {
    cc_core *c = (cc_core *)ctx;
    if (kind == CC_EV_SEND_STATE) cc_cs_changed(c->cs); /* 会话列表行的 last_delivery / pending 跟着重新发布 */
    push_event(c, kind, req, code, message, payload);
}

static bool at_h_enqueue(void *ctx, int kind, cc_req req, const char *a, const char *b, uint64_t sess) {
    cc_core *c = (cc_core *)ctx;
    cmd *m = calloc(1, sizeof *m);
    if (!m) return false;
    m->kind = kind;
    m->a = dup_str(a);
    m->b = dup_str(b);
    m->sess = sess;
    /* 请求号放在 c 里、命令本身 req 为 0：交接排队期间 cc_cancel 找不到它（上传已完成，交接后按发送管线取消） */
    char rq[32];
    snprintf(rq, sizeof rq, "%llu", (unsigned long long)req);
    m->c = dup_str(rq);
    if ((a && !m->a) || (b && !m->b) || !m->c) {
        free_cmd(m);
        return false;
    }
    cc_mutex_lock(&c->mu);
    if (c->tail) c->tail->next = m;
    else c->head = m;
    c->tail = m;
    cc_cond_signal(&c->cv);
    cc_mutex_unlock(&c->mu);
    return true;
}

static void at_h_send(void *ctx, cc_req req, const char *room, const char *lid, const char *input, uint64_t sess) {
    cc_core *c = (cc_core *)ctx;
    if (!c->snd) {
        if (req) push_api_fail(c, req, CC_FAIL_UNKNOWN, 0, false, 0, CC_ERR_NOMEM, "内存不足");
        return;
    }
    cc_send_run(c->snd, CC_SEND_CMD_HANDOFF, req, room, lid, input, sess, NULL);
}

/* <数据目录>/accounts/<编码后的账号>/upload-tmp（账号数据开着时） */
static bool at_tmp_path(cc_core *c, char *out, size_t cap) {
    bool ok = false;
    cc_mutex_lock(&c->db_mu);
    if (c->db && c->db_account && c->data_dir) {
        char enc[66];
        cc_store_encode_name(c->db_account, enc);
        int n = snprintf(out, cap, "%s" PATH_SEP "accounts" PATH_SEP "%s" PATH_SEP "upload-tmp", c->data_dir, enc);
        ok = n > 0 && (size_t)n < cap;
    }
    cc_mutex_unlock(&c->db_mu);
    return ok;
}

static bool at_h_tmp_dir(void *ctx, char *out, size_t cap) { return at_tmp_path((cc_core *)ctx, out, cap); }

static bool at_h_download_dir(void *ctx, char *out, size_t cap) {
    cc_core *c = (cc_core *)ctx;
    cc_app_prefs p;
    cc_prefs_read(c->prefs, &p);
    if (p.download_dir[0]) {
        int n = snprintf(out, cap, "%s", p.download_dir);
        return n > 0 && (size_t)n < cap;
    }
    return cc_at_system_download_dir(out, cap);
}

static cc_req at_h_new_req(void *ctx) {
    cc_core *c = (cc_core *)ctx;
    cc_mutex_lock(&c->mu);
    cc_req r = ++c->next_req;
    cc_mutex_unlock(&c->mu);
    return r;
}

/* 缩略图：运行模式持久化 + 明文才传（同 iOS thumbnailRuntimeAllowed） */
static int at_h_thumbs(void *ctx) {
    cc_core *c = (cc_core *)ctx;
    if (!c->cs) return -1;
    int relay = cc_cs_relay_only(c->cs), e2ee = cc_cs_e2ee(c->cs);
    if (relay < 0 || e2ee < 0) return -1;
    return !relay && !e2ee ? 1 : 0;
}

static int at_h_send_mode(void *ctx) { return snd_mode_check((cc_core *)ctx, true); }

/* 贴纸原图（T034）：经图片管线的磁盘缓存（7 天）取到 dest */
static int at_h_sticker_fetch(void *ctx, const char *pack_id, const char *object_key, cc_net_cancel *cancel, const char *dest,
                              int32_t *code) {
    cc_core *c = (cc_core *)ctx;
    if (!c->img) {
        *code = CC_ERR_NOMEM;
        return CC_IMAGE_FAILED;
    }
    return cc_img_fetch_file(c->img, CC_IMAGE_STICKER, pack_id, object_key, cancel, dest, code);
}

static void core_at_create(cc_core *c) {
    cc_at_host h;
    memset(&h, 0, sizeof h);
    h.ctx = c;
    h.call = tl_op_call;
    h.net = c->net;
    h.session = at_h_session;
    h.emit = at_h_emit;
    h.emit_fail = tl_op_fail;
    h.fail_local = tl_op_fail_local;
    h.enqueue = at_h_enqueue;
    h.send = at_h_send;
    h.tl = snd_op_tl;
    h.tmp_dir = at_h_tmp_dir;
    h.send_mode = at_h_send_mode;
    h.download_dir = at_h_download_dir;
    h.new_req = at_h_new_req;
    h.room_lm = snd_op_room_lm;
    h.db = cs_h_db;
    h.thumbs = at_h_thumbs;
    h.sticker_fetch = at_h_sticker_fetch;
    c->at = cc_at_new(&h);
    if (!c->at) cc_log(CC_LOG_ERROR, "attach", "create: out of memory, attachments disabled");
}

static void core_at_run(cc_core *c, cmd *m) {
    if (!c->at) return;
    cc_req req = m->c ? (cc_req)strtoull(m->c, NULL, 10) : 0;
    cc_at_run(c->at, m->kind, req, m->a, m->b, m->sess);
}

/* 登录后：上次异常退出留下的压缩临时文件（这时还没有上传，整个目录删掉） */
static void core_at_on_login(cc_core *c) {
    char dir[1200];
    if (at_tmp_path(c, dir, sizeof dir)) cc_path_remove_tree(dir);
}

cc_req cc_send_files(cc_core *c, const char *room_id, const cc_send_files_in *in, char *local_id, size_t cap) {
    if (local_id && cap) local_id[0] = 0;
    uint64_t sess = 0;
    char lid[CC_SEND_LOCAL_ID_LEN];
    if (!c || !c->at || (local_id && cap < CC_SEND_LOCAL_ID_LEN) || !snd_ready(c, room_id, &sess) ||
        snd_mode_check(c, true) != CC_SEND_OK || !cc_send_new_local_id(lid, sizeof lid))
        return 0;
    cc_req r = cc_at_send_files(c->at, room_id, in, lid, sess);
    if (r && local_id) snprintf(local_id, cap, "%s", lid);
    return r;
}

cc_req cc_attachment_download(cc_core *c, const cc_download_in *in) {
    uint64_t sess = 0;
    if (!c || !c->at || !c->auth || !cc_auth_logged_in(c->auth, &sess)) return 0;
    return cc_at_download(c->at, in, sess);
}

/* 测试用 */
struct cc_at *cc_core_test_at(cc_core *c);
struct cc_at *cc_core_test_at(cc_core *c) { return c ? c->at : NULL; }
uint64_t cc_core_test_session(cc_core *c);
uint64_t cc_core_test_session(cc_core *c) {   /* 测试：当前会话号（给 cc_at_download_ex）；未登录为 0 */
    uint64_t sess = 0;
    return c && c->auth && cc_auth_logged_in(c->auth, &sess) ? sess : 0;
}

/* ---------------------------------------------------------------- 好友、申请、黑名单、举报、我的二维码（T040） */

static cc_net *fr_h_net(void *ctx) { return ((cc_core *)ctx)->net; }

/* 举报附带最近消息：收集打开的会话窗口里已确认的行（后台线程，同 cc_tl_hook_* 的线程要求） */
typedef struct {
    int64_t us;
    char *json;
} fr_ctx_row;
typedef struct {
    fr_ctx_row *v;
    size_t n, cap;
    bool oom;
} fr_ctx_acc;

static char *fr_ctx_collect(void *u, const char *id, int64_t sort_us, bool local, const char *json) {
    fr_ctx_acc *a = (fr_ctx_acc *)u;
    (void)id;
    if (local || !json || a->oom) return NULL;
    if (a->n == a->cap) {
        size_t nc = a->cap ? a->cap * 2 : 64;
        fr_ctx_row *nv = realloc(a->v, nc * sizeof *nv);
        if (!nv) {
            a->oom = true;
            return NULL;
        }
        a->v = nv;
        a->cap = nc;
    }
    char *d = dup_str(json);
    if (!d) {
        a->oom = true;
        return NULL;
    }
    a->v[a->n].us = sort_us;
    a->v[a->n++].json = d;
    return NULL; /* 不改行 */
}

static int fr_ctx_cmp(const void *x, const void *y) {
    int64_t a = ((const fr_ctx_row *)x)->us, b = ((const fr_ctx_row *)y)->us;
    return a < b ? -1 : a > b;
}

/* 运行模式同 at_h_thumbs：E2EE 或 relay_only 时服务端没有明文，要客户端提交（同 iOS ReportContextBuilder，取界面里的
 * 最近消息）。会话没打开时本机没有可用的消息（relay_only 不落盘），返回 NULL。 */
static char *fr_h_report_context(void *ctx, const char *room, int *mode) {
    cc_core *c = (cc_core *)ctx;
    int relay = c->cs ? cc_cs_relay_only(c->cs) : -1, e2ee = c->cs ? cc_cs_e2ee(c->cs) : -1;
    *mode = relay == 1 || e2ee == 1 ? 1 : relay == 0 && e2ee == 0 ? 0 : -1;
    if (*mode == 0 || !room) return NULL;
    cc_tl *tl = core_tl(c, false);
    if (!tl) return NULL;
    fr_ctx_acc a;
    memset(&a, 0, sizeof a);
    cc_tl_hook_rewrite(tl, room, fr_ctx_collect, &a);
    char *out = NULL;
    if (!a.oom && a.n) {
        qsort(a.v, a.n, sizeof *a.v, fr_ctx_cmp);
        const char **js = malloc(a.n * sizeof *js);
        if (js) {
            for (size_t i = 0; i < a.n; i++) js[i] = a.v[i].json;
            out = cc_fr_context_json(js, a.n);
            free(js);
        }
    }
    if (a.oom) cc_log(CC_LOG_WARN, "friends", "report context: out of memory");
    for (size_t i = 0; i < a.n; i++) free(a.v[i].json);
    free(a.v);
    return out;
}

static void core_fr_create(cc_core *c) {
    cc_fr_host h;
    memset(&h, 0, sizeof h);
    h.ctx = c;
    h.call = tl_op_call;
    h.session = cs_h_session;
    h.emit = cs_h_emit;
    h.emit_fail = cs_h_emit_fail;
    h.fail_local = tl_op_fail_local;
    h.enqueue = pf_h_enqueue;
    h.db = cs_h_db;
    h.net = fr_h_net;
    h.report_context = fr_h_report_context;
    c->fr = cc_fr_new(&h);
    if (!c->fr) cc_log(CC_LOG_ERROR, "friends", "create: out of memory, friends disabled");
}

static void core_fr_run(cc_core *c, cmd *m) {
    if (!c->fr) {
        if (m->req) push_event(c, CC_EV_FAILED, m->req, CC_ERR_NOMEM, dup_str("内存不足"), NULL);
        return;
    }
    cc_fr_run(c->fr, m->kind, m->req, m->a, m->c, m->code, m->sess, m->cancel);
}

/* WS 会话线程：好友申请、删除、好友资料事件排进后台线程（带当前会话代次） */
static void core_fr_ws_event(cc_core *c, int kind, const char *text, size_t len) {
    if (!c->fr || !c->auth || !cc_fr_wants(kind)) return;
    uint64_t sess = cs_h_session(c, NULL, 0);
    if (!sess) return;
    char *a = malloc(len + 1);
    if (!a) {
        cc_log(CC_LOG_ERROR, "friends", "ws event: out of memory");
        return;
    }
    memcpy(a, text, len);
    a[len] = 0;
    if (!pf_h_enqueue(c, CC_FR_CMD_WS, a, kind, sess)) cc_log(CC_LOG_ERROR, "friends", "ws event: out of memory");
    free(a);
}

/* 公开命令：a 复制，arg 接管；绑定提交时的会话。未登录或内存不足返回 0 */
/* 绑定会话 sess 的命令（sess 为 0 不排）；arg 的所有权转给命令 */
static cc_req sess_submit(cc_core *c, uint64_t sess, int kind, const char *a, char *arg, int code) {
    cmd *m = c && sess ? calloc(1, sizeof *m) : NULL;
    if (!m) {
        free(arg);
        return 0;
    }
    m->kind = kind;
    m->a = dup_str(a);
    m->c = arg;
    m->code = code;
    m->sess = sess;
    m->cancel = cc_net_cancel_new();
    if ((a && !m->a) || !m->cancel) {
        free_cmd(m);
        return 0;
    }
    cc_mutex_lock(&c->mu);
    cc_req req = m->req = ++c->next_req;
    if (kind == CC_CT_CMD_TRANSLATE && c->tr_nthreads > 0) {
        if (c->tr_tail) c->tr_tail->next = m;
        else c->tr_head = m;
        c->tr_tail = m;
        cc_cond_signal(&c->tr_cv);
    } else {
        if (c->tail) c->tail->next = m;
        else c->head = m;
        c->tail = m;
        cc_cond_signal(&c->cv);
    }
    cc_mutex_unlock(&c->mu);
    return req;
}

static cc_req fr_submit(cc_core *c, int kind, const char *a, char *arg, int code) {
    if (!c || !c->fr) {
        free(arg);
        return 0;
    }
    return sess_submit(c, cs_h_session(c, NULL, 0), kind, a, arg, code);
}

cc_req cc_friends_load(cc_core *c) { return c ? fr_submit(c, CC_FR_CMD_FRIENDS, NULL, NULL, 0) : 0; }

int cc_friends_get(cc_core *c, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    return c ? cc_fr_friends_get(c->fr, buf, cap) : CC_ERR_INVALID;
}

int cc_friend_get(cc_core *c, const char *user_id, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    char id[PF_ID_CAP];
    if (!c || !pf_id(user_id, id)) return CC_ERR_INVALID;
    return cc_fr_friend_get(c->fr, id, buf, cap);
}

int cc_friend_is(cc_core *c, const char *user_id) {
    char id[PF_ID_CAP];
    if (!c || !pf_id(user_id, id)) return -1;
    return cc_fr_is_friend(c->fr, id);
}

cc_req cc_user_search(cc_core *c, const char *keyword, int limit) {
    if (!c || !keyword || limit < 0) return 0;
    size_t len = 0, off = cc_utf8_trim_space(keyword, strlen(keyword), &len);
    if (!len || len > 256) return 0;
    char *k = malloc(len + 1);
    if (!k) return 0;
    memcpy(k, keyword + off, len);
    k[len] = 0;
    cc_req r = fr_submit(c, CC_FR_CMD_SEARCH, k, NULL, limit == 0 ? 20 : limit > 50 ? 50 : limit);
    free(k);
    return r;
}

cc_req cc_friend_requests_load(cc_core *c) { return c ? fr_submit(c, CC_FR_CMD_REQUESTS, NULL, NULL, 0) : 0; }

int cc_friend_requests_get(cc_core *c, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    return c ? cc_fr_requests_get(c->fr, buf, cap) : CC_ERR_INVALID;
}

int cc_friend_requests_pending(cc_core *c) { return c && c->fr ? cc_fr_pending(c->fr) : -1; }

cc_req cc_friend_request_send(cc_core *c, const char *user_id, const char *message) {
    char id[PF_ID_CAP];
    if (!c || !pf_id(user_id, id)) return 0;
    char *msg = NULL;
    if (message) {
        size_t len = 0, off = cc_utf8_trim_space(message, strlen(message), &len);
        if (len > 1024) return 0;
        if (len) {
            msg = malloc(len + 1);
            if (!msg) return 0;
            memcpy(msg, message + off, len);
            msg[len] = 0;
        }
    }
    return fr_submit(c, CC_FR_CMD_REQ_SEND, id, msg, 0);
}

cc_req cc_friend_request_respond(cc_core *c, const char *request_id, bool accept) {
    char id[PF_ID_CAP];
    if (!c || !pf_id(request_id, id)) return 0;
    return fr_submit(c, CC_FR_CMD_REQ_RESPOND, id, NULL, accept ? 1 : 0);
}

cc_req cc_friend_request_withdraw(cc_core *c, const char *request_id) {
    char id[PF_ID_CAP];
    if (!c || !pf_id(request_id, id)) return 0;
    return fr_submit(c, CC_FR_CMD_REQ_WITHDRAW, id, NULL, 0);
}

cc_req cc_friend_remark_set(cc_core *c, const char *user_id, const char *remark) {
    char id[PF_ID_CAP];
    if (!c || !pf_id(user_id, id)) return 0;
    char *r = NULL;
    if (remark) {
        if (strlen(remark) > 4096) return 0;
        r = cc_fr_remark_norm(remark);
        if (!r) {
            size_t len = 0;
            cc_utf8_trim_space(remark, strlen(remark), &len);
            if (len) return 0; /* 非空却规范化失败：内存不足 */
        }
    }
    return fr_submit(c, CC_FR_CMD_REMARK, id, r, 0);
}

cc_req cc_friend_delete(cc_core *c, const char *user_id) {
    char id[PF_ID_CAP];
    if (!c || !pf_id(user_id, id)) return 0;
    return fr_submit(c, CC_FR_CMD_DELETE, id, NULL, 0);
}

cc_req cc_friend_chat(cc_core *c, const char *user_id) {
    char id[PF_ID_CAP];
    if (!c || !pf_id(user_id, id)) return 0;
    return fr_submit(c, CC_FR_CMD_CHAT, id, NULL, 0);
}

cc_req cc_blocked_load(cc_core *c) { return c ? fr_submit(c, CC_FR_CMD_BLOCKED, NULL, NULL, 0) : 0; }

int cc_blocked_get(cc_core *c, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    return c ? cc_fr_blocked_get(c->fr, buf, cap) : CC_ERR_INVALID;
}

int cc_user_is_blocked(cc_core *c, const char *user_id) {
    char id[PF_ID_CAP];
    if (!c || !pf_id(user_id, id)) return -1;
    return cc_fr_is_blocked(c->fr, id);
}

cc_req cc_user_block(cc_core *c, const char *user_id, bool block) {
    char id[PF_ID_CAP];
    if (!c || !pf_id(user_id, id)) return 0;
    return fr_submit(c, CC_FR_CMD_BLOCK, id, NULL, block ? 1 : 0);
}

cc_req cc_my_qr_load(cc_core *c, bool reset) { return c ? fr_submit(c, CC_FR_CMD_QR, NULL, NULL, reset ? 1 : 0) : 0; }

int cc_my_qr_get(cc_core *c, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    return c ? cc_fr_qr_get(c->fr, buf, cap) : CC_ERR_INVALID;
}

cc_req cc_qr_card_load(cc_core *c, const char *token) {
    if (!c || !token || !*token || strlen(token) > 128) return 0;
    for (const char *p = token; *p; p++) {
        char ch = *p;
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-'))
            return 0;
    }
    return fr_submit(c, CC_FR_CMD_QR_CARD, token, NULL, 0);
}

static bool report_reason_ok(const char *r) {
    static const char *const ok[] = { "harassment", "fraud", "inappropriate_content", "spam", "illegal", "other" };
    for (size_t i = 0; i < sizeof ok / sizeof ok[0]; i++)
        if (!strcmp(r, ok[i])) return true;
    return false;
}

cc_req cc_report_submit(cc_core *c, const cc_report_in *in) {
    if (!c || !in) return 0;
    const char *type = in->target_type == CC_REPORT_ROOM      ? "room"
                       : in->target_type == CC_REPORT_USER    ? "user"
                       : in->target_type == CC_REPORT_MESSAGE ? "message"
                                                              : NULL;
    char tid[PF_ID_CAP], rid[PF_ID_CAP];
    if (!type || !pf_id(in->target_id, tid)) return 0;
    const char *room = NULL;
    if (in->room_id) {
        if (!(room = pf_id(in->room_id, rid))) return 0;
    }
    if (in->target_type == CC_REPORT_MESSAGE && !room) return 0;
    if (in->target_type == CC_REPORT_ROOM) room = NULL; /* 举报会话时 room_id 就是 target_id */
    if (in->reason && !report_reason_ok(in->reason)) return 0;
    size_t clen = 0, coff = 0;
    if (in->content) {
        if (strlen(in->content) > 65536) return 0;
        coff = cc_utf8_trim_space(in->content, strlen(in->content), &clen);
    }
    if (in->screenshot_count > FR_REPORT_SHOTS_MAX || (in->screenshot_count && !in->screenshots)) return 0;
    if (in->target_type != CC_REPORT_MESSAGE) {
        if (!clen) return 0;
        if (!in->screenshot_count && !in->include_recent_messages) return 0;
    }
    for (size_t i = 0; i < in->screenshot_count; i++) {
        const char *p = in->screenshots[i];
        const char *mime = p && *p ? cc_at_mime_of(p) : NULL;
        if (!mime || strncmp(mime, "image/", 6) != 0) return 0;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "target_type");
    cj_w_str(&w, type);
    cj_w_key(&w, "target_id");
    cj_w_str(&w, tid);
    if (room) {
        cj_w_key(&w, "room_id");
        cj_w_str(&w, room);
    }
    if (in->reason) {
        cj_w_key(&w, "reason");
        cj_w_str(&w, in->reason);
    }
    cj_w_key(&w, "content");
    cj_w_strn(&w, in->content ? in->content + coff : "", clen);
    cj_w_key(&w, "shots");
    cj_w_arr_begin(&w);
    for (size_t i = 0; i < in->screenshot_count; i++) cj_w_str(&w, in->screenshots[i]);
    cj_w_arr_end(&w);
    cj_w_key(&w, "include_recent_messages");
    cj_w_bool(&w, in->include_recent_messages);
    if (in->target_type == CC_REPORT_MESSAGE && (in->snapshot_text || in->snapshot_type)) {
        /* 服务端按字符（Unicode 标量）限正文 2000、类型 32，超过整次 400：按码点截，不截半个字符 */
        const char *st = in->snapshot_text ? in->snapshot_text : "";
        const char *sy = in->snapshot_type ? in->snapshot_type : "text";
        cj_w_key(&w, "snapshot");
        cj_w_obj_begin(&w);
        cj_w_key(&w, "text");
        cj_w_strn(&w, st, cc_fr_cp_prefix(st, strlen(st), FR_CONTEXT_TEXT_MAX));
        cj_w_key(&w, "message_type");
        cj_w_strn(&w, sy, cc_fr_cp_prefix(sy, strlen(sy), 32));
        cj_w_obj_end(&w);
    }
    cj_w_obj_end(&w);
    char *body = cj_w_finish(&w, NULL);
    return body ? fr_submit(c, CC_FR_CMD_REPORT, NULL, body, 0) : 0;
}

/* ---------------------------------------------------------------- 群管理（T041） */

static bool gp_h_tmp_dir(void *ctx, char *out, size_t cap) { return at_tmp_path((cc_core *)ctx, out, cap); }

static int gp_h_my_role(void *ctx, const char *room) {
    cc_core *c = (cc_core *)ctx;
    return c->pf ? cc_pf_my_role(c->pf, room, NULL, 0) : CC_GROUP_ROLE_UNKNOWN;
}

/* 管理操作后的联动（后台线程）：群资料重拉、会话列表重同步、本机退群 / 解散时合成事件交给会话列表与群资料
 * （与他端事件同一路径；服务端退群不推送，解散的推送本机也会再收到一次，重复删除无害） */
static void gp_h_sync(void *ctx, const char *room, int what, uint64_t sess) {
    cc_core *c = (cc_core *)ctx;
    if (what == CC_GP_SYNC_GROUP) {
        /* 只重拉加载过的群（界面开着资料页或会话）；没加载过的等界面需要时再 cc_group_load */
        if (c->pf && cc_pf_my_role(c->pf, room, NULL, 0) != CC_GROUP_ROLE_UNKNOWN &&
            !pf_h_enqueue(c, CC_PF_CMD_GROUP, room, 0, sess))
            cc_log(CC_LOG_ERROR, "groups", "group reload: out of memory");
        return;
    }
    if (what == CC_GP_SYNC_CHATS) {
        /* 走会话列表自己的排队（内部同步只认排着的位，与入群后补拉同一入口；会话已变时它自己丢弃） */
        if (c->cs) cc_cs_joined(c->cs, sess);
        return;
    }
    bool dis = what == CC_GP_SYNC_DISSOLVED;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "type");
    cj_w_str(&w, dis ? "group_dissolved" : "chat_deleted");
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room);
    if (!dis) {
        cj_w_key(&w, "for_both");
        cj_w_bool(&w, false);
        cj_w_key(&w, "left_group");
        cj_w_bool(&w, true);
    }
    cj_w_obj_end(&w);
    size_t len = 0;
    char *s = cj_w_finish(&w, &len);
    int kind = dis ? CC_WSE_GROUP_DISSOLVED : CC_WSE_CHAT_DELETED;
    if (s && c->cs) cc_cs_ws_event(c->cs, kind, s, len, sess);
    if (s && c->pf && !pf_h_enqueue(c, CC_PF_CMD_WS, s, kind, sess)) cc_log(CC_LOG_ERROR, "groups", "left: out of memory");
    if (!s) cc_log(CC_LOG_ERROR, "groups", "left: out of memory");
    free(s);
}

static void core_gp_create(cc_core *c) {
    cc_gp_host h;
    memset(&h, 0, sizeof h);
    h.ctx = c;
    h.call = tl_op_call;
    h.session = cs_h_session;
    h.emit = cs_h_emit;
    h.emit_fail = cs_h_emit_fail;
    h.fail_local = tl_op_fail_local;
    h.enqueue = pf_h_enqueue;
    h.net = fr_h_net;
    h.tmp_dir = gp_h_tmp_dir;
    h.my_role = gp_h_my_role;
    h.sync = gp_h_sync;
    c->gp = cc_gp_new(&h);
    if (!c->gp) cc_log(CC_LOG_ERROR, "groups", "create: out of memory, groups disabled");
}

static void core_gp_run(cc_core *c, cmd *m) {
    if (!c->gp) {
        if (m->req) push_event(c, CC_EV_FAILED, m->req, CC_ERR_NOMEM, dup_str("内存不足"), NULL);
        return;
    }
    cc_gp_run(c->gp, m->kind, m->req, m->a, m->c, m->code, m->sess, m->cancel);
}

static void core_gp_ws_event(cc_core *c, int kind, const char *text, size_t len) {
    if (!c->gp || !c->auth || !cc_gp_wants(kind)) return;
    uint64_t sess = cs_h_session(c, NULL, 0);
    if (!sess) return;
    char *a = malloc(len + 1);
    if (!a) {
        cc_log(CC_LOG_ERROR, "groups", "ws event: out of memory");
        return;
    }
    memcpy(a, text, len);
    a[len] = 0;
    if (!pf_h_enqueue(c, CC_GP_CMD_WS, a, kind, sess)) cc_log(CC_LOG_ERROR, "groups", "ws event: out of memory");
    free(a);
}

/* 公开命令：a 复制，arg 接管；绑定提交时的会话。未登录或内存不足返回 0 */
static cc_req gp_submit(cc_core *c, int kind, const char *a, char *arg, int code) {
    uint64_t sess = c ? cs_h_session(c, NULL, 0) : 0;
    cmd *m = sess && c->gp ? calloc(1, sizeof *m) : NULL;
    if (!m) {
        free(arg);
        return 0;
    }
    m->kind = kind;
    m->a = dup_str(a);
    m->c = arg;
    m->code = code;
    m->sess = sess;
    m->cancel = cc_net_cancel_new();
    if ((a && !m->a) || !m->cancel) {
        free_cmd(m);
        return 0;
    }
    cc_mutex_lock(&c->mu);
    cc_req req = m->req = ++c->next_req;
    if (c->tail) c->tail->next = m;
    else c->head = m;
    c->tail = m;
    cc_cond_signal(&c->cv);
    cc_mutex_unlock(&c->mu);
    return req;
}

/* 可选文本：NULL → *out NULL 且 true；去空白后为空 → *out NULL、*empty true；超过 max 个字符或内存不足 → false */
static bool gp_text(const char *s, size_t max_cp, char **out, bool *empty) {
    *out = NULL;
    if (empty) *empty = false;
    if (!s) return true;
    if (strlen(s) > max_cp * 4 + 4096) return false;
    bool too_long = false;
    *out = cc_gp_text_norm(s, max_cp, &too_long);
    if (*out) return true;
    if (too_long) return false;
    size_t len = 0;
    cc_utf8_trim_space(s, strlen(s), &len);
    if (len) return false; /* 非空却规范化失败：内存不足 */
    if (empty) *empty = true;
    return true;
}

/* user_ids：1–max 个、合法、去重（转小写）；写进 w 的当前位置（数组） */
static bool gp_ids(cj_writer *w, const char *const *ids, size_t n, size_t max) {
    if (!ids || !n || n > max) return false;
    char(*seen)[PF_ID_CAP] = calloc(n, PF_ID_CAP);
    if (!seen) return false;
    size_t k = 0;
    bool ok = true;
    cj_w_arr_begin(w);
    for (size_t i = 0; i < n && ok; i++) {
        char id[PF_ID_CAP];
        if (!pf_id(ids[i], id)) {
            ok = false;
            break;
        }
        bool dup = false;
        for (size_t j = 0; j < k && !dup; j++) dup = !strcmp(seen[j], id);
        if (dup) continue;
        memcpy(seen[k++], id, PF_ID_CAP);
        cj_w_str(w, id);
    }
    cj_w_arr_end(w);
    free(seen);
    return ok;
}

cc_req cc_my_groups_load(cc_core *c) { return c ? gp_submit(c, CC_GP_CMD_MY, NULL, NULL, 0) : 0; }

int cc_my_groups_get(cc_core *c, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    return c ? cc_gp_groups_get(c->gp, buf, cap) : CC_ERR_INVALID;
}

cc_req cc_group_create(cc_core *c, const cc_group_create_in *in) {
    if (!c || !in || !in->name) return 0;
    char *name = NULL, *desc = NULL;
    bool ne = false;
    if (!gp_text(in->name, GP_NAME_MAX, &name, &ne) || !name) return 0;
    if (!gp_text(in->description, GP_DESC_MAX, &desc, NULL)) {
        free(name);
        return 0;
    }
    if (in->avatar_path && (!*in->avatar_path || strlen(in->avatar_path) > 4096)) {
        free(name);
        free(desc);
        return 0;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "name");
    cj_w_str(&w, name);
    if (desc) {
        cj_w_key(&w, "description");
        cj_w_str(&w, desc);
    }
    free(name);
    free(desc);
    cj_w_key(&w, "member_ids");
    if (!gp_ids(&w, in->member_ids, in->member_count, GP_PICK_MAX)) {
        cj_w_free(&w);
        return 0;
    }
    if (in->avatar_path) {
        cj_w_key(&w, "avatar");
        cj_w_str(&w, in->avatar_path);
    }
    cj_w_obj_end(&w);
    char *body = cj_w_finish(&w, NULL);
    return body ? gp_submit(c, CC_GP_CMD_CREATE, NULL, body, 0) : 0;
}

cc_req cc_group_update(cc_core *c, const char *room_id, const char *name, const char *description) {
    char rid[PF_ID_CAP];
    if (!c || !pf_id(room_id, rid) || (!name && !description)) return 0;
    char *n = NULL, *d = NULL;
    if (!gp_text(name, GP_NAME_MAX, &n, NULL) || (name && !n)) return 0; /* 群名不能为空 */
    bool de = false;
    if (!gp_text(description, GP_DESC_MAX, &d, &de)) {
        free(n);
        return 0;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    if (n) {
        cj_w_key(&w, "name");
        cj_w_str(&w, n);
    }
    if (description) {
        cj_w_key(&w, "description");
        cj_w_str(&w, de ? "" : d); /* 服务端 null 表示不改，清空要传空串 */
    }
    cj_w_obj_end(&w);
    free(n);
    free(d);
    char *body = cj_w_finish(&w, NULL);
    return body ? gp_submit(c, CC_GP_CMD_UPDATE, rid, body, 0) : 0;
}

cc_req cc_group_avatar_set(cc_core *c, const char *room_id, const char *path) {
    char rid[PF_ID_CAP];
    if (!c || !pf_id(room_id, rid) || !path || !*path || strlen(path) > 4096) return 0;
    char *p = dup_str(path);
    return p ? gp_submit(c, CC_GP_CMD_AVATAR, rid, p, 0) : 0;
}

cc_req cc_group_announcement_set(cc_core *c, const char *room_id, const char *content) {
    char rid[PF_ID_CAP];
    if (!c || !pf_id(room_id, rid)) return 0;
    char *t = NULL;
    if (content && (!gp_text(content, GP_ANNOUNCE_MAX, &t, NULL) || !t)) return 0;
    return gp_submit(c, CC_GP_CMD_ANNOUNCE, rid, t, 0);
}

cc_req cc_group_rules_load(cc_core *c, const char *room_id) {
    char rid[PF_ID_CAP];
    return c && pf_id(room_id, rid) ? gp_submit(c, CC_GP_CMD_RULES, rid, NULL, 0) : 0;
}

cc_req cc_group_rule_save(cc_core *c, const char *room_id, const char *rule_id, const char *title, const char *content,
                          int order_index, int is_active) {
    char rid[PF_ID_CAP], ru[PF_ID_CAP];
    if (!c || !pf_id(room_id, rid) || (rule_id && !pf_id(rule_id, ru)) || is_active < -1 || is_active > 1) return 0;
    if (!rule_id && (!title || !content)) return 0;
    if (content && strlen(content) > GP_RULE_CONTENT_MAX) return 0;
    char *t = NULL, *ct = NULL;
    if (!gp_text(title, GP_RULE_TITLE_MAX, &t, NULL) || (title && !t)) return 0;
    if (!gp_text(content, GP_RULE_CONTENT_MAX, &ct, NULL) || (content && !ct)) {
        free(t);
        return 0;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    if (rule_id) {
        cj_w_key(&w, "rule_id");
        cj_w_str(&w, ru);
    }
    if (t) {
        cj_w_key(&w, "title");
        cj_w_str(&w, t);
    }
    if (ct) {
        cj_w_key(&w, "content");
        cj_w_str(&w, ct);
    }
    if (order_index >= 0) {
        cj_w_key(&w, "order_index");
        cj_w_int(&w, order_index);
    }
    if (is_active >= 0) {
        cj_w_key(&w, "is_active");
        cj_w_bool(&w, is_active == 1);
    }
    cj_w_obj_end(&w);
    free(t);
    free(ct);
    if (rule_id && !title && !content && order_index < 0 && is_active < 0) {
        cj_w_free(&w);
        return 0; /* 什么都不改 */
    }
    char *body = cj_w_finish(&w, NULL);
    return body ? gp_submit(c, CC_GP_CMD_RULE_SAVE, rid, body, 0) : 0;
}

static cc_req gp_room_id(cc_core *c, int kind, const char *room_id, const char *id, int code) {
    char rid[PF_ID_CAP], x[PF_ID_CAP];
    if (!c || !pf_id(room_id, rid) || !pf_id(id, x)) return 0;
    char *arg = dup_str(x);
    return arg ? gp_submit(c, kind, rid, arg, code) : 0;
}

cc_req cc_group_rule_delete(cc_core *c, const char *room_id, const char *rule_id) {
    return gp_room_id(c, CC_GP_CMD_RULE_DELETE, room_id, rule_id, 0);
}

void cc_group_settings_in_init(cc_group_settings_in *in) {
    if (!in) return;
    in->join_approval_required = in->member_can_invite = in->invite_requires_approval = in->member_can_pin_messages = -1;
    in->member_can_create_polls = in->member_can_contact_admins = in->member_can_add_friends = -1;
    in->require_admin_to_add_friends = -1;
}

cc_req cc_group_settings_set(cc_core *c, const char *room_id, const cc_group_settings_in *in) {
    char rid[PF_ID_CAP];
    if (!c || !in || !pf_id(room_id, rid)) return 0;
    const struct {
        const char *k;
        int v;
    } f[] = { { "join_approval_required", in->join_approval_required },
              { "member_can_invite", in->member_can_invite },
              { "invite_requires_approval", in->invite_requires_approval },
              { "member_can_pin_messages", in->member_can_pin_messages },
              { "member_can_create_polls", in->member_can_create_polls },
              { "member_can_contact_admins", in->member_can_contact_admins },
              { "member_can_add_friends", in->member_can_add_friends },
              { "require_admin_to_add_friends", in->require_admin_to_add_friends } };
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    size_t n = 0;
    for (size_t i = 0; i < sizeof f / sizeof f[0]; i++) {
        if (f[i].v < -1 || f[i].v > 1) {
            cj_w_free(&w);
            return 0;
        }
        if (f[i].v < 0) continue;
        cj_w_key(&w, f[i].k);
        cj_w_bool(&w, f[i].v == 1);
        n++;
    }
    cj_w_obj_end(&w);
    if (!n) {
        cj_w_free(&w);
        return 0;
    }
    char *body = cj_w_finish(&w, NULL);
    return body ? gp_submit(c, CC_GP_CMD_SETTINGS, rid, body, 0) : 0;
}

cc_req cc_group_global_mute(cc_core *c, const char *room_id, bool enabled, int duration_minutes) {
    char rid[PF_ID_CAP];
    if (!c || !pf_id(room_id, rid) || duration_minutes < 0 || duration_minutes > 525600) return 0;
    char arg[48];
    snprintf(arg, sizeof arg, "{\"duration_minutes\":%d}", duration_minutes);
    char *a = dup_str(arg);
    return a ? gp_submit(c, CC_GP_CMD_GLOBAL_MUTE, rid, a, enabled ? 1 : 0) : 0;
}

cc_req cc_group_logs_load(cc_core *c, const char *room_id, const char *cursor, int limit) {
    char rid[PF_ID_CAP];
    if (!c || !pf_id(room_id, rid) || limit < 0) return 0;
    if (cursor && (!*cursor || strlen(cursor) > 1024 || !id_chars_ok(cursor))) return 0; /* base64url，原样回传 */
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "limit");
    cj_w_int(&w, limit == 0 ? 20 : limit > 100 ? 100 : limit);
    if (cursor) {
        cj_w_key(&w, "cursor");
        cj_w_str(&w, cursor);
    }
    cj_w_obj_end(&w);
    char *body = cj_w_finish(&w, NULL);
    return body ? gp_submit(c, CC_GP_CMD_LOGS, rid, body, 0) : 0;
}

cc_req cc_group_transfer(cc_core *c, const char *room_id, const char *user_id) {
    return gp_room_id(c, CC_GP_CMD_TRANSFER, room_id, user_id, 0);
}

cc_req cc_group_leave(cc_core *c, const char *room_id) {
    char rid[PF_ID_CAP];
    return c && pf_id(room_id, rid) ? gp_submit(c, CC_GP_CMD_LEAVE, rid, NULL, 0) : 0;
}

cc_req cc_group_dissolve(cc_core *c, const char *room_id) {
    char rid[PF_ID_CAP];
    return c && pf_id(room_id, rid) ? gp_submit(c, CC_GP_CMD_DISSOLVE, rid, NULL, 0) : 0;
}

unsigned cc_group_member_actions(cc_core *c, const char *room_id, const char *user_id) {
    char rid[PF_ID_CAP], uid[PF_ID_CAP], me[PF_ID_CAP], mel[PF_ID_CAP];
    if (!c || !c->pf || !pf_id(room_id, rid) || !pf_id(user_id, uid)) return 0;
    me[0] = 0;
    if (!cs_h_session(c, me, sizeof me) || !pf_id(me, mel)) return 0;
    int mine = cc_pf_my_role(c->pf, rid, NULL, 0), target = cc_pf_member_role(c->pf, rid, uid);
    return cc_gp_member_actions(mine, target, !strcmp(mel, uid));
}

cc_req cc_group_admin_set(cc_core *c, const char *room_id, const char *user_id, bool admin) {
    return gp_room_id(c, CC_GP_CMD_ADMIN, room_id, user_id, admin ? 1 : 0);
}

cc_req cc_group_member_remove(cc_core *c, const char *room_id, const char *user_id) {
    return gp_room_id(c, CC_GP_CMD_REMOVE, room_id, user_id, 0);
}

cc_req cc_group_ban(cc_core *c, const char *room_id, const char *user_id, const char *reason, int duration_days) {
    char rid[PF_ID_CAP], uid[PF_ID_CAP];
    if (!c || !pf_id(room_id, rid) || !pf_id(user_id, uid) || duration_days < 0 || duration_days > 36500) return 0;
    char *rs = NULL;
    if (!gp_text(reason, GP_REASON_MAX, &rs, NULL)) return 0;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "user_id");
    cj_w_str(&w, uid);
    if (rs) {
        cj_w_key(&w, "reason");
        cj_w_str(&w, rs);
    }
    if (duration_days > 0) {
        cj_w_key(&w, "duration_days");
        cj_w_int(&w, duration_days);
    }
    cj_w_obj_end(&w);
    free(rs);
    char *body = cj_w_finish(&w, NULL);
    return body ? gp_submit(c, CC_GP_CMD_BAN, rid, body, 0) : 0;
}

cc_req cc_group_unban(cc_core *c, const char *room_id, const char *user_id) {
    return gp_room_id(c, CC_GP_CMD_UNBAN, room_id, user_id, 0);
}

cc_req cc_group_bans_list(cc_core *c, const char *room_id, const char *cursor, int limit) {
    char rid[PF_ID_CAP];
    if (!c || !pf_id(room_id, rid) || limit < 0) return 0;
    if (cursor && (!*cursor || strlen(cursor) > 1024 || !id_chars_ok(cursor))) return 0; /* 不透明游标，原样回传 */
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "limit");
    cj_w_int(&w, limit == 0 ? 50 : limit > 100 ? 100 : limit);
    if (cursor) {
        cj_w_key(&w, "cursor");
        cj_w_str(&w, cursor);
    }
    cj_w_obj_end(&w);
    char *body = cj_w_finish(&w, NULL);
    return body ? gp_submit(c, CC_GP_CMD_BANS, rid, body, 0) : 0;
}

cc_req cc_group_member_mute(cc_core *c, const char *room_id, const char *user_id, int hours) {
    if (hours != CC_GROUP_UNMUTE && (hours < 0 || hours > 87600)) return 0;
    return gp_room_id(c, CC_GP_CMD_MUTE, room_id, user_id, hours);
}

cc_req cc_group_mutes_load(cc_core *c, const char *room_id) {
    char rid[PF_ID_CAP];
    return c && pf_id(room_id, rid) ? gp_submit(c, CC_GP_CMD_MUTES, rid, NULL, 0) : 0;
}

static cc_req gp_users(cc_core *c, int kind, const char *room_id, const char *const *ids, size_t n, const char *message) {
    char rid[PF_ID_CAP];
    if (!c || !pf_id(room_id, rid)) return 0;
    char *msg = NULL;
    if (!gp_text(message, GP_REASON_MAX, &msg, NULL)) return 0;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "user_ids");
    bool ok = gp_ids(&w, ids, n, GP_PICK_MAX);
    if (msg) {
        cj_w_key(&w, "message");
        cj_w_str(&w, msg);
    }
    free(msg);
    cj_w_obj_end(&w);
    if (!ok) {
        cj_w_free(&w);
        return 0;
    }
    char *body = cj_w_finish(&w, NULL);
    return body ? gp_submit(c, kind, rid, body, 0) : 0;
}

cc_req cc_group_members_add(cc_core *c, const char *room_id, const char *const *user_ids, size_t n) {
    return gp_users(c, CC_GP_CMD_ADD, room_id, user_ids, n, NULL);
}

cc_req cc_group_invite(cc_core *c, const char *room_id, const char *const *user_ids, size_t n, const char *message) {
    return gp_users(c, CC_GP_CMD_INVITE, room_id, user_ids, n, message);
}

cc_req cc_group_invite_approvals_load(cc_core *c, const char *room_id, const char *status) {
    char rid[PF_ID_CAP];
    if (!c || !pf_id(room_id, rid)) return 0;
    const char *st = status ? status : "pending";
    if (strcmp(st, "pending") && strcmp(st, "approved") && strcmp(st, "rejected") && strcmp(st, "all")) return 0;
    char *a = dup_str(st);
    return a ? gp_submit(c, CC_GP_CMD_APPROVALS, rid, a, 0) : 0;
}

static cc_req gp_review(cc_core *c, int kind, const char *room_id, const char *id, bool approve, const char *reason) {
    char rid[PF_ID_CAP], x[PF_ID_CAP];
    if (!c || !pf_id(room_id, rid) || !pf_id(id, x)) return 0;
    char *r = NULL;
    if (!gp_text(reason, GP_REASON_MAX, &r, NULL)) return 0;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "id");
    cj_w_str(&w, x);
    if (r) {
        cj_w_key(&w, "reason");
        cj_w_str(&w, r);
    }
    cj_w_obj_end(&w);
    free(r);
    char *body = cj_w_finish(&w, NULL);
    return body ? gp_submit(c, kind, rid, body, approve ? 1 : 0) : 0;
}

cc_req cc_group_invite_approval_review(cc_core *c, const char *room_id, const char *approval_id, bool approve,
                                       const char *reason) {
    return gp_review(c, CC_GP_CMD_APPROVAL_REVIEW, room_id, approval_id, approve, reason);
}

cc_req cc_group_invitations_load(cc_core *c) { return c ? gp_submit(c, CC_GP_CMD_INVITATIONS, NULL, NULL, 0) : 0; }

int cc_group_invitations_get(cc_core *c, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    return c ? cc_gp_invitations_get(c->gp, buf, cap) : CC_ERR_INVALID;
}

int cc_group_invitations_pending(cc_core *c) { return c && c->gp ? cc_gp_invitations_count(c->gp) : -1; }

cc_req cc_group_invitation_respond(cc_core *c, const char *invitation_id, const char *room_id, bool accept) {
    char iid[PF_ID_CAP], rid[PF_ID_CAP];
    if (!c || !pf_id(invitation_id, iid) || (room_id && !pf_id(room_id, rid))) return 0;
    char *r = room_id ? dup_str(rid) : NULL;
    if (room_id && !r) return 0;
    return gp_submit(c, CC_GP_CMD_INVITATION_RESPOND, iid, r, accept ? 1 : 0);
}

cc_req cc_group_join_requests_load(cc_core *c, const char *room_id) {
    char rid[PF_ID_CAP];
    return c && pf_id(room_id, rid) ? gp_submit(c, CC_GP_CMD_JOIN_REQUESTS, rid, NULL, 0) : 0;
}

cc_req cc_group_join_request_review(cc_core *c, const char *room_id, const char *request_id, bool approve,
                                    const char *reason) {
    return gp_review(c, CC_GP_CMD_JOIN_REVIEW, room_id, request_id, approve, reason);
}

cc_req cc_group_join_apply(cc_core *c, const char *room_id, const char *message) {
    char rid[PF_ID_CAP];
    if (!c || !pf_id(room_id, rid)) return 0;
    char *m = NULL;
    if (!gp_text(message, GP_REASON_MAX, &m, NULL)) return 0;
    if (message && !m) {
        size_t len = 0;
        cc_utf8_trim_space(message, strlen(message), &len);
        if (len) return 0;
    }
    return gp_submit(c, CC_GP_CMD_JOIN_APPLY, rid, m, 0);
}

cc_req cc_group_join(cc_core *c, const char *room_id) {
    char rid[PF_ID_CAP];
    return c && pf_id(room_id, rid) ? gp_submit(c, CC_GP_CMD_JOIN, rid, NULL, 0) : 0;
}

cc_req cc_group_invite_links_load(cc_core *c, const char *room_id) {
    char rid[PF_ID_CAP];
    return c && pf_id(room_id, rid) ? gp_submit(c, CC_GP_CMD_LINKS, rid, NULL, 0) : 0;
}

cc_req cc_group_invite_link_create(cc_core *c, const char *room_id, int64_t expires_in_seconds, int max_uses,
                                   bool require_review) {
    char rid[PF_ID_CAP];
    if (!c || !pf_id(room_id, rid)) return 0;
    if (expires_in_seconds != 0 && (expires_in_seconds < 60 || expires_in_seconds > 31536000)) return 0;
    if (max_uses != 0 && (max_uses < 1 || max_uses > 100000)) return 0;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "expires_in_seconds");
    if (expires_in_seconds) cj_w_int(&w, expires_in_seconds);
    else cj_w_null(&w);
    cj_w_key(&w, "max_uses");
    if (max_uses) cj_w_int(&w, max_uses);
    else cj_w_null(&w);
    cj_w_key(&w, "require_review");
    cj_w_bool(&w, require_review);
    cj_w_obj_end(&w);
    char *body = cj_w_finish(&w, NULL);
    return body ? gp_submit(c, CC_GP_CMD_LINK_SAVE, rid, body, 0) : 0;
}

cc_req cc_group_invite_link_reset(cc_core *c, const char *room_id, const char *link_id) {
    char rid[PF_ID_CAP], lid[PF_ID_CAP];
    if (!c || !pf_id(room_id, rid) || !pf_id(link_id, lid)) return 0;
    char arg[PF_ID_CAP + 32];
    snprintf(arg, sizeof arg, "{\"reset_link_id\":\"%s\"}", lid);
    char *a = dup_str(arg);
    return a ? gp_submit(c, CC_GP_CMD_LINK_SAVE, rid, a, 0) : 0;
}

cc_req cc_group_invite_link_delete(cc_core *c, const char *room_id, const char *link_id) {
    return gp_room_id(c, CC_GP_CMD_LINK_DELETE, room_id, link_id, 0);
}

int cc_group_invite_code_parse(const char *text, char *out, size_t cap) {
    if (out && cap) out[0] = 0;
    char code[GP_CODE_LEN + 1];
    if (!out || cap < sizeof code || !cc_gp_invite_code(text, code)) return 0;
    memcpy(out, code, sizeof code);
    return GP_CODE_LEN;
}

/* 邀请码区分大小写，原样传 */
static cc_req gp_code(cc_core *c, int kind, const char *text) {
    char code[GP_CODE_LEN + 1];
    if (!c || !cc_gp_invite_code(text, code)) return 0;
    return gp_submit(c, kind, code, NULL, 0);
}

cc_req cc_group_invite_link_preview(cc_core *c, const char *text) { return gp_code(c, CC_GP_CMD_LINK_PREVIEW, text); }

cc_req cc_group_invite_link_join(cc_core *c, const char *text) { return gp_code(c, CC_GP_CMD_LINK_JOIN, text); }

/* ---------------------------------------------------------------- 贴纸包（T034） */

static void core_stk_create(cc_core *c) {
    cc_stk_host h;
    memset(&h, 0, sizeof h);
    h.ctx = c;
    h.call = tl_op_call;
    h.session = cs_h_session;
    h.emit = cs_h_emit;
    h.emit_fail = cs_h_emit_fail;
    h.fail_local = tl_op_fail_local;
    h.enqueue = pf_h_enqueue;
    h.db = cs_h_db;
    c->stk = cc_stk_new(&h);
    if (!c->stk) cc_log(CC_LOG_ERROR, "stickers", "create: out of memory, stickers disabled");
}

static void core_stk_run(cc_core *c, cmd *m) {
    if (!c->stk) {
        if (m->req) push_event(c, CC_EV_FAILED, m->req, CC_ERR_NOMEM, dup_str("内存不足"), NULL);
        return;
    }
    cc_stk_run(c->stk, m->kind, m->req, m->a, m->sess, m->cancel);
}

static cc_req stk_submit(cc_core *c, int kind, const char *a) { return c && c->stk ? fr_submit(c, kind, a, NULL, 0) : 0; }

cc_req cc_sticker_packs_load(cc_core *c) { return stk_submit(c, CC_STK_CMD_MY, NULL); }

int cc_sticker_packs_get(cc_core *c, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    return c ? cc_stk_packs_get(c->stk, buf, cap) : CC_ERR_INVALID;
}

cc_req cc_sticker_packs_available(cc_core *c) { return stk_submit(c, CC_STK_CMD_AVAILABLE, NULL); }

cc_req cc_sticker_packs_search(cc_core *c, const char *keyword) {
    if (!c || !keyword) return 0;
    size_t len = 0, off = cc_utf8_trim_space(keyword, strlen(keyword), &len);
    if (!len || len > 256) return 0;
    char *k = malloc(len + 1);
    if (!k) return 0;
    memcpy(k, keyword + off, len);
    k[len] = 0;
    cc_req r = stk_submit(c, CC_STK_CMD_SEARCH, k);
    free(k);
    return r;
}

static bool stk_id_ok(const char *s) {
    if (!s || !*s || strlen(s) > STK_ID_MAX) return false;
    for (; *s; s++)
        if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || *s == '-' || *s == '_'))
            return false;
    return true;
}

cc_req cc_sticker_pack_add(cc_core *c, const char *pack_id) {
    return stk_id_ok(pack_id) ? stk_submit(c, CC_STK_CMD_ADD, pack_id) : 0;
}

cc_req cc_sticker_pack_remove(cc_core *c, const char *pack_id) {
    return stk_id_ok(pack_id) ? stk_submit(c, CC_STK_CMD_REMOVE, pack_id) : 0;
}

cc_req cc_send_sticker(cc_core *c, const char *room_id, const char *pack_id, const char *item_id,
                       const char *quoted_message_id, char *local_id, size_t cap) {
    if (local_id && cap) local_id[0] = 0;
    uint64_t sess = 0;
    char lid[CC_SEND_LOCAL_ID_LEN], key[STK_KEY_MAX + 1];
    if (!c || !c->at || !c->stk || (local_id && cap < CC_SEND_LOCAL_ID_LEN) || !snd_ready(c, room_id, &sess) ||
        snd_mode_check(c, true) != CC_SEND_OK || cc_stk_item_key(c->stk, pack_id, item_id, key, sizeof key) != 0 ||
        !cc_send_new_local_id(lid, sizeof lid))
        return 0;
    cc_at_sticker_in in;
    memset(&in, 0, sizeof in);
    in.pack_id = pack_id;
    in.item_id = item_id;
    in.object_key = key;
    in.quoted_message_id = quoted_message_id;
    cc_req r = cc_at_send_sticker(c->at, room_id, &in, lid, sess);
    if (r && local_id) snprintf(local_id, cap, "%s", lid);
    return r;
}

/* ---------------------------------------------------------------- 服务端用户设置（T050） */

static void us_h_resync(void *ctx, uint64_t sess) {
    cc_core *c = (cc_core *)ctx;
    if (c->cs) cc_cs_joined(c->cs, sess); /* 走会话列表自己的排队（会话已变时它自己丢弃） */
}

static void core_us_create(cc_core *c) {
    cc_us_host h;
    memset(&h, 0, sizeof h);
    h.ctx = c;
    h.call = tl_op_call;
    h.session = cs_h_session;
    h.emit = cs_h_emit;
    h.emit_fail = cs_h_emit_fail;
    h.fail_local = tl_op_fail_local;
    h.enqueue = pf_h_enqueue;
    h.db = cs_h_db;
    h.resync = us_h_resync;
    c->us = cc_us_new(&h);
    if (!c->us) cc_log(CC_LOG_ERROR, "usersettings", "create: out of memory, user settings disabled");
}

static void core_us_run(cc_core *c, cmd *m) {
    if (!c->us) {
        if (m->req) push_event(c, CC_EV_FAILED, m->req, CC_ERR_NOMEM, dup_str("内存不足"), NULL);
        return;
    }
    cc_us_run(c->us, m->kind, m->req, m->a, m->code, m->sess, m->cancel);
}

static void core_us_cancelled(cc_core *c, cmd *m) {
    if (c->us && m->kind == CC_US_CMD_PATCH) cc_us_patch_abort(c->us, m->code);
}

/* WS 会话线程：user_settings_update 排进后台线程（带当前会话代次） */
static void core_us_ws_event(cc_core *c, int kind, const char *text, size_t len) {
    if (!c->us || !c->auth || kind != CC_WSE_USER_SETTINGS_UPDATE) return;
    uint64_t sess = cs_h_session(c, NULL, 0);
    if (!sess) return;
    char *a = malloc(len + 1);
    if (!a) {
        cc_log(CC_LOG_ERROR, "usersettings", "ws event: out of memory");
        return;
    }
    memcpy(a, text, len);
    a[len] = 0;
    if (!pf_h_enqueue(c, CC_US_CMD_WS, a, 0, sess)) cc_log(CC_LOG_ERROR, "usersettings", "ws event: out of memory");
    free(a);
}

static cc_req us_submit(cc_core *c, int kind, const char *a, int code) {
    return c && c->us ? sess_submit(c, cs_h_session(c, NULL, 0), kind, a, NULL, code) : 0;
}

cc_req cc_user_settings_load(cc_core *c) { return us_submit(c, CC_US_CMD_LOAD, NULL, 0); }

int cc_user_settings_get(cc_core *c, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    return c ? cc_us_get(c->us, buf, cap) : CC_ERR_INVALID;
}

cc_req cc_user_settings_patch(cc_core *c, const char *patch_json) {
    uint64_t sess = c ? cs_h_session(c, NULL, 0) : 0;
    if (!sess || !c->us) return 0;
    char *norm = cc_us_patch_norm(patch_json, NULL);
    int seq = norm ? cc_us_patch_begin(c->us, norm, sess) : 0;
    cc_req r = seq ? sess_submit(c, sess, CC_US_CMD_PATCH, norm, NULL, seq) : 0; /* 与乐观更新同一个会话代次 */
    if (seq && !r) cc_us_patch_abort(c->us, seq);
    free(norm);
    return r;
}

cc_req cc_user_notifications_reset(cc_core *c) { return us_submit(c, CC_US_CMD_NOTIFY_RESET, NULL, 0); }

cc_req cc_privacy_exceptions_load(cc_core *c, int rule) {
    return rule >= 0 && rule <= 3 ? us_submit(c, CC_US_CMD_PX_LOAD, NULL, rule) : 0;
}

cc_req cc_privacy_exceptions_set(cc_core *c, int rule, const char *always_allow_json, const char *never_allow_json) {
    char uid[CC_DB_ID_MAX + 1] = "";
    if (!c || rule < 1 || rule > 3) return 0;
    uint64_t sess = c->us ? cs_h_session(c, uid, sizeof uid) : 0;
    char *body = sess ? cc_us_px_body(always_allow_json, never_allow_json, uid, NULL) : NULL;
    cc_req r = body ? sess_submit(c, sess, CC_US_CMD_PX_SET, body, NULL, rule) : 0;
    free(body);
    return r;
}

int cc_user_settings_patch_check(const char *patch_json) {
    int why = 0;
    char *n = cc_us_patch_norm(patch_json, &why);
    bool ok = n != NULL;
    free(n);
    return ok ? CC_US_CHECK_OK : why ? why : CC_US_CHECK_INVALID;
}

int cc_privacy_exceptions_check(cc_core *c, const char *always_allow_json, const char *never_allow_json) {
    char uid[CC_DB_ID_MAX + 1] = "";
    if (c) cs_h_session(c, uid, sizeof uid);
    int why = 0;
    char *b = cc_us_px_body(always_allow_json, never_allow_json, uid[0] ? uid : NULL, &why);
    bool ok = b != NULL;
    free(b);
    return ok ? CC_US_CHECK_OK : why ? why : CC_US_CHECK_INVALID;
}

cc_req cc_privacy_policy_load(cc_core *c, const char *lang) {
    char l[3] = "";
    if (lang && *lang) { /* 只取语言主码（es-ES → es）；其余交给服务端回退 */
        if (!((lang[0] | 0x20) >= 'a' && (lang[0] | 0x20) <= 'z' && (lang[1] | 0x20) >= 'a' && (lang[1] | 0x20) <= 'z') ||
            (lang[2] && lang[2] != '-' && lang[2] != '_'))
            return 0;
        l[0] = (char)(lang[0] | 0x20);
        l[1] = (char)(lang[1] | 0x20);
    }
    return us_submit(c, CC_US_CMD_DOC, l[0] ? l : NULL, 0);
}

/* ---------------------------------------------------------------- 会话工具（022 T035） */
/* 合同与规则见 chat_tools.h 与 chatly_core.h “会话工具”。 */

static int ct_h_runtime(void *ctx) {
    cc_core *c = (cc_core *)ctx;
    int e2ee = c->cs ? cc_cs_e2ee(c->cs) : -1, relay = c->cs ? cc_cs_relay_only(c->cs) : -1;
    if (e2ee == 1) return 2;
    if (relay == 1) return 1;
    return e2ee == 0 && relay == 0 ? 0 : -1;
}

static struct cc_db *ct_h_db_pin(void *ctx) {
    cc_core *c = (cc_core *)ctx;
    cc_mutex_lock(&c->db_mu);
    cc_db *db = c->db;
    if (db) c->db_users++;
    cc_mutex_unlock(&c->db_mu);
    return db;
}

static void ct_h_db_unpin(void *ctx, struct cc_db *db) {
    if (!db) return;
    cc_core *c = (cc_core *)ctx;
    cc_mutex_lock(&c->db_mu);
    if (--c->db_users == 0) cc_cond_broadcast(&c->db_cv);
    cc_mutex_unlock(&c->db_mu);
}

static void core_ct_create(cc_core *c) {
    cc_ct_host h;
    memset(&h, 0, sizeof h);
    h.ctx = c;
    h.call = tl_op_call;
    h.session = cs_h_session;
    h.emit = cs_h_emit;
    h.emit_fail = cs_h_emit_fail;
    h.fail_local = tl_op_fail_local;
    h.db = cs_h_db;
    h.db_pin = ct_h_db_pin;
    h.db_unpin = ct_h_db_unpin;
    h.runtime = ct_h_runtime;
    h.resync = us_h_resync;
    c->ct = cc_ct_new(&h);
    if (!c->ct) cc_log(CC_LOG_ERROR, "chattools", "create: out of memory, chat tools disabled");
}

static void core_ct_run(cc_core *c, cmd *m) {
    if (!c->ct) {
        if (m->req) push_event(c, CC_EV_FAILED, m->req, CC_ERR_NOMEM, dup_str("内存不足"), NULL);
        return;
    }
    cc_ct_run(c->ct, m->kind, m->req, m->a, m->c, m->code, m->sess, m->cancel);
}

/* WS 会话线程：poll_update 排进后台线程（拉最新结果、更新缓存、推 CC_EV_POLL_UPDATE） */
static void core_ct_ws_event(cc_core *c, int kind, const char *text, size_t len) {
    if (!c->ct || kind != CC_WSE_POLL_UPDATE) return;
    uint64_t sess = cs_h_session(c, NULL, 0);
    char *a = sess ? malloc(len + 1) : NULL;
    if (!a) return;
    memcpy(a, text, len);
    a[len] = 0;
    if (!md_h_enqueue(c, CC_CT_CMD_POLL_PUSH, a, 0, sess)) cc_log(CC_LOG_ERROR, "chattools", "poll_update: out of memory");
    free(a);
}

int cc_poll_cached(cc_core *c, const char *poll_id, char *buf, size_t cap) {
    return c ? cc_ct_poll_cached(c->ct, poll_id, buf, cap) : CC_ERR_INVALID;
}

/* arg 的所有权转给命令 */
static cc_req ct_submit(cc_core *c, int kind, const char *a, char *arg) {
    if (!c || !c->ct) {
        free(arg);
        return 0;
    }
    return sess_submit(c, cs_h_session(c, NULL, 0), kind, a, arg, 0);
}

static bool ct_id(const char *s) { return s && *s && strlen(s) < PF_ID_CAP && id_chars_ok(s); }

cc_req cc_poll_create(cc_core *c, const char *room_id, const char *question, const char *const *options, size_t n,
                      bool multiple) {
    char *b = cc_ct_poll_body(room_id, question, options, n, multiple);
    cc_req r = b ? ct_submit(c, CC_CT_CMD_POLL_CREATE, b, NULL) : 0;
    free(b);
    return r;
}

cc_req cc_poll_load(cc_core *c, const char *poll_id) {
    return ct_id(poll_id) ? ct_submit(c, CC_CT_CMD_POLL_GET, poll_id, NULL) : 0;
}

cc_req cc_poll_vote(cc_core *c, const char *poll_id, const char *const *option_ids, size_t n) {
    if (!ct_id(poll_id)) return 0;
    char *b = cc_ct_vote_body(option_ids, n);
    return b ? ct_submit(c, CC_CT_CMD_POLL_VOTE, poll_id, b) : 0;
}

cc_req cc_poll_unvote(cc_core *c, const char *poll_id) {
    return ct_id(poll_id) ? ct_submit(c, CC_CT_CMD_POLL_UNVOTE, poll_id, NULL) : 0;
}

cc_req cc_poll_close(cc_core *c, const char *poll_id) {
    return ct_id(poll_id) ? ct_submit(c, CC_CT_CMD_POLL_CLOSE, poll_id, NULL) : 0;
}

cc_req cc_msg_search(cc_core *c, const char *room_id, const char *query, const char *message_type, int offset, int limit) {
    static const char *const types[] = { "text", "image", "file", "system", "video", "audio", "mixed" };
    if (!query || (room_id && !ct_id(room_id)) || offset < 0 || limit < 0 || limit > CT_SEARCH_LIMIT_MAX) return 0;
    size_t len = 0, off = cc_utf8_trim_space(query, strlen(query), &len);
    if (!len || len > CT_SEARCH_Q_MAX || !cc_utf8_valid((const uint8_t *)query + off, len)) return 0;
    bool tok = !message_type;
    for (size_t i = 0; !tok && i < sizeof types / sizeof types[0]; i++) tok = !strcmp(message_type, types[i]);
    if (!tok) return 0;
    char *q = malloc(len + 1);
    if (!q) return 0;
    memcpy(q, query + off, len);
    q[len] = 0;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "query");
    cj_w_str(&w, q);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room_id);
    cj_w_key(&w, "message_type");
    cj_w_str(&w, message_type);
    cj_w_key(&w, "limit");
    cj_w_int(&w, limit ? limit : 50);
    cj_w_key(&w, "offset");
    cj_w_int(&w, offset);
    cj_w_obj_end(&w);
    free(q);
    char *a = cj_w_finish(&w, NULL);
    cc_req r = a ? ct_submit(c, CC_CT_CMD_SEARCH, a, NULL) : 0;
    free(a);
    return r;
}

cc_req cc_translate_status(cc_core *c) { return ct_submit(c, CC_CT_CMD_TR_STATUS, NULL, NULL); }

cc_req cc_translate_text(cc_core *c, const char *text, const char *source, const char *target, const char *room_id,
                         const char *message_id, bool refresh) {
    return cc_translate_text_ctx(c, text, source, target, room_id, message_id, refresh, NULL);
}

cc_req cc_translate_text_ctx(cc_core *c, const char *text, const char *source, const char *target, const char *room_id,
                             const char *message_id, bool refresh, const char *context_json) {
    const char *src = cc_ct_lang(source ? source : "auto", true), *dst = cc_ct_lang(target, false);
    if (!text || !src || !dst || (!room_id) != (!message_id) || (room_id && (!ct_id(room_id) || !ct_id(message_id))))
        return 0;
    size_t len = 0;
    cc_utf8_trim_space(text, strlen(text), &len);
    if (!len || !cc_utf8_valid((const uint8_t *)text, strlen(text)) || cc_ct_chars(text, strlen(text)) > CT_TR_TEXT_MAX)
        return 0;
    cj_doc *cdoc = NULL;
    const cj_val *carr = NULL;
    if (context_json && *context_json) {
        cdoc = cj_read(context_json, strlen(context_json), NULL);
        carr = cj_doc_get_root(cdoc);
        if (!cj_is_arr(carr) || cj_arr_size(carr) > 6) {
            cj_doc_free(cdoc);
            return 0;
        }
        size_t idx, max;
        const cj_val *it;
        cj_arr_foreach(carr, idx, max, it) {
            if (!cj_is_obj(it) || !cj_is_str(cj_obj_get(it, "text"))) {
                cj_doc_free(cdoc);
                return 0;
            }
            const cj_val *rv = cj_obj_get(it, "role");
            if (rv && (!cj_is_str(rv) ||
                       (strcmp(cj_get_str(rv), "peer") != 0 && strcmp(cj_get_str(rv), "self") != 0 &&
                        strcmp(cj_get_str(rv), "reply") != 0))) {
                cj_doc_free(cdoc);
                return 0;
            }
        }
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "text");
    cj_w_str(&w, text);
    cj_w_key(&w, "source");
    cj_w_str(&w, src);
    cj_w_key(&w, "target");
    cj_w_str(&w, dst);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room_id);
    cj_w_key(&w, "message_id");
    cj_w_str(&w, message_id);
    cj_w_key(&w, "refresh");
    cj_w_bool(&w, refresh);
    if (carr && cj_arr_size(carr) > 0) {
        bool opened = false;
        size_t idx, max;
        const cj_val *it;
        cj_arr_foreach(carr, idx, max, it) {
            const char *itxt = cj_get_str(cj_obj_get(it, "text"));
            size_t tlen = 0;
            size_t toff = itxt ? cc_utf8_trim_space(itxt, strlen(itxt), &tlen) : 0;
            if (!tlen) continue;
            if (!opened) {
                cj_w_key(&w, "context");
                cj_w_arr_begin(&w);
                opened = true;
            }
            const cj_val *rv = cj_obj_get(it, "role");
            cj_w_obj_begin(&w);
            cj_w_key(&w, "role");
            cj_w_str(&w, rv ? cj_get_str(rv) : "peer");
            cj_w_key(&w, "text");
            cj_w_strn(&w, itxt + toff, tlen);
            cj_w_obj_end(&w);
        }
        if (opened) cj_w_arr_end(&w);
    }
    cj_w_obj_end(&w);
    cj_doc_free(cdoc);
    char *a = cj_w_finish(&w, NULL);
    cc_req r = a ? ct_submit(c, CC_CT_CMD_TRANSLATE, a, NULL) : 0;
    free(a);
    return r;
}

cc_req cc_room_translation_set(cc_core *c, const char *room_id, int mode, const char *peer_lang) {
    const char *pl = peer_lang && *peer_lang ? cc_ct_lang(peer_lang, false) : NULL;
    if (!ct_id(room_id) || mode < 0 || mode > 2 || (peer_lang && *peer_lang && !pl)) return 0;
    char b[64];
    if (pl) snprintf(b, sizeof b, "{\"mode\":%d,\"peer_lang\":\"%s\"}", mode, pl);
    else snprintf(b, sizeof b, "{\"mode\":%d,\"peer_lang\":null}", mode);
    return ct_submit(c, CC_CT_CMD_TR_PREF, room_id, dup_str(b));
}

cc_req cc_link_preview_resolve(cc_core *c, const char *url) {
    char *u = cc_ct_url_norm(url);
    cc_req r = u ? ct_submit(c, CC_CT_CMD_LINK, u, NULL) : 0;
    free(u);
    return r;
}

cc_req cc_chat_clear(cc_core *c, const char *room_id) {
    return ct_id(room_id) ? ct_submit(c, CC_CT_CMD_CLEAR, room_id, NULL) : 0;
}

/* ---------------------------------------------------------------- 账号页（022 T050 剩余核心部分） */
/* 合同与规则见 account.h 与 chatly_core.h “账号页”。 */

static void ac_h_set_user(void *ctx, uint64_t sess, const cj_val *user) {
    cc_core *c = (cc_core *)ctx;
    if (sess && cs_h_session(c, NULL, 0) == sess) cc_auth_set_user(c->auth, user);
}

static bool ac_h_device_id(void *ctx, char *out, size_t cap) {
    cc_session_info si;
    cc_session_get((cc_core *)ctx, &si);
    if (!si.logged_in || !si.device_id[0] || strlen(si.device_id) >= cap) return false;
    memcpy(out, si.device_id, strlen(si.device_id) + 1);
    return true;
}

/* 后台线程：删除账号成功后按账号已删除结束本机会话，并同手动退出清掉账号缓存 */
static void ac_h_deleted(void *ctx, uint64_t sess) {
    cc_core *c = (cc_core *)ctx;
    uint64_t ended = cc_auth_end_local(c->auth, sess, CC_SESSION_ACCOUNT_DELETED);
    if (!ended) return; /* 已换会话，或正在手动退出（退出自己清理） */
    cc_wss_stop_before(c->ws, CC_WS_STOP_SESSION, ended);
    session_end_apply_ex(c, CC_SESSION_ACCOUNT_DELETED, "account deleted", NULL, ended, true);
}

static bool ac_h_tmp_dir(void *ctx, char *out, size_t cap) { return at_tmp_path((cc_core *)ctx, out, cap); }

static void core_ac_create(cc_core *c, const cc_config *cfg) {
    cc_ac_host h;
    memset(&h, 0, sizeof h);
    h.ctx = c;
    h.call = tl_op_call;
    h.session = cs_h_session;
    h.emit = cs_h_emit;
    h.emit_fail = cs_h_emit_fail;
    h.fail_local = tl_op_fail_local;
    h.net = fr_h_net;
    h.tmp_dir = ac_h_tmp_dir;
    h.set_user = ac_h_set_user;
    h.device_id = ac_h_device_id;
    h.deleted = ac_h_deleted;
    h.app_version = cfg->app_version;
    h.platform = cfg->platform;
    c->ac = cc_ac_new(&h);
    if (!c->ac) cc_log(CC_LOG_ERROR, "account", "create: out of memory, account pages disabled");
}

static void core_ac_run(cc_core *c, cmd *m) {
    if (!c->ac) {
        if (m->req) push_event(c, CC_EV_FAILED, m->req, CC_ERR_NOMEM, dup_str("内存不足"), NULL);
        return;
    }
    cc_ac_run(c->ac, m->kind, m->req, m->a, m->b, m->code, m->sess, m->cancel);
}

/* secret 的所有权转给命令（m->b，释放时清零） */
static cc_req ac_submit(cc_core *c, int kind, const char *a, char *secret, int code) {
    if (!c || !c->ac) {
        wipe_free(secret);
        return 0;
    }
    uint64_t sess = cs_h_session(c, NULL, 0);
    cmd *m = sess ? calloc(1, sizeof *m) : NULL;
    if (!m) {
        wipe_free(secret);
        return 0;
    }
    m->kind = kind;
    m->a = dup_str(a);
    m->b = secret;
    m->code = code;
    m->sess = sess;
    m->cancel = cc_net_cancel_new();
    if ((a && !m->a) || !m->cancel) {
        free_cmd(m);
        return 0;
    }
    cc_mutex_lock(&c->mu);
    cc_req req = m->req = ++c->next_req;
    if (c->tail) c->tail->next = m;
    else c->head = m;
    c->tail = m;
    cc_cond_signal(&c->cv);
    cc_mutex_unlock(&c->mu);
    return req;
}

cc_req cc_me_profile_update(cc_core *c, const char *nickname, const char *signature) {
    char *b = cc_ac_profile_body(nickname, signature);
    cc_req r = b ? ac_submit(c, CC_AC_CMD_PROFILE, b, NULL, 0) : 0;
    free(b);
    return r;
}

cc_req cc_me_avatar_set(cc_core *c, const char *path) {
    const char *mime = path ? cc_at_mime_of(path) : NULL;
    if (!mime || strncmp(mime, "image/", 6) != 0) return 0;
    return ac_submit(c, CC_AC_CMD_AVATAR, path, NULL, 0);
}

cc_req cc_me_password_change(cc_core *c, const char *old_password, const char *new_password) {
    char *b = cc_ac_password_body(old_password, new_password);
    return b ? ac_submit(c, CC_AC_CMD_PASSWORD, NULL, b, 0) : 0;
}

cc_req cc_devices_load(cc_core *c) { return ac_submit(c, CC_AC_CMD_DEVICES, NULL, NULL, 0); }

cc_req cc_device_revoke(cc_core *c, const char *device_id) {
    char me[128];
    if (!ct_id(device_id) || (ac_h_device_id(c, me, sizeof me) && !strcmp(me, device_id))) return 0;
    return ac_submit(c, CC_AC_CMD_REVOKE, device_id, NULL, 0);
}

cc_req cc_devices_revoke_others(cc_core *c) { return ac_submit(c, CC_AC_CMD_REVOKE_OTHERS, NULL, NULL, 0); }

cc_req cc_login_history_load(cc_core *c, int offset, int limit) {
    if (offset < 0 || limit < 0 || limit > AC_LOGINS_LIMIT_MAX) return 0;
    char ls[16];
    snprintf(ls, sizeof ls, "%d", limit ? limit : 20);
    return ac_submit(c, CC_AC_CMD_LOGINS, ls, NULL, offset);
}

cc_req cc_account_delete(cc_core *c) { return ac_submit(c, CC_AC_CMD_DELETE, NULL, NULL, 0); }

cc_req cc_feedback_submit(cc_core *c, const cc_feedback *in) {
    if (!c || !in) return 0;
    char *j = cc_ac_feedback_in(in->content, in->contact, in->category, in->screenshots, in->n_screenshots,
                                in->log_path, in->client_info_json, cc_ac_app_version(c->ac), cc_ac_platform(c->ac));
    cc_req r = j ? ac_submit(c, CC_AC_CMD_FEEDBACK, j, NULL, 0) : 0;
    free(j);
    return r;
}

static void ac_submit_bg(cc_core *c, int kind, int code) {
    if (!c || !c->ac) return;
    uint64_t sess = cs_h_session(c, NULL, 0);
    cmd *m = sess ? calloc(1, sizeof *m) : NULL;
    if (!m) return;
    m->kind = kind;
    m->code = code;
    m->sess = sess;
    m->cancel = cc_net_cancel_new();
    if (!m->cancel) {
        free_cmd(m);
        return;
    }
    cc_mutex_lock(&c->mu);
    m->req = 0;
    if (kind == CC_AC_CMD_DIAG_CHECK && c->diag_started) {
        if (c->diag_tail) c->diag_tail->next = m;
        else c->diag_head = m;
        c->diag_tail = m;
        cc_cond_signal(&c->diag_cv);
    } else {
        if (c->tail) c->tail->next = m;
        else c->head = m;
        c->tail = m;
        cc_cond_signal(&c->cv);
    }
    cc_mutex_unlock(&c->mu);
}

void cc_diag_log_check_pending(cc_core *c, bool force) {
    ac_submit_bg(c, CC_AC_CMD_DIAG_CHECK, force ? 1 : 0);
}

cc_req cc_diag_log_respond(cc_core *c, const char *request_id, bool accept, int days) {
    if (!c || !request_id || !*request_id) return 0;
    if (accept) return ac_submit(c, CC_AC_CMD_DIAG_UPLOAD, request_id, NULL, days);
    return ac_submit(c, CC_AC_CMD_DIAG_DECLINE, request_id, NULL, 0);
}

/* ---------------------------------------------------------------- 缓存统计与清理（T050，逻辑在 cachemgmt.c） */

/* 当前账号目录（malloc）：账号数据没打开返回 NULL */
static char *core_acct_dir(cc_core *c) {
    char *dir = NULL;
    cc_mutex_lock(&c->db_mu);
    if (c->db && c->db_account) dir = core_media_dir(c, c->db_account);
    cc_mutex_unlock(&c->db_mu);
    if (dir) {
        char *sl = strrchr(dir, PATH_SEP[0]); /* 去掉末尾的 /media */
        if (sl) *sl = 0;
    }
    return dir;
}

static void core_ad_run(cc_core *c, cmd *m);
static void core_ad_room_run(cc_core *c, cmd *m);

static void core_cm_run(cc_core *c, cmd *m) {
    if (m->kind == CC_CM_CMD_AUTODL) {
        core_ad_run(c, m);
        return;
    }
    if (m->kind == CC_CM_CMD_AUTODL_ROOM) {
        core_ad_room_run(c, m);
        return;
    }
    char *acct = core_acct_dir(c);
    cc_cm_stats st;
    int64_t freed = -1;
    if (m->kind == CC_CM_CMD_CLEAR) {
        unsigned mask = (unsigned)m->code & CC_CM_ALL;
        if ((mask & (CC_CM_DOWNLOADS | CC_CM_MEDIA)) && c->at) cc_at_cancel_all_background(c->at); /* 先停后台下载，再删目录 */
        freed = (int64_t)cc_cm_clear(c->img, acct, mask, &st);
        if ((mask & CC_CM_ASR) && c->asr) freed += (int64_t)cc_asr_eng_cache_clear(c->asr);
        st.asr = c->asr ? cc_asr_eng_cache_bytes(c->asr) : 0;
    } else {
        cc_cm_scan(c->img, acct, &st);
        st.asr = c->asr ? cc_asr_eng_cache_bytes(c->asr) : 0;
    }
    free(acct);
    char *json = cc_cm_json(&st, freed);
    if (json) push_event(c, CC_EV_DONE, m->req, 0, NULL, json);
    else push_event(c, CC_EV_FAILED, m->req, CC_ERR_NOMEM, dup_str("内存不足"), NULL);
}

cc_req cc_cache_stats(cc_core *c) { return c ? sess_submit(c, cs_h_session(c, NULL, 0), CC_CM_CMD_STATS, NULL, NULL, 0) : 0; }

cc_req cc_cache_clear(cc_core *c, unsigned categories) {
    if (!c || !(categories & CC_CM_ALL)) return 0;
    return sess_submit(c, cs_h_session(c, NULL, 0), CC_CM_CMD_CLEAR, NULL, NULL, (int)(categories & CC_CM_ALL));
}

/* ---------------------------------------------------------------- 新消息附件自动下载（T050） */

static int ad_media_of(const char *type) {
    switch (cc_message_type_from(type)) {
    case CC_MSG_IMAGE: return CC_AD_IMAGE;
    case CC_MSG_AUDIO: return CC_AD_VOICE;
    case CC_MSG_VIDEO: return CC_AD_VIDEO;
    case CC_MSG_FILE: return CC_AD_FILE;
    default: return -1;
    }
}

static const char *ad_str(const cj_val *o, const char *k) {
    const cj_val *v = cj_obj_get(o, k);
    return cj_is_str(v) ? cj_get_str(v) : NULL;
}

/* 排一个附件的后台下载：已在缓存里、已在下载中的跳过。返回 true 表示排上了（调用方已判断偏好与大小上限） */
static bool ad_queue_one(cc_core *c, const char *acct, const char *room, int media, const char *key, const char *name, uint64_t size,
                         uint64_t sess) {
    char found[1200], dir[CC_AT_DEST_MAX + 1], safe[256], dest[CC_AT_DEST_MAX + 1];
    if (cc_cm_find(acct, room, key, name, found, sizeof found)) return false; /* 已经下过 */
    if (cc_at_download_active(c->at, room, key)) return false;                /* 已在下载或排队 */
    bool is_media = media == CC_AD_VOICE || media == CC_AD_VIDEO;
    if (!cc_cm_item_dir(acct, room, key, is_media, dir, sizeof dir)) {
        cc_log(CC_LOG_WARN, "autodl", "skip: cache dir too long (limit %d bytes) room=%s", CC_AT_DEST_MAX, room);
        return false;
    }
    if (cc_path_mkdirs(dir) != 0) return false;
    cc_at_safe_name(name && *name ? name : key, "file", safe, sizeof safe);
    int dn = snprintf(dest, sizeof dest, "%s" PATH_SEP "%s", dir, safe);
    if (dn < 0 || (size_t)dn >= sizeof dest) {
        cc_log(CC_LOG_WARN, "autodl", "skip: dest path too long (limit %d bytes) room=%s", CC_AT_DEST_MAX, room);
        return false;
    }
    cc_download_in in = { room, key, name, size, dest };
    return cc_at_download_ex(c->at, &in, sess, true) != 0;
}

static void core_ad_run(cc_core *c, cmd *m) {
    if (!c->at || !m->a || cs_h_session(c, NULL, 0) != m->sess) return; /* 会话已换：丢弃 */
    cc_app_prefs p;
    cc_prefs_get(c, &p);
    char *acct = core_acct_dir(c);
    cj_doc *d = acct ? cj_read(m->a, strlen(m->a), NULL) : NULL;
    const cj_val *v = d ? cj_doc_get_root(d) : NULL;
    const char *room = ad_str(v, "room_id");
    const cj_val *parts = cj_obj_get(v, "parts");
    for (size_t i = 0; room && cj_is_arr(parts) && i < cj_arr_size(parts) && i < 10; i++) {
        const cj_val *pt = cj_arr_get(parts, i), *at = cj_obj_get(pt, "attachment");
        const char *type = ad_str(pt, "part_type") ? ad_str(pt, "part_type") : ad_str(pt, "type");
        const char *key = ad_str(at, "key"), *name = ad_str(at, "name");
        int media = type && cj_is_obj(at) ? ad_media_of(type) : -1;
        const cj_val *sz = cj_obj_get(at, "size");
        uint64_t size = cj_is_int(sz) && cj_get_sint(sz) > 0 ? (uint64_t)cj_get_sint(sz) : 0;
        if (media < 0 || !key || !*key || !cc_prefs_auto_download(&p, media, m->code != 0, size)) continue;
        ad_queue_one(c, acct, room, media, key, name, size, m->sess);
    }
    cj_doc_free(d);
    free(acct);
}

/* 打开会话时补下载：对时间线窗口里已加载的他人消息，按同样的偏好与大小上限排下载；每次最多排 CC_AD_ROOM_MAX 个（从最新往前） */
#define CC_AD_ROOM_MAX 40
static int ad_media_of_type(cc_message_type t) {
    switch (t) {
    case CC_MSG_IMAGE: return CC_AD_IMAGE;
    case CC_MSG_AUDIO: return CC_AD_VOICE;
    case CC_MSG_VIDEO: return CC_AD_VIDEO;
    case CC_MSG_FILE: return CC_AD_FILE;
    default: return -1;
    }
}

static void core_ad_room_run(cc_core *c, cmd *m) {
    int queued = 0, skipped = 0;
    if (c->at && m->a && cs_h_session(c, NULL, 0) == m->sess) {
        cc_app_prefs p;
        cc_prefs_get(c, &p);
        cc_session_info si;
        cc_session_get(c, &si);
        char *acct = core_acct_dir(c);
        const cc_timeline_view *v = acct ? cc_timeline_acquire(c, m->a) : NULL;
        for (size_t i = v ? v->count : 0; i > 0 && queued < CC_AD_ROOM_MAX; i--) {
            const cc_message *msg = &v->items[i - 1].msg;
            if (cc_net_cancel_fired(m->cancel)) break;
            if (msg->is_deleted || v->items[i - 1].local_id || !msg->sender_id || (si.user_id[0] && !strcmp(msg->sender_id, si.user_id))) continue;
            for (size_t k = 0; k < msg->part_count && queued < CC_AD_ROOM_MAX; k++) {
                const cc_part *pt = &msg->parts[k];
                const cc_attachment *at = pt->attachment;
                int media = at ? ad_media_of_type(pt->type) : -1;
                if (media < 0 || !at->key || !*at->key) continue;
                uint64_t size = at->size > 0 ? (uint64_t)at->size : 0;
                if (!cc_prefs_auto_download(&p, media, m->code != 0, size)) {
                    skipped++;
                    continue;
                }
                if (ad_queue_one(c, acct, m->a, media, at->key, at->name, size, m->sess)) queued++;
                else skipped++;
            }
        }
        cc_timeline_release(v);
        free(acct);
    }
    char json[64];
    snprintf(json, sizeof json, "{\"queued\":%d,\"skipped\":%d}", queued, skipped);
    push_event(c, CC_EV_DONE, m->req, 0, NULL, dup_str(json));
}

cc_req cc_auto_download_room(cc_core *c, const char *room_id, bool is_group) {
    if (!c || !room_id || !*room_id || strlen(room_id) > 128) return 0;
    uint64_t sess = cs_h_session(c, NULL, 0);
    if (!sess) return 0;
    cc_req dup = 0; /* 同一会话已有未执行或正在执行的补下载：不重复排队，返回它的请求号 */
    cc_mutex_lock(&c->mu);
    for (cmd *q = c->head; q && !dup; q = q->next)
        if (q->kind == CC_CM_CMD_AUTODL_ROOM && q->a && !strcmp(q->a, room_id)) dup = q->req;
    if (!dup && c->running && c->running->kind == CC_CM_CMD_AUTODL_ROOM && c->running->a && !strcmp(c->running->a, room_id)) dup = c->running->req;
    cc_mutex_unlock(&c->mu);
    if (dup) return dup;
    return sess_submit(c, sess, CC_CM_CMD_AUTODL_ROOM, room_id, NULL, is_group ? 1 : 0);
}

int cc_auto_download_cancel_room(cc_core *c, const char *room_id) { return c && c->at && room_id ? cc_at_cancel_background(c->at, room_id) : 0; }

bool cc_auto_download_should(cc_core *c, int media, bool is_group, uint64_t size_bytes) {
    if (!c) return false;
    cc_app_prefs p;
    cc_prefs_get(c, &p);
    return cc_prefs_auto_download(&p, media, is_group, size_bytes);
}

bool cc_auto_download_path(cc_core *c, const char *room_id, const char *key, const char *name, char *out, size_t cap) {
    if (out && cap) out[0] = 0;
    char *acct = c && room_id && key && out && cap ? core_acct_dir(c) : NULL;
    bool ok = acct && cc_cm_find(acct, room_id, key, name, out, cap);
    free(acct);
    return ok;
}

bool cc_auto_download_dest(cc_core *c, const char *room_id, const char *key, const char *name, bool is_media, char *out, size_t cap) {
    if (out && cap) out[0] = 0;
    if (!c || !room_id || !room_id[0] || !key || !key[0] || !out || !cap) return false;
    char *acct = core_acct_dir(c);
    if (!acct) return false;
    char dir[CC_AT_DEST_MAX + 1], safe[256];
    bool ok = false;
    if (cc_cm_item_dir(acct, room_id, key, is_media, dir, sizeof dir) && cc_path_mkdirs(dir) == 0) {
        cc_at_safe_name(name && *name ? name : key, is_media ? "media.bin" : "file", safe, sizeof safe);
        int n = snprintf(out, cap, "%s" PATH_SEP "%s", dir, safe);
        ok = n > 0 && (size_t)n < cap;
        if (!ok) out[0] = 0;
    }
    free(acct);
    return ok;
}

/* ================================================================ 输入状态（D14，逻辑在 typing.c） */

static void typing_h_send(void *ctx, const char *room_id, bool typing) {
    cc_core *c = (cc_core *)ctx;
    if (c->ws) cc_wss_send_typing(c->ws, room_id, typing);
}

static void typing_h_changed(void *ctx) {
    cc_core *c = (cc_core *)ctx;
    if (c->cs) cc_cs_changed(c->cs);
}

static void typing_h_self(void *ctx, char *uid, size_t cap) {
    if (uid && cap) uid[0] = 0;
    cs_h_session(ctx, uid, cap);
}

static void core_typing_create(cc_core *c, const cc_app_prefs *ap) {
    cc_typing_host h = { c, typing_h_send, typing_h_changed, typing_h_self };
    c->typing = cc_typing_new(&h, true);
    if (!c->typing) {
        cc_log(CC_LOG_ERROR, "typing", "create: out of memory, typing status disabled");
        return;
    }
    cc_typing_set_enabled(c->typing, ap->typing_status);
}

/* 会话列表发布线程：该会话是否有人在输入（只读内存，不做 IO） */
static bool cs_h_typing(void *ctx, const char *room_id) {
    cc_core *c = (cc_core *)ctx;
    return cc_typing_active(c->typing, room_id, cc_now_ms());
}

void cc_chat_typing_input(cc_core *c, const char *room_id, bool has_text) {
    if (!c || !room_id) return;
    cc_typing_input(c->typing, room_id, has_text, cc_now_ms());
}

void cc_chat_typing_stop(cc_core *c, const char *room_id) {
    if (c) cc_typing_stop(c->typing, room_id);
}

int cc_chat_typing_users(cc_core *c, const char *room_id, size_t n, char *buf, size_t cap) {
    if (buf && cap) buf[0] = 0;
    if (!c || !room_id || !buf || cap < 3) return CC_ERR_INVALID;
    char ids[64][CC_TYPING_ID_MAX];
    if (n > 64) n = 64;
    size_t total = cc_typing_users(c->typing, room_id, cc_now_ms(), ids, n);
    cj_writer w;
    cj_w_init(&w);
    cj_w_arr_begin(&w);
    for (size_t i = 0; i < total && i < n; i++) cj_w_str(&w, ids[i]);
    cj_w_arr_end(&w);
    size_t len = 0;
    char *s = cj_w_finish(&w, &len);
    if (!s) return CC_ERR_NOMEM;
    int rc = len + 1 > cap ? CC_ERR_TOO_BIG : (int)total;
    if (rc != CC_ERR_TOO_BIG) memcpy(buf, s, len + 1);
    free(s);
    return rc;
}

/* ---------------------------------------------------------------- TinyASR 离线语音转文字 */

static cc_req core_asr_next_req(void *ctx) {
    cc_core *c = (cc_core *)ctx;
    cc_mutex_lock(&c->mu);
    cc_req req = ++c->next_req;
    cc_mutex_unlock(&c->mu);
    return req;
}

static void core_asr_emit(void *ctx, uint32_t kind, cc_req req, int32_t code, const char *err, const char *payload) {
    cc_core *c = (cc_core *)ctx;
    push_event(c, kind, req, code, err ? dup_str(err) : NULL, payload ? dup_str(payload) : NULL);
}

void cc_asr_set_pcm_decoder(cc_core *c, cc_asr_pcm_fn fn, void *user) {
    if (c && c->asr) cc_asr_eng_set_pcm_decoder(c->asr, fn, user);
}

cc_req cc_asr_transcribe(cc_core *c, const char *key, const char *audio_path, const char *ui_lang) {
    if (!c || !c->asr) return 0;
    return cc_asr_eng_submit(c->asr, key, audio_path, ui_lang);
}

bool cc_asr_cached_get(cc_core *c, const char *key, char *buf, size_t cap) {
    if (!c || !c->asr) return false;
    return cc_asr_eng_cached_get(c->asr, key, buf, cap);
}
