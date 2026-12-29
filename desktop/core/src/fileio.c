/* 文件与目录的平台封装（见 fileio.h）。 */
#if !defined(_WIN32) && !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "fileio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chatly_core.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <sys/file.h>
#endif

#define READ_ALL_DEFAULT_MAX ((size_t)64 << 20)

/* 测试用故障注入（见 fileio.h）：-1 关闭；n ≥ 0 表示再成功 n 次后一律失败 */
static int g_fault[3] = { -1, -1, -1 };
static int g_fault_hits;

static bool fault(int i) {
    if (g_fault[i] < 0) return false;
    if (g_fault[i] == 0) {
        g_fault_hits++;
        return true;
    }
    g_fault[i]--;
    return false;
}

void cc_fileio_test_faults(int reads, int writes, int truncates) {
    g_fault[0] = reads;
    g_fault[1] = writes;
    g_fault[2] = truncates;
    g_fault_hits = 0;
}

int cc_fileio_test_fault_hits(void) { return g_fault_hits; }

/* ================================================================ Windows */
#ifdef _WIN32

struct cc_file {
    HANDLE h;
};

/* UTF-8 → UTF-16，malloc；失败 NULL。较长的盘符绝对路径加 \\?\ 前缀，绕过 MAX_PATH（260）限制
 * （数据目录 + 账号名编码 + 名字编码 + 后缀可能超过）；UNC 路径同样处理（\\?\UNC\…）。
 * 带前缀后系统不再规范化路径，所以加前缀前先用 GetFullPathNameW 规范化（. 与 .. 段、'/'、连续分隔符）。 */
static wchar_t *wpath_ex(const char *s, bool force) {
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0);
    if (n <= 0) return NULL;
    wchar_t *w = malloc((size_t)n * sizeof *w);
    if (!w) return NULL;
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, w, n) <= 0) {
        free(w);
        return NULL;
    }
    bool drive = ((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z')) && s[1] == ':' &&
                 (s[2] == '\\' || s[2] == '/');
    /* \\server\share\…（已带 \\?\ 或 \\.\ 的原样） */
    bool unc = (s[0] == '\\' || s[0] == '/') && (s[1] == '\\' || s[1] == '/') && s[2] != '?' && s[2] != '.';
    if (!((force || n > 240) && (drive || unc))) return w;
    /* \\?\ 关闭了系统的路径规范化：先用 GetFullPathNameW 处理 . 与 .. 段、'/'、连续分隔符，再加前缀 */
    DWORD fl = GetFullPathNameW(w, 0, NULL, NULL);
    wchar_t *full = fl ? malloc(((size_t)fl + 8) * sizeof *full) : NULL;
    if (!full) return w; /* 退回不加前缀：短路径照常可用 */
    DWORD got = GetFullPathNameW(w, fl, full + 8, NULL);
    if (got == 0 || got >= fl) {
        free(full);
        return w;
    }
    free(w);
    wchar_t *body = full + 8;
    /* 结尾的分隔符去掉（根目录 X:\ 除外）：带前缀后系统不再折叠，拼出的 …\\* 会让 FindFirstFileW 报无效名称 */
    while (got > 3 && body[got - 1] == L'\\') body[--got] = 0;
    if (body[0] == L'\\' && body[1] == L'\\') {
        /* UNC：\\server\share → \\?\UNC\server\share（"\\?\UNC" 7 个字符 + 去掉开头一个分隔符的原路径） */
        memmove(full + 7, body + 1, (size_t)got * sizeof *full);
        memcpy(full, L"\\\\?\\UNC", 7 * sizeof *full);
    } else {
        memmove(full + 4, body, ((size_t)got + 1) * sizeof *full);
        memcpy(full, L"\\\\?\\", 4 * sizeof *full);
    }
    return full;
}

static wchar_t *wpath(const char *s) { return wpath_ex(s, false); }

int cc_file_open(const char *path, cc_file **out) {
    *out = NULL;
    wchar_t *w = wpath(path);
    if (!w) return CC_ERR_INVALID;
    HANDLE h = CreateFileW(w, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) return CC_ERR_IO;
    cc_file *f = malloc(sizeof *f);
    if (!f) {
        CloseHandle(h);
        return CC_ERR_NOMEM;
    }
    f->h = h;
    *out = f;
    return 0;
}

int cc_file_open_read(const char *path, cc_file **out) {
    *out = NULL;
    wchar_t *w = wpath(path);
    /* 路径本身能转成 UTF-16 却没拿到结果，只可能是分配失败：报 NOMEM，读者（如记住账号）据此不把文件当作不存在 */
    if (!w) return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0) > 0 ? CC_ERR_NOMEM : CC_ERR_INVALID;
    /* 只读、允许别人同时读写删：能读到正被写的文件与带只读属性的文件 */
    HANDLE h = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) return CC_ERR_IO;
    cc_file *f = malloc(sizeof *f);
    if (!f) {
        CloseHandle(h);
        return CC_ERR_NOMEM;
    }
    f->h = h;
    *out = f;
    return 0;
}

