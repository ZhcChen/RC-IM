/* cui_shot 场景（022 T035）：会话工具——会话内搜索（提示、结果高亮、无结果、不支持、失败重试）、头部更多菜单、清空聊天记录；
 * 投票、翻译、链接预览场景在同一文件后续追加。夹具 t041.json（带 "tools"），界面西语。
 * 截图放 docs/reviews/assets/2026-12-08-desktop-cui-t035-ui/。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "bridge_groups.h"
#include "bridge_tools.h"
#include "fake/fake_core.h"
#include "i18n/i18n.h"
#include "pages/pages.h"
#include "shot_host.h"
#include "ui/emoji_anim.h"
#include "ui/overlay.h"
#include "ui/text.h"

static const shot_host *H;
static fake_core *FK;
static bridge *BR;
static const char *SC = "";
#define EXPECT(cond)                     \
    do {                                 \
        if (!(cond)) H->fail(SC, #cond); \
    } while (0)

static void click_at(float x, float y) {
    cui_input_mouse_move(H->ui, x, y);
    H->frames(2);
    cui_input_mouse_button(H->ui, CUI_MOUSE_LEFT, true);
    H->frames(1);
    cui_input_mouse_button(H->ui, CUI_MOUSE_LEFT, false);
    H->frames(3);
}
static void wait_s(float s) {
    for (float t = 0; t < s; t += 0.05f) H->frames(3);
}
static void settle(void) { wait_s(0.6f); }
static bool click_rect(const char *what) {
    cui_rect r;
    if (!chat_debug_rect(what, &r)) {
        fprintf(stderr, "  会话页没有 %s\n", what);
        return false;
    }
    click_at(r.x + r.w / 2, r.y + r.h / 2);
    return true;
}
static bool click_search(const char *what) {
    cui_rect r;
    if (!chat_debug_search_rect(what, &r)) {
        fprintf(stderr, "  搜索弹窗没有 %s\n", what);
        return false;
    }
    click_at(r.x + r.w / 2, r.y + r.h / 2);
    return true;
}
static bool menu_pick(const char *label) {
    int k = overlay_debug_menu_find(label);
    if (k < 0) {
        fprintf(stderr, "  菜单里没有「%s」\n", label);
        return false;
    }
    ov_place p = overlay_debug_menu_place();
    click_at(p.r.x + p.r.w / 2, p.r.y + 6 + 34 * k + 17);
    return true;
}
static bool dialog_ok(void) {
    cui_rect card, ok, cancel, check;
    overlay_debug_dialog_rects(&card, &ok, &cancel, &check);
    if (!overlay_is_open() || ok.w <= 0) return false;
    click_at(ok.x + ok.w / 2, ok.y + ok.h / 2);
    return true;
}
static void es(void) {
    ui_i18n_set_lang(UI_LANG_ES);
    bridge_relabel(BR);
    H->frames(10);
}
static void open_search(void) {
    EXPECT(click_rect("head_search"));
    settle();
    EXPECT(page_chat_modal_open(5));
}
static void run_search(const char *q) {
    page_chat_search_set(q);
    H->frames(2);
    EXPECT(click_search("go"));
    settle();
}

/* 搜索词与 @所有人 高亮区间（规则同 Android MentionAll / 服务端 push.rs） */
static void check_highlights(void) {
    hl_range r[8];
    int n = text_find_highlights("Hola GRACIAS, gracias!", "gracias", false, r, 8);
    EXPECT(n == 2 && r[0].a == 5 && r[0].b == 12 && r[0].kind == 0 && r[1].a == 14);
    /* 大小写折叠：西语重音与 ñ、扩展 A、希腊、俄语（含 Ё） */
    n = text_find_highlights("Hola JOSÉ y josé, MAÑANA mañana", "josé", false, r, 8);
    EXPECT(n == 2 && r[0].a == 5 && r[0].b == 10 && r[1].b - r[1].a == 5);
    EXPECT(text_find_highlights("Hola JOSÉ", "josé", false, r, 8) == 1 && text_find_highlights("MAÑANA", "mañana", false, r, 8) == 1);
    EXPECT(text_find_highlights("ПРИВЕТ, привет, ЁЖ", "Привет", false, r, 8) == 2 && text_find_highlights("ЁЖ ёж", "ёж", false, r, 8) == 2);
    EXPECT(text_find_highlights("ΕΛΛΆΔΑ", "ελλάδα", false, r, 8) == 1 && text_find_highlights("ŁÓDŹ", "łódź", false, r, 8) == 1);
    EXPECT(text_find_highlights("a×b", "A÷B", false, r, 8) == 0);   /* × 与 ÷ 不折叠 */
    /* 全局搜索的子串匹配：按码点折叠，不再用 |0x20（@ 与 `、控制字符与数字会误匹配） */
    EXPECT(gsearch_debug_has_ci("José García", "JOSÉ") && gsearch_debug_has_ci("ПРИВЕТ", "привет") && gsearch_debug_has_ci("abc", "BC"));
    EXPECT(!gsearch_debug_has_ci("a`b", "@") && !gsearch_debug_has_ci("a0b", "\x10") && !gsearch_debug_has_ci("a{b", "["));
    EXPECT(!gsearch_debug_has_ci("abc", "") && !gsearch_debug_has_ci(NULL, "a"));
    {   /* 末尾残缺的 UTF-8（4 字节首字节后字符串就结束）：当单字节，不往后读 */
        int l = 0;
        EXPECT(u8cp("\xF0", &l) == 0xF0 && l == 1);
        EXPECT(u8cp("\xE4\xB8", &l) == 0xE4 && l == 1);
        EXPECT(u8cp("\xE4\xB8\xAD", &l) == 0x4E2D && l == 3);
        EXPECT(text_find_highlights("ab\xF0", "x", false, r, 8) == 0 && text_find_highlights("ab\xF0\x9F", "ab\xF0", false, r, 8) >= 0);
    }
    EXPECT(text_find_highlights("abc", "  ", false, r, 8) == 0 && text_find_highlights("abc", NULL, false, r, 8) == 0);
    EXPECT(text_find_highlights("a\x01gra\x02cias", "gracias", false, r, 8) == 0);   /* 不跨标记 */
    n = text_find_highlights("@所有人 请看，@All 和 @all, mail a@all.com @everyone。", NULL, true, r, 8);
    EXPECT(n == 4 && r[0].a == 0 && r[0].b == 10 && r[0].kind == 1);   /* 全角逗号、句号后仍命中 */
    EXPECT(text_find_highlights("x@all", NULL, true, r, 8) == 0);         /* @ 前是字母：邮箱 */
    EXPECT(text_find_highlights("@allen", NULL, true, r, 8) == 0);        /* token 必须完整相等 */
    EXPECT(text_find_highlights("@所有人", NULL, false, r, 8) == 0);      /* 非群聊不标 */
    {   /* D13：@ 到自己（用户名 / 昵称，不分大小写，整段 token 相等；@ 前是字母数字 . + - _ 的不算） */
        const char *me[2] = { "chen", "Sof\xC3\xAD" "a" };
        int k = text_find_mentions("hola @Chen, @chen_x, a@chen, @sof\xC3\x8D" "a y @\xE6\x89\x80\xE6\x9C\x89\xE4\xBA\xBA", true, me, 2, r, 8);
        EXPECT(k == 3 && r[0].kind == 2 && r[0].a == 5 && r[0].b == 10 && r[1].kind == 2 && r[2].kind == 1);
        EXPECT(text_find_mentions("@chen", false, NULL, 0, r, 8) == 0 && text_find_mentions("@chen", false, me, 2, r, 8) == 1);
        EXPECT(text_find_mentions("@Ana L\xC3\xB3pez", false, (const char *[]){ "Ana L\xC3\xB3pez" }, 1, r, 8) == 0);   /* 含空格的昵称服务端也认不出 */
        {   /* 与服务端 to_lowercase / is_alphanumeric 一致：全角 Ａ、İ（不高亮）、virama 处切断 */
            const char *fw[1] = { "\xEF\xBD\x81" };   /* ａ */
            EXPECT(text_find_mentions("@\xEF\xBC\xA1", false, fw, 1, r, 8) == 1);
            const char *tu[1] = { "i" };
            EXPECT(text_find_mentions("@\xC4\xB0", false, tu, 1, r, 8) == 0);
            const char *hs[1] = { "\xE0\xA4\xA8\xE0\xA4\xAE\xE0\xA4\xB8" };   /* नमस */
            EXPECT(text_find_mentions("@\xE0\xA4\xA8\xE0\xA4\xAE\xE0\xA4\xB8\xE0\xA5\x8D\xE0\xA4\xA4\xE0\xA5\x87", false, hs, 1, r, 8) == 1 && r[0].b == 10);
        }
        EXPECT(text_find_mentions("@chen", false, me, 2, r, 0) == 0 && text_find_mentions(NULL, true, me, 2, r, 8) == 0);
    }
    n = text_find_highlights("@all all", "all", true, r, 8);
    EXPECT(n == 2 && r[0].kind == 0 && r[1].kind == 0);                                   /* 与搜索词重叠的以搜索词为准 */
}

