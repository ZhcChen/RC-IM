/* 设置页的纯逻辑（022 T050 本机部分、T053）：代理“主机:端口”拆分与拼接、聊天字号、更新卡片状态与失败文案、安装方式、
 * 诊断日志天数与默认文件名、字节数显示。不依赖 CUI 与核心实例，ui_tests 直接测试；页面在 pages/settings*.c。
 * 校验以核心为准：代理主机的合法性由 cc_prefs_set 判定（不合法返回 CC_ERR_INVALID 且不改动），这里只拆出主机与端口。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "chatly_core.h"
#include "i18n/i18n.h"

/* 代理地址：“主机:端口”或“[IPv6]:端口”（前后空白忽略）。主机非空且少于 host_cap 字节、不含空白；端口为 1–65535 的十进制。
 * 不带方括号的 IPv6（多个冒号）不收。成功写 host、*port 返回 true；失败返回 false 且不改 host / *port。 */
bool bset_proxy_parse(const char *text, char *host, size_t host_cap, int *port);
/* 偏好里的手动代理 → “主机:端口”（没填主机时为空串） */
void bset_proxy_format(const cc_app_prefs *p, char *out, size_t cap);

/* 聊天正文字号（CC_FONT_* → 13 / 15 / 17 / 19 px，超出范围按标准）与行高（字号 × 1.38，同设计稿 15 → 20.7） */
float bset_font_px(int font_scale);
float bset_font_line_h(int font_scale);

/* 关于页的更新卡片状态 */
typedef enum {
    BSET_UPD_IDLE,         /* 还没有检查结果：显示“检查更新” */
    BSET_UPD_CHECKING,
    BSET_UPD_LATEST,       /* 已是最新版本 */
    BSET_UPD_CHECK_FAILED, /* 最近一次检查失败 */
    BSET_UPD_AVAILABLE,    /* 有新版本未下载（含下载被取消：已下的部分保留，下次续传） */
    BSET_UPD_DOWNLOADING,
    BSET_UPD_READY,        /* 已下载并通过校验 */
    BSET_UPD_FAILED,       /* 下载或校验失败（fail 见 bset_update_fail_key） */
} bset_upd_view;
/* st 为核心状态；checking 为界面发起的手动检查还没收到结果；last_result 为最近一次 CC_EV_UPDATE_CHECKED 的结果
 * （CC_UPDATE_RESULT_*，没收到为 -1）。下载中 / 已就绪 / 有版本优先于检查结果。 */
bset_upd_view bset_update_view(const cc_update_status *st, bool checking, int last_result);
/* 下载失败原因 → 文案键（同强制升级页） */
ui_msg_id bset_update_fail_key(int fail);
/* 下载进度 0–1（total 为 0 时为负数：不确定） */
float bset_update_frac(const cc_update_status *st);

/* 已下载的安装包怎么装（022 T053）：platform 为 "macos" / "windows" / "linux" */
enum {
    BSET_INSTALL_UNSUPPORTED = 0, /* 当前平台不支持这种包（例如 Windows 的 zip 便携包）：提示联系管理员 */
    BSET_INSTALL_REVEAL = 1,      /* macOS / Linux：在访达 / 文件管理器中显示安装包，由用户打开 */
    BSET_INSTALL_RUN = 2,         /* Windows .exe（Inno Setup）：静默安装并重启（plat_launch_installer），随即退出应用 */
};
int bset_install_action(const char *platform, const char *path);
/* 当前编译平台的名称（同 cc_config.platform） */
const char *bset_platform(void);

/* 诊断日志导出天数：1–BSET_LOG_DAYS_MAX 的十进制整数，最多两位数字（前后空白忽略，不收正负号）；默认 BSET_LOG_DAYS_DEFAULT（同 Flutter） */
#define BSET_LOG_DAYS_MAX 30
#define BSET_LOG_DAYS_DEFAULT 7
bool bset_log_days_parse(const char *text, int *days);
/* 默认文件名 chatly-logs-YYYYMMDD-HHMMSS.zip（本地时间） */
void bset_log_default_name(time_t now, char *out, size_t cap);

/* 字节数 → “0 B” / “512 B” / “1.5 KB” / “86.4 MB” / “1.2 GB”（1024 进制，同强制升级页的 MB） */
void bset_format_bytes(uint64_t bytes, char *out, size_t cap);
