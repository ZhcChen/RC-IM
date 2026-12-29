/* 核心桥接（022 T087）：界面与业务核心之间唯一的接口。
 *
 * - 只读快照：每帧 bridge_sync 先比 views 代号，变了再分别比会话列表、当前会话时间线的代号，
 *   变了才 release 旧快照、acquire 新快照并转换成视图模型（vm.h）。代号不变时什么都不做。
 * - 只发命令：打开会话、发送、重发、回应、静音、通知开关都经 bridge 转给数据来源，界面不直接改数据；
 *   结果以新快照的形式在下一帧出现。
 * - 数据来源可替换（bridge_source）：真实核心（bridge_core.c，直接转调 chatly_core.h 的 cc_* 快照接口）
 *   或假核心（fake/fake_core.c，从 JSON 夹具装配同样的 cc_* 快照，供 cui_shot 场景和离线演示）。
 *
 * 本文件不依赖 CUI，可在 ui_tests 里单测。只在界面线程调用。 */
#pragma once
#include "chatly_core.h"
#include "vm.h"

/* ---- 展示补充字段：核心快照里还没有、目前只有假核心夹具给出的字段（真实核心的 extra 回调为 NULL，取默认值） ---- */
typedef struct {
    int av;                     /* 头像渐变 1..7；0 按 room_id 推导 */
    bool online, customer, mention, notify_off;
    int members, online_n;
    const char *last_seen, *phone, *bio, *invite_link;
    const char *last_time;      /* 预览时间标签；NULL 时按 created_at_ms 格式化 */
} bridge_chat_extra;

typedef struct {
    const char *date_before;    /* 在这条消息前插入日期分隔（文案） */
    const char *time;           /* 时间标签；NULL 时按 created_at_ms 格式化 */
    const char *tr;             /* 译文 / 原文 */
    int sender_av;
    bool admin, danger;
    const char *poll_opts[4];
    int poll_votes;
} bridge_msg_extra;

