/* 日志：脱敏、按天轮转、诊断导出（见 chatly_core.h 与 log.h，022 T085）。 */
#if !defined(_WIN32) && !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "log.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chatly_core.h"
#include "fileio.h"
#include "thread.h"
#include "zipw.h"

#ifdef _WIN32
#define SEP "\\"
#else
#include <pthread.h>
#include <sys/time.h>
#define SEP "/"
#endif

/* ================================================================ 输出缓冲 */

typedef struct {
    char *b;
    size_t n, cap;
    bool fail;
} sbuf;

static void sb_put(sbuf *s, const char *p, size_t n) {
    if (s->fail) return;
    if (s->n + n + 1 > s->cap) {
        size_t nc = s->cap ? s->cap : 128;
        while (nc < s->n + n + 1) nc *= 2;
        char *q = realloc(s->b, nc);
        if (!q) {
            s->fail = true;
            return;
        }
        s->b = q;
        s->cap = nc;
    }
    if (n) memcpy(s->b + s->n, p, n);
    s->n += n;
    s->b[s->n] = 0;
}

static void sb_str(sbuf *s, const char *p) { sb_put(s, p, strlen(p)); }

/* ================================================================ 脱敏
 * 单遍扫描。识别顺序：Bearer 令牌 → JWT → 手机号 → “键 分隔符 值”（键名规范化后查表）→ 原样复制。
 * 键与值两侧的引号可以是 " ' 或任意层反斜杠转义的引号（\" \\\" …），也可以是 URL 编码的 %22；
 * 分隔符是 : 或 =（或 %3A、%3D），两侧允许空白。 */

