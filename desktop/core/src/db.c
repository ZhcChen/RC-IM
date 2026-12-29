/* 账号本地数据层（见 db.h，022 T078）。 */
#include "db.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "thread.h" /* Windows 上带进 winsock2.h 与 windows.h（顺序有要求） */

#ifndef _WIN32
#include <sys/time.h>
#endif

#include "chatly_core.h"
#include "crypto.h"
#include "fileio.h"
#include "json.h"
#include "kvlog.h"
#include "model_json.h"
#include "prefs.h"
#include "store.h"
#include "thread.h"
#include "utf8.h"

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

#define MSG_TAG 'M'
#define ROOM_TAG 'R'
#define LID_LEN 42 /* "local-" + 36 */
#define TR_TOUCH_MS (60 * 60 * 1000) /* 翻译命中后超过这么久才重写最近使用时间（减少写放大） */
#define COMPACT_DELAY_MS 2000 /* 删译文、删会话等之后延后这么久再压实（期间的多次删除合并成一次重写）；测试可调 */
#define RETRY_BASE_MS 1000    /* 压实失败后第一次重试的间隔（之后翻倍）；测试可调 */
#define RETRY_MAX_MS 60000    /* 压实失败后重试的最长间隔 */
#define DRAFTS_RETRY_MAX 64   /* 草稿清空失败后：最多隔这么多次草稿写入才重试一次 */
#define CACHES_CLEAR_MARK "caches-clear"
#define DRAFTS_CLEAR_MARK "drafts-clear"

/* ---------------------------------------------------------------- 结构 */

typedef struct job {
    struct job *next;
    int (*fn)(cc_db *db, void *arg);
    void *arg;
    void (*free_arg)(void *arg);
    int rc;
    bool sync, done;
} job;

typedef struct {
    char *room;
    char *text;
} draft;

typedef struct {
    char *room;
    cc_kvlog *l;
    uint64_t used;
    uint64_t due; /* 压实失败待重试：到期的单调时钟毫秒（0 = 不需要） */
    int fails;
} open_log;

/* 翻译缓存按会话的内存索引：条数与消息时间下界（只增不减的保守下界：下界 > cutoff 时该会话没有要删的译文，不必扫描与读值） */
typedef struct {
    char *room;
    size_t rl;
    size_t n;
    int64_t min_us;
    bool min_known;
} tr_room;

typedef struct {
    char *room, *id;
    int64_t sort;
} rd_ent;

struct cc_db {
    cc_store *store;
    /* 存储线程与队列（qmu 保护） */
    cc_thread th;
    cc_mutex qmu;
    cc_cond qcv, donecv;
    job *head, *tail;
    bool stop;
    int async_err;
    /* 只由存储线程访问（打开时在启动线程前初始化） */
    cc_kvlog *chats, *rooms, *outbox, *drafts, *tr;
    open_log logs[CC_DB_OPEN_LOGS];
    uint64_t tick;
    int64_t chats_validated;
    uint64_t last_wall;
    bool crash_after_confirm;
    bool scrub_pending;        /* 切到非持久化后还没清干净（meta.dat 同名字段）：打开时与再次 set_persist(false) 时重试 */
    bool drafts_clear_pending; /* 草稿清空没有完成（磁盘上有 drafts-clear.dat 标记） */
    int drafts_retry_wait, drafts_retry_skip; /* 草稿清空失败后的重试退避（按草稿写入次数计） */
    bool caches_clear_pending; /* 手动退出的缓存清理没有完成（磁盘上有 caches-clear.dat 标记） */
    bool caches_clear_full;    /* 本实例手动退出当场的清理没完成：关闭时的重试仍全删（含待发行；退出后不会再有新写入） */
    /* 延后或待重试的压实：到期的单调时钟毫秒（0 = 不需要）与连续失败次数 */
    uint64_t tr_due, chats_due;
    int tr_fails, chats_fails;
    tr_room *tri; /* 翻译按会话的索引（按 room 排序）；tri_ready 为 false 时下次用到再从键重建 */
    size_t ntri, captri;
    bool tri_ready;
    /* 翻译日志不可用（句柄丢了且重开失败）或删除出错时没删成的会话：句柄可用后删掉这些会话的全部译文（宁可多删） */
    char **trp;
    size_t ntrp, captrp;
    uint32_t compact_delay_ms, retry_base_ms; /* 延后压实与重试退避的时间（测试可调） */
    int fail_removes, fail_log_opens; /* 测试用故障注入：之后这么多次删文件 / 打开日志失败 */
    cc_db_test_fault_set fx;          /* 测试用故障注入（压实、句柄丢失、清零兜底、标记写入） */
    cc_db_test_counters cnt;          /* 测试用计数 */
    /* 内存镜像（mmu 保护）；持 mmu 时可以再取 qmu（排队），反过来不行 */
    cc_mutex mmu;
    bool persist;
    draft *dr;
    size_t ndr, capdr;
    cc_account_prefs *ap;
    bool ap_queued;
    /* 本人末条已读的内存镜像（mmu 保护）：每个会话最近一条带 status "read" 的消息，由写入服务端行时顺带维护；
     * 会话列表发布时查它，不碰磁盘（T031 复核 1） */
    rd_ent *rd;
    size_t nrd;
    uint64_t rd_gen; /* 镜像每变一次加一 */
};

static const char *k_fixed_logs[] = { "chats.log", "rooms.log", "outbox.log", "drafts.log", "translations.log", NULL };

/* ---------------------------------------------------------------- 小工具 */

static char *dupn(const char *s, size_t n) {
    char *d = malloc(n + 1);
    if (!d) return NULL;
    if (n) memcpy(d, s, n);
    d[n] = 0;
    return d;
}

static char *dups(const char *s) { return s ? dupn(s, strlen(s)) : NULL; }

/* ID：1..CC_DB_ID_MAX 字节、合法 UTF-8、没有控制字符（因此也没有用作分隔的 0x1F） */
static bool id_ok(const char *s) {
    if (!s) return false;
    size_t n = strlen(s);
    if (n < 1 || n > CC_DB_ID_MAX || !cc_utf8_valid((const uint8_t *)s, n)) return false;
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)s[i] < 0x20 || s[i] == 0x7f) return false;
    return true;
}

static bool is_local(const char *k, size_t n) { return n >= 6 && memcmp(k, CC_DB_LOCAL_PREFIX, 6) == 0; }

/* "local-" + 小写 UUID（8-4-4-4-12，不是 nil） */
static bool local_id_ok(const char *s) {
    if (!s || strlen(s) != LID_LEN || !is_local(s, LID_LEN)) return false;
    const char *u = s + 6;
    bool nonzero = false;
    for (int i = 0; i < 36; i++) {
        char c = u[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != '-') return false;
        } else if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')) {
            if (c != '0') nonzero = true;
        } else {
            return false;
        }
    }
    return nonzero;
}

static uint64_t wall_ms_raw(void) {
#ifdef _WIN32
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    uint64_t t = ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime; /* 100 ns，自 1601 */
    return t / 10000 - 11644473600000ULL;
#else
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint64_t)tv.tv_sec * 1000 + (uint64_t)tv.tv_usec / 1000;
#endif
}

/* 存储线程用的“最近使用”时间：墙钟毫秒，同一次运行里严格递增（同毫秒内的先后也分得清） */
static int64_t touch_ms(cc_db *db) {
    uint64_t t = wall_ms_raw();
    if (t <= db->last_wall) t = db->last_wall + 1;
    db->last_wall = t;
    return (int64_t)t;
}

int64_t cc_db_time_us(const char *iso) {
    int64_t ms = cc_parse_time_ms(iso);
    if (ms == 0) return 0;
    /* cc_parse_time_ms 截掉了毫秒以下：补回小数第 4–6 位（不足 6 位按 0 补齐） */
    int d[6] = { 0 };
    const char *p = strpbrk(iso + 10, ".,");
    if (p) {
        p++;
        for (int i = 0; i < 6 && p[i] >= '0' && p[i] <= '9'; i++) d[i] = p[i] - '0';
    }
    return ms * 1000 + d[3] * 100 + d[4] * 10 + d[5];
}

/* ---------------------------------------------------------------- 存储线程与队列 */

/* 维护（只在存储线程）：MAINT_TIMER 做到期的延后压实与压实重试；MAINT_FLUSH 不看到期时间全做；MAINT_CLOSE 再加上
 * 重试没完成的草稿清空与缓存清理（会话进行中不重试缓存清理；关闭时的重试保留待发行，见 caches_wipe）。
 * 返回这次做的压实里第一个失败（0 = 都成功或没有要做的）。 */
enum { MAINT_TIMER, MAINT_FLUSH, MAINT_CLOSE };
static int maintenance(cc_db *db, int mode);
static uint64_t next_due(cc_db *db);
static void ensure_fixed(cc_db *db);
static bool has_garbage(cc_kvlog *l);

static void storage_thread(void *p) {
    cc_db *db = (cc_db *)p;
    for (;;) {
        cc_mutex_lock(&db->qmu);
        bool timer = false;
        while (!db->head && !db->stop) {
            uint64_t due = next_due(db); /* 存储线程自己的字段 */
            if (!due) {
                cc_cond_wait(&db->qcv, &db->qmu);
                continue;
            }
            uint64_t now = cc_now_ms();
            if (now >= due) {
                timer = true;
                break;
            }
            uint64_t w = due - now;
            cc_cond_timedwait(&db->qcv, &db->qmu, (uint32_t)(w > RETRY_MAX_MS ? RETRY_MAX_MS : w));
        }
        job *j = db->head;
        if (!j) {
            bool stop = db->stop;
            cc_mutex_unlock(&db->qmu);
            if (stop) { /* stop 且队列已空：收尾后退出 */
                maintenance(db, MAINT_CLOSE);
                break;
            }
            if (timer) maintenance(db, MAINT_TIMER);
            continue;
        }
        db->head = j->next;
        if (!db->head) db->tail = NULL;
        cc_mutex_unlock(&db->qmu);

        ensure_fixed(db);
        int rc = j->fn(db, j->arg);
        if (j->sync) {
            cc_mutex_lock(&db->qmu);
            j->rc = rc;
            j->done = true;
            cc_cond_broadcast(&db->donecv);
            cc_mutex_unlock(&db->qmu);
        } else {
            if (rc < 0) {
                cc_log(CC_LOG_WARN, "db", "async write failed rc=%d", rc);
                cc_mutex_lock(&db->qmu);
                if (!db->async_err) db->async_err = rc;
                cc_mutex_unlock(&db->qmu);
            }
            if (j->free_arg) j->free_arg(j->arg);
            free(j);
        }
        maintenance(db, MAINT_TIMER); /* 一直有任务时也照样做到期的维护 */
    }
}

static void enqueue(cc_db *db, job *j) {
    cc_mutex_lock(&db->qmu);
    if (db->tail) db->tail->next = j;
    else db->head = j;
    db->tail = j;
    cc_cond_signal(&db->qcv);
    cc_mutex_unlock(&db->qmu);
}

/* 同步：排队并等存储线程执行完（等待超过 2 秒记一次告警日志，便于定位磁盘或维护压缩卡顿） */
static int call(cc_db *db, int (*fn)(cc_db *, void *), void *arg) {
    if (!db) return CC_ERR_INVALID;
    job j;
    memset(&j, 0, sizeof j);
    j.fn = fn;
    j.arg = arg;
    j.sync = true;
    uint64_t t0 = cc_now_ms();
    bool warned = false;
    enqueue(db, &j);
    cc_mutex_lock(&db->qmu);
    while (!j.done) {
        cc_cond_timedwait(&db->donecv, &db->qmu, 2000);
        if (!j.done && !warned && cc_now_ms() - t0 >= 2000) {
            warned = true;
            uint64_t waited = cc_now_ms() - t0;
            cc_mutex_unlock(&db->qmu);
            cc_log(CC_LOG_WARN, "db", "sync db call waiting %llu ms", (unsigned long long)waited);
            cc_mutex_lock(&db->qmu);
        }
    }
    cc_mutex_unlock(&db->qmu);
    return j.rc;
}

/* 异步：排队后立即返回；arg 归队列所有（执行后 free_arg）。内存不足时直接在本线程释放并返回 CC_ERR_NOMEM。 */
static int post(cc_db *db, int (*fn)(cc_db *, void *), void *arg, void (*free_arg)(void *)) {
    job *j = calloc(1, sizeof *j);
    if (!j) {
        if (free_arg) free_arg(arg);
        return CC_ERR_NOMEM;
    }
    j->fn = fn;
    j->arg = arg;
    j->free_arg = free_arg;
    enqueue(db, j);
    return 0;
}

static int job_flush(cc_db *db, void *arg) {
    (void)arg;
    return maintenance(db, MAINT_FLUSH); /* 立即做的压实失败了：如实报告（同时已按退避排定重试） */
}

int cc_db_flush(cc_db *db) {
    if (!db) return CC_ERR_INVALID;
    int jr = call(db, job_flush, NULL);
    cc_mutex_lock(&db->qmu);
    int rc = db->async_err ? db->async_err : jr;
    db->async_err = 0;
    cc_mutex_unlock(&db->qmu);
    return rc;
}

/* ---------------------------------------------------------------- meta.dat */

static int meta_write(cc_db *db) {
    cc_mutex_lock(&db->mmu);
    bool persist = db->persist;
    cc_mutex_unlock(&db->mmu);
    char buf[160];
    int n = snprintf(buf, sizeof buf, "{\"schema\":%d,\"persist\":%s,\"scrub_pending\":%s,\"chats_validated_at\":%lld}",
                     CC_DB_SCHEMA, persist ? "true" : "false", db->scrub_pending ? "true" : "false",
                     (long long)db->chats_validated);
    return cc_store_write(db->store, "meta", buf, (size_t)n);
}

/* 读 meta：不存在或损坏按默认（持久化）；schema 更新返回 CC_ERR_FORMAT */
static int meta_read(cc_db *db) {
    db->persist = true;
    db->scrub_pending = false;
    db->chats_validated = 0;
    char *data = NULL;
    size_t n = 0;
    int rc = cc_store_read_max(db->store, "meta", 64 << 10, &data, &n);
    if (rc == 1) return 0;
    if (rc != 0) {
        free(data);
        cc_log(CC_LOG_WARN, "db", "meta unreadable rc=%d, using defaults", rc);
        return 0;
    }
    cj_doc *d = cj_read(data, n, NULL);
    free(data);
    cj_val *root = cj_doc_get_root(d);
    if (!cj_is_obj(root)) {
        cj_doc_free(d);
        cc_log(CC_LOG_WARN, "db", "meta corrupt, using defaults");
        return 0;
    }
    cj_val *v = cj_obj_get(root, "schema");
    if (cj_is_int(v) && cj_get_sint(v) > CC_DB_SCHEMA) {
        cj_doc_free(d);
        return CC_ERR_FORMAT;
    }
    v = cj_obj_get(root, "persist");
    if (cj_is_bool(v)) db->persist = cj_get_bool(v);
    v = cj_obj_get(root, "scrub_pending");
    if (cj_is_bool(v)) db->scrub_pending = cj_get_bool(v);
    v = cj_obj_get(root, "chats_validated_at");
    if (cj_is_int(v)) db->chats_validated = cj_get_sint(v);
    cj_doc_free(d);
    return 0;
}

/* ---------------------------------------------------------------- 消息日志（只在存储线程） */

static char *log_name(const char *room) {
    size_t n = strlen(room);
    char *s = malloc(n + 3);
    if (!s) return NULL;
    memcpy(s, "m-", 2);
    memcpy(s + 2, room, n + 1);
    return s;
}

/* 账号目录里 name（按 store.h 规则编码）+ ext 的完整路径（malloc） */
static char *store_path(cc_db *db, const char *name, const char *ext) {
    char enc[66];
    cc_store_encode_name(name, enc);
    const char *dir = cc_store_dir(db->store);
    size_t n = strlen(dir) + 1 + strlen(enc) + strlen(ext) + 1;
    char *p = malloc(n);
    if (p) snprintf(p, n, "%s" SEP "%s%s", dir, enc, ext);
    return p;
}

static bool log_file_exists(cc_db *db, const char *name) {
    char *p = store_path(db, name, ".log");
    bool e = p && cc_path_exists(p);
    free(p);
    return e;
}

/* 删文件（不存在算成功）；测试可注入失败（只对存在的文件计数） */
static int db_rm(cc_db *db, const char *path) {
    if (db->fail_removes > 0 && cc_path_exists(path)) {
        db->fail_removes--;
        return CC_ERR_IO;
    }
    return cc_path_remove(path);
}

/* 删不掉的文件（例如 Windows 上被别的程序占用、不许删除）的兜底：清成 0 字节（空文件按新日志打开）。测试可注入失败 */
static int db_zero(cc_db *db, const char *path) {
    if (db->fx.zeroes > 0) {
        db->fx.zeroes--;
        return CC_ERR_IO;
    }
    cc_file *f = NULL;
    int rc = cc_file_open(path, &f);
    if (rc == 0) rc = cc_file_truncate(f, 0);
    if (rc == 0) rc = cc_file_sync(f);
    cc_file_close(f);
    return rc;
}

/* 删文件；zero 为 true 时删不掉就清零（清零成功算成功） */
static int db_rm_or_zero(cc_db *db, const char *path, bool zero) {
    int rc = db_rm(db, path);
    if (rc && zero && db_zero(db, path) == 0) {
        cc_log(CC_LOG_WARN, "db", "remove failed rc=%d, zeroed instead", rc);
        rc = 0;
    }
    return rc;
}

/* 删一个日志及其压实临时文件（<name>.log.compact：压实中途崩溃的残留，里面也有正文） */
static int remove_log_files(cc_db *db, const char *name, bool zero) {
    char *p = store_path(db, name, ".log");
    int rc = p ? db_rm_or_zero(db, p, zero) : CC_ERR_NOMEM;
    free(p);
    p = store_path(db, name, ".log.compact");
    int r = p ? db_rm_or_zero(db, p, zero) : CC_ERR_NOMEM;
    free(p);
    return rc ? rc : r;
}

/* 清理标记（<name>.dat）：测试可注入写失败 */
static int mark_write(cc_db *db, const char *name) {
    if (db->fx.marks > 0) {
        db->fx.marks--;
        return CC_ERR_IO;
    }
    return cc_store_write(db->store, name, "1", 1);
}

/* 读不出来（损坏、过大、读错误）也按“有”处理，宁可多清一次：标记驱动的清理（打开时执行、关闭时重试）只删可以从服务端
 * 重新拉取的缓存（会话表、已确认消息、翻译、缓存状态），保留待发行与待发索引（见 caches_wipe）；草稿标记误触发会清掉草稿，
 * 与被动结束时清草稿的规则一致（iOS 同样）。误判的代价只是重新拉取，不会丢用户还没发出去的消息。 */
static bool mark_exists(cc_db *db, const char *name) {
    char *mk = NULL;
    size_t mn = 0;
    int r = cc_store_read_max(db->store, name, 64, &mk, &mn);
    free(mk);
    return r != 1;
}

