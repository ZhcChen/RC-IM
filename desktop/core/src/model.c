/* 模型解码。行为对照 ios-app/Sources/RedCodeNetworking/ChatModels.swift 的宽松解码。 */
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "model_json.h"

/* ---------------------------------------------------------------- 基础取值 */

/* 字符串字段：不存在、null 或不是字符串都视为缺省（NULL） */
static const char *str(cj_val *o, const char *k, cc_arena *a) {
    cj_val *v = cj_obj_get(o, k);
    if (!cj_is_str(v)) return NULL;
    return cc_arena_strndup(a, cj_get_str(v), cj_get_len(v));
}

static const char *str_or(cj_val *o, const char *k, const char *fallback_key, cc_arena *a) {
    const char *s = str(o, k, a);
    return s ? s : str(o, fallback_key, a);
}

static bool boolean(cj_val *o, const char *k, bool def) {
    cj_val *v = cj_obj_get(o, k);
    if (cj_is_bool(v)) return cj_get_bool(v);
    if (cj_is_int(v)) return cj_get_sint(v) != 0;
    return def;
}

/* 整数：接受数字或数字字符串（服务端个别字段以字符串返回） */
static int64_t flex_int(cj_val *o, const char *k, int64_t def) {
    cj_val *v = cj_obj_get(o, k);
    if (cj_is_int(v)) return cj_get_sint(v);
    if (cj_is_real(v)) return (int64_t)cj_get_num(v);
    if (cj_is_str(v)) {
        const char *s = cj_get_str(v);
        char *end = NULL;
        long long n = strtoll(s, &end, 10);
        if (end != s && *end == 0) return (int64_t)n;
    }
    return def;
}

static int32_t clamp32(int64_t v) { return v > INT32_MAX ? INT32_MAX : v < INT32_MIN ? INT32_MIN : (int32_t)v; }

/* 时间字段：字符串按 ISO 8601 解析；数字按秒或毫秒（> 1e11 视为毫秒） */
static int64_t time_ms(cj_val *o, const char *k) {
    cj_val *v = cj_obj_get(o, k);
    if (cj_is_str(v)) return cc_parse_time_ms(cj_get_str(v));
    if (cj_is_num(v)) {
        double d = cj_get_num(v);
        return d > 1e11 ? (int64_t)d : (int64_t)(d * 1000.0);
    }
    return 0;
}

static const char *raw_json(cj_val *v, cc_arena *a) {
    if (!v || cj_is_null(v)) return NULL;
    size_t len = 0;
    char *s = cj_val_write(v, &len);
    if (!s) return NULL;
    const char *out = cc_arena_strndup(a, s, len);
    free(s);
    return out;
}

cj_val *cc_json_unwrap(cj_val *v, const char *key) {
    cj_val *inner = cj_is_obj(v) ? cj_obj_get(v, key) : NULL;
    return inner && !cj_is_null(inner) ? inner : v;
}

/* ---------------------------------------------------------------- 时间 */

static int digits(const char *s, int n, int *out) {
    int v = 0;
    for (int i = 0; i < n; i++) {
        if (!isdigit((unsigned char)s[i])) return 0;
        v = v * 10 + (s[i] - '0');
    }
    *out = v;
    return 1;
}

