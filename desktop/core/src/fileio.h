/* 文件与目录的最小平台封装（核心内部，022 T077）。路径一律 UTF-8；Windows 内部转 UTF-16 调 *W 接口。
 * 返回 0 或负的 CC_ERR_*（磁盘错误为 CC_ERR_IO）。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct cc_file cc_file;

/* 读写打开，不存在则创建（权限 0600），不截断。Windows 上不允许别的进程同时写或删除。 */
int cc_file_open(const char *path, cc_file **out);
/* 只读打开已有文件（不存在返回 CC_ERR_IO）；允许别处同时读写删除，同一文件可多次打开（并发读片）。 */
int cc_file_open_read(const char *path, cc_file **out);
void cc_file_close(cc_file *f);
int cc_file_size(cc_file *f, uint64_t *size);
/* 从 off 精确读 n 字节；读不满（越过文件尾）返回 CC_ERR_IO。 */
int cc_file_read_at(cc_file *f, uint64_t off, void *buf, size_t n);
/* 在 off 处写满 n 字节。 */
int cc_file_write_at(cc_file *f, uint64_t off, const void *buf, size_t n);
int cc_file_truncate(cc_file *f, uint64_t size);
/* 数据落盘（macOS F_FULLFSYNC，其他 POSIX fsync，Windows FlushFileBuffers）。 */
int cc_file_sync(cc_file *f);
/* 独占锁文件（不存在则创建）：别的进程或本进程的另一次调用已持有时返回 CC_ERR_BUSY。关闭即释放。
 * 用于“一个账号目录同时只给一个实例用”。 */
int cc_file_lock(const char *path, cc_file **out);

/* 用 from 原子替换 to（to 存在也替换）；POSIX 上随后对所在目录 fsync，保证改名本身落盘。 */
int cc_path_replace(const char *from, const char *to);
/* 改名但不覆盖：to 已存在返回 CC_ERR_BUSY（from 不动）；其他失败 CC_ERR_IO。macOS renamex_np(RENAME_EXCL)，其他 POSIX
 * link + unlink（文件系统不支持硬链接时 CC_ERR_IO），Windows MoveFileExW 不带 REPLACE_EXISTING。成功后目录项落盘。 */
int cc_path_rename_noreplace(const char *from, const char *to);
/* 普通文件的大小与修改时间（纳秒，自 1970 起；Windows 精度 100 ns）。不是普通文件或不存在返回 CC_ERR_IO。 */
int cc_path_stat(const char *path, uint64_t *size, int64_t *mtime_ns);
/* 对 path 所在目录 fsync，让新建的目录项落盘（Windows 无需，直接返回 0）。 */
int cc_path_sync_parent(const char *path);
/* 删除文件；不存在也算成功。 */
int cc_path_remove(const char *path);
/* 逐级创建目录（权限 0700）；已存在算成功。新建的目录项随即落盘。 */
int cc_path_mkdirs(const char *path);
/* 递归删除目录树（不跟随符号链接与 Windows 目录联接，包括 path 本身是链接时，链接本身被删除）；不存在算成功。 */
int cc_path_remove_tree(const char *path);
bool cc_path_exists(const char *path);
/* 路径是否存在（跟随符号链接）：1 存在；0 确定不存在（POSIX ENOENT/ENOTDIR，Windows 文件或路径不存在，悬空链接
 * 在 POSIX 上算不存在）；-1 判断不了（权限、I/O 等），调用方应按“存在但读不了”保守处理 */
int cc_path_probe(const char *path);
/* 路径本身是符号链接（Windows 上是任意重解析点，含目录联接）。 */
bool cc_path_is_link(const char *path);

/* 小文件原子写：写临时文件 → 落盘 → 原子替换。崩溃后要么是旧内容，要么是新内容。 */
int cc_file_write_atomic(const char *path, const void *data, size_t n);
/* 读整个文件（只读打开：只读文件与别处正在写的文件也能读；malloc，末尾补 0，调用方 free）；
 * 不存在返回 CC_ERR_IO 且 *data 为 NULL。超过 max 返回 CC_ERR_TOO_BIG（0 = 64 MiB）。 */
int cc_file_read_all(const char *path, size_t max, char **data, size_t *n);

/* 枚举目录项（不含 . 与 ..，不递归）。fn 返回非 0 时停止并把该值作为返回值。name 为 UTF-8 文件名。
 * 目录不存在返回 CC_ERR_IO。Windows 上正被打开写入的文件，size 可能是旧值（目录项要等句柄关闭才更新）。 */
/* 测试用故障注入：读、写、截断各自“再成功 n 次后一律返回 CC_ERR_IO”（-1 关闭）；hits 为已注入的失败次数。
 * 非线程安全，只在单测里用。 */
void cc_fileio_test_faults(int reads, int writes, int truncates);
int cc_fileio_test_fault_hits(void);

typedef int (*cc_dir_fn)(void *user, const char *name, uint64_t size, bool is_dir);
int cc_dir_list(const char *path, cc_dir_fn fn, void *user);

/* 同 cc_file_write_atomic，但文件只给当前用户（022 T075，记住密码）：临时文件 "<path>.tmp-<pid>-<16 位随机十六进制>"
 * 独占新建（POSIX O_EXCL|O_NOFOLLOW），创建时即为 POSIX 0600 / Windows 受保护 DACL（只有一条当前用户完全控制，
 * 不继承父目录），写入、落盘后原子替换；改名保留临时文件的权限，替换后不再另设。失败时原文件不变，本次的临时文件删除。
 * 多个线程或进程同时写同一目录互不干扰（最后一次替换生效）。不清理遗留临时文件（见 cc_file_private_sweep）。
 * 返回 0 或 CC_ERR_IO / CC_ERR_NOMEM。 */
#define CC_PRIVATE_TMP_STALE_S 600
int cc_file_write_atomic_private(const char *path, const void *data, size_t n);
/* 清理 path 遗留的临时文件（调用方在打开数据时调用一次）：精确名 "<文件名>.tmp"（旧版残留）直接删；
 * "<文件名>.tmp-<pid>-<16 位十六进制>" 超过 CC_PRIVATE_TMP_STALE_S 秒未修改才删。其他文件不碰。
 * 时钟跳变与进程挂起的边界见 fileio.c。 */
void cc_file_private_sweep(const char *path);