static bool is_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static bool is_digit(char c) { return c >= '0' && c <= '9'; }
static bool is_alnum(char c) { return is_alpha(c) || is_digit(c); }
static bool is_hex(char c) { return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
static bool is_space(char c) { return c == ' ' || c == '\t'; }
/* 令牌字符（base64、base64url、常见不透明令牌）。注意 '\0' 不是：strchr 会匹配到结尾的 0 */
static bool tok_char(char c) { return c && (is_alnum(c) || strchr("._~+/=-", c) != NULL); }
static bool b64url(char c) { return is_alnum(c) || c == '_' || c == '-'; }
static bool word_char(char c) { return is_alnum(c) || c == '_'; }

/* %XX 编码 */
static bool pct(const char *p) { return p[0] == '%' && is_hex(p[1]) && is_hex(p[2]); }
static bool pct_is(const char *p, char hi, char lo) {
    return p[0] == '%' && p[1] == hi && (p[2] == lo || p[2] == (char)tolower((unsigned char)lo));
}

/* s 是否位于词首（前一个字符不属于词；前面是 %XX 也算词首） */
static bool word_start(const char *s, const char *start) {
    if (s == start) return true;
    if (s - start >= 3 && pct(s - 3)) return true;
    return !word_char(s[-1]);
}

static bool ci_word(const char *s, const char *w) {
    for (; *w; s++, w++)
        if (tolower((unsigned char)*s) != *w) return false;
    return true;
}

/* ---- 键名分类：小写、去掉 _ 与 - 后查表 ---- */

enum { KEY_NONE = 0, KEY_VALUE, KEY_LINE, KEY_CODE };

/* 键名最长认 KEY_SCAN_MAX 字节，更长的不当键（否则 a-a-a-… 这样的长串在每个词首都要从头扫一遍，是平方级） */
#define KEY_SCAN_MAX 128

static const char *k_exact[] = {
    "pwd", "passphrase", "token", "apikey", "logincode", "smscode", "verifycode", "verificationcode", "otp", "pin",
    "sessionid", "session", "sessionkey", "sign", "signature", "privkey", "seed", "mnemonic", "content", "text",
    "body", "caption", "plaintext", "ciphertext", "phone", "mobile", "phonenumber", "tel", "telephone", "email", NULL,
};
/* 以这些结尾的键也算（x-auth-token、access_token、x-api-key …） */
static const char *k_suffix[] = { "token", "apikey", NULL };
/* 含有这些的键都算（user_password、password2、password_hash、client_secret、secretKey、privateKey、credentials …） */
static const char *k_contains[] = { "password", "passwd", "secret", "privatekey", "credential", NULL };
/* 值一直到行尾（HTTP 头） */
static const char *k_line[] = { "authorization", "proxyauthorization", "cookie", "setcookie", NULL };

static int key_class(const char *k, size_t n) {
    /* 调用方保证 n ≤ KEY_SCAN_MAX + 1（更长的词不当键） */
    char b[KEY_SCAN_MAX + 2];
    size_t m = 0;
    for (size_t i = 0; i < n && m < sizeof b - 1; i++) {
        char c = k[i];
        if (c == '_' || c == '-') continue;
        b[m++] = (char)tolower((unsigned char)c);
    }
    b[m] = 0;
    if (m == 0) return KEY_NONE;
    for (int i = 0; k_line[i]; i++)
        if (strcmp(b, k_line[i]) == 0) return KEY_LINE;
    if (strcmp(b, "code") == 0) return KEY_CODE;
    for (int i = 0; k_exact[i]; i++)
        if (strcmp(b, k_exact[i]) == 0) return KEY_VALUE;
    for (int i = 0; k_suffix[i]; i++) {
        size_t sl = strlen(k_suffix[i]);
        if (m > sl && strcmp(b + m - sl, k_suffix[i]) == 0) return KEY_VALUE;
    }
    for (int i = 0; k_contains[i]; i++)
        if (strstr(b, k_contains[i])) return KEY_VALUE;
    return KEY_NONE;
}

/* ---- 引号 ---- */

typedef struct {
    char q;     /* '"'、'\'' 或 '%'（%22） */
    size_t bs;  /* 引号前的反斜杠个数（转义层级） */
    size_t len; /* 整个引号记号的长度 */
} quote;

static bool quote_at(const char *p, quote *out) {
    size_t b = 0;
    while (p[b] == '\\') b++;
    if (p[b] == '"' || p[b] == '\'') {
        out->q = p[b];
        out->bs = b;
        out->len = b + 1;
        return true;
    }
    if (!b && pct_is(p, '2', '2')) {
        out->q = '%';
        out->bs = 0;
        out->len = 3;
        return true;
    }
    return false;
}

/* 从 p 找与 open 配对的结束引号，返回其起点（找不到返回串尾）。
 * 第 n 层（引号前 n 个反斜杠）的值里，原本的引号会再被转义一层成为 2n+1 个反斜杠；
 * 按“反斜杠个数 ≡ n（模 2n+2）”判定结束，n=0 时就是普通 JSON 的“前面有偶数个反斜杠” */
static const char *quote_end(const char *p, const quote *open, size_t *close_len) {
    for (;;) {
        if (!*p) {
            *close_len = 0;
            return p;
        }
        if (open->q == '%') {
            if (pct_is(p, '2', '2')) {
                *close_len = 3;
                return p;
            }
            p++;
            continue;
        }
        if (*p == '\\' || *p == open->q) {
            size_t r = 0;
            while (p[r] == '\\') r++;
            if (p[r] == open->q && r % (2 * open->bs + 2) == open->bs) {
                *close_len = r + 1;
                return p;
            }
            p += r + (p[r] == open->q ? 1 : 0); /* 被转义的引号连同前面的反斜杠一起跳过 */
            continue;
        }
        p++;
    }
}

/* 平衡的 {…} / […]（忽略字符串里的括号）；不平衡时到串尾 */
static const char *balanced_end(const char *p) {
    int depth = 0;
    char in_str = 0; /* 所在字符串的引号（JSON 双引号，或 Python/JS 风格的单引号） */
    for (; *p; p++) {
        if (in_str) {
            if (*p == '\\' && p[1]) p++;
            else if (*p == in_str) in_str = 0;
            continue;
        }
        if (*p == '"' || *p == '\'') in_str = *p;
        else if (*p == '{' || *p == '[') depth++;
        else if (*p == '}' || *p == ']') {
            if (--depth == 0) return p + 1;
        }
    }
    return p;
}

static bool all_digits(const char *p, size_t n, size_t lo, size_t hi) {
    if (n < lo || n > hi) return false;
    for (size_t i = 0; i < n; i++)
        if (!is_digit(p[i])) return false;
    return true;
}

/* 键：s 在词首。返回消耗的字节数（已写到 o），0 表示不是敏感的键值对 */
/* 键名：字母数字下划线，'-' 后面是字母时也算（x-auth-token；"tel-138…" 不会把号码吞进键名） */

static const char *key_word_end(const char *e) {
    const char *s = e;
    while ((word_char(*e) || (*e == '-' && is_alpha(e[1]))) && e - s <= KEY_SCAN_MAX) e++;
    return e;
}

/* 方括号下标（user[password]、user%5Bpassword%5D、a[b][c]）：返回下标之后的位置，*cls 取各段里认出的敏感类别 */
static const char *key_subscripts(const char *e, int *cls) {
    for (;;) {
        size_t ol = *e == '[' ? 1 : pct_is(e, '5', 'B') ? 3 : 0;
        if (!ol) return e;
        const char *b = e + ol, *ke = key_word_end(b);
        if (ke - b > KEY_SCAN_MAX) return e;
        size_t cl = *ke == ']' ? 1 : pct_is(ke, '5', 'D') ? 3 : 0;
        if (!cl) return e;
        int c = key_class(b, (size_t)(ke - b));
        if (c != KEY_NONE) *cls = c;
        e = ke + cl;
    }
}

static size_t try_key(const char *s, sbuf *o) {
    const char *e = key_word_end(s);
    if (e - s > KEY_SCAN_MAX) return 0;
    int cls = key_class(s, (size_t)(e - s));
    e = key_subscripts(e, &cls);
    if (cls == KEY_NONE) return 0;
    const char *p = e;
    quote kq;
    bool json_key = quote_at(p, &kq);
    if (json_key) p += kq.len;
    while (is_space(*p)) p++;
    bool colon;
    if (*p == '=' && p[1] == '>') { /* PHP/Ruby 的 => */
        colon = false;
        p += 2;
    } else if (*p == ':' || *p == '=') {
        colon = *p == ':';
        p++;
    } else if (pct_is(p, '3', 'A') || pct_is(p, '3', 'D')) {
        colon = p[2] == 'A' || p[2] == 'a';
        p += 3;
    } else if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBC && (unsigned char)p[2] == 0x9A) {
        colon = true; /* 全角冒号 */
        p += 3;
    } else {
        return 0;
    }
    bool space_after = is_space(*p);
    while (is_space(*p)) p++;
    const char *v = p, *ve, *tail;
    quote vq;
    if (quote_at(v, &vq)) {
        size_t cl = 0;
        const char *b = v + vq.len;
        ve = quote_end(b, &vq, &cl);
        if (cls == KEY_CODE && !all_digits(b, (size_t)(ve - b), 4, 8)) return 0;
        sb_put(o, s, (size_t)(b - s));
        sb_put(o, "***", 3);
        sb_put(o, ve, cl);
        return (size_t)(ve + cl - s);
    }
    if (*v == '{' || *v == '[') {
        if (cls == KEY_CODE) return 0;
        tail = balanced_end(v);
        sb_put(o, s, (size_t)(v - s));
        sb_put(o, "***", 3);
        return (size_t)(tail - s);
    }
    ve = v;
    if (cls == KEY_CODE) {
        /* 验证码只认 4–8 位数字（code=401 之类的状态码照常保留） */
        while (is_digit(*ve)) ve++;
        if (!all_digits(v, (size_t)(ve - v), 4, 8) || word_char(*ve)) return 0;
    } else if (cls == KEY_LINE || (colon && space_after)) {
        /* HTTP 头或 “key: value” 写法：值一直到行尾 */
        while (*ve && *ve != '\n' && *ve != '\r') ve++;
    } else {
        /* 不带引号的值：到空白、& 或 %26 为止；值里的 ; , \ 和中间的引号都算值的一部分（宁可多遮）。
         * 键带引号（JSON）时值是数字、true 之类，另在 , } ] 处结束。
         * 引号后面紧跟 , } ] : 空白或串尾时，当作外层 JSON 字符串的结束（{"url":"…?token=abc","x":1}） */
        quote eq;
        while (*ve && !is_space(*ve) && *ve != '\r' && *ve != '\n' && *ve != '&' && !pct_is(ve, '2', '6') &&
               !(json_key && strchr(",}]", *ve))) {
            if (quote_at(ve, &eq)) {
                char nc = ve[eq.len];
                if (!nc || is_space(nc) || nc == '\r' || nc == '\n' || strchr(",}]:", nc)) break;
                ve += eq.len;
                continue;
            }
            if (*ve == '\\') { /* 整段反斜杠一次跳过（逐个调用 quote_at 会是平方级） */
                while (*ve == '\\') ve++;
                continue;
            }
            ve++;
        }
    }
    if (ve == v) return 0;
    sb_put(o, s, (size_t)(v - s));
    sb_put(o, "***", 3);
    return (size_t)(ve - s);
}

