/* 022 T035：bridge_tools（投票、会话内搜索、翻译、链接预览、清空聊天记录）经假核心的单测。夹具 t041.json（带 "tools"）。 */
#include "bridge.h"
#include "bridge_tools.h"
#include "bridge_groups.h"
#include "bridge_usersettings.h"
#include "fake/fake_core.h"
#include "paths.h"
#include "ui_check.h"
#include "i18n/i18n.h"
#include <stdlib.h>

static double T;
static void step(bridge *b) {
    T += 0.3;
    bridge_sync(b, T);
    bridge_sync(b, T + 0.001);
}
static bridge *open_b(fake_core **fk_out, bridge_source *src) {
    char path[2048], err[256];
    chatly_fixture_path("t041.json", path, sizeof path);
    fake_core *fk = fake_core_load(path, err, sizeof err);
    if (!fk) fprintf(stderr, "  夹具加载失败：%s\n", err);
    *fk_out = fk;
    if (!fk) return NULL;
    fake_core_source(fk, src);
    bridge *b = bridge_create(src);
    T = 0;
    bridge_sync(b, 0);
    return b;
}
static void close_b(bridge *b, fake_core *fk) {
    bridge_destroy(b);
    fake_core_destroy(fk);
}
static int take(bridge *b, int op, bridge_tool_result *out) {
    bridge_tool_result r;
    int n = 0;
    while (bridge_tools_take_result(b, &r))
        if (r.op == op) {
            n++;
            if (out) *out = r;
        }
    return n;
}

/* 复核：同一帧里取超过旧槽数（16）的投票，已取到的指针不能被后来的投票覆盖（排版时 mlay_t 存的是槽指针） */
void test_bridge_poll_many_one_frame(void) {
    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); return; }
    CHECK(bridge_open_room(b, "g67"));
    step(b);
    enum { N = 40 };
    const vm_poll *ps[N];
    char id[N][24];
    for (int i = 0; i < N; i++) {
        snprintf(id[i], sizeof id[i], "poll-many-%02d", i);
        ps[i] = bridge_poll(b, id[i]);
    }
    int ok = 0;
    for (int i = 0; i < N; i++)
        if (ps[i]->state != VM_LOAD_NONE && !strcmp(ps[i]->id, id[i])) ok++;
    CHECK(ok == N);   /* 每个指针仍指向自己的投票，没有显示成别的投票 */
    int calls = fake_core_tools_calls(fk, "poll_load");
    CHECK(calls == N);
    for (int i = 0; i < N; i++) bridge_poll(b, id[i]);   /* 同一帧再取：不重复请求 */
    CHECK(fake_core_tools_calls(fk, "poll_load") == calls);
    step(b);
    for (int i = 0; i < N; i++) {   /* 下一帧：槽可淘汰，仍然不请求重复、指针指向自己 */
        const vm_poll *p = bridge_poll(b, id[i]);
        CHECK(p && !strcmp(p->id, id[i]));
    }
    close_b(b, fk);
}

