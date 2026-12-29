/* 服务端 API 请求框架（022 T070）。核心内部使用，只在核心后台线程调用（cc_api_set_language 任意线程可调）。
 *
 * 负责：拼 URL（路径与查询参数百分号编码）、统一请求头、发送、把结果分类成 CC_FAIL_*、解析宽松信封、
 * 失败写诊断日志。不负责令牌刷新与重放（T073）。
 *
 * 请求头（与 iOS/Swift 版一致）：
 *   Accept: application/json；有请求体时 Content-Type: application/json；bearer 非空时 Authorization: Bearer …；
 *   X-App-Lang：界面语言 zh* 为 "zh"，其余 "es"；Accept-Language：界面语言标签（空则不发）；
 *   X-Client-Platform / X-Client-Version / X-Client-Build（空值不发）。不发 X-App-Edition。
 *   User-Agent 在 cc_net 创建时统一设置（Chatly-macOS/<版本> 等），API 与 WebSocket 共用。
 *
 * 结果分类：
 *   - 网络层：超时 → timeout；取消/放弃 → cancelled；DNS/连接失败 → offline；超限、协议错误 → invalid_response；其余 unknown。
 *   - HTTP 非 2xx：业务码 42601 或 426 → upgrade_required；401/403/404 → unauthorized/forbidden/not_found；
 *     5xx → server；其余 unknown。业务码（code，整数或纯数字串）另存 has_code/code（如 40306、40902 由业务层判断）。
 *     message 取 JSON 错误体的 message / error / detail 中第一个去掉首尾空白后非空的字符串，没有则为 "HTTP n"。
 *   - 2xx：正文为空 → 成功、payload 为 NULL；不是合法 JSON → decoding（raw 请求除外）；
 *     否则 payload = data（非 null）?? item（非 null）?? 根。
 * 失败（取消除外）写一行日志：fail GET /rooms/:id/messages status=500 kind=server biz=- elapsed_ms=123。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "json.h"
#include "net.h"

typedef struct cc_api cc_api;

typedef struct {
    const char *base_url;    /* https://host[/前缀]，结尾的 / 可有可无 */
    const char *ui_language; /* 界面语言标签，如 "zh-Hans"、"es"；NULL 按 "es" */
    const char *platform;    /* X-Client-Platform：macos | windows | linux */
    const char *version;     /* X-Client-Version */
    const char *build;       /* X-Client-Build */
} cc_api_config;

typedef struct {
    const char *key, *value;
} cc_api_kv;

typedef struct {
    const char *method;      /* NULL 视为 GET */
    const char *path;        /* 以 / 开头的原始路径（不预先编码），如 "/rooms/abc/messages" */
    const cc_api_kv *query;  /* 原始键值，内部编码；value 为 NULL 的项跳过 */
    size_t nquery;
    const char *json;        /* 请求体（JSON 文本），NULL 表示无请求体 */
    size_t json_len;         /* 0 时按 strlen */
    const char *bearer;      /* 访问令牌，NULL 或空串不发 */
    const char *extra_header; /* 额外一条请求头 "Name: value"（含秘密，不写日志）；NULL 或空串不发 */
    int timeout_ms;          /* 0 = 15000 */
    size_t max_body;         /* 0 = 8 MiB */
    cc_net_cancel *cancel;   /* 可为 NULL */
    bool raw;                /* 2xx 时不解析正文（下载类接口） */
    bool want_location;      /* 接口以 3xx + Location 回签名地址（不跟随）：带 Location 的 301/302/303/307/308 算成功，
                              * 地址写入 res->location（payload 为 NULL）；没有 Location 的 3xx 照常失败 */
} cc_api_req;

typedef struct {
    int fail;          /* CC_FAIL_*；CC_FAIL_NONE 表示成功 */
    int net_err;       /* 网络层失败时的 CC_ERR_*，否则 0 */
    long status;       /* HTTP 状态；网络层失败为 0 */
    bool has_code;
    int64_t code;      /* 错误体里的业务码 */
    char message[512]; /* 失败原因（UTF-8）；成功时为空串 */
    bool server_message; /* message 是服务端错误信封里给的说明（否则是核心的内部诊断：“HTTP <状态>”、网络错误原文等） */
    char *body;        /* 响应体原文（以 0 结尾），cc_api_result_free 释放 */
    size_t len;
    cj_doc *doc;       /* 2xx 且非 raw、正文非空时的解析结果 */
    cj_val *payload;   /* 信封里的业务数据（见文件头），可为 NULL */
    double ms;
    bool has_retry_after;   /* 响应头 Retry-After 是非负整数秒（HTTP 日期写法不认，023 T006） */
    int64_t retry_after_s;
    char location[2048]; /* want_location 的请求成功时的 Location（超过容量按失败处理）；否则空串 */
} cc_api_result;

/* 失败返回 NULL（参数缺失或内存不足）。net 由调用方持有，须比 api 活得久。 */
cc_api *cc_api_create(cc_net *net, const cc_api_config *cfg);
void cc_api_destroy(cc_api *api);
/* 切换界面语言（影响 X-App-Lang 与 Accept-Language）；任意线程可调。 */
void cc_api_set_language(cc_api *api, const char *ui_language);

/* 同步执行。返回 0 表示成功（res->fail == CC_FAIL_NONE），否则 -1，详情在 res。
 * 无论成功与否都要 cc_api_result_free。 */
int cc_api_call(cc_api *api, const cc_api_req *req, cc_api_result *res);
void cc_api_result_free(cc_api_result *res);

/* 访问令牌被拒：401 且业务码缺失或为 40001/40002/40003（40004 账号或密码错误等不算）。 */
bool cc_api_token_rejected(const cc_api_result *res);
/* CC_FAIL_* 的名称（"offline" 等）；越界返回 "unknown"。 */
const char *cc_api_fail_name(int fail);

/* ---- 以下导出供测试 ---- */

/* 路径模板：去掉 ? 与 # 之后的部分；UUID、纯数字、≥20 位且同时含字母和数字的 [A-Za-z0-9_-] 段 → ":id"；
 * "u" 之后的非空段 → ":token"。写入 out（截断时保证以 0 结尾）。 */
void cc_api_path_template(const char *path, char *out, size_t cap);
/* 同 cc_api_result_free，但先把响应体原文清零（登录、刷新等带令牌的响应用）。
 * 解析出的 JSON 树（res->doc）里的字符串副本不清零。 */
void cc_api_result_free_secret(cc_api_result *res);

/* Retry-After 头的值（已去首尾空白）：非负整数秒写入 *out 并返回 true；空、HTTP 日期写法、负数、过大返回 false。 */
bool cc_api_retry_after(const char *v, int64_t *out);

/* 错误体解析：业务码与文案。body 不是 JSON 对象时都没有。 */
bool cc_api_parse_error(const char *body, size_t len, int64_t *code, char *msg, size_t msgcap);

/* 客户端版本信息（X-Client-Platform / Version / Build 的值，未配置为空串）；指针在 api 销毁前有效。 */
void cc_api_client_info(cc_api *api, const char **platform, const char **version, const char **build);
