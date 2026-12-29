/* 会话工具（022 T035 核心部分）：投票、会话内搜索、翻译（单条 + 按会话设置）、链接预览解析、清空聊天记录。
 * 核心内部模块；公开接口见 chatly_core.h “会话工具”。
 *
 * 服务端（读 api/src 核对：routes.rs、handlers/poll.rs、database/poll_store.rs、handlers/message_search.rs、
 * handlers/translation.rs、services/translation.rs、handlers/room_preferences.rs、handlers/link_preview.rs、
 * services/link_preview.rs、handlers/message.rs clear_room_messages；客户端对照 ios-app PollAPIClient.swift、
 * ChatAPIEndpoint.swift、TranslationAPI.swift / TranslationController.swift、V4LinkPreview.swift）：
 *   - 投票：POST /polls {room_id,question,multiple,options} → {message_id,poll,options,my_option_ids}；
 *     GET /polls/{id} → {poll,options,my_option_ids}；POST /polls/{id}/vote {option_ids}（整体替换）、
 *     DELETE /polls/{id}/vote、DELETE /polls/{id}（结束，仅创建者）→ {"ok":true}。问题去空白后 1–500 字符、
 *     选项 2–12 个、每个去空白后 1–200 字符；仅群聊、加密 / 仅转发 409。投票消息本身是 text 部件 extra.poll_id。
 *     WS poll_update {room_id,poll_id} 只是通知：核心照常推 CC_EV_WS_EVENT（code CC_WSE_POLL_UPDATE），界面对打开着的
 *     会话里可见的投票重新 cc_poll_load。
 *   - 搜索：GET /messages/search?query&room_id&message_type&limit(≤100)&offset → {results:[…],stats,has_more}；
 *     query 去空白后非空且 ≤200 字节；加密 / 仅转发服务端回空结果——核心按运行模式直接答 unavailable，不发请求。
 *   - 翻译：GET /translate/status → {available,provider}；POST /translate {text,source,target,refresh?} →
 *     {text,source,target,provider,cached}；source auto 或 zh/en/es，target zh/en/es；原文去空白非空、≤5000 字符；
 *     错误按状态码 + message（translation.*）分类：409 加密、503 未配置 / 上游失败、429 限流。
 *     按会话：PUT /rooms/{id}/translation-preference {mode 0 跟随账号 / 1 开 / 2 关, peer_lang} →
 *     {room_id,translate_mode,translate_peer_lang}；没有推送，成功后会话列表重同步（摘要里带这两个字段）。
 *   - 链接预览：POST /link-previews/resolve {url}（只 http/https、≤2048 字节、不带用户名密码）→
 *     {status ok|no_preview|failed|blocked,url,title,description,site_name,image_url,image_width,image_height,
 *     preview_token}；发送时把 preview_token 放进 cc_send_in.link_preview_token。服务端抓取，客户端不访问原网页。
 *     老服务端 404 / 405：DONE {"status":"unsupported"}。
 *   - 清空：DELETE /rooms/{id}/messages → {room_id,deleted_count}；对所有成员生效（私聊任一方、群聊仅群主；仅转发 400）。
 *     本地清理以服务端推的 room_history_cleared 为准（发起人自己也收到）；成功后会话列表重同步。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../include/chatly_core.h"
#include "api.h"

typedef struct cc_ct cc_ct;
struct cc_db;

enum {
    CC_CT_CMD_POLL_CREATE = 320, /* a = 请求体（已规范化） */
    CC_CT_CMD_POLL_GET = 321,    /* a = poll_id */
    CC_CT_CMD_POLL_VOTE = 322,   /* a = poll_id，c = 请求体 */
    CC_CT_CMD_POLL_UNVOTE = 323, /* a = poll_id */
    CC_CT_CMD_POLL_CLOSE = 324,  /* a = poll_id */
    CC_CT_CMD_SEARCH = 325,      /* a = {"query","room_id","message_type","limit","offset"} */
    CC_CT_CMD_TR_STATUS = 326,
    CC_CT_CMD_TRANSLATE = 327,   /* a = {"text","source","target","room_id","message_id","refresh"} */
    CC_CT_CMD_TR_PREF = 328,     /* a = room_id，c = 请求体 */
    CC_CT_CMD_LINK = 329,        /* a = url */
    CC_CT_CMD_CLEAR = 330,       /* a = room_id */
    CC_CT_CMD_POLL_PUSH = 331,   /* a = WS poll_update 原文（req 0，不推 DONE） */
    CC_CT_CMD_LAST = 339,
};

#define CT_POLL_Q_MAX 500      /* 问题字符数 */
#define CT_POLL_OPT_MAX 200    /* 每个选项字符数 */
#define CT_POLL_OPTS_MIN 2
#define CT_POLL_OPTS_MAX 12
#define CT_SEARCH_Q_MAX 200    /* 字节 */
#define CT_SEARCH_LIMIT_MAX 100
#define CT_TR_TEXT_MAX 5000    /* 字符 */
#define CT_URL_MAX 2048
#define CT_POLL_CACHE 32       /* 投票缓存槽位数 */

typedef struct {
    void *ctx;
    int (*call)(void *ctx, const cc_api_req *q, cc_api_result *r);
    uint64_t (*session)(void *ctx, char *uid, size_t cap);
    void (*emit)(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload);
    void (*emit_fail)(void *ctx, cc_req req, const cc_api_result *r, const char *extra);
    void (*fail_local)(void *ctx, cc_req req, int fail, int code, const char *msg);
    struct cc_db *(*db)(void *ctx);
    /* 可选：多线程安全借用/归还 db（翻译线程池用；NULL 时退回 db） */
    struct cc_db *(*db_pin)(void *ctx);
    void (*db_unpin)(void *ctx, struct cc_db *db);
    /* 运行模式：0 持久化明文，1 仅转发，2 加密，-1 还不知道 */
    int (*runtime)(void *ctx);
    /* 会话列表重同步（清空、按会话翻译设置之后；可为 NULL） */
    void (*resync)(void *ctx, uint64_t sess);
} cc_ct_host;

cc_ct *cc_ct_new(const cc_ct_host *h);
void cc_ct_free(cc_ct *t);
void cc_ct_run(cc_ct *t, int kind, cc_req req, const char *a, const char *c, int code, uint64_t sess, cc_net_cancel *cancel);

/* 投票缓存（任意线程）：当前会话里最近见过的投票结果（同 cc_poll_load 的 DONE）；写入长度，没有返回 0，cap 不够 CC_ERR_TOO_BIG */
int cc_ct_poll_cached(cc_ct *t, const char *poll_id, char *buf, size_t cap);

/* ---- 纯函数（界面线程上的入参规范化；不合法返回 NULL） ---- */
char *cc_ct_poll_body(const char *room_id, const char *question, const char *const *options, size_t n, bool multiple);
char *cc_ct_vote_body(const char *const *option_ids, size_t n);
/* 链接：去首尾空白，只 http / https、≤2048 字节、没有用户名密码、没有空白与控制字符 → malloc 副本 */
char *cc_ct_url_norm(const char *url);
/* 语言："auto"（allow_auto 时）或 zh / en / es（同服务端白名单）；不认识返回 NULL */
const char *cc_ct_lang(const char *s, bool allow_auto);
/* UTF-8 字符数（坏字节按 1 计） */
size_t cc_ct_chars(const char *s, size_t n);
