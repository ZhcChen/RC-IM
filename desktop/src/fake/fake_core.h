/* 假核心（022 T087）：从 JSON 夹具产出与真实核心同一种视图快照——把会话与消息写成服务端形状的 JSON 行，
 * 交给核心公开的快照构造接口（cc_chat_list_view_create / cc_timeline_view_create，解码规则与核心相同），
 * 代号由假核心自己递增；释放用核心的 cc_chat_list_release / cc_timeline_release。
 * 命令（发送、重发、回应、静音、通知、进入会话）在内存里模拟，发送状态推进与自动回复按 bridge_sync 传入的时间推进
 * （确定性，便于无头截图）。
 *
 * 用途：cui_shot 场景、离线演示（窗口程序在登录页接入前）与 ui_tests。夹具格式见 desktop/tests/fixtures/ui/demo.json。
 * 快照本身不引用假核心；但 bridge 的视图模型会引用夹具里的展示字段，所以先 bridge_destroy 再 fake_core_destroy。
 * 只在界面线程使用。 */
#pragma once
#include "bridge.h"

typedef struct fake_core fake_core;

/* 读取夹具；失败返回 NULL 并写入 err。 */
fake_core *fake_core_load(const char *path, char *err, size_t err_cap);
fake_core *fake_core_parse(const char *json, size_t len, char *err, size_t err_cap);
void fake_core_destroy(fake_core *fk);

/* 填写 bridge 的数据来源（快照、展示补充字段、命令、模拟时钟） */
void fake_core_source(fake_core *fk, bridge_source *out);
/* 夹具指定的初始会话（"open"），没有为 NULL */
const char *fake_core_initial_room(const fake_core *fk);

/* ---- 022 T022 / T023：失败注入与观察（ui_tests、cui_shot 用） ----
 * 夹具可选字段：根上 "auto_dates"（按消息日期自动插入日期分隔）、"today"（ISO，“今天”的基准）、"folders_json"（自定义分组原文）、
 * "page"（向前翻页每页条数，默认 20）、"older_delay"（翻页耗时秒，默认 0.3）；会话 "history"（在夹具消息前生成历史）、
 * ui 里 "archived"、"detached"（定位窗口）、"window"（初始只显示最近几条）。 */
/* 接下来 n 次列表操作（置顶、归档、静音、标为已读 / 未读）乐观生效后 0.2 秒撤回并推 FAILED */
void fake_core_fail_ops(fake_core *fk, int n);
/* 接下来 n 次向前翻页失败（窗口不变，快照 error 置 CC_ERR_NETWORK） */
void fake_core_fail_older(fake_core *fk, int n);
/* 会话列表快照的 CC_VIEW_* 与 error（模拟同步中、同步失败） */
void fake_core_set_list_state(fake_core *fk, uint32_t flags, int32_t error);
typedef struct {
    int calls, left;           /* read_update 调用次数、其中离开会话的次数 */
    char room[128], visible_id[128];
    bool active, visible, context, at_latest;
} fake_read_state;
/* 最近一次已读上报条件 */
void fake_core_read_state(const fake_core *fk, fake_read_state *out);
/* 对方发来一条消息（服务端 id “in-N”）；不在该会话时加未读 */
bool fake_core_incoming(fake_core *fk, const char *room, const char *text);
/* 对方发来带链接预览快照的文字消息（022 T035）：link_preview_json 为 extra.link_preview 对象的 JSON */
bool fake_core_incoming_link(fake_core *fk, const char *room, const char *text, const char *link_preview_json);
/* 时间线窗口起点（前面还有多少条没露出来），会话不存在为 -1 */
int fake_core_window_start(const fake_core *fk, const char *room);
/* ---- 022 T032：附件 ----
 * 上传：同核心形状的待发行（key 为空串、local_path 为本机路径；全是图片时 message_type image），每 0.1 秒推一次
 * CC_EV_UPLOAD_PROGRESS，attach_secs 秒传完后附件 key 取文件名（假图片来源按它在样本目录里找图），之后同发送状态推进。
 * 下载：每 0.1 秒推 CC_EV_DOWNLOAD_PROGRESS，完成推 DONE {"room_id","key","path"}（path 为 dest 或 <下载目录>/<name>；
 * 不写磁盘）。cc_cancel 取消两者（以 CANCELLED 失败；上传的待发行变失败）。 */
