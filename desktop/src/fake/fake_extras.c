/* 假核心：表情回应、置顶、收藏、已读详情、跳转（022 T031）。 */
#include "fake_core_internal.h"

/* ------------------------------------------------------------------ 表情回应、置顶、收藏、已读详情、跳转（022 T031） */

static bool key_ok(const char *key) {
    const char *const *keys;
    size_t n = cc_reaction_keys(&keys);
    for (size_t i = 0; key && i < n; i++)
        if (strcmp(keys[i], key) == 0) return true;
    return false;
}
static bool server_id(const fk_msg *m) { return m && !m->deleted && m->delivery == CC_DELIVERY_SENT && strncmp(m->id, "local-", 6) != 0; }

cc_req fki_s_reaction_toggle(void *core, const char *room, const char *id, const char *key) {
    fake_core *fk = core;
    fk->x_calls[FX_REACT]++;
    fk_chat *c = fki_find_chat(fk, room);
    if (!server_id(fki_find_msg(c, id)) || !key_ok(key)) return 0;
    return fki_queue_x(fk, FX_REACT, c, id, key, false);   /* 不做乐观更新：到点才改 */
}
cc_req fki_s_reactions_load(void *core, const char *room, const char *id) {
    fake_core *fk = core;
    fk->x_calls[FX_REACT_LOAD]++;
    fk_chat *c = fki_find_chat(fk, room);
    fk_msg *m = fki_find_msg(c, id);
    if (!server_id(m)) return 0;
    if (!m->rx_loaded) {
        m->rx_loaded = true;
        if (m->nreact) fki_touch_tl(fk, c);   /* 有回应的：快照里现在带上 */
    }
    return fki_push_event(fk, ++fk->next_req, CC_EV_DONE, "{}");
}
static void apply_react(fake_core *fk, fk_chat *c, fk_msg *m, const char *key, sb *b) {
    m->rx_loaded = true;   /* 切换的结果带全量汇总（同核心写缓存） */
    int k = 0;
    while (k < m->nreact && strcmp(m->reacts[k].key, key) != 0) k++;
    bool added;
    if (k < m->nreact) {
        m->reacts[k].self = !m->reacts[k].self;
        added = m->reacts[k].self;
        m->reacts[k].n += added ? 1 : -1;
        if (m->reacts[k].n <= 0) {
            memmove(&m->reacts[k], &m->reacts[k + 1], sizeof m->reacts[0] * (size_t)(m->nreact - k - 1));
            m->nreact--;
        }
    } else if (m->nreact < (int)(sizeof m->reacts / sizeof m->reacts[0])) {
        m->reacts[m->nreact].key = fki_pool_strdup(fk, key);
        m->reacts[m->nreact].n = 1;
        m->reacts[m->nreact].self = true;
        m->nreact++;
        added = true;
    } else added = false;
    bool any = false;
    fki_sb_put(b, "{");
    fki_kv_str(b, &any, "room_id", c->room_id);
    fki_kv_str(b, &any, "message_id", m->id);
    fki_kv_str(b, &any, "reaction_key", key);
    fki_kv_bool(b, &any, "added", added);
    fki_sb_put(b, ",\"reactions\":[]}");
}

cc_req fki_s_message_pin(void *core, const char *room, const char *id, bool on) {
    fake_core *fk = core;
    fk->x_calls[FX_PIN]++;
    fk_chat *c = fki_find_chat(fk, room);
    if (!server_id(fki_find_msg(c, id))) return 0;
    return fki_queue_x(fk, FX_PIN, c, id, NULL, on);
}
cc_req fki_s_pinned_load(void *core, const char *room) {
    fake_core *fk = core;
    fk->x_calls[FX_PINNED_LOAD]++;
    fk_chat *c = fki_find_chat(fk, room);
    if (!c) return 0;
    if (!c->pins_loaded) {
        c->pins_loaded = true;
        fki_push_event_ex(fk, 0, CC_EV_PINS, 0, c->room_id, "{}");
    }
    return fki_push_event(fk, ++fk->next_req, CC_EV_DONE, "{}");
}
int fki_s_pinned_get(void *core, const char *room, char *buf, size_t cap) {
    fake_core *fk = core;
    fk_chat *c = fki_find_chat(fk, room);
    if (cap) buf[0] = 0;
    if (!c || !c->pins_loaded) return 0;
    sb b = { 0 };
    bool any = false;
    fki_sb_put(&b, "{");
    fki_kv_str(&b, &any, "room_id", c->room_id);
    fki_sb_key(&b, &any, "messages");
    fki_sb_put(&b, "[");
    int n = 0;
    for (int seq = fk->pin_seq + 1; seq >= 0; seq--)   /* pinned_at 倒序：后置顶的在前 */
        for (int i = 0; i < c->n; i++) {
            const fk_msg *m = &c->msgs[i];
            if (!m->pinned || m->deleted || m->pin_seq != seq) continue;
            if (n++) fki_sb_put(&b, ",");
            fki_write_msg(&b, c, m);
        }
    if (!n && c->pinned_preview) {   /* 夹具只给了置顶摘要：合成一条（不在时间线里） */
        bool a2 = false;
        fki_sb_put(&b, "{");
        fki_kv_str(&b, &a2, "id", "pin-preview");
        fki_kv_str(&b, &a2, "room_id", c->room_id);
        fki_kv_str(&b, &a2, "content", c->pinned_preview);
        fki_kv_bool(&b, &a2, "is_pinned", true);
        fki_sb_put(&b, "}");
    }
    fki_sb_put(&b, "]}");
    return fki_copy_out(&b, buf, cap);
}

