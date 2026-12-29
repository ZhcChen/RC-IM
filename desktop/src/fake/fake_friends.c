/* 假核心：好友、申请、黑名单、我的二维码、举报（022 T040）。只有夹具根上有 "friends" 时启用（bridge_source.friends 非 NULL）。
 *
 * 夹具 "friends"：{"users":[额外的用户（可搜索、不是好友）], "incoming":[{"id","user_id","message","created_at"}],
 * "outgoing":[同上], "blocked":[{"user_id","blocked_at"}]}；用户 {"user_id","username","nickname","signature"}。
 * 好友列表取夹具里的私聊会话（friend_user_id / friend_nickname / friend_remark / friend_username / ui.bio，peer_deleted
 * 为对方已注销）。命令在 op_delay 秒后完成并推 DONE / FAILED 与缓存变化事件（CC_EV_FRIENDS 等），同真实核心的合同
 * （chatly_core.h T040）。没加载过的列表读接口返回 0（真实核心有本机缓存时登录即有，这里不模拟缓存）。 */
#include "fake_core_internal.h"

#define FF_MAX 64
typedef struct { char id[64], username[64], nickname[96], remark[100], sig[160], ak[64]; bool deleted; char room[64]; } ff_user;
enum { FK_LOAD_F, FK_LOAD_R, FK_LOAD_B, FK_QR, FK_QR_RESET, FK_SEARCH, FK_REQ, FK_ACCEPT, FK_DECLINE, FK_WITHDRAW, FK_REMARK,
       FK_DELETE, FK_CHAT, FK_BLOCK, FK_UNBLOCK, FK_REPORT, FK_QRCARD, FK_KINDS };

struct fk_friends {
    ff_user friends[FF_MAX];
    int nf;
    ff_user users[FF_MAX];   /* 不是好友的（可搜索） */
    int nu;
    struct { char id[48]; ff_user u; char msg[200]; char created[32]; } in[FF_MAX], out[FF_MAX];
    int nin, nout;
    struct { char id[48]; ff_user u; char status[24]; char msg[200]; char created[32]; char responded[32]; bool incoming; } hist[FF_MAX];
    int nhist;
    struct { ff_user u; char at[32]; } bl[FF_MAX];
    int nbl;
    bool f_loaded, r_loaded, b_loaded, qr_loaded;
    int qr_gen, req_seq;
    struct { cc_req req; int kind; char a[257]; char b[256]; bool flag; double at; } ops[32];
    int nops;
    int fail_n, fail_kind, fail_status, fail_code, fail_loads, fail_gets;
    bool trunc_f, trunc_r, trunc_b;   /* 测试开关：列表标为被核心截断 */
    char *qr_content;                 /* 测试开关：二维码内容（NULL 用默认） */
    char fail_msg[128], fail_stage[16];
    int calls[FK_KINDS];
    fake_fr_report report;
};

static struct fk_friends *F(void *core) { return ((fake_core *)core)->fr; }

static void copy(char *dst, size_t cap, const char *s) { snprintf(dst, cap, "%s", s ? s : ""); }
static void user_from(ff_user *u, const jl_val *o) {
    memset(u, 0, sizeof *u);
    copy(u->id, sizeof u->id, jl_str(o, "user_id"));
    copy(u->username, sizeof u->username, jl_str(o, "username"));
    copy(u->nickname, sizeof u->nickname, jl_str(o, "nickname"));
    copy(u->sig, sizeof u->sig, jl_str(o, "signature"));
    copy(u->ak, sizeof u->ak, jl_str(o, "avatar_object_key"));   /* 夹具给的头像样本文件名（假图片来源按它找文件） */
}
static ff_user *find_in(ff_user *arr, int n, const char *id) {
    for (int i = 0; id && i < n; i++)
        if (!strcmp(arr[i].id, id)) return &arr[i];
    return NULL;
}
/* 任意已知用户（好友、额外用户、申请与黑名单里的） */
static const ff_user *any_user(struct fk_friends *f, const char *id) {
    const ff_user *u = find_in(f->friends, f->nf, id);
    if (!u) u = find_in(f->users, f->nu, id);
    for (int i = 0; !u && i < f->nin; i++) if (!strcmp(f->in[i].u.id, id)) u = &f->in[i].u;
    for (int i = 0; !u && i < f->nout; i++) if (!strcmp(f->out[i].u.id, id)) u = &f->out[i].u;
    for (int i = 0; !u && i < f->nhist; i++) if (!strcmp(f->hist[i].u.id, id)) u = &f->hist[i].u;
    for (int i = 0; !u && i < f->nbl; i++) if (!strcmp(f->bl[i].u.id, id)) u = &f->bl[i].u;
    return u;
}

