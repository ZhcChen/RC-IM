/* 日志（022 T085）：脱敏（逐条期望 + 反向核对：机密不得出现、ID 不得被误伤）、单行化、按大小与日期轮转、
 * 保留天数与总量清理、多线程写入、诊断包 zip（自带最小解析器逐条校验 CRC 与内容）。
 * 测试目录在可执行文件旁的 log-test/，每个用例开始前清空；时钟通过 cc_log_set_clock 注入。 */
#include <stdint.h>
#include <stdlib.h>
#include <time.h>

#include "../include/chatly_core.h"
#include "../src/crypto.h"
#include "../src/fileio.h"
#include "../src/log.h"
#include "../src/thread.h"
#include "test.h"

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

static char g_dir[1024];

static const char *fresh_dir(void) {
    cc_log_close();
    snprintf(g_dir, sizeof g_dir, "%s" SEP ".." SEP "log-test", t_fixtures_dir);
    cc_path_remove_tree(g_dir);
    CHECK_INT(cc_path_mkdirs(g_dir), 0);
    return g_dir;
}

/* ---- 注入时钟 ---- */
static time_t g_now;
static time_t fake_now(void) { return g_now; }

static void day_str(time_t t, char out[9]) {
    struct tm tm;
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    strftime(out, 9, "%Y%m%d", &tm);
}

/* ---- 目录统计 ---- */
typedef struct {
    int files;
    uint64_t total;
    char names[64][40];
    uint64_t sizes[64];
} dirstat;

static int stat_fn(void *user, const char *name, uint64_t size, bool is_dir) {
    dirstat *d = (dirstat *)user;
    if (is_dir || strncmp(name, "chatly-", 7) != 0) return 0;
    if (d->files < 64) {
        snprintf(d->names[d->files], 40, "%s", name);
        d->sizes[d->files] = size;
    }
    d->files++;
    d->total += size;
    return 0;
}

static dirstat scan(void) {
    dirstat d;
    memset(&d, 0, sizeof d);
    cc_dir_list(g_dir, stat_fn, &d);
    return d;
}

/* 日志打开期间取准确大小：Windows 目录项里正在写的文件大小要等句柄关闭才更新（2026-12-06 Windows CI 实测），
 * 所以先关闭、扫描、再打开；重新打开会接续最后一个未满的段，和不关闭时的行为一致。 */
static dirstat scan_live(void) {
    cc_log_close();
    dirstat d = scan();
    CHECK_INT(cc_log_open(g_dir), 0);
    return d;
}

static uint64_t size_of(const dirstat *d, const char *name) {
    for (int i = 0; i < d->files && i < 64; i++)
        if (strcmp(d->names[i], name) == 0) return d->sizes[i];
    return UINT64_MAX;
}

/* ================================================================ 脱敏 */

static void expect_redact(const char *in, const char *want) {
    char *out = cc_log_redact(in);
    CHECK(out != NULL);
    if (out && strcmp(out, want) != 0) fprintf(stderr, "    输入：%s\n    得到：%s\n    期望：%s\n", in, out, want);
    CHECK_STR(out, want);
    free(out);
}

/* 长串脱敏耗时上限：要求线性复杂度；sanitizer 构建慢 5–10 倍，放宽上限，避免把计时抖动当失败 */
#if defined(__has_feature)
#if __has_feature(thread_sanitizer) || __has_feature(address_sanitizer)
#define REDACT_SLOW_BUILD 1
#endif
#endif
#if defined(__SANITIZE_THREAD__) || defined(__SANITIZE_ADDRESS__)
#define REDACT_SLOW_BUILD 1
#endif
#ifdef REDACT_SLOW_BUILD
#define REDACT_LIMIT_MS 8000
#else
#define REDACT_LIMIT_MS 1000
#endif