/* 打开日志（name 未编码）；测试可注入失败 */
static int open_named(cc_db *db, const char *name, cc_kvlog **l) {
    *l = NULL;
    if (db->fail_log_opens > 0) {
        db->fail_log_opens--;
        return CC_ERR_IO;
    }
    return cc_store_open_log(db->store, name, l, NULL);
}

/* 按路径打开日志（标记驱动的缓存清理逐个检查消息日志用）；测试可注入失败（与 open_named 共用计数） */
static int open_path(cc_db *db, const char *path, cc_kvlog **l) {
    *l = NULL;
    if (db->fail_log_opens > 0) {
        db->fail_log_opens--;
        return CC_ERR_IO;
    }
    return cc_kvlog_open(path, l, NULL);
}

static void close_slot(open_log *o) {
    cc_kvlog_close(o->l);
    free(o->room);
    o->l = NULL;
    o->room = NULL;
    o->used = 0;
    o->due = 0;
    o->fails = 0;
}

static void close_room_log(cc_db *db, const char *room) {
    for (int i = 0; i < CC_DB_OPEN_LOGS; i++)
        if (db->logs[i].l && strcmp(db->logs[i].room, room) == 0) close_slot(&db->logs[i]);
}

static void close_all_room_logs(cc_db *db) {
    for (int i = 0; i < CC_DB_OPEN_LOGS; i++)
        if (db->logs[i].l) close_slot(&db->logs[i]);
}

/* 消息值：'M' + 状态 + local_id 长度 + local_id + JSON */
typedef struct {
    int state;
    const char *lid;
    size_t lid_len;
    const char *json;
    size_t json_len;
} msg_val;

static bool msg_decode(const char *v, size_t n, msg_val *out) {
    if (n < 3 || v[0] != MSG_TAG) return false;
    size_t ll = (unsigned char)v[2];
    if (3 + ll > n || (unsigned char)v[1] > CC_DB_UNCERTAIN) return false;
    out->state = (unsigned char)v[1];
    out->lid = v + 3;
    out->lid_len = ll;
    out->json = v + 3 + ll;
    out->json_len = n - 3 - ll;
    return true;
}

static int msg_put(cc_kvlog *l, const char *id, int64_t sort, int state, const char *lid, const char *json, size_t jl) {
    size_t ll = lid ? strlen(lid) : 0;
    if (ll > 255) return CC_ERR_INVALID;
    char *v = malloc(3 + ll + jl);
    if (!v) return CC_ERR_NOMEM;
    v[0] = MSG_TAG;
    v[1] = (char)state;
    v[2] = (char)ll;
    if (ll) memcpy(v + 3, lid, ll);
    memcpy(v + 3 + ll, json, jl);
    int rc = cc_kvlog_put(l, id, strlen(id), sort, v, 3 + ll + jl);
    free(v);
    return rc;
}

static int outbox_key(const char *room, const char *lid, char *out, size_t cap) {
    int n = snprintf(out, cap, "%s\x1f%s", room, lid);
    return n > 0 && (size_t)n < cap ? n : -1;
}

static int del_local(cc_db *db, cc_kvlog *l, const char *room, const char *id) {
    int rc = cc_kvlog_del(l, id, strlen(id));
    if (rc == 0 && is_local(id, strlen(id))) {
        char key[CC_DB_ID_MAX * 2 + 2];
        int kn = outbox_key(room, id, key, sizeof key);
        if (kn > 0) rc = cc_kvlog_del(db->outbox, key, (size_t)kn);
    }
    return rc;
}

/* 打开后的修复：待发行已被服务端行（带同一 local_id）取代时删掉残留的本地行（confirm 两步之间崩溃） */
static int fixup_log(cc_db *db, const char *room, cc_kvlog *l) {
    size_t n = cc_kvlog_count(l);
    char **locals = NULL;
    size_t nl = 0;
    int rc = 0;
    for (size_t i = 0; i < n; i++) {
        cc_kv_info info;
        if (cc_kvlog_at(l, i, &info) != 0 || !is_local((const char *)info.key, info.key_len)) continue;
        char **nv = realloc(locals, (nl + 1) * sizeof *nv);
        if (!nv) break;
        locals = nv;
        locals[nl] = dupn((const char *)info.key, info.key_len);
        if (locals[nl]) nl++;
    }
    if (!nl) {
        free(locals);
        return 0;
    }
    bool *dead = calloc(nl, sizeof *dead);
    for (size_t i = 0; dead && i < n; i++) {
        cc_kv_info info;
        if (cc_kvlog_at(l, i, &info) != 0 || is_local((const char *)info.key, info.key_len)) continue;
        char *v = NULL;
        size_t vl = 0;
        if (cc_kvlog_read_at(l, i, &v, &vl) != 0) continue;
        msg_val mv;
        if (msg_decode(v, vl, &mv) && mv.lid_len)
            for (size_t k = 0; k < nl; k++)
                if (strlen(locals[k]) == mv.lid_len && memcmp(locals[k], mv.lid, mv.lid_len) == 0) dead[k] = true;
        free(v);
    }
    for (size_t k = 0; dead && k < nl; k++) {
        if (!dead[k]) continue;
        int r = del_local(db, l, room, locals[k]);
        if (r && !rc) rc = r;
    }
    for (size_t k = 0; k < nl; k++) free(locals[k]);
    free(locals);
    free(dead);
    return rc;
}

/* 取会话的消息日志：create 为 false 且文件不存在时返回 NULL（*rc 为 0） */
static cc_kvlog *room_log(cc_db *db, const char *room, bool create, int *rc) {
    *rc = 0;
    open_log *lru = NULL;
    for (int i = 0; i < CC_DB_OPEN_LOGS; i++) {
        open_log *o = &db->logs[i];
        if (o->l && strcmp(o->room, room) == 0) {
            o->used = ++db->tick;
            return o->l;
        }
        if (!lru || !o->l || (lru->l && o->used < lru->used)) lru = o;
    }
    char *name = log_name(room);
    if (!name) {
        *rc = CC_ERR_NOMEM;
        return NULL;
    }
    if (!create && !log_file_exists(db, name)) {
        free(name);
        return NULL;
    }
    char *r = dups(room);
    cc_kvlog *l = NULL;
    *rc = r ? open_named(db, name, &l) : CC_ERR_NOMEM;
    free(name);
    if (*rc != 0) {
        free(r);
        return NULL;
    }
    if (lru->l) {
        /* 被挤出的日志还欠一次压实（之前失败）：关闭前再试一次，失败就只能等它下次被打开后的删除或自动压实 */
        if (lru->due && cc_kvlog_compact(lru->l) != 0) cc_log(CC_LOG_WARN, "db", "compact on close failed");
        close_slot(lru);
    }
    lru->l = l;
    lru->room = r;
    lru->used = ++db->tick;
    fixup_log(db, room, l);
    return l;
}

/* 删除会话的消息日志文件（先关闭） */
static int remove_room_log(cc_db *db, const char *room) {
    close_room_log(db, room);
    char *name = log_name(room);
    if (!name) return CC_ERR_NOMEM;
    int rc = remove_log_files(db, name, false);
    free(name);
    return rc;
}

/* ---------------------------------------------------------------- 压实（删除后立即、延后合并、失败重试） */

static uint64_t backoff_ms(cc_db *db, int fails) {
    uint64_t ms = (uint64_t)db->retry_base_ms << (fails > 6 ? 6 : fails);
    return ms > RETRY_MAX_MS ? RETRY_MAX_MS : ms;
}

/* 压实一次（测试可注入失败与句柄丢失） */
static int compact_raw(cc_db *db, cc_kvlog *l) {
    if (!l) return CC_ERR_IO;
    if (db->fx.compacts > 0) {
        db->fx.compacts--;
        return CC_ERR_IO;
    }
    int rc = cc_kvlog_compact(l);
    if (rc == 0 && db->fx.lose_handle > 0) {
        db->fx.lose_handle--;
        cc_kvlog_test_drop_handle(l);
        rc = CC_ERR_IO;
    }
    return rc;
}

/* 压实固定日志（会话表、翻译）。失败时按退避排定重试（*due）；句柄丢失（kvlog 替换后重新打开失败）时关闭并重开：
 * 文件本身完整（已压实或原文件），重开失败就留 NULL，下一个任务开始前与到期的维护里再试（ensure_fixed）。 */
static int compact_fixed(cc_db *db, cc_kvlog **slot, const char *name, uint64_t *due, int *fails) {
    int rc = compact_raw(db, *slot);
    if (rc != 0 && *slot && !cc_kvlog_ok(*slot)) {
        cc_kvlog_close(*slot);
        *slot = NULL;
        int r = open_named(db, name, slot);
        if (r) cc_log(CC_LOG_WARN, "db", "reopen %s after compaction failed rc=%d", name, r);
    }
    if (rc == 0) {
        *due = 0;
        *fails = 0;
    } else {
        *due = cc_now_ms() + backoff_ms(db, *fails);
        if (*fails < 30) (*fails)++;
        cc_log(CC_LOG_WARN, "db", "compact %s failed rc=%d, will retry", name, rc);
    }
    return rc;
}

static int compact_tr(cc_db *db) {
    db->cnt.tr_compactions++;
    return compact_fixed(db, &db->tr, "translations", &db->tr_due, &db->tr_fails);
}

static int compact_chats(cc_db *db) {
    db->cnt.chats_compactions++;
    return compact_fixed(db, &db->chats, "chats", &db->chats_due, &db->chats_fails);
}

/* 延后压实：COMPACT_DELAY_MS 内的多次删除合并成一次重写（cc_db_flush 与关闭时立即做） */
static void schedule_compact(cc_db *db, uint64_t *due) {
    if (!*due) *due = cc_now_ms() + db->compact_delay_ms;
}

static open_log *slot_of(cc_db *db, cc_kvlog *l) {
    for (int i = 0; i < CC_DB_OPEN_LOGS; i++)
        if (db->logs[i].l && db->logs[i].l == l) return &db->logs[i];
    return NULL;
}

/* 压实会话的消息日志（l 之后不得再用：句柄丢失时会被关闭）。失败时该槽位按退避排定重试；句柄丢失时关闭槽位并从文件
 * 重开（重开后同样排定一次重试：不确定替换是否已经做完）。 */
static int compact_room(cc_db *db, cc_kvlog *l) {
    db->cnt.room_compactions++;
    open_log *o = slot_of(db, l);
    int rc = compact_raw(db, l);
    if (!o) return rc;
    if (rc == 0) {
        o->due = 0;
        o->fails = 0;
        return 0;
    }
    cc_log(CC_LOG_WARN, "db", "compact room log failed rc=%d, will retry", rc);
    int fails = o->fails;
    if (!cc_kvlog_ok(l)) {
        char *room = dups(o->room);
        close_slot(o);
        int r = 0;
        o = NULL;
        cc_kvlog *nl = room ? room_log(db, room, false, &r) : NULL;
        if (nl) o = slot_of(db, nl);
        free(room);
        if (!o) return rc;
    }
    o->due = cc_now_ms() + backoff_ms(db, fails);
    o->fails = fails < 30 ? fails + 1 : fails;
    return rc;
}

/* ---------------------------------------------------------------- 会话缓存状态（rooms.log） */

typedef struct {
    bool has;
    bool has_more;
    int64_t validated;
    int64_t touched;
} room_state;

static room_state state_get(cc_db *db, const char *room) {
    room_state s = { 0 };
    char *v = NULL;
    size_t n = 0;
    int64_t sort = 0;
    if (cc_kvlog_get(db->rooms, room, strlen(room), &v, &n, &sort) == 0) {
        if (n == 10 && v[0] == ROOM_TAG) {
            s.has = true;
            s.has_more = v[1] != 0;
            uint64_t t = 0;
            for (int i = 0; i < 8; i++) t |= (uint64_t)(unsigned char)v[2 + i] << (8 * i);
            s.validated = (int64_t)t;
            s.touched = sort;
        }
        free(v);
    }
    return s;
}

static int state_put(cc_db *db, const char *room, bool has_more, int64_t validated) {
    char v[10];
    v[0] = ROOM_TAG;
    v[1] = has_more ? 1 : 0;
    for (int i = 0; i < 8; i++) v[2 + i] = (char)(((uint64_t)validated >> (8 * i)) & 0xff);
    return cc_kvlog_put(db->rooms, room, strlen(room), touch_ms(db), v, sizeof v);
}

/* 统计已确认与待发行 */
static void count_rows(cc_kvlog *l, size_t *confirmed, size_t *pending) {
    size_t n = cc_kvlog_count(l), c = 0, p = 0;
    for (size_t i = 0; i < n; i++) {
        cc_kv_info info;
        if (cc_kvlog_at(l, i, &info) != 0) continue;
        if (is_local((const char *)info.key, info.key_len)) p++;
        else c++;
    }
    if (confirmed) *confirmed = c;
    if (pending) *pending = p;
}

/* 收集满足条件的键（复制），再统一删除：删除会让下一次有序访问重排，不能边遍历边删 */
typedef bool (*key_pred)(const cc_kv_info *info, void *user);

static int collect_keys(cc_kvlog *l, size_t from, size_t to, key_pred pred, void *user, size_t max, char ***out,
                        size_t **lens, size_t *n) {
    *out = NULL;
    *lens = NULL;
    *n = 0;
    size_t cap = 0;
    for (size_t i = from; i < to && *n < max; i++) {
        cc_kv_info info;
        if (cc_kvlog_at(l, i, &info) != 0) continue;
        if (pred && !pred(&info, user)) continue;
        if (*n == cap) {
            size_t nc = cap ? cap * 2 : 16;
            char **nk = realloc(*out, nc * sizeof *nk);
            if (!nk) return CC_ERR_NOMEM;
            *out = nk;
            size_t *nl = realloc(*lens, nc * sizeof *nl);
            if (!nl) return CC_ERR_NOMEM;
            *lens = nl;
            cap = nc;
        }
        char *k = dupn((const char *)info.key, info.key_len);
        if (!k) return CC_ERR_NOMEM;
        (*out)[*n] = k;
        (*lens)[*n] = info.key_len;
        (*n)++;
    }
    return 0;
}

static void free_keys(char **k, size_t *lens, size_t n) {
    for (size_t i = 0; i < n; i++) free(k[i]);
    free(k);
    free(lens);
}

static bool pred_confirmed(const cc_kv_info *info, void *user) {
    (void)user;
    return !is_local((const char *)info->key, info->key_len);
}

/* 超过上限时删最旧的已确认行；返回是否删过 */
static bool trim_room(cc_kvlog *l, int *rc) {
    size_t confirmed = 0;
    count_rows(l, &confirmed, NULL);
    if (confirmed <= CC_DB_MAX_MSGS) return false;
    char **keys;
    size_t *lens, n;
    int r = collect_keys(l, 0, cc_kvlog_count(l), pred_confirmed, NULL, confirmed - CC_DB_MAX_MSGS, &keys, &lens, &n);
    for (size_t i = 0; r == 0 && i < n; i++) r = cc_kvlog_del(l, keys[i], lens[i]);
    free_keys(keys, lens, n);
    if (r && !*rc) *rc = r;
    return n > 0;
}

/* 淘汰：删已确认行与缓存状态；没有待发行了就删文件 */
static int evict_room(cc_db *db, const char *room) {
    int rc = 0;
    cc_kvlog *l = room_log(db, room, false, &rc);
    size_t pending = 0;
    if (l) {
        count_rows(l, NULL, &pending);
        if (pending) {
            char **keys;
            size_t *lens, n;
            rc = collect_keys(l, 0, cc_kvlog_count(l), pred_confirmed, NULL, (size_t)-1, &keys, &lens, &n);
            for (size_t i = 0; rc == 0 && i < n; i++) rc = cc_kvlog_del(l, keys[i], lens[i]);
            free_keys(keys, lens, n);
        }
    }
    if (rc == 0 && !pending) rc = remove_room_log(db, room);
    if (rc == 0) rc = cc_kvlog_del(db->rooms, room, strlen(room));
    return rc;
}

static int evict_rooms(cc_db *db, const char *keep) {
    size_t n = cc_kvlog_count(db->rooms);
    if (n <= CC_DB_MAX_ROOMS) return 0;
    char **keys;
    size_t *lens, nk;
    int rc = collect_keys(db->rooms, 0, n, NULL, NULL, n - CC_DB_MAX_ROOMS + 1, &keys, &lens, &nk);
    size_t evicted = 0;
    for (size_t i = 0; rc == 0 && i < nk && evicted < n - CC_DB_MAX_ROOMS; i++) {
        if (strcmp(keys[i], keep) == 0) continue;
        rc = evict_room(db, keys[i]);
        evicted++;
    }
    free_keys(keys, lens, nk);
    return rc;
}

/* ---------------------------------------------------------------- 消息解析 */

typedef struct {
    cj_doc *doc;
    const char *id;
    int64_t sort;
    bool encrypted;
    const char *json;
    size_t len;
} pmsg;

/* 校验消息对象：id 合法；有 room_id 时须等于 room；带密文或加密元数据视为加密 */
static int parse_msg(const char *room, const char *json, pmsg *m) {
    memset(m, 0, sizeof *m);
    if (!json) return CC_ERR_INVALID;
    size_t len = strlen(json);
    if (len > CC_DB_MSG_MAX) return CC_ERR_TOO_BIG;
    cj_err err = { 0 };
    m->doc = cj_read(json, len, &err);
    cj_val *root = cj_doc_get_root(m->doc);
    if (!m->doc && err.msg == cj_err_nomem) return CC_ERR_NOMEM;
    if (!cj_is_obj(root)) goto bad;
    cj_val *idv = cj_obj_get(root, "id");
    m->id = cj_get_str(idv);
    if (!id_ok(m->id) || cj_get_len(idv) != strlen(m->id)) goto bad;
    cj_val *r = cj_obj_get(root, "room_id");
    if (r && (!cj_is_str(r) || strcmp(cj_get_str(r), room) != 0)) goto bad;
    m->sort = cc_db_time_us(cj_get_str(cj_obj_get(root, "created_at")));
    cj_val *enc = cj_obj_get(root, "encrypted_content");
    cj_val *meta = cj_obj_get(root, "encryption_metadata");
    m->encrypted = (cj_is_str(enc) && cj_get_len(enc) > 0) || (meta && !cj_is_null(meta));
    m->json = json;
    m->len = len;
    return 0;
bad:
    cj_doc_free(m->doc);
    m->doc = NULL;
    return CC_ERR_INVALID;
}

static void free_pmsgs(pmsg *v, size_t n) {
    if (!v) return;
    for (size_t i = 0; i < n; i++) cj_doc_free(v[i].doc);
    free(v);
}

/* ---- 已读镜像（持 mmu） ---- */
static void rd_drop_at(cc_db *db, size_t i) {
    free(db->rd[i].room);
    free(db->rd[i].id);
    db->rd[i] = db->rd[--db->nrd];
    db->rd_gen++;
}

static rd_ent *rd_find(cc_db *db, const char *room) {
    for (size_t i = 0; i < db->nrd; i++)
        if (!strcmp(db->rd[i].room, room)) return &db->rd[i];
    return NULL;
}

/* 写入一批服务端行后顺带记下：status "read" 且不早于已记的那条就换成它；已记的那条再来时带了别的 status（本人关闭已读
 * 回执后服务端回 sent 等）就忘掉，不带 status 的不算。上限 CC_DB_READ_MIRROR 个会话，满了挤掉最早的。 */
