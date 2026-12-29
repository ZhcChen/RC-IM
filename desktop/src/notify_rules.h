/* 新消息系统通知规则（022 T051b，FR-043）：逐条对照 desktop-macos MacNotificationRules（= Flutter NotificationCoordinator），
 * 另加服务端用户级推送开关（notify_private / notify_group / notify_show_preview，与服务端 push_decision、移动端推送一致）。
 * 纯 C，不依赖 CUI 与平台层，ui_tests 直接测试。
 *
 * 全部满足才通知（先后顺序即跳过原因的优先级）：
 *   1. 消息有 room_id 与 id（否则 malformed）；
 *   2. 不是本人发的（own-message）、不是系统消息（system-message）；
 *   3. 本机“桌面通知”总开关打开（notifications-disabled）；服务端私聊 / 群聊通知开关没关（server-disabled，未加载时按开）；
 *   4. 会话没静音（room-muted：notification_settings 为静音，或 is_muted 且静音未到期）；
 *      “仅 @”模式（会话设置，或本机“群聊只在被 @ 时通知”下群聊的“全部”）只在 @ 到自己时通知（mentions-only-not-mentioned）；
 *   5. 同一条消息只通知一次（duplicate）；
 *   6. 用户此刻没在看这个会话（foreground-viewing-room：窗口在前台且是键盘焦点 + 选中该会话 + 没被弹层盖住）。
 * 正文：本机“显示消息内容”与服务端 notify_show_preview 都开才显示内容，否则统一“你收到一条新消息”；加密消息、图片、文件、
 * 语音、视频、贴纸为类型占位；文字折叠空白后取前 80 个字素簇（同 Swift String.prefix，emoji 组合不拆）加“…”。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    NR_SHOW = 0,
    NR_SKIP_MALFORMED,
    NR_SKIP_OWN,
    NR_SKIP_SYSTEM,
    NR_SKIP_DISABLED,
    NR_SKIP_SERVER_DISABLED,
    NR_SKIP_MUTED,
    NR_SKIP_MENTIONS_ONLY,
    NR_SKIP_DUPLICATE,
    NR_SKIP_VIEWING,
};
const char *nr_reason_name(int r);   /* 诊断日志用（与 Flutter / macOS 的 skip reason 同名） */

/* 一条新消息（WS message 事件里取出的字段，字符串可为 NULL） */
typedef struct {
    const char *id, *room_id, *sender_id, *sender_name, *message_type, *content;
    bool encrypted;       /* 带 encryption_metadata / encrypted_content */
    bool mentions_self;   /* 事件 mentions / mentioned_user_ids 含本人（正文 @所有人 另由 nr_decide 判断） */
} nr_message;

/* 消息所在会话（会话列表里找不到时 found = false：按“全部”处理，同 macOS） */
typedef struct {
    bool found, is_group;
    int mode;               /* CC_NOTIFY_ALL / MENTIONS / MUTED */
    bool is_muted;
    int64_t muted_until_ms; /* 0 = 一直静音 */
    const char *display_name;
} nr_chat;

typedef struct {
    const char *self_id;
    bool enabled, preview, group_mentions_only;      /* 本机偏好（cc_app_prefs.notify / notify_preview / group_mentions_only） */
    int server_private, server_group, server_preview; /* 服务端用户设置：1 开、0 关、-1 未知（按开） */
    bool already_seen, viewing_room;
    int64_t now_ms;
} nr_context;

/* 会话是否静音（含到期判断） */
bool nr_chat_muted(const nr_chat *c, int64_t now_ms);
int nr_decide(const nr_message *m, const nr_chat *c, const nr_context *x);
/* 正文是否显示内容 */
bool nr_show_preview(const nr_context *x);

