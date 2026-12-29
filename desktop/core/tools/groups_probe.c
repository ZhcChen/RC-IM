/* 群管理核心联调探针（022 T041；命令行，不开窗口）：三个一次性账号 A（群主）、B、C，各一个核心（都连 WS）：
 *   1. 建群：A 带头像拉 B 建群；A、B 的我的群里都有（B 经 WS room_created 重拉）；
 *   2. 资料：A 改名、简介，B 的我的群经 WS room_updated 就地改；换头像；公告；群规增改删；权限开关；全员禁言开关；
 *   3. 成员：设 / 撤 B 管理员（B 的角色经 WS 变）；禁言 B、禁言名单、解禁；群主退群本地拦下；
 *   4. 链接：A 建链接，C 用完整链接预览（joinable）后加入，A 的我的群人数变 3；A 移出 C，C 收到 GROUP_REMOVED kicked；
 *   5. 审批：A 建要审核的链接，C 预览 require_review → 加入为 pending_review → A 看申请并同意 → C 预览 approved → 入群；
 *   6. 邀请：A 移出 C，打开成员邀请且要审批；B 邀请 C 进审批，A 同意后 C 经 WS 收到邀请并接受入群；
 *   7. 群日志翻页；转让给 B，A 退群（GROUP_REMOVED left）；B 解散，C 收到 GROUP_REMOVED dissolved；退出后缓存清空。
 * 用法：core_groups_probe <API 基址> <数据目录（.claude/scratch/ 下的绝对路径）>
 * 注册三个一次性账号（gpa / gpb / gpc + 随机数字），密码随机生成、不打印。只用于本项目自己的开发环境（本机 API）。
 * 全部通过时退出码 0。 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../include/chatly_core.h"
#include "../src/crypto.h"
#include "../src/fileio.h"
#include "../src/imgcodec.h"
#include "../src/json.h"
#include "../src/thread.h"

int cc_core_test_ws_room(cc_core *c, const char *room); /* core.c 的测试钩子：WS 是否已订阅该群 */

static int g_fail;
#define EXPECT(cond, what)                                  \
    do {                                                    \
        bool ok_ = (cond);                                  \
        printf("%s %s\n", ok_ ? "[ok]  " : "[FAIL]", what); \
        fflush(stdout);                                     \
        if (!ok_) g_fail++;                                 \
    } while (0)

static char g_ws[128];

typedef struct {
    uint32_t kind;
    cc_req req;
    int32_t code;
    char message[128];
    char payload[8192];
} evr;

typedef struct {
    cc_core *c;
    evr ev[2048];
    int n;
} side;

static side A, B, C;

static void ev_pump(side *s) {
    if (!s->c) return;
    const cc_event *v;
    size_t n = cc_events_poll(s->c, &v);
    for (size_t i = 0; i < n && s->n < 2048; i++) {
        evr *e = &s->ev[s->n++];
        e->kind = v[i].kind;
        e->req = v[i].req;
        e->code = v[i].code;
        snprintf(e->message, sizeof e->message, "%s", v[i].message ? v[i].message : "");
        snprintf(e->payload, sizeof e->payload, "%s", v[i].payload_json ? v[i].payload_json : "");
    }
}

#define UNTIL(expr, ms)                               \
    do {                                              \
        uint64_t end_ = cc_now_ms() + (uint64_t)(ms); \
        for (;;) {                                    \
            ev_pump(&A);                              \
            ev_pump(&B);                              \
            ev_pump(&C);                              \
            if ((expr) || cc_now_ms() >= end_) break; \
            cc_sleep_ms(10);                          \
        }                                             \
    } while (0)

static int find_req(side *s, cc_req r) {
    for (int i = 0; i < s->n; i++)
        if (s->ev[i].req == r && (s->ev[i].kind == CC_EV_DONE || s->ev[i].kind == CC_EV_FAILED)) return i;
    return -1;
}

static int wait_req(side *s, cc_req r, int ms) {
    if (!r) return -1;
    UNTIL(find_req(s, r) >= 0, ms);
    int i = find_req(s, r);
    if (i >= 0 && s->ev[i].kind == CC_EV_FAILED) printf("        FAILED %s %.300s\n", s->ev[i].message, s->ev[i].payload);
    return i;
}

static bool is_done(side *s, int i) { return i >= 0 && s->ev[i].kind == CC_EV_DONE; }
static bool is_failed(side *s, int i) { return i >= 0 && s->ev[i].kind == CC_EV_FAILED; }
static bool has(const char *s, const char *n) { return s && strstr(s, n) != NULL; }