static void rd_note(cc_db *db, const char *room, const pmsg *v, size_t n) {
    cc_mutex_lock(&db->mmu);
    for (size_t i = 0; i < n; i++) {
        if (v[i].encrypted || !v[i].doc) continue;
        const char *st = cj_get_str(cj_obj_get(cj_doc_get_root(v[i].doc), "status"));
        if (!st) continue; /* 不带投递状态的写入（实时推送、本地改写等）不说明什么 */
        bool read = !strcmp(st, "read");
        rd_ent *e = rd_find(db, room);
        if (!read) {
            if (e && !strcmp(e->id, v[i].id)) rd_drop_at(db, (size_t)(e - db->rd));
            continue;
        }
        if (e) {
            if (v[i].sort < e->sort || !strcmp(e->id, v[i].id)) continue;
            char *id = dupn(v[i].id, strlen(v[i].id));
            if (!id) continue;
            free(e->id);
            e->id = id;
            e->sort = v[i].sort;
            db->rd_gen++;
            continue;
        }
        if (db->nrd == CC_DB_READ_MIRROR) {
            size_t old = 0;
            for (size_t k = 1; k < db->nrd; k++)
                if (db->rd[k].sort < db->rd[old].sort) old = k;
            rd_drop_at(db, old);
        }
        if (!db->rd) db->rd = calloc(CC_DB_READ_MIRROR, sizeof *db->rd);
        char *r = db->rd ? dupn(room, strlen(room)) : NULL, *id = r ? dupn(v[i].id, strlen(v[i].id)) : NULL;
        if (!id) {
            free(r);
            continue;
        }
        db->rd[db->nrd++] = (rd_ent){ r, id, v[i].sort };
        db->rd_gen++;
    }
    cc_mutex_unlock(&db->mmu);
}

/* 删除的消息正好是记下的那条就忘掉 */
static void rd_forget(cc_db *db, const char *room, const char *const *ids, size_t n) {
    cc_mutex_lock(&db->mmu);
    rd_ent *e = rd_find(db, room);
    for (size_t i = 0; e && i < n; i++)
        if (ids[i] && !strcmp(ids[i], e->id)) {
            rd_drop_at(db, (size_t)(e - db->rd));
            break;
        }
    cc_mutex_unlock(&db->mmu);
}

uint64_t cc_db_read_mirror_gen(cc_db *db) {
    if (!db) return 0;
    cc_mutex_lock(&db->mmu);
    uint64_t g = db->rd_gen;
    cc_mutex_unlock(&db->mmu);
    return g;
}

bool cc_db_msg_read_known(cc_db *db, const char *room_id, const char *id) {
    if (!db || !room_id || !id) return false;
    cc_mutex_lock(&db->mmu);
    rd_ent *e = rd_find(db, room_id);
    bool r = e && !strcmp(e->id, id);
    cc_mutex_unlock(&db->mmu);
    return r;
}

static int parse_all(const char *room, const char *const *jsons, size_t n, pmsg **out) {
    *out = NULL;
    if (!n) return 0;
    pmsg *v = calloc(n, sizeof *v);
    if (!v) return CC_ERR_NOMEM;
    for (size_t i = 0; i < n; i++) {
        int rc = parse_msg(room, jsons ? jsons[i] : NULL, &v[i]);
        if (rc) {
            free_pmsgs(v, i);
            return rc;
        }
        if (is_local(v[i].id, strlen(v[i].id))) { /* 服务端行不能占用本地命名空间 */
            free_pmsgs(v, i + 1);
            return CC_ERR_INVALID;
        }
    }
    *out = v;
    return 0;
}

/* 写服务端行：内容没变就不写；保留已有行里的 local_id */
static int upsert_server(cc_kvlog *l, const pmsg *m, const char *lid_override) {
    char *old = NULL;
    size_t ol = 0;
    int64_t os = 0;
    char lidbuf[256];
    const char *lid = lid_override;
    if (cc_kvlog_get(l, m->id, strlen(m->id), &old, &ol, &os) == 0) {
        msg_val mv;
        if (msg_decode(old, ol, &mv)) {
            if (!lid && mv.lid_len) {
                memcpy(lidbuf, mv.lid, mv.lid_len);
                lidbuf[mv.lid_len] = 0;
                lid = lidbuf;
            }
            size_t want_ll = lid ? strlen(lid) : 0;
            bool same = os == m->sort && mv.state == CC_DB_SENT && mv.json_len == m->len &&
                        memcmp(mv.json, m->json, m->len) == 0 && mv.lid_len == want_ll &&
                        (!want_ll || memcmp(mv.lid, lid, want_ll) == 0);
            if (same) {
                free(old);
                return 0;
            }
        }
        free(old);
    }
    return msg_put(l, m->id, m->sort, CC_DB_SENT, lid, m->json, m->len);
}

static bool persist_now(cc_db *db) {
    cc_mutex_lock(&db->mmu);
    bool p = db->persist;
    cc_mutex_unlock(&db->mmu);
    return p;
}

/* ---------------------------------------------------------------- 消息：替换与增量 */

typedef struct {
    const char *room;
    const char *const *jsons;
    size_t n;
    bool has_more;
    int64_t validated;
    const char *const *dels;
    size_t nd;
    int more;
} msgs_args;

static int cmp_str(const void *a, const void *b) { return strcmp(*(const char *const *)a, *(const char *const *)b); }

static int tr_remove_ids(cc_db *db, const char *room, const char **ids, size_t n, bool now);


static int j_replace(cc_db *db, void *p) {
    msgs_args *a = (msgs_args *)p;
    pmsg *v = NULL;
    int rc = parse_all(a->room, a->jsons, a->n, &v);
    if (rc) return persist_now(db) ? rc : 0; /* 不落盘时与原来一样回 0（调用方不依赖解析结果） */
    rd_note(db, a->room, v, a->n); /* 已读镜像只在内存：持久化与否都维护（与 j_apply / j_confirm 一致） */
    if (!persist_now(db)) {
        free_pmsgs(v, a->n);
        return 0;
    }
    cc_kvlog *l = room_log(db, a->room, true, &rc);
    if (!l) {
        free_pmsgs(v, a->n);
        return rc;
    }
    /* 新页的 ID 集合（排序后二分） */
    const char **ids = a->n ? malloc(a->n * sizeof *ids) : NULL;
    if (a->n && !ids) {
        free_pmsgs(v, a->n);
        return CC_ERR_NOMEM;
    }
    for (size_t i = 0; i < a->n; i++) ids[i] = v[i].id;
    if (a->n > 1) qsort(ids, a->n, sizeof *ids, cmp_str);
    char **keys;
    size_t *lens, nk;
    rc = collect_keys(l, 0, cc_kvlog_count(l), pred_confirmed, NULL, (size_t)-1, &keys, &lens, &nk);
    for (size_t i = 0; rc == 0 && i < nk; i++) {
        const char *k = keys[i];
        if (!a->n || !bsearch(&k, ids, a->n, sizeof *ids, cmp_str)) rc = cc_kvlog_del(l, keys[i], lens[i]);
    }
    free_keys(keys, lens, nk);
    free(ids);
    const char **enc = a->n ? malloc(a->n * sizeof *enc) : NULL;
    size_t ne = 0, nenc_rows = 0;
    if (a->n && !enc) rc = CC_ERR_NOMEM;
    for (size_t i = 0; rc == 0 && i < a->n; i++) {
        if (v[i].encrypted) {
            enc[ne++] = v[i].id;
            if (cc_kvlog_has(l, v[i].id, strlen(v[i].id))) {
                nenc_rows++;
                rc = cc_kvlog_del(l, v[i].id, strlen(v[i].id));
            }
        } else {
            rc = upsert_server(l, &v[i], NULL);
        }
    }
    /* 加密消息的翻译也不留（立即压实）；翻译日志出错不挡消息侧（没删成的记下，句柄可用后再删） */
    int trc = rc == 0 ? tr_remove_ids(db, a->room, enc, ne, true) : 0;
    if (rc == 0 && nenc_rows) {
        /* 压实失败已排定重试，不影响缓存状态与返回值；句柄丢了时槽位会被关闭，从文件重新取 */
        if (compact_room(db, l) != 0) l = room_log(db, a->room, false, &rc);
        if (!l && rc == 0) rc = CC_ERR_IO;
    }
    free(enc);
    free_pmsgs(v, a->n);
    bool trimmed = rc == 0 && trim_room(l, &rc);
    if (rc) return rc;
    size_t confirmed = 0, pending = 0;
    count_rows(l, &confirmed, &pending);
    if (!confirmed) { /* 服务端没有消息：不留空缓存（与 Flutter replaceRoom 一致） */
        rc = cc_kvlog_del(db->rooms, a->room, strlen(a->room));
        if (rc == 0 && !pending) rc = remove_room_log(db, a->room);
        return rc ? rc : trc;
    }
    rc = state_put(db, a->room, a->has_more || trimmed, a->validated);
    if (rc == 0) rc = evict_rooms(db, a->room);
    return rc ? rc : trc;
}

int cc_db_msgs_replace(cc_db *db, const char *room_id, const char *const *jsons, size_t n, bool has_more,
                       int64_t validated_at_ms) {
    if (!db || !id_ok(room_id) || (n && !jsons)) return CC_ERR_INVALID;
    msgs_args a = { room_id, jsons, n, has_more, validated_at_ms, NULL, 0, -1 };
    return call(db, j_replace, &a);
}

static int j_apply(cc_db *db, void *p) {
    msgs_args *a = (msgs_args *)p;
    pmsg *v = NULL;
    int rc = parse_all(a->room, a->jsons, a->n, &v);
    if (rc) return rc;
    for (size_t i = 0; i < a->nd; i++)
        if (!id_ok(a->dels[i])) {
            free_pmsgs(v, a->n);
            return CC_ERR_INVALID;
        }
    rd_forget(db, a->room, a->dels, a->nd);
    rd_note(db, a->room, v, a->n); /* 内存镜像：不看持久化开关 */
    room_state st = state_get(db, a->room);
    bool write = persist_now(db) && st.has;
    cc_kvlog *l = room_log(db, a->room, write && a->n, &rc);
    if (!l && rc) {
        free_pmsgs(v, a->n);
        return rc;
    }
    /* 被删消息与加密消息的 ID：它们的翻译不管有没有消息日志都删 */
    const char **gone = a->nd + a->n ? malloc((a->nd + a->n) * sizeof *gone) : NULL;
    size_t ng = 0, removed = 0;
    if (a->nd + a->n && !gone) rc = CC_ERR_NOMEM;
    for (size_t i = 0; rc == 0 && i < a->nd; i++) {
        gone[ng++] = a->dels[i];
        if (l && cc_kvlog_has(l, a->dels[i], strlen(a->dels[i]))) {
            removed++;
            rc = del_local(db, l, a->room, a->dels[i]);
        }
    }
    for (size_t i = 0; rc == 0 && i < a->n; i++) {
        if (v[i].encrypted) {
            gone[ng++] = v[i].id;
            if (l && cc_kvlog_has(l, v[i].id, strlen(v[i].id))) {
                removed++;
                rc = cc_kvlog_del(l, v[i].id, strlen(v[i].id));
            }
        } else if (write) {
            rc = upsert_server(l, &v[i], NULL);
        }
    }
    /* 有加密消息时立即压实（加密内容的译文不落盘）；只是删除（撤回等）时延后合并。翻译日志出错不挡消息日志的处理 */
    int trc = rc == 0 ? tr_remove_ids(db, a->room, gone, ng, ng > a->nd) : 0;
    free(gone);
    free_pmsgs(v, a->n);
    if (rc || !l) return rc ? rc : trc;
    if (!write) {
        if (!removed) return trc;
        /* 没有缓存状态的日志（只剩待发行或已空）：空了就删文件，否则压实掉被删的正文 */
        if (!cc_kvlog_count(l) && !st.has) rc = remove_room_log(db, a->room);
        else {
            schedule_compact(db, &db->chats_due); /* 会话预览里可能还有被删消息的正文 */
            compact_room(db, l); /* 失败已排定重试，不影响返回值 */
        }
        return rc ? rc : trc;
    }
    bool trimmed = trim_room(l, &rc);
    bool more = a->more < 0 ? st.has_more : a->more != 0;
    if (trimmed) more = true;
    size_t confirmed = 0;
    count_rows(l, &confirmed, NULL);
    if (rc == 0) rc = confirmed ? state_put(db, a->room, more, st.validated) : cc_kvlog_del(db->rooms, a->room, strlen(a->room));
    if (rc == 0 && removed) {
        schedule_compact(db, &db->chats_due); /* 会话预览里可能还有被删消息的正文 */
        compact_room(db, l); /* 被删的正文还在旧记录里：压实掉（失败已排定重试，不影响返回值） */
    }
    return rc ? rc : trc;
}

int cc_db_msgs_apply(cc_db *db, const char *room_id, const char *const *upserts, size_t nu, const char *const *delete_ids,
                     size_t nd, int has_more) {
    if (!db || !id_ok(room_id) || (nu && !upserts) || (nd && !delete_ids)) return CC_ERR_INVALID;
    msgs_args a = { room_id, upserts, nu, false, 0, delete_ids, nd, has_more };
    return call(db, j_apply, &a);
}

/* ---------------------------------------------------------------- 消息：待发与回执 */

typedef struct {
    const char *room, *lid, *json;
    int state;
    cc_db_msg *out;
    const char *id;
    int64_t sort;
    size_t limit;
    cc_db_room_info *info;
    cc_db_msg **rows;
    size_t *n;
    int64_t cutoff;
    size_t *removed;
} msg_args;

static int j_put_pending(cc_db *db, void *p) {
    msg_args *a = (msg_args *)p;
    pmsg m;
    int rc = parse_msg(a->room, a->json, &m);
    if (rc) return rc;
    if (strcmp(m.id, a->lid) != 0) {
        cj_doc_free(m.doc);
        return CC_ERR_INVALID;
    }
    if (!persist_now(db) || m.encrypted) { /* 不落盘：也不留旧行 */
        cj_doc_free(m.doc);
        cc_kvlog *l = room_log(db, a->room, false, &rc);
        return l ? del_local(db, l, a->room, a->lid) : rc;
    }
    cc_kvlog *l = room_log(db, a->room, true, &rc);
    if (l) {
        char key[CC_DB_ID_MAX * 2 + 2];
        int kn = outbox_key(a->room, a->lid, key, sizeof key);
        rc = kn > 0 ? cc_kvlog_put(db->outbox, key, (size_t)kn, m.sort, "", 0) : CC_ERR_INVALID; /* 先索引后行：崩溃只留可清理的索引 */
        if (rc == 0) rc = msg_put(l, a->lid, m.sort, a->state, a->lid, m.json, m.len);
    }
    cj_doc_free(m.doc);
    return rc;
}

int cc_db_msg_put_pending(cc_db *db, const char *room_id, const char *local_id, int state, const char *json) {
    if (!db || !id_ok(room_id) || !local_id_ok(local_id) || state < CC_DB_SENDING || state > CC_DB_UNCERTAIN || !json)
        return CC_ERR_INVALID;
    msg_args a;
    memset(&a, 0, sizeof a);
    a.room = room_id;
    a.lid = local_id;
    a.state = state;
    a.json = json;
    return call(db, j_put_pending, &a);
}

static int j_set_state(cc_db *db, void *p) {
    msg_args *a = (msg_args *)p;
    int rc = 0;
    cc_kvlog *l = room_log(db, a->room, false, &rc);
    if (!l) return rc ? rc : 1;
    char *v = NULL;
    size_t n = 0;
    int64_t sort = 0;
    rc = cc_kvlog_get(l, a->lid, strlen(a->lid), &v, &n, &sort);
    if (rc) return rc;
    msg_val mv;
    if (!msg_decode(v, n, &mv)) {
        free(v);
        return CC_ERR_IO;
    }
    if (mv.state != a->state) {
        v[1] = (char)a->state;
        rc = cc_kvlog_put(l, a->lid, strlen(a->lid), sort, v, n);
    }
    free(v);
    return rc;
}

int cc_db_msg_set_state(cc_db *db, const char *room_id, const char *local_id, int state) {
    if (!db || !id_ok(room_id) || !local_id_ok(local_id) || state < CC_DB_SENDING || state > CC_DB_UNCERTAIN)
        return CC_ERR_INVALID;
    msg_args a;
    memset(&a, 0, sizeof a);
    a.room = room_id;
    a.lid = local_id;
    a.state = state;
    return call(db, j_set_state, &a);
}

static int j_confirm(cc_db *db, void *p) {
    msg_args *a = (msg_args *)p;
    pmsg m;
    int rc = parse_msg(a->room, a->json, &m);
    if (rc) return rc;
    if (is_local(m.id, strlen(m.id))) {
        cj_doc_free(m.doc);
        return CC_ERR_INVALID;
    }
    rd_note(db, a->room, &m, 1); /* 内存镜像：不看持久化开关 */
    /* 不建日志：没有日志就没有本地行可删，也不为一条回执建立孤立的日志 */
    cc_kvlog *l = room_log(db, a->room, false, &rc);
    /* 加密回执的翻译不留（立即压实）；翻译日志出错不挡下面删本地行（没删成的记下，句柄可用后再删） */
    int trc = m.encrypted ? tr_remove_ids(db, a->room, &m.id, 1, true) : 0;
    if (!l || rc) {
        cj_doc_free(m.doc);
        return rc ? rc : trc;
    }
    /* 只有已建立缓存的会话才写服务端行（与 cc_db_msgs_apply 一致）；否则只删本地行 */
    room_state st = state_get(db, a->room);
    bool write = persist_now(db) && !m.encrypted && st.has;
    bool enc_row = false;
    if (write) {
        rc = upsert_server(l, &m, a->lid);
        if (rc == 0 && db->crash_after_confirm) {
            db->crash_after_confirm = false;
            cj_doc_free(m.doc);
            return 0;
        }
    } else if (m.encrypted && cc_kvlog_has(l, m.id, strlen(m.id))) {
        enc_row = true;
        rc = cc_kvlog_del(l, m.id, strlen(m.id));
    }
    cj_doc_free(m.doc);
    if (rc == 0) rc = del_local(db, l, a->room, a->lid);
    if (rc == 0 && write) trim_room(l, &rc);
    if (rc == 0 && !write) {
        if (!cc_kvlog_count(l) && !st.has) rc = remove_room_log(db, a->room);
        else if (enc_row) compact_room(db, l); /* 失败已排定重试，不影响返回值 */
    }
    return rc ? rc : trc;
}


int cc_db_msg_confirm(cc_db *db, const char *room_id, const char *local_id, const char *server_json) {
    if (!db || !id_ok(room_id) || !local_id_ok(local_id) || !server_json) return CC_ERR_INVALID;
    msg_args a;
    memset(&a, 0, sizeof a);
    a.room = room_id;
    a.lid = local_id;
    a.json = server_json;
    return call(db, j_confirm, &a);
}

/* ---------------------------------------------------------------- 消息：读取 */

void cc_db_msg_clear(cc_db_msg *m) {
    if (!m) return;
    free(m->id);
    free(m->local_id);
    free(m->json);
    memset(m, 0, sizeof *m);
}