void fake_core_set_attach_secs(fake_core *fk, double secs);
void fake_core_set_download_dir(fake_core *fk, const char *dir);
/* 下一次发附件按本地规则拒绝（reason 同核心；limit 个数或 MB；file_index -1 为整体） */
void fake_core_reject_upload(fake_core *fk, const char *reason, int64_t limit, int file_index);
/* 接下来 n 次上传在一半时失败（stage put，5xx）；接下来 n 次下载失败（offline） */
void fake_core_fail_upload(fake_core *fk, int n);
void fake_core_fail_download(fake_core *fk, int n);
int fake_core_upload_calls(const fake_core *fk);
int fake_core_download_calls(const fake_core *fk);
/* 最近一次发附件的参数（文件数、原图、正文、引用）与最近一次下载的 key、dest（没有为空串） */
void fake_core_last_upload(const fake_core *fk, int *n, bool *original, const char **text, const char **quoted);
void fake_core_last_download(const fake_core *fk, const char **key, const char **dest);
/* 消息的发送状态（CC_DELIVERY_*）；不存在为 -1 */
int fake_core_msg_delivery(const fake_core *fk, const char *room, const char *id);
/* 测试用：窗口改从 id 之后开始（模拟所选消息滑出窗口；独立复核 低1） */
bool fake_core_window_after(fake_core *fk, const char *room, const char *id);
bool fake_core_chat_flags(const fake_core *fk, const char *room, bool *pinned, bool *archived, bool *marked, bool *muted, int *unread);
/* T022/T023 复核：接下来 n 次发送不受理（send_text 返回 0）；对方已读水位前进到 iso（推 CC_EV_READ_PEER）；
 * 时间线当前来源（夹具 ui.offline > 0 的会话先给不含末尾 offline 条的缓存，进入会话 server_delay 秒后合并服务端页）。
 * 夹具 ui.newer：定位窗口（detached）之后还有几条（向后翻页 / 回到最新再露出，回到最新为异步）；
 * chat.notification_settings：通知档位；ui.peer_read_until：对方已读水位（ISO） */
void fake_core_fail_send(fake_core *fk, int n);
bool fake_core_peer_read(fake_core *fk, const char *room, const char *iso);
bool fake_core_timeline_source(const fake_core *fk, const char *room, int *source);
/* 会话的通知档位（CC_NOTIFY_*），不存在为 -1；本人在别的设备发了一条（服务端 id “od-N”） */
int fake_core_notify_mode(const fake_core *fk, const char *room);
/* 自定义分组命令：接下来 n 次失败；已受理的命令次数（含失败的） */
void fake_core_fail_folder(fake_core *fk, int n);
int fake_core_folder_calls(const fake_core *fk);
/* 定时静音到期时间（墙钟毫秒），没有 / 一直静音为 0 */
int64_t fake_core_muted_until(const fake_core *fk, const char *room);
bool fake_core_own_from_other_device(fake_core *fk, const char *room, const char *text);

/* ---- 022 T030：撤回与删除、对方操作记录 ----
 * 夹具：根 "entitlements":{"view_recalled":bool,"peer_history":bool}（保留原文 / 对方清空保留）、"relay_only"（仅自己删除只做本地）、
 * "op_delay"（撤回 / 删除完成耗时秒，默认 0.2）；会话 ui "role"（owner / admin / member）、"owner_id"、"peer_notice"
 * （friend_removed / chat_deleted / history_cleared，需 peer_history）；消息可带 is_deleted / deleted_reason / recalled_by_admin。
 * 撤回规则同服务端：自己的消息；群主可撤回他人的；管理员可撤回群主以外的（群主的 skipped owner_message）；其余 forbidden。 */
