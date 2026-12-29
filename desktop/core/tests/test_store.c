/* 自写存储（022 T077）：追加日志的读写、排序、崩溃截断（逐字节）、位翻转、格式保护、压实，账号目录与名字编码，
 * 1 万条记录的打开时间与索引内存。测试目录在可执行文件旁的 store-test/，每个用例开始前清空。 */
#include <stdint.h>
#include <stdlib.h>

#include "../include/chatly_core.h"
#include "../src/fileio.h"
#include "../src/kvlog.h"
#include "../src/store.h"
#include "../src/thread.h"
#include "test.h"

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

static char g_dir[1024];

/* 清空并返回测试目录 */
static const char *fresh_dir(void) {
    snprintf(g_dir, sizeof g_dir, "%s" SEP ".." SEP "store-test", t_fixtures_dir);
    cc_path_remove_tree(g_dir);
    CHECK_INT(cc_path_mkdirs(g_dir), 0);
    return g_dir;
}

static void path_in(char *out, size_t cap, const char *name) { snprintf(out, cap, "%s" SEP "%s", g_dir, name); }

static uint64_t log_end(cc_kvlog *l) {
    uint64_t fb = 0;
    cc_kvlog_usage(l, &fb, NULL, NULL);
    return fb;
}

/* 只用于已关闭的文件（Windows 上日志打开期间不允许别处以写方式再打开） */
static uint64_t file_size(const char *path) {
    cc_file *f = NULL;
    uint64_t n = 0;
    if (cc_file_open(path, &f) == 0) {
        cc_file_size(f, &n);
        cc_file_close(f);
    }
    return n;
}

/* 复制 src 的前 n 字节到 dst（模拟崩溃时只写到这里） */
static void copy_prefix(const char *src, const char *dst, uint64_t n) {
    char *data = NULL;
    size_t len = 0;
    CHECK_INT(cc_file_read_all(src, 0, &data, &len), 0);
    cc_path_remove(dst);
    cc_file *f = NULL;
    CHECK_INT(cc_file_open(dst, &f), 0);
    if (f && n) CHECK_INT(cc_file_write_at(f, 0, data, (size_t)n), 0);
    cc_file_close(f);
    free(data);
}

static bool value_is(cc_kvlog *l, const char *key, const char *want) {
    char *v = NULL;
    size_t n = 0;
    int rc = cc_kvlog_get(l, key, strlen(key), &v, &n, NULL);
    bool ok = rc == 0 && n == strlen(want) && memcmp(v, want, n) == 0;
    free(v);
    return ok;
}

void test_kvlog_basic(void) {
    fresh_dir();
    char path[1100];
    path_in(path, sizeof path, "basic.log");
    cc_kvlog *l = NULL;
    cc_kvlog_stats st;
    CHECK_INT(cc_kvlog_open(path, &l, &st), 0);
    if (!l) return;
    CHECK_INT(st.records, 0);
    CHECK_INT(cc_kvlog_put(l, "b", 1, 20, "B1", 2), 0);
    CHECK_INT(cc_kvlog_put(l, "a", 1, 10, "A1", 2), 0);
    CHECK_INT(cc_kvlog_put(l, "c", 1, 10, "", 0), 0);           /* 空值 */
    CHECK_INT(cc_kvlog_put(l, "b", 1, 5, "B2-new", 6), 0);      /* 覆盖并改排序键 */
    const char bin[5] = { 'x', 0, 'y', 0, 'z' };
    CHECK_INT(cc_kvlog_put(l, "bin", 3, 30, bin, 5), 0);         /* 值含 0 字节 */
    CHECK_INT(cc_kvlog_put(l, "gone", 4, 1, "x", 1), 0);
    CHECK_INT(cc_kvlog_del(l, "gone", 4), 0);
    CHECK_INT(cc_kvlog_del(l, "never", 5), 0);                  /* 不存在：成功，不写记录 */
    CHECK_INT(cc_kvlog_count(l), 4);
    CHECK(value_is(l, "b", "B2-new"));
    CHECK(value_is(l, "c", ""));
    CHECK(!cc_kvlog_has(l, "gone", 4));
    char *v = NULL;
    size_t vn = 0;
    CHECK_INT(cc_kvlog_get(l, "gone", 4, &v, &vn, NULL), 1);
    CHECK(v == NULL);
    /* 排序：(sort, key) 升序 → b(5) a(10) c(10) bin(30) */
    const char *order[] = { "b", "a", "c", "bin" };
    for (size_t i = 0; i < 4; i++) {
        cc_kv_info info;
        CHECK_INT(cc_kvlog_at(l, i, &info), 0);
        CHECK(info.key_len == strlen(order[i]) && memcmp(info.key, order[i], info.key_len) == 0);
    }
    CHECK_INT(cc_kvlog_lower_bound(l, 10), 1);
    CHECK_INT(cc_kvlog_lower_bound(l, 11), 3);
    CHECK_INT(cc_kvlog_lower_bound(l, 100), 4);
    /* 已排好序之后只改某个键的排序键（不新增不删除）：顺序必须随之更新 */
    CHECK_INT(cc_kvlog_put(l, "a", 1, 99, "A1", 2), 0);
    cc_kv_info last;
    CHECK_INT(cc_kvlog_at(l, 3, &last), 0);
    CHECK(last.key_len == 1 && last.key[0] == 'a' && last.sort == 99);
    CHECK_INT(cc_kvlog_put(l, "a", 1, 10, "A1", 2), 0); /* 改回，后续断言照旧 */
    CHECK_INT(cc_kvlog_read_at(l, 3, &v, &vn), 0);
    CHECK(vn == 5 && memcmp(v, bin, 5) == 0);
    free(v);
    /* 参数校验 */
    CHECK_INT(cc_kvlog_put(l, "", 0, 0, "x", 1), CC_ERR_INVALID);
    static char longkey[CC_KVLOG_MAX_KEY + 1];
    memset(longkey, 'k', sizeof longkey);
    CHECK_INT(cc_kvlog_put(l, longkey, sizeof longkey, 0, "x", 1), CC_ERR_INVALID);
    CHECK_INT(cc_kvlog_put(l, longkey, CC_KVLOG_MAX_KEY, 0, "x", 1), 0);
    CHECK_INT(cc_kvlog_sync(l), 0);
    cc_kvlog_close(l);

    /* 重新打开：内容与顺序不变 */
    CHECK_INT(cc_kvlog_open(path, &l, &st), 0);
    if (!l) return;
    CHECK_INT(st.truncated, 0);
    CHECK_INT(cc_kvlog_count(l), 5);
    CHECK(value_is(l, "b", "B2-new"));
    CHECK(value_is(l, "a", "A1"));
    int64_t sort = 0;
    CHECK_INT(cc_kvlog_get(l, "b", 1, &v, &vn, &sort), 0);
    CHECK_INT(sort, 5);
    free(v);
    CHECK(!cc_kvlog_has(l, "gone", 4));
    cc_kvlog_close(l);
}