void test_log_redact(void) {
    /* JSON 键值（字符串、数字、转义引号、大小写、空白） */
    expect_redact("{\"password\":\"hunter2\",\"id\":42}", "{\"password\":\"***\",\"id\":42}");
    expect_redact("{\"Access_Token\" : \"abc.def\"}", "{\"Access_Token\" : \"***\"}");
    expect_redact("{\"text\":\"he said \\\"hi\\\" ok\",\"seq\":7}", "{\"text\":\"***\",\"seq\":7}");
    expect_redact("{\"phone\":13800138000,\"x\":1}", "{\"phone\":***,\"x\":1}");
    expect_redact("{\"content\":{\"text\":\"secret\",\"kind\":1}}", "{\"content\":***}"); /* 敏感键的对象/数组值整体遮掉 */
    expect_redact("{\"content\":[\"secret msg\"],\"id\":3}", "{\"content\":***,\"id\":3}");
    expect_redact("{\"contents\":\"keep\",\"context\":\"keep\"}", "{\"contents\":\"keep\",\"context\":\"keep\"}");
    /* 嵌在字符串里的转义 JSON */
    expect_redact("raw=\"{\\\"password\\\":\\\"p@ss\\\",\\\"user\\\":\\\"bob\\\"}\"",
                  "raw=\"{\\\"password\\\":\\\"***\\\",\\\"user\\\":\\\"bob\\\"}\"");
    expect_redact("body=\"a b\\\" c\" next text='x y' z", "body=\"***\" next text='***' z");
    expect_redact("{\\\"text\\\":\\\"a \\\\\\\"quoted\\\\\\\" b\\\",\\\"n\\\":1}", "{\\\"text\\\":\\\"***\\\",\\\"n\\\":1}");
    /* 查询串与表单 */
    expect_redact("GET /ws?token=abc123&format=json", "GET /ws?token=***&format=json");
    expect_redact("login_code=998877 pwd=x1", "login_code=*** pwd=***");
    /* 头与 Bearer */
    expect_redact("Authorization: Bearer abc.def-ghi", "Authorization: ***");
    expect_redact("auth header bearer AbC_123/+= next", "auth header bearer *** next");
    /* JWT */
    expect_redact("jwt eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxIn0.c2lnX3BhcnQ-1 end", "jwt *** end");
    expect_redact("every eyJ.x word", "every eyJ.x word");
    /* 手机号 */
    expect_redact("call +86 138 0013 8000 now", "call *** now");
    expect_redact("intl +1234567 short +123456", "intl *** short +123456");
    expect_redact("cn 13800138000, tel-13912345678", "cn ***, tel-***");
    /* 不误伤：长 ID、10 位数、12 位数、1[0-2] 开头、词内数字 */
    expect_redact("msg 1730000000000123 conv 9876543210 n 138001380001 x 12000000000 uid13800138000",
                  "msg 1730000000000123 conv 9876543210 n 138001380001 x 12000000000 uid13800138000");
    expect_redact("token expired; text sent", "token expired; text sent");
    expect_redact("", "");
    CHECK(cc_log_redact(NULL) == NULL);

    /* ---- 独立复核（2026-12-06）列出的绕过写法，逐条回归 ---- */
    /* Bearer 在串尾：旧实现越过结尾的 0 继续读 */
    expect_redact("auth=Bearer abc", "auth=Bearer ***");
    expect_redact("x Bearer abcdef", "x Bearer ***");
    expect_redact("Bearer ", "Bearer ");
    expect_redact("Bearer  tok2 Bearer\ttok3", "Bearer  *** Bearer\t***");
    /* 键名变体：驼峰、连字符、后缀 */
    expect_redact("{\"accessToken\":\"S1\",\"refreshToken\":\"S2\",\"loginCode\":\"S3\",\"phoneNumber\":\"S4\"}",
                  "{\"accessToken\":\"***\",\"refreshToken\":\"***\",\"loginCode\":\"***\",\"phoneNumber\":\"***\"}");
    expect_redact("device_token=D1 api_key=K1 csrf_token=C1 client_secret=X1 x-auth-token=T1",
                  "device_token=*** api_key=*** csrf_token=*** client_secret=*** x-auth-token=***");
    expect_redact("Cookie: session=abc; theme=dark", "Cookie: ***");
    expect_redact("{\"plaintext\":\"hello secret msg\"}", "{\"plaintext\":\"***\"}");
    /* 验证码 code：4–8 位数字才脱敏，API 错误码与 HTTP 状态保留 */
    expect_redact("{\"phone\":\"x\",\"code\":\"123456\"}", "{\"phone\":\"***\",\"code\":\"***\"}");
    expect_redact("sms code=654321 ok", "sms code=*** ok");
    expect_redact("{\"code\":\"INVALID_TOKEN\",\"status\":401,\"code2\":1}", "{\"code\":\"INVALID_TOKEN\",\"status\":401,\"code2\":1}");
    expect_redact("{\"code\":401}", "{\"code\":401}");
    expect_redact("{\"code\":\"401\"} code=999 code=\"1234\"", "{\"code\":\"401\"} code=999 code=\"***\"");
    /* 分隔写法 */
    expect_redact("password:hunter2 next", "password:*** next");
    expect_redact("password = hunter2 next", "password = *** next");
    expect_redact("password= hunter2 next", "password= *** next");
    expect_redact("{'password': 'hunter2'}", "{'password': '***'}");
    expect_redact("Authorization:Basic dXNlcjpwYXNz", "Authorization:***");
    expect_redact("q=%22password%22%3A%22x1%22&n=1", "q=%22password%22%3A%22***%22&n=1");
    expect_redact("form password%3Dhunter2%26user%3Dbob", "form password%3D***%26user%3Dbob");
    expect_redact("{\\\"password\\\":\\\"hunter2\\\"}", "{\\\"password\\\":\\\"***\\\"}");
    /* 手机号写法 */
    expect_redact("a 138 0013 8000 b 138-0013-8000 c 8613800138000 d", "a *** b *** c *** d");
    /* 连写的 9 位数多是 ID 或大小，只在分组写法里认作西班牙手机 */
    expect_redact("es 612 345 678 y 612 34 56 78 y 612345678 y +34 612345678", "es *** y *** y 612345678 y ***");
    expect_redact("uk +44 20 7946 0958 2024 12 end", "uk *** 2024 12 end"); /* + 号码最多 15 位 */
    /* 不误伤：IP、日期时间、小数、版本、路径里的数字、UUID、HTTP 状态 */
    expect_redact("ip 192.0.2.1 at 2026-01-01 12:00:00.123 pi 3.14159265358 v2.5.4 /v1/rooms/5512345678901234 "
                  "id 550e8400-e29b-41d4-a716-446655440000 -> 200",
                  "ip 192.0.2.1 at 2026-01-01 12:00:00.123 pi 3.14159265358 v2.5.4 /v1/rooms/5512345678901234 "
                  "id 550e8400-e29b-41d4-a716-446655440000 -> 200");

    /* ---- 第二轮复核（2026-12-06）的绕过与误伤 ---- */
    /* _ 开头的键、方括号下标、超长键名 */
    expect_redact("{\"_token\":\"S3CRET1\"} _csrf_token=S2", "{\"_token\":\"***\"} _csrf_token=***");
    expect_redact("user[password]=S3CRET3&user%5Bpassword%5D=S3CRET4&a[b][token]=S5&list[0]=keep",
                  "user[password]=***&user%5Bpassword%5D=***&a[b][token]=***&list[0]=keep");
    expect_redact("com_example_service_authentication_refresh_token=S3CRET9 x",
                  "com_example_service_authentication_refresh_token=*** x");
    /* 不带引号的值不在 ; " \ 处提前结束 */
    expect_redact("password=p@ss;w0rdTAIL next", "password=*** next");
    expect_redact("password=ab\"cd next", "password=*** next");
    expect_redact("password=\\S3CRET5 next", "password=*** next");
    expect_redact("{\"url\":\"https://x/?token=abc\",\"n\":1}", "{\"url\":\"https://x/?token=***\",\"n\":1}");
    expect_redact("{\"phone\":13800138000,\"x\":1}", "{\"phone\":***,\"x\":1}");
    /* 新增的敏感键 */
    expect_redact("privateKey=A secretKey=B session_key=C sign=D signature=E credentials=F password_hash=G pin=H "
                  "password2=I",
                  "privateKey=*** secretKey=*** session_key=*** sign=*** signature=*** credentials=*** password_hash=*** "
                  "pin=*** password2=***");
    /* 编码、冒号、斜杠后的手机号 */
    expect_redact("call%2013800138000 to=%2B8613800138000 手机:13800138000 user:13800138000 /users/13800138000/profile",
                  "call%20*** to=%2B*** 手机:*** user:*** /users/***/profile");
    /* 全角冒号、单引号里的括号 */
    expect_redact("password\xef\xbc\x9ax1 next", "password\xef\xbc\x9a*** next");
    expect_redact("password={'x':'}', 'real':'S3CRET16'} after", "password=*** after");
    /* 误伤收窄：普通数字分组与 9 位连写不再遮 */
    expect_redact("sizes 1024 2048 4096 res 1920 1080 60 ids 12345 67890 elapsed 700000000 at 2026-12-06 12 retries",
                  "sizes 1024 2048 4096 res 1920 1080 60 ids 12345 67890 elapsed 700000000 at 2026-12-06 12 retries");
    expect_redact("first pass: 12 items", "first pass: 12 items");
    /* 长串不能是平方级（修复前 64 KB 的 a-a-a… 要 1.1 秒、800 KB 估计数分钟）：每种 512 KB 都应远小于 1 秒 */
    {
        static const char *units[] = { "a-", "eyJ-", "1 ", "12-", "a[a]", "a%5Ba%5D", "\\", "password=a\"", "_a", "://a:b/" };
        size_t n = 512 * 1024;
        char *big = malloc(n + 1);
        for (size_t u = 0; big && u < sizeof units / sizeof *units; u++) {
            size_t ul = strlen(units[u]), i = 0;
            for (; i + ul <= n; i += ul) memcpy(big + i, units[u], ul);
            big[i] = 0;
            uint64_t t0 = cc_now_ms();
            char *r = cc_log_redact(big);
            uint64_t ms = cc_now_ms() - t0;
            CHECK(r != NULL);
            if (ms >= REDACT_LIMIT_MS) printf("  脱敏 \"%s\"×%zu 用时 %llu ms\n", units[u], n / ul, (unsigned long long)ms);
            CHECK(ms < REDACT_LIMIT_MS);
            free(r);
        }
        /* 不带引号的值里一长串反斜杠（逐个位置找引号会是平方级） */
        size_t bn = 256 * 1024;
        char *bs = malloc(bn + 16);
        if (bs) {
            memcpy(bs, "password=", 9);
            memset(bs + 9, '\\', bn);
            bs[9 + bn] = 0;
            uint64_t t0 = cc_now_ms();
            char *r = cc_log_redact(bs);
            uint64_t ms = cc_now_ms() - t0;
            CHECK(r && strcmp(r, "password=***") == 0);
            if (ms >= 1000) printf("  脱敏 password=\\×%zu 用时 %llu ms\n", bn, (unsigned long long)ms);
            CHECK(ms < 1000);
            free(r);
            free(bs);
        }
    }
    /* code 后面紧跟字母或下划线时不是验证码（十六进制 ID 等） */
    expect_redact("code=123456abc code=1234_x code=1234.", "code=123456abc code=1234_x code=***.");
    /* ---- 第四轮复核（2026-12-06） ---- */
    /* 号码后面跟着别的数字 */
    expect_redact("call 13800138000 1 times", "call *** 1 times");
    expect_redact("user 13800138000 2026-12-06 login", "user *** 2026-12-06 login");
    expect_redact("sms to 13800138000 200 OK", "sms to *** 200 OK");
    expect_redact("to 13800138000 13900139000", "to *** ***");
    expect_redact("13800138000-2.jpg", "***-2.jpg");
    expect_redact("phone 138 0013 8000 1", "phone *** 1");
    expect_redact("from 612 345 678 10 times", "from *** 10 times");
    expect_redact("time 10:13800138000", "time 10:***");
    /* + 号码最多 15 位；紧挨 : 或 / 也认 */
    expect_redact("x +34 612 34 56 78 612 345 678 end", "x *** 345 678 end");
    expect_redact("sip:+34612345678 /+34 612 345 678/", "sip:*** /***/");
    /* 数字开头的键、=>、长键名中间的敏感词、URL 密码、带引号的 Bearer */
    expect_redact("2fa_secret=JBSWY3DPEHPK3PXP 1password_token=abc", "2fa_secret=*** 1password_token=***");
    expect_redact("'password' => 'hunter2', :token => abc", "'password' => '***', :token => ***");
    expect_redact("client_secret_value_encoded_base64_for_service_account=SUPERSECRET",
                  "client_secret_value_encoded_base64_for_service_account=***");
    expect_redact("secretkeyforthelegacymigrationaccountxyzw=abc", "secretkeyforthelegacymigrationaccountxyzw=***");
    expect_redact("GET https://alice:S3cretPw@example.com/x and http://host:8080/p",
                  "GET https://alice:***@example.com/x and http://host:8080/p");
    expect_redact("Authorization header Bearer \"abc.def\" end", "Authorization header Bearer \"***\" end");
    /* 第五轮复核：带 + 的号码后面紧跟分机号或流水号（超过 15 位）整串遮掉；不带 + 的长数字仍是 ID */
    expect_redact("call +8613800138000123456 ok", "call *** ok");
    expect_redact("id 8613800138000123456 ok", "id 8613800138000123456 ok");
    /* URL userinfo：令牌放在用户名位置、密码里有未编码的 / ? # @、端口后路径里有 @ */
    expect_redact("git https://ghp_abcdefghijklmnop1234567890@github.com/x.git",
                  "git https://***@github.com/x.git");
    expect_redact("u https://user:pa/ss@host/x", "u https://user:***@host/x");
    expect_redact("u https://user:p@ss@host/x", "u https://user:***@host/x");
    expect_redact("u https://user:a?b#c@host/x", "u https://user:***@host/x");
    expect_redact("p http://host:8080/a@b/c q https://example.com/users/@me", "p http://host:8080/a@b/c q https://example.com/users/@me");
    expect_redact("p http://host:/a@b", "p http://host:***@b");
    /* 第六轮：IPv6 主机的 URL 不误伤；带 + 的号码在第二组溢出时也整串遮掉 */
    expect_redact("v6 http://[::1]/api?ref=a@b.com x", "v6 http://[::1]/api?ref=a@b.com x");
    expect_redact("v6 http://[::1]:8080/login?u=x@y", "v6 http://[::1]:8080/login?u=x@y");
    expect_redact("tel +86 13800138000999 end", "tel *** end");
    expect_redact("tel +34 612345678901234 end", "tel *** end");
    /* 时间、端口旁的分组号码不认 */
    expect_redact("at 12:30 port :8080 t 10:612 345 678", "at 12:30 port :8080 t 10:612 345 678");

    /* 反向核对：一组真实形态的日志，机密一个都不能留下，ID 一个都不能少 */
    static const char *lines[] = {
        "POST /api/v1/auth/login {\"phone\":\"+34 612 345 678\",\"password\":\"Sup3r-Secret!\"} -> 200",
        "resp {\"access_token\":\"eyJhbGciOiJFUzI1NiJ9.eyJ1aWQiOjQyfQ.QkFTRTY0U0lH\",\"refresh_token\":\"rt_9f8e7d6c\","
        "\"user_id\":7340012345678901}",
        "ws send {\"type\":\"message.send\",\"conversation_id\":5512345678901234,\"client_msg_id\":\"c-77aa\","
        "\"content\":{\"text\":\"mi pin es 4321\"}}",
        "headers: Authorization: Bearer opaque-Token_0001",
        "change {\"old_password\":\"OldPw1\",\"new_password\":\"NewPw2\",\"caption\":\"foto playa\"}",
        "raw payload=\"{\\\"secret\\\":\\\"shh-42\\\",\\\"message_id\\\":8800000000000001}\"",
        "contact 13912345678 and +52 55 1234 5678 then seq 1012",
    };
    static const char *secrets[] = {
        "612 345 678", "Sup3r-Secret!", "eyJhbGciOiJFUzI1NiJ9", "QkFTRTY0U0lH", "rt_9f8e7d6c", "mi pin es 4321",
        "opaque-Token_0001", "OldPw1", "NewPw2", "foto playa", "shh-42", "13912345678", "55 1234 5678",
    };
    static const char *keep[] = {
        "/api/v1/auth/login", "-> 200", "7340012345678901", "5512345678901234", "c-77aa", "message.send",
        "8800000000000001", "seq 1012", "\"user_id\"", "\"client_msg_id\"",
    };
    size_t total = 0;
    char *all = NULL;
    for (size_t i = 0; i < sizeof lines / sizeof *lines; i++) {
        char *r = cc_log_redact(lines[i]);
        CHECK(r != NULL);
        if (!r) continue;
        size_t n = strlen(r);
        char *na = realloc(all, total + n + 2);
        if (na) {
            all = na;
            memcpy(all + total, r, n);
            all[total + n] = '\n';
            total += n + 1;
            all[total] = 0;
        }
        free(r);
    }
    if (all) {
        for (size_t i = 0; i < sizeof secrets / sizeof *secrets; i++) {
            if (strstr(all, secrets[i])) fprintf(stderr, "    机密残留：%s\n", secrets[i]);
            CHECK(strstr(all, secrets[i]) == NULL);
        }
        for (size_t i = 0; i < sizeof keep / sizeof *keep; i++) {
            if (!strstr(all, keep[i])) fprintf(stderr, "    被误伤：%s\n", keep[i]);
            CHECK(strstr(all, keep[i]) != NULL);
        }
    }
    free(all);
}