/* JWT：eyJ + 三段 base64url。
 * 失败时记下扫到的位置 *fail_until：从这之前的任何位置再开始也会在同一处失败（是同一段 base64url 的后缀），
 * 直接跳过，免得 eyJ-eyJ-… 这样的长串变成平方级 */
static size_t try_jwt(const char *s, sbuf *o, const char **fail_until) {
    if (strncmp(s, "eyJ", 3) != 0 || s < *fail_until) return 0;
    const char *p = s;
    for (int seg = 0; seg < 3; seg++) {
        const char *b = p;
        while (b64url(*p)) p++;
        if ((p == b && seg < 2) || (seg < 2 && *p != '.')) {
            *fail_until = p;
            return 0;
        }
        if (seg < 2) p++;
    }
    sb_put(o, "***", 3);
    return (size_t)(p - s);
}

/* Bearer <令牌>（scheme 后可有多个空白） */
static size_t try_bearer(const char *s, sbuf *o) {
    if (!ci_word(s, "bearer") || !is_space(s[6])) return 0;
    const char *p = s + 6;
    while (is_space(*p)) p++;
    if ((*p == '"' || *p == '\'') && tok_char(p[1])) p++; /* Bearer "令牌" */
    if (!tok_char(*p)) return 0;
    const char *t = p;
    while (tok_char(*p)) p++;
    sb_put(o, s, (size_t)(t - s));
    sb_put(o, "***", 3);
    return (size_t)(p - s);
}

/* 去掉分隔后的数字是否像手机号：11 位 1[3-9]…（中国大陆）、13 位 861[3-9]…、11 位 34[6-9]…、
 * 9 位 [67]…（西班牙手机，只在分组写法里认，连写的 9 位数多是 ID 或大小） */
static bool phone_digits(const char *d, size_t n, bool grouped) {
    return (n == 11 && d[0] == '1' && d[1] >= '3' && d[1] <= '9') ||
           (n == 13 && strncmp(d, "861", 3) == 0 && d[3] >= '3' && d[3] <= '9') ||
           (n == 11 && strncmp(d, "34", 2) == 0 && d[2] >= '6' && d[2] <= '9') ||
           (grouped && n == 9 && (d[0] == '6' || d[0] == '7'));
}

