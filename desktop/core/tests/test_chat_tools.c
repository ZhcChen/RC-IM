/* 会话工具（022 T035 核心部分）：纯函数（投票 / 投票请求体、链接、语言、字符数）与经核心 + 环回假服务端（SRV_HTTP_FN）：
 * 投票创建 / 读取 / 投票 / 撤票 / 结束与格式不对、会话内搜索（参数、翻页、加密与仅转发不发请求）、翻译状态与单条翻译
 * （源目标相同不请求、按消息缓存与 refresh、服务端错误原样带回、加密不落盘）、按会话翻译设置（会话列表重同步）、
 * 链接预览解析（规范化、老服务端 unsupported）、清空聊天记录（会话列表重同步）、退出时进行中的请求以取消结束。 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "../include/chatly_core.h"
#include "../src/chat_tools.h"
#include "../src/fileio.h"
#include "../src/thread.h"
#include "test.h"
#include "wssrv.h"

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

static bool has(const char *s, const char *needle) { return s && needle && strstr(s, needle) != NULL; }

#define P1 "aaaaaaaa-0000-0000-0000-000000000001"
#define O1 "bbbbbbbb-0000-0000-0000-000000000001"
#define O2 "bbbbbbbb-0000-0000-0000-000000000002"

/* ---------------------------------------------------------------- 纯函数 */

void test_ct_pure(void) {
    const char *opts[] = { " Sí ", "No", "Tal vez" };
    char *b = cc_ct_poll_body("g1", "  ¿Vamos?  ", opts, 2, false);
    CHECK(b && !strcmp(b, "{\"room_id\":\"g1\",\"question\":\"¿Vamos?\",\"multiple\":false,\"options\":[\"Sí\",\"No\"]}"));
    free(b);
    CHECK(cc_ct_poll_body("g1", "q", opts, 1, false) == NULL);   /* 至少 2 个选项 */
    CHECK(cc_ct_poll_body("g1", "   ", opts, 2, false) == NULL); /* 问题为空 */
    CHECK(cc_ct_poll_body("bad id", "q", opts, 2, false) == NULL);
    const char *empty_opt[] = { "a", " " };
    CHECK(cc_ct_poll_body("g1", "q", empty_opt, 2, false) == NULL);
    const char *many[13];
    for (int i = 0; i < 13; i++) many[i] = "x";
    char *b12 = cc_ct_poll_body("g1", "q", many, 12, true);
    CHECK(b12 != NULL);
    free(b12);
    CHECK(cc_ct_poll_body("g1", "q", many, 13, true) == NULL);
    /* 问题 500 字符（多字节）可以，501 不行 */
    char *q = malloc(501 * 3 + 1);
    if (q) {
        for (int i = 0; i < 501; i++) memcpy(q + i * 3, "\xe4\xb8\xad", 3);
        q[500 * 3] = 0;
        char *ok = cc_ct_poll_body("g1", q, opts, 2, false);
        CHECK(ok != NULL);
        free(ok);
        q[500 * 3] = (char)0xe4;
        q[501 * 3] = 0;
        CHECK(cc_ct_poll_body("g1", q, opts, 2, false) == NULL);
        free(q);
    }
    char lo[202];
    memset(lo, 'o', 201);
    lo[201] = 0;
    const char *long_opt[] = { "a", lo };
    CHECK(cc_ct_poll_body("g1", "q", long_opt, 2, false) == NULL);
    lo[200] = 0;
    char *ok2 = cc_ct_poll_body("g1", "q", long_opt, 2, false);
    CHECK(ok2 != NULL);
    free(ok2);

    const char *ids[] = { O1, O2 };
    char *v = cc_ct_vote_body(ids, 2);
    CHECK(v && !strcmp(v, "{\"option_ids\":[\"" O1 "\",\"" O2 "\"]}"));
    free(v);
    const char *dup[] = { O1, O1 };
    CHECK(cc_ct_vote_body(dup, 2) == NULL);
    CHECK(cc_ct_vote_body(ids, 0) == NULL);
    const char *badid[] = { "a b" };
    CHECK(cc_ct_vote_body(badid, 1) == NULL);

    char *u = cc_ct_url_norm("  https://example.com/a?b=1#c ");
    CHECK(u && !strcmp(u, "https://example.com/a?b=1#c"));
    free(u);
    u = cc_ct_url_norm("HTTP://Example.com");
    CHECK(u && !strcmp(u, "HTTP://Example.com"));
    free(u);
    CHECK(cc_ct_url_norm("ftp://example.com") == NULL);
    CHECK(cc_ct_url_norm("https://user:pw@example.com/") == NULL);
    CHECK(cc_ct_url_norm("https://") == NULL);
    CHECK(cc_ct_url_norm("https://exa mple.com") == NULL);
    CHECK(cc_ct_url_norm("javascript:alert(1)") == NULL);
    CHECK(cc_ct_url_norm(NULL) == NULL);
    char longu[2100] = "https://e.com/";
    memset(longu + 14, 'a', 2040);
    longu[2054] = 0;
    CHECK(cc_ct_url_norm(longu) == NULL);
    longu[2048] = 0;
    u = cc_ct_url_norm(longu);
    CHECK(u != NULL);
    free(u);

    CHECK_STR(cc_ct_lang(" AUTO ", true), "auto");
    CHECK(cc_ct_lang("auto", false) == NULL);
    CHECK_STR(cc_ct_lang("es-MX", false), "es");
    CHECK(cc_ct_lang("fr", true) == NULL);
    CHECK_INT((int)cc_ct_chars("a\xe4\xb8\xad", 4), 2);
}

