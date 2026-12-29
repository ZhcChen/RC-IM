/* 核心缺口联调探针（022 T030 群设置 / T032 缩略图、上传待发行恢复、语音与类型名单；命令行，不开窗口）：
 * A 建群拉 B；
 *   1. 上传策略：读服务端 audio_only / mime_by_part_type；单独一条语音按 audio 发，带正文的语音按 file 发；
 *      名单外的类型本地就以 mime_not_allowed 失败（服务端名单里都有时不覆盖）；
 *   2. 缩略图：A 发大图，B 收到的消息带 thumbnail_key，下载缩略图长边 480；
 *   3. 群设置：B 按设置得出能否置顶，与服务端实际放行一致；A 改设置 / 全员禁言后 B 经 WS 更新；
 *   4. 上传待发行恢复：A 传大文件途中销毁核心，重建登录后该行为 FAILED，重发成功；另一条文件删掉后重发
 *      file_missing、丢弃后不在。
 * 用法：core_gaps_probe <API 基址> <数据目录>
 *   例：core_gaps_probe http://127.0.0.1:8010 /绝对路径/.claude/scratch/gaps-probe
 * 注册两个一次性账号（gapa / gapb + 随机数字），密码随机生成、不打印。只用于本项目自己的开发环境（本机 API）。
 * 全部通过时退出码 0。 */
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../include/chatly_core.h"
#include "../src/api.h"
#include "../src/attach.h"
#include "../src/auth.h"
#include "../src/crypto.h"
#include "../src/db.h"
#include "../src/fileio.h"
#include "../src/imgcodec.h"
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

static char g_room[64], g_ws[128];

typedef struct {
    uint32_t kind;
    cc_req req;
    int32_t code;
    char message[128];
    char payload[4096];
} evr;

typedef struct {
    cc_core *c;
    evr ev[8192];
    int n;
} side;

static side A, B;

