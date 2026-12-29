/* 假核心：资料、在线状态、群资料、共享媒体（022 T025）。 */
#include "fake_core_internal.h"

/* ------------------------------------------------------------------ 资料、在线状态、群资料、共享媒体（022 T025） */


static fk_chat *chat_of_peer(fake_core *fk, const char *uid) {
    for (int i = 0; uid && i < fk->nchat; i++)
        if (fk->chats[i].friend_user_id && strcmp(fk->chats[i].friend_user_id, uid) == 0) return &fk->chats[i];
    return NULL;
}
int fki_copy_out(sb *b, char *buf, size_t cap) {
    if (cap) buf[0] = 0;
    if (b->oom) { free(b->p); return CC_ERR_NOMEM; }
    if (b->n + 1 > cap) { free(b->p); return CC_ERR_TOO_BIG; }
    memcpy(buf, b->p, b->n);
    buf[b->n] = 0;
    free(b->p);
    return (int)b->n;
}
void fki_push_sb(fake_core *fk, cc_req req, int type, sb *b) {
    fki_sb_putn(b, "", 1);
    fki_push_event(fk, req, type, b->oom ? "{}" : b->p);
    free(b->p);
}
/* 延时完成的命令：失败注入（fail_x）时到点推 FAILED */
cc_req fki_queue_x(fake_core *fk, int kind, fk_chat *c, const char *id, const char *key, bool on) {
    if (!c || fk->nxops >= (int)(sizeof fk->xops / sizeof fk->xops[0])) return 0;
    cc_req req = ++fk->next_req;
    fk->xops[fk->nxops].req = req;
    fk->xops[fk->nxops].kind = kind;
    fk->xops[fk->nxops].chat = (int)(c - fk->chats);
    fk->xops[fk->nxops].id = id ? fki_pool_strdup(fk, id) : NULL;
    fk->xops[fk->nxops].key = key ? fki_pool_strdup(fk, key) : NULL;
    fk->xops[fk->nxops].on = on;
    fk->xops[fk->nxops].at = fk->now + fk->op_delay;
    fk->nxops++;
    return req;
}

