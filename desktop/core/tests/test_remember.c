/* 记住账号与记住密码（022 T075）：与 Swift 实现逐字节一致的夹具、Swift 写出的文件可读、往返、权限（0600 / 仅当前用户 ACL）、
 * 原子替换、损坏降级、环境隔离、账号规范化、历史账号、核心公开接口、默认数据目录。
 * 夹具 test-fixtures/remember/remembered_passwords.json 由 tests/fixtures/remember/gen.sh 用 desktop-macos 的 Swift 源码生成，
 * 不是本实现生成的。测试目录在可执行文件旁的 remember-test/，每个用例开始前清空。 */
#if !defined(_WIN32) && !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../include/chatly_core.h"
#include "../src/fileio.h"
#include "../src/json.h"
#include "../src/remember.h"
#include "../src/thread.h"
#include "test.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#define SEP "\\"
#else
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#define SEP "/"
#endif

static char g_dir[1024];

static void fresh(void) {
    snprintf(g_dir, sizeof g_dir, "%s" SEP ".." SEP "remember-test", t_fixtures_dir);
    cc_path_remove_tree(g_dir);
    CHECK_INT(cc_path_mkdirs(g_dir), 0);
}

static char *get_file(const char *path) {
    char *d = NULL;
    size_t n = 0;
    if (cc_file_read_all(path, 0, &d, &n) != 0) return NULL;
    return d;
}

static void put_raw(const char *path, const void *data, size_t n) {
    cc_path_remove(path);
    cc_file *f = NULL;
    CHECK_INT(cc_file_open(path, &f), 0);
    if (!f) return;
    if (n) CHECK_INT(cc_file_write_at(f, 0, data, n), 0);
    cc_file_close(f);
}

static void put_file(const char *path, const char *s) { put_raw(path, s, strlen(s)); }

static cj_doc *load_fixture(void) {
    char path[1200];
    snprintf(path, sizeof path, "%s" SEP "remember" SEP "remembered_passwords.json", t_fixtures_dir);
    cj_err err;
    cj_doc *d = cj_read_file(path, &err);
    CHECK(d != NULL);
    if (!d) fprintf(stderr, "  夹具读取失败：%s %s\n", path, err.msg);
    return d;
}

/* 目录里以 prefix 开头的文件个数 */
typedef struct {
    const char *prefix;
    int n;
} count_ctx;
static int count_fn(void *user, const char *name, uint64_t size, bool is_dir) {
    (void)size;
    count_ctx *c = user;
    if (!is_dir && strncmp(name, c->prefix, strlen(c->prefix)) == 0) c->n++;
    return 0;
}
static int count_prefix(const char *dir, const char *prefix) {
    count_ctx c = { prefix, 0 };
    cc_dir_list(dir, count_fn, &c);
    return c.n;
}
static int tmp_count(const char *target_name) {
    char prefix[256];
    snprintf(prefix, sizeof prefix, "%s.tmp", target_name);
    return count_prefix(g_dir, prefix);
}