int cc_file_lock(const char *path, cc_file **out) {
    *out = NULL;
    wchar_t *w = wpath(path);
    if (!w) return CC_ERR_INVALID;
    HANDLE h = CreateFileW(w, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_SHARING_VIOLATION ? CC_ERR_BUSY : CC_ERR_IO;
    cc_file *f = malloc(sizeof *f);
    if (!f) {
        CloseHandle(h);
        return CC_ERR_NOMEM;
    }
    f->h = h;
    *out = f;
    return 0;
}

int cc_path_sync_parent(const char *path) {
    (void)path; /* NTFS 的目录项随元数据日志落盘，不需要单独同步 */
    return 0;
}

void cc_file_close(cc_file *f) {
    if (!f) return;
    CloseHandle(f->h);
    free(f);
}

int cc_file_size(cc_file *f, uint64_t *size) {
    LARGE_INTEGER li;
    if (!GetFileSizeEx(f->h, &li)) return CC_ERR_IO;
    *size = (uint64_t)li.QuadPart;
    return 0;
}

int cc_file_read_at(cc_file *f, uint64_t off, void *buf, size_t n) {
    if (fault(0)) return CC_ERR_IO;
    uint8_t *p = (uint8_t *)buf;
    while (n > 0) {
        DWORD chunk = n > 0x40000000 ? 0x40000000 : (DWORD)n, got = 0;
        OVERLAPPED ov;
        memset(&ov, 0, sizeof ov);
        ov.Offset = (DWORD)off;
        ov.OffsetHigh = (DWORD)(off >> 32);
        if (!ReadFile(f->h, p, chunk, &got, &ov) || got == 0) return CC_ERR_IO;
        p += got;
        off += got;
        n -= got;
    }
    return 0;
}

int cc_file_write_at(cc_file *f, uint64_t off, const void *buf, size_t n) {
    if (fault(1)) return CC_ERR_IO;
    const uint8_t *p = (const uint8_t *)buf;
    while (n > 0) {
        DWORD chunk = n > 0x40000000 ? 0x40000000 : (DWORD)n, put = 0;
        OVERLAPPED ov;
        memset(&ov, 0, sizeof ov);
        ov.Offset = (DWORD)off;
        ov.OffsetHigh = (DWORD)(off >> 32);
        if (!WriteFile(f->h, p, chunk, &put, &ov) || put == 0) return CC_ERR_IO;
        p += put;
        off += put;
        n -= put;
    }
    return 0;
}

int cc_file_truncate(cc_file *f, uint64_t size) {
    if (fault(2)) return CC_ERR_IO;
    FILE_END_OF_FILE_INFO info;
    info.EndOfFile.QuadPart = (LONGLONG)size;
    return SetFileInformationByHandle(f->h, FileEndOfFileInfo, &info, sizeof info) ? 0 : CC_ERR_IO;
}

int cc_file_sync(cc_file *f) { return FlushFileBuffers(f->h) ? 0 : CC_ERR_IO; }

int cc_path_replace(const char *from, const char *to) {
    wchar_t *a = wpath(from), *b = wpath(to);
    int rc = a && b ? (MoveFileExW(a, b, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ? 0 : CC_ERR_IO) : CC_ERR_INVALID;
    free(a);
    free(b);
    return rc;
}

int cc_path_rename_noreplace(const char *from, const char *to) {
    wchar_t *a = wpath(from), *b = wpath(to);
    int rc = CC_ERR_INVALID;
    if (a && b) {
        if (MoveFileExW(a, b, MOVEFILE_WRITE_THROUGH)) rc = 0;
        else {
            DWORD e = GetLastError();
            /* 目标正被删除（删除挂起）时回 ACCESS_DENIED：目标名还占着，按已存在处理（换序号） */
            bool taken = e == ERROR_ALREADY_EXISTS || e == ERROR_FILE_EXISTS ||
                         (e == ERROR_ACCESS_DENIED && GetFileAttributesW(b) != INVALID_FILE_ATTRIBUTES);
            rc = taken ? CC_ERR_BUSY : CC_ERR_IO;
        }
    }
    free(a);
    free(b);
    return rc;
}

int cc_path_stat(const char *path, uint64_t *size, int64_t *mtime_ns) {
    wchar_t *w = wpath(path);
    if (!w) return CC_ERR_INVALID;
    WIN32_FILE_ATTRIBUTE_DATA fa;
    BOOL ok = GetFileAttributesExW(w, GetFileExInfoStandard, &fa);
    free(w);
    if (!ok || (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return CC_ERR_IO;
    if (size) *size = ((uint64_t)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
    if (mtime_ns) {
        uint64_t t = ((uint64_t)fa.ftLastWriteTime.dwHighDateTime << 32) | fa.ftLastWriteTime.dwLowDateTime;
        *mtime_ns = ((int64_t)t - 116444736000000000LL) * 100; /* 1601 → 1970，100 ns 单位 */
    }
    return 0;
}

int cc_path_remove(const char *path) {
    wchar_t *w = wpath(path);
    if (!w) return CC_ERR_INVALID;
    int rc = 0;
    if (!DeleteFileW(w)) {
        DWORD e = GetLastError();
        if (e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND) rc = CC_ERR_IO;
    }
    free(w);
    return rc;
}

bool cc_path_exists(const char *path) {
    wchar_t *w = wpath(path);
    if (!w) return false;
    DWORD a = GetFileAttributesW(w);
    free(w);
    return a != INVALID_FILE_ATTRIBUTES;
}

int cc_path_probe(const char *path) {
    wchar_t *w = wpath(path);
    if (!w) return -1;
    DWORD a = GetFileAttributesW(w);
    DWORD e = a == INVALID_FILE_ATTRIBUTES ? GetLastError() : 0;
    free(w);
    if (a != INVALID_FILE_ATTRIBUTES) return 1;
    return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND ? 0 : -1;
}

static int mkdir_one(const char *path) {
    wchar_t *w = wpath(path);
    if (!w) return CC_ERR_INVALID;
    int rc = 0;
    if (!CreateDirectoryW(w, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) rc = CC_ERR_IO;
    free(w);
    return rc;
}

static int remove_tree_w(const wchar_t *dir) {
    size_t dl = wcslen(dir);
    wchar_t *pat = malloc((dl + 3) * sizeof *pat);
    if (!pat) return CC_ERR_NOMEM;
    memcpy(pat, dir, dl * sizeof *pat);
    memcpy(pat + dl, L"\\*", 3 * sizeof *pat);
    WIN32_FIND_DATAW fd;
    HANDLE fh = FindFirstFileW(pat, &fd);
    free(pat);
    int rc = 0;
    if (fh != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            size_t nl = wcslen(fd.cFileName);
            wchar_t *child = malloc((dl + nl + 2) * sizeof *child);
            if (!child) {
                rc = CC_ERR_NOMEM;
                break;
            }
            memcpy(child, dir, dl * sizeof *child);
            child[dl] = L'\\';
            memcpy(child + dl + 1, fd.cFileName, (nl + 1) * sizeof *child);
            /* 目录联接/符号链接只删链接本身，不进入 */
            bool is_dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_READONLY)
                SetFileAttributesW(child, fd.dwFileAttributes & ~(DWORD)FILE_ATTRIBUTE_READONLY);
            int r;
            if (is_dir) r = remove_tree_w(child);
            else if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) r = RemoveDirectoryW(child) ? 0 : CC_ERR_IO;
            else r = DeleteFileW(child) ? 0 : CC_ERR_IO;
            free(child);
            if (r != 0) rc = r;
        } while (FindNextFileW(fh, &fd));
        FindClose(fh);
    } else {
        DWORD e = GetLastError();
        if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) return 0;
    }
    if (rc == 0 && !RemoveDirectoryW(dir)) {
        DWORD e = GetLastError();
        if (e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND) rc = CC_ERR_IO;
    }
    return rc;
}

bool cc_path_is_link(const char *path) {
    wchar_t *w = wpath(path);
    if (!w) return false;
    DWORD a = GetFileAttributesW(w);
    free(w);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT);
}

int cc_path_remove_tree(const char *path) {
    /* 绝对路径总是加 \\?\ 前缀：下面拼出的子路径可能比顶层长得多，超过 MAX_PATH */
    wchar_t *w = wpath_ex(path, true);
    if (!w) return CC_ERR_INVALID;
    int rc;
    DWORD a = GetFileAttributesW(w);
    if (a == INVALID_FILE_ATTRIBUTES) {
        DWORD e = GetLastError();
        rc = e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND ? 0 : CC_ERR_IO;
    } else if (a & FILE_ATTRIBUTE_REPARSE_POINT) {
        /* 顶层本身是目录联接或符号链接：只删链接，不进入目标 */
        rc = ((a & FILE_ATTRIBUTE_DIRECTORY) ? RemoveDirectoryW(w) : DeleteFileW(w)) ? 0 : CC_ERR_IO;
    } else if (!(a & FILE_ATTRIBUTE_DIRECTORY)) {
        if (a & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(w, a & ~(DWORD)FILE_ATTRIBUTE_READONLY);
        rc = DeleteFileW(w) ? 0 : CC_ERR_IO;
    } else {
        rc = remove_tree_w(w);
    }
    free(w);
    return rc;
}

int cc_dir_list(const char *path, cc_dir_fn fn, void *user) {
    size_t pl = strlen(path);
    char *pat = malloc(pl + 3);
    if (!pat) return CC_ERR_NOMEM;
    memcpy(pat, path, pl);
    memcpy(pat + pl, "\\*", 3);
    wchar_t *w = wpath(pat);
    free(pat);
    if (!w) return CC_ERR_INVALID;
    WIN32_FIND_DATAW fd;
    HANDLE fh = FindFirstFileW(w, &fd);
    free(w);
    if (fh == INVALID_HANDLE_VALUE) return CC_ERR_IO;
    int rc = 0;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        char name[MAX_PATH * 3 + 1];
        if (WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, name, (int)sizeof name, NULL, NULL) <= 0) continue;
        uint64_t size = (uint64_t)fd.nFileSizeHigh << 32 | fd.nFileSizeLow;
        rc = fn(user, name, size, (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0);
    } while (rc == 0 && FindNextFileW(fh, &fd));
    FindClose(fh);
    return rc;
}

/* ================================================================ POSIX */
#else

struct cc_file {
    int fd;
};

int cc_file_open(const char *path, cc_file **out) {
    *out = NULL;
    int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) return CC_ERR_IO;
    cc_file *f = malloc(sizeof *f);
    if (!f) {
        close(fd);
        return CC_ERR_NOMEM;
    }
    f->fd = fd;
    *out = f;
    return 0;
}