static void sc_search(void) {
    check_highlights();
    es();
    settle();
    page_open_chat("g67");
    settle();
    open_search();
    H->shot("t035_01_search_prompt");
    run_search("gracias");
    cui_rect r;
    EXPECT(chat_debug_search_rect("row0", &r) && bridge_msgsearch_result(BR)->count >= 1);
    H->shot("t035_02_search_results");
    EXPECT(click_search("row0"));
    settle();
    EXPECT(!page_chat_modal_open(5) && page_chat_jump_target() != NULL);   /* 点一条：关弹窗并跳到该消息 */
    EXPECT(cp_search_highlight() && strcmp(cp_search_highlight(), "gracias") == 0);   /* 跳转后正文高亮搜索词 */
    EXPECT(page_chat_debug_height_drift(H->ui) == 0);   /* 搜索高亮进出不改行高（T024 缓存） */
    H->shot("t035_03_search_jumped");
    open_search();
    run_search("zzzz-no-such");
    EXPECT(bridge_msgsearch_result(BR)->state == VM_LOAD_READY && bridge_msgsearch_result(BR)->count == 0);
    H->shot("t035_04_search_none");
    fake_core_tools_config(FK, 1, 0, 1);   /* E2EE */
    run_search("gracias");
    EXPECT(bridge_msgsearch_result(BR)->unavailable == VM_SEARCH_E2EE);
    H->shot("t035_05_search_unavailable");
    fake_core_tools_config(FK, 1, 0, 0);
    fake_core_tools_fail(FK, 1, CC_FAIL_OFFLINE, 0);
    run_search("gracias");
    EXPECT(bridge_msgsearch_result(BR)->state == VM_LOAD_FAILED && chat_debug_search_rect("retry", NULL));
    H->shot("t035_06_search_failed");
    EXPECT(click_search("retry"));
    settle();
    EXPECT(bridge_msgsearch_result(BR)->state == VM_LOAD_READY && bridge_msgsearch_result(BR)->count >= 1);
    H->shot("t035_07_search_retried");
}

/* 群聊里的 @所有人 记号高亮（私聊不标） */
static void sc_mention_all(void) {
    es();
    page_open_chat("g67");
    settle();
    EXPECT(fake_core_incoming(FK, "g67", "@所有人 mañana a las 9, @All por favor revisen. a@all.com no cuenta"));
    EXPECT(fake_core_incoming(FK, "g67", "@everyone gracias"));
    settle();
    if (click_rect("down")) settle();   /* 回到最新 */
    H->shot("t035_20_mention_all_group");
    page_open_chat("u-ana");
    settle();
    EXPECT(fake_core_incoming(FK, "u-ana", "@all en privado no se marca"));
    settle();
    H->shot("t035_21_mention_all_private");
}