/* 把文件修改时间改到 seconds 秒以前 */
static void age_file(const char *path, long long seconds) {
#ifdef _WIN32
    int n = MultiByteToWideChar(CP_UTF8, 0, path, -1, NULL, 0);
    wchar_t *w = malloc((size_t)n * sizeof *w);
    MultiByteToWideChar(CP_UTF8, 0, path, -1, w, n);
    HANDLE h = CreateFileW(w, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    free(w);
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    uint64_t t = ((uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime) - (uint64_t)seconds * 10000000u;
    ft.dwLowDateTime = (DWORD)t;
    ft.dwHighDateTime = (DWORD)(t >> 32);
    CHECK(h != INVALID_HANDLE_VALUE && SetFileTime(h, NULL, NULL, &ft));
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
#else
    struct timeval tv[2];
    gettimeofday(&tv[0], NULL);
    tv[0].tv_sec -= (time_t)seconds;
    tv[1] = tv[0];
    CHECK_INT(utimes(path, tv), 0);
#endif
}

/* ---- 权限检查：独立于实现，按平台直接读回 ---- */

#ifdef _WIN32
static wchar_t *to_w(const char *s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = n > 0 ? malloc((size_t)n * sizeof *w) : NULL;
    if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}

/* DACL 受保护（不继承）、只有一条 ACE：允许、SID 为当前进程用户、完全控制。print 时输出 SDDL 作证据。 */
static bool owner_only(const char *path, bool print) {
    wchar_t *w = to_w(path);
    if (!w) return false;
    PSECURITY_DESCRIPTOR sd = NULL;
    PACL dacl = NULL;
    PSID owner = NULL;
    DWORD e = GetNamedSecurityInfoW(w, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | OWNER_SECURITY_INFORMATION, &owner, NULL,
                                    &dacl, NULL, &sd);
    free(w);
    if (e != ERROR_SUCCESS) return false;
    bool ok = dacl != NULL && dacl->AceCount == 1;
    SECURITY_DESCRIPTOR_CONTROL ctl = 0;
    DWORD rev = 0;
    ok = ok && GetSecurityDescriptorControl(sd, &ctl, &rev) && (ctl & SE_DACL_PROTECTED);
    HANDLE tok = NULL;
    TOKEN_USER *user = NULL;
    DWORD need = 0;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
        GetTokenInformation(tok, TokenUser, NULL, 0, &need);
        user = need ? malloc(need) : NULL;
        if (user && !GetTokenInformation(tok, TokenUser, user, need, &need)) {
            free(user);
            user = NULL;
        }
        CloseHandle(tok);
    }
    void *ace = NULL;
    if (ok && user && GetAce(dacl, 0, &ace)) {
        ACCESS_ALLOWED_ACE *a = (ACCESS_ALLOWED_ACE *)ace;
        ok = a->Header.AceType == ACCESS_ALLOWED_ACE_TYPE && EqualSid((PSID)&a->SidStart, user->User.Sid) &&
             (a->Mask & FILE_ALL_ACCESS) == FILE_ALL_ACCESS;
    } else {
        ok = false;
    }
    if (print) {
        LPSTR sddl = NULL;
        if (ConvertSecurityDescriptorToStringSecurityDescriptorA(sd, SDDL_REVISION_1,
                                                                 DACL_SECURITY_INFORMATION | OWNER_SECURITY_INFORMATION, &sddl, NULL)) {
            LPSTR me = NULL;
            if (user) ConvertSidToStringSidA(user->User.Sid, &me);
            printf("  ACL %s：%s（当前用户 %s）\n", strrchr(path, '\\') ? strrchr(path, '\\') + 1 : path, sddl, me ? me : "?");
            LocalFree(me);
            LocalFree(sddl);
        }
    }
    free(user);
    LocalFree(sd);
    return ok;
}
#else
static bool owner_only(const char *path, bool print) {
    struct stat st;
    if (lstat(path, &st) != 0) return false;
    if (print) printf("  mode %s：%03o uid=%d（当前 %d）\n", strrchr(path, '/') ? strrchr(path, '/') + 1 : path,
                      (unsigned)(st.st_mode & 0777), (int)st.st_uid, (int)geteuid());
    return S_ISREG(st.st_mode) && (st.st_mode & 0777) == 0600 && st.st_uid == geteuid();
}
#endif

/* ---------------------------------------------------------------- 夹具：编码逐字节一致 */

void test_remember_fixture_blobs(void) {
    /* Swift 单测（RememberedPasswordsTests.testCodecMatchesFlutterPlaintextFormat）里的 Flutter 字面量 */
    const char *flutter = "plain1:eyJjIjoicmVkY29kZS1pbS9yZW1lbWJlcmVkLXBhc3N3b3JkL3YxL2Vudi9hbmEiLCJzIjoicGEvc3Mgw7EifQ==";
    char *ctx = cc_remember_context("env", "ana");
    CHECK_STR(ctx, "redcode-im/remembered-password/v1/env/ana");
    char *b = cc_remember_protect("pa/ss \xC3\xB1", ctx);
    CHECK_STR(b, flutter);
    char *s = cc_remember_unprotect(flutter, ctx);
    CHECK_STR(s, "pa/ss \xC3\xB1");
    CHECK(cc_remember_unprotect(flutter, "redcode-im/remembered-password/v1/env/otro") == NULL);
    CHECK(cc_remember_unprotect("cGxhaW4=", ctx) == NULL);
    CHECK(cc_remember_unprotect("plain1:%%%", ctx) == NULL);
    free(ctx);
    free(b);
    free(s);

    cj_doc *d = load_fixture();
    cj_val *root = cj_doc_get_root(d);
    cj_val *blobs = cj_obj_get(root, "blobs");
    CHECK(cj_arr_size(blobs) >= 10);
    int matched = 0;
    for (size_t i = 0; i < cj_arr_size(blobs); i++) {
        cj_val *e = cj_arr_get(blobs, i);
        const char *env = cj_get_str(cj_obj_get(e, "environment_id")), *user = cj_get_str(cj_obj_get(e, "username"));
        const char *secret = cj_get_str(cj_obj_get(e, "secret")), *want_ctx = cj_get_str(cj_obj_get(e, "context"));
        const char *want = cj_get_str(cj_obj_get(e, "blob"));
        char *c = cc_remember_context(env, user);
        CHECK_STR(c, want_ctx);
        char *got = cc_remember_protect(secret, c);
        CHECK_STR(got, want);
        if (got && want && strcmp(got, want) == 0) matched++;
        char *back = cc_remember_unprotect(want, c);
        CHECK_STR(back, secret);
        char *other = cc_remember_context(env, "someone-else");
        CHECK(cc_remember_unprotect(want, other) == NULL);
        free(c);
        free(got);
        free(back);
        free(other);
    }
    printf("  blob 逐字节一致：%d/%zu\n", matched, cj_arr_size(blobs));

    cj_val *ids = cj_obj_get(root, "memory_ids");
    CHECK(cj_arr_size(ids) >= 10);
    for (size_t i = 0; i < cj_arr_size(ids); i++) {
        cj_val *e = cj_arr_get(ids, i);
        char id[256];
        const char *url = cj_get_str(cj_obj_get(e, "url")), *want = cj_get_str(cj_obj_get(e, "id"));
        /* 已知差异（见 remember.h）：非 ASCII 主机不转 punycode；主机含 %00 时 C 字符串放不下 NUL */
        if (strcmp(url, "http://\xC3\xB1.example.com") == 0) want = "\xC3\xB1.example.com";
        if (strcmp(url, "http://h%00.example.com") == 0) want = "unknown";
        cc_remember_memory_id(url, id, sizeof id);
        CHECK_STR(id, want);
    }

    /* 账号去空白：Swift trimmingCharacters(.whitespacesAndNewlines) 的结果，C 再把 ASCII 字母转小写 */
    cj_val *acs = cj_obj_get(root, "account_cases");
    CHECK(cj_arr_size(acs) >= 10);
    cc_remember *mem = cc_remember_open(NULL, "https://api.example.com");
    for (size_t i = 0; i < cj_arr_size(acs); i++) {
        cj_val *e = cj_arr_get(acs, i);
        const char *in = cj_get_str(cj_obj_get(e, "input")), *trimmed = cj_get_str(cj_obj_get(e, "swift_trimmed"));
        char want[256];
        size_t k = 0;
        for (; trimmed[k] && k + 1 < sizeof want; k++)
            want[k] = trimmed[k] >= 'A' && trimmed[k] <= 'Z' ? (char)(trimmed[k] - 'A' + 'a') : trimmed[k];
        want[k] = 0;
        int rc = cc_remember_record(mem, in, NULL, NULL, (int64_t)(1000 + i));
        if (!want[0]) {
            CHECK_INT(rc, CC_ERR_INVALID);
            continue;
        }
        CHECK_INT(rc, 0);
        cc_remembered_account top;
        cc_remember_accounts(mem, &top, 1);
        CHECK_STR(top.username, want);
    }
    cc_remember_close(mem);
    cj_doc_free(d);

    /* base64 严格解码（同 Foundation Data(base64Encoded:)：必须带填充，不接受空白） */
    static const struct { const char *in; const char *out; } b64[] = {
        { "", "" }, { "YQ==", "a" }, { "YWI=", "ab" }, { "YWJj", "abc" }, { "YQ", NULL }, { "YQ=", NULL }, { "Y===", NULL },
        { "YQ==YQ==", NULL }, { "Y Q==", NULL }, { "YQ=a", NULL }, { "YWJj\n", NULL }, { "YW-j", NULL }, { "YW_j", NULL },
    };
    for (size_t i = 0; i < sizeof b64 / sizeof b64[0]; i++) {
        size_t n = 99;
        uint8_t *dec = cc_remember_base64_decode(b64[i].in, strlen(b64[i].in), &n);
        if (b64[i].out) {
            CHECK(dec != NULL && n == strlen(b64[i].out) && memcmp(dec, b64[i].out, n) == 0);
        } else {
            CHECK(dec == NULL);
            if (dec) fprintf(stderr, "  ↑ base64 应拒绝：%s\n", b64[i].in);
        }
        free(dec);
    }

    /* 解析不了的地址 */
    char id[64];
    cc_remember_memory_id("ftp//bad", id, sizeof id);
    CHECK_STR(id, "unknown");
    cc_remember_memory_id(NULL, id, sizeof id);
    CHECK_STR(id, "unknown");
    cc_remember_memory_id("https:///x", id, sizeof id);
    CHECK_STR(id, "unknown");
    cc_remember_memory_id("https://h.example.com:8a/", id, sizeof id);
    CHECK_STR(id, "unknown");
    cc_remember_memory_id("https://[::1/", id, sizeof id);
    CHECK_STR(id, "unknown");
}

/* Swift 版写出的文件（JSONEncoder，'/' 转义为 \/）C 侧能读，文件名一致 */
void test_remember_swift_store_file(void) {
    fresh();
    cj_doc *d = load_fixture();
    cj_val *files = cj_obj_get(cj_doc_get_root(d), "store_files");
    CHECK_INT(cj_arr_size(files), 2);
    for (size_t i = 0; i < cj_arr_size(files); i++) {
        cj_val *e = cj_arr_get(files, i);
        const char *env = cj_get_str(cj_obj_get(e, "environment_id"));
        const char *url = strcmp(env, "::1:8010") == 0 ? "http://[::1]:8010" : "https://api.example.com/";
        const char *b64 = cj_get_str(cj_obj_get(e, "content_base64"));
        size_t n = 0;
        uint8_t *raw = cc_remember_base64_decode(b64, strlen(b64), &n);
        CHECK(raw != NULL);
        char path[1400];
        snprintf(path, sizeof path, "%s" SEP "%s", g_dir, cj_get_str(cj_obj_get(e, "file_name")));
        put_raw(path, raw, n);
        free(raw);
        cc_remember *r = cc_remember_open(g_dir, url);
        CHECK_STR(cc_remember_env_id(r), env);
        CHECK_STR(cc_remember_passwords_path(r), path);
        CHECK_INT(cc_remember_pref(r), 1);
        cj_val *pws = cj_obj_get(e, "passwords");
        for (size_t k = 0; k < cj_obj_size(pws); k++) {
            char out[256];
            CHECK(cc_remember_get_password(r, cj_get_str(cj_obj_key_at(pws, k)), out, sizeof out));
            CHECK_STR(out, cj_get_str(cj_obj_val_at(pws, k)));
        }
        /* Swift 保留大小写存的 "Carol"：C 规范化成 carol，context 不符，按坏数据丢弃（有意偏离，见 remember.h） */
        cj_val *rej = cj_obj_get(e, "c_rejects");
        CHECK_INT(cj_arr_size(rej), 1);
        for (size_t k = 0; k < cj_arr_size(rej); k++) {
            char out[256];
            CHECK(cc_remember_has_password(r, cj_get_str(cj_arr_get(rej, k))));
            CHECK(!cc_remember_get_password(r, cj_get_str(cj_arr_get(rej, k)), out, sizeof out));
        }
        cc_remember_close(r);
    }
    cj_doc_free(d);
}

/* ---------------------------------------------------------------- 往返与权限 */

void test_remember_roundtrip_perms(void) {
    fresh();
    cc_remember *r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK_INT(cc_remember_pref(r), -1);
    CHECK_INT(cc_remember_set_pref(r, true), 0);
    CHECK_INT(cc_remember_save_password(r, "ana", "secreto1"), 0);
    CHECK(cc_remember_has_password(r, "ana"));
    char out[64];
    CHECK(cc_remember_get_password(r, "ana", out, sizeof out));
    CHECK_STR(out, "secreto1");
    CHECK(!cc_remember_get_password(r, "ana", out, 8)); /* 放不下：false，不删 */
    CHECK_STR(out, "");
    CHECK(cc_remember_has_password(r, "ana"));
    CHECK_INT(cc_remember_record(r, "ana", "Ana", NULL, 1000), 0);
    const char *pp = cc_remember_passwords_path(r), *ap = cc_remember_accounts_path(r);
    CHECK(owner_only(pp, true));
    CHECK(owner_only(ap, true));
    char *raw = get_file(pp);
    CHECK(raw && strstr(raw, "plain1:") != NULL);
    CHECK(raw && strstr(raw, "secreto1") == NULL); /* 文件里只有 base64 */
    free(raw);
    CHECK_INT(tmp_count("remembered-passwords-api.example.com.json"), 0);
    cc_remember_close(r);

    /* 重开（模拟重启）读回 */
    r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK_INT(cc_remember_pref(r), 1);
    pp = cc_remember_passwords_path(r); /* 旧句柄已关闭 */
    CHECK(cc_remember_get_password(r, "ana", out, sizeof out));
    CHECK_STR(out, "secreto1");
    CHECK_INT(cc_remember_clear_password(r, "ana"), 0);
    CHECK(!cc_remember_has_password(r, "ana"));
    CHECK(!cc_remember_get_password(r, "ana", out, sizeof out));
    raw = get_file(pp);
    CHECK(raw && strstr(raw, "plain1:") == NULL); /* 取消记住后文件里不再有密码 */
    free(raw);
    CHECK(owner_only(pp, false));
    CHECK_INT(cc_remember_set_pref(r, false), 0);
    cc_remember_close(r);
    r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK_INT(cc_remember_pref(r), 0);
    cc_remember_close(r);

    /* 只在内存（没有 data_dir） */
    r = cc_remember_open(NULL, "https://api.example.com");
    CHECK(cc_remember_passwords_path(r) == NULL);
    CHECK_INT(cc_remember_save_password(r, "ana", "x"), 0);
    CHECK(cc_remember_get_password(r, "ana", out, sizeof out));
    CHECK_STR(out, "x");
    cc_remember_close(r);
}

/* ---------------------------------------------------------------- 原子替换 */

void test_remember_atomic_replace(void) {
    fresh();
    cc_remember *r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK_INT(cc_remember_save_password(r, "ana", "viejo-1"), 0);
    const char *pp = cc_remember_passwords_path(r);
    char *before = get_file(pp);
    const char *name = "remembered-passwords-api.example.com.json";

    /* 写临时文件时失败：原文件逐字节不变，临时文件不留；内存里已是新值 */
    cc_fileio_test_faults(-1, 0, -1);
    CHECK_INT(cc_remember_save_password(r, "ana", "nuevo-2"), CC_ERR_IO);
    CHECK_INT(cc_fileio_test_fault_hits(), 1);
    cc_fileio_test_faults(-1, -1, -1);
    char *after = get_file(pp);
    CHECK(before && after && strcmp(before, after) == 0);
    CHECK_INT(tmp_count(name), 0);
    char out[64];
    CHECK(cc_remember_get_password(r, "ana", out, sizeof out));
    CHECK_STR(out, "nuevo-2");
    cc_remember_close(r);
    r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK(cc_remember_get_password(r, "ana", out, sizeof out));
    CHECK_STR(out, "viejo-1"); /* 磁盘上仍是完整的旧文件 */
    free(before);
    free(after);
    pp = cc_remember_passwords_path(r); /* 旧句柄已关闭 */

    /* 遗留临时文件：只在打开时清理。精确名 "<名>.tmp"（旧版）直接删；"<名>.tmp-<pid>-<16 位十六进制>" 超过 10 分钟才删；
     * 新的（可能是别的写者正在写）、别的目标的、后缀格式不符的都不动 */
    char stale[1400], fresh_tmp[1400], other[1400], odd[1400], prefixed[1400], legacy[1400], short_hex[1400], bad_pid[1400],
        upper_hex[1400], trail[1400];
    snprintf(stale, sizeof stale, "%s" SEP "%s.tmp-1-0123456789abcdef", g_dir, name);
    snprintf(fresh_tmp, sizeof fresh_tmp, "%s" SEP "%s.tmp-2-0123456789abcdef", g_dir, name);
    snprintf(other, sizeof other, "%s" SEP "remembered-passwords-b.example.com.json.tmp-1-0123456789abcdef", g_dir);
    snprintf(odd, sizeof odd, "%s" SEP "%s.tmpx", g_dir, name);
    snprintf(prefixed, sizeof prefixed, "%s" SEP "x-%s.tmp-1-0123456789abcdef", g_dir, name);
    snprintf(legacy, sizeof legacy, "%s" SEP "%s.tmp", g_dir, name);
    snprintf(short_hex, sizeof short_hex, "%s" SEP "%s.tmp-1-0123", g_dir, name);
    snprintf(bad_pid, sizeof bad_pid, "%s" SEP "%s.tmp-abc-0123456789abcdef", g_dir, name);
    snprintf(upper_hex, sizeof upper_hex, "%s" SEP "%s.tmp-1-0123456789abcdeg", g_dir, name); /* 非十六进制（不用大写：macOS 默认卷不区分大小写） */
    snprintf(trail, sizeof trail, "%s" SEP "%s.tmp-1-0123456789abcdef0", g_dir, name);
    const char *made[] = { stale, fresh_tmp, other, odd, prefixed, legacy, short_hex, bad_pid, upper_hex, trail };
    enum { NMADE = sizeof made / sizeof made[0] };
    for (size_t i = 0; i < NMADE; i++) {
        put_file(made[i], "junk");
        age_file(made[i], made[i] == fresh_tmp || made[i] == legacy ? 60 : 3600);
    }
    /* 写入不清理 */
    CHECK_INT(cc_remember_save_password(r, "ana", "nuevo-3"), 0);
    CHECK(cc_path_exists(stale) && cc_path_exists(legacy));
    CHECK(owner_only(pp, true));
    cc_remember_close(r);
    /* 打开时清理 */
    r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK(!cc_path_exists(stale));
    CHECK(!cc_path_exists(legacy)); /* 旧版精确名：新的也删 */
    CHECK(cc_path_exists(fresh_tmp) && cc_path_exists(other) && cc_path_exists(odd) && cc_path_exists(prefixed));
    CHECK(cc_path_exists(short_hex) && cc_path_exists(bad_pid) && cc_path_exists(upper_hex) && cc_path_exists(trail));
    for (size_t i = 0; i < NMADE; i++) cc_path_remove(made[i]);
    CHECK_INT(tmp_count(name), 0);
    cc_remember_close(r);
    r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK(cc_remember_get_password(r, "ana", out, sizeof out));
    CHECK_STR(out, "nuevo-3");
    cc_remember_close(r);
}

/* ---------------------------------------------------------------- 损坏降级 */

static void expect_nothing_then_recover(const char *content, size_t len, const char *label) {
    fresh();
    cc_remember *r = cc_remember_open(g_dir, "https://api.example.com");
    const char *pp = cc_remember_passwords_path(r);
    char path[1200];
    snprintf(path, sizeof path, "%s", pp);
    cc_remember_close(r);
    put_raw(path, content, len);
    r = cc_remember_open(g_dir, "https://api.example.com");
    int before = t_failures;
    CHECK_INT(cc_remember_pref(r), -1);
    CHECK(!cc_remember_has_password(r, "ana"));
    char out[64];
    CHECK(!cc_remember_get_password(r, "ana", out, sizeof out));
    /* 之后照常保存，覆盖坏文件 */
    CHECK_INT(cc_remember_save_password(r, "ana", "secreto1"), 0);
    cc_remember_close(r);
    r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK(cc_remember_get_password(r, "ana", out, sizeof out));
    CHECK_STR(out, "secreto1");
    cc_remember_close(r);
    if (t_failures != before) fprintf(stderr, "  ↑ 损坏样例：%s\n", label);
}

void test_remember_corrupt_files(void) {
    /* 先生成一份合法文件，按每个字节位置截断 */
    fresh();
    cc_remember *r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK_INT(cc_remember_set_pref(r, true), 0);
    CHECK_INT(cc_remember_save_password(r, "ana", "secreto1"), 0);
    char *good = get_file(cc_remember_passwords_path(r));
    cc_remember_close(r);
    CHECK(good != NULL);
    size_t gl = good ? strlen(good) : 0;
    for (size_t cut = 0; good && cut < gl; cut++) {
        char label[64];
        snprintf(label, sizeof label, "截断到 %zu 字节", cut);
        expect_nothing_then_recover(good, cut, label);
    }
    free(good);
    static const char *bad[] = {
        "no es json",
        "[]",
        "null",
        "{\"version\":2,\"environment_id\":\"api.example.com\",\"passwords\":{},\"remember_password\":true}",
        "{\"version\":\"1\",\"environment_id\":\"api.example.com\",\"passwords\":{},\"remember_password\":true}",
        "{\"environment_id\":\"api.example.com\",\"passwords\":{},\"remember_password\":true}",
        "{\"version\":1,\"environment_id\":\"otro.example.com\",\"passwords\":{\"ana\":\"plain1:x\"}}",
        "{\"version\":1,\"passwords\":{},\"remember_password\":true}",
        "{\"version\":1,\"environment_id\":\"api.example.com\",\"passwords\":[]}",
        "{\"version\":1,\"environment_id\":\"api.example.com\",\"passwords\":{\"ana\":1}}",
        "{\"version\":1,\"environment_id\":\"api.example.com\",\"passwords\":{},\"remember_password\":\"si\"}",
        "\xEF\xBB\xBF{\"version\":1,\"environment_id\":\"api.example.com\",\"passwords\":{}}",
        "{\"version\":1,\"environment_id\":\"api.example.com\\u0000x\",\"passwords\":{}}",
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) expect_nothing_then_recover(bad[i], strlen(bad[i]), bad[i]);
    /* 二进制垃圾与超过 1 MiB 的文件 */
    char junk[512];
    for (size_t i = 0; i < sizeof junk; i++) junk[i] = (char)(i * 37 + 11);
    expect_nothing_then_recover(junk, sizeof junk, "二进制");
    size_t big = (1u << 20) + 10;
    char *huge = malloc(big);
    if (huge) {
        memset(huge, ' ', big);
        const char *head = "{\"version\":1,\"environment_id\":\"api.example.com\",\"passwords\":{}}";
        memcpy(huge, head, strlen(head));
        expect_nothing_then_recover(huge, big, "超过 1 MiB");
        free(huge);
    }
    /* 没有 data_dir 下的文件之外，目录本身被占成文件：保存失败返回 CC_ERR_IO，不崩 */
    fresh();
    char sub[1200];
    snprintf(sub, sizeof sub, "%s" SEP "blocked", g_dir);
    put_file(sub, "x");
    r = cc_remember_open(sub, "https://api.example.com");
    CHECK(cc_remember_save_password(r, "ana", "secreto1") != 0);
    char out[64];
    CHECK(cc_remember_get_password(r, "ana", out, sizeof out)); /* 内存里已生效 */
    cc_remember_close(r);
}

/* 单个 blob 坏了：读取时当作没有并删掉，其他账号不受影响 */
void test_remember_corrupt_blobs(void) {
    char *ctx_ana = cc_remember_context("api.example.com", "ana");
    char *ctx_bob = cc_remember_context("api.example.com", "bob");
    char *good_bob = cc_remember_protect("clave-b", ctx_bob);
    char *moved = cc_remember_protect("clave-a", ctx_ana); /* ana 的 blob 挪给 bob 用 */
    const char *nojson = "plain1:bm8gZXMganNvbg==";            /* "no es json" */
    const char *nos = "plain1:eyJjIjoicmVkY29kZS1pbS9yZW1lbWJlcmVkLXBhc3N3b3JkL3YxL2FwaS5leGFtcGxlLmNvbS9ib2IifQ=="; /* 只有 c */
    char *wrong_prefix = good_bob ? malloc(strlen(good_bob) + 1) : NULL;
    if (wrong_prefix) {
        strcpy(wrong_prefix, good_bob);
        wrong_prefix[5] = '2'; /* plain2: */
    }
    char *truncated = good_bob ? malloc(strlen(good_bob)) : NULL;
    if (truncated) {
        memcpy(truncated, good_bob, strlen(good_bob) - 1);
        truncated[strlen(good_bob) - 1] = 0;
    }
    const char *bad[] = { moved, "plain1:%%%", "cGxhaW4=", nojson, nos, wrong_prefix, truncated, "plain1:", "plain1:eyJj IjoiIn0=",
                          "plain1:eyJjIjoicmVkY29kZS1pbS9yZW1lbWJlcmVkLXBhc3N3b3JkL3YxL2FwaS5leGFtcGxlLmNvbS9ib2IiLCJzIjoxfQ==" };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        if (!bad[i] || !good_bob) continue;
        fresh();
        cc_remember *r = cc_remember_open(g_dir, "https://api.example.com");
        CHECK_INT(cc_remember_save_password(r, "ana", "clave-a"), 0);
        CHECK_INT(cc_remember_save_password(r, "bob", "x"), 0);
        char path[1200];
        snprintf(path, sizeof path, "%s", cc_remember_passwords_path(r));
        cc_remember_close(r);
        /* 改文件：bob 的 blob 换成坏的 */
        char *raw = get_file(path);
        cj_doc *d = raw ? cj_read(raw, strlen(raw), NULL) : NULL;
        const char *ana_blob = cj_get_str(cj_obj_get(cj_obj_get(cj_doc_get_root(d), "passwords"), "ana"));
        char content[4096];
        snprintf(content, sizeof content,
                 "{\"environment_id\":\"api.example.com\",\"passwords\":{\"ana\":\"%s\",\"bob\":\"%s\"},\"version\":1}",
                 ana_blob ? ana_blob : "", bad[i]);
        cj_doc_free(d);
        free(raw);
        put_file(path, content);
        r = cc_remember_open(g_dir, "https://api.example.com");
        int before = t_failures;
        CHECK(cc_remember_has_password(r, "bob")); /* 不解码时仍显示为有 */
        char out[64];
        CHECK(!cc_remember_get_password(r, "bob", out, sizeof out));
        CHECK_STR(out, "");
        CHECK(!cc_remember_has_password(r, "bob")); /* 读取失败后已删除 */
        CHECK(cc_remember_get_password(r, "ana", out, sizeof out));
        CHECK_STR(out, "clave-a");
        cc_remember_close(r);
        raw = get_file(path);
        CHECK(raw && strstr(raw, "\"bob\"") == NULL); /* 坏数据已从文件里清掉 */
        CHECK(raw && strstr(raw, "\"ana\"") != NULL);
        free(raw);
        if (t_failures != before) fprintf(stderr, "  ↑ 坏 blob 样例 %zu：%s\n", i, bad[i]);
    }
    free(ctx_ana);
    free(ctx_bob);
    free(good_bob);
    free(moved);
    free(wrong_prefix);
    free(truncated);
}