/* ================================================================ 写入与轮转 */

static char *read_file(const char *name, size_t *n) {
    char p[1100];
    snprintf(p, sizeof p, "%s" SEP "%s", g_dir, name);
    char *d = NULL;
    *n = 0;
    if (cc_file_read_all(p, 0, &d, n) != 0) return NULL;
    return d;
}

static void log_name(time_t t, int part, char out[40]) {
    char d[9];
    day_str(t, d);
    if (part) snprintf(out, 40, "chatly-%s-%d.log", d, part);
    else snprintf(out, 40, "chatly-%s.log", d);
}

void test_log_line_format(void) {
    fresh_dir();
    g_now = 1767268800; /* 2026-01-01 12:00 UTC */
    cc_log_set_clock(fake_now);
    cc_log_set_limits((uint64_t)10 << 20, 30, (uint64_t)200 << 20);
    CHECK_INT(cc_log_open(g_dir), 0);
    cc_log(CC_LOG_INFO, "net", "login %s ok\ninjected 2026-01-01 00:00:00.000 E fake: line\r", "{\"password\":\"x\"}");
    cc_log(CC_LOG_ERROR, NULL, "%d", 5);
    cc_log(CC_LOG_DEBUG, "", "%s", "");
    /* 超过栈缓冲的长消息 */
    char big[3000];
    memset(big, 'a', sizeof big - 1);
    big[sizeof big - 1] = 0;
    cc_log(CC_LOG_WARN, "big", "%s|end", big);
    char name[40];
    log_name(g_now, 0, name);
    size_t n = 0;
    cc_log_close(); /* Windows：关闭后才能从别处读 */
    char *d = read_file(name, &n);
    CHECK(d != NULL);
    if (d) {
        int lines = 0;
        for (size_t i = 0; i < n; i++) lines += d[i] == '\n';
        CHECK_INT(lines, 4); /* 正文里的换行被转义，不会伪造出新行 */
        CHECK(strstr(d, " I net: login {\"password\":\"***\"} ok\\ninjected 2026-01-01 00:00:00.000 E fake: line\\r\n") != NULL);
        CHECK(strstr(d, " E -: 5\n") != NULL);
        CHECK(strstr(d, " D -: \n") != NULL);
        CHECK(strstr(d, "aaaa|end\n") != NULL);
        CHECK(n > 3000);
        /* 时间戳形如 YYYY-MM-DD HH:MM:SS.mmm */
        CHECK(n > 24 && d[4] == '-' && d[7] == '-' && d[10] == ' ' && d[13] == ':' && d[16] == ':' && d[19] == '.' && d[23] == ' ');
        CHECK(memcmp(d, "2026-01-0", 9) == 0 || memcmp(d, "2025-12-3", 9) == 0 || memcmp(d, "2026-01-01", 10) == 0);
    }
    free(d);
    /* 未打开时写日志无害 */
    cc_log(CC_LOG_INFO, "x", "dropped");
    CHECK_INT(cc_log_open(NULL), CC_ERR_INVALID);
    CHECK_INT(cc_log_open(""), CC_ERR_INVALID);
    cc_log_set_clock(NULL);
}