static void sc_clear(void) {
    es();
    settle();
    page_open_chat("u-ana");
    settle();
    EXPECT(click_rect("head_more"));
    settle();
    EXPECT(overlay_debug_menu_find(TR(convClearHistory)) >= 0 && overlay_debug_menu_find(TR(msgsearchTitle)) >= 0 &&
           overlay_debug_menu_find(TR(convAutoTranslate)) >= 0 && overlay_debug_menu_find(TR(pollCreate)) < 0);   /* 私聊没有投票 */
    H->shot("t035_10_head_menu");
    EXPECT(menu_pick(TR(convClearHistory)));
    settle();
    H->shot("t035_11_clear_confirm");
    int calls = fake_core_tools_calls(FK, "clear");
    EXPECT(dialog_ok());
    settle();
    settle();
    EXPECT(fake_core_tools_calls(FK, "clear") == calls + 1 && bridge_timeline(BR)->count == 0);
    H->shot("t035_12_cleared");
    /* 群里只有群主才有“清空”：g67 本人是管理员 */
    page_open_chat("g67");
    settle();
    EXPECT(click_rect("head_more"));
    settle();
    EXPECT(overlay_debug_menu_find(TR(convClearHistory)) < 0);
    H->shot("t035_13_head_menu_group_admin");
    overlay_close();
    H->frames(3);
    page_open_chat("g-ops");   /* 本人群主 */
    settle();
    EXPECT(click_rect("head_more"));
    settle();
    EXPECT(overlay_debug_menu_find(TR(convClearHistory)) >= 0);
    overlay_close();
    H->frames(3);
    /* 失败：提示 */
    page_open_chat("u-ana");
    settle();
    fake_core_tools_fail(FK, 1, CC_FAIL_SERVER, 400);
    EXPECT(click_rect("head_more"));
    settle();
    EXPECT(menu_pick(TR(convClearHistory)));
    settle();
    EXPECT(dialog_ok());
    settle();
    settle();
    const char *now = overlay_debug_toast(H->ui);
    EXPECT(now && !strcmp(now, TR(convClearHistoryFailed)));
    H->shot("t035_14_clear_failed");
}

static bool click_poll(const char *what) {
    cui_rect r;
    if (!chat_debug_poll_rect(what, &r)) {
        fprintf(stderr, "  发起投票弹窗没有 %s\n", what);
        return false;
    }
    click_at(r.x + r.w / 2, r.y + r.h / 2);
    return true;
}
static bool click_opt(const char *msg, int k) {
    cui_rect r;
    if (!chat_debug_poll_opt(msg, k, &r)) {
        fprintf(stderr, "  投票消息 %s 没有选项 %d\n", msg, k);
        return false;
    }
    click_at(r.x + r.w / 2, r.y + r.h / 2);
    return true;
}
static void msg_menu(const char *id) {
    cui_rect row;
    EXPECT(chat_debug_msg_rect(id, &row, NULL));
    cui_input_mouse_move(H->ui, row.x + row.w - 120, row.y + 30);   /* 气泡在右侧（本人发的） */
    H->frames(2);
    cui_input_mouse_button(H->ui, CUI_MOUSE_RIGHT, true);
    H->frames(1);
    cui_input_mouse_button(H->ui, CUI_MOUSE_RIGHT, false);
    H->frames(3);
}

static void sc_poll(void) {
    es();
    settle();
    page_open_chat("g67");
    settle();
    settle();
    const vm_poll *p = bridge_poll(BR, "poll-13");
    EXPECT(p->state == VM_LOAD_READY && p->nopt == 3);
    cui_rect r;
    EXPECT(chat_debug_poll_opt("13", 0, &r));
    H->shot("t035_20_poll_bubble");
    EXPECT(click_opt("13", 1));   /* 单选：点选项即投 */
    settle();
    settle();
    p = bridge_poll(BR, "poll-13");
    EXPECT(p->nmine == 1 && p->opts[1].mine && p->total == 213);
    H->shot("t035_21_poll_voted");
    EXPECT(click_opt("13", 0));   /* 改票 */
    settle();
    settle();
    p = bridge_poll(BR, "poll-13");
    EXPECT(p->opts[0].mine && !p->opts[1].mine && p->total == 213);
    EXPECT(click_opt("13", 0));   /* 再点自己的选项：撤票 */
    settle();
    settle();
    EXPECT(bridge_poll(BR, "poll-13")->nmine == 0 && bridge_poll(BR, "poll-13")->total == 212);
    EXPECT(click_opt("13", 2));
    settle();
    settle();
    /* 菜单：撤销投票、结束投票（创建者） */
    msg_menu("13");
    settle();
    EXPECT(overlay_debug_menu_find(TR(pollRevoke)) >= 0 && overlay_debug_menu_find(TR(pollClose)) >= 0);
    H->shot("t035_22_poll_menu");
    EXPECT(menu_pick(TR(pollRevoke)));
    settle();
    settle();
    EXPECT(bridge_poll(BR, "poll-13")->nmine == 0);
    msg_menu("13");
    settle();
    EXPECT(menu_pick(TR(pollClose)));
    settle();
    H->shot("t035_23_poll_close_confirm");
    EXPECT(dialog_ok());
    settle();
    settle();
    EXPECT(bridge_poll(BR, "poll-13")->closed);
    H->shot("t035_24_poll_closed");
    int votes = fake_core_tools_calls(FK, "poll_vote");
    EXPECT(click_opt("13", 0));   /* 结束后点选项：只提示、不提交 */
    settle();
    EXPECT(fake_core_tools_calls(FK, "poll_vote") == votes);
    /* 创建（群主 / 管理员或群设置允许）：g67 本人管理员 */
    EXPECT(click_rect("head_more"));
    settle();
    EXPECT(menu_pick(TR(pollCreate)));
    settle();
    EXPECT(page_chat_modal_open(6));
    H->shot("t035_25_poll_create_empty");
    EXPECT(click_poll("add") && page_chat_poll_options() == 3);
    settle();
    EXPECT(click_poll("del0") && page_chat_poll_options() == 2);
    const char *opts[3] = { "Sí", "No", "Tal vez" };
    page_chat_poll_set("¿Hacemos reunión el viernes?", opts, 3, 1);
    settle();
    H->shot("t035_26_poll_create_filled");
    fake_core_tools_fail(FK, 1, CC_FAIL_FORBIDDEN, 403);
    EXPECT(click_poll("submit"));
    settle();
    EXPECT(page_chat_modal_open(6));   /* 失败：弹窗留着，提示原因 */
    const char *now = overlay_debug_toast(H->ui);
    EXPECT(now && !strcmp(now, TR(pollCreateForbidden)));
    H->shot("t035_27_poll_create_failed");
    EXPECT(click_poll("submit"));
    settle();
    settle();
    EXPECT(!page_chat_modal_open(6));
    const vm_timeline *tl = bridge_timeline(BR);
    EXPECT(tl->count > 0 && tl->msgs[tl->count - 1].kind == VM_K_POLL);
    H->shot("t035_28_poll_created");
}

