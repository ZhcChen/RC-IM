/* 账号页（022 T050 剩余核心部分）：资料（昵称、个人简介）与头像、改密码、设备列表与下线、登录记录、删除账号、反馈。
 *
 * 服务端合同（api/src 核对）：
 *   PATCH /users/me {nickname?, signature?} → UserInfo（个人简介去首尾空白后 ≤70 字符；本人不收 friend_profile_updated，
 *     直接用响应更新会话里的用户信息）。昵称去首尾空白后 1–50 字符（同 iOS ProfileController）。
 *   头像：POST /users/me/avatar/direct-upload {filename,content_type,file_size,hash_value,hash_alg 2}
 *     → {success,key,signature|null（同内容传过）} → PUT → POST /users/me/avatar/commit {key} → {success,download_url}；
 *     之后 GET /auth/me 刷新用户信息（avatar_url）。≤5 MiB；长边 1024、JPEG 0.85 压缩（同群头像）。
 *   POST /users/me/password {old_password,new_password（≥6 字节）}；旧密码错 400 + 42201 “旧密码错误”；不吊销会话。
 *   GET /auth/devices → [{deviceId,deviceName,platform,lastSeenAt,createdAt,revokedAt,isCurrent}]；
 *   POST /auth/devices/{id}/revoke（已撤销 404）；没有“全部下线”接口，逐个撤销。本机设备不走这里（用退出）。
 *   GET /users/{uid}/activity/login-history?limit&offset（只能读本人）→ [{id,ip_address,user_agent,login_method,login_at,
 *     logout_at,session_duration,success,failure_reason,device_info,location_info}]。
 *   DELETE /users/me（无请求体；重复删 404）：服务端吊销全部会话，客户端随即按账号已删除结束本机会话并清账号缓存。
 *   反馈：POST /feedbacks/attachments/signature {purpose screenshot|diagnostic_log,content_type,file_size,hash_value,
 *     hash_alg 2}（截图图片 ≤10 MiB；日志 text/plain、application/json、application/zip、application/gzip ≤5 MiB）
 *     → {key,signature} → PUT → POST /feedbacks/attachments/commit {key} → 然后 POST /feedbacks {content（1–2000 字符）,
 *     contact?,category? experience|feature|performance|other,attachment_keys（≤4）,diagnostic_log_key?,client_info?
 *     （app_version/build/platform/os/model/network，字符串 ≤128 字符）} → {success,message,feedback_id}。 */
#ifndef CHATLY_ACCOUNT_H
#define CHATLY_ACCOUNT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../include/chatly_core.h"
#include "api.h"
#include "net.h"

enum {
    CC_AC_CMD_PROFILE = 340,   /* a = 规范化后的 PATCH 请求体 */
    CC_AC_CMD_AVATAR = 341,    /* a = 本机图片路径 */
    CC_AC_CMD_PASSWORD = 342,  /* b = 请求体（含密码，命令释放时清零） */
    CC_AC_CMD_DEVICES = 343,
    CC_AC_CMD_REVOKE = 344,    /* a = device_id */
    CC_AC_CMD_REVOKE_OTHERS = 345,
    CC_AC_CMD_LOGINS = 346,    /* code = offset，a = limit（十进制） */
    CC_AC_CMD_DELETE = 347,
    CC_AC_CMD_FEEDBACK = 348,     /* a = 规范化后的输入 JSON（见 cc_ac_feedback_in） */
    CC_AC_CMD_DIAG_CHECK = 349,   /* code = force（0/1）；后台静默检查并触发上报/弹窗事件 */
    CC_AC_CMD_DIAG_UPLOAD = 350,  /* a = request_id，code = days（1–7） */
    CC_AC_CMD_DIAG_DECLINE = 351, /* a = request_id */
    CC_AC_CMD_LAST = 359,
};

#define AC_NICK_MAX 50
#define AC_SIGNATURE_MAX 70
#define AC_PASSWORD_MIN 6
#define AC_PASSWORD_MAX 128
#define AC_AVATAR_MAX_BYTES ((uint64_t)5 << 20)
#define AC_AVATAR_EDGE 1024
#define AC_AVATAR_QUALITY 85
#define AC_LOGINS_LIMIT_MAX 100
#define AC_FB_CONTENT_MAX 2000
#define AC_FB_CONTACT_MAX 200
#define AC_FB_SHOTS_MAX 4
#define AC_FB_SHOT_MAX_BYTES ((uint64_t)10 << 20)
#define AC_FB_LOG_MAX_BYTES ((uint64_t)5 << 20)
#define AC_FB_INFO_MAX 128

typedef struct cc_ac cc_ac;

typedef struct {
    void *ctx;
    int (*call)(void *ctx, const cc_api_req *q, cc_api_result *r);
    uint64_t (*session)(void *ctx, char *uid, size_t cap);
    void (*emit)(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload);
    void (*emit_fail)(void *ctx, cc_req req, const cc_api_result *r, const char *extra);
    void (*fail_local)(void *ctx, cc_req req, int fail, int code, const char *msg);
    cc_net *(*net)(void *ctx);
    bool (*tmp_dir)(void *ctx, char *out, size_t cap);          /* 头像压缩临时目录；没有返回 false（照原图） */
    void (*set_user)(void *ctx, uint64_t sess, const cj_val *user); /* 会话仍是 sess 时更新会话里的用户信息 */
    bool (*device_id)(void *ctx, char *out, size_t cap);       /* 本机设备 ID */
    void (*deleted)(void *ctx, uint64_t sess);                  /* 账号已删除：结束本机会话（账号已删除）并清账号缓存 */
    const char *app_version, *platform;                         /* 反馈 client_info 的默认值（cc_ac_new 复制） */
} cc_ac_host;

cc_ac *cc_ac_new(const cc_ac_host *h);
void cc_ac_free(cc_ac *ac);
/* 反馈 client_info 的缺省值（cc_ac_new 时复制的配置；任意线程） */
const char *cc_ac_app_version(const cc_ac *ac);
const char *cc_ac_platform(const cc_ac *ac);

/* 后台线程 */
void cc_ac_run(cc_ac *ac, int kind, cc_req req, const char *a, const char *b, int code, uint64_t sess,
               cc_net_cancel *cancel);

/* ---- 纯函数（任意线程；不合法返回 NULL） ---- */
/* PATCH 请求体：nickname / signature 为 NULL 表示不改；两个都 NULL 不合法。昵称去空白后 1–50 字符；简介去空白后
 * ≤70 字符（可为空 = 清空）。 */
char *cc_ac_profile_body(const char *nickname, const char *signature);
/* 改密码请求体（新密码 6–128 字节，不能与旧密码相同，旧密码非空）；调用方用完清零释放 */
char *cc_ac_password_body(const char *old_password, const char *new_password);
/* 反馈输入规范化：{"content","contact"|null,"category"|null,"screenshots":[路径],"log":路径|null,"client_info":{…}}。
 * client_info_json 可为 NULL；只保留白名单字段（字符串、≤128 字符），app_version / platform 缺省用 defaults。 */
char *cc_ac_feedback_in(const char *content, const char *contact, const char *category, const char *const *shots,
                        size_t n_shots, const char *log_path, const char *client_info_json, const char *app_version,
                        const char *platform);
/* 诊断日志的 Content-Type（按扩展名：.txt/.log → text/plain，.json，.zip，.gz → application/gzip）；不认识返回 NULL */
const char *cc_ac_log_mime(const char *path);

#endif