void test_log_rotation(void) {
    fresh_dir();
    g_now = 1767268800;
    cc_log_set_clock(fake_now);
    const uint64_t max = 1000;
    cc_log_set_limits(max, 30, (uint64_t)200 << 20);
    CHECK_INT(cc_log_open(g_dir), 0);
    /* 每行固定长度：时间戳 23 + " I t: " 6 + 正文 40 + 换行 = 70 */
    const char *body = "0123456789012345678901234567890123456789";
    for (int i = 0; i < 40; i++) cc_log(CC_LOG_INFO, "t", "%s", body);
    const uint64_t line = 70;
    dirstat d = scan_live();
    CHECK_INT(d.files, 3); /* 40 行 2800 字节：15 行（1050）一个文件 → 15 + 15 + 10 */
    CHECK_INT(d.total, 40 * line);
    char n0[40], n1[40], n2[40], n3[40];
    log_name(g_now, 0, n0);
    log_name(g_now, 1, n1);
    log_name(g_now, 2, n2);
    log_name(g_now, 3, n3);
    /* 边界：达到上限才换文件，最多超出一行 */
    CHECK_INT(size_of(&d, n0), 15 * line);
    CHECK_INT(size_of(&d, n1), 15 * line);
    CHECK_INT(size_of(&d, n2), 10 * line);

    /* 重新打开：接着最后一个未满的文件写 */
    cc_log_close();
    CHECK_INT(cc_log_open(g_dir), 0);
    cc_log(CC_LOG_INFO, "t", "%s", body);
    d = scan_live();
    CHECK_INT(d.files, 3);
    CHECK_INT(size_of(&d, n2), 11 * line);
    /* 写满后再打开：从新的一段开始 */
    for (int i = 0; i < 4; i++) cc_log(CC_LOG_INFO, "t", "%s", body);
    cc_log_close();
    CHECK_INT(cc_log_open(g_dir), 0);
    cc_log(CC_LOG_INFO, "t", "%s", body);
    d = scan_live();
    CHECK_INT(size_of(&d, n2), 15 * line);
    CHECK_INT(size_of(&d, n3), line);

    /* 跨天：换到新日期的文件，从第 0 段开始 */
    g_now += 86400;
    cc_log(CC_LOG_INFO, "t", "%s", body);
    char m0[40];
    log_name(g_now, 0, m0);
    d = scan_live();
    CHECK_INT(size_of(&d, m0), line);
    CHECK_INT(d.files, 5);
    cc_log_close();
    cc_log_set_clock(NULL);
    cc_log_set_limits((uint64_t)10 << 20, 30, (uint64_t)200 << 20);
}

