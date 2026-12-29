/* 待修清单里延后的低危项回归（2026-12-10）：服务端 JSON 缓冲增长、隐私政策语言竞态、名片链接超长、id 列表载入、
 * 临时文件用完即删、贴纸包边界与最近使用上限、输入防抖、图片失败条目重新请求。全部走 bridge 与纯逻辑，不开窗口。
 * 夹具 t041.json（带本人 self），数据来源在其上覆盖需要的回调。 */
#include "bridge.h"
#include "bridge_account.h"
#include "bridge_friends.h"
#include "bridge_internal.h"
#include "bridge_usersettings.h"
#include "fake/fake_core.h"
#include "fake/fake_core_internal.h"
#include "paths.h"
#include "platform/platform_common.h"
#include "ui/debounce.h"
#include "ui/idlist.h"
#include "ui/imglru.h"
#include "ui_check.h"

#include <stdlib.h>
#include <string.h>

#include "test_alloc.h"

static double T;
static void open_b(fake_core **fk_out, bridge_source *src) {
    char path[2048], err[256];
    chatly_fixture_path("t041.json", path, sizeof path);
    fake_core *fk = fake_core_load(path, err, sizeof err);
    if (!fk) fprintf(stderr, "  夹具加载失败：%s\n", err);
    *fk_out = fk;
    if (fk) fake_core_source(fk, src);
}
static bridge *create(fake_core *fk, bridge_source *src) {
    (void)fk;
    bridge *b = bridge_create(src);
    T = 0;
    if (b) bridge_sync(b, 0);
    return b;
}
static void close_b(bridge *b, fake_core *fk) {
    bridge_destroy(b);
    fake_core_destroy(fk);
}
static void ev_send(bridge *b, int kind, cc_req req, const char *payload) {
    cc_event ev = { .kind = (uint32_t)kind, .req = req, .code = 0, .message = "", .payload_json = payload ? payload : "" };
    br_us_on_event(b, &ev);
    br_acct_on_event(b, &ev);
}

/* ------------------------------------------------------------------ 1. 服务端 JSON 缓冲增长 */
static int g_us_calls;
static size_t g_us_pad = 30000;
static cc_req us_nop(void *c) { (void)c; return 0; }
static int us_get(void *c, char *buf, size_t cap) {
    (void)c;
    g_us_calls++;
    size_t pad = g_us_pad;
    size_t need = pad + 128;
    char *js = malloc(need);
    if (!js) return CC_ERR_NOMEM;
    int n = snprintf(js, need, "{\"supported\":true,\"settings\":{\"notify_group\":false,\"pad\":\"");
    memset(js + n, 'x', pad);
    n += (int)pad;
    n += snprintf(js + n, need - (size_t)n, "\"}}");
    int rc;
    if ((size_t)n >= cap) rc = CC_ERR_TOO_BIG;
    else {
        memcpy(buf, js, (size_t)n + 1);
        rc = n;
    }
    free(js);
    return rc;
}
static cc_req us_policy(void *c, const char *lang);
static cc_req us_patch(void *c, const char *j) { (void)c; (void)j; return 0; }
static cc_req us_reset(void *c) { (void)c; return 0; }
static cc_req us_exc_load(void *c, int r) { (void)c; (void)r; return 0; }
static cc_req us_exc_set(void *c, int r, const char *a, const char *n) { (void)c; (void)r; (void)a; (void)n; return 0; }
static cc_req g_policy_next = 101;
static char g_policy_lang[8];
static cc_req us_policy(void *c, const char *lang) {
    (void)c;
    snprintf(g_policy_lang, sizeof g_policy_lang, "%s", lang ? lang : "");
    return g_policy_next++;
}
static const bridge_us_ops US_OPS = { us_nop, us_get, us_patch, us_reset, us_exc_load, us_exc_set, us_policy, NULL };

