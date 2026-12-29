/* bridge（代号重取、快照 → 视图模型）与假核心（夹具、命令模拟）的单测（022 T087）。不依赖 CUI、不开窗口。
 * 快照由核心公开的构造接口产出（假核心）或在这里直接构造（手动来源），释放计数用包装回调核对。 */
#include "bridge.h"
#include "fake/fake_core.h"
#include "fake/jsonl.h"
#include "paths.h"
#include "platform/platform_common.h"
#include "ui_check.h"
#include "i18n/i18n.h"
#include <time.h>

#include <stdlib.h>

/* ---------------------------------------------------------------- 工具 */

static fake_core *load_demo(void) {
    char path[2048], err[256];
    chatly_fixture_path("demo.json", path, sizeof path);
    fake_core *fk = fake_core_load(path, err, sizeof err);
    if (!fk) fprintf(stderr, "  夹具加载失败：%s\n", err);
    return fk;
}

static const vm_msg *find_vm_msg(const vm_timeline *tl, const char *id) {
    for (int i = 0; i < tl->count; i++)
        if (tl->msgs[i].id && strcmp(tl->msgs[i].id, id) == 0) return &tl->msgs[i];
    return NULL;
}

/* 计数包装：记录 acquire / release / close 次数 */
static bridge_source g_inner;
static int n_list_acq, n_list_rel, n_tl_acq, n_tl_rel, n_tl_close;
static char last_closed[64];
static const cc_chat_list_view *w_list_acquire(void *core) {
    const cc_chat_list_view *v = g_inner.chat_list_acquire(core);
    if (v) n_list_acq++;
    return v;
}
static void w_list_release(const cc_chat_list_view *v) {
    if (v) n_list_rel++;
    g_inner.chat_list_release(v);
}
static const cc_timeline_view *w_tl_acquire(void *core, const char *room) {
    const cc_timeline_view *v = g_inner.timeline_acquire(core, room);
    if (v) n_tl_acq++;
    return v;
}
static void w_tl_release(const cc_timeline_view *v) {
    if (v) n_tl_rel++;
    g_inner.timeline_release(v);
}
static void w_tl_close(void *core, const char *room) {
    n_tl_close++;
    snprintf(last_closed, sizeof last_closed, "%s", room);
    if (g_inner.timeline_close) g_inner.timeline_close(core, room);
}
static void wrap(bridge_source *src) {
    g_inner = *src;
    n_list_acq = n_list_rel = n_tl_acq = n_tl_rel = n_tl_close = 0;
    last_closed[0] = 0;
    src->chat_list_acquire = w_list_acquire;
    src->chat_list_release = w_list_release;
    src->timeline_acquire = w_tl_acquire;
    src->timeline_release = w_tl_release;
    src->timeline_close = w_tl_close;
}

/* ---------------------------------------------------------------- JSON 与格式化 */

void test_jsonl(void) {
    const char *t = "{\"a\":\"x\\u0001y\\u0002\",\"e\":\"\\ud83d\\ude0d\",\"n\":[1,2.5,-3],\"b\":true,\"z\":null,\"o\":{}}";
    char err[64];
    jl_doc *d = jl_parse(t, strlen(t), err, sizeof err);
    CHECK(d != NULL);
    const jl_val *r = jl_root(d);
    CHECK_STR(jl_str(r, "a"), "x\x01y\x02");
    CHECK_STR(jl_str(r, "e"), "\xF0\x9F\x98\x8D");
    CHECK(jl_count(jl_get(r, "n")) == 3 && jl_at(jl_get(r, "n"), 1)->num == 2.5);
    CHECK(jl_bool(r, "b", false) && jl_get(r, "z")->type == JL_NULL && jl_get(r, "o")->type == JL_OBJ);
    CHECK(jl_str(r, "missing") == NULL && jl_num(r, "missing", 7) == 7);
    jl_free(d);
    static const char *bad[] = { "{", "{\"a\":}", "[1,]x", "\"abc", "{\"a\" 1}", "tru" };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        err[0] = 0;
        jl_doc *b = jl_parse(bad[i], strlen(bad[i]), err, sizeof err);
        CHECK(b == NULL && err[0]);
        jl_free(b);
    }
}

void test_bridge_format(void) {
    char b[32];
    bridge_format_size(36864, b, sizeof b);
    CHECK_STR(b, "36 KB");
    bridge_format_size(253952, b, sizeof b);
    CHECK_STR(b, "248 KB");
    bridge_format_size(1258291, b, sizeof b);
    CHECK_STR(b, "1.2 MB");
    bridge_format_size(512, b, sizeof b);
    CHECK_STR(b, "512 B");
    bridge_format_size(-1, b, sizeof b);
    CHECK_STR(b, "");
    bridge_format_duration(12000, b, sizeof b);
    CHECK_STR(b, "0:12");
    bridge_format_duration(84400, b, sizeof b);
    CHECK_STR(b, "1:24");
    bridge_format_duration(-1, b, sizeof b);
    CHECK_STR(b, "");
}

void test_fake_fixture_errors(void) {
    char err[256];
    CHECK(fake_core_parse("{", 1, err, sizeof err) == NULL && err[0]);
    const char *nofmt = "{\"chats\":[]}";
    CHECK(fake_core_parse(nofmt, strlen(nofmt), err, sizeof err) == NULL && strstr(err, "format"));
    const char *noid = "{\"format\":1,\"chats\":[{\"chat\":{\"room_type\":\"group\"}}]}";
    CHECK(fake_core_parse(noid, strlen(noid), err, sizeof err) == NULL && strstr(err, "room_id"));
    const char *badmsg = "{\"format\":1,\"chats\":[{\"chat\":{\"room_id\":\"r\"},\"messages\":[{\"message\":{\"id\":\"1\"}}]}]}";
    CHECK(fake_core_parse(badmsg, strlen(badmsg), err, sizeof err) == NULL && strstr(err, "sender_id"));
    CHECK(fake_core_load("/nonexistent/fixture.json", err, sizeof err) == NULL && err[0]);
    /* 空会话列表合法：bridge 得到空视图模型，当前会话为空 */
    const char *empty = "{\"format\":1,\"chats\":[]}";
    fake_core *fk = fake_core_parse(empty, strlen(empty), err, sizeof err);
    CHECK(fk != NULL);
    bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    CHECK(bridge_chat_list(b)->count == 0 && bridge_current_chat(b) == NULL && bridge_timeline(b)->count == 0);
    CHECK(!bridge_open_room(b, "nope"));
    bridge_destroy(b);
    fake_core_destroy(fk);
}

/* ---------------------------------------------------------------- 转换 */

