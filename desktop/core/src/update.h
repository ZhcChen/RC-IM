/* 更新检查与下载（022 T018），公开约定见 chatly_core.h “更新检查与下载”一节。核心内部使用。
 *
 * 一个 cc_upd 对应一个更新线程（第一次需要时才启动）：手动检查、下载请求与到期的自动检查都在这个线程里串行执行，
 * 结果通过 emit 回调推成核心事件。网络请求经 cc_api（版本接口）与 cc_xfer_download（安装包），二者都由调用方持有。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "api.h"
#include "chatly_core.h"
#include "net.h"

typedef struct cc_upd cc_upd;

/* 推送一条事件；message / payload 的所有权转给回调（可为 NULL）。可能在更新线程或网络回调线程调用。 */
typedef void (*cc_upd_emit_fn)(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload);

typedef struct {
    cc_net *net;          /* 下载用；须比 cc_upd 活得久 */
    cc_api *api;          /* 版本接口；同上 */
    const char *platform; /* macos | windows | linux */
    const char *channel;  /* 见 cc_upd_channel */
    const char *version;  /* 当前版本号 */
    int build;            /* 当前构建号 */
    const char *dir;      /* 安装包目录（<data_dir>/updates）；NULL 时只检查、下载报 storage */
    cc_upd_emit_fn emit;
    void *ctx;
    int progress_interval_ms; /* 0 = 200（测试可调） */
    int stall_ms;             /* 下载停顿超时，0 = 60000（同 Flutter idleTimeout） */
} cc_upd_config;

/* 参数缺失（net、api、platform、channel、emit）或内存不足返回 NULL。 */
cc_upd *cc_upd_create(const cc_upd_config *cfg);
/* 取消进行中的操作、等更新线程结束并释放。网络层应已 abort 或仍可用。 */
void cc_upd_destroy(cc_upd *u);
int cc_upd_start(cc_upd *u, const cc_update_opts *opts);
void cc_upd_stop(cc_upd *u);
void cc_upd_set_auto_download(cc_upd *u, bool on);
/* 排一个手动检查 / 下载请求（req 由调用方分配，结果事件带回）。返回 0；内存不足或线程起不来返回负数。 */
/* 服务端报需要升级（HTTP 426 / 业务码 42601 / WS 握手 426）：本次运行里有新版本一律按强制（自动下载、取消不记为拒绝），
 * 第一次标记时立即检查一次（结果 req 为 0）。 */
void cc_upd_upgrade_required(cc_upd *u);
int cc_upd_check(cc_upd *u, cc_req req);
int cc_upd_download(cc_upd *u, cc_req req);
bool cc_upd_cancel(cc_upd *u);
void cc_upd_status(cc_upd *u, cc_update_status *out);

/* ---- 以下导出供测试 ---- */

/* 渠道：edition 为 NULL / "" / "normal" → stable，"zh" → special，"es" → es；platform 为 macos 时加 "-macos-arm64"
 * （arm64 为 true）或 "-macos-intel"。edition 不认识返回 CC_ERR_INVALID；放不下 CC_ERR_TOO_BIG。 */
int cc_upd_channel(const char *edition, const char *platform, bool arm64, char *out, size_t cap);
/* 本程序的编译架构是否 arm64。 */
bool cc_upd_build_is_arm64(void);
/* 版本号比较（同 Flutter compareVersions）：*out 为 -1 / 0 / 1。任一方解析不了返回 false。 */
bool cc_upd_compare_versions(const char *a, const char *b, int *out);
/* 发布版本是否比当前新（同 Flutter UpdateRelease.isNewerThan）。 */
bool cc_upd_is_newer(const char *rel_version, int64_t rel_build, const char *cur_version, int64_t cur_build);
/* 安装包扩展名（同 Flutter packageExtension，另限定为 1–8 个小写字母数字；否则空串）。src 为下载地址或对象键。 */
void cc_upd_package_ext(const char *src, char out[16]);
/* 失败原因名称（"network" 等）；越界 "unknown"。 */
const char *cc_upd_fail_name(int fail);
/* 下次重试前的等待：min(retry_max, retry_min × 2^(n-1), interval)，n 从 1 起。 */
int64_t cc_upd_backoff_ms(int n, int retry_min, int retry_max, int interval);