static fk_msg *find_any_msg(fake_core *fk, const char *id, fk_chat **cout) {
    for (int i = 0; i < fk->nchat; i++) {
        fk_msg *m = fki_find_msg(&fk->chats[i], id);
        if (m) {
            if (cout) *cout = &fk->chats[i];
            return m;
        }
    }
    return NULL;
}
cc_req fki_s_message_favorite(void *core, const char *room, const char *id, bool on) {
    fake_core *fk = core;
    fk->x_calls[FX_FAV]++;
    fk_chat *c = fki_find_chat(fk, room);
    if (!server_id(fki_find_msg(c, id))) return 0;
    return fki_queue_x(fk, FX_FAV, c, id, NULL, on);
}
int fki_s_message_favorited(void *core, const char *id) {
    fake_core *fk = core;
    fk_msg *m = find_any_msg(fk, id, NULL);
    if (m && m->fav >= 0) return m->fav;
    return fk->favs_loaded ? 0 : -1;
}
/* 收藏列表：收藏时间倒序，每页最多 min(limit, fav_page) 条 */
cc_req fki_s_favorites_load(void *core, int limit, int offset) {
    fake_core *fk = core;
    fk->x_calls[FX_FAVS]++;
    if (limit < 0 || offset < 0) return 0;
    int per = limit ? limit : 50;
    if (fk->fav_page > 0 && per > fk->fav_page) per = fk->fav_page;
    fk->favs_loaded = true;
    sb b = { 0 };
    bool any = false;
    fki_sb_put(&b, "{");
    fki_sb_key(&b, &any, "items");
    fki_sb_put(&b, "[");
    int idx = 0, out = 0;
    for (int seq = fk->fav_seq + 1; seq >= 0; seq--)
        for (int ci = 0; ci < fk->nchat; ci++)
            for (int i = 0; i < fk->chats[ci].n; i++) {
                const fk_msg *m = &fk->chats[ci].msgs[i];
                if (m->fav != 1 || m->fav_seq != seq) continue;
                if (idx++ < offset || out >= per) continue;
                bool a2 = false;
                fki_sb_put(&b, out++ ? ",{" : "{");
                fki_kv_str(&b, &a2, "message_id", m->id);
                fki_kv_str(&b, &a2, "room_id", fk->chats[ci].room_id);
                fki_kv_str(&b, &a2, "sender_id", m->sender_id);
                fki_kv_str(&b, &a2, "content", m->content);
                fki_kv_str(&b, &a2, "message_type", "text");
                fki_kv_int(&b, &a2, "favorited_at_ms", fki_s_now_ms(fk) - (long long)(fk->fav_seq + 1 - seq) * 60000);
                fki_sb_put(&b, "}");
            }
    fki_sb_put(&b, "]");
    fki_kv_int(&b, &any, "total", idx);
    fki_kv_int(&b, &any, "next_offset", offset + out);
    fki_kv_bool(&b, &any, "has_more", offset + out < idx);
    fki_sb_put(&b, "}");
    cc_req req = ++fk->next_req;
    fki_push_sb(fk, req, CC_EV_DONE, &b);
    fki_push_event_ex(fk, 0, CC_EV_FAVORITES, 0, "", "{}");
    return req;
}