/* ---------------------------------------------------------------- 环境隔离 */

void test_remember_env_isolation(void) {
    fresh();
    cc_remember *a = cc_remember_open(g_dir, "https://a.example.com/api");
    cc_remember *a2 = cc_remember_open(g_dir, "https://a.example.com:8443");
    cc_remember *b = cc_remember_open(g_dir, "https://b.example.com");
    CHECK_STR(cc_remember_env_id(a), "a.example.com");
    CHECK_STR(cc_remember_env_id(a2), "a.example.com:8443");
    CHECK(strcmp(cc_remember_passwords_path(a), cc_remember_passwords_path(a2)) != 0);
    CHECK(strcmp(cc_remember_passwords_path(a), cc_remember_passwords_path(b)) != 0);
    CHECK(strcmp(cc_remember_accounts_path(a), cc_remember_accounts_path(a2)) != 0);
    CHECK_INT(cc_remember_save_password(a, "ana", "clave-a"), 0);
    CHECK_INT(cc_remember_record(a, "ana", NULL, NULL, 1), 0);
    char out[64];
    CHECK(!cc_remember_get_password(a2, "ana", out, sizeof out));
    CHECK(!cc_remember_has_password(b, "ana"));
    CHECK_INT(cc_remember_accounts(b, NULL, 0), 0);
    /* 把 a 的文件整个拷成 a2 的：environment_id 不符，当作什么都没有 */
    char path_a2[1200];
    snprintf(path_a2, sizeof path_a2, "%s", cc_remember_passwords_path(a2));
    cc_remember_close(a2);
    char *raw = get_file(cc_remember_passwords_path(a));
    if (raw) put_file(path_a2, raw);
    free(raw);
    a2 = cc_remember_open(g_dir, "https://a.example.com:8443");
    CHECK(!cc_remember_has_password(a2, "ana"));
    /* 即使把 environment_id 改成相符，blob 里的 context 仍是 a 的环境：取不出 */
    raw = get_file(cc_remember_passwords_path(a));
    char *at = raw ? strstr(raw, "\"a.example.com\"") : NULL;
    if (at) {
        char content[4096];
        snprintf(content, sizeof content, "%.*s\"a.example.com:8443\"%s", (int)(at - raw), raw, at + strlen("\"a.example.com\""));
        cc_remember_close(a2);
        put_file(path_a2, content);
        a2 = cc_remember_open(g_dir, "https://a.example.com:8443");
        CHECK(cc_remember_has_password(a2, "ana"));
        CHECK(!cc_remember_get_password(a2, "ana", out, sizeof out));
        CHECK(!cc_remember_has_password(a2, "ana"));
    }
    CHECK(at != NULL);
    free(raw);
    CHECK(cc_remember_get_password(a, "ana", out, sizeof out));
    CHECK_STR(out, "clave-a");
    cc_remember_close(a);
    cc_remember_close(a2);
    cc_remember_close(b);
}

