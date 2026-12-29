/* 最小 zip 写入（见 zipw.h）。格式依据 PKWARE APPNOTE 6.3：本地文件头 + 数据，末尾中央目录与结束记录。 */
#include "zipw.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "chatly_core.h"
#include "crypto.h"
#include "fileio.h"

typedef struct {
    char *name;
    uint32_t crc, size, offset;
    uint16_t dtime, ddate;
} zentry;

struct cc_zip {
    char *path;
    cc_file *f;
    uint64_t pos;
    zentry *e;
    size_t n, cap;
};

static void le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}
static void le32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static void dos_time(time_t t, uint16_t *dtime, uint16_t *ddate) {
    struct tm tm;
#ifdef _WIN32
    if (localtime_s(&tm, &t) != 0) memset(&tm, 0, sizeof tm);
#else
    if (!localtime_r(&t, &tm)) memset(&tm, 0, sizeof tm);
#endif
    int year = tm.tm_year + 1900;
    if (year < 1980) { /* DOS 时间从 1980 年起 */
        *dtime = 0;
        *ddate = (1 << 5) | 1;
        return;
    }
    *dtime = (uint16_t)(tm.tm_hour << 11 | tm.tm_min << 5 | tm.tm_sec / 2);
    *ddate = (uint16_t)((year - 1980) << 9 | (tm.tm_mon + 1) << 5 | tm.tm_mday);
}

static bool name_ok(const char *name) {
    size_t n = strlen(name);
    if (n == 0 || n > 0xFFFF || name[0] == '/' || name[n - 1] == '/' || strchr(name, '\\')) return false;
    for (const char *p = name; *p;) {
        const char *seg = p;
        while (*p && *p != '/') p++;
        size_t sl = (size_t)(p - seg);
        if (sl == 0 || (sl == 2 && seg[0] == '.' && seg[1] == '.')) return false;
        if (*p == '/') p++;
    }
    return true;
}

static int put(cc_zip *z, const void *p, size_t n) {
    if (z->pos + n > 0xFFFFFFFFu) return CC_ERR_TOO_BIG;
    int rc = cc_file_write_at(z->f, z->pos, p, n);
    if (rc == 0) z->pos += n;
    return rc;
}

int cc_zip_create(const char *path, cc_zip **out) {
    *out = NULL;
    cc_zip *z = calloc(1, sizeof *z);
    if (!z) return CC_ERR_NOMEM;
    size_t pl = strlen(path);
    z->path = malloc(pl + 1);
    if (!z->path) {
        free(z);
        return CC_ERR_NOMEM;
    }
    memcpy(z->path, path, pl + 1);
    int rc = cc_file_open(path, &z->f);
    if (rc == 0) rc = cc_file_truncate(z->f, 0);
    if (rc != 0) {
        cc_file_close(z->f);
        free(z->path);
        free(z);
        return rc;
    }
    *out = z;
    return 0;
}

int cc_zip_add(cc_zip *z, const char *name, const void *data, size_t n, time_t mtime) {
    if (!z || !name || !name_ok(name) || (!data && n)) return CC_ERR_INVALID;
    if (z->n >= 0xFFFE || n > 0xFFFFFFFFu) return CC_ERR_TOO_BIG;
    if (z->n == z->cap) {
        size_t nc = z->cap ? z->cap * 2 : 16;
        zentry *ne = realloc(z->e, nc * sizeof *ne);
        if (!ne) return CC_ERR_NOMEM;
        z->e = ne;
        z->cap = nc;
    }
    size_t nl = strlen(name);
    zentry *e = &z->e[z->n];
    e->name = malloc(nl + 1);
    if (!e->name) return CC_ERR_NOMEM;
    memcpy(e->name, name, nl + 1);
    e->crc = cc_crc32(0, data, n);
    e->size = (uint32_t)n;
    e->offset = (uint32_t)z->pos;
    dos_time(mtime, &e->dtime, &e->ddate);
    if (z->pos > 0xFFFFFFFFu - 30 - nl - n) {
        free(e->name);
        return CC_ERR_TOO_BIG;
    }
    uint8_t h[30];
    le32(h, 0x04034b50);     /* 本地文件头 */
    le16(h + 4, 20);         /* 解压所需版本 2.0 */
    le16(h + 6, 1 << 11);    /* 文件名为 UTF-8 */
    le16(h + 8, 0);          /* 存储 */
    le16(h + 10, e->dtime);
    le16(h + 12, e->ddate);
    le32(h + 14, e->crc);
    le32(h + 18, e->size);
    le32(h + 22, e->size);
    le16(h + 26, (uint16_t)nl);
    le16(h + 28, 0);
    int rc = put(z, h, sizeof h);
    if (rc == 0) rc = put(z, name, nl);
    if (rc == 0 && n) rc = put(z, data, n);
    if (rc != 0) {
        free(e->name);
        return rc;
    }
    z->n++;
    return 0;
}

static void free_zip(cc_zip *z) {
    for (size_t i = 0; i < z->n; i++) free(z->e[i].name);
    free(z->e);
    free(z->path);
    free(z);
}

void cc_zip_abort(cc_zip *z) {
    if (!z) return;
    cc_file_close(z->f);
    cc_path_remove(z->path);
    free_zip(z);
}

int cc_zip_finish(cc_zip *z) {
    if (!z) return CC_ERR_INVALID;
    uint64_t cd_start = z->pos;
    int rc = 0;
    for (size_t i = 0; i < z->n && rc == 0; i++) {
        const zentry *e = &z->e[i];
        size_t nl = strlen(e->name);
        uint8_t h[46];
        le32(h, 0x02014b50);     /* 中央目录项 */
        le16(h + 4, 3 << 8 | 20); /* 生成者：UNIX 3，版本 2.0（让解压端按 UNIX 权限位处理） */
        le16(h + 6, 20);
        le16(h + 8, 1 << 11);
        le16(h + 10, 0);
        le16(h + 12, e->dtime);
        le16(h + 14, e->ddate);
        le32(h + 16, e->crc);
        le32(h + 20, e->size);
        le32(h + 24, e->size);
        le16(h + 28, (uint16_t)nl);
        le16(h + 30, 0);         /* 扩展字段长 */
        le16(h + 32, 0);         /* 注释长 */
        le16(h + 34, 0);         /* 起始磁盘 */
        le16(h + 36, 0);         /* 内部属性 */
        le32(h + 38, 0100644u << 16); /* 外部属性：普通文件 0644 */
        le32(h + 42, e->offset);
        rc = put(z, h, sizeof h);
        if (rc == 0) rc = put(z, e->name, nl);
    }
    if (rc == 0) {
        uint8_t eocd[22];
        le32(eocd, 0x06054b50);
        le16(eocd + 4, 0);
        le16(eocd + 6, 0);
        le16(eocd + 8, (uint16_t)z->n);
        le16(eocd + 10, (uint16_t)z->n);
        le32(eocd + 12, (uint32_t)(z->pos - cd_start));
        le32(eocd + 16, (uint32_t)cd_start);
        le16(eocd + 20, 0);
        rc = put(z, eocd, sizeof eocd);
    }
    if (rc == 0) rc = cc_file_sync(z->f);
    cc_file_close(z->f);
    if (rc != 0) cc_path_remove(z->path);
    free_zip(z);
    return rc;
}