/* ---------------------------------------------------------------- 经核心 + 假服务端 */

#define LOGN 300

static struct {
    cc_mutex mu;
    bool inited;
    int runtime; /* 0 持久化明文，1 仅转发，2 加密 */
    int poll_bump; /* >0：GET /polls 回 O1 票数 9（模拟别人投了票） */
    int poll_status, tr_status, link_status, clear_status, search_delay, tr_delay;
    char tr_msg[64];
    int translates;
    char log[LOGN][300];
    char logbody[LOGN][600];
    int nlog;
} G;

static void s_reset(void) {
    if (!G.inited) cc_mutex_init(&G.mu);
    cc_mutex m = G.mu;
    memset(&G, 0, sizeof G);
    G.mu = m;
    G.inited = true;
}

static int s_count(const char *prefix) {
    cc_mutex_lock(&G.mu);
    int n = 0;
    for (int i = 0; i < G.nlog; i++) n += !strncmp(G.log[i], prefix, strlen(prefix));
    cc_mutex_unlock(&G.mu);
    return n;
}

static void s_last(const char *prefix, char *line, char *body, size_t cap) {
    line[0] = body[0] = 0;
    cc_mutex_lock(&G.mu);
    for (int i = G.nlog - 1; i >= 0; i--)
        if (!strncmp(G.log[i], prefix, strlen(prefix))) {
            snprintf(line, cap, "%s", G.log[i]);
            snprintf(body, cap, "%s", G.logbody[i]);
            break;
        }
    cc_mutex_unlock(&G.mu);
}

static const char *k_poll = "{\"poll\":{\"id\":\"" P1 "\",\"room_id\":\"g1\",\"message_id\":\"m9\",\"creator_id\":\"u1\","
                            "\"question\":\"¿Vamos?\",\"multiple\":true,\"closed_at\":null,\"created_at\":\"2026-12-08T10:00:00Z\"},"
                            "\"options\":[{\"id\":\"" O1 "\",\"poll_id\":\"" P1 "\",\"label\":\"Sí\",\"position\":0,\"vote_count\":2},"
                            "{\"id\":\"" O2 "\",\"poll_id\":\"" P1 "\",\"label\":\"No\",\"position\":1,\"vote_count\":1},"
                            "{\"id\":\"bad id\",\"label\":\"x\"}],\"my_option_ids\":[\"" O1 "\"]";