void fki_friends_parse(fake_core *fk, const jl_val *root) {
    const jl_val *fr = jl_get(root, "friends");
    if (!fr || fr->type != JL_OBJ) return;
    struct fk_friends *f = calloc(1, sizeof *f);
    if (!f) return;
    fk->fr = f;
    for (int i = 0; i < fk->nchat && f->nf < FF_MAX; i++) {
        const fk_chat *c = &fk->chats[i];
        if (c->room_type != CC_ROOM_PRIVATE || !c->friend_user_id) continue;
        ff_user *u = &f->friends[f->nf++];
        memset(u, 0, sizeof *u);
        copy(u->id, sizeof u->id, c->friend_user_id);
        copy(u->username, sizeof u->username, jl_str(c->node, "friend_username"));
        copy(u->nickname, sizeof u->nickname, jl_str(c->node, "friend_nickname"));
        copy(u->remark, sizeof u->remark, jl_str(c->node, "friend_remark"));
        copy(u->sig, sizeof u->sig, c->ui.bio);
        copy(u->ak, sizeof u->ak, jl_str(c->node, "friend_avatar_object_key"));
        copy(u->room, sizeof u->room, c->room_id);
        u->deleted = c->peer_deleted;
    }
    const jl_val *us = jl_get(fr, "users");
    for (size_t i = 0; i < jl_count(us) && f->nu < FF_MAX; i++) user_from(&f->users[f->nu++], jl_at(us, i));
    for (int dir = 0; dir < 2; dir++) {
        const jl_val *arr = jl_get(fr, dir ? "outgoing" : "incoming");
        for (size_t i = 0; i < jl_count(arr); i++) {
            const jl_val *o = jl_at(arr, i);
            const ff_user *u = any_user(f, jl_str(o, "user_id"));
            if (!u) continue;
            int *n = dir ? &f->nout : &f->nin;
            if (*n >= FF_MAX) break;
            if (dir) {
                copy(f->out[*n].id, sizeof f->out[0].id, jl_str(o, "id"));
                f->out[*n].u = *u;
                copy(f->out[*n].msg, sizeof f->out[0].msg, jl_str(o, "message"));
                copy(f->out[*n].created, sizeof f->out[0].created, jl_str(o, "created_at"));
            } else {
                copy(f->in[*n].id, sizeof f->in[0].id, jl_str(o, "id"));
                f->in[*n].u = *u;
                copy(f->in[*n].msg, sizeof f->in[0].msg, jl_str(o, "message"));
                copy(f->in[*n].created, sizeof f->in[0].created, jl_str(o, "created_at"));
            }
            (*n)++;
        }
    }
    const jl_val *hs = jl_get(fr, "history");
    for (size_t i = 0; i < jl_count(hs) && f->nhist < FF_MAX; i++) {
        const jl_val *o = jl_at(hs, i);
        const ff_user *u = any_user(f, jl_str(o, "user_id"));
        if (!u) continue;
        copy(f->hist[f->nhist].id, sizeof f->hist[0].id, jl_str(o, "id"));
        f->hist[f->nhist].u = *u;
        copy(f->hist[f->nhist].status, sizeof f->hist[0].status, jl_str(o, "status"));
        copy(f->hist[f->nhist].msg, sizeof f->hist[0].msg, jl_str(o, "message"));
        copy(f->hist[f->nhist].created, sizeof f->hist[0].created, jl_str(o, "created_at"));
        copy(f->hist[f->nhist].responded, sizeof f->hist[0].responded, jl_str(o, "responded_at"));
        f->hist[f->nhist].incoming = jl_bool(o, "is_incoming", false);
        f->nhist++;
    }
    const jl_val *bl = jl_get(fr, "blocked");
    for (size_t i = 0; i < jl_count(bl) && f->nbl < FF_MAX; i++) {
        const jl_val *o = jl_at(bl, i);
        const ff_user *u = any_user(f, jl_str(o, "user_id"));
        if (!u) continue;
        f->bl[f->nbl].u = *u;
        copy(f->bl[f->nbl].at, sizeof f->bl[0].at, jl_str(o, "blocked_at"));
        f->nbl++;
    }
}
void fki_friends_free(fake_core *fk) {
    if (fk->fr) free(fk->fr->qr_content);
    free(fk->fr);
    fk->fr = NULL;
}

/* ------------------------------------------------------------------ JSON */
static const char *display_of(const ff_user *u) {
    return u->remark[0] ? u->remark : u->nickname[0] ? u->nickname : u->username[0] ? u->username : u->id;
}
static void w_user(sb *b, const ff_user *u, bool friend_fields, int is_friend) {
    bool any = false;
    fki_sb_put(b, "{");
    fki_kv_str(b, &any, "user_id", u->id);
    if (u->username[0]) fki_kv_str(b, &any, "username", u->username);
    if (u->nickname[0]) fki_kv_str(b, &any, "nickname", u->nickname);
    fki_kv_str(b, &any, "display_name", friend_fields ? display_of(u) : u->nickname[0] ? u->nickname : u->username[0] ? u->username : u->id);
    if (friend_fields && u->remark[0]) fki_kv_str(b, &any, "remark", u->remark);
    if (u->sig[0]) fki_kv_str(b, &any, "signature", u->sig);
    if (u->ak[0]) fki_kv_str(b, &any, "avatar_object_key", u->ak);
    fki_kv_bool(b, &any, "account_deleted", u->deleted);
    if (is_friend >= 0) fki_kv_bool(b, &any, "is_friend", is_friend == 1);
    fki_sb_put(b, "}");
}
static void w_req_ex(sb *b, const char *id, const ff_user *u, const char *status, const char *msg, const char *created, const char *responded, bool incoming) {
    bool any = false;
    fki_sb_put(b, "{");
    fki_kv_str(b, &any, "id", id);
    fki_kv_str(b, &any, "status", status && status[0] ? status : "pending");
    if (msg && msg[0]) fki_kv_str(b, &any, "message", msg);
    fki_kv_str(b, &any, "created_at", created && created[0] ? created : "2026-11-18T10:24:00Z");
    if (responded && responded[0]) fki_kv_str(b, &any, "responded_at", responded);
    fki_kv_bool(b, &any, "is_incoming", incoming);
    fki_sb_key(b, &any, "user");
    w_user(b, u, false, -1);
    fki_sb_put(b, "}");
}
static void w_req(sb *b, const char *id, const ff_user *u, const char *msg, const char *created, bool incoming) {
    w_req_ex(b, id, u, "pending", msg, created, NULL, incoming);
}

