/* 缓存统计与清理（022 T050 核心部分）：目录规则与清理边界（不碰账号目录下的其他文件、上传临时文件只删旧的）、
 * 自动下载位置的稳定性。经核心的异步命令与图片缓存联动见 tests/test_img.c 的 test_cache_core。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../include/chatly_core.h"
#include "../src/cachemgmt.h"
#include "../src/fileio.h"
#include "test.h"

#ifdef _WIN32
#define SEP "\\"
#else
#include <sys/time.h>
#define SEP "/"
#endif

static void put(const char *dir, const char *rel, size_t n) {
    char p[1400];
    snprintf(p, sizeof p, "%s" SEP "%s", dir, rel);
    char *slash = strrchr(p, SEP[0]);
    if (slash) {
        *slash = 0;
        cc_path_mkdirs(p);
        *slash = SEP[0];
    }
    char *buf = calloc(1, n + 1);
    memset(buf, 'x', n);
    CHECK_INT(cc_file_write_atomic(p, buf, n), 0);
    free(buf);
}

void test_cachemgmt_scan_clear(void) {
    char dir[1024];
    snprintf(dir, sizeof dir, "%s" SEP ".." SEP "cachemgmt-test", t_fixtures_dir);
    cc_path_remove_tree(dir);
    CHECK_INT(cc_path_mkdirs(dir), 0);
    put(dir, "dl-cache" SEP "files" SEP "aa" SEP "a.pdf", 100);
    put(dir, "dl-cache" SEP "files" SEP "bb" SEP "b.jpg", 50);
    put(dir, "dl-cache" SEP "media" SEP "cc" SEP "v.mp4", 400);
    put(dir, "upload-tmp" SEP "new.jpg", 7);
    put(dir, "upload-tmp" SEP "old.jpg", 9);
    put(dir, "chatly.db", 1000); /* 模拟本地数据库与偏好：任何类别清理都不能动 */
    put(dir, "prefs.json", 20);
#ifndef _WIN32
    char old[1400];
    snprintf(old, sizeof old, "%s" SEP "upload-tmp" SEP "old.jpg", dir);
    struct timeval tv[2] = { { 1000000000, 0 }, { 1000000000, 0 } };
    CHECK_INT(utimes(old, tv), 0);
#endif
    cc_cm_stats s;
    cc_cm_scan(NULL, dir, &s);
    CHECK_INT((int)s.downloads, 150);
    CHECK_INT((int)s.media, 400);
    CHECK_INT((int)s.other, 16);
    CHECK_INT((int)s.images, 0);
    char *j = cc_cm_json(&s, -1);
    CHECK_STR(j, "{\"images\":0,\"downloads\":150,\"media\":400,\"stickers\":0,\"other\":16,\"asr\":0,\"total\":566}");
    free(j);

    cc_cm_stats after;
    /* 只清下载：语音视频与其他不动 */
    CHECK_INT((int)cc_cm_clear(NULL, dir, CC_CM_DOWNLOADS, &after), 150);
    CHECK_INT((int)after.downloads, 0);
    CHECK_INT((int)after.media, 400);
    /* 清其他：只删旧的，10 分钟内的留着（上传可能正在用） */
#ifndef _WIN32
    CHECK_INT((int)cc_cm_clear(NULL, dir, CC_CM_OTHER, &after), 9);
    CHECK_INT((int)after.other, 7);
#endif
    /* 全部清理：数据库与偏好还在 */
    cc_cm_clear(NULL, dir, CC_CM_ALL, &after);
    CHECK_INT((int)after.media, 0);
    char p[1400];
    snprintf(p, sizeof p, "%s" SEP "chatly.db", dir);
    CHECK(cc_path_exists(p));
    snprintf(p, sizeof p, "%s" SEP "prefs.json", dir);
    CHECK(cc_path_exists(p));
    /* 没有账号目录：只统计图片管线（这里为空） */
    cc_cm_scan(NULL, NULL, &s);
    CHECK_INT((int)s.downloads + (int)s.media + (int)s.other, 0);
    cc_path_remove_tree(dir);
}

void test_cachemgmt_item_dir(void) {
    char a[600], b[600], c[600], d[600];
    CHECK(cc_cm_item_dir("/acct", "r1", "k1", false, a, sizeof a));
    CHECK(cc_cm_item_dir("/acct", "r1", "k1", false, b, sizeof b));
    CHECK_STR(a, b); /* 稳定 */
    CHECK(cc_cm_item_dir("/acct", "r1", "k2", false, c, sizeof c));
    CHECK(strcmp(a, c) != 0);
    CHECK(cc_cm_item_dir("/acct", "r1k", "1", false, d, sizeof d)); /* room 与 key 的拼接不混淆 */
    CHECK(strcmp(a, d) != 0);
    CHECK(strstr(a, "dl-cache" SEP "files" SEP) != NULL);
    CHECK(cc_cm_item_dir("/acct", "r1", "k1", true, b, sizeof b));
    CHECK(strstr(b, "dl-cache" SEP "media" SEP) != NULL);
    CHECK(!cc_cm_item_dir("/acct", "", "k1", false, a, sizeof a));
    CHECK(!cc_cm_item_dir("/acct", "r1", "k1", false, a, 10)); /* 缓冲区太小 */
    /* 找已下载的文件：目录里放了才算 */
    char base[1024], found[1400];
    snprintf(base, sizeof base, "%s" SEP ".." SEP "cachemgmt-find", t_fixtures_dir);
    cc_path_remove_tree(base);
    CHECK(!cc_cm_find(base, "r1", "k1", "a.pdf", found, sizeof found));
    CHECK(cc_cm_item_dir(base, "r1", "k1", true, a, sizeof a));
    snprintf(c, sizeof c, "%s" SEP "v.mp4", a);
    put(a, "v.mp4", 3);
    CHECK(cc_cm_find(base, "r1", "k1", "v.mp4", found, sizeof found));
    CHECK_STR(found, c);
    cc_path_remove_tree(base);
}