static void s_http(void *user, const char *method, const char *path, const char *head, const char *body, testsrv_reply *out) {
    (void)user;
    (void)head;
    cc_mutex_lock(&G.mu);
    if (G.nlog < LOGN) {
        snprintf(G.log[G.nlog], sizeof G.log[0], "%s %s", method, path);
        snprintf(G.logbody[G.nlog], sizeof G.logbody[0], "%s", body ? body : "");
        G.nlog++;
    }
    out->status = 404;
    out->body[0] = 0; /* 路由不存在：没有错误信封（同 axum） */
    bool post = !strcmp(method, "POST"), get = !strcmp(method, "GET"), del = !strcmp(method, "DELETE");
    if (post && !strcmp(path, "/auth/login")) {
        out->status = 200;
        snprintf(out->body, sizeof out->body,
                 "{\"token\":\"A\",\"refresh_token\":\"R1\",\"device_id\":\"dev-1\",\"user\":{\"id\":\"u1\",\"username\":\"alice\"}}");
    } else if (post && !strcmp(path, "/auth/logout")) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "{}");
    } else if (get && (!strcmp(path, "/auth/devices") || !strcmp(path, "/chats/archived") || !strcmp(path, "/chats"))) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "[]");
    } else if (get && !strcmp(path, "/settings/general")) {
        out->status = 200;
        snprintf(out->body, sizeof out->body,
                 "{\"app_name\":\"Chatly\",\"message_runtime\":{\"server_storage_mode\":\"%s\",\"content_audit_mode\":\"%s\"}}",
                 G.runtime == 1 ? "relay_only" : "persist", G.runtime == 2 ? "e2ee" : "plaintext");
    } else if (!strncmp(path, "/polls", 6)) {
        out->status = G.poll_status ? G.poll_status : 200;
        if (out->status != 200) snprintf(out->body, sizeof out->body, "{\"code\":40301,\"message\":\"仅创建者可关闭\"}");
        else if (post && !strcmp(path, "/polls")) snprintf(out->body, sizeof out->body, "{\"message_id\":\"m9\",%s}", k_poll + 1);
        else if (get) {
            snprintf(out->body, sizeof out->body, "%s}", k_poll);
            char *vc = G.poll_bump ? strstr(out->body, "\"vote_count\":2") : NULL;
            if (vc) vc[13] = '9';
        }
        else snprintf(out->body, sizeof out->body, "{\"ok\":true}");
    } else if (get && !strncmp(path, "/messages/search?", 17)) {
        out->status = 200;
        out->delay_ms = G.search_delay;
        snprintf(out->body, sizeof out->body,
                 "{\"results\":[{\"id\":\"m1\",\"room_id\":\"r1\",\"room_name\":\"Bob\",\"sender_id\":\"u2\",\"sender_name\":\"Bob\","
                 "\"content\":\"hola mundo\",\"message_type\":\"text\",\"timestamp\":\"2026-12-08T10:00:00Z\",\"matched_text\":null,"
                 "\"relevance_score\":1.0},{\"id\":\"bad id\",\"room_id\":\"r1\"}],\"stats\":{\"total_results\":7,"
                 "\"search_time_ms\":3,\"query\":\"hola\"},\"has_more\":true}");
    } else if (get && !strcmp(path, "/translate/status")) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "{\"available\":true,\"provider\":\"deepseek\"}");
    } else if (post && !strcmp(path, "/translate")) {
        G.translates++;
        out->delay_ms = G.tr_delay;
        out->status = G.tr_status ? G.tr_status : 200;
        if (out->status != 200)
            snprintf(out->body, sizeof out->body, "{\"code\":42901,\"message\":\"%s\"}", G.tr_msg);
        else
            snprintf(out->body, sizeof out->body,
                     "{\"text\":\"hello %d\",\"source\":\"es\",\"target\":\"en\",\"provider\":\"deepseek\",\"cached\":false}",
                     G.translates);
    } else if (!strcmp(method, "PUT") && !strcmp(path, "/rooms/r1/translation-preference")) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "{\"room_id\":\"r1\",\"translate_mode\":1,\"translate_peer_lang\":\"es\"}");
    } else if (post && !strcmp(path, "/link-previews/resolve")) {
        out->status = G.link_status ? G.link_status : 200;
        if (out->status == 200)
            snprintf(out->body, sizeof out->body,
                     "{\"status\":\"ok\",\"url\":\"https://example.com/a\",\"title\":\"Example\",\"description\":\"D\","
                     "\"site_name\":\"Ex\",\"image_url\":\"https://cos/x.png?sig\",\"image_width\":800,\"image_height\":400,"
                     "\"preview_token\":\"tok1\",\"extra\":1}");
    } else if (del && !strcmp(path, "/rooms/r1/messages")) {
        out->status = G.clear_status ? G.clear_status : 200;
        if (out->status == 200) snprintf(out->body, sizeof out->body, "{\"room_id\":\"r1\",\"deleted_count\":42}");
        else snprintf(out->body, sizeof out->body, "{\"code\":40301,\"message\":\"message.clear_group_owner_only\"}");
    }
    cc_mutex_unlock(&G.mu);
}

typedef struct {
    uint32_t kind;
    cc_req req;
    char payload[2048];
} rec;
typedef struct {
    rec ev[1500];
    int n;
} elog;

static void pump(cc_core *c, elog *L) {
    const cc_event *e;
    size_t n = cc_events_poll(c, &e);
    for (size_t i = 0; i < n && L->n < 1500; i++) {
        rec *r = &L->ev[L->n++];
        r->kind = e[i].kind;
        r->req = e[i].req;
        snprintf(r->payload, sizeof r->payload, "%s", e[i].payload_json);
    }
}

static int efind(const elog *L, uint32_t kind, const char *needle, int from) {
    for (int i = from; i < L->n; i++)
        if (L->ev[i].kind == kind && (!needle || strstr(L->ev[i].payload, needle))) return i;
    return -1;
}

static int efinal(const elog *L, cc_req req) {
    for (int i = 0; i < L->n; i++)
        if (L->ev[i].req == req && (L->ev[i].kind == CC_EV_DONE || L->ev[i].kind == CC_EV_FAILED)) return i;
    return -1;
}

#define WAIT(c, L, expr, ms)                                                   \
    do {                                                                       \
        uint64_t _end = cc_now_ms() + (uint64_t)(ms);                          \
        for (;;) {                                                             \
            pump(c, L);                                                        \
            if ((expr) || cc_now_ms() >= _end) break;                          \
            cc_sleep_ms(5);                                                    \
        }                                                                      \
    } while (0)

static char g_dir[1024];

typedef struct {
    testsrv *http;
    cc_core *c;
    char base[64];
} env;

static bool env_up(env *E) {
    memset(E, 0, sizeof *E);
    testsrv_handler = s_http;
    testsrv_handler_user = NULL;
    int hp = 0;
    E->http = testsrv_start(SRV_HTTP_FN, &hp);
    snprintf(E->base, sizeof E->base, "http://127.0.0.1:%d", hp);
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = E->base;
    cfg.data_dir = g_dir;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cfg.ui_language = "es";
    E->c = E->http ? cc_core_create(&cfg) : NULL;
    CHECK(E->c != NULL);
    return E->c != NULL;
}

