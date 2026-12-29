/* 记住账号与记住密码（022 T075）。核心内部；公开接口见 chatly_core.h 的 cc_remembered_* / cc_remember_*。
 *
 * 格式对齐 desktop-macos RememberedPasswords.swift（018 FR-013，同 Flutter PlaintextPasswordProtector）：
 *   blob    = "plain1:" + base64(JSON {"c":context,"s":secret})，键按字典序、不转义 '/'，非 ASCII 原样输出，
 *             控制字符 \b \t \n \f \r 用短转义、其余 \u00xx（小写十六进制），与 Apple JSONSerialization 逐字节一致；
 *   context = "redcode-im/remembered-password/v1/<环境 ID>/<账号>"；
 *   环境 ID = API 地址的主机（IPv6 去掉方括号，大小写原样，%XX 解码后须为合法 UTF-8 且不含 NUL）+ 地址里写明的端口
 *             （":<十进制>"，去前导 0），同 Swift RedCodeEnvironment.localMemoryID（夹具 memory_ids 逐条对照）；
 *             空主机带端口为 ":<端口>"（同 Foundation），解析不了时为 "unknown"。已知差异：非 ASCII 主机 Foundation 转 punycode，
 *             这里原样保留 UTF-8；主机里 %00 Foundation 保留 NUL，这里为 "unknown"。
 * 这不是加密（用户 2026-11-05 接受的取舍，桌面端严禁钥匙串）；保护靠文件权限：
 *   macOS/POSIX 0600，Windows 受保护 DACL 只有当前用户（见 fileio.h cc_file_write_atomic_private）。
 *
 * 文件（都在 data_dir 下，按环境隔离，环境 ID 中 ASCII 字母数字 . - 以外的每个字节换成 _；Swift 按字符判断且保留
 * Unicode 字母数字，所以非 ASCII 环境 ID 的文件名与 Swift 版不同，ASCII 时相同）：
 *   remembered-passwords-<ID>.json：{"environment_id","passwords":{账号:blob},"remember_password":bool|null,"version":1}
 *                                   （同 Swift Payload；C 写出的不要求与 Swift 逐字节相同，但互相能读）
 *   remembered-accounts-<ID>.json ：{"accounts":[{"avatar_url","display_name","last_login_at"(毫秒),"username"}],
 *                                    "environment_id","version":1}，按最近登录倒序最多 10 个，没有任何密码字段。
 * 账号规范化后作键与 context：cc_auth_normalize_account（与 C 登录同一函数）去首尾 Unicode 空白（cc_utf8_trim_space，
 *   同 Swift .whitespacesAndNewlines，夹具 account_cases 对照）并把 ASCII 字母转小写（Swift 不转，是有意偏离）。
 * 上限：历史 10 个，挤出的账号连同其密码删除；密码最多 64 个，满了淘汰最早加入且不在历史里的一项；
 *   加载时超过 64 个（只有手改或别的版本写的文件）先收历史里的账号、再按文件顺序，其余丢弃并记日志；
 *   加载时历史超过 10 个，截掉的最旧账号连同其密码删除，并在打开时写回。密码文件按加入顺序写（不排序），
 *   所以“淘汰最早加入的”跨重启成立；Swift 把 passwords 读成字典，不依赖顺序。
 * 加载时内存不足（读文件、解析、复制条目、历史缓冲任一处）：内存里的集合可能残缺，本次打开之后的所有修改只改内存、
 *   不写盘并返回 CC_ERR_NOMEM，避免覆盖文件里完整的数据；日志分别记 reason=nomem 与 over limit。
 * 遗留临时文件只在打开时清理一次（cc_file_private_sweep）。
 * 读取：文件不存在、不是合法 JSON、版本或环境不符 → 当作什么都没记住（之后的写入覆盖它）；文件存在却读不了
 *   （权限、I/O、共享冲突）→ 与 Swift 不同，按加载失败处理：本次打开只改内存、写盘返回 CC_ERR_IO，防止空集合覆盖
 *   文件、另一份文件里留下孤立项；
 * 写盘失败后内存已是目标状态：两份文件各有“未写成”标记，重试同一操作或之后任一写账号操作会先补写；写账号文件前
 *   必须先补写成密码文件，确保磁盘上不出现不在历史里的密码；
 *   单个密码 blob 前缀、base64、JSON 或 context 不对 → 读取时当作没有并从文件里删掉（同 Swift）。
 * 打开时读入内存，之后的查询只读内存；修改先改内存再在锁内同步原子写（含 fsync，macOS F_FULLFSYNC 可能几十毫秒，
 *   期间别的线程的查询会等锁），失败返回 CC_ERR_IO 或 CC_ERR_NOMEM，内存里已生效。
 * 清零边界：明文密码、编码前的 JSON、解码出的 JSON 与明文、读入的文件内容、写出的文件内容在释放前 volatile 清零；
 *   json.c 的解析区块里除明文字符串外的节点（含 blob 原文）、cj_writer 扩容时 realloc 留下的旧缓冲区、
 *   系统文件缓存不在清零范围（不改 json.c）。
 * 一个 data_dir 只给一个进程用。内部加锁，任意线程可调用。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "chatly_core.h"

#define CC_REMEMBER_PREFIX "plain1:"

typedef struct cc_remember cc_remember;

/* dir 为 NULL 或空串时只在内存里。api_base_url 决定环境 ID。内存不足返回 NULL。 */
cc_remember *cc_remember_open(const char *dir, const char *api_base_url);
void cc_remember_close(cc_remember *r);
const char *cc_remember_env_id(const cc_remember *r);
/* 两个文件的完整路径（只在内存时为 NULL），测试用 */
const char *cc_remember_passwords_path(const cc_remember *r);
const char *cc_remember_accounts_path(const cc_remember *r);

