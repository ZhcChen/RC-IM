/* bridge：好友、申请、黑名单、我的二维码、举报（022 T040 界面）。规则与 JSON 合同见 chatly_core.h 的 T040 一节。
 *
 * - 数据来源：bridge_source.friends（真实核心 bridge_friend_core_ops，假核心 fake_friends.c）；为 NULL 时联系人入口不显示。
 * - 缓存在核心：好友列表、申请、黑名单、我的二维码变了核心推 CC_EV_FRIENDS / FRIEND_REQUESTS / BLOCKED / MY_QR（req 0），
 *   bridge 在下一次 bridge_sync 里重取并转换成下面的视图模型（替换下来的 JSON 文档与数组延迟到再下一次 bridge_sync 释放，
 *   本帧拿到的指针在帧末绘制时仍有效）。
 * - 命令（发申请、接受 / 拒绝 / 撤回、备注、删除、私聊、拉黑 / 解除、二维码重置、举报）：每个请求号恰好一个结果，经
 *   bridge_friends_take_result 取；同一对象（用户 / 申请）同时只一个在途（bridge_friend_busy），在途时不重复提交。
 *   结果不确定（断线、超时）时自动重取相关列表（提示“已刷新最新状态”）。
 * - 换账号 / 退出（bridge_account_reset）：缓存视图、在途记录与没取走的结果全部丢掉（核心换会话时已以 cancelled 结束在途的）。
 * 只在界面线程调用。 */
#ifndef CHATLY_BRIDGE_FRIENDS_H
#define CHATLY_BRIDGE_FRIENDS_H

#include "bridge.h"

/* ---- 数据来源（签名同 chatly_core.h 的 cc_friends_* / cc_user_search / cc_friend_* / cc_blocked_* / cc_my_qr_* /
 * cc_report_submit，core 参数换成 void *）。任何一项为 NULL 时对应功能不可用 ---- */
struct bridge_friend_ops {
    cc_req (*friends_load)(void *core);
    int (*friends_get)(void *core, char *buf, size_t cap);
    cc_req (*user_search)(void *core, const char *keyword, int limit);
    cc_req (*requests_load)(void *core);
    int (*requests_get)(void *core, char *buf, size_t cap);
    int (*requests_pending)(void *core);
    cc_req (*request_send)(void *core, const char *user_id, const char *message);
    cc_req (*request_respond)(void *core, const char *request_id, bool accept);
    cc_req (*request_withdraw)(void *core, const char *request_id);
    cc_req (*remark_set)(void *core, const char *user_id, const char *remark);
    cc_req (*friend_delete)(void *core, const char *user_id);
    cc_req (*friend_chat)(void *core, const char *user_id);
    cc_req (*blocked_load)(void *core);
    int (*blocked_get)(void *core, char *buf, size_t cap);
    cc_req (*user_block)(void *core, const char *user_id, bool block);
    cc_req (*my_qr_load)(void *core, bool reset);
    int (*my_qr_get)(void *core, char *buf, size_t cap);
    cc_req (*report_submit)(void *core, const cc_report_in *in);
    cc_req (*qr_card_load)(void *core, const char *token);   /* 名片链接导入 */
    /* 通用设置 friend_request_withdraw_enabled：1 允许、0 禁止、-1 未拉到；NULL 时假核心默认允许 */
    int (*withdraw_enabled)(void *core);
};
/* 真实核心的回调表（bridge_source_from_core 填进 bridge_source.friends） */
extern const bridge_friend_ops bridge_friend_core_ops;