static void env_down(env *E) {
    cc_core_destroy(E->c);
    if (E->http) testsrv_stop(E->http, NULL);
}

static bool login(env *E, elog *L) {
    int from = L->n;
    cc_req r = cc_auth_login(E->c, "alice", "pw");
    WAIT(E->c, L, efinal(L, r) >= 0, 5000);
    int i = efinal(L, r);
    CHECK(i >= 0 && L->ev[i].kind == CC_EV_DONE);
    if (i < 0 || L->ev[i].kind != CC_EV_DONE) return false;
    WAIT(E->c, L, efind(L, CC_EV_CHATS_SYNCED, NULL, from) >= 0, 5000);
    return true;
}

static int finish(env *E, elog *L, cc_req r) {
    CHECK(r != 0);
    WAIT(E->c, L, efinal(L, r) >= 0, 6000);
    return efinal(L, r);
}

static int done_ok(env *E, elog *L, cc_req r, const char *needle) {
    int i = finish(E, L, r);
    CHECK(i >= 0 && L->ev[i].kind == CC_EV_DONE);
    if (needle) CHECK(i >= 0 && has(L->ev[i].payload, needle));
    if (i >= 0 && (L->ev[i].kind != CC_EV_DONE || (needle && !has(L->ev[i].payload, needle))))
        fprintf(stderr, "  payload: %s\n", L->ev[i].payload);
    return i;
}

static int failed(env *E, elog *L, cc_req r, const char *needle) {
    int i = finish(E, L, r);
    CHECK(i >= 0 && L->ev[i].kind == CC_EV_FAILED);
    if (needle) CHECK(i >= 0 && has(L->ev[i].payload, needle));
    if (i >= 0 && needle && !has(L->ev[i].payload, needle)) fprintf(stderr, "  payload: %s\n", L->ev[i].payload);
    return i;
}

/* 改运行模式：改假服务端后重拉一次会话列表（通用设置随之更新） */
static void set_runtime(env *E, elog *L, int rt) {
    cc_mutex_lock(&G.mu);
    G.runtime = rt;
    cc_mutex_unlock(&G.mu);
    done_ok(E, L, cc_chat_list_sync(E->c), NULL);
}