/* ---------------------------------------------------------------- 账号规范化与参数 */

void test_remember_normalization(void) {
    fresh();
    cc_remember *r = cc_remember_open(g_dir, "http://127.0.0.1:8010");
    CHECK_INT(cc_remember_save_password(r, "  Ana.Lopez \t", "clave"), 0);
    CHECK(cc_remember_has_password(r, "ana.lopez"));
    char out[64];
    CHECK(cc_remember_get_password(r, "ANA.LOPEZ", out, sizeof out));
    CHECK_STR(out, "clave");
    /* 文件里的 blob 按规范化后的账号做 context */
    char *raw = get_file(cc_remember_passwords_path(r));
    cj_doc *d = raw ? cj_read(raw, strlen(raw), NULL) : NULL;
    const char *blob = cj_get_str(cj_obj_get(cj_obj_get(cj_doc_get_root(d), "passwords"), "ana.lopez"));
    CHECK(blob != NULL);
    char *s = cc_remember_unprotect(blob, "redcode-im/remembered-password/v1/127.0.0.1:8010/ana.lopez");
    CHECK_STR(s, "clave");
    free(s);
    cj_doc_free(d);
    free(raw);
    /* 非 ASCII 字母不变（与服务端一致，只转 ASCII） */
    CHECK_INT(cc_remember_save_password(r, "\xC3\x91" "ANDU", "p"), 0);
    CHECK(cc_remember_has_password(r, "\xC3\x91" "andu"));
    CHECK(!cc_remember_has_password(r, "\xC3\xB1" "andu"));
    /* 参数校验 */
    char long_acc[200];
    memset(long_acc, 'a', 128);
    long_acc[128] = 0;
    CHECK_INT(cc_remember_save_password(r, long_acc, "p"), CC_ERR_INVALID);
    long_acc[127] = 0;
    CHECK_INT(cc_remember_save_password(r, long_acc, "p"), 0);
    CHECK_INT(cc_remember_save_password(r, "", "p"), CC_ERR_INVALID);
    CHECK_INT(cc_remember_save_password(r, " \t ", "p"), CC_ERR_INVALID);
    CHECK_INT(cc_remember_save_password(r, NULL, "p"), CC_ERR_INVALID);
    CHECK_INT(cc_remember_save_password(r, "ana", ""), CC_ERR_INVALID);
    CHECK_INT(cc_remember_save_password(r, "ana", NULL), CC_ERR_INVALID);
    CHECK_INT(cc_remember_save_password(r, "ana", "\xFF\xFE"), CC_ERR_INVALID);
    char big[1100];
    memset(big, 'x', 1025);
    big[1025] = 0;
    CHECK_INT(cc_remember_save_password(r, "ana", big), CC_ERR_INVALID);
    big[1024] = 0;
    CHECK_INT(cc_remember_save_password(r, "ana", big), 0);
    char got[1100];
    CHECK(cc_remember_get_password(r, "ana", got, sizeof got));
    CHECK_INT(strlen(got), 1024);
    CHECK_INT(cc_remember_record(r, "", NULL, NULL, 0), CC_ERR_INVALID);
    CHECK_INT(cc_remember_clear_password(r, "nadie"), 0);
    CHECK(!cc_remember_get_password(r, "ana", NULL, 0));
    cc_remember_close(r);
}

/* ---------------------------------------------------------------- 历史账号 */

