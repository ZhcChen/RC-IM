/* 平台层内部：各平台实现（platform_macos.m / platform_win32.c / platform_linux.c）提供给公共窗口流程 platform_window.c 的钩子。 */
#pragma once
#include "platform.h"
#include "platform_common.h"

/* 先隐藏创建、放好位置后再由平台显示（macOS、Windows）；Linux 桩不会显示隐藏窗口，直接显示创建。 */
#if defined(_WIN32) || defined(__APPLE__)
#define PLAT_HIDDEN_CREATE 1
#else
#define PLAT_HIDDEN_CREATE 0
#endif

#ifdef __cplusplus
extern "C" {
#endif
/* 窗口隐藏创建之后：记录原生窗口、安装唤醒与主题监听。 */
void plat__attach(cui_app *app);
void plat__detach(cui_app *app);
/* plat_poll 调用：清除唤醒合并标志（之后的 plat_wake 会再次投递）。 */
void plat__wake_rearm(void);
/* plat_poll 调用：自上次以来收到过系统深浅色通知时返回当前值（0/1），否则返回 -1。 */
int plat__theme_poll(void);
/* 显示器列表（主显示器在前），返回个数。 */
int plat__monitors(plat_monitor *out, int cap);
/* 当前窗口边框外扩量（桌面单位）。 */
plat_insets plat__frame_insets(cui_app *app);
/* 设置内容区尺寸（逻辑点），不激活窗口（CUI 1.5 的 cui_app_set_size 在 Windows 上会激活窗口）。 */
void plat__set_size(cui_app *app, int width, int height);
/* 正常显示（激活）；无干扰显示（不激活、屏幕外、置底）。 */
void plat__show_normal(cui_app *app, bool maximized);
void plat__show_no_disturb(cui_app *app);
/* 创建 CUI 窗口之前调用：macOS 无干扰模式从启动起就是 Accessory（补丁 cui-macos-start-accessory），不先进 Dock */
void plat__before_create(bool no_disturb);
/* 交给系统打开链接（已过白名单）。 */
bool plat__open_url_native(const char *url);
/* 文件对话框（save = false 为打开）。 */
bool plat__file_dialog(cui_app *app, bool save, const plat_file_dialog *d, char *out, size_t cap);
/* 多选打开对话框：返回个数（0 取消，-1 打不开），*out 为 malloc 的 UTF-8 路径数组（plat_paths_free 释放）。 */
int plat__file_dialog_multi(cui_app *app, const plat_file_dialog *d, char ***out);
/* 选文件夹（022 T050）：确认时写 out（UTF-8）并返回 true */
bool plat__folder_dialog(cui_app *app, const char *title, char *out, size_t cap);

/* 解析 Windows GetOpenFileNameW（OFN_ALLOWMULTISELECT | OFN_EXPLORER）返回的 UTF-16 缓冲区（纯逻辑，platform_window.c，探针直接测）：
 *   多选：“目录\0文件1\0文件2\0\0” → 目录\文件1、目录\文件2（目录已以 \ 结尾时不再补，例如 "C:\"）；
 *   单选：“完整路径\0\0” → 完整路径。
 * cap 为缓冲区总长度（UTF-16 单元数），任何一段没有在 cap 内以 0 结尾即视为截断、返回 -1。
 * 成功返回个数（空缓冲区为 0），*out 为 malloc 的以 0 结尾的 UTF-16 路径数组（每项 malloc），用 plat__wpaths_free 释放。 */
int plat__multisel_parse(const unsigned short *buf, size_t cap, unsigned short ***out);
void plat__wpaths_free(unsigned short **paths, int n);

/* Windows 剪贴板 DIB 与像素互转（纯逻辑，platform_window.c，探针直接测；字节按小端解析，不依赖 windows.h）。
 * plat__dib_to_bgra：CF_DIB / CF_DIBV5 的内容（BITMAPINFOHEADER 或 V4 / V5 头开头，可选的 BI_BITFIELDS 掩码与调色板之后是像素）
 *   → 顶朝下、行宽 w*4 的 BGRA（直通 alpha）。支持 24 位 BI_RGB、32 位 BI_RGB / BI_BITFIELDS / BI_ALPHABITFIELDS，底朝上（高为正）
 *   与顶朝下（高为负）。32 位 BI_RGB 的第四字节全为 0 时按不透明处理，否则当 alpha；有 alpha 掩码按掩码取。
 *   成功返回 malloc 的像素并写 *w、*h；格式不支持或数据不完整返回 NULL。
 * plat__rgba_to_dib：顶朝下 RGBA → CF_DIB 内容（40 字节 BITMAPINFOHEADER、BI_RGB、32 位 BGRA、底朝上），*size 为总字节数。 */
unsigned char *plat__dib_to_bgra(const unsigned char *dib, size_t size, int *w, int *h);
/* PNG 数据到 IEND 块末尾的长度（剪贴板的全局内存按页对齐，尾部常带多余字节；T032 复核 L2）；不是 PNG 或没有完整的 IEND 为 0 */
size_t plat__png_length(const unsigned char *p, size_t size);
unsigned char *plat__rgba_to_dib(const unsigned char *rgba, int w, int h, size_t *size);

/* ---------------- 探针用（tests/platform_probe.c） ---------------- */

/* 按当前显示器修正 saved 并应用到窗口（同创建时的位置恢复），返回修正结果。 */
/* 测试用：累计实际投递给系统的唤醒次数（合并掉的不算；Linux 恒为 0） */
long plat_test_wake_posts(void);
plat_window_state plat_test_apply_state(cui_app *app, const plat_window_state *saved);
typedef struct plat_test_window_info {
    bool visible;      /* 窗口已显示（orderBack / SW_SHOWNOACTIVATE 也算） */
    bool focused;      /* 本程序处于激活状态，或本窗口是键盘焦点窗口 / 前台窗口 */
    bool offscreen;    /* 窗口外框与所有显示器都不相交 */
    bool no_activate;  /* 带“不激活”标记：macOS Accessory 策略且透明、不接收鼠标；Windows WS_EX_NOACTIVATE */
    bool in_taskbar;   /* macOS 出现在 Dock（Regular 策略）；Windows 带任务栏按钮（无 WS_EX_TOOLWINDOW） */
} plat_test_window_info;
void plat_test_window_info_get(cui_app *app, plat_test_window_info *out);

#ifdef __cplusplus
}
#endif