/* ---- 视图模型（字符串指向 bridge 持有的 JSON 文档；NULL 没有） ---- */
typedef struct {
    const char *user_id, *username, *nickname, *remark, *signature;
    const char *display_name;   /* 备注 > 昵称 > 用户名（核心给出；搜索结果同） */
    bool account_deleted;
    int av;                     /* 头像渐变 1..7（按 user_id 推导） */
    vm_avsrc avs;               /* 头像图片来源（avatar_object_key / avatar_url；都没有时 kind 为 0，回落首字母） */
} vm_user;
typedef struct {
    int state;                  /* VM_LOAD_*（有本机缓存时先 READY，服务端结果到了再替换） */
    bool truncated;             /* 超过核心上限只留了前一部分（界面提示） */
    const vm_user *items;       /* 按显示名排序（不分大小写） */
    int count;
} vm_friends;
enum { VM_FREQ_PENDING, VM_FREQ_ACCEPTED, VM_FREQ_DECLINED, VM_FREQ_WITHDRAWN, VM_FREQ_OTHER };
typedef struct {
    const char *id, *message;
    int status;                 /* VM_FREQ_* */
    int64_t created_ms;
    int64_t responded_ms;       /* 处理时间（已接受/已拒绝/已撤回；0 为未知） */
    bool is_incoming;
    vm_user user;               /* 对方 */
} vm_freq;
typedef struct {
    int state;                  /* VM_LOAD_* */
    bool truncated;             /* 某个方向超过核心上限只留了前一部分（界面提示） */
    const vm_freq *incoming, *outgoing, *history;
    int nin, nout, nhist;
} vm_freqs;
typedef struct {
    int state;
    bool truncated;
    const vm_user *items;       /* 最近拉黑的在前 */
    const int64_t *blocked_ms;  /* 与 items 一一对应，0 不知道 */
    int count;
} vm_blocked;
#define BRIDGE_CARD_LINK_MAX 500   /* 名片链接去首尾空白后的字节数上限，须小于添加好友页输入框与重试缓冲（2×BRIDGE_SEARCH_MAX） */
#define BRIDGE_SEARCH_MAX 256   /* 搜索关键字去首尾空白后的字节数上限（同核心 cc_user_search） */
typedef struct {
    int state;                  /* VM_LOAD_*；NONE 还没搜过 */
    char keyword[BRIDGE_SEARCH_MAX + 1];   /* 去首尾空白后的关键字 */
    const vm_user *items;
    const signed char *is_friend;   /* 与 items 一一对应：1 / 0 / -1 不知道 */
    int count;
} vm_search;
typedef struct {
    int state;                  /* VM_LOAD_* */
    const char *content;        /* 要编码进二维码的文本（qr_content） */
    const char *url;            /* 分享链接，可为 NULL */
} vm_my_qr;

/* 来源支持好友功能（联系人入口是否显示） */
bool bridge_friends_supported(const bridge *b);
/* 进入主界面后每帧调用：本账号还没取过好友列表与申请时各取一次（申请决定待处理角标） */
void bridge_friends_ensure(bridge *b);
/* 重新加载（联系人 / 申请 / 黑名单弹窗打开时、失败后“重试”）；在途时不重复 */
void bridge_friends_reload(bridge *b);
void bridge_friend_requests_reload(bridge *b);
void bridge_blocked_reload(bridge *b);
const vm_friends *bridge_friends(const bridge *b);   /* 非 NULL */
const vm_freqs *bridge_friend_requests(const bridge *b);
const vm_blocked *bridge_blocked_users(const bridge *b);
/* 收到的待处理申请数：核心记的（WS 推来或加载结果），不知道时按已加载的收到表；都没有为 0 */
int bridge_friend_requests_pending(const bridge *b);
/* 好友里的这个用户（不是好友或列表没有为 NULL） */
const vm_user *bridge_friend_find(const bridge *b, const char *user_id);
/* 黑名单状态：1 在、0 不在、-1 黑名单没加载 */
int bridge_user_blocked(const bridge *b, const char *user_id);
/* 联系人搜索：q 去首尾 Unicode 空白后为空恒真；否则显示名、备注、昵称、用户名任一包含 q（不分大小写，bridge_fold_cp） */
bool bridge_user_match(const vm_user *u, const char *q);

/* 搜索用户（添加好友）：关键字去首尾空白后为空或超过 BRIDGE_SEARCH_MAX 字节返回 false（不截断后去搜）；
 * 新的搜索替换旧的（旧请求的结果作废） */
bool bridge_user_search(bridge *b, const char *keyword);
const vm_search *bridge_user_search_result(const bridge *b);
void bridge_user_search_clear(bridge *b);
bool bridge_qr_token_parse(const char *text, char *tok, size_t cap);   /* 名片链接 → 令牌 */
bool bridge_user_search_card(bridge *b, const char *text);             /* 按名片链接查，结果当一项搜索结果 */

/* 备注：去首尾空白后的字符数（码点）；超过 BRIDGE_REMARK_MAX 时 bridge_friend_remark 不提交（界面提示，不静默截断） */
#define BRIDGE_REMARK_MAX 24
int bridge_remark_chars(const char *remark);
/* 好友申请验证消息、举报说明：去首尾空白后的字符数上限（同 iOS requestMessageLimit / ReportController.detailLimit）；
 * 超过时界面提示、不提交（bridge 也不受理） */
