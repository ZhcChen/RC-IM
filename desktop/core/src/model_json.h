/* 服务端 JSON → 模型结构体（宽松解码：未知字段忽略、未知枚举保留原文、数组中坏元素跳过）。核心内部使用。 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "json.h"

#include "arena.h"
#include "chatly_model.h"

/* ISO 8601 / RFC 3339 时间（含小数秒与时区偏移，允许空格分隔）→ Unix 毫秒；无法解析返回 0。 */
int64_t cc_parse_time_ms(const char *s);

cc_message_type cc_message_type_from(const char *s);
cc_room_type cc_room_type_from(const char *s);

/* 单个对象：成功返回 true；缺少必需字段返回 false（out 内容未定义）。 */
bool cc_json_user(cj_val *v, cc_arena *a, cc_user *out);
bool cc_json_login(cj_val *v, cc_arena *a, cc_login_result *out);
bool cc_json_message(cj_val *v, cc_arena *a, cc_message *out);
bool cc_json_message_preview(cj_val *v, cc_arena *a, cc_message_preview *out);
bool cc_json_chat(cj_val *v, cc_arena *a, cc_chat *out);
bool cc_json_friend(cj_val *v, cc_arena *a, cc_friend *out);
bool cc_json_friend_request(cj_val *v, cc_arena *a, cc_friend_request *out);
bool cc_json_group_member(cj_val *v, cc_arena *a, cc_group_member *out);
bool cc_json_room(cj_val *v, cc_arena *a, cc_room *out);
bool cc_json_private_chat_target(cj_val *v, cc_arena *a, cc_private_chat_target *out);

/* 数组：逐个元素解码，失败的跳过；返回成功个数，*out 指向 arena 中的结构体数组（0 个时为 NULL）。
 * v 不是数组时返回 0。*skipped 可为 NULL。 */
typedef bool (*cc_json_decode_fn)(cj_val *v, cc_arena *a, void *out);
size_t cc_json_array(cj_val *v, cc_arena *a, size_t elem_size, cc_json_decode_fn fn, void **out, size_t *skipped);

/* 宽松响应包装：若对象里有 key（如 "message"、"room"、"data"）则取其值，否则返回原值。 */
cj_val *cc_json_unwrap(cj_val *v, const char *key);