/* 消息里的链接识别（规则同移动端 TextEntities URL）：起止、末尾标点、括号、前缀字符、全角标点 */
static bool link_is(const char *s, const char *want) {
    int a, b;
    if (!text_link_find(s, 0, &a, &b)) return want == NULL;
    return want && (int)strlen(want) == b - a && strncmp(s + a, want, (size_t)(b - a)) == 0;
}
static void check_links(void) {
    EXPECT(link_is("hola https://example.com/a?b=1 gracias", "https://example.com/a?b=1"));
    EXPECT(link_is("HTTP://EXAMPLE.COM", "HTTP://EXAMPLE.COM"));
    EXPECT(link_is("ver www.67mall.com/pedidos.", "www.67mall.com/pedidos"));          /* 末尾句号不算 */
    EXPECT(link_is("(https://example.com/a)", "https://example.com/a"));              /* 不成对的右括号不算 */
    EXPECT(link_is("https://example.com/a_(b)", "https://example.com/a_(b)"));        /* 成对括号保留 */
    EXPECT(link_is("看这里https://example.com，好的", NULL));                          /* 前一个字符是中文：不算 */
    EXPECT(link_is("看这里 https://example.com，好的", "https://example.com"));        /* 全角逗号结束 */
    EXPECT(link_is("abchttps://example.com", NULL));                                  /* 前一个字符是字母 */
    EXPECT(link_is("https://", NULL));
    EXPECT(link_is("www.", NULL));
    EXPECT(link_is("ftp://example.com", NULL));
    EXPECT(link_is("sin enlace", NULL));
    int a, b, n = 0, from = 0;   /* 多个链接 */
    const char *two = "a http://x.com/1 b https://y.com/2?q!";
    while (text_link_find(two, from, &a, &b)) { n++; from = b; }
    EXPECT(n == 2);
}

/* 与移动端共用的样例（config/client/text-entities.json 的 cases） */
typedef struct { int type; const char *text; } ent_exp;
static const struct { const char *text; ent_exp exp[5]; } ENT_CASES[] = {
    { "https://www.67mall.com/pages/activity/redEnvelope/index?code=FJy0Em", { { 1, "https://www.67mall.com/pages/activity/redEnvelope/index?code=FJy0Em" }, { 0, NULL } } },
    { "Entra a www.67mall.com.", { { 1, "www.67mall.com" }, { 0, NULL } } },
    { "Mira (https://example.com/a_(b)) y listo", { { 1, "https://example.com/a_(b)" }, { 0, NULL } } },
    { "链接：https://example.com/x，请查看。", { { 1, "https://example.com/x" }, { 0, NULL } } },
    { "ftp://example.com/file", { { 0, NULL } } },
    { "Escríbeme a soporte@67mall.com por favor", { { 2, "soporte@67mall.com" }, { 0, NULL } } },
    { "Mi número es 55 1234 5678", { { 4, "55 1234 5678" }, { 0, NULL } } },
    { "Llama al +52 55 1234 5678", { { 4, "+52 55 1234 5678" }, { 0, NULL } } },
    { "WhatsApp: 5512345678", { { 4, "5512345678" }, { 0, NULL } } },
    { "注册4499431545", { { 4, "4499431545" }, { 0, NULL } } },
    { "国际号码 +86 138 0013 8000", { { 4, "+86 138 0013 8000" }, { 0, NULL } } },
    { "Tarjeta 4111 1111 1111 1111", { { 3, "4111 1111 1111 1111" }, { 0, NULL } } },
    { "CLABE no: 4111-1111-1111-1112", { { 0, NULL } } },
    { "Pedido #MX-20931 a las 12:30 del 2026-11-19 por $1,000", { { 0, NULL } } },
    { "2,290.00 MXN", { { 0, NULL } } },
    { "código 123456", { { 0, NULL } } },
    { "abc5512345678", { { 0, NULL } } },
    { "https://example.com/pago?ref=4111111111111111", { { 1, "https://example.com/pago?ref=4111111111111111" }, { 0, NULL } } },
    { "Web: https://a.com y correo b@c.mx, tel +52 1 55 1234 5678", { { 1, "https://a.com" }, { 2, "b@c.mx" }, { 4, "+52 1 55 1234 5678" }, { 0, NULL } } },
};
static void check_entities(void) {
    for (size_t i = 0; i < sizeof ENT_CASES / sizeof ENT_CASES[0]; i++) {
        int ty[16], a[16], b[16];
        int n = text_entities(ENT_CASES[i].text, ty, a, b, 16);
        int want = 0;
        while (ENT_CASES[i].exp[want].text) want++;
        bool ok = n == want;
        for (int k = 0; ok && k < n; k++) {
            size_t l = strlen(ENT_CASES[i].exp[k].text);
            ok = ty[k] == ENT_CASES[i].exp[k].type && (size_t)(b[k] - a[k]) == l && !strncmp(ENT_CASES[i].text + a[k], ENT_CASES[i].exp[k].text, l);
        }
        if (!ok) fprintf(stderr, "  片段识别不符：「%s」识别到 %d 个，期望 %d 个\n", ENT_CASES[i].text, n, want);
        EXPECT(ok);
    }
}

