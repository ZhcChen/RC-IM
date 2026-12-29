/* 用户资料、在线状态、群成员与共享媒体联调探针（022 T025 / T030 核心接口，命令行，不开窗口）：对本机 API 走一遍
 * 本人 / 陌生人 / 不存在的用户资料、建群后群资料与角色（群主、成员）、在线状态查询、经 WS 收到任命管理员、公告、改名、
 * 移出成员、转让群主的增量、共享媒体分页（link / file）、取消、退出后缓存清空。
 * 用法：core_profile_probe <API 基址> <数据目录>
 *   例：core_profile_probe http://127.0.0.1:8010 .claude/scratch/profile-probe
 * 注册三个一次性账号（t025a / t025b / t025c + 随机数字），密码随机生成、不打印。核心 A、B 各开 WS，C 只登录；
 * A 的另一设备会话建群并做群管理操作。只用于本项目自己的开发环境（本机 API）。全部通过时退出码 0。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../include/chatly_core.h"
#include "../src/api.h"
#include "../src/auth.h"
#include "../src/crypto.h"
#include "../src/fileio.h"
#include "../src/json.h"
#include "../src/net.h"
#include "../src/thread.h"

static int g_fail;
#define EXPECT(cond, what)                                  \
    do {                                                    \
        bool ok_ = (cond);                                  \
        printf("%s %s\n", ok_ ? "[ok]  " : "[FAIL]", what); \
        fflush(stdout);                                     \
        if (!ok_) g_fail++;                                 \
    } while (0)

static char g_room[64];

typedef struct {
    uint32_t kind;
    cc_req req;
    int32_t code;
    char message[128];
    char payload[4096];
} evr;

typedef struct {
    cc_core *c;
    evr ev[4096];
    int n;
} side;

static side A, B, C;

static void ev_pump(side *s) {
    const cc_event *v;
    size_t n = cc_events_poll(s->c, &v);
    for (size_t i = 0; i < n && s->n < 4096; i++) {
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

static int wait_req(side *s, cc_req r) {
    if (!r) return -1;
    UNTIL(find_req(s, r) >= 0, 15000);
    return find_req(s, r);
}

static bool done_ok(side *s, cc_req r) {
    int i = wait_req(s, r);
    return i >= 0 && s->ev[i].kind == CC_EV_DONE;
}

static int count_resync(side *s) {
    int n = 0;
    for (int i = 0; i < s->n; i++)
        if (s->ev[i].kind == CC_EV_WS_RESYNC && s->ev[i].req == CC_WS_SESSION) n++;
    return n;
}

static bool call(cc_auth *a, const char *method, const char *path, const char *json, const char *key, char *out, size_t cap) {
    cc_api_req rq;
    memset(&rq, 0, sizeof rq);
    rq.method = method;
    rq.path = path;
    rq.json = json;
    cc_api_result r;
    bool ok = cc_auth_call(a, &rq, &r, 0) == 0;
    if (ok && key) {
        const cj_val *obj = cj_obj_get(r.payload, "room") ? cj_obj_get(r.payload, "room") : r.payload;
        const char *id = cj_get_str(cj_obj_get(obj, key));
        ok = id != NULL;
        if (id) snprintf(out, cap, "%s", id);
    }
    if (!ok) printf("        请求失败 %s %s：HTTP %ld %s\n", method, path, r.status, r.message);
    cc_api_result_free(&r);
    return ok;
}

static void on_end(void *ctx, int reason, const char *msg) {
    (void)ctx;
    printf("        旁路会话结束 reason=%d %s\n", reason, msg ? msg : "");
}

static cc_core *make_core(const char *base, const char *ws, const char *dir) {
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = base;
    cfg.ws_url = ws;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cfg.ui_language = "zh-Hans";
    cfg.data_dir = dir;
    return cc_core_create(&cfg);
}

static const char *payload_of(side *s, int i) { return i >= 0 ? s->ev[i].payload : ""; }

static int role(side *s, const char *uid) { return cc_group_member_role(s->c, g_room, uid); }

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "用法：%s <API 基址> <数据目录>\n", argv[0]);
        return 2;
    }
    const char *base = argv[1];
    if (strncmp(base, "http://127.0.0.1:", 17) != 0) {
        fprintf(stderr, "只支持本机 API：http://127.0.0.1:<端口>\n");
        return 2;
    }
    char ws[128], dir_a[1024], dir_b[1024], dir_c[1024];
    snprintf(ws, sizeof ws, "ws://%s/ws", base + 7);
    snprintf(dir_a, sizeof dir_a, "%s/a", argv[2]);
    snprintf(dir_b, sizeof dir_b, "%s/b", argv[2]);
    snprintf(dir_c, sizeof dir_c, "%s/c", argv[2]);
    printf("%s\nAPI %s，WS %s\n", cc_version(), base, ws);
    cc_path_remove_tree(argv[2]);
    if (cc_path_mkdirs(dir_a) != 0 || cc_path_mkdirs(dir_b) != 0 || cc_path_mkdirs(dir_c) != 0) return 2;
    A.c = make_core(base, ws, dir_a);
    B.c = make_core(base, ws, dir_b);
    C.c = make_core(base, ws, dir_c);
    cc_net_config nc = { CC_PROXY_DIRECT, NULL, 0, "Chatly-probe/0" };
    char err[256] = "";
    cc_net *n = cc_net_create(&nc, err, sizeof err);
    cc_api_config acfg = { base, "zh-Hans", "macos", "4.2.0", NULL };
    cc_api *api = n ? cc_api_create(n, &acfg) : NULL;
    cc_auth *adev = api ? cc_auth_create(api, "Mac", "macos", on_end, NULL) : NULL; /* A 的另一设备 */
    if (!A.c || !B.c || !C.c || !adev) {
        fprintf(stderr, "初始化失败：%s %s\n", cc_last_error(), err);
        return 2;
    }
    uint8_t rnd[32];
    cc_random_bytes(rnd, sizeof rnd);
    unsigned tag = (unsigned)((rnd[0] << 16 | rnd[1] << 8 | rnd[2]) % 1000000);
    char acc_a[64], acc_b[64], acc_c[64], pw_a[40], pw_b[40], pw_c[40];
    snprintf(acc_a, sizeof acc_a, "t025a%u", tag);
    snprintf(acc_b, sizeof acc_b, "t025b%u", tag);
    snprintf(acc_c, sizeof acc_c, "t025c%u", tag);
    printf("账号 %s / %s / %s\n", acc_a, acc_b, acc_c);
    cc_hex_lower(rnd + 3, 8, pw_a);
    strcat(pw_a, "Aa1");
    cc_hex_lower(rnd + 11, 8, pw_b);
    strcat(pw_b, "Aa1");
    cc_hex_lower(rnd + 19, 8, pw_c);
    strcat(pw_c, "Aa1");
    EXPECT(done_ok(&A, cc_auth_register(A.c, acc_a, pw_a, acc_a)), "核心 A 注册并登录");
    EXPECT(done_ok(&B, cc_auth_register(B.c, acc_b, pw_b, acc_b)), "核心 B 注册并登录");
    EXPECT(done_ok(&C, cc_auth_register(C.c, acc_c, pw_c, acc_c)), "核心 C 注册并登录");
    cc_api_result r;
    EXPECT(cc_auth_do_login(adev, acc_a, pw_a, NULL, &r) == 0, "A 的另一设备登录");
    cc_api_result_free(&r);
    memset(pw_a, 0, sizeof pw_a);
    memset(pw_b, 0, sizeof pw_b);
    memset(pw_c, 0, sizeof pw_c);
    cc_session_info sa, sb, sc;
    cc_session_get(A.c, &sa);
    cc_session_get(B.c, &sb);
    cc_session_get(C.c, &sc);
    static char buf[65536];
    int i;
    cc_req q;

    /* 1. 用户资料：本人、陌生人、不存在 */
    q = cc_user_profile_load(A.c, sa.user_id);
    i = wait_req(&A, q);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_DONE && strstr(payload_of(&A, i), "\"is_self\":true"), "A 查本人资料：is_self");
    printf("        %.400s\n", payload_of(&A, i));
    q = cc_user_profile_load(A.c, sb.user_id);
    i = wait_req(&A, q);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_DONE && strstr(payload_of(&A, i), "\"is_friend\":false") &&
               strstr(payload_of(&A, i), "\"phone\":null"),
           "A 查陌生人 B：资料卡，没有手机号");
    printf("        %.400s\n", payload_of(&A, i));
    q = cc_user_profile_load(A.c, "00000000-0000-4000-8000-000000000000");
    i = wait_req(&A, q);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_FAILED && A.ev[i].code == 40401, "不存在的用户：FAILED 40401");
    if (i >= 0) printf("        code=%d %.200s\n", A.ev[i].code, payload_of(&A, i));

    /* 2. 建群：A 群主，B、C 成员 */
    char body[512];
    snprintf(body, sizeof body, "{\"name\":\"t025 probe\",\"room_type\":\"group\",\"member_ids\":[\"%s\",\"%s\"]}", sb.user_id,
             sc.user_id);
    EXPECT(call(adev, "POST", "/rooms", body, "id", g_room, sizeof g_room), "A 建群拉 B、C");
    printf("        房间 %s\n", g_room);
    EXPECT(cc_ws_start(A.c) == 0 && cc_ws_start(B.c) == 0, "A、B 启动 WS");
    UNTIL(count_resync(&A) > 0 && count_resync(&B) > 0, 10000);
    EXPECT(count_resync(&A) > 0 && count_resync(&B) > 0, "WS 就绪");
    EXPECT(done_ok(&A, cc_chat_list_sync(A.c)) && done_ok(&B, cc_chat_list_sync(B.c)), "同步会话列表");
    q = cc_group_load(A.c, g_room);
    i = wait_req(&A, q);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_DONE && strstr(payload_of(&A, i), "\"member_count\":3") &&
               strstr(payload_of(&A, i), "\"my_role\":3"),
           "A 加载群资料：3 人，本人群主");
    printf("        %.400s\n", payload_of(&A, i));
    char owner[64] = "";
    EXPECT(cc_group_my_role(A.c, g_room, owner, sizeof owner) == CC_GROUP_ROLE_OWNER && !strcmp(owner, sa.user_id),
           "A：owner_id 为本人");
    EXPECT(role(&A, sb.user_id) == CC_GROUP_ROLE_MEMBER && role(&A, sc.user_id) == CC_GROUP_ROLE_MEMBER,
           "A：B、C 为成员（二分查找）");
    EXPECT(cc_group_members_get(A.c, g_room, 0, 0, buf, sizeof buf) > 0 && strstr(buf, "\"total\":3"), "A：成员分页");
    printf("        %.500s\n", buf);
    EXPECT(done_ok(&B, cc_group_load(B.c, g_room)) && cc_group_my_role(B.c, g_room, NULL, 0) == CC_GROUP_ROLE_MEMBER,
           "B 加载群资料：本人成员");

    /* 3. 在线状态 */
    const char *ids[3] = { sa.user_id, sb.user_id, sc.user_id };
    q = cc_presence_query(A.c, ids, 3);
    i = wait_req(&A, q);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_DONE && strstr(payload_of(&A, i), "\"supported\":true"), "A 查在线状态");
    cc_presence pb, pc;
    int rb = cc_presence_get(A.c, sb.user_id, &pb), rc = cc_presence_get(A.c, sc.user_id, &pc);
    printf("        B: rc=%d online=%d last=%lld bucket=%d；C: rc=%d online=%d bucket=%d\n", rb, pb.online,
           (long long)pb.last_seen_ms, pb.bucket, rc, pc.online, pc.bucket);
    EXPECT(rb == 0 && pb.online, "B（WS 在线）显示在线");

    /* 4. WS 增量：任命管理员、公告、改名、移出、转让 */
    int from = A.n, fromb = B.n;
    snprintf(body, sizeof body, "{\"user_id\":\"%s\",\"role\":\"admin\"}", sb.user_id);
    char path[256];
    snprintf(path, sizeof path, "/rooms/%s/admins", g_room);
    EXPECT(call(adev, "POST", path, body, NULL, NULL, 0), "A 的另一设备任命 B 为管理员");
    UNTIL(role(&A, sb.user_id) == CC_GROUP_ROLE_ADMIN && cc_group_my_role(B.c, g_room, NULL, 0) == CC_GROUP_ROLE_ADMIN, 8000);
    EXPECT(role(&A, sb.user_id) == CC_GROUP_ROLE_ADMIN, "A 经 WS：B 变管理员");
    EXPECT(cc_group_my_role(B.c, g_room, NULL, 0) == CC_GROUP_ROLE_ADMIN, "B 经 WS：本人变管理员");
    (void)from;
    (void)fromb;

    snprintf(path, sizeof path, "/rooms/%s/announcement", g_room);
    EXPECT(call(adev, "PUT", path, "{\"content\":\"t025 公告\"}", NULL, NULL, 0), "发布公告");
    UNTIL(cc_group_info_get(A.c, g_room, buf, sizeof buf) > 0 && strstr(buf, "t025 公告"), 8000);
    EXPECT(strstr(buf, "\"content\":\"t025 公告\"") != NULL, "A 经 WS：公告更新");

    snprintf(path, sizeof path, "/rooms/%s", g_room);
    EXPECT(call(adev, "PATCH", path, "{\"name\":\"t025 改名\"}", NULL, NULL, 0), "群改名");
    UNTIL(cc_group_info_get(A.c, g_room, buf, sizeof buf) > 0 && strstr(buf, "t025 改名"), 8000);
    EXPECT(strstr(buf, "\"name\":\"t025 改名\"") != NULL, "A 经 WS：群名更新");

    snprintf(path, sizeof path, "/rooms/%s/members/%s", g_room, sc.user_id);
    EXPECT(call(adev, "DELETE", path, NULL, NULL, NULL, 0), "移出 C");
    UNTIL(role(&A, sc.user_id) == CC_GROUP_ROLE_NONE && role(&B, sc.user_id) == CC_GROUP_ROLE_NONE, 8000);
    EXPECT(role(&A, sc.user_id) == CC_GROUP_ROLE_NONE && role(&B, sc.user_id) == CC_GROUP_ROLE_NONE, "A、B 经 WS：C 不在群里");
    EXPECT(cc_group_info_get(A.c, g_room, buf, sizeof buf) > 0 && strstr(buf, "\"member_count\":2"), "A：成员数 2");

    snprintf(path, sizeof path, "/rooms/%s/transfer", g_room);
    snprintf(body, sizeof body, "{\"new_owner_id\":\"%s\"}", sb.user_id);
    EXPECT(call(adev, "POST", path, body, NULL, NULL, 0), "转让群主给 B");
    UNTIL(cc_group_my_role(B.c, g_room, NULL, 0) == CC_GROUP_ROLE_OWNER && role(&A, sa.user_id) == CC_GROUP_ROLE_MEMBER, 8000);
    EXPECT(cc_group_my_role(B.c, g_room, owner, sizeof owner) == CC_GROUP_ROLE_OWNER && !strcmp(owner, sb.user_id),
           "B 经 WS：本人变群主");
    EXPECT(cc_group_my_role(A.c, g_room, NULL, 0) == CC_GROUP_ROLE_MEMBER, "A 经 WS：旧群主降为成员");
    /* 以服务端为准核对一次 */
    EXPECT(done_ok(&A, cc_group_load(A.c, g_room)) && role(&A, sb.user_id) == CC_GROUP_ROLE_OWNER &&
               role(&A, sa.user_id) == CC_GROUP_ROLE_MEMBER,
           "A 重拉：与增量结果一致");

    /* 5. 共享媒体 */
    EXPECT(done_ok(&A, cc_timeline_open(A.c, g_room)), "A 打开会话");
    cc_send_in in;
    memset(&in, 0, sizeof in);
    in.text = "t025 链接 https://example.com/t025";
    EXPECT(done_ok(&A, cc_send_message(A.c, g_room, &in, NULL, 0)), "A 发一条带链接的消息");
    q = cc_room_media_load(A.c, g_room, "link", NULL, 10);
    i = wait_req(&A, q);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_DONE && strstr(payload_of(&A, i), "\"items\":"), "共享媒体 link 第一页");
    printf("        %.500s\n", payload_of(&A, i));
    q = cc_room_media_load(A.c, g_room, "file", NULL, 0);
    i = wait_req(&A, q);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_DONE && strstr(payload_of(&A, i), "\"items\":[]"), "共享媒体 file：空");
    q = cc_room_media_load(C.c, g_room, "media", NULL, 0);
    i = wait_req(&C, q);
    EXPECT(i >= 0 && C.ev[i].kind == CC_EV_FAILED, "被移出的 C 查共享媒体：失败");
    if (i >= 0) printf("        code=%d %.200s\n", C.ev[i].code, payload_of(&C, i));
    q = cc_group_load(C.c, g_room);
    i = wait_req(&C, q);
    EXPECT(i >= 0 && C.ev[i].kind == CC_EV_FAILED && cc_group_member_role(C.c, g_room, sa.user_id) == CC_GROUP_ROLE_UNKNOWN,
           "被移出的 C 加载群资料：失败，不留缓存");
    if (i >= 0) printf("        code=%d %.200s\n", C.ev[i].code, payload_of(&C, i));

    /* 6. 取消（排队中） */
    cc_req q1 = cc_group_load(A.c, g_room), q2 = cc_user_profile_load(A.c, sb.user_id);
    bool cancelled = cc_cancel(A.c, q2);
    i = wait_req(&A, q2);
    EXPECT(cancelled && i >= 0 && A.ev[i].kind == CC_EV_FAILED && strstr(payload_of(&A, i), "\"kind\":\"cancelled\""),
           "取消排队中的资料加载");
    EXPECT(done_ok(&A, q1), "前一个群加载照常完成");

    /* 7. 入参大小写不敏感；本机退群删掉群缓存 */
    char upper[64];
    snprintf(upper, sizeof upper, "%s", sb.user_id);
    for (char *x = upper; *x; x++)
        if (*x >= 'a' && *x <= 'z') *x = (char)(*x - 'a' + 'A');
    EXPECT(cc_group_member_role(A.c, g_room, upper) == CC_GROUP_ROLE_OWNER, "大写的 user_id 也能查到角色");
    q = cc_chat_delete(A.c, g_room, false, true);
    i = wait_req(&A, q);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_DONE, "A 退群（cc_chat_delete leave_group）");
    if (i >= 0) printf("        %.200s\n", payload_of(&A, i));
    UNTIL(cc_group_my_role(A.c, g_room, NULL, 0) == CC_GROUP_ROLE_UNKNOWN, 5000);
    EXPECT(cc_group_my_role(A.c, g_room, NULL, 0) == CC_GROUP_ROLE_UNKNOWN, "A 退群后群缓存删除（角色 UNKNOWN）");
    q = cc_group_load(A.c, g_room);
    i = wait_req(&A, q);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_FAILED && cc_group_my_role(A.c, g_room, NULL, 0) == CC_GROUP_ROLE_UNKNOWN,
           "A 退群后重新加载：失败，不留缓存");
    if (i >= 0) printf("        code=%d %.200s\n", A.ev[i].code, payload_of(&A, i));

    /* 8. 退出：缓存清空 */
    EXPECT(done_ok(&A, cc_auth_logout(A.c)), "A 退出登录");
    EXPECT(cc_group_member_role(B.c, g_room, sb.user_id) == CC_GROUP_ROLE_OWNER, "B 的群缓存不受 A 退群 / 退出影响");
    EXPECT(cc_user_profile_get(A.c, sa.user_id, buf, sizeof buf) == 0,
           "退出后资料缓存清空");
    EXPECT(done_ok(&B, cc_auth_logout(B.c)) && done_ok(&C, cc_auth_logout(C.c)), "B、C 退出登录");
    cc_core_destroy(A.c);
    cc_core_destroy(B.c);
    cc_core_destroy(C.c);
    cc_auth_destroy(adev);
    cc_api_destroy(api);
    cc_net_destroy(n);
    printf("%s：%d 项失败\n", g_fail ? "未通过" : "全部通过", g_fail);
    return g_fail ? 1 : 0;
}