/* 手机号。数字串前后不能紧挨字母数字，也不能是 IP、小数的一部分。
 * - "+" 开头：至少 7 位（分组可用一个空格或连字符隔开），最多取 15 位；
 * - 其余（连写，或 138 0013 8000、612 34 56 78、138-0013-8000 这样每组至少 2 位的分组）：去掉分隔后符合 phone_digits；
 * - 不带 + 时紧挨 ':' 或 '/'（时间、端口、路径段）只认连写的 11/13 位。
 * 前面是 %XX（%20、%2B 编码）时照常判断。 */
static size_t try_phone(const char *s, const char *start, sbuf *o) {
    bool edge = false; /* 紧挨 ':' 或 '/' */
    if (s > start && !(s - start >= 3 && pct(s - 3))) {
        char pc = s[-1];
        if (is_alnum(pc) || (pc == '.' && s - 1 > start && is_digit(s[-2]))) return 0;
        edge = pc == ':' || pc == '/';
    }
    bool plus = *s == '+';
    const char *p = s + plus;
    if (!is_digit(*p)) return 0;
    /* 收集分组（最多 15 位，E.164 上限；超出的组不算进来），再从最长的前缀往短里试：
     * 号码后面跟着别的数字（"13800138000 1 times"、"138… 2026-12-06"、"13800138000-2.jpg"）时仍能认出号码 */
    const char *ends[16];
    int cum[16], gmin[16], ng = 0, digits = 0;
    char d[16];
    for (;;) {
        const char *b = p;
        while (is_digit(*p)) p++;
        int g = (int)(p - b);
        if (digits + g > 15) {
            /* 超过 15 位：不带 + 的第一组是长 ID；带 + 且溢出的这一组本身至少 7 位，是号码后面紧跟分机号或流水号
             * （"+8613800138000123456"、"+86 13800138000999"），连同这一组整串遮掉。
             * 溢出的是短组（"+44 20 7946 0958 2024 12" 里的日期）时照旧从最长的前缀往短里试，后面的数字保留 */
            if (plus && (ng == 0 || g >= 7) && !is_alpha(*p) && !(*p == '.' && is_digit(p[1]))) {
                sb_put(o, "***", 3);
                return (size_t)(p - s);
            }
            break;
        }
        memcpy(d + digits, b, (size_t)g);
        digits += g;
        ends[ng] = p;
        cum[ng] = digits;
        gmin[ng] = ng && gmin[ng - 1] < g ? gmin[ng - 1] : g;
        ng++;
        if ((*p == ' ' || *p == '-') && is_digit(p[1]) && ng < 16) {
            p++;
            continue;
        }
        break;
    }
    for (int k = ng; k >= 1; k--) {
        const char *e = ends[k - 1];
        char nc = *e;
        if (is_alpha(nc) || (nc == '.' && is_digit(e[1]))) continue;
        bool ed = edge || nc == ':' || nc == '/';
        int dg = cum[k - 1];
        bool hit;
        if (plus) hit = dg >= 7;
        else if (ed) hit = k == 1 && (dg == 11 || dg == 13) && phone_digits(d, (size_t)dg, false);
        else hit = (k == 1 || gmin[k - 1] >= 2) && phone_digits(d, (size_t)dg, k > 1);
        if (hit) {
            sb_put(o, "***", 3);
            return (size_t)(e - s);
        }
    }
    return 0;
}

/* URL 里的用户名密码：scheme://user:password@host → user:***@；没有冒号（令牌放在用户名位置）→ ***@。
 * 密码里可能有未编码的 / ? # @：见到冒号后越过 / ? #（端口号 host:8080/ 除外）找 @，取最后一个 @（下一个 / ? # 之前）。
 * 已知边界（规则固有的歧义，选择不误伤正常 URL）：密码里 @ 之后又有 /（u:p@ss/word@host）只遮到第一个 @；
 * 冒号后全是数字再接 /（u:1234/pw@host）按端口处理、不遮；没有冒号的令牌里有 /（标准 base64）不遮。
 * 空白、引号、尖括号、反斜杠、换行结束扫描。扫到结束符仍没有 @ 时记下位置 *fail_until：
 * 从这之前的任何 :// 开始也会在同一处失败（中间没有 @），直接跳过，避免平方级。 */
static size_t try_userinfo(const char *s, sbuf *o, const char **fail_until) {
    if (strncmp(s, "://", 3) != 0 || s < *fail_until) return 0;
    if (s[3] == '[') return 0; /* IPv6 主机：userinfo 里不会有 '['，方括号里的冒号也不是密码分隔 */
    const char *b = s + 3, *q = b, *colon = NULL, *at = NULL;
    for (;; q++) {
        char c = *q;
        if (!c || is_space(c) || strchr("\"'<>\\\r\n", c)) {
            if (!at) *fail_until = q;
            break;
        }
        if (c == '@') {
            at = q;
            continue;
        }
        if (c == ':' && !colon && !at) colon = q;
        if (c == '/' || c == '?' || c == '#') {
            if (at || !colon) break;
            /* host:端口/…：冒号到这里全是数字（至少一位） */
            const char *d = colon + 1;
            while (d < q && is_digit(*d)) d++;
            if (d == q && q > colon + 1) break;
        }
    }
    if (!at) return 0;
    if (colon && colon < at) {
        sb_put(o, s, (size_t)(colon + 1 - s));
    } else {
        sb_put(o, s, 3);
    }
    sb_put(o, "***", 3);
    return (size_t)(at - s);
}