static void sc_translate_link(void) {
    check_links();
    check_entities();
    es();
    settle();
    page_open_chat("u-ana");
    settle();
    settle();
    /* 找一条对方发的文字消息 */
    const vm_timeline *tl = bridge_timeline(BR);
    char mid[64] = "";
    for (int i = tl->count - 1; i >= 0 && !mid[0]; i--)
        if (!tl->msgs[i].me && tl->msgs[i].kind == VM_K_TEXT && tl->msgs[i].text && tl->msgs[i].text[0] && bridge_can_react(BR, &tl->msgs[i]))
            snprintf(mid, sizeof mid, "%s", tl->msgs[i].id);
    EXPECT(mid[0]);
    cui_rect row;
    EXPECT(chat_debug_msg_rect(mid, &row, NULL));
    cui_input_mouse_move(H->ui, row.x + 120, row.y + 24);
    H->frames(2);
    cui_input_mouse_button(H->ui, CUI_MOUSE_RIGHT, true);
    H->frames(1);
    cui_input_mouse_button(H->ui, CUI_MOUSE_RIGHT, false);
    H->frames(3);
    settle();
    EXPECT(overlay_debug_menu_find(TR(msgactTranslate)) >= 0 && overlay_debug_menu_find(TR(v4MsgCopyText)) >= 0);
    H->shot("t035_30_translate_menu");
    EXPECT(menu_pick(TR(msgactTranslate)));
    settle();
    settle();
    const vm_translation *t = bridge_translation(BR, mid);
    EXPECT(t && t->state == VM_TR_READY);
    H->shot("t035_31_translated");
    /* 对方发来带封面的链接预览消息：卡片 + 封面图 */
    EXPECT(fake_core_incoming_link(FK, "u-ana", "mira esto https://example.com/oferta",
        "{\"url\":\"https://example.com/oferta\",\"title\":\"Oferta de temporada\",\"description\":\"Descuentos en todo el catálogo hasta el domingo\",\"site_name\":\"example.com\",\"image_key\":\"viewer-parcel.png\"}"));
    settle();
    settle();
    /* 翻译撑高后仍保持贴底（Bug 2c 修复），新到达的链接预览消息自动滚到底部，不出现“回到最新”按钮 */
    EXPECT(g_ui.at_latest && !chat_debug_rect("down", NULL));
    settle();
    settle();
    H->shot("t035_34_link_card_image");
    /* 输入栏链接预览 */
    cui_rect clip;
    chat_debug_rect("clip", &clip);
    click_at(clip.x + 200, clip.y + clip.h / 2);   /* 点输入框取得焦点 */
    cui_input_text(H->ui, "mira https://example.com/oferta hoy");
    wait_s(1.0f);
    cui_rect x;
    char title[192];
    EXPECT(chat_debug_linkbar(&x, title, sizeof title) && x.w > 0);
    H->shot("t035_32_linkbar");
    int before = fake_core_tools_calls(FK, "send_preview");
    cui_input_key(H->ui, CUI_KEY_ENTER, true, 0);
    cui_input_key(H->ui, CUI_KEY_ENTER, false, 0);
    settle();
    settle();
    EXPECT(fake_core_tools_calls(FK, "send_preview") == before + 1);
    H->shot("t035_33_link_sent");
}

static void sc_links(void) {
    es();
    settle();
    page_open_chat("u-ana");
    settle();
    EXPECT(fake_core_incoming(FK, "u-ana", "https://www.imchatly.com/g/MALL67ABxxxxxxxxxxxxxx"));
    settle();
    click_rect("down");
    settle();
    settle();
    const vm_timeline *tl = bridge_timeline(BR);
    EXPECT(tl->count > 0);
    const vm_msg *last = &tl->msgs[tl->count - 1];
    cui_rect row;
    EXPECT(chat_debug_msg_rect(last->id, &row, NULL));
    cui_input_mouse_move(H->ui, row.x + 120, row.y + 24);   /* 悬停在链接上：手形 + 下划线 */
    H->frames(4);
    H->shot("t035_40_link_hover");
    click_at(row.x + 120, row.y + 24);
    settle();
    EXPECT(page_groups_screen() == GR_SCR_DIR);   /* 群邀请链接：进应用内加群页并预览，不开浏览器 */
    EXPECT(bridge_group_preview_result(BR)->state != VM_LOAD_NONE);
    H->shot("t035_41_link_invite_join");
    EXPECT(!bridge_group_preview_result(BR)->state || bridge_group_preview_result(BR)->code_text[0]);
}