/* 接下来 n 次撤回 / 删除 / 删除聊天失败（fail_kind 为 CC_FAIL_*）；失败前先让前 apply_first 条生效并在 payload 里列出 */
void fake_core_fail_msg_ops(fake_core *fk, int n, int fail_kind, int apply_first);
int fake_core_msg_op_calls(const fake_core *fk);
int fake_core_read_all_calls(const fake_core *fk);   /* 全部已读调用次数 */
bool fake_core_chat_removed(const fake_core *fk, const char *room);
/* 消息还在（未被仅自己删除）时返回 true，并给出删除状态 */
bool fake_core_msg_state(const fake_core *fk, const char *room, const char *id, bool *deleted, int *reason);

/* ---- 022 T030：编辑消息、会话草稿、列表行发送状态 ----
 * 编辑：规则同 cc_msg_edit_check（relay_only 夹具拒绝）；正文没变立即 DONE unchanged，否则 op_delay 秒后改正文、置 is_edited
 * 并推 DONE（末条时列表预览同改）；消息已删除时推 FAILED 400 / 42201。夹具消息可带 is_edited。
 * 草稿：同 cc_draft_get / cc_draft_set（账号代次从 1 开始，代次不符 ABORTED；空白等于删除；摘要变了才重新发布列表）；
 * 夹具会话 ui.draft 为初始草稿。列表行 last_delivery：末条是本人待发行时取它的状态，否则按夹具 ui.last_status
 * （pending / failed / uncertain）。 */
/* 接下来 n 次编辑失败：fail_kind 为 CC_FAIL_*，http_status / code / server_message 写进 FAILED payload */
void fake_core_fail_edits(fake_core *fk, int n, int fail_kind, int http_status, int code, const char *server_message);
int fake_core_edit_calls(const fake_core *fk);
/* 消息当前正文与是否已编辑；消息不存在返回 false */
bool fake_core_msg_text(const fake_core *fk, const char *room, const char *id, const char **text, bool *edited);
/* 模拟换账号：代次 +1（之后带旧代次的草稿写入被拒） */
void fake_core_bump_draft_epoch(fake_core *fk);
uint64_t fake_core_draft_epoch(const fake_core *fk);
/* 会话的草稿全文（没有为 NULL）与草稿写入调用次数 */
const char *fake_core_draft(const fake_core *fk, const char *room);
int fake_core_draft_calls(const fake_core *fk);
/* D14：界面对核心的输入状态调用记录（"in:<room>:1|0"、"stop:<room>|*"，按先后；最多 16 条），返回条数；i 越界返回 NULL */
int fake_core_typing_count(const fake_core *fk);
const char *fake_core_typing_at(const fake_core *fk, int i);
/* 他端编辑（WS message_update）：改正文、置已编辑 */
bool fake_core_remote_edit(fake_core *fk, const char *room, const char *id, const char *text);
/* 别的设备撤回 / 删除（reason 为 CC_DEL_*；有保留权益时留原文 = 保留占位），reason < 0：仅自己删除（行消失） */
bool fake_core_remote_delete(fake_core *fk, const char *room, const char *id, int reason);
/* cc_cancel 调用次数（在途的编辑被取消时推 FAILED cancelled） */
int fake_core_cancel_calls(const fake_core *fk);
/* 撤回 / 删除 / 编辑的完成耗时（秒；夹具 op_delay） */
void fake_core_set_op_delay(fake_core *fk, double seconds);
/* 接下来 n 次发送在状态推进时变成失败（列表行 last_delivery = FAILED） */
void fake_core_fail_delivery(fake_core *fk, int n);

/* ---- 022 T025 / T031：资料、群资料与成员、在线状态、共享媒体；表情回应、置顶、收藏、已读详情、跳转 ----
 * 夹具：会话 ui "group_lazy"（群资料要 group_load 之后才有，之前角色 UNKNOWN、@所有人 -1）、"presence_lazy"（第一次查询后才有
 * 在线状态缓存并推 PRESENCE；其余会话 set_presence 之前没有缓存，按 ui.online / last_seen 显示）、"announcement"、"last_seen_min"、
 * "pinned_preview"（没有置顶消息时合成一条置顶 “pin-preview”）；会话 entry "members"：[{user_id, username, nickname, friend_remark（可无；非空白时优先于昵称）, role}]；
 * 根 "shared"：media_av（图片条数）、files（title、size 字节）；根 "fav_page"（收藏列表每页条数）；消息 reactions（数组，服务端真值：
 * 同真实服务端历史不带回应，reactions_load / 本人切换 / remote_react 之后才进时间线快照，T031 独立复核 M1）、
 * is_pinned、favorited、reads {readers:[{user_id, nickname, read_min, approximate}], restricted, restricted_reason}。
 * 群资料加载、回应、置顶、收藏在 op_delay 秒后完成（回应不做乐观更新），完成时推对应的缓存事件；用户资料、在线状态、共享媒体、
 * 置顶列表、收藏列表、已读详情、跳转立即完成。 */