void test_remember_history(void) {
    fresh();
    cc_remember *r = cc_remember_open(g_dir, "https://api.example.com");
    cc_remembered_account list[CC_REMEMBERED_MAX + 2];
    CHECK_INT(cc_remember_accounts(r, list, CC_REMEMBERED_MAX), 0);
    CHECK_INT(cc_remember_record(r, "ana", "Ana", "https://cdn.example.com/a.png", 1000), 0);
    CHECK_INT(cc_remember_record(r, "Bob", NULL, NULL, 2000), 0);
    CHECK_INT(cc_remember_save_password(r, "bob", "clave-b"), 0);
    CHECK_INT(cc_remember_accounts(r, list, CC_REMEMBERED_MAX), 2);
    CHECK_STR(list[0].username, "bob");
    CHECK(list[0].has_password);
    CHECK_STR(list[0].display_name, "");
    CHECK_STR(list[1].username, "ana");
    CHECK_STR(list[1].display_name, "Ana");
    CHECK_STR(list[1].avatar_url, "https://cdn.example.com/a.png");
    CHECK(!list[1].has_password);
    CHECK_INT(list[1].last_login_ms, 1000);
    /* 再登录 ana：排到最前并更新资料；时钟回拨也排最前 */
    CHECK_INT(cc_remember_record(r, " ANA ", "Ana M.", NULL, 500), 0);
    CHECK_INT(cc_remember_accounts(r, list, CC_REMEMBERED_MAX), 2);
    CHECK_STR(list[0].username, "ana");
    CHECK_STR(list[0].display_name, "Ana M.");
    CHECK_STR(list[0].avatar_url, "");
    CHECK(list[0].last_login_ms > 2000);
    /* 最多 10 个，最旧的挤掉 */
    for (int i = 0; i < 10; i++) {
        char name[16];
        snprintf(name, sizeof name, "u%02d", i);
        CHECK_INT(cc_remember_record(r, name, NULL, NULL, 10000 + i), 0);
    }
    size_t n = cc_remember_accounts(r, list, CC_REMEMBERED_MAX + 2);
    CHECK_INT(n, CC_REMEMBERED_MAX);
    CHECK_STR(list[0].username, "u09");
    CHECK_STR(list[9].username, "u00");
    /* 文件里没有密码字段，且只给当前用户 */
    char *raw = get_file(cc_remember_accounts_path(r));
    CHECK(raw && strstr(raw, "plain1:") == NULL && strstr(raw, "password") == NULL);
    free(raw);
    CHECK(owner_only(cc_remember_accounts_path(r), false));
    /* 删除历史连同密码 */
    CHECK(!cc_remember_has_password(r, "bob")); /* 被 10 个新账号挤出历史时，密码一并删除 */
    CHECK_INT(cc_remember_record(r, "bob", NULL, NULL, 20000), 0);
    CHECK_INT(cc_remember_save_password(r, "bob", "clave-b"), 0);
    CHECK(cc_remember_has_password(r, "bob"));
    CHECK_INT(cc_remember_forget(r, "BOB"), 0);
    CHECK(!cc_remember_has_password(r, "bob"));
    n = cc_remember_accounts(r, list, CC_REMEMBERED_MAX);
    CHECK_INT(n, 9);
    for (size_t i = 0; i < n; i++) CHECK(strcmp(list[i].username, "bob") != 0);
    CHECK_INT(cc_remember_forget(r, "nadie"), 0);
    /* 只取前 2 个 */
    CHECK_INT(cc_remember_accounts(r, list, 2), 9);
    cc_remember_close(r);

    /* 重开保持顺序 */
    r = cc_remember_open(g_dir, "https://api.example.com");
    n = cc_remember_accounts(r, list, CC_REMEMBERED_MAX);
    CHECK_INT(n, 9);
    CHECK_STR(list[0].username, "u09");
    const char *ap = cc_remember_accounts_path(r);
    char path[1200];
    snprintf(path, sizeof path, "%s", ap);
    cc_remember_close(r);

    /* 宽松读取：坏项跳过，重复账号取文件里的第一项；整份坏了当作空 */
    put_file(path, "{\"version\":1,\"environment_id\":\"api.example.com\",\"accounts\":["
                   "{\"username\":\"x1\",\"last_login_at\":5},{\"username\":1,\"last_login_at\":9},"
                   "{\"username\":\"x2\"},{\"username\":\"  \",\"last_login_at\":7},\"str\","
                   "{\"username\":\"X3\",\"display_name\":7,\"last_login_at\":6},{\"username\":\"x1\",\"last_login_at\":99}]}");
    r = cc_remember_open(g_dir, "https://api.example.com");
    n = cc_remember_accounts(r, list, CC_REMEMBERED_MAX);
    CHECK_INT(n, 2);
    CHECK_STR(list[0].username, "x3");
    CHECK_STR(list[0].display_name, "");
    CHECK_STR(list[1].username, "x1");
    cc_remember_close(r);
    static const char *bad[] = { "", "{", "[]", "{\"version\":1,\"environment_id\":\"api.example.com\"}",
                                 "{\"version\":1,\"environment_id\":\"otro\",\"accounts\":[{\"username\":\"a\",\"last_login_at\":1}]}",
                                 "{\"version\":3,\"environment_id\":\"api.example.com\",\"accounts\":[{\"username\":\"a\",\"last_login_at\":1}]}" };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        put_file(path, bad[i]);
        r = cc_remember_open(g_dir, "https://api.example.com");
        CHECK_INT(cc_remember_accounts(r, list, CC_REMEMBERED_MAX), 0);
        CHECK_INT(cc_remember_record(r, "ana", NULL, NULL, 1), 0);
        cc_remember_close(r);
        r = cc_remember_open(g_dir, "https://api.example.com");
        CHECK_INT(cc_remember_accounts(r, list, CC_REMEMBERED_MAX), 1);
        cc_remember_close(r);
    }
    /* 文件里超过 10 个：只保留最近的 10 个 */
    {
        char content[4096];
        size_t off = (size_t)snprintf(content, sizeof content, "{\"version\":1,\"environment_id\":\"api.example.com\",\"accounts\":[");
        for (int i = 0; i < 12; i++)
            off += (size_t)snprintf(content + off, sizeof content - off, "%s{\"username\":\"h%02d\",\"last_login_at\":%d}",
                                    i ? "," : "", i, 100 + i);
        snprintf(content + off, sizeof content - off, "]}");
        put_file(path, content);
        r = cc_remember_open(g_dir, "https://api.example.com");
        CHECK_INT(cc_remember_accounts(r, list, CC_REMEMBERED_MAX + 2), CC_REMEMBERED_MAX);
        CHECK_STR(list[0].username, "h11");
        CHECK_STR(list[9].username, "h02");
        cc_remember_close(r);
    }
    /* 截断的历史文件：每个位置 */
    r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK_INT(cc_remember_record(r, "bob", "Bob \xF0\x9F\x98\x80", NULL, 2), 0);
    cc_remember_close(r);
    char *good = get_file(path);
    for (size_t cut = 0; good && cut < strlen(good); cut++) {
        put_raw(path, good, cut);
        r = cc_remember_open(g_dir, "https://api.example.com");
        CHECK(cc_remember_accounts(r, list, CC_REMEMBERED_MAX) == 0);
        cc_remember_close(r);
    }
    free(good);
}

/* ---------------------------------------------------------------- 核心公开接口 */

void test_core_remember(void) {
    fresh();
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = "http://127.0.0.1:9";
    cfg.data_dir = g_dir;
    cfg.platform = "macos";
    cfg.app_version = "0.0.0";
    cc_core *c = cc_core_create(&cfg);
    CHECK(c != NULL);
    if (!c) return;
    CHECK_INT(cc_remember_password_pref(c), -1);
    CHECK_INT(cc_remember_password_set_pref(c, true), 0);
    CHECK_INT(cc_remembered_record(c, "Ana", "Ana", NULL), 0);
    CHECK_INT(cc_remembered_password_save(c, "Ana", "secreto1"), 0);
    cc_remembered_account list[CC_REMEMBERED_MAX];
    CHECK_INT(cc_remembered_list(c, list, CC_REMEMBERED_MAX), 1);
    CHECK_STR(list[0].username, "ana");
    CHECK(list[0].has_password);
    CHECK(list[0].last_login_ms > 1600000000000LL); /* 当前时间（Unix 毫秒） */
    cc_core_destroy(c);

    c = cc_core_create(&cfg);
    CHECK(c != NULL);
    if (!c) return;
    CHECK_INT(cc_remember_password_pref(c), 1);
    char out[64];
    CHECK(cc_remembered_password_has(c, "ana"));
    CHECK(cc_remembered_password_get(c, "ana", out, sizeof out));
    CHECK_STR(out, "secreto1");
    CHECK_INT(cc_remembered_password_clear(c, "ana"), 0);
    CHECK(!cc_remembered_password_get(c, "ana", out, sizeof out));
    CHECK_INT(cc_remembered_forget(c, "ana"), 0);
    CHECK_INT(cc_remembered_list(c, NULL, 0), 0);
    cc_core_destroy(c);

    /* 文件名按环境：127.0.0.1:9 → remembered-passwords-127.0.0.1_9.json */
    char path[1200];
    snprintf(path, sizeof path, "%s" SEP "remembered-passwords-127.0.0.1_9.json", g_dir);
    CHECK(cc_path_exists(path));
    CHECK(owner_only(path, false));

    /* NULL 安全 */
    CHECK_INT(cc_remembered_list(NULL, list, 1), 0);
    CHECK_INT(cc_remembered_record(NULL, "a", NULL, NULL), CC_ERR_INVALID);
    CHECK(!cc_remembered_password_get(NULL, "a", out, sizeof out));
    CHECK_INT(cc_remember_password_pref(NULL), -1);
}

/* ---------------------------------------------------------------- 默认数据目录 */

static void set_env(const char *k, const char *v) {
#ifdef _WIN32
    _putenv_s(k, v ? v : "");
#else
    if (v) setenv(k, v, 1);
    else unsetenv(k);
#endif
}

static char *save_env(const char *k) {
    const char *v = getenv(k);
    if (!v) return NULL;
    char *d = malloc(strlen(v) + 1);
    if (d) strcpy(d, v);
    return d;
}

void test_default_data_dir(void) {
#ifdef _WIN32
    const char *home_key = "APPDATA";
    const char *fake = "C:\\Users\\tester\\AppData\\Roaming";
#else
    const char *home_key = "HOME";
    const char *fake = "/Users/tester";
#endif
    char *old_home = save_env(home_key), *old_over = save_env("CHATLY_DATA_DIR"), *old_xdg = save_env("XDG_DATA_HOME");
    set_env("CHATLY_DATA_DIR", NULL);
    set_env("XDG_DATA_HOME", NULL);
    set_env(home_key, fake);
    char normal[1024], dev[1024];
    CHECK_INT(cc_default_data_dir(false, normal, sizeof normal), 0);
    CHECK_INT(cc_default_data_dir(true, dev, sizeof dev), 0);
    printf("  正式：%s\n  dev：%s\n", normal, dev);
#if defined(_WIN32)
    CHECK_STR(normal, "C:\\Users\\tester\\AppData\\Roaming\\com.redcode\\Chatly\\cui");
    CHECK_STR(dev, "C:\\Users\\tester\\AppData\\Roaming\\Chatly-cui-dev");
#elif defined(__APPLE__)
    CHECK_STR(normal, "/Users/tester/Library/Application Support/com.redcode.redcodeImDesktop/cui");
    CHECK_STR(dev, "/Users/tester/Library/Application Support/com.redcode.redcodeImDesktop.cui-dev");
#endif
    CHECK(strcmp(normal, dev) != 0);
    /* 不与 desktop-macos 的 .dev 实例重合 */
    CHECK(strstr(dev, "redcodeImDesktop.dev") == NULL && strstr(normal, "redcodeImDesktop.dev") == NULL);
    /* 放不下 */
    char tiny[8];
    CHECK_INT(cc_default_data_dir(false, tiny, sizeof tiny), CC_ERR_TOO_BIG);
    CHECK_STR(tiny, "");
    CHECK_INT(cc_default_data_dir(false, NULL, 10), CC_ERR_INVALID);
    /* 覆盖 */
    set_env("CHATLY_DATA_DIR", "/srv/chatly-test");
    CHECK_INT(cc_default_data_dir(true, dev, sizeof dev), 0);
    CHECK_STR(dev, "/srv/chatly-test");
    set_env("CHATLY_DATA_DIR", old_over);
    set_env("XDG_DATA_HOME", old_xdg);
    set_env(home_key, old_home);
    free(old_home);
    free(old_over);
    free(old_xdg);
}