/* 读缓存失败注入（fake_core_fr_fail_gets）：同真实核心读缓存出错时返回负数 */
static bool get_fails(struct fk_friends *f) {
    if (f->fail_gets <= 0) return false;
    f->fail_gets--;
    return true;
}
static int s_friends_get(void *core, char *buf, size_t cap) {
    struct fk_friends *f = F(core);
    if (cap) buf[0] = 0;
    if (get_fails(f)) return CC_ERR_INVALID;
    if (!f->f_loaded) return 0;
    sb b = { 0 };
    fki_sb_put(&b, f->trunc_f ? "{\"source\":\"server\",\"truncated\":true,\"items\":[" : "{\"source\":\"server\",\"truncated\":false,\"items\":[");
    for (int i = 0; i < f->nf; i++) {
        if (i) fki_sb_put(&b, ",");
        w_user(&b, &f->friends[i], true, -1);
    }
    fki_sb_put(&b, "]}");
    return fki_copy_out(&b, buf, cap);
}
static int s_requests_get(void *core, char *buf, size_t cap) {
    struct fk_friends *f = F(core);
    if (cap) buf[0] = 0;
    if (get_fails(f)) return CC_ERR_INVALID;
    if (!f->r_loaded) return 0;
    sb b = { 0 };
    char head[96];
    snprintf(head, sizeof head, "{\"pending_incoming\":%d,\"truncated\":%s,\"incoming\":[", f->nin, f->trunc_r ? "true" : "false");
    fki_sb_put(&b, head);
    for (int i = 0; i < f->nin; i++) {
        if (i) fki_sb_put(&b, ",");
        w_req(&b, f->in[i].id, &f->in[i].u, f->in[i].msg, f->in[i].created, true);
    }
    fki_sb_put(&b, "],\"outgoing\":[");
    for (int i = 0; i < f->nout; i++) {
        if (i) fki_sb_put(&b, ",");
        w_req(&b, f->out[i].id, &f->out[i].u, f->out[i].msg, f->out[i].created, false);
    }
    fki_sb_put(&b, "],\"history\":[");
    for (int i = 0; i < f->nhist; i++) {
        if (i) fki_sb_put(&b, ",");
        w_req_ex(&b, f->hist[i].id, &f->hist[i].u, f->hist[i].status, f->hist[i].msg, f->hist[i].created, f->hist[i].responded, f->hist[i].incoming);
    }
    fki_sb_put(&b, "]}");
    return fki_copy_out(&b, buf, cap);
}
static int s_requests_pending(void *core) {
    struct fk_friends *f = F(core);
    return f->r_loaded ? f->nin : -1;
}
static int s_blocked_get(void *core, char *buf, size_t cap) {
    struct fk_friends *f = F(core);
    if (cap) buf[0] = 0;
    if (get_fails(f)) return CC_ERR_INVALID;
    if (!f->b_loaded) return 0;
    sb b = { 0 };
    fki_sb_put(&b, f->trunc_b ? "{\"truncated\":true,\"items\":[" : "{\"truncated\":false,\"items\":[");
    for (int i = 0; i < f->nbl; i++) {
        bool any = false;
        const ff_user *u = &f->bl[i].u;
        fki_sb_put(&b, i ? ",{" : "{");
        fki_kv_str(&b, &any, "user_id", u->id);
        if (u->username[0]) fki_kv_str(&b, &any, "username", u->username);
        if (u->nickname[0]) fki_kv_str(&b, &any, "nickname", u->nickname);
        fki_kv_str(&b, &any, "display_name", u->nickname[0] ? u->nickname : u->username[0] ? u->username : u->id);
        if (u->ak[0]) {   /* 同真实核心：黑名单项只有 avatar_url（服务端 avatarUrl），没有 object key */
            char au[160];
            snprintf(au, sizeof au, "https://example.invalid/avatars/%s", u->ak);
            fki_kv_str(&b, &any, "avatar_url", au);
        }
        fki_kv_str(&b, &any, "blocked_at", f->bl[i].at[0] ? f->bl[i].at : "2026-11-16T09:00:00Z");
        fki_sb_put(&b, "}");
    }
    fki_sb_put(&b, "]}");
    return fki_copy_out(&b, buf, cap);
}
static void w_qr(sb *b, int gen, const char *content) {
    if (content) {   /* 测试开关：指定内容（超长二维码） */
        bool any = false;
        fki_sb_put(b, "{");
        fki_kv_str(b, &any, "qr_content", content);
        fki_sb_put(b, "}");
        return;
    }
    char t[256];
    snprintf(t, sizeof t, "{\"token\":\"fake-qr-%d\",\"created_at\":\"2026-11-18T10:00:00Z\",\"url\":\"https://chatly.me/u/qr/fake-qr-%d\","
                          "\"qr_content\":\"https://chatly.me/u/qr/fake-qr-%d\"}", gen, gen, gen);
    fki_sb_put(b, t);
}
static int s_my_qr_get(void *core, char *buf, size_t cap) {
    struct fk_friends *f = F(core);
    if (cap) buf[0] = 0;
    if (get_fails(f)) return CC_ERR_INVALID;
    if (!f->qr_loaded) return 0;
    sb b = { 0 };
    w_qr(&b, f->qr_gen, f->qr_content);
    return fki_copy_out(&b, buf, cap);
}

