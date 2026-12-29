/* 扫码登录状态机（022 T074）。核心内部使用；公开接口与事件见 chatly_core.h 的 cc_qr_login_*。
 *
 * 协议（以服务端 api/src/handlers/qr_login.rs、websocket/mod.rs 为准；流程对照 desktop-macos QRLoginController.swift
 * 与 desktop-flutter qr_login_controller.dart）：
 *   POST /auth/qr/sessions（匿名）               → {"qrId","expiresAt","subscribeSecret"?}（camelCase，RFC 3339），TTL 5 分钟
 *        subscribeSecret（只返回一次；旧服务端没有这个字段）：有则 WS qrsubscribe 带 subscribe_secret、每次 GET 带请求头
 *        X-Qr-Subscribe-Secret（含取走登录码的 GET），没有则两处都不带。只存内存，换代/终态/销毁时清零，不写日志；
 *        刷新二维码用新会话自己的 secret，被弃用的旧会话的收尾请求只带它自己的 secret。
 *   GET  /auth/qr/sessions/{qrId}（匿名）         → {"status":"pending|confirmed|cancelled|expired","loginCode"?}
 *        confirmed 只在第一次查询时带 loginCode（一次性取走），之后同一会话报 expired；会话不存在 404
 *   POST /auth/qr/sessions/{qrId}/cancel（匿名）  → 已处理时业务错误（尽力而为，不看结果）
 *   POST /auth/qr/sessions/{qrId}/confirm（手机端，带令牌）
 *   WS（匿名）{"type":"qrsubscribe","qr_id"} → 推 {"type":"qr_status_changed","qr_id","status","login_code"}
 *   兑换：POST /auth/refresh {"refresh_token":loginCode,"device_name","platform"} → 同密码登录的响应（含 user）
 * 二维码内容就是 qrId 本身（与 Web / Flutter / Swift 一致，手机端按 UUID 提取）。
 *
 * 状态机（每次开始、取消、到达终态或自动重取都换一个“代” gen，旧代迟到的轮询结果与推送一律丢弃）：
 *   CREATING → WAITING：创建成功；之后每 poll_ms 轮询一次，同时用匿名 WS 订阅加速（推送只是加速，轮询始终兜底）。
 *   WAITING → SIGNING_IN：确认且带登录码（轮询与推送可能同时报告，只兑换一次）；兑换交给核心后台线程，与密码登录、
 *     退出串行（cc_qrl_redeem_begin / end）。
 *   WAITING → CREATING（过期重取）：服务端报 expired、轮询 404、confirmed 却没有登录码（已被取走），或本地时钟超过
 *     （创建时算出的剩余时长 + expiry_grace_ms）仍是 pending：自动创建新二维码，连续最多 max_renewals 次，
 *     之后停在 EXPIRED，由界面再次开始。
 *   WAITING → CANCELLED：服务端报 cancelled。cc_qrl_cancel 任何阶段 → CANCELLED（等待中的会话尽力通知服务端取消）。
 *   CREATING 失败、连续 max_poll_failures 次轮询失败、兑换失败 → FAILED（兑换因网络、超时、5xx、429 失败时保留登录码，
 *     cc_qrl_retry 可用同一个码重试）。
 *   兑换成功 → DONE；兑换成功优先于并发的取消或重新开始（会话已经建立，如实报告）。
 *
 * 线程：每个状态机一个后台线程（第一次开始时创建）跑创建、轮询与取消请求；推送在匿名 WS 会话线程里收下后交给它。
 * 事件回调 on_update 在持有状态机锁时调用（保证事件顺序与代次一致），须尽快返回、不得回调本模块。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "api.h"
#include "chatly_core.h"
#include "net.h"

typedef struct cc_qrl cc_qrl;

typedef struct {
    int poll_ms;           /* 轮询间隔，默认 2000 */
    int expiry_grace_ms;   /* 本地判定过期的宽限，默认 30000 */
    int max_poll_failures; /* 连续轮询失败多少次报 FAILED，默认 5 */
    int max_renewals;      /* 连续自动重取上限，默认 3（每张 5 分钟，约 20 分钟后停下） */
    int http_timeout_ms;   /* 创建、轮询、取消请求的超时，默认 10000 */
    int min_ttl_ms;        /* 本地估算的有效期下限（防本机时钟偏快把新码算成立即过期），默认 60000 */
} cc_qrl_timing;