void test_log_retention(void) {
    fresh_dir();
    g_now = 1767268800;
    cc_log_set_clock(fake_now);
    cc_log_set_limits(100000, 3, (uint64_t)200 << 20);
    CHECK_INT(cc_log_open(g_dir), 0);
    /* 连续 6 天，每天一行；保留 3 天（今天、昨天、前天） */
    for (int day = 0; day < 6; day++) {
        cc_log(CC_LOG_INFO, "d", "day %d", day);
        if (day < 5) g_now += 86400;
    }
    dirstat d = scan();
    CHECK_INT(d.files, 3);
    for (int back = 0; back < 3; back++) {
        char nm[40];
        log_name(g_now - (time_t)back * 86400, 0, nm);
        CHECK(size_of(&d, nm) != UINT64_MAX);
    }
    char old[40];
    log_name(g_now - 3 * 86400, 0, old);
    CHECK(size_of(&d, old) == UINT64_MAX);
    /* 无关文件不动 */
    cc_log_close();
    char p[1100];
    snprintf(p, sizeof p, "%s" SEP "notes.txt", g_dir);
    CHECK_INT(cc_file_write_atomic(p, "x", 1), 0);
    snprintf(p, sizeof p, "%s" SEP "chatly-2001.log", g_dir);
    CHECK_INT(cc_file_write_atomic(p, "x", 1), 0);
    /* 打开时也清理：时间推进 10 天后打开，旧文件全部过期 */
    g_now += 10 * 86400;
    CHECK_INT(cc_log_open(g_dir), 0);
    d = scan();
    CHECK_INT(d.files, 1); /* 只剩名字不合格式、不归日志管的 chatly-2001.log */
    snprintf(p, sizeof p, "%s" SEP "notes.txt", g_dir);
    CHECK(cc_path_exists(p));
    cc_log_close();

    /* 时钟往回拨过午夜（往西跨时区、NTP 校正）：之前“今天”的文件比新的今天晚一天，保留且仍可导出；
     * 比今天晚 3 天以上的才当作时钟调快留下的文件删掉 */
    fresh_dir();
    g_now = 1767268800;
    CHECK_INT(cc_log_open(g_dir), 0);
    cc_log(CC_LOG_INFO, "d", "before rewind");
    char later[40], ahead[40], back1[40];
    log_name(g_now, 0, later);
    log_name(g_now + 3 * 86400, 0, ahead);
    cc_log_close();
    snprintf(p, sizeof p, "%s" SEP "%s", g_dir, ahead);
    CHECK_INT(cc_file_write_atomic(p, "x\n", 2), 0);
    g_now -= 86400;
    CHECK_INT(cc_log_open(g_dir), 0);
    cc_log(CC_LOG_INFO, "d", "after rewind");
    log_name(g_now, 0, back1);
    d = scan_live();
    CHECK(size_of(&d, later) != UINT64_MAX);
    CHECK(size_of(&d, back1) != UINT64_MAX);
    CHECK(size_of(&d, ahead) == UINT64_MAX);
    char zp[1100];
    snprintf(zp, sizeof zp, "%s" SEP ".." SEP "rewind.zip", g_dir);
    CHECK_INT(cc_log_export_zip(zp, 1), 0);
    char *zd = NULL;
    size_t zn = 0;
    CHECK_INT(cc_file_read_all(zp, 0, &zd, &zn), 0);
    bool found = false;
    for (size_t i = 0; zd && i + strlen(later) <= zn; i++)
        if (memcmp(zd + i, later, strlen(later)) == 0) found = true;
    CHECK(found);
    free(zd);
    cc_path_remove(zp);
    cc_log_close();

    /* 总量上限：从最旧删起，正在写的文件不删 */
    fresh_dir();
    g_now = 1767268800;
    cc_log_set_limits(700, 30, 2000);
    CHECK_INT(cc_log_open(g_dir), 0);
    const char *body = "0123456789012345678901234567890123456789"; /* 70 字节一行，10 行一个文件 */
    for (int i = 0; i < 100; i++) cc_log(CC_LOG_INFO, "t", "%s", body);
    d = scan();
    /* 每次新开文件时清理：已关闭的文件总量 + 正在写的文件 ≤ 上限 + 一个文件 */
    CHECK(d.total <= 2000 + 700);
    CHECK(d.files >= 2);
    char last[40];
    log_name(g_now, 9, last);
    CHECK(size_of(&d, last) != UINT64_MAX); /* 最新的一段还在 */
    char first[40];
    log_name(g_now, 0, first);
    CHECK(size_of(&d, first) == UINT64_MAX); /* 最旧的已删 */
    cc_log_close();
    cc_log_set_limits((uint64_t)10 << 20, 30, (uint64_t)200 << 20);
    cc_log_set_clock(NULL);
}

