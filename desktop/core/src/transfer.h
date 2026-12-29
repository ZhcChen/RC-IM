/* 传输原语（022 T072）：核心内部，同步调用（后台线程或传输线程）。协议依据：服务端 handlers/multipart_upload.rs、
 * storage/s3.rs 与 iOS MultipartUploader.swift / MediaAPIClient+Multipart.swift（参数取自 iOS 实现）。
 *
 * - 预签名直传：签名地址原样使用、签名要求的请求头原样带上；绝不带 Authorization / Cookie（签名在查询串里，
 *   多带鉴权头会被对象存储拒绝）。单文件 PUT 的 Content-Type 必须与申请签名时一致：签名头里有就用它，没有才用调用方给的。
 * - 分片上传：引擎只管“读片 → 申请分片签名 → PUT → 收 ETag → 记录分片 → 合并”，业务接口（签名、记录、合并、查询）
 *   由调用方以回调提供（消息附件的会话接口在 T082 接入），便于用假实现测试。并发 3，单片最多重试 3 次，
 *   退避 min(8 s, 0.6 s × 2^(n-1))；分片 PUT 遇 403 立即重签一次（不计次数、不退避），重签后仍 403 判签名失效。
 *   可重试：网络错误、超时、5xx、408、425、429、2xx 但缺 ETag；其余失败。合并失败时先查会话是否其实已完成（响应丢失）。
 *   取消时不中止服务端会话（是否 abort 由调用方决定：用户取消则 abort，其他失败保留以便续传）。
 * - 下载到文件：先写 <目标>.part，已有 .part 时带 Range 续传；中断（网络、超时、5xx）按退避重试并续传；
 *   同一次调用内的续传带 If-Range（首个响应的强 ETag）。调用开始时已有的 .part（上次调用留下的）只在给了
 *   expected_sha256 时才续用，否则删掉从头下：没有哈希就发现不了服务端文件已被替换后的拼接；
 *   完成后校验大小与 SHA-256（给了才校验），通过后原子改名为目标；校验不过删除 .part。
 *   401/403/410 返回 CC_ERR_EXPIRED（下载地址过期，调用方重新换地址后再调，.part 保留）。
 * - 进度：按时间节流（默认 80 ms 一次），只增不减，完成时一定报告一次。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "json.h"
#include "net.h"

/* ---- 进度节流 ---- */
typedef struct {
    int interval_ms;
    uint64_t last_ms;  /* 上次报告的时刻 */
    uint64_t reported; /* 上次报告的值（只增不减） */
    bool any;
} cc_xfer_throttle;
void cc_xfer_throttle_init(cc_xfer_throttle *t, int interval_ms);
/* 新进度到达：返回 true 表示现在应该报告，报告值写入 *out（不小于之前报告过的）。
 * done >= total（total > 0）时总是报告（同一个值只报告一次）。 */
bool cc_xfer_throttle_next(cc_xfer_throttle *t, uint64_t done, uint64_t total, uint64_t now_ms, uint64_t *out);

typedef void (*cc_xfer_progress_fn)(void *ctx, uint64_t done, uint64_t total);

/* ---- 预签名 ---- */
#define CC_XFER_MAX_HEADERS 16
typedef struct {
    char *url;
    char *method;                          /* NULL 视为 PUT */
    char *headers[CC_XFER_MAX_HEADERS + 1]; /* "Name: value"，以 NULL 结尾 */
    int nheaders;
} cc_xfer_sig;
void cc_xfer_sig_free(cc_xfer_sig *s);
/* 加一个签名头；名称或值不合法（cc_net_header_ok）、超过上限或内存不足返回 false。Authorization 与 Cookie 一律忽略（返回 true）。 */
bool cc_xfer_sig_add_header(cc_xfer_sig *s, const char *name, const char *value);
/* 从接口返回的 signature 对象 {"url","method","headers":{名:值}} 解析；url 缺失或不是 http(s) 返回 CC_ERR_PROTOCOL。 */
int cc_xfer_sig_parse(const cj_val *sig, cc_xfer_sig *out);

typedef struct {
    long status;      /* 最后一次 HTTP 状态；网络层失败为 0 */
    int net_err;      /* 最后一次网络层错误（CC_ERR_*），没有为 0 */
    char etag[128];   /* 单文件 PUT 成功时的 ETag（原样，含引号）；下载时为最近一次的强 ETag（见 resume_tag） */
    char error[256];  /* 可读原因；对象存储返回错误 XML 时带上其中的 <Code> */
    int attempts;     /* 实际发出的请求次数（含重试与重签） */
} cc_xfer_result;

/* 是否值得重试：网络层错误中的网络与超时；HTTP 5xx、408、425、429。 */
bool cc_xfer_retryable(int net_err, long status);
/* 第 n 次重试（从 1 起）前的等待毫秒：min(8000, 600 × 2^(n-1))。 */
int cc_xfer_backoff_ms(int n);

/* ---- 单文件直传 ----
 * 把 data 整块 PUT 到签名地址。网络错误、超时、5xx 等按退避重试（PUT 幂等）。
 * 返回 0（2xx）；403 → CC_ERR_EXPIRED（签名过期或不匹配，调用方重新申请签名后再调）；其他不可重试的状态 → CC_ERR_REJECTED；
 * 取消 → CC_ERR_ABORTED；重试用尽 → 最后一次的错误（网络层错误码或 CC_ERR_REJECTED）。 */