/* 投票：显示时加载一次并缓存；单选整体替换；撤票；结束；创建（带新消息）；失败与校验 */
void test_bridge_t035_poll(void) {
    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); return; }
    CHECK(bridge_tools_supported(b));
    CHECK(bridge_open_room(b, "g67"));
    step(b);
    const vm_poll *p = bridge_poll(b, "poll-13");
    CHECK(p && p->state == VM_LOAD_LOADING);
    bridge_poll(b, "poll-13");   /* 每帧调用不重复请求 */
    step(b);
    p = bridge_poll(b, "poll-13");
    CHECK(fake_core_tools_calls(fk, "poll_load") == 1);
    CHECK(p->state == VM_LOAD_READY && p->nopt == 3 && p->total == 212 && !p->multiple && !p->closed && p->creator_me && p->nmine == 0);
    CHECK(!strcmp(p->opts[1].label, "Hogar") && p->opts[1].votes == 70);
    /* 单选：投 opt-2，再改投 opt-1（整体替换），操作后刷新 */
    const char *o2 = "opt-2", *o1 = "opt-1";
    CHECK(bridge_poll_vote(b, "poll-13", &o2, 1));
    CHECK(bridge_poll_busy(b, "poll-13") && !bridge_poll_vote(b, "poll-13", &o1, 1));   /* 同一投票在途不重复提交 */
    step(b);
    step(b);
    p = bridge_poll(b, "poll-13");
    CHECK(p->nmine == 1 && p->opts[1].mine && p->opts[1].votes == 71 && p->total == 213 && !bridge_poll_busy(b, "poll-13"));
    CHECK(take(b, BTL_OP_POLL_VOTE, NULL) == 1);
    CHECK(bridge_poll_vote(b, "poll-13", &o1, 1));
    step(b);
    step(b);
    p = bridge_poll(b, "poll-13");
    CHECK(p->opts[0].mine && !p->opts[1].mine && p->opts[1].votes == 70 && p->total == 213);
    take(b, BTL_OP_POLL_VOTE, NULL);
    const char *two[2] = { "opt-1", "opt-2" };
    CHECK(bridge_poll_vote(b, "poll-13", two, 2));   /* 单选投两项：服务端 409，结果失败并给提示 */
    step(b);
    bridge_tool_result r;
    char text[256];
    CHECK(take(b, BTL_OP_POLL_VOTE, &r) == 1 && r.status == BRIDGE_RES_FAILED && bridge_tool_notice(&r, text, sizeof text) && !strcmp(text, TR(pollActionFailed)));
    CHECK(bridge_poll_unvote(b, "poll-13"));
    step(b);
    step(b);
    p = bridge_poll(b, "poll-13");
    CHECK(p->nmine == 0 && p->total == 212);
    take(b, BTL_OP_POLL_UNVOTE, NULL);
    /* 结束：创建者；结束后不能再投 */
    CHECK(bridge_poll_close(b, "poll-13"));
    step(b);
    step(b);
    p = bridge_poll(b, "poll-13");
    CHECK(p->closed && !bridge_poll_vote(b, "poll-13", &o1, 1));
    CHECK(take(b, BTL_OP_POLL_CLOSE, NULL) == 1);
    /* 不存在的投票：加载失败，不自动重试；reload 再试 */
    int l0 = fake_core_tools_calls(fk, "poll_load");
    p = bridge_poll(b, "poll-nope");
    step(b);
    p = bridge_poll(b, "poll-nope");
    CHECK(p->state == VM_LOAD_FAILED && fake_core_tools_calls(fk, "poll_load") == l0 + 1);
    step(b);
    CHECK(fake_core_tools_calls(fk, "poll_load") == l0 + 1);
    bridge_poll_reload(b, "poll-nope");
    CHECK(fake_core_tools_calls(fk, "poll_load") == l0 + 2);
    step(b);
    l0 = fake_core_tools_calls(fk, "poll_load");
    /* 创建：校验（空问题、少于两个有效选项、超长）、成功后新投票进缓存并带消息 id */
    const char *opts_bad[3] = { "A", "  ", "" };
    CHECK(!bridge_poll_form_ok("Q?", opts_bad, 3, NULL) && !bridge_poll_create(b, "Q?", opts_bad, 3, false));
    const char *opts[3] = { " Sí ", "No", "" };
    int nv = 0;
    CHECK(bridge_poll_form_ok(" ¿Vamos? ", opts, 3, &nv) && nv == 2 && !bridge_poll_form_ok("   ", opts, 3, NULL));
    CHECK(bridge_poll_create(b, " ¿Vamos? ", opts, 3, true));
    CHECK(bridge_poll_create_busy(b) && !bridge_poll_create(b, "x", opts, 3, true));
    step(b);
    step(b);
    bridge_tool_result cr;
    CHECK(take(b, BTL_OP_POLL_CREATE, &cr) == 1 && cr.status == BRIDGE_RES_OK && !strncmp(cr.message_id, "pm-", 3));
    const vm_msg *pm = NULL;
    const vm_timeline *tl = bridge_timeline(b);
    for (int i = 0; tl && i < tl->count; i++)
        if (tl->msgs[i].id && !strcmp(tl->msgs[i].id, cr.message_id)) pm = &tl->msgs[i];
    CHECK(pm && pm->kind == VM_K_POLL && pm->poll_id && !strcmp(pm->poll_id, "poll-new-1"));
    p = pm ? bridge_poll(b, pm->poll_id) : NULL;
    CHECK(p && p->state == VM_LOAD_READY && p->multiple && p->nopt == 2 && !strcmp(p->question, "¿Vamos?") && !strcmp(p->opts[0].label, "Sí"));
    CHECK(fake_core_tools_calls(fk, "poll_load") == l0);   /* 创建结果已进缓存，不再取 */
    /* 创建失败：提示；403 为没有权限 */
    fake_core_tools_fail(fk, 1, CC_FAIL_FORBIDDEN, 403);
    CHECK(bridge_poll_create(b, "Q2", opts, 2, false));
    step(b);
    CHECK(take(b, BTL_OP_POLL_CREATE, &cr) == 1 && cr.status == BRIDGE_RES_FAILED && bridge_tool_notice(&cr, text, sizeof text) &&
          !strcmp(text, TR(pollCreateForbidden)));
    fake_core_tools_fail(fk, 1, CC_FAIL_TIMEOUT, 0);
    CHECK(bridge_poll_create(b, "Q3", opts, 2, false));
    step(b);
    CHECK(take(b, BTL_OP_POLL_CREATE, &cr) == 1 && cr.uncertain && bridge_tool_notice(&cr, text, sizeof text) && !strcmp(text, TR(pollCreateUncertain)));
    /* 实时更新事件：已缓存的投票重新加载 */
    int loads = fake_core_tools_calls(fk, "poll_load");
    cc_event ev = { .kind = CC_EV_POLL_UPDATE, .message = "g67", .payload_json = "{\"room_id\":\"g67\",\"poll_id\":\"poll-13\",\"result\":null}" };
    bridge_on_event(b, &ev);   /* 没带结果：重新加载 */
    CHECK(fake_core_tools_calls(fk, "poll_load") == loads + 1);
    ev.payload_json = "{\"room_id\":\"g67\",\"poll_id\":\"poll-13\",\"result\":{\"poll\":{\"id\":\"poll-13\",\"question\":\"Q\",\"closed\":false,"
                      "\"multiple\":false,\"creator_id\":\"x\"},\"options\":[{\"id\":\"a\",\"label\":\"A\",\"vote_count\":5},{\"id\":\"b\",\"label\":\"B\","
                      "\"vote_count\":1}],\"my_option_ids\":[\"b\"],\"total_votes\":6}}";
    bridge_on_event(b, &ev);   /* 带结果：直接更新缓存，不再请求 */
    p = bridge_poll(b, "poll-13");
    CHECK(fake_core_tools_calls(fk, "poll_load") == loads + 1 && p->total == 6 && p->nopt == 2 && p->opts[1].mine && !p->creator_me);
    close_b(b, fk);
}