char *cc_log_redact(const char *s) {
    if (!s) return NULL;
    sbuf o = { 0 };
    sb_put(&o, "", 0);
    const char *start = s, *jwt_fail = s, *ui_fail = s;
    while (*s && !o.fail) {
        size_t used = 0;
        if (pct(s)) { /* %XX 整体复制，下一个字符仍算词首 */
            sb_put(&o, s, 3);
            s += 3;
            continue;
        }
        bool ws = word_start(s, start);
        if (ws && (*s == 'b' || *s == 'B')) used = try_bearer(s, &o);
        if (!used && ws && *s == 'e') used = try_jwt(s, &o, &jwt_fail);
        if (!used && (*s == '+' || is_digit(*s)) && (*s == '+' || ws)) used = try_phone(s, start, &o);
        if (!used && *s == ':') used = try_userinfo(s, &o, &ui_fail);
        if (!used && ws && (is_alpha(*s) || ((*s == '_' || is_digit(*s)) && word_char(s[1])))) used = try_key(s, &o);
        if (!used && ws && word_char(*s)) {
            /* 普通词整体复制（词内的数字不再单独判断） */
            const char *e = s;
            while (word_char(*e)) e++;
            sb_put(&o, s, (size_t)(e - s));
            used = (size_t)(e - s);
        }
        if (!used) {
            sb_put(&o, s, 1);
            used = 1;
        }
        s += used;
    }
    if (o.fail) {
        free(o.b);
        return NULL;
    }
    return o.b;
}

/* ================================================================ 状态 */

#define LOG_LINE_MAX (64 * 1024) /* 单条正文上限（脱敏、转义后），超出截断 */
#define LOG_PART_MAX 999999999
#define LOG_RETRY_S 10           /* 打开日志文件失败后，至少隔这么久再试 */

static struct {
    cc_mutex mu;
    char *dir;
    cc_file *lock; /* <dir>/.lock：一个日志目录同时只给一个进程写（各自按内存里的长度写，会互相覆盖） */
    cc_file *f;
    char day[9]; /* 当前文件所属日期 YYYYMMDD */
    int part;
    uint64_t size;
    time_t retry_at;
    uint64_t file_max, total_max;
    int keep_days;
    time_t (*now)(void);
} g = { .file_max = (uint64_t)10 << 20, .total_max = (uint64_t)200 << 20, .keep_days = 30 };

#ifdef _WIN32
static INIT_ONCE g_once = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK init_mu(PINIT_ONCE o, PVOID p, PVOID *c) {
    (void)o;
    (void)p;
    (void)c;
    cc_mutex_init(&g.mu);
    return TRUE;
}
static void ensure_init(void) { InitOnceExecuteOnce(&g_once, init_mu, NULL, NULL); }
#else
static pthread_once_t g_once = PTHREAD_ONCE_INIT;
static void init_mu(void) { cc_mutex_init(&g.mu); }
static void ensure_init(void) { pthread_once(&g_once, init_mu); }
#endif

/* 以下读 g.now，都须在持锁时调用 */
static time_t now_s(void) { return g.now ? g.now() : time(NULL); }

static void local_tm(time_t t, struct tm *tm) {
#ifdef _WIN32
    if (localtime_s(tm, &t) != 0) memset(tm, 0, sizeof *tm);
#else
    if (!localtime_r(&t, tm)) memset(tm, 0, sizeof *tm);
#endif
}

static void tm_day(const struct tm *tm, char out[9]) {
    snprintf(out, 9, "%04d%02d%02d", (tm->tm_year + 1900) % 10000, (tm->tm_mon + 1) % 100, tm->tm_mday % 100);
}

/* 今天往前 back 天的本地日期（按日历算，不受夏令时的 23/25 小时影响） */
static void day_back(time_t now, int back, char out[9]) {
    struct tm tm;
    local_tm(now, &tm);
    tm.tm_mday -= back;
    tm.tm_hour = 12;
    tm.tm_min = tm.tm_sec = 0;
    tm.tm_isdst = -1;
    time_t t = mktime(&tm);
    if (t == (time_t)-1) t = now - (time_t)back * 86400;
    local_tm(t, &tm);
    tm_day(&tm, out);
}

/* "chatly-YYYYMMDD.log" 或 "chatly-YYYYMMDD-N.log"；是则写 day 与 part */
static bool parse_name(const char *name, char day[9], int *part) {
    if (strncmp(name, "chatly-", 7) != 0) return false;
    const char *p = name + 7;
    for (int i = 0; i < 8; i++)
        if (!is_digit(p[i])) return false;
    memcpy(day, p, 8);
    day[8] = 0;
    p += 8;
    *part = 0;
    if (*p == '-') {
        p++;
        if (!is_digit(*p) || *p == '0') return false;
        long v = 0;
        while (is_digit(*p) && v <= LOG_PART_MAX) v = v * 10 + (*p++ - '0');
        if (v > LOG_PART_MAX) return false;
        *part = (int)v;
    }
    return strcmp(p, ".log") == 0;
}

