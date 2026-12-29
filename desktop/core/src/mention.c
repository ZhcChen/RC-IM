/* @ 提及（024）纯函数，见 chatly_mention.h。 */
#include "chatly_mention.h"

#include <string.h>

static bool nz(const char *s) { return s && *s; }

bool cc_mention_hits(const char *const *ids, size_t n, bool mention_all, const char *sender_id, const char *my_id) {
    if (!nz(my_id)) return false;
    if (sender_id && strcmp(sender_id, my_id) == 0) return false;
    if (mention_all) return true;
    for (size_t i = 0; ids && i < n; i++)
        if (ids[i] && strcmp(ids[i], my_id) == 0) return true;
    return false;
}

bool cc_message_mentions_me(const cc_message *m, const char *my_id) {
    return m && cc_mention_hits(m->mentioned_user_ids, m->mentioned_user_count, m->mention_all, m->sender_id, my_id);
}

cc_landing cc_mention_landing(const char *first_mention_id, int32_t mention_count, int32_t unread_count, bool mention_failed) {
    cc_landing l = { CC_LAND_BOTTOM, NULL };
    if (unread_count <= 0) return l;
    if (mention_count > 0 && nz(first_mention_id) && !mention_failed) {
        l.kind = CC_LAND_MENTION;
        l.message_id = first_mention_id;
    } else {
        l.kind = CC_LAND_FIRST_UNREAD;
    }
    return l;
}

void cc_mention_recount(const cc_mention_item *items, size_t n, int64_t watermark_us, int64_t last_us, int32_t *count,
                        const char **first_id) {
    int32_t c = 0;
    const char *first = NULL;
    for (size_t i = 0; items && i < n; i++) {
        const cc_mention_item *it = &items[i];
        if (!it->hit || it->us <= watermark_us || (last_us > 0 && it->us > last_us)) continue;
        if (!first) first = it->id;
        if (c < INT32_MAX) c++;
    }
    if (count) *count = c;
    if (first_id) *first_id = first;
}

int cc_mention_next(const cc_mention_item *items, size_t n, int64_t watermark_us, const char *after_id) {
    size_t start = 0;
    if (nz(after_id))
        for (size_t i = 0; items && i < n; i++)
            if (items[i].id && strcmp(items[i].id, after_id) == 0) { start = i + 1; break; }
    int first = -1;
    for (size_t i = 0; items && i < n; i++) {
        if (!items[i].hit || items[i].us <= watermark_us) continue;
        if (i >= start) return (int)i;
        if (first < 0) first = (int)i;
    }
    return first;   /* 之后没有：回到最早的一条 */
}

static char fold(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

static bool default_eq(const char *token, size_t len, const char *name) {
    if (strlen(name) != len) return false;
    for (size_t i = 0; i < len; i++)
        if (fold(token[i]) != fold(name[i])) return false;
    return true;
}

int cc_mention_match_member(const char *token, size_t token_len, const cc_mention_member *members, size_t n,
                            const char *const *mentioned_ids, size_t nid, cc_mention_name_eq eq) {
    if (!token || !token_len || !members || !mentioned_ids || !nid) return -1;
    if (!eq) eq = default_eq;
    int by_nick = -1;
    for (size_t i = 0; i < n; i++) {
        const cc_mention_member *m = &members[i];
        if (!nz(m->user_id)) continue;
        bool listed = false;
        for (size_t k = 0; k < nid && !listed; k++) listed = mentioned_ids[k] && strcmp(mentioned_ids[k], m->user_id) == 0;
        if (!listed) continue;
        if (nz(m->username) && eq(token, token_len, m->username)) return (int)i;   /* 账号优先 */
        if (by_nick < 0 && nz(m->nickname) && eq(token, token_len, m->nickname)) by_nick = (int)i;
    }
    return by_nick;
}