/* 会话内搜索：校验、翻页、替换旧搜索、unavailable、失败 */
void test_bridge_t035_search(void) {
    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); return; }
    CHECK(bridge_open_room(b, "g67"));
    step(b);
    CHECK(!bridge_msgsearch(b, "   ") && !bridge_msgsearch(b, NULL));
    char big[400];
    memset(big, 'a', sizeof big - 1);
    big[sizeof big - 1] = 0;
    CHECK(!bridge_msgsearch(b, big));   /* 超长不截断 */
    CHECK(bridge_msgsearch_result(b)->state == VM_LOAD_NONE);
    CHECK(bridge_msgsearch(b, "  gracias "));
    CHECK(bridge_msgsearch_result(b)->state == VM_LOAD_LOADING);
    step(b);
    const vm_msgsearch *s = bridge_msgsearch_result(b);
    CHECK(s->state == VM_LOAD_READY && s->count >= 1 && !strcmp(s->query, "gracias") && s->unavailable == 0 && !s->has_more);
    CHECK(s->count >= 1 && !strcmp(s->items[0].id, "14") && strstr(s->items[0].content, "Gracias") && !strcmp(s->items[0].sender_name, "beto") && s->items[0].ts_ms > 0);
    /* 没有结果 */
    CHECK(bridge_msgsearch(b, "zzzz-no-such"));
    step(b);
    s = bridge_msgsearch_result(b);
    CHECK(s->state == VM_LOAD_READY && s->count == 0);
    /* 新搜索替换旧的：旧请求的结果作废 */
    CHECK(bridge_msgsearch(b, "gracias"));
    CHECK(bridge_msgsearch(b, "zzzz-no-such"));
    step(b);
    s = bridge_msgsearch_result(b);
    CHECK(s->count == 0 && !strcmp(s->query, "zzzz-no-such"));
    /* 失败后可重新搜索 */
    fake_core_tools_fail(fk, 1, CC_FAIL_OFFLINE, 0);
    CHECK(bridge_msgsearch(b, "a"));
    step(b);
    CHECK(bridge_msgsearch_result(b)->state == VM_LOAD_FAILED);
    CHECK(bridge_msgsearch(b, "a"));
    step(b);
    s = bridge_msgsearch_result(b);
    CHECK(s->state == VM_LOAD_READY && s->count > 0);
    if (s->has_more) {   /* 翻页：追加结果 */
        int n0 = s->count;
        CHECK(bridge_msgsearch_more(b));
        step(b);
        CHECK(bridge_msgsearch_result(b)->count > n0);
    }
    /* E2EE / 仅转发 */
    fake_core_tools_config(fk, 1, 0, 1);
    CHECK(bridge_msgsearch(b, "gracias"));
    step(b);
    s = bridge_msgsearch_result(b);
    CHECK(s->state == VM_LOAD_READY && s->unavailable == VM_SEARCH_E2EE && s->count == 0);
    fake_core_tools_config(fk, 1, 0, 2);
    CHECK(bridge_msgsearch(b, "gracias"));
    step(b);
    CHECK(bridge_msgsearch_result(b)->unavailable == VM_SEARCH_RELAY_ONLY);
    bridge_msgsearch_clear(b);
    CHECK(bridge_msgsearch_result(b)->state == VM_LOAD_NONE && bridge_msgsearch_result(b)->count == 0);
    close_b(b, fk);
}

/* 全局搜索（T036）：不要求打开会话；结果带所在会话；翻页走全局；与会话内搜索互相替换 */
void test_bridge_t036_global_search(void) {
    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); return; }
    step(b);
    CHECK(!bridge_msgsearch_global(b, "   ") && !bridge_msgsearch_global(b, NULL));
    CHECK(bridge_msgsearch_global(b, "  gracias "));
    CHECK(bridge_msgsearch_result(b)->state == VM_LOAD_LOADING && bridge_msgsearch_result(b)->global);
    step(b);
    const vm_msgsearch *s = bridge_msgsearch_result(b);
    CHECK(s->state == VM_LOAD_READY && s->global && !strcmp(s->query, "gracias") && s->count >= 2);
    bool two_rooms = false;
    for (int i = 1; i < s->count; i++) two_rooms |= strcmp(s->items[i].room_id, s->items[0].room_id) != 0;
    CHECK(two_rooms && s->items[0].room_id[0] && s->items[0].room_name[0]);   /* 跨会话，且带会话名 */
    /* 会话内搜索替换全局结果（global 标记随之清掉） */
    CHECK(bridge_open_room(b, "g67"));
    step(b);
    CHECK(bridge_msgsearch(b, "gracias"));
    step(b);
    CHECK(!bridge_msgsearch_result(b)->global);
    CHECK(bridge_msgsearch_global(b, "zzzz-no-such"));
    step(b);
    s = bridge_msgsearch_result(b);
    CHECK(s->state == VM_LOAD_READY && s->global && s->count == 0);
    /* 失败后可重搜；不支持（E2EE） */
    fake_core_tools_fail(fk, 1, CC_FAIL_OFFLINE, 0);
    CHECK(bridge_msgsearch_global(b, "a"));
    step(b);
    CHECK(bridge_msgsearch_result(b)->state == VM_LOAD_FAILED);
    fake_core_tools_config(fk, 1, 0, 1);
    CHECK(bridge_msgsearch_global(b, "gracias"));
    step(b);
    CHECK(bridge_msgsearch_result(b)->unavailable == VM_SEARCH_E2EE && bridge_msgsearch_result(b)->count == 0);
    bridge_msgsearch_clear(b);
    CHECK(bridge_msgsearch_result(b)->state == VM_LOAD_NONE && !bridge_msgsearch_result(b)->global);
    close_b(b, fk);
}