void cc_db_msgs_free(cc_db_msg *rows, size_t n) {
    if (!rows) return;
    for (size_t i = 0; i < n; i++) cc_db_msg_clear(&rows[i]);
    free(rows);
}

static int fill_msg(const char *key, size_t kl, int64_t sort, const char *v, size_t vn, cc_db_msg *out) {
    memset(out, 0, sizeof *out);
    msg_val mv;
    if (!msg_decode(v, vn, &mv)) return CC_ERR_IO;
    out->id = dupn(key, kl);
    out->sort_us = sort;
    out->state = mv.state;
    out->local_id = mv.lid_len ? dupn(mv.lid, mv.lid_len) : NULL;
    out->json = dupn(mv.json, mv.json_len);
    if (!out->id || !out->json || (mv.lid_len && !out->local_id)) {
        cc_db_msg_clear(out);
        return CC_ERR_NOMEM;
    }
    return 0;
}

static int read_range(cc_kvlog *l, size_t from, size_t to, cc_db_msg **out, size_t *n) {
    *out = NULL;
    *n = 0;
    if (to <= from) return 0;
    cc_db_msg *rows = calloc(to - from, sizeof *rows);
    if (!rows) return CC_ERR_NOMEM;
    size_t k = 0;
    for (size_t i = from; i < to; i++) {
        cc_kv_info info;
        char *v = NULL;
        size_t vn = 0;
        if (cc_kvlog_at(l, i, &info) != 0) continue;
        char *key = dupn((const char *)info.key, info.key_len); /* read_at 之后 info.key 仍有效，这里保守复制 */
        int rc = key ? cc_kvlog_read_at(l, i, &v, &vn) : CC_ERR_NOMEM;
        if (rc == 0) rc = fill_msg(key, info.key_len, info.sort, v, vn, &rows[k]);
        free(v);
        free(key);
        if (rc == CC_ERR_NOMEM) {
            cc_db_msgs_free(rows, k);
            return rc;
        }
        if (rc == 0) k++; /* 值格式不对的行跳过（只可能来自更新版本或位翻转） */
    }
    *out = rows;
    *n = k;
    return 0;
}

static int j_latest(cc_db *db, void *p) {
    msg_args *a = (msg_args *)p;
    int rc = 0;
    room_state st = state_get(db, a->room);
    if (a->info) {
        memset(a->info, 0, sizeof *a->info);
        a->info->cached = st.has;
        a->info->has_more = st.has_more;
        a->info->validated_at_ms = st.validated;
    }
    cc_kvlog *l = room_log(db, a->room, false, &rc);
    if (!l) return rc;
    size_t cnt = cc_kvlog_count(l);
    size_t from = cnt > a->limit ? cnt - a->limit : 0;
    rc = read_range(l, from, cnt, a->rows, a->n);
    if (a->info) count_rows(l, &a->info->confirmed, &a->info->pending);
    if (rc == 0 && st.has) state_put(db, a->room, st.has_more, st.validated); /* 刷新最近访问；失败不影响读取 */
    return rc;
}

int cc_db_msgs_latest(cc_db *db, const char *room_id, size_t limit, cc_db_msg **out, size_t *n, cc_db_room_info *info) {
    if (out) *out = NULL;
    if (n) *n = 0;
    if (!db || !id_ok(room_id) || !out || !n) return CC_ERR_INVALID;
    msg_args a;
    memset(&a, 0, sizeof a);
    a.room = room_id;
    a.limit = limit;
    a.rows = out;
    a.n = n;
    a.info = info;
    return call(db, j_latest, &a);
}

static int j_before(cc_db *db, void *p) {
    msg_args *a = (msg_args *)p;
    int rc = 0;
    cc_kvlog *l = room_log(db, a->room, false, &rc);
    if (!l) return rc;
    size_t pos = cc_kvlog_lower_bound(l, a->sort), cnt = cc_kvlog_count(l), il = strlen(a->id);
    while (pos < cnt) { /* 同一排序键里按键比较，找第一个 >= (sort, id) 的位置 */
        cc_kv_info info;
        if (cc_kvlog_at(l, pos, &info) != 0 || info.sort != a->sort) break;
        size_t m = info.key_len < il ? info.key_len : il;
        int c = memcmp(info.key, a->id, m);
        if (c > 0 || (c == 0 && info.key_len >= il)) break;
        pos++;
    }
    size_t from = pos > a->limit ? pos - a->limit : 0;
    return read_range(l, from, pos, a->rows, a->n);
}

int cc_db_msgs_before(cc_db *db, const char *room_id, int64_t sort_us, const char *id, size_t limit, cc_db_msg **out,
                      size_t *n) {
    if (out) *out = NULL;
    if (n) *n = 0;
    if (!db || !id_ok(room_id) || !id_ok(id) || !out || !n) return CC_ERR_INVALID;
    msg_args a;
    memset(&a, 0, sizeof a);
    a.room = room_id;
    a.id = id;
    a.sort = sort_us;
    a.limit = limit;
    a.rows = out;
    a.n = n;
    return call(db, j_before, &a);
}

static int j_get(cc_db *db, void *p) {
    msg_args *a = (msg_args *)p;
    int rc = 0;
    db->cnt.msg_gets++;
    cc_kvlog *l = room_log(db, a->room, false, &rc);
    if (!l) return rc ? rc : 1;
    char *v = NULL;
    size_t n = 0;
    int64_t sort = 0;
    rc = cc_kvlog_get(l, a->id, strlen(a->id), &v, &n, &sort);
    if (rc == 0) rc = fill_msg(a->id, strlen(a->id), sort, v, n, a->out);
    free(v);
    return rc;
}

int cc_db_msg_get(cc_db *db, const char *room_id, const char *id, cc_db_msg *out) {
    if (out) memset(out, 0, sizeof *out);
    if (!db || !id_ok(room_id) || !id_ok(id) || !out) return CC_ERR_INVALID;
    msg_args a;
    memset(&a, 0, sizeof a);
    a.room = room_id;
    a.id = id;
    a.out = out;
    return call(db, j_get, &a);
}

/* ---------------------------------------------------------------- 翻译缓存（存储线程部分） */

/* 翻译值：'T' + 消息 created_at 微秒（8 字节小端，0 = 不知道）+ 结果 JSON。不以 'T' 开头的是早期格式（只有 JSON，时间按 0） */
#define TR_TAG 'T'

static int64_t tr_time(const char *v, size_t n) {
    if (n < 9 || v[0] != TR_TAG) return 0;
    uint64_t t = 0;
    for (int i = 0; i < 8; i++) t |= (uint64_t)(unsigned char)v[1 + i] << (8 * i);
    return (int64_t)t;
}

/* 键里 room 部分的长度（键 = room 0x1F msg 0x1F 摘要） */
static size_t tr_key_room_len(const char *k, size_t kl) {
    const char *sep = memchr(k, 0x1f, kl);
    return sep ? (size_t)(sep - k) : kl;
}

static int tri_cmp(const tr_room *r, const char *room, size_t rl) {
    size_t m = r->rl < rl ? r->rl : rl;
    int c = memcmp(r->room, room, m);
    if (c) return c;
    return (r->rl > rl) - (r->rl < rl);
}

static void tri_reset(cc_db *db) {
    for (size_t i = 0; i < db->ntri; i++) free(db->tri[i].room);
    free(db->tri);
    db->tri = NULL;
    db->ntri = db->captri = 0;
    db->tri_ready = false;
}

/* 找或建（create）某会话的索引项；内存不足返回 NULL */
static tr_room *tri_get(cc_db *db, const char *room, size_t rl, bool create) {
    size_t lo = 0, hi = db->ntri;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int c = tri_cmp(&db->tri[mid], room, rl);
        if (c == 0) return &db->tri[mid];
        if (c < 0) lo = mid + 1;
        else hi = mid;
    }
    if (!create) return NULL;
    if (db->ntri == db->captri) {
        size_t nc = db->captri ? db->captri * 2 : 16;
        tr_room *nv = realloc(db->tri, nc * sizeof *nv);
        if (!nv) return NULL;
        db->tri = nv;
        db->captri = nc;
    }
    char *r = dupn(room, rl);
    if (!r) return NULL;
    memmove(db->tri + lo + 1, db->tri + lo, (db->ntri - lo) * sizeof *db->tri);
    db->tri[lo] = (tr_room){ r, rl, 0, INT64_MAX, true };
    db->ntri++;
    return &db->tri[lo];
}

/* 第一次用到时从键建索引（只看键，不读值；各会话的时间下界未知） */
static int tri_build(cc_db *db) {
    if (db->tri_ready) return 0;
    tri_reset(db);
    size_t n = cc_kvlog_count(db->tr);
    for (size_t i = 0; i < n; i++) {
        cc_kv_info info;
        if (cc_kvlog_at(db->tr, i, &info) != 0) continue;
        tr_room *r = tri_get(db, (const char *)info.key, tr_key_room_len((const char *)info.key, info.key_len), true);
        if (!r) {
            tri_reset(db);
            return CC_ERR_NOMEM;
        }
        r->n++;
        r->min_known = false;
    }
    db->tri_ready = true;
    return 0;
}

/* 写入一条译文后更新索引（is_new：新键） */
static void tri_added(cc_db *db, const char *key, size_t kl, int64_t t, bool is_new) {
    if (!db->tri_ready) return;
    tr_room *r = tri_get(db, key, tr_key_room_len(key, kl), true);
    if (!r) { /* 内存不足：丢掉索引，下次重建 */
        tri_reset(db);
        return;
    }
    if (!r->n) { /* 该会话原来没有译文：下界从这条开始 */
        r->min_known = true;
        r->min_us = INT64_MAX;
    }
    if (is_new) r->n++;
    if (t < r->min_us) r->min_us = t;
}

static void tri_removed(cc_db *db, const char *key, size_t kl) {
    if (!db->tri_ready) return;
    tr_room *r = tri_get(db, key, tr_key_room_len(key, kl), false);
    if (r && r->n) r->n--;
}

/* 记下一个没删成译文的会话（翻译日志不可用或删除出错）：句柄可用后删掉该会话的全部译文（tr_purge_run）。
 * 排定一次翻译日志的维护，让空闲的存储线程也会去重开句柄。只有内存不足时返回错误。 */
static int tr_purge_add(cc_db *db, const char *room) {
    for (size_t i = 0; i < db->ntrp; i++)
        if (strcmp(db->trp[i], room) == 0) return 0;
    if (db->ntrp == db->captrp) {
        size_t nc = db->captrp ? db->captrp * 2 : 8;
        char **nv = realloc(db->trp, nc * sizeof *nv);
        if (!nv) return CC_ERR_NOMEM;
        db->trp = nv;
        db->captrp = nc;
    }
    char *r = dups(room);
    if (!r) return CC_ERR_NOMEM;
    db->trp[db->ntrp++] = r;
    schedule_compact(db, &db->tr_due);
    cc_log(CC_LOG_WARN, "db", "translations unavailable, removal deferred");
    return 0;
}

/* 删除某会话的翻译：ids 不为 NULL 时只删这些消息 ID（已排序）；否则 cutoff > 0 时删消息时间 <= cutoff 的（时间不知道、
 * 值读不出来的也删），cutoff <= 0 时删整个会话的。删掉了就压实翻译日志（now 为 false 时延后合并，见 schedule_compact），
 * 被删的译文不留在文件里；压实失败已排定重试，不算这里的错误。按会话索引先判断：该会话没有译文、或时间下界晚于 cutoff
 * 时直接返回，不扫描也不读值。翻译日志不可用（句柄丢了且重开失败）时记下该会话（tr_purge_add），返回 0，不挡调用方的
 * 消息侧处理；删除出错时同样记下，返回错误。 */
static int tr_remove(cc_db *db, const char *room, char **ids, size_t nids, int64_t cutoff, bool now) {
    if (!db->tr) return tr_purge_add(db, room);
    int rc = tri_build(db);
    if (rc) return rc;
    size_t rl = strlen(room);
    tr_room *ri = tri_get(db, room, rl, false);
    if (!ri || !ri->n) return 0;
    bool by_time = !ids && cutoff > 0;
    if (by_time && ri->min_known && ri->min_us > cutoff) return 0;
    size_t n = cc_kvlog_count(db->tr);
    char **dead = NULL;
    size_t *dl = NULL, nd = 0, cap = 0;
    int64_t smin = INT64_MAX; /* 留下的译文里最早的消息时间 */
    for (size_t i = 0; i < n && rc == 0; i++) {
        cc_kv_info info;
        if (cc_kvlog_at(db->tr, i, &info) != 0) continue;
        db->cnt.tr_keys_scanned++;
        const char *k = (const char *)info.key;
        if (info.key_len <= rl + 1 || k[rl] != 0x1f || memcmp(k, room, rl) != 0) continue;
        if (by_time) {
            char *v = NULL;
            size_t vn = 0;
            db->cnt.tr_values_read++;
            int64_t t = cc_kvlog_read_at(db->tr, i, &v, &vn) == 0 ? tr_time(v, vn) : 0; /* 读不出来按时间未知：删 */
            free(v);
            if (t > cutoff) {
                if (t < smin) smin = t;
                continue;
            }
            if (cc_kvlog_at(db->tr, i, &info) != 0) continue; /* 读值之后重新取键指针 */
            k = (const char *)info.key;
        }
        if (ids) {
            const char *mid = k + rl + 1;
            const char *end = memchr(mid, 0x1f, info.key_len - rl - 1);
            if (!end) continue;
            char tmp[CC_DB_ID_MAX + 1];
            size_t ml = (size_t)(end - mid);
            if (ml > CC_DB_ID_MAX) continue;
            memcpy(tmp, mid, ml);
            tmp[ml] = 0;
            const char *t = tmp;
            if (!bsearch(&t, ids, nids, sizeof *ids, cmp_str)) continue;
        }
        if (nd == cap) {
            size_t nc = cap ? cap * 2 : 16;
            char **a = realloc(dead, nc * sizeof *a);
            if (!a) {
                rc = CC_ERR_NOMEM;
                break;
            }
            dead = a;
            size_t *b = realloc(dl, nc * sizeof *b);
            if (!b) {
                rc = CC_ERR_NOMEM;
                break;
            }
            dl = b;
            cap = nc;
        }
        dead[nd] = dupn(k, info.key_len);
        if (!dead[nd]) {
            rc = CC_ERR_NOMEM;
            break;
        }
        dl[nd++] = info.key_len;
    }
    for (size_t i = 0; rc == 0 && i < nd; i++) rc = cc_kvlog_del(db->tr, dead[i], dl[i]);
    free_keys(dead, dl, nd);
    if (rc) {
        tri_reset(db); /* 删了一部分：索引计数不准了，下次重建 */
        if (rc != CC_ERR_NOMEM) tr_purge_add(db, room);
        return rc;
    }
    ri = tri_get(db, room, rl, false);
    if (ri) {
        ri->n = ri->n > nd ? ri->n - nd : 0;
        if (by_time) { /* 这次看过该会话全部译文：下界是确切值 */
            ri->min_known = true;
            ri->min_us = smin;
        }
    }
    if (!nd) return 0;
    if (now) compact_tr(db); /* 失败已排定重试 */
    else schedule_compact(db, &db->tr_due);
    return 0;
}

/* 翻译日志重新可用后，删掉之前没删成的会话的全部译文并立即压实（其中可能有加密消息的译文） */
static void tr_purge_run(cc_db *db) {
    if (!db->tr || !db->ntrp) return;
    char **v = db->trp;
    size_t n = db->ntrp;
    db->trp = NULL;
    db->ntrp = db->captrp = 0;
    for (size_t i = 0; i < n; i++) {
        tr_remove(db, v[i], NULL, 0, 0, false); /* 删除出错时它自己再记下 */
        free(v[i]);
    }
    free(v);
    if (db->tr && db->tr_due) {
        if (has_garbage(db->tr)) compact_tr(db); /* 失败已排定重试 */
        else db->tr_due = db->tr_fails = 0;
    }
}

/* 删这些消息 ID 的翻译（ids 不必排序）；now 见 tr_remove */
static int tr_remove_ids(cc_db *db, const char *room, const char **ids, size_t n, bool now) {
    if (!n) return 0;
    char **v = malloc(n * sizeof *v);
    if (!v) return CC_ERR_NOMEM;
    for (size_t i = 0; i < n; i++) v[i] = (char *)ids[i];
    if (n > 1) qsort(v, n, sizeof *v, cmp_str);
    int rc = tr_remove(db, room, v, n, 0, now);
    free(v);
    return rc;
}

/* ---------------------------------------------------------------- 截断、清空与待发索引 */

static int j_truncate(cc_db *db, void *p) {
    msg_args *a = (msg_args *)p;
    if (a->removed) *a->removed = 0;
    int rc = 0;
    cc_kvlog *l = room_log(db, a->room, false, &rc);
    if (!l && rc) return rc;
    /* 翻译按消息时间删（不管有没有消息日志：没有缓存消息的会话也可能有翻译）；翻译日志出错不挡消息截断 */
    int trc = tr_remove(db, a->room, NULL, 0, a->cutoff, false);
    if (!l) return trc;
    /* 排序键 <= cutoff 的已确认行（待发行不动） */
    size_t end = a->cutoff == INT64_MAX ? cc_kvlog_count(l) : cc_kvlog_lower_bound(l, a->cutoff + 1);
    char **keys;
    size_t *lens, nk;
    rc = collect_keys(l, 0, end, pred_confirmed, NULL, (size_t)-1, &keys, &lens, &nk);
    for (size_t i = 0; rc == 0 && i < nk; i++) rc = cc_kvlog_del(l, keys[i], lens[i]);
    free_keys(keys, lens, nk);
    if (a->removed) *a->removed = nk;
    if (rc || !nk) return rc ? rc : trc;
    schedule_compact(db, &db->chats_due); /* 会话预览里可能还有被删消息的正文 */
    size_t confirmed = 0, pending = 0;
    count_rows(l, &confirmed, &pending);
    room_state st = state_get(db, a->room);
    if (!confirmed) {
        rc = cc_kvlog_del(db->rooms, a->room, strlen(a->room));
        if (rc == 0 && !pending) {
            rc = remove_room_log(db, a->room);
            return rc ? rc : trc;
        }
    } else if (st.has) {
        rc = state_put(db, a->room, false, st.validated); /* 更早的已被服务端隐藏 */
    }
    if (rc == 0) compact_room(db, l); /* 被删的正文还在旧记录里：压实掉（失败已排定重试，不影响返回值） */
    return rc ? rc : trc;
}

int cc_db_msgs_truncate(cc_db *db, const char *room_id, int64_t cutoff_us, size_t *removed) {
    if (removed) *removed = 0;
    if (!db || !id_ok(room_id)) return CC_ERR_INVALID;
    if (cutoff_us <= 0) return 0;
    msg_args a;
    memset(&a, 0, sizeof a);
    a.room = room_id;
    a.cutoff = cutoff_us;
    a.removed = removed;
    return call(db, j_truncate, &a);
}