/* 多线程同时写：每行完整、总行数对得上 */
typedef struct {
    int id;
    cc_thread t;
} writer;

static void writer_main(void *p) {
    writer *w = (writer *)p;
    for (int i = 0; i < 2000; i++) cc_log(CC_LOG_INFO, "mt", "w%d line %05d %s", w->id, i, "padpadpadpad");
}

static int count_lines_fn(void *user, const char *name, uint64_t size, bool is_dir) {
    (void)size;
    if (is_dir || strncmp(name, "chatly-", 7) != 0) return 0;
    long *acc = (long *)user;
    size_t n = 0;
    char *d = read_file(name, &n);
    if (!d) return 0;
    const char *p = d;
    while (p < d + n) {
        const char *e = memchr(p, '\n', (size_t)(d + n - p));
        if (!e) {
            acc[1]++; /* 残行 */
            break;
        }
        acc[0]++;
        /* 每行：时间戳 + " I mt: w" + 数字 + " line " + 5 位 + " padpadpadpad" */
        if (e - p < 24 || !strstr(p, " I mt: w") || (size_t)(strstr(p, " I mt: w") - p) != 23 ||
            memcmp(e - 12, "padpadpadpad", 12) != 0)
            acc[1]++;
        p = e + 1;
    }
    free(d);
    return 0;
}

void test_log_threads(void) {
    fresh_dir();
    cc_log_set_limits(64 * 1024, 30, (uint64_t)200 << 20);
    CHECK_INT(cc_log_open(g_dir), 0);
    writer w[4];
    for (int i = 0; i < 4; i++) {
        w[i].id = i;
        CHECK_INT(cc_thread_start(&w[i].t, writer_main, &w[i]), 0);
    }
    for (int i = 0; i < 4; i++) cc_thread_join(&w[i].t);
    cc_log_close();
    long acc[2] = { 0, 0 };
    cc_dir_list(g_dir, count_lines_fn, acc);
    CHECK_INT(acc[0], 8000);
    CHECK_INT(acc[1], 0);
    dirstat d = scan();
    CHECK(d.files >= 6); /* 每行 57 字节共约 445 KiB，64 KiB 一段：确实发生了并发下的轮转 */
    cc_log_set_limits((uint64_t)10 << 20, 30, (uint64_t)200 << 20);
}

/* ================================================================ 诊断包 */

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

typedef struct {
    int count;
    char names[16][64];
    const uint8_t *data[16];
    uint32_t len[16];
    int bad; /* 结构或 CRC 错误数 */
} zipview;

/* 最小解析：从尾部找中央目录结束记录，逐条核对中央目录与本地头、CRC、存储方式 */
static void parse_zip(const uint8_t *z, size_t n, zipview *v) {
    memset(v, 0, sizeof *v);
    if (n < 22) {
        v->bad++;
        return;
    }
    const uint8_t *e = z + n - 22;
    if (rd32(e) != 0x06054b50) {
        v->bad++;
        return;
    }
    int entries = rd16(e + 10);
    uint32_t cd_size = rd32(e + 12), cd_off = rd32(e + 16);
    if (rd16(e + 8) != entries || (size_t)cd_off + cd_size != n - 22) v->bad++;
    const uint8_t *c = z + cd_off;
    for (int i = 0; i < entries && i < 16; i++) {
        if (c + 46 > z + n || rd32(c) != 0x02014b50) {
            v->bad++;
            return;
        }
        uint16_t flags = rd16(c + 8), method = rd16(c + 10);
        uint32_t crc = rd32(c + 16), csize = rd32(c + 20), usize = rd32(c + 24);
        uint16_t nl = rd16(c + 28), xl = rd16(c + 30), kl = rd16(c + 32);
        uint32_t lho = rd32(c + 42);
        if (method != 0 || csize != usize || !(flags & 0x0800)) v->bad++;
        const uint8_t *l = z + lho;
        if (rd32(l) != 0x04034b50 || rd16(l + 26) != nl || rd32(l + 14) != crc || rd32(l + 22) != usize ||
            memcmp(l + 30, c + 46, nl) != 0)
            v->bad++;
        const uint8_t *data = l + 30 + nl + rd16(l + 28);
        if (data + usize > z + n || cc_crc32(0, data, usize) != crc) v->bad++;
        snprintf(v->names[i], 64, "%.*s", (int)nl, (const char *)(c + 46));
        v->data[i] = data;
        v->len[i] = usize;
        v->count++;
        c += 46 + nl + xl + kl;
    }
}