void test_ct_core(void) {
    s_reset();
    snprintf(g_dir, sizeof g_dir, "%s" SEP ".." SEP "chattools-test", t_fixtures_dir);
    cc_path_remove_tree(g_dir);
    CHECK_INT(cc_path_mkdirs(g_dir), 0);
    env E;
    elog *L = calloc(1, sizeof *L);
    if (!L || !env_up(&E)) {
        free(L);
        return;
    }
    const char *opts[] = { "Sí", "No" };
    CHECK(cc_poll_create(E.c, "g1", "q", opts, 2, false) == 0); /* 未登录 */
    CHECK(cc_chat_clear(E.c, "r1") == 0);
    if (!login(&E, L)) {
        env_down(&E);
        free(L);
        return;
    }
    char line[300], body[300];

    /* 投票 */
    int i = done_ok(&E, L, cc_poll_create(E.c, "g1", " ¿Vamos? ", opts, 2, true), "\"message_id\":\"m9\"");
    s_last("POST /polls", line, body, sizeof line);
    CHECK_STR(body, "{\"room_id\":\"g1\",\"question\":\"¿Vamos?\",\"multiple\":true,\"options\":[\"Sí\",\"No\"]}");
    if (i >= 0) {
        CHECK(has(L->ev[i].payload, "\"multiple\":true,\"closed\":false"));
        CHECK(has(L->ev[i].payload, "\"total_votes\":3") && has(L->ev[i].payload, "\"my_option_ids\":[\"" O1 "\"]"));
        CHECK(!has(L->ev[i].payload, "bad id") && !has(L->ev[i].payload, "poll_id\":\"" P1 "\",\"label"));
    }
    i = done_ok(&E, L, cc_poll_load(E.c, P1), "\"label\":\"No\",\"position\":1,\"vote_count\":1");
    if (i >= 0) CHECK(!has(L->ev[i].payload, "\"message_id\":\"m9\",\"poll\"")); /* load 没有顶层 message_id */
    const char *mine[] = { O1, O2 };
    done_ok(&E, L, cc_poll_vote(E.c, P1, mine, 2), "{\"poll_id\":\"" P1 "\"}");
    s_last("POST /polls/" P1 "/vote", line, body, sizeof line);
    CHECK_STR(body, "{\"option_ids\":[\"" O1 "\",\"" O2 "\"]}");
    done_ok(&E, L, cc_poll_unvote(E.c, P1), NULL);
    CHECK_INT(s_count("DELETE /polls/" P1 "/vote"), 1);
    cc_mutex_lock(&G.mu);
    G.poll_status = 403;
    cc_mutex_unlock(&G.mu);
    failed(&E, L, cc_poll_close(E.c, P1), "\"status\":403");
    CHECK_INT(s_count("DELETE /polls/" P1), 2); /* 撤票 + 结束 */
    cc_mutex_lock(&G.mu);
    G.poll_status = 0;
    cc_mutex_unlock(&G.mu);
    CHECK(cc_poll_load(E.c, "a/b") == 0);
    CHECK(cc_poll_vote(E.c, P1, mine, 0) == 0);

    /* 搜索 */
    i = done_ok(&E, L, cc_msg_search(E.c, "r1", "  hola ", "text", 0, 0), "\"has_more\":true,\"next_offset\":2,\"total\":7");
    s_last("GET /messages/search", line, body, sizeof line);
    CHECK(has(line, "query=hola&room_id=r1&message_type=text&limit=50&offset=0"));
    if (i >= 0) CHECK(has(L->ev[i].payload, "\"sender_name\":\"Bob\",\"content\":\"hola mundo\"") && !has(L->ev[i].payload, "bad id"));
    done_ok(&E, L, cc_msg_search(E.c, NULL, "hola", NULL, 50, 20), "\"next_offset\":52");
    s_last("GET /messages/search", line, body, sizeof line);
    CHECK(has(line, "query=hola&limit=20&offset=50") && !has(line, "room_id"));
    CHECK(cc_msg_search(E.c, "r1", "   ", NULL, 0, 0) == 0);
    CHECK(cc_msg_search(E.c, "r1", "hola", "sticker", 0, 0) == 0);
    CHECK(cc_msg_search(E.c, "r1", "hola", NULL, -1, 0) == 0);
    CHECK(cc_msg_search(E.c, "r1", "hola", NULL, 0, 101) == 0);
    char q201[202];
    memset(q201, 'q', 201);
    q201[201] = 0;
    CHECK(cc_msg_search(E.c, "r1", q201, NULL, 0, 0) == 0);

    /* 翻译 */
    done_ok(&E, L, cc_translate_status(E.c), "{\"available\":true,\"provider\":\"deepseek\"}");
    int t0 = s_count("POST /translate");
    done_ok(&E, L, cc_translate_text(E.c, "hola", "es", "es", NULL, NULL, false), "\"text\":\"hola\",\"source\":\"es\"");
    CHECK_INT(s_count("POST /translate"), t0); /* 源与目标相同：不请求 */
    done_ok(&E, L, cc_translate_text(E.c, "hola", NULL, "en-US", "r1", "m1", false), "\"text\":\"hello 1\",\"source\":\"es\"");
    s_last("POST /translate", line, body, sizeof line);
    CHECK_STR(body, "{\"text\":\"hola\",\"source\":\"auto\",\"target\":\"en\"}");
    done_ok(&E, L, cc_translate_text(E.c, "hola", NULL, "en", "r1", "m1", false), "\"text\":\"hello 1\"");
    CHECK_INT(s_count("POST /translate"), t0 + 1); /* 按消息缓存命中 */
    done_ok(&E, L, cc_translate_text(E.c, "hola", NULL, "en", "r1", "m1", true), "\"text\":\"hello 2\",\"source\":\"es\"");
    s_last("POST /translate", line, body, sizeof line);
    CHECK(has(body, "\"refresh\":true"));
    done_ok(&E, L, cc_translate_text(E.c, "hola editado", NULL, "en", "r1", "m1", false), "\"text\":\"hello 3\""); /* 原文变了 */
    done_ok(&E, L, cc_translate_text(E.c, "hola", NULL, "en", NULL, NULL, false), "\"local\":false"); /* 没给消息：不缓存 */
    /* 带上下文：转发 context 数组，且不同上下文命中独立本地缓存键（不影响空上下文缓存） */
    done_ok(&E, L,
            cc_translate_text_ctx(E.c, "hola", NULL, "en", "r1", "m1", false,
                                  "[{\"role\":\"peer\",\"text\":\"Qué rica sopa\"}]"),
            "\"text\":\"hello 5\",\"source\":\"es\"");
    s_last("POST /translate", line, body, sizeof line);
    CHECK_STR(body, "{\"text\":\"hola\",\"source\":\"auto\",\"target\":\"en\",\"context\":[{\"role\":\"peer\",\"text\":\"Qué rica sopa\"}]}");
    done_ok(&E, L,
            cc_translate_text_ctx(E.c, "hola", NULL, "en", "r1", "m1", false,
                                  "[{\"role\":\"peer\",\"text\":\"Qué rica sopa\"}]"),
            "\"text\":\"hello 5\"");
    CHECK_INT(s_count("POST /translate"), t0 + 5); /* 相同上下文命中缓存 */
    done_ok(&E, L,
            cc_translate_text_ctx(E.c, "hola", NULL, "en", "r1", "m1", false,
                                  "[{\"role\":\"reply\",\"text\":\"Sobres rojos\"}]"),
            "\"text\":\"hello 6\"");
    CHECK_INT(s_count("POST /translate"), t0 + 6); /* 不同上下文不串用缓存 */
    done_ok(&E, L, cc_translate_text_ctx(E.c, "hola", NULL, "en", "r1", "m1", false, "[]"), "\"text\":\"hello 2\"");
    CHECK_INT(s_count("POST /translate"), t0 + 6); /* 空上下文仍命中原有本地缓存 */
    CHECK(cc_translate_text_ctx(E.c, "hola", NULL, "en", NULL, NULL, false, "not-json") == 0);
    CHECK(cc_translate_text_ctx(E.c, "hola", NULL, "en", NULL, NULL, false,
                                "[{\"role\":\"bad\",\"text\":\"x\"}]") == 0);
    CHECK(cc_translate_text_ctx(E.c, "hola", NULL, "en", NULL, NULL, false,
                                "[{\"text\":\"1\"},{\"text\":\"2\"},{\"text\":\"3\"},{\"text\":\"4\"},{\"text\":\"5\"},{\"text\":\"6\"},{\"text\":\"7\"}]") == 0);
    cc_mutex_lock(&G.mu);
    G.tr_status = 429;
    snprintf(G.tr_msg, sizeof G.tr_msg, "translation.rate_limited");
    cc_mutex_unlock(&G.mu);
    failed(&E, L, cc_translate_text(E.c, "otra", NULL, "en", NULL, NULL, false), "translation.rate_limited");
    cc_mutex_lock(&G.mu);
    G.tr_status = 0;
    cc_mutex_unlock(&G.mu);
    CHECK(cc_translate_text(E.c, "hola", "fr", "en", NULL, NULL, false) == 0);
    CHECK(cc_translate_text(E.c, "hola", NULL, "auto", NULL, NULL, false) == 0);
    CHECK(cc_translate_text(E.c, "  ", NULL, "en", NULL, NULL, false) == 0);
    CHECK(cc_translate_text(E.c, "hola", NULL, "en", "r1", NULL, false) == 0); /* 消息 ID 要和会话一起给 */
    char *big = malloc(5002);
    if (big) {
        memset(big, 'a', 5001);
        big[5001] = 0;
        CHECK(cc_translate_text(E.c, big, NULL, "en", NULL, NULL, false) == 0);
        big[5000] = 0;
        cc_req rb = cc_translate_text(E.c, big, NULL, "en", NULL, NULL, false);
        CHECK(rb != 0);
        done_ok(&E, L, rb, NULL);
        free(big);
    }

    /* 按会话翻译设置：会话列表重同步 */
    int chats = s_count("GET /chats");
    done_ok(&E, L, cc_room_translation_set(E.c, "r1", 1, "ES-mx"), "{\"room_id\":\"r1\",\"translate_mode\":1,\"translate_peer_lang\":\"es\"}");
    s_last("PUT /rooms/r1/translation-preference", line, body, sizeof line);
    CHECK_STR(body, "{\"mode\":1,\"peer_lang\":\"es\"}");
    WAIT(E.c, L, s_count("GET /chats") > chats, 3000);
    CHECK(s_count("GET /chats") > chats);
    CHECK(cc_room_translation_set(E.c, "r1", 3, NULL) == 0);
    CHECK(cc_room_translation_set(E.c, "r1", 0, "fr") == 0);
    done_ok(&E, L, cc_room_translation_set(E.c, "r1", 0, NULL), NULL);
    s_last("PUT /rooms/r1/translation-preference", line, body, sizeof line);
    CHECK_STR(body, "{\"mode\":0,\"peer_lang\":null}");

    /* 链接预览 */
    i = done_ok(&E, L, cc_link_preview_resolve(E.c, " https://example.com/a#x "), "\"status\":\"ok\"");
    s_last("POST /link-previews/resolve", line, body, sizeof line);
    CHECK_STR(body, "{\"url\":\"https://example.com/a#x\"}");
    if (i >= 0) CHECK(has(L->ev[i].payload, "\"preview_token\":\"tok1\"") && has(L->ev[i].payload, "\"image_width\":800") &&
                      !has(L->ev[i].payload, "extra"));
    CHECK(cc_link_preview_resolve(E.c, "ftp://x") == 0);
    cc_mutex_lock(&G.mu);
    G.link_status = 404;
    cc_mutex_unlock(&G.mu);
    done_ok(&E, L, cc_link_preview_resolve(E.c, "https://example.com"), "{\"status\":\"unsupported\"}");
    cc_mutex_lock(&G.mu);
    G.link_status = 429;
    cc_mutex_unlock(&G.mu);
    failed(&E, L, cc_link_preview_resolve(E.c, "https://example.com"), "\"status\":429");
    cc_mutex_lock(&G.mu);
    G.link_status = 0;
    cc_mutex_unlock(&G.mu);

    /* 清空 */
    chats = s_count("GET /chats");
    done_ok(&E, L, cc_chat_clear(E.c, "r1"), "{\"room_id\":\"r1\",\"deleted_count\":42}");
    WAIT(E.c, L, s_count("GET /chats") > chats, 3000);
    CHECK(s_count("GET /chats") > chats);
    cc_mutex_lock(&G.mu);
    G.clear_status = 403;
    cc_mutex_unlock(&G.mu);
    failed(&E, L, cc_chat_clear(E.c, "r1"), "clear_group_owner_only");
    CHECK(cc_chat_clear(E.c, "") == 0);

    /* 加密：搜索不发请求、翻译状态不可用；仅转发：搜索不发请求、翻译不落盘 */
    set_runtime(&E, L, 2);
    int s0 = s_count("GET /messages/search");
    done_ok(&E, L, cc_msg_search(E.c, "r1", "hola", NULL, 0, 0), "\"unavailable\":\"e2ee\"");
    done_ok(&E, L, cc_translate_status(E.c), "\"available\":false,\"reason\":\"e2ee\"");
    set_runtime(&E, L, 1);
    done_ok(&E, L, cc_msg_search(E.c, "r1", "hola", NULL, 0, 0), "\"unavailable\":\"relay_only\"");
    CHECK_INT(s_count("GET /messages/search"), s0);
    t0 = s_count("POST /translate");
    done_ok(&E, L, cc_translate_text(E.c, "relay", NULL, "en", "r1", "m2", false), "\"local\":false");
    done_ok(&E, L, cc_translate_text(E.c, "relay", NULL, "en", "r1", "m2", false), "\"local\":false"); /* 没落盘：再请求 */
    CHECK_INT(s_count("POST /translate"), t0 + 2);
    set_runtime(&E, L, 0);

    /* 退出时进行中的搜索以取消结束 */
    cc_mutex_lock(&G.mu);
    G.search_delay = 500;
    cc_mutex_unlock(&G.mu);
    cc_req sr = cc_msg_search(E.c, "r1", "hola", NULL, 0, 0);
    WAIT(E.c, L, s_count("GET /messages/search") > s0, 3000);
    CHECK(cc_cancel(E.c, sr));
    failed(&E, L, sr, "cancelled");
    cc_mutex_lock(&G.mu);
    G.search_delay = 0;
    G.tr_delay = 600;
    cc_mutex_unlock(&G.mu);
    /* 独立翻译线程池：慢 POST /translate 不阻塞主 worker 线程；且在途翻译支持 cc_cancel */
    int t_before = s_count("POST /translate");
    cc_req slow_tr = cc_translate_text(E.c, "muy lento", NULL, "en", NULL, NULL, false);
    WAIT(E.c, L, s_count("POST /translate") > t_before, 3000);
    cc_req fast_st = cc_translate_status(E.c);
    done_ok(&E, L, fast_st, "{\"available\":true");
    bool slow_done = false;
    for (int k = 0; k < L->n; k++)
        if (L->ev[k].req == slow_tr && L->ev[k].kind == CC_EV_DONE) slow_done = true;
    CHECK(!slow_done); /* 主线程命令先于慢翻译返回 */
    CHECK(cc_cancel(E.c, slow_tr));
    failed(&E, L, slow_tr, "cancelled");
    cc_mutex_lock(&G.mu);
    G.tr_delay = 0;
    cc_mutex_unlock(&G.mu);
    (void)i;
    env_down(&E);
    free(L);
    cc_path_remove_tree(g_dir);
}