int64_t cc_db_chat_cutoff_us(const char *chat_json) {
    if (!chat_json) return 0;
    cj_doc *d = cj_read(chat_json, strlen(chat_json), NULL);
    cj_val *root = cj_doc_get_root(d);
    int64_t a = cc_db_time_us(cj_get_str(cj_obj_get(root, "history_cleared_at")));
    int64_t b = cc_db_time_us(cj_get_str(cj_obj_get(root, "chat_deleted_at")));
    cj_doc_free(d);
    return a > b ? a : b;
}

static int outbox_remove_room(cc_db *db, const char *room) {
    size_t rl = strlen(room), n = cc_kvlog_count(db->outbox);
    char **keys = NULL;
    size_t *lens = NULL, nk = 0;
    int rc = collect_keys(db->outbox, 0, n, NULL, NULL, (size_t)-1, &keys, &lens, &nk);
    for (size_t i = 0; rc == 0 && i < nk; i++)
        if (lens[i] > rl && memcmp(keys[i], room, rl) == 0 && keys[i][rl] == 0x1f) rc = cc_kvlog_del(db->outbox, keys[i], lens[i]);
    free_keys(keys, lens, nk);
    return rc;
}

static int j_room_clear(cc_db *db, void *p) {
    msg_args *a = (msg_args *)p;
    int rc = remove_room_log(db, a->room);
    int r = cc_kvlog_del(db->rooms, a->room, strlen(a->room));
    if (!rc) rc = r;
    r = outbox_remove_room(db, a->room);
    if (!rc) rc = r;
    r = tr_remove(db, a->room, NULL, 0, 0, false);
    if (!rc) rc = r;
    schedule_compact(db, &db->chats_due); /* 会话预览里可能还有这个会话的消息正文 */
    return rc;
}

int cc_db_room_clear(cc_db *db, const char *room_id) {
    if (!db || !id_ok(room_id)) return CC_ERR_INVALID;
    msg_args a;
    memset(&a, 0, sizeof a);
    a.room = room_id;
    return call(db, j_room_clear, &a);
}

typedef struct {
    char ***out;
    size_t *n;
} outbox_args;

static int j_outbox(cc_db *db, void *p) {
    outbox_args *a = (outbox_args *)p;
    char **keys;
    size_t *lens, nk;
    int rc = collect_keys(db->outbox, 0, cc_kvlog_count(db->outbox), NULL, NULL, (size_t)-1, &keys, &lens, &nk);
    char **res = nk ? calloc(2 * nk, sizeof *res) : NULL;
    size_t k = 0;
    if (nk && !res) rc = CC_ERR_NOMEM;
    for (size_t i = 0; rc == 0 && i < nk; i++) {
        char *sep = memchr(keys[i], 0x1f, lens[i]);
        if (!sep) {
            cc_kvlog_del(db->outbox, keys[i], lens[i]);
            continue;
        }
        *sep = 0;
        const char *room = keys[i], *lid = sep + 1;
        int r = 0;
        cc_kvlog *l = id_ok(room) ? room_log(db, room, false, &r) : NULL;
        if (!l && r) { /* 日志暂时打不开（句柄、磁盘错误）：索引留着下次再核对，这次不返回 */
            cc_log(CC_LOG_WARN, "db", "outbox: open log failed rc=%d, kept", r);
            continue;
        }
        if (!l || !cc_kvlog_has(l, lid, strlen(lid))) { /* 崩溃残留：文件或行确实不在 */
            *sep = 0x1f;
            cc_kvlog_del(db->outbox, keys[i], lens[i]);
            continue;
        }
        res[2 * k] = dups(room);
        res[2 * k + 1] = dups(lid);
        if (!res[2 * k] || !res[2 * k + 1]) {
            rc = CC_ERR_NOMEM;
            k++;
            break;
        }
        k++;
    }
    free_keys(keys, lens, nk);
    if (rc) {
        cc_db_strings_free(res, 2 * k);
        return rc;
    }
    *a->out = res;
    *a->n = k;
    return 0;
}

int cc_db_outbox(cc_db *db, char ***out, size_t *n) {
    if (out) *out = NULL;
    if (n) *n = 0;
    if (!db || !out || !n) return CC_ERR_INVALID;
    outbox_args a = { out, n };
    return call(db, j_outbox, &a);
}

void cc_db_strings_free(char **v, size_t n) {
    if (!v) return;
    for (size_t i = 0; i < n; i++) free(v[i]);
    free(v);
}

/* ---------------------------------------------------------------- 会话表 */

/* 校验会话对象并按模式规范化：非持久化时去掉 last_message，持久化时去掉 last_message 里的加密字段（都要重新序列化），
 * 否则原文。*out 为 malloc 副本 */
static int norm_chat(const char *room, const char *json, bool persist, char **out, size_t *len) {
    *out = NULL;
    if (!json) return CC_ERR_INVALID;
    size_t n = strlen(json);
    if (n > CC_DB_CHAT_MAX) return CC_ERR_TOO_BIG;
    cj_err err = { 0 };
    cj_doc *d = cj_read(json, n, &err);
    cj_val *root = cj_doc_get_root(d);
    if (!d && err.msg == cj_err_nomem) return CC_ERR_NOMEM;
    if (!cj_is_obj(root) || !cj_is_str(cj_obj_get(root, "room_id")) || strcmp(cj_get_str(cj_obj_get(root, "room_id")), room) != 0) {
        cj_doc_free(d);
        return CC_ERR_INVALID;
    }
    cj_val *lm = cj_obj_get(root, "last_message");
    /* 加密字段任何模式都不落盘（Flutter ChatMessagePreview.toCacheJson 按白名单只存 id、content、message_type、
     * created_at、sender_*、is_sticker，同样丢掉这两个字段；服务端 ChatMessagePreview 目前也不带它们，这里是防御） */
    bool enc = cj_is_obj(lm) && (cj_obj_get(lm, "encrypted_content") || cj_obj_get(lm, "encryption_metadata"));
    if (!lm || (persist && !enc)) {
        cj_doc_free(d);
        *out = dupn(json, n);
        *len = n;
        return *out ? 0 : CC_ERR_NOMEM;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    for (size_t i = 0; i < cj_obj_size(root); i++) {
        cj_val *k = cj_obj_key_at(root, i);
        if (strcmp(cj_get_str(k), "last_message") == 0) {
            if (!persist) continue; /* 非持久化：整个预览都不写 */
            cj_w_key(&w, "last_message");
            cj_w_obj_begin(&w);
            for (size_t j = 0; j < cj_obj_size(lm); j++) {
                const char *lk = cj_get_str(cj_obj_key_at(lm, j));
                if (strcmp(lk, "encrypted_content") == 0 || strcmp(lk, "encryption_metadata") == 0) continue;
                cj_w_key(&w, lk);
                cj_w_val(&w, cj_obj_val_at(lm, j));
            }
            cj_w_obj_end(&w);
            continue;
        }
        cj_w_key(&w, cj_get_str(k));
        cj_w_val(&w, cj_obj_val_at(root, i));
    }

    cj_w_obj_end(&w);
    cj_doc_free(d);
    *out = cj_w_finish(&w, len);
    return *out ? 0 : CC_ERR_NOMEM;
}

typedef struct {
    const cc_db_chat_in *in;
    size_t n;
    int64_t validated;
    size_t *written;
    const char *room, *json;
    int64_t pos;
    cc_db_chat **rows;
    size_t *nrows;
    int64_t *validated_out;
} chat_args;

/* 写一行：内容与位置都没变就跳过；返回 1 表示写了 */
static int chat_write(cc_db *db, const char *room, int64_t pos, const char *v, size_t vl) {
    char *old = NULL;
    size_t ol = 0;
    int64_t os = 0;
    if (cc_kvlog_get(db->chats, room, strlen(room), &old, &ol, &os) == 0) {
        bool same = os == pos && ol == vl && memcmp(old, v, vl) == 0;
        free(old);
        if (same) return 0;
    }
    int rc = cc_kvlog_put(db->chats, room, strlen(room), pos, v, vl);
    return rc ? rc : 1;
}

typedef struct {
    const char *room;
    size_t idx;
} room_idx;

static int cmp_room_idx(const void *a, const void *b) {
    const room_idx *x = (const room_idx *)a, *y = (const room_idx *)b;
    int c = strcmp(x->room, y->room);
    if (c) return c;
    return (x->idx > y->idx) - (x->idx < y->idx);
}

static int j_chats_replace(cc_db *db, void *p) {
    chat_args *a = (chat_args *)p;
    bool persist = persist_now(db);
    size_t n = a->n;
    char **vals = n ? calloc(n, sizeof *vals) : NULL;
    size_t *lens = n ? calloc(n, sizeof *lens) : NULL;
    room_idx *ri = n ? malloc(n * sizeof *ri) : NULL;
    bool *skip = n ? calloc(n, sizeof *skip) : NULL;
    int rc = (n && (!vals || !lens || !ri || !skip)) ? CC_ERR_NOMEM : 0;
    for (size_t i = 0; rc == 0 && i < n; i++) {
        if (!id_ok(a->in[i].room_id)) rc = CC_ERR_INVALID;
        else rc = norm_chat(a->in[i].room_id, a->in[i].json, persist, &vals[i], &lens[i]);
        if (rc == 0) {
            ri[i].room = a->in[i].room_id;
            ri[i].idx = i;
        }
    }
    if (rc == 0 && n > 1) { /* 重复的 room_id 取第一个 */
        qsort(ri, n, sizeof *ri, cmp_room_idx);
        for (size_t i = 1; i < n; i++)
            if (strcmp(ri[i].room, ri[i - 1].room) == 0) skip[ri[i].idx] = true;
    }
    size_t written = 0;
    if (rc == 0) {
        char **keys;
        size_t *kl, nk;
        rc = collect_keys(db->chats, 0, cc_kvlog_count(db->chats), NULL, NULL, (size_t)-1, &keys, &kl, &nk);
        for (size_t i = 0; rc == 0 && i < nk; i++) {
            room_idx probe = { keys[i], 0 };
            /* 按 room 二分（ri 按 room、idx 排序；只比 room） */
            size_t lo = 0, hi = n;
            bool found = false;
            while (lo < hi) {
                size_t mid = lo + (hi - lo) / 2;
                int c = strcmp(ri[mid].room, probe.room);
                if (c == 0) {
                    found = true;
                    break;
                }
                if (c < 0) lo = mid + 1;
                else hi = mid;
            }
            if (!found) {
                rc = cc_kvlog_del(db->chats, keys[i], kl[i]);
                schedule_compact(db, &db->chats_due); /* 删掉的会话的预览正文不留在旧记录里 */
            }
        }
        free_keys(keys, kl, nk);
        int64_t pos = 0;
        for (size_t i = 0; rc == 0 && i < n; i++) {
            if (skip[i]) continue;
            int r = chat_write(db, a->in[i].room_id, pos++, vals[i], lens[i]);
            if (r < 0) rc = r;
            else written += (size_t)r;
        }
    }
    for (size_t i = 0; vals && i < n; i++) free(vals[i]);
    free(vals);
    free(lens);
    free(ri);
    free(skip);
    if (a->written) *a->written = written;
    if (rc == 0 && a->validated != db->chats_validated) {
        db->chats_validated = a->validated;
        rc = meta_write(db);
    }
    return rc;
}

int cc_db_chats_replace(cc_db *db, const cc_db_chat_in *in, size_t n, int64_t validated_at_ms, size_t *written) {
    if (written) *written = 0;
    if (!db || (n && !in)) return CC_ERR_INVALID;
    chat_args a;
    memset(&a, 0, sizeof a);
    a.in = in;
    a.n = n;
    a.validated = validated_at_ms;
    a.written = written;
    return call(db, j_chats_replace, &a);
}

static int j_chat_put(cc_db *db, void *p) {
    chat_args *a = (chat_args *)p;
    char *v = NULL;
    size_t vl = 0;
    int rc = norm_chat(a->room, a->json, persist_now(db), &v, &vl);
    if (rc == 0) {
        rc = chat_write(db, a->room, a->pos, v, vl);
        if (rc > 0) rc = 0;
    }
    free(v);
    return rc;
}

int cc_db_chat_put(cc_db *db, const char *room_id, int64_t pos, const char *json) {
    if (!db || !id_ok(room_id) || !json) return CC_ERR_INVALID;
    chat_args a;
    memset(&a, 0, sizeof a);
    a.room = room_id;
    a.json = json;
    a.pos = pos;
    return call(db, j_chat_put, &a);
}

static int j_chat_remove(cc_db *db, void *p) {
    chat_args *a = (chat_args *)p;
    if (!cc_kvlog_has(db->chats, a->room, strlen(a->room))) return 0;
    int rc = cc_kvlog_del(db->chats, a->room, strlen(a->room));
    if (rc == 0) schedule_compact(db, &db->chats_due); /* 删掉的会话的预览正文不留在旧记录里 */
    return rc;
}

int cc_db_chat_remove(cc_db *db, const char *room_id) {
    if (!db || !id_ok(room_id)) return CC_ERR_INVALID;
    chat_args a;
    memset(&a, 0, sizeof a);
    a.room = room_id;
    return call(db, j_chat_remove, &a);
}

void cc_db_chats_free(cc_db_chat *rows, size_t n) {
    if (!rows) return;
    for (size_t i = 0; i < n; i++) {
        free(rows[i].room_id);
        free(rows[i].json);
    }
    free(rows);
}

static int j_chats_load(cc_db *db, void *p) {
    chat_args *a = (chat_args *)p;
    size_t n = cc_kvlog_count(db->chats);
    if (a->validated_out) *a->validated_out = db->chats_validated;
    if (!n) return 0;
    cc_db_chat *rows = calloc(n, sizeof *rows);
    if (!rows) return CC_ERR_NOMEM;
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        cc_kv_info info;
        if (cc_kvlog_at(db->chats, i, &info) != 0) continue;
        rows[k].room_id = dupn((const char *)info.key, info.key_len);
        rows[k].pos = info.sort;
        size_t vl = 0;
        int rc = rows[k].room_id ? cc_kvlog_read_at(db->chats, i, &rows[k].json, &vl) : CC_ERR_NOMEM;
        if (rc) {
            free(rows[k].room_id);
            rows[k].room_id = NULL;
            if (rc == CC_ERR_NOMEM) {
                cc_db_chats_free(rows, k);
                return rc;
            }
            continue;
        }
        k++;
    }
    *a->rows = rows;
    *a->nrows = k;
    return 0;
}

int cc_db_chats_load(cc_db *db, cc_db_chat **out, size_t *n, int64_t *validated_at_ms) {
    if (out) *out = NULL;
    if (n) *n = 0;
    if (validated_at_ms) *validated_at_ms = 0;
    if (!db || !out || !n) return CC_ERR_INVALID;
    chat_args a;
    memset(&a, 0, sizeof a);
    a.rows = out;
    a.nrows = n;
    a.validated_out = validated_at_ms;
    return call(db, j_chats_load, &a);
}

/* ---------------------------------------------------------------- 整体清理（模式切换、手动退出） */

/* 要删哪些日志文件。压实临时文件（*.log.compact）三种情况都删：它只是压实中途崩溃的残留，里面也有正文 */
enum { WIPE_MESSAGES, WIPE_CACHES, WIPE_ALL };

typedef struct {
    char **names;
    size_t n, cap;
    int mode; /* WIPE_MESSAGES 只删消息日志；WIPE_CACHES 除草稿外都删；WIPE_ALL 连草稿一起删 */
} dir_names;

static int collect_logs(void *user, const char *name, uint64_t size, bool is_dir) {
    (void)size;
    dir_names *d = (dir_names *)user;
    size_t n = strlen(name);
    bool tmp = n > 12 && strcmp(name + n - 12, ".log.compact") == 0;
    if (is_dir || (!tmp && (n < 5 || strcmp(name + n - 4, ".log") != 0))) return 0;
    for (int i = 0; !tmp && k_fixed_logs[i]; i++)
        if (strcmp(name, k_fixed_logs[i]) == 0) {
            if (d->mode == WIPE_MESSAGES) return 0;
            if (d->mode == WIPE_CACHES && strcmp(name, "drafts.log") == 0) return 0;
        }
    if (d->n == d->cap) {
        size_t nc = d->cap ? d->cap * 2 : 32;
        char **nv = realloc(d->names, nc * sizeof *nv);
        if (!nv) return CC_ERR_NOMEM;
        d->names = nv;
        d->cap = nc;
    }
    d->names[d->n] = dups(name);
    if (!d->names[d->n]) return CC_ERR_NOMEM;
    d->n++;
    return 0;
}

/* 删除目录里按 mode 选中的日志文件（经 db 的故障注入）；zero 为 true 时删不掉就清零 */
static int remove_listed(const char *dir, int mode, cc_db *db, bool zero) {
    dir_names d = { NULL, 0, 0, mode };
    int rc = cc_dir_list(dir, collect_logs, &d);
    for (size_t i = 0; i < d.n; i++) {
        size_t pl = strlen(dir) + 1 + strlen(d.names[i]) + 1;
        char *path = malloc(pl);
        int r = CC_ERR_NOMEM;
        if (path) {
            snprintf(path, pl, "%s" SEP "%s", dir, d.names[i]);
            r = db_rm_or_zero(db, path, zero);
            free(path);
        }
        if (r && !rc) rc = r;
        free(d.names[i]);
    }
    free(d.names);
    return rc;
}

/* 目录里还有没有消息日志或压实临时文件 */
static bool has_message_files(const char *dir) {
    dir_names d = { NULL, 0, 0, WIPE_MESSAGES };
    int rc = cc_dir_list(dir, collect_logs, &d);
    bool any = rc != 0 || d.n > 0; /* 列不出来按“有”处理，宁可多清一次 */
    for (size_t i = 0; i < d.n; i++) free(d.names[i]);
    free(d.names);
    return any;
}

/* 关闭并删除日志文件；all 为 true 时连会话表、缓存状态、待发索引、翻译一起删（保留草稿） */
static int wipe_logs(cc_db *db, bool all) {
    close_all_room_logs(db);
    if (all) {
        cc_kvlog_close(db->chats);
        db->chats = NULL;
        db->chats_due = 0;
        db->chats_fails = 0;
    }
    cc_kvlog_close(db->rooms);
    cc_kvlog_close(db->outbox);
    cc_kvlog_close(db->tr);
    db->rooms = db->outbox = db->tr = NULL;
    db->tr_due = 0;
    db->tr_fails = 0;
    tri_reset(db);
    int rc = remove_listed(cc_store_dir(db->store), all ? WIPE_CACHES : WIPE_MESSAGES, db, true);
    if (!all) { /* 只删了消息日志：缓存状态、待发索引、翻译仍是文件，一并清空 */
        int r = remove_log_files(db, "rooms", true);
        if (r && !rc) rc = r;
        r = remove_log_files(db, "outbox", true);
        if (r && !rc) rc = r;
        r = remove_log_files(db, "translations", true);
        if (r && !rc) rc = r;
    }
    /* 重建（失败时句柄为 NULL，之后的操作返回错误而不是崩溃） */
    int r = 0;
    if (all && !db->chats) r = cc_store_open_log(db->store, "chats", &db->chats, NULL);
    if (r && !rc) rc = r;
    r = cc_store_open_log(db->store, "rooms", &db->rooms, NULL);
    if (r && !rc) rc = r;
    r = cc_store_open_log(db->store, "outbox", &db->outbox, NULL);
    if (r && !rc) rc = r;
    r = cc_store_open_log(db->store, "translations", &db->tr, NULL);
    if (r && !rc) rc = r;
    return rc;
}