static int find_entry(const zipview *v, const char *name) {
    for (int i = 0; i < v->count; i++)
        if (strcmp(v->names[i], name) == 0) return i;
    return -1;
}

void test_log_export_zip(void) {
    fresh_dir();
    char zp[1100];
    snprintf(zp, sizeof zp, "%s" SEP "diag.zip", g_dir);
    CHECK_INT(cc_log_export_zip(zp, 7), CC_ERR_INVALID); /* 未打开 */

    g_now = 1767268800;
    cc_log_set_clock(fake_now);
    cc_log_set_limits(1000, 30, (uint64_t)200 << 20);
    char logdir[1100];
    snprintf(logdir, sizeof logdir, "%s" SEP "logs", g_dir);
    CHECK_INT(cc_log_open(logdir), 0);
    /* 第 0 天 2 段；第 5 天 1 段（导出时正在写） */
    const char *body = "0123456789012345678901234567890123456789";
    for (int i = 0; i < 20; i++) cc_log(CC_LOG_INFO, "t", "%s", body);
    time_t day0 = g_now;
    g_now += 5 * 86400;
    cc_log(CC_LOG_WARN, "z", "token=abc last line");

    CHECK_INT(cc_log_export_zip(zp, 0), CC_ERR_INVALID);
    CHECK_INT(cc_log_export_zip(zp, 31), CC_ERR_INVALID);
    CHECK_INT(cc_log_export_zip(NULL, 7), CC_ERR_INVALID);

    /* 最近 7 天：三个日志文件 + info.txt；正在写的文件也读得出来 */
    CHECK_INT(cc_log_export_zip(zp, 7), 0);
    char *z = NULL;
    size_t zn = 0;
    CHECK_INT(cc_file_read_all(zp, 0, &z, &zn), 0);
    zipview v;
    parse_zip((const uint8_t *)z, zn, &v);
    CHECK_INT(v.bad, 0);
    CHECK_INT(v.count, 4);
    char a[40], b[40], c[40], nm[64];
    log_name(day0, 0, a);
    log_name(day0, 1, b);
    log_name(g_now, 0, c);
    snprintf(nm, sizeof nm, "logs/%s", a);
    int ia = find_entry(&v, nm);
    snprintf(nm, sizeof nm, "logs/%s", b);
    int ib = find_entry(&v, nm);
    snprintf(nm, sizeof nm, "logs/%s", c);
    int ic = find_entry(&v, nm);
    int ii = find_entry(&v, "info.txt");
    CHECK(ia >= 0 && ib >= 0 && ic >= 0 && ii >= 0);
    if (ia >= 0 && ib >= 0) CHECK_INT(v.len[ia] + v.len[ib], 20 * 70);
    if (ic >= 0) {
        CHECK(v.len[ic] > 0);
        const char *want = " W z: token=*** last line\n";
        CHECK(v.len[ic] >= strlen(want) && memcmp(v.data[ic] + v.len[ic] - strlen(want), want, strlen(want)) == 0);
    }
    if (ii >= 0) {
        char info[600];
        snprintf(info, sizeof info, "%.*s", (int)v.len[ii], (const char *)v.data[ii]);
        CHECK(strstr(info, "chatly_core") != NULL);
        CHECK(strstr(info, "最近 7 天") != NULL);
        CHECK(strstr(info, "日志文件：3 个") != NULL);
    }
    free(z);

    /* 导出后还能继续写（Windows 上导出不能占住正在写的文件） */
    cc_log(CC_LOG_INFO, "z", "after export");
    /* 最近 1 天：只有今天的一个文件 */
    CHECK_INT(cc_log_export_zip(zp, 1), 0);
    z = NULL;
    CHECK_INT(cc_file_read_all(zp, 0, &z, &zn), 0);
    parse_zip((const uint8_t *)z, zn, &v);
    CHECK_INT(v.bad, 0);
    CHECK_INT(v.count, 2);
    snprintf(nm, sizeof nm, "logs/%s", c);
    ic = find_entry(&v, nm);
    CHECK(ic >= 0);
    if (ic >= 0) CHECK(v.len[ic] >= 2 && memcmp(v.data[ic] + v.len[ic] - 13, "after export\n", 13) == 0);
    free(z);

    /* 导出到不可写的位置：失败且不留半成品 */
    char bad[1100];
    snprintf(bad, sizeof bad, "%s" SEP "no-such-dir" SEP "x.zip", g_dir);
    CHECK(cc_log_export_zip(bad, 7) < 0);
    CHECK(!cc_path_exists(bad));

    cc_log_close();
    cc_log_set_limits((uint64_t)10 << 20, 30, (uint64_t)200 << 20);
    cc_log_set_clock(NULL);
}

