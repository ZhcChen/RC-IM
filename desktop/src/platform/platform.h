/* 平台最小层（022 T093 / T009）：界面 P2 用到的系统能力，只用系统 API（AppKit/Foundation、Win32/COM shell），零第三方依赖。
 *
 * 实现：platform_macos.m（macOS 13+）、platform_win32.c（Windows 10+）、platform_linux.c（只保证可编译的桩）；
 * 三个平台共用的纯逻辑（链接白名单、窗口位置修正、位置文件格式、环境变量开关、换行转换）在 platform_common.c，
 * 不依赖 CUI 与系统窗口，ui_tests 直接测试；窗口创建与位置记忆的公共流程在 platform_window.c。
 *
 * 线程：除 plat_wake / plat_core_wake 可在任意线程调用外，其余函数只在界面线程调用。
 *
 * 典型用法（main.c）：
 *     cui_app *app = plat_window_create(&(plat_window_desc){ .title = "Chatly", .width = 1280, .height = 770,
 *                                                            .min_width = 960, .min_height = 600, .state_file = "window.txt" });
 *     plat_on_theme_changed(on_theme, ui);
 *     while (cui_app_frame(app)) { plat_poll(); app_frame(ui); }
 *     plat_window_destroy(app);   // 保存位置后销毁
 */
#pragma once
#include <cui/cui_app.h>
#include <stdbool.h>
#include <stddef.h>

#include "chatly_core.h"
#include "platform_common.h"   /* plat_file_kind / plat_mkdirs（附件，022 T032） */

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------- 窗口：首次尺寸、最小尺寸、位置记忆、无干扰模式 ---------------- */

typedef struct plat_window_desc {
    const char *title;
    int width, height;          /* 首次尺寸（逻辑点，内容区）；没有记忆或记忆无效时使用 */
    int min_width, min_height;  /* 最小尺寸（逻辑点，内容区） */
    bool dark;                  /* 创建时的 CUI 主题（窗口底色、标题栏） */
    /* 位置记忆文件名（相对应用数据目录 plat_data_dir），NULL 不记忆。关闭时保存，下次打开按显示器修正到可见区域。 */
    const char *state_file;
    /* 无干扰模式：0 = 按环境变量 CHATLY_NO_DISTURB（未设置时关闭），1 = 按环境变量但未设置时开启（探针、自动截图）。
     * 开启后窗口不激活、不抢焦点、放在所有屏幕之外（macOS 不调用 activate，Accessory 策略 + orderBack + 透明且不接收鼠标；
     * Windows WS_EX_NOACTIVATE + SW_SHOWNOACTIVATE + 置底），也不读写位置记忆。 */
    int no_disturb_default;
} plat_window_desc;

/* 创建窗口（CUI 先隐藏创建，再按记忆或首次尺寸放置后显示）。失败返回 NULL。每个进程只创建一个。 */
cui_app *plat_window_create(const plat_window_desc *d);
/* 保存位置记忆（无干扰模式下不保存）后销毁窗口与平台层状态。 */
void plat_window_destroy(cui_app *app);
/* 立即保存位置记忆，成功返回 true（无干扰模式或未配置 state_file 时返回 false）。 */
bool plat_window_save_state(cui_app *app);
/* 当前窗口是否处于无干扰模式。 */
bool plat_no_disturb(void);

/* ---------------- 每帧 ---------------- */

/* 每帧开头在界面线程调用一次：清除唤醒合并标志、检查系统深浅色变化并回调。 */
void plat_poll(void);

/* ---------------- 跨线程唤醒（T006 原型转正） ---------------- */

/* 任意线程可调用，让处于空闲等待的界面循环尽快开始新的一帧；在下次 plat_poll 之前的多次调用合并为一次投递。
 * macOS 投递空的应用自定义 NSEvent，Windows PostMessageW(hwnd, WM_NULL)，Linux 空实现。 */
void plat_wake(void);
/* 与 cc_config.wake 签名一致（user 未使用），可直接赋值：cfg.wake = plat_core_wake。 */
void plat_core_wake(void *user);
/* 填好 cc_config 的平台相关字段：wake = plat_core_wake、wake_user = NULL、platform = "macos"|"windows"|"linux"。 */
void plat_core_config(cc_config *cfg);

/* ---------------- 系统浏览器打开链接 ---------------- */