/* 已读详情：夹具消息 reads {readers:[{user_id, nickname, read_min}], restricted, restricted_reason}；没有时空名单 */
cc_req fki_s_read_details(void *core, const char *room, const char *id) {
    fake_core *fk = core;
    fk->x_calls[FX_READS]++;
    fk_chat *c = fki_find_chat(fk, room);
    fk_msg *m = fki_find_msg(c, id);
    if (!server_id(m)) return 0;
    cc_req req = ++fk->next_req;
    if (fk->fail_x > 0) {
        fk->fail_x--;
        char p[128];
        snprintf(p, sizeof p, "{\"fail\":%d,\"status\":%d}", fk->fail_x_kind, fk->fail_x_status);
        return fki_push_event(fk, req, CC_EV_FAILED, p);
    }
    sb b = { 0 };
    bool any = false;
    fki_sb_put(&b, "{");
    fki_kv_str(&b, &any, "room_id", c->room_id);
    fki_kv_str(&b, &any, "message_id", m->id);
    fki_sb_key(&b, &any, "readers");
    fki_sb_put(&b, "[");
    const jl_val *rs = jl_get(m->reads, "readers");
    for (size_t i = 0; i < jl_count(rs); i++) {
        const jl_val *r = jl_at(rs, i);
        bool a2 = false;
        fki_sb_put(&b, i ? ",{" : "{");
        fki_kv_str(&b, &a2, "user_id", jl_str(r, "user_id"));
        fki_kv_str(&b, &a2, "nickname", jl_str(r, "nickname"));
        fki_kv_int(&b, &a2, "read_at_ms", fki_s_now_ms(fk) - (long long)jl_num(r, "read_min", 1) * 60000);
        fki_kv_bool(&b, &a2, "read_at_approximate", jl_bool(r, "approximate", false));
        fki_sb_put(&b, "}");
    }
    fki_sb_put(&b, "]");
    fki_kv_int(&b, &any, "count", (long long)jl_count(rs));
    fki_kv_bool(&b, &any, "restricted", jl_bool(m->reads, "restricted", false));
    fki_kv_str(&b, &any, "restricted_reason", jl_str(m->reads, "restricted_reason"));
    fki_sb_put(&b, "}");
    fki_push_sb(fk, req, CC_EV_DONE, &b);
    return req;
}

/* 跳转：在窗口里直接 DONE in_window；在更早的历史里把窗口起点挪到它前面几条；不存在 FAILED not_found */
cc_req fki_s_jump(void *core, const char *room, const char *id) {
    fake_core *fk = core;
    fk->x_calls[FX_JUMP]++;
    fk_chat *c = fki_find_chat(fk, room);
    if (!c || !id) return 0;
    cc_req req = ++fk->next_req;
    int idx = -1;
    for (int i = 0; i < c->n; i++)
        if (c->msgs[i].id && strcmp(c->msgs[i].id, id) == 0) idx = i;
    if (idx < 0 || c->msgs[idx].deleted)
        return fki_push_event_ex(fk, req, CC_EV_FAILED, 404, "", "{\"fail\":6,\"kind\":\"not_found\",\"status\":404}");
    if (idx >= c->start && idx < c->n - c->hidden_after) return fki_push_event(fk, req, CC_EV_DONE, "{\"in_window\":true}");
    if (idx < c->start) c->start = idx > 3 ? idx - 3 : 0;
    fki_touch_tl(fk, c);
    return fki_push_event(fk, req, CC_EV_DONE, "{\"in_window\":false}");
}