/* ------------------------------------------------------------------ 命令（op_delay 后完成） */
static cc_req queue(void *core, int kind, const char *a, const char *b2, bool flag) {
    fake_core *fk = core;
    struct fk_friends *f = fk->fr;
    if (f->nops >= (int)(sizeof f->ops / sizeof f->ops[0])) return 0;
    f->calls[kind]++;
    cc_req req = ++fk->next_req;
    f->ops[f->nops].req = req;
    f->ops[f->nops].kind = kind;
    copy(f->ops[f->nops].a, sizeof f->ops[0].a, a);
    copy(f->ops[f->nops].b, sizeof f->ops[0].b, b2);
    f->ops[f->nops].flag = flag;
    f->ops[f->nops].at = fk->now + fk->op_delay;
    f->nops++;
    return req;
}
static bool is_load(int kind) { return kind == FK_LOAD_F || kind == FK_LOAD_R || kind == FK_LOAD_B || kind == FK_QR || kind == FK_SEARCH || kind == FK_QRCARD; }

static cc_req s_friends_load(void *core) { return queue(core, FK_LOAD_F, NULL, NULL, false); }
static cc_req s_requests_load(void *core) { return queue(core, FK_LOAD_R, NULL, NULL, false); }
static cc_req s_blocked_load(void *core) { return queue(core, FK_LOAD_B, NULL, NULL, false); }
static cc_req s_my_qr_load(void *core, bool reset) { return queue(core, reset ? FK_QR_RESET : FK_QR, NULL, NULL, reset); }
static cc_req s_user_search(void *core, const char *kw, int limit) {
    int a, e;   /* 同核心：去空白后空或超过 256 字节不受理；limit 0 为 20、超过 50 按 50（记在请求的 b 里） */
    bridge_utf8_trim(kw ? kw : "", (int)strlen(kw ? kw : ""), &a, &e);
    if (e <= a || e - a > 256) return 0;
    char lim[16];
    snprintf(lim, sizeof lim, "%d", limit <= 0 ? 20 : limit > 50 ? 50 : limit);
    return queue(core, FK_SEARCH, kw, lim, false);
}
/* 同核心：令牌只收 [A-Za-z0-9_-]、最长 128；假核心里令牌就是用户 ID 或用户名（找不到按 404） */
static cc_req s_qr_card_load(void *core, const char *token) {
    if (!token || !token[0] || strlen(token) > 128) return 0;
    for (const char *p = token; *p; p++)
        if (!((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || *p == '_' || *p == '-')) return 0;
    return queue(core, FK_QRCARD, token, NULL, false);
}
static cc_req s_request_send(void *core, const char *uid, const char *msg) {
    if (msg) {   /* 同核心：去空白后超过 1024 字节不受理 */
        int a, e;
        bridge_utf8_trim(msg, (int)strlen(msg), &a, &e);
        if (e - a > 1024) return 0;
    }
    return uid ? queue(core, FK_REQ, uid, msg, false) : 0;
}
static cc_req s_request_respond(void *core, const char *rid, bool accept) { return rid ? queue(core, accept ? FK_ACCEPT : FK_DECLINE, rid, NULL, accept) : 0; }
static cc_req s_request_withdraw(void *core, const char *rid) { return rid ? queue(core, FK_WITHDRAW, rid, NULL, false) : 0; }
static cc_req s_remark_set(void *core, const char *uid, const char *remark) { return uid ? queue(core, FK_REMARK, uid, remark, false) : 0; }
static cc_req s_friend_delete(void *core, const char *uid) { return uid ? queue(core, FK_DELETE, uid, NULL, false) : 0; }
static cc_req s_friend_chat(void *core, const char *uid) { return uid ? queue(core, FK_CHAT, uid, NULL, false) : 0; }
static cc_req s_user_block(void *core, const char *uid, bool block) { return uid ? queue(core, block ? FK_BLOCK : FK_UNBLOCK, uid, NULL, block) : 0; }
/* 同核心 cc_at_mime_of 的 image 类（按最后一个点后的扩展名，不分大小写） */
static bool shot_is_image(const char *p) {
    static const char *const EXT[] = { "jpg", "jpeg", "png", "gif", "webp", "heic", "heif", "bmp", "tif", "tiff", "svg" };
    const char *dot = p ? strrchr(p, '.') : NULL;
    if (!dot || strchr(dot, '/') || strchr(dot, '\\') || !dot[1] || strlen(dot + 1) > 8) return false;
    char ext[10];
    size_t i = 0;
    for (const char *q = dot + 1; *q && i < sizeof ext - 1; q++) ext[i++] = (char)((*q >= 'A' && *q <= 'Z') ? *q + 32 : *q);
    ext[i] = 0;
    for (size_t k = 0; k < sizeof EXT / sizeof EXT[0]; k++)
        if (!strcmp(ext, EXT[k])) return true;
    return false;
}
static cc_req s_report_submit(void *core, const cc_report_in *in) {
    struct fk_friends *f = F(core);
    /* 入参校验同核心：类型、ID、截图数量与扩展名（只收图片）、说明去首尾空白后不能为空、至少一张截图或带最近消息 */
    if (!in || (in->target_type != CC_REPORT_USER && in->target_type != CC_REPORT_ROOM) || !in->target_id || !in->target_id[0] || in->screenshot_count > 4) return 0;   /* 同核心 FR_REPORT_SHOTS_MAX */
    int a = 0, e = 0;
    if (in->content) bridge_utf8_trim(in->content, (int)strlen(in->content), &a, &e);
    if (e <= a || (!in->screenshot_count && !in->include_recent_messages)) return 0;
    for (size_t i = 0; i < in->screenshot_count; i++)
        if (!in->screenshots || !shot_is_image(in->screenshots[i])) return 0;
    fake_fr_report *r = &f->report;
    r->calls++;
    r->target_type = in->target_type;
    copy(r->target, sizeof r->target, in->target_id);
    copy(r->room, sizeof r->room, in->room_id);
    copy(r->reason, sizeof r->reason, in->reason);
    copy(r->content, sizeof r->content, in->content);
    r->nshots = (int)in->screenshot_count;
    r->recent = in->include_recent_messages;
    return queue(core, FK_REPORT, in->target_id, NULL, false);
}

static void fail_event(fake_core *fk, cc_req req, int fail, int status, int code, const char *msg, const char *stage) {
    static const char *const kinds[] = { "none", "offline", "timeout", "cancelled", "unauthorized", "forbidden", "not_found", "server",
                                         "decoding", "invalid_response", "upgrade_required", "unknown" };
    sb b = { 0 };
    bool any = false;
    fki_sb_put(&b, "{");
    fki_kv_int(&b, &any, "fail", fail);
    fki_kv_str(&b, &any, "kind", fail >= 0 && fail <= 11 ? kinds[fail] : "unknown");
    fki_kv_int(&b, &any, "status", status);
    if (code) fki_kv_int(&b, &any, "code", code);
    if (msg && msg[0]) fki_kv_str(&b, &any, "server_message", msg);
    if (stage && stage[0]) {
        fki_kv_str(&b, &any, "stage", stage);
        fki_kv_int(&b, &any, "index", 0);
    }
    fki_sb_put(&b, "}");
    fki_push_sb(fk, req, CC_EV_FAILED, &b);
}
static void done_json(fake_core *fk, cc_req req, const char *json) { fki_push_event(fk, req, CC_EV_DONE, json); }
static void changed(fake_core *fk, int kind, const char *payload) { fki_push_event(fk, 0, kind, payload); }

static void trim_copy(char *dst, size_t cap, const char *s) {
    int a, e;
    bridge_utf8_trim(s ? s : "", (int)strlen(s ? s : ""), &a, &e);
    size_t n = e > a ? (size_t)(e - a) : 0;
    if (n >= cap) n = cap - 1;
    memcpy(dst, (s ? s : "") + a, n);
    dst[n] = 0;
}
static bool ci_contains(const char *hay, const char *q) {
    size_t n = strlen(q);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < n && p[i] && (p[i] | 32) == (q[i] | 32)) i++;
        if (i == n) return true;
    }
    return false;
}

