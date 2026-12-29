/* WebSocket 会话（022 T076）：鉴权、心跳、退避重连、停止条件、事件解码与串行分发。核心内部使用。
 *
 * 协议依据（服务端 api/src/websocket/mod.rs、middleware/client_version.rs；对照 desktop-flutter realtime_client.dart、
 * ios-app WebSocketClient.swift / WebSocketReconnectPolicy.swift，详见 docs/reviews/2026-12-06-desktop-cui-t076.md）：
 *   - 握手 <ws_url>?format=json&client_platform=…&client_version=…&client_build=…，同时带 X-Client-* 请求头；
 *     令牌不放进 URL（服务端也接受 ?token=，但会进访问日志），连上后发 {"type":"auth","token":…}，收到
 *     {"type":"authed","user_id","conn_id"} 才算就绪；auth 被拒时服务端回 {"type":"error","message":"unauthorized"}。
 *   - 匿名模式（扫码登录）：不发 auth，连上即就绪，发 {"type":"qrsubscribe","qr_id":…}，等 qr_status_changed。
 *   - 心跳：就绪后每 15 s 发 {"type":"ping"}（服务端回 {"type":"pong"}），发出后 8 s 内没有任何下行帧判定连接静默失效。
 *   - 退避：第 n 次失败等 min(1 s × 2^(n-1), 30 s) × [0.8, 1.2]，到上限后为 [0.8, 1.0] × 30 s，不限次数；就绪后从头计数。
 *     服务端优雅停机 1001/1012/1013 在就绪后的第一次断开时立即重连（服务端已错峰），再失败回到退避。
 *     Windows WinHTTP 不认 1012–1014，表现为 CC_ERR_PROTOCOL，按普通断开退避重连。每次重新就绪都报告“需要补拉”。
 *   - 停止：握手 401 或 auth 被拒 → 经 cc_auth 单飞刷新一次再连（刷新后仍被拒 → 停止，原因 401；刷新被拒 → 会话结束）；
 *     握手 403、426（需要升级）、关闭码 1008（设备撤销、封禁、注销、强制下线；说明取关闭前 2 s 内的 error）、
 *     authed 的用户与当前会话不符 → 停止并上报。
 *   - 上行：presence（foreground/background，就绪后补发、变化时即发；服务端不认识时本连接内不再发）、qrsubscribe、ping。
 *
 * 线程：每个会话一个后台线程（第一次 start 时创建），网络调用都在这个线程里；其余函数任意线程可调、不阻塞。
 * 回调（hooks）在会话线程里串行调用（cc_wss_stop 的“已停止”状态在调用 stop 的线程里调用），
 * 回调须尽快返回：不得阻塞、不得发网络请求或调用 cc_auth_*（刷新被拒会回调 on_end → cc_wss_stop，与回调互斥而死锁），
 * 不得调用本会话的 cc_wss_stop / cc_wss_destroy。cc_wss_stop 返回后不会再有这一轮的回调。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "auth.h"
#include "chatly_core.h"
#include "json.h"
#include "net.h"

typedef struct cc_wss cc_wss;

typedef struct {
    int base_ms;              /* 退避起点，默认 1000 */
    int max_ms;               /* 退避上限，默认 30000 */
    int jitter_pct;           /* 抖动百分比，默认 20 */
    int heartbeat_ms;         /* 心跳间隔，默认 15000 */
    int heartbeat_timeout_ms; /* 发出 ping 后多久没有下行帧算失效，默认 8000 */
    int connect_timeout_ms;   /* 握手超时，默认 10000 */
    int auth_timeout_ms;      /* 发出 auth 后等 authed 的时限，默认 8000 */
    int refresh_timeout_ms;   /* WS 触发的令牌刷新时限，默认 15000 */
    int max_message_bytes;    /* 单条消息上限，0 = 网络层默认（16 MiB）；超出时以 1009 关闭并退避重连 */
} cc_wss_timing;

void cc_wss_timing_default(cc_wss_timing *t);

