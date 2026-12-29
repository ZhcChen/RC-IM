/* 每账号本地存储目录（见 store.h）。 */
#include "store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chatly_core.h"
#include "crypto.h"
#include "fileio.h"

struct cc_store {
    char *dir;
    cc_file *lock; /* <账号目录>/LOCK 的独占锁：同一账号目录同时只给一个实例用 */
};

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

static bool safe_char(unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'; }

/* Windows 保留设备名（不分大小写，带不带扩展名都保留） */
static bool reserved(const char *n) {
    static const char *names[] = { "con", "prn", "aux", "nul", NULL };
    for (int i = 0; names[i]; i++)
        if (strcmp(n, names[i]) == 0) return true;
    if ((strncmp(n, "com", 3) == 0 || strncmp(n, "lpt", 3) == 0) && n[3] >= '0' && n[3] <= '9' && n[4] == 0) return true;
    return false;
}

void cc_store_encode_name(const char *name, char out[66]) {
    static const char hex[] = "0123456789abcdef";
    size_t n = strlen(name);
    bool plain = n >= 1 && n <= 64 && !reserved(name);
    for (size_t i = 0; plain && i < n; i++) plain = safe_char((unsigned char)name[i]);
    if (plain) {
        memcpy(out, name, n + 1);
        return;
    }
    if (n <= 32) { /* 十六进制：1 + 2n + 1 ≤ 66 字节，正好放进 out[66]（原先写 n <= 40，n 在 33..40 时最多写 82 字节，栈溢出） */
        out[0] = '~';
        for (size_t i = 0; i < n; i++) {
            out[1 + 2 * i] = hex[(unsigned char)name[i] >> 4];
            out[2 + 2 * i] = hex[(unsigned char)name[i] & 15];
        }
        out[1 + 2 * n] = 0;
        return;
    }
    uint8_t d[20];
    cc_sha1(name, n, d);
    out[0] = '=';
    for (int i = 0; i < 20; i++) {
        out[1 + 2 * i] = hex[d[i] >> 4];
        out[2 + 2 * i] = hex[d[i] & 15];
    }
    out[41] = 0;
}

static char *join(const char *a, const char *b, const char *c) {
    size_t la = strlen(a), lb = strlen(b), lc = c ? strlen(c) : 0;
    char *p = malloc(la + 1 + lb + lc + 1);
    if (!p) return NULL;
    memcpy(p, a, la);
    memcpy(p + la, SEP, 1);
    memcpy(p + la + 1, b, lb);
    if (lc) memcpy(p + la + 1 + lb, c, lc);
    p[la + 1 + lb + lc] = 0;
    return p;
}

static char *account_dir(const char *data_dir, const char *account) {
    char enc[66];
    cc_store_encode_name(account, enc);
    char *accounts = join(data_dir, "accounts", NULL);
    char *dir = accounts ? join(accounts, enc, NULL) : NULL;
    free(accounts);
    return dir;
}

static char *file_for(const cc_store *s, const char *name, const char *ext) {
    char enc[66];
    cc_store_encode_name(name, enc);
    return join(s->dir, enc, ext);
}

/* 读 FORMAT：返回版本号；不存在返回 0；内容不认识返回 -1 */
static int read_format(const char *path) {
    char *data = NULL;
    size_t n = 0;
    if (cc_file_read_all(path, 256, &data, &n) != 0) return cc_path_exists(path) ? -1 : 0;
    int v = -1;
    if (strncmp(data, "chatly-store ", 13) == 0) {
        char *end = NULL;
        long x = strtol(data + 13, &end, 10);
        if (end != data + 13 && x > 0 && x < 1000000) v = (int)x;
    }
    free(data);
    return v;
}

int cc_store_open(const char *data_dir, const char *account, cc_store **out) {
    *out = NULL;
    if (!data_dir || !*data_dir || !account || !*account) return CC_ERR_INVALID;
    cc_store *s = calloc(1, sizeof *s);
    if (!s) return CC_ERR_NOMEM;
    s->dir = account_dir(data_dir, account);
    char *fmt = s->dir ? join(s->dir, "FORMAT", NULL) : NULL;
    char *lk = s->dir ? join(s->dir, "LOCK", NULL) : NULL;
    int rc = fmt && lk ? cc_path_mkdirs(s->dir) : CC_ERR_NOMEM;
    if (rc == 0) rc = cc_file_lock(lk, &s->lock); /* 已被占用返回 CC_ERR_BUSY */
    free(lk);
    if (rc == 0) {
        int v = read_format(fmt);
        if (v < 0 || v > CC_STORE_FORMAT) {
            rc = CC_ERR_FORMAT; /* 更新版本或损坏：不动目录里的任何文件 */
        } else if (v < CC_STORE_FORMAT) {
            /* 新目录（v == 0）；将来的旧格式升级在这里按版本逐级进行 */
            char line[32];
            int ln = snprintf(line, sizeof line, "chatly-store %d\n", CC_STORE_FORMAT);
            rc = cc_file_write_atomic(fmt, line, (size_t)ln);
        }
    }
    free(fmt);
    if (rc != 0) {
        cc_file_close(s->lock);
        free(s->dir);
        free(s);
        return rc;
    }
    *out = s;
    return 0;
}

void cc_store_close(cc_store *s) {
    if (!s) return;
    cc_file_close(s->lock);
    free(s->dir);
    free(s);
}

const char *cc_store_dir(const cc_store *s) { return s ? s->dir : NULL; }

int cc_store_open_log(cc_store *s, const char *name, cc_kvlog **out, cc_kvlog_stats *stats) {
    *out = NULL;
    if (!s || !name || !*name) return CC_ERR_INVALID;
    char *p = file_for(s, name, ".log");
    if (!p) return CC_ERR_NOMEM;
    int rc = cc_kvlog_open(p, out, stats);
    free(p);
    return rc;
}

int cc_store_remove_log(cc_store *s, const char *name) {
    if (!s || !name || !*name) return CC_ERR_INVALID;
    char *p = file_for(s, name, ".log");
    if (!p) return CC_ERR_NOMEM;
    int rc = cc_path_remove(p);
    free(p);
    return rc;
}

int cc_store_write(cc_store *s, const char *name, const void *data, size_t n) {
    if (!s || !name || !*name || (!data && n)) return CC_ERR_INVALID;
    char *p = file_for(s, name, ".dat");
    if (!p) return CC_ERR_NOMEM;
    int rc = cc_file_write_atomic(p, data, n);
    free(p);
    return rc;
}

int cc_store_read_max(cc_store *s, const char *name, size_t max, char **data, size_t *n) {
    *data = NULL;
    *n = 0;
    if (!s || !name || !*name) return CC_ERR_INVALID;
    char *p = file_for(s, name, ".dat");
    if (!p) return CC_ERR_NOMEM;
    int rc = cc_path_exists(p) ? cc_file_read_all(p, max, data, n) : 1;
    free(p);
    return rc;
}

int cc_store_read(cc_store *s, const char *name, char **data, size_t *n) {
    return cc_store_read_max(s, name, 0, data, n);
}

int cc_store_rename(cc_store *s, const char *from, const char *to) {
    if (!s || !from || !*from || !to || !*to) return CC_ERR_INVALID;
    char *a = file_for(s, from, ".dat"), *b = file_for(s, to, ".dat");
    int rc = a && b ? cc_path_replace(a, b) : CC_ERR_NOMEM;
    free(a);
    free(b);
    return rc;
}

int cc_store_remove(cc_store *s, const char *name) {
    if (!s || !name || !*name) return CC_ERR_INVALID;
    char *p = file_for(s, name, ".dat");
    if (!p) return CC_ERR_NOMEM;
    int rc = cc_path_remove(p);
    free(p);
    return rc;
}

/* 清掉这个账号以前删除时留下的墓碑 <dir>.del-*（删除中途失败或进程崩溃留下的）。
 * 任何一个删不掉返回错误：调用方不能报“已删除” */
typedef struct {
    char *parent;
    const char *prefix; /* "<账号目录名>.del-" */
    size_t plen;
    int rc;
} tomb_ctx;

static int sweep_entry(void *user, const char *name, uint64_t size, bool is_dir) {
    (void)size;
    (void)is_dir;
    tomb_ctx *c = (tomb_ctx *)user;
    if (strncmp(name, c->prefix, c->plen) != 0) return 0;
    char *p = join(c->parent, name, NULL);
    int rc = p ? cc_path_remove_tree(p) : CC_ERR_NOMEM;
    if (rc != 0 && p && !cc_path_exists(p) && !cc_path_is_link(p)) rc = 0; /* 另一个实例同时删掉了它 */
    free(p);
    if (rc != 0 && c->rc == 0) c->rc = rc;
    return 0;
}

static int sweep_tombs(const char *dir) {
    size_t dl = strlen(dir);
    size_t cut = dl;
    while (cut > 0 && dir[cut - 1] != '/' && dir[cut - 1] != '\\') cut--;
    if (cut == 0 || cut == dl) return 0;
    tomb_ctx c = { 0 };
    c.parent = malloc(cut);
    char *prefix = malloc(dl - cut + 6);
    if (!c.parent || !prefix) {
        free(c.parent);
        free(prefix);
        return CC_ERR_NOMEM;
    }
    memcpy(c.parent, dir, cut - 1);
    c.parent[cut - 1] = 0;
    memcpy(prefix, dir + cut, dl - cut);
    memcpy(prefix + dl - cut, ".del-", 6);
    c.prefix = prefix;
    c.plen = dl - cut + 5;
    int lr = cc_path_exists(c.parent) ? cc_dir_list(c.parent, sweep_entry, &c) : 0;
    int rc = c.rc ? c.rc : lr;
    free(c.parent);
    free(prefix);
    return rc;
}

#ifdef _WIN32
/* 删除账号目录里除 LOCK 以外的全部条目 */
typedef struct {
    const char *dir;
    int rc;
} purge_ctx;

static int purge_entry(void *user, const char *name, uint64_t size, bool is_dir) {
    (void)size;
    (void)is_dir;
    purge_ctx *c = (purge_ctx *)user;
    if (strcmp(name, "LOCK") == 0) return 0;
    char *p = join(c->dir, name, NULL);
    int rc = p ? cc_path_remove_tree(p) : CC_ERR_NOMEM;
    free(p);
    if (rc != 0 && c->rc == 0) c->rc = rc;
    return 0;
}
#endif

int cc_store_delete_account(const char *data_dir, const char *account) {
    if (!data_dir || !*data_dir || !account || !*account) return CC_ERR_INVALID;
    char *dir = account_dir(data_dir, account);
    if (!dir) return CC_ERR_NOMEM;
    if (!cc_path_exists(dir) || cc_path_is_link(dir)) {
        /* 不存在，或账号目录本身是链接（悬空或指向别处）：只删链接，不碰目标里的文件 */
        int rc = cc_path_remove_tree(dir);
        int sr = sweep_tombs(dir);
        free(dir);
        return rc ? rc : sr;
    }
    /* 还有实例打开着这个账号就拒绝：POSIX 上打开的句柄会继续写进已删除的文件，Windows 上会删到一半失败。
     * 删除全程持有 LOCK，免得检查之后、删除之前另一个实例恰好打开这个账号 */
    char *lk = join(dir, "LOCK", NULL);
    cc_file *f = NULL;
    int rc = lk ? cc_file_lock(lk, &f) : CC_ERR_NOMEM;
    if (rc == 0) {
#ifdef _WIN32
        /* 持有句柄时目录改不了名、LOCK 也删不掉：持锁删其余内容，再放锁删目录。
         * 放锁之后若另一个实例恰好打开了它，删除失败返回错误，对方拿到的是空账号 */
        purge_ctx c = { dir, 0 };
        int lr = cc_dir_list(dir, purge_entry, &c);
        rc = c.rc ? c.rc : lr;
        cc_file_close(f);
        f = NULL;
        if (rc == 0) rc = cc_path_remove_tree(dir);
#else
        /* 持锁把目录原子改名成墓碑（账号目录名里没有 '.'，不会撞名）再删：
         * 改名之后再打开这个账号的实例会新建目录与新的 LOCK，和墓碑互不相干 */
        uint8_t rnd[8];
        char *tomb = NULL;
        if (cc_random_bytes(rnd, sizeof rnd) == 0) {
            char suffix[24] = ".del-";
            for (size_t i = 0; i < sizeof rnd; i++) snprintf(suffix + 5 + i * 2, 3, "%02x", rnd[i]);
            size_t dl = strlen(dir), sl = strlen(suffix);
            tomb = malloc(dl + sl + 1);
            if (tomb) {
                memcpy(tomb, dir, dl);
                memcpy(tomb + dl, suffix, sl + 1);
            }
        }
        if (!tomb) rc = CC_ERR_NOMEM;
        else if (cc_path_replace(dir, tomb) != 0) rc = CC_ERR_IO;
        else rc = cc_path_remove_tree(tomb);
        free(tomb);
#endif
    }
    cc_file_close(f);
    free(lk);
    if (rc == 0) rc = sweep_tombs(dir);
    free(dir);
    return rc;
}