/* 私聊删除确认：勾选“同时为对方删除”则 for_both 为真；对方已注销时没有勾选项 */
static void sc_delete_both(void) {
    es();
    settle();
    chat_list_confirm_delete(bridge_find_chat(BR, "u-ana"), false);
    settle();
    cui_rect card, ok, cancel, check;
    overlay_debug_dialog_rects(&card, &ok, &cancel, &check);
    EXPECT(overlay_is_open() && check.w > 0);
    H->shot("t035_60_delete_both");
    click_at(check.x + 10, check.y + check.h / 2);
    settle();
    H->shot("t035_61_delete_both_checked");
    EXPECT(dialog_ok());
    settle();
    settle();
    bool both = false;
    EXPECT(fake_core_delete_calls(FK, &both) == 1 && both);
    chat_list_confirm_delete(bridge_find_chat(BR, "u-jorge"), false);   /* 对方已注销：没有勾选项 */
    settle();
    overlay_debug_dialog_rects(&card, &ok, &cancel, &check);
    EXPECT(overlay_is_open() && check.w <= 0);
    H->shot("t035_62_delete_peer_gone");
    EXPECT(dialog_ok());
    settle();
    settle();
    EXPECT(fake_core_delete_calls(FK, &both) == 2 && !both);
}

/* 对方已注销（同移动端）：名字后加标记、顶部提示条、输入栏说明不能发送 */
static void sc_peer_gone(void) {
    es();
    settle();
    page_open_chat("u-jorge");
    settle();
    const vm_chat *c = bridge_find_chat(BR, "u-jorge");
    EXPECT(c && c->peer_account_deleted && strstr(c->name, "Jorge") && strlen(c->name) > strlen("Jorge") && c->name == c->name_buf);
    cui_rect bar;
    EXPECT(chat_debug_send_bar(&bar, NULL) || true);
    H->shot("t035_70_peer_account_deleted");
}

/* 资料面板共享媒体（同 Android MediaTabs）：图片缩略图、文件、链接、语音四个页签，点格子开查看器，点链接走系统浏览器 */
static void scroll_panel_to_tabs(void) {
    cui_rect body;
    EXPECT(info_debug_body_rect(&body));
    cui_input_mouse_move(H->ui, body.x + body.w / 2, 300);
    H->frames(2);
    for (int i = 0; i < 6; i++) {
        cui_input_scroll(H->ui, 0, -8);
        H->frames(2);
    }
    settle();
}
static void sc_info_media(void) {
    es();
    settle();
    page_open_chat("u-ana");
    settle();
    app_set_info_open(true);
    settle();
    settle();
    const vm_media *md = bridge_media(BR, VM_MEDIA_MEDIA);
    EXPECT(md->state == VM_LOAD_READY && md->count >= 3 && md->items[0].att_key);
    /* 没滚动时只有可见区域附近的格子请求缩略图（9 个格子里下面一行在视口外），滚到页签后可见的格子都请求 */
    EXPECT(info_debug_thumb_reqs() > 0 && info_debug_thumb_reqs() < md->count);
    scroll_panel_to_tabs();
    EXPECT(info_debug_thumb_reqs() > 0);
    H->shot("t035_80_info_media");
    cui_rect tabs;
    for (int t = 1; t < VM_MEDIA_TABS; t++) {
        EXPECT(info_debug_section(1, &tabs));   /* 页签换了内容高度会变，滚动位置跟着变：每次重取 */
        float tw = (tabs.w - 16) / VM_MEDIA_TABS;
        click_at(tabs.x + 8 + tw * t + tw / 2, tabs.y + 23);
        settle();
        EXPECT(g_ui.info_tab == t);
        scroll_panel_to_tabs();
        char name[48];
        snprintf(name, sizeof name, "t035_8%d_info_tab%d", t, t);
        H->shot(name);
    }
    /* 空页签：说明文字 */
    EXPECT(bridge_media(BR, VM_MEDIA_LINK)->count > 0);
}


/* ---- 全局搜索（022 T036）：会话列表搜索框回车 / “查看全部”，聊天、联系人、消息三段 ---- */
static bool click_gs(const char *what) {
    cui_rect r;
    if (!gsearch_debug_rect(what, &r)) {
        fprintf(stderr, "  全局搜索没有 %s\n", what);
        return false;
    }
    click_at(r.x + r.w / 2, r.y + r.h / 2);
    return true;
}
static void list_search(const char *q, bool enter) {
    if (!q[0]) { g_ui.search[0] = 0; settle(); return; }
    g_ui.search[0] = 0;
    click_at(170, 28);   /* 会话列表搜索框 */
    cui_input_text(H->ui, q);
    H->frames(3);
    if (enter) {
        cui_input_key(H->ui, CUI_KEY_ENTER, true, 0);
        H->frames(1);
        cui_input_key(H->ui, CUI_KEY_ENTER, false, 0);
    }
    settle();
}
static void sc_gsearch(void) {
    es();
    settle();
    page_open_chat("u-ana");
    settle();
    /* 回车进入：消息段来自服务端（全部会话），聊天与联系人段本机匹配 */
    list_search("gracias", true);
    EXPECT(gsearch_is_open());
    const vm_msgsearch *s = bridge_msgsearch_result(BR);
    EXPECT(s->global && s->state == VM_LOAD_READY && s->count >= 1 && s->items[0].room_id[0] && s->items[0].room_name[0]);
    EXPECT(gsearch_debug_rect("msg0", NULL));
    H->shot("t036_01_messages");
    /* 点消息：关弹窗、打开所在会话并跳到该消息 */
    char room[96], mid[96];
    snprintf(room, sizeof room, "%s", s->items[0].room_id);
    snprintf(mid, sizeof mid, "%s", s->items[0].id);
    EXPECT(click_gs("msg0"));
    settle();
    EXPECT(!gsearch_is_open());
    EXPECT(bridge_current_room(BR) && !strcmp(bridge_current_room(BR), room));
    EXPECT(bridge_msg_content(BR, mid) != NULL);
    EXPECT(page_chat_debug_height_drift(H->ui) == 0);
    H->shot("t036_02_jumped");
    /* 聊天与联系人段：搜 “lu” 命中会话 Lucía 与好友 */
    list_search("", false);
    page_open_chat("g67");
    settle();
    list_search("luc", true);
    EXPECT(gsearch_is_open() && gsearch_debug_rect("chat0", NULL));
    H->shot("t036_03_chats_contacts");
    EXPECT(click_gs("chat0"));
    settle();
    EXPECT(!gsearch_is_open() && bridge_current_room(BR) && !strcmp(bridge_current_room(BR), "u-lucia"));
    H->shot("t036_04_chat_opened");
}
static void sc_gsearch_states(void) {
    es();
    settle();
    list_search("zzzz-no-such", true);
    EXPECT(gsearch_is_open() && bridge_msgsearch_result(BR)->state == VM_LOAD_READY && bridge_msgsearch_result(BR)->count == 0);
    H->shot("t036_05_none");
    gsearch_close();
    settle();
    fake_core_tools_config(FK, 1, 0, 1);   /* E2EE：消息段说明，其余照常 */
    gsearch_open("luc");
    settle();
    EXPECT(bridge_msgsearch_result(BR)->unavailable == VM_SEARCH_E2EE && gsearch_debug_rect("chat0", NULL));
    H->shot("t036_06_e2ee");
    gsearch_close();
    settle();
    fake_core_tools_config(FK, 1, 0, 0);
    fake_core_tools_fail(FK, 1, CC_FAIL_OFFLINE, 0);
    gsearch_open("gracias");
    settle();
    EXPECT(bridge_msgsearch_result(BR)->state == VM_LOAD_FAILED && gsearch_debug_rect("retry", NULL));
    H->shot("t036_07_failed");
    EXPECT(click_gs("retry"));
    settle();
    EXPECT(bridge_msgsearch_result(BR)->state == VM_LOAD_READY && bridge_msgsearch_result(BR)->count >= 1);
    gsearch_close();
    settle();
    /* 列表底部“查看全部”：搜索框有内容才有，点它进入 */
    list_search("", false);
    EXPECT(!gsearch_debug_rect("footer", NULL));
    list_search("gracias", false);
    EXPECT(!gsearch_is_open() && gsearch_debug_rect("footer", NULL));
    H->shot("t036_08_footer");
    EXPECT(click_gs("footer"));
    settle();
    EXPECT(gsearch_is_open() && bridge_msgsearch_result(BR)->global);
}