static void complete(fake_core *fk, int k) {
    struct fk_friends *f = fk->fr;
    cc_req req = f->ops[k].req;
    int kind = f->ops[k].kind;
    char a[257], b2[256];
    bool flag = f->ops[k].flag;
    copy(a, sizeof a, f->ops[k].a);
    copy(b2, sizeof b2, f->ops[k].b);
    memmove(&f->ops[k], &f->ops[k + 1], sizeof f->ops[0] * (size_t)(f->nops - k - 1));
    f->nops--;
    if (is_load(kind) ? f->fail_loads > 0 : f->fail_n > 0) {   /* 失败注入 */
        if (is_load(kind)) f->fail_loads--;
        else f->fail_n--;
        fail_event(fk, req, f->fail_kind, f->fail_status, f->fail_code, f->fail_msg, kind == FK_REPORT ? f->fail_stage : NULL);
        return;
    }
    char buf[600];
    sb b = { 0 };
    switch (kind) {
    case FK_LOAD_F:
        f->f_loaded = true;
        snprintf(buf, sizeof buf, "{\"count\":%d,\"source\":\"server\"}", f->nf);
        changed(fk, CC_EV_FRIENDS, buf);
        snprintf(buf, sizeof buf, "{\"count\":%d,\"truncated\":%s}", f->nf, f->trunc_f ? "true" : "false");
        done_json(fk, req, buf);
        return;
    case FK_LOAD_R:
        f->r_loaded = true;
        snprintf(buf, sizeof buf, "{\"pending_incoming\":%d}", f->nin);
        changed(fk, CC_EV_FRIEND_REQUESTS, buf);
        snprintf(buf, sizeof buf, "{\"incoming\":%d,\"outgoing\":%d,\"truncated\":%s}", f->nin, f->nout, f->trunc_r ? "true" : "false");
        done_json(fk, req, buf);
        return;
    case FK_LOAD_B:
        f->b_loaded = true;
        changed(fk, CC_EV_BLOCKED, "{\"user_id\":null}");
        snprintf(buf, sizeof buf, "{\"count\":%d,\"total\":%d,\"truncated\":%s}", f->nbl, f->nbl, f->trunc_b ? "true" : "false");
        done_json(fk, req, buf);
        return;
    case FK_QR:
    case FK_QR_RESET:
        if (kind == FK_QR_RESET || !f->qr_loaded) f->qr_gen++;
        f->qr_loaded = true;
        w_qr(&b, f->qr_gen, f->qr_content);
        fki_sb_putn(&b, "", 1);
        if (!b.oom) {
            changed(fk, CC_EV_MY_QR, b.p);
            done_json(fk, req, b.p);
        }
        free(b.p);
        return;
    case FK_SEARCH: {
        char kw[128];
        trim_copy(kw, sizeof kw, a);
        fki_sb_put(&b, "{\"keyword\":");
        fki_sb_qstr(&b, kw);
        fki_sb_put(&b, ",\"items\":[");
        int n = 0, lim = atoi(b2);
        for (int pass = 0; pass < 2 && n < lim; pass++) {
            ff_user *arr = pass ? f->users : f->friends;
            int cnt = pass ? f->nu : f->nf;
            for (int i = 0; i < cnt && n < lim; i++) {
                const ff_user *u = &arr[i];
                if (!ci_contains(u->username, kw) && !ci_contains(u->nickname, kw) && !ci_contains(u->id, kw)) continue;
                if (n++) fki_sb_put(&b, ",");
                w_user(&b, u, false, f->f_loaded ? (pass ? 0 : 1) : -1);
            }
        }
        fki_sb_put(&b, "]}");
        fki_push_sb(fk, req, CC_EV_DONE, &b);
        return;
    }
    case FK_QRCARD: {
        const ff_user *u = any_user(f, a);
        for (int pass = 0; !u && pass < 2; pass++) {
            ff_user *arr = pass ? f->users : f->friends;
            int cnt = pass ? f->nu : f->nf;
            for (int i = 0; !u && i < cnt; i++)
                if (!strcmp(arr[i].username, a)) u = &arr[i];
        }
        if (!u) { fail_event(fk, req, CC_FAIL_NOT_FOUND, 404, 40404, NULL, NULL); return; }
        const char *dir = NULL;
        for (int i = 0; i < f->nin; i++) if (!strcmp(f->in[i].u.id, u->id)) dir = "incoming";
        for (int i = 0; i < f->nout; i++) if (!strcmp(f->out[i].u.id, u->id)) dir = "outgoing";
        bool any = false;
        fki_sb_put(&b, "{");
        fki_kv_str(&b, &any, "user_id", u->id);
        fki_kv_str(&b, &any, "username", u->username[0] ? u->username : u->id);
        if (u->nickname[0]) fki_kv_str(&b, &any, "nickname", u->nickname);
        fki_kv_str(&b, &any, "display_name", u->nickname[0] ? u->nickname : u->username[0] ? u->username : u->id);
        if (u->ak[0]) fki_kv_str(&b, &any, "avatar_object_key", u->ak);
        fki_kv_bool(&b, &any, "is_friend", find_in(f->friends, f->nf, u->id) != NULL);
        fki_kv_bool(&b, &any, "is_self", false);
        if (dir) fki_kv_str(&b, &any, "pending_direction", dir);
        fki_kv_bool(&b, &any, "account_deleted", u->deleted);
        fki_sb_put(&b, "}");
        fki_push_sb(fk, req, CC_EV_DONE, &b);
        return;
    }
    case FK_REQ: {
        if (find_in(f->friends, f->nf, a)) { fail_event(fk, req, CC_FAIL_UNKNOWN, 409, 40901, "已经是好友", NULL); return; }
        for (int i = 0; i < f->nout; i++)
            if (!strcmp(f->out[i].u.id, a)) { fail_event(fk, req, CC_FAIL_UNKNOWN, 409, 40901, "好友请求正在处理中", NULL); return; }
        const ff_user *u = any_user(f, a);
        if (!u || f->nout >= FF_MAX) { fail_event(fk, req, CC_FAIL_NOT_FOUND, 404, 40404, NULL, NULL); return; }
        memmove(&f->out[1], &f->out[0], sizeof f->out[0] * (size_t)f->nout);   /* 发出的插到最前 */
        snprintf(f->out[0].id, sizeof f->out[0].id, "fr-out-%d", ++f->req_seq);
        f->out[0].u = *u;
        trim_copy(f->out[0].msg, sizeof f->out[0].msg, b2);
        copy(f->out[0].created, sizeof f->out[0].created, "2026-11-18T16:00:00Z");
        f->nout++;
        w_req(&b, f->out[0].id, u, f->out[0].msg, f->out[0].created, false);
        fki_push_sb(fk, req, CC_EV_DONE, &b);
        snprintf(buf, sizeof buf, "{\"pending_incoming\":%d}", f->nin);
        changed(fk, CC_EV_FRIEND_REQUESTS, buf);
        return;
    }
    case FK_ACCEPT:
    case FK_DECLINE:
    case FK_WITHDRAW: {
        bool in = kind != FK_WITHDRAW;
        int n = in ? f->nin : f->nout, at = -1;
        for (int i = 0; i < n; i++)
            if (!strcmp(in ? f->in[i].id : f->out[i].id, a)) at = i;
        if (at < 0) { fail_event(fk, req, CC_FAIL_NOT_FOUND, 404, 40404, NULL, NULL); return; }
        ff_user u = in ? f->in[at].u : f->out[at].u;
        if (in) {
            memmove(&f->in[at], &f->in[at + 1], sizeof f->in[0] * (size_t)(f->nin - at - 1));
            f->nin--;
        } else {
            memmove(&f->out[at], &f->out[at + 1], sizeof f->out[0] * (size_t)(f->nout - at - 1));
            f->nout--;
        }
        if (kind == FK_ACCEPT && f->nf < FF_MAX && !find_in(f->friends, f->nf, u.id)) {
            f->friends[f->nf++] = u;
            ff_user *x = find_in(f->users, f->nu, u.id);
            if (x) {
                *x = f->users[--f->nu];
            }
            snprintf(buf, sizeof buf, "{\"count\":%d,\"source\":\"server\"}", f->nf);
            changed(fk, CC_EV_FRIENDS, buf);
        }
        snprintf(buf, sizeof buf, "{\"id\":\"%s\",\"status\":\"%s\",\"is_incoming\":%s}", a,
                 kind == FK_ACCEPT ? "accepted" : kind == FK_DECLINE ? "declined" : "withdrawn", in ? "true" : "false");
        done_json(fk, req, buf);
        snprintf(buf, sizeof buf, "{\"pending_incoming\":%d}", f->nin);
        changed(fk, CC_EV_FRIEND_REQUESTS, buf);
        return;
    }
    case FK_REMARK: {
        ff_user *u = find_in(f->friends, f->nf, a);
        if (!u) { fail_event(fk, req, CC_FAIL_UNKNOWN, 400, 40001, NULL, NULL); return; }
        trim_copy(u->remark, sizeof u->remark, b2);
        {   /* 同核心 cc_fr_remark_norm：去空白后按码点截到 24 个，截后再去尾部空白 */
            size_t o = 0, n = strlen(u->remark);
            for (int ch = 0; o < n && ch < 24; ch++) {
                o++;
                while (o < n && ((unsigned char)u->remark[o] & 0xC0) == 0x80) o++;
            }
            u->remark[o] = 0;
            char t[sizeof u->remark];
            trim_copy(t, sizeof t, u->remark);
            copy(u->remark, sizeof u->remark, t);
        }
        bool any = false;
        fki_sb_put(&b, "{");
        fki_kv_str(&b, &any, "user_id", a);
        if (u->remark[0]) fki_kv_str(&b, &any, "remark", u->remark);
        else fki_sb_put(&b, ",\"remark\":null");
        fki_sb_put(&b, "}");
        fki_push_sb(fk, req, CC_EV_DONE, &b);
        changed(fk, CC_EV_FRIENDS, "{\"source\":\"server\"}");
        return;
    }
    case FK_DELETE: {
        ff_user *u = find_in(f->friends, f->nf, a);
        if (!u) { fail_event(fk, req, CC_FAIL_NOT_FOUND, 404, 40401, NULL, NULL); return; }
        if (f->nu < FF_MAX) {
            f->users[f->nu] = *u;
            f->users[f->nu++].remark[0] = 0;
        }
        int at = (int)(u - f->friends);
        memmove(&f->friends[at], &f->friends[at + 1], sizeof f->friends[0] * (size_t)(f->nf - at - 1));
        f->nf--;
        snprintf(buf, sizeof buf, "{\"user_id\":\"%s\"}", a);
        done_json(fk, req, buf);
        changed(fk, CC_EV_FRIENDS, "{\"source\":\"server\"}");
        return;
    }
    case FK_CHAT: {
        /* 同服务端 POST /friends/{id}/chat：不要求是好友（群里管理员给成员发消息），只要用户存在 */
        const ff_user *u = find_in(f->friends, f->nf, a);
        if (!u) u = any_user(f, a);
        if (!u) { fail_event(fk, req, CC_FAIL_UNKNOWN, 400, 40002, NULL, NULL); return; }
        snprintf(buf, sizeof buf, "{\"room_id\":\"%s\",\"room_type\":\"private\",\"friend_id\":\"%s\"}", u->room[0] ? u->room : u->id, a);
        done_json(fk, req, buf);
        return;
    }
    case FK_BLOCK:
    case FK_UNBLOCK: {
        int at = -1;
        for (int i = 0; i < f->nbl; i++)
            if (!strcmp(f->bl[i].u.id, a)) at = i;
        if (flag && at < 0) {
            const ff_user *u = any_user(f, a);
            if (u && f->nbl < FF_MAX) {
                memmove(&f->bl[1], &f->bl[0], sizeof f->bl[0] * (size_t)f->nbl);   /* 最近拉黑的在前 */
                f->bl[0].u = *u;
                copy(f->bl[0].at, sizeof f->bl[0].at, "2026-11-18T16:00:00Z");
                f->nbl++;
            }
        } else if (!flag) {
            if (at < 0) { fail_event(fk, req, CC_FAIL_NOT_FOUND, 404, 40401, NULL, NULL); return; }
            memmove(&f->bl[at], &f->bl[at + 1], sizeof f->bl[0] * (size_t)(f->nbl - at - 1));
            f->nbl--;
        }
        snprintf(buf, sizeof buf, "{\"user_id\":\"%s\",\"blocked\":%s}", a, flag ? "true" : "false");
        done_json(fk, req, buf);
        if (f->b_loaded) changed(fk, CC_EV_BLOCKED, buf);
        return;
    }
    case FK_REPORT:
        snprintf(buf, sizeof buf, "{\"report_id\":\"rp-%d\",\"message\":\"ok\",\"screenshots\":%d}", f->report.calls, f->report.nshots);
        done_json(fk, req, buf);
        return;
    }
}