/* 一条日志永远一行、行头完整：标签清洗、控制字符转义、超长正文截断 */
void test_log_line_hardening(void) {
    fresh_dir();
    g_now = 1767268800;
    cc_log_set_clock(fake_now);
    CHECK_INT(cc_log_open(g_dir), 0);
    cc_log(CC_LOG_INFO, "ui\n2026-01-01 00:00:00.000 E fake: injected", "tag injection");
    char tag80[81];
    memset(tag80, 't', 80);
    tag80[80] = 0;
    cc_log(CC_LOG_INFO, tag80, "long tag");
    cc_log(CC_LOG_INFO, "ctl", "a\vb\fc\x1b[31md\x7f e\xe2\x80\xa8" "f");
    size_t big_n = 100 * 1024;
    char *big = malloc(big_n + 1);
    if (big) {
        memset(big, 'z', big_n);
        memcpy(big + big_n - 3, "\xe4\xbd\xa0", 3); /* 结尾一个三字节汉字：截断不能把它切开 */
        big[big_n] = 0;
        cc_log(CC_LOG_INFO, "big", "%s", big);
        free(big);
    }
    cc_log_close();
    char name[40];
    log_name(g_now, 0, name);
    size_t n = 0;
    char *d = read_file(name, &n);
    CHECK(d != NULL);
    if (d) {
        int lines = 0;
        for (size_t i = 0; i < n; i++) lines += d[i] == '\n';
        CHECK_INT(lines, 4);
        CHECK(strstr(d, " I ui_2026-01-01_00_00_00.000_E_fak: tag injection\n") != NULL);
        CHECK(strstr(d, " I tttttttttttttttttttttttttttttttt: long tag\n") != NULL);
        CHECK(strstr(d, ": a\\x0Bb\\x0Cc\\x1B[31md\\x7F e\\u2028f\n") != NULL);
        const char *bl = strstr(d, " I big: ");
        CHECK(bl != NULL);
        if (bl) {
            const char *e = strchr(bl, '\n');
            CHECK(e && (size_t)(e - bl) < 64 * 1024 + 64);
            CHECK(strstr(bl, "…[截断 ") != NULL);
        }
    }
    free(d);
    /* 目标是已存在的普通文件：打开失败，而不是静默丢日志 */
    char fp[1100];
    snprintf(fp, sizeof fp, "%s" SEP "plain-file", g_dir);
    CHECK_INT(cc_file_write_atomic(fp, "x", 1), 0);
    CHECK_INT(cc_log_open(fp), CC_ERR_IO);
    cc_log_set_clock(NULL);
}

/* 目录里的异常文件：未来日期按过期清理；段号很大仍能识别；读不了或超大的文件导出时跳过并注明 */
void test_log_odd_files(void) {
    fresh_dir();
    g_now = 1767268800;
    cc_log_set_clock(fake_now);
    cc_log_set_limits(1000, 30, 3000);
    char p[1100], today[9];
    day_str(g_now, today);
    snprintf(p, sizeof p, "%s" SEP "chatly-29991231.log", g_dir);
    CHECK_INT(cc_file_write_atomic(p, "future\n", 7), 0);
    snprintf(p, sizeof p, "%s" SEP "chatly-%s-99999.log", g_dir, today);
    CHECK_INT(cc_file_write_atomic(p, "x\n", 2), 0);
    CHECK_INT(cc_log_open(g_dir), 0);
    dirstat d = scan_live();
    char fut[40] = "chatly-29991231.log";
    CHECK(size_of(&d, fut) == UINT64_MAX); /* 打开时即被清理 */
    const char *body = "0123456789012345678901234567890123456789";
    for (int i = 0; i < 60; i++) cc_log(CC_LOG_INFO, "t", "%s", body); /* 续写 -99999，之后 -100000 … */
    d = scan_live();
    char nm[40];
    snprintf(nm, sizeof nm, "chatly-%s-100002.log", today);
    CHECK(size_of(&d, nm) != UINT64_MAX);
    CHECK(d.total <= 3000 + 1050); /* 段号过 10 万之后的文件也参与总量清理 */

    /* 导出：一个超大的旧文件跳过并在 info.txt 注明，其余照常 */
    snprintf(p, sizeof p, "%s" SEP "chatly-%s-5.log", g_dir, today);
    size_t hn = 200 * 1024;
    char *huge = malloc(hn);
    if (huge) {
        memset(huge, 'h', hn);
        CHECK_INT(cc_file_write_atomic(p, huge, hn), 0);
        free(huge);
    }
    char zp[1100];
    snprintf(zp, sizeof zp, "%s" SEP "..%sdiag-odd.zip", g_dir, SEP);
    CHECK_INT(cc_log_export_zip(zp, 1), 0);
    char *z = NULL;
    size_t zn = 0;
    CHECK_INT(cc_file_read_all(zp, 0, &z, &zn), 0);
    zipview v;
    parse_zip((const uint8_t *)z, zn, &v);
    CHECK_INT(v.bad, 0);
    int ii = find_entry(&v, "info.txt");
    CHECK(ii >= 0);
    if (ii >= 0) {
        char info[2000];
        snprintf(info, sizeof info, "%.*s", (int)v.len[ii], (const char *)v.data[ii]);
        char want[64];
        snprintf(want, sizeof want, "chatly-%s-5.log", today);
        CHECK(strstr(info, "未能读取") != NULL && strstr(info, want) != NULL);
    }
    char hz[64];
    snprintf(hz, sizeof hz, "logs/chatly-%s-5.log", today);
    CHECK(find_entry(&v, hz) < 0);
    CHECK(v.count >= 2);
    free(z);
    cc_path_remove(zp);
    cc_log_close();

    /* 目录锁：另一个进程（这里用另一次加锁模拟）已在写时返回 BUSY，日志保持未打开；放锁后可以打开；
     * 同一进程再次打开同一目录不受影响 */
    char lk[1100];
    snprintf(lk, sizeof lk, "%s" SEP ".lock", g_dir);
    cc_file *other = NULL;
    CHECK_INT(cc_file_lock(lk, &other), 0);
    CHECK_INT(cc_log_open(g_dir), CC_ERR_BUSY);
    cc_log(CC_LOG_INFO, "t", "dropped");
    cc_file_close(other);
    other = NULL;
    CHECK_INT(cc_log_open(g_dir), 0);
    CHECK_INT(cc_file_lock(lk, &other), CC_ERR_BUSY);
    CHECK_INT(cc_log_open(g_dir), 0);
    CHECK_INT(cc_file_lock(lk, &other), CC_ERR_BUSY);
    cc_log_close();
    CHECK_INT(cc_file_lock(lk, &other), 0);
    cc_file_close(other);
    cc_log_set_limits((uint64_t)10 << 20, 30, (uint64_t)200 << 20);
    cc_log_set_clock(NULL);
}
