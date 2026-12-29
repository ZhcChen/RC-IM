/* bridge：群管理（022 T041 界面）。规则与 JSON 合同见 chatly_core.h 的“群管理（T041）”一节与 src/groups.h。
 *
 * - 数据来源：bridge_source.groups（真实核心 bridge_group_core_ops，假核心 fake_groups.c）；为 NULL 时群管理入口不显示。
 * - 核心缓存的两张表：我的群、收到的群邀请。变了核心推 CC_EV_MY_GROUPS / CC_EV_GROUP_INVITATIONS（req 0），bridge 在下一次
 *   bridge_sync 里重取并转换成视图模型（替换下来的 JSON 文档与数组延迟到再下一次 bridge_sync 释放，本帧拿到的指针在帧末
 *   绘制时仍有效）。
 * - 某个群的管理页数据（群规、日志、禁言名单、邀请审核、入群申请、邀请链接）核心不缓存：bridge_gr_room 选定一个群后按需
 *   加载，结果只在 bridge 内存；换群、换账号清掉；对应的写操作成功后自动重取该表。
 * - 命令：每个请求号恰好一个结果，经 bridge_groups_take_result 取；同一对象（群、成员、申请、链接…）同时只一个在途
 *   （bridge_gr_busy），在途时不重复提交。结果不确定（断线、超时）时重取相关列表并标出 uncertain。
 * - CC_EV_GROUP_REMOVED（本人已不在某群；可能重复到达）：排进“已离开”队列（同一群 30 秒内只排一次），界面经
 *   bridge_group_take_removed 取，关掉该群的管理页 / 会话；bridge 清掉该群的管理页数据。
 * - 换账号 / 退出（bridge_account_reset）：视图、在途记录、没取走的结果与“已离开”队列全部丢掉。
 * 只在界面线程调用。 */
#ifndef CHATLY_BRIDGE_GROUPS_H
#define CHATLY_BRIDGE_GROUPS_H

#include "bridge.h"

/* ---- 数据来源（签名同 chatly_core.h 的 cc_my_groups_* / cc_group_*，core 参数换成 void *）。任何一项为 NULL 时对应功能不可用 ---- */
struct bridge_group_ops {
    cc_req (*my_groups_load)(void *core);
    int (*my_groups_get)(void *core, char *buf, size_t cap);
    cc_req (*create)(void *core, const cc_group_create_in *in);
    cc_req (*update)(void *core, const char *room_id, const char *name, const char *description);
    cc_req (*avatar_set)(void *core, const char *room_id, const char *path);
    cc_req (*announcement_set)(void *core, const char *room_id, const char *content);
    cc_req (*rules_load)(void *core, const char *room_id);
    cc_req (*rule_save)(void *core, const char *room_id, const char *rule_id, const char *title, const char *content, int order_index,
                        int is_active);
    cc_req (*rule_delete)(void *core, const char *room_id, const char *rule_id);
    cc_req (*settings_set)(void *core, const char *room_id, const cc_group_settings_in *in);
    cc_req (*global_mute)(void *core, const char *room_id, bool enabled, int duration_minutes);
    cc_req (*logs_load)(void *core, const char *room_id, const char *cursor, int limit);
    cc_req (*transfer)(void *core, const char *room_id, const char *user_id);
    cc_req (*leave)(void *core, const char *room_id);
    cc_req (*dissolve)(void *core, const char *room_id);
    int (*policy_get)(void *core, const char *room_id, cc_group_policy *out);
    unsigned (*member_actions)(void *core, const char *room_id, const char *user_id);
    cc_req (*admin_set)(void *core, const char *room_id, const char *user_id, bool admin);
    cc_req (*member_remove)(void *core, const char *room_id, const char *user_id);
    cc_req (*member_mute)(void *core, const char *room_id, const char *user_id, int hours);
    cc_req (*mutes_load)(void *core, const char *room_id);
    cc_req (*members_add)(void *core, const char *room_id, const char *const *user_ids, size_t n);
    cc_req (*invite)(void *core, const char *room_id, const char *const *user_ids, size_t n, const char *message);
    cc_req (*approvals_load)(void *core, const char *room_id, const char *status);
    cc_req (*approval_review)(void *core, const char *room_id, const char *approval_id, bool approve, const char *reason);
    cc_req (*invitations_load)(void *core);
    int (*invitations_get)(void *core, char *buf, size_t cap);
    int (*invitations_pending)(void *core);
    cc_req (*invitation_respond)(void *core, const char *invitation_id, const char *room_id, bool accept);
    cc_req (*join_requests_load)(void *core, const char *room_id);
    cc_req (*join_request_review)(void *core, const char *room_id, const char *request_id, bool approve, const char *reason);
    cc_req (*join_apply)(void *core, const char *room_id, const char *message);
    cc_req (*join)(void *core, const char *room_id);
    cc_req (*links_load)(void *core, const char *room_id);
    cc_req (*link_create)(void *core, const char *room_id, int64_t expires_in_seconds, int max_uses, bool require_review);
    cc_req (*link_reset)(void *core, const char *room_id, const char *link_id);
    cc_req (*link_delete)(void *core, const char *room_id, const char *link_id);
    cc_req (*link_preview)(void *core, const char *text);
    cc_req (*link_join)(void *core, const char *text);
    /* 后台开关 group_member_profile_admin_only（GET /settings/general）：1 开、0 关、-1 还不知道（按关）；NULL 按关 */
    int (*profile_admin_only)(void *core);
    /* 封禁成员（D15）：移出并禁止再加入；reason 可为 NULL，days 0 永久 */
    cc_req (*member_ban)(void *core, const char *room_id, const char *user_id, const char *reason, int duration_days);
    /* 解除封禁、封禁名单（D15，群主 / 管理员）：名单按游标分页，签名同 logs_load */
    cc_req (*member_unban)(void *core, const char *room_id, const char *user_id);
    cc_req (*bans_load)(void *core, const char *room_id, const char *cursor, int limit);
};
/* 真实核心的回调表（bridge_source_from_core 填进 bridge_source.groups） */
extern const bridge_group_ops bridge_group_core_ops;