#define BRIDGE_REQUEST_MSG_MAX 80
#define BRIDGE_REPORT_DETAIL_MAX 500
/* 头像渐变 1..7（同 vm_user.av，按 id 推导） */
int bridge_user_av(const char *user_id);
/* 按 UTF-8 字符边界复制（放不下时截在完整字符处，不留半个字符） */
void bridge_copy_utf8(char *out, size_t cap, const char *s);

/* 命令：不受理（来源不支持、参数不合法、同一对象已在途、正在退出）返回 false。name 为提示里用的显示名（可为 NULL） */
bool bridge_friend_request(bridge *b, const char *user_id, const char *message, const char *name);
bool bridge_friend_respond(bridge *b, const char *request_id, bool accept, const char *name);
/* 后台是否允许撤回已发出的好友申请（关闭或尚未拉到通用设置时返回 false，界面直接隐藏撤回按钮） */
bool bridge_friend_withdraw_enabled(const bridge *b);
bool bridge_friend_withdraw(bridge *b, const char *request_id, const char *name);
bool bridge_friend_remark(bridge *b, const char *user_id, const char *remark, const char *name);
bool bridge_friend_delete(bridge *b, const char *user_id, const char *name);
bool bridge_friend_chat(bridge *b, const char *user_id);
bool bridge_user_block(bridge *b, const char *user_id, bool block, const char *name);
/* 我的二维码：取（已有缓存时不重复）/ 重置（作废旧码） */
void bridge_my_qr_load(bridge *b);
bool bridge_my_qr_reset(bridge *b);
const vm_my_qr *bridge_my_qr(const bridge *b);
/* 举报用户：reason 为 harassment | fraud | inappropriate_content | spam | illegal | other；detail 去首尾空白后不能为空；
 * 截图 0..BRIDGE_REPORT_SHOTS_MAX 张（没有截图时必须 include_recent）；room_id 为与对方的私聊（带最近消息时用，可为 NULL） */
#define BRIDGE_REPORT_SHOTS_MAX 4   /* 同核心 FR_REPORT_SHOTS_MAX（iOS screenshotLimit） */
/* 举报截图能否提交：按扩展名是图片（同核心 cc_at_mime_of 的 image 类：jpg jpeg png gif webp heic heif bmp tif tiff svg）。
 * 核心对其他扩展名整次拒收，界面选完先用它筛，指明第几张不行 */
bool bridge_report_shot_ok(const char *path);
#define BRIDGE_REPORT_SHOT_MAX_BYTES ((int64_t)10 << 20)   /* 每张截图（同核心 FR_REPORT_SHOT_MAX_BYTES） */
bool bridge_report_user(bridge *b, const char *user_id, const char *room_id, const char *reason, const char *detail,
                        const char *const *shots, int nshots, bool include_recent, const char *name);
/* 举报群聊（同上规则；room_id 既是举报对象也是带最近消息时取消息的会话） */
bool bridge_report_room(bridge *b, const char *room_id, const char *reason, const char *detail, const char *const *shots, int nshots,
                        bool include_recent, const char *name);
/* 在途：对象（user_id 或 request_id）有命令在途；举报在途 */
bool bridge_friend_busy(const bridge *b, const char *key);
bool bridge_report_busy(const bridge *b);
bool bridge_my_qr_busy(const bridge *b);

enum { BFR_OP_REQUEST = 1, BFR_OP_ACCEPT, BFR_OP_DECLINE, BFR_OP_WITHDRAW, BFR_OP_REMARK, BFR_OP_DELETE, BFR_OP_CHAT, BFR_OP_BLOCK,
       BFR_OP_UNBLOCK, BFR_OP_QR_RESET, BFR_OP_REPORT, BFR_OP_SEARCH };
typedef struct {
    int op;                    /* BFR_OP_* */
    cc_req req;
    int status;                /* BRIDGE_RES_OK / FAILED / CANCELLED */
    int fail;                  /* CC_FAIL_* */
    int http_status, code;
    char server_message[256];
    char stage[16];            /* 举报：截图阶段失败（prepare / sign / upload / commit），否则空串 */
    bool uncertain;            /* 结果不确定（断线、超时）：已触发重取 */
    bool remark_cleared;       /* 备注：清空了 */
    char key[257];             /* user_id / request_id */
    char name[128];
    char room[257];            /* 私聊：打开的会话 */
} bridge_fr_result;
bool bridge_friends_take_result(bridge *b, bridge_fr_result *out);
/* 结果 → 提示（现有文案键）；不需要提示（取消、私聊成功、搜索）写空串并返回 false */
bool bridge_fr_notice(const bridge_fr_result *r, char *out, size_t cap);

#endif