/* ---- 格式（纯函数） ---- */

/* 环境 ID（同 Swift localMemoryID）。out 至少 cap 字节；放不下时截断为 "unknown"。 */
void cc_remember_memory_id(const char *api_base_url, char *out, size_t cap);
/* context = "redcode-im/remembered-password/v1/<env>/<username>"（不做规范化）；malloc，内存不足 NULL。 */
char *cc_remember_context(const char *env_id, const char *username);
/* 编码；malloc，内存不足 NULL。 */
char *cc_remember_protect(const char *secret, const char *context);
/* 解码并校验 context：成功返回 0 并把明文（malloc，用完应清零再 free）放进 *out；
 * 前缀、base64、JSON、字段或 context 不对返回 CC_ERR_FORMAT；内存不足返回 CC_ERR_NOMEM（数据本身可能是好的）。 */
int cc_remember_unprotect_ex(const char *blob, const char *context, char **out);
/* 同上，失败一律 NULL。 */
char *cc_remember_unprotect(const char *blob, const char *context);
/* 严格标准 base64 解码（必须带 = 填充、长度为 4 的倍数、无空白）：成功 0，*out 为 malloc（末尾补 0）；
 * 格式不对 CC_ERR_FORMAT，内存不足 CC_ERR_NOMEM。 */
int cc_remember_base64_decode_ex(const char *s, size_t len, uint8_t **out, size_t *out_len);
uint8_t *cc_remember_base64_decode(const char *s, size_t len, size_t *out_len); /* 失败 NULL */
/* 测试用：本模块（不含 json.c）的分配再成功 n 次后一律失败；-1 关闭。非线程安全。 */
void cc_remember_test_alloc_fault(int n);

/* ---- 历史账号 ---- */

/* 按最近登录倒序复制到 out（最多 cap 个），返回总个数。 */
size_t cc_remember_accounts(cc_remember *r, cc_remembered_account *out, size_t cap);
/* 登录成功后记录；now_ms 为 Unix 毫秒（0 = 取当前时间）。同名账号更新时间与资料并移到最前；
 * 超过 10 个时挤掉最旧的一个并删除其密码。 */
int cc_remember_record(cc_remember *r, const char *account, const char *display_name, const char *avatar_url, int64_t now_ms);
/* 从历史删除，连同保存的密码。 */
int cc_remember_forget(cc_remember *r, const char *account);

/* ---- 记住密码 ---- */

int cc_remember_pref(cc_remember *r); /* -1 从未选择、0 否、1 是 */
int cc_remember_set_pref(cc_remember *r, bool on);
bool cc_remember_has_password(cc_remember *r, const char *account);
/* 读出密码到 out；没有、放不下、内存不足或已损坏返回 false，out 清空。只有确认损坏（CC_ERR_FORMAT）才删掉该条。 */
bool cc_remember_get_password(cc_remember *r, const char *account, char *out, size_t cap);
/* 参数不合法 CC_ERR_INVALID；内存不足 CC_ERR_NOMEM；落盘失败 CC_ERR_IO（内存里已生效）。 */
int cc_remember_save_password(cc_remember *r, const char *account, const char *password);
int cc_remember_clear_password(cc_remember *r, const char *account);