/* ---- 文本上限（同核心；去首尾 Unicode 空白后按码点计数，超过时界面提示、bridge 不受理，不截断） ---- */
#define BRIDGE_GROUP_NAME_MAX 64
#define BRIDGE_GROUP_DESC_MAX 255
#define BRIDGE_GROUP_ANN_MAX 500
#define BRIDGE_GROUP_RULE_TITLE_MAX 200
#define BRIDGE_GROUP_NOTE_MAX 200      /* 邀请留言、审核理由、入群申请留言 */
#define BRIDGE_GROUP_PICK_MAX 199      /* 建群 / 拉人 / 邀请一次最多选的人数 */
#define BRIDGE_GROUP_LINK_HOST "https://www.imchatly.com/g/"
int bridge_group_text_chars(const char *s);   /* 去首尾空白后的码点数 */

/* ---- 视图模型（字符串指向 bridge 持有的 JSON 文档；NULL 没有） ---- */
typedef struct {
    const char *room_id, *name, *description;
    int member_count;
    bool favorited;
    int my_role;                /* BRIDGE_ROLE_*（群资料没加载过为 UNKNOWN） */
    int av;                     /* 头像渐变 1..7（按 room_id 推导，同会话列表） */
} vm_group;
typedef struct {
    int state;                  /* VM_LOAD_* */
    bool truncated;             /* 超过核心上限（2000）只留了前一部分（界面提示） */
    const vm_group *items;      /* 核心顺序：收藏的在前，其余按更新时间倒序 */
    int count;
} vm_groups;
typedef struct {
    const char *id, *room_id, *room_name, *inviter_id, *inviter_name, *message;
    int64_t invited_ms, expires_ms;   /* 0 不知道 */
    int av;
} vm_ginvite;
typedef struct {
    int state;
    bool truncated;
    const vm_ginvite *items;
    int count;
} vm_ginvites;