/* 只允许 http、https、mailto、tel（协议名不区分大小写）；http/https 须带主机名；拒绝控制字符、空白、反斜杠与超长（>4096 字节）。 */
bool plat_url_allowed(const char *url);
enum { PLAT_URL_OPENED = 0, PLAT_URL_REJECTED = 1, PLAT_URL_FAILED = 2 };
/* 白名单通过才交给系统默认程序打开（macOS NSWorkspace openURL，Windows ShellExecuteW "open"）。返回 PLAT_URL_*。 */
int plat_open_url(const char *url);
/* 打开系统的“通知”设置页（用户在系统里关了本程序通知时引导去开）：macOS x-apple.systempreferences（新旧系统各试一个），
 * Windows ms-settings:notifications，其他平台 PLAT_URL_FAILED。不走 plat_url_allowed 白名单（地址是程序内置的）。 */
int plat_open_notify_settings(void);

/* ---------------- 文本剪贴板 ---------------- */

/* 读系统剪贴板中的文本，返回 UTF-8（换行统一为 \n），调用方用 plat_free 释放；没有文本或失败返回 NULL。 */
char *plat_clipboard_get_text(void);
/* 把 UTF-8 文本写入系统剪贴板（Windows 上 \n 转为 \r\n），成功返回 true。 */
bool plat_clipboard_set_text(const char *utf8);
void plat_free(void *p);

/* ---------------- 原生文件对话框 ---------------- */

typedef struct plat_file_dialog {
    const char *title;          /* NULL 用系统默认 */
    const char *filter_name;    /* 例如 "Images"；filter 为空时忽略 */
    const char *filter;         /* 扩展名，分号分隔，例如 "png;jpg"；NULL 不限 */
    const char *default_name;   /* 保存对话框的建议文件名 */
} plat_file_dialog;
/* 阻塞直到用户确认或取消（macOS NSOpenPanel/NSSavePanel，Windows GetOpenFileNameW/GetSaveFileNameW，属主为本窗口）。
 * 确认时把 UTF-8 路径写入 out 并返回 true。返回后会重置 CUI 的输入状态（对话框期间的按键与鼠标不再有效）。 */
bool plat_file_open(cui_app *app, const plat_file_dialog *d, char *out, size_t cap);
bool plat_file_save(cui_app *app, const plat_file_dialog *d, char *out, size_t cap);

/* ---------------- 附件：多选、显示所在位置、文件与图片剪贴板（022 T032 / T094） ---------------- */

/* 多选打开对话框（macOS NSOpenPanel allowsMultipleSelection；Windows GetOpenFileNameW + OFN_ALLOWMULTISELECT|OFN_EXPLORER，
 * 缓冲区够大并正确解析“目录\0文件1\0文件2\0\0”以及只选一个文件时的整路径形式）。app 为 NULL 用当前窗口。
 * 返回选中的个数（0 = 取消），打不开返回 -1；*out 为 malloc 的 UTF-8 路径数组（每项 malloc），用 plat_paths_free 释放。
 * 返回后同 plat_file_open 重置 CUI 输入状态。 */
int plat_file_open_multi(cui_app *app, const plat_file_dialog *d, char ***out);
void plat_paths_free(char **paths, int n);
/* 在访达 / 资源管理器中显示并选中该文件（macOS NSWorkspace activateFileViewerSelectingURLs；
 * Windows SHOpenFolderAndSelectItems + ILCreateFromPathW，失败时退回 ShellExecuteW explorer /select,"path"）。成功返回 true。 */
bool plat_reveal_file(const char *path);
/* 用系统默认程序打开本机文件（macOS NSWorkspace openURL；Windows ShellExecuteW "open"；Linux 桩，返回 false）。
 * 不做安全判断：调用方先用 ui/open_policy.h 拦掉可执行与脚本类型。成功返回 true。 */
bool plat_open_file(const char *path);
/* 给从网络下载的文件打来源标记，让系统自带的安全检查生效：macOS 设 com.apple.quarantine 扩展属性（setxattr，已有则不动）；
 * Windows 写 Zone.Identifier 备用数据流（[ZoneTransfer] ZoneId=3，NTFS 以外的卷写不了）；Linux 没有对应机制，直接返回 true。
 * 失败返回 false，调用方记日志，不影响下载本身。bridge 层不链接平台层：由 main 经 bridge_set_download_mark 注入。 */