/* 接下来 n 次回应 / 置顶 / 收藏 / 已读详情失败（fail_kind 为 CC_FAIL_*，http_status 写进 payload） */
void fake_core_fail_extras(fake_core *fk, int n, int fail_kind, int http_status);
/* 接下来 n 次群资料加载（cc_group_load）离线失败（T031 独立复核 M2） */
void fake_core_fail_group(fake_core *fk, int n);
/* 调用次数：what 为 group_load / profile_load / presence_query / media_load / reaction_toggle / reactions_load / message_pin /
 * pinned_load / message_favorite / favorites_load / read_details / jump；不认得为 -1 */
int fake_core_extra_calls(const fake_core *fk, const char *what);
/* 消息的回应个数、是否置顶、收藏状态（1 / 0 / -1） */
bool fake_core_msg_extras(const fake_core *fk, const char *room, const char *id, int *nreact, bool *pinned, int *fav);
/* 改对方在线状态（之后 cc_presence_get 有缓存，推 CC_EV_PRESENCE）；他端改了回应（reaction_update，直接改并重新发布时间线） */
bool fake_core_set_presence(fake_core *fk, const char *room, bool online, int last_seen_min);
bool fake_core_remote_react(fake_core *fk, const char *room, const char *id, const char *key, int count);
/* ---- 022 T030：引用回复与转发 ----
 * 引用：同发送文字，另写 quoted_message（被引用消息被撤回后写 is_deleted）；转发：复制来源的正文、类型、部件，写 forward_message
 * （再转发保留最初来源）。两者在状态推进时按请求号推 DONE（state sent）/ FAILED（fail、status）。对方已注销、已删除的会话不受理。 */
/* 接下来 n 次转发在状态推进时失败（fail_kind 为 CC_FAIL_*；超时 / 断线 / 5xx 为不确定，其余为失败） */
/* （复核低3）fail_kind 为 CC_FAIL_CANCELLED 且 http_status < 0：模拟会话层已送出后被取消（先推 SEND_STATE 不确定，再以 CANCELLED 失败） */
void fake_core_fail_forward(fake_core *fk, int n, int fail_kind, int http_status);
/* 复核中1：接下来 n 次文字发送（含转发附言）在状态推进时失败；文字发送调用次数 */
void fake_core_fail_text(fake_core *fk, int n, int fail_kind, int http_status);
int fake_core_text_calls(const fake_core *fk);
/* 复核低2：E2EE 运行状态（桥接层据此隐藏转发入口） */
void fake_core_set_e2ee(fake_core *fk, bool on);
/* FR-027：cc_send_check 结果（CC_SEND_OK / DENY_E2EE / DENY_MODE_UNKNOWN，推 CC_EV_CHAT_SETTINGS）；sync_fixes：之后会话列表同步
 * 时变回 OK。不 OK 时文字 / 附件发送返回 0，模式未知时编辑核对为 CC_EDIT_DENY_MODE_UNKNOWN。push_synced：推一次同步结束（code ≠ 0 失败） */
void fake_core_set_send_check(fake_core *fk, int v, bool sync_fixes);
void fake_core_push_synced(fake_core *fk, int code);
int fake_core_sync_calls(const fake_core *fk);
/* 删除聊天（cc_chat_delete）调用次数与最近一次的 for_both（022 T035 后续） */
int fake_core_delete_calls(const fake_core *fk, bool *last_for_both);
/* 022 T035：会话工具（夹具有 "tools" 时启用）。fail：接下来 n 次命令以 fail_kind（CC_FAIL_*，0 为离线）/ HTTP 状态失败；
 * config：翻译服务可用、翻译失败的 HTTP 状态（0 正常）、搜索不可用（0 正常 / 1 e2ee / 2 relay_only）；calls：各命令的调用次数
 * （poll_create poll_load poll_vote poll_unvote poll_close search tr_status translate room_tr link clear send_preview） */
