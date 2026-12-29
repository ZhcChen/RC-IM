/* TinyASR 离线语音识别与纯 C RFC 1952/1951 gunzip 核心单测。 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../include/chatly_core.h"
#include "../src/asr.h"
#include "../src/crypto.h"
#include "../src/fileio.h"
#include "../src/gunzip.h"
#include "../src/json.h"
#include "test.h"

#ifdef _WIN32
#define SEP "\\"
#include <process.h>
#define GETPID() _getpid()
#else
#define SEP "/"
#include <unistd.h>
#define GETPID() getpid()
#endif

static void asr_tmpdir(char *out, size_t cap, const char *tag) {
    const char *base = getenv("TMPDIR");
    if (!base || !base[0]) base = getenv("TEMP");
    if (!base || !base[0]) base = "/tmp";
    snprintf(out, cap, "%s" SEP "chatly-%s-%d", base, tag, (int)GETPID());
    cc_path_remove_tree(out);
    cc_path_mkdirs(out);
}

/* 构造合法的 RFC 1952 GZIP（stored block，支持验证 header + deflate + CRC-32 + ISIZE） */
static int write_stored_gzip(const char *path, const uint8_t *plain, size_t len, bool corrupt_crc) {
    size_t max_blk = 65535;
    size_t nblk = len == 0 ? 1 : (len + max_blk - 1) / max_blk;
    size_t total = 10 + nblk * 5 + len + 8;
    uint8_t *buf = malloc(total);
    if (!buf) return -1;
    size_t p = 0;
    /* GZIP header (ID1, ID2, CM=8, FLG=0, MTIME=0, XFL=0, OS=255) */
    buf[p++] = 0x1f;
    buf[p++] = 0x8b;
    buf[p++] = 0x08;
    buf[p++] = 0x00;
    buf[p++] = 0; buf[p++] = 0; buf[p++] = 0; buf[p++] = 0;
    buf[p++] = 0; buf[p++] = 0xff;

    size_t off = 0;
    for (size_t b = 0; b < nblk; b++) {
        size_t chunk = len - off;
        if (chunk > max_blk) chunk = max_blk;
        uint8_t bfinal = (b + 1 == nblk) ? 1 : 0;
        buf[p++] = bfinal; /* BTYPE=00 (stored) */
        uint16_t l = (uint16_t)chunk;
        uint16_t nl = (uint16_t)(~l);
        buf[p++] = (uint8_t)(l & 0xff);
        buf[p++] = (uint8_t)(l >> 8);
        buf[p++] = (uint8_t)(nl & 0xff);
        buf[p++] = (uint8_t)(nl >> 8);
        if (chunk > 0) memcpy(buf + p, plain + off, chunk);
        p += chunk;
        off += chunk;
    }

    uint32_t crc = cc_crc32(0, plain, len);
    if (corrupt_crc) crc ^= 0x12345678u;
    uint32_t isz = (uint32_t)len;
    buf[p++] = (uint8_t)(crc & 0xff);
    buf[p++] = (uint8_t)((crc >> 8) & 0xff);
    buf[p++] = (uint8_t)((crc >> 16) & 0xff);
    buf[p++] = (uint8_t)((crc >> 24) & 0xff);
    buf[p++] = (uint8_t)(isz & 0xff);
    buf[p++] = (uint8_t)((isz >> 8) & 0xff);
    buf[p++] = (uint8_t)((isz >> 16) & 0xff);
    buf[p++] = (uint8_t)((isz >> 24) & 0xff);

    int rc = cc_file_write_atomic(path, buf, p);
    free(buf);
    return rc;
}

