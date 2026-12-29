/* 新消息系统通知规则（022 T051b），见 notify_rules.h。 */
#include "notify_rules.h"

#include <limits.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "chatly_core.h"
#include "ui/editor.h"

const char *nr_reason_name(int r) {
    switch (r) {
    case NR_SHOW: return "show";
    case NR_SKIP_MALFORMED: return "malformed-event";
    case NR_SKIP_OWN: return "own-message";
    case NR_SKIP_SYSTEM: return "system-message";
    case NR_SKIP_DISABLED: return "notifications-disabled";
    case NR_SKIP_SERVER_DISABLED: return "server-notifications-disabled";
    case NR_SKIP_MUTED: return "room-muted";
    case NR_SKIP_MENTIONS_ONLY: return "mentions-only-not-mentioned";
    case NR_SKIP_DUPLICATE: return "duplicate";
    case NR_SKIP_VIEWING: return "foreground-viewing-room";
    default: return "unknown";
    }
}

static bool blank(const char *s) {
    if (!s) return true;
    for (; *s; s++)
        if (*s != ' ' && *s != '\t' && *s != '\r' && *s != '\n') return false;
    return true;
}

bool nr_chat_muted(const nr_chat *c, int64_t now_ms) {
    if (!c || !c->found) return false;
    if (c->mode == CC_NOTIFY_MUTED) return true;
    return c->is_muted && (c->muted_until_ms <= 0 || c->muted_until_ms > now_ms);
}

int nr_decide(const nr_message *m, const nr_chat *c, const nr_context *x) {
    if (!m || !x || blank(m->room_id) || !m->id || !*m->id) return NR_SKIP_MALFORMED;
    if (x->self_id && *x->self_id && m->sender_id && strcmp(m->sender_id, x->self_id) == 0) return NR_SKIP_OWN;
    if (m->message_type && strcmp(m->message_type, "system") == 0) return NR_SKIP_SYSTEM;
    if (!x->enabled) return NR_SKIP_DISABLED;
    bool group = c && c->found && c->is_group;
    int server_on = group ? x->server_group : x->server_private;
    if (server_on == 0) return NR_SKIP_SERVER_DISABLED;
    if (c && c->found) {
        if (nr_chat_muted(c, x->now_ms)) return NR_SKIP_MUTED;
        int mode = c->mode;
        if (x->group_mentions_only && c->is_group && mode == CC_NOTIFY_ALL) mode = CC_NOTIFY_MENTIONS;
        if (mode == CC_NOTIFY_MENTIONS) {
            bool mentioned = m->mentions_self || (c->is_group && cc_text_mentions_all(m->content));
            if (!mentioned) return NR_SKIP_MENTIONS_ONLY;
        }
    }
    if (x->already_seen) return NR_SKIP_DUPLICATE;
    if (x->viewing_room) return NR_SKIP_VIEWING;
    return NR_SHOW;
}

bool nr_show_preview(const nr_context *x) { return x && x->preview && x->server_preview != 0; }

int nr_body_kind(const nr_message *m, bool show_preview) {
    if (!show_preview || !m) return NR_BODY_HIDDEN;
    if (m->encrypted) return NR_BODY_ENCRYPTED;
    const char *t = m->message_type ? m->message_type : "text";
    if (!strcmp(t, "image")) return NR_BODY_IMAGE;
    if (!strcmp(t, "file")) return NR_BODY_FILE;
    if (!strcmp(t, "audio") || !strcmp(t, "voice")) return NR_BODY_AUDIO;
    if (!strcmp(t, "video")) return NR_BODY_VIDEO;
    if (!strcmp(t, "sticker")) return NR_BODY_STICKER;
    if (!strcmp(t, "system")) return NR_BODY_HIDDEN;
    return NR_BODY_TEXT;   /* text、mixed、未知类型：取正文 */
}