void test_lowfix_us_grow(void) {
    fake_core *fk;
    bridge_source src;
    open_b(&fk, &src);
    if (!fk) { CHECK(fk != NULL); return; }
    src.usersettings = &US_OPS;
    bridge *b = create(fk, &src);
    CHECK(b != NULL);
    if (!b) { fake_core_destroy(fk); return; }
    /* 30 KB 的设置：8 KB 放不下，换更大的缓冲区重取，notify_group 取到服务端的 false（不是截断后解析失败的默认值） */
    bridge_us_ensure(b);
    g_us_calls = 0;
    g_us_pad = 30000;
    ev_send(b, CC_EV_USER_SETTINGS, 0, "{}");
    br_us_sync(b);
    CHECK(g_us_calls == 2);   /* 8 KB 失败，64 KB 成功 */
    CHECK(bridge_us(b)->notify_group == false);
    /* 5 MB：超过 4 MB 上限，最多试 4 次就放弃，不死循环、不解析截断的 JSON */
    g_us_calls = 0;
    g_us_pad = (size_t)5 << 20;
    ev_send(b, CC_EV_USER_SETTINGS, 0, "{}");
    br_us_sync(b);
    CHECK(g_us_calls == 4);
    g_us_pad = 30000;
    close_b(b, fk);
}

/* ------------------------------------------------------------------ 2. 隐私政策切换语言：旧语言的迟到结果不覆盖新语言 */
void test_lowfix_policy_race(void) {
    fake_core *fk;
    bridge_source src;
    open_b(&fk, &src);
    if (!fk) { CHECK(fk != NULL); return; }
    src.usersettings = &US_OPS;
    bridge *b = create(fk, &src);
    if (!b) { CHECK(b != NULL); fake_core_destroy(fk); return; }
    g_policy_next = 101;
    bridge_us_policy_load(b, "zh");   /* req 101 */
    bridge_us_policy_load(b, "en");   /* req 102：切换语言 */
    CHECK(strcmp(g_policy_lang, "en") == 0 && bridge_us_policy(b)->state == VM_LOAD_LOADING);
    /* 旧语言（zh）的结果先到：丢弃，仍在等 en */
    ev_send(b, CC_EV_DONE, 101, "{\"title\":\"ZH\",\"content\":\"zh text\"}");
    CHECK(bridge_us_policy(b)->state == VM_LOAD_LOADING && bridge_us_policy(b)->content == NULL);
    /* 新语言的结果到：就绪 */
    ev_send(b, CC_EV_DONE, 102, "{\"title\":\"EN\",\"content\":\"en text\"}");
    CHECK(bridge_us_policy(b)->state == VM_LOAD_READY);
    CHECK_STR(bridge_us_policy(b)->content, "en text");
    /* 反过来：新语言先到，旧语言的迟到结果也不能盖掉 */
    g_policy_next = 201;
    bridge_us_policy_load(b, "zh");   /* 201 */
    bridge_us_policy_load(b, "es");   /* 202 */
    ev_send(b, CC_EV_DONE, 202, "{\"title\":\"ES\",\"content\":\"es text\"}");
    ev_send(b, CC_EV_DONE, 201, "{\"title\":\"ZH\",\"content\":\"zh text\"}");
    CHECK(bridge_us_policy(b)->state == VM_LOAD_READY);
    CHECK_STR(bridge_us_policy(b)->content, "es text");
    /* 旧语言的失败也不能把新语言的加载中改成失败 */
    g_policy_next = 301;
    bridge_us_policy_load(b, "zh");   /* 301 */
    bridge_us_policy_load(b, "en");   /* 302 */
    ev_send(b, CC_EV_FAILED, 301, "{\"fail\":1}");
    CHECK(bridge_us_policy(b)->state == VM_LOAD_LOADING);
    close_b(b, fk);
}