/* ---------------------------------------------------------------- poll_update 推送 */

static struct {
    char push[4][300];
    int n, authed;
} W;

static void s_ws(void *user, int idx, const char *head, wsconn *c) {
    (void)user;
    (void)head;
    if (wsc_accept(c) != 0) return;
    char buf[2048];
    if (wsc_wait_text(c, "\"type\":\"auth\"", buf, sizeof buf, 3000) != 1) return;
    char m[160];
    snprintf(m, sizeof m, "{\"type\":\"authed\",\"user_id\":\"u1\",\"conn_id\":\"c%d\"}", idx);
    if (wsc_send_text(c, m) != 0) return;
    cc_mutex_lock(&G.mu);
    W.authed++;
    cc_mutex_unlock(&G.mu);
    for (;;) {
        static char out[4][300];
        cc_mutex_lock(&G.mu);
        int n = W.n;
        for (int i = 0; i < n; i++) memcpy(out[i], W.push[i], sizeof out[i]);
        W.n = 0;
        cc_mutex_unlock(&G.mu);
        for (int i = 0; i < n; i++) wsc_send_text(c, out[i]);
        int r = wsc_recv(c, buf, sizeof buf, 20);
        if (r < 0) return;
        if (r == 1 && strstr(buf, "\"type\":\"ping\"")) wsc_send_text(c, "{\"type\":\"pong\"}");
    }
}