/* 管理页的列表（bridge_gr_room 选定的群） */
enum { BGR_L_RULES, BGR_L_LOGS, BGR_L_MUTES, BGR_L_APPROVALS, BGR_L_JOINREQS, BGR_L_LINKS, BGR_L_BANS, BGR_L_N };
typedef struct { const char *id, *title, *content; bool active; int order; } vm_grule;
typedef struct { const char *id, *operator_id, *target_id, *type; int64_t at_ms; } vm_glog;
typedef struct { const char *user_id; int64_t until_ms; bool forever; } vm_gmute;
/* 封禁名单一行：name 为昵称（没有用用户名，都没有为 NULL），by_name 为操作者；expires_ms 0 = 永久 */
typedef struct { const char *user_id, *name, *reason, *by_name; int64_t at_ms, expires_ms; bool forever; } vm_gban;
/* 邀请审核（approvals）与入群申请（join requests）共用：who 为被邀请人 / 申请人，by 为邀请人（申请为 NULL） */
enum { VM_GREQ_PENDING, VM_GREQ_APPROVED, VM_GREQ_REJECTED, VM_GREQ_OTHER };
typedef struct { const char *id, *who, *who_name, *by, *by_name, *message; int status; int64_t at_ms; } vm_greq;
enum { VM_GLINK_ACTIVE, VM_GLINK_REVOKED, VM_GLINK_EXPIRED, VM_GLINK_FULL, VM_GLINK_OTHER };
typedef struct {
    const char *id, *code;
    char url[96];               /* BRIDGE_GROUP_LINK_HOST + code */
    int64_t expires_ms;         /* 0 不过期 */
    int max_uses, used;         /* max_uses 0 不限 */
    bool require_review;
    int status;                 /* VM_GLINK_* */
} vm_glink;
typedef struct {
    int state;                  /* VM_LOAD_*（NONE：还没加载 / 换了群） */
    bool has_more;              /* 日志、封禁名单：还有下一页 */
    bool more_failed;           /* 日志、封禁名单：最近一次“下一页”失败了（再次 bridge_gr_list_load(more) 时清掉） */
    int total;                  /* 封禁名单：服务端给的总数（不知道为 0） */
    int count;
    const vm_grule *rules;
    const vm_glog *logs;
    const vm_gmute *mutes;
    const vm_gban *bans;
    const vm_greq *reqs;
    const vm_glink *links;
    int max_links;              /* 邀请链接：有效链接上限（不知道为 0） */
} vm_glist;

/* 加群预览（扫码 / 链接 / 邀请码） */
enum { VM_GJ_JOINABLE, VM_GJ_REVIEW, VM_GJ_PENDING, VM_GJ_APPROVED, VM_GJ_MEMBER, VM_GJ_BANNED, VM_GJ_DISSOLVED, VM_GJ_REVOKED,
       VM_GJ_EXPIRED, VM_GJ_FULL, VM_GJ_UNKNOWN };
typedef struct {
    int state;                  /* VM_LOAD_*（NONE：没查过；FAILED：见 fail / http_status / code） */
    int fail, http_status, code;
    char code_text[32];         /* 邀请码 */
    int jstate;                 /* VM_GJ_* */
    const char *room_id, *name;
    int member_count;
    int av;
} vm_gpreview;

bool bridge_groups_supported(const bridge *b);
/* 进入主界面后每帧调用：本账号还没取过群邀请时取一次（决定待处理角标） */
void bridge_groups_ensure(bridge *b);
void bridge_my_groups_reload(bridge *b);
void bridge_group_invitations_reload(bridge *b);
const vm_groups *bridge_my_groups(const bridge *b);           /* 非 NULL */
const vm_ginvites *bridge_group_invitations(const bridge *b);
int bridge_group_invitations_pending(const bridge *b);        /* 不知道为 0 */
const vm_group *bridge_my_group_find(const bridge *b, const char *room_id);
/* 群名搜索：q 去首尾空白后为空恒真；否则群名包含 q（不分大小写） */
bool bridge_group_match(const vm_group *g, const char *q);

/* 本人在某群的权限（cc_group_policy_get）：群资料没加载时返回 false 并请求加载（界面按无权限处理） */
bool bridge_group_policy(bridge *b, const char *room_id, cc_group_policy *out);
/* 本人对某成员能做的操作（CC_GROUP_ACT_*；群资料没加载为 0） */
unsigned bridge_group_member_actions(bridge *b, const char *room_id, const char *user_id);

/* 能否给群成员发私聊（服务端 POST /friends/{id}/chat 不要求好友）：不是自己，群主 / 管理员对任何成员可以；
 * 普通成员仅当群设置已知且 member_can_contact_admins 开、对方是群主 / 管理员（target_role 为 BRIDGE_ROLE_*）；群资料没加载按否 */