/* ---- 数据来源 ---- */
typedef struct bridge_tool_ops bridge_tool_ops;       /* 会话工具（022 T035），见 bridge_tools.h */
typedef struct bridge_friend_ops bridge_friend_ops;   /* 好友（022 T040），见 bridge_friends.h */
typedef struct bridge_group_ops bridge_group_ops;     /* 群管理（022 T041），见 bridge_groups.h */
typedef struct bridge_sub_ops bridge_sub_ops;           /* 订阅与兑换码（023），见 bridge_subscription.h */
typedef struct bridge_acct_ops bridge_acct_ops;       /* 账号页（022 T050），见 bridge_account.h */
typedef struct bridge_us_ops bridge_us_ops;           /* 服务端用户设置（022 T050），见 bridge_usersettings.h */
typedef struct {
    void *core;
    /* 快照（签名与 chatly_core.h 的 cc_* 一致，core 参数换成 void *） */
    uint64_t (*views_generation)(void *core);
    const cc_chat_list_view *(*chat_list_acquire)(void *core);
    uint64_t (*chat_list_generation)(void *core);
    void (*chat_list_release)(const cc_chat_list_view *view);
    const cc_timeline_view *(*timeline_acquire)(void *core, const char *room_id);
    uint64_t (*timeline_generation)(void *core, const char *room_id);
    void (*timeline_release)(const cc_timeline_view *view);
    void (*timeline_close)(void *core, const char *room_id); /* 可为 NULL */
    /* 当前用户：id 判断“我发的”，name 用于引用自己消息时的显示名 */
    void (*self)(void *core, const char **id, const char **name);
    /* 本人的用户名与昵称（@ 我高亮用；可为 NULL，任一项没有写 NULL）：指针到下一次调用前有效 */
    void (*self_names)(void *core, const char **username, const char **nickname);
    /* 以下均可为 NULL（真实核心暂未提供） */
    bool (*chat_extra)(void *core, const char *room_id, bridge_chat_extra *out);
    bool (*msg_extra)(void *core, const char *room_id, const char *msg_id, bridge_msg_extra *out);
    void (*open_room)(void *core, const char *room_id);                  /* 进入会话（标记已读） */
    /* 打开会话时按自动下载偏好补下载已加载历史里的附件；离开会话时取消它还没下完的后台下载（可为 NULL） */
    void (*auto_download_room)(void *core, const char *room_id, bool is_group);
    void (*auto_download_cancel)(void *core, const char *room_id);
    cc_req (*send_text)(void *core, const char *room_id, const char *text); /* 0 = 没提交（调用方保留正文） */
    cc_req (*retry)(void *core, const char *room_id, const char *msg_id);   /* 返回请求号（0 = 没提交）；附件待发行按它对上上传结果 */
    /* 会话列表操作（022 T022）：核心立即乐观生效、失败自己回滚；返回请求号（0 = 没提交），失败事件按它对上（bridge_on_event） */
    cc_req (*set_muted)(void *core, const char *room_id, bool muted);
    cc_req (*set_notify)(void *core, const char *room_id, bool on);
    /* 按档位设置通知（CC_NOTIFY_*）；有它时静音 / 取消静音走它，取消静音恢复静音前的档位（复核 L3）。可为 NULL */
    cc_req (*set_notify_mode)(void *core, const char *room_id, int mode, int64_t mute_seconds); /* mute_seconds 只对静音有效：0 = 一直静音，否则 60 s – 366 天 */
    cc_req (*set_pinned)(void *core, const char *room_id, bool pinned);
    cc_req (*set_archived)(void *core, const char *room_id, bool archived);
    cc_req (*read_all)(void *core);   /* cc_chat_read_all：全部会话标为已读（可为 NULL） */
    cc_req (*mark_read)(void *core, const char *room_id);                 /* cc_chat_mark_read：清未读与“标为未读” */
    cc_req (*set_marked_unread)(void *core, const char *room_id, bool marked);
    /* 自定义分组（cc_chat_folder_create / update / delete、cc_chat_folders_reorder）；可为 NULL（管理入口不显示） */
    cc_req (*folder_create)(void *core, const char *folder_json);
    cc_req (*folder_update)(void *core, const char *folder_id, const char *patch_json);
    cc_req (*folder_delete)(void *core, const char *folder_id);
    cc_req (*folders_reorder)(void *core, const char *const *folder_ids, size_t n);
    cc_req (*list_sync)(void *core);                                      /* 立即重新同步会话列表（失败后“重新加载”） */
    /* 消息运行模式下能否发（cc_send_check，FR-027）：CC_SEND_OK / CC_SEND_DENY_*；NULL 按允许 */
    int (*send_check)(void *core, const char *room_id);
    void (*discard)(void *core, const char *room_id, const char *msg_id);  /* 丢弃发送失败的待发行 */
    /* 时间线（022 T023）：向前翻页；定位窗口回到最新（cc_timeline_open） */
    cc_req (*load_older)(void *core, const char *room_id);
    cc_req (*load_newer)(void *core, const char *room_id);                /* 定位窗口向后翻页；可为 NULL */
    cc_req (*open_latest)(void *core, const char *room_id);
    /* 对方已读水位（微秒，与 sort_us 同口径；他人里最大的，没有为 0）：不晚于它的本人消息显示双勾（复核 L7）。可为 NULL */
    int64_t (*read_peer_until)(void *core, const char *room_id);
    /* 已读上报条件变化（022 T083 规则见 chatly_core.h cc_read_update）：room_id 为 NULL 表示离开会话（cond 忽略） */
    void (*read_update)(void *core, const char *room_id, const cc_read_cond *cond);
    /* 推进模拟时钟（假核心的发送状态、自动回复）；返回距下一个定时点的秒数，没有为负数 */
    double (*tick)(void *core, double now);
    /* 取事件（假核心用：模拟命令失败）；真实核心的事件由路由取走，app 再经 bridge_on_event 转来，这里为 NULL */
    size_t (*poll_events)(void *core, const cc_event **out);
    /* 没有 msg_extra 给出日期分隔时，按消息本地日期自动插入（真实核心为 true） */
    bool auto_dates;
    /* 当前时间（Unix 毫秒，“今天 / 昨天”的基准）；NULL 取系统时间。假核心用夹具的固定日期，截图跨日可比 */
    int64_t (*now_ms)(void *core);
    /* ---- 022 T030：撤回与删除（019 拆分）；以下均可为 NULL ---- */
    /* 已删除消息的显示分类（CC_MSG_DEL_*，按当前权益；真实核心 cc_msg_deleted_kind）；NULL 时按“未开通保留”分类 */
    int (*deleted_kind)(void *core, const cc_message *m);
    /* 撤回（双方不可见）/ 仅自己删除 / 删除聊天：签名同 cc_msg_recall、cc_msg_hide、cc_chat_delete；0 = 没提交 */
    cc_req (*msg_recall)(void *core, const char *room_id, const char *const *ids, size_t n);
    cc_req (*msg_hide)(void *core, const char *room_id, const char *const *ids, size_t n);
    cc_req (*chat_delete)(void *core, const char *room_id, bool for_both, bool leave_group);
    /* 私聊对方操作记录：打开私聊时加载；结果 JSON 同 cc_peer_events_get（没有返回 0、buf 为空串） */
    cc_req (*peer_events_load)(void *core, const char *room_id);
    int (*peer_events_get)(void *core, const char *room_id, char *buf, size_t cap);
    /* 群里本人角色（BRIDGE_ROLE_*，同 CC_GROUP_ROLE_*）与群主 user_id（不知道为 NULL）：群主 / 管理员撤回他人消息、置顶、
     * @所有人的判定（真实核心 cc_group_my_role）。UNKNOWN（群资料没加载）按无管理权限处理，并由 bridge_group_ensure 加载。
     * 为 NULL 时只能撤回自己的消息 */
    bool (*group_role)(void *core, const char *room_id, int *role, const char **owner_id);
    /* 某成员的角色（cc_group_member_role；可为 NULL）：群主未知时管理员撤回他人消息，用它确认发送者不是群主 */
    int (*group_member_role)(void *core, const char *room_id, const char *user_id);
    /* ---- 022 T030：编辑消息与会话草稿（签名同 cc_msg_edit、cc_msg_edit_check、cc_timeline_last_editable、
     * cc_draft_get、cc_draft_set）；均可为 NULL（不支持编辑 / 不保存草稿） ---- */
    cc_req (*msg_edit)(void *core, const char *room_id, const char *msg_id, const char *text, const char *original_text);
    int (*edit_check)(void *core, const cc_timeline_item *item);
    const cc_timeline_item *(*last_editable)(void *core, const cc_timeline_view *view);
    int (*draft_get)(void *core, const char *room_id, char *buf, size_t cap, uint64_t *epoch);
    int (*draft_set)(void *core, uint64_t epoch, const char *room_id, const char *text);
    /* ---- D14 正在输入（签名同 cc_chat_typing_input / cc_chat_typing_stop / cc_chat_typing_users）；可为 NULL（不上报、不显示名字） ---- */
    void (*typing_input)(void *core, const char *room_id, bool has_text);
    void (*typing_stop)(void *core, const char *room_id);
    int (*typing_users)(void *core, const char *room_id, size_t n, char *buf, size_t cap);
    /* 取消在途的命令（同 cc_cancel；结果以 CC_FAIL_CANCELLED 照常到达）；可为 NULL */
    bool (*cancel)(void *core, cc_req req);
    /* ---- 022 T025：资料、在线状态、群资料与成员、共享媒体（签名同 chatly_core.h 的 cc_user_profile_* / cc_presence_* /
     * cc_group_* / cc_room_media_load）；均可为 NULL（资料面板只显示会话快照里有的） ---- */
    cc_req (*user_profile_load)(void *core, const char *user_id);
    int (*user_profile_get)(void *core, const char *user_id, char *buf, size_t cap);
    cc_req (*presence_query)(void *core, const char *const *user_ids, size_t n);
    int (*presence_get)(void *core, const char *user_id, cc_presence *out);
    cc_req (*group_load)(void *core, const char *room_id);
    int (*group_info_get)(void *core, const char *room_id, char *buf, size_t cap);
    int (*group_members_get)(void *core, const char *room_id, size_t offset, size_t limit, char *buf, size_t cap);
    cc_req (*room_media_load)(void *core, const char *room_id, const char *kind, const char *before, int limit);
    /* ---- 022 T031：表情回应、置顶、收藏、@所有人、已读详情、跳到消息（签名同 cc_reaction_toggle、cc_reactions_load、
     * cc_message_pin、cc_pinned_load/get、cc_message_favorite、cc_favorites_load、cc_message_favorited、cc_mention_all_allowed、
     * cc_read_details、cc_timeline_jump）；均可为 NULL（对应入口不显示） ---- */
    cc_req (*reaction_toggle)(void *core, const char *room_id, const char *msg_id, const char *key);
    cc_req (*reactions_load)(void *core, const char *room_id, const char *msg_id);
    cc_req (*message_pin)(void *core, const char *room_id, const char *msg_id, bool pinned);
    cc_req (*pinned_load)(void *core, const char *room_id);
    int (*pinned_get)(void *core, const char *room_id, char *buf, size_t cap);
    cc_req (*message_favorite)(void *core, const char *room_id, const char *msg_id, bool on);
    cc_req (*favorites_load)(void *core, int limit, int offset);
    int (*message_favorited)(void *core, const char *msg_id);
    int (*mention_all_allowed)(void *core, const char *room_id);
    /* cc_message_pin_allowed：私聊 / 收藏夹 1；群里按群设置（成员可置顶）1 / 0；没取到 -1（界面按不能处理并加载群资料） */
    int (*message_pin_allowed)(void *core, const char *room_id);
    cc_req (*read_details)(void *core, const char *room_id, const char *msg_id);
    cc_req (*jump)(void *core, const char *room_id, const char *msg_id);
    /* ---- 022 T030：引用回复与转发（cc_send_message 带 quoted_message_id、cc_send_forward）；均可为 NULL（入口不显示）。
     * 结果同发送：CC_EV_DONE（payload state "sent" / "discarded"）或 CC_EV_FAILED，按返回的请求号对上；0 = 没受理 ---- */
    cc_req (*send_quoted)(void *core, const char *room_id, const char *text, const char *quoted_id);
    /* local_id 非 NULL 时写入本地 ID（cap 至少 CC_SEND_LOCAL_ID_LEN），转发据此对上 CC_EV_SEND_STATE */
    cc_req (*send_forward)(void *core, const char *room_id, const char *msg_id, const char *from_room_id, char *local_id, size_t cap);
    /* 发文字并给出本地 ID（转发的附言用；独立复核 低3）；NULL 时附言走 send_text、不跟踪 UNCERTAIN */
    cc_req (*send_text_lid)(void *core, const char *room_id, const char *text, char *local_id, size_t cap);
    /* 通用文字发送（发送前翻译用）：quoted_id / preview_token / original_text（译前原文）都可为 NULL；local_id 非 NULL 时写入本地 ID。
     * 0 = 没受理。NULL 时发送前翻译的发送退回 send_quoted / send_text（没有译前原文，只在来源不支持原文时才会走到） */
    cc_req (*send_text_ex)(void *core, const char *room_id, const char *text, const char *quoted_id, const char *preview_token,
                           const char *original_text, char *local_id, size_t cap);
    /* 运行模式是不是 E2EE（content_audit_mode = e2ee）：1 是、0 不是、-1 还不知道；NULL 按不是（独立复核 低2） */
    int (*e2ee_active)(void *core);
    /* ---- 022 T032：附件上传与下载（同 cc_send_files / cc_attachment_download）；均可为 NULL（入口不显示） ----
     * send_files：paths 为 1..CC_ATTACH_MAX 个本机文件；local_id 非 NULL 时写入本地 ID。0 = 没受理。
     * download：dest_path 为 NULL 时放进下载目录（偏好 download_dir，空为系统下载目录），否则原样使用（覆盖）。0 = 没受理 */
    cc_req (*send_files)(void *core, const char *room_id, const char *text, const char *quoted_id, const char *const *paths, size_t n,
                         bool original, const char *original_text, char *local_id, size_t cap);
    cc_req (*download)(void *core, const char *room_id, const char *key, const char *name, uint64_t size, const char *dest_path);
    /* 022 T040：好友、申请、黑名单、我的二维码、举报（bridge_friends.h）；NULL 时联系人入口不显示 */
    const bridge_friend_ops *friends;
    /* 022 T035：投票、会话内搜索、翻译、链接预览、清空聊天记录（bridge_tools.h）；NULL 时这些入口不显示 */
    const bridge_tool_ops *tools;
    /* 022 T041：群管理（bridge_groups.h）；NULL 时群聊目录、建群与群管理入口不显示 */
    const bridge_group_ops *groups;
    /* 022 T050：服务端保存的用户设置（bridge_usersettings.h）；NULL 时通知 / 隐私 / 翻译的服务端部分不显示 */
    const bridge_us_ops *usersettings;
    /* 022 T050：账号页（bridge_account.h）；NULL 时资料、改密码、设备、登录记录、删除账号、反馈、协议入口不显示 */
    const bridge_acct_ops *account;
    /* 023：订阅与兑换码（bridge_subscription.h）；NULL 时订阅与兑换入口不显示 */
    const bridge_sub_ops *subscription;
    /* TinyASR 离线语音转文字（bridge_asr.h）；NULL 时语音转文字入口不显示 */
    cc_req (*asr_transcribe)(void *core, const char *key, const char *audio_path, const char *ui_lang);
    bool (*asr_cached_get)(void *core, const char *key, char *buf, size_t cap);
    int (*asr_enabled)(void *core); /* 1 开、0 关、-1 未加载（按默认开） */
    /* ---- 022 T034：贴纸与表情面板；均可为 NULL（入口不显示 / 最近使用只在内存） ----
     * send_sticker：同 cc_send_message（text 为 NULL，attachments_json 为一个带 extra.sticker 的图片部件，见
     * bridge_sticker_json），local_id 非 NULL 时写入本地 ID；0 = 没受理。
     * chat_state_get / set：同 cc_chat_state_get / set（账号级本机偏好，按键存一段 JSON 对象；最近使用的表情与贴纸存在
     * 保留键 BRIDGE_RECENT_KEY 下） */
    cc_req (*send_sticker)(void *core, const char *room_id, const char *attachments_json, const char *quoted_id, char *local_id, size_t cap);
    int (*chat_state_get)(void *core, const char *key, char *buf, size_t cap);
    int (*chat_state_set)(void *core, const char *key, const char *json);
    /* ---- 022 T034：贴纸包（同 cc_sticker_packs_load / get / available / search、cc_sticker_pack_add / remove、cc_send_sticker）；
     * 均可为 NULL（对应入口不显示）。packs_get 写 {"source","packs":[…]} 的 JSON，返回长度，cap 不够返回负数（CC_ERR_TOO_BIG）；
     * 事件 CC_EV_STICKER_PACKS 表示要重取。send_pack_sticker：local_id 非 NULL 时写入本地 ID，0 = 没受理 ---- */
    cc_req (*sticker_packs_load)(void *core);
    int (*sticker_packs_get)(void *core, char *buf, size_t cap);
    cc_req (*sticker_packs_available)(void *core);
    cc_req (*sticker_packs_search)(void *core, const char *keyword);
    cc_req (*sticker_pack_add)(void *core, const char *pack_id);
    cc_req (*sticker_pack_remove)(void *core, const char *pack_id);
    cc_req (*send_pack_sticker)(void *core, const char *room_id, const char *pack_id, const char *item_id, const char *quoted_id,
                                char *local_id, size_t cap);
    /* ---- 022 T050：本机缓存统计与清理（同 cc_cache_stats / cc_cache_clear，mask 为 CC_CACHE_*）；可为 NULL（存储页不显示）---- */
    /* ---- 022 T050：核心自动下载好的附件路径（同 cc_auto_download_path）；可为 NULL（只认手动下载的）---- */
    bool (*auto_download_path)(void *core, const char *room_id, const char *key, const char *name, char *out, size_t cap);
    bool (*auto_download_dest)(void *core, const char *room_id, const char *key, const char *name, bool is_media, char *out, size_t cap);
    cc_req (*cache_stats)(void *core);
    cc_req (*cache_clear)(void *core, unsigned mask);
} bridge_source;