/* ------------------------------------------------------------------ 3. 名片链接超长 */
void test_lowfix_card_link(void) {
    char tok[132];
    CHECK(bridge_qr_token_parse("https://x.example/u/abc_DEF-1", tok, sizeof tok));
    CHECK_STR(tok, "abc_DEF-1");
    /* 令牌 128 字节通过、129 字节判无效（不截成 128 字节去查） */
    char tk128[129], tk129[130], link[700];
    memset(tk128, 'a', 128);
    tk128[128] = 0;
    memset(tk129, 'a', 129);
    tk129[129] = 0;
    snprintf(link, sizeof link, "https://x.example/u/%s", tk128);
    CHECK(bridge_qr_token_parse(link, tok, sizeof tok) && strlen(tok) == 128);
    snprintf(link, sizeof link, "https://x.example/u/%s", tk129);
    CHECK(!bridge_qr_token_parse(link, tok, sizeof tok));
    /* 令牌合法但整条链接超长（带一长串查询）：超过 BRIDGE_CARD_LINK_MAX 判无效，恰好等于上限仍有效 */
    size_t base = strlen("https://x.example/u/tok?q=");
    char *big = malloc(BRIDGE_CARD_LINK_MAX + 64);
    CHECK(big != NULL);
    if (big) {
        snprintf(big, BRIDGE_CARD_LINK_MAX + 64, "https://x.example/u/tok?q=");
        memset(big + base, 'q', BRIDGE_CARD_LINK_MAX - base);
        big[BRIDGE_CARD_LINK_MAX] = 0;
        CHECK(bridge_qr_token_parse(big, tok, sizeof tok));
        CHECK_STR(tok, "tok");
        big[BRIDGE_CARD_LINK_MAX] = 'q';
        big[BRIDGE_CARD_LINK_MAX + 1] = 0;
        CHECK(!bridge_qr_token_parse(big, tok, sizeof tok));
        free(big);
    }
    /* 缓冲不够放令牌也判无效 */
    char small[4];
    CHECK(!bridge_qr_token_parse("https://x.example/u/abcdef", small, sizeof small));
    /* 页面缓冲 2×BRIDGE_SEARCH_MAX 必须放得下上限内的任何链接（含结尾 0） */
    CHECK(BRIDGE_CARD_LINK_MAX < BRIDGE_SEARCH_MAX * 2);
}

/* ------------------------------------------------------------------ strdup 内存不足注入（src/test_alloc.h，只在 ui_tests 里生效） */
static int g_dup_fail_at = -1;   /* 第几次复制（从 0 起）返回 NULL；-1 不注入 */
static int g_dup_calls;
char *chatly_test_strdup(const char *s) {
    int i = g_dup_calls++;
    if (g_dup_fail_at >= 0 && i == g_dup_fail_at) return NULL;
    return strdup(s);
}
static void dup_inject(int at) { g_dup_calls = 0; g_dup_fail_at = at; }

/* ------------------------------------------------------------------ 4. id 列表载入 */
void test_lowfix_idlist(void) {
    char *a[4] = { 0 };
    int n = 0;
    const char *src[6] = { "r1", NULL, "r2", "r3", "r4", "r5" };
    /* 超过 max（4）的与 NULL 项整条跳过：不存截断或 NULL 的项 */
    int skipped = idl_load(a, &n, 4, src, 6);
    CHECK(n == 4 && skipped == 2);
    CHECK_STR(a[0], "r1");
    CHECK_STR(a[1], "r2");
    CHECK_STR(a[2], "r3");
    CHECK_STR(a[3], "r4");
    for (int i = 0; i < n; i++) CHECK(a[i] != NULL);
    /* 满了不能再加；已有的可以删；删后又能加 */
    CHECK(!idl_toggle(a, &n, 4, "r9") && n == 4);
    CHECK(idl_toggle(a, &n, 4, "r2") && n == 3 && !idl_has(a, n, "r2"));
    CHECK(idl_toggle(a, &n, 4, "r9") && n == 4 && idl_has(a, n, "r9"));
    /* 重新载入会先清掉旧的 */
    const char *two[2] = { "x", "y" };
    CHECK(idl_load(a, &n, 4, two, 2) == 0 && n == 2 && idl_has(a, n, "x") && !idl_has(a, n, "r1"));
    CHECK(idl_load(a, &n, 4, NULL, 0) == 0 && n == 0);
    idl_clear(a, &n);
}