static void w_push(const char *t) {
    cc_mutex_lock(&G.mu);
    if (W.n < 4) snprintf(W.push[W.n++], sizeof W.push[0], "%s", t);
    cc_mutex_unlock(&G.mu);
}

void test_ct_poll_push(void) {
    s_reset();
    memset(&W, 0, sizeof W);
    snprintf(g_dir, sizeof g_dir, "%s" SEP ".." SEP "chattools-poll-test", t_fixtures_dir);
    cc_path_remove_tree(g_dir);
    CHECK_INT(cc_path_mkdirs(g_dir), 0);
    elog *L = calloc(1, sizeof *L);
    testsrv_handler = s_http;
    testsrv_handler_user = NULL;
    int hp = 0, wp = 0;
    testsrv *http = testsrv_start(SRV_HTTP_FN, &hp);
    wssrv *ws = wssrv_start(s_ws, NULL, &wp);
    char base[64], url[64];
    snprintf(base, sizeof base, "http://127.0.0.1:%d", hp);
    snprintf(url, sizeof url, "ws://127.0.0.1:%d/ws", wp);
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = base;
    cfg.ws_url = url;
    cfg.data_dir = g_dir;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cfg.ui_language = "es";
    env E;
    memset(&E, 0, sizeof E);
    E.c = L && http && ws ? cc_core_create(&cfg) : NULL;
    CHECK(E.c != NULL);
    if (!E.c) goto out;
    char cached[2048];
    CHECK_INT(cc_poll_cached(E.c, P1, cached, sizeof cached), 0); /* 未登录：没有缓存 */
    if (!login(&E, L)) goto out;
    CHECK_INT(cc_poll_cached(E.c, P1, cached, sizeof cached), 0);
    CHECK_INT(cc_poll_cached(E.c, "a/b", cached, sizeof cached), CC_ERR_INVALID);
    done_ok(&E, L, cc_poll_load(E.c, P1), "\"vote_count\":2"); /* load 写入缓存 */
    int n = cc_poll_cached(E.c, P1, cached, sizeof cached);
    CHECK(n > 0 && has(cached, "\"vote_count\":2") && has(cached, "\"question\":\"¿Vamos?\""));
    CHECK_INT(cc_poll_cached(E.c, P1, cached, 8), CC_ERR_TOO_BIG);

    CHECK_INT(cc_ws_start(E.c), 0);
    cc_mutex_lock(&G.mu);
    int authed = W.authed;
    cc_mutex_unlock(&G.mu);
    for (int k = 0; k < 1000 && !authed; k++) {
        cc_sleep_ms(5);
        pump(E.c, L);
        cc_mutex_lock(&G.mu);
        authed = W.authed;
        cc_mutex_unlock(&G.mu);
    }
    CHECK(authed >= 1);
    int g0 = s_count("GET /polls/" P1);
    cc_mutex_lock(&G.mu);
    G.poll_bump = 1;
    cc_mutex_unlock(&G.mu);
    w_push("{\"type\":\"poll_update\",\"room_id\":\"g1\",\"poll_id\":\"" P1 "\"}");
    WAIT(E.c, L, efind(L, CC_EV_POLL_UPDATE, NULL, 0) >= 0, 5000);
    int i = efind(L, CC_EV_POLL_UPDATE, NULL, 0);
    CHECK(i >= 0);
    if (i >= 0) {
        CHECK_INT((int)L->ev[i].req, 0);
        CHECK(has(L->ev[i].payload, "{\"poll_id\":\"" P1 "\",\"room_id\":\"g1\",\"result\":{\"poll\":"));
        CHECK(has(L->ev[i].payload, "\"vote_count\":9") && has(L->ev[i].payload, "\"total_votes\":10"));
    }
    CHECK_INT(s_count("GET /polls/" P1), g0 + 1);
    CHECK(efind(L, CC_EV_WS_EVENT, "poll_update", 0) >= 0); /* 原文照常推出 */
    n = cc_poll_cached(E.c, P1, cached, sizeof cached);
    CHECK(n > 0 && has(cached, "\"vote_count\":9")); /* 缓存已更新 */
    /* 拉取失败：缓存作废，result 为 null */
    cc_mutex_lock(&G.mu);
    G.poll_status = 404;
    cc_mutex_unlock(&G.mu);
    int from = L->n;
    w_push("{\"type\":\"poll_update\",\"room_id\":\"g1\",\"poll_id\":\"" P1 "\"}");
    WAIT(E.c, L, efind(L, CC_EV_POLL_UPDATE, NULL, from) >= 0, 5000);
    i = efind(L, CC_EV_POLL_UPDATE, "\"result\":null", from);
    CHECK(i >= 0);
    CHECK_INT(cc_poll_cached(E.c, P1, cached, sizeof cached), 0);
    /* 缺字段的推送忽略 */
    from = L->n;
    int g1 = s_count("GET /polls/");
    w_push("{\"type\":\"poll_update\",\"room_id\":\"g1\"}");
    for (int k = 0; k < 40; k++) {
        cc_sleep_ms(5);
        pump(E.c, L);
    }
    CHECK_INT(efind(L, CC_EV_POLL_UPDATE, NULL, from), -1);
    CHECK_INT(s_count("GET /polls/"), g1);
out:
    if (E.c) cc_core_destroy(E.c);
    if (ws) wssrv_stop(ws);
    if (http) testsrv_stop(http, NULL);
    free(L);
    cc_path_remove_tree(g_dir);
}