/* 翻译：可用性、单条译文进时间线、失败 / 不可用、收起、会话自动翻译模式 */
void test_bridge_t035_translate(void) {
    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); return; }
    CHECK(bridge_open_room(b, "g67"));
    step(b);
    CHECK(bridge_translate_available(b) == -1);
    step(b);
    CHECK(bridge_translate_available(b) == 1 && fake_core_tools_calls(fk, "tr_status") == 1);
    CHECK(!bridge_translate_msg(b, "14", "   ", NULL, false));
    CHECK(bridge_translate_msg(b, "14", "Gracias por la información", "zh", false));
    CHECK(bridge_translation(b, "14") && bridge_translation(b, "14")->state == VM_TR_LOADING);
    CHECK(bridge_translate_msg(b, "14", "Gracias por la información", "zh", false));   /* 在途不重复 */
    CHECK(fake_core_tools_calls(fk, "translate") == 1);
    {
        /* 上下文按时间顺序取前 3 条可用消息（跳过系统与投票），且不含发送者/房间/消息 ID */
        const char *ctx = fake_core_tools_last_tr_ctx(fk);
        CHECK(ctx && strstr(ctx, "\"role\":\"peer\"") && strstr(ctx, "Lluvia de sobres rojos"));
        CHECK(ctx && !strstr(ctx, "Sofía Hernández 加入了群聊") && !strstr(ctx, "categoría") && !strstr(ctx, "sender"));
    }
    step(b);
    /* 引用消息：被引用消息已在窗口内时不重复放进 preceding，改以 role="reply" 出现在末尾 */
    CHECK(bridge_translate_msg(b, "12", "Nuestra tienda cada semana", "zh", false));
    {
        const char *ctx = fake_core_tools_last_tr_ctx(fk);
        CHECK(ctx && strstr(ctx, "\"role\":\"reply\"") && strstr(ctx, "Una pregunta para los que llevan"));
        const char *first = ctx ? strstr(ctx, "Una pregunta") : NULL;
        CHECK(first && !strstr(first + 1, "Una pregunta"));
    }
    step(b);
    bridge_translation_drop(b, "12");
    step(b);
    const vm_translation *tr = bridge_translation(b, "14");
    CHECK(tr && tr->state == VM_TR_READY && !strcmp(tr->text, "[zh] Gracias por la información"));
    const vm_msg *m = NULL;
    const vm_timeline *tl = bridge_timeline(b);
    for (int i = 0; tl && i < tl->count; i++)
        if (tl->msgs[i].id && !strcmp(tl->msgs[i].id, "14")) m = &tl->msgs[i];
    CHECK(m && m->tr && !strcmp(m->tr, "[zh] Gracias por la información"));   /* 译文显示在原文下方 */
    bridge_translation_drop(b, "14");
    step(b);
    tl = bridge_timeline(b);
    m = NULL;
    for (int i = 0; tl && i < tl->count; i++)
        if (tl->msgs[i].id && !strcmp(tl->msgs[i].id, "14")) m = &tl->msgs[i];
    CHECK(!bridge_translation(b, "14") && m && (!m->tr || strncmp(m->tr, "[zh]", 4) != 0));
    /* 失败（离线）与不可用（503） */
    fake_core_tools_fail(fk, 1, CC_FAIL_OFFLINE, 0);
    CHECK(bridge_translate_msg(b, "14", "hola", "en", false));
    step(b);
    CHECK(bridge_translation(b, "14")->state == VM_TR_FAILED);
    bridge_tool_result r;
    CHECK(take(b, BTL_OP_TRANSLATE, &r) == 1 && r.status == BRIDGE_RES_FAILED);
    fake_core_tools_config(fk, 1, 503, 0);
    CHECK(bridge_translate_msg(b, "14", "hola", "en", true));   /* 重试 */
    step(b);
    CHECK(bridge_translation(b, "14")->state == VM_TR_UNAVAILABLE);
    /* 会话自动翻译：模式开时，对方最近的文字消息自动翻译（失败的不重试、收起的不再翻、自己的不翻） */
    const vm_chat *c = bridge_current_chat(b);
    CHECK(c && c->translate_mode == 0);
    fake_core_tools_config(fk, 1, 0, 0);
    bridge_translation_drop(b, "14");
    int tcalls = fake_core_tools_calls(fk, "translate");
    CHECK(bridge_room_translation_set(b, 1));
    step(b);
    step(b);
    c = bridge_current_chat(b);
    CHECK(c && c->translate_mode == 1 && take(b, BTL_OP_ROOM_TR, &r) == 1 && r.status == BRIDGE_RES_OK);
    CHECK(fake_core_tools_calls(fk, "translate") > tcalls);
    tl = bridge_timeline(b);
    int nauto = 0;
    for (int i = 0; tl && i < tl->count; i++)
        if (tl->msgs[i].kind == VM_K_TEXT && !tl->msgs[i].me && tl->msgs[i].tr && !strncmp(tl->msgs[i].tr, "[", 1)) nauto++;
    CHECK(nauto >= 1);
    CHECK(bridge_translation(b, "14") == NULL);   /* 14 被收起过：不自动翻 */
    CHECK(take(b, BTL_OP_TRANSLATE, NULL) == 0);   /* 自动翻译静默 */
    tcalls = fake_core_tools_calls(fk, "translate");
    step(b);
    step(b);
    CHECK(fake_core_tools_calls(fk, "translate") == tcalls);   /* 已有记录的不重复 */
    CHECK(!bridge_room_translation_set(b, 3));
    CHECK(bridge_room_translation_set(b, 2));   /* 关 */
    step(b);
    CHECK(bridge_current_chat(b)->translate_mode == 2);
    /* 服务不可用 */
    fake_core_tools_config(fk, 0, 0, 0);
    bridge_account_reset(b);
    step(b);
    close_b(b, fk);
}