/* strdup 失败：ids_load 整条跳过，不存 NULL、不存截断值，已存的不受影响；toggle 失败返回 false 且数量不变 */
void test_lowfix_idlist_oom(void) {
    char *a[4] = { 0 };
    int n = 0;
    const char *src[3] = { "r1", "r2", "r3" };
    dup_inject(1);   /* 第二条复制失败 */
    int skipped = idl_load(a, &n, 4, src, 3);
    dup_inject(-1);
    CHECK(skipped == 1 && n == 2);
    CHECK_STR(a[0], "r1");
    CHECK_STR(a[1], "r3");
    CHECK(!idl_has(a, n, "r2"));
    dup_inject(0);
    CHECK(!idl_toggle(a, &n, 4, "r9") && n == 2 && !idl_has(a, n, "r9"));
    dup_inject(-1);
    CHECK(idl_toggle(a, &n, 4, "r9") && n == 3 && idl_has(a, n, "r9"));
    /* 全部失败：n 为 0，没有残留 */
    idl_clear(a, &n);
    for (int i = 0; i < 3; i++) {
        dup_inject(0);
        CHECK(idl_load(a, &n, 4, src + i, 1) == 1 && n == 0);
    }
    dup_inject(-1);
    idl_clear(a, &n);
}

/* 假核心的分组房间 id 列表：复制失败的一项跳过，其余照存，写回的 JSON 没有 null 也没有截断的 id */
void test_lowfix_fake_folders_oom(void) {
    fake_core *fk;
    bridge_source src;
    open_b(&fk, &src);
    CHECK(fk != NULL && src.folder_create != NULL);
    if (!fk) return;
    dup_inject(1);   /* include 的第二项失败 */
    cc_req req = src.folder_create(src.core, "{\"name\":\"oom\",\"include_room_ids\":[\"room-aa\",\"room-bb\",\"room-cc\"],\"exclude_room_ids\":[\"room-dd\"]}");
    dup_inject(-1);
    CHECK(req != 0);
    const char *js = fk->folders_json;
    CHECK(js != NULL);
    if (js) {
        CHECK(strstr(js, "room-aa") && strstr(js, "room-cc") && strstr(js, "room-dd"));
        CHECK(!strstr(js, "room-bb") && !strstr(js, "null"));
        CHECK(!strstr(js, "\"room-a\"") && !strstr(js, "room-b\""));
    }
    fake_core_destroy(fk);
}

/* ------------------------------------------------------------------ 5. 临时文件用完即删（头像裁剪图、反馈 zip） */
static int g_tmp_seq;
static void tmp_name(char *out, size_t cap, const char *tag) { snprintf(out, cap, "lowfix-%s-%d-%d.tmp", tag, (int)(size_t)out % 9973, ++g_tmp_seq); }
static bool tmp_make(const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    fputs("x", f);
    fclose(f);
    return true;
}
static bool tmp_exists(const char *path) { return plat_file_kind(path, NULL) == PLAT_FILE_REGULAR; }

static cc_req g_acct_req;      /* avatar / feedback 提交返回的请求号，0 = 来源不受理 */
static cc_req g_me_req = 9;
static int g_me_pad = 20000;
static cc_req ac_me_load(void *c, const char *u) { (void)c; (void)u; return g_me_req; }
static int ac_me_get(void *c, const char *u, char *buf, size_t cap) {
    (void)c; (void)u;
    size_t need = (size_t)g_me_pad + 128;
    char *js = malloc(need);
    if (!js) return CC_ERR_NOMEM;
    int n = snprintf(js, need, "{\"nickname\":\"BigNick\",\"signature\":\"");
    memset(js + n, 's', (size_t)g_me_pad);
    n += g_me_pad;
    n += snprintf(js + n, need - (size_t)n, "\"}");
    int rc = (size_t)n >= cap ? CC_ERR_TOO_BIG : n;
    if (rc > 0) memcpy(buf, js, (size_t)n + 1);
    free(js);
    return rc;
}
static cc_req ac_avatar(void *c, const char *p) { (void)c; (void)p; return g_acct_req; }
static cc_req ac_feedback(void *c, const cc_feedback *in) { (void)c; (void)in; return g_acct_req; }
static const bridge_acct_ops AC_OPS = { ac_me_load, ac_me_get, NULL, ac_avatar, NULL, NULL, NULL, NULL, NULL, NULL, ac_feedback, NULL };