/* 会话表里的 last_message 去掉后重写；*changed 为改写或删除的行数（可为 NULL） */
static int strip_chats(cc_db *db, size_t *changed) {
    if (changed) *changed = 0;
    size_t n = cc_kvlog_count(db->chats);
    char **keys;
    size_t *lens, nk;
    int rc = collect_keys(db->chats, 0, n, NULL, NULL, (size_t)-1, &keys, &lens, &nk);
    for (size_t i = 0; rc == 0 && i < nk; i++) {
        char *v = NULL, *nv = NULL;
        size_t vl = 0, nl = 0;
        int64_t pos = 0;
        if (cc_kvlog_get(db->chats, keys[i], lens[i], &v, &vl, &pos) != 0) continue;
        int r = norm_chat(keys[i], v, false, &nv, &nl);
        bool ch = true;
        if (r == 0 && (nl != vl || memcmp(nv, v, vl) != 0)) rc = cc_kvlog_put(db->chats, keys[i], lens[i], pos, nv, nl);
        else if (r == CC_ERR_INVALID) rc = cc_kvlog_del(db->chats, keys[i], lens[i]);
        else ch = false;
        if (ch && changed) (*changed)++;
        free(v);
        free(nv);
    }
    free_keys(keys, lens, nk);
    return rc;
}

typedef struct {
    bool persist;
} mode_args;

/* 非持久化模式下的清理：删消息日志与压实临时文件、清空缓存状态 / 待发索引 / 翻译、去掉会话表里的 last_message 并压实。
 * force 为 false 时只在上次没清完（scrub_pending）或发现残留时才做。先把 scrub_pending 落进 meta 再动手，全部成功后才清掉：
 * 中途失败或崩溃，下次打开或再次 set_persist(false) 时会再清。打开账号时（存储线程启动前）也调用。 */
static int scrub(cc_db *db, bool force) {
    if (!force && !db->scrub_pending) {
        size_t changed = 0;
        bool residue = has_message_files(cc_store_dir(db->store)) || cc_kvlog_count(db->rooms) ||
                       cc_kvlog_count(db->outbox) || cc_kvlog_count(db->tr) || !db->rooms || !db->outbox || !db->tr;
        if (!residue) { /* 会话表：有 last_message 就就地去掉并压实（不必为此删别的） */
            int r = strip_chats(db, &changed);
            if (r == 0 && changed) r = compact_chats(db);
            return r;
        }
    }
    int rc = 0;
    if (!db->scrub_pending) {
        db->scrub_pending = true;
        rc = meta_write(db);
    }
    int r = wipe_logs(db, false);
    if (r && !rc) rc = r;
    r = db->chats ? strip_chats(db, NULL) : CC_ERR_IO;
    if (r == 0) r = compact_chats(db); /* 被覆盖的旧记录里还有消息正文：压实掉 */
    if (r && !rc) rc = r;
    if (rc == 0) {
        db->scrub_pending = false;
        rc = meta_write(db);
    } else {
        cc_log(CC_LOG_WARN, "db", "scrub incomplete rc=%d, will retry", rc);
    }
    return rc;
}

static int j_set_persist(cc_db *db, void *p) {
    mode_args *a = (mode_args *)p;
    cc_mutex_lock(&db->mmu);
    bool was = db->persist;
    db->persist = a->persist;
    cc_mutex_unlock(&db->mmu);
    if (!a->persist) return scrub(db, was); /* 刚切过来：一定清；本来就是：有残留或上次没清完才清 */
    if (was && !db->scrub_pending) return 0;
    db->scrub_pending = false; /* 回到持久化：旧残留本来就允许保存 */
    return meta_write(db);
}

int cc_db_set_persist(cc_db *db, bool persist) {
    if (!db) return CC_ERR_INVALID;
    mode_args a = { persist };
    return call(db, j_set_persist, &a);
}

bool cc_db_persist(cc_db *db) { return db && persist_now(db); }

/* 待发索引里的本地 ID 集合（ID 是 UUID，跨会话唯一，不必带会话） */
typedef struct {
    char **keys;
    size_t *lens, n;
} lid_set;

/* 要删的行：已确认的行，以及待发索引里没有的本地行（索引已删、行还在的孤儿：留着永远不会重发，只会一直显示“发送中”） */
static bool pred_not_indexed_pending(const cc_kv_info *info, void *user) {
    const lid_set *s = (const lid_set *)user;
    const char *k = (const char *)info->key;
    if (!is_local(k, info->key_len)) return true;
    for (size_t i = 0; i < s->n; i++) {
        const char *sep = memchr(s->keys[i], 0x1f, s->lens[i]);
        if (!sep) continue;
        size_t ln = s->lens[i] - (size_t)(sep + 1 - s->keys[i]);
        if (ln == info->key_len && memcmp(sep + 1, k, ln) == 0) return false;
    }
    return true;
}

/* 标记驱动的缓存清理：删会话表、缓存状态、翻译与消息日志里的已确认行，保留待发行（"local-" 行）与待发索引。
 * 没有待发行的消息日志整个删除（删不掉清零）；有待发行的只删已确认行再压实（不清零：会连待发行一起丢）。
 * 压实临时文件一律删除。消息日志按路径逐个打开检查（文件名可能经过编码，从名字反推不出会话）。
 * 只保留在待发索引（outbox）里有登记的本地行：索引读不了时整次失败、标记留着，不按“没有索引”去删。 */
static int wipe_keep_pending(cc_db *db) {
    if (!db->outbox) open_named(db, "outbox", &db->outbox);
    if (!db->outbox) return CC_ERR_IO;
    lid_set ls = { NULL, NULL, 0 };
    int lrc = collect_keys(db->outbox, 0, cc_kvlog_count(db->outbox), NULL, NULL, (size_t)-1, &ls.keys, &ls.lens, &ls.n);
    if (lrc) {
        free_keys(ls.keys, ls.lens, ls.n);
        return lrc;
    }
    close_all_room_logs(db);
    cc_kvlog_close(db->chats);
    cc_kvlog_close(db->rooms);
    cc_kvlog_close(db->tr);
    db->chats = db->rooms = db->tr = NULL;
    db->chats_due = db->tr_due = 0;
    db->chats_fails = db->tr_fails = 0;
    tri_reset(db);
    const char *dir = cc_store_dir(db->store);
    dir_names d = { NULL, 0, 0, WIPE_CACHES };
    int rc = cc_dir_list(dir, collect_logs, &d);
    for (size_t i = 0; i < d.n; i++) {
        const char *nm = d.names[i];
        size_t nl = strlen(nm);
        bool tmp = nl > 12 && strcmp(nm + nl - 12, ".log.compact") == 0;
        bool fixed = false;
        for (int k = 0; !tmp && k_fixed_logs[k]; k++)
            if (strcmp(nm, k_fixed_logs[k]) == 0) fixed = true;
        if (fixed && strcmp(nm, "outbox.log") == 0) { /* 待发索引保留 */
            free(d.names[i]);
            continue;
        }
        size_t pl = strlen(dir) + 1 + nl + 1;
        char *path = malloc(pl);
        int r = CC_ERR_NOMEM;
        if (path) {
            snprintf(path, pl, "%s" SEP "%s", dir, nm);
            cc_kvlog *l = NULL;
            bool keep = false;
            if (tmp || fixed) {
                r = db_rm_or_zero(db, path, true);
            } else if ((r = open_path(db, path, &l)) == 0) { /* 消息日志：打不开就留着重试（可能有待发行） */
                char **keys;
                size_t *lens, nk;
                size_t total = cc_kvlog_count(l);
                r = collect_keys(l, 0, total, pred_not_indexed_pending, &ls, (size_t)-1, &keys, &lens, &nk);
                keep = r != 0 || nk < total; /* 还有登记过的待发行（或没判断成）：不整删 */
                if (r == 0 && keep) {
                    for (size_t k = 0; r == 0 && k < nk; k++) r = cc_kvlog_del(l, keys[k], lens[k]);
                    if (r == 0 && (nk || has_garbage(l))) r = compact_raw(db, l); /* 上次删了没压成的也压 */
                }
                free_keys(keys, lens, nk);
                cc_kvlog_close(l);
                if (!keep) r = db_rm_or_zero(db, path, true);
            }
            free(path);
        }
        if (r && !rc) rc = r;
        free(d.names[i]);
    }
    free(d.names);
    free_keys(ls.keys, ls.lens, ls.n);
    int r = open_named(db, "chats", &db->chats);
    if (r && !rc) rc = r;
    r = open_named(db, "rooms", &db->rooms);
    if (r && !rc) rc = r;
    r = open_named(db, "translations", &db->tr);
    if (r && !rc) rc = r;
    return rc;
}

/* 缓存清理：先落 caches-clear.dat 标记再删（删不掉的清零），全部成功才去掉标记。
 * keep_pending 为 false（手动退出当场：cc_db_clear_caches）时连待发行与待发索引一起删，与 macOS
 * clearLocalStateAfterLogout 一致；为 true（标记驱动：打开时执行上次留下的标记、关闭时重试）时保留待发行与待发索引
 * （wipe_keep_pending）——标记执行时可能已经有了本次会话（或另一个实例）新写、还没发出去的消息，不能一起删。
 * 没完成（例如 Windows 上文件被别的程序占用）时标记留着：关闭时再试一次，之后打开该账号时先清再用，上一会话的会话表、
 * 已确认消息、翻译不会在下次登录时出现。标记写不进去且清理也失败（双重故障）时只剩关闭时的那次重试。 */
static int caches_wipe(cc_db *db, bool keep_pending) {
    db->caches_clear_pending = true;
    db->cnt.caches_wipes++;
    int mk = mark_write(db, CACHES_CLEAR_MARK);
    if (mk) cc_log(CC_LOG_WARN, "db", "caches clear mark rc=%d", mk);
    int rc = keep_pending ? wipe_keep_pending(db) : wipe_logs(db, true);
    int cl = cc_store_remove(db->store, CC_DB_CHATLIST_NAME); /* T080：会话分组、通用设置的缓存 */
    if (cl && !rc) rc = cl;
    cl = cc_store_remove(db->store, CC_DB_FRIENDS_NAME); /* T040：好友列表缓存 */
    if (cl && !rc) rc = cl;
    cl = cc_store_remove(db->store, CC_DB_STICKERS_NAME); /* T034：贴纸包缓存 */
    if (cl && !rc) rc = cl;
    cl = cc_store_remove(db->store, CC_DB_USERSET_NAME); /* T050：用户设置缓存 */
    if (cl && !rc) rc = cl;
    if (db->chats_validated) {
        db->chats_validated = 0;
        int r = meta_write(db);
        if (r && !rc) rc = r;
    }
    if (rc == 0) {
        db->caches_clear_pending = false;
        db->caches_clear_full = false;
        int x = cc_store_remove(db->store, CACHES_CLEAR_MARK);
        if (x) cc_log(CC_LOG_WARN, "db", "caches clear mark remove rc=%d", x); /* 留着只是下次打开多清一次（空的） */
    } else {
        cc_log(CC_LOG_WARN, "db", "caches clear incomplete rc=%d, will retry", rc);
    }
    return rc;
}

static int j_clear_caches(cc_db *db, void *p) {
    (void)p;
    int rc = caches_wipe(db, false); /* 手动退出当场：全删（含待发行） */
    if (rc) db->caches_clear_full = true;
    return rc;
}

int cc_db_clear_caches(cc_db *db) { return db ? call(db, j_clear_caches, NULL) : CC_ERR_INVALID; }

/* ---------------------------------------------------------------- 翻译缓存（公开部分） */

/* 键：room 0x1F msg 0x1F SHA-256(各字段长度前缀 + 内容) 十六进制 */
static int tr_key(const cc_db_tr_key *k, char *out, size_t cap, size_t *len) {
    if (!k || !id_ok(k->room_id) || !id_ok(k->message_id) || !k->original) return CC_ERR_INVALID;
    const char *f[4] = { k->original, k->source ? k->source : "", k->target ? k->target : "", k->engine ? k->engine : "" };
    cc_sha256_ctx c;
    cc_sha256_init(&c);
    for (int i = 0; i < 4; i++) {
        uint64_t n = strlen(f[i]);
        uint8_t b[8];
        for (int j = 0; j < 8; j++) b[j] = (uint8_t)(n >> (8 * j));
        cc_sha256_update(&c, b, 8);
        cc_sha256_update(&c, f[i], (size_t)n);
    }
    uint8_t d[32];
    cc_sha256_final(&c, d);
    char hex[65];
    cc_hex_lower(d, 32, hex);
    int n = snprintf(out, cap, "%s\x1f%s\x1f%s", k->room_id, k->message_id, hex);
    if (n <= 0 || (size_t)n >= cap) return CC_ERR_INVALID;
    *len = (size_t)n;
    return 0;
}

typedef struct {
    char key[CC_DB_ID_MAX * 2 + 70];
    size_t kl;
    const char *json;
    char **out;
    int64_t msg_us;
    bool encrypted;
} tr_args;

static int j_tr_get(cc_db *db, void *p) {
    tr_args *a = (tr_args *)p;
    size_t n = 0;
    int64_t sort = 0;
    char *v = NULL;
    int rc = cc_kvlog_get(db->tr, a->key, a->kl, &v, &n, &sort);
    if (rc) return rc;
    int64_t now = touch_ms(db);
    if (now - sort > TR_TOUCH_MS) cc_kvlog_put(db->tr, a->key, a->kl, now, v, n); /* 最近使用；失败不影响命中 */
    size_t off = n >= 9 && v[0] == TR_TAG ? 9 : 0;
    *a->out = dupn(v + off, n - off);
    free(v);
    return *a->out ? 0 : CC_ERR_NOMEM;
}

int cc_db_tr_get(cc_db *db, const cc_db_tr_key *k, char **json) {
    if (json) *json = NULL;
    if (!db || !json) return CC_ERR_INVALID;
    tr_args a;
    int rc = tr_key(k, a.key, sizeof a.key, &a.kl);
    if (rc) return rc;
    a.out = json;
    return call(db, j_tr_get, &a);
}

static int j_tr_put(cc_db *db, void *p) {
    tr_args *a = (tr_args *)p;
    if (!persist_now(db)) return 0;
    if (a->encrypted) { /* 加密消息的译文不落盘，并删掉同键的旧条目（立即压实；失败已排定重试） */
        if (!db->tr) { /* 翻译日志不可用：记下该会话，句柄可用后再删 */
            char room[CC_DB_ID_MAX + 1];
            size_t rl = tr_key_room_len(a->key, a->kl);
            memcpy(room, a->key, rl);
            room[rl] = 0;
            return tr_purge_add(db, room);
        }
        if (!cc_kvlog_has(db->tr, a->key, a->kl)) return 0;
        int rc = cc_kvlog_del(db->tr, a->key, a->kl);
        if (rc) return rc;
        tri_removed(db, a->key, a->kl);
        compact_tr(db);
        return 0;
    }
    size_t jl = strlen(a->json);
    char *v = malloc(9 + jl);
    if (!v) return CC_ERR_NOMEM;
    v[0] = TR_TAG;
    for (int i = 0; i < 8; i++) v[1 + i] = (char)(((uint64_t)a->msg_us >> (8 * i)) & 0xff);
    memcpy(v + 9, a->json, jl);
    bool existed = cc_kvlog_has(db->tr, a->key, a->kl);
    int rc = cc_kvlog_put(db->tr, a->key, a->kl, touch_ms(db), v, 9 + jl);
    free(v);
    if (rc == 0) tri_added(db, a->key, a->kl, a->msg_us, !existed);
    size_t n = cc_kvlog_count(db->tr);
    if (rc == 0 && n > CC_DB_MAX_TRANSLATIONS) {
        char **keys;
        size_t *lens, nk;
        rc = collect_keys(db->tr, 0, n, NULL, NULL, n - CC_DB_MAX_TRANSLATIONS, &keys, &lens, &nk);
        for (size_t i = 0; rc == 0 && i < nk; i++) {
            rc = cc_kvlog_del(db->tr, keys[i], lens[i]);
            if (rc == 0) tri_removed(db, keys[i], lens[i]);
        }
        free_keys(keys, lens, nk);
    }
    return rc;
}

int cc_db_tr_put(cc_db *db, const cc_db_tr_key *k, const char *json) {
    if (!db || !json) return CC_ERR_INVALID;
    size_t jl = strlen(json);
    if (jl > CC_DB_TR_MAX) return CC_ERR_TOO_BIG;
    cj_doc *d = cj_read(json, jl, NULL);
    bool ok = cj_is_obj(cj_doc_get_root(d));
    cj_doc_free(d);
    if (!ok) return CC_ERR_INVALID;
    tr_args a;
    int rc = tr_key(k, a.key, sizeof a.key, &a.kl);
    if (rc) return rc;
    a.json = json;
    a.msg_us = k->message_sort_us > 0 ? k->message_sort_us : 0;
    a.encrypted = k->encrypted;
    return call(db, j_tr_put, &a);
}

static int j_tr_count(cc_db *db, void *p) {
    *(size_t *)p = cc_kvlog_count(db->tr);
    return 0;
}

size_t cc_db_tr_count(cc_db *db) {
    size_t n = 0;
    if (db) call(db, j_tr_count, &n);
    return n;
}

/* ---------------------------------------------------------------- 草稿（内存镜像 + 异步落盘） */

typedef struct {
    char *room;
    char *text; /* NULL 删除；room 也为 NULL 时清空全部 */
} draft_job;

static void free_draft_job(void *p) {
    draft_job *j = (draft_job *)p;
    free(j->room);
    free(j->text);
    free(j);
}

/* 清空草稿：先落标记（drafts-clear.dat），再删文件重建；文件删不掉就逐条删再压实（旧正文不留在文件里），并确认压实临时文件
 * 也不在了；全部成功才去掉标记。标记还在时，打开账号会先清草稿再加载，之后的草稿写入前也会重试（按写入次数退避：失败后
 * 第 1、2、4……次写入时重试，最多隔 DRAFTS_RETRY_MAX 次），关闭时再试一次；每次重试都重写标记（标记上次没写进去时补上）。
 * 代价：清空失败之后新写的草稿，在重试成功前重启可能被一起清掉——宁可丢这部分草稿，也不让已清空的草稿在重启后复活
 * （内存镜像已经清空，磁盘必须跟上）。标记写不进去且清空也失败、关闭时的重试也失败（多重故障）时，已清的草稿仍可能复活。 */