void test_gunzip_roundtrip(void) {
    char dir[256];
    asr_tmpdir(dir, sizeof dir, "gunzip");
    char gz1[320], out1[320], gz2[320], out2[320], err[128] = { 0 };
    snprintf(gz1, sizeof gz1, "%s" SEP "a.gz", dir);
    snprintf(out1, sizeof out1, "%s" SEP "a.bin", dir);
    snprintf(gz2, sizeof gz2, "%s" SEP "bad.gz", dir);
    snprintf(out2, sizeof out2, "%s" SEP "bad.bin", dir);

    /* 1. 超过 32 KiB 窗口的多块 stored gzip */
    size_t len = 80000;
    uint8_t *plain = malloc(len);
    CHECK(plain != NULL);
    for (size_t i = 0; i < len; i++) plain[i] = (uint8_t)((i * 31 + 7) & 0xff);
    CHECK(write_stored_gzip(gz1, plain, len, false) == 0);
    CHECK(cc_gunzip_file(gz1, out1, err, sizeof err) == 0);

    char *got = NULL;
    size_t got_len = 0;
    CHECK(cc_file_read_all(out1, 1024 * 1024, &got, &got_len) == 0);
    CHECK(got_len == len && memcmp(got, plain, len) == 0);
    free(got);

    /* 2. 损坏 CRC-32 必须拒绝并删除输出 */
    CHECK(write_stored_gzip(gz2, plain, 1024, true) == 0);
    CHECK(cc_gunzip_file(gz2, out2, err, sizeof err) == CC_ERR_CORRUPT);
    CHECK(!cc_path_exists(out2));

    /* 3. 真实固定 Huffman gzip（39 字节 -> 43 字节）与动态 Huffman gzip（104 字节 -> 3364 字节） */
    static const uint8_t fixed_gz[] = {
        0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x13, 0xcb, 0x48, 0xcd, 0xc9, 0xc9, 0x57,
        0x28, 0xc9, 0xcc, 0xab, 0x4c, 0x2c, 0x2e, 0x52, 0xc8, 0xc0, 0xcd, 0x53, 0xe4, 0x02, 0x00, 0x1c,
        0xb6, 0xa9, 0x6a, 0x2b, 0x00, 0x00, 0x00,
    };
    static const uint8_t dyn_gz[] = {
        0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x13, 0xed, 0xcb, 0x37, 0x16, 0x40, 0x40,
        0x00, 0x05, 0xc0, 0xde, 0x29, 0xbe, 0x1b, 0xc8, 0xa1, 0xa7, 0x55, 0xb9, 0x80, 0xb0, 0x32, 0x2b,
        0xad, 0x74, 0x7a, 0xce, 0xe1, 0xfd, 0x7a, 0xde, 0xa4, 0x8d, 0xc0, 0xa2, 0xda, 0xa2, 0x47, 0xbe,
        0xca, 0x73, 0x42, 0x25, 0x2f, 0x74, 0x6a, 0x9c, 0x37, 0xc8, 0x43, 0xac, 0xd8, 0x3f, 0x1e, 0xb2,
        0xe7, 0x46, 0x29, 0x6b, 0x1d, 0x86, 0x69, 0xd9, 0x8e, 0xeb, 0xf9, 0x41, 0x88, 0x94, 0x8f, 0x8f,
        0x8f, 0x8f, 0x8f, 0x8f, 0x8f, 0x8f, 0x8f, 0x8f, 0x8f, 0xef, 0x67, 0x2f, 0x4e, 0x22, 0xed,
        0x05, 0x99, 0x27, 0xef, 0x4d, 0x24, 0x0d, 0x00, 0x00,
    };
    char gz3[320], out3[320], gz4[320], out4[320];
    snprintf(gz3, sizeof gz3, "%s" SEP "fixed.gz", dir);
    snprintf(out3, sizeof out3, "%s" SEP "fixed.txt", dir);
    CHECK(cc_file_write_atomic(gz3, fixed_gz, sizeof fixed_gz) == 0);
    CHECK(cc_gunzip_file(gz3, out3, err, sizeof err) == 0);
    got = NULL;
    got_len = 0;
    CHECK(cc_file_read_all(out3, 4096, &got, &got_len) == 0);
    CHECK(got_len == 43 && strcmp(got, "hello tinyasr hello tinyasr hello tinyasr!\n") == 0);
    free(got);

    snprintf(gz4, sizeof gz4, "%s" SEP "dyn.gz", dir);
    snprintf(out4, sizeof out4, "%s" SEP "dyn.txt", dir);
    CHECK(cc_file_write_atomic(gz4, dyn_gz, sizeof dyn_gz) == 0);
    CHECK(cc_gunzip_file(gz4, out4, err, sizeof err) == 0);
    got = NULL;
    got_len = 0;
    CHECK(cc_file_read_all(out4, 8192, &got, &got_len) == 0);
    CHECK(got_len == 3364 && strncmp(got, "The quick brown fox", 19) == 0 && strcmp(got + 3360, "END\n") == 0);
    free(got);

    free(plain);
    cc_path_remove_tree(dir);
}