/* 逐字节截断：任何位置崩溃后打开都得到“完整写入的那些记录”的状态，文件被截到最后一条完整记录，之后还能继续写 */
void test_kvlog_crash_every_offset(void) {
    fresh_dir();
    char path[1100], cut[1100];
    path_in(path, sizeof path, "src.log");
    path_in(cut, sizeof cut, "cut.log");
    enum { OPS = 24 };
    uint64_t ends[OPS + 1];
    cc_kvlog *l = NULL;
    CHECK_INT(cc_kvlog_open(path, &l, NULL), 0);
    if (!l) return;
    ends[0] = log_end(l);
    /* 操作序列：写 k0..k15，覆盖 k3、k5，删除 k7、k8，再写几条 */
    char key[16], val[32];
    for (int i = 0; i < OPS; i++) {
        if (i < 16) {
            snprintf(key, sizeof key, "k%d", i);
            snprintf(val, sizeof val, "value-%d-你好", i);
            CHECK_INT(cc_kvlog_put(l, key, strlen(key), i, val, strlen(val)), 0);
        } else if (i == 16 || i == 17) {
            snprintf(key, sizeof key, "k%d", i == 16 ? 3 : 5);
            CHECK_INT(cc_kvlog_put(l, key, strlen(key), 100 + i, "over", 4), 0);
        } else if (i == 18 || i == 19) {
            snprintf(key, sizeof key, "k%d", i == 18 ? 7 : 8);
            CHECK_INT(cc_kvlog_del(l, key, strlen(key)), 0);
        } else {
            snprintf(key, sizeof key, "z%d", i);
            CHECK_INT(cc_kvlog_put(l, key, strlen(key), i, "tail", 4), 0);
        }
        ends[i + 1] = log_end(l);
    }
    cc_kvlog_close(l);
    uint64_t total = ends[OPS];
    int bad = 0;
    for (uint64_t n = 0; n <= total; n++) {
        copy_prefix(path, cut, n);
        cc_kvlog_stats st;
        cc_kvlog *c = NULL;
        if (cc_kvlog_open(cut, &c, &st) != 0 || !c) {
            bad++;
            continue;
        }
        /* 完整写入的操作数 */
        int done = 0;
        while (done < OPS && ends[done + 1] <= n) done++;
        size_t expect = 0;
        for (int i = 0; i < done; i++) {
            if (i < 16) expect++;
            else if (i == 18 || i == 19) expect--;
            else if (i >= 20) expect++;
        }
        uint64_t fb = 0;
        cc_kvlog_usage(c, &fb, NULL, NULL);
        bool ok = cc_kvlog_count(c) == expect && fb == ends[done] && st.records == (size_t)done &&
                  st.truncated == (n >= ends[0] ? n - ends[done] : 0);
        if (done > 3) ok = ok && value_is(c, "k3", done > 16 ? "over" : "value-3-你好");
        if (done > 18) ok = ok && !cc_kvlog_has(c, "k7", 2);
        /* 恢复后继续写，再打开仍在 */
        ok = ok && cc_kvlog_put(c, "after", 5, 0, "crash", 5) == 0;
        cc_kvlog_close(c);
        c = NULL;
        ok = ok && cc_kvlog_open(cut, &c, &st) == 0 && st.truncated == 0 && value_is(c, "after", "crash") &&
             cc_kvlog_count(c) == expect + 1;
        cc_kvlog_close(c);
        if (!ok) {
            if (bad < 5) fprintf(stderr, "  截断在 %llu 字节处恢复不一致\n", (unsigned long long)n);
            bad++;
        }
    }
    CHECK_INT(bad, 0);
    printf("  %llu 个截断位置全部恢复一致\n", (unsigned long long)total + 1);
}