/* 自动翻译的目标语言读设置：选了 en 就翻成 en；选了 zh 但没有中文权益时不生效（回到界面语言） */
void test_bridge_translate_target_from_settings(void) {
    fake_core *fk;
    bridge_source src;
    char path[2048], err[256];
    chatly_fixture_path("t041_us.json", path, sizeof path);
    fk = fake_core_load(path, err, sizeof err);
    if (!fk) { CHECK(fk != NULL); return; }
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    T = 0;
    bridge_sync(b, 0);

    if (!b) { CHECK(b != NULL); return; }
    CHECK(bridge_open_room(b, "g67"));
    step(b);
    bridge_us_ensure(b);
    step(b);
    step(b);
    CHECK(bridge_us(b)->supported == 1);
    CHECK(bridge_us_patch_text(b, "translate_target_lang", "en"));
    step(b);
    step(b);
    CHECK_STR(bridge_us(b)->tr_target, "en");
    CHECK(bridge_translate_available(b) == -1);
    step(b);
    CHECK(bridge_room_translation_set(b, 1));
    step(b);
    step(b);
    step(b);
    const vm_timeline *tl = bridge_timeline(b);
    int n_en = 0, n_other = 0;
    for (int i = 0; tl && i < tl->count; i++)
        if (tl->msgs[i].kind == VM_K_TEXT && !tl->msgs[i].me && tl->msgs[i].tr) {
            if (!strncmp(tl->msgs[i].tr, "[en]", 4)) n_en++;
            else n_other++;
        }
    CHECK(n_en >= 1 && n_other == 0);
    close_b(b, fk);
}