int cc_file_open_read(const char *path, cc_file **out) {
    *out = NULL;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return CC_ERR_IO;
    cc_file *f = malloc(sizeof *f);
    if (!f) {
        close(fd);
        return CC_ERR_NOMEM;
    }
    f->fd = fd;
    *out = f;
    return 0;
}

int cc_file_lock(const char *path, cc_file **out) {
    *out = NULL;
    int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) return CC_ERR_IO;
    /* flock 按打开的文件描述锁：同一进程第二次加锁也会失败，关闭别的 fd 也不会误放锁
     * （fcntl 记录锁按进程计，两点都不满足）。fork 出的子进程继承同一把锁，直到它退出或 exec（O_CLOEXEC） */
    int r = flock(fd, LOCK_EX | LOCK_NB);
    bool busy = r != 0 && errno == EWOULDBLOCK;
    if (r != 0) {
        close(fd);
        return busy ? CC_ERR_BUSY : CC_ERR_IO;
    }
    cc_file *f = malloc(sizeof *f);
    if (!f) {
        close(fd);
        return CC_ERR_NOMEM;
    }
    f->fd = fd;
    *out = f;
    return 0;
}

void cc_file_close(cc_file *f) {
    if (!f) return;
    close(f->fd);
    free(f);
}

int cc_file_size(cc_file *f, uint64_t *size) {
    struct stat st;
    if (fstat(f->fd, &st) != 0) return CC_ERR_IO;
    *size = (uint64_t)st.st_size;
    return 0;
}