void test_lowfix_acct_tmp_files(void) {
    fake_core *fk;
    bridge_source src;
    open_b(&fk, &src);
    if (!fk) { CHECK(fk != NULL); return; }
    src.account = &AC_OPS;
    bridge *b = create(fk, &src);
    if (!b) { CHECK(b != NULL); fake_core_destroy(fk); return; }
    char av[128], lg[128], shot[128];
    /* 头像：提交后文件还在（核心要读），结果回来（成功）后删除 */
    tmp_name(av, sizeof av, "avatar");
    CHECK(tmp_make(av));
    g_acct_req = 7;
    CHECK(bridge_acct_avatar_set(b, av));
    CHECK(tmp_exists(av));
    ev_send(b, CC_EV_DONE, 7, "{}");
    CHECK(!tmp_exists(av));
    /* 失败也删 */
    CHECK(tmp_make(av));
    g_acct_req = 8;
    CHECK(bridge_acct_avatar_set(b, av) && tmp_exists(av));
    ev_send(b, CC_EV_FAILED, 8, "{\"fail\":1}");
    CHECK(!tmp_exists(av));
    /* 来源不受理（返回 0）：当场删 */
    CHECK(tmp_make(av));
    g_acct_req = 0;
    CHECK(!bridge_acct_avatar_set(b, av));
    CHECK(!tmp_exists(av));
    /* 反馈：日志 zip 用完即删，用户自己的截图不删 */
    tmp_name(lg, sizeof lg, "log");
    tmp_name(shot, sizeof shot, "shot");
    CHECK(tmp_make(lg) && tmp_make(shot));
    const char *shots[1] = { shot };
    g_acct_req = 11;
    CHECK(bridge_acct_feedback(b, "hello", NULL, "other", shots, 1, lg, NULL));
    CHECK(tmp_exists(lg) && tmp_exists(shot));
    ev_send(b, CC_EV_DONE, 11, "{}");
    CHECK(!tmp_exists(lg) && tmp_exists(shot));
    /* 反馈被拒（内容为空）：日志也删 */
    CHECK(tmp_make(lg));
    CHECK(!bridge_acct_feedback(b, "", NULL, "other", NULL, 0, lg, NULL));
    CHECK(!tmp_exists(lg));
    /* 在途时退出（bridge 销毁）：临时文件也不留 */
    CHECK(tmp_make(lg));
    g_acct_req = 12;
    CHECK(bridge_acct_feedback(b, "hello", NULL, "other", NULL, 0, lg, NULL) && tmp_exists(lg));
    close_b(b, fk);
    CHECK(!tmp_exists(lg));
    plat_remove_file(shot);
    CHECK(!tmp_exists(shot));
    /* plat_remove_file：不存在也算成功，空路径失败 */
    CHECK(plat_remove_file(shot) && !plat_remove_file(NULL) && !plat_remove_file(""));
}

void test_lowfix_me_grow(void) {
    fake_core *fk;
    bridge_source src;
    open_b(&fk, &src);
    if (!fk) { CHECK(fk != NULL); return; }
    src.account = &AC_OPS;
    bridge *b = create(fk, &src);
    if (!b) { CHECK(b != NULL); fake_core_destroy(fk); return; }
    g_me_pad = 20000;   /* 超过 8 KB：换更大的缓冲区重取 */
    bridge_acct_me_load(b);
    ev_send(b, CC_EV_DONE, g_me_req, "{}");
    CHECK(bridge_acct_me(b)->state == VM_LOAD_READY);
    CHECK_STR(bridge_acct_me(b)->nickname, "BigNick");
    close_b(b, fk);
}