/* 链接预览（识别、解析缓存、带令牌发送）与清空聊天记录 */
void test_bridge_t035_link_clear(void) {
    char url[256];
    CHECK(bridge_first_url("看 https://example.com/a?b=1, 然后", url, sizeof url) && !strcmp(url, "https://example.com/a?b=1"));
    CHECK(bridge_first_url("x (http://foo.org/x). y", url, sizeof url) && !strcmp(url, "http://foo.org/x"));
    CHECK(!bridge_first_url("ftp://example.com 没有链接", url, sizeof url));
    CHECK(!bridge_first_url("https://user:pw@example.com/", url, sizeof url));   /* 带用户名密码不解析 */
    CHECK(!bridge_first_url("abchttps://example.com", url, sizeof url));
    CHECK(bridge_first_url("HTTPS://Example.com/x", url, sizeof url) && !strcmp(url, "HTTPS://Example.com/x"));
    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); return; }
    CHECK(bridge_open_room(b, "g67"));
    step(b);
    const vm_link_preview *lp = bridge_link_preview(b, "https://example.com/x");
    CHECK(lp && lp->state == VM_LP_LOADING);
    bridge_link_preview(b, "https://example.com/x");
    step(b);
    lp = bridge_link_preview(b, "https://example.com/x");
    CHECK(lp && lp->state == VM_LP_OK && !strcmp(lp->title, "Example Domain") && !strcmp(lp->site, "example.com") && fake_core_tools_calls(fk, "link") == 1);
    CHECK(bridge_link_preview(b, "https://nopreview.test/") != NULL);
    step(b);
    CHECK(bridge_link_preview(b, "https://nopreview.test/") == NULL);   /* 没有预览：不显示卡片 */
    /* 带令牌发送：正文须包含该链接，预览已 OK */
    int tc = fake_core_text_calls(fk);
    CHECK(!bridge_send_text_preview(b, "sin enlace", "https://example.com/x"));
    CHECK(!bridge_send_text_preview(b, "mira https://nopreview.test/", "https://nopreview.test/"));
    CHECK(bridge_send_text_preview(b, "mira https://example.com/x", "https://example.com/x"));
    CHECK(fake_core_text_calls(fk) == tc + 1 && !strcmp(fake_core_tools_last_token(fk), "tok-1"));
    /* 清空聊天记录：群里只有群主；私聊任一方 */
    CHECK(bridge_open_room(b, "g67"));
    step(b);
    CHECK(!bridge_can_clear_chat(b) || bridge_group_role(b, NULL) == BRIDGE_ROLE_OWNER);
    CHECK(bridge_open_room(b, "u-ana"));
    step(b);
    CHECK(bridge_can_clear_chat(b));
    const vm_timeline *tl = bridge_timeline(b);
    CHECK(tl && tl->count > 0);
    CHECK(bridge_clear_chat(b) && bridge_clear_busy(b) && !bridge_clear_chat(b));
    step(b);
    step(b);
    bridge_tool_result r;
    CHECK(take(b, BTL_OP_CLEAR, &r) == 1 && r.status == BRIDGE_RES_OK && r.deleted_count > 0);
    tl = bridge_timeline(b);
    CHECK(tl && tl->count == 0 && !bridge_clear_busy(b));
    /* 失败：提示 */
    fake_core_tools_fail(fk, 1, CC_FAIL_SERVER, 400);
    CHECK(bridge_clear_chat(b));
    step(b);
    char text[256];
    CHECK(take(b, BTL_OP_CLEAR, &r) == 1 && r.status == BRIDGE_RES_FAILED && bridge_tool_notice(&r, text, sizeof text) && !strcmp(text, TR(convClearHistoryFailed)));
    /* 收藏夹不能清空 */
    CHECK(bridge_open_room(b, "saved"));
    step(b);
    CHECK(!bridge_can_clear_chat(b));
    close_b(b, fk);
}