int cc_file_read_at(cc_file *f, uint64_t off, void *buf, size_t n) {
    if (fault(0)) return CC_ERR_IO;
    uint8_t *p = (uint8_t *)buf;
    while (n > 0) {
        ssize_t r = pread(f->fd, p, n, (off_t)off);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return CC_ERR_IO;
        p += r;
        off += (uint64_t)r;
        n -= (size_t)r;
    }
    return 0;
}

int cc_file_write_at(cc_file *f, uint64_t off, const void *buf, size_t n) {
    if (fault(1)) return CC_ERR_IO;
    const uint8_t *p = (const uint8_t *)buf;
    while (n > 0) {
        ssize_t r = pwrite(f->fd, p, n, (off_t)off);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return CC_ERR_IO;
        p += r;
        off += (uint64_t)r;
        n -= (size_t)r;
    }
    return 0;
}

int cc_file_truncate(cc_file *f, uint64_t size) {
    if (fault(2)) return CC_ERR_IO;
    return ftruncate(f->fd, (off_t)size) == 0 ? 0 : CC_ERR_IO;
}

int cc_file_sync(cc_file *f) {
#ifdef __APPLE__
    /* macOS 的 fsync 只交给磁盘、不要求落到盘片，断电仍可能丢失或乱序；F_FULLFSYNC 才保证（不支持时退回 fsync） */
    if (fcntl(f->fd, F_FULLFSYNC) == 0) return 0;
#endif
    return fsync(f->fd) == 0 ? 0 : CC_ERR_IO;
}