bool bridge_group_can_message_member(bridge *b, const char *room_id, const char *user_id, int target_role);
/* 资料卡“发消息”按钮：好友恒显示；非好友只在群成员入口且上面的群权限允许时显示 */
bool bridge_profile_show_message(bool is_friend, bool group_can_message);

/* 管理页：选定群（换群时清掉上一个群的列表）；NULL 清空 */
void bridge_gr_room(bridge *b, const char *room_id);
const char *bridge_gr_current(const bridge *b);
/* 加载某个列表（在途时不重复）；日志与封禁名单 more 为 true 时取下一页（追加） */
void bridge_gr_list_load(bridge *b, int which, bool more);
const vm_glist *bridge_gr_list(const bridge *b, int which);
/* 禁言名单里这个成员：返回 true 并写到期（0 永久） */
bool bridge_gr_muted(const bridge *b, const char *user_id, int64_t *until_ms);

/* 预览 / 加入（text 为链接或邀请码）：bridge_group_preview 解析失败返回 false（界面提示“不是有效的邀请链接”） */
bool bridge_group_preview(bridge *b, const char *text);
const vm_gpreview *bridge_group_preview_result(const bridge *b);
void bridge_group_preview_clear(bridge *b);

/* ---- 命令：不受理（来源不支持、参数或文本不合法、同一对象已在途、正在退出）返回 false。name 为提示里用的显示名 ---- */
bool bridge_group_create(bridge *b, const char *name, const char *description, const char *const *member_ids, int n,
                         const char *avatar_path);
bool bridge_group_update(bridge *b, const char *room_id, const char *name, const char *description);
bool bridge_group_avatar(bridge *b, const char *room_id, const char *path);
bool bridge_group_announce(bridge *b, const char *room_id, const char *content);   /* NULL 删除 */
bool bridge_group_rule_save(bridge *b, const char *room_id, const char *rule_id, const char *title, const char *content);
bool bridge_group_rule_delete(bridge *b, const char *room_id, const char *rule_id);
bool bridge_group_settings(bridge *b, const char *room_id, const cc_group_settings_in *in);
bool bridge_group_mute_all(bridge *b, const char *room_id, bool enabled);
bool bridge_group_transfer(bridge *b, const char *room_id, const char *user_id, const char *name);
bool bridge_group_leave(bridge *b, const char *room_id, const char *name);
bool bridge_group_dissolve(bridge *b, const char *room_id, const char *name);
bool bridge_group_admin(bridge *b, const char *room_id, const char *user_id, bool admin, const char *name);
bool bridge_group_remove(bridge *b, const char *room_id, const char *user_id, const char *name);
/* 封禁成员并移出群（群主 / 管理员对普通成员；永久、不带理由）：key 为 user_id */
bool bridge_group_ban(bridge *b, const char *room_id, const char *user_id, const char *name);
/* 解除封禁（D15；群主 / 管理员）：成功后从已加载的封禁名单里去掉该行；服务端说不在名单（404）按已解除处理（结果为 OK） */
bool bridge_group_unban(bridge *b, const char *room_id, const char *user_id, const char *name);
bool bridge_group_mute(bridge *b, const char *room_id, const char *user_id, int hours, const char *name);   /* CC_GROUP_UNMUTE 解禁 */
/* 拉人或邀请：policy.can_manage 时拉人（members_add），否则邀请（message 可为 NULL） */
bool bridge_group_add_members(bridge *b, const char *room_id, const char *const *user_ids, int n, const char *message);
bool bridge_group_review(bridge *b, int which, const char *room_id, const char *id, bool approve, const char *reason);   /* which：APPROVALS / JOINREQS */
bool bridge_group_invitation_respond(bridge *b, const char *invitation_id, const char *room_id, bool accept, const char *name);
bool bridge_group_join_apply(bridge *b, const char *room_id, const char *message);
bool bridge_group_join(bridge *b, const char *room_id);
bool bridge_group_link_join(bridge *b, const char *text);
bool bridge_group_link_create(bridge *b, const char *room_id, int64_t expires_in_seconds, int max_uses, bool require_review);
bool bridge_group_link_reset(bridge *b, const char *room_id, const char *link_id);
bool bridge_group_link_delete(bridge *b, const char *room_id, const char *link_id);
/* ---- 群成员显示名（后台开关“群成员资料仅群主 / 管理员可见”，同 iOS GroupPolicy.senderDisplayName） ----
 * 开关打开时服务端仍在消息里下发 sender_username（可能是手机号），由客户端收口：在群里（room_id 是群会话）、对方不是本人、
 * 不是好友，且本人与对方都不是群主 / 管理员（角色不知道按普通成员）时受限：只用昵称，没有昵称用占位“用户 <ID 后 8 位>”，
 * 不回落用户名。不受限：昵称 > 用户名 > 占位。room_id 为 NULL 或不是群时不受限。
 * target_role 为 BRIDGE_ROLE_*，不知道传 BRIDGE_ROLE_UNKNOWN（当前会话的成员已加载时从成员表补）。
 * 返回值：nickname / username 原指针，或 bridge 内部的占位串（到换账号前有效）；user_id 为空且无名字时返回 ""。 */