/* 中间位翻转：从坏记录起截断，之前的记录保留 */
void test_kvlog_bitflip(void) {
    fresh_dir();
    char path[1100];
    path_in(path, sizeof path, "flip.log");
    cc_kvlog *l = NULL;
    CHECK_INT(cc_kvlog_open(path, &l, NULL), 0);
    if (!l) return;
    uint64_t mid = 0;
    for (int i = 0; i < 10; i++) {
        char key[8];
        snprintf(key, sizeof key, "k%d", i);
        CHECK_INT(cc_kvlog_put(l, key, strlen(key), i, "0123456789", 10), 0);
        if (i == 4) mid = log_end(l);
    }
    cc_kvlog_close(l);
    /* 翻转第 6 条记录（k5）值里的一个比特 */
    cc_file *f = NULL;
    CHECK_INT(cc_file_open(path, &f), 0);
    uint8_t b = 0;
    uint64_t at = mid + 8 + 11 + 2 + 3;
    CHECK_INT(cc_file_read_at(f, at, &b, 1), 0);
    b ^= 0x10;
    CHECK_INT(cc_file_write_at(f, at, &b, 1), 0);
    cc_file_close(f);
    cc_kvlog_stats st;
    CHECK_INT(cc_kvlog_open(path, &l, &st), 0);
    if (!l) return;
    CHECK_INT(cc_kvlog_count(l), 5);
    CHECK_INT(st.records, 5);
    CHECK(st.truncated > 0);
    CHECK(cc_kvlog_has(l, "k4", 2) && !cc_kvlog_has(l, "k5", 2));
    cc_kvlog_close(l);
    CHECK_INT(file_size(path), mid);
}

/* 文件头：不认识的魔数与更新版本都拒绝打开，且不改动文件 */
void test_kvlog_format_guard(void) {
    fresh_dir();
    char path[1100];
    path_in(path, sizeof path, "fmt.log");
    const uint8_t future[12] = { 'C', 'C', 'K', 'V', 2, 0, 0, 0, 1, 2, 3, 4 };
    const uint8_t alien[12] = { 'S', 'Q', 'L', 'i', 't', 'e', ' ', 'f', 'o', 'r', 'm', 'a' };
    const uint8_t *cases[] = { future, alien };
    for (int c = 0; c < 2; c++) {
        cc_path_remove(path);
        cc_file *f = NULL;
        CHECK_INT(cc_file_open(path, &f), 0);
        CHECK_INT(cc_file_write_at(f, 0, cases[c], 12), 0);
        cc_file_close(f);
        cc_kvlog *l = NULL;
        CHECK_INT(cc_kvlog_open(path, &l, NULL), CC_ERR_FORMAT);
        CHECK(l == NULL);
        char *data = NULL;
        size_t n = 0;
        CHECK_INT(cc_file_read_all(path, 0, &data, &n), 0);
        CHECK(n == 12 && memcmp(data, cases[c], 12) == 0);
        free(data);
    }
    /* 文件头写到一半就崩溃（少于 8 字节）：当作新文件 */
    cc_path_remove(path);
    cc_file *f = NULL;
    CHECK_INT(cc_file_open(path, &f), 0);
    CHECK_INT(cc_file_write_at(f, 0, "CCK", 3), 0);
    cc_file_close(f);
    cc_kvlog *l = NULL;
    CHECK_INT(cc_kvlog_open(path, &l, NULL), 0);
    CHECK_INT(cc_kvlog_count(l), 0);
    cc_kvlog_close(l);
    CHECK_INT(file_size(path), 8);
}

/* 压实：反复覆盖触发自动压实，文件变小、数据与顺序不变；遗留的临时文件在打开时清掉 */
void test_kvlog_compaction(void) {
    fresh_dir();
    char path[1100], tmp[1100];
    path_in(path, sizeof path, "compact.log");
    path_in(tmp, sizeof tmp, "compact.log.compact");
    cc_kvlog *l = NULL;
    CHECK_INT(cc_kvlog_open(path, &l, NULL), 0);
    if (!l) return;
    static char big[1024];
    memset(big, 'v', sizeof big);
    for (int i = 0; i < 50; i++) {
        char key[8];
        snprintf(key, sizeof key, "s%02d", i);
        CHECK_INT(cc_kvlog_put(l, key, strlen(key), 50 - i, key, strlen(key)), 0);
    }
    uint64_t max_file = 0;
    for (int i = 0; i < 4000; i++) {
        big[0] = (char)('a' + i % 26);
        CHECK_INT(cc_kvlog_put(l, "hot", 3, 7, big, sizeof big), 0);
        uint64_t fb = 0;
        cc_kvlog_usage(l, &fb, NULL, NULL);
        if (fb > max_file) max_file = fb;
    }
    uint64_t fb = 0, lb = 0;
    cc_kvlog_usage(l, &fb, &lb, NULL);
    printf("  4000 次覆盖：文件最大 %llu 字节，结束时 %llu 字节（有效 %llu）\n", (unsigned long long)max_file,
           (unsigned long long)fb, (unsigned long long)lb);
    CHECK(max_file < (3u << 20));      /* 垃圾超过 1 MiB 且多于有效数据就压实，不会无限增长 */
    CHECK(fb < 2 * lb + (1u << 20) + 64);
    CHECK_INT(cc_kvlog_count(l), 51);
    CHECK_INT(cc_kvlog_compact(l), 0);
    cc_kvlog_usage(l, &fb, &lb, NULL);
    CHECK(fb == lb);
    char *v = NULL;
    size_t vn = 0;
    CHECK_INT(cc_kvlog_get(l, "hot", 3, &v, &vn, NULL), 0);
    CHECK(vn == sizeof big && v[0] == (char)('a' + 3999 % 26));
    free(v);
    /* 顺序：s49(1) … s00(50)，hot(7) 插在 s43(7) 前后按键排序 */
    cc_kv_info info;
    CHECK_INT(cc_kvlog_at(l, 0, &info), 0);
    CHECK(info.key_len == 3 && memcmp(info.key, "s49", 3) == 0);
    /* 压实后继续写，关闭再打开 */
    CHECK_INT(cc_kvlog_put(l, "new", 3, 0, "after-compact", 13), 0);
    cc_kvlog_close(l);
    /* 模拟压实中途崩溃留下的临时文件 */
    cc_file *f = NULL;
    CHECK_INT(cc_file_open(tmp, &f), 0);
    CHECK_INT(cc_file_write_at(f, 0, "garbage", 7), 0);
    cc_file_close(f);
    cc_kvlog_stats st;
    CHECK_INT(cc_kvlog_open(path, &l, &st), 0);
    if (!l) return;
    CHECK(!cc_path_exists(tmp));
    CHECK_INT(st.truncated, 0);
    CHECK_INT(cc_kvlog_count(l), 52);
    CHECK(value_is(l, "new", "after-compact"));
    CHECK(value_is(l, "s07", "s07"));
    cc_kvlog_close(l);
}