static void file_name(const char *day, int part, char out[40]) {
    if (part) snprintf(out, 40, "chatly-%s-%d.log", day, part);
    else snprintf(out, 40, "chatly-%s.log", day);
}

static char *path_join(const char *dir, const char *name) {
    size_t a = strlen(dir), b = strlen(name);
    char *p = malloc(a + b + 2);
    if (!p) return NULL;
    memcpy(p, dir, a);
    memcpy(p + a, SEP, 1);
    memcpy(p + a + 1, name, b + 1);
    return p;
}

/* ---- 目录扫描 ---- */

typedef struct {
    char day[9];
    int part;
    uint64_t size;
    char name[40];
} logfile;

typedef struct {
    logfile *v;
    size_t n, cap;
    bool fail;
} loglist;

static int collect(void *user, const char *name, uint64_t size, bool is_dir) {
    loglist *l = (loglist *)user;
    logfile f;
    if (is_dir || strlen(name) >= sizeof f.name || !parse_name(name, f.day, &f.part)) return 0;
    if (l->n == l->cap) {
        size_t nc = l->cap ? l->cap * 2 : 32;
        logfile *nv = realloc(l->v, nc * sizeof *nv);
        if (!nv) {
            l->fail = true;
            return 0;
        }
        l->v = nv;
        l->cap = nc;
    }
    f.size = size;
    snprintf(f.name, sizeof f.name, "%s", name);
    l->v[l->n++] = f;
    return 0;
}

static int cmp_logfile(const void *a, const void *b) {
    const logfile *x = (const logfile *)a, *y = (const logfile *)b;
    int c = strcmp(x->day, y->day);
    if (c) return c;
    return (x->part > y->part) - (x->part < y->part);
}

static void list_logs(const char *dir, loglist *l) {
    memset(l, 0, sizeof *l);
    cc_dir_list(dir, collect, l);
    if (l->n > 1) qsort(l->v, l->n, sizeof *l->v, cmp_logfile);
}

static bool is_current(const logfile *f) { return g.f && strcmp(f->day, g.day) == 0 && f->part == g.part; }

/* 时钟往回调（往西跨时区、手动或 NTP 校正）后，“今天”之前写的文件日期会比今天晚 1 天左右，属正常；
 * 只有比今天晚 LOG_FUTURE_DAYS 天以上的才当作时钟曾被调快留下的文件 */
#define LOG_FUTURE_DAYS 2

/* 已加锁：删过期文件（早于保留期，或日期远在今天之后），再按总量从最旧删起；不删正在写的文件。
 * Windows 上正在写的文件在目录项里的大小可能是旧值，总量会略微低估。 */
static void prune(void) {
    loglist l;
    list_logs(g.dir, &l);
    time_t now = now_s();
    char cutoff[9], future[9];
    day_back(now, g.keep_days - 1, cutoff);
    day_back(now, -LOG_FUTURE_DAYS, future);
    uint64_t total = 0;
    for (size_t i = 0; i < l.n; i++) total += l.v[i].size;
    for (size_t i = 0; i < l.n; i++) {
        logfile *f = &l.v[i];
        if (is_current(f)) continue;
        bool expired = strcmp(f->day, cutoff) < 0 || strcmp(f->day, future) > 0;
        if (!expired && total <= g.total_max) continue;
        char *p = path_join(g.dir, f->name);
        if (p && cc_path_remove(p) == 0) total -= f->size;
        free(p);
    }
    free(l.v);
}

/* 已加锁：保证当前文件是今天的、且未超过单文件上限 */
static int ensure_file(void) {
    time_t now = now_s();
    char day[9];
    day_back(now, 0, day);
    if (g.f && strcmp(day, g.day) == 0 && g.size < g.file_max) return 0;
    if (!g.f && g.retry_at && now < g.retry_at && now >= g.retry_at - LOG_RETRY_S) return CC_ERR_IO;
    int part = 0;
    if (g.f && strcmp(day, g.day) == 0) {
        part = g.part + 1;
    } else {
        /* 新的一天或刚打开：接着今天已有的最后一段写 */
        loglist l;
        list_logs(g.dir, &l);
        for (size_t i = 0; i < l.n; i++) {
            if (strcmp(l.v[i].day, day) != 0) continue;
            part = l.v[i].part;
            if (l.v[i].size >= g.file_max) part++;
        }
        free(l.v);
    }
    if (part > LOG_PART_MAX) part = LOG_PART_MAX;
    cc_file_close(g.f);
    g.f = NULL;
    char name[40];
    file_name(day, part, name);
    char *p = path_join(g.dir, name);
    if (!p) return CC_ERR_NOMEM;
    int rc = cc_file_open(p, &g.f);
    free(p);
    if (rc != 0) {
        g.f = NULL;
        g.retry_at = now + LOG_RETRY_S;
        return rc;
    }
    g.retry_at = 0;
    memcpy(g.day, day, 9);
    g.part = part;
    if (cc_file_size(g.f, &g.size) != 0) g.size = 0;
    prune();
    return 0;
}

