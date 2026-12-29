/* bridge：服务端保存的用户设置（022 T050）：通知开关、隐私规则与例外名单、翻译、隐私政策。规则与 JSON 合同见 chatly_core.h
 * “用户设置”一节（cc_user_settings_* / cc_privacy_* / cc_user_notifications_reset）。
 *
 * - 数据来源：bridge_source.usersettings（真实核心 bridge_us_core_ops，假核心 fake_usersettings.c）；为 NULL 时这些设置不显示。
 * - 设置缓存在核心（乐观更新、失败逐字段回滚、别的设备改了自动合并），变化时推 CC_EV_USER_SETTINGS（req 0）；bridge 在下一次
 *   bridge_sync 重取并转换成 vm_usersettings。pending 位表示该字段的修改在途（界面显示“保存中”）。
 * - 老服务端（supported = 0）：界面隐藏对应项；还没加载过（supported = -1）也不显示这些开关。
 * - 命令失败（含回滚）经 bridge_us_take_result 取，界面给提示。
 * 只在界面线程调用。 */
#ifndef CHATLY_BRIDGE_USERSETTINGS_H
#define CHATLY_BRIDGE_USERSETTINGS_H

#include "bridge.h"

struct bridge_us_ops {
    cc_req (*load)(void *core);
    int (*get)(void *core, char *buf, size_t cap);
    cc_req (*patch)(void *core, const char *patch_json);
    cc_req (*notif_reset)(void *core);
    cc_req (*exc_load)(void *core, int rule);
    cc_req (*exc_set)(void *core, int rule, const char *always_json, const char *never_json);
    cc_req (*policy_load)(void *core, const char *lang);
    bool (*feature)(void *core, int feature);   /* cc_feature_enabled（CC_FEAT_*）；NULL 按已开通 */
};
extern const bridge_us_ops bridge_us_core_ops;

/* 字段位（vm_usersettings.pending） */
enum {
    BUS_F_LAST_SEEN = 1u << 0, BUS_F_PHONE = 1u << 1, BUS_F_FRIEND_REQ = 1u << 2, BUS_F_GROUP_INVITE = 1u << 3,
    BUS_F_DISCOVERABLE = 1u << 4, BUS_F_READ_RECEIPTS = 1u << 5, BUS_F_NOTIFY_PRIVATE = 1u << 6, BUS_F_NOTIFY_GROUP = 1u << 7,
    BUS_F_NOTIFY_PREVIEW = 1u << 8, BUS_F_LINK_PREVIEW = 1u << 9, BUS_F_TR_RECEIVE = 1u << 10, BUS_F_TR_KEEP = 1u << 11,
    BUS_F_TR_TARGET = 1u << 12, BUS_F_TR_SKIP = 1u << 13,
};
/* 可见性取值（同核心）：0 所有人 / 1 仅联系人 / 2 没有人 */
enum { BUS_VIS_EVERYONE = 0, BUS_VIS_CONTACTS = 1, BUS_VIS_NOBODY = 2 };
#define BUS_SKIP_MAX 20
typedef struct {
    int supported;                 /* 1 支持、0 老服务端不支持、-1 还没加载过（不显示） */
    int state;                     /* 最近一次拉取：VM_LOAD_*（NONE 没拉过） */
    int last_seen, phone, friend_req, group_invite;
    bool discoverable, read_receipts, notify_private, notify_group, notify_preview, link_preview, tr_receive, tr_keep;
    char tr_target[8];             /* "zh" / "en" / "es"，空串 = 跟随界面语言 */
    char tr_skip[BUS_SKIP_MAX][8];
    int n_skip;
    unsigned pending;              /* BUS_F_* */
} vm_usersettings;

/* 账号权益里某功能是否开通（CC_FEAT_*；来源没有该接口时按开通）。未拿到服务端权益时核心按未开通 */
bool bridge_us_feature(const bridge *b, int feature);
bool bridge_us_supported(const bridge *b);              /* 来源有这组接口（不代表服务端支持） */
void bridge_us_ensure(bridge *b);                       /* 本账号还没拉过时拉一次（打开相关设置页时每帧调用，在途不重复） */
void bridge_us_reload(bridge *b);                       /* 重新拉（失败后“重试”） */
const vm_usersettings *bridge_us(const bridge *b);      /* 非 NULL */
/* 修改一个或几个字段（patch_json 只含要改的键，见核心合同）；不受理（来源不支持、没加载、正在退出、参数不合法）返回 false */
bool bridge_us_patch(bridge *b, const char *patch_json);
bool bridge_us_patch_int(bridge *b, const char *key, int v);
bool bridge_us_patch_bool(bridge *b, const char *key, bool v);
bool bridge_us_patch_text(bridge *b, const char *key, const char *v);        /* v 为 NULL 写 null */
bool bridge_us_patch_skip(bridge *b, const char (*langs)[8], int n);          /* translate_skip_langs */
bool bridge_us_notif_reset(bridge *b);
bool bridge_us_notif_reset_busy(const bridge *b);

/* 隐私例外名单：rule 1 手机号可见、2 按手机号找到我、3 拉我进群 */
#define BUS_EXC_MAX 200
#define BUS_ID_LEN 40
typedef struct {
    int state;                     /* VM_LOAD_* */
    bool saving;                   /* 整体替换在途 */
    int n_always, n_never;
    char (*always)[BUS_ID_LEN];    /* 用户 ID；NULL 时 n 为 0 */
    char (*never)[BUS_ID_LEN];
} vm_us_exc;
const vm_us_exc *bridge_us_exc(const bridge *b, int rule);   /* rule 越界返回空表 */
void bridge_us_exc_load(bridge *b, int rule);                /* 未在途时拉 */
bool bridge_us_exc_save(bridge *b, int rule, const char (*always)[BUS_ID_LEN], int na, const char (*never)[BUS_ID_LEN], int nn);

/* 隐私政策（lang 为界面语言码前两位） */
typedef struct {
    int state;                     /* VM_LOAD_* */
    const char *title, *content, *updated_at;   /* 就绪时非 NULL（updated_at 可空） */
} vm_us_policy;
void bridge_us_policy_load(bridge *b, const char *lang);   /* 同语言已就绪或在途不重复；换语言重拉 */
void bridge_us_policy_retry(bridge *b, const char *lang);   /* 失败后重试 */
const vm_us_policy *bridge_us_policy(const bridge *b);

enum { BUS_OP_PATCH = 1, BUS_OP_NOTIF_RESET, BUS_OP_EXC_SAVE };
typedef struct {
    int op;
    int status;                    /* BRIDGE_RES_OK / FAILED / CANCELLED */
    int fail, http_status, code;
    int rule;                      /* EXC_SAVE：规则 */
    int rooms_reset;               /* NOTIF_RESET：恢复默认的会话数 */
    char server_message[256];
} bridge_us_result;
bool bridge_us_take_result(bridge *b, bridge_us_result *out);

/* 内部 */
#endif