void test_store_account(void) {
    const char *root = fresh_dir();
    char enc[66];
    cc_store_encode_name("room_1-a", enc);
    CHECK_STR(enc, "room_1-a");
    cc_store_encode_name("Room", enc); /* 大写：编码，避免与 room 在大小写不敏感的文件系统上撞名 */
    CHECK_STR(enc, "~526f6f6d");
    cc_store_encode_name("con", enc);
    CHECK_STR(enc, "~636f6e");
    cc_store_encode_name("com7", enc);
    CHECK(enc[0] == '~');
    cc_store_encode_name("../etc", enc);
    CHECK(enc[0] == '~' && !strchr(enc, '/') && !strchr(enc, '.'));
    cc_store_encode_name("群聊 你好 0123456789 0123456789 0123456789", enc);
    CHECK(enc[0] == '=' && strlen(enc) == 41);
    /* 边界：十六进制分支最长 32 字节（1+64+1 = 66）；33..40 字节必须走哈希分支，不能写出 out[66] 之外 */
    {
        char guarded[66 + 32];
        memset(guarded, 0x5a, sizeof guarded);
        cc_store_encode_name("ABCDEFGHIJKLMNOPQRSTUVWXYZABCDEFG", guarded); /* 33 字节、含大写：非明文 */
        CHECK(guarded[0] == '=' && strlen(guarded) == 41);
        cc_store_encode_name("ABCDEFGHIJKLMNOPQRSTUVWXYZABCDEFGHIJKLMN", guarded); /* 40 字节 */
        CHECK(guarded[0] == '=' && strlen(guarded) == 41);
        cc_store_encode_name("ABCDEFGHIJKLMNOPQRSTUVWXYZABCDEF", guarded); /* 32 字节：十六进制，正好 65 个字符 */
        CHECK(guarded[0] == '~' && strlen(guarded) == 65);
        int clean = 1;
        for (int i = 66; i < (int)sizeof guarded; i++)
            if (guarded[i] != 0x5a) clean = 0;
        CHECK(clean); /* 哨兵没被写坏 */
    }

    cc_store *s = NULL;
    CHECK_INT(cc_store_open(root, "User-42", &s), 0);
    if (!s) return;
    char fmt[1200];
    snprintf(fmt, sizeof fmt, "%s" SEP "FORMAT", cc_store_dir(s));
    char *data = NULL;
    size_t n = 0;
    CHECK_INT(cc_file_read_all(fmt, 0, &data, &n), 0);
    CHECK_STR(data, "chatly-store 1\n");
    free(data);
    /* 小文件 */
    CHECK_INT(cc_store_read(s, "draft", &data, &n), 1);
    CHECK_INT(cc_store_write(s, "draft", "hola 你好", strlen("hola 你好")), 0);
    CHECK_INT(cc_store_read(s, "draft", &data, &n), 0);
    CHECK_STR(data, "hola 你好");
    free(data);
    CHECK_INT(cc_store_write(s, "draft", "v2", 2), 0);
    CHECK_INT(cc_store_read(s, "draft", &data, &n), 0);
    CHECK_STR(data, "v2");
    free(data);
    CHECK_INT(cc_store_remove(s, "draft"), 0);
    CHECK_INT(cc_store_read(s, "draft", &data, &n), 1);
    /* 日志 */
    cc_kvlog *l = NULL;
    CHECK_INT(cc_store_open_log(s, "Room:ABC", &l, NULL), 0);
    CHECK_INT(cc_kvlog_put(l, "m1", 2, 1, "hi", 2), 0);
    cc_kvlog_close(l);
    CHECK_INT(cc_store_open_log(s, "Room:ABC", &l, NULL), 0);
    CHECK(value_is(l, "m1", "hi"));
    cc_kvlog_close(l);
    CHECK_INT(cc_store_remove_log(s, "Room:ABC"), 0);
    CHECK_INT(cc_store_open_log(s, "Room:ABC", &l, NULL), 0);
    CHECK_INT(cc_kvlog_count(l), 0);
    cc_kvlog_close(l);
    char dir[1100];
    snprintf(dir, sizeof dir, "%s", cc_store_dir(s));
    cc_store_close(s);

    /* 更新版本写的目录：拒绝打开、不动文件 */
    CHECK_INT(cc_file_write_atomic(fmt, "chatly-store 9\n", 15), 0);
    CHECK_INT(cc_store_open(root, "User-42", &s), CC_ERR_FORMAT);
    CHECK_INT(cc_file_read_all(fmt, 0, &data, &n), 0);
    CHECK_STR(data, "chatly-store 9\n");
    free(data);
    CHECK_INT(cc_file_write_atomic(fmt, "garbage", 7), 0);
    CHECK_INT(cc_store_open(root, "User-42", &s), CC_ERR_FORMAT);

    /* 删除账号：整个目录消失，其他账号不受影响 */
    cc_store *other = NULL;
    CHECK_INT(cc_store_open(root, "other", &other), 0);
    cc_store_close(other);
    CHECK_INT(cc_store_delete_account(root, "User-42"), 0);
    CHECK(!cc_path_exists(dir));
    CHECK_INT(cc_store_delete_account(root, "User-42"), 0); /* 再删一次也成功 */
    CHECK_INT(cc_store_open(root, "other", &other), 0);
    cc_store_close(other);
    CHECK_INT(cc_store_open(root, "", &s), CC_ERR_INVALID);
}

