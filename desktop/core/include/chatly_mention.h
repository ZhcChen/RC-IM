/* @ 提及（024）：本人是否被 @、计数重算、打开会话的落点、气泡 @名字 → 成员。纯函数，不做 IO，任意线程可调用。
 *
 * 合同（specs/024-mentions/plan.md「接口合同」）：消息带 mentioned_user_ids（字符串数组，缺省空）与 mention_all（缺省 false）；
 * 会话列表项带 unread_mention_count（缺省 0）与 first_unread_mention_message_id（可空）。字段缺失一律按“没有 @”。
 * 对本人算 @：mention_all 或 mentioned_user_ids 含本人，且发送者不是本人。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "chatly_model.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 一条消息对 my_id 算不算 @（ids 可为 NULL、n 为 0；my_id 为空恒 false；发送者是本人恒 false） */
bool cc_mention_hits(const char *const *ids, size_t n, bool mention_all, const char *sender_id, const char *my_id);
bool cc_message_mentions_me(const cc_message *m, const char *my_id);

/* ---- 打开会话的落点 ---- */
typedef enum {
    CC_LAND_BOTTOM = 0,       /* 没有未读：贴底 */
    CC_LAND_FIRST_UNREAD = 1, /* 第一条未读（015） */
    CC_LAND_MENTION = 2,      /* 最早一条未读 @：用 message_id 走“跳到某条消息” */
} cc_land_kind;
typedef struct {
    cc_land_kind kind;
    const char *message_id; /* 仅 CC_LAND_MENTION 有值（指向入参，不拷贝） */
} cc_landing;
/* 有未读 @ 且服务端给了 first_unread_mention_message_id 时落在它；没有，或定位失败（mention_failed）时回落到第一条未读，
 * 没有未读贴底。mention_count / unread_count 为打开前会话行上的数。 */
cc_landing cc_mention_landing(const char *first_mention_id, int32_t mention_count, int32_t unread_count, bool mention_failed);

/* ---- 本地计数 ---- */
/* 时间线（按时间升序）里的一条：hit 为 cc_message_mentions_me 且未删除、非系统、已确认 */
typedef struct {
    const char *id;
    int64_t us; /* created_at 微秒，与已读水位同口径 */
    bool hit;
} cc_mention_item;
/* 已读水位推进后重算：数 hit 且 us 在 (watermark_us, last_us] 内的条目（last_us <= 0 不设上界）；first_id 取其中最早的 id（没有为 NULL，
 * 指向 items）。count / first_id 可为 NULL。 */
void cc_mention_recount(const cc_mention_item *items, size_t n, int64_t watermark_us, int64_t last_us, int32_t *count,
                        const char **first_id);
/* 会话内“@”按钮逐条跳转：在 items 里找水位之后的下一条未读 @ 的下标。after_id 是上一次跳到的消息（可为 NULL）：
 * 要排在它之后；它之后没有时回到最早的一条（循环）；after_id 不在 items 里等同 NULL。没有返回 -1。 */
int cc_mention_next(const cc_mention_item *items, size_t n, int64_t watermark_us, const char *after_id);

/* ---- 气泡 @名字 → 成员 ---- */
typedef struct {
    const char *user_id;
    const char *username; /* 受限成员（后台“群成员资料仅群主/管理员可见”）为 NULL 或空串 */
    const char *nickname;
} cc_mention_member;
/* token / name 是否同名；token 为气泡里 @ 后面的整段（不含 @，不是 0 结尾，长 token_len 字节）。NULL 时用默认比较：
 * ASCII 不区分大小写、其余按字节。界面可传服务端同款的 Unicode 规整比较。 */
typedef bool (*cc_mention_name_eq)(const char *token, size_t token_len, const char *name);
/* 在被 @ 的成员（mentioned_ids）里找名字等于 token 的：先账号（username 非空时），再昵称。
 * 只在 mentioned_ids 里的成员中找（空集合恒返回 -1，不退回全体成员：没有 @ 数据的历史消息不可点）；
 * 账号为空的成员只按昵称。多个同名时取在 members 里最靠前的。返回 members 下标，没有 -1。 */
int cc_mention_match_member(const char *token, size_t token_len, const cc_mention_member *members, size_t n,
                            const char *const *mentioned_ids, size_t nid, cc_mention_name_eq eq);

#ifdef __cplusplus
}
#endif