/* 发送前翻译（014 / 019 FR-030）：组合规则、档位、先译再发、失败不发原文、引用、在途互斥、换会话不发 */
static const vm_msg *last_mine(bridge *b) {
    const vm_timeline *tl = bridge_timeline(b);
    for (int i = tl ? tl->count - 1 : -1; i >= 0; i--)
        if (tl->msgs[i].me) return &tl->msgs[i];
    return NULL;
}
void test_bridge_send_translation(void) {
    /* 组合规则：content 只放译文，保留原文时原文单独走 original_text；译文空或与原文相同只发原文、不带 original_text */
    char *c, *o;
    CHECK(bridge_send_tr_split(" 你好 ", "Hola", true, &c, &o) && !strcmp(c, "Hola") && o && !strcmp(o, "你好"));
    free(c); free(o);
    CHECK(bridge_send_tr_split("你好", " Hola ", false, &c, &o) && !strcmp(c, "Hola") && !o);
    free(c);
    CHECK(bridge_send_tr_split("Hola", "Hola", true, &c, &o) && !strcmp(c, "Hola") && !o);
    free(c);
    CHECK(bridge_send_tr_split("你好", "  ", true, &c, &o) && !strcmp(c, "你好") && !o);
    free(c);
    CHECK(bridge_send_tr_split("你好", NULL, true, &c, &o) && !strcmp(c, "你好") && !o);
    free(c);
    /* @提及 / 链接 / 邮箱：译文里原样保留，原文整段进 original_text */
    CHECK(bridge_send_tr_split("你好 @ana 看 https://a.com/x?b=1", "Hola @ana mira https://a.com/x?b=1", true, &c, &o) &&
          !strcmp(c, "Hola @ana mira https://a.com/x?b=1") && o && !strcmp(o, "你好 @ana 看 https://a.com/x?b=1"));
    free(c); free(o);
    /* 是否需要翻译：只有提及 / 链接 / 表情 / 数字 / 标点时不需要；夹带文字的需要 */
    CHECK(!bridge_send_tr_needed("@ana") && !bridge_send_tr_needed("https://a.com/x") && !bridge_send_tr_needed("@ana https://a.com/x 123"));
    CHECK(!bridge_send_tr_needed("\xF0\x9F\x91\x8D") && !bridge_send_tr_needed("..."));
    CHECK(bridge_send_tr_needed("你好 @ana") && bridge_send_tr_needed("@ana 你好 https://a.com") && bridge_send_tr_needed("hola"));
    CHECK(bridge_text_mostly_same("Hola amigo", "Hola amigos") && !bridge_text_mostly_same("Hola amigo", "totalmente distinto") &&
          !bridge_text_mostly_same("", "x"));

    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); return; }
    CHECK(bridge_open_room(b, "g67"));
    step(b);
    char sr[4], tg[4];
    /* OFF：没有入口，也不受理 */
    CHECK(bridge_send_tr_tier(b, sr, tg) == CC_SEND_TR_OFF);
    CHECK(!bridge_send_translated(b, "你好", NULL) && fake_core_tools_calls(fk, "translate") == 0);
    /* OPTIONAL，没有默认语言对时 zh → es */
    fake_core_tools_send_translation(fk, CC_SEND_TR_OPTIONAL, "", "");
    CHECK(bridge_send_tr_tier(b, sr, tg) == CC_SEND_TR_OPTIONAL && !strcmp(sr, "zh") && !strcmp(tg, "es"));
    fake_core_tools_send_translation(fk, CC_SEND_TR_FORCED, "es", "en");
    CHECK(bridge_send_tr_tier(b, sr, tg) == CC_SEND_TR_FORCED && !strcmp(sr, "es") && !strcmp(tg, "en"));
    CHECK(!bridge_send_translated(b, "   ", NULL));
    int sent0 = fake_core_text_calls(fk);
    CHECK(bridge_send_translated(b, "  buenos días  ", NULL));
    CHECK(bridge_send_tr_busy(b) && !bridge_send_translated(b, "otro", NULL));   /* 在途只一条 */
    CHECK(fake_core_text_calls(fk) == sent0);   /* 译完才发 */
    step(b);
    bridge_tool_result r;
    CHECK(take(b, BTL_OP_SEND_TR, &r) == 1 && r.status == BRIDGE_RES_OK && !strcmp(r.key, "g67"));
    CHECK(!bridge_send_tr_busy(b) && fake_core_text_calls(fk) == sent0 + 1 && fake_core_tools_calls(fk, "translate") == 1);
    step(b);
    const vm_msg *m = last_mine(b);
    CHECK(m && m->text && !strcmp(m->text, "[en] buenos días") && m->tr && !strcmp(m->tr, "buenos días"));   /* 译文在 content，原文在 original_text */
    /* 失败（离线）：不发原文；之后可重试 */
    fake_core_tools_fail(fk, 1, CC_FAIL_OFFLINE, 0);
    sent0 = fake_core_text_calls(fk);
    CHECK(bridge_send_translated(b, "hasta luego", NULL));
    step(b);
    CHECK(take(b, BTL_OP_SEND_TR, &r) == 1 && r.status == BRIDGE_RES_FAILED);
    CHECK(fake_core_text_calls(fk) == sent0 && !bridge_send_tr_busy(b));
    char notice[512];
    CHECK(bridge_tool_notice(&r, notice, sizeof notice) && !strcmp(notice, TR(sendTranslationFailed)));
    /* 服务端未配置翻译（503）同样不发 */
    fake_core_tools_config(fk, 1, 503, 0);
    CHECK(bridge_send_translated(b, "hasta luego", NULL));
    step(b);
    CHECK(take(b, BTL_OP_SEND_TR, &r) == 1 && r.status == BRIDGE_RES_FAILED && fake_core_text_calls(fk) == sent0);
    fake_core_tools_config(fk, 1, 0, 0);
    /* 引用回复：译文带引用发出 */
    CHECK(bridge_send_translated(b, "gracias", "14"));
    step(b);
    CHECK(take(b, BTL_OP_SEND_TR, &r) == 1 && r.status == BRIDGE_RES_OK);
    step(b);
    m = last_mine(b);
    CHECK(m && m->text && !strncmp(m->text, "[en] gracias", 12));
    /* 翻译期间换会话：不发 */
    sent0 = fake_core_text_calls(fk);
    CHECK(bridge_send_translated(b, "adiós", NULL));
    CHECK(bridge_open_room(b, "u-ana"));
    step(b);
    CHECK(take(b, BTL_OP_SEND_TR, &r) == 1 && r.status == BRIDGE_RES_CANCELLED && fake_core_text_calls(fk) == sent0);
    close_b(b, fk);
}