/* 1 万条会话摘要（每条约 300 字节）：写入、打开（回放）时间与索引内存 */
void test_store_10k_perf(void) {
    fresh_dir();
    char path[1100];
    path_in(path, sizeof path, "chats.log");
    cc_kvlog *l = NULL;
    CHECK_INT(cc_kvlog_open(path, &l, NULL), 0);
    if (!l) return;
    char key[32], val[320];
    memset(val, 'j', sizeof val);
    uint64_t t0 = cc_now_ms();
    for (int i = 0; i < 10000; i++) {
        int kn = snprintf(key, sizeof key, "room-%08d", i);
        CHECK(cc_kvlog_put(l, key, (size_t)kn, (int64_t)(i * 7919 % 10007), val, 300) == 0);
    }
    CHECK_INT(cc_kvlog_sync(l), 0);
    uint64_t write_ms = cc_now_ms() - t0;
    cc_kvlog_close(l);
    t0 = cc_now_ms();
    cc_kvlog_stats st;
    CHECK_INT(cc_kvlog_open(path, &l, &st), 0);
    uint64_t open_ms = cc_now_ms() - t0;
    if (!l) return;
    CHECK_INT(st.records, 10000);
    t0 = cc_now_ms();
    cc_kv_info info;
    CHECK_INT(cc_kvlog_at(l, 0, &info), 0); /* 首次有序访问触发排序 */
    uint64_t sort_ms = cc_now_ms() - t0;
    uint64_t fb = 0;
    size_t ib = 0;
    cc_kvlog_usage(l, &fb, NULL, &ib);
    printf("  1 万条：写入 %llu ms，打开 %llu ms，首次排序 %llu ms，文件 %llu 字节，索引约 %zu 字节\n",
           (unsigned long long)write_ms, (unsigned long long)open_ms, (unsigned long long)sort_ms,
           (unsigned long long)fb, ib);
    CHECK(open_ms < 1000);
    CHECK(ib < (2u << 20));
    cc_kvlog_close(l);
    cc_path_remove_tree(g_dir);
}

/* 随机操作与参考模型对照：300 个键上 2 万次写入/覆盖/删除（大量哈希冲突与后移删除），
 * 中途重开与压实，每一步之后状态都与模型一致 */
void test_kvlog_random_model(void) {
    fresh_dir();
    char path[1100];
    path_in(path, sizeof path, "model.log");
    enum { KEYS = 300, OPS = 20000 };
    static int model_val[KEYS]; /* -1 = 不存在，否则值编号 */
    static int64_t model_sort[KEYS];
    for (int i = 0; i < KEYS; i++) model_val[i] = -1;
    cc_kvlog *l = NULL;
    CHECK_INT(cc_kvlog_open(path, &l, NULL), 0);
    if (!l) return;
    uint32_t seed = 12345;
    int bad = 0;
    for (int op = 0; op < OPS && l; op++) {
        seed = seed * 1103515245u + 12345u;
        int k = (int)((seed >> 8) % KEYS);
        char key[16], val[32];
        int kn = snprintf(key, sizeof key, "key%d", k);
        if ((seed >> 4) % 3 == 0) {
            if (cc_kvlog_del(l, key, (size_t)kn) != 0) bad++;
            model_val[k] = -1;
        } else {
            int64_t sort = (int64_t)((seed >> 12) % 50);
            int vn = snprintf(val, sizeof val, "v%d-%d", k, op);
            if (cc_kvlog_put(l, key, (size_t)kn, sort, val, (size_t)vn) != 0) bad++;
            model_val[k] = op;
            model_sort[k] = sort;
        }
        if (op % 5000 == 4999) { /* 重开一次、压实一次 */
            if (op % 10000 == 4999) {
                cc_kvlog_close(l);
                l = NULL;
                if (cc_kvlog_open(path, &l, NULL) != 0) bad++;
            } else if (cc_kvlog_compact(l) != 0) {
                bad++;
            }
        }
        if (op % 97 != 0 && op != OPS - 1) continue;
        /* 全量核对 */
        size_t live = 0;
        for (int i = 0; i < KEYS; i++) {
            int kn2 = snprintf(key, sizeof key, "key%d", i);
            char *v = NULL;
            size_t vl = 0;
            int64_t s = 0;
            int rc = cc_kvlog_get(l, key, (size_t)kn2, &v, &vl, &s);
            if (model_val[i] < 0) {
                if (rc != 1) bad++;
            } else {
                live++;
                int vn = snprintf(val, sizeof val, "v%d-%d", i, model_val[i]);
                if (rc != 0 || vl != (size_t)vn || memcmp(v, val, vl) != 0 || s != model_sort[i]) bad++;
            }
            free(v);
        }
        if (cc_kvlog_count(l) != live) bad++;
        /* 有序性 */
        cc_kv_info prev, cur;
        for (size_t i = 0; i < cc_kvlog_count(l); i++) {
            if (cc_kvlog_at(l, i, &cur) != 0) bad++;
            if (i && prev.sort > cur.sort) bad++;
            prev = cur;
        }
    }
    CHECK_INT(bad, 0);
    cc_kvlog_close(l);
}

/* ---- 独立复核（2026-12-06）补的回归用例 ---- */