void test_bridge_convert(void) {
    fake_core *fk = load_demo();
    if (!fk) { CHECK(fk != NULL); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    const vm_chat_list *l = bridge_chat_list(b);
    CHECK(l->count == 10 && l->generation != 0);
    const vm_chat *saved = bridge_find_chat(b, "saved");
    CHECK(saved && saved->type == VM_ROOM_SAVED && saved->pinned && saved->last_out && saved->last_status == VM_ST_READ);
    CHECK(saved && saved->last_attach == VM_AT_NONE && saved->last_sender == NULL);
    const vm_chat *ana = bridge_find_chat(b, "u-ana");
    CHECK(ana && ana->type == VM_ROOM_PRIVATE);
    if (ana) {
        CHECK_STR(ana->name, "VIP · 墨西哥城"); /* 备注优先；昵称单独给资料面板 */
        CHECK_STR(ana->nickname, "Ana López");
        CHECK_STR(ana->remark, "VIP · 墨西哥城");
        CHECK_STR(ana->username, "525512349876");
        CHECK_STR(ana->last_time, "15:51");
        CHECK(ana->av == 1 && ana->online && ana->customer && ana->notify && ana->last_out && ana->last_status == VM_ST_FAILED);
    }
    const vm_chat *g67 = bridge_find_chat(b, "g67");
    if (g67) {
        CHECK_STR(g67->last_sender, "beto");
        CHECK_STR(g67->description, "Grupo oficial de clientes de 67 Mall");
        CHECK(g67->members == 1284 && g67->online_n == 87 && g67->mention && g67->unread == 3);
    } else CHECK(g67 != NULL);
    const vm_chat *vip = bridge_find_chat(b, "g-vip");
    if (vip) CHECK_STR(vip->last_sender, "你"); /* 自己发的：TR(v4GrpYou) */
    const vm_chat *ops = bridge_find_chat(b, "g-ops");
    CHECK(ops && ops->muted && ops->unread == 18);
    const vm_chat *jorge = bridge_find_chat(b, "u-jorge");
    CHECK(jorge && jorge->peer_account_deleted && jorge->last_seen && !jorge->online);
    const vm_chat *miguel = bridge_find_chat(b, "u-miguel");
    CHECK(miguel && miguel->last_attach == VM_AT_IMAGE);
    const vm_chat *sofia = bridge_find_chat(b, "u-sofia");
    CHECK(sofia && sofia->last_attach == VM_AT_VOICE);

    CHECK(bridge_open_room(b, "u-ana"));
    const vm_timeline *tl = bridge_timeline(b);
    CHECK(tl->count == 13); /* 12 条消息 + 1 个日期分隔 */
    CHECK(tl->msgs[0].kind == VM_K_DATE && tl->msgs[0].id == NULL);
    CHECK_STR(tl->msgs[0].text, "今天");
    const vm_msg *m;
    m = find_vm_msg(tl, "1");
    CHECK(m && !m->me && m->kind == VM_K_TEXT && m->status == VM_ST_NONE && m->tr);
    m = find_vm_msg(tl, "4");
    CHECK(m && m->me && m->kind == VM_K_IMAGE && m->status == VM_ST_READ && m->img && strcmp(m->img, "parcel") == 0);
    m = find_vm_msg(tl, "5");
    CHECK(m && m->nreact == 0);   /* 历史消息不带回应：取过（惰性加载）才有（T031 独立复核 M1） */
    m = find_vm_msg(tl, "6");
    CHECK(m && m->has_quote && m->quote_me && m->quote_kind == VM_K_IMAGE);
    if (m) CHECK_STR(m->quote_text, "Tu paquete ya está en camino 🚚");
    CHECK_STR(bridge_self_name(b), "Chen 运营");
    CHECK_STR(bridge_self_id(b), "me"); /* 图片缓存（T092）按它判断换账号 */
    m = find_vm_msg(tl, "51");
    CHECK(m && m->edited && m->status == VM_ST_READ);
    m = find_vm_msg(tl, "54");
    CHECK(m && strchr(m->text, '\x01') && strchr(m->text, '\x02')); /* 可点击片段标记经核心解码后保留 */
    m = find_vm_msg(tl, "52");
    CHECK(m && m->kind == VM_K_RECALLED && m->status == VM_ST_NONE);
    m = find_vm_msg(tl, "53");
    CHECK(m && m->status == VM_ST_FAILED && m->tr == NULL);
    if (m) CHECK_STR(m->time, "15:51");
    bridge_reactions_want(b, "5");
    bridge_sync(b, 0.01);   /* 发出请求 */
    bridge_sync(b, 0.02);   /* 结果到了，快照带上回应 */
    m = find_vm_msg(bridge_timeline(b), "5");
    CHECK(m && m->nreact == 1 && strcmp(m->reacts[0].key, "❤️") == 0 && m->reacts[0].n == 1 && m->reacts[0].mine);

    CHECK(bridge_open_room(b, "u-miguel"));
    tl = bridge_timeline(b);
    m = find_vm_msg(tl, "m-voice");
    CHECK(m && m->kind == VM_K_VOICE);
    if (m) CHECK_STR(m->duration, "0:12");
    m = find_vm_msg(tl, "m-file");
    CHECK(m && m->kind == VM_K_FILE && m->me && m->status == VM_ST_SENT);
    if (m) { CHECK_STR(m->fsize, "248 KB"); CHECK_STR(m->fname, "Recibo_Noviembre.pdf"); }
    m = find_vm_msg(tl, "m-img");
    CHECK(m && m->img && strcmp(m->img, "receipt") == 0);

    CHECK(bridge_open_room(b, "g67"));
    tl = bridge_timeline(b);
    m = find_vm_msg(tl, "g67-sys-1");
    CHECK(m && m->kind == VM_K_SYSTEM && m->time == NULL);
    m = find_vm_msg(tl, "12");
    CHECK(m && m->admin && m->sender_av == 6 && m->has_quote && !m->quote_me);
    if (m) { CHECK_STR(m->sender, "67 Administración"); CHECK_STR(m->quote_sender, "beto"); }
    m = find_vm_msg(tl, "13");
    CHECK(m && m->kind == VM_K_POLL && m->poll_votes == 212 && m->poll_opts[2] && !m->poll_opts[3]);

    CHECK(bridge_open_room(b, "u-jorge"));
    m = find_vm_msg(bridge_timeline(b), "j-sys-2");
    CHECK(m && m->kind == VM_K_SYSTEM && m->danger);
    CHECK(bridge_open_room(b, "u-lucia"));
    m = find_vm_msg(bridge_timeline(b), "l-file");
    if (m) CHECK_STR(m->fsize, "1.2 MB");
    else CHECK(m != NULL);

    bridge_destroy(b);
    fake_core_destroy(fk);
}

/* ---------------------------------------------------------------- 代号重取（假核心） */

void test_bridge_generation(void) {
    fake_core *fk = load_demo();
    if (!fk) { CHECK(fk != NULL); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    wrap(&src);
    bridge *b = bridge_create(&src);

    CHECK(bridge_sync(b, 0));                       /* 首帧必取 */
    CHECK(n_list_acq == 1 && n_list_rel == 0 && n_tl_acq == 0);
    CHECK(!bridge_sync(b, 0.016));                  /* 代号不变：什么都不做 */
    CHECK(!bridge_sync(b, 0.033));
    CHECK(n_list_acq == 1 && n_tl_acq == 0);

    CHECK(bridge_open_room(b, "u-ana"));             /* 进入会话：立即取时间线 */
    CHECK(n_tl_acq == 1 && bridge_timeline(b)->count == 13);
    uint64_t tg = bridge_timeline(b)->generation;
    CHECK(!bridge_sync(b, 0.05));                   /* ana 没有未读：进入不产生新快照 */
    CHECK(n_list_acq == 1 && n_tl_acq == 1 && bridge_timeline(b)->generation == tg);
    CHECK(!bridge_timeline_tail_changed(b));

    /* 发送：会话列表与时间线各重取一次，旧快照各释放一次，末条变了 */
    bridge_send_text(b, "  hola");                  /* 假核心时钟停在上一次 sync（0.05） */
    CHECK(bridge_sync(b, 0.1));
    CHECK(n_list_acq == 2 && n_list_rel == 1 && n_tl_acq == 2 && n_tl_rel == 1);
    CHECK(bridge_timeline_tail_changed(b));
    const vm_timeline *tl = bridge_timeline(b);
    CHECK(tl->count == 14 && tl->generation > tg);
    const vm_msg *last = &tl->msgs[tl->count - 1];
    CHECK(last->me && last->status == VM_ST_PENDING);
    CHECK_STR(last->text, "hola");
    CHECK_STR(last->time, "15:52");
    CHECK(bridge_current_chat(b)->typing && bridge_current_chat(b)->last_status == VM_ST_PENDING);
    CHECK(bridge_next_deadline(b) > 0);

    CHECK(!bridge_sync(b, 0.6));                    /* 还没到定时点（0.65） */
    CHECK(!bridge_timeline_tail_changed(b));
    CHECK(n_list_acq == 2 && n_tl_acq == 2);

    CHECK(bridge_sync(b, 0.7));                     /* 0.6 秒后：已发送 */
    tl = bridge_timeline(b);
    CHECK(tl->msgs[tl->count - 1].status == VM_ST_SENT && !bridge_timeline_tail_changed(b));
    CHECK(bridge_current_chat(b)->last_status == VM_ST_SENT);
    CHECK(!bridge_sync(b, 1.8));
    CHECK(bridge_sync(b, 1.95));                    /* 再 1.2 秒：已读 */
    tl = bridge_timeline(b);
    CHECK(tl->msgs[tl->count - 1].status == VM_ST_READ);
    CHECK(bridge_current_chat(b)->typing);
    CHECK(bridge_sync(b, 3.3));                     /* 3.2 秒：对方回复，正在输入结束，末条变了 */
    tl = bridge_timeline(b);
    CHECK(bridge_timeline_tail_changed(b) && !tl->msgs[tl->count - 1].me && !bridge_current_chat(b)->typing);
    CHECK(bridge_current_chat(b)->unread == 0);     /* 回复到当前会话不加未读 */
    CHECK(bridge_next_deadline(b) < 0);

    int la = n_list_acq, ta = n_tl_acq;
    CHECK(!bridge_sync(b, 10));
    CHECK(n_list_acq == la && n_tl_acq == ta);

    /* 每次重取都释放了上一份：持有的正好一份列表、一份时间线 */
    CHECK(n_list_acq - n_list_rel == 1 && n_tl_acq - n_tl_rel == 1);
    bridge_destroy(b);
    CHECK(n_list_acq == n_list_rel && n_tl_acq == n_tl_rel);
    fake_core_destroy(fk);
}

/* ---------------------------------------------------------------- 代号重取（手动来源：各代号独立变化、撤下） */

static struct {
    uint64_t views, list, tl;
    bool list_gone;
    bool list_fail;      /* acquire 失败（返回 NULL）但代号非 0 */
    uint64_t list_skew;  /* acquire 拿到的快照比查询到的代号新（查询与 acquire 之间核心又发布了一次） */
    bool tl_gone;        /* 时间线还没装配：代号 0、acquire 为 NULL */
    int open_calls;
} M;
static const char *M_CHAT = "{\"room_id\":\"r1\",\"room_type\":\"group\",\"name\":\"G\"}";
static const char *M_CHAT2 = "{\"room_id\":\"r2\",\"room_type\":\"private\",\"friend_nickname\":\"P\"}";
static uint64_t m_views(void *core) { (void)core; return M.views; }
static uint64_t m_list_gen(void *core) { (void)core; return M.list_gone ? 0 : M.list; }
static const cc_chat_list_view *m_list_acquire(void *core) {
    (void)core;
    if (M.list_gone || M.list_fail) return NULL;
    cc_chat_row_in rows[2] = { { M_CHAT, 0, 0, NULL }, { M_CHAT2, 1, 0, NULL } };
    const cc_chat_list_view *v = NULL;
    cc_chat_list_view_create(rows, 2, NULL, M.list + M.list_skew, &v);
    return v;
}
static uint64_t m_tl_gen(void *core, const char *room) { (void)core; (void)room; return M.tl_gone ? 0 : M.tl; }
static const cc_timeline_view *m_tl_acquire(void *core, const char *room) {
    (void)core;
    if (M.tl_gone) return NULL;
    char json[256];
    snprintf(json, sizeof json, "{\"id\":\"m%llu\",\"room_id\":\"%s\",\"sender_id\":\"x\",\"content\":\"hi\"}", (unsigned long long)M.tl, room);
    cc_timeline_item_in it = { json, 0, CC_DELIVERY_SENT, NULL, 0 };
    const cc_timeline_view *v = NULL;
    cc_timeline_view_create(room, &it, 1, NULL, M.tl, &v);
    return v;
}
static void m_open(void *core, const char *room) { (void)core; (void)room; M.open_calls++; }

static bridge *manual_bridge(void) {
    memset(&M, 0, sizeof M);
    M.views = 1;
    M.list = 1;
    M.tl = 1;
    bridge_source src;
    memset(&src, 0, sizeof src);
    src.views_generation = m_views;
    src.chat_list_acquire = m_list_acquire;
    src.chat_list_generation = m_list_gen;
    src.chat_list_release = cc_chat_list_release;
    src.timeline_acquire = m_tl_acquire;
    src.timeline_generation = m_tl_gen;
    src.timeline_release = cc_timeline_release;
    src.open_room = m_open;
    wrap(&src);
    return bridge_create(&src);
}

void test_bridge_room_switch(void) {
    bridge_source bad;
    memset(&bad, 0, sizeof bad);
    CHECK(bridge_create(&bad) == NULL && bridge_create(NULL) == NULL);

    bridge *b = manual_bridge();
    CHECK(b != NULL);
    bridge_sync(b, 0);
    CHECK(bridge_chat_list(b)->count == 2 && n_list_acq == 1);
    CHECK(bridge_open_room(b, "r1") && M.open_calls == 1 && n_tl_acq == 1);
    CHECK_STR(bridge_timeline(b)->msgs[0].id, "m1");

    /* 只有时间线代号变：只重取时间线 */
    M.tl = 2;
    M.views = 2;
    CHECK(bridge_sync(b, 0));
    CHECK(n_list_acq == 1 && n_tl_acq == 2 && n_tl_rel == 1);
    CHECK_STR(bridge_timeline(b)->msgs[0].id, "m2");
    CHECK(bridge_timeline_tail_changed(b));

    /* views 代号没变时，即使子代号变了也不读（核心保证子代号变化必带 views 变化） */
    M.list = 5;
    CHECK(!bridge_sync(b, 0));
    CHECK(n_list_acq == 1);
    M.views = 3;
    CHECK(bridge_sync(b, 0));
    CHECK(n_list_acq == 2 && n_list_rel == 1 && n_tl_acq == 2 && bridge_chat_list(b)->generation == 5);

    /* 切换会话：新时间线立即取到；旧时间线本帧仍有效，下一次 sync 才释放；离开的会话收到 close */
    const vm_timeline *old = bridge_timeline(b);
    const vm_msg *old_msgs = old->msgs;
    const char *old_id = old_msgs[0].id;
    CHECK(bridge_open_room(b, "r2"));
    CHECK(n_tl_acq == 3 && n_tl_rel == 1 && n_tl_close == 1);
    CHECK_STR(last_closed, "r1");
    CHECK_STR(old_id, "m2");                       /* 旧视图模型的字符串仍可读（快照未释放） */
    CHECK_STR(bridge_current_room(b), "r2");
    CHECK(!bridge_timeline_tail_changed(b));
    bridge_sync(b, 0);
    CHECK(n_tl_rel == 2);
    CHECK(bridge_open_room(b, "r2") && n_tl_acq == 3 && n_tl_close == 1); /* 同一会话：不重取 */
    CHECK(!bridge_open_room(b, "nope"));

    /* 撤下（退出登录）：列表代号归零、acquire 为 NULL → 释放旧的，视图模型为空 */
    M.list_gone = true;
    M.views = 4;
    bridge_sync(b, 0);
    CHECK(bridge_chat_list(b)->count == 0 && bridge_chat_list(b)->generation == 0 && n_list_rel == 2);
    CHECK(bridge_current_chat(b) == NULL);
    bridge_destroy(b);
    CHECK(n_list_acq == n_list_rel && n_tl_acq == n_tl_rel);

    /* acquire 失败（代号非 0 却拿到 NULL）：之后 views 一变就补取，不会一直空着 */
    b = manual_bridge();
    M.list_fail = true;
    bridge_sync(b, 0);
    CHECK(bridge_chat_list(b)->count == 0 && n_list_acq == 0);
    M.list_fail = false;
    M.views = 2;                                   /* 列表代号没变，只有别的视图变了 */
    bridge_sync(b, 0);
    CHECK(bridge_chat_list(b)->count == 2 && n_list_acq == 1);
    bridge_destroy(b);

    /* acquire 到的快照比查询的代号新：记快照自己的代号，核心代号追上后不重复取 */
    b = manual_bridge();
    M.list_skew = 1;
    bridge_sync(b, 0);
    CHECK(n_list_acq == 1 && bridge_chat_list(b)->generation == 2);
    M.list = 2;
    M.list_skew = 0;
    M.views = 2;
    bridge_sync(b, 0);
    CHECK(n_list_acq == 1);
    bridge_destroy(b);
    CHECK(n_list_acq == n_list_rel);

    /* 打开会话时时间线还没装配，之后才到：到的那一帧报 arrived（页面这时定未读分隔、贴底），不算“来了新消息”（复核 M-2） */
    b = manual_bridge();
    bridge_sync(b, 0);
    M.tl_gone = true;
    CHECK(bridge_open_room(b, "r1"));
    CHECK(bridge_timeline(b)->count == 0);
    CHECK(!bridge_timeline_arrived(b));
    M.views = 2;
    bridge_sync(b, 0);
    CHECK(!bridge_timeline_arrived(b)); /* 还没到 */
    M.tl_gone = false;
    M.views = 3;
    bridge_sync(b, 0);
    CHECK(bridge_timeline(b)->count == 1);
    CHECK(bridge_timeline_arrived(b));
    CHECK(!bridge_timeline_tail_changed(b));
    M.views = 4;
    M.tl = 2;
    bridge_sync(b, 0);
    CHECK(!bridge_timeline_arrived(b)); /* 之后来新消息只报 tail_changed */
    CHECK(bridge_timeline_tail_changed(b));
    bridge_sync(b, 0);
    CHECK(!bridge_timeline_arrived(b) && !bridge_timeline_tail_changed(b));
    bridge_destroy(b);
}

/* 复核补测：自己的消息按投递状态（UNCERTAIN 显示为发送中）、对方消息不显示状态；时间线代号记快照自己的 */
static uint64_t s_tl, s_skew;
static void s_self(void *core, const char **id, const char **name) {
    (void)core;
    *id = "me";
    *name = "Me";
}
static uint64_t s_tl_gen(void *core, const char *room) { (void)core; (void)room; return s_tl; }
static const cc_timeline_view *s_tl_acquire(void *core, const char *room) {
    (void)core;
    const char *j[4] = {
        "{\"id\":\"a\",\"room_id\":\"r1\",\"sender_id\":\"me\",\"content\":\"1\"}",
        "{\"id\":\"b\",\"room_id\":\"r1\",\"sender_id\":\"me\",\"content\":\"2\",\"status\":\"read\"}",
        "{\"id\":\"c\",\"room_id\":\"r1\",\"sender_id\":\"other\",\"content\":\"3\",\"status\":\"read\"}",
        "{\"id\":\"d\",\"room_id\":\"r1\",\"sender_id\":\"me\",\"content\":\"4\"}",
    };
    cc_timeline_item_in it[4] = {
        { j[0], 1, CC_DELIVERY_UNCERTAIN, NULL, 0 },
        { j[1], 2, CC_DELIVERY_SENT, NULL, 0 },
        { j[2], 3, CC_DELIVERY_SENT, NULL, 0 },
        { j[3], 4, CC_DELIVERY_FAILED, NULL, 0 },
    };
    const cc_timeline_view *v = NULL;
    cc_timeline_view_create(room, it, 4, NULL, s_tl + s_skew, &v);
    return v;
}

void test_bridge_status_skew(void) {
    bridge *b = manual_bridge(); /* 先用手动来源建好，再换时间线与“自己” */
    bridge_destroy(b);
    memset(&M, 0, sizeof M);
    M.views = 1;
    M.list = 1;
    s_tl = 1;
    s_skew = 1; /* acquire 拿到的时间线快照比查询的代号新 */
    bridge_source src;
    memset(&src, 0, sizeof src);
    src.views_generation = m_views;
    src.chat_list_acquire = m_list_acquire;
    src.chat_list_generation = m_list_gen;
    src.chat_list_release = cc_chat_list_release;
    src.timeline_acquire = s_tl_acquire;
    src.timeline_generation = s_tl_gen;
    src.timeline_release = cc_timeline_release;
    src.self = s_self;
    wrap(&src);
    int acq0 = n_tl_acq;
    b = bridge_create(&src);
    CHECK(b != NULL);
    if (!b) return;
    bridge_sync(b, 0);
    CHECK(bridge_open_room(b, "r1"));
    const vm_timeline *tl = bridge_timeline(b);
    CHECK(tl->count == 4);
    if (tl->count == 4) {
        /* 结果不确定：单独一态（T023：灰色、由用户决定重发或丢弃，不当失败，也不再显示成一直“发送中”） */
        CHECK((tl->msgs[0].status) == (VM_ST_UNCERTAIN));
        CHECK((tl->msgs[1].status) == (VM_ST_READ));
        CHECK((tl->msgs[2].status) == (VM_ST_NONE));    /* 对方的消息即使带 status 也不显示对勾 */
        CHECK((tl->msgs[3].status) == (VM_ST_FAILED));
    }
    /* 核心代号追上快照自己的代号：不重复取 */
    s_tl = 2;
    s_skew = 0;
    M.views = 2;
    bridge_sync(b, 0);
    CHECK((n_tl_acq - acq0) == (1));
    bridge_destroy(b);
    CHECK(n_tl_acq == n_tl_rel);
}

/* ---------------------------------------------------------------- 假核心命令 */

void test_fake_core_flow(void) {
    fake_core *fk = load_demo();
    if (!fk) { CHECK(fk != NULL); return; }
    CHECK_STR(fake_core_initial_room(fk), "u-ana");
    bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);

    /* 进入有未读和 @ 的群：下一帧未读清零 */
    CHECK(bridge_open_room(b, "g67"));
    CHECK(bridge_find_chat(b, "g67")->unread == 3);
    bridge_sync(b, 0.1);
    CHECK(bridge_find_chat(b, "g67")->unread == 0 && !bridge_find_chat(b, "g67")->mention);

    /* 在群里发送后切到别的会话：回复到 g67 时不在当前会话，未读 +1，发送者是夹具的群回复人 */
    bridge_send_text(b, "x");
    bridge_sync(b, 0.2);
    CHECK(bridge_find_chat(b, "g67")->typing);
    CHECK(bridge_open_room(b, "u-carlos"));
    bridge_sync(b, 0.3);
    CHECK(!bridge_current_chat(b)->typing);          /* 正在输入只属于 g67 */
    bridge_sync(b, 3.5);
    const vm_chat *g67 = bridge_find_chat(b, "g67");
    CHECK(g67->unread == 1 && !g67->typing && !g67->last_out);
    CHECK_STR(g67->last_sender, "beto");
    CHECK(!bridge_timeline_tail_changed(b));         /* 当前会话（carlos）没有新消息 */

    /* 收藏夹发送：没有自动回复，停在已发送 */
    CHECK(bridge_open_room(b, "saved"));
    bridge_send_text(b, "note");
    bridge_sync(b, 4.0);
    CHECK(!bridge_current_chat(b)->typing);
    bridge_sync(b, 4.7);
    bridge_sync(b, 9.0);
    const vm_timeline *tl = bridge_timeline(b);
    CHECK(tl->msgs[tl->count - 1].status == VM_ST_SENT && bridge_current_chat(b)->last_status == VM_ST_SENT);
    CHECK(bridge_next_deadline(b) < 0);

    /* 对方已删除：发送被拒 */
    CHECK(bridge_open_room(b, "u-jorge"));
    int before = bridge_timeline(b)->count;
    bridge_send_text(b, "hola");
    bridge_sync(b, 9.1);
    CHECK(bridge_timeline(b)->count == before);

    /* 重发失败消息：发送中 → 已发送 → 已读；它是末条，会话预览状态同步 */
    CHECK(bridge_open_room(b, "u-ana"));
    bridge_retry(b, "53");
    bridge_retry(b, "3");                            /* 不是失败消息：忽略 */
    bridge_sync(b, 9.2);
    CHECK(find_vm_msg(bridge_timeline(b), "53")->status == VM_ST_PENDING);
    CHECK(find_vm_msg(bridge_timeline(b), "3")->status == VM_ST_READ);
    CHECK(bridge_current_chat(b)->last_status == VM_ST_PENDING);
    bridge_sync(b, 9.8);
    CHECK(find_vm_msg(bridge_timeline(b), "53")->status == VM_ST_SENT);
    bridge_sync(b, 11.1);
    CHECK(find_vm_msg(bridge_timeline(b), "53")->status == VM_ST_READ && bridge_current_chat(b)->last_status == VM_ST_READ);

    /* 回应（022 T031，不做乐观更新）：取消自己的唯一回应，核心完成后整个回应消失；再点一次回来 */
    bridge_reactions_want(b, "5");   /* 历史回应先取回（M1） */
    bridge_sync(b, 11.11);
    bridge_sync(b, 11.12);
    CHECK(find_vm_msg(bridge_timeline(b), "5")->nreact == 1);
    CHECK(bridge_react(b, "5", "❤️"));
    CHECK(bridge_react_busy(b, "5") && !bridge_react(b, "5", "❤️"));   /* 同一条在途：不再发 */
    bridge_sync(b, 11.15);
    CHECK(find_vm_msg(bridge_timeline(b), "5")->nreact == 1);             /* 在途：界面不变 */
    bridge_sync(b, 12);
    CHECK(find_vm_msg(bridge_timeline(b), "5")->nreact == 0 && !bridge_react_busy(b, "5"));
    CHECK(bridge_react(b, "5", "❤️"));
    bridge_sync(b, 12.5);
    const vm_msg *m = find_vm_msg(bridge_timeline(b), "5");
    CHECK(m->nreact == 1 && m->reacts[0].n == 1 && m->reacts[0].mine);

    /* 静音与通知 */
    bridge_set_muted(b, "u-ana", true);
    bridge_set_notify(b, "u-ana", false);
    bridge_sync(b, 12.2);
    CHECK(bridge_current_chat(b)->muted && !bridge_current_chat(b)->notify);
    bridge_set_muted(b, "u-ana", false);
    bridge_set_notify(b, "u-ana", true);
    bridge_sync(b, 12.3);
    CHECK(!bridge_current_chat(b)->muted && bridge_current_chat(b)->notify);

    bridge_destroy(b);
    fake_core_destroy(fk);
}

/* ================================================================ 022 T022 / T023 */

static fake_core *load_t022(void) {
    char path[2048], err[256];
    chatly_fixture_path("t022.json", path, sizeof path);
    fake_core *fk = fake_core_load(path, err, sizeof err);
    if (!fk) fprintf(stderr, "  夹具加载失败：%s\n", err);
    return fk;
}

static int64_t local_noon_ms(int y, int mo, int d) {
    struct tm t;
    memset(&t, 0, sizeof t);
    t.tm_year = y - 1900;
    t.tm_mon = mo - 1;
    t.tm_mday = d;
    t.tm_hour = 12;
    t.tm_isdst = -1;
    return (int64_t)mktime(&t) * 1000;
}

void test_bridge_day_label(void) {
    char b[32];
    int64_t now = local_noon_ms(2026, 11, 20);
    bridge_day_label(now + 3600 * 1000, now, b, sizeof b);
    CHECK_STR(b, TR(convToday));
    bridge_day_label(local_noon_ms(2026, 11, 19) - 11 * 3600 * 1000, now, b, sizeof b); /* 前一天 01:00 */
    CHECK_STR(b, TR(convYesterday));
    bridge_day_label(local_noon_ms(2026, 11, 18), now, b, sizeof b);
    CHECK_STR(b, "18/11");
    bridge_day_label(local_noon_ms(2025, 12, 31), now, b, sizeof b);
    CHECK_STR(b, "31/12/2025");
    /* 跨年：1 月 1 日看 12 月 31 日是“昨天” */
    bridge_day_label(local_noon_ms(2025, 12, 31), local_noon_ms(2026, 1, 1), b, sizeof b);
    CHECK_STR(b, TR(convYesterday));
    bridge_day_label(0, now, b, sizeof b);
    CHECK_STR(b, "");
    CHECK(bridge_same_day(now, now + 3600 * 1000));
    CHECK(!bridge_same_day(now, local_noon_ms(2026, 11, 19)));
    CHECK(!bridge_same_day(0, now) && !bridge_same_day(now, -5));
}

void test_bridge_draft_summary(void) {
    char b[16];
    bridge_draft_summary("\n  \n  hola mundo  \nsegunda", b, sizeof b);
    CHECK_STR(b, "hola mundo");
    bridge_draft_summary("   ", b, sizeof b);
    CHECK_STR(b, "");
    bridge_draft_summary(NULL, b, sizeof b);
    CHECK_STR(b, "");
    /* 截断不切在多字节字符中间：“中”占 3 字节，15 字节上限放 5 个 */
    bridge_draft_summary("\xE4\xB8\xAD\xE4\xB8\xAD\xE4\xB8\xAD\xE4\xB8\xAD\xE4\xB8\xAD\xE4\xB8\xAD", b, sizeof b);
    CHECK(strlen(b) == 15);
    bridge_draft_summary("abcdefghijklmn\xC3\xB1", b, sizeof b); /* 第 15、16 字节是 ñ：整个去掉 */
    CHECK_STR(b, "abcdefghijklmn");
}

void test_bridge_folder_match(void) {
    vm_chat priv = { .id = "p", .type = VM_ROOM_PRIVATE }, grp = { .id = "g", .type = VM_ROOM_GROUP, .unread = 2, .muted = true };
    vm_chat cust = { .id = "c", .type = VM_ROOM_PRIVATE, .customer = true, .marked_unread = true };
    vm_folder all = { .id = "f", .name = "x" };
    CHECK(bridge_folder_match(&all, &priv) && bridge_folder_match(&all, &grp));   /* 没有条件 = 全部 */
    const char *inc[] = { "p" }, *exc[] = { "g" };
    vm_folder only = { .id = "f", .name = "x", .include_ids = inc, .n_include = 1 };
    CHECK(bridge_folder_match(&only, &priv) && !bridge_folder_match(&only, &grp)); /* 只有指定会话 */
    vm_folder groups = { .id = "f", .name = "x", .include_types = VM_FT_GROUP };
    CHECK(bridge_folder_match(&groups, &grp) && !bridge_folder_match(&groups, &priv));
    vm_folder unread = { .id = "f", .name = "x", .include_types = VM_FT_UNREAD };
    CHECK(bridge_folder_match(&unread, &grp) && bridge_folder_match(&unread, &cust) && !bridge_folder_match(&unread, &priv));
    vm_folder customers = { .id = "f", .name = "x", .include_types = VM_FT_CUSTOMER | VM_FT_MUTED };
    CHECK(bridge_folder_match(&customers, &cust) && bridge_folder_match(&customers, &grp) && !bridge_folder_match(&customers, &priv));
    vm_folder privs = { .id = "f", .name = "x", .include_types = VM_FT_PRIVATE };
    CHECK(bridge_folder_match(&privs, &priv) && !bridge_folder_match(&privs, &grp));
    /* 排除先判：排除名单、已静音、已读；指定会话也挡不住排除 */
    vm_folder ex = { .id = "f", .name = "x", .include_types = VM_FT_GROUP, .exclude_ids = exc, .n_exclude = 1 };
    CHECK(!bridge_folder_match(&ex, &grp));
    vm_folder nomute = { .id = "f", .name = "x", .include_types = VM_FT_GROUP, .exclude_flags = VM_FX_MUTED };
    CHECK(!bridge_folder_match(&nomute, &grp));
    vm_folder noread = { .id = "f", .name = "x", .include_ids = inc, .n_include = 1, .exclude_flags = VM_FX_READ };
    CHECK(!bridge_folder_match(&noread, &priv));
    vm_chat arch = { .id = "a", .type = VM_ROOM_GROUP, .archived = true };
    vm_folder noarch = { .id = "f", .name = "x", .exclude_flags = VM_FX_ARCHIVED };
    CHECK(!bridge_folder_match(&noarch, &arch) && bridge_folder_match(&noarch, &grp));
    CHECK(!bridge_folder_match(NULL, &grp) && !bridge_folder_match(&all, NULL));
}

void test_bridge_unread_anchor(void) {
    vm_msg m[6] = {
        { .id = "1", .kind = VM_K_TEXT }, { .kind = VM_K_DATE, .text = "Hoy" }, { .id = "2", .kind = VM_K_TEXT, .me = true },
        { .id = "3", .kind = VM_K_TEXT }, { .id = "4", .kind = VM_K_SYSTEM }, { .id = "5", .kind = VM_K_TEXT },
    };
    vm_timeline tl = { .msgs = m, .count = 6 };
    bool partial = true;
    CHECK(bridge_unread_anchor(&tl, 0, &partial) == NULL && !partial);
    CHECK_STR(bridge_unread_anchor(&tl, 1, &partial), "5");
    CHECK(!partial);
    /* 口径同服务端 unread_count：系统消息 4 不算、自己的 2 不算（复核 L8） */
    CHECK_STR(bridge_unread_anchor(&tl, 2, &partial), "3");
    CHECK_STR(bridge_unread_anchor(&tl, 3, &partial), "1");
    CHECK(!partial);
    CHECK_STR(bridge_unread_anchor(&tl, 4, &partial), "1"); /* 窗口里不够：最早一条，标 partial */
    CHECK(partial);
    /* 已撤回、已删除的也不算 */
    m[3].kind = VM_K_RECALLED;
    CHECK_STR(bridge_unread_anchor(&tl, 2, &partial), "1");
    m[3].kind = VM_K_TEXT;
    m[3].deleted = true;
    CHECK_STR(bridge_unread_anchor(&tl, 2, &partial), "1");
    CHECK(bridge_unread_anchor(NULL, 3, NULL) == NULL);
}

static const vm_chat *chat_of(bridge *b, const char *id) { return bridge_find_chat(b, id); }

/* 自定义分组管理：新建 / 改名与会话 / 排序 / 删除 / 失败 / 校验（合同同服务端 /chat-folders） */
void test_bridge_folders(void) {
    fake_core *fk = load_t022();
    if (!fk) { CHECK(fk != NULL); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    CHECK(bridge_folders_supported(b) && bridge_folders_max(b) == 10 && bridge_chat_list(b)->nfolders == 2);

    /* 新建：不乐观更新，结果到了才出现；同时只处理一个命令 */
    const char *inc[] = { "u-lucia", "g-ventas" };
    bridge_folder_draft d = { .name = "Familia \"x\"", .emoji = "\xF0\x9F\x8F\xA0", .include_types = VM_FT_PRIVATE, .exclude_flags = VM_FX_MUTED,
                              .include_ids = inc, .n_include = 2 };
    CHECK(bridge_folder_create(b, &d) && bridge_folder_busy(b) && !bridge_folder_create(b, &d));
    CHECK(bridge_chat_list(b)->nfolders == 2);
    bridge_sync(b, 0.1);
    bridge_sync(b, 0.2);
    CHECK(!bridge_folder_busy(b) && bridge_folder_take_result(b) == 1 && bridge_folder_take_result(b) == 0);
    const vm_chat_list *l = bridge_chat_list(b);
    CHECK(l->nfolders == 3);
    if (l->nfolders == 3) {
        CHECK_STR(l->folders[2].name, "Familia \"x\"");
        CHECK_STR(l->folders[2].emoji, "\xF0\x9F\x8F\xA0");
        CHECK(l->folders[2].include_types == VM_FT_PRIVATE && l->folders[2].exclude_flags == VM_FX_MUTED && l->folders[2].n_include == 2);
        CHECK_STR(l->folders[2].include_ids[1], "g-ventas");
    }
    char fid[64] = "";
    if (l->nfolders == 3) snprintf(fid, sizeof fid, "%s", l->folders[2].id);

    /* 改名、清空图标、换指定会话 */
    const char *inc2[] = { "u-marta" };
    bridge_folder_draft e = { .name = "Casa", .emoji = "", .include_types = 0, .exclude_flags = 0, .include_ids = inc2, .n_include = 1 };
    CHECK(bridge_folder_update(b, fid, &e));
    bridge_sync(b, 0.3);
    bridge_sync(b, 0.4);
    CHECK(bridge_folder_take_result(b) == 1);
    l = bridge_chat_list(b);
    CHECK(l->nfolders == 3 && !strcmp(l->folders[2].name, "Casa") && !l->folders[2].emoji && l->folders[2].n_include == 1 &&
          !strcmp(l->folders[2].include_ids[0], "u-marta"));

    /* 排序：整体新顺序走单独的 reorder 命令 */
    const char *order[] = { fid, "f-trabajo", "f-vip" };
    CHECK(bridge_folders_reorder(b, order, 3));
    bridge_sync(b, 0.5);
    bridge_sync(b, 0.6);
    CHECK(bridge_folder_take_result(b) == 1);
    l = bridge_chat_list(b);
    CHECK(l->nfolders == 3 && !strcmp(l->folders[0].id, fid) && !strcmp(l->folders[1].id, "f-trabajo") && !strcmp(l->folders[2].id, "f-vip"));
    const char *bad[] = { fid, "f-trabajo", "nope" };
    CHECK(bridge_folders_reorder(b, bad, 3));
    bridge_sync(b, 0.7);
    bridge_sync(b, 0.8);
    CHECK(bridge_folder_take_result(b) == -1 && bridge_chat_list(b)->nfolders == 3);   /* 服务端拒绝：顺序不变 */
    CHECK(!bridge_folders_reorder(b, order, 1));

    /* 校验：名称空 / 超 24 字符 / 图标超 16 字符不提交 */
    bridge_folder_draft v = { .name = "   " };
    CHECK(!bridge_folder_create(b, &v));
    v.name = "123456789012345678901234x";
    CHECK(!bridge_folder_create(b, &v));
    v.name = "123456789012345678901234";
    CHECK(bridge_folder_create(b, &v));   /* 恰好 24 个字符 */
    bridge_sync(b, 0.9);
    bridge_sync(b, 1.0);
    CHECK(bridge_folder_take_result(b) == 1 && bridge_chat_list(b)->nfolders == 4);
    v.name = "ok";
    v.emoji = "12345678901234567";
    CHECK(!bridge_folder_create(b, &v));

    /* 失败：提示失败，列表不变；删除 */
    fake_core_fail_folder(fk, 1);
    CHECK(bridge_folder_delete(b, fid));
    bridge_sync(b, 1.1);
    bridge_sync(b, 1.2);
    CHECK(bridge_folder_take_result(b) == -1 && bridge_chat_list(b)->nfolders == 4);
    CHECK(bridge_folder_delete(b, fid));
    bridge_sync(b, 1.3);
    bridge_sync(b, 1.4);
    CHECK(bridge_folder_take_result(b) == 1 && bridge_chat_list(b)->nfolders == 3 && fake_core_folder_calls(fk) == 7);
    CHECK(!bridge_folder_delete(b, ""));

    bridge_destroy(b);
    fake_core_destroy(fk);
}

void test_bridge_t022_list(void) {
    fake_core *fk = load_t022();
    if (!fk) { CHECK(fk != NULL); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    const vm_chat_list *l = bridge_chat_list(b);
    CHECK(l->count == 10 && l->archived == 1);
    /* 置顶在前、已归档在最后（假核心同核心的排序） */
    CHECK_STR(l->rows[0].id, "g-ventas");
    CHECK_STR(l->rows[l->count - 1].id, "g-archivo");
    CHECK(l->rows[0].pinned && l->rows[0].muted && l->rows[0].unread == 12);
    CHECK(l->rows[l->count - 1].archived);
    const vm_chat *marta = chat_of(b, "u-marta");
    CHECK(marta && marta->marked_unread && marta->customer && marta->unread == 0); /* 有备注的私聊 = 客户 */
    CHECK(!chat_of(b, "u-lucia")->customer);
    /* 自定义分组：已删除的跳过，顺序按 position */
    CHECK(l->nfolders == 2);
    if (l->nfolders == 2) {
        CHECK_STR(l->folders[0].name, "Trabajo");
        CHECK(l->folders[0].include_types == VM_FT_GROUP);
        CHECK_STR(l->folders[1].id, "f-vip");
        CHECK(l->folders[1].n_include == 2 && l->folders[1].exclude_flags == VM_FX_READ);
        CHECK(bridge_folder_match(&l->folders[1], marta));                        /* 标为未读不算已读 */
        CHECK(bridge_folder_match(&l->folders[0], chat_of(b, "g-ventas")));
        CHECK(!bridge_folder_match(&l->folders[0], chat_of(b, "u-lucia")));
    }
    CHECK(!l->loading && !l->stale && l->error == 0);

    /* 同步状态：失败码与同步中照实转出；重新同步清掉 */
    fake_core_set_list_state(fk, CC_VIEW_STALE, CC_ERR_NETWORK);
    CHECK(bridge_sync(b, 0.1));
    l = bridge_chat_list(b);
    CHECK(l->stale && l->error == CC_ERR_NETWORK && !l->loading);
    bridge_list_sync(b);
    bridge_sync(b, 0.2);
    l = bridge_chat_list(b);
    CHECK(!l->stale && l->error == 0);
    CHECK(bridge_take_notice(b) == BRIDGE_NOTICE_NONE); /* 重新同步成功不提示 */

    /* 置顶：乐观生效、列表重排 */
    bridge_set_pinned(b, "u-marta", true);
    bridge_sync(b, 0.3);
    l = bridge_chat_list(b);
    CHECK(chat_of(b, "u-marta")->pinned);
    CHECK_STR(l->rows[1].id, "u-marta");
    CHECK(bridge_take_notice(b) == BRIDGE_NOTICE_NONE);
    /* 失败：先乐观生效，0.2 秒后核心回滚，并提示一次 */
    fake_core_fail_ops(fk, 1);
    bridge_set_pinned(b, "u-lucia", true);
    bridge_sync(b, 0.31);
    CHECK(chat_of(b, "u-lucia")->pinned);
    CHECK(bridge_take_notice(b) == BRIDGE_NOTICE_NONE);
    bridge_sync(b, 0.6);
    CHECK(!chat_of(b, "u-lucia")->pinned);
    CHECK(bridge_take_notice(b) == BRIDGE_NOTICE_OP_FAILED);
    CHECK(bridge_take_notice(b) == BRIDGE_NOTICE_NONE);
    /* 归档、标为未读、静音 */
    bridge_set_archived(b, "u-sofia", true);
    bridge_mark_unread(b, "u-lucia");
    bridge_set_muted(b, "u-pablo", true);
    bridge_sync(b, 0.7);
    CHECK(chat_of(b, "u-sofia")->archived && chat_of(b, "u-lucia")->marked_unread && chat_of(b, "u-pablo")->muted);
    l = bridge_chat_list(b);
    CHECK(l->archived == 2);
    CHECK_STR(l->rows[l->count - 2].id, "u-sofia"); /* 归档区内同样按时间：u-sofia 比 g-archivo 新 */
    CHECK(l->rows[l->count - 2].archived && l->rows[l->count - 1].archived && !l->rows[l->count - 3].archived);
    bridge_mark_read(b, "g-ventas");
    bridge_mark_read(b, "u-lucia");
    bridge_set_archived(b, "u-sofia", false);
    bridge_sync(b, 0.8);
    CHECK(chat_of(b, "g-ventas")->unread == 0 && !chat_of(b, "u-lucia")->marked_unread && !chat_of(b, "u-sofia")->archived);
    /* 失败回滚“标为已读”：未读数回来 */
    fake_core_fail_ops(fk, 1);
    bridge_mark_read(b, "g-archivo");
    bridge_sync(b, 0.81);
    CHECK(chat_of(b, "g-archivo")->unread == 0);
    bridge_sync(b, 1.2);
    CHECK(chat_of(b, "g-archivo")->unread == 2);
    CHECK(bridge_take_notice(b) == BRIDGE_NOTICE_OP_FAILED);

    /* 正在退出：一律不转发 */
    bridge_set_blocked(b, true);
    bridge_set_pinned(b, "u-pablo", true);
    bridge_set_archived(b, "u-pablo", true);
    bridge_mark_unread(b, "u-pablo");
    bridge_sync(b, 1.3);
    CHECK(!chat_of(b, "u-pablo")->pinned && !chat_of(b, "u-pablo")->archived && !chat_of(b, "u-pablo")->marked_unread);
    bridge_set_blocked(b, false);
    bridge_destroy(b);
    fake_core_destroy(fk);
}

void test_bridge_events(void) {
    /* 只认 bridge 自己提交的命令；取消不提示；未知请求号、别的事件种类都忽略 */
    fake_core *fk = load_t022();
    if (!fk) { CHECK(fk != NULL); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    src.poll_events = NULL;   /* 手动喂事件 */
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    const char *fail = "{\"fail\":1,\"kind\":\"offline\"}", *cancel = "{\"fail\":3,\"kind\":\"cancelled\"}";
    cc_event ev = { CC_EV_FAILED, 12345, CC_ERR_NETWORK, "", fail };
    bridge_on_event(b, &ev);
    CHECK(bridge_take_notice(b) == BRIDGE_NOTICE_NONE);
    bridge_set_pinned(b, "u-marta", true);   /* 假核心的请求号从 1<<40 起 */
    cc_req r1 = ((cc_req)1 << 40) + 1;
    ev.req = r1;
    ev.payload_json = cancel;
    bridge_on_event(b, &ev);
    CHECK(bridge_take_notice(b) == BRIDGE_NOTICE_NONE);
    ev.payload_json = fail;
    bridge_on_event(b, &ev);   /* 已经结过：不再算 */
    CHECK(bridge_take_notice(b) == BRIDGE_NOTICE_NONE);
    bridge_set_archived(b, "u-marta", true);
    ev.req = r1 + 1;
    ev.kind = CC_EV_DONE;
    bridge_on_event(b, &ev);
    CHECK(bridge_take_notice(b) == BRIDGE_NOTICE_NONE);
    bridge_mark_unread(b, "u-lucia");
    ev.req = r1 + 2;
    ev.kind = CC_EV_PREFS_CHANGED;
    bridge_on_event(b, &ev);
    ev.kind = CC_EV_FAILED;
    ev.payload_json = "";   /* 没有 payload：按未知失败提示 */
    bridge_on_event(b, &ev);
    CHECK(bridge_take_notice(b) == BRIDGE_NOTICE_OP_FAILED);
    bridge_on_event(b, NULL);
    bridge_on_event(NULL, &ev);
    /* 在途记录满了丢最旧的：33 个提交后，第 1 个的失败不再提示，最后一个照常 */
    cc_req first = r1 + 3;
    for (int i = 0; i < 33; i++) bridge_set_muted(b, "u-pablo", i % 2 == 0);
    ev.req = first;
    ev.payload_json = fail;
    bridge_on_event(b, &ev);
    CHECK(bridge_take_notice(b) == BRIDGE_NOTICE_NONE);
    ev.req = first + 32;
    bridge_on_event(b, &ev);
    CHECK(bridge_take_notice(b) == BRIDGE_NOTICE_OP_FAILED);
    bridge_destroy(b);
    fake_core_destroy(fk);
}

static bool has_date(const vm_timeline *tl, const char *label) {
    for (int i = 0; i < tl->count; i++)
        if (tl->msgs[i].kind == VM_K_DATE && tl->msgs[i].text && strcmp(tl->msgs[i].text, label) == 0) return true;
    return false;
}

void test_bridge_t023_timeline(void) {
    fake_core *fk = load_t022();
    if (!fk) { CHECK(fk != NULL); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    CHECK(bridge_open_room(b, "u-lucia"));
    const vm_timeline *tl = bridge_timeline(b);
    /* 窗口只露最近 30 条（共 62），更早还有 */
    CHECK(tl->has_more_before && !tl->has_more_after && !tl->loading_older);
    CHECK(fake_core_window_start(fk, "u-lucia") == 32);
    /* 日期分隔按本地日期自动插入（假核心的“今天”= 夹具 today）；每天第一条前一个，不连续 */
    char today[32], yday[32];
    int64_t now = src.now_ms(fk);
    bridge_day_label(now, now, today, sizeof today);
    CHECK_STR(today, TR(convToday));
    bridge_day_label(now - 86400000, now, yday, sizeof yday);
    CHECK(has_date(tl, today) && has_date(tl, yday));
    int dates = 0;
    for (int i = 0; i < tl->count; i++) {
        if (tl->msgs[i].kind != VM_K_DATE) continue;
        dates++;
        CHECK(i + 1 < tl->count && tl->msgs[i + 1].kind != VM_K_DATE);
    }
    CHECK(dates >= 2 && tl->count == 30 + dates);
    CHECK(tl->msgs[0].kind == VM_K_DATE);   /* 窗口第一条前总有日期 */

    /* 向前翻页：同一时刻只有一个；完成后窗口往前扩一页 */
    CHECK(bridge_load_older(b));
    CHECK(!bridge_load_older(b));
    bridge_sync(b, 0.1);
    CHECK(bridge_timeline(b)->loading_older);
    CHECK(!bridge_load_older(b));
    bridge_sync(b, 0.5);
    tl = bridge_timeline(b);
    CHECK(!tl->loading_older && tl->has_more_before && !bridge_older_failed(b));
    CHECK(fake_core_window_start(fk, "u-lucia") == 12);
    CHECK(!bridge_timeline_tail_changed(b));   /* 往前插入不算来了新消息 */
    /* 失败：窗口不变，bridge 记下失败（页面停止自动翻页、显示点击重试）；重试成功后清掉 */
    fake_core_fail_older(fk, 1);
    CHECK(bridge_load_older(b));
    bridge_sync(b, 0.55);
    bridge_sync(b, 1.0);
    tl = bridge_timeline(b);
    CHECK(bridge_older_failed(b) && tl->error == CC_ERR_NETWORK && fake_core_window_start(fk, "u-lucia") == 12);
    CHECK(bridge_load_older(b));   /* 点击重试 */
    CHECK(!bridge_older_failed(b));
    bridge_sync(b, 1.05);
    bridge_sync(b, 1.5);
    tl = bridge_timeline(b);
    CHECK(!bridge_older_failed(b) && tl->error == 0 && !tl->has_more_before && fake_core_window_start(fk, "u-lucia") == 0);
    CHECK(!bridge_load_older(b));   /* 到头了 */

    /* 新消息：别人发的计数，自己发的标 tail_mine */
    CHECK(fake_core_incoming(fk, "u-lucia", "Una más"));
    bridge_sync(b, 1.6);
    CHECK(bridge_timeline_tail_changed(b) && bridge_timeline_appended(b) == 1 && !bridge_timeline_tail_mine(b));
    CHECK(fake_core_incoming(fk, "u-lucia", "Y otra") && fake_core_incoming(fk, "u-lucia", "Y otra más"));
    bridge_sync(b, 1.7);
    CHECK(bridge_timeline_appended(b) == 2);
    CHECK(bridge_send_text(b, "Recibido"));
    bridge_sync(b, 1.8);
    CHECK(bridge_timeline_tail_changed(b) && bridge_timeline_appended(b) == 0 && bridge_timeline_tail_mine(b));
    const vm_msg *last = &bridge_timeline(b)->msgs[bridge_timeline(b)->count - 1];
    CHECK(last->me && last->local && last->status == VM_ST_PENDING);
    bridge_sync(b, 1.9);
    CHECK(bridge_timeline_appended(b) == 0 && !bridge_timeline_tail_changed(b));

    /* 翻页失败后换会话：失败标记不带到别的会话 */
    CHECK(bridge_open_room(b, "g-ventas"));
    CHECK(!bridge_older_failed(b));

    /* 发送三态：不确定与失败分开；丢弃只删待发行；重发把不确定的也发出 */
    CHECK(bridge_open_room(b, "u-pablo"));
    tl = bridge_timeline(b);
    const vm_msg *p2 = find_vm_msg(tl, "local-p2"), *p3 = find_vm_msg(tl, "local-p3");
    CHECK(p2 && p2->status == VM_ST_UNCERTAIN && p2->local);
    CHECK(p3 && p3->status == VM_ST_FAILED);
    CHECK(find_vm_msg(tl, "p1") && !find_vm_msg(tl, "p1")->local);
    bridge_discard(b, "local-p2");
    bridge_discard(b, "p1");   /* 服务端消息：不受影响 */
    bridge_retry(b, "local-p3");
    bridge_sync(b, 2.0);
    tl = bridge_timeline(b);
    CHECK(find_vm_msg(tl, "local-p2") == NULL && find_vm_msg(tl, "p1") != NULL);
    CHECK(find_vm_msg(tl, "local-p3") && find_vm_msg(tl, "local-p3")->status == VM_ST_PENDING);

    /* 定位窗口：has_more_after，已读条件带 viewing_context；回到最新后清掉 */
    CHECK(bridge_open_room(b, "u-sofia"));
    CHECK(bridge_timeline(b)->has_more_after);
    bridge_read_update(b, true, true, false, "s3");
    fake_read_state rs;
    fake_core_read_state(fk, &rs);
    CHECK(rs.context && !rs.at_latest);
    CHECK_STR(rs.visible_id, "s3");
    int calls0 = rs.calls;
    bridge_open_latest(b);
    bridge_sync(b, 2.1);
    CHECK(bridge_timeline(b)->has_more_after);   /* 回到最新是异步的（同核心） */
    bridge_sync(b, 2.5);
    CHECK(!bridge_timeline(b)->has_more_after);
    /* 参数完全相同、只有定位窗口变了：仍要重报（去重带上 viewing_context） */
    bridge_read_update(b, true, true, false, "s3");
    fake_core_read_state(fk, &rs);
    CHECK(rs.calls == calls0 + 1 && !rs.context);
    bridge_read_update(b, true, true, true, "s3");
    fake_core_read_state(fk, &rs);
    CHECK(!rs.context && rs.at_latest);
    bridge_destroy(b);
    fake_core_destroy(fk);
}

/* 草稿（022 T030）：以核心为准；bridge 只缓存一条防抖中的待写入 */
void test_bridge_drafts(void) {
    fake_core *fk = load_t022();
    if (!fk) { CHECK(fk != NULL); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    CHECK(!bridge_sync(b, 0.01));
    CHECK(chat_of(b, "u-marta")->draft == NULL);
    uint64_t ep = 99;
    CHECK(bridge_draft_load(b, "u-marta", &ep) == NULL && ep == fake_core_draft_epoch(fk) && ep != 0);
    /* 立即写：核心保存全文，列表取快照摘要（首个非空行） */
    CHECK(bridge_draft_put(b, ep, "u-marta", "  \nNos vemos mañana\nsegunda línea", 0) == 0);
    CHECK_STR(fake_core_draft(fk, "u-marta"), "  \nNos vemos mañana\nsegunda línea");
    CHECK(bridge_sync(b, 0.02));
    CHECK_STR(chat_of(b, "u-marta")->draft, "Nos vemos mañana");
    char *t = bridge_draft_load(b, "u-marta", &ep);
    CHECK_STR(t, "  \nNos vemos mañana\nsegunda línea");
    free(t);
    CHECK(bridge_draft_put(b, ep, "u-marta", "  \nNos vemos mañana\notra cosa", 0) == 0); /* 摘要没变：核心不重新发布 */
    CHECK(!bridge_sync(b, 0.03));
    CHECK_STR(fake_core_draft(fk, "u-marta"), "  \nNos vemos mañana\notra cosa");
    /* 防抖：停顿 0.3 秒才写，期间多次只写最后一次 */
    int w0 = fake_core_draft_calls(fk);
    bridge_sync(b, 0.1);
    CHECK(bridge_draft_put(b, ep, "u-lucia", "H", 0.3) == 0);
    bridge_sync(b, 0.2);
    bridge_draft_put(b, ep, "u-lucia", "Ho", 0.3);
    bridge_draft_put(b, ep, "u-lucia", "Hola", 0.3);
    double due = 0;
    CHECK(bridge_draft_pending(b, &due) && due > 0.49 && due < 0.51);
    bridge_sync(b, 0.3);
    CHECK(fake_core_draft_calls(fk) == w0 && fake_core_draft(fk, "u-lucia") == NULL);
    CHECK(bridge_next_deadline(b) >= 0 && bridge_next_deadline(b) < 0.21);   /* 到点唤醒 */
    t = bridge_draft_load(b, "u-lucia", NULL);   /* 同会话还没写：以待写入为准 */
    CHECK_STR(t, "Hola");
    free(t);
    bridge_sync(b, 0.5);
    CHECK(fake_core_draft_calls(fk) == w0 + 1 && !bridge_draft_pending(b, NULL));
    CHECK_STR(fake_core_draft(fk, "u-lucia"), "Hola");
    bridge_sync(b, 0.55);
    CHECK_STR(chat_of(b, "u-lucia")->draft, "Hola");
    /* 写别的会话：先落下待写入的；flush 立即写 */
    bridge_draft_put(b, ep, "u-lucia", "Hola!", 0.3);
    bridge_draft_put(b, ep, "u-marta", "x", 0.3);
    CHECK_STR(fake_core_draft(fk, "u-lucia"), "Hola!");
    CHECK(bridge_draft_flush(b) == 0 && !bridge_draft_pending(b, NULL));
    CHECK_STR(fake_core_draft(fk, "u-marta"), "x");
    CHECK(bridge_draft_flush(b) == 0);   /* 没有待写入：什么都不做 */
    /* 空白 = 删除；NULL = 删除 */
    CHECK(bridge_draft_put(b, ep, "u-lucia", "  \n ", 0) == 0 && fake_core_draft(fk, "u-lucia") == NULL);
    bridge_sync(b, 0.6);
    CHECK(chat_of(b, "u-lucia")->draft == NULL);
    bridge_draft_put(b, ep, "u-lucia", "a", 0);
    CHECK(bridge_draft_put(b, ep, "u-lucia", NULL, 0) == 0 && fake_core_draft(fk, "u-lucia") == NULL);
    CHECK(bridge_draft_put(b, ep, "", "x", 0) == CC_ERR_INVALID && bridge_draft_put(b, ep, NULL, "x", 0) == CC_ERR_INVALID);
    CHECK(bridge_draft_load(b, "", NULL) == NULL && bridge_draft_load(b, NULL, NULL) == NULL);
    /* 长草稿：首次 4 KB 缓冲放不下（TOO_BIG）时按上限重取 */
    char *big = malloc(9001);
    if (big) {
        memset(big, 'a', 9000);
        big[9000] = 0;
        CHECK(bridge_draft_put(b, ep, "u-marta", big, 0) == 0);
        t = bridge_draft_load(b, "u-marta", NULL);
        CHECK(t && strlen(t) == 9000);
        free(t);
        free(big);
    }
    bridge_draft_put(b, ep, "u-marta", "x", 0);
    /* 代次不符（期间换过账号）：核心拒绝，丢弃不重试 */
    fake_core_bump_draft_epoch(fk);
    int w1 = fake_core_draft_calls(fk);
    CHECK(bridge_draft_put(b, ep, "u-marta", "viejo", 0) == CC_ERR_ABORTED);
    CHECK_STR(fake_core_draft(fk, "u-marta"), "x");
    bridge_draft_put(b, ep, "u-marta", "viejo2", 0.3);   /* 防抖中的同样 */
    bridge_sync(b, 1.0);
    bridge_sync(b, 1.4);
    CHECK(!bridge_draft_pending(b, NULL) && fake_core_draft_calls(fk) == w1 + 2);
    bridge_sync(b, 2.0);
    CHECK(fake_core_draft_calls(fk) == w1 + 2);   /* 不重试 */
    CHECK_STR(fake_core_draft(fk, "u-marta"), "x");
    uint64_t ep2 = 0;
    free(bridge_draft_load(b, "u-marta", &ep2));
    CHECK(ep2 == ep + 1);
    /* drop：不写（退出登录） */
    bridge_draft_put(b, ep2, "u-marta", "nuevo", 0.3);
    bridge_draft_drop(b);
    bridge_sync(b, 3.0);
    CHECK_STR(fake_core_draft(fk, "u-marta"), "x");
    /* 销毁时落下防抖中的（退出程序） */
    bridge_draft_put(b, ep2, "u-marta", "al salir", 0.3);
    bridge_destroy(b);
    CHECK_STR(fake_core_draft(fk, "u-marta"), "al salir");
    fake_core_destroy(fk);
}

/* ================================================================ T022/T023 独立复核 */

void test_bridge_review_fixes(void) {
    fake_core *fk = load_t022();
    if (!fk) { CHECK(fk != NULL); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    CHECK(bridge_chat_list(b)->count == 10);

    /* H1：先给缓存（没有离线期间的 4 条）——不可定落点；服务端页到了才可定，且只报一次 */
    CHECK(bridge_open_room(b, "u-lucia"));
    CHECK(bridge_timeline_ready(b) && !bridge_timeline_became_ready(b));   /* 来源直接给服务端页：打开时就可定 */
    CHECK(bridge_open_room(b, "u-diego"));
    const vm_timeline *tl = bridge_timeline(b);
    CHECK(!bridge_timeline_ready(b) && tl->source == CC_VIEW_SRC_CACHE && tl->stale);
    CHECK(find_vm_msg(tl, "d1") == NULL);
    const char *wrong = bridge_unread_anchor(tl, 20, NULL);   /* 按缓存定会落在已读的旧消息上 */
    CHECK(wrong && strcmp(wrong, "d1") != 0);
    bridge_sync(b, 0.2);
    CHECK(!bridge_timeline_ready(b) && !bridge_timeline_became_ready(b));
    bridge_sync(b, 0.35);
    tl = bridge_timeline(b);
    CHECK(bridge_timeline_ready(b) && bridge_timeline_became_ready(b) && tl->source == CC_VIEW_SRC_SERVER && !tl->stale);
    CHECK_STR(bridge_unread_anchor(tl, 20, NULL), "d1");
    bridge_sync(b, 0.4);
    CHECK(bridge_timeline_ready(b) && !bridge_timeline_became_ready(b));
    /* 关闭会话：不再可定落点 */
    bridge_close_room(b);
    CHECK(!bridge_timeline_ready(b));
    bridge_sync(b, 0.45);

    /* M2：拿到的行在下一次 bridge_sync 前不受草稿改动影响（摘要拷在行里） */
    uint64_t ep = fake_core_draft_epoch(fk);
    bridge_draft_put(b, ep, "u-marta", "Nos vemos mañana", 0);
    bridge_sync(b, 0.5);
    const vm_chat *marta = chat_of(b, "u-marta");
    CHECK(marta && marta->draft && marta->draft == marta->draft_buf);
    bridge_draft_put(b, ep, "u-marta", NULL, 0);
    CHECK_STR(marta->draft, "Nos vemos mañana");   /* sync 之前读：仍是这一帧的值（ASan 下也不越界） */
    bridge_sync(b, 0.55);
    CHECK(chat_of(b, "u-marta")->draft == NULL);

    /* L1：末条是自己的但不是本端刚发的（别的设备发的）不算“自己刚发”；本端发的才算 */
    CHECK(bridge_open_room(b, "u-pablo"));
    bridge_sync(b, 0.6);
    CHECK(fake_core_own_from_other_device(fk, "u-pablo", "Desde el móvil"));
    bridge_sync(b, 0.65);
    CHECK(bridge_timeline_tail_changed(b) && !bridge_timeline_tail_mine(b) && bridge_timeline_appended(b) == 0);
    CHECK(bridge_send_text(b, "Desde aquí"));
    bridge_sync(b, 0.7);
    CHECK(bridge_timeline_tail_changed(b) && bridge_timeline_tail_mine(b));
    /* L4：核心不受理（返回 0）→ bridge_send_text 返回 false，界面保留正文 */
    fake_core_fail_send(fk, 1);
    CHECK(!bridge_send_text(b, "No se envía"));
    bridge_sync(b, 0.75);
    CHECK(!bridge_timeline_tail_changed(b));
    /* 没有受理的那次不留下“刚发”标记：之后别的设备发的仍不算 */
    CHECK(fake_core_own_from_other_device(fk, "u-pablo", "Otra vez desde el móvil"));
    bridge_sync(b, 0.8);
    CHECK(bridge_timeline_tail_changed(b) && !bridge_timeline_tail_mine(b));

    /* L3：“仅提及”静音后取消静音回到“仅提及”；本来“全部”的回到“全部” */
    CHECK(chat_of(b, "u-tomas")->notify_mode == CC_NOTIFY_MENTIONS && !chat_of(b, "u-tomas")->muted);
    bridge_set_muted(b, "u-tomas", true);
    bridge_sync(b, 0.85);
    CHECK(fake_core_notify_mode(fk, "u-tomas") == CC_NOTIFY_MUTED && chat_of(b, "u-tomas")->muted);
    bridge_set_muted(b, "u-tomas", false);
    bridge_sync(b, 0.9);
    CHECK(fake_core_notify_mode(fk, "u-tomas") == CC_NOTIFY_MENTIONS && !chat_of(b, "u-tomas")->muted);
    bridge_set_muted(b, "u-marta", true);
    bridge_sync(b, 0.95);
    bridge_set_muted(b, "u-marta", false);
    bridge_sync(b, 1.0);
    CHECK(fake_core_notify_mode(fk, "u-marta") == CC_NOTIFY_ALL);
    /* 定时静音：到期时间 = 现在 + 时长；取消静音清掉；永久静音（0 秒）没有到期时间 */
    bridge_set_muted_for(b, "u-marta", 8 * 3600);
    bridge_sync(b, 0.96);
    CHECK(chat_of(b, "u-marta")->muted && fake_core_muted_until(fk, "u-marta") > 0);
    CHECK(chat_of(b, "u-marta")->muted_until_ms == fake_core_muted_until(fk, "u-marta"));
    CHECK(chat_of(b, "u-marta")->muted_until_ms > 8 * 3600 * 1000 && chat_of(b, "u-marta")->muted_until_ms % 1000 == 0);
    bridge_set_muted_for(b, "u-marta", 0);
    bridge_sync(b, 0.97);
    CHECK(chat_of(b, "u-marta")->muted && chat_of(b, "u-marta")->muted_until_ms == 0);
    bridge_set_muted(b, "u-marta", false);
    bridge_sync(b, 0.98);
    CHECK(!chat_of(b, "u-marta")->muted && fake_core_notify_mode(fk, "u-marta") == CC_NOTIFY_ALL);
    /* 已静音（不知道原档位）的取消静音：全部 */
    bridge_set_muted(b, "g-ventas", false);
    bridge_sync(b, 1.05);
    CHECK(fake_core_notify_mode(fk, "g-ventas") == CC_NOTIFY_ALL);
    /* 仅 @我 档位：从全部切到仅提及，再切回全部；静音中直接选仅提及不再记住静音前档位 */
    bridge_set_notify_mode(b, "g-ventas", CC_NOTIFY_MENTIONS);
    bridge_sync(b, 1.06);
    CHECK(fake_core_notify_mode(fk, "g-ventas") == CC_NOTIFY_MENTIONS && chat_of(b, "g-ventas")->notify_mode == CC_NOTIFY_MENTIONS);
    bridge_set_muted(b, "g-ventas", true);
    bridge_sync(b, 1.07);
    bridge_set_notify_mode(b, "g-ventas", CC_NOTIFY_ALL);
    bridge_sync(b, 1.08);
    CHECK(fake_core_notify_mode(fk, "g-ventas") == CC_NOTIFY_ALL && !chat_of(b, "g-ventas")->muted);
    /* 全部已读：所有会话未读清零并走一次 read_all */
    bridge_mark_all_read(b);
    bridge_sync(b, 1.09);
    {
        const vm_chat_list *rl = bridge_chat_list(b);
        int unread = 0;
        for (int i = 0; i < rl->count; i++) unread += rl->rows[i].unread + (rl->rows[i].marked_unread ? 1 : 0);
        CHECK(fake_core_read_all_calls(fk) == 1 && unread == 0);
    }

    /* L7：对方水位 10:05 → t1、t2 双勾，t3 单勾；水位前进（READ_PEER）后快照不变也重算 */
    CHECK(bridge_open_room(b, "u-tomas"));
    bridge_sync(b, 1.1);
    tl = bridge_timeline(b);
    CHECK(find_vm_msg(tl, "t1")->status == VM_ST_READ && find_vm_msg(tl, "t2")->status == VM_ST_READ);
    CHECK(find_vm_msg(tl, "t3")->status == VM_ST_SENT);
    CHECK(fake_core_peer_read(fk, "u-tomas", "2026-11-12T10:10:00Z"));
    bridge_sync(b, 1.15);
    CHECK(find_vm_msg(bridge_timeline(b), "t3")->status == VM_ST_READ);
    /* 别的会话的水位事件不触发重建 */
    CHECK(fake_core_peer_read(fk, "u-pablo", "2026-11-20T13:10:00Z"));
    bridge_sync(b, 1.2);
    CHECK(find_vm_msg(bridge_timeline(b), "t3")->status == VM_ST_READ);

    /* M4：定位窗口外的新消息计数；向后翻页去重、失败停止、重试成功后回到贴着最新 */
    CHECK(bridge_open_room(b, "u-sofia"));
    bridge_sync(b, 1.25);
    CHECK(bridge_timeline(b)->has_more_after && find_vm_msg(bridge_timeline(b), "s3") == NULL);
    CHECK(fake_core_incoming(fk, "u-sofia", "¿Hola?"));
    bridge_sync(b, 1.3);
    CHECK(bridge_take_incoming(b) == 1 && bridge_take_incoming(b) == 0);
    CHECK(!bridge_timeline_tail_changed(b));   /* 窗口末条没变 */
    fake_core_fail_older(fk, 1);
    CHECK(bridge_load_newer(b));
    CHECK(!bridge_load_newer(b));   /* 在途：不重复 */
    bridge_sync(b, 1.35);
    bridge_sync(b, 1.7);
    CHECK(bridge_newer_failed(b) && bridge_timeline(b)->has_more_after);
    CHECK(bridge_load_newer(b) && !bridge_newer_failed(b));
    bridge_sync(b, 1.75);
    bridge_sync(b, 2.1);
    tl = bridge_timeline(b);
    CHECK(!bridge_newer_failed(b) && !tl->has_more_after && find_vm_msg(tl, "s3") != NULL);
    CHECK(!bridge_load_newer(b));   /* 贴着最新：没有更新的 */
    CHECK(fake_core_incoming(fk, "u-sofia", "¿Sigues?"));
    bridge_sync(b, 2.15);
    CHECK(bridge_take_incoming(b) == 0 && bridge_timeline_appended(b) == 1);   /* 贴着最新时由末条变化计数 */

    bridge_destroy(b);
    fake_core_destroy(fk);
}

/* ---------------------------------------------------------------- 022 T025 / T030 */

static fake_core *load_t025(void) {
    char path[2048], err[256];
    chatly_fixture_path("t025.json", path, sizeof path);
    fake_core *fk = fake_core_load(path, err, sizeof err);
    if (!fk) fprintf(stderr, "  夹具加载失败：%s\n", err);
    return fk;
}

/* 记下最近一次撤回 / 删除 / 删除聊天的请求号（手动喂事件用） */
static bridge_source g_t030_inner;
static cc_req g_last_mop;
static int g_hide_n, g_recall_n;
static cc_req w_recall(void *core, const char *room, const char *const *ids, size_t n) {
    g_recall_n = (int)n;
    return g_last_mop = g_t030_inner.msg_recall(core, room, ids, n);
}
static cc_req w_hide(void *core, const char *room, const char *const *ids, size_t n) {
    g_hide_n = (int)n;
    return g_last_mop = g_t030_inner.msg_hide(core, room, ids, n);
}
static cc_req w_chat_delete(void *core, const char *room, bool both, bool leave) {
    return g_last_mop = g_t030_inner.chat_delete(core, room, both, leave);
}

static vm_msg mk_msg(const char *id, bool me, int kind, int status) {
    vm_msg m;
    memset(&m, 0, sizeof m);
    m.id = id;
    m.me = me;
    m.kind = kind;
    m.status = status;
    m.sender_id = me ? "me" : "u-x";
    m.local = id && strncmp(id, "local-", 6) == 0;
    return m;
}

void test_bridge_t030_rules(void) {
    /* 已删除分类：同核心 cc_md_deleted_kind（管理员撤回一律不显示原文；有原文且权益允许才保留） */
    cc_message m;
    memset(&m, 0, sizeof m);
    CHECK(bridge_deleted_kind(NULL, true, true) == CC_MSG_DEL_NONE);
    CHECK(bridge_deleted_kind(&m, true, true) == CC_MSG_DEL_NONE);
    m.is_deleted = true;
    m.deleted_reason = CC_DEL_RECALLED;
    m.content = "";
    CHECK(bridge_deleted_kind(&m, true, true) == CC_MSG_DEL_RECALLED);           /* 原文已去掉 */
    m.content = "  \n";
    CHECK(bridge_deleted_kind(&m, true, true) == CC_MSG_DEL_RECALLED);           /* 空白不算原文 */
    m.content = "hola";
    CHECK(bridge_deleted_kind(&m, false, true) == CC_MSG_DEL_RECALLED);          /* 撤回原文要 view_recalled */
    CHECK(bridge_deleted_kind(&m, true, false) == CC_MSG_DEL_RETAINED_RECALLED);
    m.deleted_reason = CC_DEL_NONE;
    CHECK(bridge_deleted_kind(&m, true, false) == CC_MSG_DEL_RETAINED_RECALLED);  /* 缺原因按撤回 */
    m.recalled_by_admin = true;
    CHECK(bridge_deleted_kind(&m, true, true) == CC_MSG_DEL_ADMIN);
    m.recalled_by_admin = false;
    m.deleted_reason = CC_DEL_RECALLED_BY_ADMIN;
    CHECK(bridge_deleted_kind(&m, true, true) == CC_MSG_DEL_ADMIN);
    m.deleted_reason = CC_DEL_HISTORY_CLEARED;
    CHECK(bridge_deleted_kind(&m, true, false) == CC_MSG_DEL_PURGED);            /* 清空保留要 peer_history */
    CHECK(bridge_deleted_kind(&m, false, true) == CC_MSG_DEL_RETAINED_PEER_CLEARED);
    m.deleted_reason = CC_DEL_DELETED_FOR_BOTH;
    CHECK(bridge_deleted_kind(&m, true, false) == CC_MSG_DEL_RETAINED_PEER_DELETED);
    CHECK(bridge_deleted_kind(&m, false, true) == CC_MSG_DEL_RETAINED_PEER_DELETED);
    CHECK(bridge_deleted_kind(&m, false, false) == CC_MSG_DEL_PURGED);
    m.deleted_reason = CC_DEL_ACCOUNT_PURGED;
    CHECK(bridge_deleted_kind(&m, true, true) == CC_MSG_DEL_PURGED);             /* 删号：不保留 */
    m.content = "";
    m.part_count = 1;
    m.deleted_reason = CC_DEL_RECALLED;
    CHECK(bridge_deleted_kind(&m, true, false) == CC_MSG_DEL_RETAINED_RECALLED);  /* 只有分片也算有原文 */

    /* 对方操作记录 */
    CHECK(bridge_peer_notice_parse(NULL) == VM_PEER_NONE);
    CHECK(bridge_peer_notice_parse("") == VM_PEER_NONE);
    CHECK(bridge_peer_notice_parse("{\"notice\":null}") == VM_PEER_NONE);
    CHECK(bridge_peer_notice_parse("{\"notice\":\"friend_removed\"}") == VM_PEER_FRIEND_REMOVED);
    CHECK(bridge_peer_notice_parse("{\"notice\":\"chat_deleted\"}") == VM_PEER_CHAT_DELETED);
    CHECK(bridge_peer_notice_parse("{\"notice\":\"history_cleared\"}") == VM_PEER_HISTORY_CLEARED);
    CHECK(bridge_peer_notice_parse("{\"notice\":\"otra\"}") == VM_PEER_NONE);
    CHECK(bridge_peer_notice_parse("no json") == VM_PEER_NONE);

    /* 撤回判定（iOS V4MessageSelection.canRecall / GroupPolicy.canRecallOthersMessage） */
    vm_msg own = mk_msg("s1", true, VM_K_TEXT, VM_ST_SENT), peer = mk_msg("s2", false, VM_K_TEXT, VM_ST_NONE);
    CHECK(bridge_msg_can_recall(VM_ROOM_PRIVATE, &own, BRIDGE_ROLE_UNKNOWN, NULL));
    CHECK(bridge_msg_can_recall(VM_ROOM_GROUP, &own, BRIDGE_ROLE_MEMBER, NULL));
    CHECK(!bridge_msg_can_recall(VM_ROOM_SAVED, &own, BRIDGE_ROLE_OWNER, NULL));      /* 收藏夹不撤回 */
    CHECK(!bridge_msg_can_recall(VM_ROOM_PRIVATE, &peer, BRIDGE_ROLE_OWNER, NULL));   /* 私聊不能撤回对方的 */
    CHECK(!bridge_msg_can_recall(VM_ROOM_GROUP, &peer, BRIDGE_ROLE_MEMBER, "u-own"));
    CHECK(!bridge_msg_can_recall(VM_ROOM_GROUP, &peer, BRIDGE_ROLE_UNKNOWN, "u-own"));
    CHECK(bridge_msg_can_recall(VM_ROOM_GROUP, &peer, BRIDGE_ROLE_OWNER, NULL));       /* 群主：任何人 */
    CHECK(bridge_msg_can_recall(VM_ROOM_GROUP, &peer, BRIDGE_ROLE_ADMIN, "u-own"));    /* 管理员：群主以外 */
    CHECK(!bridge_msg_can_recall(VM_ROOM_GROUP, &peer, BRIDGE_ROLE_ADMIN, NULL));      /* 群主未知：保守为否 */
    CHECK(!bridge_msg_can_recall(VM_ROOM_GROUP, &peer, BRIDGE_ROLE_ADMIN, "u-x"));     /* 群主的消息 */
    vm_msg x = own;
    x.status = VM_ST_PENDING;
    CHECK(!bridge_msg_can_recall(VM_ROOM_PRIVATE, &x, 0, NULL));
    x.status = VM_ST_FAILED;
    CHECK(!bridge_msg_can_recall(VM_ROOM_PRIVATE, &x, 0, NULL));
    x.status = VM_ST_UNCERTAIN;
    CHECK(!bridge_msg_can_recall(VM_ROOM_PRIVATE, &x, 0, NULL));
    x = own;
    x.deleted = true;
    x.del_kind = CC_MSG_DEL_RETAINED_RECALLED;
    x.kind = VM_K_RECALLED;
    CHECK(!bridge_msg_can_recall(VM_ROOM_PRIVATE, &x, 0, NULL));   /* 保留原文的不能再撤回 */
    CHECK(bridge_msg_can_hide(&x) && !bridge_msg_selectable(&x)); /* 但可以仅自己删除，不进多选 */
    x = own;
    x.kind = VM_K_SYSTEM;
    CHECK(!bridge_msg_can_recall(VM_ROOM_PRIVATE, &x, 0, NULL) && !bridge_msg_can_hide(&x) && !bridge_msg_selectable(&x));
    x = mk_msg(NULL, false, VM_K_DATE, 0);
    CHECK(!bridge_msg_can_hide(&x) && !bridge_msg_selectable(&x) && !bridge_msg_can_recall(VM_ROOM_GROUP, &x, BRIDGE_ROLE_OWNER, NULL));
    vm_msg loc = mk_msg("local-1", true, VM_K_TEXT, VM_ST_PENDING);
    CHECK(!bridge_msg_can_hide(&loc) && !bridge_msg_selectable(&loc) && !bridge_msg_can_recall(VM_ROOM_PRIVATE, &loc, 0, NULL));
    loc.status = VM_ST_FAILED;
    CHECK(bridge_msg_can_hide(&loc) && bridge_msg_selectable(&loc) && !bridge_msg_can_recall(VM_ROOM_PRIVATE, &loc, 0, NULL));
    loc.status = VM_ST_UNCERTAIN;
    CHECK(bridge_msg_can_hide(&loc));
    CHECK(bridge_msg_can_hide(&peer) && bridge_msg_selectable(&peer));
    CHECK(!bridge_msg_can_hide(NULL) && !bridge_msg_selectable(NULL) && !bridge_msg_can_recall(VM_ROOM_PRIVATE, NULL, 0, NULL));

    /* 结果提示文案（现有多语言键） */
    ui_lang lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ES);
    bridge_op_result r;
    char t[512];
    memset(&r, 0, sizeof r);
    r.op = BRIDGE_OP_RECALL;
    r.total = r.done = 3;
    CHECK(!bridge_op_notice(&r, t, sizeof t) && !t[0]);              /* 全部成功不提示 */
    r.status = BRIDGE_RES_CANCELLED;
    CHECK(!bridge_op_notice(&r, t, sizeof t));                         /* 取消不提示 */
    r.status = BRIDGE_RES_PARTIAL;
    r.done = 2;
    r.refused = 1;
    r.owner_refused = true;
    CHECK(bridge_op_notice(&r, t, sizeof t));
    char want[512];
    snprintf(want, sizeof want, "2/3 · %s", TR(msgactAdminRecallForbidden));
    CHECK_STR(t, want);
    r.owner_refused = false;
    bridge_op_notice(&r, t, sizeof t);
    snprintf(want, sizeof want, "2/3 · %s", TR(reasonCannotRecall));
    CHECK_STR(t, want);
    r.status = BRIDGE_RES_FAILED;
    r.fail = CC_FAIL_OFFLINE;
    r.done = 0;
    bridge_op_notice(&r, t, sizeof t);
    CHECK_STR(t, TR(meFailureNetwork));                                  /* 一条都没成：不带条数 */
    r.fail = CC_FAIL_TIMEOUT;
    bridge_op_notice(&r, t, sizeof t);
    CHECK_STR(t, TR(msgactActionUncertain));
    r.fail = CC_FAIL_FORBIDDEN;
    bridge_op_notice(&r, t, sizeof t);
    CHECK_STR(t, TR(reasonCannotRecall));
    r.code = 40902;
    bridge_op_notice(&r, t, sizeof t);
    CHECK_STR(t, TR(chatStorageLimitedNotice));                          /* relay_only */
    snprintf(r.server_message, sizeof r.server_message, "%s", "Mensaje demasiado antiguo");
    bridge_op_notice(&r, t, sizeof t);
    CHECK_STR(t, "Mensaje demasiado antiguo");                           /* 服务端说明优先 */
    memset(&r, 0, sizeof r);
    r.op = BRIDGE_OP_HIDE;
    r.total = r.done = 2;
    r.local_only = true;
    CHECK(bridge_op_notice(&r, t, sizeof t));
    CHECK_STR(t, TR(chatStorageLimitedNotice));                          /* 只删了本机 */
    r.local_only = false;
    CHECK(!bridge_op_notice(&r, t, sizeof t));
    r.status = BRIDGE_RES_FAILED;
    r.fail = CC_FAIL_SERVER;
    r.done = 1;
    bridge_op_notice(&r, t, sizeof t);
    snprintf(want, sizeof want, "1/2 · %s", TR(meFailureServer));
    CHECK_STR(t, want);
    memset(&r, 0, sizeof r);
    r.op = BRIDGE_OP_CHAT_DELETE;
    r.total = r.done = 1;
    CHECK(!bridge_op_notice(&r, t, sizeof t));
    r.leave_group = true;
    bridge_op_notice(&r, t, sizeof t);
    CHECK_STR(t, TR(groupExitLeft));
    r.status = BRIDGE_RES_FAILED;
    r.fail = CC_FAIL_FORBIDDEN;
    r.done = 0;
    bridge_op_notice(&r, t, sizeof t);
    CHECK_STR(t, TR(v4GrpOwnerLeaveBody));                               /* 群主不能退群 */
    r.leave_group = false;
    r.fail = CC_FAIL_UNKNOWN;
    bridge_op_notice(&r, t, sizeof t);
    CHECK_STR(t, TR(meFailureUnknown));
    CHECK(!bridge_op_notice(NULL, t, sizeof t));
    ui_i18n_set_lang(lang0);
}

static void sync_to(bridge *b, double *now, double until) {
    while (*now < until) {
        *now += 0.05;
        bridge_sync(b, *now);
    }
}

void test_bridge_t030_flow(void) {
    fake_core *fk = load_t025();
    if (!fk) { CHECK(fk != NULL); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    g_t030_inner = src;
    src.msg_recall = w_recall;
    src.msg_hide = w_hide;
    src.chat_delete = w_chat_delete;
    bridge *b = bridge_create(&src);
    double now = 0;
    bridge_sync(b, now);
    CHECK(bridge_open_room(b, "u-lucia"));
    sync_to(b, &now, 0.1);
    const vm_timeline *tl = bridge_timeline(b);
    /* 已删除的显示：对方清空后保留原文、本人 / 对方撤回占位、删号清除 */
    const vm_msg *m = find_vm_msg(tl, "lu1");
    CHECK(m && m->kind == VM_K_RECALLED && m->del_kind == CC_MSG_DEL_RETAINED_PEER_CLEARED && strcmp(m->text, "Hola, ¿ya salió el pedido?") == 0);
    m = find_vm_msg(tl, "lu2");
    CHECK(m && m->kind == VM_K_DELETED && m->del_kind == CC_MSG_DEL_RECALLED && m->me && !m->text[0]);
    m = find_vm_msg(tl, "lu3");
    CHECK(m && m->kind == VM_K_DELETED && m->del_kind == CC_MSG_DEL_RECALLED && !m->me);
    m = find_vm_msg(tl, "lu4");
    CHECK(m && m->kind == VM_K_DELETED && m->del_kind == CC_MSG_DEL_PURGED);
    /* 未读锚点不计占位 */
    bool partial;
    const char *anchor = bridge_unread_anchor(tl, 1, &partial);
    CHECK(anchor && strcmp(anchor, "lu5") == 0);
    /* 对方操作记录：打开私聊时加载，到了后重建 */
    CHECK(tl->peer_notice == VM_PEER_HISTORY_CLEARED);

    /* 多选：进入、切换、不可选的拒绝、动作可用性 */
    CHECK(!bridge_sel_active(b));
    bridge_sel_begin(b, "lu6");
    CHECK(bridge_sel_active(b) && bridge_sel_count(b) == 1 && bridge_sel_has(b, "lu6"));
    CHECK(!bridge_sel_toggle(b, "lu2"));            /* 占位不可选 */
    CHECK(!bridge_sel_toggle(b, "nope"));
    CHECK(bridge_sel_toggle(b, "lu7") && bridge_sel_count(b) == 2);
    bool can_r, can_h;
    bridge_sel_actions(b, &can_r, &can_h);
    CHECK(can_r && can_h);
    CHECK(bridge_sel_toggle(b, "lu5"));             /* 对方的：不能撤回，可以删除 */
    bridge_sel_actions(b, &can_r, &can_h);
    CHECK(!can_r && can_h);
    CHECK(!bridge_recall_selected(b) && bridge_sel_active(b));   /* 有不能撤回的：不提交、不退出 */
    CHECK(bridge_sel_toggle(b, "lu5") && !bridge_sel_has(b, "lu5"));
    /* 批量撤回：按时间线顺序提交，提交后退出多选；完成后变占位，全部成功不提示 */
    int calls0 = fake_core_msg_op_calls(fk);
    CHECK(bridge_recall_selected(b));
    CHECK(!bridge_sel_active(b) && bridge_sel_count(b) == 0 && g_recall_n == 2);
    CHECK(fake_core_msg_op_calls(fk) == calls0 + 1);
    sync_to(b, &now, now + 0.4);
    tl = bridge_timeline(b);
    m = find_vm_msg(tl, "lu6");
    CHECK(m && m->kind == VM_K_DELETED && m->del_kind == CC_MSG_DEL_RECALLED);
    bridge_op_result r;
    CHECK(bridge_take_op_result(b, &r) && r.op == BRIDGE_OP_RECALL && r.status == BRIDGE_RES_OK && r.total == 2 && r.done == 2);
    CHECK(!bridge_take_op_result(b, &r));

    /* 部分成功：失败前已生效 1 条（payload 列出 recalled_ids） */
    fake_core_fail_msg_ops(fk, 1, CC_FAIL_OFFLINE, 1);
    const char *two[2] = { "lu8", "lu6" };   /* lu6 已撤回：只有 lu8 能生效 */
    CHECK(bridge_recall(b, two, 2));
    sync_to(b, &now, now + 0.4);
    CHECK(bridge_take_op_result(b, &r) && r.status == BRIDGE_RES_FAILED && r.fail == CC_FAIL_OFFLINE && r.done == 1 && r.total == 2);
    char t[512];
    CHECK(bridge_op_notice(&r, t, sizeof t) && strncmp(t, "1/2 · ", 7) == 0);
    m = find_vm_msg(bridge_timeline(b), "lu8");
    CHECK(m && m->kind == VM_K_DELETED);

    /* 撤回只收服务端 id；全是本地的不提交 */
    const char *loc[1] = { "local-90" };
    calls0 = fake_core_msg_op_calls(fk);
    CHECK(!bridge_recall(b, loc, 1));
    CHECK(fake_core_msg_op_calls(fk) == calls0);
    CHECK(!bridge_recall(b, loc, 0) && !bridge_recall(b, NULL, 1) && !bridge_hide(b, loc, CC_MSG_DELETE_MAX + 1));

    /* 仅自己删除：本地失败的改为丢弃，服务端的交给 msg_hide；完成后从时间线消失 */
    const char *mix[3] = { "local-90", "lu5", "lu2" };
    g_hide_n = 0;
    CHECK(bridge_hide(b, mix, 3));
    CHECK(g_hide_n == 2);
    bridge_sync(b, now += 0.05);
    CHECK(!find_vm_msg(bridge_timeline(b), "local-90"));   /* 丢弃立即生效 */
    sync_to(b, &now, now + 0.4);
    CHECK(!find_vm_msg(bridge_timeline(b), "lu5") && !find_vm_msg(bridge_timeline(b), "lu2"));
    CHECK(bridge_take_op_result(b, &r) && r.op == BRIDGE_OP_HIDE && r.status == BRIDGE_RES_OK && r.done == 2 && !r.local_only);

    /* 取消：不提示 */
    fake_core_fail_msg_ops(fk, 1, CC_FAIL_CANCELLED, 0);
    const char *one[1] = { "lu1" };
    CHECK(bridge_hide(b, one, 1));
    sync_to(b, &now, now + 0.4);
    CHECK(bridge_take_op_result(b, &r) && r.status == BRIDGE_RES_CANCELLED && !bridge_op_notice(&r, t, sizeof t));
    CHECK(find_vm_msg(bridge_timeline(b), "lu1") != NULL);

    /* 换会话后结果作废：结果到达时已在别的会话，不给出；多选也随换会话清空 */
    bridge_sel_begin(b, "lu7");
    CHECK(bridge_sel_active(b));
    CHECK(bridge_hide(b, one, 1));
    CHECK(bridge_open_room(b, "g-equipo"));
    CHECK(!bridge_sel_active(b) && bridge_sel_count(b) == 0);
    sync_to(b, &now, now + 0.4);
    CHECK(!bridge_take_op_result(b, &r));
    bool del;
    CHECK(!fake_core_msg_state(fk, "u-lucia", "lu1", &del, NULL));   /* 核心照样完成了 */

    /* 群：管理员可撤回群主以外的他人消息；群主的不行 */
    tl = bridge_timeline(b);
    const char *owner = NULL;
    CHECK(bridge_group_role(b, &owner) == BRIDGE_ROLE_ADMIN && owner && strcmp(owner, "u-owner") == 0);
    m = find_vm_msg(tl, "ge2");
    CHECK(m && bridge_can_recall(b, m));
    m = find_vm_msg(tl, "ge5");
    CHECK(m && !bridge_can_recall(b, m));
    m = find_vm_msg(tl, "ge1");
    CHECK(m && m->kind == VM_K_DELETED && m->del_kind == CC_MSG_DEL_ADMIN);
    /* 服务端仍拒绝一部分（例如角色刚变）：skipped forbidden / owner_message → 部分成功 */
    const char *grp[3] = { "ge2", "ge4", "ge5" };
    CHECK(bridge_recall(b, grp, 3));
    sync_to(b, &now, now + 0.4);
    CHECK(bridge_take_op_result(b, &r) && r.status == BRIDGE_RES_PARTIAL && r.done == 2 && r.refused == 1 && r.owner_refused);
    m = find_vm_msg(bridge_timeline(b), "ge2");
    CHECK(m && m->kind == VM_K_DELETED && m->del_kind == CC_MSG_DEL_ADMIN);   /* 管理员撤回：不保留原文 */

    /* 普通成员：不能撤回他人的；角色来源缺失时同样只能撤回自己的 */
    CHECK(bridge_open_room(b, "g-socios"));
    sync_to(b, &now, now + 0.1);
    m = find_vm_msg(bridge_timeline(b), "gs2");
    CHECK(m && !bridge_can_recall(b, m));
    m = find_vm_msg(bridge_timeline(b), "gs1");
    CHECK(m && bridge_can_recall(b, m));
    /* 多选里的行被别处删掉（快照里没了）：从选中里剔除 */
    bridge_sel_begin(b, "gs1");
    CHECK(bridge_sel_toggle(b, "gs2"));
    const char *g2[1] = { "gs2" };
    CHECK(bridge_hide(b, g2, 1));
    sync_to(b, &now, now + 0.4);
    CHECK(bridge_take_op_result(b, &r) && r.status == BRIDGE_RES_OK);
    CHECK(bridge_sel_active(b) && bridge_sel_count(b) == 1 && bridge_sel_has(b, "gs1") && !bridge_sel_has(b, "gs2"));
    bridge_sel_end(b);
    CHECK(!bridge_sel_active(b) && bridge_sel_count(b) == 0);


    /* 删除聊天：参数按会话类型校验；收藏夹不可删 */
    CHECK(!bridge_chat_delete(b, "g-socios", true, false));   /* 同时为对方删除：仅私聊 */
    CHECK(!bridge_chat_delete(b, "u-pablo", false, true));    /* 退出：仅群聊 */
    CHECK(!bridge_chat_delete(b, "saved", false, false));
    CHECK(!bridge_chat_delete(b, "nope", false, false));
    /* 退群失败（群主不能退）：提示；会话还在 */
    fake_core_fail_msg_ops(fk, 1, CC_FAIL_FORBIDDEN, 0);
    CHECK(bridge_chat_delete(b, "g-socios", false, true));
    sync_to(b, &now, now + 0.4);
    CHECK(bridge_take_op_result(b, &r) && r.op == BRIDGE_OP_CHAT_DELETE && r.status == BRIDGE_RES_FAILED && r.leave_group);
    CHECK(bridge_find_chat(b, "g-socios") && strcmp(bridge_current_room(b), "g-socios") == 0);
    /* 成功：从列表消失，正在看的会话离开 */
    CHECK(bridge_chat_delete(b, "g-socios", false, true));
    sync_to(b, &now, now + 0.4);
    CHECK(bridge_take_op_result(b, &r) && r.status == BRIDGE_RES_OK && r.leave_group);
    CHECK(!bridge_find_chat(b, "g-socios") && bridge_current_room(b) == NULL && fake_core_chat_removed(fk, "g-socios"));
    /* 不是当前会话的私聊：同时为对方删除；换会话后结果照样给出 */
    CHECK(bridge_open_room(b, "u-lucia"));
    CHECK(bridge_chat_delete(b, "u-pablo", true, false));
    CHECK(bridge_open_room(b, "g-equipo"));
    sync_to(b, &now, now + 0.4);
    CHECK(bridge_take_op_result(b, &r) && r.status == BRIDGE_RES_OK && strcmp(r.room, "u-pablo") == 0);
    CHECK(!bridge_find_chat(b, "u-pablo") && strcmp(bridge_current_room(b), "g-equipo") == 0);

    /* 正在退出：一律不提交 */
    bridge_set_blocked(b, true);
    const char *ge3[1] = { "ge3" };
    CHECK(!bridge_recall(b, ge3, 1) && !bridge_hide(b, ge3, 1) && !bridge_chat_delete(b, "u-lucia", false, false));
    bridge_set_blocked(b, false);
    bridge_destroy(b);
    fake_core_destroy(fk);
}

/* 手动喂事件：核心 payload 的各种形状（skipped 原因、local_only、失败里的部分 id、未知请求号） */
void test_bridge_t030_events(void) {
    fake_core *fk = load_t025();
    if (!fk) { CHECK(fk != NULL); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    src.poll_events = NULL;   /* 假核心自己的事件不转来，全部手动喂 */
    src.tick = NULL;          /* 假核心的撤回 / 删除不完成（不改时间线，也不占满它的操作队列） */
    g_t030_inner = src;
    src.msg_recall = w_recall;
    src.msg_hide = w_hide;
    src.chat_delete = w_chat_delete;
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    CHECK(bridge_open_room(b, "u-lucia"));
    bridge_sync(b, 0.01);
    bridge_op_result r;
    const char *ids[3] = { "lu6", "lu7", "lu8" };
    CHECK(bridge_recall(b, ids, 3));
    cc_req req = g_last_mop;
    cc_event other = { CC_EV_DONE, req + 999, 0, "", "{\"recalled_ids\":[]}" };
    bridge_on_event(b, &other);   /* 未知请求号：忽略 */
    CHECK(!bridge_take_op_result(b, &r));
    cc_event ev = { CC_EV_DONE, req, 0, "",
                    "{\"room_id\":\"u-lucia\",\"recalled_ids\":[\"lu6\"],\"skipped\":[{\"id\":\"lu7\",\"reason\":\"already_deleted\"},"
                    "{\"id\":\"lu8\",\"reason\":\"rejected\"},{\"id\":\"x\",\"reason\":\"not_found\"}]}" };
    bridge_on_event(b, &ev);
    CHECK(bridge_take_op_result(b, &r) && r.status == BRIDGE_RES_PARTIAL && r.done == 1 && r.refused == 1 && !r.owner_refused);
    bridge_on_event(b, &ev);      /* 同一请求号第二次：已结 */
    CHECK(!bridge_take_op_result(b, &r));
    /* already_deleted / not_found 不算被拒 */
    CHECK(bridge_recall(b, ids, 2));
    cc_event ok = { CC_EV_DONE, g_last_mop, 0, "", "{\"recalled_ids\":[\"lu6\"],\"skipped\":[{\"id\":\"lu7\",\"reason\":\"already_deleted\"}]}" };
    bridge_on_event(b, &ok);
    CHECK(bridge_take_op_result(b, &r) && r.status == BRIDGE_RES_OK && r.done == 1);
    /* 仅自己删除：local_only；失败里的 hidden_ids；空 payload */
    CHECK(bridge_hide(b, ids, 2));
    cc_event lo = { CC_EV_DONE, g_last_mop, 0, "", "{\"hidden_ids\":[\"lu6\"],\"skipped_ids\":[\"lu7\"],\"local_only\":true}" };
    bridge_on_event(b, &lo);
    CHECK(bridge_take_op_result(b, &r) && r.status == BRIDGE_RES_OK && r.done == 2 && r.local_only);
    CHECK(bridge_hide(b, ids, 3));
    cc_event hf = { CC_EV_FAILED, g_last_mop, CC_ERR_NETWORK, "HTTP 500",
                    "{\"fail\":7,\"kind\":\"server\",\"status\":500,\"code\":null,\"server_message\":null,\"hidden_ids\":[\"lu6\",\"lu7\"]}" };
    bridge_on_event(b, &hf);
    CHECK(bridge_take_op_result(b, &r) && r.status == BRIDGE_RES_FAILED && r.fail == CC_FAIL_SERVER && r.done == 2 && r.http_status == 500 &&
          !r.server_message[0]);
    CHECK(bridge_hide(b, ids, 1));
    cc_event empty = { CC_EV_FAILED, g_last_mop, 0, "", "" };
    bridge_on_event(b, &empty);
    CHECK(bridge_take_op_result(b, &r) && r.status == BRIDGE_RES_FAILED && r.fail == CC_FAIL_UNKNOWN && r.done == 0);
    CHECK(bridge_recall(b, ids, 1));
    cc_event relay = { CC_EV_FAILED, g_last_mop, 409, "", "{\"fail\":11,\"kind\":\"unknown\",\"status\":409,\"code\":40902}" };
    bridge_on_event(b, &relay);
    CHECK(bridge_take_op_result(b, &r) && r.code == 40902);
    /* 结果队列满了丢最旧的 */
    for (int i = 0; i < 9; i++) {
        CHECK(bridge_hide(b, ids, 1));
        cc_event d = { CC_EV_DONE, g_last_mop, 0, "", "{\"hidden_ids\":[\"lu6\"]}" };
        bridge_on_event(b, &d);
    }
    int nres = 0;
    while (bridge_take_op_result(b, &r)) nres++;
    CHECK(nres == 8);
    bridge_destroy(b);
    fake_core_destroy(fk);
}

/* ---------------------------------------------------------------- 022 T030 独立复核修复 */

static cc_req w_hide_refuse(void *core, const char *room, const char *const *ids, size_t n) {
    (void)core; (void)room; (void)ids; (void)n;
    return 0;   /* 核心不受理（参数不合法、未登录） */
}

void test_bridge_t030_review(void) {
    fake_core *fk = load_t025();
    if (!fk) { CHECK(fk != NULL); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    g_t030_inner = src;
    src.msg_recall = w_recall;
    src.msg_hide = w_hide;
    src.chat_delete = w_chat_delete;
    bridge *b = bridge_create(&src);
    double now = 0;
    bridge_sync(b, now);
    bridge_op_result r;

    /* L4：引用的消息已删除 → “引用的消息已删除” */
    CHECK(bridge_open_room(b, "u-pablo"));
    sync_to(b, &now, 0.1);
    const vm_msg *m = find_vm_msg(bridge_timeline(b), "p0");
    CHECK(m && m->has_quote && m->quote_text && strcmp(m->quote_text, TR(msgactQuoteDeleted)) == 0);

    /* L5：撤回在途时不能再撤回、不能再选、不重复提交；结果到了恢复 */
    CHECK(bridge_open_room(b, "u-lucia"));
    sync_to(b, &now, now + 0.1);
    const char *l7[1] = { "lu7" };
    int calls = fake_core_msg_op_calls(fk);
    CHECK(bridge_recall(b, l7, 1));
    CHECK(bridge_msg_busy(b, "lu7") && !bridge_msg_busy(b, "lu6"));
    m = find_vm_msg(bridge_timeline(b), "lu7");
    CHECK(m && !bridge_can_recall(b, m) && !bridge_can_hide(b, m) && !bridge_can_select(b, m));
    CHECK(!bridge_recall(b, l7, 1) && !bridge_hide(b, l7, 1) && fake_core_msg_op_calls(fk) == calls + 1);
    bridge_sel_begin(b, "lu7");
    CHECK(bridge_sel_active(b) && bridge_sel_count(b) == 0);   /* 在途的选不上 */
    CHECK(bridge_sel_toggle(b, "lu6") && bridge_sel_count(b) == 1);
    bridge_sel_end(b);
    sync_to(b, &now, now + 0.4);
    CHECK(bridge_take_op_result(b, &r) && r.status == BRIDGE_RES_OK);
    CHECK(!bridge_msg_busy(b, "lu7"));
    /* 批量提交后同一批：在途时选不上 */
    bridge_sel_begin(b, "lu6");
    CHECK(bridge_sel_toggle(b, "lu8") && bridge_recall_selected(b) && !bridge_sel_active(b));
    bridge_sel_begin(b, "lu6");
    CHECK(bridge_sel_count(b) == 0 && !bridge_sel_toggle(b, "lu8"));
    bool can_r = true, can_h = true;
    bridge_sel_actions(b, &can_r, &can_h);
    CHECK(!can_r && !can_h);
    bridge_sel_end(b);
    sync_to(b, &now, now + 0.4);
    CHECK(bridge_take_op_result(b, &r) && r.done == 2);
    /* 删除聊天在途：不重复提交 */
    CHECK(bridge_chat_delete(b, "u-pablo", false, false));
    CHECK(bridge_chat_busy(b, "u-pablo") && !bridge_chat_busy(b, "g-socios"));
    CHECK(!bridge_chat_delete(b, "u-pablo", false, false));
    sync_to(b, &now, now + 0.4);
    CHECK(bridge_take_op_result(b, &r) && r.status == BRIDGE_RES_OK && !r.left_current && !bridge_chat_busy(b, "u-pablo"));

    /* L11：快照里消失的（别处删掉）保留但不计；变成占位的（别处撤回）剔除 */
    bridge_sel_begin(b, "lu5");
    CHECK(bridge_sel_count(b) == 1);
    const char *l5[1] = { "lu5" };
    CHECK(g_t030_inner.msg_hide(fk, "u-lucia", l5, 1) != 0);   /* 绕过 bridge：像另一台设备删的 */
    sync_to(b, &now, now + 0.4);
    CHECK(!find_vm_msg(bridge_timeline(b), "lu5"));
    CHECK(bridge_sel_active(b) && bridge_sel_has(b, "lu5") && bridge_sel_count(b) == 0);
    bridge_sel_actions(b, &can_r, &can_h);
    CHECK(!can_r && !can_h && !bridge_hide_selected(b));
    bridge_sel_end(b);

    /* L7：核心不受理服务端部分 → 返回 false，本地失败行也不丢，给出失败结果 */
    src.msg_hide = w_hide_refuse;
    bridge *b2 = bridge_create(&src);
    bridge_sync(b2, now);
    CHECK(bridge_open_room(b2, "u-lucia"));
    bridge_sync(b2, now += 0.05);
    const char *mix[2] = { "local-90", "lu1" };
    CHECK(find_vm_msg(bridge_timeline(b2), "local-90"));
    CHECK(!bridge_hide(b2, mix, 2));
    bridge_sync(b2, now += 0.05);
    CHECK(find_vm_msg(bridge_timeline(b2), "local-90") != NULL);
    CHECK(bridge_take_op_result(b2, &r) && r.status == BRIDGE_RES_FAILED && r.op == BRIDGE_OP_HIDE && r.done == 0);
    char t[256];
    CHECK(bridge_op_notice(&r, t, sizeof t) && strcmp(t, TR(meFailureUnknown)) == 0);
    const char *loc[1] = { "local-90" };
    CHECK(bridge_hide(b2, loc, 1));   /* 只有本地行：照常丢弃 */
    bridge_sync(b2, now += 0.05);
    CHECK(!find_vm_msg(bridge_timeline(b2), "local-90"));
    bridge_destroy(b2);

    /* L10：删除的是当前会话 → left_current */
    CHECK(bridge_open_room(b, "g-socios"));
    sync_to(b, &now, now + 0.1);
    /* 已选中的行随后被单条删除（在途）：多选的撤回 / 删除都不可用，提交不重复 */
    bridge_sel_begin(b, "gs1");
    CHECK(bridge_sel_toggle(b, "gs2") && bridge_sel_count(b) == 2);
    const char *l5b[1] = { "gs2" };
    CHECK(bridge_hide(b, l5b, 1));
    bridge_sel_actions(b, &can_r, &can_h);
    CHECK(!can_h && !bridge_hide_selected(b) && bridge_sel_active(b));
    bridge_sel_end(b);
    sync_to(b, &now, now + 0.4);
    CHECK(bridge_take_op_result(b, &r) && r.op == BRIDGE_OP_HIDE && r.status == BRIDGE_RES_OK);
    CHECK(bridge_chat_delete(b, "g-socios", false, true));
    sync_to(b, &now, now + 0.4);
    CHECK(bridge_take_op_result(b, &r) && r.status == BRIDGE_RES_OK && r.left_current && strcmp(r.room, "g-socios") == 0);
    CHECK(bridge_current_room(b) == NULL);
    bridge_destroy(b);
    fake_core_destroy(fk);
}

/* L8：服务端 skipped 为 forbidden 时用一般的“不能撤回”，只有 owner_message 用管理员文案 */
void test_bridge_t030_forbidden_notice(void) {
    fake_core *fk = load_t025();
    if (!fk) { CHECK(fk != NULL); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    src.poll_events = NULL;
    src.tick = NULL;
    g_t030_inner = src;
    src.msg_recall = w_recall;
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    CHECK(bridge_open_room(b, "g-equipo"));
    bridge_sync(b, 0.01);
    const char *ids[2] = { "ge2", "ge4" };
    bridge_op_result r;
    char t[512], want[512];
    ui_lang lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ES);
    CHECK(bridge_recall(b, ids, 2));
    cc_event f = { CC_EV_DONE, g_last_mop, 0, "", "{\"recalled_ids\":[\"ge2\"],\"skipped\":[{\"id\":\"ge4\",\"reason\":\"forbidden\"}]}" };
    bridge_on_event(b, &f);
    CHECK(bridge_take_op_result(b, &r) && r.status == BRIDGE_RES_PARTIAL && !r.owner_refused);
    bridge_op_notice(&r, t, sizeof t);
    snprintf(want, sizeof want, "1/2 · %s", TR(reasonCannotRecall));
    CHECK_STR(t, want);
    CHECK(bridge_recall(b, ids, 2));
    cc_event o = { CC_EV_DONE, g_last_mop, 0, "", "{\"recalled_ids\":[\"ge2\"],\"skipped\":[{\"id\":\"ge4\",\"reason\":\"owner_message\"}]}" };
    bridge_on_event(b, &o);
    CHECK(bridge_take_op_result(b, &r) && r.owner_refused);
    ui_i18n_set_lang(lang0);
    bridge_destroy(b);
    fake_core_destroy(fk);
}

/* ================================================================ 022 T030（第二部分）：编辑消息、草稿夹具、列表行发送状态 */

static fake_core *load_t030b(void) {
    char path[2048], err[256];
    chatly_fixture_path("t030b.json", path, sizeof path);
    fake_core *fk = fake_core_load(path, err, sizeof err);
    if (!fk) fprintf(stderr, "  夹具加载失败：%s\n", err);
    return fk;
}

static bool take_edit(bridge *b, bridge_op_result *r) {
    while (bridge_take_op_result(b, r))
        if (r->op == BRIDGE_OP_EDIT) return true;
    return false;
}

void test_bridge_edit(void) {
    fake_core *fk = load_t030b();
    if (!fk) { CHECK(fk != NULL); return; }
    ui_lang lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ES);
    bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    CHECK(bridge_open_room(b, "u-eva"));
    bridge_sync(b, 0.01);
    const vm_timeline *tl = bridge_timeline(b);
    /* 判定：本人已发出的文字可编辑；对方的不行；已编辑的标注 */
    CHECK(bridge_can_edit(b, find_vm_msg(tl, "e5")) && bridge_can_edit(b, find_vm_msg(tl, "e2")));
    CHECK(!bridge_can_edit(b, find_vm_msg(tl, "e1")) && !bridge_can_edit(b, NULL));
    CHECK(find_vm_msg(tl, "e4")->edited && !find_vm_msg(tl, "e5")->edited);
    const vm_msg *le = bridge_last_editable(b);
    CHECK(le && strcmp(le->id, "e5") == 0);

    /* 成功：0.2 秒后 DONE，正文去首尾空白、已编辑、末条预览同改；成功不提示 */
    bridge_op_result r;
    char t[512];
    cc_req q = bridge_edit(b, "e5", "  Te llamo mañana  ");
    CHECK(q != 0);
    bridge_sync(b, 0.1);
    CHECK(!take_edit(b, &r));
    bridge_sync(b, 0.25);
    CHECK(take_edit(b, &r) && r.req == q && r.status == BRIDGE_RES_OK && !r.unchanged && strcmp(r.msg_id, "e5") == 0);
    CHECK(!bridge_op_notice(&r, t, sizeof t));
    tl = bridge_timeline(b);
    CHECK_STR(find_vm_msg(tl, "e5")->text, "Te llamo mañana");
    CHECK(find_vm_msg(tl, "e5")->edited);
    CHECK_STR(chat_of(b, "u-eva")->last_text, "Te llamo mañana");

    /* 正文没变：DONE unchanged（不发请求），不提示 */
    q = bridge_edit(b, "e5", "Te llamo mañana");
    bridge_sync(b, 0.3);
    CHECK(q && take_edit(b, &r) && r.req == q && r.status == BRIDGE_RES_OK && r.unchanged);
    CHECK(!bridge_op_notice(&r, t, sizeof t));

    /* 失败 403 / 40301：显示服务端说明；正文不变 */
    fake_core_fail_edits(fk, 1, CC_FAIL_FORBIDDEN, 403, 40301, "No puedes editar este mensaje");
    q = bridge_edit(b, "e2", "Calle Mayor 14");
    bridge_sync(b, 0.6);
    CHECK(q && take_edit(b, &r) && r.req == q && r.status == BRIDGE_RES_FAILED && r.http_status == 403 && r.code == 40301);
    CHECK(bridge_op_notice(&r, t, sizeof t));
    CHECK_STR(t, "No puedes editar este mensaje");
    CHECK_STR(find_vm_msg(bridge_timeline(b), "e2")->text, "Calle Mayor 12, 3º B");
    /* 403 没有说明 → “不能编辑”；400 / 42201 同样；离线 → 网络错误 */
    fake_core_fail_edits(fk, 1, CC_FAIL_FORBIDDEN, 403, 40301, "");
    q = bridge_edit(b, "e2", "Calle Mayor 14");
    bridge_sync(b, 0.9);
    CHECK(take_edit(b, &r) && bridge_op_notice(&r, t, sizeof t));
    CHECK_STR(t, TR(reasonCannotEdit));
    fake_core_fail_edits(fk, 1, CC_FAIL_UNKNOWN, 400, 42201, "");
    q = bridge_edit(b, "e2", "Calle Mayor 14");
    bridge_sync(b, 1.2);
    CHECK(take_edit(b, &r) && r.code == 42201 && bridge_op_notice(&r, t, sizeof t));
    CHECK_STR(t, TR(reasonCannotEdit));
    fake_core_fail_edits(fk, 1, CC_FAIL_OFFLINE, 0, 0, "");
    q = bridge_edit(b, "e2", "Calle Mayor 14");
    bridge_sync(b, 1.5);
    CHECK(take_edit(b, &r) && bridge_op_notice(&r, t, sizeof t));
    CHECK_STR(t, TR(meFailureNetwork));
    /* 取消：不提示 */
    memset(&r, 0, sizeof r);
    r.op = BRIDGE_OP_EDIT;
    r.status = BRIDGE_RES_CANCELLED;
    CHECK(!bridge_op_notice(&r, t, sizeof t));

    /* 不受理：对方的、空 id、空白正文、正在退出——不转给来源或来源返回 0 */
    int calls = fake_core_edit_calls(fk);
    CHECK(bridge_edit(b, "e1", "x") == 0 && bridge_edit(b, NULL, "x") == 0);
    CHECK(bridge_edit(b, "e5", NULL) == 0);
    CHECK(fake_core_edit_calls(fk) == calls);
    /* 不在窗口里的（跳转、裁剪后离开窗口）：核心查不到，交给服务端裁决（二轮复核 1） */
    CHECK(bridge_edit(b, "nope", "x") != 0 && fake_core_edit_calls(fk) == calls + 1);
    calls++;
    CHECK(bridge_edit(b, "e5", "  \n ") == 0 && fake_core_edit_calls(fk) == calls + 1);
    bridge_set_blocked(b, true);
    CHECK(bridge_edit(b, "e5", "y") == 0);
    bridge_set_blocked(b, false);

    /* 换会话后结果作废（核心照常生效） */
    q = bridge_edit(b, "e2", "Calle Mayor 16");
    CHECK(q != 0);
    CHECK(bridge_open_room(b, "g-obra"));
    bridge_sync(b, 2.0);
    CHECK(!take_edit(b, &r));
    const char *now_text = NULL;
    bool edited = false;
    CHECK(fake_core_msg_text(fk, "u-eva", "e2", &now_text, &edited) && edited);
    CHECK_STR(now_text, "Calle Mayor 16");
    /* 群里：已删除的本人消息不可编辑，没删除的可以 */
    tl = bridge_timeline(b);
    CHECK(!bridge_can_edit(b, find_vm_msg(tl, "o1")) && bridge_can_edit(b, find_vm_msg(tl, "o2")));
    CHECK(!bridge_can_edit(b, find_vm_msg(tl, "o3")));
    le = bridge_last_editable(b);
    CHECK(le && strcmp(le->id, "o2") == 0);
    /* 消息在完成前被删除：FAILED 400 / 42201 */
    q = bridge_edit(b, "o2", "¿A qué hora?");
    const char *ids[1] = { "o2" };
    CHECK(q && bridge_hide(b, ids, 1));
    bridge_sync(b, 2.5);
    CHECK(take_edit(b, &r) && r.status == BRIDGE_RES_FAILED && r.code == 42201);
    bridge_destroy(b);
    fake_core_destroy(fk);

    /* relay_only：服务端拒绝编辑，判定为不可编辑、↑ 没有目标 */
    const char *relay = "{\"format\":1,\"self\":{\"id\":\"me\"},\"relay_only\":true,\"chats\":[{\"chat\":{\"room_id\":\"r\",\"room_type\":\"private\"},"
                        "\"messages\":[{\"message\":{\"id\":\"m1\",\"room_id\":\"r\",\"sender_id\":\"me\",\"content\":\"hola\",\"message_type\":\"text\","
                        "\"created_at\":\"2026-11-20T10:00:00Z\"}}]}]}";
    fk = fake_core_parse(relay, strlen(relay), NULL, 0);
    CHECK(fk != NULL);
    if (fk) {
        fake_core_source(fk, &src);
        b = bridge_create(&src);
        bridge_sync(b, 0);
        CHECK(bridge_open_room(b, "r"));
        bridge_sync(b, 0.01);
        CHECK(!bridge_can_edit(b, find_vm_msg(bridge_timeline(b), "m1")) && bridge_last_editable(b) == NULL);
        CHECK(bridge_edit(b, "m1", "x") == 0);
        bridge_destroy(b);
        fake_core_destroy(fk);
    }
    /* 来源不支持编辑：一律不可编辑 */
    fk = load_t030b();
    if (fk) {
        fake_core_source(fk, &src);
        src.msg_edit = NULL;
        b = bridge_create(&src);
        bridge_sync(b, 0);
        bridge_open_room(b, "u-eva");
        bridge_sync(b, 0.01);
        CHECK(!bridge_can_edit(b, find_vm_msg(bridge_timeline(b), "e5")) && bridge_last_editable(b) == NULL);
        CHECK(bridge_edit(b, "e5", "x") == 0);
        bridge_destroy(b);
        fake_core_destroy(fk);
    }
    ui_i18n_set_lang(lang0);
}

/* 会话列表行：本机待发行的发送状态（cc_chat_row.last_delivery）与草稿摘要（夹具初始草稿） */
void test_bridge_last_delivery(void) {
    fake_core *fk = load_t030b();
    if (!fk) { CHECK(fk != NULL); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    const vm_chat *c = chat_of(b, "u-tomas");
    CHECK(c && c->last_status == VM_ST_FAILED && c->last_out);   /* 末条预览是对方的，失败的待发行更新 */
    c = chat_of(b, "u-ines");
    CHECK(c && c->last_status == VM_ST_PENDING && c->last_out);
    c = chat_of(b, "u-raul");
    CHECK(c && c->last_status == VM_ST_UNCERTAIN && c->last_out);
    c = chat_of(b, "u-eva");
    CHECK(c && c->last_status == VM_ST_SENT && c->last_out);     /* 已发出：展示字段 */
    c = chat_of(b, "g-obra");
    CHECK(c && c->last_status == VM_ST_NONE && !c->last_out);
    CHECK_STR(c->draft, "Revisar planos del lunes");                /* 夹具草稿：快照摘要 */
    char *t = bridge_draft_load(b, "g-obra", NULL);
    CHECK_STR(t, "  \nRevisar planos del lunes\nsegunda línea");
    free(t);
    /* 发送：发送中 → 失败（注入）→ 重发 → 发送中 → 已发出 */
    CHECK(bridge_open_room(b, "u-eva"));
    fake_core_fail_delivery(fk, 1);
    CHECK(bridge_send_text(b, "¿Sigues ahí?"));
    bridge_sync(b, 0.1);
    CHECK(chat_of(b, "u-eva")->last_status == VM_ST_PENDING);
    const vm_msg *m = &bridge_timeline(b)->msgs[bridge_timeline(b)->count - 1];
    CHECK(m->local && m->status == VM_ST_PENDING && !bridge_can_edit(b, m));   /* 待发行不可编辑 */
    const vm_msg *le = bridge_last_editable(b);
    CHECK(le && strcmp(le->id, "e5") == 0);
    bridge_sync(b, 0.8);
    CHECK(chat_of(b, "u-eva")->last_status == VM_ST_FAILED);
    m = &bridge_timeline(b)->msgs[bridge_timeline(b)->count - 1];
    CHECK(m->status == VM_ST_FAILED && !bridge_can_edit(b, m));
    char id[64];
    snprintf(id, sizeof id, "%s", m->id);
    bridge_retry(b, id);
    bridge_sync(b, 0.9);
    CHECK(chat_of(b, "u-eva")->last_status == VM_ST_PENDING);
    bridge_sync(b, 1.6);
    CHECK(chat_of(b, "u-eva")->last_status == VM_ST_SENT);
    /* 丢弃失败的末条：列表行不再显示失败 */
    CHECK(bridge_open_room(b, "u-tomas"));
    bridge_sync(b, 1.7);
    bridge_discard(b, "local-t2");
    bridge_sync(b, 1.8);
    CHECK(chat_of(b, "u-tomas")->last_status != VM_ST_FAILED);
    bridge_destroy(b);
    fake_core_destroy(fk);
}

/* 022 T030b 独立复核：列表行待发状态不挂在别人的消息上（M3）、编辑原文与取消（L1/L3）、退出中的草稿（L4）、
 * 编辑结果不被“丢最旧”挤掉（L7）、服务端说明按字符边界截断（L8） */
static cc_req stub_req = 1000000;
static cc_req stub_pinned(void *core, const char *room, bool on) {
    (void)core, (void)room, (void)on;
    return ++stub_req;   /* 永远不出结果：占满 bridge 的在途表 */
}

static bool utf8_valid(const char *s) {
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        int n = *p < 0x80 ? 1 : (*p & 0xE0) == 0xC0 ? 2 : (*p & 0xF0) == 0xE0 ? 3 : (*p & 0xF8) == 0xF0 ? 4 : 0;
        if (!n) return false;
        for (int i = 1; i < n; i++)
            if ((p[i] & 0xC0) != 0x80) return false;
        p += n;
    }
    return true;
}

void test_bridge_edit_review(void) {
    ui_lang lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ES);
    /* ---- M3（022 T031 起改用核心 cc_chat_row.pending）：有本机待发行时预览就是那条待发消息（本人发的），
     *      状态按 last_delivery；夹具没有本机消息时假核心按末条正文合成待发预览 ---- */
    fake_core *fk = load_t030b();
    if (!fk) { CHECK(fk != NULL); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    const vm_chat *c = chat_of(b, "u-tomas");
    CHECK(c && c->last_status == VM_ST_FAILED && c->last_out && !c->last_sender && c->last_attach == VM_AT_NONE);
    CHECK_STR(c->last_text, "¿Recibiste el paquete?");
    c = chat_of(b, "u-ines");
    CHECK(c && c->last_status == VM_ST_PENDING && c->last_out && !c->last_sender);
    CHECK_STR(c->last_text, "Te envío la factura");
    c = chat_of(b, "u-raul");
    CHECK(c && c->last_status == VM_ST_UNCERTAIN && c->last_out);
    CHECK_STR(c->last_text, "¿Confirmas?");
    c = chat_of(b, "u-eva");   /* 没有待发行：照常显示末条 */
    CHECK_STR(c->last_text, "Te llamo luego");
    c = chat_of(b, "g-obra");
    CHECK_STR(c->last_sender, "Luis");
    CHECK_STR(c->last_text, "Mañana a las 9");
    /* 预览是本人的：保留预览（状态属于更新的本人待发行，缺口见证据） */
    CHECK(bridge_open_room(b, "u-eva"));
    CHECK(bridge_send_text(b, "otra"));
    bridge_sync(b, 0.1);
    c = chat_of(b, "u-eva");
    CHECK(c->last_status == VM_ST_PENDING && c->last_out);
    CHECK_STR(c->last_text, "otra");

    /* ---- L3：核心原文（不是展示文本） ---- */
    CHECK_STR(bridge_msg_content(b, "e2"), "Calle Mayor 12, 3º B");
    CHECK(bridge_msg_content(b, "nope") == NULL && bridge_msg_content(b, NULL) == NULL);
    CHECK(bridge_open_room(b, "u-raul"));
    bridge_sync(b, 0.15);
    CHECK_STR(bridge_msg_content(b, "r2"), "Mira \x01www.obra.es\x02 antes");   /* 原文带片段标记：界面载入时自己去掉 */
    CHECK(bridge_open_room(b, "u-eva"));
    bridge_sync(b, 0.16);

    /* ---- L1：取消在途的编辑：来源取消、结果为 CANCELLED（不提示），正文不变 ---- */
    bridge_op_result r;
    char t[512];
    cc_req q = bridge_edit(b, "e2", "Calle Mayor 99");
    CHECK(q != 0);
    CHECK(bridge_cancel(b, q));
    CHECK(fake_core_cancel_calls(fk) == 1);
    CHECK(!bridge_cancel(b, q));   /* 已不在途 */
    CHECK(!bridge_cancel(b, 0) && fake_core_cancel_calls(fk) == 2);
    bridge_sync(b, 0.5);
    CHECK(take_edit(b, &r) && r.req == q && r.status == BRIDGE_RES_CANCELLED);
    CHECK(!bridge_op_notice(&r, t, sizeof t));
    CHECK_STR(find_vm_msg(bridge_timeline(b), "e2")->text, "Calle Mayor 12, 3º B");

    /* ---- L8：服务端说明超长时按字符边界截断（150 个“ñ” = 300 字节，cap 256 落在字符中间） ---- */
    char longmsg[512];
    int k = 0;
    for (int i = 0; i < 150; i++) { longmsg[k++] = (char)0xC3; longmsg[k++] = (char)0xB1; }
    longmsg[k] = 0;
    fake_core_fail_edits(fk, 1, CC_FAIL_FORBIDDEN, 403, 40301, longmsg);
    q = bridge_edit(b, "e2", "Calle Mayor 98");
    bridge_sync(b, 0.8);
    CHECK(take_edit(b, &r) && r.req == q && r.status == BRIDGE_RES_FAILED);
    CHECK(strlen(r.server_message) == 254 && utf8_valid(r.server_message));

    /* ---- L7：结果队列满时不丢编辑的结果 ---- */
    while (bridge_take_op_result(b, &r)) {}
    q = bridge_edit(b, "e2", "Calle Mayor 97");
    bridge_sync(b, 1.1);   /* 编辑结果先到，不取 */
    fake_core_fail_msg_ops(fk, 20, CC_FAIL_OFFLINE, 0);
    double now = 1.1;
    for (int i = 0; i < 10; i++) {   /* 10 条撤回失败的结果，超过队列容量 8 */
        const char *id = "e4";
        CHECK(bridge_recall(b, &id, 1));
        now += 0.3;
        bridge_sync(b, now);
    }
    int n = 0, edits = 0;
    while (bridge_take_op_result(b, &r)) {
        n++;
        if (r.op == BRIDGE_OP_EDIT && r.req == q) edits++;
    }
    CHECK(n == 8 && edits == 1);

    bridge_destroy(b);

    /* ---- L7：在途表满时不丢编辑（结果到了照常对上）：置顶命令永远不出结果，占满在途表 ---- */
    bridge_source src2 = src;
    src2.set_pinned = stub_pinned;
    b = bridge_create(&src2);
    bridge_sync(b, 5.0);
    CHECK(bridge_open_room(b, "u-eva"));
    bridge_sync(b, 5.01);
    q = bridge_edit(b, "e2", "Calle Mayor 96");
    CHECK(q != 0);
    for (int i = 0; i < 40; i++) bridge_set_pinned(b, "g-obra", i % 2 == 0);
    bridge_sync(b, 5.5);
    CHECK(take_edit(b, &r) && r.req == q && r.status == BRIDGE_RES_OK);

    /* ---- L4：正在退出登录时，防抖中的草稿不写进核心（destroy 时也不写） ---- */
    int calls = fake_core_draft_calls(fk);
    CHECK(bridge_draft_put(b, fake_core_draft_epoch(fk), "u-eva", "borrador", 0.3) == 0);
    bridge_set_blocked(b, true);
    CHECK(bridge_draft_flush(b) == CC_ERR_ABORTED);
    CHECK(fake_core_draft_calls(fk) == calls && !bridge_draft_pending(b, NULL));
    CHECK(bridge_draft_put(b, fake_core_draft_epoch(fk), "u-eva", "otro", 0.3) == 0);
    bridge_destroy(b);
    CHECK(fake_core_draft_calls(fk) == calls && fake_core_draft(fk, "u-eva") == NULL);
    fake_core_destroy(fk);

    /* ---- M3：群里末条是别人的、本人待发失败：发送者换成“你”，正文换成发送状态 ---- */
    static const char grp[] =
        "{\"format\":1,\"self\":{\"id\":\"me\",\"name\":\"Chen\"},\"today\":\"2026-11-20T15:00:00Z\",\"chats\":[{\"chat\":{"
        "\"room_id\":\"g-x\",\"room_type\":\"group\",\"name\":\"Grupo\",\"last_message\":{\"id\":\"a1\",\"content\":\"Hola\","
        "\"message_type\":\"image\",\"created_at\":\"2026-11-20T14:00:00Z\",\"sender_id\":\"p-ana\",\"sender_nickname\":\"Ana\"}},"
        "\"ui\":{\"last_status\":\"failed\"},\"messages\":[]}]}";
    char err[256];
    fk = fake_core_parse(grp, strlen(grp), err, sizeof err);
    CHECK(fk != NULL);
    if (fk) {
        fake_core_source(fk, &src);
        b = bridge_create(&src);
        bridge_sync(b, 0);
        c = chat_of(b, "g-x");
        CHECK(c && c->last_status == VM_ST_FAILED && c->last_out && c->last_attach == VM_AT_NONE);
        CHECK_STR(c ? c->last_sender : NULL, TR(v4GrpYou));
        CHECK_STR(c ? c->last_text : NULL, "Hola");   /* 待发预览（文本），不是末条的图片 */
        bridge_destroy(b);
        fake_core_destroy(fk);
    }
    /* ---- 二轮复核 4：批量提示“已生效/提交 · 原因”放不下时按字符边界截断 ---- */
    memset(&r, 0, sizeof r);
    r.op = BRIDGE_OP_HIDE;
    r.status = BRIDGE_RES_FAILED;
    r.total = 3;
    r.done = 1;
    snprintf(r.server_message, sizeof r.server_message, "%s", "ññññññññ");
    char small[15];
    CHECK(bridge_op_notice(&r, small, sizeof small));
    CHECK(strncmp(small, "1/3 · ", strlen("1/3 · ")) == 0 && utf8_valid(small));
    CHECK(strlen(small) == 13);   /* 前缀 7 字节 + 3 个“ñ”（剩 7 字节，第 4 个放不下整字） */
    ui_i18n_set_lang(lang0);
}

/* ---------------------------------------------------------------- 022 T025 / T031：角色、资料、回应、置顶、收藏、@所有人、已读详情、跳转 */

static fake_core *load_t031(void) {
    char path[2048], err[256];
    chatly_fixture_path("t031.json", path, sizeof path);
    fake_core *fk = fake_core_load(path, err, sizeof err);
    if (!fk) fprintf(stderr, "  夹具加载失败：%s\n", err);
    return fk;
}
static bool take_op(bridge *b, int op, bridge_op_result *r) {
    while (bridge_take_op_result(b, r))
        if (r->op == op) return true;
    return false;
}
static const vm_msg *msg_of(bridge *b, const char *id) { return find_vm_msg(bridge_timeline(b), id); }

/* 成员可置顶（cc_message_pin_allowed，同 iOS GroupPolicy）：设置允许的群里普通成员可置顶，设置不允许的群仍不能；
 * 夹具没有群设置时（t031.json 的 g-socios）保守为否 */
void br_link_badge(const char *host, char *out, size_t cap);
/* 链接页签徽标：不合法 UTF-8（一长串续字节、被截断的多字节序列）不能写出 badge[8] 之外（独立复核 2026-12-09） */
void test_bridge_link_badge(void) {
    char buf[16], guard[16];
    br_link_badge("example.com", buf, 8); CHECK_STR(buf, "E");
    br_link_badge("\xe4\xb8\xad\xe6\x96\x87.com", buf, 8); CHECK_STR(buf, "\xe4\xb8\xad");   /* 一个码点（3 字节） */
    br_link_badge("", buf, 8); CHECK_STR(buf, "#");
    br_link_badge(NULL, buf, 8); CHECK_STR(buf, "#");
    /* 一长串续字节：只取 1 字节，且后面的哨兵不被覆盖 */
    memset(guard, 0x5a, sizeof guard);
    br_link_badge("\x80\x80\x80\x80\x80\x80\x80\x80\x80\x80\x80\x80", guard, 8);
    CHECK(guard[0] == (char)0x80 && guard[1] == 0 && guard[8] == 0x5a && guard[15] == 0x5a);
    memset(guard, 0x5a, sizeof guard);
    br_link_badge("\xe4\xb8", guard, 8);   /* 被截断的 3 字节序列 */
    CHECK(guard[1] == 0 && guard[8] == 0x5a);
    memset(guard, 0x5a, sizeof guard);
    br_link_badge("\xf0\x9f\x98\x80" "abc", guard, 4);   /* 容量只有 4：4 字节码点放不下，截到 3 字节并以 0 结尾 */
    CHECK(guard[3] == 0 && guard[4] == 0x5a);
}
void test_bridge_t031_member_pin(void) {
    char path[2048], err[256];
    chatly_fixture_path("t031pin.json", path, sizeof path);
    fake_core *fk = fake_core_load(path, err, sizeof err);
    if (!fk) { CHECK(fk != NULL); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    CHECK(bridge_open_room(b, "g-abierto"));
    bridge_sync(b, 1.0);
    CHECK(bridge_group_role(b, NULL) == BRIDGE_ROLE_MEMBER);
    CHECK(bridge_can_pin(b, msg_of(b, "v2")) && bridge_can_pin(b, msg_of(b, "v1")));   /* 设置允许：普通成员可置顶 */
    CHECK(!bridge_can_recall(b, msg_of(b, "v2")) && bridge_mention_all_allowed(b) == 0);   /* 其他权限不受影响 */
    CHECK(bridge_open_room(b, "g-socios"));
    bridge_sync(b, 1.0);
    CHECK(bridge_group_role(b, NULL) == BRIDGE_ROLE_MEMBER && !bridge_can_pin(b, msg_of(b, "s2")));   /* 设置不允许：仍不能 */
    bridge_destroy(b);
    fake_core_destroy(fk);
}

/* 群角色：UNKNOWN 时按无权限并加载群资料；管理员撤回他人消息（群主未知时按成员角色确认发送者不是群主）；普通成员不能 */
void test_bridge_t031_roles(void) {
    ui_lang lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ES);
    fake_core *fk = load_t031();
    if (!fk) { CHECK(fk != NULL); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    CHECK(bridge_open_room(b, "g-tienda"));
    bridge_sync(b, 0.01);
    CHECK(bridge_group_role(b, NULL) == BRIDGE_ROLE_UNKNOWN);
    CHECK(fake_core_extra_calls(fk, "group_load") == 1);             /* 打开群：角色不知道就加载 */
    CHECK(!bridge_can_recall(b, msg_of(b, "t5")));                   /* UNKNOWN：按无权限 */
    CHECK(bridge_can_recall(b, msg_of(b, "t3")));                    /* 自己的照常 */
    CHECK(!bridge_can_pin(b, msg_of(b, "t5")));
    CHECK(bridge_mention_all_allowed(b) == -1);
    bridge_group_ensure(b);
    CHECK(fake_core_extra_calls(fk, "group_load") == 1);             /* 在途：不重复加载 */
    const vm_profile *pf = bridge_profile(b);
    CHECK(pf->state == VM_LOAD_LOADING && pf->nmembers == 0);
    bridge_sync(b, 0.3);
    const char *owner = "x";
    CHECK(bridge_group_role(b, &owner) == BRIDGE_ROLE_ADMIN && owner == NULL);
    CHECK(bridge_can_recall(b, msg_of(b, "t5")));                    /* 发送者是普通成员（cc_group_member_role） */
    CHECK(!bridge_can_recall(b, msg_of(b, "t1")));                   /* 群主的消息：管理员不能撤回 */
    CHECK(bridge_can_pin(b, msg_of(b, "t5")) && bridge_mention_all_allowed(b) == 1);
    pf = bridge_profile(b);
    CHECK(pf->state == VM_LOAD_READY && pf->member_count == 4 && pf->my_role == BRIDGE_ROLE_ADMIN && pf->nmembers == 4);
    CHECK_STR(pf->announcement, "Horario de atención: 9:00–21:00 de lunes a sábado.");
    CHECK_STR(pf->description, "Pedidos y stock de la tienda del centro.");
    if (pf->nmembers == 4) {
        CHECK(pf->members[0].role == BRIDGE_ROLE_OWNER && pf->members[2].role == BRIDGE_ROLE_MEMBER);
        CHECK_STR(pf->members[0].name, "Marta");
        CHECK_STR(pf->members[0].username, "marta.g");
    }
    /* 普通成员群：只能撤回自己的；不能置顶、不能 @所有人 */
    CHECK(bridge_open_room(b, "g-socios"));
    bridge_sync(b, 0.4);
    CHECK(bridge_group_role(b, NULL) == BRIDGE_ROLE_MEMBER);
    CHECK(!bridge_can_recall(b, msg_of(b, "s2")) && bridge_can_recall(b, msg_of(b, "s1")));
    CHECK(!bridge_can_pin(b, msg_of(b, "s1")) && bridge_mention_all_allowed(b) == 0);
    CHECK(fake_core_extra_calls(fk, "group_load") == 1);             /* 已加载的群不再加载 */
    /* 私聊：@所有人恒可（服务端不限制），置顶可以 */
    CHECK(bridge_open_room(b, "u-eva"));
    bridge_sync(b, 0.5);
    CHECK(bridge_mention_all_allowed(b) == 1 && bridge_can_pin(b, msg_of(b, "e1")));
    CHECK(bridge_text_mentions_all("Aviso @all.") && bridge_text_mentions_all("@所有人，开会") && !bridge_text_mentions_all("mail@all.com"));
    CHECK(!bridge_text_mentions_all(NULL) && !bridge_text_mentions_all("@alla"));
    bridge_destroy(b);
    fake_core_destroy(fk);
    ui_i18n_set_lang(lang0);
}

/* 资料面板数据：用户资料、在线状态（第一次查询后才有）、共享媒体两个页签；在线状态文案 */
void test_bridge_t031_profile(void) {
    ui_lang lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ES);
    fake_core *fk = load_t031();
    if (!fk) { CHECK(fk != NULL); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    bridge_sync(b, 0.05);   /* 列表到了：查一次所有私聊的在线状态 */
    CHECK(fake_core_extra_calls(fk, "presence_query") >= 1);
    bridge_sync(b, 0.1);    /* PRESENCE 事件：列表行重算 */
    const vm_chat *c = chat_of(b, "u-eva");
    char want[64];
    TRF(want, presenceMinutesAgo, UI_ARG_INT("count", 5));
    CHECK(c && !c->online);
    CHECK_STR(c ? c->last_seen : NULL, want);
    CHECK(bridge_open_room(b, "u-eva"));
    bridge_profile_load(b);
    CHECK(fake_core_extra_calls(fk, "profile_load") == 1 && fake_core_extra_calls(fk, "media_load") == 4);   /* 图片 / 文件 / 链接 / 语音四个页签各取一页 */
    bridge_sync(b, 0.2);
    const vm_profile *pf = bridge_profile(b);
    CHECK(pf->state == VM_LOAD_READY && !pf->restricted);
    CHECK_STR(pf->username, "eva.ruiz");
    CHECK_STR(pf->phone, "+34 600 111 222");
    CHECK_STR(pf->bio, "Compras al por mayor");
    const vm_media *md = bridge_media(b, VM_MEDIA_MEDIA);
    CHECK(md->state == VM_LOAD_READY && md->count == 5 && !md->has_more && md->items[0].title == NULL && md->items[0].message_id);
    const vm_media *fl = bridge_media(b, VM_MEDIA_FILE);
    CHECK(fl->state == VM_LOAD_READY && fl->count == 2);
    if (fl->count == 2) {
        CHECK_STR(fl->items[0].title, "catalogo-invierno.pdf");
        CHECK(fl->items[0].sub && strstr(fl->items[0].sub, "240 KB") == fl->items[0].sub);
    }
    CHECK(!bridge_media_more(b, VM_MEDIA_FILE));                    /* 没有下一页 */
    CHECK(md->items[0].att_key && md->items[0].att_key[0] && md->items[0].att_size == 4096);   /* 图片带附件 key，缩略图走图片管线 */
    CHECK(md->items[3].video && md->items[3].att_thumb);            /* 每 4 个里有 1 个视频，带缩略图 key */
    const vm_media *lk = bridge_media(b, VM_MEDIA_LINK), *vc = bridge_media(b, VM_MEDIA_VOICE);
    CHECK(lk->state == VM_LOAD_READY && lk->count == 2 && vc->state == VM_LOAD_READY && vc->count == 2);
    if (lk->count == 2 && vc->count == 2) {
        CHECK_STR(lk->items[0].url, "https://www.67mall.com/pedidos");
        CHECK_STR(lk->items[0].title, "67 Mall · 订单查询");   /* 有预览标题：标题是预览标题，副标题是网址 */
        CHECK_STR(lk->items[0].sub, "https://www.67mall.com/pedidos");
        CHECK_STR(lk->items[0].badge, "6");                      /* 站点名首字母 */
        CHECK_STR(vc->items[0].title, TR(v4InfoVoiceMessage));
        CHECK(vc->items[0].sub && strstr(vc->items[0].sub, "0:12") == vc->items[0].sub);
    }
    bridge_profile_load(b);                                          /* 再打开：成功过的页签不重取 */
    CHECK(fake_core_extra_calls(fk, "media_load") == 4);
    /* 对方上线：PRESENCE → 会话行与资料面板状态更新 */
    fake_core_set_presence(fk, "u-eva", true, 0);
    bridge_sync(b, 0.3);
    CHECK(bridge_current_chat(b)->online);
    /* 换会话：资料与媒体属于原会话，清掉 */
    CHECK(bridge_open_room(b, "g-socios"));
    CHECK(bridge_media(b, VM_MEDIA_FILE)->count == 0 && bridge_profile(b)->username == NULL);
    /* 在线状态文案 */
    cc_presence p;
    char out[96];
    int64_t now = 1763650800000LL;   /* 2026-11-20 15:00Z 附近即可 */
    memset(&p, 0, sizeof p);
    p.online = true;
    bridge_presence_label(&p, now, out, sizeof out);
    CHECK_STR(out, TR(presenceOnline));
    p.online = false;
    p.last_seen_ms = now - 20000;
    bridge_presence_label(&p, now, out, sizeof out);
    CHECK_STR(out, TR(presenceJustNow));
    p.last_seen_ms = now - 59 * 60000;
    bridge_presence_label(&p, now, out, sizeof out);
    TRF(want, presenceMinutesAgo, UI_ARG_INT("count", 59));
    CHECK_STR(out, want);
    p.last_seen_ms = 0;
    p.bucket = CC_LAST_SEEN_WITHIN_WEEK;
    bridge_presence_label(&p, now, out, sizeof out);
    CHECK_STR(out, TR(presenceWithinWeek));
    p.bucket = CC_LAST_SEEN_NONE;
    bridge_presence_label(&p, now, out, sizeof out);
    CHECK_STR(out, "");
    bridge_destroy(b);
    fake_core_destroy(fk);
    ui_i18n_set_lang(lang0);
}

/* 表情回应：不做乐观更新；在途不重复；失败给提示；他端改了照常显示 */
void test_bridge_t031_reactions(void) {
    ui_lang lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ES);
    fake_core *fk = load_t031();
    if (!fk) { CHECK(fk != NULL); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    CHECK(bridge_open_room(b, "g-tienda"));
    bridge_sync(b, 0.01);
    const vm_msg *m = msg_of(b, "t2");
    CHECK(m && m->nreact == 0);                                       /* 历史不带回应（M1） */
    bridge_reactions_want(b, "t2");
    bridge_sync(b, 0.02);
    bridge_sync(b, 0.03);
    m = msg_of(b, "t2");
    CHECK(m && m->nreact == 2 && m->reacts[0].n == 2 && !m->reacts[0].mine && m->reacts[1].mine);
    if (m && m->nreact == 2) CHECK_STR(m->reacts[0].key, "👍");
    const char *const *keys;
    CHECK(bridge_reaction_keys(&keys) == 6);
    CHECK(bridge_can_react(b, m) && !bridge_can_react(b, NULL));
    CHECK(bridge_react(b, "t2", "👍") && bridge_react_busy(b, "t2"));
    CHECK(!bridge_react(b, "t2", "❤️"));                              /* 同一条在途 */
    bridge_sync(b, 0.1);
    m = msg_of(b, "t2");
    CHECK(m->reacts[0].n == 2 && !m->reacts[0].mine);                /* 没有乐观更新 */
    bridge_sync(b, 0.3);
    m = msg_of(b, "t2");
    CHECK(m->reacts[0].n == 3 && m->reacts[0].mine && !bridge_react_busy(b, "t2"));
    bridge_op_result r;
    CHECK(!take_op(b, BRIDGE_OP_REACT, &r));                          /* 成功不报 */
    /* 失败：提示“不能回应”，界面不变 */
    fake_core_fail_extras(fk, 1, CC_FAIL_FORBIDDEN, 403);
    CHECK(bridge_react(b, "t2", "🔥") || bridge_react(b, "t2", keys[5]));
    bridge_sync(b, 0.6);
    CHECK(take_op(b, BRIDGE_OP_REACT, &r) && r.status == BRIDGE_RES_FAILED);
    char text[256];
    CHECK(bridge_op_notice(&r, text, sizeof text));
    CHECK_STR(text, TR(reasonCannotReact));
    CHECK(msg_of(b, "t2")->nreact == 2);
    CHECK(!bridge_react(b, "t2", "no-es-clave"));                    /* 不在 6 个之内：核心拒绝 */
    /* 他端回应 */
    CHECK(fake_core_remote_react(fk, "g-tienda", "t5", "😂", 4));
    bridge_sync(b, 0.7);
    m = msg_of(b, "t5");
    CHECK(m && m->nreact == 1 && m->reacts[0].n == 4 && !m->reacts[0].mine);
    bridge_destroy(b);
    fake_core_destroy(fk);
    ui_i18n_set_lang(lang0);
}

/* 置顶：打开会话加载置顶列表；管理员置顶 / 取消；后置顶的在前；普通成员没有权限，服务端拒绝给专门提示 */
void test_bridge_t031_pins(void) {
    ui_lang lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ES);
    fake_core *fk = load_t031();
    if (!fk) { CHECK(fk != NULL); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    CHECK(bridge_open_room(b, "g-tienda"));
    CHECK(fake_core_extra_calls(fk, "pinned_load") == 1);
    bridge_sync(b, 0.01);
    const vm_pins *pins = bridge_pins(b);
    CHECK(pins->state == VM_LOAD_READY && pins->count == 1);
    if (pins->count == 1) {
        CHECK_STR(pins->items[0].id, "t1");
        CHECK_STR(pins->items[0].sender, "Marta");
        CHECK_STR(pins->items[0].text, "Bienvenidos al grupo de la tienda");
    }
    CHECK(msg_of(b, "t1")->pinned && !msg_of(b, "t3")->pinned);
    bridge_sync(b, 0.3);   /* 角色到了 */
    CHECK(bridge_can_pin(b, msg_of(b, "t3")) && bridge_pin(b, "t3", true));
    CHECK(!bridge_can_pin(b, msg_of(b, "t3")));                      /* 在途 */
    bridge_sync(b, 0.6);
    pins = bridge_pins(b);
    CHECK(pins->count == 2 && msg_of(b, "t3")->pinned);
    if (pins->count == 2) CHECK_STR(pins->items[0].id, "t3");        /* 后置顶的在前 */
    CHECK(bridge_pin(b, "t1", false));
    bridge_sync(b, 0.9);
    pins = bridge_pins(b);
    CHECK(pins->count == 1 && !msg_of(b, "t1")->pinned);
    /* 普通成员：没有权限；强行请求被服务端拒绝时提示“没有权限置顶” */
    CHECK(bridge_open_room(b, "g-socios"));
    bridge_sync(b, 1.0);
    CHECK(!bridge_can_pin(b, msg_of(b, "s2")));
    fake_core_fail_extras(fk, 1, CC_FAIL_FORBIDDEN, 403);
    CHECK(bridge_pin(b, "s2", true));
    bridge_sync(b, 1.3);
    bridge_op_result r;
    char text[256];
    CHECK(take_op(b, BRIDGE_OP_PIN, &r) && r.status == BRIDGE_RES_FAILED && r.on);
    CHECK(bridge_op_notice(&r, text, sizeof text));
    CHECK_STR(text, TR(msgpinForbidden));
    CHECK(bridge_pins(b)->count == 0);
    bridge_destroy(b);
    fake_core_destroy(fk);
    ui_i18n_set_lang(lang0);
}

/* 收藏：状态查询、切换、列表按 has_more 分页，重新打开从头取 */
void test_bridge_t031_favorites(void) {
    ui_lang lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ES);
    fake_core *fk = load_t031();
    if (!fk) { CHECK(fk != NULL); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    CHECK(bridge_open_room(b, "g-tienda"));
    bridge_sync(b, 0.01);
    CHECK(bridge_favorited(b, "t2") == 1 && bridge_favorited(b, "t3") == -1);   /* 列表没取过：不知道 */
    bridge_favorites_open(b);
    bridge_sync(b, 0.02);
    const vm_favs *fv = bridge_favorites(b);
    CHECK(fv->state == VM_LOAD_READY && fv->count == 2 && fv->has_more && fv->total == 3);
    CHECK(bridge_favorited(b, "t3") == 0);
    CHECK(bridge_favorites_more(b));
    bridge_sync(b, 0.03);
    fv = bridge_favorites(b);
    CHECK(fv->count == 3 && !fv->has_more && !bridge_favorites_more(b));
    if (fv->count == 3) CHECK(fv->items[2].room_id && fv->items[2].text && fv->items[2].time_buf[0]);
    CHECK(bridge_can_favorite(b, msg_of(b, "t3")) && bridge_favorite(b, "t3", true));
    CHECK(!bridge_can_favorite(b, msg_of(b, "t3")));                  /* 在途 */
    bridge_sync(b, 0.3);
    CHECK(bridge_favorited(b, "t3") == 1);
    bridge_favorites_open(b);
    bridge_sync(b, 0.31);
    fv = bridge_favorites(b);
    CHECK(fv->count == 2 && fv->total == 4);
    if (fv->count) CHECK_STR(fv->items[0].message_id, "t3");         /* 最近收藏的在前 */
    /* 取消收藏失败：提示 */
    fake_core_fail_extras(fk, 1, CC_FAIL_SERVER, 500);
    CHECK(bridge_favorite(b, "t2", false));
    bridge_sync(b, 0.6);
    bridge_op_result r;
    char text[256];
    CHECK(take_op(b, BRIDGE_OP_FAVORITE, &r) && r.status == BRIDGE_RES_FAILED && !r.on);
    CHECK(bridge_op_notice(&r, text, sizeof text) && text[0]);
    CHECK(bridge_favorited(b, "t2") == 1);
    bridge_destroy(b);
    fake_core_destroy(fk);
    ui_i18n_set_lang(lang0);
}

/* 已读详情：已读名单（近似时间不显示时刻）、群未读 = 成员 − 本人 − 已读（成员晚到时重算）、受限、失败；私聊未读为对方 */
void test_bridge_t031_reads(void) {
    ui_lang lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ES);
    fake_core *fk = load_t031();
    if (!fk) { CHECK(fk != NULL); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    CHECK(bridge_open_room(b, "g-tienda"));
    bridge_sync(b, 0.01);
    CHECK(bridge_can_read_details(b, msg_of(b, "t3")) && !bridge_can_read_details(b, msg_of(b, "t5")));
    CHECK(bridge_read_details(b, "t3"));                              /* 群资料还没到 */
    bridge_sync(b, 0.02);
    const vm_reads *rd = bridge_reads(b);
    CHECK(rd->state == VM_LOAD_READY && !rd->restricted && rd->nreaders == 2 && rd->nunread == 0);
    if (rd->nreaders == 2) {
        CHECK_STR(rd->readers[0].name, "Luis");
        CHECK(!rd->readers[0].approximate && rd->readers[0].time_buf[0]);
        CHECK(rd->readers[1].approximate && !rd->readers[1].time_buf[0]);
    }
    bridge_sync(b, 0.3);                                              /* 成员到了：未读重算 */
    rd = bridge_reads(b);
    CHECK(rd->nunread == 1);
    if (rd->nunread == 1) CHECK_STR(rd->unread[0].name, "Marta");
    CHECK_STR(rd->msg_id, "t3");
    /* 受限 */
    CHECK(bridge_read_details(b, "t4"));
    bridge_sync(b, 0.31);
    rd = bridge_reads(b);
    CHECK(rd->state == VM_LOAD_READY && rd->restricted);
    CHECK_STR(rd->reason, "message_too_old");
    /* 失败 */
    fake_core_fail_extras(fk, 1, CC_FAIL_OFFLINE, 0);
    CHECK(bridge_read_details(b, "t3"));
    bridge_sync(b, 0.32);
    CHECK(bridge_reads(b)->state == VM_LOAD_FAILED);
    /* 私聊：没人读过时未读名单是对方 */
    CHECK(bridge_open_room(b, "u-eva"));
    bridge_sync(b, 0.33);
    CHECK(bridge_read_details(b, "e3"));
    bridge_sync(b, 0.34);
    rd = bridge_reads(b);
    CHECK(rd->state == VM_LOAD_READY && rd->nreaders == 0 && rd->nunread == 1);
    if (rd->nunread == 1) CHECK_STR(rd->unread[0].name, "Eva Ruiz");
    CHECK(!bridge_can_read_details(b, msg_of(b, "e1")));               /* 对方的消息 */
    bridge_destroy(b);
    fake_core_destroy(fk);
    ui_i18n_set_lang(lang0);
}

/* T031 独立复核 H1 / H2：换会话时会话级缓存（置顶、已读详情）退役到下一次 bridge_sync 才释放（本帧页面还拿着指针）；
 * 私聊已读详情的未读行不借用会话列表快照的字符串（快照换代后仍有效）。ASan 下修复前报 heap-use-after-free */
void test_bridge_t031_lifetime(void) {
    ui_lang lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ES);
    fake_core *fk = load_t031();
    if (!fk) { CHECK(fk != NULL); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    CHECK(bridge_open_room(b, "g-tienda"));
    bridge_sync(b, 0.01);
    const vm_pins *pins = bridge_pins(b);
    CHECK(pins->count > 0);
    const char *ptext = pins->count ? pins->items[0].text : NULL;
    char want[256] = "";
    if (ptext) snprintf(want, sizeof want, "%s", ptext);
    CHECK(bridge_read_details(b, "t3"));
    bridge_sync(b, 0.02);
    const vm_reads *rd = bridge_reads(b);
    const char *rname = rd->nreaders ? rd->readers[0].name : NULL;
    CHECK(rname != NULL);
    /* 同一帧里换会话（收藏列表点别的会话的消息）：本帧已拿到的指针到帧末仍可读 */
    CHECK(bridge_open_room(b, "u-eva"));
    if (ptext) CHECK_STR(ptext, want);
    if (rname) CHECK_STR(rname, "Luis");
    bridge_sync(b, 0.03);
    /* 私聊未读行：会话列表快照换代（别的会话来了新消息）后名字仍是自己持有的 */
    CHECK(bridge_read_details(b, "e3"));
    bridge_sync(b, 0.04);
    rd = bridge_reads(b);
    CHECK(rd->nunread == 1);
    CHECK(fake_core_incoming(fk, "g-tienda", "Nuevo pedido"));
    bridge_sync(b, 0.05);
    bridge_sync(b, 0.06);
    rd = bridge_reads(b);
    if (rd->nunread == 1) {
        CHECK_STR(rd->unread[0].name, "Eva Ruiz");
        CHECK(rd->unread[0].id && rd->unread[0].id[0]);
    }
    bridge_destroy(b);
    fake_core_destroy(fk);
    ui_i18n_set_lang(lang0);
}

/* T031 独立复核 M1 / M2 / L1 / L3 / L4：回应惰性加载（去重、节流、换会话清空）；群资料失败后退避重试、换会话复位；
 * 多选撤回与单条同判定；换账号清收藏列表；操作表满时丢掉的在途请求被复位 */
void test_bridge_t031_review(void) {
    ui_lang lang0 = ui_i18n_lang();
    /* 在线状态文案截断落在 UTF-8 字符边界（各语言、各档位、各容量；复核顺带检查） */
    for (int lang = UI_LANG_EN; lang <= UI_LANG_ZH_HANT; lang++) {
        ui_i18n_set_lang((ui_lang)lang);
        for (int k = 0; k < 6; k++) {
            cc_presence pr;
            memset(&pr, 0, sizeof pr);
            if (k == 0) pr.online = true;
            else if (k == 1) pr.last_seen_ms = 1000000 - 1000;
            else pr.bucket = k == 2 ? CC_LAST_SEEN_RECENTLY : k == 3 ? CC_LAST_SEEN_WITHIN_WEEK : k == 4 ? CC_LAST_SEEN_WITHIN_MONTH : CC_LAST_SEEN_LONG_AGO;
            for (size_t cap = 1; cap <= 48; cap++) {
                char out[64];
                bridge_presence_label(&pr, 1000000, out, cap);
                if (!utf8_valid(out) || strlen(out) >= cap) { CHECK(utf8_valid(out) && strlen(out) < cap); break; }
            }
        }
    }
    ui_i18n_set_lang(UI_LANG_ES);
    fake_core *fk = load_t031();
    if (!fk) { CHECK(fk != NULL); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    CHECK(bridge_open_room(b, "g-tienda"));
    bridge_sync(b, 0.01);
    /* M1：同一条只排一次；节流：一次 sync 最多发一条（相邻至少 0.15 秒），同时最多 3 个在途 */
    int calls0 = fake_core_extra_calls(fk, "reactions_load");
    const vm_timeline *tl = bridge_timeline(b);
    int want = 0;
    for (int i = 0; i < tl->count; i++)
        if (tl->msgs[i].id && bridge_can_react(b, &tl->msgs[i])) {
            bridge_reactions_want(b, tl->msgs[i].id);
            bridge_reactions_want(b, tl->msgs[i].id);   /* 重复：不再排 */
            want++;
        }
    CHECK(want >= 3 && bridge_reactions_queued(b) == want);
    bridge_sync(b, 0.02);
    CHECK(fake_core_extra_calls(fk, "reactions_load") == calls0 + 1);
    CHECK(bridge_next_deadline(b) >= 0 && bridge_next_deadline(b) <= 0.15 + 1e-9);   /* 还有排队的：按节流唤醒 */
    bridge_sync(b, 0.05);                                              /* 不到 0.15 秒：不发 */
    CHECK(fake_core_extra_calls(fk, "reactions_load") == calls0 + 1);
    for (int k = 0; k < 40; k++) bridge_sync(b, 0.2 + k * 0.2);
    CHECK(fake_core_extra_calls(fk, "reactions_load") == calls0 + want && bridge_reactions_queued(b) == 0);
    const vm_msg *m = msg_of(b, "t2");
    CHECK(m && m->nreact == 2);
    bridge_reactions_want(b, "t2");                                     /* 本会话取过：不再取 */
    CHECK(bridge_reactions_queued(b) == 0);
    bridge_reactions_load(b, "t2");                                     /* 菜单打开照常取 */
    CHECK(fake_core_extra_calls(fk, "reactions_load") == calls0 + want + 1);
    /* 换会话清空：回来再取 */
    CHECK(bridge_open_room(b, "u-eva"));
    bridge_sync(b, 9.0);
    CHECK(bridge_open_room(b, "g-tienda"));
    bridge_sync(b, 9.1);
    bridge_reactions_want(b, "t2");
    CHECK(bridge_reactions_queued(b) == 1);
    bridge_destroy(b);
    fake_core_destroy(fk);

    /* M2：群资料加载失败 → 退避（2 秒起翻倍）期内不再加载、到点再试；去私聊再回来（换会话）立即重新加载 */
    fk = load_t031();
    if (!fk) { CHECK(fk != NULL); ui_i18n_set_lang(lang0); return; }
    fake_core_source(fk, &src);
    b = bridge_create(&src);
    fake_core_set_op_delay(fk, 0.1);
    fake_core_fail_group(fk, 2);
    bridge_sync(b, 0);
    CHECK(bridge_open_room(b, "g-tienda"));                            /* 群资料延迟加载：打开即请求 */
    int g0 = fake_core_extra_calls(fk, "group_load");
    CHECK(g0 >= 1);
    bridge_sync(b, 0.2);                                               /* 失败 */
    CHECK(bridge_group_role(b, NULL) == BRIDGE_ROLE_UNKNOWN);
    bridge_group_ensure(b);
    CHECK(fake_core_extra_calls(fk, "group_load") == g0);              /* 退避期内 */
    bridge_sync(b, 2.3);
    bridge_group_ensure(b);
    CHECK(fake_core_extra_calls(fk, "group_load") == g0 + 1);          /* 到点重试 */
    bridge_sync(b, 2.5);                                               /* 又失败：退避翻倍到 4 秒 */
    bridge_sync(b, 4.6);
    bridge_group_ensure(b);
    CHECK(fake_core_extra_calls(fk, "group_load") == g0 + 1);
    CHECK(bridge_open_room(b, "u-eva"));
    bridge_sync(b, 4.7);
    CHECK(bridge_open_room(b, "g-tienda"));                            /* 换会话复位：立即重新加载 */
    CHECK(fake_core_extra_calls(fk, "group_load") == g0 + 2);
    bridge_sync(b, 4.9);
    CHECK(bridge_group_role(b, NULL) == BRIDGE_ROLE_ADMIN);
    /* L1：群主未知时，多选撤回与单条同判定（按发送者成员角色补判）：普通成员的可撤回，群主的不可 */
    bridge_sel_begin(b, "t5");
    bool can_r = false, can_h = false;
    bridge_sel_actions(b, &can_r, &can_h);
    CHECK(can_r && can_h);
    CHECK(bridge_sel_toggle(b, "t1"));
    bridge_sel_actions(b, &can_r, &can_h);
    CHECK(!can_r && can_h);
    bridge_sel_end(b);
    /* L3：换账号清掉收藏列表 */
    bridge_favorites_open(b);
    bridge_sync(b, 5.0);
    CHECK(bridge_favorites(b)->count > 0);
    bridge_close_room(b);
    bridge_account_reset(b);
    CHECK(bridge_favorites(b)->count == 0 && bridge_favorites(b)->state == VM_LOAD_NONE);
    bridge_destroy(b);
    fake_core_destroy(fk);

    /* L4：操作表满（32）时被挤掉的群资料加载：在途状态一并复位，之后还能再加载（修复前 grp.req 永不清零） */
    fk = load_t031();
    if (!fk) { CHECK(fk != NULL); ui_i18n_set_lang(lang0); return; }
    fake_core_source(fk, &src);
    b = bridge_create(&src);
    fake_core_set_op_delay(fk, 5);
    bridge_sync(b, 0);
    CHECK(bridge_open_room(b, "g-tienda"));                            /* 群资料加载在途（5 秒后才完成） */
    g0 = fake_core_extra_calls(fk, "group_load");
    for (int i = 0; i < 40; i++) bridge_read_details(b, "t3");         /* 不 sync：结果都没取，挤满操作表 */
    bridge_group_ensure(b);
    CHECK(fake_core_extra_calls(fk, "group_load") == g0 + 1);
    bridge_destroy(b);
    fake_core_destroy(fk);
    ui_i18n_set_lang(lang0);
}

/* 跳转：在窗口里直接成功（不请求核心）；不存在给“消息已不可用” */
void test_bridge_t031_jump(void) {
    ui_lang lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ES);
    fake_core *fk = load_t031();
    if (!fk) { CHECK(fk != NULL); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    CHECK(bridge_open_room(b, "g-tienda"));
    bridge_sync(b, 0.01);
    CHECK(bridge_jump(b, "t1") && fake_core_extra_calls(fk, "jump") == 0);
    CHECK(bridge_jump(b, "t-borrado") && fake_core_extra_calls(fk, "jump") == 1);
    bridge_sync(b, 0.02);
    bridge_op_result r;
    char text[256];
    CHECK(take_op(b, BRIDGE_OP_JUMP, &r) && r.status == BRIDGE_RES_FAILED && r.fail == CC_FAIL_NOT_FOUND);
    CHECK(bridge_op_notice(&r, text, sizeof text));
    CHECK_STR(text, TR(msgpinJumpUnavailable));
    CHECK(!bridge_jump(b, NULL));
    bridge_destroy(b);
    fake_core_destroy(fk);
    ui_i18n_set_lang(lang0);
}

/* ---------------------------------------------------------------- 022 T030：引用回复与转发 */

/* 引用：可引用的判定（服务端消息、对方未注销）；发送带 quoted_message_id；气泡引用块的 id 与“原消息已删除”占位 */
void test_bridge_t030_quote(void) {
    ui_lang lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ES);
    fake_core *fk = load_demo();
    if (!fk) { CHECK(fk != NULL); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    CHECK(bridge_open_room(b, "u-ana"));
    bridge_sync(b, 0.01);
    CHECK(bridge_can_quote(b, msg_of(b, "5")));
    CHECK(bridge_can_quote(b, msg_of(b, "4")));           /* 图片也能引用 */
    CHECK(!bridge_can_quote(b, msg_of(b, "52")));         /* 已撤回 */
    CHECK(!bridge_can_quote(b, msg_of(b, "53")));         /* 发送失败的待发行 */
    CHECK(!bridge_can_quote(b, NULL));
    /* 夹具里引用了“4”的消息：引用块带被引用的 id，可跳 */
    const vm_msg *q6 = msg_of(b, "6");
    CHECK(q6 && q6->has_quote && q6->quote_id && strcmp(q6->quote_id, "4") == 0 && !q6->quote_deleted);
    /* 发送引用回复 */
    int n0 = fake_core_msg_count(fk, "u-ana");
    CHECK(bridge_send_quoted(b, "Claro que sí", "5"));
    CHECK(fake_core_quote_calls(fk) == 1 && fake_core_msg_count(fk, "u-ana") == n0 + 1);
    const char *last = fake_core_last_msg_id(fk, "u-ana"), *fid = NULL, *qid = NULL;
    CHECK(last && fake_core_msg_forward(fk, "u-ana", last, &fid, &qid) && !fid && qid && strcmp(qid, "5") == 0);
    bridge_sync(b, 0.02);
    CHECK(bridge_timeline_tail_mine(b));   /* 自己发的贴底（同 bridge_send_text） */
    const vm_msg *mq = last ? msg_of(b, last) : NULL;
    CHECK(mq && mq->has_quote && mq->quote_id && strcmp(mq->quote_id, "5") == 0 && !mq->quote_me && !mq->quote_deleted);
    CHECK(mq && strcmp(mq->quote_text, "¡Qué rápido! Gracias") == 0);
    /* 原消息被撤回：引用块变成占位、不可跳 */
    CHECK(fake_core_remote_delete(fk, "u-ana", "5", 1));
    bridge_sync(b, 0.03);
    mq = last ? msg_of(b, last) : NULL;
    CHECK(mq && mq->has_quote && mq->quote_deleted);
    CHECK(mq && strcmp(mq->quote_text, TR(msgactQuoteDeleted)) == 0);
    /* 被引用的已不在：同真实核心照常受理，服务端异步 400 失败（42201）；提示带服务端原因（独立复核 低5） */
    CHECK(bridge_send_quoted(b, "otra", "5"));
    bridge_op_result qr;
    char qtext[512], qwant[512];
    CHECK(!take_op(b, BRIDGE_OP_QUOTE, &qr));
    bridge_sync(b, 1.0);
    CHECK(take_op(b, BRIDGE_OP_QUOTE, &qr) && qr.status == BRIDGE_RES_FAILED && !qr.uncertain && qr.fail == CC_FAIL_UNKNOWN &&
          qr.http_status == 400 && qr.code == 42201 && strcmp(qr.server_message, "引用的消息已被删除") == 0 && strcmp(qr.room, "u-ana") == 0);
    CHECK(bridge_op_notice(&qr, qtext, sizeof qtext));
    TRF(qwant, outgoingPostFailed, UI_ARG_STR("reason", "引用的消息已被删除"));
    CHECK_STR(qtext, qwant);
    /* 成功的引用不出结果 */
    CHECK(bridge_send_quoted(b, "otra más", "4"));
    bridge_sync(b, 2.0);
    CHECK(!take_op(b, BRIDGE_OP_QUOTE, &qr));
    /* 没有引用 id：同普通发送（不走 send_quoted） */
    CHECK(bridge_send_quoted(b, "sin cita", NULL) && fake_core_quote_calls(fk) == 3);
    CHECK(bridge_send_quoted(b, "sin cita 2", "") && fake_core_quote_calls(fk) == 3);
    /* 退出中不发 */
    bridge_set_blocked(b, true);
    CHECK(!bridge_send_quoted(b, "x", "4"));
    bridge_set_blocked(b, false);
    /* 对方已注销：不能引用 */
    CHECK(bridge_open_room(b, "u-jorge"));
    bridge_sync(b, 2.04);
    const vm_timeline *tl = bridge_timeline(b);
    bool any = false;
    for (int i = 0; i < tl->count; i++) any |= bridge_can_quote(b, &tl->msgs[i]);
    CHECK(tl->count > 0 && !any);
    bridge_destroy(b);
    fake_core_destroy(fk);
    ui_i18n_set_lang(lang0);
}

/* 按 0.1 秒步进推进（转发按目标串行：每次 sync 才提交下一条） */
static double fwd_run(bridge *b, double t, double until) {
    for (; t < until; t += 0.1) bridge_sync(b, t);
    bridge_sync(b, until);
    return until;
}

static bridge *fwd_setup(fake_core **out) {
    fake_core *fk = load_demo();
    *out = fk;
    if (!fk) return NULL;
    static bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    bridge_open_room(b, "u-ana");
    bridge_sync(b, 0.01);
    return b;
}

/* 转发：可转发判定、目标规则、搜索；批量转发按目标汇总（全部成功 / 部分失败 / 不确定），附言在转发之后发 */
void test_bridge_t030_forward(void) {
    ui_lang lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ES);
    fake_core *fk;
    bridge *b = fwd_setup(&fk);
    if (!b) { CHECK(b != NULL); return; }
    /* 可转发 */
    CHECK(bridge_can_forward(b, msg_of(b, "5")));
    CHECK(bridge_can_forward(b, msg_of(b, "4")));
    CHECK(!bridge_can_forward(b, msg_of(b, "52")));   /* 已撤回 */
    CHECK(!bridge_can_forward(b, msg_of(b, "53")));   /* 发送失败 */
    vm_msg enc = *msg_of(b, "5");
    enc.encrypted = true;
    CHECK(!bridge_can_forward(b, &enc));              /* 加密 */
    vm_msg poll = *msg_of(b, "5");
    poll.kind = VM_K_POLL;
    CHECK(!bridge_can_forward(b, &poll));             /* 投票 */
    /* 目标 */
    CHECK(!bridge_forward_target_ok(b, bridge_find_chat(b, "u-ana"), "u-ana"));   /* 来源会话 */
    CHECK(!bridge_forward_target_ok(b, bridge_find_chat(b, "u-jorge"), "u-ana")); /* 对方已注销 */
    CHECK(bridge_forward_target_ok(b, bridge_find_chat(b, "saved"), "u-ana"));    /* 收藏夹可以 */
    CHECK(!bridge_forward_target_ok(b, NULL, "u-ana"));
    /* 搜索：名称或备注，ASCII 不区分大小写，首尾空白忽略 */
    const vm_chat *g = bridge_find_chat(b, "g67"), *ana = bridge_find_chat(b, "u-ana");
    CHECK(bridge_chat_match(g, "grupo") && bridge_chat_match(g, "  MALL ") && bridge_chat_match(g, "") && bridge_chat_match(g, NULL));
    CHECK(!bridge_chat_match(g, "xyz") && bridge_chat_match(ana, "vip") && !bridge_chat_match(NULL, "a"));
    /* 参数不合法：一个都不发 */
    const char *ids[2] = { "4", "5" };
    const char *t_dup[2] = { "g67", "g67" }, *t_jorge[1] = { "u-jorge" }, *t_self[1] = { "u-ana" };
    const char *bad_ids[1] = { "local-9" };
    const char *t2[2] = { "g67", "saved" }, *t1[1] = { "g67" };
    CHECK(!bridge_forward(b, ids, 2, t_dup, 2, NULL));
    CHECK(!bridge_forward(b, ids, 2, t_jorge, 1, NULL));
    CHECK(!bridge_forward(b, ids, 2, t_self, 1, NULL));
    CHECK(!bridge_forward(b, bad_ids, 1, t1, 1, NULL));
    CHECK(!bridge_forward(b, ids, 0, t1, 1, NULL));
    CHECK(!bridge_forward(b, ids, 2, t1, 0, NULL));
    CHECK(!bridge_forward(b, ids, 2, t1, BRIDGE_FWD_TARGETS_MAX + 1, NULL));
    const char *many[BRIDGE_FWD_MSGS_MAX + 1];
    for (int i = 0; i <= BRIDGE_FWD_MSGS_MAX; i++) many[i] = "5";
    CHECK(!bridge_forward(b, many, BRIDGE_FWD_MSGS_MAX + 1, t1, 1, NULL));   /* 超过 100 条 */
    bridge_set_blocked(b, true);
    CHECK(!bridge_forward(b, ids, 2, t1, 1, NULL));
    bridge_set_blocked(b, false);
    CHECK(fake_core_forward_calls(fk) == 0);

    /* 两个目标、两条消息、附言：每个目标串行 转发、转发、附言（上一条有结果才提交下一条，同 iOS MessageForwardController.submit） */
    int g0 = fake_core_msg_count(fk, "g67"), s0 = fake_core_msg_count(fk, "saved"), x0 = fake_core_text_calls(fk);
    CHECK(bridge_forward(b, ids, 2, t2, 2, "  ¿Les interesa?  "));
    CHECK(fake_core_forward_calls(fk) == 2 && bridge_forward_pending(b) == 1);   /* 每个目标先只提交第一条 */
    CHECK(fake_core_msg_count(fk, "g67") == g0 + 1 && fake_core_msg_count(fk, "saved") == s0 + 1);
    bridge_op_result r;
    char text[512], want[512];
    double t = fwd_run(b, 0.0, 0.5);
    CHECK(!take_op(b, BRIDGE_OP_FORWARD, &r));   /* 还没发完 */
    t = fwd_run(b, t, 3.0);
    CHECK(fake_core_forward_calls(fk) == 4 && fake_core_text_calls(fk) == x0 + 2);
    CHECK(fake_core_msg_count(fk, "g67") == g0 + 3 && fake_core_msg_count(fk, "saved") == s0 + 3);
    CHECK(take_op(b, BRIDGE_OP_FORWARD, &r) && r.status == BRIDGE_RES_OK && r.total == 2 && r.done == 2 && !r.uncertain);
    CHECK(strcmp(r.room, "g67") == 0);
    CHECK(bridge_op_notice(&r, text, sizeof text));
    TRF(want, v4FwdDoneMany, UI_ARG_INT("count", 2));
    CHECK_STR(text, want);
    CHECK(bridge_forward_pending(b) == 0);
    /* 目标会话里：转发来的带来源，附言是最后一条普通消息 */
    CHECK(bridge_open_room(b, "g67"));
    bridge_sync(b, t += 0.01);
    const vm_timeline *tl = bridge_timeline(b);
    CHECK(tl->count >= 3);
    if (tl->count >= 3) {
        const vm_msg *a = &tl->msgs[tl->count - 3], *im = &tl->msgs[tl->count - 2], *note = &tl->msgs[tl->count - 1];
        CHECK(a->forwarded && a->fwd_from && strcmp(a->fwd_from, "Chen 运营") == 0 && a->me && a->kind == VM_K_IMAGE);
        CHECK(im->forwarded && im->fwd_from && strcmp(im->fwd_from, "Ana López") == 0 && im->kind == VM_K_TEXT);
        CHECK(!note->forwarded && strcmp(note->text, "¿Les interesa?") == 0);
    }
    /* 单个目标、一条：成功提示“已转发”；结果不随换会话作废 */
    CHECK(bridge_open_room(b, "u-ana"));
    bridge_sync(b, t += 0.01);
    CHECK(bridge_forward(b, ids + 1, 1, t1, 1, ""));
    CHECK(bridge_open_room(b, "g67"));
    t = fwd_run(b, t, t + 1.0);
    CHECK(take_op(b, BRIDGE_OP_FORWARD, &r) && r.status == BRIDGE_RES_OK && r.total == 1 && r.done == 1);
    CHECK(bridge_op_notice(&r, text, sizeof text));
    CHECK_STR(text, TR(msgactForwardDone));

    /* 部分失败：第一个目标 403 → “已转发 1/2，其余失败：当前无法转发这条消息” */
    CHECK(bridge_open_room(b, "u-ana"));
    bridge_sync(b, t += 0.01);
    fake_core_fail_forward(fk, 1, CC_FAIL_FORBIDDEN, 403);
    CHECK(bridge_forward(b, ids + 1, 1, t2, 2, NULL));
    t = fwd_run(b, t, t + 1.0);
    CHECK(take_op(b, BRIDGE_OP_FORWARD, &r) && r.status == BRIDGE_RES_PARTIAL && r.total == 2 && r.done == 1 && !r.uncertain &&
          r.fail == CC_FAIL_FORBIDDEN);
    CHECK(bridge_op_notice(&r, text, sizeof text));
    TRF(want, msgactForwardPartial, UI_ARG_INT("done", 1), UI_ARG_INT("total", 2), UI_ARG_STR("reason", TR(reasonCannotForward)));
    CHECK_STR(text, want);

    /* 单个目标确定失败：只给原因 */
    fake_core_fail_forward(fk, 1, CC_FAIL_FORBIDDEN, 403);
    CHECK(bridge_forward(b, ids + 1, 1, t1, 1, NULL));
    t = fwd_run(b, t, t + 1.0);
    CHECK(take_op(b, BRIDGE_OP_FORWARD, &r) && r.status == BRIDGE_RES_FAILED && r.done == 0);
    CHECK(bridge_op_notice(&r, text, sizeof text));
    CHECK_STR(text, TR(reasonCannotForward));

    /* 超时：不确定（可能已发出），“已转发 0/1，其中一条结果不确定” */
    fake_core_fail_forward(fk, 1, CC_FAIL_TIMEOUT, 0);
    CHECK(bridge_forward(b, ids + 1, 1, t1, 1, NULL));
    t = fwd_run(b, t, t + 1.0);
    CHECK(take_op(b, BRIDGE_OP_FORWARD, &r) && r.status == BRIDGE_RES_FAILED && r.uncertain && r.done == 0 && r.total == 1);
    CHECK(bridge_op_notice(&r, text, sizeof text));
    TRF(want, msgactForwardUncertain, UI_ARG_INT("done", 0), UI_ARG_INT("total", 1));
    CHECK_STR(text, want);
    /* 5xx 也是不确定 */
    fake_core_fail_forward(fk, 1, CC_FAIL_SERVER, 503);
    CHECK(bridge_forward(b, ids + 1, 1, t2, 2, NULL));
    t = fwd_run(b, t, t + 1.0);
    CHECK(take_op(b, BRIDGE_OP_FORWARD, &r) && r.status == BRIDGE_RES_PARTIAL && r.uncertain && r.done == 1);
    /* 只有被取消的：结果 CANCELLED，不提示 */
    fake_core_fail_forward(fk, 1, CC_FAIL_CANCELLED, 0);
    CHECK(bridge_forward(b, ids + 1, 1, t1, 1, NULL));
    t = fwd_run(b, t, t + 1.0);
    CHECK(take_op(b, BRIDGE_OP_FORWARD, &r) && r.status == BRIDGE_RES_CANCELLED && r.done == 0 && !r.uncertain);
    CHECK(!bridge_op_notice(&r, text, sizeof text));
    /* 核心一个都没受理（来源不存在）：不算提交 */
    const char *gone[1] = { "no-such-msg" };
    CHECK(!bridge_forward(b, gone, 1, t1, 1, NULL) && bridge_forward_pending(b) == 0);
    /* 正在删除的会话不能做目标 */
    const char *t_mig[1] = { "u-miguel" };
    CHECK(bridge_forward_target_ok(b, bridge_find_chat(b, "u-miguel"), "u-ana"));
    CHECK(bridge_chat_delete(b, "u-miguel", false, false));
    CHECK(!bridge_forward_target_ok(b, bridge_find_chat(b, "u-miguel"), "u-ana") && !bridge_forward(b, ids + 1, 1, t_mig, 1, NULL));

    /* 同时在途最多 4 批；换账号丢掉在途的批次（不再提示） */
    for (int i = 0; i < 4; i++) CHECK(bridge_forward(b, ids + 1, 1, t1, 1, NULL));
    CHECK(!bridge_forward(b, ids + 1, 1, t1, 1, NULL) && bridge_forward_pending(b) == 4);
    bridge_account_reset(b);
    CHECK(bridge_forward_pending(b) == 0);
    t = fwd_run(b, t, t + 1.0);
    CHECK(!take_op(b, BRIDGE_OP_FORWARD, &r));
    bridge_destroy(b);
    fake_core_destroy(fk);
    ui_i18n_set_lang(lang0);
}

/* 独立复核：按目标串行，一条失败就停止该目标剩下的转发与附言（中1）；只有 Unicode 空白的附言（中2）；
 * 会话层已送出后取消归为不确定、部分成功加部分取消提示成功部分（低3） */
void test_bridge_t030_forward_review(void) {
    ui_lang lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ES);
    fake_core *fk;
    bridge *b = fwd_setup(&fk);
    if (!b) { CHECK(b != NULL); return; }
    const char *ids[2] = { "4", "5" };
    const char *t2[2] = { "g67", "saved" }, *t1[1] = { "g67" };
    bridge_op_result r;
    char text[512], want[512];
    double t = 0.01;

    /* 中1：g67 的第一条转发失败 → g67 不再发第二条、也收不到附言；saved 照常三条 */
    int g0 = fake_core_msg_count(fk, "g67"), s0 = fake_core_msg_count(fk, "saved"), f0 = fake_core_forward_calls(fk), x0 = fake_core_text_calls(fk);
    fake_core_fail_forward(fk, 1, CC_FAIL_FORBIDDEN, 403);
    CHECK(bridge_forward(b, ids, 2, t2, 2, "nota"));
    t = fwd_run(b, t, t + 3.0);
    CHECK(take_op(b, BRIDGE_OP_FORWARD, &r) && r.status == BRIDGE_RES_PARTIAL && r.done == 1 && r.total == 2 && r.fail == CC_FAIL_FORBIDDEN);
    CHECK(fake_core_forward_calls(fk) == f0 + 3 && fake_core_text_calls(fk) == x0 + 1);
    CHECK(fake_core_msg_count(fk, "g67") == g0 + 1 && fake_core_msg_count(fk, "saved") == s0 + 3);
    const char *lg = fake_core_last_msg_id(fk, "g67"), *fid = NULL, *qid = NULL;
    CHECK(lg && fake_core_msg_forward(fk, "g67", lg, &fid, &qid) && fid && strcmp(fid, "4") == 0);   /* g67 最后一条是失败的那条转发 */

    /* 中1：附言失败 → 该目标算失败（只有一个目标：只给原因） */
    f0 = fake_core_forward_calls(fk);
    fake_core_fail_text(fk, 1, CC_FAIL_FORBIDDEN, 403);
    CHECK(bridge_forward(b, ids + 1, 1, t1, 1, "nota 2"));
    t = fwd_run(b, t, t + 2.0);
    CHECK(take_op(b, BRIDGE_OP_FORWARD, &r) && r.status == BRIDGE_RES_FAILED && r.done == 0 && r.total == 1 && r.fail == CC_FAIL_FORBIDDEN);
    CHECK(fake_core_forward_calls(fk) == f0 + 1);
    /* 附言失败只影响它自己的目标：两个目标，第一个附言失败 → 1/2 */
    fake_core_fail_text(fk, 1, CC_FAIL_FORBIDDEN, 403);
    CHECK(bridge_forward(b, ids + 1, 1, t2, 2, "nota 3"));
    t = fwd_run(b, t, t + 2.0);
    CHECK(take_op(b, BRIDGE_OP_FORWARD, &r) && r.status == BRIDGE_RES_PARTIAL && r.done == 1 && r.total == 2);

    /* 中2：附言只有 U+3000 / NBSP：不发附言，转发照常成功 */
    x0 = fake_core_text_calls(fk);
    CHECK(bridge_forward(b, ids + 1, 1, t1, 1, "\xE3\x80\x80\xC2\xA0 \xE3\x80\x80"));
    t = fwd_run(b, t, t + 2.0);
    CHECK(take_op(b, BRIDGE_OP_FORWARD, &r) && r.status == BRIDGE_RES_OK && r.done == 1);
    CHECK(fake_core_text_calls(fk) == x0);
    /* 首尾 Unicode 空白去掉后照常发 */
    CHECK(bridge_forward(b, ids + 1, 1, t1, 1, "\xE3\x80\x80hola\xC2\xA0"));
    t = fwd_run(b, t, t + 2.0);
    CHECK(take_op(b, BRIDGE_OP_FORWARD, &r) && r.status == BRIDGE_RES_OK && fake_core_text_calls(fk) == x0 + 1);
    const char *ln = fake_core_last_msg_id(fk, "g67"), *ntext = NULL;
    bool ned = false;
    CHECK(ln && fake_core_msg_text(fk, "g67", ln, &ntext, &ned) && ntext && strcmp(ntext, "hola") == 0);

    /* 低3：会话层已送出后被取消（先有不确定状态）→ 归为不确定，不是取消 */
    fake_core_fail_forward(fk, 1, CC_FAIL_CANCELLED, -1);
    CHECK(bridge_forward(b, ids + 1, 1, t1, 1, NULL));
    t = fwd_run(b, t, t + 1.0);
    CHECK(take_op(b, BRIDGE_OP_FORWARD, &r) && r.status == BRIDGE_RES_FAILED && r.uncertain && r.done == 0);
    CHECK(bridge_op_notice(&r, text, sizeof text));
    TRF(want, msgactForwardUncertain, UI_ARG_INT("done", 0), UI_ARG_INT("total", 1));
    CHECK_STR(text, want);
    /* 低3：一个成功一个被取消 → 提示成功的那部分 */
    fake_core_fail_forward(fk, 1, CC_FAIL_CANCELLED, 0);
    CHECK(bridge_forward(b, ids + 1, 1, t2, 2, NULL));
    t = fwd_run(b, t, t + 1.0);
    CHECK(take_op(b, BRIDGE_OP_FORWARD, &r) && r.status == BRIDGE_RES_PARTIAL && r.done == 1 && !r.uncertain && r.fail == CC_FAIL_CANCELLED);
    CHECK(bridge_op_notice(&r, text, sizeof text));
    CHECK_STR(text, TR(msgactForwardDone));
    bridge_destroy(b);
    fake_core_destroy(fk);
    ui_i18n_set_lang(lang0);
}

/* 独立复核 低2（E2EE 运行时隐藏转发入口）、低4（目标搜索的 Unicode 折叠与空白） */
void test_bridge_t030_forward_review2(void) {
    fake_core *fk;
    bridge *b = fwd_setup(&fk);
    if (!b) { CHECK(b != NULL); return; }
    CHECK(bridge_can_forward(b, msg_of(b, "5")) && !bridge_e2ee_active(b));
    bridge_sel_begin(b, "5");
    CHECK(bridge_sel_can_forward(b));
    fake_core_set_e2ee(fk, true);
    bridge_sync(b, 0.02);
    CHECK(bridge_e2ee_active(b) && !bridge_can_forward(b, msg_of(b, "5")) && !bridge_sel_can_forward(b));
    CHECK(bridge_can_quote(b, msg_of(b, "5")));   /* 引用不受影响 */
    fake_core_set_e2ee(fk, false);
    bridge_sync(b, 0.03);
    CHECK(bridge_can_forward(b, msg_of(b, "5")));
    bridge_sel_end(b);
    /* 低4：拉丁扩展、希腊、西里尔大小写折叠；查询词首尾 Unicode 空白 */
    const vm_chat *ana = bridge_find_chat(b, "u-ana");   /* 名称 Ana López */
    CHECK(bridge_chat_match(ana, "LÓPEZ") && bridge_chat_match(ana, "lópez") && bridge_chat_match(ana, "\xE3\x80\x80" "ana\xC2\xA0"));
    CHECK(!bridge_chat_match(ana, "lopez"));   /* 不去重音（只折叠大小写） */
    CHECK(bridge_chat_match(ana, "\xE3\x80\x80\xC2\xA0"));   /* 只有空白：同空查询 */
    vm_chat c;
    memset(&c, 0, sizeof c);
    c.id = "x";
    c.name = "Ωμέγα Борис Łukasz Ÿves";
    CHECK(bridge_chat_match(&c, "ΩΜΈΓΑ") && bridge_chat_match(&c, "БОРИС") && bridge_chat_match(&c, "łUKASZ") && bridge_chat_match(&c, "ÿVES"));
    CHECK(!bridge_chat_match(&c, "omega"));
    CHECK(bridge_fold_cp(0xC1) == 0xE1 && bridge_fold_cp(0xD7) == 0xD7 && bridge_fold_cp(0x3A3) == 0x3C3 && bridge_fold_cp(0x3C2) == 0x3C3);
    CHECK(bridge_fold_cp(0x401) == 0x451 && bridge_fold_cp(0x416) == 0x436 && bridge_fold_cp(0x141) == 0x142 && bridge_fold_cp(0x142) == 0x142);
    CHECK(bridge_fold_cp(0x100) == 0x101 && bridge_fold_cp(0x17D) == 0x17E && bridge_fold_cp(0x178) == 0xFF && bridge_fold_cp(0x388) == 0x3AD);
    CHECK(bridge_fold_cp(0x38E) == 0x3CD && bridge_fold_cp(0x386) == 0x3AC && bridge_fold_cp(0x38C) == 0x3CC && bridge_fold_cp(0x14A) == 0x14B);
    CHECK(bridge_fold_cp(0x3A2) == 0x3A2 && bridge_fold_cp('a') == 'a' && bridge_fold_cp(0x4E2D) == 0x4E2D);
    /* 公共空白裁剪（与核心同一集合） */
    int a, e;
    const char *s = "\xC2\xA0\xE3\x80\x80 x y\t\xE2\x80\x83";
    bridge_utf8_trim(s, (int)strlen(s), &a, &e);
    CHECK(e - a == 3 && strncmp(s + a, "x y", 3) == 0);
    bridge_utf8_trim("\xE3\x80\x80", 3, &a, &e);
    CHECK(e <= a);
    bridge_destroy(b);
    fake_core_destroy(fk);
}

/* 多选转发：所选按时间线顺序；撤回在途的不能转发（与菜单同），撤回完成后从所选里去掉 */
void test_bridge_t030_forward_sel(void) {
    fake_core *fk;
    bridge *b = fwd_setup(&fk);
    if (!b) { CHECK(b != NULL); return; }
    CHECK(!bridge_sel_can_forward(b));   /* 没在多选 */
    bridge_sel_begin(b, "5");
    CHECK(bridge_sel_toggle(b, "4"));
    CHECK(bridge_sel_can_forward(b));
    const char *ids[8];
    int n = bridge_sel_ids(b, ids, 8);
    CHECK(n == 2 && strcmp(ids[0], "4") == 0 && strcmp(ids[1], "5") == 0);   /* 时间线顺序 */
    CHECK(bridge_sel_ids(b, ids, 1) == 1);
    const char *rid = "4";   /* 本人的图片 */
    CHECK(bridge_recall(b, &rid, 1));
    CHECK(!bridge_can_forward(b, msg_of(b, "4")) && !bridge_sel_can_forward(b));
    bridge_sync(b, 1.0);   /* 撤回完成：4 变占位，从多选里去掉 */
    CHECK(bridge_sel_can_forward(b) && bridge_sel_count(b) == 1);
    bridge_sel_end(b);
    CHECK(!bridge_sel_can_forward(b));
    /* 独立复核 低1：所选不在窗口里的按 id 照常转发（排在窗口里的后面）；全都不在窗口里也能转发 */
    bridge_sel_begin(b, "5");
    CHECK(bridge_sel_toggle(b, "6"));
    CHECK(fake_core_window_after(fk, "u-ana", "5"));   /* 窗口从 5 之后开始 */
    bridge_sync(b, 1.1);
    CHECK(!msg_of(b, "5") && msg_of(b, "6"));
    CHECK(bridge_sel_count(b) == 1 && bridge_sel_total(b) == 2 && bridge_sel_can_forward(b));
    const char *all[8];
    n = bridge_sel_ids_all(b, all, 8);
    CHECK(n == 2 && strcmp(all[0], "6") == 0 && strcmp(all[1], "5") == 0);
    CHECK(bridge_sel_ids_all(b, all, 1) == 1 && bridge_sel_ids(b, all, 8) == 1);
    const char *t1[1] = { "g67" };
    int f0 = fake_core_forward_calls(fk);
    n = bridge_sel_ids_all(b, all, 8);
    CHECK(bridge_forward(b, all, n, t1, 1, NULL) && fake_core_forward_calls(fk) == f0 + 1);
    CHECK(fake_core_window_after(fk, "u-ana", "6"));
    bridge_sync(b, 1.2);
    CHECK(bridge_sel_count(b) == 0 && bridge_sel_total(b) == 2 && bridge_sel_can_forward(b));
    bridge_sel_end(b);
    CHECK(bridge_sel_total(b) == 0);
    bridge_destroy(b);
    fake_core_destroy(fk);
}

/* ---------------------------------------------------------------- 022 T032：附件上传与下载 */

static void img_path(const char *name, char *out, size_t cap) {
    char dir[1024] = ".";
    chatly_exe_dir(dir, sizeof dir);
    snprintf(out, cap, "%s/fixtures/images/%s", dir, name);
}
/* 正文 + 附件的混合消息（L3 实测：服务端 message_type 为 text，content 为 parts 摘要）：按附件定类型，正文取文字段；
 * 只有附件、content 只是占位时正文为空；纯文字照旧 */
void test_bridge_t032_mixed(void) {
    static const char js[] =
        "{\"format\":1,\"self\":{\"id\":\"me\",\"name\":\"Chen\"},\"today\":\"2026-11-20T15:00:00Z\",\"chats\":[{\"chat\":{"
        "\"room_id\":\"g-x\",\"room_type\":\"group\",\"name\":\"Grupo\"},\"messages\":["
        "{\"message\":{\"id\":\"x1\",\"room_id\":\"g-x\",\"sender_id\":\"me\",\"message_type\":\"text\",\"content\":\"t032 fotos [图片] [图片]\","
        "\"created_at\":\"2026-11-20T14:00:00Z\",\"parts\":[{\"part_type\":\"text\",\"text\":\"t032 fotos\"},"
        "{\"part_type\":\"image\",\"attachment\":{\"key\":\"k1\",\"name\":\"a.png\",\"mime\":\"image/png\"}},"
        "{\"part_type\":\"image\",\"attachment\":{\"key\":\"k2\",\"name\":\"b.png\",\"mime\":\"image/png\"}}]}},"
        "{\"message\":{\"id\":\"x2\",\"room_id\":\"g-x\",\"sender_id\":\"me\",\"message_type\":\"text\",\"content\":\"[图片] [文件]\","
        "\"created_at\":\"2026-11-20T14:01:00Z\",\"parts\":[{\"part_type\":\"image\",\"attachment\":{\"key\":\"k3\",\"name\":\"c.png\"}},"
        "{\"part_type\":\"file\",\"attachment\":{\"key\":\"k4\",\"name\":\"d.pdf\"}}]}},"
        "{\"message\":{\"id\":\"x3\",\"room_id\":\"g-x\",\"sender_id\":\"me\",\"message_type\":\"image\",\"content\":\"Pie de foto\","
        "\"created_at\":\"2026-11-20T14:02:00Z\",\"parts\":[{\"part_type\":\"image\",\"attachment\":{\"key\":\"k5\",\"name\":\"e.png\"}}]}},"
        "{\"message\":{\"id\":\"x4\",\"room_id\":\"g-x\",\"sender_id\":\"me\",\"message_type\":\"text\",\"content\":\"[图片] solo texto\","
        "\"created_at\":\"2026-11-20T14:03:00Z\"}}]}]}";
    char err[256];
    fake_core *fk = fake_core_parse(js, strlen(js), err, sizeof err);
    CHECK(fk != NULL);
    if (!fk) { printf("    %s\n", err); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    CHECK(bridge_open_room(b, "g-x"));
    bridge_sync(b, 0.1);
    const vm_msg *m1 = msg_of(b, "x1"), *m2 = msg_of(b, "x2"), *m3 = msg_of(b, "x3"), *m4 = msg_of(b, "x4");
    CHECK(m1 && m1->kind == VM_K_IMAGE && m1->natt == 2 && m1->text && strcmp(m1->text, "t032 fotos") == 0);
    CHECK(m2 && m2->kind == VM_K_FILE && m2->natt == 2 && m2->text && !m2->text[0]);
    CHECK(m3 && m3->kind == VM_K_IMAGE && m3->text && strcmp(m3->text, "Pie de foto") == 0);   /* content 是真说明文字：保留 */
    CHECK(m4 && m4->kind == VM_K_TEXT && m4->text && strcmp(m4->text, "[图片] solo texto") == 0);   /* 纯文字照旧 */
    bridge_destroy(b);
    fake_core_destroy(fk);
}

/* 反馈 2026-12-15：服务端中文占位（[图片] 等）不能泄漏到气泡、引用块、会话预览、通知 */
void test_bridge_placeholder_i18n(void) {
    static const char js[] =
        "{\"format\":1,\"self\":{\"id\":\"me\",\"name\":\"Chen\"},\"today\":\"2026-11-20T15:00:00Z\",\"chats\":[{\"chat\":{"
        "\"room_id\":\"g-x\",\"room_type\":\"group\",\"name\":\"Grupo\",\"last_message\":{\"id\":\"p1\",\"content\":\"hola [图片]\","
        "\"message_type\":\"text\",\"created_at\":\"2026-11-20T14:05:00Z\",\"sender_id\":\"me\"}},\"messages\":["
        /* 没有文字段、content 是“文字 + 占位”的图文消息 */
        "{\"message\":{\"id\":\"x1\",\"room_id\":\"g-x\",\"sender_id\":\"me\",\"message_type\":\"image\",\"content\":\"你好 [图片]\","
        "\"created_at\":\"2026-11-20T14:00:00Z\",\"parts\":[{\"part_type\":\"image\",\"attachment\":{\"key\":\"k1\",\"name\":\"a.png\"}}]}},"
        /* 引用纯图片消息 */
        "{\"message\":{\"id\":\"x2\",\"room_id\":\"g-x\",\"sender_id\":\"me\",\"message_type\":\"text\",\"content\":\"ok\","
        "\"created_at\":\"2026-11-20T14:01:00Z\",\"quoted_message\":{\"id\":\"x1\",\"sender_id\":\"me\",\"message_type\":\"image\","
        "\"content\":\"[图片]\"}}},"
        /* 引用图文消息：只留文字 */
        "{\"message\":{\"id\":\"x3\",\"room_id\":\"g-x\",\"sender_id\":\"me\",\"message_type\":\"text\",\"content\":\"ok\","
        "\"created_at\":\"2026-11-20T14:02:00Z\",\"quoted_message\":{\"id\":\"x1\",\"sender_id\":\"me\",\"message_type\":\"text\","
        "\"content\":\"你好 [图片] [图片]\",\"parts\":[{\"part_type\":\"text\",\"text\":\"你好\"},"
        "{\"part_type\":\"image\",\"attachment\":{\"key\":\"k1\",\"name\":\"a.png\"}}]}}}]}]}";
    char err[256];
    ui_lang lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ES);
    fake_core *fk = fake_core_parse(js, strlen(js), err, sizeof err);
    CHECK(fk != NULL);
    if (!fk) { ui_i18n_set_lang(lang0); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    const vm_chat *c = chat_of(b, "g-x");
    char want[64];
    snprintf(want, sizeof want, "hola %s", TR(convImage));
    CHECK(c && c->last_text && strcmp(c->last_text, want) == 0 && !strstr(c->last_text, "图"));   /* 会话预览 */
    CHECK(bridge_open_room(b, "g-x"));
    bridge_sync(b, 0.1);
    const vm_msg *m1 = msg_of(b, "x1"), *m2 = msg_of(b, "x2"), *m3 = msg_of(b, "x3");
    CHECK(m1 && m1->text && strcmp(m1->text, "你好") == 0);   /* 气泡：去掉占位，只剩文字 */
    CHECK(m2 && m2->has_quote && strcmp(m2->quote_text, TR(convImage)) == 0);   /* 引用纯图片：本地化标签 */
    CHECK(m3 && m3->has_quote && strcmp(m3->quote_text, "你好") == 0);
    char loc[64];
    bridge_localize_placeholders("[文件] 报告 [语音]", loc, sizeof loc);
    snprintf(want, sizeof want, "%s 报告 %s", TR(convFile), TR(convAudio));
    CHECK(strcmp(loc, want) == 0);
    bridge_localize_placeholders("abc[图片]", loc, 5);   /* 容量不够：截断且不留半个字符 */
    CHECK(strcmp(loc, "abc[") != 0 && strlen(loc) < 5);
    bridge_destroy(b);
    fake_core_destroy(fk);
    ui_i18n_set_lang(lang0);
}

/* T032 独立复核修复：附件名 → 文件名（M3）；İ 折叠；重发登记请求号（L4）；上传记录不挤掉在上传的（L5）；
 * 下载记录可忘掉（L6）；换账号清掉没取走的结果（L9） */
static double att_run(bridge *b, double t, double until);
static const vm_msg *msg_of(bridge *b, const char *id);
static bool take_op(bridge *b, int op, bridge_op_result *r);
static const char *path_base_of(const char *p);
void test_bridge_t032_review(void) {
    char out[512];
    static const struct { const char *in, *want; } names[] = {
        { "CON.txt", "_CON.txt" },            /* 保留设备名：按第一个点之前的部分、不分大小写 */
        { "con .tar.gz", "_con .tar.gz" },
        { "nul", "_nul" },
        { "Com1.log", "_Com1.log" },
        { "LPT9", "_LPT9" },
        { "COM\xC2\xB9.log", "_COM\xC2\xB9.log" },   /* COM¹ */
        { "CONOUT$.txt", "_CONOUT$.txt" },
        { "COMX.txt", "COMX.txt" },
        { "CONSOLE.txt", "CONSOLE.txt" },
        { "COM10.txt", "COM10.txt" },
        { "dir/sub\\c:d*?.txt", "c_d__.txt" },   /* 只取最后一段；保留字符换成 _ */
        { "report. . ", "report" },           /* 结尾的点和空格去掉 */
        { "  hola.pdf\xE3\x80\x80", "hola.pdf" },   /* 首尾空白（含 U+3000） */
        { "a\tb.txt", "a_b.txt" },
        { "  ", "file" },
        { "..", "file" },
        { "", "file" },
    };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        bridge_safe_file_name(names[i].in, NULL, out, sizeof out);
        CHECK_STR(out, names[i].want);
    }
    bridge_safe_file_name(NULL, "adjunto", out, sizeof out);
    CHECK_STR(out, "adjunto");
    /* 长名：按 UTF-8 字符边界截主名、保留扩展名，不超过 BRIDGE_FILE_NAME_MAX（给 .chatly-part 与“ (n)”留余量） */
    char longn[400];
    size_t k = 0;
    for (int i = 0; i < 100; i++) longn[k++] = (char)0xE4, longn[k++] = (char)0xB8, longn[k++] = (char)0xAD;   /* 中 × 100 */
    memcpy(longn + k, ".txt", 5);
    bridge_safe_file_name(longn, NULL, out, sizeof out);
    size_t n = strlen(out);
    CHECK(n == 65 * 3 + 4 && n <= BRIDGE_FILE_NAME_MAX && strcmp(out + n - 4, ".txt") == 0);
    CHECK(n + strlen(".chatly-part") + strlen(" (99)") < 255);
    memcpy(longn, "CON.", 4);   /* 保留名 + 长：前缀也算进上限 */
    bridge_safe_file_name(longn, NULL, out, sizeof out);
    CHECK(out[0] == '_' && strlen(out) <= BRIDGE_FILE_NAME_MAX);
    char ext[64];
    snprintf(ext, sizeof ext, "a.%040d", 7);   /* 扩展名超过 32 字节：整体当主名 */
    bridge_safe_file_name(ext, NULL, out, sizeof out);
    CHECK_STR(out, ext);
    /* İ（U+0130）折成 i */
    CHECK(bridge_fold_cp(0x130) == 'i' && bridge_fold_cp(0x131) == 0x131);

    ui_lang lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ES);
    fake_core *fk = load_demo();
    if (!fk) { CHECK(fk != NULL); ui_i18n_set_lang(lang0); return; }
    fake_core_set_attach_secs(fk, 0.5);
    fake_core_set_download_dir(fk, "/fake-not-written/Descargas");
    bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    CHECK(bridge_open_room(b, "u-ana"));
    bridge_sync(b, 0.01);
    char p1[1200], p2[1200], lidc[64], text[512], want[512], why[256];
    img_path("face.png", p1, sizeof p1);
    img_path("bands.png", p2, sizeof p2);
    const char *paths[2] = { p1, p2 };
    bridge_op_result r;
    /* L4：重发时登记请求号——重发后在任何进度之前就被本地规则拒绝，也给出原因（带提交时的文件名） */
    fake_core_reject_upload(fk, "file_too_large", 100, 1);
    CHECK(bridge_send_files(b, paths, 2, NULL, NULL, false));
    snprintf(lidc, sizeof lidc, "%s", fake_core_last_msg_id(fk, "u-ana"));
    double t = att_run(b, 0.02, 0.3);
    CHECK(take_op(b, BRIDGE_OP_UPLOAD, &r) && r.status == BRIDGE_RES_FAILED);
    CHECK(msg_of(b, lidc) && msg_of(b, lidc)->status == VM_ST_FAILED);
    fake_core_reject_upload(fk, "file_too_large", 100, 1);
    CHECK(bridge_retry(b, lidc));
    t = att_run(b, t, t + 0.3);
    CHECK(take_op(b, BRIDGE_OP_UPLOAD, &r) && r.status == BRIDGE_RES_FAILED && strcmp(r.reason, "file_too_large") == 0 && r.file_index == 1);
    CHECK_STR(r.file_name, path_base_of(p2));
    CHECK(bridge_op_notice(&r, text, sizeof text));
    TRF(why, mediaFailureTooLargeLimit, UI_ARG_STR("limit", "100 MB"));
    snprintf(want, sizeof want, "%s (%s)", why, path_base_of(p2));
    CHECK_STR(text, want);
    /* 重发后正常传完：不出结果 */
    CHECK(bridge_retry(b, lidc));
    t = att_run(b, t, t + 2.0);
    CHECK(msg_of(b, lidc) && msg_of(b, lidc)->status == VM_ST_SENT && !take_op(b, BRIDGE_OP_UPLOAD, &r));
    bridge_retry(b, "3");   /* 不是附件、不是失败消息：照常交给来源（忽略），返回 true */

    /* L5：16 个上传记录全在上传时不受理新的（不挤掉在上传的），bridge_upload_busy 为真；有一个结束后又能发 */
    fake_core_set_attach_secs(fk, 1000);
    CHECK(!bridge_upload_busy(b));
    char lids[16][64];
    int ok = 0;
    for (int i = 0; i < 16; i++) {
        if (bridge_send_files(b, paths, 1, NULL, NULL, false)) ok++;
        snprintf(lids[i], sizeof lids[i], "%s", fake_core_last_msg_id(fk, "u-ana"));
    }
    CHECK(ok == 16);
    t = att_run(b, t, t + 0.3);
    CHECK(bridge_upload_busy(b));
    int u0 = fake_core_upload_calls(fk);
    CHECK(!bridge_send_files(b, paths, 1, NULL, NULL, false) && fake_core_upload_calls(fk) == u0);   /* 没交给来源 */
    int64_t done = 0, total = 0;
    CHECK(bridge_upload_progress(b, lids[0], &done, &total) && done > 0);   /* 最早的那个还在（没被顶掉） */
    CHECK(bridge_upload_cancel(b, lids[5]));   /* 取消中间一个：新提交只能顶掉它，不能顶掉更早但还在上传的 lids[0] */
    t = att_run(b, t, t + 0.3);
    CHECK(!bridge_upload_busy(b));
    CHECK(!take_op(b, BRIDGE_OP_UPLOAD, &r));   /* 取消不提示 */
    /* 全在上传时附件重发也不受理（调用方提示） */
    CHECK(bridge_send_files(b, paths, 1, NULL, NULL, false));
    CHECK(bridge_upload_progress(b, lids[0], &done, &total) && done > 0);   /* 提交当下就查：之后的进度事件会把被顶掉的记录重新登记 */
    t = att_run(b, t, t + 0.3);
    CHECK(bridge_upload_busy(b) && !bridge_retry(b, lids[5]));
    for (int i = 0; i < 16; i++)
        if (i != 5) bridge_upload_cancel(b, lids[i]);
    t = att_run(b, t, t + 0.3);
    CHECK(!bridge_upload_busy(b) && bridge_retry(b, lids[5]));
    fake_core_set_attach_secs(fk, 0.5);

    /* L6：下载记录可以忘掉（文件不在了回到“没下载”）；正在下载的不动 */
    CHECK(bridge_open_room(b, "u-miguel"));
    t = att_run(b, t, t + 0.05);
    CHECK(bridge_download(b, "m-file", NULL, BRIDGE_DL_THEN_NONE));
    CHECK(!bridge_download_forget(b, msg_of(b, "m-file")));
    t = att_run(b, t, t + 1.0);
    const bridge_dl *d = bridge_download_state(b, msg_of(b, "m-file"));
    CHECK(d && d->state == BRIDGE_DL_DONE && bridge_attachment_path(b, msg_of(b, "m-file")));
    CHECK(bridge_download_forget(b, msg_of(b, "m-file")));
    CHECK(!bridge_download_state(b, msg_of(b, "m-file")) && !bridge_attachment_path(b, msg_of(b, "m-file")));
    CHECK(!bridge_download_forget(b, msg_of(b, "m-file")) && !bridge_download_forget(b, NULL));

    /* 自动下载的文件被删后：forget 让路径查询缓存失效，不用等 30 秒（独立复核 2026-12-09） */
    fake_core_set_auto_download(fk, "u-miguel", msg_of(b, "m-file")->att_key, "/auto/m-file.bin");
    const char *ap = bridge_attachment_path(b, msg_of(b, "m-file"));
    CHECK(ap && !strcmp(ap, "/auto/m-file.bin"));
    fake_core_set_auto_download(fk, "u-miguel", msg_of(b, "m-file")->att_key, "");   /* 文件被删了 */
    CHECK(bridge_attachment_path(b, msg_of(b, "m-file")) != NULL);                    /* 缓存还在（30 秒内不重查） */
    bridge_download_forget(b, msg_of(b, "m-file"));
    CHECK(bridge_attachment_path(b, msg_of(b, "m-file")) == NULL);

    /* L9：换账号时清掉还没被界面取走的结果 */
    fake_core_fail_download(fk, 1);
    CHECK(bridge_download(b, "m-file", NULL, BRIDGE_DL_THEN_NONE));
    t = att_run(b, t, t + 1.0);
    bridge_account_reset(b);
    CHECK(!bridge_take_op_result(b, &r));
    bridge_destroy(b);
    fake_core_destroy(fk);
    ui_i18n_set_lang(lang0);
}

static const char *path_base_of(const char *p) {
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

/* T032 复核修复轮：连点重发不重复提交、不顶掉在途请求号（L2）；语音待发行重发也登记请求号（L3）；
 * 截断文件名时非法 UTF-8 字节换成 '?'（同核心 cc_utf8_safe_prefix，L6） */
static int g_retry_calls;
static cc_req (*g_real_retry)(void *core, const char *room, const char *lid);
static cc_req count_retry(void *core, const char *room, const char *lid) {
    g_retry_calls++;
    return g_real_retry(core, room, lid);
}
void test_bridge_t032_fixround(void) {
    /* L6：截断 */
    char in[512], out[512];
    memset(in, 'a', 240);
    in[0] = (char)0xFF;      /* 非法首字节 */
    in[5] = (char)0x80;      /* 孤立续字节 */
    memcpy(in + 240, ".txt", 5);
    bridge_safe_file_name(in, NULL, out, sizeof out);
    CHECK(strlen(out) == BRIDGE_FILE_NAME_MAX && out[0] == '?' && out[5] == '?' && !strcmp(out + strlen(out) - 4, ".txt"));
    char *p = in;
    for (int i = 0; i < 150; i++) { *p++ = (char)0xC3; *p++ = (char)0xA9; }   /* é × 150 = 300 字节 */
    memcpy(p, ".docx", 6);
    bridge_safe_file_name(in, NULL, out, sizeof out);
    CHECK(strlen(out) == 194 + 5 && (unsigned char)out[192] == 0xC3 && !strcmp(out + 194, ".docx"));   /* 主名上限 195：97 个 é，不切断 */
    memcpy(in, "\xED\xA0\x80", 3);   /* 代理区：非法，三个字节各换一个 '?' */
    memset(in + 3, 'b', 250);
    memcpy(in + 253, ".md", 4);
    bridge_safe_file_name(in, NULL, out, sizeof out);
    CHECK(!strncmp(out, "???bbb", 6) && strlen(out) == BRIDGE_FILE_NAME_MAX);
    bridge_safe_file_name("\xFFshort.txt", NULL, out, sizeof out);   /* 不截断时原样（同核心） */
    CHECK(!strcmp(out, "\xFFshort.txt"));

    ui_lang lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ES);
    fake_core *fk = load_demo();
    if (!fk) { CHECK(fk != NULL); ui_i18n_set_lang(lang0); return; }
    fake_core_set_attach_secs(fk, 0.5);
    bridge_source src;
    fake_core_source(fk, &src);
    g_real_retry = src.retry;
    src.retry = count_retry;
    g_retry_calls = 0;
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    CHECK(bridge_open_room(b, "u-ana"));
    bridge_sync(b, 0.01);
    char p1[1200], lid[64];
    img_path("face.png", p1, sizeof p1);
    const char *paths[1] = { p1 };
    bridge_op_result r;
    /* L2：上传中途失败 → 重发后立刻再点：只提交一次，结果仍按第一次的请求号对上（只一个结果） */
    fake_core_fail_upload(fk, 2);
    CHECK(bridge_send_files(b, paths, 1, NULL, NULL, false));
    snprintf(lid, sizeof lid, "%s", fake_core_last_msg_id(fk, "u-ana"));
    double t = att_run(b, 0.02, 1.0);
    CHECK(take_op(b, BRIDGE_OP_UPLOAD, &r) && r.status == BRIDGE_RES_FAILED);
    CHECK(bridge_retry(b, lid) && g_retry_calls == 1);
    CHECK(bridge_retry(b, lid) && bridge_retry(b, lid) && g_retry_calls == 1);   /* 连点 */
    t = att_run(b, t, t + 1.0);
    int n = 0;
    while (bridge_take_op_result(b, &r))
        if (r.op == BRIDGE_OP_UPLOAD) n++;
    CHECK(n == 1 && msg_of(b, lid) && msg_of(b, lid)->status == VM_ST_FAILED);
    CHECK(bridge_retry(b, lid) && g_retry_calls == 2);   /* 结束后可以再重发 */
    t = att_run(b, t, t + 2.0);
    CHECK(msg_of(b, lid) && msg_of(b, lid)->status == VM_ST_SENT);

    /* L3：语音待发行（单独一个 .m4a、没有正文）重发后被本地规则拒绝：结果带提交时的文件名（请求号登记上了） */
    char exe[1024] = ".", vdir[1100], vpath[1200];
    chatly_exe_dir(exe, sizeof exe);
    snprintf(vdir, sizeof vdir, "%s/t032-fix-voice", exe);
    plat_mkdirs(vdir);
    snprintf(vpath, sizeof vpath, "%s/nota.m4a", vdir);
    FILE *f = fopen(vpath, "wb");
    if (f) { fputs("fake-aac", f); fclose(f); }
    const char *vp[1] = { vpath };
    fake_core_reject_upload(fk, "file_too_large", 100, 0);
    CHECK(bridge_send_files(b, vp, 1, NULL, NULL, false));
    snprintf(lid, sizeof lid, "%s", fake_core_last_msg_id(fk, "u-ana"));
    t = att_run(b, t, t + 0.3);
    CHECK(take_op(b, BRIDGE_OP_UPLOAD, &r) && r.status == BRIDGE_RES_FAILED);
    CHECK(msg_of(b, lid) && msg_of(b, lid)->kind == VM_K_VOICE && msg_of(b, lid)->status == VM_ST_FAILED);
    fake_core_reject_upload(fk, "file_too_large", 100, 0);
    CHECK(bridge_retry(b, lid));
    t = att_run(b, t, t + 0.3);
    CHECK(take_op(b, BRIDGE_OP_UPLOAD, &r) && r.status == BRIDGE_RES_FAILED && !strcmp(r.file_name, "nota.m4a"));
    remove(vpath);
    plat_rmdir_empty(vdir);
    bridge_destroy(b);
    fake_core_destroy(fk);
    ui_i18n_set_lang(lang0);
}
static double att_run(bridge *b, double t, double until) {
    for (; t < until; t += 0.1) bridge_sync(b, t);
    bridge_sync(b, until);
    return until;
}

/* 上传：托盘里的文件一条消息发出；待发行显示进度，传完后附件有 key、按发送状态推进；取消后可重发；
 * 本地规则拒绝与上传失败给出原因；换账号丢掉在途记录 */
void test_bridge_t032_upload(void) {
    ui_lang lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ES);
    fake_core *fk = load_demo();
    if (!fk) { CHECK(fk != NULL); return; }
    fake_core_set_attach_secs(fk, 0.5);
    bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    CHECK(!bridge_can_attach(b));   /* 没打开会话 */
    CHECK(bridge_open_room(b, "u-ana"));
    bridge_sync(b, 0.01);
    CHECK(bridge_can_attach(b));
    char p1[1200], p2[1200], bad[1200];
    img_path("face.png", p1, sizeof p1);
    img_path("bands.png", p2, sizeof p2);
    img_path("no-such-file.png", bad, sizeof bad);
    const char *paths[2] = { p1, p2 };
    /* 参数不合法 / 不受理 */
    CHECK(!bridge_send_files(b, paths, 0, NULL, NULL, false));
    CHECK(!bridge_send_files(b, paths, BRIDGE_ATTACH_MAX + 1, NULL, NULL, false));
    const char *badp[1] = { bad };
    CHECK(!bridge_send_files(b, badp, 1, NULL, NULL, false));
    const char *emptyp[1] = { "" };
    CHECK(!bridge_send_files(b, emptyp, 1, NULL, NULL, false));
    bridge_set_blocked(b, true);
    CHECK(!bridge_send_files(b, paths, 2, NULL, NULL, false));
    bridge_set_blocked(b, false);
    int u0 = fake_core_upload_calls(fk);
    /* 发两张图 + 正文 + 引用 */
    CHECK(bridge_send_files(b, paths, 2, "Mira", "5", false));
    CHECK(fake_core_upload_calls(fk) == u0 + 1);
    int n = 0;
    bool orig = true;
    const char *tx = NULL, *qt = NULL;
    fake_core_last_upload(fk, &n, &orig, &tx, &qt);
    CHECK(n == 2 && !orig && strcmp(tx, "Mira") == 0 && strcmp(qt, "5") == 0);
    const char *lid = fake_core_last_msg_id(fk, "u-ana");
    char lidc[64];
    snprintf(lidc, sizeof lidc, "%s", lid ? lid : "");
    bridge_sync(b, 0.02);
    const vm_msg *m = msg_of(b, lidc);
    CHECK(m && m->uploading && m->natt == 2 && m->att_local && strcmp(m->att_local, p1) == 0 && m->att_key && !m->att_key[0]);
    CHECK(m && m->kind == VM_K_IMAGE && m->status == VM_ST_PENDING && m->local && m->has_quote);
    CHECK(m && bridge_attachment_path(b, m) && strcmp(bridge_attachment_path(b, m), p1) == 0);
    CHECK(bridge_timeline_tail_mine(b));
    int64_t done = -1, total = -1;
    CHECK(bridge_upload_progress(b, lidc, &done, &total) && done == 0 && total == 0);   /* 还没有进度事件 */
    double t = att_run(b, 0.02, 0.3);
    CHECK(bridge_upload_progress(b, lidc, &done, &total) && done > 0 && total > done);
    CHECK(!bridge_upload_progress(b, "local-nope", NULL, NULL));
    /* 传完：附件有 key，之后按发送状态推进到已发出（同一请求号的 DONE，不出结果） */
    t = att_run(b, t, 1.5);
    m = msg_of(b, lidc);
    CHECK(m && !m->uploading && m->att_key && strcmp(m->att_key, "face.png") == 0 && !m->att_local && m->status == VM_ST_SENT);
    CHECK(!bridge_upload_progress(b, lidc, NULL, NULL));
    bridge_op_result r;
    CHECK(!take_op(b, BRIDGE_OP_UPLOAD, &r));

    /* 取消：待发行变失败，不提示；重发重新上传并完成 */
    CHECK(bridge_send_files(b, paths, 1, NULL, NULL, true));
    snprintf(lidc, sizeof lidc, "%s", fake_core_last_msg_id(fk, "u-ana"));
    fake_core_last_upload(fk, &n, &orig, NULL, NULL);
    CHECK(n == 1 && orig);
    t = att_run(b, t, t + 0.25);
    CHECK(bridge_upload_cancel(b, lidc));
    t = att_run(b, t, t + 0.1);
    m = msg_of(b, lidc);
    CHECK(m && m->status == VM_ST_FAILED && !m->uploading);
    CHECK(!take_op(b, BRIDGE_OP_UPLOAD, &r));
    CHECK(!bridge_upload_cancel(b, lidc));   /* 已经不在途 */
    bridge_retry(b, lidc);
    t = att_run(b, t, t + 0.05);
    m = msg_of(b, lidc);
    CHECK(m && m->uploading && m->status == VM_ST_PENDING);
    t = att_run(b, t, t + 0.25);
    CHECK(bridge_upload_progress(b, lidc, &done, &total) && done > 0);   /* 重发后的进度按本地 ID 对上 */
    t = att_run(b, t, t + 1.5);
    m = msg_of(b, lidc);
    CHECK(m && m->status == VM_ST_SENT);

    /* 本地规则拒绝：给出具体原因；待发行变失败，可丢弃 */
    char want[512], text[512];
    fake_core_reject_upload(fk, "file_too_large", 100, 0);
    CHECK(bridge_send_files(b, paths, 1, NULL, NULL, false));
    snprintf(lidc, sizeof lidc, "%s", fake_core_last_msg_id(fk, "u-ana"));
    t = att_run(b, t, t + 0.3);
    CHECK(take_op(b, BRIDGE_OP_UPLOAD, &r) && r.status == BRIDGE_RES_FAILED && strcmp(r.reason, "file_too_large") == 0 && r.limit == 100 &&
          r.file_index == 0 && strcmp(r.stage, "prepare") == 0 && strcmp(r.room, "u-ana") == 0);
    CHECK(bridge_op_notice(&r, text, sizeof text));
    char why[256];
    TRF(why, mediaFailureTooLargeLimit, UI_ARG_STR("limit", "100 MB"));
    snprintf(want, sizeof want, "%s (%s)", why, path_base_of(paths[0]));   /* 指出是哪个文件 */
    CHECK_STR(r.file_name, path_base_of(paths[0]));
    CHECK_STR(text, want);
    m = msg_of(b, lidc);
    CHECK(m && m->status == VM_ST_FAILED);
    bridge_discard(b, lidc);
    t = att_run(b, t, t + 0.05);
    CHECK(!msg_of(b, lidc));
    /* 上传失败（put 5xx）：“附件发送失败：原因” */
    fake_core_fail_upload(fk, 1);
    CHECK(bridge_send_files(b, paths, 2, NULL, NULL, false));
    t = att_run(b, t, t + 0.6);
    CHECK(take_op(b, BRIDGE_OP_UPLOAD, &r) && r.status == BRIDGE_RES_FAILED && strcmp(r.stage, "put") == 0 && !r.reason[0] && !r.uncertain);
    CHECK(bridge_op_notice(&r, text, sizeof text));
    TRF(want, attachSendFailed, UI_ARG_STR("reason", TR(meFailureServer)));
    CHECK_STR(text, want);

    /* 整体拒绝（file_index -1）与越界的下标：不带文件名 */
    fake_core_reject_upload(fk, "too_many_attachments", 32, -1);
    CHECK(bridge_send_files(b, paths, 2, NULL, NULL, false));
    t = att_run(b, t, t + 0.3);
    CHECK(take_op(b, BRIDGE_OP_UPLOAD, &r) && r.file_index == -1 && !r.file_name[0]);
    CHECK(bridge_op_notice(&r, text, sizeof text));
    TRF(want, mediaFailureTooManyLimit, UI_ARG_INT("limit", 32));
    CHECK_STR(text, want);
    fake_core_reject_upload(fk, "unreadable", 0, 5);
    CHECK(bridge_send_files(b, paths, 2, NULL, NULL, false));
    t = att_run(b, t, t + 0.3);
    CHECK(take_op(b, BRIDGE_OP_UPLOAD, &r) && r.file_index == 5 && !r.file_name[0]);
    CHECK(bridge_op_notice(&r, text, sizeof text));
    CHECK_STR(text, TR(mediaFailureFileUnreadable));
    fake_core_reject_upload(fk, "empty_file", 0, 1);
    CHECK(bridge_send_files(b, paths, 2, NULL, NULL, false));
    t = att_run(b, t, t + 0.3);
    CHECK(take_op(b, BRIDGE_OP_UPLOAD, &r) && r.file_index == 1);
    CHECK_STR(r.file_name, path_base_of(paths[1]));

    /* 本地规则文案 */
    char rb[256];
    TRF(want, mediaFailureTooManyLimit, UI_ARG_INT("limit", 32));
    CHECK_STR(bridge_upload_reason_text("too_many_attachments", 32, rb, sizeof rb), want);
    CHECK_STR(bridge_upload_reason_text("too_many_attachments", 0, rb, sizeof rb), TR(mediaFailureTooManyAttachments));
    TRF(want, mediaFailureTotalTooLargeLimit, UI_ARG_STR("limit", "500 MB"));
    CHECK_STR(bridge_upload_reason_text("total_too_large", 500, rb, sizeof rb), want);
    CHECK_STR(bridge_upload_reason_text("total_too_large", 0, rb, sizeof rb), TR(mediaFailureTotalTooLarge));
    CHECK_STR(bridge_upload_reason_text("file_too_large", 0, rb, sizeof rb), TR(mediaFailureTooLarge));
    CHECK_STR(bridge_upload_reason_text("unreadable", 0, rb, sizeof rb), TR(mediaFailureFileUnreadable));
    CHECK_STR(bridge_upload_reason_text("empty_file", 0, rb, sizeof rb), TR(mediaFailureEmpty));
    CHECK(!bridge_upload_reason_text("whatever", 0, rb, sizeof rb) && !bridge_upload_reason_text(NULL, 0, rb, sizeof rb));
    /* 取消的上传结果、确定失败以外的结果不提示 */
    bridge_op_result rc = { .op = BRIDGE_OP_UPLOAD, .status = BRIDGE_RES_CANCELLED };
    CHECK(!bridge_op_notice(&rc, text, sizeof text));
    bridge_op_result ru = { .op = BRIDGE_OP_UPLOAD, .status = BRIDGE_RES_FAILED, .uncertain = true };
    CHECK(!bridge_op_notice(&ru, text, sizeof text));
    bridge_op_result rp = { .op = BRIDGE_OP_UPLOAD, .status = BRIDGE_RES_FAILED, .fail = CC_FAIL_FORBIDDEN };
    snprintf(rp.server_message, sizeof rp.server_message, "%s", "引用的消息已被删除");
    CHECK(bridge_op_notice(&rp, text, sizeof text));
    TRF(want, outgoingPostFailed, UI_ARG_STR("reason", "引用的消息已被删除"));
    CHECK_STR(text, want);

    /* 换账号：在途上传的记录丢掉（核心已作废），进度不再有 */
    CHECK(bridge_send_files(b, paths, 1, NULL, NULL, false));
    snprintf(lidc, sizeof lidc, "%s", fake_core_last_msg_id(fk, "u-ana"));
    CHECK(bridge_upload_progress(b, lidc, NULL, NULL));
    bridge_account_reset(b);
    CHECK(!bridge_upload_progress(b, lidc, NULL, NULL));
    /* 对方已注销：不能发附件 */
    CHECK(bridge_open_room(b, "u-jorge"));
    bridge_sync(b, t + 0.01);
    CHECK(!bridge_can_attach(b) && !bridge_send_files(b, paths, 1, NULL, NULL, false));
    bridge_destroy(b);
    fake_core_destroy(fk);
    ui_i18n_set_lang(lang0);
}

/* 下载：进度、完成路径（“已保存到 …”、本机路径）、重复点击不重复提交、取消、失败、另存为路径、下载后复制 */
void test_bridge_t032_download(void) {
    ui_lang lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ES);
    fake_core *fk = load_demo();
    if (!fk) { CHECK(fk != NULL); return; }
    fake_core_set_attach_secs(fk, 0.5);
    fake_core_set_download_dir(fk, "/fake-not-written/Descargas");
    bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    CHECK(bridge_open_room(b, "u-miguel"));
    bridge_sync(b, 0.01);
    const vm_msg *m = msg_of(b, "m-file");
    CHECK(m && m->natt == 1 && strcmp(m->att_key, "recibo") == 0 && m->att_size == 253952 && !m->uploading && !m->att_local);
    CHECK(!bridge_download_state(b, m) && !bridge_attachment_path(b, m));
    CHECK(!bridge_download(b, "no-such", NULL, BRIDGE_DL_THEN_NONE));
    CHECK(!bridge_download(b, NULL, NULL, BRIDGE_DL_THEN_NONE));
    CHECK(bridge_download(b, "m-file", NULL, BRIDGE_DL_THEN_NONE));
    CHECK(bridge_download(b, "m-file", NULL, BRIDGE_DL_THEN_NONE) && fake_core_download_calls(fk) == 1);   /* 在途：不重复提交 */
    const char *key = NULL, *dest = NULL;
    fake_core_last_download(fk, &key, &dest);
    CHECK(strcmp(key, "recibo") == 0 && dest[0] == 0);
    const bridge_dl *d = bridge_download_state(b, msg_of(b, "m-file"));
    CHECK(d && d->state == BRIDGE_DL_RUNNING && d->total == 253952 && d->done == 0);
    double t = att_run(b, 0.01, 0.25);
    d = bridge_download_state(b, msg_of(b, "m-file"));
    CHECK(d && d->state == BRIDGE_DL_RUNNING && d->done > 0 && d->done < d->total);
    t = att_run(b, t, 1.0);
    d = bridge_download_state(b, msg_of(b, "m-file"));
    CHECK(d && d->state == BRIDGE_DL_DONE && strcmp(d->path, "/fake-not-written/Descargas/Recibo_Noviembre.pdf") == 0 && d->done == d->total);
    CHECK(bridge_attachment_path(b, msg_of(b, "m-file")) && strcmp(bridge_attachment_path(b, msg_of(b, "m-file")), d->path) == 0);
    bridge_op_result r;
    char text[1200], want[1200];
    CHECK(take_op(b, BRIDGE_OP_DOWNLOAD, &r) && r.status == BRIDGE_RES_OK && strcmp(r.key, "recibo") == 0 && strcmp(r.path, d->path) == 0 &&
          r.then == BRIDGE_DL_THEN_NONE && !r.is_image);
    CHECK(bridge_op_notice(&r, text, sizeof text));
    TRF(want, attachSaved, UI_ARG_STR("path", d->path));
    CHECK_STR(text, want);
    /* 另存为：路径原样交给核心 */
    CHECK(bridge_download(b, "m-file", "/fake-not-written/elegido.pdf", BRIDGE_DL_THEN_NONE) && fake_core_download_calls(fk) == 2);
    fake_core_last_download(fk, &key, &dest);
    CHECK(strcmp(dest, "/fake-not-written/elegido.pdf") == 0);
    /* 取消：回到“没下载”，提示已取消 */
    t = att_run(b, t, t + 0.2);
    CHECK(bridge_download_cancel(b, "m-file"));
    t = att_run(b, t, t + 0.05);
    CHECK(!bridge_download_state(b, msg_of(b, "m-file")) && !bridge_download_cancel(b, "m-file"));
    CHECK(take_op(b, BRIDGE_OP_DOWNLOAD, &r) && r.status == BRIDGE_RES_CANCELLED);
    CHECK(bridge_op_notice(&r, text, sizeof text));
    CHECK_STR(text, TR(attachDownloadCancelled));
    /* 失败 */
    fake_core_fail_download(fk, 1);
    CHECK(bridge_download(b, "m-file", NULL, BRIDGE_DL_THEN_NONE));
    t = att_run(b, t, t + 1.0);
    d = bridge_download_state(b, msg_of(b, "m-file"));
    CHECK(d && d->state == BRIDGE_DL_FAILED && !bridge_attachment_path(b, msg_of(b, "m-file")));
    CHECK(take_op(b, BRIDGE_OP_DOWNLOAD, &r) && r.status == BRIDGE_RES_FAILED && r.fail == CC_FAIL_OFFLINE);
    CHECK(bridge_op_notice(&r, text, sizeof text));
    CHECK_STR(text, TR(attachDownloadFailed));
    /* 图片下载后复制：结果带 then COPY、is_image，界面复制（bridge 不提示） */
    CHECK(bridge_download(b, "m-img", "/fake-not-written/cache/receipt.jpg", BRIDGE_DL_THEN_COPY));
    t = att_run(b, t, t + 1.0);
    CHECK(take_op(b, BRIDGE_OP_DOWNLOAD, &r) && r.status == BRIDGE_RES_OK && r.then == BRIDGE_DL_THEN_COPY && r.is_image &&
          strcmp(r.path, "/fake-not-written/cache/receipt.jpg") == 0);
    CHECK(!bridge_op_notice(&r, text, sizeof text));
    /* 正在下载时再要求复制：完成后按复制处理 */
    CHECK(bridge_download(b, "m-file", NULL, BRIDGE_DL_THEN_NONE));
    CHECK(bridge_download(b, "m-file", NULL, BRIDGE_DL_THEN_COPY));
    t = att_run(b, t, t + 1.0);
    CHECK(take_op(b, BRIDGE_OP_DOWNLOAD, &r) && r.status == BRIDGE_RES_OK && r.then == BRIDGE_DL_THEN_COPY);
    /* 没有附件的消息、退出中不下载；换账号清掉记录 */
    CHECK(!bridge_download(b, "m-text-none", NULL, BRIDGE_DL_THEN_NONE));
    bridge_set_blocked(b, true);
    CHECK(!bridge_download(b, "m-file", NULL, BRIDGE_DL_THEN_NONE));
    bridge_set_blocked(b, false);
    CHECK(bridge_download_state(b, msg_of(b, "m-file")));
    bridge_account_reset(b);
    CHECK(!bridge_download_state(b, msg_of(b, "m-file")));
    bridge_destroy(b);
    fake_core_destroy(fk);
    ui_i18n_set_lang(lang0);
}

static cc_req g_sw_cancelled[32];
static int g_sw_ncancelled;
static bool (*g_sw_inner_cancel)(void *, cc_req);
static bool w_sw_cancel(void *core, cc_req req) {
    if (g_sw_ncancelled < 32) g_sw_cancelled[g_sw_ncancelled] = req;
    g_sw_ncancelled++;
    return g_sw_inner_cancel ? g_sw_inner_cancel(core, req) : true;
}
static bool sw_was_cancelled(cc_req req) {
    for (int i = 0; i < g_sw_ncancelled && i < 32; i++)
        if (g_sw_cancelled[i] == req) return true;
    return false;
}
static cc_req g_sw_last_rx;
static cc_req (*g_sw_inner_rx)(void *, const char *, const char *);
static cc_req w_sw_rx(void *core, const char *room, const char *id) {
    g_sw_last_rx = g_sw_inner_rx ? g_sw_inner_rx(core, room, id) : 0;
    return g_sw_last_rx;
}

/* 2026-12-29：切会话时必须立即取消旧会话在途资料/媒体/群资料/惰性回应请求；bridge_destroy 不回调 cancel */
void test_bridge_room_switch_cancels_extras(void) {
    fake_core *fk = load_t031();
    if (!fk) { CHECK(fk != NULL); return; }
    fake_core_set_op_delay(fk, 1.0);
    bridge_source src;
    fake_core_source(fk, &src);
    g_sw_inner_cancel = src.cancel;
    src.cancel = w_sw_cancel;
    g_sw_inner_rx = src.reactions_load;
    src.reactions_load = w_sw_rx;
    g_sw_ncancelled = 0;
    g_sw_last_rx = 0;

    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    /* 1) 私聊资料 + 4 个共享媒体页签在途，切会话立即全部取消（5 个） */
    CHECK(bridge_open_room(b, "u-eva"));
    bridge_sync(b, 0.01);
    bridge_profile_load(b);
    g_sw_ncancelled = 0;
    CHECK(bridge_open_room(b, "g-tienda"));
    CHECK(g_sw_ncancelled == 5);

    /* 2) 群聊惰性回应（br_rx_pump 在 bridge_sync 末尾发出，尚未 poll 完成）+ 群资料 + 4 个共享媒体页签在途，
     *    切会话立即全部取消（6 个，含 g_sw_last_rx） */
    bridge_sync(b, 0.02);
    bridge_reactions_want(b, "t2");
    bridge_sync(b, 0.03);
    CHECK(g_sw_last_rx != 0);
    bridge_profile_load(b);
    g_sw_ncancelled = 0;
    CHECK(bridge_open_room(b, "u-eva"));
    CHECK(g_sw_ncancelled == 6);
    CHECK(sw_was_cancelled(g_sw_last_rx));

    /* 3) bridge_destroy 期间不再回调核心 cancel（核心可能已在退出） */
    bridge_sync(b, 0.04);
    bridge_profile_load(b);
    g_sw_ncancelled = 0;
    bridge_destroy(b);
    CHECK(g_sw_ncancelled == 0);
    fake_core_destroy(fk);
}