static int find_kind(side *s, uint32_t kind, const char *needle, int from) {
    for (int i = from; i < s->n; i++)
        if (s->ev[i].kind == kind && (!needle || strstr(s->ev[i].payload, needle))) return i;
    return -1;
}

static cc_core *make_core(const char *base, const char *dir) {
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = base;
    cfg.ws_url = g_ws;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cfg.ui_language = "zh-Hans";
    cfg.data_dir = dir;
    return cc_core_create(&cfg);
}

static bool make_img(const char *path, int w, int h) {
    cc_imgc_px px;
    memset(&px, 0, sizeof px);
    px.w = w;
    px.h = h;
    px.rgba = malloc((size_t)w * (size_t)h * 4);
    if (!px.rgba) return false;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint8_t *p = px.rgba + ((size_t)y * (size_t)w + (size_t)x) * 4;
            p[0] = (uint8_t)(x * 255 / w);
            p[1] = (uint8_t)(y * 255 / h);
            p[2] = (uint8_t)((x ^ y) & 0xFF);
            p[3] = 255;
        }
    bool ok = cc_imgc_encode(&px, false, 92, path) == CC_IMGC_OK;
    free(px.rgba);
    return ok;
}

/* payload 里按路径取字符串：keys 以 NULL 结尾，数字串当数组下标 */
static bool jget(const char *json, char *out, size_t cap, ...) {
    out[0] = 0;
    cj_doc *d = cj_read(json, strlen(json), NULL);
    const cj_val *v = cj_doc_get_root(d);
    va_list ap;
    va_start(ap, cap);
    const char *k;
    while (v && (k = va_arg(ap, const char *)) != NULL) {
        if (k[0] >= '0' && k[0] <= '9') v = cj_arr_get(v, (size_t)atoi(k));
        else v = cj_obj_get(v, k);
    }
    va_end(ap);
    const char *s = cj_get_str(v);
    if (s) snprintf(out, cap, "%s", s);
    cj_doc_free(d);
    return s != NULL;
}

static bool reg(side *s, const char *base, const char *dir, const char *acc, const char *pw) {
    s->c = make_core(base, dir);
    if (!s->c) return false;
    int i = wait_req(s, cc_auth_register(s->c, acc, pw, acc), 15000);
    return is_done(s, i) && cc_ws_start(s->c) == 0;
}