/* ------------------------------------------------------------------ 6. 贴纸包边界 */
enum { PK_MANY_PACKS, PK_ONE_HUGE };
static int g_pk_mode;
static int g_pk_calls;
static char g_pk_kw[400];
static cc_req pk_load(void *c) { (void)c; return 31; }
static cc_req pk_avail(void *c) { (void)c; return 32; }
static cc_req pk_search(void *c, const char *kw) { (void)c; snprintf(g_pk_kw, sizeof g_pk_kw, "%s", kw); return 33; }
static int pk_get(void *c, char *buf, size_t cap) {
    (void)c;
    g_pk_calls++;
    int packs = g_pk_mode == PK_MANY_PACKS ? 250 : 1, items = g_pk_mode == PK_MANY_PACKS ? 8 : 5000;
    size_t need = (size_t)packs * ((size_t)items * 120 + 600) + 64;
    char *js = malloc(need);
    if (!js) return CC_ERR_NOMEM;
    size_t n = (size_t)snprintf(js, need, "{\"source\":\"server\",\"packs\":[");
    for (int p = 0; p < packs; p++) {
        n += (size_t)snprintf(js + n, need - n, "%s{\"id\":\"pk%03d\",\"name\":\"Pack %d\",\"description\":\"d\",\"icon_object_key\":\"i%d\",\"items\":[", p ? "," : "", p, p, p);
        for (int i = 0; i < items; i++)
            n += (size_t)snprintf(js + n, need - n, "%s{\"id\":\"it%d-%d\",\"name\":\"n\",\"image_object_key\":\"k%d-%d\"}", i ? "," : "", p, i, p, i);
        n += (size_t)snprintf(js + n, need - n, "]}");
    }
    n += (size_t)snprintf(js + n, need - n, "]}");
    int rc = n >= cap ? CC_ERR_TOO_BIG : (int)n;
    if (rc > 0) memcpy(buf, js, n + 1);
    free(js);
    return rc;
}
static bridge *pk_bridge(fake_core **fk, int mode) {
    g_pk_mode = mode;
    g_pk_calls = 0;
    bridge_source src;
    open_b(fk, &src);
    if (!*fk) return NULL;
    src.sticker_packs_load = pk_load;
    src.sticker_packs_get = pk_get;
    src.sticker_packs_available = pk_avail;
    src.sticker_packs_search = pk_search;
    return create(*fk, &src);
}

void test_lowfix_stkpack_bounds(void) {
    fake_core *fk;
    bridge *b = pk_bridge(&fk, PK_MANY_PACKS);
    if (!b) { CHECK(b != NULL); if (fk) fake_core_destroy(fk); return; }
    /* 250 个包：只留前 BRIDGE_PACKS_MAX（200）个，前 200 个的贴纸完整；JSON 超过起始缓冲，要增长重取 */
    const bridge_pack *mine = NULL;
    int n = bridge_my_packs(b, &mine);
    CHECK(n == BRIDGE_PACKS_MAX && mine != NULL);
    CHECK(g_pk_calls >= 2);
    if (mine && n == BRIDGE_PACKS_MAX) {
        CHECK_STR(mine[0].id, "pk000");
        CHECK_STR(mine[BRIDGE_PACKS_MAX - 1].id, "pk199");
        CHECK(mine[BRIDGE_PACKS_MAX - 1].count == 8);
        const bridge_pack_item *its = bridge_pack_items(b, BRIDGE_PACKS_MAX - 1);
        CHECK(its && strcmp(its[7].id, "it199-7") == 0);
        CHECK(bridge_pack_items(b, BRIDGE_PACKS_MAX) == NULL);   /* 越界 */
        CHECK(bridge_pack_has_item(b, "pk199", "it199-1", NULL) && !bridge_pack_has_item(b, "pk200", "it200-0", NULL));
    }
    close_b(b, fk);
    /* 一个包 5000 个贴纸（约 700 KB JSON）：全部保留，最后一个能按 id 找到 */
    b = pk_bridge(&fk, PK_ONE_HUGE);
    if (!b) { CHECK(b != NULL); return; }
    n = bridge_my_packs(b, &mine);
    CHECK(n == 1 && mine && mine[0].count == 5000);
    CHECK(bridge_pack_has_item(b, "pk000", "it0-4999", NULL) && !bridge_pack_has_item(b, "pk000", "it0-5000", NULL));
    /* 商店搜索关键字：超过 256 字节的截到字符边界（不切断多字节字符），去首尾空白 */
    char kw[400];
    kw[0] = ' ';
    size_t k = 1;
    while (k + 3 < 300) { memcpy(kw + k, "\xe4\xb8\xad", 3); k += 3; }   /* 300 字节内的 “中” */
    kw[k] = 0;
    bridge_catalog_query(b, kw, true);
    CHECK(strlen(g_pk_kw) <= 256 && strlen(g_pk_kw) > 0 && strlen(g_pk_kw) % 3 == 0);
    close_b(b, fk);
}