/* 解一个 UTF-8 码点，返回字节数（非法序列按 1 字节、码点 0xFFFD） */
static int dec(const unsigned char *p, uint32_t *cp) {
    if (p[0] < 0x80) { *cp = p[0]; return 1; }
    int n = (p[0] & 0xE0) == 0xC0 ? 2 : (p[0] & 0xF0) == 0xE0 ? 3 : (p[0] & 0xF8) == 0xF0 ? 4 : 0;
    if (!n) { *cp = 0xFFFD; return 1; }
    uint32_t v = p[0] & (0x7F >> n);
    for (int i = 1; i < n; i++) {
        if ((p[i] & 0xC0) != 0x80) { *cp = 0xFFFD; return 1; }
        v = (v << 6) | (p[i] & 0x3F);
    }
    *cp = v;
    return n;
}

/* Swift CharacterSet.whitespacesAndNewlines（Unicode Zs + 换行与控制空白） */
static bool uspace(uint32_t c) {
    return (c >= 0x09 && c <= 0x0D) || c == 0x20 || c == 0x85 || c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200A) ||
           c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
}

/* 折叠空白：连续空白合成一个空格、去掉首尾空白，非法 UTF-8 换成 U+FFFD。返回 malloc 的串（失败 NULL）与长度。 */
static char *fold_ws(const char *content, size_t *len_out) {
    size_t src = strlen(content);
    char *f = malloc(src * 3 + 1);   /* 每个非法字节最多变成 3 字节的 U+FFFD */
    if (!f) return NULL;
    size_t n = 0;
    bool pending = false;
    const unsigned char *p = (const unsigned char *)content;
    while (*p) {
        uint32_t cp;
        int len = dec(p, &cp);
        if (uspace(cp)) {
            if (n > 0) pending = true;
            p += len;
            continue;
        }
        if (pending) { f[n++] = ' '; pending = false; }
        if (cp == 0xFFFD && len == 1) { memcpy(f + n, "\xEF\xBF\xBD", 3); n += 3; }
        else { memcpy(f + n, p, (size_t)len); n += (size_t)len; }
        p += len;
    }
    f[n] = 0;
    *len_out = n;
    return f;
}

size_t nr_preview(const char *content, int limit, char *out, size_t cap) {
    if (!out || cap == 0) return 0;
    out[0] = 0;
    if (!content) return 0;
    size_t flen = 0;
    char *f = fold_ws(content, &flen);
    if (!f) return 0;
    /* 按扩展字素簇计数与截断（同 Swift String.prefix）：emoji ZWJ 序列、肤色、国旗、组合附加符号不拆开 */
    size_t n = 0;
    int count = 0, pos = 0, len = (int)flen;
    bool truncated = false;
    while (pos < len) {
        int next = ed_next_grapheme(f, len, pos);
        size_t g = (size_t)(next - pos);
        if (count >= limit || n + g + 4 > cap) {   /* 留 “…”（3 字节）与结尾 0 */
            truncated = true;
            break;
        }
        memcpy(out + n, f + pos, g);
        n += g;
        count++;
        pos = next;
    }
    free(f);
    if (truncated && n + 4 <= cap) {
        memcpy(out + n, "\xE2\x80\xA6", 3);
        n += 3;
    }
    out[n] = 0;
    return n;
}

bool nr_seen_has(const nr_seen *s, const char *id) {
    if (!s || !id) return false;
    for (int i = 0; i < s->n; i++)
        if (strcmp(s->ids[i], id) == 0) return true;
    return false;
}

void nr_seen_add(nr_seen *s, const char *id) {
    if (!s || !id || !*id || nr_seen_has(s, id)) return;
    snprintf(s->ids[s->next], sizeof s->ids[0], "%s", id);
    s->next = (s->next + 1) % NR_SEEN_MAX;
    if (s->n < NR_SEEN_MAX) s->n++;
}

void nr_seen_reset(nr_seen *s) {
    if (s) memset(s, 0, sizeof *s);
}

int nr_badge_count(bool badge_on, bool include_muted, int64_t unread_total, int64_t unread_unmuted) {
    if (!badge_on) return 0;
    int64_t v = include_muted ? unread_total : unread_unmuted;
    if (v <= 0) return 0;
    return v > INT_MAX ? INT_MAX : (int)v;
}