void fake_core_tools_fail(fake_core *fk, int n, int fail_kind, int http_status);
/* 发送前翻译权益（022 FR-030）：tier 为 CC_SEND_TR_*；src / tgt 为默认语言对（NULL 或空为 zh → es） */
void fake_core_tools_send_translation(fake_core *fk, int tier, const char *src, const char *tgt);
void fake_core_tools_config(fake_core *fk, int translate_available, int translate_fail_status, int search_unavailable);
int fake_core_tools_calls(const fake_core *fk, const char *what);
const char *fake_core_tools_last_token(const fake_core *fk);
const char *fake_core_tools_last_tr_ctx(const fake_core *fk);
bool fake_core_poll_state(const fake_core *fk, const char *id, int *votes_total, bool *closed, int *nmine);
int fake_core_forward_calls(const fake_core *fk);
int fake_core_quote_calls(const fake_core *fk);
/* 022 T034：接下来 n 次贴纸发送在状态推进时被服务端拒绝（HTTP 状态、业务码、说明；状态 0 模拟被取消）；贴纸发送调用次数与最近一次的附件 JSON；
 * 账号级本机偏好（chat_state）模拟没登录（get / set 失败）与按键读出当前存的 JSON（没有为 NULL） */
void fake_core_fail_sticker(fake_core *fk, int n, int http_status, int code, const char *msg);
int fake_core_sticker_calls(const fake_core *fk);
const char *fake_core_last_sticker(const fake_core *fk);
void fake_core_chat_state_off(fake_core *fk, bool off);
const char *fake_core_chat_state(const fake_core *fk, const char *key);   /* 当前账号的 */
/* T033/T034 复核：换账号（chat_state 按账号分开；只改 self_id，会话数据不动）、显式添加贴纸包、被服务端规则拒绝的贴纸次数、
 * 发送成功后把 local-… 换成服务端 id（同真实核心；默认关） */
void fake_core_set_self(fake_core *fk, const char *self_id);
void fake_core_own_pack(fake_core *fk, const char *pack);
/* 022 T034 贴纸包（fake_stkpack.c）：接下来 n 次失败（加载 / 添加移除 / 目录）、原图取不到（reason 为 sticker_not_found /
 * sticker_fetch / sticker_format）；调用计数（0 加载 1 可添加 2 搜索 3 添加 4 移除 5 按包发送）与最近一次搜索词 / 发送 */
void fake_core_fail_packs(fake_core *fk, int load, int cmd, int avail);
void fake_core_fail_pack_send(fake_core *fk, int n, const char *reason);
int fake_core_pack_calls(const fake_core *fk, int which);
const char *fake_core_pack_last_search(const fake_core *fk);
const char *fake_core_pack_last_send(const fake_core *fk);
bool fake_core_pack_owned(const fake_core *fk, const char *id);
int fake_core_sticker_refused(const fake_core *fk);
void fake_core_set_server_ids(fake_core *fk, bool on);
/* 022 T050 缓存占用（fake_storage.c）：设各类字节数（图片、下载、语音视频、贴纸、其他）、接下来 n 次统计或清理失败、
 * 调用计数（0 统计 1 清理）、当前各类字节数（which 0–4） */