bool bridge_member_profile_admin_only(const bridge *b);
const char *bridge_member_display_name(const bridge *b, const char *room_id, const char *user_id, const char *nickname,
                                       const char *username, int target_role);
/* 同上，角色按当前会话成员表推（通知标题、会话列表末条发送者等用） */
const char *bridge_display_name(const bridge *b, const char *room_id, const char *user_id, const char *nickname, const char *username);

/* 在途：对象 key（room_id、user_id、申请 / 链接 / 规则 id，新规则为 "new"）有命令在途；群级命令（改资料、头像、公告、设置、拉人等）也算 room_id 在途 */
bool bridge_gr_busy(const bridge *b, const char *key);
bool bridge_gr_op_running(const bridge *b, int op);

enum { BGR_OP_CREATE = 1, BGR_OP_UPDATE, BGR_OP_AVATAR, BGR_OP_ANNOUNCE, BGR_OP_ANN_DELETE, BGR_OP_RULE_SAVE, BGR_OP_RULE_DELETE,
       BGR_OP_SETTINGS, BGR_OP_MUTE_ALL, BGR_OP_TRANSFER, BGR_OP_LEAVE, BGR_OP_DISSOLVE, BGR_OP_ADMIN, BGR_OP_UNADMIN, BGR_OP_REMOVE,
       BGR_OP_MUTE, BGR_OP_UNMUTE, BGR_OP_ADD, BGR_OP_INVITE, BGR_OP_REVIEW, BGR_OP_INV_ACCEPT, BGR_OP_INV_DECLINE, BGR_OP_JOIN_APPLY,
       BGR_OP_JOIN, BGR_OP_LINK_JOIN, BGR_OP_LINK_CREATE, BGR_OP_LINK_RESET, BGR_OP_LINK_DELETE, BGR_OP_BAN, BGR_OP_UNBAN };
typedef struct {
    int op;                    /* BGR_OP_* */
    cc_req req;
    int status;                /* BRIDGE_RES_OK / FAILED / CANCELLED */
    int fail;                  /* CC_FAIL_* */
    int http_status, code;
    char server_message[256];
    char stage[16];            /* 头像：失败阶段（prepare / sign / upload / commit）；建群头像失败也写这里 */
    bool uncertain;            /* 结果不确定（断线、超时）：已触发重取 */
    bool partial;              /* 建群成功但头像没传上；加人有被跳过 / 被拒的 */
    bool pending_review;       /* 经链接加入：提交了申请（等审核）；邀请：进了审核 */
    int count;                 /* 加人 / 邀请：成功的人数 */
    int readded_count;         /* 加人：其中曾被 remove_member 移出的人数（仅提示） */
    char key[257];             /* 对象 */
    char room[257];            /* 所属群（建群 / 加入：新群） */
    char name[128];
} bridge_gr_result;
bool bridge_groups_take_result(bridge *b, bridge_gr_result *out);
/* 结果 → 提示（现有文案键）；不需要提示（取消）写空串并返回 false */
bool bridge_gr_notice(const bridge_gr_result *r, char *out, size_t cap);

/* 本人已不在某群（CC_EV_GROUP_REMOVED，同一群 30 秒内只给一次）：reason 0 退出、1 解散、2 被移出 */
enum { BGR_GONE_LEFT, BGR_GONE_DISSOLVED, BGR_GONE_KICKED };
bool bridge_group_take_removed(bridge *b, char *room_id, size_t cap, int *reason);

#endif