bool plat_mark_downloaded(const char *path);
/* 剪贴板里的文件（只给本机真实路径：macOS readObjectsForClasses NSURL + NSPasteboardURLReadingFileURLsOnlyKey；
 * Windows CF_HDROP + DragQueryFileW）。返回个数（0 没有），*out 同上。 */
int plat_clipboard_get_files(char ***out);
/* 剪贴板里是否有图片数据（macOS PNG / TIFF 类型；Windows CF_DIB / CF_DIBV5 / 注册格式 "PNG"）。有文件时也可能同时有图片，调用方先取文件。 */
bool plat_clipboard_has_image(void);
/* 把剪贴板里的图片存成 PNG 文件 dest_path（UTF-8，覆盖）。macOS：PNG 数据直接写，TIFF 经 NSBitmapImageRep 转 PNG；
 * Windows：有 "PNG" 注册格式直接写，否则 CF_DIBV5 / CF_DIB 经 WIC 编码为 PNG（32 位带 alpha、24 位、底朝上 / 顶朝下都要处理）。
 * 成功返回 true。 */
bool plat_clipboard_save_image(const char *dest_path);
/* 把文件放进剪贴板（之后可在访达 / 资源管理器粘贴）：macOS writeObjects NSURL 数组；Windows CF_HDROP（DROPFILES，fWide）。 */
bool plat_clipboard_set_files(const char *const *paths, int n);
/* 把图片放进剪贴板：macOS 写一个 NSPasteboardItem，同时带图片数据（PNG 与 TIFF）和该文件的 file URL；
 * Windows 用 plat_image_decode_file（platform/image.h，已在 chatly_app 里）解码成 RGBA，写 CF_DIB（BI_RGB 32 位，注意 BGRA 与底朝上）
 * 和 CF_HDROP。成功返回 true。 */
bool plat_clipboard_set_image(const char *path);
/* 路径类别 plat_file_kind 与逐级建目录 plat_mkdirs：纯逻辑，在 platform_common.h（下面引入） */

/* ---------------- 深浅色跟随系统 ---------------- */

/* 启动失败时告诉用户（窗口建成之前）：Windows 是 GUI 子系统，stderr 没人看，不弹框用户只看到“双击后什么都没发生”。
 * Windows 弹模态错误框；macOS / Linux 只写 stderr（终端启动才看得到，目前不弹框）。可在任意线程、建窗口之前调用。 */
void plat_fatal_notice(const char *title, const char *message);

/* 系统当前是否为深色：1 深色、0 浅色、-1 取不到。 */
int plat_system_dark(void);
/* 系统深浅色变化后，在下一次 plat_poll 中回调（界面线程）。传 NULL 取消。 */
void plat_on_theme_changed(void (*cb)(bool dark, void *user), void *user);
/* 让原生标题栏跟随界面深浅色（macOS NSAppearance，Windows DWMWA_USE_IMMERSIVE_DARK_MODE）。 */
void plat_window_set_dark(cui_app *app, bool dark);

/* ---------------- 设置与更新（022 T050 / T053） ---------------- */

/* 选文件夹（设置 → 数据与存储 → 文件保存位置）：确认时把绝对路径（UTF-8）写进 out 并返回 true；取消、打不开或放不下返回 false。
 * macOS NSOpenPanel（只选目录、可新建），Windows IFileOpenDialog（FOS_PICKFOLDERS），Linux 桩返回 false。
 * 返回后同 plat_file_open 重置 CUI 输入状态。 */
bool plat_folder_pick(cui_app *app, const char *title, char *out, size_t cap);
/* Windows：启动已下载的更新安装程序（Inno Setup .exe），参数见 plat_installer_args（当前程序所在目录可写时静默装到该目录，
 * 否则打开安装界面；装完由安装包的 /RELAUNCH=1 重新打开应用）。启动成功返回 true，调用方随即退出应用（安装程序
 * /CLOSEAPPLICATIONS 等待旧进程退出）。macOS / Linux 返回 false（改为在访达 / 文件管理器中显示安装包）。 */
bool plat_launch_installer(const char *path);

/* ---------------- 路径 ---------------- */

/* 应用数据目录（UTF-8）：环境变量 CHATLY_DATA_DIR 优先，否则 cc_default_data_dir（Debug 构建用 dev 目录）。成功返回 true，不创建目录。 */
bool plat_data_dir(char *out, size_t cap);

#ifdef __cplusplus
}
#endif