void fake_core_set_cache(fake_core *fk, uint64_t images, uint64_t downloads, uint64_t media, uint64_t stickers, uint64_t other);
void fake_core_fail_cache(fake_core *fk, int n);
/* 登记一个“已自动下载”的附件（房间、key、本机路径）；查询次数；清理下载 / 语音视频类别后失效 */
void fake_core_set_auto_download(fake_core *fk, const char *room, const char *key, const char *path);
int fake_core_adl_calls(const fake_core *fk);
int fake_core_cache_calls(const fake_core *fk, int which);
uint64_t fake_core_cache_bytes(const fake_core *fk, int which);
/* 只显示最近 n 条（更早的要向前翻页）；向前翻页的延迟（秒） */
void fake_core_set_window(fake_core *fk, const char *room, int n);
void fake_core_set_older_delay(fake_core *fk, double seconds);
/* 夹具 ui.offline 会话进入后服务端页到达的耗时（秒；夹具 server_delay，默认 0.3） */
void fake_core_set_server_delay(fake_core *fk, double seconds);
/* 消息的转发来源 id 与引用的 id（没有为 NULL）；消息不存在返回 false */
bool fake_core_msg_forward(const fake_core *fk, const char *room, const char *id, const char **fwd_id, const char **quoted_id);
int fake_core_msg_count(const fake_core *fk, const char *room);
const char *fake_core_last_msg_id(const fake_core *fk, const char *room);
/* ---- 022 T040：好友、申请、黑名单、我的二维码、举报（fake_friends.c；夹具根上有 "friends" 时启用，格式见该文件） ---- */
typedef struct {
    int calls;
    int target_type;   /* CC_REPORT_* */
    char target[64], room[64], reason[32], content[256];
    int nshots;
    bool recent;
} fake_fr_report;
/* 接下来 n 次好友命令（发申请、处理、备注、删除、私聊、拉黑、二维码重置、举报）失败：fail 为 CC_FAIL_*，status / code /
 * server_message 写进 payload；stage 非空时（举报）带截图阶段 */
void fake_core_fr_fail(fake_core *fk, int n, int fail, int status, int code, const char *server_message, const char *stage);
/* 接下来 n 次加载（好友、申请、黑名单、二维码、搜索）失败 */
void fake_core_fr_fail_loads(fake_core *fk, int n, int fail, int status);
/* 022 T050：接下来 n 次修改（设置修改、例外名单保存）失败（逐字段回滚）；接下来 n 次加载（设置、隐私政策、通知重置）失败；
 * 命令计数（0 加载 1 修改 2 通知重置 3 例外加载 4 例外保存 5 隐私政策） */
void fake_core_us_set_feature(fake_core *fk, int feature, bool on);   /* 权益开关（CC_FEAT_*） */
void fake_core_us_fail(fake_core *fk, int n, int status);
void fake_core_us_fail_loads(fake_core *fk, int n);
int fake_core_us_calls(const fake_core *fk, int kind);
/* 022 T050 账号页：接下来 n 次命令失败（status / 业务码）；接下来 n 次加载失败；命令计数（0 资料加载 1 改资料 2 换头像 3 改密码 4 设备列表
 * 5 下线设备 6 下线其他 7 登录记录 8 删除账号 9 反馈 10 协议）；文本（0 昵称 1 简介 2 最近反馈正文 3 反馈类别 4 头像路径 5 日志路径 6 密码）；
 * 数值（0 最近反馈截图数 1 设备数 2 已删除） */
int fake_core_sub_calls(const fake_core *fk);         /* 023：兑换提交次数 */
int fake_core_sub_last_reason(const fake_core *fk);   /* 023：最近一次结果 CC_REDEEM_*（没有 -1） */
void fake_core_acct_fail(fake_core *fk, int n, int status, int code);
void fake_core_acct_fail_loads(fake_core *fk, int n);
int fake_core_acct_calls(const fake_core *fk, int kind);
const char *fake_core_acct_text(const fake_core *fk, int what);
int fake_core_acct_value(const fake_core *fk, int what);
/* 模拟 WS 推来一条收到的申请（user_id 为已知用户），推 CC_EV_FRIEND_REQUESTS */
bool fake_core_fr_incoming(fake_core *fk, const char *request_id, const char *user_id, const char *message);
/* 调用次数：friends_load / requests_load / blocked_load / qr_load / qr_reset / search / request / accept / decline / withdraw /
 * remark / delete / chat / block / unblock / report；不认得为 0 */