static int my_groups_has(side *s, const char *room, const char *needle) {
    static char buf[65536];
    if (cc_my_groups_get(s->c, buf, sizeof buf) <= 0) return 0;
    char key[96];
    snprintf(key, sizeof key, "{\"room_id\":\"%s\"", room);
    const char *p = strstr(buf, key);
    if (!p) return 0;
    if (!needle) return 1;
    const char *e = strchr(p + 1, '{'); /* 本项到下一项之前 */
    const char *f = strstr(p, needle);
    return f && (!e || f < e);
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "用法：%s <API 基址> <数据目录（绝对路径）>\n", argv[0]);
        return 2;
    }
    const char *base = argv[1];
    if (strncmp(base, "http://127.0.0.1:", 17) != 0) {
        fprintf(stderr, "只支持本机 API：http://127.0.0.1:<端口>\n");
        return 2;
    }
    if (argv[2][0] != '/' || !strstr(argv[2], "/.claude/scratch/")) {
        fprintf(stderr, "数据目录须是 .claude/scratch/ 下的绝对路径\n");
        return 2;
    }
    char dir_a[1024], dir_b[1024], dir_c[1024], img[1024], img2[1024];
    snprintf(g_ws, sizeof g_ws, "ws://%s/ws", base + 7);
    snprintf(dir_a, sizeof dir_a, "%s/a", argv[2]);
    snprintf(dir_b, sizeof dir_b, "%s/b", argv[2]);
    snprintf(dir_c, sizeof dir_c, "%s/c", argv[2]);
    snprintf(img, sizeof img, "%s/pick.jpg", argv[2]);
    snprintf(img2, sizeof img2, "%s/second.jpg", argv[2]);
    printf("%s\nAPI %s\n", cc_version(), base);
    cc_path_remove_tree(argv[2]);
    if (cc_path_mkdirs(dir_a) != 0 || cc_path_mkdirs(dir_b) != 0 || cc_path_mkdirs(dir_c) != 0) {
        fprintf(stderr, "建目录失败：不继续\n");
        return 2;
    }
    uint8_t rnd[40];
    cc_random_bytes(rnd, sizeof rnd);
    unsigned tag = (unsigned)((rnd[0] << 16 | rnd[1] << 8 | rnd[2]) % 1000000);
    char acc_a[64], acc_b[64], acc_c[64], pw[3][40];
    snprintf(acc_a, sizeof acc_a, "gpa%u", tag);
    snprintf(acc_b, sizeof acc_b, "gpb%u", tag);
    snprintf(acc_c, sizeof acc_c, "gpc%u", tag);
    printf("账号 %s / %s / %s\n", acc_a, acc_b, acc_c);
    for (int k = 0; k < 3; k++) {
        cc_hex_lower(rnd + 3 + k * 8, 8, pw[k]);
        strcat(pw[k], "Aa1");
    }
    EXPECT(reg(&A, base, dir_a, acc_a, pw[0]), "A 注册登录并连 WS");
    EXPECT(reg(&B, base, dir_b, acc_b, pw[1]), "B 注册登录并连 WS");
    EXPECT(reg(&C, base, dir_c, acc_c, pw[2]), "C 注册登录并连 WS");
    memset(pw, 0, sizeof pw);
    if (g_fail) return 1;
    UNTIL(find_kind(&A, CC_EV_WS_RESYNC, NULL, 0) >= 0 && find_kind(&B, CC_EV_WS_RESYNC, NULL, 0) >= 0 &&
              find_kind(&C, CC_EV_WS_RESYNC, NULL, 0) >= 0,
          10000);
    cc_session_info sa, sb, sc;
    cc_session_get(A.c, &sa);
    cc_session_get(B.c, &sb);
    cc_session_get(C.c, &sc);
    static char buf[65536];
    char room[64] = "", t[256];

    /* ---- 1. 建群 ---- */
    int i = wait_req(&A, cc_my_groups_load(A.c), 15000);
    EXPECT(is_done(&A, i) && has(A.ev[i].payload, "\"count\":0"), "A 我的群为空");
    i = wait_req(&B, cc_my_groups_load(B.c), 15000);
    EXPECT(is_done(&B, i) && has(B.ev[i].payload, "\"count\":0"), "B 我的群为空");
    EXPECT(make_img(img, 1600, 1200) && make_img(img2, 300, 300), "准备头像图片");
    const char *mem[] = { sb.user_id };
    cc_group_create_in in;
    memset(&in, 0, sizeof in);
    in.name = "  Grupo probe  ";
    in.description = " desc ";
    in.member_ids = mem;
    in.member_count = 1;
    in.avatar_path = img;
    int fb = B.n;
    i = wait_req(&A, cc_group_create(A.c, &in), 30000);
    EXPECT(is_done(&A, i) && jget(A.ev[i].payload, room, sizeof room, "room", "id", NULL) &&
               has(A.ev[i].payload, "\"added_user_ids\":[\"") && has(A.ev[i].payload, "\"avatar\":{\"ok\":true,\"avatar_url\":\""),
           "A 带头像建群（名字去空白、B 直接拉入、头像签名 → PUT → commit）");
    printf("        群 %s\n", room);
    UNTIL(my_groups_has(&A, room, "\"member_count\":2"), 10000);
    EXPECT(my_groups_has(&A, room, "\"name\":\"Grupo probe\",\"description\":\"desc\",\"avatar_url\":\"http") &&
               my_groups_has(&A, room, "\"member_count\":2"),
           "A 的我的群里有新群（重拉后人数 2、带头像）");
    UNTIL(my_groups_has(&B, room, NULL), 10000);
    EXPECT(my_groups_has(&B, room, NULL) && find_kind(&B, CC_EV_MY_GROUPS, NULL, fb) >= 0, "B 经 WS（room_created）重拉我的群");
    i = wait_req(&A, cc_group_load(A.c, room), 15000);
    EXPECT(is_done(&A, i) && cc_group_my_role(A.c, room, NULL, 0) == CC_GROUP_ROLE_OWNER, "A 加载群资料：本人群主");
    EXPECT(my_groups_has(&A, room, "\"my_role\":3"), "我的群带本人角色（群主）");
    i = wait_req(&B, cc_group_load(B.c, room), 15000);
    EXPECT(is_done(&B, i) && cc_group_my_role(B.c, room, NULL, 0) == CC_GROUP_ROLE_MEMBER, "B 加载群资料：普通成员");

    /* ---- 2. 资料、公告、群规、开关、全员禁言 ---- */
    fb = B.n;
    i = wait_req(&A, cc_group_update(A.c, room, " Grupo nuevo ", "  "), 15000);
    EXPECT(is_done(&A, i) && has(A.ev[i].payload, "\"name\":\"Grupo nuevo\""), "A 改名并清空简介");
    UNTIL(my_groups_has(&B, room, "\"name\":\"Grupo nuevo\""), 10000);
    EXPECT(my_groups_has(&B, room, "\"name\":\"Grupo nuevo\""), "B 的我的群经 WS（room_updated）改名");
    UNTIL(cc_group_info_get(B.c, room, buf, sizeof buf) > 0 && has(buf, "\"name\":\"Grupo nuevo\""), 10000);
    EXPECT(has(buf, "\"name\":\"Grupo nuevo\""), "B 的群资料随之更新");
    i = wait_req(&A, cc_group_update(A.c, room, NULL, "Descripcion"), 15000);
    EXPECT(is_done(&A, i) && my_groups_has(&A, room, "\"description\":\"Descripcion\""), "A 只改简介，我的群就地改");
    char av1[512] = "";
    i = wait_req(&A, cc_group_avatar_set(A.c, room, img2), 30000);
    EXPECT(is_done(&A, i) && jget(A.ev[i].payload, av1, sizeof av1, "avatar_url", NULL) && av1[0], "A 换群头像");
    i = wait_req(&B, cc_group_update(B.c, room, "Hack", NULL), 15000);
    EXPECT(is_failed(&B, i) && B.ev[i].code == 40301, "普通成员改名：403 40301");
    i = wait_req(&A, cc_group_announcement_set(A.c, room, "  Aviso importante  "), 15000);
    EXPECT(is_done(&A, i) && has(A.ev[i].payload, "\"content\":\"Aviso importante\""), "A 发公告（去空白）");
    UNTIL(cc_group_info_get(B.c, room, buf, sizeof buf) > 0 && has(buf, "Aviso importante"), 10000);
    EXPECT(has(buf, "\"announcement\":{\"content\":\"Aviso importante\""), "B 的群资料有公告");
    i = wait_req(&A, cc_group_announcement_set(A.c, room, NULL), 15000);
    EXPECT(is_done(&A, i) && has(A.ev[i].payload, "\"content\":null"), "A 删公告");
    i = wait_req(&A, cc_group_announcement_set(A.c, room, NULL), 15000);
    EXPECT(is_failed(&A, i) && has(A.ev[i].payload, "\"status\":404"), "再删公告：404");
    char rule[64] = "";
    i = wait_req(&A, cc_group_rule_save(A.c, room, NULL, " Regla 1 ", " Sin spam ", 0, 1), 15000);
    EXPECT(is_done(&A, i) && jget(A.ev[i].payload, rule, sizeof rule, "id", NULL) && has(A.ev[i].payload, "\"title\":\"Regla 1\""),
           "A 新建群规");
    i = wait_req(&A, cc_group_rule_save(A.c, room, rule, NULL, "Nada de spam", -1, -1), 15000);
    EXPECT(is_done(&A, i) && has(A.ev[i].payload, "\"content\":\"Nada de spam\"") && has(A.ev[i].payload, "\"title\":\"Regla 1\""),
           "A 只改群规内容");
    i = wait_req(&B, cc_group_rules_load(B.c, room), 15000);
    EXPECT(is_done(&B, i) && has(B.ev[i].payload, rule), "B 看群规");
    i = wait_req(&A, cc_group_rule_delete(A.c, room, rule), 15000);
    EXPECT(is_done(&A, i), "A 删群规");
    i = wait_req(&A, cc_group_rules_load(A.c, room), 15000);
    EXPECT(is_done(&A, i) && !has(A.ev[i].payload, rule), "群规已删");
    cc_group_settings_in st;
    cc_group_settings_in_init(&st);
    st.member_can_pin_messages = 0;
    st.member_can_create_polls = 0;
    i = wait_req(&A, cc_group_settings_set(A.c, room, &st), 15000);
    EXPECT(is_done(&A, i) && has(A.ev[i].payload, "\"member_can_pin_messages\":false") &&
               has(A.ev[i].payload, "\"member_can_create_polls\":false"),
           "A 关掉成员置顶与投票");
    cc_group_policy pol;
    UNTIL(cc_group_policy_get(B.c, room, &pol) == 0 && pol.settings_known && !pol.member_can_pin_messages, 10000);
    EXPECT(cc_group_policy_get(B.c, room, &pol) == 0 && !pol.member_can_pin_messages && !pol.can_pin,
           "B 的权限经 WS 随之更新（不能置顶）");
    i = wait_req(&A, cc_group_global_mute(A.c, room, true, 60), 15000);
    EXPECT(is_done(&A, i) && has(A.ev[i].payload, "\"global_mute_enabled\":true"), "A 开全员禁言 60 分钟");
    UNTIL(cc_group_policy_get(B.c, room, &pol) == 0 && pol.global_mute_enabled, 10000);
    EXPECT(pol.global_mute_enabled && !pol.can_send, "B 不能发言");
    i = wait_req(&A, cc_group_global_mute(A.c, room, false, 0), 15000);
    EXPECT(is_done(&A, i) && has(A.ev[i].payload, "\"global_mute_enabled\":false"), "A 关全员禁言");
    UNTIL(cc_group_policy_get(B.c, room, &pol) == 0 && !pol.global_mute_enabled, 10000);
    EXPECT(!pol.global_mute_enabled && pol.can_send, "B 又能发言");

    /* ---- 3. 管理员、禁言、群主退群 ---- */
    EXPECT(cc_group_member_actions(A.c, room, sb.user_id) ==
               (CC_GROUP_ACT_REMOVE | CC_GROUP_ACT_MUTE | CC_GROUP_ACT_APPOINT_ADMIN | CC_GROUP_ACT_TRANSFER),
           "A 对 B 可移出、禁言、设管理员、转让");
    EXPECT(cc_group_member_actions(B.c, room, sa.user_id) == 0, "B 对群主没有操作");
    i = wait_req(&A, cc_group_admin_set(A.c, room, sb.user_id, true), 15000);
    EXPECT(is_done(&A, i), "A 设 B 为管理员");
    UNTIL(cc_group_my_role(B.c, room, NULL, 0) == CC_GROUP_ROLE_ADMIN, 10000);
    EXPECT(cc_group_my_role(B.c, room, NULL, 0) == CC_GROUP_ROLE_ADMIN, "B 的角色经 WS 变为管理员");
    UNTIL(cc_group_member_actions(A.c, room, sb.user_id) & CC_GROUP_ACT_REVOKE_ADMIN, 10000);
    EXPECT(cc_group_member_actions(A.c, room, sb.user_id) & CC_GROUP_ACT_REVOKE_ADMIN, "A 对 B 可撤销管理员");
    i = wait_req(&A, cc_group_admin_set(A.c, room, sb.user_id, false), 15000);
    EXPECT(is_done(&A, i), "A 撤销 B 的管理员");
    UNTIL(cc_group_my_role(B.c, room, NULL, 0) == CC_GROUP_ROLE_MEMBER, 10000);
    EXPECT(cc_group_my_role(B.c, room, NULL, 0) == CC_GROUP_ROLE_MEMBER, "B 回到普通成员");
    i = wait_req(&A, cc_group_member_mute(A.c, room, sb.user_id, 1), 15000);
    EXPECT(is_done(&A, i), "A 禁言 B 1 小时");
    UNTIL(cc_group_policy_get(B.c, room, &pol) == 0 && pol.my_muted, 10000);
    EXPECT(pol.my_muted && !pol.can_send, "B 经 WS 得知被禁言");
    i = wait_req(&A, cc_group_mutes_load(A.c, room), 15000);
    EXPECT(is_done(&A, i) && has(A.ev[i].payload, sb.user_id), "禁言名单里有 B");
    i = wait_req(&A, cc_group_member_mute(A.c, room, sb.user_id, CC_GROUP_UNMUTE), 15000);
    EXPECT(is_done(&A, i), "A 解禁 B");
    UNTIL(cc_group_policy_get(B.c, room, &pol) == 0 && !pol.my_muted, 10000);
    EXPECT(!pol.my_muted, "B 经 WS 得知解禁");
    int na = A.n;
    i = wait_req(&A, cc_group_leave(A.c, room), 5000);
    EXPECT(is_failed(&A, i) && has(A.ev[i].payload, "\"kind\":\"forbidden\"") && find_kind(&A, CC_EV_GROUP_REMOVED, NULL, na) < 0,
           "群主退群：本地拦下（forbidden）");

    /* ---- 4. 链接入群、移出 ---- */
    char code[64] = "", link_id[64] = "", url[160];
    i = wait_req(&A, cc_group_invite_link_create(A.c, room, 3600, 10, false), 15000);
    EXPECT(is_done(&A, i) && jget(A.ev[i].payload, code, sizeof code, "result", "code", NULL) &&
               jget(A.ev[i].payload, link_id, sizeof link_id, "result", "id", NULL),
           "A 建邀请链接（1 小时、10 次）");
    snprintf(url, sizeof url, "https://www.imchatly.com/g/%s?from=probe", code);
    char parsed[32];
    EXPECT(cc_group_invite_code_parse(url, parsed, sizeof parsed) == 22 && !strcmp(parsed, code), "从完整链接取出邀请码");
    i = wait_req(&A, cc_group_invite_links_load(A.c, room), 15000);
    EXPECT(is_done(&A, i) && has(A.ev[i].payload, code), "链接列表里有它");
    i = wait_req(&C, cc_group_invite_link_preview(C.c, url), 15000);
    EXPECT(is_done(&C, i) && has(C.ev[i].payload, "\"state\":\"joinable\"") && has(C.ev[i].payload, room),
           "C 预览：joinable、带群信息");
    i = wait_req(&C, cc_my_groups_load(C.c), 15000);
    EXPECT(is_done(&C, i), "C 加载我的群");
    i = wait_req(&C, cc_group_invite_link_join(C.c, url), 15000);
    EXPECT(is_done(&C, i) && has(C.ev[i].payload, "\"result\":\"joined\""), "C 经链接加入");
    UNTIL(my_groups_has(&C, room, NULL), 10000);
    EXPECT(my_groups_has(&C, room, NULL), "C 的我的群里有它");
    UNTIL(my_groups_has(&A, room, "\"member_count\":3"), 10000);
    EXPECT(my_groups_has(&A, room, "\"member_count\":3"), "A 经 WS（成员变更）重拉，人数 3");
    i = wait_req(&C, cc_group_invite_link_preview(C.c, code), 15000);
    EXPECT(is_done(&C, i) && has(C.ev[i].payload, "\"state\":\"member\""), "C 再预览：member");
    i = wait_req(&C, cc_group_invite_link_join(C.c, code), 15000);
    EXPECT(is_failed(&C, i) && C.ev[i].code == 40903, "C 再加入：409 40903");
    int nc = C.n;
    UNTIL(cc_core_test_ws_room(C.c, room) == 1, 10000); /* 移出只推给已订阅该群的连接 */
    EXPECT(cc_core_test_ws_room(C.c, room) == 1, "C 的 WS 已订阅该群");
    UNTIL(false, 1500); /* 订阅集合只是本地想订的：等 join 发出并被服务端处理（这个钩子看不到 joined 答复） */
    i = wait_req(&A, cc_group_member_remove(A.c, room, sc.user_id), 15000);
    EXPECT(is_done(&A, i), "A 移出 C");
    UNTIL(find_kind(&C, CC_EV_GROUP_REMOVED, room, nc) >= 0, 10000);
    EXPECT(find_kind(&C, CC_EV_GROUP_REMOVED, "\"reason\":\"kicked\"", nc) >= 0 && !my_groups_has(&C, room, NULL),
           "C 收到 GROUP_REMOVED kicked，我的群删掉");
    i = wait_req(&A, cc_group_invite_link_delete(A.c, room, link_id), 15000);
    EXPECT(is_done(&A, i), "A 删除链接");
    i = wait_req(&C, cc_group_invite_link_preview(C.c, code), 15000);
    EXPECT((is_done(&C, i) && (has(C.ev[i].payload, "\"state\":\"revoked\"") || has(C.ev[i].payload, "\"state\":\"dissolved\""))) ||
               (is_failed(&C, i) && has(C.ev[i].payload, "\"status\":404")),
           "删掉的链接不能再用");
    if (i >= 0) printf("        %.200s\n", C.ev[i].payload);

    /* ---- 5. 要审核的链接 ---- */
    char code2[64] = "", jr[64] = "";
    i = wait_req(&A, cc_group_invite_link_create(A.c, room, 0, 0, true), 15000);
    EXPECT(is_done(&A, i) && jget(A.ev[i].payload, code2, sizeof code2, "result", "code", NULL), "A 建要审核的链接");
    i = wait_req(&C, cc_group_invite_link_preview(C.c, code2), 15000);
    EXPECT(is_done(&C, i) && has(C.ev[i].payload, "\"state\":\"require_review\""), "C 预览：require_review");
    i = wait_req(&C, cc_group_invite_link_join(C.c, code2), 15000);
    EXPECT(is_done(&C, i) && has(C.ev[i].payload, "\"result\":\"pending_review\""), "C 加入：pending_review");
    i = wait_req(&C, cc_group_invite_link_preview(C.c, code2), 15000);
    EXPECT(is_done(&C, i) && has(C.ev[i].payload, "\"state\":\"pending\""), "C 再预览：pending");
    i = wait_req(&A, cc_group_join_requests_load(A.c, room), 15000);
    EXPECT(is_done(&A, i) && jget(A.ev[i].payload, jr, sizeof jr, "result", "requests", "0", "id", NULL) &&
               has(A.ev[i].payload, sc.user_id),
           "A 看入群申请：有 C");
    i = wait_req(&A, cc_group_join_request_review(A.c, room, jr, true, "  bienvenido  "), 15000);
    EXPECT(is_done(&A, i), "A 同意");
    i = wait_req(&C, cc_group_invite_link_preview(C.c, code2), 15000);
    EXPECT(is_done(&C, i) && has(C.ev[i].payload, "\"state\":\"approved\""), "C 预览：approved");
    i = wait_req(&C, cc_group_join(C.c, room), 15000);
    EXPECT(is_done(&C, i), "C 申请通过后入群");
    UNTIL(my_groups_has(&C, room, NULL), 10000);
    EXPECT(my_groups_has(&C, room, NULL), "C 的我的群重拉后有它");

    /* ---- 6. 成员邀请（要审批） ---- */
    nc = C.n;
    UNTIL(cc_core_test_ws_room(C.c, room) == 1, 10000); /* 移出只推给已订阅该群的连接 */
    EXPECT(cc_core_test_ws_room(C.c, room) == 1, "C 的 WS 已订阅该群");
    UNTIL(false, 1500); /* 订阅集合只是本地想订的：等 join 发出并被服务端处理（这个钩子看不到 joined 答复） */
    i = wait_req(&A, cc_group_member_remove(A.c, room, sc.user_id), 15000);
    UNTIL(find_kind(&C, CC_EV_GROUP_REMOVED, room, nc) >= 0, 10000);
    EXPECT(is_done(&A, i) && find_kind(&C, CC_EV_GROUP_REMOVED, room, nc) >= 0, "A 再移出 C");
    cc_group_settings_in_init(&st);
    st.member_can_invite = 1;
    st.invite_requires_approval = 1;
    i = wait_req(&A, cc_group_settings_set(A.c, room, &st), 15000);
    EXPECT(is_done(&A, i) && has(A.ev[i].payload, "\"invite_requires_approval\":true"), "A 打开成员邀请且要审批");
    i = wait_req(&C, cc_group_invitations_load(C.c), 15000);
    EXPECT(is_done(&C, i) && cc_group_invitations_pending(C.c) == 0, "C 收到的群邀请为空");
    UNTIL(cc_group_policy_get(B.c, room, &pol) == 0 && pol.can_invite, 10000);
    EXPECT(pol.can_invite && pol.invite_requires_approval, "B 可邀请（要审批）");
    const char *cc_ids[] = { sc.user_id };
    i = wait_req(&B, cc_group_invite(B.c, room, cc_ids, 1, " ven "), 15000);
    EXPECT(is_done(&B, i) && has(B.ev[i].payload, "\"pending_approvals\":[{"), "B 邀请 C：进审批");
    char ap[64] = "";
    i = wait_req(&A, cc_group_invite_approvals_load(A.c, room, NULL), 15000);
    EXPECT(is_done(&A, i) && jget(A.ev[i].payload, ap, sizeof ap, "result", "approvals", "0", "id", NULL), "A 看邀请审批");
    nc = C.n;
    i = wait_req(&A, cc_group_invite_approval_review(A.c, room, ap, true, NULL), 15000);
    EXPECT(is_done(&A, i), "A 同意邀请");
    UNTIL(cc_group_invitations_pending(C.c) == 1, 10000);
    EXPECT(cc_group_invitations_pending(C.c) == 1 && find_kind(&C, CC_EV_GROUP_INVITATIONS, "\"count\":1", nc) >= 0,
           "C 经 WS（group_invitation）重拉：1 个待处理");
    char inv[64] = "";
    EXPECT(cc_group_invitations_get(C.c, buf, sizeof buf) > 0 && jget(buf, inv, sizeof inv, "items", "0", "id", NULL) &&
               has(buf, room),
           "邀请里有群");
    i = wait_req(&C, cc_group_invitation_respond(C.c, inv, NULL, true), 15000);
    EXPECT(is_done(&C, i) && cc_group_invitations_pending(C.c) == 0, "C 接受邀请（从缓存找群）");
    UNTIL(my_groups_has(&C, room, NULL), 10000);
    EXPECT(my_groups_has(&C, room, NULL), "C 入群");

    /* ---- 7. 日志、转让、退群、解散 ---- */
    i = wait_req(&A, cc_group_logs_load(A.c, room, NULL, 3), 15000);
    char cur[256] = "";
    EXPECT(is_done(&A, i) && has(A.ev[i].payload, "\"has_more\":true") && jget(A.ev[i].payload, cur, sizeof cur, "next_cursor", NULL),
           "A 看群日志第一页（3 条，还有）");
    i = wait_req(&A, cc_group_logs_load(A.c, room, cur, 100), 15000);
    EXPECT(is_done(&A, i) && has(A.ev[i].payload, "\"logs\":[{"), "按游标取下一页");
    i = wait_req(&B, cc_group_logs_load(B.c, room, NULL, 0), 15000);
    EXPECT(is_failed(&B, i) && B.ev[i].code == 40301, "普通成员看日志：403");
    i = wait_req(&A, cc_group_transfer(A.c, room, sb.user_id), 15000);
    EXPECT(is_done(&A, i) && has(A.ev[i].payload, sb.user_id), "A 转让群主给 B");
    UNTIL(cc_group_my_role(B.c, room, NULL, 0) == CC_GROUP_ROLE_OWNER, 10000);
    EXPECT(cc_group_my_role(B.c, room, NULL, 0) == CC_GROUP_ROLE_OWNER, "B 经 WS 成为群主");
    na = A.n;
    i = wait_req(&A, cc_group_leave(A.c, room), 15000);
    EXPECT(is_done(&A, i) && find_kind(&A, CC_EV_GROUP_REMOVED, "\"reason\":\"left\"", na) >= 0 && !my_groups_has(&A, room, NULL),
           "A 退群：GROUP_REMOVED left，我的群删掉");
    UNTIL(cc_group_my_role(A.c, room, NULL, 0) == CC_GROUP_ROLE_UNKNOWN, 5000);
    printf("        A 的角色 %d\n", cc_group_my_role(A.c, room, NULL, 0));
    EXPECT(cc_group_my_role(A.c, room, NULL, 0) == CC_GROUP_ROLE_UNKNOWN, "A 的群资料缓存删掉");
    snprintf(t, sizeof t, "%s", room);
    nc = C.n;
    int nb = B.n;
    i = wait_req(&B, cc_group_dissolve(B.c, room), 15000);
    EXPECT(is_done(&B, i) && find_kind(&B, CC_EV_GROUP_REMOVED, "\"reason\":\"dissolved\"", nb) >= 0, "B 解散");
    UNTIL(find_kind(&C, CC_EV_GROUP_REMOVED, "\"reason\":\"dissolved\"", nc) >= 0, 10000);
    EXPECT(find_kind(&C, CC_EV_GROUP_REMOVED, "\"reason\":\"dissolved\"", nc) >= 0 && !my_groups_has(&C, t, NULL),
           "C 经 WS 收到解散，我的群删掉");
    i = wait_req(&C, cc_group_invite_link_preview(C.c, code2), 15000);
    EXPECT((is_done(&C, i) && has(C.ev[i].payload, "\"state\":\"dissolved\"")) || is_failed(&C, i), "解散后链接不能再用");
    if (i >= 0) printf("        %.200s\n", C.ev[i].payload);

    side *all[3] = { &A, &B, &C };
    for (int k = 0; k < 3; k++) {
        i = wait_req(all[k], cc_auth_logout(all[k]->c), 15000);
        EXPECT(is_done(all[k], i) && cc_my_groups_get(all[k]->c, buf, sizeof buf) == 0 &&
                   cc_group_invitations_get(all[k]->c, buf, sizeof buf) == 0,
               "退出：我的群、群邀请缓存清空");
        cc_core_destroy(all[k]->c);
        all[k]->c = NULL; /* 之后的 UNTIL 还会轮询各方：销毁了就不再碰 */
    }
    printf("%s：%d 项失败\n", g_fail ? "未通过" : "全部通过", g_fail);
    return g_fail ? 1 : 0;
}