typedef struct {
    const cc_xfer_sig *sig;
    const char *content_type;  /* 签名头里没有 Content-Type 时用它；NULL 不发 */
    const void *data;
    size_t len;
    int stall_ms;              /* 0 = 75000 */
    int max_retries;           /* 0 = 3；负数 = 不重试 */
    cc_net_cancel *cancel;
    cc_xfer_progress_fn progress;
    void *progress_ctx;
    int progress_interval_ms;  /* 0 = 80 */
    int timeout_ms;            /* 单次请求总时长上限（0 = 不限，只看 stall_ms）；置于末尾兼容位置初始化 */
} cc_xfer_put_job;
int cc_xfer_put(cc_net *n, const cc_xfer_put_job *job, cc_xfer_result *res);

/* ---- 分片上传 ---- */
typedef struct {
    int part;        /* 1 起 */
    char etag[128];
} cc_xfer_part;

typedef struct {
    void *ctx;
    /* 为第 part 片申请签名，写入 *out（引擎用完后 cc_xfer_sig_free）。返回 0；负数为网络层错误（CC_ERR_*）；
     * 正数为 HTTP 状态或业务失败（是否重试按 cc_xfer_retryable）。可能在多个线程同时调用。
     * cancel：引擎停下（致命错误或调用方取消）时会 fire，业务请求应带上它以便尽快返回。 */
    int (*sign_part)(void *ctx, int part, cc_net_cancel *cancel, cc_xfer_sig *out);
    /* 记录已传分片（便于续传）；可为 NULL。失败不影响整体（ETag 已在本地）。可能在多个线程同时调用。 */
    int (*commit_part)(void *ctx, int part, const char *etag);
    /* 合并：parts 按编号升序、覆盖 1..total_parts。返回值约定同 sign_part。 */
    int (*complete)(void *ctx, const cc_xfer_part *parts, int n, cc_net_cancel *cancel);
    /* 合并失败后查询会话是否其实已完成（响应丢失）；可为 NULL。返回 0 并写 *done。 */
    int (*session_done)(void *ctx, cc_net_cancel *cancel, bool *done);
} cc_xfer_mp_ops;

typedef struct {
    const char *path;        /* 源文件（UTF-8 路径） */
    uint64_t file_size;      /* 调用方算哈希时得到的大小；读片时文件比它短按 CC_ERR_IO 失败 */
    uint64_t part_size;      /* initiate 返回；1 MiB–32 MiB */
    int total_parts;         /* initiate 返回；须等于 ceil(file_size / part_size) */
    const char *const *done_etags; /* 续传：done_etags[i] 非 NULL 表示第 i+1 片已传（会话查询的 uploaded_parts）；可为 NULL */
    int concurrency;         /* 0 = 3；最多 4 */
    int max_retries;         /* 0 = 3；负数 = 不重试 */
    int stall_ms;            /* 0 = 75000 */
    cc_net_cancel *cancel;   /* fire 后所有分片尽快停止，返回 CC_ERR_ABORTED */
    cc_xfer_progress_fn progress;
    void *progress_ctx;
    int progress_interval_ms; /* 0 = 80 */
} cc_xfer_mp_job;

/* 返回 0 表示已合并。part_size / total_parts 不合法返回 CC_ERR_INVALID；签名失效 CC_ERR_EXPIRED；
 * 不可重试的拒绝 CC_ERR_REJECTED（res->status 为状态）。res->attempts 为分片 PUT 的总次数。 */
int cc_xfer_multipart(cc_net *n, const cc_xfer_mp_job *job, const cc_xfer_mp_ops *ops, cc_xfer_result *res);

/* ---- 下载到文件 ---- */
typedef struct {
    const char *url;              /* 预签名下载地址，原样使用，不带鉴权头 */
    const char *dest_path;        /* 最终文件；过程中写 <dest_path><part_suffix> */
    const char *part_suffix;      /* NULL = ".part"；附件下载用核心专属后缀，不碰用户自己的 .part */
    bool exclusive;               /* 完成时不覆盖已存在的目标：目标被别人占了返回 CC_ERR_BUSY，校验过的临时文件保留，
                                   * 调用方换名后自行改名（cc_path_rename_noreplace） */
    uint64_t expected_size;       /* 0 = 不校验 */
    const char *expected_sha256;  /* 小写或大写十六进制；NULL 不校验 */
    /* 续传（T032）：上次留下的 .part 来自 ETag 为它的响应（强 ETag，含引号）时保留并带 If-Range 接着下；NULL 或不是强 ETag
     * 时按默认处理（没有 expected_sha256 就删掉 .part 从头下）。res->etag 返回本次用到的强 ETag，失败时留给下次续传。 */
    const char *resume_tag;
    uint64_t max_size;            /* 0 = 不限 */
    int stall_ms;                 /* 0 = 75000 */
    int max_retries;              /* 0 = 3；负数 = 不重试 */
    cc_net_cancel *cancel;
    cc_xfer_progress_fn progress;
    void *progress_ctx;
    int progress_interval_ms;     /* 0 = 80 */
} cc_xfer_dl_job;
/* 返回 0 表示目标文件已就位且校验通过。地址过期（401/403/410）CC_ERR_EXPIRED；校验不过 CC_ERR_CORRUPT；
 * 超过上限 CC_ERR_TOO_BIG；不可重试的拒绝 CC_ERR_REJECTED；取消 CC_ERR_ABORTED。 */
int cc_xfer_download(cc_net *n, const cc_xfer_dl_job *job, cc_xfer_result *res);

/* 文件的 SHA-256（小写十六进制，out 至少 65 字节）与大小。 */
int cc_xfer_file_sha256(const char *path, char out[65], uint64_t *size);
/* 同上，每读 1 MiB 检查一次 cancel（可为 NULL）：取消返回 CC_ERR_ABORTED。 */
int cc_xfer_file_sha256_c(const char *path, cc_net_cancel *cancel, char out[65], uint64_t *size);