static int drafts_wipe(cc_db *db) {
    db->drafts_clear_pending = true;
    db->cnt.drafts_wipes++;
    int mk = mark_write(db, DRAFTS_CLEAR_MARK);
    if (mk) cc_log(CC_LOG_WARN, "db", "drafts clear mark rc=%d", mk);
    cc_kvlog_close(db->drafts);
    db->drafts = NULL;
    int rm = remove_log_files(db, "drafts", false);
    int r = open_named(db, "drafts", &db->drafts);
    int rc = rm;
    if (rm && r == 0) { /* 删不掉：逐条删再压实 */
        char **keys;
        size_t *lens, nk;
        rc = collect_keys(db->drafts, 0, cc_kvlog_count(db->drafts), NULL, NULL, (size_t)-1, &keys, &lens, &nk);
        for (size_t i = 0; rc == 0 && i < nk; i++) rc = cc_kvlog_del(db->drafts, keys[i], lens[i]);
        free_keys(keys, lens, nk);
        if (rc == 0) rc = compact_raw(db, db->drafts);
        if (rc && !cc_kvlog_ok(db->drafts)) { /* 句柄丢了：下次写入时重开 */
            cc_kvlog_close(db->drafts);
            db->drafts = NULL;
        }
        if (rc == 0) { /* 删除失败的也可能是压实临时文件（里面有旧正文）：确认它不在了 */
            char *p = store_path(db, "drafts", ".log.compact");
            if (!p || cc_path_exists(p)) rc = p ? CC_ERR_IO : CC_ERR_NOMEM;
            free(p);
        }
    }
    if (!rc) rc = r;
    if (rc == 0) {
        db->drafts_clear_pending = false;
        db->drafts_retry_wait = db->drafts_retry_skip = 0;
        int x = cc_store_remove(db->store, DRAFTS_CLEAR_MARK);
        if (x) cc_log(CC_LOG_WARN, "db", "drafts clear mark remove rc=%d", x);
    } else {
        int w = db->drafts_retry_wait ? db->drafts_retry_wait * 2 : 1;
        db->drafts_retry_wait = w > DRAFTS_RETRY_MAX ? DRAFTS_RETRY_MAX : w;
        db->drafts_retry_skip = db->drafts_retry_wait - 1;
        cc_log(CC_LOG_WARN, "db", "drafts clear incomplete rc=%d, will retry", rc);
    }
    return rc;
}

static int j_draft(cc_db *db, void *p) {
    draft_job *j = (draft_job *)p;
    if (!j->room) return drafts_wipe(db); /* 句柄丢了也照样去删 */
    if (db->drafts_clear_pending) { /* 上次清空没完成：按退避重试，失败也照常写这一条 */
        if (db->drafts_retry_skip > 0) db->drafts_retry_skip--;
        else drafts_wipe(db);
    }
    if (!db->drafts) {
        int r = open_named(db, "drafts", &db->drafts);
        if (r) return r;
    }
    if (!j->text) return cc_kvlog_del(db->drafts, j->room, strlen(j->room));
    return cc_kvlog_put(db->drafts, j->room, strlen(j->room), touch_ms(db), j->text, strlen(j->text));
}

static bool dr_find(cc_db *db, const char *room, size_t *at) {
    size_t lo = 0, hi = db->ndr;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int c = strcmp(db->dr[mid].room, room);
        if (c == 0) {
            *at = mid;
            return true;
        }
        if (c < 0) lo = mid + 1;
        else hi = mid;
    }
    *at = lo;
    return false;
}

/* 镜像插入或替换（持 mmu）；text 所有权转入 */
static int dr_set(cc_db *db, const char *room, char *text) {
    size_t at;
    if (dr_find(db, room, &at)) {
        free(db->dr[at].text);
        db->dr[at].text = text;
        return 0;
    }
    if (db->ndr == db->capdr) {
        size_t nc = db->capdr ? db->capdr * 2 : 16;
        draft *nv = realloc(db->dr, nc * sizeof *nv);
        if (!nv) return CC_ERR_NOMEM;
        db->dr = nv;
        db->capdr = nc;
    }
    char *r = dups(room);
    if (!r) return CC_ERR_NOMEM;
    memmove(db->dr + at + 1, db->dr + at, (db->ndr - at) * sizeof *db->dr);
    db->dr[at].room = r;
    db->dr[at].text = text;
    db->ndr++;
    return 0;
}

static void dr_del(cc_db *db, size_t at) {
    free(db->dr[at].room);
    free(db->dr[at].text);
    memmove(db->dr + at, db->dr + at + 1, (db->ndr - at - 1) * sizeof *db->dr);
    db->ndr--;
}

/* 只含空白（与 Swift whitespacesAndNewlines 对齐：ASCII 空白、NEL、NBSP、U+1680、U+2000–200A、U+2028/2029、
 * U+202F、U+205F、U+3000）。s 已是合法 UTF-8。 */
/* 空白集合与 cc_utf8_trim_space 相同（同 Swift whitespacesAndNewlines，含 U+200B） */
static bool blank(const char *s) {
    size_t len = 0;
    cc_utf8_trim_space(s, strlen(s), &len);
    return len == 0;
}

int cc_db_draft_set(cc_db *db, const char *room_id, const char *text, bool *changed) {
    return cc_db_draft_put(db, room_id, text, changed, NULL);
}

int cc_db_draft_put(cc_db *db, const char *room_id, const char *text, bool *changed, bool *preview_changed) {
    if (changed) *changed = false;
    if (preview_changed) *preview_changed = false;
    if (!db || !id_ok(room_id) || !text) return CC_ERR_INVALID;
    size_t tl = strlen(text);
    if (tl > CC_DB_DRAFT_MAX) return CC_ERR_TOO_BIG;
    if (!cc_utf8_valid((const uint8_t *)text, tl)) return CC_ERR_INVALID;
    bool del = blank(text);
    char np[CC_DB_DRAFT_PREVIEW + 1], op[CC_DB_DRAFT_PREVIEW + 1];
    bool nh = !del && cc_utf8_line_preview(text, CC_DB_DRAFT_PREVIEW, np);
    if (!nh) np[0] = 0;
    cc_mutex_lock(&db->mmu);
    size_t at;
    bool found = dr_find(db, room_id, &at);
    /* 没变：不复制、不排队（界面每次按键都可能调用） */
    if (del ? !found : (found && strcmp(db->dr[at].text, text) == 0)) {
        cc_mutex_unlock(&db->mmu);
        return 0;
    }
    bool oh = found && cc_utf8_line_preview(db->dr[at].text, CC_DB_DRAFT_PREVIEW, op);
    if (!oh) op[0] = 0;
    draft_job *j = calloc(1, sizeof *j);
    char *mirror = NULL;
    if (j) {
        j->room = dups(room_id);
        if (!del) {
            j->text = dupn(text, tl);
            mirror = dupn(text, tl);
        }
    }
    if (!j || !j->room || (!del && (!j->text || !mirror))) {
        cc_mutex_unlock(&db->mmu);
        free(mirror);
        if (j) free_draft_job(j);
        return CC_ERR_NOMEM;
    }
    int rc = 0;
    if (del) {
        dr_del(db, at);
    } else {
        rc = dr_set(db, room_id, mirror);
        if (rc == 0) mirror = NULL;
    }
    if (rc == 0) { /* 镜像与排队在同一把锁里：落盘顺序 = 调用顺序 */
        rc = post(db, j_draft, j, free_draft_job);
        j = NULL;
        if (changed) *changed = true;
        if (preview_changed) *preview_changed = oh != nh || strcmp(op, np) != 0;
    }
    cc_mutex_unlock(&db->mmu);
    free(mirror);
    if (j) free_draft_job(j);
    return rc;
}

char *cc_db_draft_get(cc_db *db, const char *room_id) {
    if (!db || !room_id) return NULL;
    cc_mutex_lock(&db->mmu);
    size_t at;
    char *t = dr_find(db, room_id, &at) ? dups(db->dr[at].text) : NULL;
    cc_mutex_unlock(&db->mmu);
    return t;
}

char *cc_db_draft_preview(cc_db *db, const char *room_id) {
    if (!db || !room_id) return NULL;
    char out[CC_DB_DRAFT_PREVIEW + 1];
    cc_mutex_lock(&db->mmu);
    size_t at;
    bool h = dr_find(db, room_id, &at) && cc_utf8_line_preview(db->dr[at].text, CC_DB_DRAFT_PREVIEW, out);
    cc_mutex_unlock(&db->mmu);
    return h ? dups(out) : NULL;
}

bool cc_db_draft_has(cc_db *db, const char *room_id) {
    if (!db || !room_id) return false;
    cc_mutex_lock(&db->mmu);
    size_t at;
    bool h = dr_find(db, room_id, &at);
    cc_mutex_unlock(&db->mmu);
    return h;
}

size_t cc_db_drafts_count(cc_db *db) {
    if (!db) return 0;
    cc_mutex_lock(&db->mmu);
    size_t n = db->ndr;
    cc_mutex_unlock(&db->mmu);
    return n;
}

int cc_db_drafts_clear(cc_db *db) {
    if (!db) return CC_ERR_INVALID;
    draft_job *j = calloc(1, sizeof *j);
    if (!j) return CC_ERR_NOMEM;
    cc_mutex_lock(&db->mmu);
    while (db->ndr) dr_del(db, db->ndr - 1);
    int rc = post(db, j_draft, j, free_draft_job);
    cc_mutex_unlock(&db->mmu);
    return rc;
}

static int load_drafts(cc_db *db) {
    if (!db->drafts) return 0;
    size_t n = cc_kvlog_count(db->drafts);
    for (size_t i = 0; i < n; i++) {
        cc_kv_info info;
        if (cc_kvlog_at(db->drafts, i, &info) != 0) continue;
        char *room = dupn((const char *)info.key, info.key_len);
        char *v = NULL;
        size_t vl = 0;
        int rc = room ? cc_kvlog_read_at(db->drafts, i, &v, &vl) : CC_ERR_NOMEM;
        if (rc == 0 && id_ok(room) && cc_utf8_valid((const uint8_t *)v, vl) && strlen(v) == vl && !blank(v)) {
            rc = dr_set(db, room, v);
            if (rc == 0) v = NULL;
        }
        free(room);
        free(v);
        if (rc == CC_ERR_NOMEM) return rc;
    }
    return 0;
}

/* ---------------------------------------------------------------- 账号级偏好（内存镜像 + 异步落盘） */

static int j_prefs_save(cc_db *db, void *p) {
    (void)p;
    cc_mutex_lock(&db->mmu);
    db->ap_queued = false;
    char *json = NULL;
    size_t len = 0;
    int rc = cc_account_prefs_encode(db->ap, &json, &len); /* 锁内序列化，锁外写盘 */
    cc_mutex_unlock(&db->mmu);
    if (rc == 0) rc = cc_store_write(db->store, "prefs", json, len);
    free(json);
    return rc;
}

/* 持 mmu 调用：还没排队就排一次（多次修改合并成一次写盘） */
static int queue_prefs_save(cc_db *db) {
    if (db->ap_queued) return 0;
    db->ap_queued = true;
    int rc = post(db, j_prefs_save, NULL, NULL);
    if (rc) db->ap_queued = false;
    return rc;
}

void cc_db_user_prefs_get(cc_db *db, bool *auto_translate, char lang[16]) {
    if (auto_translate) *auto_translate = false;
    if (lang) lang[0] = 0;
    if (!db) return;
    cc_mutex_lock(&db->mmu);
    if (auto_translate) *auto_translate = cc_account_prefs_auto_translate(db->ap);
    if (lang) snprintf(lang, 16, "%s", cc_account_prefs_translate_lang(db->ap));
    cc_mutex_unlock(&db->mmu);
}

int cc_db_user_prefs_set(cc_db *db, bool auto_translate, const char *lang, bool *changed) {
    if (changed) *changed = false;
    if (!db || !lang) return CC_ERR_INVALID;
    cc_mutex_lock(&db->mmu);
    bool ch = cc_account_prefs_auto_translate(db->ap) != auto_translate ||
              strcmp(cc_account_prefs_translate_lang(db->ap), lang) != 0;
    int rc = cc_account_prefs_set_translate(db->ap, auto_translate, lang);
    if (rc) ch = false;
    if (rc == 0 && ch) rc = queue_prefs_save(db);
    cc_mutex_unlock(&db->mmu);
    if (changed) *changed = ch;
    return rc;
}

char *cc_db_chat_state_get(cc_db *db, const char *room_id) {
    if (!db || !room_id) return NULL;
    cc_mutex_lock(&db->mmu);
    char *s = cc_account_prefs_chat_get(db->ap, room_id);
    cc_mutex_unlock(&db->mmu);
    return s;
}

int cc_db_chat_state_set(cc_db *db, const char *room_id, const char *json, bool *changed) {
    if (changed) *changed = false;
    if (!db || !room_id) return CC_ERR_INVALID;
    cc_mutex_lock(&db->mmu);
    char *before = cc_account_prefs_chat_get(db->ap, room_id);
    int rc = cc_account_prefs_chat_set(db->ap, room_id, json);
    bool ch = false;
    if (rc == 0) {
        char *after = cc_account_prefs_chat_get(db->ap, room_id);
        ch = (before == NULL) != (after == NULL) || (before && after && strcmp(before, after) != 0);
        free(after);
        if (ch) rc = queue_prefs_save(db);
    }
    cc_mutex_unlock(&db->mmu);
    free(before);
    if (changed) *changed = ch;
    return rc;
}

/* ---------------------------------------------------------------- 维护（存储线程） */

static bool has_garbage(cc_kvlog *l) {
    uint64_t fb = 0, lb = 0;
    cc_kvlog_usage(l, &fb, &lb, NULL);
    return fb > lb;
}

static int maintenance(cc_db *db, int mode) {
    uint64_t now = cc_now_ms();
    bool all = mode != MAINT_TIMER;
    bool tr_go = db->tr_due && (all || now >= db->tr_due);
    bool chats_go = db->chats_due && (all || now >= db->chats_due);
    /* 句柄缺失（压实后重开失败等）：到期的维护里也重开，空闲时不必等下一个任务；仍打不开就照常按退避再排 */
    if ((tr_go && !db->tr) || (chats_go && !db->chats)) ensure_fixed(db);
    int rc = 0, r;
    if (tr_go) {
        if (db->tr && cc_kvlog_ok(db->tr) && !has_garbage(db->tr)) db->tr_due = db->tr_fails = 0;
        else if ((r = compact_tr(db)) != 0 && !rc) rc = r;
    }
    if (chats_go) {
        if (db->chats && cc_kvlog_ok(db->chats) && !has_garbage(db->chats)) db->chats_due = db->chats_fails = 0;
        else if ((r = compact_chats(db)) != 0 && !rc) rc = r;
    }
    for (int i = 0; i < CC_DB_OPEN_LOGS; i++) {
        open_log *o = &db->logs[i];
        if (o->l && o->due && (all || now >= o->due) && (r = compact_room(db, o->l)) != 0 && !rc) rc = r;
    }
    if (mode == MAINT_CLOSE) {
        if (db->drafts_clear_pending) drafts_wipe(db);
        /* 本实例手动退出当场没清完：仍全删（退出后这个库不会再有新写入，保留待发行只会让退出的会话下次登录后接着发）；
         * 打开时执行的标记、另一实例留下的标记：保留待发行 */
        if (db->caches_clear_pending) caches_wipe(db, !db->caches_clear_full);
    }
    return rc;
}

static uint64_t next_due(cc_db *db) {
    uint64_t d = 0;
    if (db->tr_due) d = db->tr_due;
    if (db->chats_due && (!d || db->chats_due < d)) d = db->chats_due;
    for (int i = 0; i < CC_DB_OPEN_LOGS; i++)
        if (db->logs[i].l && db->logs[i].due && (!d || db->logs[i].due < d)) d = db->logs[i].due;
    return d;
}

/* 固定日志的句柄丢了（清理后重建失败、压实后重开失败）：每个任务开始前与到期的维护里再试着打开（测试可注入失败）。
 * 翻译日志重新可用后补删之前没删成的译文。 */
static void ensure_fixed(cc_db *db) {
    if (!db->chats) open_named(db, "chats", &db->chats);
    if (!db->rooms) open_named(db, "rooms", &db->rooms);
    if (!db->outbox) open_named(db, "outbox", &db->outbox);
    if (!db->tr) {
        tri_reset(db);
        open_named(db, "translations", &db->tr);
    }
    tr_purge_run(db);
}

/* ---------------------------------------------------------------- 打开与关闭 */

static void free_db(cc_db *db) {
    close_all_room_logs(db);
    tri_reset(db);
    cc_kvlog_close(db->chats);
    cc_kvlog_close(db->rooms);
    cc_kvlog_close(db->outbox);
    cc_kvlog_close(db->drafts);
    cc_kvlog_close(db->tr);
    while (db->ndr) dr_del(db, db->ndr - 1);
    free(db->dr);
    while (db->nrd) rd_drop_at(db, db->nrd - 1);
    free(db->rd);
    for (size_t i = 0; i < db->ntrp; i++) free(db->trp[i]);
    free(db->trp);
    cc_account_prefs_free(db->ap);
    cc_store_close(db->store);
    cc_mutex_destroy(&db->qmu);
    cc_mutex_destroy(&db->mmu);
    cc_cond_destroy(&db->qcv);
    cc_cond_destroy(&db->donecv);
    free(db);
}

/* 测试用：下一次 cc_db_open / cc_db_wipe_account_caches 的故障注入（见 db.h；只在单线程的测试里用） */
static struct {
    bool set;
    int removes, log_opens;
    cc_db_test_fault_set fx;
} g_next_open;

static void apply_next_open_faults(cc_db *db) {
    if (!g_next_open.set) return;
    db->fail_removes = g_next_open.removes;
    db->fail_log_opens = g_next_open.log_opens;
    db->fx = g_next_open.fx;
    memset(&g_next_open, 0, sizeof g_next_open);
}

void cc_db_test_next_open_faults(int removes, int log_opens, const cc_db_test_fault_set *f) {
    g_next_open.set = true;
    g_next_open.removes = removes;
    g_next_open.log_opens = log_opens;
    if (f) g_next_open.fx = *f;
    else memset(&g_next_open.fx, 0, sizeof g_next_open.fx);
}

int cc_db_open(const char *data_dir, const char *account, cc_db **out) {
    *out = NULL;
    if (!data_dir || !*data_dir || !account || !*account) return CC_ERR_INVALID;
    cc_db *db = calloc(1, sizeof *db);
    if (!db) return CC_ERR_NOMEM;
    db->compact_delay_ms = COMPACT_DELAY_MS;
    db->retry_base_ms = RETRY_BASE_MS;
    apply_next_open_faults(db);
    cc_mutex_init(&db->qmu);
    cc_mutex_init(&db->mmu);
    cc_cond_init(&db->qcv);
    cc_cond_init(&db->donecv);
    int rc = cc_store_open(data_dir, account, &db->store);
    if (rc == 0) rc = meta_read(db);
    if (rc == 0) rc = cc_store_open_log(db->store, "chats", &db->chats, NULL);
    if (rc == 0) rc = cc_store_open_log(db->store, "rooms", &db->rooms, NULL);
    if (rc == 0) rc = cc_store_open_log(db->store, "outbox", &db->outbox, NULL);
    if (rc == 0) rc = cc_store_open_log(db->store, "drafts", &db->drafts, NULL);
    if (rc == 0) rc = cc_store_open_log(db->store, "translations", &db->tr, NULL);
    /* 上次手动退出的缓存清理没完成：先清再用（清不掉标记留着，关闭时与下次打开再试） */
    if (rc == 0 && mark_exists(db, CACHES_CLEAR_MARK)) caches_wipe(db, true); /* 标记驱动：保留待发行 */
    /* 上次草稿清空没完成：先清再加载（清不掉就不加载，标记留着下次再试） */
    if (rc == 0 && mark_exists(db, DRAFTS_CLEAR_MARK)) drafts_wipe(db);
    if (rc == 0 && !db->drafts_clear_pending) rc = load_drafts(db);
    if (rc == 0 && !db->persist) scrub(db, false); /* 非持久化：上次没清完或有残留就再清；失败只记日志，不挡登录 */
    if (rc == 0) {
        db->ap = cc_account_prefs_load(db->store);
        if (!db->ap) rc = CC_ERR_NOMEM;
    }
    if (rc == 0 && cc_thread_start(&db->th, storage_thread, db) != 0) rc = CC_ERR_NOMEM;
    if (rc) {
        free_db(db);
        return rc;
    }
    *out = db;
    return 0;
}