/* 第 attempt 次（从 1 开始）失败后的等待毫秒数；r01 取 [0, 1)，0.5 表示不抖动。 */
uint32_t cc_wss_backoff_ms(const cc_wss_timing *t, int attempt, double r01);

typedef struct {
    /* 状态变化（含停止）。st 只在调用期间有效 */
    void (*on_state)(void *ctx, int channel, const cc_ws_status *st);
    /* 服务端事件，解码后按到达顺序逐条调用；kind 为 cc_ws_event_kind（chatly_model.h）；text 为原文 JSON；
     * root 为解析结果（回调返回后失效）。authed、pong 与服务端对 presence 的拒绝不分发，未知 type 只计数 */
    void (*on_event)(void *ctx, int channel, int kind, const char *text, size_t len, const cj_val *root);
    /* 就绪（鉴权成功；匿名模式为连上后）：reconnect 为 true 表示本轮启动后断过线或连接失败过，期间的事件可能漏收，需要补拉 */
    void (*on_ready)(void *ctx, int channel, bool reconnect);
    /* 一批 join 全部答复（收到 joined，或按发送顺序对上被拒的 error，或从本批第一条起等满 join 时限）后再静默约 300 ms
     * 调用一次（鉴权模式，可为 NULL）：服务端只把房间事件推给已 join 的连接，就绪时的列表同步、补拉往往早于 join 生效，
     * 中间发布的消息推送收不到，调用方在这里再同步一次会话列表并补拉这一批里的房间。期间又发出新的 join 时并入本批、
     * 等新的也答复完。sess 为这一轮绑定的会话代次（会话已变化时不回调）；rooms 为本批发出过的房间（去重，回调期间有效），
     * 记不下时为 NULL（按全部处理）。断线、重连或会话变化时没完成的一批作废、不回调。 */
    void (*on_joined)(void *ctx, int channel, uint64_t sess, const char *const *rooms, size_t n);
    void *ctx;
} cc_wss_hooks;

typedef struct {
    cc_net *net;
    cc_auth *auth;       /* NULL 表示匿名模式（扫码登录） */
    const char *ws_url;  /* ws(s)://…/ws，可带查询参数 */
    const char *platform, *version, *build; /* client_platform / client_version / client_build，空值不发 */
    int channel;         /* 回调与状态里带回的通道号（CC_WS_SESSION / CC_WS_QR） */
    cc_wss_hooks hooks;
    const cc_wss_timing *timing; /* NULL 用默认值 */
} cc_wss_config;

/* 失败（参数缺失或内存不足）返回 NULL。net、auth 须比会话活得久。 */
cc_wss *cc_wss_create(const cc_wss_config *cfg);
/* 停止并等会话线程结束后释放。线程可能正卡在握手里（最长 connect_timeout），核心退出时先 cc_net_abort_all 再调用。 */
void cc_wss_destroy(cc_wss *w);

/* 开始（或继续）连接。鉴权模式绑定当前登录会话：未登录返回 CC_ERR_INVALID；同一会话已在运行时什么都不做；
 * 换了会话则结束旧的一轮、按新会话重新开始。已停止（含 401/403/426/1008 等停止条件）后再调用会重新开始。 */
int cc_wss_start(cc_wss *w);
/* 停止（reason 为 CC_WS_STOP_*）：不阻塞，立即报告“已停止”；连接由会话线程随后关闭（握手中时等握手返回）。 */
void cc_wss_stop(cc_wss *w, int reason);
/* 同 cc_wss_stop，但只在这一轮绑定的会话代次小于 sess 时停止（鉴权模式）：迟到的“会话结束”不停掉之后新登录的连接。 */
void cc_wss_stop_before(cc_wss *w, int reason, uint64_t sess);
/* 立即重连入口（why 为 CC_WS_NOW_*，任意线程可调）：
 *   CC_WS_NOW_RESUMED（睡眠唤醒、代理切换）：已连接的断开重连，退避等待中的立即重连，握手中的在握手完成后重连；
 *   CC_WS_NOW_NETWORK（网络变化）：已就绪的立即发一次 ping 探测（8 s 内没有下行帧就重连），退避等待中的立即重连
 *     并把退避计数清零——距上次因网络变化清零不到 5 s 时忽略（网络抖动时不让退避失效），等原来的退避结束。
 * RESUMED 总是立即重连并清零计数；未运行或已停止时什么都不做。 */