static void ev_pump(side *s) {
    if (!s->c) return;
    const cc_event *v;
    size_t n = cc_events_poll(s->c, &v);
    for (size_t i = 0; i < n && s->n < 8192; i++) {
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
    return find_req(s, r);
}

static int count_kind(side *s, uint32_t kind, cc_req r) {
    int n = 0;
    for (int i = 0; i < s->n; i++) n += s->ev[i].kind == kind && s->ev[i].req == r;
    return n;
}

/* 旁路请求；out 收整个响应 JSON（可为 NULL） */
static bool call(cc_auth *a, const char *method, const char *path, const char *json, char *out, size_t cap) {
    cc_api_req rq;
    memset(&rq, 0, sizeof rq);
    rq.method = method;
    rq.path = path;
    rq.json = json;
    cc_api_result r;
    bool ok = cc_auth_call(a, &rq, &r, 0) == 0;
    if (ok && out) {
        char *s = cj_val_write(r.payload, NULL);
        snprintf(out, cap, "%s", s ? s : "");
        free(s);
    }
    if (!ok) printf("        请求失败 %s %s：HTTP %ld %s\n", method, path, r.status, r.message);
    cc_api_result_free(&r);
    return ok;
}

static void on_end(void *ctx, int reason, const char *msg) {
    (void)ctx;
    printf("        旁路会话结束 reason=%d %s\n", reason, msg ? msg : "");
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

static bool write_random(const char *path, size_t n) {
    uint8_t *b = malloc(n);
    if (!b) return false;
    cc_random_bytes(b, n);
    bool ok = cc_file_write_atomic(path, b, n) == 0;
    free(b);
    return ok;
}

static bool make_photo(const char *path) {
    cc_imgc_px px;
    px.w = 3000;
    px.h = 2000;
    px.rgba = malloc((size_t)px.w * (size_t)px.h * 4);
    if (!px.rgba) return false;
    for (int y = 0; y < px.h; y++)
        for (int x = 0; x < px.w; x++) {
            uint8_t *p = px.rgba + ((size_t)y * (size_t)px.w + (size_t)x) * 4;
            p[0] = (uint8_t)(x * 255 / px.w);
            p[1] = (uint8_t)(y * 255 / px.h);
            p[2] = (uint8_t)((x * y) & 0xFF);
            p[3] = 255;
        }
    bool ok = cc_imgc_encode(&px, false, 95, path) == CC_IMGC_OK;
    free(px.rgba);
    return ok;
}

static bool json_str(const char *json, const char *key, char *out, size_t cap) {
    out[0] = 0;
    cj_doc *d = cj_read(json, strlen(json), NULL);
    const char *s = cj_get_str(cj_obj_get(cj_doc_get_root(d), key));
    if (s) snprintf(out, cap, "%s", s);
    cj_doc_free(d);
    return s != NULL;
}

/* 发附件，等结果；DONE 时取服务端消息 ID，返回终态事件下标 */
static int send_files(side *s, const char *text, const char *path, char *id, size_t cap) {
    const char *paths[1] = { path };
    cc_send_files_in in;
    memset(&in, 0, sizeof in);
    in.text = text;
    in.paths = paths;
    in.count = 1;
    cc_req r = cc_send_files(s->c, g_room, &in, NULL, 0);
    int i = wait_req(s, r, 180000);
    if (id) id[0] = 0;
    if (i >= 0 && s->ev[i].kind == CC_EV_DONE && id) json_str(s->ev[i].payload, "message_id", id, cap);
    if (i >= 0 && s->ev[i].kind != CC_EV_DONE) printf("        失败 code=%d %.400s\n", s->ev[i].code, s->ev[i].payload);
    return i;
}

/* 时间线里这条消息（id 为服务端 ID，或 lid 为本地 ID）的第一个附件 */
typedef struct {
    bool found;
    int delivery;
    char type[16], key[512], thumb[512], name[256], mime[64], local_path[1100];
    int64_t size;
} attinfo;

static attinfo att_of(cc_core *c, const char *id, const char *lid) {
    attinfo a;
    memset(&a, 0, sizeof a);
    a.delivery = -1;
    const cc_timeline_view *v = cc_timeline_acquire(c, g_room);
    for (size_t i = 0; v && i < v->count; i++) {
        const cc_timeline_item *it = &v->items[i];
        if (id && (!it->msg.id || strcmp(it->msg.id, id) != 0)) continue;
        if (lid && (!it->local_id || strcmp(it->local_id, lid) != 0)) continue;
        a.found = true;
        a.delivery = it->delivery;
        for (size_t k = 0; k < it->msg.part_count; k++) {
            const cc_attachment *t = it->msg.parts[k].attachment;
            if (!t) continue;
            snprintf(a.type, sizeof a.type, "%s", it->msg.parts[k].type_raw ? it->msg.parts[k].type_raw : "");
            snprintf(a.key, sizeof a.key, "%s", t->key ? t->key : "");
            snprintf(a.thumb, sizeof a.thumb, "%s", t->thumbnail_key ? t->thumbnail_key : "");
            snprintf(a.name, sizeof a.name, "%s", t->name ? t->name : "");
            snprintf(a.mime, sizeof a.mime, "%s", t->mime ? t->mime : "");
            snprintf(a.local_path, sizeof a.local_path, "%s", t->local_path ? t->local_path : "");
            a.size = t->size;
            break;
        }
        break;
    }
    cc_timeline_release(v);
    return a;
}

static cc_group_policy pol_b(void) {
    cc_group_policy p;
    cc_group_policy_get(B.c, g_room, &p);
    return p;
}

/* B 发一条正文，返回终态事件下标 */
static int b_text(const char *text) {
    cc_send_in in;
    memset(&in, 0, sizeof in);
    in.text = text;
    cc_req r = cc_send_message(B.c, g_room, &in, NULL, 0);
    return wait_req(&B, r, 30000);
}

/* 登录（核心重建后用同一账号） */
static bool login(side *s, const char *acc, const char *pw) {
    int i = wait_req(s, cc_auth_login(s->c, acc, pw), 15000);
    return i >= 0 && s->ev[i].kind == CC_EV_DONE;
}

struct cc_db *cc_core_test_db(cc_core *c);

static bool db_has(const char *lid) {
    struct cc_db *db = cc_core_test_db(A.c);
    cc_db_msg m;
    memset(&m, 0, sizeof m);
    bool ok = db && cc_db_msg_get(db, g_room, lid, &m) == 0 && m.state != CC_DB_SENT;
    cc_db_msg_clear(&m);
    return ok;
}

/* A 发大文件，等到有进度后销毁核心（模拟上传途中退出），返回本地 ID */
static bool send_then_quit(const char *base, const char *dir, const char *path, char *lid, size_t cap) {
    const char *paths[1] = { path };
    cc_send_files_in in;
    memset(&in, 0, sizeof in);
    in.paths = paths;
    in.count = 1;
    cc_req r = cc_send_files(A.c, g_room, &in, lid, cap);
    /* 上传中、且待发行已写进账号数据（核心线程异步写）后立即退出（本机 API 很快，等久了会传完） */
    UNTIL((count_kind(&A, CC_EV_UPLOAD_PROGRESS, r) >= 1 && db_has(lid)) || find_req(&A, r) >= 0, 60000);
    cc_core_destroy(A.c);
    bool mid = count_kind(&A, CC_EV_UPLOAD_PROGRESS, r) >= 1 && find_req(&A, r) < 0;
    A.c = make_core(base, dir);
    A.n = 0;
    return mid && A.c;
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
    char dir_a[1024], dir_b[1024], files[1024], dl_b[1024];
    snprintf(g_ws, sizeof g_ws, "ws://%s/ws", base + 7);
    snprintf(dir_a, sizeof dir_a, "%s/a", argv[2]);
    snprintf(dir_b, sizeof dir_b, "%s/b", argv[2]);
    snprintf(files, sizeof files, "%s/files", argv[2]);
    snprintf(dl_b, sizeof dl_b, "%s/b-downloads", argv[2]);

    printf("%s\nAPI %s，图片编解码 %s\n", cc_version(), base, cc_imgc_backend());
    cc_path_remove_tree(argv[2]);
    if (cc_path_mkdirs(dir_a) != 0 || cc_path_mkdirs(dir_b) != 0 || cc_path_mkdirs(files) != 0) return 2;
    A.c = make_core(base, dir_a);
    B.c = make_core(base, dir_b);
    cc_net_config nc = { CC_PROXY_DIRECT, NULL, 0, "Chatly-probe/0" };
    char err[256] = "";
    cc_net *n = cc_net_create(&nc, err, sizeof err);
    cc_api_config acfg = { base, "zh-Hans", "macos", "4.2.0", NULL };
    cc_api *api = n ? cc_api_create(n, &acfg) : NULL;
    cc_auth *adev = api ? cc_auth_create(api, "Mac", "macos", on_end, NULL) : NULL;
    if (!A.c || !B.c || !adev) {
        fprintf(stderr, "初始化失败：%s %s\n", cc_last_error(), err);
        return 2;
    }
    cc_app_prefs pb;
    cc_prefs_get(B.c, &pb);
    snprintf(pb.download_dir, sizeof pb.download_dir, "%s", dl_b);
    if (cc_prefs_set(B.c, &pb) != 0) {
        fprintf(stderr, "设置 B 的下载目录失败：不继续（避免写进系统下载目录）\n");
        return 2;
    }
    printf("[ok]   B 的下载目录设为探针目录\n");

    uint8_t rnd[32];
    cc_random_bytes(rnd, sizeof rnd);
    unsigned tag = (unsigned)((rnd[0] << 16 | rnd[1] << 8 | rnd[2]) % 1000000);
    char acc_a[64], acc_b[64], pw_a[40], pw_b[40];
    snprintf(acc_a, sizeof acc_a, "gapa%u", tag);
    snprintf(acc_b, sizeof acc_b, "gapb%u", tag);
    printf("账号 %s / %s\n", acc_a, acc_b);
    cc_hex_lower(rnd + 3, 8, pw_a);
    strcat(pw_a, "Aa1");
    cc_hex_lower(rnd + 11, 8, pw_b);
    strcat(pw_b, "Aa1");
    int i = wait_req(&A, cc_auth_register(A.c, acc_a, pw_a, acc_a), 15000);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_DONE, "核心 A 注册并登录");
    i = wait_req(&B, cc_auth_register(B.c, acc_b, pw_b, acc_b), 15000);
    EXPECT(i >= 0 && B.ev[i].kind == CC_EV_DONE, "核心 B 注册并登录");
    memset(pw_b, 0, sizeof pw_b);
    cc_api_result r;
    EXPECT(cc_auth_do_login(adev, acc_a, pw_a, NULL, &r) == 0, "A 的另一设备登录（建群、改设置用）");
    cc_api_result_free(&r);
    cc_session_info sb;
    cc_session_get(B.c, &sb);

    static char resp[65536];
    char body[512];
    snprintf(body, sizeof body, "{\"name\":\"gaps probe\",\"room_type\":\"group\",\"member_ids\":[\"%s\"]}", sb.user_id);
    EXPECT(call(adev, "POST", "/rooms", body, resp, sizeof resp), "A 建群拉 B");
    {
        cj_doc *d = cj_read(resp, strlen(resp), NULL);
        const cj_val *root = cj_doc_get_root(d);
        const cj_val *room = cj_obj_get(root, "room") ? cj_obj_get(root, "room") : root;
        const char *id = cj_get_str(cj_obj_get(room, "id"));
        snprintf(g_room, sizeof g_room, "%s", id ? id : "");
        cj_doc_free(d);
    }
    printf("        房间 %s\n", g_room);
    i = wait_req(&A, cc_chat_list_sync(A.c), 15000);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_DONE, "A 同步会话列表");
    i = wait_req(&A, cc_timeline_open(A.c, g_room), 15000);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_DONE, "A 打开会话");
    EXPECT(cc_ws_start(B.c) == 0, "B 连 WebSocket");
    UNTIL(false, 1500);
    i = wait_req(&B, cc_timeline_open(B.c, g_room), 15000);
    EXPECT(i >= 0 && B.ev[i].kind == CC_EV_DONE, "B 打开会话");

    EXPECT(call(adev, "GET", "/settings/general", NULL, resp, sizeof resp), "读运行模式");
    {
        const char *mr = strstr(resp, "\"message_runtime\"");
        printf("        %.160s\n", mr ? mr : "（没有 message_runtime）");
    }

    /* ---- 1. 上传策略 ---- */
    EXPECT(call(adev, "GET", "/system/upload-policy", NULL, resp, sizeof resp), "读上传策略");
    static char pol[65536];
    snprintf(pol, sizeof pol, "%s", resp);
    bool ao_en = true, ao_single = true, ao_text = false;
    {
        cj_doc *d = cj_read(pol, strlen(pol), NULL);
        const cj_val *root = cj_doc_get_root(d);
        const cj_val *ao = cj_obj_get(root, "audio_only");
        if (cj_is_bool(cj_obj_get(ao, "enabled"))) ao_en = cj_get_bool(cj_obj_get(ao, "enabled"));
        if (cj_is_bool(cj_obj_get(ao, "force_single_attachment")))
            ao_single = cj_get_bool(cj_obj_get(ao, "force_single_attachment"));
        if (cj_is_bool(cj_obj_get(ao, "allow_text"))) ao_text = cj_get_bool(cj_obj_get(ao, "allow_text"));
        const cj_val *mb = cj_obj_get(root, "mime_by_part_type");
        printf("        audio_only enabled=%d single=%d allow_text=%d；名单 image %zu video %zu audio %zu file %zu\n", ao_en,
               ao_single, ao_text, cj_arr_size(cj_obj_get(mb, "image")), cj_arr_size(cj_obj_get(mb, "video")),
               cj_arr_size(cj_obj_get(mb, "audio")), cj_arr_size(cj_obj_get(mb, "file")));
        cj_doc_free(d);
    }
    char f_voice[1100], f_voice2[1100];
    snprintf(f_voice, sizeof f_voice, "%s/voz.m4a", files);
    snprintf(f_voice2, sizeof f_voice2, "%s/voz2.m4a", files);
    EXPECT(write_random(f_voice, 20000) && write_random(f_voice2, 20000), "准备两个 .m4a");
    char m_v1[64], m_v2[64];
    i = send_files(&A, NULL, f_voice, m_v1, sizeof m_v1);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_DONE, "A 单独发一条语音");
    i = send_files(&A, "con texto", f_voice2, m_v2, sizeof m_v2);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_DONE, "A 发带正文的语音（服务端接受）");
    UNTIL(att_of(B.c, m_v1, NULL).found && att_of(B.c, m_v2, NULL).found, 10000);
    attinfo v1 = att_of(B.c, m_v1, NULL), v2 = att_of(B.c, m_v2, NULL);
    printf("        B 看到：单独 %s %s；带正文 %s %s\n", v1.type, v1.mime, v2.type, v2.mime);
    EXPECT(!strcmp(v1.type, "audio") && !strcmp(v1.mime, "audio/mp4"), "单独的语音按 audio 发");
    if (ao_en && !ao_text)
        EXPECT(!strcmp(v2.type, "file"), "带正文的语音按 file 发（audio_only 不许带正文）");
    else
        EXPECT(!strcmp(v2.type, "audio"), "带正文的语音按 audio 发（服务端允许带正文）");
    {
        static const char *cands[] = { "a.webm", "a.mkv", "a.avi", "a.flac", "a.heic", "a.svg", "a.7z", "a.rar", "a.wmv",
                                       "a.ogg", "a.tif", "a.bmp", "a.psd", "a.epub" };
        const char *pick = NULL, *mime = NULL;
        for (size_t k = 0; k < sizeof cands / sizeof cands[0] && !pick; k++) {
            const char *m = cc_at_mime_of(cands[k]);
            char q[96];
            if (!m) continue;
            snprintf(q, sizeof q, "\"%s\"", m);
            if (!strstr(pol, q)) {
                pick = cands[k];
                mime = m;
            }
        }
        if (pick) {
            char f_bad[1100];
            snprintf(f_bad, sizeof f_bad, "%s/%s", files, pick);
            write_random(f_bad, 4096);
            i = send_files(&A, NULL, f_bad, NULL, 0);
            printf("        名单外：%s（%s）\n", pick, mime);
            EXPECT(i >= 0 && A.ev[i].kind == CC_EV_FAILED && strstr(A.ev[i].payload, "\"reason\":\"mime_not_allowed\""),
                   "名单外的类型本地以 mime_not_allowed 失败");
        } else {
            printf("        （候选类型都在服务端名单里，本轮没覆盖名单外；见单测）\n");
        }
    }

    /* ---- 2. 缩略图 ---- */
    char f_photo[1100], m_photo[64];
    snprintf(f_photo, sizeof f_photo, "%s/foto.jpg", files);
    EXPECT(make_photo(f_photo), "准备 3000×2000 JPEG");
    i = send_files(&A, NULL, f_photo, m_photo, sizeof m_photo);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_DONE, "A 发图片");
    UNTIL(att_of(B.c, m_photo, NULL).found, 10000);
    attinfo ph = att_of(B.c, m_photo, NULL);
    printf("        原图 %s；缩略图 %s\n", ph.key, ph.thumb);
    EXPECT(ph.found && ph.thumb[0] && strcmp(ph.thumb, ph.key) != 0, "B 收到的图片带 thumbnail_key");
    if (ph.thumb[0]) {
        cc_download_in in;
        memset(&in, 0, sizeof in);
        in.room_id = g_room;
        in.key = ph.thumb;
        in.name = "thumb.jpg";
        cc_req d = cc_attachment_download(B.c, &in);
        i = wait_req(&B, d, 30000);
        char got[1100] = "";
        if (i >= 0 && B.ev[i].kind == CC_EV_DONE) json_str(B.ev[i].payload, "path", got, sizeof got);
        cc_imgc_info inf;
        memset(&inf, 0, sizeof inf);
        bool okp = got[0] && cc_imgc_probe(got, &inf) == 0;
        printf("        缩略图 %dx%d\n", inf.width, inf.height);
        EXPECT(okp && inf.width == 480 && inf.height == 320, "缩略图可下载，长边 480");
    }

    /* ---- 3. 群设置 ---- */
    i = wait_req(&B, cc_group_load(B.c, g_room), 15000);
    EXPECT(i >= 0 && B.ev[i].kind == CC_EV_DONE, "B 加载群资料（含设置）");
    cc_group_policy p = pol_b();
    printf("        B：role=%d settings_known=%d member_can_pin=%d can_pin=%d can_send=%d\n", p.role, p.settings_known,
           p.member_can_pin_messages, p.can_pin, p.can_send);
    EXPECT(p.role == CC_GROUP_ROLE_MEMBER && p.settings_known && !p.can_manage, "B 是普通成员，设置已取到");
    int allowed = cc_message_pin_allowed(B.c, g_room);
    i = wait_req(&B, cc_message_pin(B.c, g_room, m_photo, true), 15000);
    bool pinned = i >= 0 && B.ev[i].kind == CC_EV_DONE;
    printf("        B 置顶：本地判断 %d，服务端 %s（code %d）\n", allowed, pinned ? "放行" : "拒绝", i >= 0 ? B.ev[i].code : 0);
    EXPECT((allowed == 1) == pinned && allowed >= 0, "默认设置下 B 能否置顶与服务端一致");
    if (pinned) wait_req(&B, cc_message_pin(B.c, g_room, m_photo, false), 15000);
    bool want = !p.member_can_pin_messages;
    snprintf(body, sizeof body, "{\"member_can_pin_messages\":%s}", want ? "true" : "false");
    snprintf(resp, sizeof resp, "/rooms/%s/settings", g_room);
    char path[128];
    snprintf(path, sizeof path, "%s", resp);
    EXPECT(call(adev, "PATCH", path, body, resp, sizeof resp), "A 切换 member_can_pin_messages");
    UNTIL(pol_b().member_can_pin_messages == want, 10000);
    p = pol_b();
    EXPECT(p.member_can_pin_messages == want && p.can_pin == want, "B 经 WS 拿到新设置");
    allowed = cc_message_pin_allowed(B.c, g_room);
    i = wait_req(&B, cc_message_pin(B.c, g_room, m_photo, true), 15000);
    pinned = i >= 0 && B.ev[i].kind == CC_EV_DONE;
    printf("        B 置顶：本地判断 %d，服务端 %s（code %d）\n", allowed, pinned ? "放行" : "拒绝", i >= 0 ? B.ev[i].code : 0);
    EXPECT((allowed == 1) == pinned && pinned == want, "改设置后 B 能否置顶与服务端一致");
    if (pinned) wait_req(&B, cc_message_pin(B.c, g_room, m_photo, false), 15000);
    /* 全员禁言 */
    snprintf(path, sizeof path, "/rooms/%s/mutes/global", g_room);
    EXPECT(call(adev, "POST", path, "{\"enabled\":true}", NULL, 0), "A 开全员禁言");
    UNTIL(pol_b().global_mute_enabled, 10000);
    p = pol_b();
    EXPECT(p.global_mute_enabled && !p.can_send, "B 经 WS 得知全员禁言：不能发言");
    i = b_text("hola en silencio");
    EXPECT(i >= 0 && B.ev[i].kind == CC_EV_FAILED, "B 发言被服务端拒绝（与本地判断一致）");
    if (i >= 0) printf("        code=%d %.200s\n", B.ev[i].code, B.ev[i].payload);
    EXPECT(call(adev, "POST", path, "{\"enabled\":false}", NULL, 0), "A 关全员禁言");
    UNTIL(!pol_b().global_mute_enabled, 10000);
    p = pol_b();
    EXPECT(!p.global_mute_enabled && p.can_send, "B 经 WS 得知解除：能发言");
    i = b_text("hola de nuevo");
    EXPECT(i >= 0 && B.ev[i].kind == CC_EV_DONE, "B 发言成功");

    /* ---- 4. 上传待发行恢复 ---- */
    char f_big[1100], f_gone[1100], lid1[CC_SEND_LOCAL_ID_LEN], lid2[CC_SEND_LOCAL_ID_LEN];
    snprintf(f_big, sizeof f_big, "%s/grande.zip", files);
    snprintf(f_gone, sizeof f_gone, "%s/borrado.zip", files);
    EXPECT(write_random(f_big, 64 * 1024 * 1024 + 77) && write_random(f_gone, 64 * 1024 * 1024 + 99), "准备两个 64 MiB 文件");
    EXPECT(send_then_quit(base, dir_a, f_big, lid1, sizeof lid1), "A 上传途中退出（销毁核心）");
    EXPECT(login(&A, acc_a, pw_a), "A 重建核心后登录");
    i = wait_req(&A, cc_timeline_open(A.c, g_room), 15000);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_DONE, "A 打开会话");
    UNTIL(att_of(A.c, NULL, lid1).found, 5000);
    attinfo t1 = att_of(A.c, NULL, lid1);
    EXPECT(t1.found && t1.delivery == CC_DELIVERY_FAILED && !strcmp(t1.local_path, f_big), "上次没传完的那条恢复为 FAILED");
    i = wait_req(&A, cc_send_retry(A.c, g_room, lid1), 180000);
    char m_big[64] = "";
    if (i >= 0 && A.ev[i].kind == CC_EV_DONE) json_str(A.ev[i].payload, "message_id", m_big, sizeof m_big);
    EXPECT(m_big[0], "重发从头上传并发出");
    UNTIL(m_big[0] && att_of(B.c, m_big, NULL).found, 10000);
    attinfo bb = att_of(B.c, m_big, NULL);
    EXPECT(bb.found && bb.size == 64 * 1024 * 1024 + 77, "B 收到这条（大小一致）");
    EXPECT(send_then_quit(base, dir_a, f_gone, lid2, sizeof lid2), "A 再上传途中退出");
    EXPECT(cc_path_remove(f_gone) == 0, "删掉源文件");
    EXPECT(login(&A, acc_a, pw_a), "A 重建核心后登录");
    i = wait_req(&A, cc_timeline_open(A.c, g_room), 15000);
    UNTIL(att_of(A.c, NULL, lid2).found, 5000);
    EXPECT(att_of(A.c, NULL, lid2).delivery == CC_DELIVERY_FAILED, "这条恢复为 FAILED");
    i = wait_req(&A, cc_send_retry(A.c, g_room, lid2), 30000);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_FAILED && strstr(A.ev[i].payload, "\"reason\":\"file_missing\""),
           "文件不在：重发以 file_missing 失败");
    i = wait_req(&A, cc_send_discard(A.c, g_room, lid2), 15000);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_DONE, "丢弃");
    UNTIL(!att_of(A.c, NULL, lid2).found, 5000);
    EXPECT(!att_of(A.c, NULL, lid2).found, "丢弃后不在时间线里");
    memset(pw_a, 0, sizeof pw_a);

    i = wait_req(&A, cc_auth_logout(A.c), 15000);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_DONE, "A 退出登录");
    i = wait_req(&B, cc_auth_logout(B.c), 15000);
    EXPECT(i >= 0 && B.ev[i].kind == CC_EV_DONE, "B 退出登录");
    cc_core_destroy(A.c);
    cc_core_destroy(B.c);
    cc_auth_destroy(adev);
    cc_api_destroy(api);
    cc_net_destroy(n);
    printf("%s：%d 项失败\n", g_fail ? "未通过" : "全部通过", g_fail);
    return g_fail ? 1 : 0;
}
