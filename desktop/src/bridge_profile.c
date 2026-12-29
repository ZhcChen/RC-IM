/* bridge：资料、在线状态、群资料与角色、共享媒体（022 T025）。 */
#include "bridge_internal.h"

/* ------------------------------------------------------------------ 资料、在线状态、群资料、共享媒体（022 T025） */

/* ISO 8601（“2026-12-08T10:20:30.123Z” / “+08:00”）→ Unix 毫秒；解析不了为 0 */
int64_t br_iso_to_ms(const char *s) {
    int y, mo, d, h = 0, mi = 0, se = 0;
    if (!s || sscanf(s, "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &se) < 3 || mo < 1 || mo > 12) return 0;
    /* days_from_civil（公历，1970-01-01 为 0） */
    int yy = mo <= 2 ? y - 1 : y;
    int era = (yy >= 0 ? yy : yy - 399) / 400;
    int yoe = yy - era * 400;
    int doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    int64_t days = (int64_t)era * 146097 + doe - 719468;
    int64_t ms = ((days * 24 + h) * 60 + mi) * 60000LL + se * 1000LL;
    const char *t = strchr(s, 'T');
    const char *z = t ? t + 1 : NULL;
    while (z && *z && *z != 'Z' && *z != '+' && *z != '-') z++;
    if (z && (*z == '+' || *z == '-')) {
        int oh = 0, om = 0;
        if (sscanf(z + 1, "%d:%d", &oh, &om) >= 1) ms -= (*z == '+' ? 1 : -1) * ((int64_t)oh * 60 + om) * 60000LL;
    }
    return ms;
}

/* 复制核心缓存 JSON：放不下时换大缓冲区再取（8 KB 起每次 ×8，最多 4 MB；复核 L6）；没有或失败为 NULL（malloc，调用方 free） */
static char *get_json(const bridge *b, int what, const char *key) {
    size_t cap = 8192;
    for (int tries = 0; tries < 4; tries++, cap *= 8) {   /* 8 KB、64 KB、512 KB、4 MB */
        char *buf = malloc(cap);
        if (!buf) return NULL;
        buf[0] = 0;
        int rc = CC_ERR_INVALID;
        if (what == GJ_PROFILE && b->src.user_profile_get) rc = b->src.user_profile_get(b->src.core, key, buf, cap);
        else if (what == GJ_GROUP && b->src.group_info_get) rc = b->src.group_info_get(b->src.core, key, buf, cap);
        else if (what == GJ_MEMBERS && b->src.group_members_get) rc = b->src.group_members_get(b->src.core, key, 0, 500, buf, cap);
        else if (what == GJ_PINNED && b->src.pinned_get) rc = b->src.pinned_get(b->src.core, key, buf, cap);
        if (rc > 0) return buf;
        free(buf);
        if (rc != CC_ERR_TOO_BIG) return NULL;
    }
    return NULL;
}
jl_doc *br_get_doc(const bridge *b, int what, const char *key) {
    char *j = get_json(b, what, key);
    jl_doc *d = j ? jl_parse(j, strlen(j), NULL, 0) : NULL;
    free(j);
    return d;
}

static int role_of(const char *s) {
    if (!s) return BRIDGE_ROLE_UNKNOWN;
    if (strcmp(s, "owner") == 0) return BRIDGE_ROLE_OWNER;
    if (strcmp(s, "admin") == 0) return BRIDGE_ROLE_ADMIN;
    return BRIDGE_ROLE_MEMBER;
}
const char *br_first_nz(const char *a, const char *b2, const char *c) { return br_nz(a) ? a : br_nz(b2) ? b2 : br_nz(c) ? c : NULL; }

/* 成员 JSON（cc_group_members_get）→ vm_member（字符串指向 doc）。exclude：不要本人（self）与已读者（skip） */
int br_parse_members(const bridge *b, const char *room, const jl_val *root, vm_member **out, bool exclude, const char *self,
                     const vm_reader *skip, int nskip) {
    const jl_val *items = jl_get(root, "items");
    size_t n = jl_count(items);
    *out = n ? calloc(n, sizeof(vm_member)) : NULL;
    int k = 0;
    for (size_t i = 0; *out && i < n; i++) {
        const jl_val *it = jl_at(items, i);
        const char *uid = jl_str(it, "user_id");
        if (!br_nz(uid)) continue;
        if (exclude) {
            bool skipped = br_same_str(uid, self);
            for (int s2 = 0; s2 < nskip && !skipped; s2++) skipped = br_same_str(skip[s2].user_id, uid);
            if (skipped) continue;
        }
        vm_member *m = &(*out)[k++];
        m->id = uid;
        m->username = br_nz(jl_str(it, "username")) ? jl_str(it, "username") : NULL;
        m->role = role_of(jl_str(it, "role"));
        /* 后台开关打开且受限时：昵称 > 占位，不回落用户名（服务端此时也把 username 置空；022 T041） */
        m->name = br_member_name(b, room, 1, uid, br_first_nz(jl_str(it, "display_name"), jl_str(it, "nickname"), NULL),
                                 jl_str(it, "username"), m->role);
        /* 成员备注（服务端 friend_remark）：核心已把它并进 display_name（name 即备注，同好友备注不受“仅管理员可看资料”遮蔽），这里留原值给调用方 */
        if (br_nz(jl_str(it, "friend_remark"))) m->remark = jl_str(it, "friend_remark");
        if (!br_nz(m->name)) m->name = uid;
        m->av = br_av_from_id(uid);
        m->avs = bridge_avsrc(CC_IMAGE_USER_AVATAR, uid, jl_str(it, "avatar_object_key"), jl_str(it, "avatar_url"));
    }
    return k;
}

void br_prof_free(bridge *b) {
    br_bury(b, GV_DOC, b->prof_doc);
    br_bury(b, GV_DOC, b->mem_doc);
    br_bury(b, GV_MEM, b->members);
    b->prof_doc = b->mem_doc = NULL;
    b->members = NULL;
    memset(&b->prof, 0, sizeof b->prof);
}

void br_media_reset(bridge *b) {
    for (int t = 0; t < VM_MEDIA_TABS; t++) {
        if (b->media[t].req) bridge_cancel(b, b->media[t].req);
        for (int i = 0; i < b->media[t].npages; i++) br_bury(b, GV_DOC, b->media[t].pages[i]);
        free(b->media[t].pages);
        br_bury(b, GV_MEM, b->media[t].items);
        br_bury(b, GV_MEM, b->media[t].subs);
        free(b->media[t].cursor);
        memset(&b->media[t], 0, sizeof b->media[t]);
    }
}

void bridge_presence_label(const cc_presence *p, int64_t now_ms, char *out, size_t cap) {
    if (!cap) return;
    out[0] = 0;
    if (!p) return;
    if (p->online) { br_copy_utf8(out, cap, TR(presenceOnline)); return; }
    if (p->last_seen_ms > 0) {
        int64_t d = now_ms - p->last_seen_ms;
        if (d < 60000) { br_copy_utf8(out, cap, TR(presenceJustNow)); return; }
        if (d < 3600000) { ui_trf(out, cap, I18N_presenceMinutesAgo, &UI_ARG_INT("count", d / 60000), 1); return; }
        if (bridge_same_day(p->last_seen_ms, now_ms)) { ui_trf(out, cap, I18N_presenceHoursAgo, &UI_ARG_INT("count", d / 3600000), 1); return; }
        char day[24], hm[24];
        bridge_day_label(p->last_seen_ms, now_ms, day, sizeof day);
        br_format_hhmm(p->last_seen_ms, hm, sizeof hm);
        if (strcmp(day, TR(convYesterday)) == 0) ui_trf(out, cap, I18N_presenceYesterdayAt, &UI_ARG_STR("time", hm), 1);
        else ui_trf(out, cap, I18N_presenceDateAt, &UI_ARG_STR("date", day), 1);
        return;
    }
    switch (p->bucket) {
    case CC_LAST_SEEN_RECENTLY: br_copy_utf8(out, cap, TR(presenceRecently)); break;   /* 截断落在字符边界 */
    case CC_LAST_SEEN_WITHIN_WEEK: br_copy_utf8(out, cap, TR(presenceWithinWeek)); break;
    case CC_LAST_SEEN_WITHIN_MONTH: br_copy_utf8(out, cap, TR(presenceWithinMonth)); break;
    case CC_LAST_SEEN_LONG_AGO: br_copy_utf8(out, cap, TR(presenceLongAgo)); break;
    default: break;
    }
}

static void group_load_now(bridge *b) {
    if (strcmp(b->grp.room, b->room) != 0) b->grp.backoff = 0;
    snprintf(b->grp.room, sizeof b->grp.room, "%s", b->room);
    b->grp.failed = false;
    b->grp.req = b->src.group_load(b->src.core, b->room);
    br_track_ex(b, b->grp.req, OP_GROUP, b->room, 0, false);
}

void bridge_group_ensure(bridge *b) {
    if (!b || b->blocked || !b->room[0] || !b->src.group_load) return;
    const vm_chat *c = bridge_current_chat(b);
    if (!c || c->type != VM_ROOM_GROUP) return;
    bool same = strcmp(b->grp.room, b->room) == 0;
    /* 在途不重复；失败后按退避（2 秒起翻倍到 60 秒）再试；换会话 / 换账号时复位（T031 独立复核 M2） */
    if (same && (b->grp.req || (b->grp.failed && b->now < b->grp.retry_at))) return;
    if (bridge_group_role(b, NULL) != BRIDGE_ROLE_UNKNOWN) return;
    group_load_now(b);
}

/* 在线状态：打开的私聊 30 s、会话列表里的私聊 60 s（bridge_sync 调用） */
void br_presence_poll(bridge *b, double now) {
    if (!b->src.presence_query || b->blocked) return;
    const vm_chat *c = bridge_current_chat(b);
    if (c && c->peer_id && (strcmp(b->pres_room, b->room) != 0 || now - b->pres_room_at >= 30)) {
        snprintf(b->pres_room, sizeof b->pres_room, "%s", b->room);
        b->pres_room_at = now;
        const char *id = c->peer_id;
        b->src.presence_query(b->src.core, &id, 1);
    }
    if (b->pres_list_at != 0 && now - b->pres_list_at < 60) return;
    const char *ids[CC_PRESENCE_QUERY_MAX];
    size_t n = 0;
    for (int i = 0; i < b->chats.count && n < CC_PRESENCE_QUERY_MAX; i++)
        if (b->chats.rows[i].peer_id) ids[n++] = b->chats.rows[i].peer_id;
    if (!n) return;
    bool first = b->pres_list_at == 0;
    b->pres_list_at = now != 0 ? now : 1e-9;
    b->src.presence_query(b->src.core, ids, n);
    if (!first) b->list_dirty = true;   /* “N 分钟前”随时间变：以后每轮按当前时间重算一次（第一轮的结果由 PRESENCE 事件触发重建） */
}

static bool media_fetch(bridge *b, int tab) {
    if (!b->room[0] || !b->src.room_media_load || b->media[tab].req) return false;
    b->media[tab].req = b->src.room_media_load(b->src.core, b->room, tab == VM_MEDIA_FILE ? "file" : tab == VM_MEDIA_LINK ? "link" : tab == VM_MEDIA_VOICE ? "voice" : "media", b->media[tab].cursor, 50);
    if (!b->media[tab].req) return false;
    br_track_ex(b, b->media[tab].req, OP_MEDIA, b->room, tab, false);
    b->media[tab].vm.state = VM_LOAD_LOADING;
    return true;
}

/* 资料面板的数据属于哪个会话：换了就清掉上一个的 */
static void prof_bind(bridge *b) {
    if (strcmp(b->prof_room, b->room) == 0) return;
    if (b->prof_req) bridge_cancel(b, b->prof_req);
    br_prof_free(b);
    br_media_reset(b);
    snprintf(b->prof_room, sizeof b->prof_room, "%s", b->room);
    b->prof_req = 0;
    b->prof_failed = false;
    b->prof_dirty = true;
}

void bridge_profile_load(bridge *b) {
    if (!b || b->blocked || !b->room[0]) return;
    const vm_chat *c = bridge_current_chat(b);
    if (!c) return;
    prof_bind(b);
    b->prof_dirty = true;
    if (c->type == VM_ROOM_PRIVATE && c->peer_id && b->src.user_profile_load && !b->prof_req) {
        b->prof_failed = false;
        b->prof_req = b->src.user_profile_load(b->src.core, c->peer_id);
        br_track_ex(b, b->prof_req, OP_PROFILE, b->room, 0, false);
    }
    if (c->type == VM_ROOM_GROUP && b->src.group_load && !(b->grp.req && strcmp(b->grp.room, b->room) == 0)) group_load_now(b);
    if (c->peer_id) b->pres_room[0] = 0;   /* 下一次 bridge_sync 立即查一次在线状态 */
    if (c->type == VM_ROOM_SAVED) return;
    for (int t = 0; t < VM_MEDIA_TABS; t++)
        if (b->media[t].vm.state == VM_LOAD_NONE || b->media[t].vm.state == VM_LOAD_FAILED) {
            free(b->media[t].cursor);
            b->media[t].cursor = NULL;
            media_fetch(b, t);
        }
}

const vm_profile *bridge_profile(bridge *b) {
    static const vm_profile empty;
    if (!b || !b->room[0]) return &empty;
    prof_bind(b);
    if (!b->prof_dirty) return &b->prof;
    b->prof_dirty = false;
    br_prof_free(b);
    const vm_chat *c = bridge_current_chat(b);
    if (!c) return &b->prof;
    if (c->type == VM_ROOM_PRIVATE && c->peer_id) {
        b->prof_doc = br_get_doc(b, GJ_PROFILE, c->peer_id);
        const jl_val *o = jl_root(b->prof_doc);
        if (o) {
            b->prof.state = VM_LOAD_READY;
            b->prof.username = br_nz(jl_str(o, "username")) ? jl_str(o, "username") : NULL;
            b->prof.phone = br_nz(jl_str(o, "phone")) ? jl_str(o, "phone") : NULL;
            b->prof.bio = br_nz(jl_str(o, "signature")) ? jl_str(o, "signature") : NULL;
            b->prof.restricted = jl_bool(o, "restricted", false);
        } else b->prof.state = b->prof_req ? VM_LOAD_LOADING : b->prof_failed ? VM_LOAD_FAILED : VM_LOAD_NONE;
    } else if (c->type == VM_ROOM_GROUP) {
        b->prof_doc = br_get_doc(b, GJ_GROUP, b->room);
        const jl_val *o = jl_root(b->prof_doc);
        if (o) {
            b->prof.state = VM_LOAD_READY;
            b->prof.description = br_nz(jl_str(o, "description")) ? jl_str(o, "description") : NULL;
            const char *ann = jl_str(jl_get(o, "announcement"), "content");
            b->prof.announcement = br_nz(ann) ? ann : NULL;
            b->prof.member_count = (int)jl_num(o, "member_count", 0);
            b->prof.my_role = (int)jl_num(o, "my_role", 0);
            b->mem_doc = br_get_doc(b, GJ_MEMBERS, b->room);
            if (b->mem_doc) b->prof.nmembers = br_parse_members(b, b->room, jl_root(b->mem_doc), &b->members, false, NULL, NULL, 0);
            b->prof.members = b->members;
        } else {
            bool same = strcmp(b->grp.room, b->room) == 0;
            b->prof.state = same && b->grp.req ? VM_LOAD_LOADING : same && b->grp.failed ? VM_LOAD_FAILED : VM_LOAD_NONE;
        }
    }
    return &b->prof;
}

const vm_media *bridge_media(const bridge *b, int tab) {
    static const vm_media empty;
    if (!b || tab < 0 || tab >= VM_MEDIA_TABS || !b->room[0] || strcmp(b->prof_room, b->room) != 0) return &empty;
    return &b->media[tab].vm;
}

bool bridge_media_more(bridge *b, int tab) {
    if (!b || b->blocked || tab < 0 || tab >= VM_MEDIA_TABS || strcmp(b->prof_room, b->room) != 0) return false;
    if (!b->media[tab].vm.has_more) return false;
    return media_fetch(b, tab);
}

/* 共享媒体一页到达：追加条目（字符串指向页面 doc），游标换成 next_cursor */
void br_media_page(bridge *b, int tab, const cc_event *ev) {
    if (tab < 0 || tab >= VM_MEDIA_TABS || ev->req != b->media[tab].req) return;
    b->media[tab].req = 0;
    vm_media *V = &b->media[tab].vm;
    if (ev->kind != CC_EV_DONE) { V->state = br_payload_fail(ev->payload_json) == CC_FAIL_CANCELLED ? VM_LOAD_NONE : VM_LOAD_FAILED; return; }
    jl_doc *d = jl_parse(ev->payload_json, strlen(ev->payload_json), NULL, 0);
    const jl_val *o = jl_root(d);
    jl_doc **np = o ? realloc(b->media[tab].pages, sizeof(jl_doc *) * (size_t)(b->media[tab].npages + 1)) : NULL;
    if (!np) { jl_free(d); V->state = VM_LOAD_FAILED; return; }
    b->media[tab].pages = np;
    b->media[tab].pages[b->media[tab].npages++] = d;
    const jl_val *items = jl_get(o, "items");
    size_t n = jl_count(items);
    if (b->media[tab].n + (int)n > b->media[tab].cap) {
        /* 两个数组都分配成功才换（复核 L2：一个成功一个失败时 items / subs / cap 不一致）；旧数组退役（本帧可能还在用） */
        int cap = b->media[tab].n + (int)n + 16, cur = b->media[tab].n;
        vm_media_item *it = malloc(sizeof(vm_media_item) * (size_t)cap);
        char (*sb)[192] = malloc(sizeof(*b->media[tab].subs) * (size_t)cap);
        if (!it || !sb) {
            free(it);
            free(sb);
            V->state = VM_LOAD_FAILED;
            return;
        }
        if (cur) {
            memcpy(it, b->media[tab].items, sizeof(vm_media_item) * (size_t)cur);
            memcpy(sb, b->media[tab].subs, sizeof(*sb) * (size_t)cur);
        }
        br_bury(b, GV_MEM, b->media[tab].items);
        br_bury(b, GV_MEM, b->media[tab].subs);
        b->media[tab].items = it;
        b->media[tab].subs = sb;
        b->media[tab].cap = cap;
    }
    int64_t now = br_now_ms_of(b);
    for (size_t i = 0; i < n; i++) {
        const jl_val *it = jl_at(items, i);
        const char *type = jl_str(it, "item_type");
        bool is_media = type && (strcmp(type, "image") == 0 || strcmp(type, "video") == 0);
        bool is_voice = type && (strcmp(type, "audio") == 0 || strcmp(type, "voice") == 0);
        bool is_link = type && strcmp(type, "link") == 0;
        bool is_file = type && strcmp(type, "file") == 0;
        if (!(tab == VM_MEDIA_MEDIA ? is_media : tab == VM_MEDIA_FILE ? is_file : tab == VM_MEDIA_LINK ? is_link : is_voice)) continue;
        const jl_val *lp = jl_get(it, "link_preview");
        const char *url = is_link ? (br_nz(jl_str(it, "url")) ? jl_str(it, "url") : jl_str(lp, "url")) : NULL;
        if (is_link && !br_nz(url)) continue;   /* 没有网址的链接项丢掉（同 Android toDomain） */
        int k = b->media[tab].n++;
        vm_media_item *x = &b->media[tab].items[k];
        memset(x, 0, sizeof *x);
        x->message_id = jl_str(it, "message_id");
        x->av = br_av_from_id(x->message_id ? x->message_id : "m");
        b->media[tab].subs[k][0] = 0;
        char day[24] = "";
        bridge_day_label(br_iso_to_ms(jl_str(it, "created_at")), now, day, sizeof day);
        if (tab == VM_MEDIA_MEDIA) {
            x->att_key = jl_str(it, "attachment_key");
            x->att_thumb = br_nz(jl_str(it, "thumbnail_key")) ? jl_str(it, "thumbnail_key") : NULL;
            x->att_size = (int64_t)jl_num(it, "attachment_size", -1);
            x->video = strcmp(type, "video") == 0;
        } else if (tab == VM_MEDIA_FILE) {
            x->title = br_nz(jl_str(it, "attachment_name")) ? jl_str(it, "attachment_name") : TR(searchTypeFile);
            char size[24] = "";
            bridge_format_size((int64_t)jl_num(it, "attachment_size", -1), size, sizeof size);
            snprintf(b->media[tab].subs[k], sizeof b->media[tab].subs[k], "%s%s%s", size, size[0] && day[0] ? " · " : "", day);
        } else if (tab == VM_MEDIA_LINK) {
            const char *title = br_nz(jl_str(lp, "title")) ? jl_str(lp, "title") : NULL, *site = br_nz(jl_str(lp, "site_name")) ? jl_str(lp, "site_name") : NULL;
            x->url = url;
            x->title = title ? title : url;
            /* 同 Android：有标题时副标题是网址，否则是日期 */
            snprintf(b->media[tab].subs[k], sizeof b->media[tab].subs[k], "%s", title ? url : day);
            const char *host = url;   /* 徽标：站点名首字母，没有站点名取域名（去掉 www.） */
            if (!site) {
                const char *p = strstr(url, "://");
                host = p ? p + 3 : url;
                if (!strncmp(host, "www.", 4)) host += 4;
            } else host = site;
            br_link_badge(host, x->badge, sizeof x->badge);
        } else {
            char dur[24] = "";
            if (jl_get(it, "duration_ms")) bridge_format_duration((int64_t)jl_num(it, "duration_ms", 0), dur, sizeof dur);
            x->title = TR(v4InfoVoiceMessage);
            snprintf(b->media[tab].subs[k], sizeof b->media[tab].subs[k], "%s%s%s", dur, dur[0] && day[0] ? " · " : "", day);
        }
    }
    for (int i = 0; i < b->media[tab].n; i++)   /* subs 可能搬了：重指 */
        b->media[tab].items[i].sub = b->media[tab].items[i].title ? b->media[tab].subs[i] : NULL;
    free(b->media[tab].cursor);
    b->media[tab].cursor = NULL;
    const char *cur = jl_str(o, "next_cursor");
    if (br_nz(cur) && strlen(cur) <= CC_ROOM_MEDIA_CURSOR_MAX) {
        size_t cn = strlen(cur);
        b->media[tab].cursor = malloc(cn + 1);
        if (b->media[tab].cursor) memcpy(b->media[tab].cursor, cur, cn + 1);
    }
    V->state = VM_LOAD_READY;
    V->available = jl_bool(o, "available", true);
    V->has_more = jl_bool(o, "has_more", false) && b->media[tab].cursor != NULL;
    V->items = b->media[tab].items;
    V->count = b->media[tab].n;
}

/* 链接页签徽标：取站点名 / 域名的第一个码点（ASCII 小写转大写），不合法的 UTF-8 按单字节处理，写入不超过 cap 并以 0 结尾；
 * 空串给 "#"。原实现沿着续字节一路增长，遇到非法 UTF-8 会越过 badge[8]（独立复核 2026-12-09）。 */
void br_link_badge(const char *host, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!host || !host[0]) {
        if (cap > 1) { out[0] = '#'; out[1] = 0; }
        return;
    }
    int l = 1;
    br_utf8_next((const unsigned char *)host, (int)strnlen(host, 4), &l);
    if (l < 1) l = 1;
    if ((size_t)l > cap - 1) l = (int)(cap - 1);
    memcpy(out, host, (size_t)l);
    out[l] = 0;
    if (l == 1 && out[0] >= 'a' && out[0] <= 'z') out[0] = (char)(out[0] - 32);
}