cc_req fki_s_group_load(void *core, const char *room) {
    fake_core *fk = core;
    fk->x_calls[FX_GROUP]++;
    fk_chat *c = fki_find_chat(fk, room);
    if (!c || c->room_type != CC_ROOM_GROUP) return 0;
    return fki_queue_x(fk, FX_GROUP, c, NULL, NULL, false);
}
bool fki_s_group_role(void *core, const char *room, int *role, const char **owner_id) {
    fk_chat *c = fki_find_chat(core, room);
    if (!c) return false;
    *role = c->group_loaded ? c->role : BRIDGE_ROLE_UNKNOWN;
    *owner_id = c->group_loaded ? c->owner_id : NULL;
    return true;
}
/* 成员角色：夹具 entry.members[].role（群资料加载后）；群主 = ui.owner_id */
int fki_s_group_member_role(void *core, const char *room, const char *uid) {
    fk_chat *c = fki_find_chat(core, room);
    if (!c || !uid || c->room_type != CC_ROOM_GROUP || !c->group_loaded) return BRIDGE_ROLE_UNKNOWN;
    if (c->owner_id && strcmp(c->owner_id, uid) == 0) return BRIDGE_ROLE_OWNER;
    for (size_t i = 0; i < jl_count(c->members); i++) {
        const jl_val *m = jl_at(c->members, i);
        if (!jl_str(m, "user_id") || strcmp(jl_str(m, "user_id"), uid) != 0) continue;
        const char *r = jl_str(m, "role");
        return !r ? BRIDGE_ROLE_MEMBER : strcmp(r, "owner") == 0 ? BRIDGE_ROLE_OWNER : strcmp(r, "admin") == 0 ? BRIDGE_ROLE_ADMIN : BRIDGE_ROLE_MEMBER;
    }
    return BRIDGE_ROLE_NONE;
}
static const char *role_name(int r) { return r == BRIDGE_ROLE_OWNER ? "owner" : r == BRIDGE_ROLE_ADMIN ? "admin" : "member"; }
int fki_s_group_info_get(void *core, const char *room, char *buf, size_t cap) {
    fake_core *fk = core;
    fk_chat *c = fki_find_chat(fk, room);
    if (cap) buf[0] = 0;
    if (!c || c->room_type != CC_ROOM_GROUP || !c->group_loaded) return 0;
    sb b = { 0 };
    bool any = false;
    fki_sb_put(&b, "{");
    fki_kv_str(&b, &any, "room_id", c->room_id);
    fki_kv_str(&b, &any, "name", jl_str(c->node, "room_name"));
    fki_kv_str(&b, &any, "description", jl_str(c->node, "description"));
    fki_kv_str(&b, &any, "owner_id", c->owner_id);
    fki_kv_int(&b, &any, "member_count", jl_count(c->members) ? (long long)jl_count(c->members) : c->ui.members);
    fki_kv_int(&b, &any, "my_role", c->role);
    if (c->announcement) {
        fki_sb_key(&b, &any, "announcement");
        bool a2 = false;
        fki_sb_put(&b, "{");
        fki_kv_str(&b, &a2, "content", c->announcement);
        fki_sb_put(&b, "}");
    }
    fki_sb_put(&b, "}");
    return fki_copy_out(&b, buf, cap);
}
int fki_s_group_members_get(void *core, const char *room, size_t off, size_t lim, char *buf, size_t cap) {
    fake_core *fk = core;
    fk_chat *c = fki_find_chat(fk, room);
    if (cap) buf[0] = 0;
    if (!c || !c->group_loaded || c->room_type != CC_ROOM_GROUP) return 0;
    sb b = { 0 };
    bool any = false;
    size_t total = jl_count(c->members);
    fki_sb_put(&b, "{");
    fki_kv_str(&b, &any, "room_id", c->room_id);
    fki_kv_int(&b, &any, "total", (long long)total);
    fki_kv_int(&b, &any, "offset", (long long)off);
    fki_sb_key(&b, &any, "items");
    fki_sb_put(&b, "[");
    if (!lim) lim = 50;
    for (size_t i = off, k = 0; i < total && k < lim; i++, k++) {
        const jl_val *m = jl_at(c->members, i);
        bool a2 = false;
        fki_sb_put(&b, k ? ",{" : "{");
        fki_kv_str(&b, &a2, "user_id", jl_str(m, "user_id"));
        fki_kv_str(&b, &a2, "username", jl_str(m, "username"));
        fki_kv_str(&b, &a2, "nickname", jl_str(m, "nickname"));
        const char *rk = jl_str(m, "friend_remark");
        bool rk_ok = false;   /* 与核心一致：空白备注当没有 */
        for (const char *q = rk; q && *q; q++) if (*q != ' ' && *q != '\t' && *q != '\n' && *q != '\r') rk_ok = true;
        if (rk_ok) fki_kv_str(&b, &a2, "friend_remark", rk);
        fki_kv_str(&b, &a2, "display_name", rk_ok ? rk : jl_str(m, "nickname") ? jl_str(m, "nickname") : jl_str(m, "username"));
        fki_kv_str(&b, &a2, "avatar_object_key", jl_str(m, "avatar_object_key"));   /* 夹具给的头像样本文件名（假图片来源按它找文件） */
        fki_kv_str(&b, &a2, "avatar_url", jl_str(m, "avatar_url"));
        fki_kv_str(&b, &a2, "role", jl_str(m, "role") ? jl_str(m, "role") : role_name(BRIDGE_ROLE_MEMBER));
        fki_sb_put(&b, "}");
    }
    fki_sb_put(&b, "]}");
    return fki_copy_out(&b, buf, cap);
}
int fki_s_mention_all_allowed(void *core, const char *room) {
    fk_chat *c = fki_find_chat(core, room);
    if (!c) return 0;
    if (c->room_type != CC_ROOM_GROUP) return 1;
    if (!c->group_loaded) return -1;
    return c->role == BRIDGE_ROLE_OWNER || c->role == BRIDGE_ROLE_ADMIN ? 1 : 0;
}

cc_req fki_s_user_profile_load(void *core, const char *uid) {
    fake_core *fk = core;
    fk->x_calls[FX_PROFILE]++;
    fk_chat *c = chat_of_peer(fk, uid);
    cc_req req = ++fk->next_req;
    if (!c) return fki_push_event_ex(fk, req, CC_EV_FAILED, 40401, "", "{\"fail\":6,\"kind\":\"not_found\",\"status\":404,\"code\":40401}");
    c->profile_loaded = true;
    fki_push_event_ex(fk, 0, CC_EV_USER_PROFILE, 0, uid, "");
    return fki_push_event(fk, req, CC_EV_DONE, "{}");
}
int fki_s_user_profile_get(void *core, const char *uid, char *buf, size_t cap) {
    fake_core *fk = core;
    fk_chat *c = chat_of_peer(fk, uid);
    if (cap) buf[0] = 0;
    if (!c || !c->profile_loaded) return 0;
    sb b = { 0 };
    bool any = false;
    fki_sb_put(&b, "{");
    fki_kv_str(&b, &any, "user_id", uid);
    fki_kv_str(&b, &any, "username", jl_str(c->node, "friend_username"));
    fki_kv_str(&b, &any, "nickname", jl_str(c->node, "friend_nickname"));
    fki_kv_str(&b, &any, "signature", c->ui.bio);
    fki_kv_str(&b, &any, "phone", c->ui.phone);
    fki_kv_bool(&b, &any, "is_friend", true);
    fki_kv_bool(&b, &any, "restricted", false);
    fki_sb_put(&b, "}");
    return fki_copy_out(&b, buf, cap);
}
cc_req fki_s_presence_query(void *core, const char *const *ids, size_t n) {
    fake_core *fk = core;
    fk->x_calls[FX_PRESENCE]++;
    if (!ids || !n || n > CC_PRESENCE_QUERY_MAX) return 0;
    bool changed = false;
    for (size_t i = 0; i < n; i++) {
        fk_chat *c = chat_of_peer(fk, ids[i]);
        if (c && c->presence_lazy && !c->presence_known) changed = c->presence_known = true;
    }
    if (changed) fki_push_event_ex(fk, 0, CC_EV_PRESENCE, 0, "", "{}");
    return fki_push_event(fk, ++fk->next_req, CC_EV_DONE, "{\"supported\":true}");
}
int fki_s_presence_get(void *core, const char *uid, cc_presence *out) {
    fake_core *fk = core;
    fk_chat *c = chat_of_peer(fk, uid);
    if (!out) return CC_ERR_INVALID;
    memset(out, 0, sizeof *out);
    if (!c || !c->presence_known) return 1;
    out->online = c->ui.online;
    if (!out->online && c->last_seen_min > 0) out->last_seen_ms = fki_s_now_ms(fk) - (int64_t)c->last_seen_min * 60000;
    else if (!out->online && c->ui.last_seen) out->bucket = CC_LAST_SEEN_RECENTLY;
    return 0;
}