/* 正文类别：NR_BODY_TEXT 时 out 为折叠后的预览（可能为空串 → 调用方用“你收到一条新消息”），否则为占位类别 */
enum { NR_BODY_HIDDEN = 0, NR_BODY_TEXT, NR_BODY_ENCRYPTED, NR_BODY_IMAGE, NR_BODY_FILE, NR_BODY_AUDIO, NR_BODY_VIDEO, NR_BODY_STICKER };
int nr_body_kind(const nr_message *m, bool show_preview);
enum { NR_PREVIEW_LIMIT = 80 };
/* 折叠空白（Unicode 空白与换行，含 NBSP、U+3000 等，同 Swift whitespacesAndNewlines）并截到 limit 个字素簇，超出加“…”。
 * 非法 UTF-8 换成 U+FFFD；cap 不够时在字素簇边界截断。返回写入字节数。 */
size_t nr_preview(const char *content, int limit, char *out, size_t cap);

/* 去重环（最近 200 条消息 ID） */
enum { NR_SEEN_MAX = 200 };
typedef struct { char ids[NR_SEEN_MAX][64]; int n, next; } nr_seen;
bool nr_seen_has(const nr_seen *s, const char *id);
void nr_seen_add(nr_seen *s, const char *id);
void nr_seen_reset(nr_seen *s);

/* 角标数：关了“显示角标数字”为 0；否则按是否包含静音会话取总未读 / 未静音未读（负数按 0，超 int 夹到 INT_MAX） */
int nr_badge_count(bool badge_on, bool include_muted, int64_t unread_total, int64_t unread_unmuted);

/* ---- 断线补通知（同 macOS MacNotificationRules.missedRooms / missedRequests、Flutter missedMergeThreshold） ----
 * 重连（CC_EV_WS_RESYNC code 1）时记下各会话本地未读作基线；之后第一次成功的会话列表同步（CC_EV_CHATS_SYNCED ok）
 * 用 新未读 − 基线未读 − 基线后经实时通道到达（已逐条判断过）的条数 = 断线期间漏掉的条数。
 * 基线为空（从没加载过列表）不补；服务端未读变少（别的设备读过）不补；基线里没有的会话按基线 0。
 * 要补的会话超过 NR_MISSED_MERGE 个时合并成一条“{n} 个会话有新消息”，所以一次最多弹 NR_MISSED_MERGE 条。 */
enum { NR_MISSED_MERGE = 3 };
typedef struct {
    char room[64];
    int unread;    /* 基线时的本地未读 */
    int arrived;   /* 基线后经实时通道到达的别人发的消息条数 */
} nr_base_room;
typedef struct {
    nr_base_room *rooms;
    int n, cap;
    bool active;   /* 有基线（重连后、同步成功前） */
} nr_baseline;
/* 开始一次基线（清掉旧的）；之后逐个 nr_baseline_put。内存不够时放弃本次补通知（active = false）。 */
void nr_baseline_begin(nr_baseline *b);
void nr_baseline_put(nr_baseline *b, const char *room, int unread);
/* 基线后来了一条别人发的实时消息 */
void nr_baseline_arrived(nr_baseline *b, const char *room);
/* 某会话漏掉的条数（未激活或基线为空返回 0） */
int nr_baseline_missed(const nr_baseline *b, const char *room, int fresh_unread);
void nr_baseline_free(nr_baseline *b);

/* 一个会话的补通知判断：消息同 nr_decide 的会话级规则（总开关、服务端私聊 / 群聊开关、静音、仅 @——只看最新一条是否
 * 别人发且 @ 到自己或 @所有人、正在看）。返回 NR_SHOW 或 NR_SKIP_*。 */
int nr_missed_decide(const nr_chat *c, const char *last_sender_id, const char *last_content, bool last_mentions_self,
                     const nr_context *x);

/* 群邀请（WS group_invitation）：没有 invitation_id 无效（malformed），总开关关（disabled），同一邀请只提醒一次（duplicate）。
 * 不看服务端私聊 / 群聊开关与会话静音（同 macOS / Flutter / iOS）。 */
int nr_invitation_decide(const char *invitation_id, const nr_context *x);