/* ---------------- 断线补通知 ---------------- */

void nr_baseline_begin(nr_baseline *b) {
    if (!b) return;
    b->n = 0;
    b->active = true;
}

static nr_base_room *base_find(const nr_baseline *b, const char *room) {
    if (!b || !room) return NULL;
    for (int i = 0; i < b->n; i++)
        if (strcmp(b->rooms[i].room, room) == 0) return &b->rooms[i];
    return NULL;
}

static nr_base_room *base_add(nr_baseline *b, const char *room) {
    if (b->n == b->cap) {
        int cap = b->cap ? b->cap * 2 : 64;
        nr_base_room *r = realloc(b->rooms, (size_t)cap * sizeof *r);
        if (!r) {
            b->active = false;   /* 记不全的基线会把旧未读当成漏掉的：宁可不补 */
            return NULL;
        }
        b->rooms = r;
        b->cap = cap;
    }
    nr_base_room *e = &b->rooms[b->n++];
    memset(e, 0, sizeof *e);
    snprintf(e->room, sizeof e->room, "%s", room);
    return e;
}

void nr_baseline_put(nr_baseline *b, const char *room, int unread) {
    if (!b || !b->active || !room || !*room || strlen(room) >= sizeof b->rooms[0].room) return;
    nr_base_room *e = base_find(b, room);
    if (!e) e = base_add(b, room);
    if (e) e->unread = unread > 0 ? unread : 0;
}

void nr_baseline_arrived(nr_baseline *b, const char *room) {
    if (!b || !b->active || !room || !*room || b->n == 0 || strlen(room) >= sizeof b->rooms[0].room) return;
    nr_base_room *e = base_find(b, room);
    if (!e) {
        e = base_add(b, room);   /* 基线里没有的新会话：未读基线 0 */
        if (!e) return;
    }
    e->arrived++;
}

int nr_baseline_missed(const nr_baseline *b, const char *room, int fresh_unread) {
    if (!b || !b->active || b->n == 0 || !room || !*room) return 0;
    const nr_base_room *e = base_find(b, room);
    int before = e ? e->unread : 0, arrived = e ? e->arrived : 0;
    int64_t v = (int64_t)fresh_unread - before - arrived;
    return v > 0 ? (int)v : 0;
}

void nr_baseline_free(nr_baseline *b) {
    if (!b) return;
    free(b->rooms);
    memset(b, 0, sizeof *b);
}

int nr_missed_decide(const nr_chat *c, const char *last_sender_id, const char *last_content, bool last_mentions_self,
                     const nr_context *x) {
    if (!x) return NR_SKIP_MALFORMED;
    if (!x->enabled) return NR_SKIP_DISABLED;
    bool group = c && c->found && c->is_group;
    if ((group ? x->server_group : x->server_private) == 0) return NR_SKIP_SERVER_DISABLED;
    if (x->viewing_room) return NR_SKIP_VIEWING;
    if (c && c->found) {
        if (nr_chat_muted(c, x->now_ms)) return NR_SKIP_MUTED;
        int mode = c->mode;
        if (x->group_mentions_only && c->is_group && mode == CC_NOTIFY_ALL) mode = CC_NOTIFY_MENTIONS;
        if (mode == CC_NOTIFY_MENTIONS) {
            bool own = x->self_id && *x->self_id && last_sender_id && strcmp(last_sender_id, x->self_id) == 0;
            bool mentioned = last_mentions_self || (c->is_group && cc_text_mentions_all(last_content));
            if (own || !mentioned) return NR_SKIP_MENTIONS_ONLY;
        }
    }
    return NR_SHOW;
}

int nr_invitation_decide(const char *invitation_id, const nr_context *x) {
    if (!x || blank(invitation_id)) return NR_SKIP_MALFORMED;
    if (!x->enabled) return NR_SKIP_DISABLED;
    if (x->already_seen) return NR_SKIP_DUPLICATE;
    return NR_SHOW;
}