/* ================================================================ 公开接口 */

void cc_log_set_limits(uint64_t file_max, int keep_days, uint64_t total_max) {
    ensure_init();
    cc_mutex_lock(&g.mu);
    if (file_max) g.file_max = file_max;
    if (keep_days > 0) g.keep_days = keep_days;
    if (total_max) g.total_max = total_max;
    cc_mutex_unlock(&g.mu);
}

void cc_log_set_clock(time_t (*now)(void)) {
    ensure_init();
    cc_mutex_lock(&g.mu);
    g.now = now;
    cc_mutex_unlock(&g.mu);
}

static int dir_probe(void *user, const char *name, uint64_t size, bool is_dir) {
    (void)user;
    (void)name;
    (void)size;
    (void)is_dir;
    return 0;
}

int cc_log_open(const char *dir) {
    if (!dir || !*dir) return CC_ERR_INVALID;
    ensure_init();
    int rc = cc_path_mkdirs(dir);
    if (rc != 0) return rc;
    if (cc_dir_list(dir, dir_probe, NULL) != 0) return CC_ERR_IO; /* 已存在的同名普通文件 */
    size_t n = strlen(dir);
    char *d = malloc(n + 1);
    if (!d) return CC_ERR_NOMEM;
    memcpy(d, dir, n + 1);
    char *lp = path_join(dir, ".lock");
    if (!lp) {
        free(d);
        return CC_ERR_NOMEM;
    }
    cc_mutex_lock(&g.mu);
    cc_file_close(g.f);
    g.f = NULL;
    cc_file_close(g.lock); /* 先放旧锁：再次打开同一目录时不会被自己挡住 */
    g.lock = NULL;
    free(g.dir);
    g.dir = NULL;
    g.retry_at = 0;
    rc = cc_file_lock(lp, &g.lock);
    if (rc == 0) {
        g.dir = d;
        d = NULL;
        prune();
    }
    cc_mutex_unlock(&g.mu);
    free(lp);
    free(d);
    return rc;
}

void cc_log_close(void) {
    ensure_init();
    cc_mutex_lock(&g.mu);
    cc_file_close(g.f);
    g.f = NULL;
    cc_file_close(g.lock);
    g.lock = NULL;
    free(g.dir);
    g.dir = NULL;
    cc_mutex_unlock(&g.mu);
}

/* 已加锁 */
static void stamp(char out[32]) {
    time_t t = now_s();
    int ms = 0;
    if (!g.now) {
#ifdef _WIN32
        FILETIME ft;
        GetSystemTimeAsFileTime(&ft);
        uint64_t v = (uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime;
        ms = (int)(v / 10000 % 1000);
#else
        struct timeval tv;
        gettimeofday(&tv, NULL);
        t = tv.tv_sec;
        ms = (int)(tv.tv_usec / 1000);
#endif
    }
    struct tm tm;
    local_tm(t, &tm);
    snprintf(out, 32, "%04d-%02d-%02d %02d:%02d:%02d.%03d", (tm.tm_year + 1900) % 10000, (tm.tm_mon + 1) % 100,
             tm.tm_mday % 100, tm.tm_hour % 100, tm.tm_min % 100, tm.tm_sec % 100, ms);
}

/* 正文转义：一条日志永远一行。控制字符、DEL 与 U+2028/2029（部分编辑器当换行）写成可见形式 */
static void put_escaped(sbuf *o, const char *s) {
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        unsigned char c = *p;
        if (c == '\n') sb_put(o, "\\n", 2);
        else if (c == '\r') sb_put(o, "\\r", 2);
        else if (c == '\t') sb_put(o, "\\t", 2);
        else if (c < 0x20 || c == 0x7F) {
            char x[5];
            snprintf(x, sizeof x, "\\x%02X", c);
            sb_put(o, x, 4);
        } else if (c == 0xE2 && p[1] == 0x80 && (p[2] == 0xA8 || p[2] == 0xA9)) {
            sb_put(o, p[2] == 0xA8 ? "\\u2028" : "\\u2029", 6);
            p += 2;
        } else {
            sb_put(o, (const char *)p, 1);
        }
    }
}

/* 截到 max 字节以内（不切断 UTF-8 字符），并注明截掉多少 */
static void truncate_line(sbuf *o, size_t max) {
    if (o->fail || o->n <= max) return;
    size_t cut = max;
    while (cut > 0 && ((unsigned char)o->b[cut] & 0xC0) == 0x80) cut--;
    size_t dropped = o->n - cut;
    o->n = cut;
    o->b[cut] = 0;
    char note[48];
    snprintf(note, sizeof note, "…[截断 %zu 字节]", dropped);
    sb_str(o, note);
}