int cc_path_sync_parent(const char *path) {
    const char *slash = strrchr(path, '/');
    size_t n = slash ? (size_t)(slash - path) : 0;
    if (slash && n == 0) n = 1;
    char *dir = malloc(n + 2);
    if (!dir) return CC_ERR_NOMEM;
    if (!slash) {
        dir[0] = '.';
        dir[1] = 0;
    } else {
        memcpy(dir, path, n);
        dir[n] = 0;
    }
    int fd = open(dir, O_RDONLY | O_CLOEXEC);
    free(dir);
    if (fd < 0) return CC_ERR_IO;
    int rc = fsync(fd) == 0 ? 0 : CC_ERR_IO;
    close(fd);
    return rc;
}

int cc_path_replace(const char *from, const char *to) {
    if (rename(from, to) != 0) return CC_ERR_IO;
    return cc_path_sync_parent(to);
}

/* 卷不支持原子的不覆盖改名（exFAT / FAT / SMB 等）：先看目标在不在，再改名（非原子，窗口极小） */
static int rename_check_then_replace(const char *from, const char *to) {
    struct stat st;
    if (lstat(to, &st) == 0) return CC_ERR_BUSY;
    return cc_path_replace(from, to);
}

int cc_path_rename_noreplace(const char *from, const char *to) {
#ifdef __APPLE__
    if (renamex_np(from, to, RENAME_EXCL) != 0) {
        if (errno == EEXIST) return CC_ERR_BUSY;
        if (errno == ENOTSUP || errno == EINVAL) return rename_check_then_replace(from, to);
        return CC_ERR_IO;
    }
#else
    if (link(from, to) != 0) {
        if (errno == EEXIST) return CC_ERR_BUSY;
        /* 不支持硬链接的卷：EPERM（FAT）/ EOPNOTSUPP / ENOTSUP / EINVAL */
        if (errno == EPERM || errno == EOPNOTSUPP || errno == ENOTSUP || errno == EINVAL)
            return rename_check_then_replace(from, to);
        return CC_ERR_IO;
    }
    if (unlink(from) != 0) {
        unlink(to);
        return CC_ERR_IO;
    }
#endif
    cc_path_sync_parent(to);
    return 0;
}

int cc_path_stat(const char *path, uint64_t *size, int64_t *mtime_ns) {
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return CC_ERR_IO;
    if (size) *size = (uint64_t)st.st_size;
#ifdef __APPLE__
    if (mtime_ns) *mtime_ns = (int64_t)st.st_mtimespec.tv_sec * 1000000000LL + st.st_mtimespec.tv_nsec;
#else
    if (mtime_ns) *mtime_ns = (int64_t)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;
#endif
    return 0;
}

int cc_path_remove(const char *path) { return unlink(path) == 0 || errno == ENOENT ? 0 : CC_ERR_IO; }

bool cc_path_exists(const char *path) {
    struct stat st;
    return lstat(path, &st) == 0;
}

int cc_path_probe(const char *path) {
    struct stat st;
    if (stat(path, &st) == 0) return 1;
    return errno == ENOENT || errno == ENOTDIR ? 0 : -1; /* 悬空符号链接 stat 报 ENOENT：算不存在 */
}

static int mkdir_one(const char *path) { return mkdir(path, 0700) == 0 || errno == EEXIST ? 0 : CC_ERR_IO; }

bool cc_path_is_link(const char *path) {
    struct stat st;
    return lstat(path, &st) == 0 && S_ISLNK(st.st_mode);
}

int cc_path_remove_tree(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return errno == ENOENT ? 0 : CC_ERR_IO;
    if (!S_ISDIR(st.st_mode)) return unlink(path) == 0 ? 0 : CC_ERR_IO; /* 文件或符号链接本身 */
    DIR *d = opendir(path);
    if (!d) return CC_ERR_IO;
    int rc = 0;
    struct dirent *e;
    size_t pl = strlen(path);
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        size_t nl = strlen(e->d_name);
        char *child = malloc(pl + nl + 2);
        if (!child) {
            rc = CC_ERR_NOMEM;
            break;
        }
        memcpy(child, path, pl);
        child[pl] = '/';
        memcpy(child + pl + 1, e->d_name, nl + 1);
        int r = cc_path_remove_tree(child);
        free(child);
        if (r != 0) rc = r;
    }
    closedir(d);
    if (rc == 0 && rmdir(path) != 0) rc = CC_ERR_IO;
    return rc;
}