/* 公历日期 → 自 1970-01-01 的天数（Howard Hinnant 算法） */
static int64_t days_from_civil(int y, int m, int d) {
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

int64_t cc_parse_time_ms(const char *s) {
    if (!s) return 0;
    int Y, M, D, h = 0, mi = 0, sec = 0;
    size_t n = strlen(s);
    if (n < 10 || !digits(s, 4, &Y) || s[4] != '-' || !digits(s + 5, 2, &M) || s[7] != '-' || !digits(s + 8, 2, &D)) return 0;
    if (M < 1 || M > 12 || D < 1 || D > 31) return 0;
    const char *p = s + 10;
    int64_t frac_ms = 0, offset_min = 0;
    if (*p == 'T' || *p == 't' || *p == ' ') {
        p++;
        if (!digits(p, 2, &h) || p[2] != ':' || !digits(p + 3, 2, &mi)) return 0;
        p += 5;
        if (*p == ':') {
            if (!digits(p + 1, 2, &sec)) return 0;
            p += 3;
        }
        if (h > 23 || mi > 59 || sec > 60) return 0;
        if (*p == '.' || *p == ',') {
            p++;
            int scale = 100, any = 0;
            while (isdigit((unsigned char)*p)) {
                if (scale) {
                    frac_ms += (*p - '0') * scale;
                    scale /= 10;
                }
                p++;
                any = 1;
            }
            if (!any) return 0;
        }
        if (*p == 'Z' || *p == 'z') {
            p++;
        } else if (*p == '+' || *p == '-') {
            int sign = *p == '-' ? -1 : 1, oh, om = 0;
            p++;
            if (!digits(p, 2, &oh)) return 0;
            p += 2;
            if (*p == ':') p++;
            if (isdigit((unsigned char)*p)) {
                if (!digits(p, 2, &om)) return 0;
                p += 2;
            }
            offset_min = sign * (oh * 60 + om);
        }
        if (*p) return 0;
    } else if (*p) {
        return 0;
    }
    int64_t days = days_from_civil(Y, M, D);
    int64_t secs = days * 86400 + h * 3600 + mi * 60 + sec - offset_min * 60;
    return secs * 1000 + frac_ms;
}

/* ---------------------------------------------------------------- 枚举 */

/* 与 Swift 一致：去掉首尾空白、不区分大小写比较 */
static bool norm_eq(const char *s, const char *name) {
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\n' || s[n - 1] == '\r')) n--;
    size_t m = strlen(name);
    if (n != m) return false;
    for (size_t i = 0; i < n; i++)
        if (tolower((unsigned char)s[i]) != name[i]) return false;
    return true;
}

cc_message_type cc_message_type_from(const char *s) {
    if (!s) return CC_MSG_UNKNOWN;
    static const struct { const char *name; cc_message_type t; } T[] = {
        { "text", CC_MSG_TEXT }, { "image", CC_MSG_IMAGE }, { "file", CC_MSG_FILE }, { "system", CC_MSG_SYSTEM },
        { "video", CC_MSG_VIDEO }, { "audio", CC_MSG_AUDIO }, { "mixed", CC_MSG_MIXED },
    };
    for (size_t i = 0; i < sizeof T / sizeof T[0]; i++)
        if (norm_eq(s, T[i].name)) return T[i].t;
    return CC_MSG_UNKNOWN;
}

cc_room_type cc_room_type_from(const char *s) {
    if (!s) return CC_ROOM_UNKNOWN;
    if (norm_eq(s, "private")) return CC_ROOM_PRIVATE;
    if (norm_eq(s, "group") || norm_eq(s, "public")) return CC_ROOM_GROUP; /* public 视为群聊（Swift 同） */
    if (norm_eq(s, "favorite")) return CC_ROOM_FAVORITE;
    return CC_ROOM_UNKNOWN;
}

static const char *const WSE_NAMES[CC_WSE__COUNT] = {
    [CC_WSE_UNKNOWN] = "",
    [CC_WSE_AUTHED] = "authed",
    [CC_WSE_JOINED] = "joined",
    [CC_WSE_LEFT] = "left",
    [CC_WSE_MESSAGE] = "message",
    [CC_WSE_MESSAGE_READ] = "message_read",
    [CC_WSE_MESSAGE_UPDATE] = "message_update",
    [CC_WSE_PIN_UPDATE] = "pin_update",
    [CC_WSE_ERROR] = "error",
    [CC_WSE_PONG] = "pong",
    [CC_WSE_FRIEND_REQUEST_UPDATE] = "friend_request_update",
    [CC_WSE_ROOM_CREATED] = "room_created",
    [CC_WSE_ROOM_UPDATED] = "room_updated",
    [CC_WSE_USER_BANNED] = "user_banned",
    [CC_WSE_GROUP_DISSOLVED] = "group_dissolved",
    [CC_WSE_GROUP_OWNER_TRANSFERRED] = "group_owner_transferred",
    [CC_WSE_GROUP_SETTINGS_UPDATED] = "group_settings_updated",
    [CC_WSE_GROUP_MEMBER_CHANGED] = "group_member_changed",
    [CC_WSE_ROOM_HISTORY_CLEARED] = "room_history_cleared",
    [CC_WSE_MESSAGES_HIDDEN] = "messages_hidden",
    [CC_WSE_CHAT_DELETED] = "chat_deleted",
    [CC_WSE_FRIENDSHIP_DELETED] = "friendship_deleted",
    [CC_WSE_FRIEND_PROFILE_UPDATED] = "friend_profile_updated",
    [CC_WSE_POLL_UPDATE] = "poll_update",
    [CC_WSE_REACTION_UPDATE] = "reaction_update",
    [CC_WSE_TYPING_UPDATE] = "typing_update",
    [CC_WSE_QR_STATUS_CHANGED] = "qr_status_changed",
    [CC_WSE_GROUP_INVITATION] = "group_invitation",
    [CC_WSE_GROUP_ANNOUNCEMENT_UPDATED] = "group_announcement_updated",
    [CC_WSE_USER_SETTINGS_UPDATE] = "user_settings_update",
    [CC_WSE_CHAT_FOLDERS_UPDATE] = "chat_folders_update",
    [CC_WSE_ROOM_MARKED_UNREAD_UPDATE] = "room_marked_unread_update",
    [CC_WSE_ENTITLEMENTS_UPDATE] = "entitlements_update",
    [CC_WSE_USER_QR_TOKEN_UPDATE] = "user_qr_token_update",
    [CC_WSE_DIAGNOSTIC_LOG_REQUEST] = "diagnostic_log_request",
};

cc_ws_event_kind cc_ws_event_kind_from(const char *type) {
    if (!type || !*type) return CC_WSE_UNKNOWN;
    for (int i = 1; i < CC_WSE__COUNT; i++)
        if (WSE_NAMES[i] && strcmp(type, WSE_NAMES[i]) == 0) return (cc_ws_event_kind)i;
    return CC_WSE_UNKNOWN;
}

const char *cc_ws_event_kind_name(cc_ws_event_kind kind) {
    return kind > CC_WSE_UNKNOWN && kind < CC_WSE__COUNT && WSE_NAMES[kind] ? WSE_NAMES[kind] : "";
}

/* ---------------------------------------------------------------- 数组 */

size_t cc_json_array(cj_val *v, cc_arena *a, size_t elem_size, cc_json_decode_fn fn, void **out, size_t *skipped) {
    *out = NULL;
    if (skipped) *skipped = 0;
    if (!cj_is_arr(v)) return 0;
    size_t n = cj_arr_size(v);
    if (n == 0) return 0;
    unsigned char *arr = cc_arena_alloc(a, elem_size * n);
    if (!arr) return 0;
    size_t ok = 0, idx, max;
    cj_val *e;
    cj_arr_foreach(v, idx, max, e) {
        if (fn(e, a, arr + ok * elem_size)) ok++;
        else if (skipped) (*skipped)++;
    }
    *out = ok ? arr : NULL;
    return ok;
}

/* ---------------------------------------------------------------- 用户 */

bool cc_json_user(cj_val *v, cc_arena *a, cc_user *u) {
    memset(u, 0, sizeof *u);
    if (!cj_is_obj(v)) return false;
    u->id = str_or(v, "id", "user_id", a);
    if (!u->id) return false;
    u->username = str(v, "username", a);
    u->nickname = str(v, "nickname", a);
    u->email = str(v, "email", a);
    u->phone = str(v, "phone", a);
    u->avatar_url = str(v, "avatar_url", a);
    u->avatar_object_key = str(v, "avatar_object_key", a);
    u->signature = str(v, "signature", a);
    u->status = str(v, "status", a);
    return true;
}

bool cc_json_login(cj_val *v, cc_arena *a, cc_login_result *r) {
    memset(r, 0, sizeof *r);
    if (!cj_is_obj(v)) return false;
    r->token = str(v, "token", a);
    r->refresh_token = str(v, "refresh_token", a);
    r->device_id = str(v, "device_id", a);
    return r->token && cc_json_user(cj_obj_get(v, "user"), a, &r->user);
}

/* ---------------------------------------------------------------- 消息 */

static bool decode_attachment(cj_val *v, cc_arena *a, cc_attachment *t) {
    memset(t, 0, sizeof *t);
    if (!cj_is_obj(v)) return false;
    t->key = str(v, "key", a);
    if (!t->key) return false;
    t->name = str(v, "name", a);
    t->mime = str_or(v, "mime", "mime_type", a);
    t->thumbnail_key = str(v, "thumbnail_key", a);
    t->size = flex_int(v, "size", -1);
    t->width = clamp32(flex_int(v, "width", 0));
    t->height = clamp32(flex_int(v, "height", 0));
    t->duration_ms = flex_int(v, "duration_ms", -1);
    t->local_path = str(v, "local_path", a);
    return true;
}

static bool decode_part(cj_val *v, cc_arena *a, void *out) {
    cc_part *p = (cc_part *)out;
    memset(p, 0, sizeof *p);
    if (!cj_is_obj(v)) return false;
    p->type_raw = str_or(v, "part_type", "type", a);
    p->type = cc_message_type_from(p->type_raw);
    p->position = clamp32(flex_int(v, "position", 0));
    p->text = str(v, "text", a);
    cj_val *att = cj_obj_get(v, "attachment");
    if (cj_is_obj(att)) {
        cc_attachment *t = cc_arena_alloc(a, sizeof *t);
        if (t && decode_attachment(att, a, t)) p->attachment = t;
    }
    cj_val *extra = cj_obj_get(v, "extra");
    if (cj_is_obj(extra)) {
        p->extra_json = raw_json(extra, a);
        p->poll_id = str(extra, "poll_id", a);
        p->system_event = str(extra, "system_event", a);
        p->system_action = str(extra, "action", a);
        p->actor_id = str(extra, "actor_id", a);
        cj_val *st = cj_obj_get(extra, "sticker");
        if (cj_is_obj(st)) {
            p->sticker_pack_id = str(st, "pack_id", a);
            p->sticker_item_id = str(st, "item_id", a);
        }
        p->has_link_preview = cj_is_obj(cj_obj_get(extra, "link_preview"));
    }
    return true;
}

static bool decode_reaction(cj_val *v, cc_arena *a, void *out) {
    cc_reaction *r = (cc_reaction *)out;
    memset(r, 0, sizeof *r);
    if (!cj_is_obj(v)) return false;
    r->reaction_key = str_or(v, "reaction_key", "emoji", a);
    if (!r->reaction_key) return false;
    r->count = clamp32(flex_int(v, "count", 0));
    r->has_self = boolean(v, "has_self", false);
    return true;
}

static void sort_parts(cc_part *parts, size_t n) {
    /* 按 position 稳定排序（插入排序，分段很少） */
    for (size_t i = 1; i < n; i++) {
        cc_part tmp = parts[i];
        size_t j = i;
        while (j > 0 && parts[j - 1].position > tmp.position) {
            parts[j] = parts[j - 1];
            j--;
        }
        parts[j] = tmp;
    }
}

static void decode_parts(cj_val *o, cc_arena *a, const cc_part **parts, size_t *count) {
    void *arr = NULL;
    *count = cc_json_array(cj_obj_get(o, "parts"), a, sizeof(cc_part), decode_part, &arr, NULL);
    sort_parts((cc_part *)arr, *count);
    *parts = (const cc_part *)arr;
}

static bool decode_quote(cj_val *v, cc_arena *a, cc_message_quote *q) {
    memset(q, 0, sizeof *q);
    if (!cj_is_obj(v)) return false;
    q->id = str_or(v, "id", "message_id", a);
    if (!q->id) return false;
    q->room_id = str(v, "room_id", a);
    q->sender_id = str(v, "sender_id", a);
    q->sender_username = str(v, "sender_username", a);
    q->sender_nickname = str(v, "sender_nickname", a);
    q->content = str(v, "content", a);
    if (!q->content) q->content = cc_arena_strdup(a, "");
    q->type_raw = str(v, "message_type", a);
    q->type = q->type_raw ? cc_message_type_from(q->type_raw) : CC_MSG_TEXT;
    q->created_at = str_or(v, "created_at", "timestamp", a);
    q->created_at_ms = cc_parse_time_ms(q->created_at);
    q->is_deleted = boolean(v, "is_deleted", false);
    decode_parts(v, a, &q->parts, &q->part_count);
    return true;
}

bool cc_json_message(cj_val *v, cc_arena *a, cc_message *m) {
    memset(m, 0, sizeof *m);
    if (!cj_is_obj(v)) return false;
    m->id = str_or(v, "id", "message_id", a);
    m->room_id = str(v, "room_id", a);
    m->sender_id = str(v, "sender_id", a);
    if (!m->id || !m->room_id || !m->sender_id) return false;
    m->sender_username = str(v, "sender_username", a);
    m->sender_nickname = str(v, "sender_nickname", a);
    m->sender_avatar_url = str(v, "sender_avatar_url", a);
    m->sender_avatar_object_key = str(v, "sender_avatar_object_key", a);
    m->sender_account_deleted = boolean(v, "sender_account_deleted", false);
    m->content = str(v, "content", a);
    if (!m->content) m->content = cc_arena_strdup(a, "");
    m->encrypted_content = str(v, "encrypted_content", a);
    cj_val *em = cj_obj_get(v, "encryption_metadata");
    if (cj_is_obj(em)) m->encryption_metadata_json = raw_json(em, a);
    m->type_raw = str(v, "message_type", a);
    m->type = m->type_raw ? cc_message_type_from(m->type_raw) : CC_MSG_TEXT;
    m->status = str(v, "status", a);
    m->created_at = str_or(v, "created_at", "timestamp", a);
    m->created_at_ms = cc_parse_time_ms(m->created_at);
    m->is_deleted = boolean(v, "is_deleted", false);
    int64_t reason = flex_int(v, "deleted_reason", 0);
    m->deleted_reason = reason >= 1 && reason <= 6 ? (cc_deleted_reason)reason : reason ? CC_DEL_OTHER : CC_DEL_NONE;
    m->deleted_by = str(v, "deleted_by", a);
    m->recalled_by_admin = boolean(v, "recalled_by_admin", false);
    m->is_pinned = boolean(v, "is_pinned", false);
    m->pinned_at = str(v, "pinned_at", a);
    m->pinned_at_ms = time_ms(v, "pinned_at");
    m->pinned_by = str(v, "pinned_by", a);
    m->original_text = str(v, "original_text", a);
    if (m->original_text && !*m->original_text) m->original_text = NULL;
    m->is_edited = boolean(v, "is_edited", false);
    m->edited_at = str(v, "edited_at", a);
    m->edited_at_ms = time_ms(v, "edited_at");
    m->room_seq = flex_int(v, "room_seq", -1);
    cj_val *qv = cj_obj_get(v, "quoted_message");
    if (cj_is_obj(qv)) {
        cc_message_quote *q = cc_arena_alloc(a, sizeof *q);
        if (q && decode_quote(qv, a, q)) m->quoted = q;
    }
    cj_val *fv = cj_obj_get(v, "forward_message");
    if (cj_is_obj(fv)) {
        cc_forward_source *f = cc_arena_alloc(a, sizeof *f);
        if (f) {
            f->message_id = str_or(fv, "message_id", "id", a);
            f->room_id = str(fv, "room_id", a);
            f->sender_id = str(fv, "sender_id", a);
            f->sender_nickname = str(fv, "sender_nickname", a);
            f->sender_username = str(fv, "sender_username", a);
            if (f->message_id) m->forward = f;
        }
    }
    decode_parts(v, a, &m->parts, &m->part_count);
    void *rs = NULL;
    m->reaction_count = cc_json_array(cj_obj_get(v, "reactions"), a, sizeof(cc_reaction), decode_reaction, &rs, NULL);
    m->reactions = (const cc_reaction *)rs;
    /* 024：缺省 / 类型不对一律按没有 @；数组里非字符串或空串的元素跳过 */
    m->mention_all = boolean(v, "mention_all", false);
    cj_val *mv = cj_obj_get(v, "mentioned_user_ids");
    if (cj_is_arr(mv) && cj_arr_size(mv) > 0) {
        size_t cnt = cj_arr_size(mv), k = 0;
        const char **ids = cc_arena_alloc(a, cnt * sizeof *ids);
        for (size_t i = 0; ids && i < cnt; i++) {
            cj_val *e = cj_arr_get(mv, i);
            if (!cj_is_str(e) || !cj_get_len(e)) continue;
            const char *id = cc_arena_strndup(a, cj_get_str(e), cj_get_len(e));
            if (id) ids[k++] = id;
        }
        if (ids && k) {
            m->mentioned_user_ids = ids;
            m->mentioned_user_count = k;
        }
    }
    return true;
}

bool cc_json_message_preview(cj_val *v, cc_arena *a, cc_message_preview *p) {
    memset(p, 0, sizeof *p);
    if (!cj_is_obj(v)) return false;
    p->id = str(v, "id", a);
    if (!p->id) return false;
    p->content = str(v, "content", a);
    if (!p->content) p->content = cc_arena_strdup(a, "");
    p->type_raw = str(v, "message_type", a);
    p->type = p->type_raw ? cc_message_type_from(p->type_raw) : CC_MSG_TEXT;
    p->created_at = str(v, "created_at", a);
    p->created_at_ms = cc_parse_time_ms(p->created_at);
    p->sender_id = str(v, "sender_id", a);
    p->sender_username = str(v, "sender_username", a);
    p->sender_nickname = str(v, "sender_nickname", a);
    p->is_sticker = boolean(v, "is_sticker", false);
    return true;
}

/* ---------------------------------------------------------------- 会话 */

bool cc_json_chat(cj_val *v, cc_arena *a, cc_chat *c) {
    memset(c, 0, sizeof *c);
    if (!cj_is_obj(v)) return false;
    c->room_id = str_or(v, "room_id", "id", a);
    if (!c->room_id) return false;
    c->room_type_raw = str(v, "room_type", a);
    c->room_type = c->room_type_raw ? cc_room_type_from(c->room_type_raw) : CC_ROOM_PRIVATE;
    c->room_name = str_or(v, "name", "room_name", a);
    c->friend_remark = str(v, "friend_remark", a);
    c->friend_nickname = str(v, "friend_nickname", a);
    c->friend_username = str(v, "friend_username", a);
    c->friend_user_id = str(v, "friend_user_id", a);
    switch (c->room_type) {
    case CC_ROOM_PRIVATE:
        c->display_name = c->friend_remark ? c->friend_remark
                        : c->friend_nickname ? c->friend_nickname
                        : c->friend_username ? c->friend_username : c->room_name;
        break;
    case CC_ROOM_GROUP:
    case CC_ROOM_FAVORITE:
        c->display_name = c->room_name;
        break;
    default:
        c->display_name = c->room_name ? c->room_name
                        : c->friend_remark ? c->friend_remark
                        : c->friend_nickname ? c->friend_nickname : c->friend_username;
        break;
    }
    c->description = str(v, "description", a);
    c->avatar_url = str(v, "avatar_url", a);
    c->avatar_object_key = str(v, "avatar_object_key", a);
    if (!c->avatar_object_key) c->avatar_object_key = str(v, "room_avatar_object_key", a);
    if (!c->avatar_object_key) c->avatar_object_key = str(v, "friend_avatar_object_key", a);
    c->unread_count = clamp32(flex_int(v, "unread_count", 0));
    c->last_read_message_id = str(v, "last_read_message_id", a);
    c->last_read_at_ms = time_ms(v, "last_read_at");
    c->notification_settings = clamp32(flex_int(v, "notification_settings", 0));
    c->is_muted = boolean(v, "is_muted", false);
    c->muted_until_ms = time_ms(v, "muted_until");
    c->is_pinned = boolean(v, "is_pinned", false);
    c->marked_unread = boolean(v, "marked_unread", false);
    c->peer_deleted = boolean(v, "peer_deleted", false);
    c->translate_mode = clamp32(flex_int(v, "translate_mode", 0));
    c->translate_peer_lang = str(v, "translate_peer_lang", a);
    c->history_cleared_at_ms = time_ms(v, "history_cleared_at");
    c->chat_deleted_at_ms = time_ms(v, "chat_deleted_at");
    c->latest_seq = flex_int(v, "latest_seq", -1);
    c->unread_mention_count = clamp32(flex_int(v, "unread_mention_count", 0));
    if (c->unread_mention_count < 0) c->unread_mention_count = 0;
    c->first_unread_mention_message_id = str(v, "first_unread_mention_message_id", a);
    if (c->first_unread_mention_message_id && !*c->first_unread_mention_message_id) c->first_unread_mention_message_id = NULL;
    cj_val *lm = cj_obj_get(v, "last_message");
    if (cj_is_obj(lm)) {
        cc_message_preview *p = cc_arena_alloc(a, sizeof *p);
        if (p && cc_json_message_preview(lm, a, p)) c->last_message = p;
    }
    return true;
}

/* ---------------------------------------------------------------- 联系人与群 */

bool cc_json_friend(cj_val *v, cc_arena *a, cc_friend *f) {
    memset(f, 0, sizeof *f);
    if (!cj_is_obj(v)) return false;
    f->id = str(v, "id", a);
    f->friend_remark = str(v, "friend_remark", a);
    f->created_at = str(v, "created_at", a);
    f->created_at_ms = cc_parse_time_ms(f->created_at);
    return cc_json_user(cj_obj_get(v, "user"), a, &f->user);
}

bool cc_json_friend_request(cj_val *v, cc_arena *a, cc_friend_request *r) {
    memset(r, 0, sizeof *r);
    if (!cj_is_obj(v)) return false;
    r->id = str(v, "id", a);
    if (!r->id) return false;
    r->status = str(v, "status", a);
    r->message = str(v, "message", a);
    r->is_incoming = boolean(v, "is_incoming", false);
    r->created_at = str(v, "created_at", a);
    r->created_at_ms = cc_parse_time_ms(r->created_at);
    r->responded_at = str(v, "responded_at", a);
    r->responded_at_ms = cc_parse_time_ms(r->responded_at);
    /* 对方信息至少要有一侧 */
    bool req = cc_json_user(cj_obj_get(v, "requester"), a, &r->requester);
    bool addr = cc_json_user(cj_obj_get(v, "addressee"), a, &r->addressee);
    return req || addr;
}

bool cc_json_group_member(cj_val *v, cc_arena *a, cc_group_member *m) {
    memset(m, 0, sizeof *m);
    if (!cj_is_obj(v)) return false;
    m->user_id = str_or(v, "user_id", "id", a);
    if (!m->user_id) return false;
    m->username = str(v, "username", a);
    m->nickname = str(v, "nickname", a);
    m->role = str(v, "role", a);
    m->joined_at = str(v, "joined_at", a);
    m->joined_at_ms = cc_parse_time_ms(m->joined_at);
    return true;
}

bool cc_json_room(cj_val *v, cc_arena *a, cc_room *r) {
    memset(r, 0, sizeof *r);
    v = cc_json_unwrap(v, "room");
    if (!cj_is_obj(v)) return false;
    r->id = str_or(v, "id", "room_id", a);
    if (!r->id) return false;
    r->name = str(v, "name", a);
    r->room_type_raw = str(v, "room_type", a);
    r->room_type = cc_room_type_from(r->room_type_raw);
    r->description = str(v, "description", a);
    r->owner_id = str(v, "owner_id", a);
    r->avatar_url = str(v, "avatar_url", a);
    r->avatar_object_key = str(v, "avatar_object_key", a);
    r->created_at = str(v, "created_at", a);
    r->created_at_ms = cc_parse_time_ms(r->created_at);
    return true;
}

bool cc_json_private_chat_target(cj_val *v, cc_arena *a, cc_private_chat_target *t) {
    memset(t, 0, sizeof *t);
    if (!cj_is_obj(v)) return false;
    t->room_id = str(v, "room_id", a);
    if (!t->room_id) return false;
    t->room_name = str(v, "room_name", a);
    t->room_type_raw = str(v, "room_type", a);
    t->room_type = t->room_type_raw ? cc_room_type_from(t->room_type_raw) : CC_ROOM_PRIVATE;
    t->friend_id = str(v, "friend_id", a);
    t->friend_name = str(v, "friend_name", a);
    t->friend_avatar = str(v, "friend_avatar", a);
    t->friend_avatar_object_key = str(v, "friend_avatar_object_key", a);
    return true;
}