/* 最近使用的贴纸上限：载入超过 BRIDGE_RECENT_STICKER_MAX 的只留前面的，写回再读保持 */
void test_lowfix_recent_sticker_cap(void) {
    char json[16384];
    size_t n = (size_t)snprintf(json, sizeof json, "{\"v\":1,\"stickers\":[");
    for (int i = 0; i < BRIDGE_RECENT_STICKER_MAX + 6; i++)
        n += (size_t)snprintf(json + n, sizeof json - n, "%s{\"room\":\"r\",\"key\":\"k%d\",\"pack\":\"p\",\"item\":\"i%d\",\"w\":10,\"h\":10,\"size\":5}", i ? "," : "", i, i);
    snprintf(json + n, sizeof json - n, "]}");
    char em[BRIDGE_RECENT_EMOJI_MAX][32];
    bridge_sticker st[BRIDGE_RECENT_STICKER_MAX];
    int ne = -1, ns = -1;
    CHECK(bridge_recent_parse(json, em, &ne, st, &ns));
    CHECK(ns == BRIDGE_RECENT_STICKER_MAX);
    CHECK_STR(st[0].item, "i0");
    CHECK_STR(st[BRIDGE_RECENT_STICKER_MAX - 1].item, "i15");
    char out[16384];
    CHECK(bridge_recent_write(em, ne, st, ns, out, sizeof out));
    bridge_sticker st2[BRIDGE_RECENT_STICKER_MAX];
    int ne2 = -1, ns2 = -1;
    CHECK(bridge_recent_parse(out, em, &ne2, st2, &ns2) && ns2 == BRIDGE_RECENT_STICKER_MAX);
    CHECK_STR(st2[15].item, "i15");
}

/* ------------------------------------------------------------------ 7. 防抖 */
void test_lowfix_debounce(void) {
    ui_debounce d = { 0 };
    CHECK(!ui_debounce_fire(&d, 1.0) && ui_debounce_wait(&d, 1.0) < 0);
    ui_debounce_touch(&d, 1.0, 0.3);
    CHECK(!ui_debounce_fire(&d, 1.1));
    ui_debounce_touch(&d, 1.2, 0.3);   /* 又打了一个字：重新计时 */
    CHECK(!ui_debounce_fire(&d, 1.4));
    double w = ui_debounce_wait(&d, 1.4);
    CHECK(w > 0.09 && w < 0.11);
    CHECK(ui_debounce_fire(&d, 1.5));
    CHECK(!ui_debounce_fire(&d, 1.6) && ui_debounce_wait(&d, 1.6) < 0);   /* 只触发一次 */
    ui_debounce_touch(&d, 2.0, 0.3);
    ui_debounce_cancel(&d);
    CHECK(!ui_debounce_fire(&d, 3.0));
}

/* ------------------------------------------------------------------ 8. 清理缓存后失败的图重新请求 */
static int g_destroyed;
static void rec_destroy(void *u, uintptr_t t) { (void)u; (void)t; g_destroyed++; }
void test_lowfix_imglru_forget_failed(void) {
    imglru l;
    imglru_init(&l, 1 << 20, rec_destroy, NULL);
    imglru_next_frame(&l);
    imglru_ent *e = imglru_add(&l, "ready", 1);
    imglru_set_ready(&l, e, 100, 10, 10);
    e = imglru_add(&l, "gone", 2);
    imglru_set_failed(&l, e, 2, false, 0);   /* 不可重试：直到 clear 都不会再请求 */
    e = imglru_add(&l, "net", 3);
    imglru_set_failed(&l, e, 3, true, 0);
    e = imglru_add(&l, "loading", 4);
    CHECK(!imglru_should_retry(&l, imglru_find(&l, "gone"), 1e9));
    CHECK(imglru_forget_failed(&l) == 2);
    CHECK(imglru_find(&l, "gone") == NULL && imglru_find(&l, "net") == NULL);
    CHECK(imglru_find(&l, "ready") != NULL && imglru_find(&l, "loading") != NULL);
    CHECK(g_destroyed == 0);   /* 就绪的纹理不动 */
    CHECK(imglru_forget_failed(&l) == 0);
    imglru_free(&l);
}