int cc_dir_list(const char *path, cc_dir_fn fn, void *user) {
    DIR *d = opendir(path);
    if (!d) return CC_ERR_IO;
    int rc = 0;
    struct dirent *e;
    size_t pl = strlen(path);
    while (rc == 0 && (e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        size_t nl = strlen(e->d_name);
        char *child = malloc(pl + nl + 2);
        if (!child) {
            rc = CC_ERR_NOMEM;
            break;
        }
        memcpy(child, path, pl);
        child[pl] = '/';
        memcpy(child + pl + 1, e->d_name, nl + 1);
        struct stat st;
        bool ok = lstat(child, &st) == 0;
        free(child);
        if (!ok) continue;
        rc = fn(user, e->d_name, (uint64_t)st.st_size, S_ISDIR(st.st_mode));
    }
    closedir(d);
    return rc;
}

#endif

/* ================================================================ 共用 */

int cc_path_mkdirs(const char *path) {
    size_t n = strlen(path);
    if (n == 0) return CC_ERR_INVALID;
    char *p = malloc(n + 1);
    if (!p) return CC_ERR_NOMEM;
    memcpy(p, path, n + 1);
    int rc = 0;
    for (size_t i = 1; i <= n && rc == 0; i++) {
        bool sep = p[i] == '/' || p[i] == '\\' || p[i] == 0;
        if (!sep) continue;
        /* 跳过 Windows 盘符根（"C:"）与开头的分隔符 */
        if (i == 2 && p[1] == ':') continue;
        char c = p[i];
        p[i] = 0;
        if (!cc_path_exists(p)) {
            rc = mkdir_one(p);
            if (rc == 0) cc_path_sync_parent(p); /* 新目录项落盘 */
        }
        p[i] = c;
    }
    free(p);
    return rc;
}

int cc_file_write_atomic(const char *path, const void *data, size_t n) {
    size_t pl = strlen(path);
    char *tmp = malloc(pl + 5);
    if (!tmp) return CC_ERR_NOMEM;
    memcpy(tmp, path, pl);
    memcpy(tmp + pl, ".tmp", 5);
    cc_path_remove(tmp);
    cc_file *f = NULL;
    int rc = cc_file_open(tmp, &f);
    if (rc == 0) {
        rc = cc_file_truncate(f, 0);
        if (rc == 0 && n) rc = cc_file_write_at(f, 0, data, n);
        if (rc == 0) rc = cc_file_sync(f);
        cc_file_close(f);
        if (rc == 0) rc = cc_path_replace(tmp, path);
    }
    if (rc != 0) cc_path_remove(tmp);
    free(tmp);
    return rc;
}

int cc_file_read_all(const char *path, size_t max, char **data, size_t *n) {
    *data = NULL;
    *n = 0;
    if (!max) max = READ_ALL_DEFAULT_MAX;
    cc_file *f = NULL;
    int rc = cc_file_open_read(path, &f);
    if (rc != 0) return rc;
    uint64_t size = 0;
    rc = cc_file_size(f, &size);
    if (rc == 0 && size > max) rc = CC_ERR_TOO_BIG;
    char *buf = NULL;
    if (rc == 0) {
        buf = malloc((size_t)size + 1);
        if (!buf) rc = CC_ERR_NOMEM;
    }
    if (rc == 0 && size) rc = cc_file_read_at(f, 0, buf, (size_t)size);
    cc_file_close(f);
    if (rc != 0) {
        free(buf);
        return rc;
    }
    buf[size] = 0;
    *data = buf;
    *n = (size_t)size;
    return 0;
}

/* ================================================================ 仅当前用户可读写的原子写（022 T075） */
#include "crypto.h"
#ifdef _WIN32
#define FILEIO_SEP "\\"
#else
#define FILEIO_SEP "/"
#include <time.h>
#endif
#ifdef _WIN32
#include <aclapi.h>

/* 当前用户 SID 的安全描述符：DACL 只有一条“当前用户完全控制”，并禁止继承父目录的权限 */
typedef struct {
    SECURITY_DESCRIPTOR sd;
    PACL acl;
    TOKEN_USER *user;
} private_sec;

static void private_sec_free(private_sec *p) {
    free(p->acl);
    free(p->user);
    p->acl = NULL;
    p->user = NULL;
}

static bool private_sec_init(private_sec *p) {
    memset(p, 0, sizeof *p);
    HANDLE tok = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return false;
    DWORD need = 0;
    GetTokenInformation(tok, TokenUser, NULL, 0, &need);
    p->user = need ? malloc(need) : NULL;
    bool ok = p->user && GetTokenInformation(tok, TokenUser, p->user, need, &need);
    CloseHandle(tok);
    if (ok) {
        PSID sid = p->user->User.Sid;
        DWORD acl_size = (DWORD)(sizeof(ACL) + sizeof(ACCESS_ALLOWED_ACE) - sizeof(DWORD) + GetLengthSid(sid));
        p->acl = malloc(acl_size);
        ok = p->acl && InitializeAcl(p->acl, acl_size, ACL_REVISION) &&
             AddAccessAllowedAce(p->acl, ACL_REVISION, FILE_ALL_ACCESS, sid) &&
             InitializeSecurityDescriptor(&p->sd, SECURITY_DESCRIPTOR_REVISION) &&
             SetSecurityDescriptorDacl(&p->sd, TRUE, p->acl, FALSE) &&
             SetSecurityDescriptorControl(&p->sd, SE_DACL_PROTECTED, SE_DACL_PROTECTED);
    }
    if (!ok) private_sec_free(p);
    return ok;
}

/* 新建文件（已存在则失败），创建时即带上述安全描述符：写入内容前就只有当前用户能打开 */
static int open_private_new(const char *path, cc_file **out) {
    *out = NULL;
    private_sec ps;
    if (!private_sec_init(&ps)) return CC_ERR_IO;
    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof sa;
    sa.lpSecurityDescriptor = &ps.sd;
    sa.bInheritHandle = FALSE;
    wchar_t *w = wpath(path);
    HANDLE h = w ? CreateFileW(w, GENERIC_READ | GENERIC_WRITE, 0, &sa, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL)
                 : INVALID_HANDLE_VALUE;
    free(w);
    private_sec_free(&ps);
    if (h == INVALID_HANDLE_VALUE) return CC_ERR_IO;
    cc_file *f = malloc(sizeof *f);
    if (!f) {
        CloseHandle(h);
        return CC_ERR_NOMEM;
    }
    f->h = h;
    *out = f;
    return 0;
}

/* 文件最后修改距今的秒数；不是普通文件或取不到返回 -1 */
static long long file_age_s(const char *path) {
    wchar_t *w = wpath(path);
    WIN32_FILE_ATTRIBUTE_DATA fa;
    BOOL ok = w && GetFileAttributesExW(w, GetFileExInfoStandard, &fa);
    free(w);
    if (!ok || (fa.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) return -1;
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    uint64_t a = (uint64_t)fa.ftLastWriteTime.dwHighDateTime << 32 | fa.ftLastWriteTime.dwLowDateTime;
    uint64_t b = (uint64_t)now.dwHighDateTime << 32 | now.dwLowDateTime;
    return b > a ? (long long)((b - a) / 10000000u) : 0;
}

static unsigned long self_pid(void) { return (unsigned long)GetCurrentProcessId(); }

/* 多个写者同时替换同一目标时 MoveFileExW 可能短暂报拒绝访问或共享冲突：只在 MoveFileExW 失败、且紧接着取到的
 * 错误码是这两种时重试，总时长上限约 250 ms（按 GetTickCount64 计，不按次数：Sleep 精度约 15.6 ms，按次数算的
 * 上限会被放大到秒级）；其他错误立即返回。真实的拒绝访问（目标是目录、ACL 拒绝）也会在约 250 ms 后才返回 IO 错误 */
static int replace_retry(const char *from, const char *to) {
    wchar_t *a = wpath(from), *b = wpath(to);
    int rc = CC_ERR_INVALID;
    ULONGLONG t0 = GetTickCount64();
    while (a && b) {
        if (MoveFileExW(a, b, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            rc = 0;
            break;
        }
        DWORD e = GetLastError();
        rc = CC_ERR_IO;
        if ((e != ERROR_ACCESS_DENIED && e != ERROR_SHARING_VIOLATION) || GetTickCount64() - t0 >= 250) break;
        Sleep(5);
    }
    free(a);
    free(b);
    return rc;
}

#else

static int open_private_new(const char *path, cc_file **out) {
    *out = NULL;
    int fd = open(path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return CC_ERR_IO;
    /* umask 只会去掉位、不会加；仍显式设成 0600，与 Swift 版一致 */
    if (fchmod(fd, 0600) != 0) {
        close(fd);
        unlink(path);
        return CC_ERR_IO;
    }
    cc_file *f = malloc(sizeof *f);
    if (!f) {
        close(fd);
        unlink(path);
        return CC_ERR_NOMEM;
    }
    f->fd = fd;
    *out = f;
    return 0;
}

static long long file_age_s(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0 || !S_ISREG(st.st_mode)) return -1;
    time_t now = time(NULL);
    return now > st.st_mtime ? (long long)(now - st.st_mtime) : 0;
}

static unsigned long self_pid(void) { return (unsigned long)getpid(); }

static int replace_retry(const char *from, const char *to) { return cc_path_replace(from, to); }

#endif

/* 遗留临时文件的清理（见 fileio.h cc_file_private_sweep）。
 * 名字匹配：精确的 "<目标文件名>.tmp"（初版留下的，现在的写入不再用这个名字，直接删），或
 * "<目标文件名>.tmp-<十进制 pid>-<16 位小写十六进制>" 且超过 CC_PRIVATE_TMP_STALE_S 秒没修改。
 * 时间边界：按文件修改时间与当前墙钟之差判断。墙钟往回拨时差值变小（变成负数按 0 算），只会少删；
 * 墙钟往前跳、或别的写者进程在写临时文件与改名之间被挂起超过阈值（休眠、调试器暂停），它的临时文件可能被删，
 * 那次改名随之失败、返回 CC_ERR_IO，目标文件不受影响，下次写入重来。 */
typedef struct {
    const char *dir;
    const char *name; /* 目标文件名 */
    size_t nlen;
    char **hits; /* 要删的完整路径：枚举完再删（边枚举边删，APFS 上 readdir 会跳过条目） */
    size_t nhits, cap;
} tmp_sweep;

static bool is_tmp_suffix(const char *s) {
    /* "<pid>-<16 hex>" */
    size_t d = 0;
    while (s[d] >= '0' && s[d] <= '9') d++;
    if (d == 0 || d > 10 || s[d] != '-') return false;
    const char *h = s + d + 1;
    for (int i = 0; i < 16; i++)
        if (!((h[i] >= '0' && h[i] <= '9') || (h[i] >= 'a' && h[i] <= 'f'))) return false;
    return h[16] == 0;
}

static int sweep_one(void *user, const char *name, uint64_t size, bool is_dir) {
    (void)size;
    tmp_sweep *t = user;
    if (is_dir || strncmp(name, t->name, t->nlen) != 0 || strncmp(name + t->nlen, ".tmp", 4) != 0) return 0;
    const char *rest = name + t->nlen + 4;
    bool legacy = rest[0] == 0;
    if (!legacy && !(rest[0] == '-' && is_tmp_suffix(rest + 1))) return 0;
    size_t n = strlen(t->dir) + strlen(name) + 2;
    char *p = malloc(n);
    if (!p) return 0;
    snprintf(p, n, "%s%s%s", t->dir, FILEIO_SEP, name);
    long long age = file_age_s(p);
    if (age >= 0 && (legacy || age >= CC_PRIVATE_TMP_STALE_S)) {
        if (t->nhits == t->cap) {
            size_t nc = t->cap ? t->cap * 2 : 8;
            char **nh = realloc(t->hits, nc * sizeof *nh);
            if (!nh) {
                free(p);
                return 0;
            }
            t->hits = nh;
            t->cap = nc;
        }
        t->hits[t->nhits++] = p;
        return 0;
    }
    free(p);
    return 0;
}

void cc_file_private_sweep(const char *path) {
    const char *slash = strrchr(path, '/');
#ifdef _WIN32
    const char *bs = strrchr(path, '\\');
    if (bs && (!slash || bs > slash)) slash = bs;
#endif
    if (!slash || !slash[1]) return;
    size_t dl = (size_t)(slash - path);
    char *dir = malloc(dl + 1);
    if (dir) {
        memcpy(dir, path, dl);
        dir[dl] = 0;
        tmp_sweep t = { dir, slash + 1, strlen(slash + 1), NULL, 0, 0 };
        cc_dir_list(dl ? dir : FILEIO_SEP, sweep_one, &t);
        for (size_t i = 0; i < t.nhits; i++) {
            cc_path_remove(t.hits[i]);
            free(t.hits[i]);
        }
        free(t.hits);
    }
    free(dir);
}

int cc_file_write_atomic_private(const char *path, const void *data, size_t n) {
    /* 临时文件名带进程号与随机后缀：同一目录里多个写者（线程或进程）互不干扰，也不删别人的临时文件 */
    uint8_t rnd[8];
    if (cc_random_bytes(rnd, sizeof rnd) != 0) return CC_ERR_IO;
    char hex[17];
    cc_hex_lower(rnd, sizeof rnd, hex);
    size_t cap = strlen(path) + 48;
    char *tmp = malloc(cap);
    if (!tmp) return CC_ERR_NOMEM;
    snprintf(tmp, cap, "%s.tmp-%lu-%s", path, self_pid(), hex);
    cc_file *f = NULL;
    int rc = open_private_new(tmp, &f); /* 独占新建，创建时即为 0600 / 仅当前用户 */
    if (rc == 0) {
        if (n) rc = cc_file_write_at(f, 0, data, n);
        if (rc == 0) rc = cc_file_sync(f);
        cc_file_close(f);
        /* 同卷改名保留临时文件的权限（POSIX 模式位、Windows 安全描述符），替换后无需再设 */
        if (rc == 0) rc = replace_retry(tmp, path);
        if (rc != 0) cc_path_remove(tmp);
    }
    free(tmp);
    return rc;
}
