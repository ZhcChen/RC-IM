/* 编译版本与账号权益策略（022 T017）。核心内部；公开接口见 chatly_core.h 的 cc_edition_* / cc_feature_* / cc_entitlements_*。
 *
 * 依据（以服务端源码为准）：
 *   - 权益接口与事件：api/src/services/entitlements.rs（白名单、类型、默认值、to_response 响应体）、
 *     api/src/handlers/subscription.rs（GET /users/me/entitlements、notify_entitlements_changed）、
 *     api/src/websocket/protocol.rs（entitlements_update：reason、plan_code、data = 与 GET 相同的响应体）。
 *   - 客户端规则：ios-app EntitlementsAPI.swift / EntitlementsController.swift（iOS 与 macOS 共用）、
 *     android-app data/entitlements/Entitlements.kt、desktop-macos MacFeaturePolicy.swift / AppEdition.swift。
 *     desktop-flutter 早于 014，仍按编译版本判断中文特供能力，不作为权益依据。
 *
 * 纯函数，不做 IO、不加锁；时间由调用方传入（单调时钟毫秒 + 墙上时钟毫秒），便于单测。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "chatly_core.h"
#include "chatly_model.h"
#include "json.h"

/* ---- 编译版本 ---- */

/* 版本名（去首尾空白、不分大小写）→ CC_EDITION_*；NULL、空串、未知返回 -1。 */
int cc_policy_edition_parse(const char *name);

/* ---- 账号权益 ---- */

/* 一条有效套餐（023 T006“我的订阅”）：plans[] 的 code / name / starts_at / expires_at */
typedef struct {
    cc_subscription s;
    uint64_t expires_mono_ms; /* 换算到本机单调时钟的到期时刻（长期为 0），换算同 next_change_at */
} cc_ent_plan;

typedef struct {
    bool known;              /* 来自服务端（接口或 WS 推送）；false 即未开通（fail closed） */
    char version[40];        /* 服务端内容摘要；没有或不是字符串为空串 */
    bool view_recalled;      /* msg.view_recalled（只认 JSON true） */
    bool peer_history_view;  /* chat.peer_history_view */
    int send_translation;    /* CC_SEND_TR_*：msg.send_translation，未知取值按 off */
    bool has_pair;           /* msg.send_translation.default_pair 合法（source、target 在 zh/en/es 内且不同） */
    char pair_source[4], pair_target[4];
    bool receive_auto_translate_default; /* msg.receive_auto_translate_default */
    bool translation_zh;     /* i18n.translation_zh */
    int64_t next_change_at_ms;  /* 服务端给的最早到期时刻（Unix 毫秒），0 表示没有 */
    bool has_expiry;            /* 有到期时刻（next_change_at 非空） */
    uint64_t expires_mono_ms;   /* 换算到本机单调时钟的到期时刻（has_expiry 时有意义），见 cc_policy_ent_parse */
    int plans;               /* 有效套餐个数（只计数，功能开关不按套餐判断） */
    int nplan;               /* plan_list 里的条数（plans[] 里合法的项，至多 CC_SUBSCRIPTIONS_MAX） */
    int plan_total;          /* plans[] 里合法的项数（可能超过 nplan） */
    cc_ent_plan plan_list[CC_SUBSCRIPTIONS_MAX]; /* 我的订阅（023 T006）：code 缺失、不是字符串、为空或超长的项跳过 */
    int unknown_keys;        /* entitlements 里不认识的键个数（忽略，只记日志） */
    int bad_values;          /* 认识的键但取值类型或范围不对的个数（按未开通处理） */
} cc_ent;

/* 未开通（默认值）。 */
void cc_policy_ent_none(cc_ent *out);

/* 解析 GET /users/me/entitlements 的响应体（或 entitlements_update 的 data）。fail closed：
 *   - 不是对象、缺 entitlements 或它不是对象、next_change_at 存在但不是合法时间 → 返回 CC_ERR_FORMAT，*out 为未开通；
 *   - 认识的键取值不合法（布尔不是 JSON true/false、档位不在 off/optional/forced、语言对不合法）→ 该项按未开通；
 *   - 不认识的键忽略（服务端以后新增的键不会让客户端误开任何功能，也不关掉已认识的项）。
 * 到期换算：有合法 server_time 时按“服务端剩余时长”换算到单调时钟（本机时钟被调慢也不会延长权益），
 * 否则按本机墙上时钟换算；已经到期的 expires_mono_ms 置为 now_mono（调用方据此按未开通处理）。 */
int cc_policy_ent_parse(const cj_val *data, uint64_t now_mono_ms, int64_t now_wall_ms, cc_ent *out);

/* 已越过到期时刻（或从未开通）：按未开通处理。 */
bool cc_policy_ent_expired(const cc_ent *e, uint64_t now_mono_ms);

/* 当前功能位（1u << CC_FEAT_*）；未知、已到期为 0。 */
uint32_t cc_policy_features(const cc_ent *e, uint64_t now_mono_ms);

/* 两份权益的值是否相同（不比较到期换算的单调时刻与计数；套餐列表按内容比较）。 */
bool cc_policy_ent_same(const cc_ent *a, const cc_ent *b);
/* 两份权益的套餐列表（我的订阅）是否相同。 */
bool cc_policy_plans_same(const cc_ent *a, const cc_ent *b);
/* 我的订阅：known 且未到期时列出本机未判定到期的套餐，否则为空（known false）。generation 由调用方填。 */
void cc_policy_subscriptions(const cc_ent *e, uint64_t now_mono_ms, cc_subscriptions *out);

/* ---- 已删除消息的原文保留（019 FR-010～FR-012，同 iOS MessageRetentionPolicy） ---- */

/* 是否保留某类删除的原文：撤回（1）与缺原因的旧数据（0）看 view_recalled；为对方删除（4）两项任一；
 * 清空（3）看 peer_history_view；管理员撤回（2）、删号清除（5）、其他（6）与未知取值一律不保留。
 * features 为 cc_policy_features 的结果。 */
bool cc_policy_retains(uint32_t features, int64_t deleted_reason);

/* 一条消息（服务端 MessageResponse JSON）在当前权益下是否须擦除保留的原文：已删除，且仍带内容
 * （content 非空白、parts 非空、attachments 非空、encrypted_content / encryption_metadata），且不允许保留
 * （管理员撤回一律不允许）。须擦除时 *out 为擦除后的 JSON（malloc，调用方 free）并返回 1：content 置空串、
 * parts 置 []、去掉 attachments / encrypted_content / encryption_metadata、is_pinned 置 false，其余字段原样；
 * 不需要返回 0；不是合法 JSON 对象返回 CC_ERR_FORMAT，内存不足 CC_ERR_NOMEM。 */
int cc_policy_scrub_message(const char *json, size_t len, uint32_t features, char **out, size_t *out_len);

/* 会话对象（ChatSummary JSON）的 last_message 是被擦除的消息时调用：last_message.content 置空串并加
 * "retained_purged":true（界面显示“消息已删除”占位），其余原样。返回 1 并给出 *out；没有 last_message 返回 0。 */
int cc_policy_scrub_chat_preview(const char *json, size_t len, char **out, size_t *out_len);
