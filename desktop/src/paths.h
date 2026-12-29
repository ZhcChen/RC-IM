/* 运行时路径：可执行文件所在目录与素材目录。 */
#pragma once
#include <stddef.h>

/* 写入可执行文件所在目录（UTF-8，不带结尾分隔符）。失败返回 0。 */
int chatly_exe_dir(char *out, size_t cap);
/* 素材目录：优先环境变量 CHATLY_ASSETS，其次 <可执行文件目录>/assets，最后相对路径 "assets"。
 * macOS .app 包内（可执行文件在 Contents/MacOS）改为 Contents/Resources/assets，夹具同理为 Contents/Resources/fixtures。 */
void chatly_assets_dir(char *out, size_t cap);
/* 假核心夹具：优先环境变量 CHATLY_FIXTURE（完整文件路径），其次 <可执行文件目录>/fixtures/<name>，最后相对路径 fixtures/<name>。 */
void chatly_fixture_path(const char *name, char *out, size_t cap);