void cc_db_close(cc_db *db) {
    if (!db) return;
    cc_mutex_lock(&db->qmu);
    db->stop = true;
    cc_cond_broadcast(&db->qcv);
    cc_mutex_unlock(&db->qmu);
    cc_thread_join(&db->th); /* 存储线程先执行完已排队的操作再退出 */
    free_db(db);
}

/* ---------------------------------------------------------------- 测试用 */

static int j_crash_hook(cc_db *db, void *p) {
    (void)p;
    db->crash_after_confirm = true;
    return 0;
}

void cc_db_test_crash_after_confirm_put(cc_db *db) {
    if (db) call(db, j_crash_hook, NULL);
}

static int j_open_logs(cc_db *db, void *p) {
    size_t n = 0;
    for (int i = 0; i < CC_DB_OPEN_LOGS; i++)
        if (db->logs[i].l) n++;
    *(size_t *)p = n;
    return 0;
}

size_t cc_db_test_open_logs(cc_db *db) {
    size_t n = 0;
    if (db) call(db, j_open_logs, &n);
    return n;
}

typedef struct {
    int removes, opens;
} fault_args;

static int j_faults(cc_db *db, void *p) {
    fault_args *a = (fault_args *)p;
    db->fail_removes = a->removes;
    db->fail_log_opens = a->opens;
    return 0;
}

void cc_db_test_faults(cc_db *db, int removes, int log_opens) {
    fault_args a = { removes, log_opens };
    if (db) call(db, j_faults, &a);
}

static int j_faults_ex(cc_db *db, void *p) {
    db->fx = *(const cc_db_test_fault_set *)p;
    return 0;
}

void cc_db_test_faults_ex(cc_db *db, const cc_db_test_fault_set *f) {
    if (db && f) call(db, j_faults_ex, (void *)f);
}

typedef struct {
    uint32_t delay, retry;
} delay_args;

static int j_delays(cc_db *db, void *p) {
    delay_args *a = (delay_args *)p;
    db->compact_delay_ms = a->delay;
    db->retry_base_ms = a->retry;
    return 0;
}

void cc_db_test_delays(cc_db *db, uint32_t compact_delay_ms, uint32_t retry_base_ms) {
    delay_args a = { compact_delay_ms, retry_base_ms };
    if (db) call(db, j_delays, &a);
}

static int j_counters(cc_db *db, void *p) {
    *(cc_db_test_counters *)p = db->cnt;
    return 0;
}

void cc_db_test_counters_get(cc_db *db, cc_db_test_counters *out) {
    memset(out, 0, sizeof *out);
    if (db) call(db, j_counters, out);
}

/* ---------------------------------------------------------------- 没打开 db 时的退出清理 */

int cc_db_wipe_account_caches(const char *data_dir, const char *account) {
    if (!data_dir || !*data_dir || !account || !*account) return CC_ERR_INVALID;
    char enc[66];
    cc_store_encode_name(account, enc);
    size_t pl = strlen(data_dir) + 10 + strlen(enc) + 1;
    char *dir = malloc(pl);
    if (!dir) return CC_ERR_NOMEM;
    snprintf(dir, pl, "%s" SEP "accounts" SEP "%s", data_dir, enc);
    if (!cc_path_exists(dir)) { /* 没有数据：不为此建目录 */
        free(dir);
        return 0;
    }
    cc_db *db = calloc(1, sizeof *db); /* 只用 store、meta 字段与 mmu（meta_write 要锁） */
    if (!db) {
        free(dir);
        return CC_ERR_NOMEM;
    }
    cc_mutex_init(&db->mmu);
    apply_next_open_faults(db);                            /* 测试用：只有删文件的注入在这里有效 */
    int rc = cc_store_open(data_dir, account, &db->store); /* 另一个实例在用：CC_ERR_BUSY；更新版本：CC_ERR_FORMAT */
    if (rc == 0) rc = meta_read(db);                       /* 更新版本的 meta 也不动 */
    if (rc == 0) {
        rc = remove_listed(cc_store_dir(db->store), WIPE_ALL, db, false); /* 不清零兜底：没删成就留标记 */
        if (rc == 0) {
            int r = cc_store_remove(db->store, DRAFTS_CLEAR_MARK);
            if (r && !rc) rc = r;
            r = cc_store_remove(db->store, CACHES_CLEAR_MARK);
            if (r && !rc) rc = r;
        }
        int r = cc_store_remove(db->store, CC_DB_CHATLIST_NAME); /* T080：会话分组、通用设置的缓存（.dat，不在日志清单里） */
        if (r && !rc) rc = r;
        r = cc_store_remove(db->store, CC_DB_FRIENDS_NAME); /* T040：好友列表缓存 */
        if (r && !rc) rc = r;
        r = cc_store_remove(db->store, CC_DB_STICKERS_NAME); /* T034：贴纸包缓存 */
        if (r && !rc) rc = r;
        r = cc_store_remove(db->store, CC_DB_USERSET_NAME); /* T050：用户设置缓存 */
        if (r && !rc) rc = r;
        if (db->chats_validated) { /* 会话表没了，校验时间也清掉；运行模式与 scrub_pending 照旧 */
            db->chats_validated = 0;
            int r = meta_write(db);
            if (r && !rc) rc = r;
        }
    }
    if (rc != 0 && rc != CC_ERR_FORMAT && rc != CC_ERR_INVALID && rc != CC_ERR_NOMEM) {
        /* 没清成（另一个实例在用、文件删不掉、读写出错）：在账号目录留下缓存与草稿两个清理标记，下次打开该账号时
         * （cc_db_open）先清再用。另一个实例占用时它下次打开也会照做——该账号已在这里手动退出，本地状态以退出为准；
         * 标记驱动的缓存清理保留待发行与待发索引（caches_wipe），那个实例还没发出去的消息不会因此丢失，草稿照清
         * （与被动结束清草稿、iOS 一致）。更新版本的数据（FORMAT）不留：本版本打不开它，标记只有更新的版本才会看到，
         * 而它不认识这个标记。 */
        for (int i = 0; i < 2; i++) {
            char menc[66];
            cc_store_encode_name(i ? DRAFTS_CLEAR_MARK : CACHES_CLEAR_MARK, menc);
            size_t ml = strlen(dir) + 1 + strlen(menc) + 5;
            char *mp = malloc(ml);
            int r = mp ? (snprintf(mp, ml, "%s" SEP "%s.dat", dir, menc), cc_file_write_atomic(mp, "1", 1)) : CC_ERR_NOMEM;
            if (r) cc_log(CC_LOG_WARN, "db", "wipe without db: retry mark rc=%d", r);
            free(mp);
        }
    }
    free(dir);
    cc_store_close(db->store);
    cc_mutex_destroy(&db->mmu);
    free(db);
    return rc;
}

/* ---------------------------------------------------------------- 权益收窄擦除（T017） */

typedef struct {
    cc_db_rewrite_fn mf, cf;
    void *user;
    size_t count;
} rw_args;

typedef struct {
    char *id;
    int64_t sort;
    int state;
    char *lid;
    char *json;
    size_t jl;
} rw_row;

static void rw_rows_free(rw_row *v, size_t n) {
    for (size_t i = 0; i < n; i++) {
        free(v[i].id);
        free(v[i].lid);
        free(v[i].json);
    }
    free(v);
}

/* 会话行的 last_message.id 是否是被改写的消息之一 */
static bool rw_chat_hit(const char *chat, size_t cl, const rw_row *rows, size_t n) {
    cj_doc *d = cj_read(chat, cl, NULL);
    cj_val *root = cj_doc_get_root(d);
    cj_val *lm = cj_is_obj(root) ? cj_obj_get(root, "last_message") : NULL;
    cj_val *id = cj_is_obj(lm) ? cj_obj_get(lm, "id") : NULL;
    bool hit = false;
    for (size_t i = 0; cj_is_str(id) && i < n && !hit; i++) hit = strcmp(rows[i].id, cj_get_str(id)) == 0;
    cj_doc_free(d);
    return hit;
}

/* 一个会话：收集要改写的已确认行（待发行跳过）→ 末条预览命中时先改写会话行 → 改写消息 → 删它们的翻译 → 立即压实 */
static int rw_room(cc_db *db, rw_args *a, const char *room, bool *chats_changed) {
    int rc = 0;
    cc_kvlog *l = room_log(db, room, false, &rc);
    if (!l) return rc;
    rw_row *rows = NULL;
    size_t nr = 0, cap = 0, n = cc_kvlog_count(l);
    for (size_t i = 0; i < n && rc != CC_ERR_NOMEM; i++) {
        cc_kv_info info;
        char *v = NULL;
        size_t vn = 0;
        if (cc_kvlog_at(l, i, &info) != 0 || is_local((const char *)info.key, info.key_len)) continue;
        int r = cc_kvlog_read_at(l, i, &v, &vn);
        msg_val mv;
        if (r != 0 || !msg_decode(v, vn, &mv)) {
            free(v);
            if (r && !rc) rc = r;
            continue;
        }
        char *nj = NULL;
        size_t nl = 0;
        r = a->mf(a->user, mv.json, mv.json_len, &nj, &nl);
        if (r == 1 && nr == cap) {
            size_t nc = cap ? cap * 2 : 8;
            rw_row *nv = realloc(rows, nc * sizeof *nv);
            if (nv) {
                rows = nv;
                cap = nc;
            }
        }
        if (r == 1 && nr < cap) {
            rw_row *w = &rows[nr];
            w->id = dupn((const char *)info.key, info.key_len);
            w->sort = info.sort;
            w->state = mv.state;
            w->lid = mv.lid_len ? dupn(mv.lid, mv.lid_len) : NULL;
            w->json = nj;
            w->jl = nl;
            nj = NULL;
            if (!w->id || (mv.lid_len && !w->lid)) {
                free(w->id);
                free(w->lid);
                free(w->json);
                rc = CC_ERR_NOMEM;
            } else {
                nr++;
            }
        } else if (r == 1 || r == CC_ERR_NOMEM) {
            rc = CC_ERR_NOMEM;
        } else if (r < 0 && r != CC_ERR_FORMAT && !rc) {
            rc = r;
        }
        free(nj);
        free(v);
    }
    /* 先改会话预览、再改消息行：预览写失败时消息行原样保留，重试仍能按“本轮要改写的行”命中预览；
     * 反过来（消息先擦完）重试时 nr 为 0，预览里的原文就再没有机会擦掉 */
    int pr = 0;
    if (nr && db->chats) {
        char *cv = NULL;
        size_t cl = 0;
        int64_t pos = 0;
        int gr = cc_kvlog_get(db->chats, room, strlen(room), &cv, &cl, &pos);
        if (gr < 0) pr = gr; /* 读不出会话行：消息也先别改，留给重试（否则下一轮 nr 为 0，预览原文再没机会擦） */
        else if (gr == 0 && rw_chat_hit(cv, cl, rows, nr)) {
            char *nc = NULL;
            size_t ncl = 0;
            pr = a->cf(a->user, cv, cl, &nc, &ncl);
            if (pr == 1) {
                pr = cc_kvlog_put(db->chats, room, strlen(room), pos, nc, ncl);
                if (pr == 0) *chats_changed = true;
            }
            free(nc);
        }
        free(cv);
    }
    if (pr < 0) {
        if (!rc) rc = pr;
        rw_rows_free(rows, nr);
        return rc; /* 消息行不动，留给重试 */
    }
    for (size_t i = 0; i < nr; i++) {
        int r = msg_put(l, rows[i].id, rows[i].sort, rows[i].state, rows[i].lid, rows[i].json, rows[i].jl);
        if (r && !rc) rc = r;
        if (r == 0) a->count++;
    }
    if (nr) {
        const char **ids = malloc(nr * sizeof *ids);
        int r = ids ? 0 : CC_ERR_NOMEM;
        for (size_t i = 0; ids && i < nr; i++) ids[i] = rows[i].id;
        if (ids) r = tr_remove_ids(db, room, ids, nr, true);
        free(ids);
        if (r && !rc) rc = r;
        compact_room(db, l); /* 旧记录里的原文：立即压实（失败已排定重试；l 之后不再用） */
    }
    rw_rows_free(rows, nr);
    return rc;
}

static int j_rewrite(cc_db *db, void *p) {
    rw_args *a = (rw_args *)p;
    if (!db->rooms) return CC_ERR_IO;
    char **rooms = NULL;
    size_t *lens = NULL, nr = 0;
    int rc = collect_keys(db->rooms, 0, cc_kvlog_count(db->rooms), NULL, NULL, (size_t)-1, &rooms, &lens, &nr);
    bool chats_changed = false;
    for (size_t i = 0; rc != CC_ERR_NOMEM && i < nr; i++) {
        int r = rw_room(db, a, rooms[i], &chats_changed);
        if (r && (!rc || r == CC_ERR_NOMEM)) rc = r;
    }
    free_keys(rooms, lens, nr);
    if (chats_changed) compact_chats(db); /* 会话表旧记录里的预览：立即压实（失败已排定重试） */
    return rc;
}

int cc_db_msgs_rewrite_all(cc_db *db, cc_db_rewrite_fn msg_fn, cc_db_rewrite_fn chat_fn, void *user, size_t *rewritten) {
    if (rewritten) *rewritten = 0;
    if (!db || !msg_fn || !chat_fn) return CC_ERR_INVALID;
    rw_args a = { msg_fn, chat_fn, user, 0 };
    int rc = call(db, j_rewrite, &a);
    if (rewritten) *rewritten = a.count;
    return rc;
}

/* ---------------------------------------------------------------- 会话列表附属数据（T080） */

typedef struct {
    const char *in;
    char **out;
} chatlist_args;

static int j_chatlist_get(cc_db *db, void *p) {
    chatlist_args *a = (chatlist_args *)p;
    size_t n = 0;
    return cc_store_read_max(db->store, CC_DB_CHATLIST_NAME, CC_DB_CHATLIST_MAX, a->out, &n);
}

int cc_db_chatlist_get(cc_db *db, char **json) {
    if (json) *json = NULL;
    if (!db || !json) return CC_ERR_INVALID;
    chatlist_args a = { NULL, json };
    int rc = call(db, j_chatlist_get, &a);
    if (rc != 0) {
        free(*json);
        *json = NULL;
    }
    return rc;
}

static int j_chatlist_put(cc_db *db, void *p) {
    chatlist_args *a = (chatlist_args *)p;
    if (!a->in) return cc_store_remove(db->store, CC_DB_CHATLIST_NAME);
    return cc_store_write(db->store, CC_DB_CHATLIST_NAME, a->in, strlen(a->in));
}

int cc_db_chatlist_put(cc_db *db, const char *json) {
    if (!db) return CC_ERR_INVALID;
    if (json) {
        size_t n = strlen(json);
        if (n > CC_DB_CHATLIST_MAX) return CC_ERR_TOO_BIG;
        cj_doc *d = cj_read(json, n, NULL);
        bool ok = cj_is_obj(cj_doc_get_root(d));
        cj_doc_free(d);
        if (!ok) return CC_ERR_INVALID;
    }
    chatlist_args a = { json, NULL };
    return call(db, j_chatlist_put, &a);
}

/* ---------------------------------------------------------------- 好友列表缓存（T040） */

static int j_friends_get(cc_db *db, void *p) {
    chatlist_args *a = (chatlist_args *)p;
    size_t n = 0;
    return cc_store_read_max(db->store, CC_DB_FRIENDS_NAME, CC_DB_FRIENDS_MAX, a->out, &n);
}

int cc_db_friends_get(cc_db *db, char **json) {
    if (json) *json = NULL;
    if (!db || !json) return CC_ERR_INVALID;
    chatlist_args a = { NULL, json };
    int rc = call(db, j_friends_get, &a);
    if (rc != 0) {
        free(*json);
        *json = NULL;
    }
    return rc;
}

static int j_friends_put(cc_db *db, void *p) {
    chatlist_args *a = (chatlist_args *)p;
    if (!a->in) return cc_store_remove(db->store, CC_DB_FRIENDS_NAME);
    return cc_store_write(db->store, CC_DB_FRIENDS_NAME, a->in, strlen(a->in));
}

int cc_db_friends_put(cc_db *db, const char *json) {
    if (!db) return CC_ERR_INVALID;
    if (json) {
        size_t n = strlen(json);
        if (n > CC_DB_FRIENDS_MAX) return CC_ERR_TOO_BIG;
        cj_doc *d = cj_read(json, n, NULL);
        bool ok = cj_is_obj(cj_doc_get_root(d));
        cj_doc_free(d);
        if (!ok) return CC_ERR_INVALID;
    }
    chatlist_args a = { json, NULL };
    return call(db, j_friends_put, &a);
}

/* ---------------------------------------------------------------- 其他账号级 JSON 缓存（T034 / T050） */

static bool blob_name_ok(const char *name) {
    return name && (!strcmp(name, CC_DB_STICKERS_NAME) || !strcmp(name, CC_DB_USERSET_NAME));
}

typedef struct {
    const char *name;
    chatlist_args a;
} blob_args;

static int j_blob_get(cc_db *db, void *p) {
    blob_args *b = (blob_args *)p;
    size_t n = 0;
    return cc_store_read_max(db->store, b->name, CC_DB_BLOB_MAX, b->a.out, &n);
}

int cc_db_blob_get(cc_db *db, const char *name, char **json) {
    if (json) *json = NULL;
    if (!db || !json || !blob_name_ok(name)) return CC_ERR_INVALID;
    blob_args b = { name, { NULL, json } };
    int rc = call(db, j_blob_get, &b);
    if (rc != 0) {
        free(*json);
        *json = NULL;
    }
    return rc;
}

static int j_blob_put(cc_db *db, void *p) {
    blob_args *b = (blob_args *)p;
    if (!b->a.in) return cc_store_remove(db->store, b->name);
    return cc_store_write(db->store, b->name, b->a.in, strlen(b->a.in));
}

int cc_db_blob_put(cc_db *db, const char *name, const char *json) {
    if (!db || !blob_name_ok(name)) return CC_ERR_INVALID;
    if (json) {
        size_t n = strlen(json);
        if (n > CC_DB_BLOB_MAX) return CC_ERR_TOO_BIG;
        cj_doc *d = cj_read(json, n, NULL);
        bool ok = cj_is_obj(cj_doc_get_root(d));
        cj_doc_free(d);
        if (!ok) return CC_ERR_INVALID;
    }
    blob_args b = { name, { json, NULL } };
    return call(db, j_blob_put, &b);
}