void test_asr_pure_and_cache(void) {
    /* 1. 片段 JSON 拼装（含 join=true、标点与段落换行） */
    const char *raw =
        "[["
        "{\"text\":\"Hello\",\"start\":0.1,\"end\":0.4},"
        "{\"text\":\"world\",\"start\":0.5,\"end\":0.8},"
        "{\"text\":\",\",\"start\":0.8,\"end\":0.85,\"join\":true}"
        "],["
        "{\"text\":\"\\n\\n\",\"start\":0.9,\"end\":0.9,\"join\":true},"
        "{\"text\":\"你\",\"start\":1.0,\"end\":1.2,\"join\":true},"
        "{\"text\":\"好\",\"start\":1.2,\"end\":1.4,\"join\":true},"
        "{\"text\":\"！\",\"start\":1.4,\"end\":1.5,\"join\":true}"
        "]]";
    char *assembled = cc_asr_assemble_pieces(raw);
    CHECK(assembled && strcmp(assembled, "Hello world,\n\n你好！") == 0);
    free(assembled);

    /* 2. 候选语言列表与繁简排序、选包与回落（使用与 API /settings/asr-models 完全一致的 name / size 字段） */
    const char *packs_json =
        "["
        "{\"id\":\"es\",\"name\":\"西班牙语\",\"file\":\"es.tzf.gz\",\"size\":100,\"sha256\":\"aa\",\"languages\":[\"es\"],\"enabled\":true},"
        "{\"id\":\"zh\",\"name\":\"中文\",\"file\":\"zh.tzf.gz\",\"size\":200,\"sha256\":\"bb\",\"languages\":[\"zh-Hans\",\"zh-Hant\"],\"enabled\":true},"
        "{\"id\":\"en\",\"name\":\"英语\",\"file\":\"en.tzf.gz\",\"size\":150,\"sha256\":\"cc\",\"languages\":[\"en\"],\"enabled\":true},"
        "{\"id\":\"off\",\"name\":\"停用\",\"file\":\"off.tzf.gz\",\"size\":50,\"sha256\":\"dd\",\"languages\":[\"fr\"],\"enabled\":false}"
        "]";
    cj_doc *doc = cj_read(packs_json, strlen(packs_json), NULL);
    CHECK(doc != NULL);
    const cj_val *packs = cj_doc_get_root(doc);

    char cand[256];
    CHECK(cc_asr_build_candidates(packs, "zh-Hans", cand, sizeof cand));
    CHECK(strncmp(cand, "zh-Hans,zh-Hant,", 16) == 0);
    CHECK(strstr(cand, "fr") == NULL);

    CHECK(cc_asr_build_candidates(packs, "zh-Hant", cand, sizeof cand));
    CHECK(strncmp(cand, "zh-Hant,zh-Hans,", 16) == 0);

    char pf[64], pl[64], sha[64], lang[32];
    uint64_t sz = 0;
    CHECK(cc_asr_select_pack(packs, "ES", "zh-Hans", pf, sizeof pf, pl, sizeof pl, &sz, sha, sizeof sha, lang, sizeof lang));
    CHECK(strcmp(pf, "es.tzf.gz") == 0 && strcmp(lang, "es") == 0 && sz == 100);

    /* 检测到中文且界面是繁体 -> 归一化为 zh-Hant */
    CHECK(cc_asr_select_pack(packs, "zh", "zh-Hant", pf, sizeof pf, pl, sizeof pl, &sz, sha, sizeof sha, lang, sizeof lang));
    CHECK(strcmp(pf, "zh.tzf.gz") == 0 && strcmp(lang, "zh-Hant") == 0);

    /* 检测结果为空 -> 按 UI 语言回落到 es */
    CHECK(cc_asr_select_pack(packs, "", "es", pf, sizeof pf, pl, sizeof pl, &sz, sha, sizeof sha, lang, sizeof lang));
    CHECK(strcmp(pf, "es.tzf.gz") == 0 && strcmp(lang, "es") == 0);
    cj_doc_free(doc);

    /* 3. 模型目录统计与清理 */
    char dir[256];
    asr_tmpdir(dir, sizeof dir, "asrcache");
    cc_asr_host h = { 0 };
    h.data_dir = dir;
    cc_asr *a = cc_asr_eng_new(&h);
    CHECK(a != NULL);
    char mdir[320], dummy[360];
    snprintf(mdir, sizeof mdir, "%s" SEP "asr-models", dir);
    CHECK(cc_path_mkdirs(mdir) == 0);
    snprintf(dummy, sizeof dummy, "%s" SEP "es.tzf", mdir);
    uint8_t payload[512];
    memset(payload, 0x42, sizeof payload);
    CHECK(cc_file_write_atomic(dummy, payload, sizeof payload) == 0);
    CHECK(cc_asr_eng_cache_bytes(a) >= sizeof payload);
    uint64_t freed = cc_asr_eng_cache_clear(a);
    CHECK(freed >= sizeof payload);
    CHECK(cc_asr_eng_cache_bytes(a) == 0);
    cc_asr_eng_free(a);
    cc_path_remove_tree(dir);
}