/* ---------------------------------------------------------------- 复核补充：上限与淘汰 */

void test_remember_limits(void) {
    fresh();
    cc_remember *r = cc_remember_open(g_dir, "https://api.example.com");
    /* 历史挤出时连同密码删除 */
    for (int i = 0; i < CC_REMEMBERED_MAX; i++) {
        char name[16];
        snprintf(name, sizeof name, "h%02d", i);
        CHECK_INT(cc_remember_record(r, name, NULL, NULL, 100 + i), 0);
        CHECK_INT(cc_remember_save_password(r, name, "p"), 0);
    }
    CHECK_INT(cc_remember_record(r, "nuevo", NULL, NULL, 1000), 0);
    CHECK(!cc_remember_has_password(r, "h00")); /* 最旧的被挤出 */
    CHECK(cc_remember_has_password(r, "h01"));
    char *raw = get_file(cc_remember_passwords_path(r));
    CHECK(raw && strstr(raw, "\"h00\"") == NULL && strstr(raw, "\"h01\"") != NULL);
    free(raw);
    /* 时间戳到顶不溢出（UBSan 构建下会报有符号溢出） */
    CHECK_INT(cc_remember_record(r, "tope", NULL, NULL, INT64_MAX), 0);
    CHECK_INT(cc_remember_record(r, "despues", NULL, NULL, 5), 0);
    cc_remembered_account top[2];
    cc_remember_accounts(r, top, 2);
    CHECK_STR(top[0].username, "despues");
    CHECK(top[0].last_login_ms == INT64_MAX);

    /* 密码满 64 个：淘汰最早加入且不在历史里的，历史里的都保留，不返回 CC_ERR_TOO_BIG */
    for (int i = 0; i < 80; i++) {
        char name[16];
        snprintf(name, sizeof name, "x%02d", i);
        CHECK_INT(cc_remember_save_password(r, name, "q"), 0);
    }
    cc_remembered_account list[CC_REMEMBERED_MAX];
    size_t n = cc_remember_accounts(r, list, CC_REMEMBERED_MAX);
    for (size_t i = 0; i < n; i++)
        if (strcmp(list[i].username, "tope") && strcmp(list[i].username, "despues") && strcmp(list[i].username, "nuevo"))
            CHECK(cc_remember_has_password(r, list[i].username));
    CHECK(cc_remember_has_password(r, "x79"));
    CHECK(!cc_remember_has_password(r, "x00"));
    int kept = 0;
    for (int i = 0; i < 80; i++) {
        char name[16];
        snprintf(name, sizeof name, "x%02d", i);
        kept += cc_remember_has_password(r, name);
    }
    CHECK_INT(kept, 64 - 7); /* 历史里 7 个仍有密码（h03…h09），其余名额给最新的 x */
    char path[1200];
    snprintf(path, sizeof path, "%s", cc_remember_passwords_path(r));
    cc_remember_close(r);

    /* 加载时超过 64 个：先收历史里的账号，再按文件顺序收其余 */
    char *ctx = NULL, *blob = NULL;
    size_t cap = 200000, off = 0;
    char *content = malloc(cap);
    off += (size_t)snprintf(content + off, cap - off, "{\"environment_id\":\"api.example.com\",\"passwords\":{");
    for (int i = 0; i < 70; i++) {
        char name[16];
        snprintf(name, sizeof name, "y%02d", i);
        ctx = cc_remember_context("api.example.com", name);
        blob = cc_remember_protect("z", ctx);
        off += (size_t)snprintf(content + off, cap - off, "%s\"%s\":\"%s\"", i ? "," : "", name, blob);
        free(ctx);
        free(blob);
    }
    snprintf(content + off, cap - off, "},\"version\":1}");
    put_file(path, content);
    free(content);
    char apath[1200];
    snprintf(apath, sizeof apath, "%s" SEP "remembered-accounts-api.example.com.json", g_dir);
    put_file(apath, "{\"version\":1,\"environment_id\":\"api.example.com\",\"accounts\":[{\"username\":\"y69\",\"last_login_at\":1}]}");
    r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK(cc_remember_has_password(r, "y69")); /* 历史里的，排在文件末尾也保留 */
    CHECK(cc_remember_has_password(r, "y00"));
    CHECK(cc_remember_has_password(r, "y62"));
    CHECK(!cc_remember_has_password(r, "y63")); /* 63 个名额按文件顺序给 y00…y62 */
    char out[8];
    CHECK(cc_remember_get_password(r, "y69", out, sizeof out));
    cc_remember_close(r);
}

/* 内存不足时不能把好密码当坏数据删掉 */
void test_remember_nomem_keeps_password(void) {
    fresh();
    cc_remember *r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK_INT(cc_remember_save_password(r, "ana", "secreto1"), 0);
    int failed_at = 0;
    for (int k = 0; k < 8; k++) {
        char out[64];
        cc_remember_test_alloc_fault(k);
        bool ok = cc_remember_get_password(r, "ana", out, sizeof out);
        cc_remember_test_alloc_fault(-1);
        if (!ok) failed_at++;
        CHECK(cc_remember_has_password(r, "ana"));
        CHECK(cc_remember_get_password(r, "ana", out, sizeof out));
        CHECK_STR(out, "secreto1");
    }
    CHECK(failed_at >= 3); /* context、base64 输出、明文副本三处分配都注入到了 */
    /* 区分原因 */
    char *ctx = cc_remember_context("e", "a");
    char *blob = cc_remember_protect("s", ctx);
    char *res = NULL;
    cc_remember_test_alloc_fault(0);
    CHECK_INT(cc_remember_unprotect_ex(blob, ctx, &res), CC_ERR_NOMEM);
    cc_remember_test_alloc_fault(-1);
    CHECK_INT(cc_remember_unprotect_ex("plain1:%%%", ctx, &res), CC_ERR_FORMAT);
    CHECK_INT(cc_remember_unprotect_ex(blob, "otro", &res), CC_ERR_FORMAT);
    CHECK_INT(cc_remember_unprotect_ex(blob, ctx, &res), 0);
    CHECK_STR(res, "s");
    free(res);
    free(ctx);
    free(blob);
    cc_remember_close(r);
}

/* 多个线程同时写同一目标：都成功，最后的文件是某一次完整内容，不留临时文件，只给当前用户 */
typedef struct {
    const char *path;
    int id;
    int fails;
} writer_arg;

static void writer_main(void *p) {
    writer_arg *a = p;
    char buf[600];
    for (int j = 0; j < 100; j++) {
        int n = snprintf(buf, sizeof buf, "writer-%d-%03d:", a->id, j);
        memset(buf + n, 'a' + a->id, sizeof buf - (size_t)n - 1);
        buf[sizeof buf - 1] = 0;
        if (cc_file_write_atomic_private(a->path, buf, strlen(buf)) != 0) a->fails++;
    }
}

void test_private_write_concurrent(void) {
    fresh();
    char path[1200];
    snprintf(path, sizeof path, "%s" SEP "shared.json", g_dir);
    enum { NW = 4 };
    cc_thread th[NW];
    writer_arg args[NW];
    for (int i = 0; i < NW; i++) {
        args[i].path = path;
        args[i].id = i;
        args[i].fails = 0;
        CHECK_INT(cc_thread_start(&th[i], writer_main, &args[i]), 0);
    }
    for (int i = 0; i < NW; i++) cc_thread_join(&th[i]);
    for (int i = 0; i < NW; i++) CHECK_INT(args[i].fails, 0);
    char *raw = get_file(path);
    CHECK(raw != NULL);
    if (raw) {
        int id = -1, j = -1;
        CHECK(sscanf(raw, "writer-%d-%d:", &id, &j) == 2);
        CHECK_INT(strlen(raw), 599);
        size_t start = (size_t)(strchr(raw, ':') - raw) + 1;
        bool same = true;
        for (size_t k = start; k < strlen(raw); k++)
            if (raw[k] != 'a' + id) same = false;
        CHECK(same);
    }
    free(raw);
    CHECK_INT(tmp_count("shared.json"), 0);
    CHECK(owner_only(path, true));
}

/* ---------------------------------------------------------------- 第二轮复核补充 */

/* 写盘保留加入顺序：重启后满 64 时淘汰的仍是最早加入的非历史项（名字的字母序与加入顺序相反） */
void test_remember_order_persists(void) {
    fresh();
    cc_remember *r = cc_remember_open(g_dir, "https://api.example.com");
    for (int i = 63; i >= 0; i--) {
        char name[16];
        snprintf(name, sizeof name, "k%02d", i);
        CHECK_INT(cc_remember_save_password(r, name, "p"), 0);
    }
    cc_remember_close(r);
    r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK_INT(cc_remember_save_password(r, "nuevo", "p"), 0);
    CHECK(!cc_remember_has_password(r, "k63")); /* 最早加入 */
    CHECK(cc_remember_has_password(r, "k00"));  /* 字母序最前，但最后加入 */
    CHECK(cc_remember_has_password(r, "nuevo"));
    cc_remember_close(r);
    r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK_INT(cc_remember_save_password(r, "otro", "p"), 0);
    CHECK(!cc_remember_has_password(r, "k62"));
    CHECK(cc_remember_has_password(r, "nuevo") && cc_remember_has_password(r, "k00"));
    cc_remember_close(r);
}

