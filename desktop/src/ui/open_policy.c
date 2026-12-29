#include "ui/open_policy.h"

#include <string.h>

#include "bridge.h"   /* bridge_utf8_trim：与落盘文件名（bridge_safe_file_name）同一套 Unicode 空白集合 */

/* 可执行、脚本、安装包、快捷方式与会被系统当作程序运行的类型（均为小写、不含点） */
static const char *const BLOCKED[] = {
    "exe", "bat", "cmd", "com", "scr", "msi", "msp", "ps1", "psm1", "vbs", "vbe", "js", "jse", "wsf", "wsh", "jar", "app", "command", "sh",
    "bash", "zsh", "csh", "ksh", "pkg", "mpkg", "dmg", "lnk", "pif", "hta", "cpl", "msc", "reg", "inf", "gadget", "workflow", "scpt",
    "scptd", "action", "terminal", "url", "webloc", "desktop", "appimage", "run", "bin", "apk", "dll", "sys", "ocx", "appx", "msix",
    "iso", "vhd", "tool", "py", "pl", "rb", "php", "mobileconfig", "prefpane", "kext", "xpi",
    /* Windows：帮助文件、设置 / 搜索 / 库 / 应用引用类快捷方式、ClickOnce、虚拟磁盘、Excel 加载项、脚本宿主文件 */
    "chm", "settingcontent-ms", "scf", "library-ms", "search-ms", "appref-ms", "application", "jnlp", "vhdx", "img", "xll", "pyw", "ws", "vb",
    /* macOS：位置 / 网址快捷方式、AppleScript、屏保、插件与包、动态库 */
    "fileloc", "inetloc", "applescript", "saver", "plugin", "bundle", "dylib",
    /* 远程桌面、脚本组件、PowerShell / 诊断 / 主题包、Excel 查询与符号链接文件，以及带宏的 Office 文档 */
    "rdp", "wsc", "msh", "ps2", "psc1", "diagcab", "theme", "themepack", "iqy", "slk", "docm", "xlsm", "pptm",
    /* 复核补充：Windows 更新包、应用安装器、沙盒配置、Shell 碎片、网页快捷方式、XAML 浏览器应用、旧帮助、MSI 变换、脚本组件、
     * PowerShell 格式文件、Access 项目、Python 归档；其余带宏的 Office 模板与加载项；macOS 服务、脚本扩展、快速查看插件 */
    "msu", "appinstaller", "appxbundle", "msixbundle", "wsb", "shs", "website", "xbap", "hlp", "mst", "sct", "ps1xml", "msh1", "msh2",
    "mshxml", "ade", "adp", "mde", "mda", "pyz", "pyzw", "dotm", "xltm", "xlam", "xla", "ppsm", "potm", "sldm", "ppam", "xlsb",
    "service", "osax", "qlgenerator",
};

bool open_policy_blocked(const char *name) {
    if (!name || !*name) return true;
    /* 落盘名会被去掉首尾 Unicode 空白（NBSP、U+3000、U+2000–200B 等）以及末尾的点与空格，系统再按剩下的扩展名执行；
     * 这里反复去掉末尾的这些字符，直到不再变化（“a.exe.\u3000”“a.exe\u3000 .” 都要还原成 exe） */
    size_t n = strlen(name);
    for (;;) {
        int a = 0, b = 0;
        bridge_utf8_trim(name, (int)n, &a, &b);
        size_t m = (size_t)b;
        while (m > 0 && (name[m - 1] == '.' || name[m - 1] == ' ')) m--;
        if (m == n) break;
        n = m;
    }
    size_t e = n;
    while (e > 0 && name[e - 1] != '.' && name[e - 1] != '/' && name[e - 1] != '\\') e--;
    if (e == 0 || name[e - 1] != '.') return true;   /* 没有扩展名：macOS 上带执行位的无扩展名文件会交给终端运行，一律拦截 */
    size_t len = n - e;
    if (len == 0) return true;   /* “a.”这类去掉末尾点后等同无扩展名 */
    if (len > 20) return true;   /* 过长的“扩展名”看不出是什么：按拦截处理（最长的已知项 settingcontent-ms 是 17） */
    char ext[24];
    for (size_t i = 0; i < len; i++) {
        char c = name[e + i];
        ext[i] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
    }
    ext[len] = 0;
    for (size_t i = 0; i < sizeof BLOCKED / sizeof *BLOCKED; i++)
        if (strcmp(ext, BLOCKED[i]) == 0) return true;
    return false;
}

/* 显示名与实际要打开的本地路径各查一遍，任一命中就拦截：显示名无害而本地路径是可执行文件时不能被放过 */
bool open_policy_blocked_open(const char *fname, const char *path) {
    if (fname && *fname && open_policy_blocked(fname)) return true;
    return open_policy_blocked(path);
}