int fake_core_fr_calls(const fake_core *fk, const char *what);
const fake_fr_report *fake_core_fr_last_report(const fake_core *fk);
/* 接下来 n 次读缓存（friends / requests / blocked / my_qr 的 _get）失败（返回负数），模拟加载成功但读不出 */
void fake_core_fr_fail_gets(fake_core *fk, int n);
/* 好友私聊（cc_friend_chat）返回的会话 ID（模拟私聊建好后出现在会话列表里） */
void fake_core_fr_set_chat_room(fake_core *fk, const char *user_id, const char *room);
/* 列表标为被核心截断：which 为 'f' 好友、'r' 申请、'b' 黑名单（缓存 JSON 与加载 DONE 都带 truncated） */
void fake_core_fr_set_truncated(fake_core *fk, char which, bool on);
/* 二维码内容（NULL 恢复默认）；下次加载 / 重置生效 */
void fake_core_fr_set_qr_content(fake_core *fk, const char *content);
int fake_core_fr_pending_ops(const fake_core *fk);
/* ---- 022 T041：群管理（fake_groups.c；夹具根上有 "groups" 时启用，格式见该文件） ---- */
/* 后台开关 group_member_profile_admin_only（1 开、0 关、-1 不知道）；同时推 CC_EV_CHAT_SETTINGS */
void fake_core_gr_set_profile_admin_only(fake_core *fk, int v);
enum { FG_MY, FG_INV, FG_CREATE, FG_UPDATE, FG_AVATAR, FG_ANN, FG_RULES, FG_RULE_SAVE, FG_RULE_DEL, FG_SETTINGS, FG_GMUTE, FG_LOGS,
       FG_TRANSFER, FG_LEAVE, FG_DISSOLVE, FG_ADMIN, FG_REMOVE, FG_MUTE, FG_MUTES, FG_ADD, FG_INVITE, FG_APPROVALS, FG_APPR_REVIEW,
       FG_INV_RESPOND, FG_JR, FG_JR_REVIEW, FG_APPLY, FG_JOIN, FG_LINKS, FG_LINK_CREATE, FG_LINK_RESET, FG_LINK_DELETE, FG_PREVIEW,
       FG_LINK_JOIN, FG_BAN, FG_UNBAN, FG_BANS, FG_KINDS };
/* 接下来 n 次群命令失败（fail 为 CC_FAIL_*，status / code / server_message 写进 payload）；接下来 n 次加载失败 */
void fake_core_gr_fail(fake_core *fk, int n, int fail, int status, int code, const char *server_message);
void fake_core_gr_fail_loads(fake_core *fk, int n, int fail, int status);
int fake_core_gr_calls(const fake_core *fk, int kind);   /* 按 FG_* 计数 */
/* 封禁名单每页最多 n 条（0 恢复为请求的 limit）：让小夹具也能测翻页 */
void fake_core_gr_bans_page(fake_core *fk, int n);
/* 封禁名单里有没有这个人（群 room） */
bool fake_core_gr_banned(const fake_core *fk, const char *room, const char *user_id);
int fake_core_gr_pending_ops(const fake_core *fk);
void fake_core_gr_set_truncated(fake_core *fk, char which, bool on);   /* 'g' 我的群、'i' 群邀请 */
/* 模拟服务端推来“本人已不在某群”：会话从列表去掉，推 CC_EV_GROUP_REMOVED times 次（reason left / dissolved / kicked） */
bool fake_core_gr_removed(fake_core *fk, const char *room, const char *reason, int times);
bool fake_core_gr_set_external_state(fake_core *fk, const char *code, const char *state);
/* 某群新增一条待处理入群申请（不推事件，界面重取列表后才看得到；测试“确认框打开期间新到的申请”） */
bool fake_core_gr_add_join_request(fake_core *fk, const char *room, const char *id, const char *applicant);
bool fake_core_gr_incoming_invite(fake_core *fk, const char *id, const char *room, const char *room_name, const char *inviter_name);
/* 观察：某群的禁言人数 'm'、群规数 'r'、有效链接数 'l'、邀请审核数 'a'、入群申请数 'j'（没有该群 -1）；设置项 index（-1 全员禁言） */
int fake_core_gr_count(const fake_core *fk, const char *room, char what);
int fake_core_gr_setting(const fake_core *fk, const char *room, int index);
bool fake_core_gr_force_setting(fake_core *fk, const char *room, int index, bool on);   /* 测试用：直接改开关（0 入群审批 1 成员邀请 2 邀请审批 3 置顶 4 投票 5 联系管理员 6 互加好友 7 加好友审批） */
