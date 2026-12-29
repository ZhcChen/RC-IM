/* 平台层纯逻辑与测试钩子（platform_common.c；不依赖 CUI 与系统窗口，ui_tests 直接测试）。
 * 界面代码只用 platform.h；测试与探针可以用这里的函数。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------- 纯逻辑（platform_common.c） ---------------- */

#define PLAT_URL_MAX 4096

/* 同 platform.h（这里再声明一次，供不依赖 CUI 的单测使用）。 */
bool plat_url_allowed(const char *url);
#define PLAT_STATE_MAX 1024   /* 位置文件最大字节数 */
#define PLAT_MAX_MONITORS 16

typedef struct plat_rect { int x, y, w, h; } plat_rect;
/* 显示器可用区域（去掉任务栏/菜单栏/Dock），桌面坐标，y 向下：Windows 为像素，macOS 为点（以主屏顶边为 0）。
 * scale：一个逻辑点等于多少桌面单位（Windows 按显示器 DPI/96，macOS 为 1）。mons[0] 为主显示器。 */
typedef struct plat_monitor { plat_rect work; float scale; } plat_monitor;
/* 窗口边框相对内容区的外扩量（桌面单位，均 ≥ 0），top 含标题栏高度。 */
typedef struct plat_insets { int left, top, right, bottom; } plat_insets;
/* 记忆的窗口状态：x、y 为内容区左上角的桌面坐标（同 cui_window_placement），width/height 为逻辑点。 */
typedef struct plat_window_state {
    int x, y, width, height;
    bool maximized;
    bool has_position;
} plat_window_state;

/* 把记忆的窗口状态修正到可见区域：
 * - 尺寸无效（≤0）用默认尺寸；小于最小尺寸取最小尺寸；
 * - 没有显示器信息或没有位置时只修正尺寸（has_position = false，交给系统摆放），尺寸不超过主显示器可用区域；
 * - 有位置时，取与窗口外框（含边框）相交面积最大的显示器；都不相交（越界、显示器被拔掉）则居中放到主显示器；
 *   窗口比该显示器可用区域大时缩小（不小于最小尺寸），再平移到完全落在可用区域内。
 * maximized 原样保留。 */
plat_window_state plat_window_fix(const plat_window_state *saved, const plat_monitor *mons, int n, plat_insets frame,
                                  int min_w, int min_h, int def_w, int def_h);

/* 位置文件（UTF-8 文本，见 platform_common.c 顶部注释）。format 返回写入字节数（不含结尾 0），放不下返回 -1；
 * parse 成功返回 true（首行版本不符、尺寸缺失或数值越界都返回 false）。 */
int plat_window_state_format(const plat_window_state *s, char *out, size_t cap);
bool plat_window_state_parse(const char *text, plat_window_state *out);
/* 读写位置文件：dir 不存在时逐级创建；先写临时文件再原子替换。 */
bool plat_window_state_load(const char *path, plat_window_state *out);
bool plat_window_state_save(const char *path, const plat_window_state *s);
bool plat_mkdirs(const char *dir);
/* 删除一个普通文件（UTF-8 路径，不存在也算成功）；用于用完即删的临时文件（头像裁剪图、反馈日志 zip） */
bool plat_remove_file(const char *path);
/* 路径类别（022 T032 / T094 附件检查）：普通文件时 *size 为字节数。Windows 只在云端的占位（OneDrive 等按需取回）、
 * 离线文件与设备算 OTHER；macOS 已移出本机的 iCloud 文件（SF_DATALESS）算 OTHER（拖入时按“虚拟文件”拒绝） */
enum { PLAT_FILE_NONE = 0, PLAT_FILE_REGULAR = 1, PLAT_FILE_DIR = 2, PLAT_FILE_OTHER = 3 };
int plat_file_kind(const char *path, int64_t *size);
/* 清理本程序自己的临时目录（022 T032 复核 M2 / L11）：递归删掉 dir 下修改时间早于 max_age_s 秒前的文件（< 0 不按时间删），
 * 剩下的总量超过 max_bytes 时从最旧的删起直到不超过（< 0 不限；0 即全部删掉）——按总量删时跳过 keep_recent_s 秒内改过的文件
 * 与下载中的部分文件（.part / .chatly-part），最后删掉空的子目录（dir 本身保留）。
 * 链接（复核修复轮 L1）：dir 本身或它的任一级组件是符号链接 / 重解析点时不清理、返回 -1（POSIX 允许中间组件是属主为 root 的
 * 系统链接，如 macOS 的 /var）；遍历中遇到的目录链接 / 连接点既不进入也不删除，文件符号链接只删链接本身。
 * POSIX 全程按目录 fd 操作；Windows 握住各级目录句柄（不允许改名）直到结束。子目录最多同时打开 256 个，再多的这次不进入。
 * 列目录或记清单失败时一个也不删、返回 -1。返回删掉的文件数；dir 不存在为 0 */
bool plat_rmdir_empty(const char *dir);   /* 删空目录（不空、是链接或不存在时失败）；旧版临时目录清理用 */
int plat_dir_prune(const char *dir, int64_t max_age_s, int64_t max_bytes, int64_t keep_recent_s);

/* Windows 更新安装程序（Inno Setup）的命令行参数（022 T053，同 desktop-flutter WindowsUpdateInstaller.innoSetupArguments）：
 * 安装目录可写时 “/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CLOSEAPPLICATIONS /DIR="<目录>" /RELAUNCH=1”（目录末尾的 \ 或 / 去掉，
 * 免得 \" 被当成转义；盘符根目录保留），否则 “/CLOSEAPPLICATIONS /RELAUNCH=1”（打开安装界面，由用户处理权限）。
 * 目录为空或含双引号时按不可写处理。返回写入的长度，放不下返回 -1。 */
int plat_installer_args(const char *install_dir, bool writable, char *out, size_t cap);

/* 环境变量开关：值为 1/true/yes/on → 1，0/false/no/off → 0，未设置或空 → def，其他值 → def。 */
int plat_env_flag_value(const char *value, int def);

/* 换行转换：返回 malloc 的新字符串（调用方 free），失败返回 NULL。 */
char *plat_text_lf_to_crlf(const char *s);   /* 单独的 \n 变成 \r\n，已有的 \r\n 不变 */
void plat_text_crlf_to_lf(char *s);         /* 原地把 \r\n 与单独的 \r 变成 \n */

/* ---------------- 测试钩子（探针用，界面代码不用） ---------------- */

/* 替换“交给系统打开链接”的那一步（白名单之后），返回 true 表示已打开。传 NULL 恢复系统实现。 */
void plat_test_set_url_opener(bool (*opener)(const char *url));
/* macOS：剪贴板改用私有命名剪贴板（不碰用户的通用剪贴板）；其他平台无效果。 */
void plat_test_use_private_clipboard(bool on);
/* 让下一次系统深浅色通知被当作“变化”（把记录的上一次值设为 last）。 */
void plat_test_set_last_dark(int last);
/* 模拟一次系统深浅色变化通知（Windows 向窗口发 WM_SETTINGCHANGE "ImmersiveColorSet"；macOS 走与 KVO 回调相同的路径）。 */
void plat_test_post_theme_notification(void);

#ifdef __cplusplus
}
#endif