/* 值同核心 CC_GROUP_ROLE_*；NONE = 群资料已加载但本人不在群里 */
enum { BRIDGE_ROLE_UNKNOWN = 0, BRIDGE_ROLE_MEMBER = 1, BRIDGE_ROLE_ADMIN = 2, BRIDGE_ROLE_OWNER = 3, BRIDGE_ROLE_NONE = 4 };

typedef struct bridge bridge;

bridge *bridge_create(const bridge_source *src);
/* 释放持有的全部快照与视图模型（不销毁数据来源）。NULL 什么都不做。 */
void bridge_destroy(bridge *b);

/* 每帧开头调用一次：推进来源时钟，按代号重取快照。返回本帧是否有视图更新。 */
bool bridge_sync(bridge *b, double now);
/* 距下一个来源定时点的秒数（bridge_sync 时更新），没有为负数 */
double bridge_next_deadline(const bridge *b);

const vm_chat_list *bridge_chat_list(const bridge *b);
/* 当前会话的时间线（没有打开会话或还没有快照时 count 为 0） */
const vm_timeline *bridge_timeline(const bridge *b);
/* 当前会话 id（没有为 NULL）与它在会话列表里的行（不在列表里为 NULL） */
const char *bridge_current_room(const bridge *b);
const vm_chat *bridge_current_chat(const bridge *b);
const vm_chat *bridge_find_chat(const bridge *b, const char *room_id);
int bridge_chat_index(const bridge *b, const char *room_id); /* 不在列表里为 -1 */
const char *bridge_self_name(const bridge *b);                /* 非 NULL */
const char *bridge_self_id(const bridge *b);                  /* 当前账号 ID；没登录为 NULL（图片缓存按它换账号清空） */
/* 时间线末条是否在本帧 bridge_sync 中变成了新的一条（同一会话内来了新消息），用于贴底 */
bool bridge_timeline_tail_changed(const bridge *b);
/* 当前会话的时间线是否在本帧 bridge_sync 中从空变为有消息（打开会话时还没装配好、之后才到）：页面这时再贴底 */
bool bridge_timeline_arrived(const bridge *b);
/* 当前会话的时间线是否已经“可定落点”：快照来自服务端（SERVER），或加载失败（error，只剩缓存），或来源不分缓存
 * （source NONE 但已有消息）。真实核心打开会话先给本地缓存（CACHE、STALE，没有离线期间的新消息），按它定首条未读会落错
 * （T022/T023 复核 H1）。became_ready：本帧 bridge_sync 里刚变成可定落点（每次打开会话至多一次） */
bool bridge_timeline_ready(const bridge *b);
bool bridge_timeline_became_ready(const bridge *b);
/* 定位窗口里收到的、窗口外的新消息条数（CC_EV_TIMELINE_INCOMING），取走后清零（复核 M4） */
int bridge_take_incoming(bridge *b);
/* 本帧 bridge_sync 里接在原末条之后新到的、别人发的消息条数（不在最新处时累加到“回到最新”按钮的计数；022 T023） */
int bridge_timeline_appended(const bridge *b);
/* 本帧 bridge_sync 里末条是不是本端刚经 bridge_send_text 发出的那条（自己发的总是贴底；别的设备发的、本地 id 换成服务端 id
 * 都不算，复核 L1） */
bool bridge_timeline_tail_mine(const bridge *b);
/* 向前翻页的上一次请求失败了、还没有重试成功（页面显示“点击重试”，不再自动翻页） */
bool bridge_older_failed(const bridge *b);
bool bridge_newer_failed(const bridge *b);

/* ---- 命令 ---- */
/* 切换当前会话：立即重取该会话时间线（旧视图模型保留到下一次 bridge_sync，本帧已拿到的指针仍有效），
 * 并通知来源进入会话。会话不在列表里返回 false。 */
bool bridge_open_room(bridge *b, const char *room_id);
/* 发送文字；正在退出（bridge_set_blocked）、没有当前会话或来源不支持时不发，返回 false（调用方保留草稿） */
bool bridge_send_text(bridge *b, const char *text);
/* 重发失败 / 不确定的待发行。附件待发行登记重发的请求号（进度出现前就失败的也能提示；T032 复核 L4）；
 * 上传记录全在上传、没有位置时不提交，返回 false（调用方提示）。其余情况返回 true */
bool bridge_retry(bridge *b, const char *msg_id);
void bridge_set_muted(bridge *b, const char *room_id, bool muted);   /* 静音 = 一直静音 */
void bridge_set_muted_for(bridge *b, const char *room_id, int64_t seconds);   /* 定时静音（seconds ≤ 0 = 一直静音） */
void bridge_set_notify_mode(bridge *b, const char *room_id, int mode);   /* CC_NOTIFY_ALL / MENTIONS / MUTED（静音为一直静音） */
void bridge_set_notify(bridge *b, const char *room_id, bool on);
void bridge_discard(bridge *b, const char *msg_id);
/* 会话列表操作（022 T022）：置顶、归档、标为已读（有未读或被标未读时）/ 标为未读、重新同步。失败由核心回滚，
 * 界面经 bridge_take_notice 提示一次 */
void bridge_set_pinned(bridge *b, const char *room_id, bool pinned);
void bridge_set_archived(bridge *b, const char *room_id, bool archived);
void bridge_mark_read(bridge *b, const char *room_id);
void bridge_mark_all_read(bridge *b);   /* 会话列表“全部已读” */
void bridge_mark_unread(bridge *b, const char *room_id);
void bridge_list_sync(bridge *b);
/* 时间线（022 T023）：向前翻一页（同一时刻只有一个在途；失败后等页面再调用才重试）；定位窗口回到最新 */
bool bridge_load_older(bridge *b);
bool bridge_load_newer(bridge *b);   /* 定位窗口向后翻一页（同样去重、失败后等再调用） */
void bridge_open_latest(bridge *b);

/* 事件（022 T022/T023）：真实核心的事件由路由统一取走，app 在每次取完后逐条转给这里；假核心在 bridge_sync 里自己取。
 * 只认 bridge 自己提交的命令的结果：列表操作失败（不含取消）→ 提示；翻页失败 → bridge_older_failed。 */
void bridge_on_event(bridge *b, const cc_event *ev);
enum { BRIDGE_NOTICE_NONE = 0, BRIDGE_NOTICE_OP_FAILED = 1 };
/* 取一条待显示的提示（BRIDGE_NOTICE_*），没有为 0 */
int bridge_take_notice(bridge *b);