void cc_qrl_timing_default(cc_qrl_timing *t);

/* 一次状态更新（只在回调期间有效） */
typedef struct {
    uint64_t gen;
    int phase;              /* CC_QRL_* */
    const char *qr_id;      /* WAITING 时为二维码内容，否则可为空串 */
    const char *expires_at; /* 服务端原文，可为空串 */
    int64_t expires_in_ms;  /* WAITING 时距本地判定过期的剩余毫秒（不含宽限），否则 0 */
    int renewal;            /* 本次开始以来自动重取的次数 */
    const char *reason;     /* 进入该阶段的原因："start"、"created"、"expired"、"not_found"、"consumed"、"local_expiry"、
                             * "server_cancelled"、"user_cancelled"、"create_failed"、"poll_failed"、"redeem_failed"、
                             * "redeem"、"retry"、"signed_in"、"superseded"、"nomem" */
    /* FAILED 时的失败详情（同 cc_api_result） */
    int fail, net_err;
    long status;
    bool has_code;
    int64_t code;
    const char *message;
    bool retryable;          /* FAILED 时能否 cc_qrl_retry */
    const char *extra_json;  /* DONE 时的 {"user":…,"device_id":…}，否则 NULL */
} cc_qrl_update;

typedef struct {
    void (*on_update)(void *ctx, const cc_qrl_update *u);
    /* 进入 SIGNING_IN：请核心后台线程执行兑换（cc_qrl_redeem_begin …）。返回 false（内存不足）时状态机转 FAILED（可重试） */
    bool (*on_redeem)(void *ctx, uint64_t gen);
    void *ctx;
} cc_qrl_hooks;

typedef struct {
    cc_api *api;
    cc_net *net;
    const char *ws_url; /* NULL 或空：不用推送，只轮询 */
    const char *platform, *version, *build;
    cc_qrl_hooks hooks;
    const cc_qrl_timing *timing; /* NULL 用默认值 */
} cc_qrl_config;

cc_qrl *cc_qrl_create(const cc_qrl_config *cfg);
/* 停止线程与推送连接后释放；进行中的请求被放弃。调用前核心后台线程须已结束（它可能正持有兑换中的状态） */
void cc_qrl_destroy(cc_qrl *q);

/* 开始（或重新开始）：作废当前代，等待中的旧二维码尽力取消，创建新二维码。返回新的代；失败返回 0 */
uint64_t cc_qrl_start(cc_qrl *q);
/* 取消：作废当前代，转 CANCELLED（已在终态时什么都不做）；正在兑换的请求被打断 */
void cc_qrl_cancel(cc_qrl *q);
/* 兑换失败且可重试时用同一个登录码重试；否则返回 CC_ERR_INVALID */
int cc_qrl_retry(cc_qrl *q);
void cc_qrl_status(cc_qrl *q, cc_qr_login_status *out);

/* 核心后台线程：领取第 gen 代的兑换。代已过期、不在 SIGNING_IN 或已有兑换在进行时返回 false。
 * 成功时登录码复制进 code（调用方用完清零），*cancel 为本次兑换的取消令牌（由状态机持有，cc_qrl_redeem_end 释放）。 */
bool cc_qrl_redeem_begin(cc_qrl *q, uint64_t gen, char *code, size_t cap, cc_net_cancel **cancel);
enum { CC_QRL_REDEEM_OK = 0, CC_QRL_REDEEM_FAILED = 1, CC_QRL_REDEEM_SUPERSEDED = 2 };
/* 兑换结束。outcome 为 CC_QRL_REDEEM_*；失败时 r 为请求结果（可为 NULL：内存不足等本地失败，此时按可重试处理）；
 * 成功时 extra_json 为界面要的 {"user":…,"device_id":…}（可为 NULL）。 */
void cc_qrl_redeem_end(cc_qrl *q, uint64_t gen, int outcome, const cc_api_result *r, const char *extra_json);

/* 测试用统计 */
typedef struct {
    int creates, polls, cancels_sent, burns_sent, pushes_taken, pushes_dropped;
} cc_qrl_stats;
void cc_qrl_get_stats(cc_qrl *q, cc_qrl_stats *out);