void cc_log(int level, const char *tag, const char *fmt, ...) {
    if (!fmt) return;
    ensure_init();
    char small[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(small, sizeof small, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    char *msg = small;
    if ((size_t)n >= sizeof small) {
        msg = malloc((size_t)n + 1);
        if (!msg) return;
        va_start(ap, fmt);
        vsnprintf(msg, (size_t)n + 1, fmt, ap);
        va_end(ap);
    }
    char *red = cc_log_redact(msg);
    if (msg != small) free(msg);
    if (!red) return;
    sbuf body = { 0 };
    put_escaped(&body, red);
    free(red);
    truncate_line(&body, LOG_LINE_MAX);
    sb_put(&body, "\n", 1);
    if (body.fail) {
        free(body.b);
        return;
    }
    /* 标签只留安全字符，最长 32 */
    char t[33];
    size_t tn = 0;
    for (const char *p = tag ? tag : ""; *p && tn < 32; p++) t[tn++] = (word_char(*p) || *p == '.' || *p == '-') ? *p : '_';
    if (!tn) t[tn++] = '-';
    t[tn] = 0;
    static const char lv[] = "DIWE";
    cc_mutex_lock(&g.mu);
    if (g.dir && ensure_file() == 0) {
        char ts[32], head[80];
        stamp(ts);
        int hn = snprintf(head, sizeof head, "%s %c %s: ", ts, lv[level < 0 ? 0 : level > 3 ? 3 : level], t);
        if (hn > 0 && (size_t)hn < sizeof head && cc_file_write_at(g.f, g.size, head, (size_t)hn) == 0) {
            g.size += (uint64_t)hn;
            if (cc_file_write_at(g.f, g.size, body.b, body.n) == 0) g.size += body.n;
        }
    }
    cc_mutex_unlock(&g.mu);
    free(body.b);
}

int cc_log_export_zip(const char *zip_path, int days) {
    if (!zip_path || days < 1 || days > 30) return CC_ERR_INVALID;
    ensure_init();
    /* 锁内只做快照：文件清单、正在写的文件内容（经已打开的句柄读到快照时的长度，免得读到写了一半的行）。
     * 这一步最多读 file_max 字节，期间写日志的线程会等待；读其余文件与写 zip 都在锁外 */
    cc_mutex_lock(&g.mu);
    if (!g.dir) {
        cc_mutex_unlock(&g.mu);
        return CC_ERR_INVALID;
    }
    size_t dl = strlen(g.dir);
    char *dir = malloc(dl + 1);
    if (dir) memcpy(dir, g.dir, dl + 1);
    loglist l;
    list_logs(g.dir, &l);
    time_t now = now_s();
    char cutoff[9], future[9], ts[32];
    day_back(now, days - 1, cutoff);
    day_back(now, -LOG_FUTURE_DAYS, future);
    stamp(ts);
    char cur_name[40] = "";
    char *cur = NULL;
    size_t cur_n = 0;
    if (g.f) {
        file_name(g.day, g.part, cur_name);
        cur_n = (size_t)g.size;
        cur = malloc(cur_n + 1);
        if (cur && cur_n && cc_file_read_at(g.f, 0, cur, cur_n) != 0) {
            free(cur);
            cur = NULL;
        }
    }
    uint64_t read_max = g.file_max + LOG_LINE_MAX + 4096;
    cc_mutex_unlock(&g.mu);

    cc_zip *z = NULL;
    int rc = dir ? cc_zip_create(zip_path, &z) : CC_ERR_NOMEM;
    size_t added = 0;
    sbuf skipped = { 0 };
    sb_put(&skipped, "", 0);
    for (size_t i = 0; i < l.n && rc == 0; i++) {
        logfile *f = &l.v[i];
        if (strcmp(f->day, cutoff) < 0 || strcmp(f->day, future) > 0) continue;
        char *data = NULL;
        size_t n = 0;
        int r;
        if (cur_name[0] && strcmp(f->name, cur_name) == 0) {
            r = cur ? 0 : CC_ERR_IO;
            data = cur;
            n = cur_n;
            cur = NULL;
        } else {
            char *p = path_join(dir, f->name);
            r = p ? cc_file_read_all(p, (size_t)read_max, &data, &n) : CC_ERR_NOMEM;
            free(p);
        }
        if (r != 0) {
            /* 读不了的文件（被删除、权限、超大）跳过并记进 info.txt，不让整个导出失败 */
            char line[96];
            snprintf(line, sizeof line, "  %s（%d）\n", f->name, r);
            sb_str(&skipped, line);
            free(data);
            continue;
        }
        char zname[64];
        snprintf(zname, sizeof zname, "logs/%s", f->name);
        rc = cc_zip_add(z, zname, data, n, now);
        if (rc == 0) added++;
        free(data);
    }
    if (rc == 0) {
        sbuf info = { 0 };
        char line[256];
        snprintf(line, sizeof line, "Chatly 诊断包\n导出时间：%s\n核心：%s\n范围：最近 %d 天\n日志文件：%zu 个\n", ts,
                 cc_version(), days, added);
        sb_str(&info, line);
        if (skipped.n) {
            sb_str(&info, "未能读取（已跳过）：\n");
            sb_str(&info, skipped.b);
        }
        rc = info.fail ? CC_ERR_NOMEM : cc_zip_add(z, "info.txt", info.b, info.n, now);
        free(info.b);
    }
    free(skipped.b);
    free(cur);
    free(l.v);
    free(dir);
    if (!z) return rc;
    if (rc != 0) {
        cc_zip_abort(z);
        return rc;
    }
    return cc_zip_finish(z);
}