/* 草稿（022 T030）：以核心为准（cc_draft_*，本机按账号持久化；退出登录由核心清空），会话列表的“[草稿] 首行”取快照的
 * draft 摘要。bridge 只缓存一条防抖中的待写入：到点（bridge_sync）、写别的会话、bridge_draft_flush、bridge_destroy 时写进核心。
 * load：打开会话时取全文（malloc，调用方 free；没有 / 未登录 / 来源不支持为 NULL）与账号代次 epoch（同会话有待写入时以它为准）。
 * put：记下待写入（text 为空串或 NULL = 删除），delay ≤ 0 立即写并返回来源的结果（CC_ERR_ABORTED = 代次不符，丢弃不重试），
 * 否则 delay 秒后写、返回 0。drop：丢掉待写入（退出登录：核心已清空，代次也变了）。 */
char *bridge_draft_load(bridge *b, const char *room_id, uint64_t *epoch);
int bridge_draft_put(bridge *b, uint64_t epoch, const char *room_id, const char *text, double delay);
int bridge_draft_flush(bridge *b);
/* D14 正在输入（上报）：输入框正文变了时调用（载入草稿、编辑旧消息的正文不要调）；正文只含空白按清空处理，由核心节流并在
 * 空闲 5 秒、清空、切会话、重连、关闭隐私开关时自动收尾。发送、离开会话时调 bridge_typing_stop（room_id 为 NULL 不论哪个会话）。 */
void bridge_typing_input(bridge *b, const char *room_id, const char *text);
void bridge_typing_stop(bridge *b, const char *room_id);
void bridge_draft_drop(bridge *b);
bool bridge_draft_pending(const bridge *b, double *due);   /* 有没有防抖中的待写入（due 为写入时间点） */
int bridge_draft_writes(const bridge *b);                  /* 转给来源的写入次数（单测） */
/* 正在退出登录时置 true：发送、重发、回应、静音、通知、丢弃一律不转发（T020/T021 复核 M4）；只读快照照常 */
void bridge_set_blocked(bridge *b, bool blocked);
bool bridge_blocked(const bridge *b);
/* 界面语言变了：下一次 bridge_sync 即使快照代号不变也按新语言重建视图模型（复核 L5） */
void bridge_relabel(bridge *b);
/* 离开当前会话（退出登录、换账号）：释放时间线、通知来源离开（已读上报停止） */
void bridge_close_room(bridge *b);
/* 换账号 / 退出登录：清掉账号级的收藏列表与在线状态轮询时间，以及会话级缓存（T031 独立复核 L3） */
void bridge_account_reset(bridge *b);
/* 已读上报条件（每帧调用；条件、视口内最新一条或时间线代号变了才转给来源）：窗口激活、会话区可见、视口含窗口最新一条、
 * 视口内最新一条服务端消息 id（015：按视口逐步上报；NULL 只在 at_latest 时有效）。定位窗口（has_more_after）由 bridge 填。 */
void bridge_read_update(bridge *b, bool window_active, bool visible, bool at_latest, const char *visible_latest_id);

/* ---- 转换（纯函数，单测用）---- */
/* 文件大小 → “36 KB” / “1.2 MB”；字节数未知（<0）写空串 */
void bridge_format_size(int64_t bytes, char *out, size_t cap);
/* 毫秒时长 → “m:ss”；未知（<0）写空串 */
void bridge_format_duration(int64_t ms, char *out, size_t cap);
/* 日期分隔文案：与 now_ms 同一本地日 → “今天”，前一日 → “昨天”，同年 → “dd/mm”，否则 “dd/mm/yyyy”。ms ≤ 0 写空串 */
void bridge_day_label(int64_t ms, int64_t now_ms, char *out, size_t cap);
/* 两个时间是否同一本地日（≤ 0 视为不同） */
bool bridge_same_day(int64_t a_ms, int64_t b_ms);
/* 自定义分组规则（同 desktop-flutter ChatFolder.matches）：排除名单 / 排除已静音 / 排除已读（无未读且未标未读）/
 * 排除已归档先判；指定会话直接属于；类型任一命中；没有类型条件时：也没有指定会话 → 全部，否则只含指定的 */
bool bridge_folder_match(const vm_folder *f, const vm_chat *c);
/* 自定义分组管理（bridge_folders.c）：名称 1..24 字符、图标 ≤ 16 字符、指定 / 排除会话各 ≤ 200 个（同服务端）。
 * 命令只提交不乐观更新：结果经 bridge_folder_take_result 取，成功后分组在下一份会话快照里更新。同时只处理一个命令 */
enum { BRIDGE_FOLDER_NAME_MAX = 24, BRIDGE_FOLDER_EMOJI_MAX = 16, BRIDGE_FOLDER_ROOMS_MAX = 200 };
typedef struct {
    const char *name, *emoji;   /* emoji 空 / NULL = 没有 */
    int include_types, exclude_flags;
    const char *const *include_ids, *const *exclude_ids;
    int n_include, n_exclude;
} bridge_folder_draft;
bool bridge_folders_supported(const bridge *b);
int bridge_folders_max(const bridge *b);            /* 服务端上限（folders_json 的 max_folders，缺省 20） */
bool bridge_folder_busy(const bridge *b);
bool bridge_folder_create(bridge *b, const bridge_folder_draft *d);
bool bridge_folder_update(bridge *b, const char *folder_id, const bridge_folder_draft *d);
bool bridge_folder_delete(bridge *b, const char *folder_id);
bool bridge_folders_reorder(bridge *b, const char *const *folder_ids, int n);
int bridge_folder_take_result(bridge *b);           /* 0 没有；1 成功；-1 失败（取走即清） */
/* 首条未读：从末尾往前数 unread 条别人发的消息（口径同服务端 unread_count：不含系统消息、已撤回 / 删除的、日期分隔），
 * 返回最早那条的 id；unread ≤ 0 或没有为 NULL。
 * 窗口里不够 unread 条时返回最早一条别人发的（*partial 置 true，可为 NULL） */
const char *bridge_unread_anchor(const vm_timeline *tl, int unread, bool *partial);
/* 草稿摘要：首个非空行、去首尾空白、按 UTF-8 字符边界截到 cap-1 字节以内 */
void bridge_draft_summary(const char *text, char *out, size_t cap);

/* ---- 撤回、删除与多选（022 T030，规则同 iOS V4MessageMenuBuilder / V4MessageSelection 与 chatly_core.h T084） ---- */
/* 撤回：服务端已确认（非本地待发、非失败 / 发送中 / 不确定）、未删除、非系统消息；收藏夹不能撤回。
 * 自己的消息总可以；群里群主可撤回任何他人消息，管理员可撤回群主以外的他人消息（群主未知时保守为否）。 */
bool bridge_msg_can_recall(int room_type, const vm_msg *m, int role, const char *owner_id);
/* 仅自己删除：任何服务端消息（含撤回占位、保留原文的行）；本地待发行只有失败 / 不确定的可删（= 丢弃）；
 * 日期分隔、未读分隔、系统消息不可 */
bool bridge_msg_can_hide(const vm_msg *m);
/* 多选：可选中的消息（未删除、非系统、非日期 / 未读分隔；本地待发行只有失败 / 不确定的） */
bool bridge_msg_selectable(const vm_msg *m);
/* 当前会话里本人的角色与群主 id（来源不提供时 UNKNOWN / NULL）。UNKNOWN / NONE 一律按无管理权限处理 */
int bridge_group_role(const bridge *b, const char **owner_id);
/* 当前群会话的角色还是 UNKNOWN（群资料没加载或被挤出缓存）时请求 cc_group_load（同一会话同时只一个在途，失败后到换会话前
 * 不再自动重试）。打开群会话、打开消息菜单、@ 提示与资料面板时调用 */
void bridge_group_ensure(bridge *b);
/* 当前会话里这条消息能否撤回 / 删除（按当前会话类型与角色） */
bool bridge_can_recall(const bridge *b, const vm_msg *m);
/* 当前会话里在途（撤回 / 删除已提交、结果未到）的消息、在途删除聊天的会话：菜单与多选排除它们，不重复提交（复核 L5） */
bool bridge_msg_busy(const bridge *b, const char *msg_id);
bool bridge_chat_busy(const bridge *b, const char *room_id);
/* bridge_msg_can_hide / bridge_msg_selectable 再排除在途的 */
bool bridge_can_hide(const bridge *b, const vm_msg *m);
bool bridge_can_select(const bridge *b, const vm_msg *m);

/* 多选：只属于当前会话（换会话、离开会话时清空）；时间线变化时去掉还在窗口里但已不可选的（撤回、变占位），
 * 自己删掉 / 丢弃的在结果里去掉；不在窗口里的保留（窗口裁剪、快照短暂为空不清选择） */
void bridge_sel_begin(bridge *b, const char *first_id);   /* 进入多选（first_id 可为 NULL） */
void bridge_sel_end(bridge *b);
bool bridge_sel_active(const bridge *b);
bool bridge_sel_toggle(bridge *b, const char *id);         /* 不可选的返回 false */
bool bridge_sel_has(const bridge *b, const char *id);
int bridge_sel_count(const bridge *b);                      /* 只算当前窗口里的（窗口裁剪时不在的保留但不计、不提交） */
/* 所选全部可撤回 / 全部可删除（空选择均为 false） */
void bridge_sel_actions(const bridge *b, bool *can_recall, bool *can_hide);