/* 共享媒体：夹具 shared.media_av（个数）与 shared.files（title / size），所有会话共用（同旧夹具） */
cc_req fki_s_room_media_load(void *core, const char *room, const char *kind, const char *before, int limit) {
    fake_core *fk = core;
    fk->x_calls[FX_MEDIA]++;
    (void)before;
    (void)limit;
    if (!fki_find_chat(fk, room) || !kind) return 0;
    bool files = strcmp(kind, "file") == 0, links = strcmp(kind, "link") == 0, voice = strcmp(kind, "voice") == 0;
    sb b = { 0 };
    bool any = false;
    fki_sb_put(&b, "{");
    fki_kv_str(&b, &any, "kind", kind);
    fki_kv_bool(&b, &any, "available", true);
    fki_sb_key(&b, &any, "items");
    fki_sb_put(&b, "[");
    /* 夹具 shared：media_av（个数；图片用样本图 face.png / viewer-parcel.png 交替，每 4 张里有 1 个视频）、files、links（title 以 www. 开头的才是链接）、voices */
    const jl_val *arr = jl_get(fk->shared, files ? "files" : links ? "links" : voice ? "voices" : "media_av");
    char iso[40], id[48];
    fki_iso_from_ms(fki_s_now_ms(fk) - 3600000, iso, sizeof iso);
    int emitted = 0;
    for (size_t i = 0; i < jl_count(arr); i++) {
        const jl_val *f = jl_at(arr, i);
        const char *title = jl_str(f, "title");
        if (links && !(title && !strncmp(title, "www.", 4))) continue;
        bool a2 = false;
        fki_sb_put(&b, emitted++ ? ",{" : "{");
        snprintf(id, sizeof id, "%s-%s-%d", files ? "file" : links ? "link" : voice ? "voice" : "media", room, (int)i);
        fki_kv_str(&b, &a2, "message_id", id);
        fki_kv_str(&b, &a2, "created_at", iso);
        if (links) {
            char url[256];
            snprintf(url, sizeof url, "https://%s", title);
            fki_kv_str(&b, &a2, "item_type", "link");
            fki_kv_str(&b, &a2, "url", url);
            fki_sb_key(&b, &a2, "link_preview");
            bool a3 = false;
            fki_sb_put(&b, "{");
            fki_kv_str(&b, &a3, "title", jl_str(f, "sub"));
            fki_kv_str(&b, &a3, "site_name", "67 Mall");
            fki_sb_put(&b, "}");
        } else if (voice) {
            fki_kv_str(&b, &a2, "item_type", "audio");
            fki_kv_str(&b, &a2, "attachment_key", "voice-sample.m4a");
            fki_kv_int(&b, &a2, "duration_ms", 12000 + 12000 * (long long)i);
        } else if (files) {
            fki_kv_str(&b, &a2, "item_type", "file");
            fki_kv_str(&b, &a2, "attachment_name", title);
            if (jl_get(f, "size")) fki_kv_int(&b, &a2, "attachment_size", (long long)jl_num(f, "size", 0));
        } else {
            bool vid = i % 4 == 3;
            fki_kv_str(&b, &a2, "item_type", vid ? "video" : "image");
            fki_kv_str(&b, &a2, "attachment_key", i % 2 ? "viewer-parcel.png" : "face.png");
            if (vid) fki_kv_str(&b, &a2, "thumbnail_key", "face.png");
            fki_kv_int(&b, &a2, "attachment_size", 4096);
        }
        fki_sb_put(&b, "}");
    }
    fki_sb_put(&b, "],\"has_more\":false,\"next_cursor\":null}");
    cc_req req = ++fk->next_req;
    fki_push_sb(fk, req, CC_EV_DONE, &b);
    return req;
}