/* 回放时读盘出错：返回错误、文件一字节不少（旧实现当成尾部损坏截掉全部记录） */
void test_kvlog_read_error_keeps_data(void) {
    fresh_dir();
    char p[1100];
    path_in(p, sizeof p, "r.log");
    cc_kvlog *l = NULL;
    CHECK_INT(cc_kvlog_open(p, &l, NULL), 0);
    if (!l) return;
    for (int i = 0; i < 100; i++) {
        char k[16];
        snprintf(k, sizeof k, "k%03d", i);
        CHECK_INT(cc_kvlog_put(l, k, strlen(k), i, "value", 5), 0);
    }
    cc_kvlog_close(l);
    uint64_t before = file_size(p);
    /* 第 1 次读（文件头）成功，第 2 次（记录缓冲）起失败 */
    cc_fileio_test_faults(1, -1, -1);
    l = NULL;
    CHECK_INT(cc_kvlog_open(p, &l, NULL), CC_ERR_IO);
    CHECK(l == NULL);
    cc_fileio_test_faults(-1, -1, -1);
    CHECK_INT(file_size(p), before);
    cc_kvlog_stats st;
    CHECK_INT(cc_kvlog_open(p, &l, &st), 0);
    CHECK_INT(cc_kvlog_count(l), 100);
    CHECK_INT(st.truncated, 0);
    cc_kvlog_close(l);
}

/* 文件头全零（创建后断电）：补写文件头，后面的记录照常回放 */
void test_kvlog_zero_header(void) {
    fresh_dir();
    char p[1100];
    path_in(p, sizeof p, "z.log");
    cc_kvlog *l = NULL;
    CHECK_INT(cc_kvlog_open(p, &l, NULL), 0);
    if (!l) return;
    CHECK_INT(cc_kvlog_put(l, "a", 1, 1, "x", 1), 0);
    CHECK_INT(cc_kvlog_put(l, "b", 1, 2, "y", 1), 0);
    cc_kvlog_close(l);
    cc_file *f = NULL;
    CHECK_INT(cc_file_open(p, &f), 0);
    if (f) {
        uint8_t zero[8] = { 0 };
        CHECK_INT(cc_file_write_at(f, 0, zero, 8), 0);
        cc_file_close(f);
    }
    CHECK_INT(cc_kvlog_open(p, &l, NULL), 0);
    if (!l) return;
    CHECK_INT(cc_kvlog_count(l), 2);
    CHECK(value_is(l, "b", "y"));
    cc_kvlog_close(l);
    /* 只有部分为零的头仍是不认识的格式：不动文件 */
    CHECK_INT(cc_file_open(p, &f), 0);
    if (f) {
        CHECK_INT(cc_file_write_at(f, 0, "CC\0\0", 4), 0);
        cc_file_close(f);
    }
    CHECK_INT(cc_kvlog_open(p, &l, NULL), CC_ERR_FORMAT);
}

/* 自动压实失败：写入照样成功、数据不丢；退避，不会每次写都重试整份重写 */
void test_kvlog_compaction_failure(void) {
    fresh_dir();
    char p[1100];
    path_in(p, sizeof p, "c.log");
    cc_kvlog *l = NULL;
    CHECK_INT(cc_kvlog_open(p, &l, NULL), 0);
    if (!l) return;
    static char big[32 * 1024];
    memset(big, 'v', sizeof big);
    /* 压实要读旧值；普通写入不读文件。读一律失败 → 每次压实都失败 */
    cc_fileio_test_faults(0, -1, -1);
    int bad = 0;
    for (int i = 0; i < 200; i++) {
        big[0] = (char)('a' + i % 26);
        if (cc_kvlog_put(l, "same", 4, i, big, sizeof big) != 0) bad++;
    }
    int attempts = cc_fileio_test_fault_hits();
    cc_fileio_test_faults(-1, -1, -1);
    CHECK_INT(bad, 0);
    printf("  压实失败退避：200 次写入（垃圾约 6.4 MB）中尝试压实 %d 次\n", attempts);
    CHECK(attempts >= 1 && attempts <= 4);
    CHECK_INT(cc_kvlog_count(l), 1);
    CHECK_INT(cc_kvlog_compact(l), 0); /* 故障解除后显式压实成功 */
    cc_kvlog_close(l);
    CHECK_INT(cc_kvlog_open(p, &l, NULL), 0);
    if (!l) return;
    char *v = NULL;
    size_t vn = 0;
    CHECK_INT(cc_kvlog_get(l, "same", 4, &v, &vn, NULL), 0);
    CHECK_INT(vn, sizeof big);
    CHECK(v && v[0] == (char)('a' + 199 % 26));
    free(v);
    CHECK(file_size(p) < 40 * 1024);
    cc_kvlog_close(l);
}

/* 写到一半失败、截断也失败：句柄作废，之后一律报错；已提交的记录不受影响 */
void test_kvlog_write_and_truncate_fail(void) {
    fresh_dir();
    char p[1100];
    path_in(p, sizeof p, "w.log");
    cc_kvlog *l = NULL;
    CHECK_INT(cc_kvlog_open(p, &l, NULL), 0);
    if (!l) return;
    CHECK_INT(cc_kvlog_put(l, "keep", 4, 1, "ok", 2), 0);
    cc_fileio_test_faults(-1, 0, 0);
    CHECK_INT(cc_kvlog_put(l, "lost", 4, 2, "x", 1), CC_ERR_IO);
    cc_fileio_test_faults(-1, -1, -1);
    CHECK_INT(cc_kvlog_put(l, "after", 5, 3, "y", 1), CC_ERR_IO); /* 不能在残骸前继续写 */
    cc_kvlog_close(l);
    CHECK_INT(cc_kvlog_open(p, &l, NULL), 0);
    if (!l) return;
    CHECK_INT(cc_kvlog_count(l), 1);
    CHECK(value_is(l, "keep", "ok"));
    cc_kvlog_close(l);
}

