/* 日志内部接口（022 T085）。公开接口（cc_log_open / cc_log / cc_log_export_zip）在 chatly_core.h。 */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <time.h>

/* 脱敏：返回 malloc 的新字符串（调用方 free），失败返回 NULL。规则（宁可多遮，不漏）：
 * - 键值对：JSON "key": …、表单/查询串 key=value、key: value、key => value、%22key%22%3A…、全角冒号，以及 user[password]=…
 *   这类方括号下标（含 %5B…%5D）。键名可以以字母、数字或 _ 开头，不分大小写、忽略 _ 与 -（超过 128 字节的词不当键名）：
 *   - 精确匹配：pwd、passphrase、token、apikey、otp、pin、sessionid、session、sessionkey、sign、signature、seed、
 *     mnemonic、各类验证码键、content、text、body、caption、plaintext、ciphertext、phone、mobile、tel、email 等；
 *   - 以 token、apikey 结尾；含 password、passwd、secret、privatekey、credential；
 *   - authorization、proxy-authorization、cookie、set-cookie：值到行尾；
 *   - code：只遮 4–8 位数字（状态码 code=401 保留）。
 *   值的范围：引号字符串（任意转义层级的 \"、'、%22）到配对的结束引号；{…}/[…] 整体；
 *   “key: value”（冒号后有空格）到行尾；其余不带引号的值到空白、& 或 %26 为止。
 * - "Bearer <令牌>"（令牌可带引号）；JWT 形态的令牌（eyJ… 三段）；URL 里 scheme://user:密码@host 的密码。
 * - 手机号："+" 开头的 7–15 位数字（可分组）；连写或分组（每组至少 2 位）去掉分隔后为 11 位 1[3-9]…、13 位 861[3-9]…、
 *   11 位 34[6-9]…，或分组写法的 9 位 [67]…；后面跟着别的数字时取最长的符合格式的前几组。
 *   不带 + 时紧挨 ':' 或 '/' 只认连写的 11/13 位。
 *   不动 IP、小数、其他长数字（消息 ID、大小、时间戳）。
 * 耗时与输入长度成线性（长串不会退化成平方级）。 */
char *cc_log_redact(const char *s);

/* 测试用：调整轮转参数（0 表示不改）与时钟（NULL 恢复系统时钟）。 */
void cc_log_set_limits(uint64_t file_max, int keep_days, uint64_t total_max);
void cc_log_set_clock(time_t (*now)(void));