/* 撤回 / 仅自己删除（当前会话）：ids 为消息 id，n 为 1..CC_MSG_DELETE_MAX。
 * 撤回只收服务端 id；删除把本地失败 / 不确定的待发行改为丢弃（cc_send_discard），其余交给 cc_msg_hide。
 * 在途的 id 不重复提交。删除时核心不受理服务端部分（返回 0）则本地行也不丢、返回 false 并给出失败结果。
 * 正在退出、没有当前会话、来源不支持或没有可提交的返回 false。结果经 bridge_take_op_result 取。 */
bool bridge_recall(bridge *b, const char *const *ids, int n);
bool bridge_hide(bridge *b, const char *const *ids, int n);
/* 对所选执行并退出多选（有不满足条件的消息时不提交、返回 false） */
bool bridge_recall_selected(bridge *b);
bool bridge_hide_selected(bridge *b);
/* 删除聊天：for_both 仅私聊（同时为对方删除），leave_group 仅群聊（退出并删除）；收藏夹不可删。成功后该会话从列表消失，
 * 是当前会话时离开它 */
bool bridge_chat_delete(bridge *b, const char *room_id, bool for_both, bool leave_group);

/* ---- 编辑消息（022 T030，规则同 chatly_core.h cc_msg_edit_check）：判定交给来源（真实核心按登录用户与运行模式） ---- */
bool bridge_can_edit(const bridge *b, const vm_msg *m);
/* ↑ 编辑：当前窗口里最新一条可编辑的本人消息（cc_timeline_last_editable），没有为 NULL */
const vm_msg *bridge_last_editable(const bridge *b);
/* 提交编辑（当前会话）；不能编辑、正在退出或来源不受理返回 0。结果（BRIDGE_OP_EDIT）经 bridge_take_op_result 按 req 对上 */
cc_req bridge_edit(bridge *b, const char *msg_id, const char *text);
/* 同 bridge_edit，另带译前原文（发送前翻译：text 是译文；original 为 NULL 时服务端清掉旧原文） */
cc_req bridge_edit_ex(bridge *b, const char *msg_id, const char *text, const char *original);
/* 这条消息的译前原文（只有本人发的、带 original_text 的消息有）；没有为 NULL。不在窗口里也为 NULL */
const char *bridge_msg_original(const bridge *b, const char *msg_id);
/* 当前窗口里这条消息的核心原文（cc_timeline_item.msg.content，不是展示文本）；不在窗口里为 NULL */
const char *bridge_msg_content(const bridge *b, const char *msg_id);
/* 把服务端写进摘要的中文占位（[图片] 等）换成当前语言（会话预览、通知用）；out 容量 cap，UTF-8 安全截断 */
void bridge_localize_placeholders(const char *s, char *out, size_t cap);
/* 取消在途的命令（编辑在途时 Esc）；来源不支持或已结束返回 false */
bool bridge_cancel(bridge *b, cc_req req);

enum { BRIDGE_OP_RECALL = 1, BRIDGE_OP_HIDE = 2, BRIDGE_OP_CHAT_DELETE = 3, BRIDGE_OP_EDIT = 4,
       /* 022 T031：回应 / 置顶 / 收藏的失败、收藏成功、跳转结果（msg_id 为目标） */
       BRIDGE_OP_REACT = 5, BRIDGE_OP_PIN = 6, BRIDGE_OP_FAVORITE = 7, BRIDGE_OP_JUMP = 8,
       /* 022 T030：一次转发（total 为目标会话数，done 为全部发出的目标数） */
       BRIDGE_OP_FORWARD = 9,
       /* 022 T030：引用回复被拒（独立复核 低5：服务端 400 等，提示原因） */
       BRIDGE_OP_QUOTE = 10,
       /* 022 T032：附件发送在上传阶段失败（本地规则拒绝或上传失败；取消不推）、附件下载结束（成功 / 失败 / 取消） */
       BRIDGE_OP_UPLOAD = 11, BRIDGE_OP_DOWNLOAD = 12,
       /* 022 T034：贴纸发送被拒（确定失败才推；结果不确定、取消不推） */
       BRIDGE_OP_STICKER = 13,
       /* 022 T034：贴纸包添加 / 移除失败（reason 为 "add" / "remove"） */
       BRIDGE_OP_STKPACK = 14 };
/* 下载完成后的后续动作：只下载、复制到剪贴板（文件 / 图片） */
enum { BRIDGE_DL_THEN_NONE = 0, BRIDGE_DL_THEN_COPY = 1, BRIDGE_DL_THEN_PLAY = 2 /* 022 T095：下载到临时目录播放，不提示 */ };
enum { BRIDGE_RES_OK = 0, BRIDGE_RES_PARTIAL = 1, BRIDGE_RES_FAILED = 2, BRIDGE_RES_CANCELLED = 3 };
typedef struct {
    int op;                    /* BRIDGE_OP_* */
    cc_req req;                /* 提交时的请求号（编辑按它对上） */
    char msg_id[257];          /* 编辑：被编辑的消息 */
    bool unchanged;            /* 编辑：正文没变（核心没发请求） */
    bool on;                   /* 置顶 / 收藏：提交的目标状态 */
    int status;                /* BRIDGE_RES_* */
    int total;                 /* 提交的条数（删除聊天为 1） */
    int done;                  /* 已生效：recalled_ids；hidden_ids + skipped_ids（服务端不认得的同样从本地删掉） */
    int refused;               /* 撤回被拒：skipped 里 forbidden / owner_message / rejected */
    bool owner_refused;        /* 被拒的里有 owner_message（管理员撤回群主的消息）或 forbidden */
    bool local_only;           /* 仅自己删除只做了本地删除（relay_only） */
    bool leave_group;          /* 删除聊天时退出了群 */
    bool left_current;         /* 删除的是正在看的会话：bridge 已离开该会话，界面复位会话页状态（复核 L10） */
    bool uncertain;            /* 转发：有目标的结果不确定（超时、断线等，可能已发出） */
    int fail;                  /* 失败：CC_FAIL_* */
    int http_status;
    int code;                  /* 业务错误码（40902 = relay_only），没有为 0 */
    char server_message[256];  /* 服务端说明，没有为空串 */
    char room[257];
    /* 022 T032：上传失败的阶段与本地规则（reason 为 too_many_attachments / file_too_large / total_too_large / unreadable /
     * empty_file，limit 为个数或 MB，file_index 为 -1 表示整体）；下载的最终路径、附件 key 与后续动作（BRIDGE_DL_THEN_*） */
    char stage[24];
    char reason[32];
    int64_t limit;
    int file_index;
    char file_name[64];        /* file_index 指向的文件名（提交时记下；不认识为空串） */
    char key[257];
    char path[1024];
    int then;
    bool is_image;             /* 下载：附件是图片（复制时放图片） */
} bridge_op_result;
/* 取一条撤回 / 删除结果（先进先出）。消息操作的结果到达时已换会话的作废（不提示）；删除聊天的照常给出 */
bool bridge_take_op_result(bridge *b, bridge_op_result *out);
/* 把结果写成给用户看的提示（现有多语言键）；不需要提示（全部成功、取消）时写空串并返回 false */
bool bridge_op_notice(const bridge_op_result *r, char *out, size_t cap);
/* 已删除消息分类的本地实现（同核心 cc_md_deleted_kind）：view_recalled / peer_history 为对应权益 */
int bridge_deleted_kind(const cc_message *m, bool view_recalled, bool peer_history);
/* cc_peer_events_get 的结果 → VM_PEER_* */
int bridge_peer_notice_parse(const char *json);

/* ---- 资料面板（022 T025）：私聊对方资料与在线状态、群资料与成员、共享媒体（图片 / 文件两个页签） ----
 * bridge_profile_load：资料面板打开（或打开时换了会话）时调用——私聊 cc_user_profile_load + cc_presence_query，群 cc_group_load，
 * 两个页签各取第一页（cc_room_media_load）。结果与 CC_EV_USER_PROFILE / CC_EV_PRESENCE / CC_EV_GROUP_INFO 到达后下一次
 * bridge_profile 重建。在线状态：打开的私聊每 30 秒、会话列表里的私聊每 60 秒查一次（bridge_sync 里，iOS / Android 同间隔）；
 * 会话列表行的在线 / 最后在线（vm_chat.online / last_seen）取自在线状态缓存。 */
void bridge_profile_load(bridge *b);
const vm_profile *bridge_profile(bridge *b);              /* 当前会话；非 NULL */
const vm_media *bridge_media(const bridge *b, int tab);   /* VM_MEDIA_*；非 NULL */
bool bridge_media_more(bridge *b, int tab);               /* 取下一页（has_more 且没有在途时） */
/* 在线状态 → “在线 / 刚刚在线 / N 分钟前 …”文案（presence* 文案键）；online 时写“在线”。now_ms 为当前时间 */
void bridge_presence_label(const cc_presence *p, int64_t now_ms, char *out, size_t cap);