/* 延时完成：群资料加载、回应、置顶、收藏 */
double fki_tick_xops(fake_core *fk, double now) {
    double next = -1;
    for (int k = 0; k < fk->nxops;) {
        if (now < fk->xops[k].at) {
            double d = fk->xops[k].at - now;
            if (next < 0 || d < next) next = d;
            k++;
            continue;
        }
        typeof(fk->xops[0]) x = fk->xops[k];
        memmove(&fk->xops[k], &fk->xops[k + 1], sizeof fk->xops[0] * (size_t)(fk->nxops - k - 1));
        fk->nxops--;
        fk_chat *c = &fk->chats[x.chat];
        fk_msg *m = x.id ? fki_find_msg(c, x.id) : NULL;
        if (x.kind == FX_GROUP && fk->fail_grp > 0) {
            fk->fail_grp--;
            fki_push_event(fk, x.req, CC_EV_FAILED, "{\"fail\":1,\"kind\":\"offline\",\"status\":0}");
            continue;
        }
        if (x.kind != FX_GROUP && fk->fail_x > 0) {
            fk->fail_x--;
            char p[160];
            snprintf(p, sizeof p, "{\"fail\":%d,\"status\":%d,\"server_message\":null}", fk->fail_x_kind, fk->fail_x_status);
            fki_push_event(fk, x.req, CC_EV_FAILED, p);
            continue;
        }
        sb b = { 0 };
        if (x.kind == FX_GROUP) {
            c->group_loaded = true;
            fki_push_event_ex(fk, 0, CC_EV_GROUP_INFO, 0, c->room_id, "");
            fki_sb_put(&b, "{}");
        } else if (!m || m->deleted) {
            fki_push_event(fk, x.req, CC_EV_FAILED, "{\"fail\":6,\"kind\":\"not_found\",\"status\":404}");
            continue;
        } else if (x.kind == FX_REACT) {
            apply_react(fk, c, m, x.key, &b);
            fki_touch_tl(fk, c);
            char p[400];
            snprintf(p, sizeof p, "{\"room_id\":\"%s\",\"message_id\":\"%s\"}", c->room_id, m->id);
            fki_push_event_ex(fk, 0, CC_EV_REACTIONS, 0, c->room_id, p);
        } else if (x.kind == FX_PIN) {
            m->pinned = x.on;
            m->pin_seq = x.on ? ++fk->pin_seq : 0;
            fki_touch_tl(fk, c);
            fki_push_event_ex(fk, 0, CC_EV_PINS, 0, c->room_id, "{}");
            fki_sb_put(&b, "{}");
        } else if (x.kind == FX_FAV) {
            bool unchanged = (m->fav == 1) == x.on;
            m->fav = x.on ? 1 : 0;
            if (x.on && !unchanged) m->fav_seq = ++fk->fav_seq;
            fki_push_event_ex(fk, 0, CC_EV_FAVORITES, 0, "", "{}");
            bool any = false;
            fki_sb_put(&b, "{");
            fki_kv_bool(&b, &any, "favorited", x.on);
            fki_kv_bool(&b, &any, "unchanged", unchanged);
            fki_sb_put(&b, "}");
        }
        fki_push_sb(fk, x.req, CC_EV_DONE, &b);
    }
    return next;
}

/* ---- 测试与截图用 ---- */
void fake_core_fail_extras(fake_core *fk, int n, int fail_kind, int http_status) {
    if (!fk) return;
    fk->fail_x = n;
    fk->fail_x_kind = fail_kind;
    fk->fail_x_status = http_status;
}
void fake_core_fail_group(fake_core *fk, int n) { if (fk) fk->fail_grp = n; }
int fake_core_extra_calls(const fake_core *fk, const char *what) {
    static const char *const NAMES[] = { "group_load", "profile_load", "presence_query", "media_load", "reaction_toggle", "reactions_load",
                                         "message_pin", "pinned_load", "message_favorite", "favorites_load", "read_details", "jump" };
    for (int i = 0; fk && what && i < (int)(sizeof NAMES / sizeof NAMES[0]); i++)
        if (strcmp(NAMES[i], what) == 0) return fk->x_calls[i];
    return -1;
}
bool fake_core_msg_extras(const fake_core *fk, const char *room, const char *id, int *nreact, bool *pinned, int *fav) {
    fk_msg *m = fk ? fki_find_msg(fki_find_chat((fake_core *)fk, room), id) : NULL;
    if (!m) return false;
    if (nreact) *nreact = m->nreact;
    if (pinned) *pinned = m->pinned;
    if (fav) *fav = m->fav;
    return true;
}
bool fake_core_set_presence(fake_core *fk, const char *room, bool online, int last_seen_min) {
    fk_chat *c = fk ? fki_find_chat(fk, room) : NULL;
    if (!c) return false;
    c->ui.online = online;
    c->last_seen_min = last_seen_min;
    c->presence_known = true;
    fki_push_event_ex(fk, 0, CC_EV_PRESENCE, 0, "", "{}");
    return true;
}
/* 他端改了回应（WS reaction_update）：直接改并重新发布时间线（同核心） */
bool fake_core_remote_react(fake_core *fk, const char *room, const char *id, const char *key, int count) {
    fk_chat *c = fk ? fki_find_chat(fk, room) : NULL;
    fk_msg *m = fki_find_msg(c, id);
    if (!m || !key) return false;
    int k = 0;
    while (k < m->nreact && strcmp(m->reacts[k].key, key) != 0) k++;
    if (k == m->nreact) {
        if (k == (int)(sizeof m->reacts / sizeof m->reacts[0])) return false;
        m->reacts[k].key = fki_pool_strdup(fk, key);
        m->reacts[k].self = false;
        m->nreact++;
    }
    m->reacts[k].n = count;
    m->rx_loaded = true;   /* 核心收到 reaction_update 推送后刷新缓存 */
    fki_touch_tl(fk, c);
    return true;
}
