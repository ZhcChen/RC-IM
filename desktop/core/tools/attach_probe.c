/* 附件联调探针（022 T032 核心接口，命令行，不开窗口）：对本机 API 走一遍：
 * A 建群拉 B；A 发文件（直传）、图片（压缩到长边 1600）、大文件（> 8 MiB，分片）；中途取消一次分片上传再重发；
 * B 打开会话收到三条消息，下载三个附件（默认目录、重名加序号、另存为），比对内容与 A 上传的一致；下载中途取消删 .part。
 * 用法：core_attach_probe <API 基址> <数据目录>
 *   例：core_attach_probe http://127.0.0.1:8010 .claude/scratch/attach-probe
 * 注册两个一次性账号（t032a / t032b + 随机数字），密码随机生成、不打印。只用于本项目自己的开发环境（本机 API）。
 * 全部通过时退出码 0。 */
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../include/chatly_core.h"
#include "../src/api.h"
#include "../src/auth.h"
#include "../src/crypto.h"
#include "../src/fileio.h"
#include "../src/imgcodec.h"
#include "../src/json.h"
#include "../src/net.h"
#include "../src/thread.h"
#include "../src/transfer.h"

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
    evr ev[8192];
    int n;
} side;

static side A, B;

static void ev_pump(side *s) {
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

static cc_core *make_core(const char *base, const char *dir) {
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = base;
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

/* 发附件，等结果；返回服务端消息 ID */
static bool send_files(side *s, const char *text, const char *path, char *id, size_t cap, cc_req *out_req) {
    const char *paths[1] = { path };
    cc_send_files_in in;
    memset(&in, 0, sizeof in);
    in.text = text;
    in.paths = paths;
    in.count = 1;
    cc_req r = cc_send_files(s->c, g_room, &in, NULL, 0);
    if (out_req) *out_req = r;
    int i = wait_req(s, r, 180000);
    if (i < 0 || s->ev[i].kind != CC_EV_DONE) {
        if (i >= 0) printf("        失败 code=%d %.400s\n", s->ev[i].code, s->ev[i].payload);
        return false;
    }
    const char *p = strstr(s->ev[i].payload, "\"message_id\":\"");
    if (!p) return false;
    p += strlen("\"message_id\":\"");
    size_t k = 0;
    while (p[k] && p[k] != '"' && k + 1 < cap) {
        id[k] = p[k];
        k++;
    }
    id[k] = 0;
    return k > 0;
}

/* B 的时间线里这条消息的附件 */
typedef struct {
    bool found;
    char key[512], name[256], mime[64];
    int64_t size;
    int w, h;
} attinfo;

static attinfo att_of(cc_core *c, const char *id) {
    attinfo a;
    memset(&a, 0, sizeof a);
    const cc_timeline_view *v = cc_timeline_acquire(c, g_room);
    for (size_t i = 0; v && i < v->count; i++) {
        const cc_message *m = &v->items[i].msg;
        if (!m->id || strcmp(m->id, id) != 0) continue;
        for (size_t k = 0; k < m->part_count; k++) {
            const cc_attachment *t = m->parts[k].attachment;
            if (!t || !t->key) continue;
            a.found = true;
            snprintf(a.key, sizeof a.key, "%s", t->key);
            snprintf(a.name, sizeof a.name, "%s", t->name ? t->name : "");
            snprintf(a.mime, sizeof a.mime, "%s", t->mime ? t->mime : "");
            a.size = t->size;
            a.w = t->width;
            a.h = t->height;
            break;
        }
    }
    cc_timeline_release(v);
    return a;
}

static bool download(side *s, const attinfo *a, const char *dest, char *path, size_t cap) {
    cc_download_in in;
    memset(&in, 0, sizeof in);
    in.room_id = g_room;
    in.key = a->key;
    in.name = a->name;
    in.size = a->size > 0 ? (uint64_t)a->size : 0;
    in.dest_path = dest;
    cc_req r = cc_attachment_download(s->c, &in);
    int i = wait_req(s, r, 180000);
    if (i < 0 || s->ev[i].kind != CC_EV_DONE) {
        if (i >= 0) printf("        失败 code=%d %.400s\n", s->ev[i].code, s->ev[i].payload);
        return false;
    }
    cj_doc *d = cj_read(s->ev[i].payload, strlen(s->ev[i].payload), NULL);
    const char *p = cj_get_str(cj_obj_get(cj_doc_get_root(d), "path"));
    snprintf(path, cap, "%s", p ? p : "");
    cj_doc_free(d);
    printf("        下载到 %s（进度事件 %d 个）\n", path, count_kind(s, CC_EV_DOWNLOAD_PROGRESS, r));
    return *path != 0;
}

static bool same_sha(const char *a, const char *b) {
    char x[65], y[65];
    uint64_t n1 = 0, n2 = 0;
    return cc_xfer_file_sha256(a, x, &n1) == 0 && cc_xfer_file_sha256(b, y, &n2) == 0 && n1 == n2 && !strcmp(x, y);
}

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
    char dir_a[1024], dir_b[1024], files[1024], dl_b[1024];
    snprintf(dir_a, sizeof dir_a, "%s/a", argv[2]);
    snprintf(dir_b, sizeof dir_b, "%s/b", argv[2]);
    snprintf(files, sizeof files, "%s/files", argv[2]);

    printf("%s\nAPI %s，图片编解码 %s\n", cc_version(), base, cc_imgc_backend());
    cc_path_remove_tree(argv[2]);
    if (cc_path_mkdirs(dir_a) != 0 || cc_path_mkdirs(dir_b) != 0 || cc_path_mkdirs(files) != 0) return 2;
    char root[1024];
#ifdef _WIN32
    if (!_fullpath(root, argv[2], sizeof root)) return 2; /* 下载目录偏好只收绝对路径 */
#else
    if (!realpath(argv[2], root)) return 2; /* 下载目录偏好只收绝对路径 */
#endif
    snprintf(dl_b, sizeof dl_b, "%s/b-downloads", root);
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
    snprintf(acc_a, sizeof acc_a, "t032a%u", tag);
    snprintf(acc_b, sizeof acc_b, "t032b%u", tag);
    printf("账号 %s / %s\n", acc_a, acc_b);
    cc_hex_lower(rnd + 3, 8, pw_a);
    strcat(pw_a, "Aa1");
    cc_hex_lower(rnd + 11, 8, pw_b);
    strcat(pw_b, "Aa1");
    int i = wait_req(&A, cc_auth_register(A.c, acc_a, pw_a, acc_a), 15000);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_DONE, "核心 A 注册并登录");
    i = wait_req(&B, cc_auth_register(B.c, acc_b, pw_b, acc_b), 15000);
    EXPECT(i >= 0 && B.ev[i].kind == CC_EV_DONE, "核心 B 注册并登录");
    cc_api_result r;
    EXPECT(cc_auth_do_login(adev, acc_a, pw_a, NULL, &r) == 0, "A 的另一设备登录（建群用）");
    cc_api_result_free(&r);
    memset(pw_a, 0, sizeof pw_a);
    memset(pw_b, 0, sizeof pw_b);
    cc_session_info sb;
    cc_session_get(B.c, &sb);

    char body[512];
    snprintf(body, sizeof body, "{\"name\":\"t032 probe\",\"room_type\":\"group\",\"member_ids\":[\"%s\"]}", sb.user_id);
    EXPECT(call(adev, "POST", "/rooms", body, "id", g_room, sizeof g_room), "A 建群拉 B");
    printf("        房间 %s\n", g_room);
    i = wait_req(&A, cc_chat_list_sync(A.c), 15000);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_DONE, "A 同步会话列表");
    i = wait_req(&A, cc_timeline_open(A.c, g_room), 15000);
    EXPECT(i >= 0 && A.ev[i].kind == CC_EV_DONE, "A 打开会话");

    /* 1. 直传：小文件 */
    char f_doc[1100], f_photo[1100], f_big[1100];
    snprintf(f_doc, sizeof f_doc, "%s/informe t032.pdf", files);
    snprintf(f_photo, sizeof f_photo, "%s/foto.jpg", files);
    snprintf(f_big, sizeof f_big, "%s/grande.zip", files);
    EXPECT(write_random(f_doc, 300 * 1024), "准备 300 KiB 文件");
    EXPECT(make_photo(f_photo), "准备 3000×2000 JPEG（质量 95）");
    EXPECT(write_random(f_big, 9 * 1024 * 1024 + 4321), "准备 9 MiB 文件");
    char m_doc[64] = "", m_photo[64] = "", m_big[64] = "";
    cc_req q = 0;
    EXPECT(send_files(&A, "t032 doc", f_doc, m_doc, sizeof m_doc, &q), "A 发文件（直传 + 提交 + 发消息）");
    printf("        消息 %s，进度事件 %d 个\n", m_doc, count_kind(&A, CC_EV_UPLOAD_PROGRESS, q));

    /* 2. 图片：压缩 */
    EXPECT(send_files(&A, NULL, f_photo, m_photo, sizeof m_photo, &q), "A 发图片（压缩后直传）");

    /* 3. 分片：先中途取消（中止服务端会话），再发一次 */
    {
        const char *paths[1] = { f_big };
        cc_send_files_in in;
        memset(&in, 0, sizeof in);
        in.paths = paths;
        in.count = 1;
        char lid[CC_SEND_LOCAL_ID_LEN];
        cc_req c1 = cc_send_files(A.c, g_room, &in, lid, sizeof lid);
        UNTIL(count_kind(&A, CC_EV_UPLOAD_PROGRESS, c1) >= 1, 60000);
        EXPECT(count_kind(&A, CC_EV_UPLOAD_PROGRESS, c1) >= 1, "分片上传开始有进度");
        EXPECT(cc_cancel(A.c, c1), "取消分片上传");
        i = wait_req(&A, c1, 30000);
        EXPECT(i >= 0 && A.ev[i].kind == CC_EV_FAILED && strstr(A.ev[i].payload, "\"kind\":\"cancelled\""),
               "取消：以 cancelled 结束");
        cc_req d = cc_send_discard(A.c, g_room, lid);
        i = wait_req(&A, d, 15000);
        EXPECT(i >= 0 && A.ev[i].kind == CC_EV_DONE, "丢弃取消掉的待发行");
    }
    uint64_t t0 = cc_now_ms();
    EXPECT(send_files(&A, NULL, f_big, m_big, sizeof m_big, &q), "A 发 9 MiB 文件（分片）");
    printf("        用时 %llu ms，进度事件 %d 个\n", (unsigned long long)(cc_now_ms() - t0),
           count_kind(&A, CC_EV_UPLOAD_PROGRESS, q));

    /* 4. B 收到并下载 */
    i = wait_req(&B, cc_timeline_open(B.c, g_room), 15000);
    EXPECT(i >= 0 && B.ev[i].kind == CC_EV_DONE, "B 打开会话");
    UNTIL(att_of(B.c, m_doc).found && att_of(B.c, m_photo).found && att_of(B.c, m_big).found, 10000);
    attinfo a_doc = att_of(B.c, m_doc), a_photo = att_of(B.c, m_photo), a_big = att_of(B.c, m_big);
    EXPECT(a_doc.found && a_photo.found && a_big.found, "B 的时间线有三条附件消息");
    printf("        文件 %s %s %lld；图片 %s %s %lld %dx%d；大文件 %s %lld\n", a_doc.name, a_doc.mime,
           (long long)a_doc.size, a_photo.name, a_photo.mime, (long long)a_photo.size, a_photo.w, a_photo.h, a_big.name,
           (long long)a_big.size);
    EXPECT(a_photo.w == 1600 && a_photo.h == 1067 && !strcmp(a_photo.mime, "image/jpeg"), "图片宽高 1600×1067、image/jpeg");
    char got[1100];
    EXPECT(download(&B, &a_doc, NULL, got, sizeof got) && same_sha(got, f_doc), "B 下载文件：内容一致");
    char got2[1100];
    EXPECT(download(&B, &a_doc, NULL, got2, sizeof got2) && strstr(got2, "(1)") && same_sha(got2, f_doc),
           "B 再下同一文件：重名加序号");
    char asdest[1100];
    snprintf(asdest, sizeof asdest, "%s/另存为.zip", files);
    EXPECT(download(&B, &a_big, asdest, got, sizeof got) && !strcmp(got, asdest) && same_sha(got, f_big),
           "B 另存为大文件：内容一致");
    EXPECT(download(&B, &a_photo, NULL, got, sizeof got), "B 下载图片");
    cc_imgc_info inf;
    EXPECT(cc_imgc_probe(got, &inf) == 0 && inf.width == 1600 && inf.height == 1067, "下载的图片是压缩后的 1600×1067");
    {
        cc_download_in in;
        memset(&in, 0, sizeof in);
        in.room_id = g_room;
        in.key = a_big.key;
        in.name = "cancel.zip";
        in.size = (uint64_t)a_big.size;
        cc_req d = cc_attachment_download(B.c, &in);
        UNTIL(count_kind(&B, CC_EV_DOWNLOAD_PROGRESS, d) >= 1 || find_req(&B, d) >= 0, 30000);
        bool cancelled = cc_cancel(B.c, d);
        i = wait_req(&B, d, 15000);
        char part[1200];
        snprintf(part, sizeof part, "%s/cancel.zip.part", dl_b);
        if (cancelled && i >= 0 && B.ev[i].kind == CC_EV_FAILED)
            EXPECT(strstr(B.ev[i].payload, "\"kind\":\"cancelled\"") && !cc_path_exists(part), "B 中途取消下载：删掉 .part");
        else
            printf("        （下载在取消生效前已完成，本轮没覆盖取消；取消路径见单测）\n");
    }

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