/* ---- 022 T031：表情回应、置顶、收藏、@所有人、已读详情（规则同 iOS / chatly_core.h T031） ---- */
/* 可用的回应（cc_reaction_keys，6 个） */
size_t bridge_reaction_keys(const char *const **keys);
/* 能否回应 / 置顶 / 收藏 / 查看已读：服务端消息（非本地待发行、未删除、非系统）；置顶在群里只给群主与管理员（普通成员要群设置
 * member_can_pin_messages，核心没有给出，保守为否，服务端 403 兜底）；已读详情只对本人的、非收藏夹的。来源不支持时为 false */
bool bridge_can_react(const bridge *b, const vm_msg *m);
bool bridge_can_pin(const bridge *b, const vm_msg *m);
bool bridge_can_favorite(const bridge *b, const vm_msg *m);
bool bridge_can_read_details(const bridge *b, const vm_msg *m);
/* 回应：不做乐观更新，结果到了时间线快照才变；同一条消息同时只一个在途（在途时返回 false）。打开菜单时 reactions_load 取一次 */
bool bridge_react(bridge *b, const char *msg_id, const char *key);
bool bridge_react_busy(const bridge *b, const char *msg_id);
void bridge_reactions_load(bridge *b, const char *msg_id);
/* 历史消息回应的惰性加载（T031 独立复核 M1）：页面对视口内的服务端消息调用；每个会话每条最多请求一次，排队节流
 * （同时最多 3 个在途、相邻两次至少 0.15 秒，bridge_sync 里发出）；换会话清空。queued：还没发出的条数（单测） */
void bridge_reactions_want(bridge *b, const char *msg_id);
int bridge_reactions_queued(const bridge *b);
/* 置顶 / 取消置顶（结果到了快照与置顶列表才变）、当前会话的置顶列表（打开会话时取，CC_EV_PINS 后重建） */
bool bridge_pin(bridge *b, const char *msg_id, bool pinned);
const vm_pins *bridge_pins(bridge *b);
/* 收藏：已知状态 1 / 0 / -1（不知道，菜单按“收藏”）；切换；收藏列表（offset 分页，has_more 时 bridge_favorites_more） */
int bridge_favorited(const bridge *b, const char *msg_id);
bool bridge_favorite(bridge *b, const char *msg_id, bool on);
void bridge_favorites_open(bridge *b);
bool bridge_favorites_more(bridge *b);
const vm_favs *bridge_favorites(const bridge *b);
/* @所有人：1 可以（私聊、收藏夹恒可）；0 不可以；-1 不知道（群资料没加载，同时触发 bridge_group_ensure）。界面按“不可以”处理 */
int bridge_mention_all_allowed(bridge *b);
/* 正文是否含 @所有人 记号（cc_text_mentions_all） */
bool bridge_text_mentions_all(const char *text);
/* ---- @成员候选（022 D13）：群聊输入 @ 时按“@ 之后已输入的前缀”筛选成员。只读核心的群成员缓存（cc_group_members_get 分页，
 * 不请求网络、不留全量副本，找满 max 个即停）；本人不在候选里；私聊、非群、群资料没加载（同时触发加载）都返回 0。
 * 昵称或用户名不分大小写包含 query（空前缀 = 按核心顺序给群主、管理员、成员），前缀命中的排前面。
 * token 是插入输入框的记号（不含 @ 与结尾空格）：优先用户名（服务端按它匹配；昵称可能含空格认不出）；没有用户名
 * （后台开关“成员资料仅管理员可见”打开且看不到）或用户名不合法时用合法的昵称；都不行（含带点的用户名、含空格的昵称、
 * 超长）的成员不进候选：服务端会把 @ana.lopez 切成 ana，要么失效要么提到别人 ---- */
#define BRIDGE_MENTION_MAX 8
typedef struct {
    char id[64], token[130], name[130], username[130];   /* name：界面显示名；username 可为空串 */
    int av;                                                /* 头像渐变 1..7 */
} vm_mention_cand;
/* 返回候选个数；-1 = 群成员还没加载（已触发加载，调用方下一帧再取） */
int bridge_mention_candidates(bridge *b, const char *query, vm_mention_cand *out, int max);
/* 记号是否能被服务端（push.rs scan_mention_tokens）整段识别：非空且全是字母数字 _ - 或非 ASCII 字母数字，没有空格与标点 */
bool bridge_mention_token_ok(const char *token);
/* 本人在群里会被 @ 到的名字（用户名、昵称，非空且是合法记号的）写进 out，返回个数（最多 max）；指针到下一次调用前有效 */
int bridge_mention_self_names(bridge *b, const char **out, int max);
/* 成员缓存版本（群成员总数，-1 没加载）：候选缓存的键 */
int bridge_mention_members_rev(bridge *b);
/* ---- 气泡里的 @名字（024）：消息 m 正文里的 @token（不含 @，长 ntoken 字节，规整同服务端 um_name_matches）对应哪位成员。
 * 只在 m 的 mentioned_user_ids 里找（没有 @ 数据的历史消息不可点），按用户名、昵称匹配；受限成员用户名为空只按昵称。
 * 群成员还没加载（同时触发加载）、没有对应成员返回 false。结果缓存在 bridge 里（换会话清空），可每帧调用 ---- */
typedef struct {
    char id[64], name[160], username[130];   /* name：按“群成员资料仅群主/管理员可见”规则取的显示名；username 可为空串 */
    int role;                                /* BRIDGE_ROLE_* */
} vm_mention_who;
bool bridge_mention_resolve(bridge *b, const vm_msg *m, const char *token, int ntoken, vm_mention_who *out);
/* 已读详情：请求（结果在 bridge_reads；换会话作废）与当前结果 */
bool bridge_read_details(bridge *b, const char *msg_id);
const vm_reads *bridge_reads(bridge *b);
/* 跳到当前会话里的某条消息（cc_timeline_jump）：在窗口里立即返回 true；否则请求，结果经 bridge_take_op_result（BRIDGE_OP_JUMP） */
bool bridge_jump(bridge *b, const char *msg_id);

/* ---- 022 T030：引用回复与转发（规则同 iOS ChatDetailController / MessageActionsController / V4ForwardView） ---- */
/* 能否引用：当前会话可输入（非对方已注销），服务端已确认的消息（非本地待发、未撤回 / 删除、非系统），来源支持 send_quoted */
bool bridge_can_quote(const bridge *b, const vm_msg *m);
/* 发送引用回复（quoted_id 为 NULL 时同 bridge_send_text）；不受理返回 false（调用方保留正文与引用） */
bool bridge_send_quoted(bridge *b, const char *text, const char *quoted_id);
/* 能否转发：服务端已确认、未删除的文字 / 图片 / 语音 / 文件消息（非系统、非投票、非加密），来源支持 send_forward，
 * 撤回 / 删除不在途。对方已注销、收藏夹里的消息不限制；服务端另有限制时以失败结果为准 */
bool bridge_can_forward(const bridge *b, const vm_msg *m);
/* 多选里有所选、窗口内的所选全部可转发（窗口外的按 id 照常转发，由核心 / 服务端裁决；E2EE 运行模式为 false）；
 * bridge_sel_ids 按时间线顺序写出窗口里的所选 id（最多 cap 条），返回条数；bridge_sel_ids_all 另把窗口外的接在后面；
 * bridge_sel_total 为全部所选条数（含窗口外） */
bool bridge_sel_can_forward(const bridge *b);
bool bridge_sel_can_copy(const bridge *b);        /* 所选里至少一条有文字 */
char *bridge_sel_copy_text(const bridge *b);       /* 按时间线顺序、每条一段（空行分隔）；没有文字返回 NULL；调用方 free */
bool bridge_sel_can_favorite(const bridge *b);     /* 所选里至少一条可收藏且还没收藏 */
bool bridge_can_favorite_here(const bridge *b);    /* 当前会话支持收藏（收藏夹会话不支持） */
int bridge_sel_favorite(bridge *b);                /* 收藏所选里可收藏且未收藏的，返回已发起条数 */
int bridge_sel_ids(const bridge *b, const char **out, int cap);
int bridge_sel_ids_all(const bridge *b, const char **out, int cap);
int bridge_sel_total(const bridge *b);
/* E2EE 运行模式（来源 e2ee_active 为 1）：转发入口隐藏（同 iOS canForward） */
bool bridge_e2ee_active(const bridge *b);
/* 当前会话能否发（FR-027，cc_send_check）：CC_SEND_OK、CC_SEND_DENY_E2EE（桌面端不支持加密会话）、CC_SEND_DENY_MODE_UNKNOWN
 * （运行模式还没取到，取到后自动放行）；没打开会话或来源不支持时为 CC_SEND_OK（各发送入口另有判断）。每次调用现查，
 * 核心推 CC_EV_CHAT_SETTINGS 后自然变化。界面据此把发送按钮置灰并说明原因，不自己排队被拒的文字 */