/* 账号目录独占：第二个实例打开返回 BUSY；打开期间不能删除账号 */
void test_store_lock(void) {
    const char *root = fresh_dir();
    cc_store *a = NULL, *b = NULL;
    CHECK_INT(cc_store_open(root, "u1", &a), 0);
    CHECK_INT(cc_store_open(root, "u1", &b), CC_ERR_BUSY);
    CHECK(b == NULL);
    CHECK_INT(cc_store_open(root, "u2", &b), 0); /* 别的账号不受影响 */
    cc_store_close(b);
    CHECK_INT(cc_store_write(a, "draft", "d", 1), 0);
    CHECK_INT(cc_store_delete_account(root, "u1"), CC_ERR_BUSY);
    char *data = NULL;
    size_t n = 0;
    CHECK_INT(cc_store_read(a, "draft", &data, &n), 0); /* 没有被删 */
    free(data);
    cc_store_close(a);
    CHECK_INT(cc_store_open(root, "u1", &b), 0); /* 关闭后可再打开 */
    cc_store_close(b);
    CHECK_INT(cc_store_delete_account(root, "u1"), 0);
}

/* 只读文件也能 read_all（导出日志、读 FORMAT 时用） */
void test_file_read_all_readonly(void) {
    fresh_dir();
    char p[1100];
    path_in(p, sizeof p, "ro.txt");
    CHECK_INT(cc_file_write_atomic(p, "hola", 4), 0);
#ifdef _WIN32
    wchar_t w[1200];
    MultiByteToWideChar(CP_UTF8, 0, p, -1, w, 1200);
    SetFileAttributesW(w, FILE_ATTRIBUTE_READONLY);
#else
    chmod(p, 0444);
#endif
    char *data = NULL;
    size_t n = 0;
    CHECK_INT(cc_file_read_all(p, 0, &data, &n), 0);
    CHECK_STR(data, "hola");
    free(data);
    /* 正被另一个句柄写着的文件也能读 */
    char q[1100];
    path_in(q, sizeof q, "busy.log");
    cc_file *f = NULL;
    CHECK_INT(cc_file_open(q, &f), 0);
    if (f) {
        CHECK_INT(cc_file_write_at(f, 0, "abc", 3), 0);
        CHECK_INT(cc_file_read_all(q, 0, &data, &n), 0);
        CHECK_STR(data, "abc");
        free(data);
        cc_file_close(f);
    }
    CHECK_INT(cc_path_remove_tree(g_dir), 0); /* 含只读文件的目录也能删 */
    CHECK(!cc_path_exists(g_dir));
}

/* 删除目录树时，顶层本身是目录链接（POSIX 符号链接 / Windows 目录联接）：只删链接，不进入目标 */
void test_remove_tree_top_link(void) {
    fresh_dir();
    char target[1100], link[1100], keep[1200];
    path_in(target, sizeof target, "target");
    path_in(link, sizeof link, "link");
    CHECK_INT(cc_path_mkdirs(target), 0);
    snprintf(keep, sizeof keep, "%s" SEP "keep.txt", target);
    CHECK_INT(cc_file_write_atomic(keep, "k", 1), 0);
#ifdef _WIN32
    char cmd[2600];
    snprintf(cmd, sizeof cmd, "cmd /c mklink /J \"%s\" \"%s\" >NUL", link, target);
    int made = system(cmd) == 0;
#else
    int made = symlink(target, link) == 0;
#endif
    CHECK(made);
    if (!made) return;
    CHECK(cc_path_is_link(link));
    CHECK(!cc_path_is_link(target));
    CHECK_INT(cc_path_remove_tree(link), 0);
    CHECK(!cc_path_exists(link));
    CHECK(cc_path_exists(keep)); /* 目标里的文件还在 */

    /* 账号目录本身是链接：删除账号只删链接，目标里的文件（含 LOCK 以外的一切）都在 */
    cc_store *s = NULL;
    CHECK_INT(cc_store_open(g_dir, "u_link", &s), 0);
    if (!s) return;
    char adir[1100];
    snprintf(adir, sizeof adir, "%s", cc_store_dir(s));
    cc_store_close(s);
    CHECK_INT(cc_path_remove_tree(adir), 0);
#ifdef _WIN32
    snprintf(cmd, sizeof cmd, "cmd /c mklink /J \"%s\" \"%s\" >NUL", adir, target);
    made = system(cmd) == 0;
#else
    made = symlink(target, adir) == 0;
#endif
    CHECK(made);
    if (!made) return;
    CHECK_INT(cc_store_delete_account(g_dir, "u_link"), 0);
    CHECK(!cc_path_exists(adir));
    CHECK(cc_path_exists(keep));
    char tlock[1200];
    snprintf(tlock, sizeof tlock, "%s" SEP "LOCK", target);
    CHECK(!cc_path_exists(tlock)); /* 没有经链接在目标里建锁文件或删东西 */
}

/* 删除账号后不留墓碑；之后同名账号可以重新打开（新目录） */
static int count_tomb(void *user, const char *name, uint64_t size, bool is_dir) {
    (void)size;
    (void)is_dir;
    if (strstr(name, ".del-")) (*(int *)user)++;
    return 0;
}