double fki_tick_friends(fake_core *fk, double now) {
    struct fk_friends *f = fk->fr;
    if (!f) return -1;
    for (int k = 0; k < f->nops;) {
        if (now >= f->ops[k].at) complete(fk, k);
        else k++;
    }
    double next = -1;
    for (int k = 0; k < f->nops; k++)
        if (next < 0 || f->ops[k].at - now < next) next = f->ops[k].at - now;
    return next;
}

static const bridge_friend_ops FAKE_OPS = {
    s_friends_load, s_friends_get, s_user_search, s_requests_load, s_requests_get, s_requests_pending, s_request_send,
    s_request_respond, s_request_withdraw, s_remark_set, s_friend_delete, s_friend_chat, s_blocked_load, s_blocked_get,
    s_user_block, s_my_qr_load, s_my_qr_get, s_report_submit, s_qr_card_load, NULL,
};
const bridge_friend_ops *fki_friend_ops(const fake_core *fk) { return fk && fk->fr ? &FAKE_OPS : NULL; }

/* ------------------------------------------------------------------ 测试开关与观察 */
void fake_core_fr_fail(fake_core *fk, int n, int fail, int status, int code, const char *server_message, const char *stage) {
    struct fk_friends *f = fk ? fk->fr : NULL;
    if (!f) return;
    f->fail_n = n;
    f->fail_kind = fail;
    f->fail_status = status;
    f->fail_code = code;
    copy(f->fail_msg, sizeof f->fail_msg, server_message);
    copy(f->fail_stage, sizeof f->fail_stage, stage);
}
void fake_core_fr_fail_loads(fake_core *fk, int n, int fail, int status) {
    struct fk_friends *f = fk ? fk->fr : NULL;
    if (!f) return;
    f->fail_loads = n;
    f->fail_kind = fail;
    f->fail_status = status;
    f->fail_code = 0;
    f->fail_msg[0] = 0;
}
bool fake_core_fr_incoming(fake_core *fk, const char *request_id, const char *user_id, const char *message) {
    struct fk_friends *f = fk ? fk->fr : NULL;
    const ff_user *u = f ? any_user(f, user_id) : NULL;
    if (!u || f->nin >= FF_MAX) return false;
    memmove(&f->in[1], &f->in[0], sizeof f->in[0] * (size_t)f->nin);
    copy(f->in[0].id, sizeof f->in[0].id, request_id);
    f->in[0].u = *u;
    copy(f->in[0].msg, sizeof f->in[0].msg, message);
    copy(f->in[0].created, sizeof f->in[0].created, "2026-11-18T16:30:00Z");
    f->nin++;
    char buf[64];
    snprintf(buf, sizeof buf, "{\"pending_incoming\":%d}", f->nin);
    changed(fk, CC_EV_FRIEND_REQUESTS, buf);   /* 同 WS friend_request_update */
    return true;
}
int fake_core_fr_calls(const fake_core *fk, const char *what) {
    static const char *const names[FK_KINDS] = { "friends_load", "requests_load", "blocked_load", "qr_load", "qr_reset", "search",
                                                 "request", "accept", "decline", "withdraw", "remark", "delete", "chat", "block",
                                                 "unblock", "report", "qr_card" };
    for (int i = 0; fk && fk->fr && what && i < FK_KINDS; i++)
        if (!strcmp(names[i], what)) return fk->fr->calls[i];
    return 0;
}
void fake_core_fr_set_chat_room(fake_core *fk, const char *user_id, const char *room) {
    ff_user *u = fk && fk->fr ? find_in(fk->fr->friends, fk->fr->nf, user_id) : NULL;
    if (u) copy(u->room, sizeof u->room, room);
}
void fake_core_fr_fail_gets(fake_core *fk, int n) {
    if (fk && fk->fr) fk->fr->fail_gets = n;
}
void fake_core_fr_set_truncated(fake_core *fk, char which, bool on) {
    struct fk_friends *f = fk ? fk->fr : NULL;
    if (!f) return;
    if (which == 'f') f->trunc_f = on;
    else if (which == 'r') f->trunc_r = on;
    else if (which == 'b') f->trunc_b = on;
}
void fake_core_fr_set_qr_content(fake_core *fk, const char *content) {
    struct fk_friends *f = fk ? fk->fr : NULL;
    if (!f) return;
    free(f->qr_content);
    f->qr_content = NULL;
    if (content) {
        size_t n = strlen(content);
        f->qr_content = malloc(n + 1);
        if (f->qr_content) memcpy(f->qr_content, content, n + 1);
    }
}
const fake_fr_report *fake_core_fr_last_report(const fake_core *fk) { return fk && fk->fr ? &fk->fr->report : NULL; }
int fake_core_fr_pending_ops(const fake_core *fk) { return fk && fk->fr ? fk->fr->nops : 0; }