int bridge_send_check(const bridge *b);
/* 模式未知且最近一次会话列表同步失败（取不到设置）：界面给“重试”，调 bridge_list_sync */
bool bridge_send_retry_needed(const bridge *b);
/* 去首尾空白后的 [*a, *b)：空白集合同核心 cc_utf8_trim_space（U+0009–000D、空格、U+0085、U+00A0、U+1680、U+2000–200B、
 * U+2028、U+2029、U+202F、U+205F、U+3000） */
void bridge_utf8_trim(const char *t, int n, int *a, int *b);
/* 简单大小写折叠（拉丁含扩展 A、希腊、西里尔；词尾 ς 同 σ），其余原样 */
uint32_t bridge_fold_cp(uint32_t c);
/* 转发目标：会话列表里除来源会话、对方已注销的私聊之外的（收藏夹在内） */
bool bridge_forward_target_ok(const bridge *b, const vm_chat *c, const char *from_room);
/* 目标搜索：q 去首尾 Unicode 空白后为空恒真；否则名称或备注包含 q（按 bridge_fold_cp 不区分大小写） */
bool bridge_chat_match(const vm_chat *c, const char *q);
/* 转发：把当前会话里的 ids（调用方按时间线顺序给出，1..BRIDGE_FWD_MSGS_MAX 条）依次转发到每个目标，note 非空（去首尾空白）
 * 时每个目标在转发之后再发一条普通消息。目标 1..BRIDGE_FWD_TARGETS_MAX 个，各目标并行、目标内串行（上一条确认发出才提交
 * 下一条）；一个目标里有一条失败，该目标剩下的转发与附言都不再发，该目标算失败（已发出的保留；同 iOS
 * MessageForwardController.submit）。进入过 UNCERTAIN 的请求以取消结束时按不确定算。全部目标结束后给出一条
 * BRIDGE_OP_FORWARD 结果（不随换会话作废）；只有被取消且有成功的目标时为 PARTIAL、fail 为 CANCELLED（提示成功的部分）。
 * 正在退出、来源不支持、参数不合法、同时在途的转发已满或一个请求都没受理时返回 false */
#define BRIDGE_FWD_TARGETS_MAX 20
#define BRIDGE_FWD_MSGS_MAX 100
bool bridge_forward(bridge *b, const char *const *ids, int n, const char *const *targets, int nt, const char *note);
/* 同 bridge_forward，另带发送前翻译的结果：note 是译文，note_original 是译前原文（随附言一起发给服务端，只有发送人自己看得到），
 * note_plain 是发给“不翻译的目标”（收藏夹）的原文附言；note_original 为 NULL 时与 bridge_forward 相同 */
bool bridge_forward_ex(bridge *b, const char *const *ids, int n, const char *const *targets, int nt, const char *note,
                       const char *note_original, const char *note_plain);
int bridge_forward_pending(const bridge *b);   /* 在途的转发批次数（单测） */

/* ---- 022 T032：附件（规则同 chatly_core.h cc_send_files / cc_attachment_download） ---- */
#define BRIDGE_ATTACH_MAX 32
/* 当前会话能否发附件：有会话、对方未注销、没有在退出、来源支持 send_files */
bool bridge_can_attach(const bridge *b);
/* 发附件（一条消息，正文与引用可选；original 为 true 时图片发原图）。paths 1..BRIDGE_ATTACH_MAX 个；不受理返回 false
 * （调用方保留托盘）。受理后时间线出现上传中的待发行，进度见 bridge_upload_progress；上传阶段失败推 BRIDGE_OP_UPLOAD */
bool bridge_send_files(bridge *b, const char *const *paths, int n, const char *text, const char *quoted_id, bool original);
/* 同 bridge_send_files，另带说明文字的译前原文（发送前翻译：text 是译文）；original_text 需要有正文才有意义 */
bool bridge_send_files_ex(bridge *b, const char *const *paths, int n, const char *text, const char *quoted_id, bool original,
                          const char *original_text);
/* 上传中的待发行的进度（字节，跨全部文件；total 0 = 还不知道）。没有在途上传返回 false */
bool bridge_upload_progress(const bridge *b, const char *local_id, int64_t *done, int64_t *total);
/* 取消上传（待发行变为失败，可重发或丢弃）；没有在途上传返回 false */
bool bridge_upload_cancel(bridge *b, const char *local_id);
/* 上传记录全在上传（没有位置记新的）：bridge_send_files / 附件重发此时不受理（T032 复核 L5） */
bool bridge_upload_busy(const bridge *b);
/* 下载状态（按会话 + 附件 key；最多记 BRIDGE_DL_MAX 个，最旧的已结束的先忘掉） */
enum { BRIDGE_DL_NONE = 0, BRIDGE_DL_RUNNING = 1, BRIDGE_DL_DONE = 2, BRIDGE_DL_FAILED = 3 };
#define BRIDGE_DL_MAX 16
typedef struct {
    int state;                 /* BRIDGE_DL_* */
    int64_t done, total;       /* total 0 = 不知道 */
    char path[1024];           /* 完成后的最终路径（“在文件夹中显示”、复制用） */
} bridge_dl;
/* 当前会话里消息 m（第一个附件）的下载状态；没有记录返回 NULL */
const bridge_dl *bridge_download_state(const bridge *b, const vm_msg *m);
/* 下载当前会话里的消息 msg_id 的第一个附件。dest_path 为 NULL 时放进下载目录（另存为时为用户选的路径）；then 为
 * BRIDGE_DL_THEN_*。已在下载的不重复提交（返回 true）；正在退出、没有附件、已记满（都在下载）或来源不受理返回 false */
bool bridge_download(bridge *b, const char *msg_id, const char *dest_path, int then);
/* 相册（022 B4）：消息的第 idx 个图片附件的视图（复制整条消息，att_* 换成该附件；idx 越界或不是相册返回 m 本身，out 可为 NULL 时同）。
 * 视图只在本帧用（指针指向核心快照）。按 idx 下载 / 取消用 *_att 版本，其余按 att_key 查状态的接口（bridge_download_state、
 * bridge_attachment_path）直接收视图 */
const vm_msg *bridge_media_view(const vm_msg *m, int idx, vm_msg *out);

/* 头像来源 → 图片管线请求（cc_image_ref）：owner 须为 [A-Za-z0-9_-]{1,256}，key 与 url 至少一个非空；
 * version = key，否则 "url:" + url（连同前缀不超过 1024 字节、不含控制字符）；ver 放 version 的存储（cap ≥ 1100）。
 * 不合法（没有来源、owner 非法、version 太长）返回 false，调用方画首字母。 */
#define BRIDGE_AVATAR_MAX_PX 128   /* 头像最大显示 110 点，按 128 像素边长请求（缓存键含 max_px，全界面统一一个值） */
bool bridge_avatar_ref(const vm_avsrc *s, cc_image_ref *out, char *ver, size_t cap);
/* 由 bridge 填 vm 时用：来源不全（缺 owner 或 key 与 url 都空）给 kind 0 */
vm_avsrc bridge_avsrc(int kind, const char *owner, const char *key, const char *url);
bool bridge_download_att(bridge *b, const char *msg_id, int idx, const char *dest_path, int then);
bool bridge_download_cancel_att(bridge *b, const char *msg_id, int idx);
/* 取消下载（删 .part，推 BRIDGE_OP_DOWNLOAD CANCELLED）；没有在途下载返回 false */
bool bridge_download_cancel(bridge *b, const char *msg_id);
/* 消息附件在本机的文件：上传中的待发行为本机原文件，已下载完成的为下载路径；都没有为 NULL */
const char *bridge_attachment_path(const bridge *b, const vm_msg *m);
/* bridge_attachment_path 的查找顺序：本机文件（自己发的）→ 手动下载完成的 → 核心自动下载的缓存（022 T050；按 房间 + key 缓存查询结果，
 * 没有的 1 秒后再查，有的 30 秒后复查；清理缓存或换账号后作废）。bridge_attachment_cache_reset 供清理完成后使用 */
void bridge_attachment_cache_reset(bridge *b);
bool bridge_auto_download_dest(const bridge *b, const vm_msg *m, bool is_media, char *out, size_t cap);
/* 下载完成后给文件打来源标记的函数（平台层 plat_mark_downloaded，由 main 注入；NULL 不打）。失败只记日志，不影响下载 */
void bridge_set_download_mark(bool (*fn)(const char *path));
/* 忘掉一条已结束的下载记录（文件已被移走或删除时回到“没下载”；T032 复核 L6）；正在下载的不动，返回 false */
bool bridge_download_forget(bridge *b, const vm_msg *m);
/* 附件名 → 本机文件名（规则同核心 cc_at_safe_name；T032 复核 M3）：只取最后一段；控制字符与 <>:"/\|?* 换成 _；去掉首尾空白与
 * 结尾的点和空格；Windows 保留设备名（CON、PRN、AUX、NUL、CONIN$、CONOUT$、COM0–9、LPT0–9 与上标 ¹²³，按第一个点之前的部分、
 * 不分大小写）前面加 _；最多 200 字节（按 UTF-8 字符边界截主名、保留扩展名），给核心的 .chatly-part 与“ (n)”留出余量；
 * 空名、“.”“..”用 fallback（NULL 为 file） */
