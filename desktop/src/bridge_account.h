/* bridge：账号页（022 T050）：本人资料与头像、改密码、登录设备、登录记录、删除账号、反馈、用户协议。规则与 JSON 合同见
 * chatly_core.h “账号页”一节与 cc_agreement_load。
 *
 * - 数据来源：bridge_source.account（真实核心 bridge_acct_core_ops，假核心 fake_account.c）；为 NULL 时这些入口不显示。
 * - 列表（设备、登录记录、协议、本人资料）由 bridge 加载并转换成下面的视图模型（字符串复制进结构，不引用 JSON 文档）；
 *   命令（改资料、换头像、改密码、下线设备、下线其他设备、删除账号、提交反馈）每个请求号恰好一个结果，经 bridge_acct_take_result 取；
 *   同类命令同时只一个在途（bridge_acct_busy），在途时不重复提交。
 * - 删除账号：先 DONE，随后核心推 CC_EV_SESSION_ENDED（router 回登录页并提示）。
 * - 换账号 / 退出（bridge_account_reset）：缓存视图、在途记录与没取走的结果全部丢掉。
 * 只在界面线程调用。 */
#ifndef CHATLY_BRIDGE_ACCOUNT_H
#define CHATLY_BRIDGE_ACCOUNT_H

#include "bridge.h"

struct bridge_acct_ops {
    cc_req (*me_load)(void *core, const char *user_id);                  /* cc_user_profile_load（本人） */
    int (*me_get)(void *core, const char *user_id, char *buf, size_t cap);
    cc_req (*profile_update)(void *core, const char *nickname, const char *signature);
    cc_req (*avatar_set)(void *core, const char *path);
    cc_req (*password_change)(void *core, const char *old_password, const char *new_password);
    cc_req (*devices_load)(void *core);
    cc_req (*device_revoke)(void *core, const char *device_id);
    cc_req (*devices_revoke_others)(void *core);
    cc_req (*history_load)(void *core, int offset, int limit);
    cc_req (*account_delete)(void *core);
    cc_req (*feedback_submit)(void *core, const cc_feedback *in);
    cc_req (*agreement_load)(void *core);
};
extern const bridge_acct_ops bridge_acct_core_ops;

#define BACCT_DEVICES_MAX 100
#define BACCT_HISTORY_MAX 500
#define BACCT_HISTORY_PAGE 20
typedef struct {
    char id[64], name[128], platform[32];
    int64_t last_seen_ms;          /* 0 不知道 */
    bool current, revoked;
} vm_device;
typedef struct {
    int state;                     /* VM_LOAD_* */
    const vm_device *items;        /* 本机在前，其余按服务端顺序；已撤销的不在列表里 */
    int count;
} vm_devices;
typedef struct {
    char id[64], method[32], ip[64], device[128], platform[32], failure[96];
    int64_t login_ms;
    bool success;
} vm_login;
typedef struct {
    int state;                     /* VM_LOAD_*（首页） */
    bool more_loading, more_failed, has_more;
    const vm_login *items;
    int count;
    int failures;                  /* 已加载记录里失败的条数 */
} vm_history;
typedef struct {
    int state;                     /* VM_LOAD_* */
    const char *title;             /* NULL 没有 */
    const char *text;              /* 正文（HTML 已转成纯文本段落） */
    bool configured;               /* 服务端没有配置或是占位文字时为 false */
} vm_agreement;
typedef struct {
    int state;                     /* VM_LOAD_* */
    char nickname[256], signature[256], username[128];
    char avatar_url[1024], avatar_key[512];
    vm_avsrc avs;
} vm_me;

bool bridge_acct_supported(const bridge *b);
const vm_me *bridge_acct_me(const bridge *b);
void bridge_acct_me_load(bridge *b);                       /* 打开资料页时：未在途、未就绪则拉 */
const vm_devices *bridge_acct_devices(const bridge *b);
void bridge_acct_devices_load(bridge *b);                  /* 重新加载（在途不重复） */
const vm_history *bridge_acct_history(const bridge *b);
void bridge_acct_history_load(bridge *b, bool more);       /* more 为 false 重头拉，true 加载下一页 */
const vm_agreement *bridge_acct_agreement(const bridge *b);
void bridge_acct_agreement_load(bridge *b);                // 未就绪且未在途时拉（失败后不自动重试）
void bridge_acct_agreement_retry(bridge *b);               // 失败后重试

/* 命令：不受理（来源不支持、参数不合法、同类在途、正在退出）返回 false */
#define BACCT_NICK_MAX 50
#define BACCT_SIG_MAX 70
#define BACCT_PASSWORD_MIN 6
#define BACCT_FEEDBACK_MAX 2000
#define BACCT_SHOTS_MAX 4
bool bridge_acct_profile_save(bridge *b, const char *nickname, const char *signature);
/* path 是调用方交出的临时文件（裁剪后的头像）：操作结束（成功、失败、取消、退出登录）或不受理时由 bridge 删除 */
bool bridge_acct_avatar_set(bridge *b, const char *path);
bool bridge_acct_password_change(bridge *b, const char *old_password, const char *new_password);
bool bridge_acct_device_revoke(bridge *b, const char *device_id);
bool bridge_acct_devices_revoke_others(bridge *b);
bool bridge_acct_account_delete(bridge *b);
/* 反馈：category 为 NULL / experience / feature / performance / other；log_path 可为 NULL，非 NULL 时是调用方交出的临时 zip，
 * 与 bridge_acct_avatar_set 的 path 同样由 bridge 用完即删（截图 shots 是用户自己的文件，不删） */
bool bridge_acct_feedback(bridge *b, const char *content, const char *contact, const char *category, const char *const *shots, int nshots,
                          const char *log_path, const char *client_info_json);
enum { BACCT_OP_PROFILE = 1, BACCT_OP_AVATAR, BACCT_OP_PASSWORD, BACCT_OP_REVOKE, BACCT_OP_REVOKE_OTHERS, BACCT_OP_DELETE, BACCT_OP_FEEDBACK };
bool bridge_acct_busy(const bridge *b, int op);
bool bridge_acct_device_busy(const bridge *b, const char *device_id);
typedef struct {
    int op;
    int status;                    /* BRIDGE_RES_OK / FAILED / CANCELLED */
    int fail, http_status, code;
    char server_message[256];
    char key[64];                  /* REVOKE：device_id */
    int revoked, failed;           /* REVOKE_OTHERS */
    char stage[16];                /* 反馈 / 头像上传阶段 */
} bridge_acct_result;
bool bridge_acct_take_result(bridge *b, bridge_acct_result *out);
/* 结果 → 提示文案（现有 meFailure* 与账号页文案）；不需要提示写空串并返回 false */
bool bridge_acct_notice(const bridge_acct_result *r, char *out, size_t cap);

/* HTML → 纯文本（用户协议）：块级标签（p / div / br / li / h1-6 / tr）换行，li 前加“• ”，其余标签去掉，常见实体还原，
 * script / style 内容丢弃，多个空行合并为一个空行，首尾空白去掉。返回写入长度（放不下按 UTF-8 边界截断） */
size_t bridge_html_to_text(const char *html, char *out, size_t cap);

#endif