/* 原文随发送（original_text）：只译到输入框、编辑已发消息、收藏夹不翻译、带说明文字的附件可翻译、别人的消息不露原文 */
void test_bridge_send_translation_original(void) {
    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); return; }
    CHECK(bridge_open_room(b, "g67"));
    step(b);
    fake_core_tools_send_translation(fk, CC_SEND_TR_OPTIONAL, "zh", "es");
    bridge_tool_result r;
    /* 译到输入框：不发消息，交回译文；与原文相同时没有结果 */
    int sent0 = fake_core_text_calls(fk);
    bridge_send_tr_job fj = { .kind = BRIDGE_STX_FILL, .text = "hola amigo" };
    CHECK(bridge_send_tr_begin(b, &fj));
    step(b);
    CHECK(take(b, BTL_OP_SEND_TR, &r) == 1 && r.status == BRIDGE_RES_OK && r.stx_kind == BRIDGE_STX_FILL && r.filled);
    char *f = bridge_send_tr_take_filled(b);
    CHECK(f && !strcmp(f, "[es] hola amigo") && fake_core_text_calls(fk) == sent0);
    free(f);
    CHECK(bridge_send_tr_take_filled(b) == NULL);   /* 取走后清空 */
    /* 先发一条译文（原文进 original_text），再编辑它：译文进 content、新原文进 original_text，不嵌套旧原文 */
    CHECK(bridge_send_translated(b, "primero", NULL));
    step(b);
    CHECK(take(b, BTL_OP_SEND_TR, &r) == 1 && r.status == BRIDGE_RES_OK);
    step(b);
    step(b);
    const vm_msg *m = last_mine(b);
    CHECK(m && m->tr && !strcmp(m->tr, "primero"));
    char mid[96] = "";
    if (m) snprintf(mid, sizeof mid, "%s", m->id);
    bridge_send_tr_job ej = { .kind = BRIDGE_STX_EDIT, .text = "segundo", .edit_id = mid };
    CHECK(bridge_send_tr_begin(b, &ej));
    step(b);
    CHECK(take(b, BTL_OP_SEND_TR, &r) == 1 && r.status == BRIDGE_RES_OK && r.stx_kind == BRIDGE_STX_EDIT && r.submit_req != 0);
    for (int i = 0; i < 6; i++) step(b);
    m = last_mine(b);
    CHECK(m && m->text && !strcmp(m->text, "[es] segundo") && m->tr && !strcmp(m->tr, "segundo") && m->edited);
    /* 编辑翻译失败：不改、不发 */
    fake_core_tools_fail(fk, 1, CC_FAIL_OFFLINE, 0);
    CHECK(bridge_send_tr_begin(b, &ej));
    step(b);
    CHECK(take(b, BTL_OP_SEND_TR, &r) == 1 && r.status == BRIDGE_RES_FAILED && r.stx_kind == BRIDGE_STX_EDIT && r.submit_req == 0);
    m = last_mine(b);
    CHECK(m && !strcmp(m->text, "[es] segundo"));
    /* 可翻译的消息：文字、带说明文字的图片 / 文件；没文字的、贴纸不行 */
    vm_msg v;
    memset(&v, 0, sizeof v);
    v.kind = VM_K_TEXT;
    v.text = "hola";
    CHECK(bridge_msg_translatable(&v));
    v.kind = VM_K_IMAGE;
    CHECK(bridge_msg_translatable(&v));
    v.kind = VM_K_FILE;
    CHECK(bridge_msg_translatable(&v));
    v.text = "";
    CHECK(!bridge_msg_translatable(&v));
    v.text = NULL;
    CHECK(!bridge_msg_translatable(&v));
    /* 收藏夹恒为 OFF：不翻译 */
    CHECK(bridge_open_room(b, "saved"));
    step(b);
    CHECK(bridge_send_tr_tier(b, NULL, NULL) == CC_SEND_TR_OFF);
    CHECK(!bridge_send_translated(b, "nota", NULL));
    close_b(b, fk);
}

/* 可视区懒加载自动翻译 + 正文过滤：跳过 URL/邮箱/@handle/数字表情/字母数字混杂单串，且按可视区补翻早于最新 6 条的消息 */
void test_bridge_auto_translate_visible_and_filter(void) {
    CHECK(bridge_auto_translatable_text("hola"));
    CHECK(bridge_auto_translatable_text("Oye"));
    CHECK(bridge_auto_translatable_text("Nop"));
    CHECK(bridge_auto_translatable_text("Q hacer"));
    CHECK(bridge_auto_translatable_text("你好"));
    CHECK(bridge_auto_translatable_text("Para iniciar sección"));
    CHECK(bridge_auto_translatable_text("@alice hola"));
    CHECK(!bridge_auto_translatable_text(""));
    CHECK(!bridge_auto_translatable_text("   "));
    CHECK(!bridge_auto_translatable_text("123456"));
    CHECK(!bridge_auto_translatable_text("..."));
    CHECK(!bridge_auto_translatable_text("\xF0\x9F\x98\xAD"));
    CHECK(!bridge_auto_translatable_text("https://www.67mall.com/a?b=1"));
    CHECK(!bridge_auto_translatable_text("http://example.com"));
    CHECK(!bridge_auto_translatable_text("www.67mall.com"));
    CHECK(!bridge_auto_translatable_text("user@example.com"));
    CHECK(!bridge_auto_translatable_text("@susan27"));
    CHECK(!bridge_auto_translatable_text("susan27"));
    CHECK(!bridge_auto_translatable_text("YB122204"));

    fake_core *fk;
    bridge_source src;
    bridge *b = open_b(&fk, &src);
    if (!b) { CHECK(b != NULL); return; }
    CHECK(bridge_open_room(b, "g67"));
    step(b);
    /* 找到最早的一条非己方、正文可自动翻译的消息下标（通常在最新 6 条以外）。 */
    const vm_timeline *tl = bridge_timeline(b);
    CHECK(tl && tl->count > 0);
    int target_idx = -1;
    for (int i = 0; tl && i < tl->count; i++) {
        const vm_msg *m = &tl->msgs[i];
        if (!m->me && bridge_msg_translatable(m) && !m->encrypted && bridge_auto_translatable_text(m->text)) {
            target_idx = i;
            break;
        }
    }
    CHECK(target_idx >= 0);
    CHECK(bridge_room_translation_set(b, 1));
    bridge_translate_auto_range(b, target_idx, target_idx);
    for (int i = 0; i < 6; i++) step(b);
    if (target_idx >= 0) {
        const vm_translation *tr = bridge_translation(b, tl->msgs[target_idx].id);
        CHECK(tr && tr->state == VM_TR_READY && tr->text[0] != 0);
    }
    /* 已翻过的不重复提交 */
    int calls_before = fake_core_tools_calls(fk, "translate");
    bridge_translate_auto_range(b, target_idx, target_idx);
    step(b);
    CHECK(fake_core_tools_calls(fk, "translate") == calls_before);
    close_b(b, fk);
}