#define BRIDGE_FILE_NAME_MAX 200
void bridge_safe_file_name(const char *name, const char *fallback, char *out, size_t cap);
/* 上传失败的本地规则文案（mediaFailure*），reason 不认识时为 NULL */
const char *bridge_upload_reason_text(const char *reason, int64_t limit, char *buf, size_t cap);

/* ---- 022 T034：表情面板（最近使用）与贴纸（规则同 iOS / 设计稿 ui-v4 chat.js：最近使用 16 个，点表情插入输入框，
 * 点贴纸直接发送；贴纸按服务端 011 FR-020，image 部件 extra.sticker{pack_id,item_id}） ----
 * 最近使用按账号存（chat_state 保留键，核心按账号目录落盘、退出登录不删）；来源不支持或没登录时只在内存（换账号清空）。
 * 贴纸来源：核心还没有贴纸包列表接口（缺口登记在 022 T034），面板里的贴纸 = 本账号最近发过的 + 当前会话窗口里出现过的
 * （按 item_id 去重），发送时复用原附件 key（服务端只校验 key 已提交、贴纸存在且本人已添加该包）。 */
#define BRIDGE_RECENT_KEY "ui-emoji-recent"
#define BRIDGE_RECENT_EMOJI_MAX 16
#define BRIDGE_RECENT_STICKER_MAX 16
#define BRIDGE_STICKERS_MAX 24
typedef struct {
    char room[257];   /* 附件所在会话（取缩略图用：cc_image_request owner） */
    char key[257], thumb[257];
    char name[128], mime[48];
    int64_t size;     /* -1 / 0 不知道 */
    int w, h;
    char pack[64], item[64];
    bool packed;      /* 来自我的贴纸包：key 是贴纸包里的原图对象键（图用 CC_IMAGE_STICKER：owner = pack，version = key），
                       * 发送走 cc_send_sticker；room 只记发送时所在会话，不限发送会话 */
} bridge_sticker;
/* 最近使用的表情（新的在前，最多 BRIDGE_RECENT_EMOJI_MAX 个；只收设计稿表情清单里面板可用的）：返回个数，out[i] 指向
 * bridge 内部的副本（下一次 push / 账号重置前有效） */
int bridge_recent_emoji(bridge *b, const char **out, int cap);
/* 用了一个表情：放到最前、去重、截到上限，写回来源。不在清单里的不记，返回 false */
bool bridge_recent_emoji_push(bridge *b, const char *utf8);
/* 面板里的贴纸：最近发过的在前（含别的会话的），再接当前会话窗口里本人发过的贴纸消息（按 item 去重），最多 cap 个。
 * 别人发的不列：可能来自没添加的贴纸包（T033/T034 复核 2） */
int bridge_stickers(bridge *b, bridge_sticker *out, int cap);
/* 消息 m（当前会话）是贴纸且附件已在服务端：填 out，返回 true */
bool bridge_sticker_from_msg(const bridge *b, const vm_msg *m, bridge_sticker *out);
/* 能否发贴纸：同 bridge_can_attach 的会话条件，来源支持 send_sticker */
bool bridge_can_send_sticker(const bridge *b);
/* 这个贴纸能否发到当前会话：只能发回它原来的会话（st->room；key 与缩略图 key 属于那个会话，发到别处服务端拒绝；
 * T033/T034 复核 1，贴纸包接口接入 v4 后改按贴纸包发送） */
bool bridge_sticker_sendable(const bridge *b, const bridge_sticker *st);
/* 在途的贴纸发送已满（8 个）：bridge_send_sticker 会拒绝，调用方提示稍后再试 */
bool bridge_sticker_busy_full(bridge *b);
/* 发送贴纸到当前会话（quoted_id 可为 NULL）：服务端收下后记进最近使用；结果失败经 bridge_take_op_result（BRIDGE_OP_STICKER）。
 * 正在退出、没有会话、来源不支持、不是本会话的贴纸（bridge_sticker_sendable）、在途已满或参数不全返回 false */
bool bridge_send_sticker(bridge *b, const bridge_sticker *st, const char *quoted_id);
/* attachments_json（cc_send_in）：[{"type":"image","key","name"?,"mime"?,"size"?,"width"?,"height"?,"thumbnail_key"?,
 * "extra":{"sticker":{"pack_id","item_id"}}}]。放不下或参数不全返回 false */
bool bridge_sticker_json(const bridge_sticker *st, char *out, size_t cap);
/* 最近使用的存储格式：{"v":1,"emoji":[…],"stickers":[{…}]}（纯函数，单测用）。parse 丢掉不合法的条目，返回 true 表示是这个格式 */
bool bridge_recent_parse(const char *json, char emoji[][32], int *nemoji, bridge_sticker *stk, int *nstk);
bool bridge_recent_write(char emoji[][32], int nemoji, const bridge_sticker *stk, int nstk, char *out, size_t cap);

/* ---- 022 T034：我的贴纸包与可添加的贴纸包（核心 cc_sticker_packs_*）----
 * 我的贴纸包：首次取用时读缓存并拉服务端（bridge_packs_ensure），变化（CC_EV_STICKER_PACKS）自动重取；返回的指针在下一次
 * bridge_sync 或下一次重取前有效（界面每帧重取）。可添加的包 / 搜索结果（目录）：bridge_catalog_query 提交，新的查询作废旧的。
 * 添加 / 移除成功后核心整表重拉并推事件；失败经 bridge_take_op_result（BRIDGE_OP_STKPACK）给出提示。 */
enum { BRIDGE_PK_IDLE = 0, BRIDGE_PK_LOADING = 1, BRIDGE_PK_READY = 2, BRIDGE_PK_FAILED = 3 };
#define BRIDGE_PACKS_MAX 200
typedef struct {
    const char *id, *name, *desc;   /* 都不为 NULL（没有为空串） */
    const char *icon;               /* icon_object_key，没有为空串（用包里第一个贴纸） */
    int count;                      /* 贴纸个数（目录里不知道为 -1） */
    bool added;                     /* 已添加（按我的贴纸包算） */
} bridge_pack;
typedef struct { const char *id, *name, *key; } bridge_pack_item;   /* key 为空串：没有原图，显示占位、不能发送 */
bool bridge_packs_supported(const bridge *b);
/* 还没加载过（服务端）或上次失败时提交一次加载；读缓存立即生效。可每帧调用 */
void bridge_packs_ensure(bridge *b);
int bridge_packs_state(const bridge *b);
/* 我的贴纸包（服务端顺序）：返回个数，*out 指向内部数组 */
int bridge_my_packs(bridge *b, const bridge_pack **out);
/* 第 i 个包的贴纸（个数为 bridge_pack.count）；越界为 NULL */
const bridge_pack_item *bridge_pack_items(bridge *b, int i);
/* 我的贴纸包里是否有这个贴纸（有原图）；it 可为 NULL */
bool bridge_pack_has_item(bridge *b, const char *pack_id, const char *item_id, const bridge_pack_item **it);
/* 目录：keyword 为 NULL / 空白时列出可添加的包，否则搜索（去首尾空白，最长 256 字节）。与上次相同且没失败时不重复提交；
 * force 为 true 时强制重新提交（重试）。来源不支持时状态保持 IDLE */
void bridge_catalog_query(bridge *b, const char *keyword, bool force);
int bridge_catalog_state(const bridge *b);
int bridge_catalog(bridge *b, const bridge_pack **out);
/* 添加 / 移除：同一个包在途时返回 false；来源不支持、参数不合法也返回 false */
bool bridge_pack_set(bridge *b, const char *pack_id, bool add);
bool bridge_pack_busy(const bridge *b, const char *pack_id);

/* ---- 022 T050：本机缓存占用（bridge_storage.c）----
 * 统计与清理都是核心的异步命令：界面每帧可调 bridge_storage_refresh（未取过或上次失败时提交一次），读 bridge_storage_get。
 * 清理 bridge_storage_clear(mask)：在途时返回 false；完成后用清理后的各类字节数更新统计，并给出一次性结果
 * （bridge_storage_take_result：释放的字节数，或失败）。换账号时清空。 */
typedef struct { uint64_t images, downloads, media, stickers, other, asr, total; } bridge_storage;
bool bridge_storage_supported(const bridge *b);
void bridge_storage_refresh(bridge *b, bool force);
int bridge_storage_state(const bridge *b);   /* BRIDGE_PK_* 同含义：IDLE 未取、LOADING、READY、FAILED */
const bridge_storage *bridge_storage_get(const bridge *b);   /* 没取到为 NULL */
bool bridge_storage_clear(bridge *b, unsigned mask);
bool bridge_storage_clearing(const bridge *b);
/* 取走清理结果：有结果返回 true（*ok 为是否成功，*freed 为释放的字节数）；没有返回 false */
bool bridge_storage_take_result(bridge *b, bool *ok, uint64_t *freed);

/* 真实核心作为数据来源（bridge_core.c） */
void bridge_source_from_core(bridge_source *out, cc_core *core);