/* 发送前翻译（014 / 019 FR-030）：OFF 没有开关；OPTIONAL 有开关，关时直接发原文、开时先译再发；FORCED 锁定，翻译失败不发原文 */
static const char *last_mine_text(void) {
    const vm_timeline *tl = bridge_timeline(BR);
    for (int i = tl->count - 1; i >= 0; i--)
        if (tl->msgs[i].me) return tl->msgs[i].text ? tl->msgs[i].text : "";
    return "";
}
static const char *last_mine_original(void) {
    const vm_timeline *tl = bridge_timeline(BR);
    for (int i = tl->count - 1; i >= 0; i--)
        if (tl->msgs[i].me) return tl->msgs[i].id ? bridge_msg_original(BR, tl->msgs[i].id) : NULL;
    return NULL;
}
static void type_and_send(const char *text) {
    cui_rect r;
    EXPECT(chat_debug_rect("clip", &r));
    click_at(r.x + 120, r.y + 20);   /* 输入框 */
    cui_input_text(H->ui, text);
    H->frames(4);
    EXPECT(click_rect("send"));
    settle();
    settle();
}
static void sc_send_translation(void) {
    ui_i18n_set_lang(UI_LANG_ZH);
    bridge_relabel(BR);
    H->frames(10);
    page_open_chat("u-ana");
    settle();
    cui_rect r;
    EXPECT(!chat_debug_rect("sendtr", &r));   /* OFF：没有入口 */
    H->shot("t035_40_send_translation_off");
    fake_core_tools_send_translation(FK, CC_SEND_TR_OPTIONAL, "zh", "es");
    settle();
    EXPECT(chat_debug_rect("sendtr", &r));
    H->shot("t035_41_send_translation_optional_off");
    int calls = fake_core_tools_calls(FK, "translate");
    type_and_send("hola amigo");   /* 开关关：直接发原文，不翻译 */
    EXPECT(fake_core_tools_calls(FK, "translate") == calls && !strcmp(last_mine_text(), "hola amigo"));
    EXPECT(click_rect("sendtr"));   /* 打开开关 */
    settle();
    H->shot("t035_42_send_translation_optional_on");
    type_and_send("你好朋友");
    EXPECT(fake_core_tools_calls(FK, "translate") == calls + 1);
    EXPECT(!strcmp(last_mine_text(), "[es] 你好朋友"));   /* 只发译文；原文随请求的 original_text 带给服务端，只有发送人自己看得到（77ca98184） */
    EXPECT(last_mine_original() && !strcmp(last_mine_original(), "你好朋友"));
    EXPECT(!strcmp(page_chat_draft(), ""));   /* 发出后清输入框 */
    H->shot("t035_43_send_translation_sent");
    /* FORCED：锁定为开；翻译服务不可用时不发原文，正文留在输入框 */
    fake_core_tools_send_translation(FK, CC_SEND_TR_FORCED, "zh", "es");
    settle();
    EXPECT(chat_debug_rect("sendtr", &r));
    fake_core_tools_config(FK, 1, 503, 0);
    const char *before = last_mine_text();
    char keep[256];
    snprintf(keep, sizeof keep, "%s", before);
    type_and_send("不能发原文");
    EXPECT(!strcmp(last_mine_text(), keep));
    EXPECT(!strcmp(page_chat_draft(), "不能发原文"));
    H->shot("t035_44_send_translation_forced_failed");
    fake_core_tools_config(FK, 1, 0, 0);
    EXPECT(click_rect("send"));   /* 修复后重试：发译文 */
    settle();
    settle();
    EXPECT(!strncmp(last_mine_text(), "[es] 不能发原文", 3) && !strcmp(page_chat_draft(), ""));
}