void test_store_delete_no_tombstone(void) {
    fresh_dir();
    cc_store *s = NULL;
    CHECK_INT(cc_store_open(g_dir, "u_del", &s), 0);
    if (!s) return;
    CHECK_INT(cc_store_write(s, "draft", "x", 1), 0);
    char adir[1100], parent[1100];
    snprintf(adir, sizeof adir, "%s", cc_store_dir(s));
    cc_store_close(s);
    CHECK_INT(cc_store_delete_account(g_dir, "u_del"), 0);
    CHECK(!cc_path_exists(adir));
    snprintf(parent, sizeof parent, "%s" SEP "accounts", g_dir);
    int tombs = 0;
    cc_dir_list(parent, count_tomb, &tombs);
    CHECK_INT(tombs, 0);
    CHECK_INT(cc_store_open(g_dir, "u_del", &s), 0);
    char *d = NULL;
    size_t n = 0;
    if (s) {
        CHECK_INT(cc_store_read(s, "draft", &d, &n), 1);
        free(d);
        cc_store_close(s);
    }
}

/* 第五轮复核：以前删除失败或崩溃留下的墓碑，再删一次时要清掉；清不掉就不能报成功 */
void test_store_delete_leftover_tomb(void) {
    fresh_dir();
    cc_store *s = NULL;
    CHECK_INT(cc_store_open(g_dir, "u_tomb", &s), 0);
    if (!s) return;
    char adir[1100], tomb[1200], f[1300], sub[1300], parent[1100];
    snprintf(adir, sizeof adir, "%s", cc_store_dir(s));
    cc_store_close(s);
    snprintf(tomb, sizeof tomb, "%s.del-0123456789abcdef", adir);
    snprintf(sub, sizeof sub, "%s" SEP "sub", tomb);
    CHECK_INT(cc_path_mkdirs(sub), 0);
    snprintf(f, sizeof f, "%s" SEP "secret.dat", sub);
    CHECK_INT(cc_file_write_atomic(f, "SECRET", 6), 0);
    /* 别的账号的墓碑不碰 */
    char other[1200];
    snprintf(other, sizeof other, "%sx.del-0123456789abcdef", adir);
    CHECK_INT(cc_path_mkdirs(other), 0);
#ifndef _WIN32
    /* 删不掉（目录没有写权限）：账号目录在不在都要报错 */
    CHECK_INT(chmod(sub, 0500), 0);
    CHECK(cc_store_delete_account(g_dir, "u_tomb") != 0);
    CHECK(cc_store_delete_account(g_dir, "u_tomb") != 0);
    CHECK(cc_path_exists(f));
    chmod(sub, 0700);
#endif
    CHECK_INT(cc_store_delete_account(g_dir, "u_tomb"), 0);
    CHECK(!cc_path_exists(tomb));
    CHECK(!cc_path_exists(adir));
    CHECK(cc_path_exists(other));
    snprintf(parent, sizeof parent, "%s" SEP "accounts", g_dir);
    int tombs = 0;
    cc_dir_list(parent, count_tomb, &tombs);
    CHECK_INT(tombs, 1);
    /* 结尾带分隔符的路径也能整棵删掉（Windows 加 \\?\ 前缀后不再折叠分隔符） */
    char tail[1300];
    snprintf(tail, sizeof tail, "%s" SEP "a" SEP "b", g_dir);
    CHECK_INT(cc_path_mkdirs(tail), 0);
    snprintf(tail, sizeof tail, "%s" SEP "a" SEP, g_dir);
    CHECK_INT(cc_path_remove_tree(tail), 0);
    tail[strlen(tail) - 1] = 0;
    CHECK(!cc_path_exists(tail));
}

/* 长路径：数据目录本身超过 260 个字符、且路径里带 .. 段（Windows 上靠规范化 + \\?\ 前缀）；
 * 打开、写、读、日志、删除账号都要正常 */
void test_store_long_path(void) {
    fresh_dir();
    char data[1200];
    int n = snprintf(data, sizeof data, "%s" SEP "x" SEP ".." SEP, g_dir);
    for (int i = 0; i < 3; i++) {
        n += snprintf(data + n, sizeof data - (size_t)n, "%s", "dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd");
        if (i < 2) n += snprintf(data + n, sizeof data - (size_t)n, SEP);
    }
    CHECK(strlen(data) > 300);
    const char *acct = "a-very-long-account-name-that-forces-hex-encoding-because-of-UPPER-and-length-0123456789";
    cc_store *s = NULL;
    CHECK_INT(cc_store_open(data, acct, &s), 0);
    if (!s) return;
    CHECK(strlen(cc_store_dir(s)) > 360);
    CHECK_INT(cc_store_write(s, "a-small-file-name-that-is-also-quite-long-to-push-the-total-length", "v", 1), 0);
    char *d = NULL;
    size_t dn = 0;
    CHECK_INT(cc_store_read(s, "a-small-file-name-that-is-also-quite-long-to-push-the-total-length", &d, &dn), 0);
    CHECK(d && dn == 1 && d[0] == 'v');
    free(d);
    cc_kvlog *l = NULL;
    CHECK_INT(cc_store_open_log(s, "Room-With-Uppercase-And-A-Long-Name-0123456789", &l, NULL), 0);
    if (l) {
        CHECK_INT(cc_kvlog_put(l, "k", 1, 0, "v", 1), 0);
        cc_kvlog_close(l);
    }
    cc_store_close(s);
    CHECK_INT(cc_store_delete_account(data, acct), 0);
    CHECK_INT(cc_store_open(data, acct, &s), 0);
    if (s) {
        CHECK_INT(cc_store_read(s, "a-small-file-name-that-is-also-quite-long-to-push-the-total-length", &d, &dn), 1);
        cc_store_close(s);
    }
    CHECK_INT(cc_path_remove_tree(g_dir), 0);
    CHECK(!cc_path_exists(g_dir));
}
