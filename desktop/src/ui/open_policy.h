/* 文件气泡“直接打开”的安全规则（022 T032 补充）：按扩展名拦截可执行与脚本类文件，被拦截的改为“在文件夹中显示”。
 * 纯逻辑，不依赖 CUI 与平台，ui_tests 直接覆盖。 */
#pragma once
#include <stdbool.h>

/* name 为文件名或路径。取最后一个扩展名（不区分大小写）；Windows 会忽略文件名末尾的点和空格（“a.exe.”“a.exe ”照样执行），
 * 这里同样先去掉再判断；“a.pdf.exe”这类双扩展名看最后一个。没有扩展名的文件也拦截（macOS 会把带执行位的无扩展名文件交给终端运行）。NULL 或空串同样拦截（无法确认类型）。 */
bool open_policy_blocked(const char *name);

/* 打开前的检查：fname（气泡显示名，可为空）与 path（实际打开的本地路径）都要通过；path 为空也拦截 */
bool open_policy_blocked_open(const char *fname, const char *path);