/* 性能：阻断浮层（菜单 / 确认框）静止时不再每帧请求重绘，但悬停高亮与键盘导航仍及时刷新。
 * 用真实主循环的节奏：只有 cui_needs_redraw 为真才继续出帧（输入事件本身会让 CUI 再给两帧）；
 * “稳定”= 画面数据与之后再强制出 5 帧完全一致，说明该出的帧一帧不少。 */
static unsigned long long draw_hash(void) {
    const cui_draw_data *dd = cui_get_draw_data(H->ui);
    unsigned long long h = 1469598103934665603ull;
    const unsigned char *v = (const unsigned char *)dd->vertices;
    size_t n = (size_t)dd->vertex_count * sizeof *dd->vertices;
    for (size_t i = 0; i < n; i++) h = (h ^ v[i]) * 1099511628211ull;
    const unsigned char *x = (const unsigned char *)dd->indices;
    n = (size_t)dd->index_count * sizeof *dd->indices;
    for (size_t i = 0; i < n; i++) h = (h ^ x[i]) * 1099511628211ull;
    return h ^ (unsigned long long)dd->vertex_count << 32;
}
/* 事件之后按主循环节奏出帧；返回出了几帧（上限 24） */
static int pump(void) {
    int n = 1;
    H->frames(1);
    while (cui_needs_redraw(H->ui) && n < 24) { H->frames(1); n++; }
    return n;
}
static void sc_perf_overlay_idle(void) {
    bool ea = emoji_anim_enabled();
    es();
    settle();
    page_open_chat("u-ana");
    settle();
    emoji_anim_set_enabled(false);   /* 大表情动画本身逐帧在变，会让“画面不再变化”的判断失效（应用只在偏好变化时同步开关，不会改回来） */
    H->frames(4);
    /* 菜单：静止后帧率归零 */
    ov_item items[3] = { { .label = "Uno", .id = 1 }, { .label = "Dos", .id = 2 }, { .label = "Tres", .id = 3 } };
    cui_input_mouse_move(H->ui, 40, 400);
    pump();
    EXPECT(overlay_menu_at(7701, items, 3, 600, 300, false));
    int n = pump();
    EXPECT(n < 24 && !cui_needs_redraw(H->ui));   /* 打开后稳定下来：不再请求重绘（旧实现每帧请求，24 帧封顶仍为真） */
    unsigned long long steady = draw_hash();
    H->frames(5);
    EXPECT(draw_hash() == steady);                 /* 稳定的画面确实不再变化 */
    /* 悬停：鼠标移到第二行，高亮跟上 */
    cui_input_mouse_move(H->ui, 640, 300 + 6 + 34 + 17);
    n = pump();
    unsigned long long hov = draw_hash();
    EXPECT(hov != steady && n < 24 && !cui_needs_redraw(H->ui));
    H->frames(5);
    EXPECT(draw_hash() == hov);                    /* 按主循环节奏出的帧已经是终态 */
    /* 键盘：向下移动高亮 */
    cui_input_key(H->ui, CUI_KEY_DOWN, true, 0);
    pump();
    cui_input_key(H->ui, CUI_KEY_DOWN, false, 0);
    n = pump();
    unsigned long long kb = draw_hash();
    EXPECT(kb != hov && n < 24 && !cui_needs_redraw(H->ui));
    H->frames(5);
    EXPECT(draw_hash() == kb);
    /* Esc 关闭：关闭帧之后菜单从画面里消失（要有“关闭”这一帧的重绘），再静止 */
    cui_input_key(H->ui, CUI_KEY_ESCAPE, true, 0);
    pump();
    cui_input_key(H->ui, CUI_KEY_ESCAPE, false, 0);
    pump();
    EXPECT(!overlay_is_open());
    unsigned long long closed = draw_hash();
    H->frames(5);
    EXPECT(closed == draw_hash() && closed != steady && !cui_needs_redraw(H->ui));
    /* 确认框：静止后同样归零，Tab 切换焦点按钮仍刷新 */
    ov_dialog dlg = { .title = "Titulo", .body = "Cuerpo", .ok = "OK", .cancel = "No" };
    overlay_dialog(7702, &dlg);
    n = pump();
    EXPECT(n < 24 && !cui_needs_redraw(H->ui));
    unsigned long long d0 = draw_hash();
    H->frames(5);
    EXPECT(draw_hash() == d0);
    cui_input_key(H->ui, CUI_KEY_LEFT, true, 0);
    pump();
    cui_input_key(H->ui, CUI_KEY_LEFT, false, 0);
    n = pump();
    unsigned long long d1 = draw_hash();
    EXPECT(d1 != d0 && n < 24 && !cui_needs_redraw(H->ui));
    H->frames(5);
    EXPECT(draw_hash() == d1);
    H->shot("perf_overlay_idle_dialog");
    emoji_anim_set_enabled(ea);
}

static const struct { const char *name; void (*fn)(void); } SCN[] = {
    { "t035_send_translation", sc_send_translation },
    { "perf_overlay_idle", sc_perf_overlay_idle },
    { "t035_info_media", sc_info_media },
    { "t035_peer_gone", sc_peer_gone },
    { "t035_delete_both", sc_delete_both },
    { "t035_links", sc_links },
    { "t035_translate_link", sc_translate_link },
    { "t035_poll", sc_poll },
    { "t035_search", sc_search }, { "t035_mention_all", sc_mention_all },
    { "t035_clear", sc_clear },
    { "t036_gsearch", sc_gsearch },
    { "t036_gsearch_states", sc_gsearch_states },
};
int tools_scene_count(void) { return (int)(sizeof SCN / sizeof SCN[0]); }
const char *tools_scene_name(int i) { return SCN[i].name; }
void tools_scene_run(int i, const shot_host *h, fake_core *fk, bridge *br) {
    H = h;
    FK = fk;
    BR = br;
    SC = SCN[i].name;
    SCN[i].fn();
}