/* 加载时历史超过 10 个：截掉的最旧账号连同其密码删除，并写回两份文件 */
void test_remember_load_truncates_history(void) {
    fresh();
    cc_remember *r = cc_remember_open(g_dir, "https://api.example.com");
    char apath[1200], ppath[1200];
    snprintf(apath, sizeof apath, "%s", cc_remember_accounts_path(r));
    snprintf(ppath, sizeof ppath, "%s", cc_remember_passwords_path(r));
    for (int i = 0; i < 12; i++) {
        char name[16];
        snprintf(name, sizeof name, "h%02d", i);
        CHECK_INT(cc_remember_save_password(r, name, "p"), 0);
    }
    cc_remember_close(r);
    char content[4096];
    size_t off = (size_t)snprintf(content, sizeof content, "{\"version\":1,\"environment_id\":\"api.example.com\",\"accounts\":[");
    for (int i = 0; i < 12; i++)
        off += (size_t)snprintf(content + off, sizeof content - off, "%s{\"username\":\"h%02d\",\"last_login_at\":%d}", i ? "," : "",
                                i, 100 + i);
    snprintf(content + off, sizeof content - off, "]}");
    put_file(apath, content);
    r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK_INT(cc_remember_accounts(r, NULL, 0), CC_REMEMBERED_MAX);
    CHECK(!cc_remember_has_password(r, "h00") && !cc_remember_has_password(r, "h01"));
    CHECK(cc_remember_has_password(r, "h02") && cc_remember_has_password(r, "h11"));
    cc_remember_close(r);
    char *raw = get_file(ppath);
    CHECK(raw && strstr(raw, "\"h00\"") == NULL && strstr(raw, "\"h01\"") == NULL && strstr(raw, "\"h02\"") != NULL);
    free(raw);
    raw = get_file(apath);
    CHECK(raw && strstr(raw, "\"h00\"") == NULL && strstr(raw, "\"h11\"") != NULL);
    free(raw);
}

/* 加载阶段内存不足：之后拒绝写盘（CC_ERR_NOMEM），文件保持原样；没注入到的情况下数据完整 */
void test_remember_load_nomem(void) {
    fresh();
    cc_remember *r = cc_remember_open(g_dir, "https://api.example.com");
    char apath[1200], ppath[1200];
    snprintf(apath, sizeof apath, "%s", cc_remember_accounts_path(r));
    snprintf(ppath, sizeof ppath, "%s", cc_remember_passwords_path(r));
    CHECK_INT(cc_remember_set_pref(r, true), 0);
    for (int i = 0; i < 5; i++) {
        char name[16];
        snprintf(name, sizeof name, "u%d", i);
        CHECK_INT(cc_remember_record(r, name, NULL, NULL, 100 + i), 0);
        CHECK_INT(cc_remember_save_password(r, name, "clave"), 0);
    }
    cc_remember_close(r);
    char *pw0 = get_file(ppath), *ac0 = get_file(apath);
    int refused = 0, full = 0;
    for (int k = 0; k < 40; k++) {
        cc_remember_test_alloc_fault(k);
        r = cc_remember_open(g_dir, "https://api.example.com");
        cc_remember_test_alloc_fault(-1);
        if (!r) continue; /* 打开本身的分配失败 */
        int rc = cc_remember_save_password(r, "nuevo", "x");
        int rc2 = cc_remember_record(r, "nuevo", NULL, NULL, 999);
        if (rc == CC_ERR_NOMEM) {
            refused++;
            CHECK_INT(rc2, CC_ERR_NOMEM);
            char *pw1 = get_file(ppath), *ac1 = get_file(apath);
            CHECK(pw1 && pw0 && strcmp(pw1, pw0) == 0); /* 没被残缺的集合覆盖 */
            CHECK(ac1 && ac0 && strcmp(ac1, ac0) == 0);
            free(pw1);
            free(ac1);
        } else {
            full++;
            CHECK_INT(rc, 0);
            CHECK_INT(cc_remember_pref(r), 1);
            CHECK_INT(cc_remember_accounts(r, NULL, 0), 6);
            for (int i = 0; i < 5; i++) {
                char name[16], out[16];
                snprintf(name, sizeof name, "u%d", i);
                CHECK(cc_remember_get_password(r, name, out, sizeof out));
            }
            /* 恢复原文件，下一轮从同一状态开始 */
            put_file(ppath, pw0);
            put_file(apath, ac0);
        }
        cc_remember_close(r);
    }
    printf("  加载注入：拒绝写盘 %d 次，完整加载 %d 次\n", refused, full);
    CHECK(refused >= 6); /* 两次读文件、两次解析、历史缓冲、密码条目复制 */
    CHECK(full >= 1);
    free(pw0);
    free(ac0);
}

/* 两份文件只写成一份（第二次写盘失败）时不留孤立密码：密码文件先写，账号文件后写。
 * 依次覆盖打开时截断历史、record 挤出最旧账号、forget 三条路径 */
void test_remember_partial_write_no_orphan(void) {
    fresh();
    cc_remember *r = cc_remember_open(g_dir, "https://api.example.com");
    char apath[1200], ppath[1200];
    snprintf(apath, sizeof apath, "%s", cc_remember_accounts_path(r));
    snprintf(ppath, sizeof ppath, "%s", cc_remember_passwords_path(r));
    for (int i = 0; i < 12; i++) {
        char name[16];
        snprintf(name, sizeof name, "h%02d", i);
        CHECK_INT(cc_remember_save_password(r, name, "p"), 0);
    }
    cc_remember_close(r);
    char content[4096];
    size_t off = (size_t)snprintf(content, sizeof content, "{\"version\":1,\"environment_id\":\"api.example.com\",\"accounts\":[");
    for (int i = 0; i < 12; i++)
        off += (size_t)snprintf(content + off, sizeof content - off, "%s{\"username\":\"h%02d\",\"last_login_at\":%d}", i ? "," : "",
                                i, 100 + i);
    snprintf(content + off, sizeof content - off, "]}");
    put_file(apath, content);

    /* 1) 打开时截断：第一次写（密码）成功、第二次写（账号）失败 */
    cc_fileio_test_faults(-1, 1, -1);
    r = cc_remember_open(g_dir, "https://api.example.com");
    cc_fileio_test_faults(-1, -1, -1);
    CHECK(r != NULL);
    cc_remember_close(r);
    char *raw = get_file(ppath);
    CHECK(raw && strstr(raw, "\"h00\"") == NULL && strstr(raw, "\"h01\"") == NULL);
    free(raw);
    /* 账号文件没写成：下次打开再截断一次，结果一致 */
    r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK_INT(cc_remember_accounts(r, NULL, 0), CC_REMEMBERED_MAX);
    CHECK(!cc_remember_has_password(r, "h00") && cc_remember_has_password(r, "h02"));
    cc_remember_close(r);
    raw = get_file(apath);
    CHECK(raw && strstr(raw, "\"h00\"") == NULL && strstr(raw, "\"h01\"") == NULL);
    free(raw);

    /* 2) record 挤出最旧的 h02：密码写成、账号写失败，返回错误，密码文件里已没有 h02 */
    r = cc_remember_open(g_dir, "https://api.example.com");
    cc_fileio_test_faults(-1, 1, -1);
    CHECK(cc_remember_record(r, "nuevo", NULL, NULL, 999) != 0);
    cc_fileio_test_faults(-1, -1, -1);
    cc_remember_close(r);
    raw = get_file(ppath);
    CHECK(raw && strstr(raw, "\"h02\"") == NULL && strstr(raw, "\"h03\"") != NULL);
    free(raw);

    /* 3) forget：密码写成、账号写失败，返回错误，密码文件里已没有 h05 */
    r = cc_remember_open(g_dir, "https://api.example.com");
    cc_fileio_test_faults(-1, 1, -1);
    CHECK(cc_remember_forget(r, "h05") != 0);
    cc_fileio_test_faults(-1, -1, -1);
    cc_remember_close(r);
    raw = get_file(ppath);
    CHECK(raw && strstr(raw, "\"h05\"") == NULL && strstr(raw, "\"h06\"") != NULL);
    free(raw);
}

/* 反方向：密码文件写失败后（内存已删、磁盘还在），重试或后续不涉及密码的写账号操作必须先补写密码文件，
 * 不能让账号离开历史而密码留在磁盘上。覆盖 forget 重试、record 挤出后再 record、打开截断后再 record */
void test_remember_pw_fail_then_retry(void) {
    /* forget：第一次密码写失败，重试成功后磁盘上不能还有密码 */
    fresh();
    cc_remember *r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK_INT(cc_remember_record(r, "alice", NULL, NULL, 100), 0);
    CHECK_INT(cc_remember_save_password(r, "alice", "clave"), 0);
    cc_fileio_test_faults(-1, 0, -1);
    CHECK(cc_remember_forget(r, "alice") != 0);
    cc_fileio_test_faults(-1, -1, -1);
    CHECK_INT(cc_remember_forget(r, "alice"), 0);
    cc_remember_close(r);
    r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK_INT(cc_remember_accounts(r, NULL, 0), 0);
    CHECK(!cc_remember_has_password(r, "alice"));
    cc_remember_close(r);

    /* record 挤出 u00 时密码写失败；下一次（不挤出任何账号的）record 成功后，u00 不能留下孤立密码 */
    fresh();
    r = cc_remember_open(g_dir, "https://api.example.com");
    for (int i = 0; i < CC_REMEMBERED_MAX; i++) {
        char name[16];
        snprintf(name, sizeof name, "u%02d", i);
        CHECK_INT(cc_remember_record(r, name, NULL, NULL, 100 + i), 0);
        CHECK_INT(cc_remember_save_password(r, name, "p"), 0);
    }
    cc_fileio_test_faults(-1, 0, -1);
    CHECK(cc_remember_record(r, "nuevo", NULL, NULL, 999) != 0);
    cc_fileio_test_faults(-1, -1, -1);
    CHECK_INT(cc_remember_record(r, "u05", NULL, NULL, 1000), 0);
    cc_remember_close(r);
    r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK(!cc_remember_has_password(r, "u00"));
    CHECK(cc_remember_has_password(r, "u05"));
    cc_remember_close(r);

    /* 打开时截断：密码写失败；之后一次不挤出账号的 record 成功，被截掉的 h00/h01 不能留下孤立密码 */
    fresh();
    r = cc_remember_open(g_dir, "https://api.example.com");
    char apath[1200];
    snprintf(apath, sizeof apath, "%s", cc_remember_accounts_path(r));
    for (int i = 0; i < 12; i++) {
        char name[16];
        snprintf(name, sizeof name, "h%02d", i);
        CHECK_INT(cc_remember_save_password(r, name, "p"), 0);
    }
    cc_remember_close(r);
    char content[4096];
    size_t off = (size_t)snprintf(content, sizeof content, "{\"version\":1,\"environment_id\":\"api.example.com\",\"accounts\":[");
    for (int i = 0; i < 12; i++)
        off += (size_t)snprintf(content + off, sizeof content - off, "%s{\"username\":\"h%02d\",\"last_login_at\":%d}", i ? "," : "",
                                i, 100 + i);
    snprintf(content + off, sizeof content - off, "]}");
    put_file(apath, content);
    cc_fileio_test_faults(-1, 0, -1);
    r = cc_remember_open(g_dir, "https://api.example.com");
    cc_fileio_test_faults(-1, -1, -1);
    CHECK(r != NULL);
    CHECK_INT(cc_remember_record(r, "h11", NULL, NULL, 2000), 0);
    cc_remember_close(r);
    r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK(!cc_remember_has_password(r, "h00") && !cc_remember_has_password(r, "h01"));
    CHECK(cc_remember_has_password(r, "h11"));
    cc_remember_close(r);
}