void cc_wss_reconnect_now(cc_wss *w, int why);
/* 前后台（presence）：就绪时变化立即上报，否则下次就绪后上报。默认前台。 */
void cc_wss_set_foreground(cc_wss *w, bool foreground);
/* 匿名模式：订阅扫码会话（UUID）。没在运行时开始连接；已就绪时立即发送，之后每次重连都会重发。
 * qr_id 不是 UUID 返回 CC_ERR_INVALID；鉴权模式返回 CC_ERR_INVALID。 */
int cc_wss_set_qr(cc_wss *w, const char *qr_id);
/* 同上，并带订阅凭据 subscribe_secret（POST /auth/qr/sessions 返回的 subscribeSecret）：qrsubscribe 帧带
 * "subscribe_secret"。secret 为 NULL 或空串等同 cc_wss_set_qr（兼容不返回该字段的旧服务端）。
 * secret 只存内存，发送用的帧用后清零；换订阅（或 secret 为空）时旧 secret 随之清零，不会带到新会话。 */
int cc_wss_set_qr_secret(cc_wss *w, const char *qr_id, const char *secret);
void cc_wss_status(cc_wss *w, cc_ws_status *out);

/* 测试用：接下来 n 次发送（auth、presence、qrsubscribe、ping）直接按网络失败处理。 */
void cc_wss_debug_fail_sends(cc_wss *w, int n);

/* ---- 房间订阅（T080）----
 * 房间类事件（message、message_read、message_update、room_updated、group_member_changed、room_history_cleared …）
 * 服务端只推给发过 {"type":"join","room_id"} 的连接。核心拿到会话列表后用这里设置要订阅的全部房间：
 * 新增的房间在已就绪的连接上立即 join；每次新连接就绪后全部重新 join。移出的房间不发 leave。
 * 服务端逐条校验后回 joined 才算订阅生效：一批全部生效（或等满时限）后经 hooks.on_joined 通知调用方补同步。
 * 只用于鉴权模式（匿名模式返回 CC_ERR_INVALID）；空串、超长与重复的 ID 跳过；任意线程可调、不阻塞。 */
int cc_wss_set_rooms(cc_wss *w, const char *const *ids, size_t n);
/* 额外订阅（打开的时间线房间：可能不在会话列表里，iOS ensureRoomsSubscribed(pruneMissing:false) 同口径）：规则同上，
 * 与会话列表集合互不覆盖，join 取并集（两边都有的只发一次）。 */
int cc_wss_set_extra_rooms(cc_wss *w, const char *const *ids, size_t n);
size_t cc_wss_rooms_count(cc_wss *w);
/* 输入状态上行（{"type":"typing","room_id","is_typing"}，要求本连接已订阅该房间）：只在就绪时排队，会话线程在下一个
 * 分片（≤ 100 ms）发出；同一房间待发的只留最新一条；连接断开、重连或停止时丢弃（不补发）。join 未答复完时先不发。
 * 没就绪返回 CC_ERR_NETWORK，匿名模式或参数不合法 CC_ERR_INVALID。任意线程可调、不阻塞。 */
int cc_wss_send_typing(cc_wss *w, const char *room_id, bool typing);
/* 测试用：join 生效后的静默时长与等 joined 的时限（毫秒，0 = 不改）；进程内全局。cc_wss_test_join_timing(0, 0)
 * 不恢复默认，恢复用 cc_wss_test_reset_join_timing。 */
void cc_wss_test_join_timing(uint32_t settle_ms, uint32_t wait_ms);
void cc_wss_test_reset_join_timing(void);
/* 测试用：bit 0 在会话列表集合里，bit 1 在额外订阅里。 */
int cc_wss_test_room(cc_wss *w, const char *room);