/* 写盘持续失败时重试同一操作必须如实返回失败；恢复后重试真正落盘 */
void test_remember_retry_reports_truth(void) {
    /* clear_password */
    fresh();
    cc_remember *r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK_INT(cc_remember_record(r, "alice", NULL, NULL, 100), 0);
    CHECK_INT(cc_remember_save_password(r, "alice", "clave"), 0);
    cc_fileio_test_faults(-1, 0, -1);
    CHECK(cc_remember_clear_password(r, "alice") != 0);
    CHECK(cc_remember_clear_password(r, "alice") != 0); /* 仍写不了：不能谎报成功 */
    cc_fileio_test_faults(-1, -1, -1);
    CHECK_INT(cc_remember_clear_password(r, "alice"), 0);
    cc_remember_close(r);
    r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK(!cc_remember_has_password(r, "alice"));
    CHECK_INT(cc_remember_accounts(r, NULL, 0), 1);
    CHECK_INT(cc_remember_save_password(r, "alice", "clave"), 0);

    /* forget：连续三次失败都报错，恢复后一次成功并真正删掉账号与密码 */
    cc_fileio_test_faults(-1, 0, -1);
    CHECK(cc_remember_forget(r, "alice") != 0);
    CHECK(cc_remember_forget(r, "alice") != 0);
    CHECK(cc_remember_forget(r, "alice") != 0);
    cc_fileio_test_faults(-1, -1, -1);
    CHECK_INT(cc_remember_forget(r, "alice"), 0);
    cc_remember_close(r);
    r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK_INT(cc_remember_accounts(r, NULL, 0), 0);
    CHECK(!cc_remember_has_password(r, "alice"));

    /* forget：密码写成、账号写失败；重试必须补写账号文件 */
    CHECK_INT(cc_remember_record(r, "bob", NULL, NULL, 200), 0);
    CHECK_INT(cc_remember_save_password(r, "bob", "x"), 0);
    cc_fileio_test_faults(-1, 1, -1);
    CHECK(cc_remember_forget(r, "bob") != 0);
    cc_fileio_test_faults(-1, -1, -1);
    CHECK_INT(cc_remember_forget(r, "bob"), 0);
    cc_remember_close(r);
    r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK_INT(cc_remember_accounts(r, NULL, 0), 0);

    /* set_pref：失败后重试仍失败要报错，恢复后落盘 */
    CHECK_INT(cc_remember_set_pref(r, true), 0);
    cc_fileio_test_faults(-1, 0, -1);
    CHECK(cc_remember_set_pref(r, false) != 0);
    CHECK(cc_remember_set_pref(r, false) != 0);
    cc_fileio_test_faults(-1, -1, -1);
    CHECK_INT(cc_remember_set_pref(r, false), 0);
    cc_remember_close(r);
    r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK_INT(cc_remember_pref(r), 0);
    cc_remember_close(r);
}

#ifndef _WIN32
#include <sys/stat.h>
/* 文件存在却读不了：不能当作没记住而用空集合覆盖，也不能让另一份文件留下孤立项（POSIX 用 chmod 000 模拟） */
void test_remember_unreadable_no_overwrite(void) {
    if (geteuid() == 0) return; /* root 无视权限位 */
    fresh();
    cc_remember *r = cc_remember_open(g_dir, "https://api.example.com");
    char apath[1200], ppath[1200];
    snprintf(apath, sizeof apath, "%s", cc_remember_accounts_path(r));
    snprintf(ppath, sizeof ppath, "%s", cc_remember_passwords_path(r));
    for (int i = 0; i < 3; i++) {
        char name[16];
        snprintf(name, sizeof name, "u%02d", i);
        CHECK_INT(cc_remember_record(r, name, NULL, NULL, 100 + i), 0);
        CHECK_INT(cc_remember_save_password(r, name, "p"), 0);
    }
    cc_remember_close(r);
    char *ac0 = get_file(apath), *pw0 = get_file(ppath);

    /* 账号文件读不了：record 返回 IO 错误，两份文件原样 */
    CHECK_INT(chmod(apath, 0), 0);
    r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK(r != NULL);
    CHECK_INT(cc_remember_record(r, "y", NULL, NULL, 999), CC_ERR_IO);
    /* 重试与其他操作也都如实报错，不能磁盘没变却返回 0 */
    CHECK_INT(cc_remember_forget(r, "y"), CC_ERR_IO);
    CHECK_INT(cc_remember_forget(r, "y"), CC_ERR_IO);
    CHECK_INT(cc_remember_clear_password(r, "u01"), CC_ERR_IO);
    CHECK_INT(cc_remember_clear_password(r, "u01"), CC_ERR_IO);
    CHECK_INT(cc_remember_set_pref(r, true), CC_ERR_IO);
    CHECK_INT(cc_remember_set_pref(r, true), CC_ERR_IO);
    cc_remember_close(r);
    CHECK_INT(chmod(apath, 0600), 0);

    /* 密码文件读不了：save_password 与 record 都返回 IO 错误，两份文件原样 */
    CHECK_INT(chmod(ppath, 0), 0);
    r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK(r != NULL);
    /* 打开后第一个操作就是“无事可做”的清除 / 忘记 / 设偏好（内存里密码集合为空）：也要报错，磁盘没变 */
    CHECK_INT(cc_remember_clear_password(r, "u00"), CC_ERR_IO);
    CHECK_INT(cc_remember_forget(r, "nadie"), CC_ERR_IO);
    CHECK_INT(cc_remember_set_pref(r, false), CC_ERR_IO);
    CHECK_INT(cc_remember_save_password(r, "z", "q"), CC_ERR_IO);
    CHECK_INT(cc_remember_record(r, "z", NULL, NULL, 999), CC_ERR_IO);
    cc_remember_close(r);
    CHECK_INT(chmod(ppath, 0600), 0);

    /* 数据目录打开时无法搜索（stat 报 EACCES，判断不了文件在不在）：同样不能当作没记住 */
    char ddir[1200];
    snprintf(ddir, sizeof ddir, "%s", apath);
    char *sl = strrchr(ddir, '/');
    CHECK(sl != NULL);
    if (sl) *sl = 0;
    CHECK_INT(chmod(ddir, 0), 0);
    r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK_INT(chmod(ddir, 0700), 0);
    if (r) {
        CHECK_INT(cc_remember_record(r, "w", NULL, NULL, 999), CC_ERR_IO);
        cc_remember_close(r);
    }
    char *ac1 = get_file(apath), *pw1 = get_file(ppath);
    CHECK(ac0 && ac1 && strcmp(ac0, ac1) == 0);
    CHECK(pw0 && pw1 && strcmp(pw0, pw1) == 0);
    free(ac0); free(ac1); free(pw0); free(pw1);
    /* 恢复可读后照常 */
    r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK_INT(cc_remember_accounts(r, NULL, 0), 3);
    CHECK(cc_remember_has_password(r, "u00"));
    cc_remember_close(r);
}
#else
void test_remember_unreadable_no_overwrite(void) {}
#endif

#ifndef _WIN32
/* 账号文件是悬空符号链接：算“不存在”（同 Swift，改名替换掉链接），不能永远写不进 */
void test_remember_dangling_link(void) {
    fresh();
    cc_remember *r = cc_remember_open(g_dir, "https://api.example.com");
    char apath[1200];
    snprintf(apath, sizeof apath, "%s", cc_remember_accounts_path(r));
    cc_remember_close(r);
    char target[1300];
    snprintf(target, sizeof target, "%s.nowhere", apath);
    remove(apath);
    CHECK_INT(symlink(target, apath), 0);
    r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK_INT(cc_remember_record(r, "x", NULL, NULL, 1), 0);
    cc_remember_close(r);
    r = cc_remember_open(g_dir, "https://api.example.com");
    CHECK_INT(cc_remember_accounts(r, NULL, 0), 1);
    cc_remember_close(r);
}
#else
void test_remember_dangling_link(void) {}
#endif

/* record 挤出账号时密码写失败：之后任一写账号操作要补写历史（L3） */
void test_remember_record_fail_then_account_write(void) {
    fresh();
    cc_remember *r = cc_remember_open(g_dir, "https://api.example.com");
    for (int i = 0; i < CC_REMEMBERED_MAX; i++) {
        char name[16];
        snprintf(name, sizeof name, "u%02d", i);
        CHECK_INT(cc_remember_record(r, name, NULL, NULL, 100 + i), 0);
        CHECK_INT(cc_remember_save_password(r, name, "p"), 0);
    }
    cc_fileio_test_faults(-1, 0, -1);
    CHECK(cc_remember_record(r, "nuevo", NULL, NULL, 999) != 0);
    cc_fileio_test_faults(-1, -1, -1);
    CHECK_INT(cc_remember_forget(r, "nobody"), 0);
    cc_remember_close(r);
    r = cc_remember_open(g_dir, "https://api.example.com");
    cc_remembered_account list[CC_REMEMBERED_MAX];
    CHECK_INT(cc_remember_accounts(r, list, CC_REMEMBERED_MAX), CC_REMEMBERED_MAX);
    CHECK(strcmp(list[0].username, "nuevo") == 0);
    CHECK(!cc_remember_has_password(r, "u00"));
    cc_remember_close(r);
}
